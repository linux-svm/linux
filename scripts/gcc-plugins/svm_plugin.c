// SPDX-License-Identifier: GPL-3.0-or-later
/* Imported from envzhu/svm-private-svm-nommulinux compiler_plugin at
 * ef3db2070c8565733bc8b657053960b7e56036b6. Kernel-tree build and the
 * optional patched-GCC ARM ABI hook are maintained here.
 */
#include <iostream>
#include <cstring>
#include <cstdio>
#include <string>
#include <vector>
#include <fstream>
#include <set>
#include <map>
#include <algorithm>
#include <unistd.h>
#include "svm_xlat_abi.h"
#include "svm_xcause_abi.h"

// This is the first gcc header to be included
#include "gcc-plugin.h"
#include "plugin-version.h"

#if GCCPLUGIN_VERSION_MAJOR >= 15
#define gimple_asm_input_p gimple_asm_basic_p
#define gimple_asm_set_input gimple_asm_set_basic
#endif

#include "tree-pass.h"
#include "context.h"
#include "function.h"
#include "tree.h"
#include "fold-const.h"
#include "builtins.h"
#include "tree-cfg.h"
#include "tree-eh.h"
#include "gimplify.h"
#include "cgraph.h"
#include "tree-dfa.h"
#include "tree-ssa-alias.h"
#include "tree-ssa-address.h"
#include "internal-fn.h"
#include "is-a.h"
#include "predict.h"
#include "basic-block.h"
#include "cfghooks.h"
#include "dominance.h"
#include "gimple-expr.h"
#include "gimple.h"
#include "gimple-pretty-print.h"
#include "gimple-iterator.h"
#include "gimplify-me.h"
#include "gimple-walk.h"
#include "stringpool.h"
#include "ssa.h"
#include "tree-into-ssa.h"
#include "tree-phinodes.h"
#include "tree-ssa-operands.h"
#include "diagnostic-core.h"
#include "rtl.h"
#include "rtl-iter.h"
#include "memmodel.h"
#include "emit-rtl.h"
#include "ggc.h"
#include "cfgrtl.h"
#include "output.h"
#include "hash-set.h"
#include "opts.h"
#include "toplev.h"
#include "cfgloop.h"
#include "attribs.h"

// We must assert that this plugin is GPL compatible
int plugin_is_GPL_compatible;

static struct plugin_info eukl_gcc_plugin_info
  = {"1.1", "GCC plugin for software virtual memory with SVM site provenance"};

namespace {
bool warn_uncovered;
bool elide_samepage;
bool elide_forkclear = true;
#ifndef SVM_BUILD_SITE_PRODUCER
#define SVM_BUILD_SITE_PRODUCER 1
#endif

#if SVM_BUILD_SITE_PRODUCER
bool emit_site_records;
#else
constexpr bool emit_site_records = false;
#endif
unsigned int next_site_id = 1;
unsigned int next_eligible_site_id = 1;
bool emit_te22_resets;
bool dump_classes;
bool xlat_counters;
bool xlat_cause;
unsigned int xlat_cause_k = 8;
bool binding_counters;
bool xlat_r10a;
bool libc_local_translator;
bool jump_buffer_staging;
unsigned int next_xlat_source_id = 1;
bool te22_note_probe_only;
std::string te22_builddir;
unsigned int te22_elide_budget = 2;
bool te22_reset_set_enabled = true;
bool te22_reset_known_only;
std::set<std::string> te22_leaf_symbols;
std::string te22_decline_file;
std::set<std::string> te22_decline_rows;
std::string te22_variant_digest;
/* class_root and xlat_model_walk keep only the current path in VISITING, so
   without a memo a value reached through several PHI arguments is walked once
   per path.  A chain of merges whose inputs all agree (PRE's prephitmp chains
   in CPython's type_ready) makes that exponential.  A walk that has not yet
   met a VISITING cycle cut reuses results of sub-walks that met none either:
   those results do not depend on the path, so reuse returns exactly what the
   re-walk would.  Each top-level walk is also bounded, well above the
   largest real walk seen (about 2^24 steps); an exhausted walk answers
   "unknown" (NULL), which declines the site: it keeps its full
   translation.  */
const unsigned int class_walk_step_limit = 1u << 26;
unsigned int class_walk_steps;
unsigned int class_walk_cuts;

static bool
te22_control_option (const char *text)
{
  if (!text) return false;
  static const char *const controls[] = {
    "-fplugin-arg-plugin-binding-counters",
    "-fplugin-arg-plugin-elide-reset-policy",
    "-fplugin-arg-plugin-decline-sites",
    "-fplugin-arg-plugin-dump-classes",
    "-fplugin-arg-plugin-leaf-allowlist",
    "-fplugin-arg-plugin-elide-budget",
    "-fplugin-arg-plugin-emit-sites",
    "-fplugin-arg-plugin-emit-te22-resets",
    "-fplugin-arg-plugin-te22-note-probe-only",
    "-fplugin-arg-plugin-warn-uncovered",
    "-fplugin-arg-plugin-builddir",
    "-fdump-", "-save-temps", "-fverbose-asm", "-dumpbase",
    "-dumpdir", "-auxbase", "-quiet", "-version", "-o ",
    "-MD", "-MMD", "-MF", "-MT", "-MQ", "-MP"
  };
  for (const char *control : controls)
    if (std::strstr (text, control)) return true;
  return false;
}

static std::string
te22_replace_prefix (const std::string &value, const std::string &prefix,
                     const char *token)
{
  if (prefix.empty () || value.compare (0, prefix.size (), prefix) != 0
      || (value.size () > prefix.size () && value[prefix.size ()] != '/'))
    return value;
  return std::string (token) + value.substr (prefix.size ());
}

static std::string
te22_normalize_arg (const char *raw)
{
  std::string value = raw ? raw : "";
  if (value.empty () || value[0] != '/') return value;
  value = te22_replace_prefix (value, te22_builddir + "/buildroot/host", "@HOST@");
  if (value.compare (0, 6, "@HOST") == 0) return value;
  value = te22_replace_prefix (value, te22_builddir + "/buildroot/staging", "@SYSROOT@");
  if (value.compare (0, 8, "@SYSROOT") == 0) return value;
  return te22_replace_prefix (value, te22_builddir, "@BUILDDIR@");
}

static void te22_u32 (std::string &out, unsigned long value)
{
  for (unsigned int i = 0; i < 4; ++i) out += static_cast<char> ((value >> (i * 8)) & 0xff);
}

static std::string
te22_variant_payload ()
{
  std::string result;
  for (unsigned int i = 1; i < save_decoded_options_count; ++i)
    {
      const cl_decoded_option &option = save_decoded_options[i];
      if (te22_control_option (option.orig_option_with_args_text)) continue;
      te22_u32 (result, option.opt_index);
      te22_u32 (result, option.canonical_option_num_elements);
      std::string old_arg = option.arg ? option.arg : "";
      std::string new_arg = te22_normalize_arg (option.arg);
      for (size_t n = 0; n < option.canonical_option_num_elements; ++n)
        {
          std::string element = option.canonical_option[n] ? option.canonical_option[n] : "";
          if (!old_arg.empty () && old_arg != new_arg)
            {
              size_t at = element.find (old_arg);
              if (at != std::string::npos) element.replace (at, old_arg.size (), new_arg);
            }
          te22_u32 (result, element.size ());
          result += element;
        }
      te22_u32 (result, static_cast<unsigned long> (option.value));
      te22_u32 (result, static_cast<unsigned long> (option.errors));
    }
  return result;
}

static std::string
te22_sha256 (const std::string &bytes)
{
  char path[] = "/tmp/svm-te22-variant-XXXXXX";
  int fd = mkstemp (path);
  if (fd < 0) fatal_error (UNKNOWN_LOCATION, "cannot create variant digest input");
  size_t done = 0;
  while (done < bytes.size ())
    {
      ssize_t count = write (fd, bytes.data () + done, bytes.size () - done);
      if (count <= 0) fatal_error (UNKNOWN_LOCATION, "cannot write variant digest input");
      done += count;
    }
  close (fd);
  std::string command = "sha256sum "; command += path;
  FILE *pipe = popen (command.c_str (), "r");
  char digest[65] = {};
  if (!pipe || fread (digest, 1, 64, pipe) != 64 || pclose (pipe) != 0)
    fatal_error (UNKNOWN_LOCATION, "cannot compute variant digest");
  unlink (path);
  return std::string (digest, 64);
}

static void
te22_emit_variant ()
{
  if (!emit_te22_resets) return;
  std::string payload = te22_variant_payload ();
  te22_variant_digest = te22_sha256 (payload);
  std::string bytes = "SVMV"; bytes += te22_variant_digest; bytes += payload;
  std::string assembly = ".pushsection .svm_te22_variant,\"\",%progbits\n";
  for (unsigned char byte : bytes)
    {
      char item[16]; std::snprintf (item, sizeof item, ".byte %u\n", byte);
      assembly += item;
    }
  assembly += ".popsection\n";
  symtab->finalize_toplevel_asm (build_string (assembly.size (), assembly.c_str ()));
}

static const char *
te22_function_name ()
{
  tree name = DECL_ASSEMBLER_NAME (current_function_decl);
  return name ? IDENTIFIER_POINTER (name) : "<unknown>";
}

static const char *
te22_record_text (unsigned int kind, bool user_asm_extent = false,
                  const char *semantic_anchor = NULL)
{
  char *text = NULL;
  const char *encoded_fn = te22_function_name ();
  const char *fn = encoded_fn[0] == '*' ? encoded_fn + 1 : encoded_fn;
  if (asprintf (&text,
                ".Lsvm_te22_%%=:\n\t.pushsection .svm_te22_resets,\"\",%%%%progbits\n"
                "\t.balign 4\n\t.long 0\n\t.reloc .-4, R_ARM_ABS32, %s\n"
                "\t.long .Lsvm_te22_%%= - %s\n\t.byte %u, 0\n\t.short 0\n"
                "\t.popsection\n"
                "\t.pushsection .svm_te22_placement,\"\",%%%%progbits\n"
                "\t.long 0\n\t.reloc .-4, R_ARM_ABS32, %s\n"
                "\t.long .Lsvm_te22_%%= - %s\n"
                "\t.long %s - %s\n"
                "\t.long %s - %s\n\t.byte %u, 0\n\t.short 0\n"
                "\t.popsection", fn, fn, kind, fn, fn,
                semantic_anchor ? semantic_anchor : ".Lsvm_te22_%=", fn,
                user_asm_extent ? ".Lsvm_te22_asm_start_%="
                                : ".Lsvm_te22_%=",
                fn, kind) < 0)
    fatal_error (UNKNOWN_LOCATION, "cannot allocate TE22 reset record");
  const char *result = ggc_strdup (text);
  free (text);
  return result;
}

static void
te22_start_unit (void *, void *)
{
  if (xlat_counters)
    {
      char header[320];
      std::snprintf (header, sizeof header,
          ".pushsection .svm_xlat_header,\"\",%%progbits\n"
          ".ascii \"SVXH\"\n.byte 2, 12, %u, %u, %u, %u, 2, 3\n"
          ".popsection\n",
          te22_elide_budget,
          te22_reset_set_enabled ? (te22_reset_known_only ? 1u : 2u) : 0u,
          elide_samepage ? 1u : 0u, xlat_r10a ? 1u : 0u);
      symtab->finalize_toplevel_asm (build_string (strlen (header), header));
    }
  if (!emit_te22_resets)
    return;
  te22_emit_variant ();
  const char header[] =
    ".pushsection .svm_te22_resets,\"\",%progbits\n"
    ".balign 4\n.long 8\n.long .Lsvm_te22_end-.Lsvm_te22_desc\n"
    ".long 0x54453232\n.asciz \"SVMTE22\"\n.balign 4\n"
    ".Lsvm_te22_desc:\n.short 1\n.short 12\n"
    ".long (.Lsvm_te22_end-.Lsvm_te22_records)/12\n"
    ".Lsvm_te22_records:\n.popsection\n";
  symtab->finalize_toplevel_asm (build_string (sizeof (header) - 1, header));
}

static void
te22_finish_unit (void *, void *)
{
  if (emit_te22_resets && asm_out_file)
    fputs ("\n.pushsection .svm_te22_resets,\"\",%progbits\n"
           ".Lsvm_te22_end:\n.popsection\n", asm_out_file);
}

/* .svm_sites version 2 is a fixed 24-byte ELF32 record:

     u8  magic[4];      ASCII "SVMS"
     u16 version;       SVM_SITE_VERSION
     u16 record_size;   SVM_SITE_RECORD_SIZE
     u32 site_pc;       relocation to .Lsvm_site_N in the code section
     u32 source_id;     TU-local id assigned before IPA copying
     u16 access_size;   bytes described by the source access
     u8  access_kind;   load/store
     u8  encoding_hint; exact encoding must be resolved after codegen
     u8  service_class; provenance known at instrumentation time
     u8  epoch_model;   address-domain transition model
     u8  origin;        instrumented or a reviewed skip reason
     u8  flags;         bit 0: relocation is at the exact access instruction

   The section has SHF_LINK_ORDER but not SHF_ALLOC.  GAS's '?' section flag
   inherits COMDAT membership from the containing code section when present.
   The linked-to symbol is defined after returning from .pushsection, so GAS
   associates each input .svm_sites section with the exact final text section
   that contains the copied marker (normal, inline, IPA clone, or split body).
 */
enum svm_site_field
{
  SVM_SITE_VERSION = 2,
  SVM_SITE_RECORD_SIZE = 24,
  SVM_SITE_LOAD = 1,
  SVM_SITE_STORE = 2,
  SVM_ENCODING_BACKEND_RESOLVE = 0,
  SVM_SERVICE_UNKNOWN = 0,
  SVM_SERVICE_PLUGIN_TRANSLATED = 1,
  SVM_SERVICE_IDENTITY = 2,
  SVM_SERVICE_RAW_VA = 3,
  SVM_SERVICE_RAW_PA = 4,
  SVM_EPOCH_INDEPENDENT = 0,
  SVM_EPOCH_RAW_PA_TRANSITION = 1,
  SVM_ORIGIN_INSTRUMENTED_LOAD = 1,
  SVM_ORIGIN_INSTRUMENTED_STORE = 2,
  SVM_ORIGIN_SKIP_STACK = 3,
  SVM_ORIGIN_SKIP_AGGREGATE_GLOBAL = 4,
  SVM_ORIGIN_SKIP_AGGREGATE_POINTER = 5,
  SVM_SITE_ASSOCIATION_STRUCTURAL_UNKNOWN = 0,
  SVM_SITE_ASSOCIATION_EXACT = 1
};

const pass_data software_virtual_memory_pass_data = {
  GIMPLE_PASS,
  "software_virtual_memory_pass", /* name */
  OPTGROUP_NONE,		  /* optinfo_flags */
  TV_NONE,			  /* tv_id */
  (PROP_cfg | PROP_ssa),		  /* properties_required */
  0,				  /* properties_provided */
  0,				  /* properties_destroyed */
  0,				  /* todo_flags_start */
  0				  /* todo_flags_finish */
};

struct software_virtual_memory_pass : gimple_opt_pass
{
  bool run_at_o0;

  struct translation_site
  {
    gcall *call;
    tree virt_addr;
    tree class_seed;
    HOST_WIDE_INT access_size;
    location_t loc;
    unsigned int class_id;
    unsigned int eligible_ordinal;
    bool declined;
    bool eh_declined;
    basic_block hit_bb;
    basic_block miss_bb;
    basic_block join_bb;
    basic_block reuse_bb;
    gimple *reuse_next;
    tree page;
    tree same;
    tree fits;
    tree model_key;
    unsigned int model_kind;
    unsigned int model_flags;
  };

  enum xlat_model_kind {
    XLAT_MODEL_NONE, XLAT_MODEL_LOAD, XLAT_MODEL_CALL,
    XLAT_MODEL_PHI, XLAT_MODEL_PARM, XLAT_MODEL_DECL
  };

  struct xlat_walk_result {
    tree key;
    unsigned int kind;
    unsigned int flags;
    bool cycle;
  };

  struct xlat_site
  {
    gcall *call;
    tree addr;
    location_t loc;
    unsigned int source_id;
    unsigned int eligible_ordinal;
    unsigned int xsc;
    unsigned int class_id;
    unsigned int flags;
    bool reverse;
  };

  struct available_translation
  {
    tree va;
    tree vuse;
    tree result;
    HOST_WIDE_INT extent;
    unsigned int class_id;
  };

  struct instrumentation_context
  {
    gimple_stmt_iterator *gsi;
    auto_vec<translation_site, 16> *sites;
    hash_set<gimple *> *site_markers;
    std::map<tree, tree> *pre_rewrite_load_bases;
    std::vector<xlat_site> *xlat;
    bool optimized;
  };

  struct state_definition
  {
    tree old_name;
    gassign *stmt;
  };

  struct samepage_state
  {
    tree page_default;
    tree delta_default;
    tree invalid_page;
    auto_vec<state_definition, 64> *pending_defs;
  };

  struct class_info
  {
    tree root;
    unsigned int id;
    unsigned int accesses;
    unsigned int max_loop_depth;
    unsigned int first_version;
    bool selected;
  };

  struct bitfield_access
  {
    tree inner;
    tree storage_offset;
    tree storage_addr;
    HOST_WIDE_INT storage_size;
	HOST_WIDE_INT bitsize;
	unsigned int low_bit;
    bool reference_shape_mismatch;
  };

  static tree
  get_sv_virt2phys_decl ()
  {
    static tree decl = NULL_TREE;
    if (!decl)
      {
        tree fn_type = build_function_type_list (ptr_type_node,
                                                 const_ptr_type_node,
                                                 size_type_node,
                                                 NULL_TREE);
        decl = build_fn_decl ("sv_virt2phys", fn_type);
        if (libc_local_translator)
          {
            SET_DECL_ASSEMBLER_NAME (decl,
                                     get_identifier ("__sv_virt2phys_internal"));
            DECL_VISIBILITY (decl) = VISIBILITY_HIDDEN;
            DECL_VISIBILITY_SPECIFIED (decl) = 1;
          }
        TREE_PUBLIC (decl) = 1;
        DECL_EXTERNAL (decl) = 1;
        DECL_ARTIFICIAL (decl) = 1;
      }
    return decl;
  }

  static tree
  get_sv_phys2virt_decl ()
  {
    static tree decl = NULL_TREE;
    if (!decl)
      {
        tree fn_type = build_function_type_list (ptr_type_node,
                                                 const_ptr_type_node,
                                                 size_type_node,
                                                 NULL_TREE);
        decl = build_fn_decl ("sv_phys2virt", fn_type);
        if (libc_local_translator)
          {
            SET_DECL_ASSEMBLER_NAME (decl,
                                     get_identifier ("__sv_phys2virt_local"));
            DECL_VISIBILITY (decl) = VISIBILITY_HIDDEN;
            DECL_VISIBILITY_SPECIFIED (decl) = 1;
          }
        TREE_PUBLIC (decl) = 1;
        DECL_EXTERNAL (decl) = 1;
        DECL_ARTIFICIAL (decl) = 1;
      }
    return decl;
  }

static tree svm_aggregate_copy_decl(void)
{
	static tree decl;

	if (!decl) {
		tree type = build_function_type_list(ptr_type_node, ptr_type_node,
						    const_ptr_type_node, size_type_node,
						    NULL_TREE);

		/*
		 * Use the existing instrumented libc entry, without builtin
		 * identity: later RTL expansion must not recreate a raw block move.
		 * memmove also preserves a legal exact-self aggregate assignment.
		 */
		decl = build_fn_decl("__svm_aggregate_copy", type);
		SET_DECL_ASSEMBLER_NAME(decl, get_identifier("memmove"));
		TREE_PUBLIC(decl) = 1;
		DECL_EXTERNAL(decl) = 1;
		DECL_ARTIFICIAL(decl) = 1;
		TREE_NOTHROW(decl) = 1;
	}
	return decl;
}

static bool instrument_aggregate_copy(gimple *stmt,
				      instrumentation_context *context)
{
	tree destination, source, type, destination_address, source_address;
	HOST_WIDE_INT size;
	gcall *call;

	if (!gimple_assign_single_p(stmt) || gimple_has_volatile_ops(stmt))
		return false;
	destination = gimple_assign_lhs(stmt);
	source = gimple_assign_rhs1(stmt);
	type = TREE_TYPE(destination);
	if (!AGGREGATE_TYPE_P(type) || TREE_CODE(source) == CONSTRUCTOR ||
	    TREE_THIS_VOLATILE(destination) || TREE_THIS_VOLATILE(source) ||
	    TYPE_VOLATILE(type) || TYPE_VOLATILE(TREE_TYPE(source)) ||
	    TYPE_ATOMIC(type) || TYPE_ATOMIC(TREE_TYPE(source)))
		return false;
	size = int_size_in_bytes(type);
	if (size <= 0 || size != int_size_in_bytes(TREE_TYPE(source)) ||
	    !is_gimple_addressable(destination) || !is_gimple_addressable(source))
		return false;

	destination_address = build_fold_addr_expr(unshare_expr(destination));
	source_address = build_fold_addr_expr(unshare_expr(source));
	destination_address = fold_convert(ptr_type_node, destination_address);
	source_address = fold_convert(const_ptr_type_node, source_address);
	destination_address = force_gimple_operand_gsi(context->gsi,
						       destination_address, true,
						       NULL_TREE, true, GSI_SAME_STMT);
	source_address = force_gimple_operand_gsi(context->gsi, source_address,
						  true, NULL_TREE, true, GSI_SAME_STMT);
	call = gimple_build_call(svm_aggregate_copy_decl(), 3,
				 destination_address, source_address,
				 build_int_cst(size_type_node, size));
	gimple_set_location(call, gimple_location(stmt));
	gsi_replace(context->gsi, call, true);
	update_stmt(call);
	return true;
}

  software_virtual_memory_pass (gcc::context *ctx, bool run_at_o0_p)
    : gimple_opt_pass (software_virtual_memory_pass_data, ctx),
      run_at_o0 (run_at_o0_p)
  {}

  bool gate (function *) final override
  {
    if (te22_note_probe_only)
      return !run_at_o0;
    const cl_optimization *tu_opts
      = TREE_OPTIMIZATION (optimization_default_node);
    const cl_optimization *fn_opts = opts_for_fn (current_function_decl);
    const bool tu_optimized = tu_opts->x_optimize != 0;
    const bool fn_optimized = fn_opts->x_optimize != 0;
    const bool tu_optimize_debug = tu_opts->x_optimize_debug != 0;

    /* -Og uses pass_all_optimizations_g rather than the late optimization
       pipeline containing sink.  Route it explicitly through the post-SSA
       instance so it cannot silently escape instrumentation.  The late
       instance excludes every function accepted here, including per-function
       optimize("O0") overrides in an optimized translation unit.  P-264's
       PHI conversion and extent clamp are disabled in that early instance.
       Do not assume -Og skips ccp1: the current GCC enables tree-ccp there.
       Address-PHI safety is unverified; revalidate before introducing -Og lanes.
       Per-function optimize("O0") likewise retains the original behavior.  */
    const bool run_early
      = !tu_optimized || !fn_optimized || tu_optimize_debug;
    return run_at_o0 ? run_early : tu_optimized && !run_early;
  }

  /* Return true if BASE refers to a local automatic (stack) variable
     or function parameter.  Such memory is identity-mapped in SVM,
     so address translation is unnecessary.  Instrumenting these can
     also introduce new ADDR_EXPRs of objects that were not marked
     TREE_ADDRESSABLE, which triggers a GCC ICE during RTL expand
     (expand_expr_addr_expr_1, expr.cc:8710).  */
static bool is_local_stack_decl(tree base)
{
	enum tree_code code;

	/*
	 * A merged field comparison can use MEM_REF <&local, 0>. GCC's
	 * get_inner_reference canonicalizes that to the local declaration,
	 * whereas walk_stmt_load_store_addr_ops leaves the MEM_REF as BASE.
	 */
	if (base && TREE_CODE(base) == MEM_REF &&
	    TREE_CODE(TREE_OPERAND(base, 0)) == ADDR_EXPR &&
	    integer_zerop(TREE_OPERAND(base, 1)))
		base = TREE_OPERAND(TREE_OPERAND(base, 0), 0);

	if (!base)
		return false;
	code = TREE_CODE(base);
	if (code != VAR_DECL && code != PARM_DECL && code != RESULT_DECL)
		return false;
	if (TREE_STATIC(base))
		return false;
	if (DECL_EXTERNAL(base))
		return false;
	if (VAR_P(base) && is_global_var(base))
		return false;
	return true;
}

  static bool is_direct_global_memory (tree base)
  {
    tree object = base;
    while (object && handled_component_p (object))
      object = TREE_OPERAND (object, 0);
    if (object && TREE_CODE (object) == MEM_REF)
      {
        tree pointer = TREE_OPERAND (object, 0);
        if (TREE_CODE (pointer) == ADDR_EXPR)
          object = TREE_OPERAND (pointer, 0);
      }
    return object && VAR_P (object) && is_global_var (object);
  }

  /* Return true for memory references whose value occupies only part of its
     containing storage unit.  Replacing one of these references with a scalar
     MEM_REF loses the bit position and width.  */
  static bool is_bitfield_reference (tree ref)
  {
    if (TREE_CODE (ref) == BIT_FIELD_REF)
      return true;

    return (TREE_CODE (ref) == COMPONENT_REF
            && TREE_CODE (TREE_OPERAND (ref, 1)) == FIELD_DECL
            && DECL_BIT_FIELD (TREE_OPERAND (ref, 1)));
  }

  /* Describe the byte range containing REF's bits.  get_inner_reference
     splits the reference into an ultimate object, a byte OFFSET and a
     constant bit position.  Translate the containing byte range, then rebase
     the returned physical pointer back to INNER before rebuilding REF.  This
     preserves every component node (and therefore the bit width/position)
     while making its ultimate memory access use the translated address.  */
static bool get_bitfield_access(tree ref, bitfield_access *access)
{
	poly_int64 bitsize, bitpos;
	tree offset;
	machine_mode mode;
	int unsignedp, reversep, volatilep = 0;
	HOST_WIDE_INT const_bitsize, const_bitpos;

	access->reference_shape_mismatch = false;
	access->inner = get_inner_reference(ref, &bitsize, &bitpos, &offset,
					    &mode, &unsignedp, &reversep, &volatilep);

	tree folded_displacement = NULL_TREE;
	tree rebuild_inner = ref;

	while (handled_component_p(rebuild_inner))
		rebuild_inner = TREE_OPERAND(rebuild_inner, 0);
	if (rebuild_inner != access->inner) {
		/* GCC folds a constant MEM_REF displacement into the bit position. */
		if (!access->inner || TREE_CODE(rebuild_inner) != MEM_REF ||
		    TREE_CODE(TREE_OPERAND(rebuild_inner, 0)) != ADDR_EXPR ||
		    TREE_OPERAND(TREE_OPERAND(rebuild_inner, 0), 0) != access->inner ||
		    TREE_CODE(TREE_OPERAND(rebuild_inner, 1)) != INTEGER_CST) {
			access->reference_shape_mismatch = true;
			return false;
		}
		/* Keep the original view and undo the folded byte displacement. */
		folded_displacement = TREE_OPERAND(rebuild_inner, 1);
		access->inner = rebuild_inner;
	}

	if (!access->inner || !bitsize.is_constant(&const_bitsize) ||
	    !bitpos.is_constant(&const_bitpos) || const_bitsize <= 0 || const_bitpos < 0)
		return false;

	HOST_WIDE_INT bytepos = const_bitpos / BITS_PER_UNIT;
	HOST_WIDE_INT bit_in_byte = const_bitpos % BITS_PER_UNIT;
	access->bitsize = const_bitsize;
	access->low_bit = bit_in_byte;

	access->storage_size = (bit_in_byte + const_bitsize + BITS_PER_UNIT - 1) /
			       BITS_PER_UNIT;
	if (access->storage_size <= 0)
		return false;

	tree bytepos_tree = size_int(bytepos);

	if (offset)
		access->storage_offset = fold_build2(PLUS_EXPR, sizetype,
						     fold_convert(sizetype, unshare_expr(offset)),
						     bytepos_tree);
	else
		access->storage_offset = bytepos_tree;
	if (folded_displacement)
		access->storage_offset = fold_build2(MINUS_EXPR, sizetype,
						     access->storage_offset,
						     fold_convert(sizetype, folded_displacement));

	tree inner_addr = build_fold_addr_expr(unshare_expr(access->inner));

	access->storage_addr = fold_build_pointer_plus(inner_addr, access->storage_offset);
	return true;
}

  /* Make get_inner_reference's address operands safe to use in a GIMPLE
     POINTER_PLUS, then rebuild STORAGE_ADDR from those values.  */
  static void gimplify_bitfield_offset (bitfield_access *access,
                                        gimple_stmt_iterator *gsi)
  {
    access->storage_offset = force_gimple_operand_gsi (
        gsi, unshare_expr (access->storage_offset), true, NULL_TREE, true,
        GSI_SAME_STMT);
    tree inner_addr = build_fold_addr_expr (unshare_expr (access->inner));
    inner_addr = force_gimple_operand_gsi (
        gsi, inner_addr, true, NULL_TREE, true, GSI_SAME_STMT);
    access->storage_addr
      = fold_build_pointer_plus (inner_addr, access->storage_offset);
  }

  /* Copy REF and replace only its ultimate containing object.  In contrast to
     replacing REF itself, all COMPONENT_REF/BIT_FIELD_REF nodes survive.  */
  static tree rebuild_reference (tree ref, tree new_inner)
  {
    tree rebuilt = unshare_expr (ref);
    tree *inner = &rebuilt;

    while (handled_component_p (*inner))
      inner = &TREE_OPERAND (*inner, 0);
    *inner = new_inner;
    return rebuilt;
  }

  /* Build the translated pointer from the reference's qualified type.  GCC
     can carry volatile on the reference node even when TREE_TYPE is its main
     variant, so preserve both sources of qualification.  For bit-fields the
     pointer still has to name the containing object used by
     rebuild_reference.  */
  static tree qualified_reference_pointer_type (tree ref, tree pointed_type,
                                                 bool bitfield_p)
  {
    int quals = TYPE_QUALS (pointed_type);
    tree ref_type = TREE_TYPE (ref);
    if (!bitfield_p && ref_type)
      quals |= TYPE_QUALS (ref_type);
    if (!bitfield_p && TREE_THIS_VOLATILE (ref))
      quals |= TYPE_QUAL_VOLATILE;

    tree qualified_type
      = build_qualified_type (TYPE_MAIN_VARIANT (pointed_type), quals);
    /* TYPE_MAIN_VARIANT drops reduced alignment.  Preserve the original
       access alignment so that expansion cannot use aligned instructions
       for an unaligned translated address.  A bit-field pointer names its
       containing object, whose alignment and field layout must survive.  */
    unsigned int align = MIN (TYPE_ALIGN (pointed_type),
                              get_object_alignment (ref));
    tree aligned_type = build_aligned_type (qualified_type, align);
    /* build_aligned_type returns TYPE_PACKED types unchanged, although a
       packed record with an aligned attribute or a packed enumeration can
       still claim more alignment than its object has.  */
    if (TYPE_ALIGN (aligned_type) > align)
      {
        aligned_type = build_variant_type_copy (qualified_type);
        SET_TYPE_ALIGN (aligned_type, align);
        TYPE_USER_ALIGN (aligned_type) = 1;
      }
    return build_pointer_type (aligned_type);
  }

  /* Build a zero-instruction marker whose output is opaque to GCC but is
     constrained to the same register as POINTER.  The caller must use the
     returned SSA name as the address of the memory operation.  Consequently
     ordinary DCE removes the marker when it removes the operation, while all
     GIMPLE-copying transforms copy the marker and give each expansion a
     fresh %= assembler label.

     This is deliberately not volatile and has no memory clobber: enabling
     records must not introduce a compiler barrier or keep dead code alive.
     The matching input/output constraint can affect register allocation, so
     record emission remains an explicit plugin option rather than changing
     normal production builds.  Its record starts structurally unknown.  A
     late RTL pass moves the marker to the consuming access and changes the
     association flag only when that instruction is uniquely identifiable.  */
  static tree build_site_marker (tree pointer, HOST_WIDE_INT access_size,
                                 unsigned int access_kind,
                                 unsigned int service_class,
                                 unsigned int epoch_model,
                                 unsigned int origin, location_t loc,
                                 gasm **marker_out,
                                 hash_set<gimple *> *site_markers,
                                 unsigned int assigned_source_id = 0,
                                 unsigned int *source_id_out = NULL)
  {
    gcc_assert (emit_site_records);
    gcc_assert (pointer && POINTER_TYPE_P (TREE_TYPE (pointer)));
    gcc_assert (access_size > 0 && access_size <= 65535);

    /* Eligible candidates occupy the canonical low ordinal space.  Other
       provenance records remain unique but cannot be mistaken for decline
       candidates. */
    unsigned int source_id = assigned_source_id
                             ? assigned_source_id : (0x80000000u | next_site_id++);
    if (source_id_out) *source_id_out = source_id;
    char asm_template[512];
    std::snprintf (
        asm_template, sizeof (asm_template),
        "\t.pushsection .svm_sites,\"o?\",%%%%progbits,.Lsvm_site_%%=\n"
        "\t.balign 4\n"
        "\t.ascii \"SVMS\"\n"
        "\t.short %u, %u\n"
        "\t.long .Lsvm_site_%%=\n"
        "\t.long %u\n"
        "\t.short %u\n"
        "\t.byte %u, %u, %u, %u, %u\n"
        "\t.byte %u\n"
        "\t.popsection\n"
        ".Lsvm_site_%%=:",
        static_cast<unsigned int> (SVM_SITE_VERSION),
        static_cast<unsigned int> (SVM_SITE_RECORD_SIZE), source_id,
        static_cast<unsigned int> (access_size), access_kind,
        static_cast<unsigned int> (SVM_ENCODING_BACKEND_RESOLVE),
        service_class, epoch_model, origin,
        static_cast<unsigned int> (SVM_SITE_ASSOCIATION_STRUCTURAL_UNKNOWN));

    tree marked_decl = create_tmp_reg (TREE_TYPE (pointer), "svm_site_addr");
    tree marked_pointer = make_ssa_name (marked_decl);

    vec<tree, va_gc> *inputs = NULL;
    vec<tree, va_gc> *outputs = NULL;
    vec_safe_push (
        outputs,
        build_tree_list (
            build_tree_list (NULL_TREE, build_string (2, "=r")),
            marked_pointer));
    vec_safe_push (
        inputs,
        build_tree_list (
            build_tree_list (NULL_TREE, build_string (1, "0")), pointer));

    gasm *marker = gimple_build_asm_vec (asm_template, inputs, outputs,
                                         NULL, NULL);
    gimple_asm_set_volatile (marker, false);
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (marker, loc);
    SSA_NAME_DEF_STMT (marked_pointer) = marker;
    *marker_out = marker;
    site_markers->add (marker);
    return marked_pointer;
  }

  /* Preserve a deliberately raw GIMPLE_ASSIGN access while making its
     address flow through a site marker.  This is used only by the opt-in
     census build.  The replacement is still a raw address: no SVM runtime
     call is added.  Direct scalar/aggregate operands are supported; shapes
     that cannot be rebound without changing GIMPLE semantics fail the
     census compile explicitly instead of disappearing from source 1.  */
  static bool mark_skipped_reference (gimple *stmt, tree ref,
                                      gimple_stmt_iterator *p_gsi,
                                      hash_set<gimple *> *site_markers,
                                      unsigned int access_kind,
                                      unsigned int service_class,
                                      unsigned int epoch_model,
                                      unsigned int origin)
  {
    location_t loc = gimple_location (stmt);
    tree access_type = TREE_TYPE (ref);
    HOST_WIDE_INT access_size
      = access_type ? int_size_in_bytes (access_type) : -1;
    if (!access_type || access_size <= 0 || access_size > 65535
        || is_bitfield_reference (ref))
      {
        warning_at (loc, 0,
                    "SVM plugin [%s] cannot bind a "
                    "record marker to this deliberately raw access",
                    "SVM-SITES-GAP:RAW_SHAPE");
        return false;
      }

    tree addr = build_fold_addr_expr (ref);
    if (!addr || !POINTER_TYPE_P (TREE_TYPE (addr)))
      {
        warning_at (loc, 0,
                    "SVM plugin [%s] cannot form the "
                    "address for a deliberately raw access",
                    "SVM-SITES-GAP:RAW_ADDRESS");
        return false;
      }

    tree addr_decl = create_tmp_reg (TREE_TYPE (addr), "svm_site_raw_addr");
    tree raw_addr = make_ssa_name (addr_decl);
    gassign *materialize_addr = gimple_build_assign (raw_addr, addr);
    SSA_NAME_DEF_STMT (raw_addr) = materialize_addr;
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (materialize_addr, loc);

    gasm *site_marker = NULL;
    tree marked_addr = build_site_marker (
        raw_addr, access_size, access_kind, service_class, epoch_model,
        origin, loc, &site_marker, site_markers);
    tree replacement = build_simple_mem_ref (marked_addr);
    /* The opaque marker output also loses address alignment for deliberately
       raw references, including packed fields in stack objects.  */
    TREE_TYPE (replacement) = TREE_TYPE (qualified_reference_pointer_type (
        ref, access_type, false));
    copy_ref_info (replacement, ref);
    if (TREE_THIS_VOLATILE (ref) || TYPE_VOLATILE (access_type))
      TREE_THIS_VOLATILE (replacement) = 1;

    bool replaced = false;
    for (unsigned int i = 0; i < gimple_num_ops (stmt); ++i)
      if (gimple_op (stmt, i) == ref)
        {
          gimple_set_op (stmt, i, replacement);
          replaced = true;
        }
    if (!replaced)
      {
        warning_at (loc, 0,
                    "SVM plugin [%s] cannot bind a "
                    "record marker to this nested deliberately raw access",
                    "SVM-SITES-GAP:RAW_NESTED");
        return false;
      }

    gsi_insert_before (p_gsi, materialize_addr, GSI_SAME_STMT);
    gsi_insert_before (p_gsi, site_marker, GSI_SAME_STMT);
    update_stmt (materialize_addr);
    update_stmt (site_marker);
    update_stmt (stmt);
    return true;
  }

  static void report_inline_asm_record_gap (gimple *stmt)
  {
    gasm *asm_stmt = as_a<gasm *> (stmt);
    bool memory_operand = false;
    for (unsigned int i = 0; i < gimple_asm_ninputs (asm_stmt); ++i)
      {
        tree op = gimple_asm_input_op (asm_stmt, i);
        const char *constraint
          = TREE_STRING_POINTER (TREE_VALUE (TREE_PURPOSE (op)));
        if (std::strpbrk (constraint, "moV<>") != NULL)
          memory_operand = true;
      }
    for (unsigned int i = 0; i < gimple_asm_noutputs (asm_stmt); ++i)
      {
        tree op = gimple_asm_output_op (asm_stmt, i);
        const char *constraint
          = TREE_STRING_POINTER (TREE_VALUE (TREE_PURPOSE (op)));
        if (std::strpbrk (constraint, "moV<>") != NULL)
          memory_operand = true;
      }
    for (unsigned int i = 0; i < gimple_asm_nclobbers (asm_stmt); ++i)
      {
        tree op = gimple_asm_clobber_op (asm_stmt, i);
        const char *clobber = TREE_STRING_POINTER (TREE_VALUE (op));
        if (std::strcmp (clobber, "memory") == 0)
          memory_operand = true;
      }
    if (memory_operand)
      warning_at (gimple_location (stmt), 0,
                  "SVM plugin [%s] leaves %s "
                  "memory effects to source 2/unresolved classification",
                  "SVM-SITES-GAP:INLINE_ASM", "inline-asm");
  }

  static bool on_load (gimple *stmt, tree base, tree ref, void *data)
  {
    if (gcall *call = dyn_cast<gcall *> (stmt)) {
      tree type = TREE_TYPE (ref);
      if (AGGREGATE_TYPE_P (type) && !is_local_stack_decl (base)
          && !TREE_THIS_VOLATILE (ref) && !TYPE_VOLATILE (type)
          && !TYPE_ATOMIC (type) && is_gimple_addressable (ref)
          && int_size_in_bytes (type) > 0) {
        auto *gsi = static_cast<instrumentation_context *> (data)->gsi;
        bool copied = false;
        for (unsigned i = 0; i < gimple_call_num_args (call); i++) {
          if (gimple_call_arg (call, i) != ref)
            continue;
          tree tmp = create_tmp_var (type, "svm_by_value");
          TREE_ADDRESSABLE (tmp) = 1;
          tree src = fold_convert (const_ptr_type_node,
                                   build_fold_addr_expr (unshare_expr (ref)));
          src = force_gimple_operand_gsi (gsi, src, true, NULL_TREE, true, GSI_SAME_STMT);
          tree dst = build_fold_addr_expr (tmp);
          gcall *copy = gimple_build_call (svm_aggregate_copy_decl (), 3, dst, src,
                                           build_int_cst (size_type_node, int_size_in_bytes (type)));
          gimple_set_location (copy, gimple_location (call));
          gsi_insert_before (gsi, copy, GSI_SAME_STMT);
          gimple_call_set_arg (call, i, tmp);
          update_stmt (call);
          copied = true;
        }
        if (copied)
          return false;
      }
    }
    if (!is_gimple_assign (stmt))
      {
        tree access_type = TREE_TYPE (ref);
        if (warn_uncovered && is_a<gcall *> (stmt)
            && access_type && !is_gimple_reg_type (access_type)
            && !is_local_stack_decl (base))
          warning_at (gimple_location (stmt), 0,
                      "SVM plugin [C3] leaves aggregate gcall load raw");
        if (emit_site_records && access_type
            && !is_gimple_reg_type (access_type)
            && !is_local_stack_decl (base))
          warning_at (gimple_location (stmt), 0,
                      "SVM plugin [%s] cannot attach a "
                      "per-sub-operation record to an aggregate gcall load",
                      "SVM-SITES-GAP:C3_GCALL");
        return false;
      }

    /* Skip loads from local stack variables (identity-mapped in SVM).  */
    if (is_local_stack_decl (base))
      {
        if (emit_site_records)
          {
            if (DECL_P (base) && !TREE_ADDRESSABLE (base))
              warning_at (
                  gimple_location (stmt), 0,
                  "SVM plugin [%s] leaves "
                  "a non-addressable stack access to source 2/unresolved "
                  "classification",
                  "SVM-SITES-GAP:STACK_NONADDRESSABLE");
            else
              mark_skipped_reference (
                  stmt, ref, static_cast<instrumentation_context *> (data)->gsi,
                  static_cast<instrumentation_context *> (data)->site_markers,
                  SVM_SITE_LOAD, SVM_SERVICE_IDENTITY,
                  SVM_EPOCH_INDEPENDENT, SVM_ORIGIN_SKIP_STACK);
          }
        return false;
      }

    bool bitfield_p = is_bitfield_reference (ref);
    bitfield_access bitfield;
    if (bitfield_p && !get_bitfield_access (ref, &bitfield))
      {
        if (bitfield.reference_shape_mismatch)
          error_at (gimple_location (stmt),
                    "SVM plugin cannot translate this bit-field access shape");
        else
          error_at (gimple_location (stmt),
                    "SVM plugin cannot translate this bit-field load");
        return false;
      }

    tree access_type = TREE_TYPE (ref);
    if (!access_type || !is_gimple_reg_type (access_type))
      {
        if (warn_uncovered)
          warning_at (gimple_location (stmt), 0,
                      (is_direct_global_memory (base)
                       ? "SVM plugin [C1] leaves direct aggregate load raw"
                       : "SVM plugin [C2] leaves aggregate pointer load raw"));
        if (emit_site_records && access_type)
          {
            bool direct_global = is_direct_global_memory (base);
            mark_skipped_reference (
                stmt, ref, static_cast<instrumentation_context *> (data)->gsi,
                static_cast<instrumentation_context *> (data)->site_markers,
                SVM_SITE_LOAD,
                direct_global ? SVM_SERVICE_RAW_PA : SVM_SERVICE_UNKNOWN,
                direct_global ? SVM_EPOCH_RAW_PA_TRANSITION
                              : SVM_EPOCH_INDEPENDENT,
                direct_global ? SVM_ORIGIN_SKIP_AGGREGATE_GLOBAL
                              : SVM_ORIGIN_SKIP_AGGREGATE_POINTER);
          }
        return false;
      }

    HOST_WIDE_INT access_size = (bitfield_p
                                 ? bitfield.storage_size
                                 : int_size_in_bytes (access_type));
    if (access_size <= 0)
      return false;

    instrumentation_context *context
      = static_cast<instrumentation_context *> (data);
    gimple_stmt_iterator *p_gsi = context->gsi;
    if (bitfield_p)
      gimplify_bitfield_offset (&bitfield, p_gsi);
    tree addr = (bitfield_p ? bitfield.storage_addr
                            : build_fold_addr_expr (ref));
    bool volatile_p = (TREE_THIS_VOLATILE (ref)
                       || TYPE_VOLATILE (access_type));
    tree access_ptr_type = qualified_reference_pointer_type (
        bitfield_p ? bitfield.inner : ref,
        bitfield_p ? TREE_TYPE (bitfield.inner) : access_type, bitfield_p);
    location_t loc = gimple_location (stmt);

    tree sv_virt2phys_decl = get_sv_virt2phys_decl ();

    tree access_size_tree = build_int_cst (size_type_node, access_size);

    tree raw_addr_type = TREE_TYPE (addr);
    tree virt_addr_raw_decl = create_tmp_reg (raw_addr_type, "virt_addr_raw");
    tree virt_addr_raw = make_ssa_name (virt_addr_raw_decl);
    gassign *materialize_addr = gimple_build_assign (virt_addr_raw, addr);
    SSA_NAME_DEF_STMT (virt_addr_raw) = materialize_addr;
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (materialize_addr, loc);

    tree virt_addr_decl = create_tmp_reg (const_ptr_type_node, "virt_addr");
    tree virt_addr = make_ssa_name (virt_addr_decl);
    gassign *cast_to_const_ptr = gimple_build_assign (virt_addr,
        fold_convert (const_ptr_type_node, virt_addr_raw));
    SSA_NAME_DEF_STMT (virt_addr) = cast_to_const_ptr;
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (cast_to_const_ptr, loc);

    gcall *sv_virt2phys_call = gimple_build_call (sv_virt2phys_decl, 2,
        virt_addr, access_size_tree);
    /* A bit-field's machine RMW unit may exceed storage_size.  The Q-1
       counters keep this existing size contract unchanged and make no
       assumption about physical adjacency of mapped pages.  */
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (sv_virt2phys_call, loc);

    tree phys_addr_decl = create_tmp_reg (ptr_type_node, "phys_addr");
    tree phys_var_addr = make_ssa_name (phys_addr_decl, sv_virt2phys_call);
    gimple_call_set_lhs (sv_virt2phys_call, phys_var_addr);

    tree phys_base_expr = phys_var_addr;
    tree rebased_addr = NULL_TREE;
    gassign *rebase_phys = NULL;
    if (bitfield_p && !integer_zerop (bitfield.storage_offset))
      {
        tree neg_offset = force_gimple_operand_gsi (
            p_gsi,
            fold_build1 (NEGATE_EXPR, sizetype,
                         unshare_expr (bitfield.storage_offset)),
            true, NULL_TREE, true, GSI_SAME_STMT);
        tree rebased_addr_decl = create_tmp_reg (ptr_type_node,
                                                 "phys_addr_rebased");
        rebased_addr = make_ssa_name (rebased_addr_decl);
        rebase_phys = gimple_build_assign (
            rebased_addr,
            fold_build_pointer_plus (phys_var_addr, neg_offset));
        SSA_NAME_DEF_STMT (rebased_addr) = rebase_phys;
        if (loc != UNKNOWN_LOCATION)
          gimple_set_location (rebase_phys, loc);
        phys_base_expr = rebased_addr;
      }

    tree typed_phys_addr_decl = create_tmp_reg (access_ptr_type, "phys_addr_typed");
    tree typed_phys_addr = make_ssa_name (typed_phys_addr_decl);
    gassign *cast_to_typed = gimple_build_assign (typed_phys_addr,
        fold_convert (access_ptr_type, phys_base_expr));
    SSA_NAME_DEF_STMT (typed_phys_addr) = cast_to_typed;
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (cast_to_typed, loc);

    gasm *site_marker = NULL;
    tree load_pointer = typed_phys_addr;
    const bool te22_eligible = elide_samepage && !volatile_p && !bitfield_p
                               && !TYPE_ATOMIC (access_type)
                               && access_size <= 4096;
    const unsigned int eligible_ordinal
      = te22_eligible ? next_eligible_site_id++ : 0;
    unsigned int xlat_source_id = eligible_ordinal;
    if (emit_site_records)
      load_pointer = build_site_marker (
          typed_phys_addr, access_size, SVM_SITE_LOAD,
          SVM_SERVICE_PLUGIN_TRANSLATED, SVM_EPOCH_INDEPENDENT,
          SVM_ORIGIN_INSTRUMENTED_LOAD, loc, &site_marker,
          context->site_markers, eligible_ordinal, &xlat_source_id);
    if ((xlat_counters || dump_classes) && !xlat_source_id)
      xlat_source_id = 0x80000000u | next_xlat_source_id++;

    tree load_mem_ref = build_simple_mem_ref (load_pointer);
    copy_ref_info (load_mem_ref, ref);
    tree load_ref = load_mem_ref;
    if (bitfield_p)
      load_ref = rebuild_reference (ref, load_ref);
    if (volatile_p)
      TREE_THIS_VOLATILE (load_ref) = 1;

    tree phys_val_decl = create_tmp_reg (TYPE_MAIN_VARIANT (access_type),
                                         "phys_val");
    tree phys_var_val = make_ssa_name (phys_val_decl);
    gassign *load_from_phys = gimple_build_assign (phys_var_val,
        load_ref);
    gimple_set_has_volatile_ops (load_from_phys, volatile_p);
    SSA_NAME_DEF_STMT (phys_var_val) = load_from_phys;
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (load_from_phys, loc);

    // stmtの各オペランドを走査して置き換え
    for (unsigned int i = 0; i < gimple_num_ops (stmt); i++)
    {
      if (gimple_op (stmt, i) == ref)
      {
        gimple_set_op (stmt, i, phys_var_val);
      }
    }

    gsi_insert_before (p_gsi, materialize_addr, GSI_SAME_STMT);
    gsi_insert_before (p_gsi, cast_to_const_ptr, GSI_SAME_STMT);
    gsi_insert_before (p_gsi, sv_virt2phys_call, GSI_SAME_STMT);
    gimple_stmt_iterator virt_call_gsi = gsi_for_stmt (sv_virt2phys_call);
    if (rebase_phys)
      {
        gsi_insert_after (&virt_call_gsi, rebase_phys,
                          GSI_CONTINUE_LINKING);
        gimple_stmt_iterator rebase_gsi = gsi_for_stmt (rebase_phys);
        gsi_insert_after (&rebase_gsi, cast_to_typed, GSI_CONTINUE_LINKING);
      }
    else
      gsi_insert_after (&virt_call_gsi, cast_to_typed, GSI_CONTINUE_LINKING);
    gimple_stmt_iterator cast_gsi = gsi_for_stmt (cast_to_typed);
    if (site_marker)
      {
        gsi_insert_after (&cast_gsi, site_marker, GSI_CONTINUE_LINKING);
        gimple_stmt_iterator marker_gsi = gsi_for_stmt (site_marker);
        gsi_insert_after (&marker_gsi, load_from_phys,
                          GSI_CONTINUE_LINKING);
      }
    else
      gsi_insert_after (&cast_gsi, load_from_phys, GSI_CONTINUE_LINKING);

    update_stmt (materialize_addr);
    update_stmt (cast_to_const_ptr);
    update_stmt (sv_virt2phys_call);
    if (rebase_phys)
      update_stmt (rebase_phys);
    update_stmt (cast_to_typed);
    if (site_marker)
      update_stmt (site_marker);
    update_stmt (load_from_phys);
    update_stmt (stmt);

    if (xlat_counters || dump_classes)
      context->xlat->push_back ({sv_virt2phys_call, addr, loc,
                                 xlat_source_id, eligible_ordinal, 2, 0,
                                 te22_eligible ? 0u
                                               : SVM_XLAT_FLAG_NOT_ELIGIBLE,
                                 false});

    if (te22_eligible)
      {
        if (is_gimple_assign (stmt))
          {
            tree lhs = gimple_assign_lhs (stmt);
            if (lhs && TREE_CODE (lhs) == SSA_NAME)
              (*context->pre_rewrite_load_bases)[lhs] = addr;
          }
        context->sites->safe_push ({sv_virt2phys_call, virt_addr, addr,
                                    access_size, loc, 0,
                                    eligible_ordinal, false});
      }

    return false; /* keep scanning */
  }

  struct addr_base_collection
  {
    auto_vec<tree, 8> *bases;
    bool skip_memory_ref_bases;
  };

  static tree collect_addr_base_r (tree *tp, int *walk_subtrees, void *data)
  {
    if (!tp || !*tp)
      return NULL_TREE;

    tree node = *tp;
    addr_base_collection *collection
      = static_cast<addr_base_collection *> (data);

	/*
	 * The access callbacks leave direct local MEM_REFs on the native stack.
	 * Keep the address embedded in that access native as well. A standalone
	 * &local still follows the ordinary address materialization contract.
	 */
	if (TREE_CODE(node) == MEM_REF && is_local_stack_decl(node)) {
		*walk_subtrees = 0;
		return NULL_TREE;
	}

    /* Interim C6 consistency guard, superseded by F5's page-aware aggregate
       closure.  A folded aggregate copy is emitted as MEM[...] = MEM[...].
       The load/store callbacks deliberately leave both sides raw, so do not
       virtualize only an ADDR_EXPR nested under one of those memory refs.  */
    if (collection->skip_memory_ref_bases
        && (TREE_CODE (node) == MEM_REF || handled_component_p (node)))
      {
        *walk_subtrees = 0;
        return NULL_TREE;
      }

    if (TREE_CODE (node) == ADDR_EXPR)
      {
        collection->bases->safe_push (TREE_OPERAND (node, 0));
        *walk_subtrees = 0;
      }
    return NULL_TREE;
  }

  /* GCC's load/store/address walker only reports a few direct ADDR_EXPR
     shapes.  In particular, an address nested in a conversion or aggregate
     on a single RHS is not delivered to on_addr.  Scan every supported
     operand recursively after that walker has handled its direct matches, so
     no address-of position in the coverage contract can silently remain raw.
     Taking a snapshot of the bases keeps repeated &global occurrences finite
     while on_addr rebuilds their containing operands one at a time.  */
  static void instrument_remaining_addrs (gimple *stmt,
                                          instrumentation_context *context)
  {
    if (gimple_code (stmt) == GIMPLE_ASM)
      return;

    auto_vec<tree, 8> bases;
    tree assignment_type = (is_gimple_assign (stmt)
                            ? TREE_TYPE (gimple_assign_lhs (stmt))
                            : NULL_TREE);
    addr_base_collection collection
      = {&bases, assignment_type && !is_gimple_reg_type (assignment_type)};

    if (is_gimple_assign (stmt))
      {
        for (unsigned int i = 1; i < gimple_num_ops (stmt); ++i)
          {
            tree root = gimple_op (stmt, i);
            if (root)
              walk_tree (&root, collect_addr_base_r, &collection, NULL);
          }
      }
    else if (gimple_code (stmt) == GIMPLE_COND)
      {
        tree lhs = gimple_cond_lhs (stmt);
        tree rhs = gimple_cond_rhs (stmt);
        walk_tree (&lhs, collect_addr_base_r, &collection, NULL);
        walk_tree (&rhs, collect_addr_base_r, &collection, NULL);
      }
    else if (gcall *call = dyn_cast<gcall *> (stmt))
      {
        for (unsigned int i = 0; i < gimple_call_num_args (call); ++i)
          {
            tree arg = gimple_call_arg (call, i);
            if (arg)
              walk_tree (&arg, collect_addr_base_r, &collection, NULL);
          }
      }
    else if (greturn *ret = dyn_cast<greturn *> (stmt))
      {
        tree value = gimple_return_retval (ret);
        if (value)
          walk_tree (&value, collect_addr_base_r, &collection, NULL);
      }

    for (unsigned int i = 0; i < bases.length (); ++i)
      {
        addr_position position;
        tree addr_expr = NULL_TREE;
        if (find_addr_position (stmt, bases[i], &position, &addr_expr))
          on_addr (stmt, bases[i], addr_expr, context);
      }
  }

  static bool on_store (gimple *stmt, tree base, tree ref, void *data)
  {
	/*
	 * A call may write a small aggregate return directly to a memory LHS.
	 * Translate that destination like an assignment store; otherwise an
	 * eight-byte result such as OpenSSL's OSSL_TIME faults in the SVM guest.
	 */
	const bool call_store = gimple_code(stmt) == GIMPLE_CALL &&
		gimple_call_lhs((gcall *)stmt) == ref;
	if (!is_gimple_assign(stmt) && !call_store) {
		tree access_type = TREE_TYPE(ref);
        if (warn_uncovered && is_a<gcall *> (stmt)
            && access_type && !is_gimple_reg_type (access_type)
            && !is_local_stack_decl (base))
          warning_at (gimple_location (stmt), 0,
                      "SVM plugin [C3] leaves aggregate gcall store raw");
        if (emit_site_records && access_type
            && !is_gimple_reg_type (access_type)
            && !is_local_stack_decl (base))
          warning_at (gimple_location (stmt), 0,
                      "SVM plugin [%s] cannot attach a "
                      "per-sub-operation record to an aggregate gcall store",
                      "SVM-SITES-GAP:C3_GCALL");
        return false;
      }

    if (gimple_clobber_p (stmt))
      return false;

    /* Skip stores to local stack variables (identity-mapped in SVM).  */
    if (is_local_stack_decl (base))
      {
        if (emit_site_records)
          {
            if (DECL_P (base) && !TREE_ADDRESSABLE (base))
              warning_at (
                  gimple_location (stmt), 0,
                  "SVM plugin [%s] leaves "
                  "a non-addressable stack access to source 2/unresolved "
                  "classification",
                  "SVM-SITES-GAP:STACK_NONADDRESSABLE");
            else
              mark_skipped_reference (
                  stmt, ref, static_cast<instrumentation_context *> (data)->gsi,
                  static_cast<instrumentation_context *> (data)->site_markers,
                  SVM_SITE_STORE, SVM_SERVICE_IDENTITY,
                  SVM_EPOCH_INDEPENDENT, SVM_ORIGIN_SKIP_STACK);
          }
        return false;
      }

    bool bitfield_p = is_bitfield_reference (ref);
    bitfield_access bitfield;
    if (bitfield_p && !get_bitfield_access (ref, &bitfield))
      {
        if (bitfield.reference_shape_mismatch)
          error_at (gimple_location (stmt),
                    "SVM plugin cannot translate this bit-field access shape");
        else
          error_at (gimple_location (stmt),
                    "SVM plugin cannot translate this bit-field store");
        return false;
      }

    tree access_type = TREE_TYPE (ref);
    /* Empty constructors lower to stores during RTL expansion.  Rebase
       their destination before that happens, just like a scalar store.
       Keep other aggregate shapes on their existing coverage path.  */
	const bool zero_aggregate = is_gimple_assign(stmt) &&
		access_type && AGGREGATE_TYPE_P(access_type)
      && gimple_assign_rhs_code (stmt) == CONSTRUCTOR
      && CONSTRUCTOR_NELTS (gimple_assign_rhs1 (stmt)) == 0
      && int_size_in_bytes (access_type) > 0
      && int_size_in_bytes (access_type) <= 4096;
	const bool small_call_aggregate = call_store && access_type &&
		AGGREGATE_TYPE_P(access_type) &&
		int_size_in_bytes(access_type) > 0 &&
		int_size_in_bytes(access_type) <= 64;
	if (!access_type || (!is_gimple_reg_type(access_type) &&
		!zero_aggregate && !small_call_aggregate)) {
		if (warn_uncovered)
			warning_at(gimple_location(stmt), 0,
                      (is_direct_global_memory (base)
                       ? "SVM plugin [C1] leaves direct aggregate store raw"
                       : "SVM plugin [C2] leaves aggregate pointer store raw"));
        if (emit_site_records && access_type)
          {
            bool direct_global = is_direct_global_memory (base);
            mark_skipped_reference (
                stmt, ref, static_cast<instrumentation_context *> (data)->gsi,
                static_cast<instrumentation_context *> (data)->site_markers,
                SVM_SITE_STORE,
                direct_global ? SVM_SERVICE_RAW_PA : SVM_SERVICE_UNKNOWN,
                direct_global ? SVM_EPOCH_RAW_PA_TRANSITION
                              : SVM_EPOCH_INDEPENDENT,
                direct_global ? SVM_ORIGIN_SKIP_AGGREGATE_GLOBAL
                              : SVM_ORIGIN_SKIP_AGGREGATE_POINTER);
          }
        return false;
      }

    HOST_WIDE_INT access_size = (bitfield_p
                                 ? bitfield.storage_size
                                 : int_size_in_bytes (access_type));
    if (access_size <= 0)
      {
        // Give up on unexpected sizes for now; keep scanning other stmts.
        return false;
      }

    instrumentation_context *context
      = static_cast<instrumentation_context *> (data);
    gimple_stmt_iterator *p_gsi = context->gsi;
    if (bitfield_p)
      gimplify_bitfield_offset (&bitfield, p_gsi);
    tree addr = (bitfield_p ? bitfield.storage_addr
                            : build_fold_addr_expr (ref));
    bool volatile_p = (TREE_THIS_VOLATILE (ref)
                       || TYPE_VOLATILE (access_type));
    tree access_ptr_type = qualified_reference_pointer_type (
        bitfield_p ? bitfield.inner : ref,
        bitfield_p ? TREE_TYPE (bitfield.inner) : access_type, bitfield_p);
    location_t loc = gimple_location (stmt);

    tree sv_virt2phys_decl = get_sv_virt2phys_decl ();

    tree access_size_tree = build_int_cst (size_type_node, access_size);

    tree raw_addr_type = TREE_TYPE (addr);
    tree virt_addr_raw_decl = create_tmp_reg (raw_addr_type, "virt_addr_raw");
    tree virt_addr_raw = make_ssa_name (virt_addr_raw_decl);
    gassign *materialize_addr = gimple_build_assign (virt_addr_raw, addr);
    SSA_NAME_DEF_STMT (virt_addr_raw) = materialize_addr;
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (materialize_addr, loc);

    tree virt_addr_decl = create_tmp_reg (const_ptr_type_node, "virt_addr");
    tree virt_addr = make_ssa_name (virt_addr_decl);
    gassign *cast_to_const_ptr = gimple_build_assign (virt_addr,
        fold_convert (const_ptr_type_node, virt_addr_raw));
    SSA_NAME_DEF_STMT (virt_addr) = cast_to_const_ptr;
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (cast_to_const_ptr, loc);

    gcall *sv_virt2phys_call = gimple_build_call (sv_virt2phys_decl, 2,
        virt_addr, access_size_tree);

    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (sv_virt2phys_call, loc);

    tree phys_addr_decl = create_tmp_reg (ptr_type_node, "phys_addr");
    tree phys_var_addr = make_ssa_name (phys_addr_decl, sv_virt2phys_call);
    gimple_call_set_lhs (sv_virt2phys_call, phys_var_addr);

    tree phys_base_expr = phys_var_addr;
    tree rebased_addr = NULL_TREE;
    gassign *rebase_phys = NULL;
    if (bitfield_p && !integer_zerop (bitfield.storage_offset))
      {
        tree neg_offset = force_gimple_operand_gsi (
            p_gsi,
            fold_build1 (NEGATE_EXPR, sizetype,
                         unshare_expr (bitfield.storage_offset)),
            true, NULL_TREE, true, GSI_SAME_STMT);
        tree rebased_addr_decl = create_tmp_reg (ptr_type_node,
                                                 "phys_addr_rebased");
        rebased_addr = make_ssa_name (rebased_addr_decl);
        rebase_phys = gimple_build_assign (
            rebased_addr,
            fold_build_pointer_plus (phys_var_addr, neg_offset));
        SSA_NAME_DEF_STMT (rebased_addr) = rebase_phys;
        if (loc != UNKNOWN_LOCATION)
          gimple_set_location (rebase_phys, loc);
        phys_base_expr = rebased_addr;
      }

    tree typed_phys_addr_decl = create_tmp_reg (access_ptr_type, "phys_addr_typed");
    tree typed_phys_addr = make_ssa_name (typed_phys_addr_decl);
    gassign *cast_to_typed = gimple_build_assign (typed_phys_addr,
        fold_convert (access_ptr_type, phys_base_expr));
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (cast_to_typed, loc);
    SSA_NAME_DEF_STMT (typed_phys_addr) = cast_to_typed;

    gasm *site_marker = NULL;
    tree store_pointer = typed_phys_addr;
    const bool te22_eligible = elide_samepage && !zero_aggregate
                               && !volatile_p && !bitfield_p
                               && !TYPE_ATOMIC (access_type)
                               && access_size <= 4096;
    const unsigned int eligible_ordinal
      = te22_eligible ? next_eligible_site_id++ : 0;
    unsigned int xlat_source_id = eligible_ordinal;
    if (emit_site_records)
      store_pointer = build_site_marker (
          typed_phys_addr, access_size, SVM_SITE_STORE,
          SVM_SERVICE_PLUGIN_TRANSLATED, SVM_EPOCH_INDEPENDENT,
          SVM_ORIGIN_INSTRUMENTED_STORE, loc, &site_marker,
          context->site_markers, eligible_ordinal, &xlat_source_id);
    if ((xlat_counters || dump_classes) && !xlat_source_id)
      xlat_source_id = 0x80000000u | next_xlat_source_id++;

    tree mem_ref = build_simple_mem_ref (store_pointer);
    copy_ref_info (mem_ref, ref);
    if (bitfield_p)
      mem_ref = rebuild_reference (ref, mem_ref);
    if (volatile_p)
      TREE_THIS_VOLATILE (mem_ref) = 1;
	if (call_store)
		gimple_call_set_lhs((gcall *)stmt, mem_ref);
	else
		gimple_assign_set_lhs(stmt, mem_ref);
    gimple_set_has_volatile_ops (stmt, volatile_p);

    gsi_insert_before (p_gsi, materialize_addr, GSI_SAME_STMT);
    gsi_insert_before (p_gsi, cast_to_const_ptr, GSI_SAME_STMT);
    gsi_insert_before (p_gsi, sv_virt2phys_call, GSI_SAME_STMT);
    if (rebase_phys)
      gsi_insert_before (p_gsi, rebase_phys, GSI_SAME_STMT);
    gsi_insert_before (p_gsi, cast_to_typed, GSI_SAME_STMT);
    if (site_marker)
      gsi_insert_before (p_gsi, site_marker, GSI_SAME_STMT);

    update_stmt (materialize_addr);
    update_stmt (cast_to_const_ptr);
    update_stmt (sv_virt2phys_call);
    if (rebase_phys)
      update_stmt (rebase_phys);
    update_stmt (cast_to_typed);
    if (site_marker)
      update_stmt (site_marker);
    update_stmt (stmt);

    if (xlat_counters || dump_classes)
      context->xlat->push_back ({sv_virt2phys_call, addr, loc,
                                 xlat_source_id, eligible_ordinal, 2, 0,
                                 te22_eligible ? 0u
                                               : SVM_XLAT_FLAG_NOT_ELIGIBLE,
                                 false});

    if (te22_eligible)
      context->sites->safe_push ({sv_virt2phys_call, virt_addr, addr,
                                  access_size, loc, 0,
                                  eligible_ordinal, false});

    return false;
  }

  enum addr_position_kind
  {
    ADDR_POS_ASSIGN,
    ADDR_POS_COND_LHS,
    ADDR_POS_COND_RHS,
    ADDR_POS_CALL_ARG,
    ADDR_POS_RETURN
  };

  struct addr_position
  {
    addr_position_kind kind;
    unsigned int index;
  };

  struct addr_tree_data
  {
    tree base;
    tree replacement;
    bool replaced;
  };

  /* Find an ADDR_EXPR in TP whose addressed object matches BASE.  The
     statement walker sometimes supplies a containing comparison or
     constructor as REF rather than the address expression itself.  */
  static tree find_matching_addr_r (tree *tp, int *walk_subtrees, void *data)
  {
    if (!tp || !*tp)
      return NULL_TREE;

    tree node = *tp;
    addr_tree_data *search = static_cast<addr_tree_data *> (data);
    if (TREE_CODE (node) == ADDR_EXPR)
      {
        *walk_subtrees = 0;
        if (operand_equal_p (TREE_OPERAND (node, 0), search->base,
                             OEP_ADDRESS_OF | OEP_MATCH_SIDE_EFFECTS))
          return node;
      }
    return NULL_TREE;
  }

  static tree find_matching_addr (tree expr, tree base)
  {
    if (!expr)
      return NULL_TREE;

    addr_tree_data search = {base, NULL_TREE, false};
    tree root = expr;
    return walk_tree_without_duplicates (&root, find_matching_addr_r,
                                         &search);
  }

  /* Replace only the first matching address in a private copy of a GIMPLE
     operand.  This is needed for comparison trees passed by the walker as a
     whole, and lets repeated callbacks replace repeated &global operands one
     at a time without mutating a possibly shared tree.  */
  static tree replace_matching_addr_r (tree *tp, int *walk_subtrees,
                                       void *data)
  {
    if (!tp || !*tp)
      return NULL_TREE;

    addr_tree_data *replace = static_cast<addr_tree_data *> (data);
    if (replace->replaced)
      {
        *walk_subtrees = 0;
        return NULL_TREE;
      }

    tree node = *tp;
    if (TREE_CODE (node) == ADDR_EXPR)
      {
        *walk_subtrees = 0;
        if (operand_equal_p (TREE_OPERAND (node, 0), replace->base,
                             OEP_ADDRESS_OF | OEP_MATCH_SIDE_EFFECTS))
          {
            *tp = replace->replacement;
            replace->replaced = true;
          }
      }
    return NULL_TREE;
  }

  static tree get_addr_position_expr (gimple *stmt,
                                      const addr_position &position)
  {
    switch (position.kind)
      {
      case ADDR_POS_ASSIGN:
        return gimple_op (stmt, position.index);
      case ADDR_POS_COND_LHS:
        return gimple_cond_lhs (stmt);
      case ADDR_POS_COND_RHS:
        return gimple_cond_rhs (stmt);
      case ADDR_POS_CALL_ARG:
        return gimple_call_arg (stmt, position.index);
      case ADDR_POS_RETURN:
        return gimple_return_retval (as_a<greturn *> (stmt));
      }
    gcc_unreachable ();
  }

  static void set_addr_position_expr (gimple *stmt,
                                      const addr_position &position,
                                      tree value)
  {
    switch (position.kind)
      {
      case ADDR_POS_ASSIGN:
        gimple_set_op (stmt, position.index, value);
        return;
      case ADDR_POS_COND_LHS:
        gimple_cond_set_lhs (as_a<gcond *> (stmt), value);
        return;
      case ADDR_POS_COND_RHS:
        gimple_cond_set_rhs (as_a<gcond *> (stmt), value);
        return;
      case ADDR_POS_CALL_ARG:
        gimple_call_set_arg (as_a<gcall *> (stmt), position.index, value);
        return;
      case ADDR_POS_RETURN:
        gimple_return_set_retval (as_a<greturn *> (stmt), value);
        return;
      }
    gcc_unreachable ();
  }

  /* Locate the current statement operand containing this delivered
     ADDR_EXPR.  Calls deliberately search arguments only: op[1] is the
     callee and op[2] is the static chain, neither of which may be rewritten.  */
  static bool find_addr_position (gimple *stmt, tree base,
                                  addr_position *position, tree *addr_expr)
  {
    if (is_gimple_assign (stmt))
      {
        for (unsigned int i = 1; i < gimple_num_ops (stmt); ++i)
          if (tree found = find_matching_addr (gimple_op (stmt, i), base))
            {
              *position = {ADDR_POS_ASSIGN, i};
              *addr_expr = found;
              return true;
            }

        /* A late scalar store may have folded &global into the pointer
           operand of its LHS MEM_REF.  This is the only address-of shape on
           an assignment LHS that the pass rewrites.  */
        tree lhs = gimple_assign_lhs (stmt);
        if (lhs && TREE_CODE (lhs) == MEM_REF
            && is_gimple_reg_type (TREE_TYPE (lhs))
            && find_matching_addr (TREE_OPERAND (lhs, 0), base))
          {
            *position = {ADDR_POS_ASSIGN, 0};
            *addr_expr = find_matching_addr (TREE_OPERAND (lhs, 0), base);
            return true;
          }
      }
    else if (gimple_code (stmt) == GIMPLE_COND)
      {
        if (tree found = find_matching_addr (gimple_cond_lhs (stmt), base))
          {
            *position = {ADDR_POS_COND_LHS, 0};
            *addr_expr = found;
            return true;
          }
        if (tree found = find_matching_addr (gimple_cond_rhs (stmt), base))
          {
            *position = {ADDR_POS_COND_RHS, 0};
            *addr_expr = found;
            return true;
          }
      }
    else if (gcall *call = dyn_cast<gcall *> (stmt))
      {
        for (unsigned int i = 0; i < gimple_call_num_args (call); ++i)
          if (tree found = find_matching_addr (gimple_call_arg (call, i),
                                                base))
            {
              *position = {ADDR_POS_CALL_ARG, i};
              *addr_expr = found;
              return true;
            }
      }
    else if (greturn *ret = dyn_cast<greturn *> (stmt))
      {
        if (tree found = find_matching_addr (gimple_return_retval (ret), base))
          {
            *position = {ADDR_POS_RETURN, 0};
            *addr_expr = found;
            return true;
          }
      }

    return false;
  }

  static bool replace_addr_position (gimple *stmt,
                                     const addr_position &position,
                                     tree base, tree replacement)
  {
    tree current = get_addr_position_expr (stmt, position);
    if (!current)
      return false;

    if (TREE_CODE (current) == ADDR_EXPR
        && operand_equal_p (TREE_OPERAND (current, 0), base,
                            OEP_ADDRESS_OF | OEP_MATCH_SIDE_EFFECTS))
      {
        set_addr_position_expr (stmt, position, replacement);
        return true;
      }

    tree rebuilt = unshare_expr (current);
    addr_tree_data replace = {base, replacement, false};
    walk_tree (&rebuilt, replace_matching_addr_r, &replace, NULL);
    if (!replace.replaced)
      return false;

    set_addr_position_expr (stmt, position, rebuilt);
    return true;
  }

  static tree build_va_conversion (tree addr_expr, location_t loc,
                                   gimple_seq *seq, bool optimized,
                                   instrumentation_context *context)
  {
    /* An address of MEM[&object + offset] can retain the whole object's
       type.  In the optimized instance use MIN(original on_addr size request,
       remaining extent), so an interior array address cannot overrun the
       object and a small field within a large object is never widened.
       An exact one-past address instead queries PA-1 with size 1, then adds 1.
       Keep the referenced-type fallback for indirect/dynamic addresses. */
    tree addr_operand = TREE_OPERAND (addr_expr, 0);
    tree pointed_type = TREE_TYPE (addr_operand);
    HOST_WIDE_INT access_size = int_size_in_bytes (pointed_type);
    if (access_size <= 0)
      access_size = 1; /* fallback: at least 1 byte */
    bool past_end = false;
    if (optimized)
      {
        poly_int64 offset;
        tree object = get_addr_base_and_unit_offset (addr_operand, &offset);
        /* MEM_REF can expose another component expression under its ADDR_EXPR.
           Peel that too, retaining the cumulative offset into the declaration. */
        while (object && handled_component_p (object))
          {
            poly_int64 part;
            tree outer = get_addr_base_and_unit_offset (object, &part);
            if (!outer || outer == object)
              break;
            offset += part;
            object = outer;
          }
        HOST_WIDE_INT byte_offset;
        if (object && DECL_P (object) && offset.is_constant (&byte_offset))
          {
            HOST_WIDE_INT object_size = int_size_in_bytes (TREE_TYPE (object));
            if (object_size > 0 && byte_offset >= 0 && byte_offset <= object_size)
              {
                past_end = byte_offset == object_size;
                access_size = past_end ? 1 : MIN (access_size,
                                                object_size - byte_offset);
              }
          }
      }

    /* The original stmt is:  LHS = ADDR_EXPR<ref>  (e.g. &s.field)
       We transform it to:
         pa_raw   = ADDR_EXPR<ref>;     // full addr including subobject offset
         pa_const = (const void *) pa_raw;
         va_raw   = sv_phys2virt (pa_const, sizeof(*ref));
         va_typed = (addr_type) va_raw;
       Then replace the ADDR_EXPR in the stmt RHS with va_typed.  */

    tree result_type = TREE_TYPE (addr_expr);

    tree sv_phys2virt_decl = get_sv_phys2virt_decl ();
    tree access_size_tree = build_int_cst (size_type_node, access_size);

    /* Step 1: Materialize the physical address into a temp.
       Use addr_expr (e.g. &s.field) instead of build_fold_addr_expr(base)
       so that subobject offsets are preserved.  */
    tree addr = addr_expr;
    tree raw_addr_type = TREE_TYPE (addr);
    tree pa_raw_decl = create_tmp_reg (raw_addr_type, "pa_raw");
    tree pa_raw = make_ssa_name (pa_raw_decl);
    gassign *materialize_addr = gimple_build_assign (pa_raw, addr);
    SSA_NAME_DEF_STMT (pa_raw) = materialize_addr;
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (materialize_addr, loc);

    gimple_seq_add_stmt (seq, materialize_addr);
    tree query_addr = pa_raw;
    if (past_end)
      {
        /* The stack fast path accepts size 0, but PR_SVM_PHYS2VIRT's
           revmap fallback clamps 0 to 1.  Query the last in-object byte
           with size 1, then restore the endpoint in VA space below. */
        query_addr = make_ssa_name (raw_addr_type);
        gassign *last_byte = gimple_build_assign (
            query_addr, POINTER_PLUS_EXPR, pa_raw,
            build_int_cst (sizetype, -1));
        gimple_set_location (last_byte, loc);
        gimple_seq_add_stmt (seq, last_byte);
      }

    /* Step 2: Cast to const void *.  */
    tree pa_const_decl = create_tmp_reg (const_ptr_type_node, "pa_const");
    tree pa_const = make_ssa_name (pa_const_decl);
    gassign *cast_to_const = gimple_build_assign (pa_const,
        fold_convert (const_ptr_type_node, query_addr));
    SSA_NAME_DEF_STMT (pa_const) = cast_to_const;
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (cast_to_const, loc);

    /* Step 3: Call sv_phys2virt (pa_const, size).  */
    gcall *phys2virt_call = gimple_build_call (sv_phys2virt_decl, 2,
        pa_const, access_size_tree);
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (phys2virt_call, loc);
    if (xlat_counters || dump_classes)
      context->xlat->push_back ({
          phys2virt_call, addr_operand, loc,
          0x80000000u | next_xlat_source_id++, 0, SVM_XLAT_XSC_O,
          0, SVM_XLAT_FLAG_NOT_ELIGIBLE, true});

    tree va_raw_decl = create_tmp_reg (ptr_type_node, "va_raw");
    tree va_raw = make_ssa_name (va_raw_decl, phys2virt_call);
    gimple_call_set_lhs (phys2virt_call, va_raw);

    gimple_seq_add_stmt (seq, cast_to_const);
    gimple_seq_add_stmt (seq, phys2virt_call);
    tree va_result = va_raw;
    if (past_end)
      {
        va_result = make_ssa_name (ptr_type_node);
        gassign *endpoint = gimple_build_assign (
            va_result, POINTER_PLUS_EXPR, va_raw,
            build_int_cst (sizetype, 1));
        gimple_set_location (endpoint, loc);
        gimple_seq_add_stmt (seq, endpoint);
      }

    /* Step 4: Cast result to the type of the address operand being replaced.  */
    tree va_typed_decl = create_tmp_reg (result_type, "va_typed");
    tree va_typed = make_ssa_name (va_typed_decl);
    gassign *cast_to_typed = gimple_build_assign (va_typed,
        fold_convert (result_type, va_result));
    SSA_NAME_DEF_STMT (va_typed) = cast_to_typed;
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (cast_to_typed, loc);

    gimple_seq_add_stmt (seq, cast_to_typed);
    return va_typed;
  }

  static bool on_addr (gimple *stmt, tree base, tree ref, void *data)
  {
    /* Coverage contract: GIMPLE_ASM operands deliberately remain raw because
       rewriting them triggers the hard-register RTL-expand ICE class; kernel
       uaccess accepts raw addresses.  Static initializers (static T *p = &g)
       also remain raw link-time PAs because they never enter GIMPLE.  If a
       workload exposes identity failure for that known limit, reopen T-p53b
       and canonicalize both comparison operands through sv_virt2phys.  */

    /* Skip code addresses: function pointers, labels, and string literals
       must remain as physical addresses.  */
    enum tree_code base_code = TREE_CODE (base);
    if (base_code == FUNCTION_DECL
        || base_code == LABEL_DECL
        || base_code == STRING_CST)
      return false;

    /* Never rewrite inline-asm operands.  Besides being part of the raw
       address coverage contract above, this avoids the recorded GCC ICE
       class for hard-register-constrained syscall operands.  */
    if (gimple_code (stmt) == GIMPLE_ASM)
      return false;

    /* Skip if the LHS is a hard register variable (register int x __asm__("r7")).
       Hard-register destinations cannot robustly consume plugin-rewritten
       values and cause the RTL expander to ICE.  */
    if (is_gimple_assign (stmt))
      {
        tree lhs_check = gimple_assign_lhs (stmt);
        if (lhs_check && VAR_P (lhs_check) && DECL_HARD_REGISTER (lhs_check))
          return false;
      }

    /* A nested-function call carries a compiler-generated static-chain
       address outside its ordinary argument vector.  It is an ABI frame
       link rather than a source address materialization, and the existing
       statement-position machinery deliberately has no replacement slot
       for it.  Match the callback's ADDR_EXPR occurrence by identity: the
       static-chain and an ordinary source argument can share a frame base,
       but only the chain occurrence itself is excluded.  A base-wide match
       would incorrectly leave e.g. nested (&captured) as a raw PA.  */
    if (gcall *call = dyn_cast<gcall *> (stmt))
      {
        if (tree chain = gimple_call_chain (call))
          if (ref == chain)
            return false;

        /* GCC's RTL expander consumes these local addresses as compiler/ABI
           operands, not as ordinary C pointers.  Virtualizing them breaks
           varargs, non-local control flow, stack restore, exception setup,
           and atomic expansion.  Globals retain the existing instrumentation
           contract; this exclusion is deliberately local-only.  */
        if (is_local_stack_decl (base))
          {
            if (gimple_call_internal_p (call)
                && gimple_call_internal_fn (call) == IFN_VA_ARG)
              return false;

            tree callee = gimple_call_fndecl (call);
            if (callee && DECL_NAME (callee))
              {
                const char *name = IDENTIFIER_POINTER (DECL_NAME (callee));
                const char *stem = name;
                if (std::strncmp (stem, "__builtin_", 10) == 0)
                  stem += 10;
                if (std::strcmp (stem, "va_start") == 0
                    || std::strcmp (stem, "va_end") == 0
                    || std::strcmp (stem, "va_copy") == 0
                    || std::strcmp (stem, "stack_save") == 0
                    || std::strcmp (stem, "stack_restore") == 0
                    || std::strstr (stem, "setjmp")
                    || std::strstr (stem, "longjmp")
                    || std::strstr (stem, "nonlocal_goto")
                    || std::strncmp (stem, "eh_", 3) == 0
                    || std::strncmp (stem, "unwind_", 7) == 0
                    || std::strncmp (stem, "cxa_", 4) == 0
                    || std::strncmp (name, "__atomic_", 9) == 0
                    || std::strncmp (name, "__sync_", 7) == 0)
                  return false;
              }
          }
      }

    /* Some callbacks describe addressability (for example a call return
       slot) without delivering an ADDR_EXPR.  They are not address-of
       materializations and therefore are outside this fail-safe.  */
    if (!find_matching_addr (ref, base))
      return false;

    addr_position position;
    tree addr_expr = NULL_TREE;
    if (!find_addr_position (stmt, base, &position, &addr_expr))
      {
        error_at (gimple_location (stmt),
                  "SVM plugin cannot virtualize this address-of position");
        return false;
      }

    instrumentation_context *context
      = static_cast<instrumentation_context *> (data);
    gimple_seq seq = NULL;
    tree va_typed = build_va_conversion (addr_expr, gimple_location (stmt),
                                         &seq, context->optimized, context);

    if (!replace_addr_position (stmt, position, base, va_typed))
      {
        error_at (gimple_location (stmt),
                  "SVM plugin cannot virtualize this address-of position");
        return false;
      }

    /* Insert before the current statement without revisiting PA inputs. */
    if (context->optimized)
      gsi_insert_seq_before (context->gsi, seq, GSI_SAME_STMT);
    else
      {
        /* Preserve the early instance's original insertion/update order. */
        auto_vec<gimple *, 4> inserted;
        for (gimple_stmt_iterator si = gsi_start (seq); !gsi_end_p (si);
             gsi_next (&si))
          inserted.safe_push (gsi_stmt (si));
        for (unsigned int i = 0; i < inserted.length (); ++i)
          gsi_insert_before (context->gsi, inserted[i], GSI_SAME_STMT);
        for (unsigned int i = 0; i < inserted.length (); ++i)
          update_stmt (inserted[i]);
      }
    update_stmt (stmt);

    return false; /* keep scanning */
  }

  static void instrument_phi_addr_args (basic_block bb,
                                        instrumentation_context *context)
  {
    /* Every pointer-typed value outside an access rewrite is a VA; PAs
       exist only as the access operand, subject to the documented code,
       string, asm, static-initializer and compiler/ABI exclusions.
       At -O2 CCP can move &local directly into a PHI and delete its
       defining assignment. Normalize that root on the incoming edge. */
    struct phi_conversion { edge incoming; tree address; tree value; };
    auto_vec<phi_conversion, 8> converted;
    for (gphi_iterator gsi = gsi_start_phis (bb); !gsi_end_p (gsi);
         gsi_next (&gsi))
      {
        gphi *phi = gsi.phi ();
        if (virtual_operand_p (gimple_phi_result (phi)))
          continue;
        for (unsigned int i = 0; i < gimple_phi_num_args (phi); ++i)
          {
            tree original = gimple_phi_arg_def (phi, i);
            tree op = original;
            STRIP_NOPS (op);
            if (TREE_CODE (op) != ADDR_EXPR)
              continue;
            tree base = get_base_address (TREE_OPERAND (op, 0));
            if (!base || TREE_CODE (base) == FUNCTION_DECL
                || TREE_CODE (base) == LABEL_DECL
                || TREE_CODE (base) == STRING_CST
                || (VAR_P (base) && DECL_HARD_REGISTER (base)))
              continue;
            edge incoming = gimple_phi_arg_edge (phi, i);
            location_t loc = gimple_phi_arg_location (phi, i);
            if (incoming->flags & (EDGE_ABNORMAL | EDGE_EH))
              {
                if (warn_uncovered)
                  warning_at (loc, 0,
                              "SVM plugin leaves address PHI on abnormal/EH edge raw");
                continue;
              }
            tree value = NULL_TREE;
            for (unsigned int j = 0; j < converted.length (); ++j)
              if (converted[j].incoming == incoming
                  && operand_equal_p (converted[j].address, original, 0))
                {
                  value = converted[j].value;
                  break;
                }
            if (!value)
              {
                gimple_seq seq = NULL;
                value = build_va_conversion (op, loc, &seq, context->optimized,
                                             context);
                if (!useless_type_conversion_p (TREE_TYPE (original),
                                                TREE_TYPE (value)))
                  {
                    tree typed = make_ssa_name (TREE_TYPE (original));
                    gassign *cast = gimple_build_assign (
                        typed, fold_convert (TREE_TYPE (original), value));
                    gimple_set_location (cast, loc);
                    gimple_seq_add_stmt (&seq, cast);
                    value = typed;
                  }
                gsi_insert_seq_on_edge (incoming, seq);
                converted.safe_push ({incoming, original, value});
              }
            SET_PHI_ARG_DEF (phi, i, value);
            gimple_phi_arg_set_location (phi, i, loc);
          }
      }
  }

  /* At the late optimized slot, GCC can fold &global into the pointer
     operand of a scalar MEM_REF.  Translate that address before the
     load/store callback replaces the enclosing MEM_REF, otherwise the
     address-direction conversion is lost with the old reference.  */
  static void instrument_folded_mem_ref_addrs (
      gimple *stmt, instrumentation_context *context)
  {
    if (!is_gimple_assign (stmt))
      return;

    auto_vec<tree, 2> bases;
    for (unsigned int i = 0; i < gimple_num_ops (stmt); ++i)
      {
        tree ref = gimple_op (stmt, i);
        if (!ref || TREE_CODE (ref) != MEM_REF
            || !is_gimple_reg_type (TREE_TYPE (ref)))
          continue;

        tree pointer = TREE_OPERAND (ref, 0);
        /* Must match addr_base_collection::bases (auto_vec<tree, 8> *).  */
        auto_vec<tree, 8> pointer_bases;
        addr_base_collection collection = {&pointer_bases, false};
        walk_tree (&pointer, collect_addr_base_r, &collection, NULL);
        for (unsigned int j = 0; j < pointer_bases.length (); ++j)
          if (VAR_P (pointer_bases[j]) && is_global_var (pointer_bases[j]))
            bases.safe_push (pointer_bases[j]);
      }

    for (unsigned int i = 0; i < bases.length (); ++i)
      on_addr (stmt, bases[i], build_fold_addr_expr (bases[i]), context);
  }

  static void
  set_stmt_location (gimple *stmt, location_t loc)
  {
    if (loc != UNKNOWN_LOCATION)
      gimple_set_location (stmt, loc);
  }

  static void
  append_te22_asm_record (gasm *stmt)
  {
    const char *original = gimple_asm_string (stmt);
    std::string user;
    user = ".Lsvm_te22_asm_start_%=:\n";
    if (gimple_asm_input_p (stmt))
      {
        for (const char *p = original; *p; ++p)
          {
            if (*p == '%')
              user += '%';
            user += *p;
          }
        gimple_asm_set_input (stmt, false);
      }
    else
      user += original;
    user += "\n";
    user += te22_record_text (1, true);
    stmt->string = ggc_strdup (user.c_str ());
    update_stmt (stmt);
  }

  static void
  append_stmt (basic_block bb, gimple *stmt)
  {
    gimple_stmt_iterator gsi = gsi_after_labels (bb);
    while (!gsi_end_p (gsi))
      gsi_next (&gsi);
    gsi_insert_before (&gsi, stmt, GSI_SAME_STMT);
    update_stmt (stmt);
  }

  /* Only conversions that preserve every address bit may share an exact-VA
     identity.  GCC's gimple_assign_cast_p also includes floating and
     narrowing conversions and therefore cannot be used for this purpose. */
  static bool
  value_preserving_conversion_p (gassign *assign)
  {
    enum tree_code code = gimple_assign_rhs_code (assign);
    tree lhs = gimple_assign_lhs (assign);
    tree rhs = gimple_assign_rhs1 (assign);
    if (!lhs || !rhs) return false;
    tree lhs_type = TREE_TYPE (lhs);
    tree rhs_type = TREE_TYPE (rhs);
    if (code == NOP_EXPR || code == CONVERT_EXPR)
      return (POINTER_TYPE_P (lhs_type) || INTEGRAL_TYPE_P (lhs_type))
             && (POINTER_TYPE_P (rhs_type) || INTEGRAL_TYPE_P (rhs_type))
             && TYPE_PRECISION (lhs_type) == TYPE_PRECISION (rhs_type);
    if (code == VIEW_CONVERT_EXPR)
      return TYPE_SIZE (lhs_type) && TYPE_SIZE (rhs_type)
             && tree_int_cst_equal (TYPE_SIZE (lhs_type), TYPE_SIZE (rhs_type));
    return false;
  }

  /* Classify the late-GIMPLE value that existed before the access rewrite.
     Copies, value-preserving conversions and constant arithmetic retain
     roots; loads chase their pre-rewrite address class.  Returning NULL is
     deliberately fail-safe. */
  static inline std::map<tree, tree> class_root_memo;

  static tree
  class_root (tree value, hash_set<tree> *visiting,
              const std::map<tree, tree> *pre_rewrite_load_bases)
  {
    if (!value) return NULL_TREE;
    if (++class_walk_steps > class_walk_step_limit) return NULL_TREE;
    if (TREE_CODE (value) == ADDR_EXPR)
      {
        tree base = get_base_address (TREE_OPERAND (value, 0));
        if (base && TREE_CODE (base) == MEM_REF)
          return class_root (TREE_OPERAND (base, 0), visiting,
                             pre_rewrite_load_bases);
        return base;
      }
    if (TREE_CODE (value) != SSA_NAME)
      return NULL_TREE;
    {
      auto saved = pre_rewrite_load_bases->find (value);
      if (saved != pre_rewrite_load_bases->end ())
        return class_root (saved->second, visiting, pre_rewrite_load_bases);
    }
    if (SSA_NAME_IS_DEFAULT_DEF (value))
      return TREE_CODE (SSA_NAME_VAR (value)) == PARM_DECL ? value : NULL_TREE;
    if (visiting->contains (value)) { ++class_walk_cuts; return value; }
    if (!class_walk_cuts)
      {
        auto memo = class_root_memo.find (value);
        if (memo != class_root_memo.end ()) return memo->second;
      }
    unsigned int cuts = class_walk_cuts;
    visiting->add (value);
    gimple *def = SSA_NAME_DEF_STMT (value);
    tree root = NULL_TREE;
    if (gphi *phi = dyn_cast<gphi *> (def))
      {
        for (unsigned int i = 0; i < gimple_phi_num_args (phi); ++i)
          {
            tree arg = gimple_phi_arg_def (phi, i);
            /* A returns-twice abnormal edge can contribute the undefined
               default definition of a local that was never initialized on
               that path.  It cannot be a legitimately consumed pointer;
               omit it from the PHI class union (D-81).  Parameter default
               definitions remain real roots.  */
            if (TREE_CODE (arg) == SSA_NAME
                && SSA_NAME_IS_DEFAULT_DEF (arg)
                && TREE_CODE (SSA_NAME_VAR (arg)) != PARM_DECL)
              continue;
            tree r = class_root (arg, visiting, pre_rewrite_load_bases);
            if (!r) { root = NULL_TREE; break; }
            if (!root)
              root = r;
            else
              {
                unsigned int root_key
                  = TREE_CODE (root) == SSA_NAME
                    ? SSA_NAME_VERSION (root) : DECL_UID (root);
                unsigned int arg_key
                  = TREE_CODE (r) == SSA_NAME
                    ? SSA_NAME_VERSION (r) : DECL_UID (r);
                if (root_key != arg_key)
                  {
                    root = value; /* distinct inputs: class born at PHI */
                    break;
                  }
              }
          }
      }
    else if (gassign *a = dyn_cast<gassign *> (def))
      {
        enum tree_code code = gimple_assign_rhs_code (a);
        if (gimple_assign_single_p (a)
            || value_preserving_conversion_p (a)
            || code == POINTER_PLUS_EXPR || code == PLUS_EXPR
            || code == MINUS_EXPR || code == BIT_AND_EXPR)
          root = class_root (gimple_assign_rhs1 (a), visiting,
                             pre_rewrite_load_bases);
        if (!root && gimple_assign_load_p (a))
          {
            tree rhs = gimple_assign_rhs1 (a);
            tree base = get_base_address (rhs);
            if (base && TREE_CODE (base) == MEM_REF)
              root = class_root (TREE_OPERAND (base, 0), visiting,
                                 pre_rewrite_load_bases);
            if (!root) root = value; /* load-new-base */
          }
      }
    else if (is_gimple_call (def))
      {
        gcall *call = as_a<gcall *> (def);
        /* A previously instrumented load reaches its address through the
           translator result.  Chase back to that call's VA argument so
           discovery is closed over the original pointer-load graph. */
        if (gimple_call_fndecl (call) == get_sv_virt2phys_decl ())
          root = class_root (gimple_call_arg (call, 0), visiting,
                             pre_rewrite_load_bases);
        else
          root = value;
      }
    visiting->remove (value);
    if (cuts == class_walk_cuts && class_walk_steps <= class_walk_step_limit)
      class_root_memo[value] = root;
    return root;
  }

  static tree
  bounded_class_root (tree seed,
                      const std::map<tree, tree> *pre_rewrite_load_bases)
  {
    hash_set<tree> visiting;
    class_walk_steps = 0;
    class_walk_cuts = 0;
    class_root_memo.clear ();
    tree root = class_root (seed, &visiting, pre_rewrite_load_bases);
    if (class_walk_steps > class_walk_step_limit)
      {
        if (dump_classes && dump_file)
          fprintf (dump_file, "TE22 walk-budget function=%s\n",
                   te22_function_name ());
        return NULL_TREE;
      }
    return root;
  }

  static void
  discover_classes (auto_vec<translation_site, 16> &sites,
                    auto_vec<class_info, 8> *classes,
                    const std::map<tree, tree> *pre_rewrite_load_bases)
  {
    std::map<unsigned int, unsigned int> by_key;
    for (unsigned int i = 0; i < sites.length (); ++i)
      {
        /* CLASS_SEED is the address expression captured before this access
           was rewritten through the marker-defined PA.  Discovery must see
           the original load graph: in particular p=*p repeated in one page
           remains one pointer-chase class.  */
        tree root = bounded_class_root (sites[i].class_seed,
                                        pre_rewrite_load_bases);
        if (!root) { sites[i].declined = true; continue; }
        unsigned int key = TREE_CODE (root) == SSA_NAME
                           ? SSA_NAME_VERSION (root) : DECL_UID (root);
        auto found = by_key.find (key);
        unsigned int n;
        if (found == by_key.end ())
          {
            n = classes->length ();
            by_key[key] = n;
            classes->safe_push ({root, n + 1, 0, 0, key, false});
          }
        else n = found->second;
        sites[i].class_id = (*classes)[n].id;
        (*classes)[n].accesses++;
        basic_block bb = gimple_bb (sites[i].call);
        unsigned int depth = bb && bb->loop_father
                             ? loop_depth (bb->loop_father) : 0;
        if (depth > (*classes)[n].max_loop_depth)
          (*classes)[n].max_loop_depth = depth;
      }
    for (unsigned int pick = 0; pick < te22_elide_budget; ++pick)
      {
        int best = -1;
        for (unsigned int i = 0; i < classes->length (); ++i)
          if (!(*classes)[i].selected
              && (best < 0
                  || (*classes)[i].accesses > (*classes)[best].accesses
                  || ((*classes)[i].accesses == (*classes)[best].accesses
                      && ((*classes)[i].max_loop_depth > (*classes)[best].max_loop_depth
                          || ((*classes)[i].max_loop_depth == (*classes)[best].max_loop_depth
                              && (*classes)[i].first_version < (*classes)[best].first_version)))))
            best = i;
        if (best >= 0) (*classes)[best].selected = true;
      }
    for (unsigned int i = 0; i < sites.length (); ++i)
      if (sites[i].class_id)
        for (unsigned int n = 0; n < classes->length (); ++n)
          if ((*classes)[n].id == sites[i].class_id && !(*classes)[n].selected)
            sites[i].declined = true;

    /* Canonical identity is bound to the compiled object variant and uses the
       eligible-candidate ordinal recorded in .svm_sites.  Source locations
       are deliberately absent: an inlined header access belongs to the
       compile-source/object identity, not to the header pathname. */
    for (unsigned int i = 0; i < sites.length (); ++i)
      {
        /* GCC's dump base follows the input source, rather than necessarily
           the output spelling (uClibc also emits .os and .oS).  Define the
           canonical object name from that same compile-source identity so
           the plugin and the hash-bound adapter share one stable key. */
        std::string object_name = main_input_filename
                                  ? main_input_filename : "<unknown>";
        size_t directory = object_name.rfind ('/');
        if (directory != std::string::npos)
          object_name.erase (0, directory + 1);
        size_t suffix = object_name.rfind ('.');
        if (suffix != std::string::npos) object_name.replace (suffix, std::string::npos, ".o");
        char key[4096];
        std::snprintf (key, sizeof key,
                       "src=%s obj=%s function=%s digest=%s site=%u",
                       main_input_filename ? main_input_filename : "<unknown>",
                       object_name.c_str (),
                       te22_function_name (), te22_variant_digest.c_str (),
                       sites[i].eligible_ordinal);
        if (dump_classes && dump_file)
          fprintf (dump_file, "TE22 identity %s\n", key);
        if (te22_decline_rows.find (key) != te22_decline_rows.end ())
          {
            sites[i].declined = true;
            if (dump_classes && dump_file)
              fprintf (dump_file, "TE22 decline %s\n", key);
          }
      }
    if (dump_classes && dump_file)
      for (unsigned int i = 0; i < classes->length (); ++i)
        fprintf (dump_file, "TE22 class=%u accesses=%u depth=%u root=%u selected=%u\n",
                 (*classes)[i].id, (*classes)[i].accesses,
                 (*classes)[i].max_loop_depth, (*classes)[i].first_version,
                 (*classes)[i].selected);
  }

  /* Insert a definition of the cache web rooted at OLD_NAME.  The new
     definition is registered with incremental SSA so update_ssa can add the
     join and loop PHIs without ever materializing the cache in memory.  */
  static void
  register_state_def (const samepage_state &state, tree old_name,
                      gassign *stmt)
  {
    state.pending_defs->safe_push ({old_name, stmt});
  }

  static gassign *
  build_state_assign (tree old_name, tree value, location_t loc)
  {
    gassign *stmt = gimple_build_assign (old_name, value);
    set_stmt_location (stmt, loc);
    return stmt;
  }

  static void
  insert_reset_after (gimple *anchor, const samepage_state &state,
                      location_t loc)
  {
    if (stmt_ends_bb_p (anchor))
      {
        basic_block bb = gimple_bb (anchor);
        const int abnormal_flags = (EDGE_ABNORMAL | EDGE_EH
                                    | EDGE_ABNORMAL_CALL | EDGE_FAKE);
        bool returns_twice = is_gimple_call (anchor)
                             && (gimple_call_flags (anchor)
                                 & ECF_RETURNS_TWICE);
        bool has_abnormal_successor = false;
        edge scan_e; edge_iterator scan_ei;
        FOR_EACH_EDGE (scan_e, scan_ei, bb->succs)
          if (scan_e->flags & abnormal_flags)
            has_abnormal_successor = true;
        edge e; edge_iterator ei;
        FOR_EACH_EDGE (e, ei, bb->succs)
          {
            if (returns_twice || has_abnormal_successor
                || (e->flags & abnormal_flags))
              {
                /* D-67: these edges cannot carry queued GIMPLE.  Reset the
                   whole destination conservatively, including other incoming
                   paths, instead of asking edge insertion to invent a block. */
                if (e->dest != EXIT_BLOCK_PTR_FOR_FN (cfun))
                  insert_reset_at_start (e->dest, state);
                continue;
              }
            gcc_checking_assert (!(e->flags & abnormal_flags));
            gassign *page = build_state_assign (state.page_default,
                                                state.invalid_page, loc);
            gassign *delta = build_state_assign (
                state.delta_default, build_zero_cst (size_type_node), loc);
            gsi_insert_on_edge (e, page);
            gsi_insert_on_edge (e, delta);
            register_state_def (state, state.page_default, page);
            register_state_def (state, state.delta_default, delta);
          }
        return;
      }
    gimple_stmt_iterator gsi = gsi_for_stmt (anchor);
    gassign *page = build_state_assign (state.page_default,
                                        state.invalid_page, loc);
    gsi_insert_after (&gsi, page, GSI_NEW_STMT);
    register_state_def (state, state.page_default, page);

    gassign *delta = build_state_assign (state.delta_default,
                                         build_zero_cst (size_type_node), loc);
    gsi_insert_after (&gsi, delta, GSI_NEW_STMT);
    register_state_def (state, state.delta_default, delta);
  }

  static void
  insert_reset_at_start (basic_block bb, const samepage_state &state)
  {
    gimple_stmt_iterator gsi = gsi_after_labels (bb);
    /* Debug statements may precede the first executable statement.  Do not
       mistake them for a place where cache initialisation can be inserted:
       GCC requires a returns-twice call to remain the first executable
       statement in its block.  The reset belongs to its continuation. */
    gimple_stmt_iterator first_real = gsi;
    while (!gsi_end_p (first_real) && is_gimple_debug (gsi_stmt (first_real)))
      gsi_next (&first_real);
    if (!gsi_end_p (first_real) && is_gimple_call (gsi_stmt (first_real))
        && (gimple_call_flags (gsi_stmt (first_real)) & ECF_RETURNS_TWICE))
      {
        insert_reset_after (gsi_stmt (first_real), state,
                            gimple_location (gsi_stmt (first_real)));
        return;
      }
    gassign *page = build_state_assign (state.page_default,
                                        state.invalid_page,
                                        UNKNOWN_LOCATION);
    gsi_insert_before (&gsi, page, GSI_SAME_STMT);
    register_state_def (state, state.page_default, page);

    gassign *delta = build_state_assign (state.delta_default,
                                         build_zero_cst (size_type_node),
                                         UNKNOWN_LOCATION);
    gsi_insert_before (&gsi, delta, GSI_SAME_STMT);
    register_state_def (state, state.delta_default, delta);
  }

  static bool
  direct_fork_call_p (gcall *call)
  {
    tree decl = gimple_call_fndecl (call);
    if (!decl || !DECL_NAME (decl))
      return false;

    const char *name = IDENTIFIER_POINTER (DECL_NAME (decl));
    return std::strcmp (name, "fork") == 0
           || std::strcmp (name, "vfork") == 0
           || std::strcmp (name, "__fork") == 0
           || std::strcmp (name, "__libc_fork") == 0;
  }

  static bool
  deny_call_name (const char *name)
  {
    static const char *const deny[] = {
      "mmap", "munmap", "mremap", "brk", "sbrk", "malloc", "free",
      "realloc", "calloc", "posix_memalign", "aligned_alloc", "execve",
      "fork", "vfork", "clone", "syscall", "sigaltstack", "dlopen", "dlclose"
    };
    if (!name) return true;
    for (const char *item : deny)
      if (std::strcmp (name, item) == 0) return true;
    return false;
  }

  static bool
  reset_call_p (gcall *call)
  {
    tree decl = gimple_call_fndecl (call);
    if (decl == get_sv_virt2phys_decl ()) return false;
    const char *name = decl && DECL_NAME (decl)
                       ? IDENTIFIER_POINTER (DECL_NAME (decl)) : NULL;
    if (deny_call_name (name)) return true;
    if (te22_reset_known_only) return false;
    return !name || te22_leaf_symbols.find (name) == te22_leaf_symbols.end ();
  }

  static tree
  build_ssa_assign (basic_block bb, tree type, const char *name,
                    enum tree_code code, tree rhs1, tree rhs2,
                    location_t loc)
  {
    tree decl = create_tmp_reg (type, name);
    tree lhs = make_ssa_name (decl);
    gassign *stmt = rhs2 ? gimple_build_assign (lhs, code, rhs1, rhs2)
                         : gimple_build_assign (lhs, code, rhs1);
    SSA_NAME_DEF_STMT (lhs) = stmt;
    set_stmt_location (stmt, loc);
    append_stmt (bb, stmt);
    return lhs;
  }

  static tree
  build_ssa_copy (basic_block bb, tree type, const char *name, tree rhs,
                  location_t loc)
  {
    tree decl = create_tmp_reg (type, name);
    tree lhs = make_ssa_name (decl);
    gassign *stmt = gimple_build_assign (lhs, rhs);
    SSA_NAME_DEF_STMT (lhs) = stmt;
    set_stmt_location (stmt, loc);
    append_stmt (bb, stmt);
    return lhs;
  }

  static void
  rewrite_translation_site (translation_site &site,
                            const samepage_state &state)
  {
    gcall *call = site.call;
    basic_block original_bb = gimple_bb (call);
    tree phi_result = gimple_call_lhs (call);
    gcc_assert (original_bb && phi_result
                && TREE_CODE (phi_result) == SSA_NAME);

    /* First isolate the call and its continuation.  There are always the
       plugin-created VA materialization/cast statements before CALL.  */
    edge miss_to_join = split_block (original_bb, call);
    basic_block join_bb = miss_to_join->dest;
    gimple_stmt_iterator call_gsi = gsi_for_stmt (call);
    gsi_prev (&call_gsi);
    gcc_assert (!gsi_end_p (call_gsi));
    edge check_to_miss = split_block (original_bb, gsi_stmt (call_gsi));
    basic_block check_bb = check_to_miss->src;
    basic_block miss_bb = check_to_miss->dest;

    /* The slow call needs its own SSA result; the old result becomes the
       join PHI consumed by the already-built dereference sequence.  */
    tree miss_decl = create_tmp_reg (TREE_TYPE (phi_result), "phys_addr_miss");
    tree miss_pa = make_ssa_name (miss_decl, call);
    gimple_call_set_lhs (call, miss_pa);
    update_stmt (call);

    tree va_u = build_ssa_copy (check_bb, size_type_node, "svm_va_u",
                                fold_convert (size_type_node, site.virt_addr),
                                site.loc);
    tree page = build_ssa_assign (
        check_bb, size_type_node, "svm_va_page", RSHIFT_EXPR, va_u,
        build_int_cst (size_type_node, 12), site.loc);
    tree same = build_ssa_assign (
        check_bb, boolean_type_node, "svm_same_page", EQ_EXPR, page,
        state.page_default, site.loc);
    tree reuse = same;
    tree fits = NULL_TREE;

    if (site.access_size > 1)
      {
        tree offset = build_ssa_assign (
            check_bb, size_type_node, "svm_page_offset", BIT_AND_EXPR, va_u,
            build_int_cst (size_type_node, 4095), site.loc);
        fits = build_ssa_assign (
            check_bb, boolean_type_node, "svm_access_fits", LE_EXPR, offset,
            build_int_cst (size_type_node, 4096 - site.access_size), site.loc);
        reuse = build_ssa_assign (check_bb, boolean_type_node,
                                  "svm_can_reuse", BIT_AND_EXPR, same, fits,
                                  site.loc);
      }

    gcond *cond = gimple_build_cond (NE_EXPR, reuse,
                                     build_zero_cst (boolean_type_node),
                                     NULL_TREE, NULL_TREE);
    set_stmt_location (cond, site.loc);
    append_stmt (check_bb, cond);

    check_to_miss->flags &= ~EDGE_FALLTHRU;
    check_to_miss->flags |= EDGE_FALSE_VALUE;
    edge check_to_join = make_edge (check_bb, join_bb, EDGE_TRUE_VALUE);
    basic_block hit_bb = split_edge (check_to_join);

    tree hit_u = build_ssa_assign (hit_bb, size_type_node, "phys_addr_hit_u",
                                   PLUS_EXPR, va_u, state.delta_default,
                                   site.loc);
    tree hit_pa = build_ssa_copy (
        hit_bb, TREE_TYPE (phi_result), "phys_addr_hit",
        fold_convert (TREE_TYPE (phi_result), hit_u), site.loc);

    /* A miss refreshes this address class only.  It is not a global reset
       event and must not invalidate independent class windows.  */
    insert_reset_after (call, state, site.loc);
    gimple_stmt_iterator miss_gsi = gsi_for_stmt (call);
    for (unsigned int n = 0; n < 2; ++n)
      gsi_next (&miss_gsi);
    tree miss_u = create_tmp_reg (size_type_node, "phys_addr_miss_u");
    tree miss_u_ssa = make_ssa_name (miss_u);
    gassign *cast_miss = gimple_build_assign (
        miss_u_ssa, fold_convert (size_type_node, miss_pa));
    SSA_NAME_DEF_STMT (miss_u_ssa) = cast_miss;
    set_stmt_location (cast_miss, site.loc);
    gsi_insert_after (&miss_gsi, cast_miss, GSI_NEW_STMT);
    update_stmt (cast_miss);

    tree delta_decl = create_tmp_reg (size_type_node, "svm_new_delta");
    tree new_delta = make_ssa_name (delta_decl);
    gassign *compute_delta = gimple_build_assign (new_delta, MINUS_EXPR,
                                                   miss_u_ssa, va_u);
    SSA_NAME_DEF_STMT (new_delta) = compute_delta;
    set_stmt_location (compute_delta, site.loc);
    gsi_insert_after (&miss_gsi, compute_delta, GSI_NEW_STMT);
    update_stmt (compute_delta);

    gassign *refresh_delta = build_state_assign (state.delta_default,
                                                  new_delta, site.loc);
    gsi_insert_after (&miss_gsi, refresh_delta, GSI_NEW_STMT);
    register_state_def (state, state.delta_default, refresh_delta);
    gassign *refresh_page = build_state_assign (state.page_default, page,
                                                 site.loc);
    gsi_insert_after (&miss_gsi, refresh_page, GSI_NEW_STMT);
    register_state_def (state, state.page_default, refresh_page);

    edge hit_to_join = find_edge (hit_bb, join_bb);
    miss_to_join = find_edge (miss_bb, join_bb);
    gcc_assert (hit_to_join && miss_to_join);
    gphi *phi = create_phi_node (phi_result, join_bb);
    SSA_NAME_DEF_STMT (phi_result) = phi;
    add_phi_arg (phi, hit_pa, hit_to_join, site.loc);
    add_phi_arg (phi, miss_pa, miss_to_join, site.loc);
    update_stmt (phi);
    if (xlat_counters || dump_classes)
      {
        site.hit_bb = hit_bb;
        site.miss_bb = miss_bb;
        site.join_bb = join_bb;
        site.page = page;
        site.same = same;
        site.fits = fits;
      }
  }

  static void
  normalize_translation_vuse (tree *vuse)
  {
    while (*vuse && TREE_CODE (*vuse) == SSA_NAME)
      {
        gimple *def = SSA_NAME_DEF_STMT (*vuse);
        if (!def || !is_gimple_call (def)
            || gimple_call_fndecl (def) != get_sv_virt2phys_decl ()
            || gimple_vdef (def) != *vuse)
          break;
        *vuse = gimple_vuse (def);
      }
  }

  static void
  eliminate_translation_walk (basic_block bb,
                              auto_vec<available_translation, 16> *active,
                              const std::vector<std::vector<available_translation> > *must_in,
                              auto_vec<translation_site, 16> *sites,
                              hash_set<gimple *> *site_markers,
                              unsigned int *eliminated)
  {
    /* D-77: AVAILABLE entries are scoped to this block and the dominator
       subtree below it.  The window breakers below call truncate (0), so the
       old "save the length, restore it on exit" idiom could GROW the vector
       back past a truncation and resurrect removed entries -- and, because
       the vector was shared with every dominator child, entries created in
       one subtree stayed visible to its siblings.  replace_uses_by () then
       substituted a PA whose definition does not dominate the use (invalid
       SSA; -fchecking=2 RED on uClibc _stdlib_strto_l).  Each subtree now
       gets its own copy and this block never writes the caller's set.  */

    active->truncate (0);
    for (const available_translation &a : (*must_in)[bb->index])
      active->safe_push (a);
    for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);)
      {
        gimple *stmt = gsi_stmt (gsi);
        tree decl = is_gimple_call (stmt) ? gimple_call_fndecl (stmt) : NULL_TREE;
        if (!decl || decl != get_sv_virt2phys_decl ())
          {
            if (is_gimple_call (stmt)
                || (gimple_code (stmt) == GIMPLE_ASM
                    && !site_markers->contains (stmt))
                || gimple_vdef (stmt))
              active->truncate (0);
            gsi_next (&gsi);
            continue;
          }

        gcall *call = as_a<gcall *> (stmt);
        translation_site *site = NULL;
        for (unsigned int n = 0; n < sites->length (); ++n)
          if ((*sites)[n].call == call) { site = &(*sites)[n]; break; }
        if (!site || site->declined)
          { gsi_next (&gsi); continue; }
        tree va = gimple_call_arg (call, 0);
        while (va && TREE_CODE (va) == SSA_NAME)
          {
            gimple *def = SSA_NAME_DEF_STMT (va);
            if (!def || !is_gimple_assign (def)
                || !((gimple_assign_rhs_code (def) == SSA_NAME)
                     || value_preserving_conversion_p (as_a<gassign *> (def))))
              break;
            tree rhs = gimple_assign_rhs1 (def);
            if (!rhs || TREE_CODE (rhs) != SSA_NAME)
              break;
            va = rhs;
          }

        /* The full translator is a VDEF call.  Look through only a chain of
           identical translator VDEFs; every store and every other call stays
           in the key and therefore closes the redundancy window.  */
        tree vuse = gimple_vuse (call);
        normalize_translation_vuse (&vuse);

        tree lhs = gimple_call_lhs (call);
        available_translation *found = NULL;
        if (va && TREE_CODE (va) == SSA_NAME && lhs)
          for (unsigned int i = active->length (); i > 0; --i)
            if ((*active)[i - 1].va == va && (*active)[i - 1].vuse == vuse
                && (*active)[i - 1].class_id == site->class_id
                && site->access_size <= (*active)[i - 1].extent)
              {
                found = &(*active)[i - 1];
                break;
              }

        if (found)
          {
            if (xlat_counters || dump_classes)
              {
                site->reuse_bb = bb;
                gimple_stmt_iterator after = gsi;
                gsi_next (&after);
                site->reuse_next = gsi_end_p (after) ? NULL : gsi_stmt (after);
              }
            if (dump_file && (dump_flags & TDF_DETAILS))
              {
                fprintf (dump_file,
                         "SVM dominator-elim reuses same-page translation: ");
                print_gimple_stmt (dump_file, stmt, 0, dump_flags);
              }
            replace_uses_by (lhs, found->result);
            unlink_stmt_vdef (stmt);
            gsi_remove (&gsi, true);
            ++*eliminated;
          }
        else
          {
            active->truncate (0); /* a surviving translator is a reset */
            if (va && TREE_CODE (va) == SSA_NAME && lhs)
              active->safe_push ({va, vuse, lhs, site->access_size,
                                  site->class_id});
            gsi_next (&gsi);
          }
      }

    for (basic_block son = first_dom_son (CDI_DOMINATORS, bb);
         son; son = next_dom_son (CDI_DOMINATORS, son))
      {
        auto_vec<available_translation, 16> child;
        child.safe_splice (*active);
        eliminate_translation_walk (son, &child, must_in, sites, site_markers,
                                    eliminated);
      }
  }

  static unsigned int
  eliminate_redundant_translations (function *fun,
                                    auto_vec<translation_site, 16> &sites,
                                    hash_set<gimple *> *site_markers)
  {
    /* Forward MUST availability.  The meet is predecessor intersection, so
       a reset on either arm of a diamond (or a loop back-edge) removes the
       entry at the join.  Starting at bottom is conservative for loops and
       cannot manufacture an availability unsupported by every path. */
    const unsigned int nbb = last_basic_block_for_fn (fun);
    std::vector<std::vector<available_translation> > in (nbb), out (nbb);
    bool changed = true;
    while (changed)
      {
        changed = false;
        basic_block dbb;
        FOR_ALL_BB_FN (dbb, fun)
          {
            std::vector<available_translation> next;
            bool first = true;
            edge pe; edge_iterator pei;
            FOR_EACH_EDGE (pe, pei, dbb->preds)
              {
                if (pe->src == ENTRY_BLOCK_PTR_FOR_FN (fun))
                  { if (first) first = false; else next.clear (); continue; }
                const std::vector<available_translation> &pred = out[pe->src->index];
                if (first) { next = pred; first = false; }
                else
                  for (std::vector<available_translation>::iterator it = next.begin ();
                       it != next.end ();)
                    {
                      bool present = false;
                      for (const available_translation &a : pred)
                        if (a.va == it->va && a.vuse == it->vuse
                            && a.result == it->result
                            && a.class_id == it->class_id
                            && a.extent == it->extent) { present = true; break; }
                      if (!present) it = next.erase (it); else ++it;
                    }
              }
            if (first) next.clear ();
            if (in[dbb->index].size () != next.size ())
              { in[dbb->index] = next; changed = true; }
            else
              {
                bool diff = false;
                for (unsigned int z = 0; z < next.size (); ++z)
                  if (in[dbb->index][z].result != next[z].result) diff = true;
                if (diff) { in[dbb->index] = next; changed = true; }
              }

            std::vector<available_translation> cur = next;
            for (gimple_stmt_iterator gi = gsi_start_bb (dbb);
                 !gsi_end_p (gi); gsi_next (&gi))
              {
                gimple *stmt = gsi_stmt (gi);
                tree decl = is_gimple_call (stmt) ? gimple_call_fndecl (stmt) : NULL_TREE;
                if (decl == get_sv_virt2phys_decl ())
                  {
                    translation_site *site = NULL;
                    for (unsigned int s = 0; s < sites.length (); ++s)
                      if (sites[s].call == stmt) { site = &sites[s]; break; }
                    if (!site || site->declined) continue;
                    tree va = gimple_call_arg (stmt, 0);
                    while (va && TREE_CODE (va) == SSA_NAME)
                      {
                        gimple *def = SSA_NAME_DEF_STMT (va);
                        if (!def || !is_gimple_assign (def)
                            || !((gimple_assign_rhs_code (def) == SSA_NAME)
                                 || value_preserving_conversion_p (
                                      as_a<gassign *> (def)))) break;
                        tree rhs = gimple_assign_rhs1 (def);
                        if (!rhs || TREE_CODE (rhs) != SSA_NAME) break;
                        va = rhs;
                      }
                    tree vu = gimple_vuse (stmt);
                    normalize_translation_vuse (&vu);
                    bool found = false;
                    for (const available_translation &a : cur)
                      if (a.va == va && a.vuse == vu && a.class_id == site->class_id
                          && site->access_size <= a.extent) { found = true; break; }
                    if (!found)
                      { cur.clear (); cur.push_back ({va, vu, gimple_call_lhs (stmt),
                                                     site->access_size, site->class_id}); }
                  }
                else if (is_gimple_call (stmt)
                         || (gimple_code (stmt) == GIMPLE_ASM
                             && !site_markers->contains (stmt))
                         || gimple_vdef (stmt)) cur.clear ();
              }
            if (out[dbb->index].size () != cur.size ())
              { out[dbb->index] = cur; changed = true; }
            else if (!cur.empty () && out[dbb->index][0].result != cur[0].result)
              { out[dbb->index] = cur; changed = true; }
          }
      }
    calculate_dominance_info (CDI_DOMINATORS);
    auto_vec<available_translation, 16> active;
    unsigned int eliminated = 0;
    eliminate_translation_walk (ENTRY_BLOCK_PTR_FOR_FN (fun), &active, &in, &sites,
                                site_markers, &eliminated);
    return eliminated;
  }

  static void
  run_samepage_elision (function *fun,
                        auto_vec<translation_site, 16> &sites,
                        hash_set<gimple *> *site_markers,
                        const std::map<tree, tree> *pre_rewrite_load_bases,
                        unsigned int *n_bindings)
  {
    if (sites.is_empty ())
      return;

    /* D-70: materialising cache-state assignments in an EH destination turns
       otherwise compact ARM EH tables into cleanup regions that reference
       _Unwind_Resume.  A state value cannot be carried on an EH edge, so the
       sound no-unwind fallback is to decline this function before creating
       any cache SSA.  Its original translator calls remain fresh and the RTL
       note pass still describes the pre-existing EH destinations. */
    bool has_eh_edge = false;
    basic_block eh_bb;
    FOR_ALL_BB_FN (eh_bb, fun)
      {
        edge eh_edge;
        edge_iterator eh_ei;
        FOR_EACH_EDGE (eh_edge, eh_ei, eh_bb->succs)
          if (eh_edge->flags & EDGE_EH)
            {
              has_eh_edge = true;
              break;
            }
        if (has_eh_edge)
          break;
      }
    if (has_eh_edge)
      {
        for (unsigned int i = 0; i < sites.length (); ++i)
          {
            sites[i].declined = true;
            if (xlat_counters) sites[i].eh_declined = true;
          }
        if (dump_classes && dump_file)
          fprintf (dump_file,
                   "TE22 decline function=%s reason=eh-cache-state\n",
                   te22_function_name ());
        return;
      }

    auto_vec<class_info, 8> classes;
    discover_classes (sites, &classes, pre_rewrite_load_bases);
    /* The CSE key includes VUSE.  Repair virtual SSA now, before computing
       must availability, so translators in distinct reset windows cannot
       compare equal merely because the pass-level TODO has not run yet. */
    mark_virtual_operands_for_renaming (fun);
    update_ssa (TODO_update_ssa_only_virtuals);
    auto_vec<state_definition, 64> pending_defs;
    auto_vec<samepage_state, 8> states;
    for (unsigned int i = 0; i < classes.length (); ++i)
      {
        if (!classes[i].selected) continue;
        /* P-399 counts allocated slots, excluding a TLS-root class once,
           including when pointer loads also share that class. */
        if (binding_counters
            && !(TREE_CODE (classes[i].root) == VAR_DECL
                 && DECL_THREAD_LOCAL_P (classes[i].root)))
          ++*n_bindings;
        tree page_decl = create_tmp_reg (size_type_node, "te22_va_page");
        tree delta_decl = create_tmp_reg (size_type_node, "te22_delta");
        states.safe_push ({get_or_create_ssa_default_def (fun, page_decl),
                           get_or_create_ssa_default_def (fun, delta_decl),
                           build_all_ones_cst (size_type_node), &pending_defs});
      }

    basic_block first_bb = single_succ (ENTRY_BLOCK_PTR_FOR_FN (fun));
    for (unsigned int i = 0; i < states.length (); ++i)
      insert_reset_at_start (first_bb, states[i]);

    unsigned int eliminated = eliminate_redundant_translations (
        fun, sites, site_markers);

    /* Materialise the validity-window boundaries before splitting sites. */
    if (te22_reset_set_enabled)
      {
        auto_vec<gimple *, 32> reset_anchors;
        basic_block reset_bb;
        FOR_ALL_BB_FN (reset_bb, fun)
          for (gimple_stmt_iterator gi = gsi_start_bb (reset_bb);
               !gsi_end_p (gi); gsi_next (&gi))
            {
              gimple *stmt = gsi_stmt (gi);
              if (gcall *call = dyn_cast<gcall *> (stmt))
                { if (reset_call_p (call)) reset_anchors.safe_push (stmt); }
              else if (gimple_code (stmt) == GIMPLE_ASM
                       && !site_markers->contains (stmt))
                reset_anchors.safe_push (stmt);
            }
        for (unsigned int i = 0; i < reset_anchors.length (); ++i)
          for (unsigned int n = 0; n < states.length (); ++n)
            insert_reset_after (reset_anchors[i], states[n],
                                gimple_location (reset_anchors[i]));
        gsi_commit_edge_inserts ();

        basic_block edge_bb;
        FOR_ALL_BB_FN (edge_bb, fun)
          {
            bool abnormal = false;
            edge e; edge_iterator ei;
            FOR_EACH_EDGE (e, ei, edge_bb->preds)
              if (e->flags & (EDGE_ABNORMAL | EDGE_EH)) abnormal = true;
            if (abnormal)
              for (unsigned int n = 0; n < states.length (); ++n)
                insert_reset_at_start (edge_bb, states[n]);
          }
      }

    for (unsigned int i = 0; i < sites.length (); ++i)
      if (!sites[i].declined && gimple_bb (sites[i].call))
        {
          unsigned int state_index = 0;
          for (unsigned int n = 0; n < classes.length (); ++n)
            if (classes[n].selected)
              {
                if (classes[n].id == sites[i].class_id) break;
                ++state_index;
              }
          gcc_assert (state_index < states.length ());
          rewrite_translation_site (sites[i], states[state_index]);
        }

    if (dump_file && (dump_flags & TDF_DETAILS))
      fprintf (dump_file,
               "SVM dominator-elim: candidates=%u eliminated=%u expanded=%u\n",
               sites.length (), eliminated, sites.length () - eliminated);

    /* D-267: correctness rests on SA* reactive repair; clears are
       optimization-only.  */
    if (!te22_reset_set_enabled && elide_forkclear)
      {
        auto_vec<gcall *, 8> fork_sites;
        basic_block bb;
        FOR_ALL_BB_FN (bb, fun)
          for (gimple_stmt_iterator gsi = gsi_start_bb (bb);
               !gsi_end_p (gsi); gsi_next (&gsi))
            if (gcall *call = dyn_cast<gcall *> (gsi_stmt (gsi)))
              if (direct_fork_call_p (call))
                fork_sites.safe_push (call);

        for (unsigned int i = 0; i < fork_sites.length (); ++i)
          for (unsigned int n = 0; n < states.length (); ++n)
            insert_reset_after (fork_sites[i], states[n],
                                gimple_location (fork_sites[i]));
      }

    /* Initialize incremental-SSA bookkeeping only after every CFG split;
       its block-indexed tables are sized on the first registered def.  */
    free_dominance_info (CDI_DOMINATORS);
    free_dominance_info (CDI_POST_DOMINATORS);
    for (unsigned int i = 0; i < pending_defs.length (); ++i)
      {
        create_new_def_for (pending_defs[i].old_name,
                            pending_defs[i].stmt, NULL);
        update_stmt (pending_defs[i].stmt);
      }

    /* create_new_def_for replaces the LHS but never restores the default
       def, whose SSA_NAME_DEF_STMT was overwritten when the placeholder
       assignment was built.  Put the empty defining statement back.  */
    for (unsigned int i = 0; i < states.length (); ++i)
      {
        SSA_NAME_DEF_STMT (states[i].page_default) = gimple_build_nop ();
        SSA_NAME_DEF_STMT (states[i].delta_default) = gimple_build_nop ();
      }
    mark_virtual_operands_for_renaming (fun);
    update_ssa (TODO_update_ssa_full_phi);
  }

  /* XSC is observation only.  Never pass an XSC value into class discovery,
     decline matching, reset selection, or the CSE key. */
  static bool
  xlat_stride_phi (tree value, class loop *lp, std::set<tree> *seen,
                   unsigned int depth = 0)
  {
    if (!value || !lp || depth > 24) return false;
    if (TREE_CODE (value) == SSA_NAME)
      {
        if (!seen->insert (value).second) return false;
        gimple *def = SSA_NAME_DEF_STMT (value);
        if (gphi *phi = dyn_cast<gphi *> (def))
          {
            if (gimple_bb (phi) == lp->header)
              for (unsigned int i = 0; i < gimple_phi_num_args (phi); ++i)
                {
                  edge e = gimple_phi_arg_edge (phi, i);
                  tree arg = gimple_phi_arg_def (phi, i);
                  if (!e || e->src != lp->latch ||
                      TREE_CODE (arg) != SSA_NAME) continue;
                  gimple *step = SSA_NAME_DEF_STMT (arg);
                  if (!is_gimple_assign (step)) continue;
                  gassign *a = as_a<gassign *> (step);
                  enum tree_code code = gimple_assign_rhs_code (a);
                  if ((code == POINTER_PLUS_EXPR || code == PLUS_EXPR
                       || code == MINUS_EXPR)
                      && gimple_assign_rhs1 (a) == value
                      && TREE_CODE (gimple_assign_rhs2 (a)) == INTEGER_CST
                      && !integer_zerop (gimple_assign_rhs2 (a)))
                    return true;
                }
            return false;
          }
        if (is_gimple_assign (def))
          {
            gassign *a = as_a<gassign *> (def);
            if (gimple_assign_load_p (a)) return false;
            enum tree_code code = gimple_assign_rhs_code (a);
            if (gimple_assign_single_p (a) ||
                value_preserving_conversion_p (a) ||
                code == POINTER_PLUS_EXPR || code == PLUS_EXPR ||
                code == MINUS_EXPR || code == MULT_EXPR)
              {
                if (xlat_stride_phi (gimple_assign_rhs1 (a), lp, seen,
                                     depth + 1)) return true;
                if (gimple_num_ops (a) > 2 &&
                    xlat_stride_phi (gimple_assign_rhs2 (a), lp, seen,
                                     depth + 1)) return true;
              }
          }
        return false;
      }
    if (TREE_CODE (value) == ADDR_EXPR)
      return xlat_stride_phi (TREE_OPERAND (value, 0), lp, seen, depth + 1);
    if (TREE_CODE (value) == MEM_REF || TREE_CODE (value) == ARRAY_REF ||
        TREE_CODE (value) == COMPONENT_REF ||
        TREE_CODE (value) == POINTER_PLUS_EXPR ||
        TREE_CODE (value) == PLUS_EXPR ||
        TREE_CODE (value) == MULT_EXPR)
      {
        if (xlat_stride_phi (TREE_OPERAND (value, 0), lp, seen,
                             depth + 1)) return true;
        if (TREE_OPERAND_LENGTH (value) > 1 &&
            xlat_stride_phi (TREE_OPERAND (value, 1), lp, seen,
                             depth + 1)) return true;
      }
    return false;
  }

  static tree
  xlat_constant_base (tree addr, HOST_WIDE_INT *offset)
  {
    *offset = 0;
    if (!addr) return NULL_TREE;
    if (TREE_CODE (addr) == SSA_NAME)
      {
        gimple *def = SSA_NAME_DEF_STMT (addr);
        if (is_gimple_assign (def))
          {
            gassign *a = as_a<gassign *> (def);
            enum tree_code code = gimple_assign_rhs_code (a);
            if ((code == POINTER_PLUS_EXPR || code == PLUS_EXPR ||
                 code == MINUS_EXPR)
                && TREE_CODE (gimple_assign_rhs2 (a)) == INTEGER_CST
                && TREE_CODE (gimple_assign_rhs1 (a)) == SSA_NAME)
              {
                *offset = tree_to_shwi (gimple_assign_rhs2 (a));
                return gimple_assign_rhs1 (a);
              }
          }
      }
    if (TREE_CODE (addr) == ADDR_EXPR)
      {
        poly_int64 off;
        tree base = get_addr_base_and_unit_offset (TREE_OPERAND (addr, 0),
                                                   &off);
        HOST_WIDE_INT bytes;
        if (base && TREE_CODE (base) == MEM_REF &&
            off.is_constant (&bytes))
          {
            tree pointer = TREE_OPERAND (base, 0);
            if (TREE_CODE (pointer) == SSA_NAME)
              {
                *offset = bytes;
                return pointer;
              }
          }
      }
    return NULL_TREE;
  }

  static inline std::map<tree, xlat_walk_result> xlat_walk_memo;

  static xlat_walk_result
  xlat_model_walk (tree value, hash_set<tree> *visiting,
                   const std::map<tree, tree> *pre_rewrite_load_bases)
  {
    const xlat_walk_result none = {NULL_TREE, XLAT_MODEL_NONE, 0, false};
    if (!value) return none;
    if (++class_walk_steps > class_walk_step_limit) return none;
    if (TREE_CODE (value) == ADDR_EXPR)
      {
        tree base = get_base_address (TREE_OPERAND (value, 0));
        if (base && TREE_CODE (base) == MEM_REF)
          return xlat_model_walk (TREE_OPERAND (base, 0), visiting,
                                  pre_rewrite_load_bases);
        return {base, base ? XLAT_MODEL_DECL : XLAT_MODEL_NONE, 0, false};
      }
    if (TREE_CODE (value) != SSA_NAME) return none;
    if (pre_rewrite_load_bases->find (value) !=
        pre_rewrite_load_bases->end ())
      return {value, XLAT_MODEL_LOAD, 0, false};
    if (SSA_NAME_IS_DEFAULT_DEF (value))
      return SSA_NAME_VAR (value) &&
             TREE_CODE (SSA_NAME_VAR (value)) == PARM_DECL
             ? xlat_walk_result {value, XLAT_MODEL_PARM, 0, false} : none;
    if (visiting->contains (value))
      {
        ++class_walk_cuts;
        return {value, XLAT_MODEL_PHI, 0, true};
      }
    if (!class_walk_cuts)
      {
        auto memo = xlat_walk_memo.find (value);
        if (memo != xlat_walk_memo.end ()) return memo->second;
      }
    unsigned int cuts = class_walk_cuts;
    visiting->add (value);
    gimple *def = SSA_NAME_DEF_STMT (value);
    xlat_walk_result result = none;
    if (gphi *phi = dyn_cast<gphi *> (def))
      {
        xlat_walk_result first = none;
        bool distinct = false;
        for (unsigned int i = 0; i < gimple_phi_num_args (phi); ++i)
          {
            tree arg = gimple_phi_arg_def (phi, i);
            if (TREE_CODE (arg) == SSA_NAME &&
                SSA_NAME_IS_DEFAULT_DEF (arg) &&
                (!SSA_NAME_VAR (arg) ||
                 TREE_CODE (SSA_NAME_VAR (arg)) != PARM_DECL))
              continue;
            xlat_walk_result r = xlat_model_walk (arg, visiting,
                                                   pre_rewrite_load_bases);
            if (r.cycle && r.key == value) continue;
            if (!r.key) { first = none; break; }
            if (!first.key) first = r;
            else if (first.key != r.key) distinct = true;
          }
        if (first.key)
          {
            if (distinct)
              result = {value, XLAT_MODEL_PHI,
                        SVM_XLAT_FLAG_PHI_DISTINCT, false};
            else if (first.kind == XLAT_MODEL_LOAD ||
                     first.kind == XLAT_MODEL_CALL ||
                     first.kind == XLAT_MODEL_PHI)
              result = {value, XLAT_MODEL_PHI,
                        SVM_XLAT_FLAG_PHI_SAME_LOADCALL, false};
            else
              result = first;
          }
      }
    else if (gassign *a = dyn_cast<gassign *> (def))
      {
        enum tree_code code = gimple_assign_rhs_code (a);
        if (gimple_assign_load_p (a))
          result = {value, XLAT_MODEL_LOAD, 0, false};
        else if (gimple_assign_single_p (a) ||
                 value_preserving_conversion_p (a) ||
                 code == POINTER_PLUS_EXPR || code == PLUS_EXPR ||
                 code == MINUS_EXPR || code == BIT_AND_EXPR)
          result = xlat_model_walk (gimple_assign_rhs1 (a), visiting,
                                    pre_rewrite_load_bases);
      }
    else if (gcall *call = dyn_cast<gcall *> (def))
      {
        if (gimple_call_fndecl (call) == get_sv_virt2phys_decl ())
          result = xlat_model_walk (gimple_call_arg (call, 0), visiting,
                                    pre_rewrite_load_bases);
        else
          result = {value, XLAT_MODEL_CALL, 0, false};
      }
    visiting->remove (value);
    if (cuts == class_walk_cuts && class_walk_steps <= class_walk_step_limit)
      xlat_walk_memo[value] = result;
    return result;
  }

  static unsigned int
  xlat_key_number (tree key)
  {
    return TREE_CODE (key) == SSA_NAME ? SSA_NAME_VERSION (key)
                                       : DECL_UID (key);
  }

  static void
  xlat_model_classify (
      auto_vec<translation_site, 16> *sites,
      const std::map<tree, tree> *pre_rewrite_load_bases)
  {
    if (!xlat_r10a) return;
    for (unsigned int i = 0; i < sites->length (); ++i)
      {
        translation_site &site = (*sites)[i];
        hash_set<tree> visiting;
        class_walk_steps = 0;
        class_walk_cuts = 0;
        xlat_walk_memo.clear ();
        xlat_walk_result result = xlat_model_walk (
            site.class_seed, &visiting, pre_rewrite_load_bases);
        if (class_walk_steps > class_walk_step_limit)
          result = {NULL_TREE, XLAT_MODEL_NONE, 0, false};
        site.model_key = result.key;
        site.model_kind = result.kind;
        site.model_flags = result.flags;
        if (!result.key) continue;
        if (result.kind == XLAT_MODEL_LOAD ||
            result.kind == XLAT_MODEL_PHI)
          {
            tree today = bounded_class_root (result.key,
                                             pre_rewrite_load_bases);
            if (today && today != result.key)
              site.model_flags |= SVM_XLAT_FLAG_B_VALUE;
          }
      }
  }

  static void
  xlat_classify (std::vector<xlat_site> *records)
  {
    if (!xlat_counters) return;
    if (!dom_info_available_p (CDI_DOMINATORS))
      calculate_dominance_info (CDI_DOMINATORS);
    for (size_t i = 0; i < records->size (); ++i)
      {
        xlat_site &site = (*records)[i];
        basic_block bb = gimple_bb (site.call);
        if (!bb) continue;
        for (class loop *lp = bb->loop_father;
             lp && loop_depth (lp) > 0; lp = loop_outer (lp))
          {
            std::set<tree> seen;
            if (xlat_stride_phi (site.addr, lp, &seen))
              { site.xsc = SVM_XLAT_XSC_A; break; }
          }
        if (site.xsc == SVM_XLAT_XSC_A) continue;
        HOST_WIDE_INT offset;
        tree base = xlat_constant_base (site.addr, &offset);
        if (!base) continue;
        for (size_t j = 0; j < i; ++j)
          {
            HOST_WIDE_INT prior_offset;
            tree prior = xlat_constant_base ((*records)[j].addr,
                                              &prior_offset);
            basic_block prior_bb = gimple_bb ((*records)[j].call);
            if (prior == base && prior_bb &&
                (prior_bb == bb ||
                 dominated_by_p (CDI_DOMINATORS, bb, prior_bb)))
              {
                site.xsc = SVM_XLAT_XSC_S;
                break;
              }
          }
      }
  }

  static translation_site *
  xlat_translation (auto_vec<translation_site, 16> *sites, gcall *call)
  {
    for (unsigned int i = 0; i < sites->length (); ++i)
      if ((*sites)[i].call == call) return &(*sites)[i];
    return NULL;
  }

  static void
  xlat_dump_decisions (function *fun, std::vector<xlat_site> *records,
                       auto_vec<translation_site, 16> *sites,
                       hash_set<gimple *> *site_markers)
  {
    if (!dump_classes || !dump_file) return;
    for (const xlat_site &r : *records)
      {
        translation_site *ts = r.reverse ? NULL :
                               xlat_translation (sites, r.call);
        const char *decision =
          !ts ? "not-eligible" :
          ts->declined ? "declined" :
          ts->reuse_bb ? "cse-eliminated" :
          ts->hit_bb ? "rewritten" : "call";
        fprintf (dump_file,
                 "SITE id=%u ordinal=%u reverse=%u decision=%s class=%u\n",
                 r.source_id, r.eligible_ordinal, r.reverse,
                 decision, ts ? ts->class_id : 0);
      }
    fprintf (dump_file, "RESET kind=entry\n");
    basic_block bb;
    FOR_ALL_BB_FN (bb, fun)
      {
        edge e; edge_iterator ei;
        bool abnormal = false;
        FOR_EACH_EDGE (e, ei, bb->preds)
          if (e->flags & (EDGE_ABNORMAL | EDGE_EH)) abnormal = true;
        if (abnormal)
          fprintf (dump_file, "RESET kind=abnormal bb=%d\n", bb->index);
        unsigned int index = 0;
        for (gimple_stmt_iterator gi = gsi_start_bb (bb);
             !gsi_end_p (gi); gsi_next (&gi), ++index)
          {
            gimple *stmt = gsi_stmt (gi);
            if (gcall *call = dyn_cast<gcall *> (stmt))
              {
                if (!reset_call_p (call)) continue;
                tree decl = gimple_call_fndecl (call);
                const char *name = decl && DECL_NAME (decl)
                  ? IDENTIFIER_POINTER (DECL_NAME (decl)) : "indirect";
                fprintf (dump_file, "RESET kind=call bb=%d n=%u name=%s\n",
                         bb->index, index, name);
              }
            else if (gimple_code (stmt) == GIMPLE_ASM &&
                     !site_markers->contains (stmt))
              fprintf (dump_file, "RESET kind=asm bb=%d n=%u\n",
                       bb->index, index);
          }
      }
  }

  static gasm *
  xlat_increment_asm (unsigned int word, const xlat_site &site,
                      unsigned int kind, tree addend = NULL_TREE)
  {
    char template_text[640];
#ifdef SVM_PLUGIN_GCC_ARM_ABI_OPTION
    const bool era3 = global_options.x_arm_svm_abi == 3;
#else
    /* An unpatched GCC has no ARM SVM ABI option; use the era-2 layout. */
    const bool era3 = false;
#endif
    const int offset = SVM_XLAT_INLINE_OFFSET (word);
    if (era3)
      std::snprintf (template_text, sizeof template_text,
          ".Lsvm_xc_%%=:\n"
          "\tsub.w %%1, r9, #%d\n"
          "\tldr %%0, [%%1, #%u]\n"
          "%s"
          "\tstr %%0, [%%1, #%u]\n"
          "\t.pushsection .svm_xlat_sites,\"o?\",%%%%progbits,.Lsvm_xc_%%=\n"
          "\t.balign 4\n\t.long .Lsvm_xc_%%=\n"
          "\t.long %u\n\t.byte %u, %u, %u, %u\n\t.popsection",
          -SVM_XLAT_INLINE_BASE, 4u * word,
          addend ? "\tadd.w %0, %0, %2\n"
                 : "\tadd.w %0, %0, #1\n",
          4u * word, site.source_id, site.xsc, kind,
          site.class_id & 255u, site.flags & 255u);
    else
      std::snprintf (template_text, sizeof template_text,
          ".Lsvm_xc_%%=:\n"
          "\tldr %%0, [r9, #%d]\n"
          "%s"
          "\tstr %%0, [r9, #%d]\n"
          "\t.pushsection .svm_xlat_sites,\"o?\",%%%%progbits,.Lsvm_xc_%%=\n"
          "\t.balign 4\n\t.long .Lsvm_xc_%%=\n"
          "\t.long %u\n\t.byte %u, %u, %u, %u\n\t.popsection",
          offset, addend ? "\tadd.w %0, %0, %1\n"
                         : "\tadd.w %0, %0, #1\n",
          offset, site.source_id, site.xsc, kind,
          site.class_id & 255u, site.flags & 255u);
    tree scratch = make_ssa_name (unsigned_type_node);
    vec<tree, va_gc> *outputs = NULL;
    vec<tree, va_gc> *inputs = NULL;
    vec<tree, va_gc> *clobbers = NULL;
    vec_safe_push (outputs,
                   build_tree_list (
                     build_tree_list (NULL_TREE, build_string (3, "=&r")),
                     scratch));
    tree base_scratch = NULL_TREE;
    if (era3)
      {
        base_scratch = make_ssa_name (unsigned_type_node);
        vec_safe_push (outputs,
                       build_tree_list (
                         build_tree_list (NULL_TREE, build_string (3, "=&r")),
                         base_scratch));
      }
    vec_safe_push (clobbers,
                   build_tree_list (NULL_TREE, build_string (6, "memory")));
    if (addend)
      vec_safe_push (inputs,
                     build_tree_list (
                       build_tree_list (NULL_TREE, build_string (1, "r")),
                       addend));
    gasm *stmt = gimple_build_asm_vec (template_text, inputs, outputs,
                                        clobbers, NULL);
    gimple_asm_set_volatile (stmt, true);
    gimple_asm_set_inline (stmt, true);
    if (site.loc != UNKNOWN_LOCATION)
      gimple_set_location (stmt, site.loc);
    SSA_NAME_DEF_STMT (scratch) = stmt;
    if (era3)
      SSA_NAME_DEF_STMT (base_scratch) = stmt;
    return stmt;
  }

  static void
  xlat_insert_before (gimple *anchor, gasm *stmt)
  {
    gimple_stmt_iterator gi = gsi_for_stmt (anchor);
    gsi_insert_before (&gi, stmt, GSI_SAME_STMT);
    update_stmt (stmt);
  }

  static void
  xlat_insert_at_start (basic_block bb, gasm *stmt)
  {
    gimple_stmt_iterator gi = gsi_after_labels (bb);
    gsi_insert_before (&gi, stmt, GSI_SAME_STMT);
    update_stmt (stmt);
  }

  /* Four R10A-only words are a mutually exclusive measurement overlay.
     No TLS-layout, translation, cache-state or reset-policy changes. */
  static gasm *
  bindings_asm (unsigned int n, bool entry)
  {
    std::string text;
    auto address = [&] (unsigned int word) {
      const int offset = SVM_XLAT_INLINE_OFFSET (word);
      text += std::string (offset < 0 ? "sub.w" : "add.w")
              + " %2, r9, #" + std::to_string (offset < 0 ? -offset : offset)
              + "\n\t";
    };
    auto update = [&] (unsigned int word, unsigned int maximum,
                      unsigned int amount) {
      address (word);
      text += "1: ldrex %0, [%2]\n\t";
      text += std::string (entry ? "add.w" : "sub.w")
              + " %0, %0, #" + std::to_string (amount) + "\n\t";
      text += "strex %1, %0, [%2]\n\tcmp %1, #0\n\tbne 1b\n\t";
      if (entry) {
        address (maximum);
        text += "2: ldrex %1, [%2]\n\tcmp %0, %1\n\tbls 3f\n\t"
                "strex %1, %0, [%2]\n\tcmp %1, #0\n\tbne 2b\n\t"
                "3: clrex\n\t";
      }
    };
    /* A handler's exclusive store or CLREX invalidates a pending update.
       Retry re-reads the word; successful max stores can only increase it.
       Current counts use the same atomic retry on entry and return, even
       for n=0.  No balanced-handler assumption is needed for lost updates. */
    update (SVM_XLAT_W_BIND_LIVE, SVM_XLAT_W_BIND_LIVE_MAX, n);
    update (SVM_XLAT_W_BIND_DEPTH, SVM_XLAT_W_BIND_DEPTH_MAX, 1);
    vec<tree, va_gc> *outputs = NULL, *clobbers = NULL;
    auto_vec<tree, 3> scratch;
    for (unsigned int i = 0; i < 3u; ++i) {
      tree value = make_ssa_name (unsigned_type_node);
      scratch.safe_push (value);
      vec_safe_push (outputs, build_tree_list (
        build_tree_list (NULL_TREE, build_string (3, "=&r")), value));
    }
    for (const char *clobber : {"memory", "cc"})
      vec_safe_push (clobbers, build_tree_list (
        NULL_TREE, build_string (strlen (clobber), clobber)));
    gasm *stmt = gimple_build_asm_vec (text.c_str (), NULL, outputs,
                                      clobbers, NULL);
    gimple_asm_set_volatile (stmt, true);
    gimple_asm_set_inline (stmt, true);
    for (tree value : scratch) SSA_NAME_DEF_STMT (value) = stmt;
    return stmt;
  }

  static void
  bindings_emit (function *fun, unsigned int n)
  {
    /* Naked bodies consume raw incoming registers and return in basic asm.
       GCC cannot preserve those hidden operands for extended-asm scratch
       outputs, nor can GIMPLE_RETURN account for their assembly returns.
       Treat them as assembly, outside the measured activation set. */
    if (lookup_attribute ("naked", DECL_ATTRIBUTES (fun->decl)))
      return;
    /* Split the entry edge as needed: a returns-twice call must remain
       the first executable statement of its own block. */
    gsi_insert_on_edge (single_succ_edge (ENTRY_BLOCK_PTR_FOR_FN (fun)),
                        bindings_asm (n, true));
    gsi_commit_edge_inserts ();
    basic_block bb;
    unsigned int returns = 0;
    FOR_ALL_BB_FN (bb, fun)
      for (gimple_stmt_iterator gi = gsi_start_bb (bb);
           !gsi_end_p (gi); gsi_next (&gi))
        if (gimple_code (gsi_stmt (gi)) == GIMPLE_RETURN) {
          xlat_insert_before (gsi_stmt (gi), bindings_asm (n, false));
          ++returns;
        }
    if (dump_file)
      fprintf (dump_file, "BINDINGS function=%s n=%u returns=%u\n",
               te22_function_name (), n, returns);
    /* No unwind repair: longjmp, exceptions and noreturn exits leave
       their unreturned activations visible in the residual counters. */
  }

  struct xlat_shadow {
    tree key;
    unsigned int class_id;
    unsigned int kind;
    unsigned int flags;
    tree page_default;
    tree invalid_page;
  };

  static void
  xlat_shadow_start (basic_block bb, const xlat_shadow &state,
                     auto_vec<state_definition, 64> *pending)
  {
    gimple_stmt_iterator gi = gsi_after_labels (bb);
    gimple_stmt_iterator real = gi;
    while (!gsi_end_p (real) && is_gimple_debug (gsi_stmt (real)))
      gsi_next (&real);
    if (!gsi_end_p (real) && is_gimple_call (gsi_stmt (real)) &&
        (gimple_call_flags (gsi_stmt (real)) & ECF_RETURNS_TWICE))
      {
        /* The call must remain the first executable statement. */
        xlat_shadow_after (gsi_stmt (real), state, pending,
                           "returns-twice-start");
        return;
      }
    gassign *stmt = build_state_assign (state.page_default,
                                         state.invalid_page,
                                         UNKNOWN_LOCATION);
    gsi_insert_before (&gi, stmt, GSI_SAME_STMT);
    pending->safe_push ({state.page_default, stmt});
  }

  static bool
  xlat_shadow_after (gimple *anchor, const xlat_shadow &state,
                     auto_vec<state_definition, 64> *pending,
                     const char *reason)
  {
    bool succ_start = false;
    if (stmt_ends_bb_p (anchor))
      {
        basic_block bb = gimple_bb (anchor);
        const int bad = EDGE_ABNORMAL | EDGE_EH |
                        EDGE_ABNORMAL_CALL | EDGE_FAKE;
        bool returns_twice = is_gimple_call (anchor) &&
          (gimple_call_flags (anchor) & ECF_RETURNS_TWICE);
        bool abnormal = false;
        edge e; edge_iterator ei;
        FOR_EACH_EDGE (e, ei, bb->succs)
          if (e->flags & bad) abnormal = true;
        FOR_EACH_EDGE (e, ei, bb->succs)
          {
            if (e->dest == EXIT_BLOCK_PTR_FOR_FN (cfun)) continue;
            if (returns_twice || abnormal || (e->flags & bad))
              {
                xlat_shadow_start (e->dest, state, pending);
                succ_start = true;
              }
            else
              {
                gassign *stmt = build_state_assign (
                    state.page_default, state.invalid_page,
                    gimple_location (anchor));
                gsi_insert_on_edge (e, stmt);
                pending->safe_push ({state.page_default, stmt});
              }
          }
      }
    else
      {
        gimple_stmt_iterator gi = gsi_for_stmt (anchor);
        gassign *stmt = build_state_assign (
            state.page_default, state.invalid_page,
            gimple_location (anchor));
        gsi_insert_after (&gi, stmt, GSI_NEW_STMT);
        pending->safe_push ({state.page_default, stmt});
      }
    if (dump_classes && dump_file)
      fprintf (dump_file, "R10A clear key=%u class=%u reason=%s placement=%s\n",
               xlat_key_number (state.key), state.class_id, reason,
               succ_start ? "succ-start"
                          : stmt_ends_bb_p (anchor) ? "edge" : "after");
    return succ_start;
  }

  static tree
  xlat_bool_before (gimple *anchor, enum tree_code code,
                    tree lhs, tree rhs, const char *name)
  {
    tree decl = create_tmp_reg (boolean_type_node, name);
    tree result = make_ssa_name (decl);
    gassign *stmt = gimple_build_assign (result, code, lhs, rhs);
    SSA_NAME_DEF_STMT (result) = stmt;
    set_stmt_location (stmt, gimple_location (anchor));
    gimple_stmt_iterator gi = gsi_for_stmt (anchor);
    gsi_insert_before (&gi, stmt, GSI_SAME_STMT);
    update_stmt (stmt);
    return result;
  }

  static tree
  xlat_bool_not_before (gimple *anchor, tree value, const char *name)
  {
    return xlat_bool_before (anchor, BIT_XOR_EXPR, value,
                             build_one_cst (boolean_type_node), name);
  }

  static void
  xlat_shadow_update (basic_block bb, const xlat_shadow &state,
                      tree page, auto_vec<state_definition, 64> *pending)
  {
    gimple_stmt_iterator gi = gsi_after_labels (bb);
    gassign *stmt = build_state_assign (state.page_default, page,
                                         UNKNOWN_LOCATION);
    gsi_insert_before (&gi, stmt, GSI_SAME_STMT);
    pending->safe_push ({state.page_default, stmt});
  }

  static void
  xlat_emit_r10a (function *fun, std::vector<xlat_site> *records,
                  auto_vec<translation_site, 16> *sites,
                  hash_set<gimple *> *site_markers,
                  auto_vec<state_definition, 64> *pending,
                  std::vector<xlat_shadow> *shadows)
  {
    if (!xlat_r10a) return;
    for (unsigned int i = 0; i < sites->length (); ++i)
      {
        translation_site &ts = (*sites)[i];
        if (!ts.hit_bb || !ts.model_key || !ts.class_id) continue;
        bool found = false;
        for (const xlat_shadow &state : *shadows)
          if (state.key == ts.model_key && state.class_id == ts.class_id)
            { found = true; break; }
        if (!found)
          {
            tree decl = create_tmp_reg (size_type_node, "svm_xlat_page");
            shadows->push_back ({
              ts.model_key, ts.class_id, ts.model_kind, ts.model_flags,
              get_or_create_ssa_default_def (fun, decl),
              build_all_ones_cst (size_type_node)});
          }
      }
    if (shadows->empty ()) return;

    /* Collect original anchors before adding any counter asm. */
    std::vector<gimple *> clear_anchors;
    std::vector<basic_block> abnormal_bbs;
    basic_block bb;
    FOR_ALL_BB_FN (bb, fun)
      {
        edge e; edge_iterator ei;
        FOR_EACH_EDGE (e, ei, bb->preds)
          if (e->flags & (EDGE_ABNORMAL | EDGE_EH))
            { abnormal_bbs.push_back (bb); break; }
        for (gimple_stmt_iterator gi = gsi_start_bb (bb);
             !gsi_end_p (gi); gsi_next (&gi))
          {
            gimple *stmt = gsi_stmt (gi);
            if (gcall *call = dyn_cast<gcall *> (stmt))
              {
                if (direct_fork_call_p (call))
                  clear_anchors.push_back (stmt);
              }
            else if (gimple_code (stmt) == GIMPLE_ASM &&
                     !site_markers->contains (stmt))
              clear_anchors.push_back (stmt);
          }
      }

    bool any_succ_start = false;
    basic_block first = single_succ (ENTRY_BLOCK_PTR_FOR_FN (fun));
    for (const xlat_shadow &state : *shadows)
      {
        xlat_shadow_start (first, state, pending);
        if (dump_classes && dump_file)
          fprintf (dump_file, "R10A clear key=%u class=%u reason=entry placement=start\n",
                   xlat_key_number (state.key), state.class_id);
        for (gimple *anchor : clear_anchors)
          any_succ_start |= xlat_shadow_after (
              anchor, state, pending,
              is_gimple_call (anchor) ? "fork" : "user-asm");
        for (basic_block abnormal : abnormal_bbs)
          {
            xlat_shadow_start (abnormal, state, pending);
            if (dump_classes && dump_file)
              fprintf (dump_file,
                       "R10A clear key=%u class=%u reason=abnormal placement=start\n",
                       xlat_key_number (state.key), state.class_id);
          }
        if (TREE_CODE (state.key) == SSA_NAME &&
            (state.kind == XLAT_MODEL_LOAD ||
             state.kind == XLAT_MODEL_CALL))
          {
            gimple *def = SSA_NAME_DEF_STMT (state.key);
            if (def && gimple_bb (def))
              any_succ_start |= xlat_shadow_after (
                  def, state, pending, "key-definition");
          }
        else if (TREE_CODE (state.key) == SSA_NAME &&
                 state.kind == XLAT_MODEL_PHI)
          {
            gimple *def = SSA_NAME_DEF_STMT (state.key);
            if (def && gimple_bb (def))
              {
                xlat_shadow_start (gimple_bb (def), state, pending);
                if (dump_classes && dump_file)
                  fprintf (dump_file,
                           "R10A clear key=%u class=%u reason=phi-definition placement=start\n",
                           xlat_key_number (state.key), state.class_id);
              }
          }
      }

    /* bit7 describes the whole function.  R10A clear rows carry the key. */
    if (any_succ_start)
      for (xlat_site &r : *records)
        r.flags |= SVM_XLAT_FLAG_SUCC_START_FUNCTION;

    for (xlat_site &r : *records)
      {
        if (r.reverse) continue;
        translation_site *ts = xlat_translation (sites, r.call);
        if (!ts || !ts->hit_bb || !ts->model_key) continue;
        const xlat_shadow *state = NULL;
        for (const xlat_shadow &candidate : *shadows)
          if (candidate.key == ts->model_key &&
              candidate.class_id == ts->class_id)
            { state = &candidate; break; }
        gcc_assert (state);
        r.class_id = ts->class_id;
        r.flags |= SVM_XLAT_FLAG_MODELLED | ts->model_flags;
        gimple *cond = gsi_stmt (gsi_last_bb (single_pred (ts->hit_bb)));
        /* The rewritten check block ends with this condition. */
        gcc_assert (cond && gimple_code (cond) == GIMPLE_COND);
        tree wouldhit = xlat_bool_before (
            cond, EQ_EXPR, ts->page, state->page_default,
            "svm_xlat_wouldhit");
        if (ts->fits)
          wouldhit = xlat_bool_before (cond, BIT_AND_EXPR,
                                       wouldhit, ts->fits,
                                       "svm_xlat_wouldhit_fit");
        tree shadow_empty = xlat_bool_before (
            cond, EQ_EXPR, state->page_default, state->invalid_page,
            "svm_xlat_empty");
        tree today_page = gimple_assign_rhs2 (
            as_a<gassign *> (SSA_NAME_DEF_STMT (ts->same)));
        tree class_empty = xlat_bool_before (
            cond, EQ_EXPR, today_page, state->invalid_page,
            "svm_xlat_class_empty");
        tree not_class_empty = xlat_bool_not_before (
            cond, class_empty, "svm_xlat_class_live");
        tree lost = xlat_bool_not_before (
            cond, wouldhit, "svm_xlat_hit_lost");
        tree served = xlat_bool_before (
            cond, BIT_AND_EXPR, wouldhit, class_empty,
            "svm_xlat_served_after_reset");
        tree split = xlat_bool_before (
            cond, BIT_AND_EXPR, wouldhit, not_class_empty,
            "svm_xlat_split_wouldhit");

        if (r.flags & SVM_XLAT_FLAG_B_VALUE)
          {
            xlat_insert_before (cond, xlat_increment_asm (
                SVM_XLAT_W_B_FIRST, r, SVM_XLAT_KIND_B_FIRST,
                shadow_empty));
            xlat_insert_at_start (ts->hit_bb, xlat_increment_asm (
                SVM_XLAT_W_B_HIT_LOST, r, SVM_XLAT_KIND_B_HIT_LOST,
                shadow_empty));
          }
        xlat_insert_at_start (ts->hit_bb, xlat_increment_asm (
            SVM_XLAT_W_HIT_LOST, r, SVM_XLAT_KIND_HIT_LOST, lost));
        if (r.flags & SVM_XLAT_FLAG_PHI_SAME_LOADCALL)
          xlat_insert_at_start (ts->hit_bb, xlat_increment_asm (
              SVM_XLAT_W_PHI_SAME_HIT_LOST, r,
              SVM_XLAT_KIND_PHI_SAME_HIT_LOST, shadow_empty));
        xlat_insert_before (ts->call, xlat_increment_asm (
            SVM_XLAT_W_SERVED_AFTER_RESET_S + r.xsc, r,
            SVM_XLAT_KIND_SERVED_AFTER_RESET, served));
        xlat_insert_before (ts->call, xlat_increment_asm (
            SVM_XLAT_W_SPLIT_WOULDHIT, r,
            SVM_XLAT_KIND_SPLIT_WOULDHIT, split));
        xlat_shadow_update (ts->join_bb, *state, ts->page, pending);
        if (dump_classes && dump_file)
          fprintf (dump_file,
                   "R10A site=%u key=%u class=%u kind=%u flags=%u\n",
                   r.source_id, xlat_key_number (ts->model_key),
                   ts->class_id, ts->model_kind, r.flags);
      }
  }

  /* Cause instrumentation runs after all TE-22 decisions and before base
     counter insertion. GCC sees only volatile asms, never helper calls. */
  static gasm *
  xc_frame_asm (tree address, bool entry)
  {
    vec<tree, va_gc> *in = NULL, *out = NULL, *clobbers = NULL;
    tree scratch = make_ssa_name (unsigned_type_node);
    vec_safe_push (out, build_tree_list (
      build_tree_list (NULL_TREE, build_string (3, "=&r")), scratch));
    vec_safe_push (in, build_tree_list (
      build_tree_list (NULL_TREE, build_string (1, "r")), address));
    vec_safe_push (clobbers, build_tree_list (NULL_TREE, build_string (6, "memory")));
    const char *body = entry
      ? "mov.w %0, #0\n\tstr %0, [%1]"
      : "ldr %0, [%1]\n\tand.w %0, %0, #31\n\tlsl.w %0, %0, #8\n\t"
        "ldr r12, [%1]\n\tbic.w r12, r12, #192\n\tbic.w r12, r12, #7936\n\t"
        "orr.w %0, %0, r12\n\tstr %0, [%1]";
    if (!entry) vec_safe_push (clobbers, build_tree_list (NULL_TREE, build_string (3, "r12")));
    std::string text = ".Lsvm_cause_anchor_%=:\n\t";
    text += body;
    text += "\n\t.pushsection .svm_xlat_cause_anchors,\"o?\",%%progbits,.Lsvm_cause_anchor_%=\n\t.balign 4\n\t.long .Lsvm_cause_anchor_%=\n\t.long ";
    text += entry ? "0" : "1";
    text += "\n\t.popsection";
    gasm *a = gimple_build_asm_vec(text.c_str(), in, out, clobbers, NULL);
    gimple_asm_set_volatile(a, true); gimple_asm_set_inline(a, true);
    SSA_NAME_DEF_STMT(scratch) = a;
    return a;
  }

  static gasm *
  xc_fork_taint_asm (tree address, unsigned int meta)
  {
    std::string text = ".Lsvm_cause_anchor_%=:\n\tmov r0, %0\n\tmovw r1, #" + std::to_string(meta & 65535u)
      + "\n\tmovt r1, #" + std::to_string(meta >> 16) + "\n\tbl __svm_xc_taint";
    text += "\n\t.pushsection .svm_xlat_cause_anchors,\"o?\",%%progbits,.Lsvm_cause_anchor_%=\n\t.balign 4\n\t.long .Lsvm_cause_anchor_%=\n\t.long 2\n\t.popsection";
    vec<tree, va_gc> *in = NULL, *clobbers = NULL;
    vec_safe_push(in, build_tree_list(build_tree_list(NULL_TREE, build_string(1,"r")),address));
    for (const char *name : {"r0","r1","r2","r3","r12","lr","cc","memory"})
      vec_safe_push(clobbers, build_tree_list(NULL_TREE, build_string(strlen(name),name)));
    gasm *a = gimple_build_asm_vec(text.c_str(),in,NULL,clobbers,NULL);
    gimple_asm_set_volatile(a,true); gimple_asm_set_inline(a,true);
    return a;
  }

  static void
  xc_after (gimple *anchor, tree address, hash_set<basic_block> *starts, unsigned int meta = 0)
  {
    if (!stmt_ends_bb_p(anchor)) {
      gimple_stmt_iterator gi = gsi_for_stmt(anchor);
      gasm *a = meta ? xc_fork_taint_asm(address,meta) : xc_frame_asm(address, false);
      gsi_insert_after(&gi, a, GSI_NEW_STMT); update_stmt(a);
      return;
    }
    const int bad = EDGE_ABNORMAL | EDGE_EH | EDGE_ABNORMAL_CALL | EDGE_FAKE;
    bool start = is_gimple_call(anchor) && (gimple_call_flags(anchor) & ECF_RETURNS_TWICE);
    edge e; edge_iterator ei;
    FOR_EACH_EDGE(e, ei, gimple_bb(anchor)->succs) if (e->flags & bad) start = true;
    FOR_EACH_EDGE(e, ei, gimple_bb(anchor)->succs) {
      if (e->dest == EXIT_BLOCK_PTR_FOR_FN(cfun)) continue;
      if (start) xc_start(e->dest, address, starts, meta);
      else gsi_insert_on_edge(e, meta ? xc_fork_taint_asm(address,meta) : xc_frame_asm(address, false));
    }
  }

  static void
  xc_start (basic_block bb, tree address, hash_set<basic_block> *starts, unsigned int meta = 0)
  {
    if (starts->contains(bb)) return;
    starts->add(bb);
    gimple_stmt_iterator gi = gsi_after_labels(bb), real = gi;
    while (!gsi_end_p(real) && is_gimple_debug(gsi_stmt(real))) gsi_next(&real);
    if (!gsi_end_p(real) && is_gimple_call(gsi_stmt(real))
        && (gimple_call_flags(gsi_stmt(real)) & ECF_RETURNS_TWICE)) {
      xc_after(gsi_stmt(real), address, starts, meta); return;
    }
    gasm *a = meta ? xc_fork_taint_asm(address,meta) : xc_frame_asm(address, false);
    gsi_insert_before(&gi, a, GSI_SAME_STMT); update_stmt(a);
  }

  static void
  xlat_emit_cause (function *fun, std::vector<xlat_site> *records,
                   auto_vec<translation_site, 16> *sites,
                   hash_set<gimple *> *site_markers)
  {
    if (!xlat_cause) return;
    unsigned int count = 0; bool in_loop = false;
    std::set<unsigned int> classes;
    std::vector<gimple *> taints;
    std::set<basic_block> abnormal;
    bool contains_fork = false;
    for (xlat_site &r : *records) {
      if (r.reverse) continue;
      translation_site *ts = xlat_translation(sites, r.call);
      if (ts && !ts->declined && ts->class_id) classes.insert(ts->class_id);
      if (ts && ts->reuse_bb) continue;
      if (!gimple_bb(r.call)) continue;
      ++count;
      if (gimple_bb(r.call)->loop_father && gimple_bb(r.call)->loop_father->num)
        in_loop = true;
    }
    if (!count) return;
    const unsigned int c = classes.size();
    gcc_assert(c <= 2);
    const unsigned int k = in_loop ? xlat_cause_k : std::min(xlat_cause_k, count);
    tree type = build_array_type_nelts(unsigned_type_node, SVM_XC_FRAME_WORDS(c,k));
    tree frame = create_tmp_var(type, "svm_xcause_frame");
    TREE_ADDRESSABLE(frame) = 1; TREE_THIS_VOLATILE(frame) = 1;
    tree address = build_fold_addr_expr(frame);
    basic_block bb;
    FOR_ALL_BB_FN(bb, fun) {
      edge e; edge_iterator ei;
      FOR_EACH_EDGE(e, ei, bb->preds)
        if (e->flags & (EDGE_ABNORMAL | EDGE_EH)) abnormal.insert(bb);
      for (gimple_stmt_iterator gi = gsi_start_bb(bb); !gsi_end_p(gi); gsi_next(&gi)) {
        gimple *s = gsi_stmt(gi);
        if (gcall *call = dyn_cast<gcall *>(s)) {
          if (direct_fork_call_p(call)) contains_fork = true;
          if (direct_fork_call_p(call) || (gimple_call_flags(call) & ECF_RETURNS_TWICE)) taints.push_back(s);
        } else if (gimple_code(s) == GIMPLE_ASM && !site_markers->contains(s)
                   && !std::strstr(gimple_asm_string(as_a<gasm *>(s)), ".svm_xlat_sites")) taints.push_back(s);
      }
    }
    /* Entry edge, rather than a returns-twice block's continuation. */
    gsi_insert_on_edge(single_succ_edge(ENTRY_BLOCK_PTR_FOR_FN(fun)), xc_frame_asm(address,true));
    hash_set<basic_block> starts;
    /* The same activation address can survive fork in a callee-saved
       register. Every taint in a fork-containing function must be checked,
       including asm/abnormal anchors before or after the fork itself. */
    const unsigned int taint_meta = contains_fork ? SVM_XC_META(0,0,0,c,k,0) : 0;
    for (gimple *s : taints) xc_after(s,address,&starts,taint_meta);
    for (basic_block b : abnormal) xc_start(b,address,&starts,taint_meta);
    gsi_commit_edge_inserts();
    for (xlat_site &r : *records) {
      if (r.reverse || !gimple_bb(r.call)) continue;
      translation_site *ts = xlat_translation(sites,r.call);
      if (ts && ts->reuse_bb) continue;
      bool guarded = ts && ts->hit_bb;
      unsigned int slot = 0;
      if (guarded) slot = std::distance(classes.begin(), classes.find(ts->class_id));
      unsigned int size = guarded ? ts->access_size : 0;
      gcc_assert(!guarded || (size >= 1 && size <= 4096 && slot < c));
      unsigned int meta = SVM_XC_META(guarded,slot,r.xsc,c,k,size);
      std::string text = ".Lsvm_cause_%=:\n\tmov r0, %0\n\tmov r1, %1\n\tmov r2, %2\n\t";
      text += "movw r3, #" + std::to_string(meta & 65535u) + "\n\tmovt r3, #" + std::to_string(meta >> 16);
      text += "\n\tbl __svm_xc_entry\n\t.pushsection .svm_xlat_cause_sites,\"o?\",%%progbits,.Lsvm_cause_%=\n\t.balign 4\n\t.long .Lsvm_cause_%=\n\t.long "
              + std::to_string(r.source_id) + "\n\t.long " + std::to_string(meta)
              + "\n\t.byte " + std::to_string(r.xsc) + ", 0, 0, 0\n\t.popsection";
      vec<tree, va_gc> *in = NULL, *clobbers = NULL;
      for (tree value : {address, gimple_call_arg(r.call, 0), gimple_call_lhs(r.call)})
        vec_safe_push(in, build_tree_list(build_tree_list(NULL_TREE, build_string(1,"r")), value));
      for (const char *name : {"r0","r1","r2","r3","r12","lr","cc","memory"})
        vec_safe_push(clobbers, build_tree_list(NULL_TREE, build_string(strlen(name),name)));
      gasm *a = gimple_build_asm_vec(text.c_str(),in,NULL,clobbers,NULL);
      gimple_asm_set_volatile(a,true); gimple_asm_set_inline(a,true);
      gimple_set_location(a,r.loc);
      gimple_stmt_iterator gi = gsi_for_stmt(r.call);
      gsi_insert_after(&gi,a,GSI_NEW_STMT); update_stmt(a);
    }
    if (dump_file) fprintf(dump_file,"XCAUSE C=%u K=%u bytes=%u sites=%u taints=%zu abnormal=%zu\n",
                            c,k,4*SVM_XC_FRAME_WORDS(c,k),count,taints.size(),abnormal.size());
  }

  static void
  xlat_emit_base (function *fun, std::vector<xlat_site> *records,
                  auto_vec<translation_site, 16> *sites, bool early)
  {
    if (!xlat_counters) return;
    for (xlat_site &r : *records)
      {
        if (r.reverse) continue; /* Runtime words cover reverse calls. */
        translation_site *ts = xlat_translation (sites, r.call);
        r.class_id = ts ? ts->class_id : 0;
        if (early) r.flags |= SVM_XLAT_FLAG_EARLY;
        if (ts && ts->eh_declined)
          r.flags |= SVM_XLAT_FLAG_EH_DECLINED;
        unsigned int base = SVM_XLAT_W_S_HIT + 4 * r.xsc;
        if (ts && ts->hit_bb)
          {
            xlat_insert_at_start (ts->hit_bb,
                xlat_increment_asm (base + SVM_XLAT_KIND_HIT, r,
                                    SVM_XLAT_KIND_HIT));
            xlat_insert_before (ts->call,
                xlat_increment_asm (base + SVM_XLAT_KIND_MISS, r,
                                    SVM_XLAT_KIND_MISS));
          }
        else if (ts && ts->reuse_bb)
          {
            gasm *counter = xlat_increment_asm (
                base + SVM_XLAT_KIND_REUSE, r, SVM_XLAT_KIND_REUSE);
            if (ts->reuse_next && gimple_bb (ts->reuse_next))
              xlat_insert_before (ts->reuse_next, counter);
            else
              {
                gimple_stmt_iterator gi = gsi_last_bb (ts->reuse_bb);
                if (gsi_end_p (gi))
                  xlat_insert_at_start (ts->reuse_bb, counter);
                else
                  {
                    gsi_insert_after (&gi, counter, GSI_NEW_STMT);
                    update_stmt (counter);
                  }
              }
          }
        else if (gimple_bb (r.call))
          xlat_insert_before (r.call,
              xlat_increment_asm (base + SVM_XLAT_KIND_CALL, r,
                                  SVM_XLAT_KIND_CALL));
        if (dump_classes && dump_file)
          fprintf (dump_file,
                   "XLAT id=%u xsc=%u class=%u flags=%u\n",
                   r.source_id, r.xsc, r.class_id, r.flags);
      }
  }

  /* Atomic builtins become memory accesses during RTL expansion, after the
     load/store walker has run.  Rebase their memory operands now; the atomic
     operation and its memory-order arguments remain GCC's responsibility.
     Keep these translations out of same-page elision.  */
  static void instrument_atomic_call (gimple *stmt,
                                      instrumentation_context *context)
  {
    gcall *call = dyn_cast<gcall *> (stmt);
    if (!call)
      return;
    unsigned int size = 0, count = 1;
    if (gimple_call_internal_p (call, IFN_ATOMIC_COMPARE_EXCHANGE))
      {
        /* The internal form takes the expected value itself. */
        HOST_WIDE_INT width = tree_to_shwi (gimple_call_arg (call, 3)) & 255;
        if (width <= 0 || width > 16)
          return;
        size = width;
      }
    else
      {
        tree decl = gimple_call_fndecl (call);
        if (libc_local_translator && decl && DECL_NAME (decl)
            && gimple_call_num_args (call) == 8
            && std::strcmp (IDENTIFIER_POINTER (DECL_NAME (decl)),
                            "__syscall_cp_asm") == 0)
          {
            tree arg = gimple_call_arg (call, 0);
            if (POINTER_TYPE_P (TREE_TYPE (arg)))
              size = int_size_in_bytes (integer_type_node);
          }
        if (!size && (!decl || !fndecl_built_in_p (decl, BUILT_IN_NORMAL)
                      || !DECL_NAME (decl)))
          return;
        if (!size)
          {
            const char *name = IDENTIFIER_POINTER (DECL_NAME (decl));
            if (std::strncmp (name, "__atomic_", 9) != 0
                && std::strncmp (name, "__sync_", 7) != 0)
              return;

            const char *suffix = std::strrchr (name, '_');
            if (suffix)
              {
                if (std::strcmp (suffix, "_1") == 0) size = 1;
                else if (std::strcmp (suffix, "_2") == 0) size = 2;
                else if (std::strcmp (suffix, "_4") == 0) size = 4;
                else if (std::strcmp (suffix, "_8") == 0) size = 8;
                else if (std::strcmp (suffix, "_16") == 0) size = 16;
              }
            if (std::strcmp (name, "__atomic_test_and_set") == 0
                || std::strcmp (name, "__atomic_clear") == 0)
              size = 1;
            /* compare_exchange also reads and, on failure, writes *expected.
               Desired pointer values in pointer atomics are data, not accesses. */
            count = std::strncmp (name, "__atomic_compare_exchange_",
                                               26) == 0 ? 2 : 1;
          }
      }
    if (!size || !gimple_call_num_args (call))
      return;
    for (unsigned int i = 0; i < count; ++i)
      {
        tree arg = gimple_call_arg (call, i);
        if (!POINTER_TYPE_P (TREE_TYPE (arg)))
          continue;
        tree raw = force_gimple_operand_gsi (
            context->gsi, fold_convert (const_ptr_type_node, arg),
            true, NULL_TREE, true, GSI_SAME_STMT);
        gcall *translation = gimple_build_call (get_sv_virt2phys_decl (), 2,
            raw, build_int_cst (size_type_node, size));
        tree phys = make_ssa_name (ptr_type_node, translation);
        gimple_call_set_lhs (translation, phys);
        gimple_set_location (translation, gimple_location (stmt));
        gsi_insert_before (context->gsi, translation, GSI_SAME_STMT);
        update_stmt (translation);
        tree typed = force_gimple_operand_gsi (
            context->gsi, fold_convert (TREE_TYPE (arg), phys),
            true, NULL_TREE, true, GSI_SAME_STMT);
        gimple_call_set_arg (call, i, typed);
        if (xlat_counters || dump_classes)
          context->xlat->push_back ({translation, raw,
              gimple_location (stmt), 0x80000000u | next_xlat_source_id++,
              0, SVM_XLAT_XSC_O, 0, SVM_XLAT_FLAG_NOT_ELIGIBLE, false});
      }
    update_stmt (call);
  }

/* An "m" constraint alone also admits address-only instructions. */
static void instrument_atomic_asm (gimple *stmt,
                                   instrumentation_context *context)
{
#if defined (TARGET_80387) && defined (TARGET_64BIT)
  if (!libc_local_translator || gimple_code (stmt) != GIMPLE_ASM)
    return;
  gasm *asm_stmt = as_a<gasm *> (stmt);
  const char *code = gimple_asm_string (asm_stmt);
  static const char *const templates[] = {
    "lock ; cmpxchg %3, %1",
    "xchg %0, %1",
    "lock ; xadd %0, %1",
    "lock ; and %1, %0",
    "lock ; or %1, %0",
    "lock ; incl %0",
    "lock ; decl %0",
    "mov %1, %0 ; lock ; orl $0,(%%rsp)",
  };
  bool supported = false;
  for (const char *pattern : templates)
    if (!strcmp (code, pattern))
      supported = true;
  if (!supported)
    return;

  tree original = NULL_TREE, replacement = NULL_TREE;
  for (unsigned int output = 0; output < 2; ++output)
    {
      unsigned int count = output ? gimple_asm_noutputs (asm_stmt)
                                  : gimple_asm_ninputs (asm_stmt);
      for (unsigned int i = 0; i < count; ++i)
        {
          tree op = output ? gimple_asm_output_op (asm_stmt, i)
                           : gimple_asm_input_op (asm_stmt, i);
          const char *constraint
            = TREE_STRING_POINTER (TREE_VALUE (TREE_PURPOSE (op)));
          if (strcmp (constraint, output ? "=m" : "m") != 0)
            continue;
          tree ref = TREE_VALUE (op);
          if (original && operand_equal_p (original, ref, OEP_MATCH_SIDE_EFFECTS))
            {
              TREE_VALUE (op) = replacement;
              continue;
            }
          HOST_WIDE_INT size = int_size_in_bytes (TREE_TYPE (ref));
          if (size <= 0 || size > 8 || (!handled_component_p (ref) && TREE_CODE (ref) != MEM_REF
                                && !DECL_P (ref)))
            {
              error_at (gimple_location (stmt),
                        "SVM musl atomic asm has an unsupported memory operand");
              return;
            }
          tree addr = force_gimple_operand_gsi (
              context->gsi, fold_convert (const_ptr_type_node,
                                         build_fold_addr_expr (ref)),
              true, NULL_TREE, true, GSI_SAME_STMT);
          gcall *translate = gimple_build_call (get_sv_virt2phys_decl (), 2,
              addr, build_int_cst (size_type_node, size));
          tree physical = make_ssa_name (ptr_type_node, translate);
          gimple_call_set_lhs (translate, physical);
          gimple_set_location (translate, gimple_location (stmt));
          gsi_insert_before (context->gsi, translate, GSI_SAME_STMT);
          update_stmt (translate);
          original = ref;
          tree pointer_type = build_pointer_type (TREE_TYPE (ref));
          replacement = build2 (MEM_REF, TREE_TYPE (ref), physical,
                                build_int_cst (pointer_type, 0));
          TREE_THIS_VOLATILE (replacement) = TREE_THIS_VOLATILE (ref);
          TREE_VALUE (op) = replacement;
        }
    }
  update_stmt (stmt);
#endif
}

/* musl's x86-64 __clone writes below the aligned stack top before
   entering the kernel, and passes the same address to the syscall.  */
static void instrument_clone_stack(gimple *stmt,
                                   instrumentation_context *context)
{
#if !defined (TARGET_80387) || !defined (TARGET_64BIT)
  return;
#else
  if (!TARGET_64BIT || POINTER_SIZE != 64)
    return;
  if (!libc_local_translator || !is_gimple_call (stmt))
    return;
  gcall *call = as_a<gcall *> (stmt);
  tree decl = gimple_call_fndecl (call);
  if (!decl || !DECL_NAME (decl)
      || std::strcmp (IDENTIFIER_POINTER (DECL_NAME (decl)), "__clone") != 0
      || gimple_call_num_args (call) != 4
      || std::strcmp (IDENTIFIER_POINTER (DECL_NAME (current_function_decl)),
                      "posix_spawn") != 0)
    return;

  tree stack = gimple_call_arg (call, 1);
  if (!POINTER_TYPE_P (TREE_TYPE (stack)))
    return;
  tree width = build_int_cst (size_type_node, 16);
  tree top = fold_build2 (BIT_AND_EXPR, size_type_node,
                         fold_convert (size_type_node, stack),
                         build_int_cst (size_type_node, -16));
  tree slot = fold_build2 (MINUS_EXPR, size_type_node, top, width);
  tree addr = force_gimple_operand_gsi (
      context->gsi, fold_convert (const_ptr_type_node, slot),
      true, NULL_TREE, true, GSI_SAME_STMT);
  gcall *translate = gimple_build_call (get_sv_virt2phys_decl (), 2,
                                       addr, width);
  tree physical = make_ssa_name (ptr_type_node, translate);
  gimple_call_set_lhs (translate, physical);
  gimple_set_location (translate, gimple_location (stmt));
  gsi_insert_before (context->gsi, translate, GSI_SAME_STMT);
  update_stmt (translate);
  tree converted = fold_build2 (POINTER_PLUS_EXPR, ptr_type_node,
                                physical, width);
  converted = force_gimple_operand_gsi (
      context->gsi, fold_convert (TREE_TYPE (stack), converted),
      true, NULL_TREE, true, GSI_SAME_STMT);
  gimple_call_set_arg (call, 1, converted);
  update_stmt (call);
#endif
}

/* Keep builtin va_copy semantics; only descriptor addresses need rebasing. */
static void instrument_va_copy(gimple *stmt, instrumentation_context *context)
{
	gimple *call = stmt;
	tree decl, object_type, list_type;
	HOST_WIDE_INT size;

	if (!is_gimple_call(call) || gimple_call_internal_p(call))
		return;
	decl = gimple_call_fndecl(call);
	if (!decl || !fndecl_built_in_p(decl, BUILT_IN_NORMAL) ||
	    DECL_FUNCTION_CODE(decl) != BUILT_IN_VA_COPY)
		return;
	list_type = TYPE_MAIN_VARIANT(va_list_type_node);
	object_type = list_type;
	if (TREE_CODE(object_type) == ARRAY_TYPE)
		object_type = TYPE_MAIN_VARIANT(TREE_TYPE(object_type));
	size = int_size_in_bytes(va_list_type_node);
	if (size <= 0 || gimple_call_num_args(call) != 2) {
		error_at(gimple_location(call),
			 "SVM plugin cannot translate this %<va_copy%> ABI");
		return;
	}
	for (unsigned int i = 0; i < 2; i++) {
		tree argument = gimple_call_arg(call, i);
		tree type = TREE_TYPE(argument);
		tree pointer, physical, converted, pointed_type = NULL_TREE;
		gcall *translate;

		/* A by-value source can reside in a register or on the local stack. */
		if (i == 1 && types_compatible_p(type, list_type) &&
		    (is_gimple_reg_type(type) || is_local_stack_decl(argument)))
			continue;
		if (POINTER_TYPE_P(type))
			pointed_type = TYPE_MAIN_VARIANT(TREE_TYPE(type));
		if (!pointed_type || (pointed_type != object_type && pointed_type != list_type)) {
			error_at(gimple_location(call),
				 "SVM plugin cannot translate this %<va_copy%> operand");
			return;
		}
		pointer = fold_convert(const_ptr_type_node, argument);
		pointer = force_gimple_operand_gsi(context->gsi, pointer, true,
						   NULL_TREE, true, GSI_SAME_STMT);
		translate = gimple_build_call(get_sv_virt2phys_decl(), 2, pointer,
					      build_int_cst(size_type_node, size));
		gimple_set_location(translate, gimple_location(call));
		physical = make_ssa_name(ptr_type_node, translate);
		gimple_call_set_lhs(translate, physical);
		gsi_insert_before(context->gsi, translate, GSI_SAME_STMT);
		update_stmt(translate);
		converted = fold_convert(type, physical);
		converted = force_gimple_operand_gsi(context->gsi, converted,
						     true, NULL_TREE, true, GSI_SAME_STMT);
		gimple_call_set_arg(call, i, converted);
		if (xlat_counters || dump_classes)
			context->xlat->push_back({translate, pointer,
				gimple_location(stmt), 0x80000000u | next_xlat_source_id++,
				0, SVM_XLAT_XSC_O, 0, SVM_XLAT_FLAG_NOT_ELIGIBLE, false});
	}
	update_stmt(call);
}

static void insert_translated_part(gimple *stmt, gassign *part,
				   instrumentation_context *context)
{
	gimple_set_location(part, gimple_location(stmt));
	gsi_insert_before(context->gsi, part, GSI_SAME_STMT);
	update_stmt(part);

	gimple_stmt_iterator part_gsi = gsi_for_stmt(part);
	instrumentation_context part_context = *context;

	part_context.gsi = &part_gsi;
	walk_stmt_load_store_addr_ops(part, &part_context, on_load,
				      on_store, on_addr);
}

static tree materialize_scalar(tree value, instrumentation_context *context)
{
	return force_gimple_operand_gsi(context->gsi, value, true, NULL_TREE,
					 true, GSI_SAME_STMT);
}

/* Split before translating so each piece uses its own page's backing. */
static void split_scalar_access(gimple *stmt, instrumentation_context *context)
{
	tree lhs, rhs, ref, base, type, addr, bits_type, bits;
	HOST_WIDE_INT size, width;
	unsigned long long displacement = 0;
	unsigned int align, low_bit = 0, consumed = 0;
	bool store, bitfield;

	if (BYTES_BIG_ENDIAN || !is_gimple_assign(stmt) ||
	    !gimple_assign_single_p(stmt) || gimple_has_volatile_ops(stmt) ||
	    stmt_could_throw_p(cfun, stmt))
		return;
	lhs = gimple_assign_lhs(stmt);
	rhs = gimple_assign_rhs1(stmt);
	store = is_gimple_val(rhs) && !is_gimple_reg(lhs);
	if (!store && !gimple_assign_load_p(stmt))
		return;
	ref = store ? lhs : rhs;
	type = TREE_TYPE(ref);
	if (!(INTEGRAL_TYPE_P(type) || POINTER_TYPE_P(type) ||
	      SCALAR_FLOAT_TYPE_P(type)) || TYPE_ATOMIC(type) ||
	    TYPE_VOLATILE(type) || TREE_THIS_VOLATILE(ref) ||
	    reverse_storage_order_for_component_p(ref))
		return;
	base = get_base_address(ref);
	if (!base || TREE_CODE(base) != MEM_REF || is_local_stack_decl(base))
		return;

	bitfield = is_bitfield_reference(ref);
	if (bitfield) {
		tree container = TREE_CODE(ref) == COMPONENT_REF ?
				 DECL_BIT_FIELD_TYPE(TREE_OPERAND(ref, 1)) :
				 TREE_TYPE(TREE_OPERAND(ref, 0));
		bitfield_access field;

		if (!container || int_size_in_bytes(container) != 8 ||
		    !INTEGRAL_TYPE_P(type) || !get_bitfield_access(ref, &field) ||
		    field.bitsize > 64)
			return;
		size = field.storage_size;
		width = field.bitsize;
		low_bit = field.low_bit;
		addr = field.storage_addr;
		bits_type = unsigned_intDI_type_node;
		align = get_object_alignment(field.inner) / BITS_PER_UNIT;
		if (tree_fits_shwi_p(field.storage_offset))
			displacement = tree_to_shwi(field.storage_offset);
		else
			align = 1;
	} else {
		size = int_size_in_bytes(type);
		if (size != 2 && size != 4 && size != 8)
			return;
		align = get_object_alignment(ref) / BITS_PER_UNIT;
		/* ARM permits an eight-byte access at four-byte alignment. */
		if (size <= 4 && align >= size)
			return;
		width = size * BITS_PER_UNIT;
		addr = build_fold_addr_expr(ref);
		bits_type = size == 8 ? unsigned_intDI_type_node :
			    size == 4 ? unsigned_intSI_type_node : unsigned_intHI_type_node;
	}
	addr = materialize_scalar(fold_convert(ptr_type_node, addr), context);
	bits = build_zero_cst(bits_type);
	if (store) {
		bits = SCALAR_FLOAT_TYPE_P(type) ?
		       fold_build1(VIEW_CONVERT_EXPR, bits_type, rhs) :
		       fold_convert(bits_type, rhs);
		bits = materialize_scalar(bits, context);
	}
	for (HOST_WIDE_INT offset = 0; offset < size;) {
		HOST_WIDE_INT remaining = size - offset;
		unsigned long long at = displacement + offset;
		unsigned int step = 1, low = offset ? 0 : low_bit;
		unsigned int take;
		unsigned long long mask;
		tree part_type, part_addr, mem, part, shift;

		if (align >= 4 && at % 4 == 0 && remaining >= 4)
			step = 4;
		else if (align >= 2 && at % 2 == 0 && remaining >= 2)
			step = 2;
		take = MIN(width - consumed, step * BITS_PER_UNIT - low);
		mask = (1ULL << take) - 1;
		part_type = step == 4 ? unsigned_intSI_type_node :
			    step == 2 ? unsigned_intHI_type_node : unsigned_char_type_node;
		part_addr = materialize_scalar(fold_build_pointer_plus_hwi(addr, offset),
					       context);
		mem = build2(MEM_REF, part_type, part_addr, build_int_cst(ptr_type_node, 0));
		shift = build_int_cst(integer_type_node, consumed);

		if (store) {
			part = fold_build2(RSHIFT_EXPR, bits_type, bits, shift);
			part = fold_build2(BIT_AND_EXPR, part_type,
					   fold_convert(part_type, part),
					   build_int_cst(part_type, mask));
			part = fold_build2(LSHIFT_EXPR, part_type, part,
					   build_int_cst(integer_type_node, low));
			if (low || take != step * BITS_PER_UNIT) {
				tree previous = make_ssa_name(part_type);

				insert_translated_part(stmt,
					gimple_build_assign(previous, unshare_expr(mem)),
					context);
				previous = fold_build2(BIT_AND_EXPR, part_type, previous,
						       build_int_cst(part_type, ~(mask << low)));
				part = fold_build2(BIT_IOR_EXPR, part_type, part, previous);
			}
			part = materialize_scalar(part, context);
			if (offset + step == size) {
				gimple_assign_set_lhs(stmt, mem);
				gimple_assign_set_rhs_from_tree(context->gsi, part);
				update_stmt(gsi_stmt(*context->gsi));
				return;
			}
			insert_translated_part(stmt, gimple_build_assign(mem, part), context);
		} else {
			part = make_ssa_name(part_type);
			insert_translated_part(stmt, gimple_build_assign(part, mem), context);
			part = fold_build2(RSHIFT_EXPR, part_type, part,
					   build_int_cst(integer_type_node, low));
			part = fold_build2(BIT_AND_EXPR, part_type, part,
					   build_int_cst(part_type, mask));
			part = fold_build2(LSHIFT_EXPR, bits_type,
					   fold_convert(bits_type, part), shift);
			bits = materialize_scalar(fold_build2(BIT_IOR_EXPR, bits_type,
							     bits, part), context);
		}
		offset += step;
		consumed += take;
	}
	if (bitfield && !TYPE_UNSIGNED(type) && width < 64)
		bits = fold_convert(build_nonstandard_integer_type(width, 0), bits);
	bits = SCALAR_FLOAT_TYPE_P(type) ?
	       fold_build1(VIEW_CONVERT_EXPR, type, bits) : fold_convert(type, bits);
	bits = materialize_scalar(bits, context);
	gimple_assign_set_rhs_from_tree(context->gsi, bits);
	update_stmt(gsi_stmt(*context->gsi));
}

  virtual unsigned int execute (function *fun) override
  {
    if (te22_note_probe_only)
      {
        basic_block note_bb;
        FOR_ALL_BB_FN (note_bb, fun)
          for (gimple_stmt_iterator note_gsi = gsi_start_bb (note_bb);
               !gsi_end_p (note_gsi); gsi_next (&note_gsi))
            if (gimple_code (gsi_stmt (note_gsi)) == GIMPLE_ASM)
              append_te22_asm_record (as_a<gasm *> (gsi_stmt (note_gsi)));
        return 0;
      }
    auto_vec<translation_site, 16> sites;
    std::vector<xlat_site> xlat;
    hash_set<gimple *> site_markers;
    std::map<tree, tree> pre_rewrite_load_bases;
    basic_block bb;
    FOR_ALL_BB_FN (bb, fun)
      {
	gimple_stmt_iterator gsi;
        instrumentation_context phi_context = {NULL, &sites, &site_markers,
                                               &pre_rewrite_load_bases,
                                               &xlat, !run_at_o0};
        if (phi_context.optimized)
          instrument_phi_addr_args (bb, &phi_context);

	for (gsi = gsi_start_bb (bb); !gsi_end_p (gsi); gsi_next (&gsi))
	  {
	    gimple *stmt = gsi_stmt (gsi);
	    instrumentation_context context = {&gsi, &sites, &site_markers,
                                               &pre_rewrite_load_bases,
                                               &xlat, !run_at_o0};

            if (emit_te22_resets && te22_reset_set_enabled && !run_at_o0
                && gimple_code (stmt) == GIMPLE_ASM)
              append_te22_asm_record (as_a<gasm *> (stmt));
            else if ((emit_site_records || warn_uncovered)
                     && gimple_code (stmt) == GIMPLE_ASM)
              report_inline_asm_record_gap (stmt);

            /* GCC requires returns-twice calls to remain the first real
               statement in their block.  Their ABI operands are not normal
               memory accesses and are covered by the continuation reset. */
            if (is_gimple_call (stmt)
                && (gimple_call_flags (stmt) & ECF_RETURNS_TWICE))
              continue;

		if (instrument_aggregate_copy(stmt, &context))
			continue;
	    split_scalar_access(stmt, &context);
	    stmt = gsi_stmt(gsi);
	    instrument_folded_mem_ref_addrs (stmt, &context);
	    walk_stmt_load_store_addr_ops (stmt, &context, on_load,
					   on_store, on_addr);
	    instrument_remaining_addrs (stmt, &context);
	    instrument_atomic_call (stmt, &context);
	    instrument_clone_stack (stmt, &context);
	    instrument_atomic_asm (stmt, &context);
		instrument_va_copy(stmt, &context);

	  }
      }

    /* Commit only after the walk: inserted pa_raw inputs must stay raw.
       Edge splitting invalidates dominance before elision uses it. */
    if (!run_at_o0)
      {
        gsi_commit_edge_inserts ();
        free_dominance_info (CDI_DOMINATORS);
        free_dominance_info (CDI_POST_DOMINATORS);
      }
    if (xlat_counters)
      xlat_classify (&xlat);
    if (xlat_r10a)
      xlat_model_classify (&sites, &pre_rewrite_load_bases);
    unsigned int n_bindings = 0;
    if (elide_samepage)
      run_samepage_elision (fun, sites, &site_markers,
                            &pre_rewrite_load_bases, &n_bindings);
    xlat_dump_decisions (fun, &xlat, &sites, &site_markers);
    auto_vec<state_definition, 64> shadow_pending;
    std::vector<xlat_shadow> shadows;
    xlat_emit_r10a (fun, &xlat, &sites, &site_markers,
                    &shadow_pending, &shadows);
    xlat_emit_cause (fun, &xlat, &sites, &site_markers);
    xlat_emit_base (fun, &xlat, &sites, run_at_o0);
    if (binding_counters)
      bindings_emit (fun, n_bindings);
    if (xlat_counters)
      {
        if (xlat_r10a)
          {
            gsi_commit_edge_inserts ();
            free_dominance_info (CDI_DOMINATORS);
            free_dominance_info (CDI_POST_DOMINATORS);
            for (unsigned int i = 0; i < shadow_pending.length (); ++i)
              {
                create_new_def_for (shadow_pending[i].old_name,
                                    shadow_pending[i].stmt, NULL);
                update_stmt (shadow_pending[i].stmt);
              }
            for (const xlat_shadow &state : shadows)
              SSA_NAME_DEF_STMT (state.page_default) = gimple_build_nop ();
          }
        mark_virtual_operands_for_renaming (fun);
        update_ssa (xlat_r10a ? TODO_update_ssa_full_phi
                              : TODO_update_ssa_only_virtuals);
      }

    /* Merged contract: the base instrumentation only adds virtual
       operands (o2s1 / .svm_sites markers), so only_virtuals suffices;
       the same-page elision rewrites real SSA and needs full-PHI
       renaming, which subsumes the virtual-only update.  */
    return (run_at_o0 ? 0 : TODO_cleanup_cfg)
           | (elide_samepage ? TODO_update_ssa_full_phi
                          : TODO_update_ssa_only_virtuals);
  }

  virtual software_virtual_memory_pass *clone () override
  {
    // We do not clone ourselves
    return this;
  }
};

const pass_data svm_site_association_pass_data = {
  RTL_PASS,
  "svm_site_association",
  OPTGROUP_NONE,
  TV_NONE,
  PROP_rtl,
  0,
  0,
  0,
  0
};

/* Count MEMs whose effective address uses POINTER.  Stopping below each MEM
   avoids counting any target-specific nested address representation twice.  */
static unsigned int
count_pointer_mems (rtx expression, rtx pointer)
{
  if (!expression)
    return 0;

  unsigned int count = 0;
  subrtx_iterator::array_type array;
  FOR_EACH_SUBRTX (iter, array, expression, ALL)
    {
      const_rtx part = *iter;
      if (!MEM_P (part))
        continue;
      if (reg_overlap_mentioned_p (pointer, XEXP (part, 0)))
        ++count;
      iter.skip_subrtxes ();
    }
  return count;
}

static unsigned int
count_directional_pointer_mems (rtx pattern, rtx pointer,
                                unsigned int access_kind)
{
  unsigned int count = 0;
  if (GET_CODE (pattern) == SET)
    return count_pointer_mems (access_kind == SVM_SITE_LOAD
                               ? SET_SRC (pattern) : SET_DEST (pattern),
                               pointer);

  if (GET_CODE (pattern) != PARALLEL)
    return 0;
  for (int i = 0; i < XVECLEN (pattern, 0); ++i)
    {
      rtx element = XVECEXP (pattern, 0, i);
      if (GET_CODE (element) == SET)
        count += count_pointer_mems (access_kind == SVM_SITE_LOAD
                                     ? SET_SRC (element) : SET_DEST (element),
                                     pointer);
    }
  return count;
}

static bool
parse_site_access_kind (const char *asm_template, unsigned int *access_kind)
{
  const char *first_short = std::strstr (asm_template, "\t.short ");
  const char *access_short
    = first_short ? std::strstr (first_short + 1, "\t.short ") : NULL;
  unsigned int access_size = 0;
  unsigned int kind = 0;
  if (!access_short
      || std::sscanf (access_short, "\t.short %u\n\t.byte %u,",
                      &access_size, &kind) != 2
      || access_size == 0
      || (kind != SVM_SITE_LOAD && kind != SVM_SITE_STORE))
    return false;
  *access_kind = kind;
  return true;
}

static rtx_insn *
find_exact_site_access (rtx_insn *marker, rtx pointer,
                        unsigned int access_kind)
{
  for (rtx_insn *candidate = NEXT_INSN (marker); candidate;
       candidate = NEXT_INSN (candidate))
    {
      if (!INSN_P (candidate) || DEBUG_INSN_P (candidate))
        continue;

      rtx pattern = PATTERN (candidate);
      if (reg_referenced_p (pointer, pattern))
        {
          unsigned int total = count_pointer_mems (pattern, pointer);
          unsigned int directional
            = count_directional_pointer_mems (pattern, pointer, access_kind);
          if (NONJUMP_INSN_P (candidate) && total == 1
              && directional == 1)
            return candidate;

          /* Reload can materialize a hard-register copy between the tied
             identity asm and the access.  Following a pure copy is safe: the
             marker emits no text bytes, and moving its label past the copy
             does not change the final machine instruction stream.  */
          rtx set = single_set (candidate);
          if (total == 0 && set
              && (REG_P (SET_DEST (set)) || SUBREG_P (SET_DEST (set)))
              && rtx_equal_p (SET_SRC (set), pointer))
            {
              pointer = SET_DEST (set);
              continue;
            }
          return NULL;
        }
      if (reg_set_p (pointer, candidate))
        return NULL;
    }
  return NULL;
}

static bool
mark_site_template_exact (rtx asm_operands)
{
  const char *asm_template = ASM_OPERANDS_TEMPLATE (asm_operands);
  const char *flag_line = std::strstr (
      asm_template, "\t.byte 0\n\t.popsection\n");
  if (!flag_line)
    return false;

  const char *flag = flag_line + std::strlen ("\t.byte ");
  char *updated = const_cast<char *> (ggc_strdup (asm_template));
  updated[flag - asm_template]
    = static_cast<char> ('0' + SVM_SITE_ASSOCIATION_EXACT);
  ASM_OPERANDS_TEMPLATE (asm_operands) = updated;
  return true;
}

/* Stage the libc ABI buffer on the caller's native stack. Run before CFG
   construction so GCC sees the original returns-twice call and both edges. */
struct svm_jump_buffer_pass : gimple_opt_pass
{
  explicit svm_jump_buffer_pass (gcc::context *ctxt)
      : gimple_opt_pass (data, ctxt) {}
  static const pass_data data;

  unsigned int execute (function *fun) override
  {
    gimple_seq body = gimple_body (fun->decl);
#ifdef TARGET_ARM
    /* Translate once before the exclusive sequence, including its retries. */
    tree arg = DECL_ARGUMENTS (fun->decl);
    bool load_linked = false, store_conditional = false;
    if (libc_local_translator && TARGET_HAVE_LDREX && arg
        && POINTER_TYPE_P (TREE_TYPE (arg)))
      for (gimple_stmt_iterator it = gsi_start (body);
           !gsi_end_p (it); gsi_next (&it))
        {
          gcall *call = dyn_cast<gcall *> (gsi_stmt (it));
          tree decl = call ? gimple_call_fndecl (call) : NULL_TREE;
          if (!decl || !DECL_NAME (decl) || !gimple_call_num_args (call)
              || gimple_call_arg (call, 0) != arg)
            continue;
          const char *name = IDENTIFIER_POINTER (DECL_NAME (decl));
          load_linked |= !strcmp (name, "a_ll");
          store_conditional |= !strcmp (name, "a_sc");
        }
    if (load_linked && store_conditional)
      {
        tree type = TREE_TYPE (arg);
        tree raw = create_tmp_var (const_ptr_type_node, "svm_atomic_raw");
        tree translated = create_tmp_var (ptr_type_node, "svm_atomic_addr");
        gimple_stmt_iterator first = gsi_start (body);
        gsi_insert_before (&first, gimple_build_assign (raw, NOP_EXPR, arg),
                           GSI_SAME_STMT);
        gcall *call = gimple_build_call (
            software_virtual_memory_pass::get_sv_virt2phys_decl (), 2, raw,
            build_int_cst (size_type_node,
                           int_size_in_bytes (TREE_TYPE (type))));
        gimple_call_set_lhs (call, translated);
        gsi_insert_before (&first, call, GSI_SAME_STMT);
        gsi_insert_before (&first, gimple_build_assign (arg, NOP_EXPR, translated),
                           GSI_SAME_STMT);
        gimple_set_body (fun->decl, body);
      }
#endif
    if (!jump_buffer_staging)
      return 0;

    for (gimple_stmt_iterator it = gsi_start (body);
         !gsi_end_p (it); gsi_next (&it))
      {
        gcall *call = dyn_cast<gcall *> (gsi_stmt (it));
        tree decl = call ? gimple_call_fndecl (call) : NULL_TREE;
        if (!decl || !DECL_NAME (decl) || !gimple_call_num_args (call))
          continue;
        const char *name = IDENTIFIER_POINTER (DECL_NAME (decl));
        bool save = !strcmp (name, "setjmp") || !strcmp (name, "_setjmp")
                    || !strcmp (name, "sigsetjmp") || !strcmp (name, "__sigsetjmp");
        bool restore = !strcmp (name, "longjmp") || !strcmp (name, "_longjmp")
                       || !strcmp (name, "siglongjmp");
        if (!save && !restore)
          continue;
        tree original = gimple_call_arg (call, 0);
        tree args = TYPE_ARG_TYPES (TREE_TYPE (decl));
        tree pointer = args ? TREE_VALUE (args) : TREE_TYPE (original);
        if (!POINTER_TYPE_P (pointer))
          continue;
        tree type = TREE_TYPE (pointer);
        if (TREE_CODE (type) != RECORD_TYPE)
          continue;
        tree type_name = TYPE_NAME (type);
        if (type_name && TREE_CODE (type_name) == TYPE_DECL)
          type_name = DECL_NAME (type_name);
        if (!type_name || TREE_CODE (type_name) != IDENTIFIER_NODE
            || strcmp (IDENTIFIER_POINTER (type_name), "__jmp_buf_tag"))
          continue;
        HOST_WIDE_INT size = int_size_in_bytes (type);
        if (size <= 0)
          continue;
        tree scratch = create_tmp_var (type, "svm_jump_buffer");
        TREE_ADDRESSABLE (scratch) = 1;
        tree native = build_fold_addr_expr (scratch);
        gimple_call_set_arg (call, 0, native);
        gcall *copy = gimple_build_call (software_virtual_memory_pass::svm_aggregate_copy_decl (), 3,
            save ? original : native, save ? native : original,
            build_int_cst (size_type_node, size));
        gimple_set_location (copy, gimple_location (call));
        if (restore)
          {
            gsi_insert_before (&it, copy, GSI_SAME_STMT);
            continue;
          }
        tree destination = gimple_call_lhs (call);
        tree result = create_tmp_var (TREE_TYPE (TREE_TYPE (decl)),
                                      "svm_jump_result");
        gimple_call_set_lhs (call, result);
        tree initial = create_artificial_label (gimple_location (call));
        tree done = create_artificial_label (gimple_location (call));
        gsi_insert_after (&it, gimple_build_cond (EQ_EXPR, result,
                          build_zero_cst (TREE_TYPE (result)), initial, done),
                          GSI_NEW_STMT);
        gsi_insert_after (&it, gimple_build_label (initial), GSI_NEW_STMT);
        gsi_insert_after (&it, copy, GSI_NEW_STMT);
        gsi_insert_after (&it, gimple_build_label (done), GSI_NEW_STMT);
        if (destination)
          gsi_insert_after (&it, gimple_build_assign (destination, result),
                            GSI_NEW_STMT);
      }
    gimple_set_body (fun->decl, body);
    return 0;
  }
};
const pass_data svm_jump_buffer_pass::data = {
  GIMPLE_PASS, "svm_jump_buffer", OPTGROUP_NONE, TV_NONE, 0, 0, 0, 0, 0
};

struct svm_site_association_pass : rtl_opt_pass
{
  svm_site_association_pass (gcc::context *ctx)
    : rtl_opt_pass (svm_site_association_pass_data, ctx)
  {}

  bool gate (function *) final override
  {
    return emit_site_records;
  }

  unsigned int execute (function *) final override
  {
    for (rtx_insn *marker = get_insns (); marker;)
      {
        rtx_insn *next = NEXT_INSN (marker);
        if (!NONJUMP_INSN_P (marker))
          {
            marker = next;
            continue;
          }

        rtx asm_operands = extract_asm_operands (PATTERN (marker));
        const char *asm_template
          = asm_operands ? ASM_OPERANDS_TEMPLATE (asm_operands) : NULL;
        if (!asm_template
            || !std::strstr (asm_template, "\t.pushsection .svm_sites,")
            || !std::strstr (asm_template, "\t.byte 0\n\t.popsection\n"))
          {
            marker = next;
            continue;
          }

        unsigned int access_kind = 0;
        rtx set = single_set (marker);
        rtx pointer = set ? SET_DEST (set) : NULL_RTX;
        rtx_insn *access = NULL;
        if (pointer && (REG_P (pointer) || SUBREG_P (pointer))
            && parse_site_access_kind (asm_template, &access_kind))
          access = find_exact_site_access (marker, pointer, access_kind);

        if (access && mark_site_template_exact (asm_operands)
            && NEXT_INSN (marker) != access)
          {
            remove_insn (marker);
            SET_PREV_INSN (marker) = NULL;
            SET_NEXT_INSN (marker) = NULL;
            add_insn_before (marker, access, NULL);
          }
        marker = next;
      }
    return 0;
  }
};

const pass_data svm_te22_note_pass_data = {
  RTL_PASS, "svm_te22_note", OPTGROUP_NONE, TV_NONE, PROP_rtl, 0, 0, 0, 0
};

static rtx_insn *
te22_record_insn (unsigned int kind, const char *semantic_anchor = NULL)
{
  rtx body = gen_rtx_ASM_OPERANDS (VOIDmode,
                                   te22_record_text (kind, false,
                                                     semantic_anchor), "", 0,
                                   rtvec_alloc (0), rtvec_alloc (0),
                                   rtvec_alloc (0), UNKNOWN_LOCATION);
  MEM_VOLATILE_P (body) = 1;
  return make_insn_raw (body);
}

/* D-62: CODE_LABEL must remain adjacent to NOTE_INSN_BASIC_BLOCK.  A reset
   anchored at a label is the first real insn of the label's block, after all
   leading notes (including deleted-label notes).  Keep the CFG ownership and
   the empty-block end marker coherent for rtl_verify_flow_info.  */
static void
te22_emit_at_block_start (basic_block bb, rtx_insn *label,
                          unsigned int kind)
{
  rtx_insn *cursor = NEXT_INSN (label);
  rtx_insn *last_note = label;
  while (cursor && NOTE_P (cursor))
    {
      last_note = cursor;
      cursor = NEXT_INSN (cursor);
    }

  char label_name[64];
  ASM_GENERATE_INTERNAL_LABEL (label_name, "L", CODE_LABEL_NUMBER (label));
  const char *anchor = label_name[0] == '*' ? label_name + 1 : label_name;
  rtx_insn *record = te22_record_insn (kind, anchor);
  if (cursor && BLOCK_FOR_INSN (cursor) == bb)
    emit_insn_before (record, cursor);
  else
    {
      emit_insn_after (record, last_note);
      if (BB_END (bb) == last_note)
        BB_END (bb) = record;
    }
  set_block_for_insn (record, bb);
}

struct svm_te22_note_pass : rtl_opt_pass
{
  svm_te22_note_pass (gcc::context *ctx)
    : rtl_opt_pass (svm_te22_note_pass_data, ctx)
  {}

  bool gate (function *) final override
  {
    /* D-68: an object always has its single header/trailer note, but only a
       function where the optimized elision pass is active emits records. */
    return emit_te22_resets && te22_reset_set_enabled
           && elide_samepage && optimize;
  }

  unsigned int execute (function *) final override
  {
    hash_set<rtx_insn *> recorded_labels;
    basic_block bb;
    FOR_ALL_BB_FN (bb, cfun)
      {
        bool abnormal = false;
        edge e;
        edge_iterator ei;
        FOR_EACH_EDGE (e, ei, bb->preds)
          if (e->flags & (EDGE_ABNORMAL | EDGE_EH))
            abnormal = true;
        if (abnormal && bb != ENTRY_BLOCK_PTR_FOR_FN (cfun)
            && bb != EXIT_BLOCK_PTR_FOR_FN (cfun))
          {
            rtx_insn *label = block_label (bb);
            if (!recorded_labels.contains (label))
              {
                te22_emit_at_block_start (bb, label, 2);
                recorded_labels.add (label);
              }
          }
      }

    for (rtx_insn *insn = get_insns (); insn; insn = NEXT_INSN (insn))
      {
        if (CALL_P (insn) && find_reg_note (insn, REG_SETJMP, NULL_RTX))
          {
            /* D-63: longjmp resumes at the machine call's return address;
               the separate D-278 restoration executes after that boundary. */
            rtx_insn *record = te22_record_insn (3);
            emit_insn_after (record, insn);
            set_block_for_insn (record, BLOCK_FOR_INSN (insn));
            insn = record;
            continue;
          }
        if (!INSN_P (insn))
          continue;
        rtx asm_op = extract_asm_operands (PATTERN (insn));
        if (!asm_op)
          continue;
        for (int i = 0; i < ASM_OPERANDS_LABEL_LENGTH (asm_op); ++i)
          {
            rtx target = XEXP (ASM_OPERANDS_LABEL (asm_op, i), 0);
            rtx_insn *target_insn = LABEL_P (target)
                                    ? as_a<rtx_insn *> (target) : NULL;
            if (target_insn && !recorded_labels.contains (target_insn))
              {
                basic_block target_bb = BLOCK_FOR_INSN (target_insn);
                gcc_assert (target_bb);
                te22_emit_at_block_start (target_bb, target_insn, 1);
                recorded_labels.add (target_insn);
              }
          }
      }
    return 0;
  }
};
} // namespace

namespace {

struct static_initializer_scan
{
  tree owner;
  bool warned;
};

tree
warn_static_initializer_addr_r (tree *tp, int *walk_subtrees, void *data)
{
  if (!tp || !*tp)
    return NULL_TREE;

  tree node = *tp;
  if (TREE_CODE (node) != ADDR_EXPR)
    return NULL_TREE;

  *walk_subtrees = 0;
  tree addressed = TREE_OPERAND (node, 0);
  while (handled_component_p (addressed))
    addressed = TREE_OPERAND (addressed, 0);

  if (!addressed || !VAR_P (addressed) || !is_global_var (addressed))
    return NULL_TREE;

  static_initializer_scan *scan
    = static_cast<static_initializer_scan *> (data);
  if (!scan->warned)
    {
      location_t loc = EXPR_LOCATION (node);
      if (loc == UNKNOWN_LOCATION)
        loc = DECL_SOURCE_LOCATION (scan->owner);
      warning_at (loc, 0,
                  "SVM plugin leaves static initializer address of "
                  "instrumented data global raw; pointer identity is a "
                  "known limit (reopen T-p53b if observed)");
      scan->warned = true;
    }
  return NULL_TREE;
}

void
warn_static_initializer_addresses (void *gcc_data, void *user_data)
{
  (void) gcc_data;
  (void) user_data;

  varpool_node *node;
  FOR_EACH_STATIC_INITIALIZER (node)
    {
      tree decl = node->decl;
      tree initializer = DECL_INITIAL (decl);
      if (!initializer || initializer == error_mark_node
          || initializer == decl)
        continue;

      static_initializer_scan scan = {decl, false};
      walk_tree (&initializer, warn_static_initializer_addr_r, &scan, NULL);
    }
}

void
finish_gcc (void *gcc_data, void *user_data)
{
}

} // namespace

int
plugin_init (struct plugin_name_args *plugin_info,
	     struct plugin_gcc_version *version)
{
  // We check the current gcc loading this plugin against the gcc we used to
  // created this plugin
  if (!plugin_default_version_check (version, &gcc_version))
    {
      std::cerr << "This GCC plugin is for version " << GCCPLUGIN_VERSION_MAJOR
		<< "." << GCCPLUGIN_VERSION_MINOR << "\n";
      return 1;
    }

  for (int i = 0; i < plugin_info->argc; ++i)
    {
      if (std::strcmp (plugin_info->argv[i].key, "warn-uncovered") == 0)
        warn_uncovered = true;
      else if (std::strcmp (plugin_info->argv[i].key,
                            "elide-samepage") == 0)
        elide_samepage = true;
      else if (std::strcmp (plugin_info->argv[i].key,
                            "dump-classes") == 0)
        dump_classes = true;
      else if (std::strcmp (plugin_info->argv[i].key,
                            "xlat-counters") == 0)
        xlat_counters = true;
      else if (std::strcmp(plugin_info->argv[i].key, "xlat-cause") == 0)
        xlat_cause = true;
      else if (std::strcmp(plugin_info->argv[i].key, "xlat-cause-k") == 0)
        {
          const char *v = plugin_info->argv[i].value; char *end = NULL;
          unsigned long n = v ? std::strtoul(v, &end, 10) : 0;
          if (!v || !*v || (end && *end) || n < 1 || n > 31)
            { error("xlat-cause-k expects 1..31"); return 1; }
          xlat_cause_k = n;
        }
      else if (std::strcmp (plugin_info->argv[i].key,
                            "binding-counters") == 0)
        {
          const char *value = plugin_info->argv[i].value;
          if (!value || std::strcmp (value, "on") == 0)
            binding_counters = true;
          else if (std::strcmp (value, "off") == 0)
            binding_counters = false;
          else { error ("binding-counters expects on/off"); return 1; }
        }
      else if (std::strcmp (plugin_info->argv[i].key,
                            "xlat-r10a") == 0)
        xlat_r10a = true;
      else if (std::strcmp (plugin_info->argv[i].key,
                            "libc-local-translator") == 0)
        libc_local_translator = true;
      else if (std::strcmp (plugin_info->argv[i].key, "jump-buffer-staging") == 0)
        jump_buffer_staging = true;
      else if (std::strcmp (plugin_info->argv[i].key, "elide-budget") == 0)
        {
          const char *v = plugin_info->argv[i].value; char *end = NULL;
          unsigned long n = v ? std::strtoul (v, &end, 10) : 0;
          if (!v || !*v || (end && *end) || n > 255)
            { error ("invalid elide-budget value %qs", v); return 1; }
          te22_elide_budget = n;
        }
      else if (std::strcmp (plugin_info->argv[i].key, "elide-reset-policy") == 0)
        {
          const char *v = plugin_info->argv[i].value;
          if (v && std::strcmp (v, "known") == 0)
            {
              te22_reset_set_enabled = true;
              te22_reset_known_only = true;
            }
          else if (v && std::strcmp (v, "none") == 0)
            {
              te22_reset_set_enabled = false;
              te22_reset_known_only = false;
            }
          else if (v && std::strcmp (v, "full") == 0)
            {
              te22_reset_set_enabled = true;
              te22_reset_known_only = false;
            }
          else
            { error ("invalid elide-reset-policy value %qs", v); return 1; }
        }
      else if (std::strcmp (plugin_info->argv[i].key, "leaf-allowlist") == 0)
        {
          const char *v = plugin_info->argv[i].value;
          std::ifstream input (v ? v : "");
          if (!input) { error ("cannot read leaf allowlist %qs", v); return 1; }
          std::string line;
          while (std::getline (input, line))
            if (!line.empty () && line[0] != '#')
              {
                error ("non-empty leaf-allowlist is disabled; use the proof-bound leaf follow-up");
                return 1;
              }
        }
      else if (std::strcmp (plugin_info->argv[i].key, "decline-sites") == 0)
        {
          te22_decline_file = plugin_info->argv[i].value
                              ? plugin_info->argv[i].value : "";
          std::ifstream input (te22_decline_file);
          if (!input) { error ("cannot read decline-sites %qs", te22_decline_file.c_str ()); return 1; }
          std::string line;
          while (std::getline (input, line))
            if (!line.empty () && line[0] != '#') te22_decline_rows.insert (line);
        }
      else if (std::strcmp (plugin_info->argv[i].key,
                            "emit-te22-resets") == 0)
        emit_te22_resets = true;
      else if (std::strcmp (plugin_info->argv[i].key,
                            "te22-note-probe-only") == 0)
        {
          emit_te22_resets = true;
          te22_note_probe_only = true;
        }
      else if (std::strcmp (plugin_info->argv[i].key, "builddir") == 0)
        te22_builddir = plugin_info->argv[i].value
                        ? plugin_info->argv[i].value : "";
      else if (std::strcmp (plugin_info->argv[i].key,
                            "elide-forkclear") == 0)
        {
          const char *value = plugin_info->argv[i].value;
          if (!value || std::strcmp (value, "on") == 0
              || std::strcmp (value, "1") == 0)
            elide_forkclear = true;
          else if (std::strcmp (value, "off") == 0
                   || std::strcmp (value, "0") == 0)
            elide_forkclear = false;
          else
            {
              error ("invalid elide-forkclear value %qs; expected on/off",
                     value);
              return 1;
            }
        }
#if SVM_BUILD_SITE_PRODUCER
      else if (std::strcmp (plugin_info->argv[i].key, "emit-sites") == 0)
        emit_site_records = true;
#endif
    }

  if (xlat_cause && (!xlat_counters || te22_elide_budget > 2))
    { error("xlat-cause requires xlat-counters and elide-budget <= 2"); return 1; }

  if (binding_counters && (!xlat_counters || xlat_r10a))
    { error ("binding-counters requires xlat-counters and forbids xlat-r10a"); return 1; }

  if (!binding_counters)
    {
      /* GCC records plugin arguments in DW_AT_producer even when they do
         nothing.  Hide only this disabled measurement switch from the
         saved option list, keeping whole debug objects identical too. */
      for (unsigned int i = 1; i < save_decoded_options_count; )
        if (save_decoded_options[i].orig_option_with_args_text
            && std::strstr (save_decoded_options[i].orig_option_with_args_text,
                            "-fplugin-arg-plugin-binding-counters"))
          {
            std::memmove (&save_decoded_options[i], &save_decoded_options[i+1],
              (save_decoded_options_count-i-1) * sizeof (*save_decoded_options));
            --save_decoded_options_count;
          }
        else ++i;
    }

  if (xlat_r10a && !xlat_counters)
    { error ("xlat-r10a requires xlat-counters"); return 1; }

  if (elide_samepage)
    emit_te22_resets = true;

  register_callback (plugin_info->base_name,
		     /* event */ PLUGIN_INFO,
		     /* callback */ NULL,
		     /* user_data */ &eukl_gcc_plugin_info);

  if (jump_buffer_staging || libc_local_translator)
    {
      register_pass_info jump_info = {
        new svm_jump_buffer_pass (g), "cfg", 1, PASS_POS_INSERT_BEFORE
      };
      register_callback (plugin_info->base_name, PLUGIN_PASS_MANAGER_SETUP,
                         NULL, &jump_info);
    }

  /* Match ASan's late placement in the optimized pipeline.  */
  struct register_pass_info pass_info;

  pass_info.pass = new software_virtual_memory_pass (g, false);
  pass_info.reference_pass_name = "sink";
  pass_info.ref_pass_instance_number = 1;
  pass_info.pos_op = PASS_POS_INSERT_AFTER;

  register_callback (plugin_info->base_name, PLUGIN_PASS_MANAGER_SETUP, NULL,
		     &pass_info);

  /* pass_all_optimizations does not run at -O0, so use ASan's O0-tail
     reference slot as a separate, O0-gated instance.  */
  struct register_pass_info pass_info_o0;

  pass_info_o0.pass = new software_virtual_memory_pass (g, true);
  pass_info_o0.reference_pass_name = "ssa";
  pass_info_o0.ref_pass_instance_number = 1;
  pass_info_o0.pos_op = PASS_POS_INSERT_AFTER;

  register_callback (plugin_info->base_name, PLUGIN_PASS_MANAGER_SETUP, NULL,
		     &pass_info_o0);
  if (emit_site_records)
    {
      struct register_pass_info association_pass_info;
      association_pass_info.pass = new svm_site_association_pass (g);
      association_pass_info.reference_pass_name = "final";
      association_pass_info.ref_pass_instance_number = 1;
      association_pass_info.pos_op = PASS_POS_INSERT_BEFORE;
      register_callback (plugin_info->base_name, PLUGIN_PASS_MANAGER_SETUP,
                         NULL, &association_pass_info);
    }
  if (emit_te22_resets)
    {
      struct register_pass_info note_pass_info;
      note_pass_info.pass = new svm_te22_note_pass (g);
      note_pass_info.reference_pass_name = "*free_cfg";
      note_pass_info.ref_pass_instance_number = 1;
      note_pass_info.pos_op = PASS_POS_INSERT_BEFORE;
      register_callback (plugin_info->base_name, PLUGIN_PASS_MANAGER_SETUP,
                         NULL, &note_pass_info);
      if (dump_classes)
        inform (UNKNOWN_LOCATION,
                "te22-note-pass: registered before *free_cfg");
    }
  register_callback (plugin_info->base_name, PLUGIN_START_UNIT,
                     te22_start_unit, NULL);
  register_callback (plugin_info->base_name, PLUGIN_FINISH_UNIT,
                     te22_finish_unit, NULL);
  register_callback (plugin_info->base_name, PLUGIN_ALL_IPA_PASSES_START,
                     warn_static_initializer_addresses, NULL);
  register_callback (plugin_info->base_name, PLUGIN_FINISH, finish_gcc, NULL);

  return 0;
}
