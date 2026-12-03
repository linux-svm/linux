// SPDX-License-Identifier: GPL-2.0-or-later
/* binfmt_elf_fdpic.c: FDPIC ELF binary format
 *
 * Copyright (C) 2003, 2004, 2006 Red Hat, Inc. All Rights Reserved.
 * Written by David Howells (dhowells@redhat.com)
 * Derived from binfmt_elf.c
 */

#include <linux/module.h>

#include <linux/fs.h>
#include <linux/stat.h>
#include <linux/sched.h>
#include <linux/sched/coredump.h>
#include <linux/sched/task_stack.h>
#include <linux/sched/cputime.h>
#include <linux/mm.h>
#include <linux/mman.h>
#include <linux/errno.h>
#include <linux/signal.h>
#include <linux/binfmts.h>
#include <linux/string.h>
#include <linux/file.h>
#include <linux/fcntl.h>
#include <linux/slab.h>
#include <linux/pagemap.h>
#include <linux/security.h>
#include <linux/highmem.h>
#include <linux/highuid.h>
#include <linux/personality.h>
#include <linux/ptrace.h>
#include <linux/init.h>
#include <linux/elf.h>
#include <linux/elf-fdpic.h>
#include <linux/elfcore.h>
#include <linux/coredump.h>
#include <linux/dax.h>
#include <linux/regset.h>
#include <linux/overflow.h>
#include <linux/svm_identity.h>
#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
#include <linux/svm_abi.h>
#endif
#if defined(CONFIG_SVM) && defined(CONFIG_MMU)
#include <linux/svm_stack.h>
#endif

#include <linux/uaccess.h>
#include <asm/param.h>

typedef char *elf_caddr_t;

#if 0
#define kdebug(fmt, ...) printk("FDPIC "fmt"\n" ,##__VA_ARGS__ )
#else
#define kdebug(fmt, ...) do {} while(0)
#endif

#if 0
#define kdcore(fmt, ...) printk("FDPIC "fmt"\n" ,##__VA_ARGS__ )
#else
#define kdcore(fmt, ...) do {} while(0)
#endif

MODULE_LICENSE("GPL");

#define NT_SVM_ABI		1
#define SVM_ABI_ERA_CURRENT	2
#define SVM_ABI_TCB_SIZE_CURRENT 48
#define SVM_NOTE_MAX_SIZE	4096
/* The kernel ELF UAPI names DT_TEXTREL, but not these ELF dynamic values. */
#define SVM_DT_FLAGS		30
#define SVM_DF_TEXTREL		0x4

struct svm_soft_mmu_note_desc {
	__u32 abi;
	__u32 tcb_size;
	__u32 mt_n;
	__u32 module_id;
};

static unsigned int svm_require_abi_era =
	(IS_ENABLED(CONFIG_SVM) && IS_ENABLED(CONFIG_MMU)) ? SVM_ABI_ERA_CURRENT : 0;

/*
 * spec_era3-module-table §2.1: the parameter selects the required era, 2 or
 * 3.  Anything else -- including any value outside an MMU SVM kernel,
 * whose compiled default 0 admits only legacy images -- is warned about and
 * the compiled default is kept.
 */
static int __init svm_require_abi_era_setup(char *str)
{
	unsigned int requested;

	if (!IS_ENABLED(CONFIG_SVM) || !IS_ENABLED(CONFIG_MMU) || !str ||
	    kstrtouint(str, 0, &requested) ||
	    (requested != 2 && requested != 3)) {
		pr_warn("SVM_ABI_ERA: ignoring invalid svm.require_abi_era=%s; using compiled default %u\n",
			str ?: "<missing>", svm_require_abi_era);
		return 0;
	}

	svm_require_abi_era = requested;
	pr_info("SVM_ABI_ERA: svm.require_abi_era=%u\n", svm_require_abi_era);
	return 0;
}
early_param("svm.require_abi_era", svm_require_abi_era_setup);

static inline unsigned long elf_fdpic_stack_pointer(struct mm_struct *mm,
						   unsigned long va)
{
#if defined(CONFIG_SVM) && defined(CONFIG_MMU)
	return va ? svm_stack_va_to_pa(mm, va) : 0;
#else
	return va;
#endif
}

static int load_elf_fdpic_binary(struct linux_binprm *);
static int elf_fdpic_fetch_phdrs(struct elf_fdpic_params *, struct file *);
static int elf_fdpic_map_file(struct elf_fdpic_params *, struct file *,
			      struct mm_struct *, const char *);

static int create_elf_fdpic_tables(struct linux_binprm *, struct mm_struct *,
				   struct elf_fdpic_params *,
				   struct elf_fdpic_params *);

/* The initial stack has a fixed size: !MMU, and SVM's stack blocks. */
#if !defined(CONFIG_MMU) || defined(CONFIG_SVM)
#define ELF_FDPIC_FIXED_STACK
#if defined(CONFIG_SVM) && defined(CONFIG_MMU)
/*
 * The budget of an SVM program's first stack segment below its start-up
 * tables: libgcc's __stack_split_initialize assumes 4000 bytes below the
 * SP it sees, plus exception and signal frames.
 */
#define SVM_STACK_INITIAL	(2 * PAGE_SIZE)
#endif
static int elf_fdpic_stack_size(struct linux_binprm *bprm,
				struct elf_fdpic_params *exec_params,
				struct elf_fdpic_params *interp_params,
				unsigned long stack_size,
				unsigned long *stack_base,
				unsigned long *stack_alloc);
static int elf_fdpic_check_stack(struct linux_binprm *bprm,
				 unsigned long top, unsigned long floor,
				 struct elf_fdpic_params *exec_params,
				 struct elf_fdpic_params *interp_params,
				 unsigned long stack_base);
#endif

/* Return 0 for a legacy image, the supported era for a valid note, or errno. */
static int elf_fdpic_svm_abi_era(struct elf_fdpic_params *params,
				 struct file *file, const char *name,
				 unsigned int module_id)
{
	struct elf_phdr *phdr = params->phdrs;
	struct svm_soft_mmu_note_desc found_desc = { };
	size_t found_size = 0;
	bool found = false;
	int i;

	for (i = 0; i < params->hdr.e_phnum; i++, phdr++) {
		char *buf;
		size_t off = 0;
		loff_t pos;
		int nread;

		if (phdr->p_type != PT_NOTE)
			continue;
		/* objcopy --remove-section leaves an empty PT_NOTE container. */
		if (!phdr->p_filesz)
			continue;
		if (phdr->p_filesz > SVM_NOTE_MAX_SIZE)
			return -ELIBBAD;

		buf = kmalloc(phdr->p_filesz, GFP_KERNEL);
		if (!buf)
			return -ENOMEM;
		pos = phdr->p_offset;
		nread = kernel_read(file, buf, phdr->p_filesz, &pos);
		if (nread != phdr->p_filesz) {
			kfree(buf);
			return nread < 0 ? nread : -ELIBBAD;
		}

		while (off < phdr->p_filesz) {
			struct elf_note *note = (void *)(buf + off);
			size_t namesz, descsz, data, rem;
			struct svm_soft_mmu_note_desc desc;

			if (phdr->p_filesz - off < sizeof(*note))
				goto malformed;
			data = off + sizeof(*note);
			rem = phdr->p_filesz - data;
			if (!note->n_namesz || note->n_namesz > rem ||
			    note->n_descsz > rem - note->n_namesz)
				goto malformed;
			namesz = ALIGN((size_t)note->n_namesz, 4);
			if (namesz > rem)
				goto malformed;
			rem -= namesz;
			descsz = ALIGN((size_t)note->n_descsz, 4);
			if (descsz > rem)
				goto malformed;
			if (note->n_namesz >= 3 &&
			    !memcmp(buf + data, "SVM", 3) &&
			    (note->n_type != NT_SVM_ABI || note->n_namesz != 4 ||
			     (note->n_descsz != 8 &&
			      note->n_descsz != sizeof(desc)) ||
			     memcmp(buf + data, "SVM\0", 4)))
				goto malformed;
			if (note->n_type == NT_SVM_ABI && note->n_namesz == 4 &&
			    (note->n_descsz == 8 ||
			     note->n_descsz == sizeof(desc)) &&
			    !memcmp(buf + data, "SVM\0", 4)) {
				memset(&desc, 0, sizeof(desc));
				memcpy(&desc, buf + data + namesz,
				       note->n_descsz);
				if ((desc.abi == SVM_ABI_ERA_CURRENT &&
				     note->n_descsz != 8) ||
				    (desc.abi == 3 && note->n_descsz != sizeof(desc)))
					goto malformed;
				if ((desc.abi != SVM_ABI_ERA_CURRENT &&
				     desc.abi != 3) ||
				    desc.tcb_size != SVM_ABI_TCB_SIZE_CURRENT ||
				    (desc.abi == 3 &&
				     (desc.mt_n != 32 || desc.module_id != module_id))) {
					kfree(buf);
					pr_err_ratelimited("svm: era mismatch: %s wants abi %u, kernel provides %u\n",
							   name, desc.abi, svm_require_abi_era);
					return -ELIBBAD;
				}
				if (found && (found_size != note->n_descsz ||
				    memcmp(&found_desc, &desc, sizeof(desc))))
					goto malformed;
				found_desc = desc;
				found_size = note->n_descsz;
				found = true;
			}
			off = data + namesz + descsz;
		}
		kfree(buf);
		continue;
malformed:
		kfree(buf);
		pr_err_ratelimited("svm: malformed ABI note: %s\n", name);
		return -ELIBBAD;
	}

	return found ? found_desc.abi : 0;
}

/* Like binfmt_elf's bounded parse_elf_properties(), inspect file data
 * before committing the new image.  Dynamic tags beyond DT_NULL are ignored.
 */
static int elf_fdpic_svm_textrel(struct elf_fdpic_params *params,
				struct file *file, const char *name)
{
	struct elf_phdr *phdr = params->phdrs;
	int i;

	for (i = 0; i < params->hdr.e_phnum; i++, phdr++) {
		Elf32_Dyn *dyn;
		loff_t pos;
		size_t j, count;
		int nread, ret = 0;
		bool ended = false;

		if (phdr->p_type != PT_DYNAMIC)
			continue;
		if (!phdr->p_filesz || phdr->p_filesz > SVM_NOTE_MAX_SIZE ||
		    phdr->p_filesz % sizeof(*dyn)) {
			pr_err_ratelimited("svm: PT_DYNAMIC refused: %s: %s\n",
					   "size", name);
			return -ELIBBAD;
		}
		dyn = kmalloc(phdr->p_filesz, GFP_KERNEL);
		if (!dyn)
			return -ENOMEM;
		pos = phdr->p_offset;
		nread = kernel_read(file, dyn, phdr->p_filesz, &pos);
		if (nread != phdr->p_filesz) {
			ret = nread < 0 ? nread : -ELIBBAD;
			if (ret == -ELIBBAD)
				pr_err_ratelimited("svm: PT_DYNAMIC refused: %s: %s\n",
						   "short read", name);
			goto out;
		}
		count = phdr->p_filesz / sizeof(*dyn);
		for (j = 0; j < count; j++) {
			if (dyn[j].d_tag == DT_NULL) {
				ended = true;
				break;
			}
			if (dyn[j].d_tag == DT_TEXTREL ||
			    (dyn[j].d_tag == SVM_DT_FLAGS &&
			     (dyn[j].d_un.d_val & SVM_DF_TEXTREL))) {
				pr_err_ratelimited("svm: TEXTREL image refused: %s\n",
						   name);
				ret = -ELIBBAD;
				goto out;
			}
		}
		if (!ended) {
			pr_err_ratelimited("svm: PT_DYNAMIC refused: %s: %s\n",
					   "no DT_NULL", name);
			ret = -ELIBBAD;
		}
out:
		kfree(dyn);
		if (ret)
			return ret;
	}
	return 0;
}

#ifndef CONFIG_MMU
static int elf_fdpic_map_file_constdisp_on_uclinux(struct elf_fdpic_params *,
						   struct file *,
						   struct mm_struct *);
#endif

static int elf_fdpic_map_file_by_direct_mmap(struct elf_fdpic_params *,
					     struct file *, struct mm_struct *);

#ifdef CONFIG_ELF_CORE
static bool elf_fdpic_core_dump(struct coredump_params *cprm);
#endif

static struct linux_binfmt elf_fdpic_format = {
	.module		= THIS_MODULE,
	.load_binary	= load_elf_fdpic_binary,
#ifdef CONFIG_ELF_CORE
	.core_dump	= elf_fdpic_core_dump,
	.min_coredump	= ELF_EXEC_PAGESIZE,
#endif
};

static int __init init_elf_fdpic_binfmt(void)
{
	register_binfmt(&elf_fdpic_format);
	return 0;
}

static void __exit exit_elf_fdpic_binfmt(void)
{
	unregister_binfmt(&elf_fdpic_format);
}

core_initcall(init_elf_fdpic_binfmt);
module_exit(exit_elf_fdpic_binfmt);

static int is_elf(struct elfhdr *hdr, struct file *file)
{
	if (memcmp(hdr->e_ident, ELFMAG, SELFMAG) != 0)
		return 0;
	if (hdr->e_type != ET_EXEC && hdr->e_type != ET_DYN)
		return 0;
	if (!elf_check_arch(hdr))
		return 0;
	if (!can_mmap_file(file))
		return 0;
	return 1;
}

#ifndef elf_check_fdpic
#define elf_check_fdpic(x) 0
#endif

#ifndef elf_check_const_displacement
#define elf_check_const_displacement(x) 0
#endif

static int is_constdisp(struct elfhdr *hdr)
{
	if (!elf_check_fdpic(hdr))
		return 1;
	if (elf_check_const_displacement(hdr))
		return 1;
	return 0;
}

/*****************************************************************************/
/*
 * read the program headers table into memory
 */
static int elf_fdpic_fetch_phdrs(struct elf_fdpic_params *params,
				 struct file *file)
{
	struct elf_phdr *phdr;
	unsigned long size;
	int retval, loop;
	loff_t pos = params->hdr.e_phoff;

	if (params->hdr.e_phentsize != sizeof(struct elf_phdr))
		return -ENOMEM;
	if (params->hdr.e_phnum > 65536U / sizeof(struct elf_phdr))
		return -ENOMEM;

	size = params->hdr.e_phnum * sizeof(struct elf_phdr);
	params->phdrs = kmalloc(size, GFP_KERNEL);
	if (!params->phdrs)
		return -ENOMEM;

	retval = kernel_read(file, params->phdrs, size, &pos);
	if (unlikely(retval != size))
		return retval < 0 ? retval : -ENOEXEC;

	/* determine stack size for this binary */
	phdr = params->phdrs;
	for (loop = 0; loop < params->hdr.e_phnum; loop++, phdr++) {
		if (phdr->p_type != PT_GNU_STACK)
			continue;

		if (phdr->p_flags & PF_X)
			params->flags |= ELF_FDPIC_FLAG_EXEC_STACK;
		else
			params->flags |= ELF_FDPIC_FLAG_NOEXEC_STACK;

		params->stack_size = phdr->p_memsz;
		break;
	}

	return 0;
}

#if defined(CONFIG_SVM) && defined(CONFIG_MMU)
/*
 * The temporary stack exec built the argument strings on is ordinary
 * pages; a stack is one contiguous block.  Make a block of @size bytes
 * (as mmap(MAP_STACK_SEGMENT) does), copy the strings to its top through
 * its kernel address, and drop the temporary stack.  The block keeps its
 * VA; user space gets the PA of the top as its stack pointer.  *@floor is
 * set to the block's lowest address.
 */
static int elf_fdpic_svm_stack(struct linux_binprm *bprm, unsigned long size,
			       unsigned long *floor)
{
	struct vm_area_struct *tmp = bprm->vma;
	unsigned long end = tmp->vm_end, len = end - bprm->p, base, top;
	void *dst;

	base = vm_mmap(NULL, 0, size, PROT_READ | PROT_WRITE,
		       MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK_SEGMENT, 0);
	if (IS_ERR_VALUE(base))
		return base;
	top = base + size;
	/* The new mm is this thread's alone: the block list needs no lock. */
	dst = svm_stack_range_kaddr(current->mm, top - len, len);
	if (!dst || copy_from_user(dst, (void __user *)bprm->p, len))
		return -EFAULT;
	bprm->p += top - end;
	bprm->exec += top - end;
	*floor = base;
	bprm->vma = NULL;
	return vm_munmap(tmp->vm_start, end - tmp->vm_start);
}
#endif

/*****************************************************************************/
/*
 * load an fdpic binary into various bits of memory
 */
static int load_elf_fdpic_binary(struct linux_binprm *bprm)
{
	struct elf_fdpic_params exec_params, interp_params;
	struct pt_regs *regs = current_pt_regs();
	struct elf_phdr *phdr;
	unsigned long stack_size, entryaddr;
#ifdef ELF_FDPIC_PLAT_INIT
	unsigned long dynaddr;
#endif
#ifndef CONFIG_MMU
	unsigned long stack_prot;
#endif
#ifdef ELF_FDPIC_FIXED_STACK
	unsigned long stack_base, stack_floor;
#endif
	struct file *interpreter = NULL; /* to shut gcc up */
	char *interpreter_name = NULL;
	int executable_stack;
	int retval, i;
#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
	struct svm_abi_note_desc exec_svm, interp_svm;
#endif
	int exec_era = 0, interp_era = 0;
	loff_t pos;

	kdebug("____ LOAD %d ____", current->pid);

	memset(&exec_params, 0, sizeof(exec_params));
	memset(&interp_params, 0, sizeof(interp_params));

	exec_params.hdr = *(struct elfhdr *) bprm->buf;
	exec_params.flags = ELF_FDPIC_FLAG_PRESENT | ELF_FDPIC_FLAG_EXECUTABLE;

	/* check that this is a binary we know how to deal with */
	retval = -ENOEXEC;
	if (!is_elf(&exec_params.hdr, bprm->file))
		goto error;
	if (!elf_check_fdpic(&exec_params.hdr)) {
#ifdef CONFIG_MMU
		/* binfmt_elf handles non-fdpic elf except on nommu */
		goto error;
#else
		/* nommu can only load ET_DYN (PIE) ELF */
		if (exec_params.hdr.e_type != ET_DYN)
			goto error;
#endif
	}

	/* read the program header table */
	retval = elf_fdpic_fetch_phdrs(&exec_params, bprm->file);
	if (retval < 0)
		goto error;

	/* scan for a program header that specifies an interpreter */
	phdr = exec_params.phdrs;

	for (i = 0; i < exec_params.hdr.e_phnum; i++, phdr++) {
		switch (phdr->p_type) {
		case PT_INTERP:
			/* elf ABI allows only one interpreter */
			if (interpreter_name)
				continue;

			retval = -ENOMEM;
			if (phdr->p_filesz > PATH_MAX)
				goto error;
			retval = -ENOENT;
			if (phdr->p_filesz < 2)
				goto error;

			/* read the name of the interpreter into memory */
			interpreter_name = kmalloc(phdr->p_filesz, GFP_KERNEL);
			if (!interpreter_name)
				goto error;

			pos = phdr->p_offset;
			retval = kernel_read(bprm->file, interpreter_name,
					     phdr->p_filesz, &pos);
			if (unlikely(retval != phdr->p_filesz)) {
				if (retval >= 0)
					retval = -ENOEXEC;
				goto error;
			}

			retval = -ENOENT;
			if (interpreter_name[phdr->p_filesz - 1] != '\0')
				goto error;

			kdebug("Using ELF interpreter %s", interpreter_name);

			/* replace the program with the interpreter */
			interpreter = bprm_open_interpreter(bprm,
							    interpreter_name);
			retval = PTR_ERR(interpreter);
			if (IS_ERR(interpreter)) {
				interpreter = NULL;
				goto error;
			}

			/*
			 * If the binary is not readable then enforce
			 * mm->dumpable = 0 regardless of the interpreter's
			 * permissions.
			 */
			would_dump(bprm, interpreter);

			pos = 0;
			retval = kernel_read(interpreter, bprm->buf,
					BINPRM_BUF_SIZE, &pos);
			if (unlikely(retval != BINPRM_BUF_SIZE)) {
				if (retval >= 0)
					retval = -ENOEXEC;
				goto error;
			}

			interp_params.hdr = *((struct elfhdr *) bprm->buf);
			break;

		case PT_LOAD:
#ifdef CONFIG_MMU
			if (exec_params.load_addr == 0)
				exec_params.load_addr = phdr->p_vaddr;
#endif
			break;
		}

	}

	/* No PT_INTERP to substitute for: the override does not apply. */
	bprm_drop_loader(bprm);

	if (is_constdisp(&exec_params.hdr))
		exec_params.flags |= ELF_FDPIC_FLAG_CONSTDISP;

	/* perform insanity checks on the interpreter */
	if (interpreter_name) {
		retval = -ELIBBAD;
		if (!is_elf(&interp_params.hdr, interpreter))
			goto error;

		interp_params.flags = ELF_FDPIC_FLAG_PRESENT;

		/* read the interpreter's program header table */
		retval = elf_fdpic_fetch_phdrs(&interp_params, interpreter);
		if (retval < 0)
			goto error;
	}

#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
	retval = svm_abi_read_file(bprm->file, exec_params.phdrs,
				   exec_params.hdr.e_phnum, 0, &exec_svm);
	if (retval)
		goto error;
	if (interpreter_name) {
		retval = svm_abi_read_file(interpreter, interp_params.phdrs,
					   interp_params.hdr.e_phnum, 1,
					   &interp_svm);
		if (retval)
			goto error;
		if (exec_svm.abi != interp_svm.abi ||
		    exec_svm.tcb_size != interp_svm.tcb_size) {
			retval = -ELIBBAD;
			goto error;
		}
	}
#endif

#if !defined(CONFIG_SVM) || defined(CONFIG_MMU)
	exec_era = elf_fdpic_svm_abi_era(&exec_params, bprm->file,
					  bprm->filename, 0);
	if (exec_era < 0) {
		retval = exec_era;
		goto error;
	}
	if (interpreter_name) {
		interp_era = elf_fdpic_svm_abi_era(&interp_params, interpreter,
						      interpreter_name, 1);
		if (interp_era < 0) {
			retval = interp_era;
			goto error;
		}
		if (exec_era != interp_era) {
			pr_err_ratelimited("svm: era mismatch: executable %s has abi %d, interpreter %s has abi %d\n",
					   bprm->filename, exec_era, interpreter_name, interp_era);
			retval = -ELIBBAD;
			goto error;
		}
	}
	if (svm_require_abi_era && exec_era != svm_require_abi_era) {
		pr_err_ratelimited("svm: era mismatch: %s wants abi %u, kernel provides %u\n",
				   bprm->filename, exec_era, svm_require_abi_era);
		retval = -ELIBBAD;
		goto error;
	}

#endif
	stack_size = exec_params.stack_size;
	if (exec_params.flags & ELF_FDPIC_FLAG_EXEC_STACK)
		executable_stack = EXSTACK_ENABLE_X;
	else if (exec_params.flags & ELF_FDPIC_FLAG_NOEXEC_STACK)
		executable_stack = EXSTACK_DISABLE_X;
	else
		executable_stack = EXSTACK_DEFAULT;

	if (stack_size == 0 && interp_params.flags & ELF_FDPIC_FLAG_PRESENT) {
		stack_size = interp_params.stack_size;
		if (interp_params.flags & ELF_FDPIC_FLAG_EXEC_STACK)
			executable_stack = EXSTACK_ENABLE_X;
		else if (interp_params.flags & ELF_FDPIC_FLAG_NOEXEC_STACK)
			executable_stack = EXSTACK_DISABLE_X;
		else
			executable_stack = EXSTACK_DEFAULT;
	}

	retval = -ENOEXEC;
	if (stack_size == 0)
		stack_size = 131072UL; /* same as exec.c's default commit */

#if defined(CONFIG_SVM) && defined(CONFIG_MMU)
	/* Only VA == PA memory is executed, and a stack block is not that. */
	if (executable_stack == EXSTACK_ENABLE_X)
		goto error;
	/* Uninstrumented startup and non-split binaries need their ELF budget. */
	if (exec_era)
		stack_size = max(stack_size, SVM_STACK_INITIAL);
#endif

#ifdef ELF_FDPIC_FIXED_STACK
	/*
	 * The argument block is copied onto the stack allocated below, so
	 * size it as the program's own stack budget plus that block, as
	 * binfmt_flat does.  This must happen before the point of no return:
	 * only an arithmetic overflow fails, with -E2BIG.
	 */
	retval = elf_fdpic_stack_size(bprm, &exec_params,
				      interpreter_name ? &interp_params : NULL,
				      stack_size, &stack_base, &stack_size);
	if (retval < 0)
		goto error;
#endif

	if (is_constdisp(&interp_params.hdr))
		interp_params.flags |= ELF_FDPIC_FLAG_CONSTDISP;

	/*
	 * SVM maps read-only segments shared at VA == PA and the others
	 * elsewhere: the segments must be independent and text must not be
	 * relocated.
	 */
	if ((IS_ENABLED(CONFIG_SVM) && IS_ENABLED(CONFIG_MMU)) || exec_era == 3) {
		if (exec_params.flags & ELF_FDPIC_FLAG_CONSTDISP) {
			pr_err_ratelimited("svm: constdisp image refused: %s\n",
					   bprm->filename);
			retval = -ELIBBAD;
			goto error;
		}
		if (interpreter_name &&
		    (interp_params.flags & ELF_FDPIC_FLAG_CONSTDISP)) {
			pr_err_ratelimited("svm: constdisp image refused: %s\n",
					   interpreter_name);
			retval = -ELIBBAD;
			goto error;
		}
		retval = elf_fdpic_svm_textrel(&exec_params, bprm->file,
						bprm->filename);
		if (retval)
			goto error;
		if (interpreter_name) {
			retval = elf_fdpic_svm_textrel(&interp_params, interpreter,
							interpreter_name);
			if (retval)
				goto error;
		}
	}

	/* flush all traces of the currently running executable */
	retval = begin_new_exec(bprm);
	if (retval)
		goto error;

#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
	current->mm->svm_abi_era = exec_svm.abi;
	current->mm->svm_tcb_size = exec_svm.tcb_size;
	current->mm->svm_runtime_ready = false;
	if (exec_svm.abi) {
		retval = arch_svm_prepare_exec(current->mm);
		if (retval)
			goto error;
	}
#endif

#if defined(CONFIG_SVM) && defined(CONFIG_MMU)
	current->mm->svm_abi_era = exec_era;
#endif

	/* there's now no turning back... the old userspace image is dead,
	 * defunct, deceased, etc.
	 */
	SET_PERSONALITY(exec_params.hdr);
	if (elf_check_fdpic(&exec_params.hdr))
		current->personality |= PER_LINUX_FDPIC;
	if (elf_read_implies_exec(&exec_params.hdr, executable_stack))
		current->personality |= READ_IMPLIES_EXEC;

	setup_new_exec(bprm);

	set_binfmt(&elf_fdpic_format);

	current->mm->start_code = 0;
	current->mm->end_code = 0;
	current->mm->start_stack = 0;
	current->mm->start_data = 0;
	current->mm->end_data = 0;
	current->mm->context.exec_fdpic_loadmap = 0;
	current->mm->context.interp_fdpic_loadmap = 0;

#ifdef CONFIG_MMU
	elf_fdpic_arch_lay_out_mm(&exec_params,
				  &interp_params,
				  &current->mm->start_stack,
				  &current->mm->start_brk);

#if defined(CONFIG_SVM) && defined(CONFIG_MMU)
	retval = elf_fdpic_svm_stack(bprm, stack_size, &stack_floor);
#else
	retval = setup_arg_pages(bprm, current->mm->start_stack,
				 executable_stack);
#endif
	if (retval < 0)
		goto error;
#ifdef ARCH_HAS_SETUP_ADDITIONAL_PAGES
	retval = arch_setup_additional_pages(bprm, !!interpreter_name);
	if (retval < 0)
		goto error;
#endif
#endif

	/* load the executable and interpreter into memory */
	retval = elf_fdpic_map_file(&exec_params, bprm->file, current->mm,
				    "executable");
	if (retval < 0)
		goto error;

	if (interpreter_name) {
		retval = elf_fdpic_map_file(&interp_params, interpreter,
					    current->mm, "interpreter");
		if (retval < 0) {
			printk(KERN_ERR "Unable to load interpreter\n");
			goto error;
		}

		exe_file_allow_write_access(interpreter);
		fput(interpreter);
		interpreter = NULL;
	}

#ifdef CONFIG_MMU
	if (!current->mm->start_brk)
		current->mm->start_brk = current->mm->end_data;

	current->mm->brk = current->mm->start_brk =
		PAGE_ALIGN(current->mm->start_brk);

#else
	/*
	 * create a stack area and zero-size brk area; stack_size was rounded
	 * and checked by elf_fdpic_stack_size() before the point of no
	 * return
	 */
	stack_prot = PROT_READ | PROT_WRITE;
	if (executable_stack == EXSTACK_ENABLE_X ||
	    (executable_stack == EXSTACK_DEFAULT && VM_STACK_FLAGS & VM_EXEC))
		stack_prot |= PROT_EXEC;

	current->mm->start_brk = vm_mmap(NULL, 0, stack_size, stack_prot,
					 MAP_PRIVATE | MAP_ANONYMOUS |
					 MAP_UNINITIALIZED | MAP_GROWSDOWN,
					 0);

	if (IS_ERR_VALUE(current->mm->start_brk)) {
		retval = current->mm->start_brk;
		current->mm->start_brk = 0;
		goto error;
	}

	current->mm->brk = current->mm->start_brk;
	current->mm->context.end_brk = current->mm->start_brk;
	current->mm->start_stack = current->mm->start_brk + stack_size;
	stack_floor = current->mm->start_brk;
#endif

#ifdef ELF_FDPIC_FIXED_STACK
	/* prove the whole table fits before the first write to the stack */
	retval = elf_fdpic_check_stack(bprm, stack_floor + stack_size,
				       stack_floor, &exec_params,
				       &interp_params, stack_base);
	if (retval < 0)
		goto error;
#endif

	retval = create_elf_fdpic_tables(bprm, current->mm, &exec_params,
					 &interp_params);
	if (retval < 0)
		goto error;

	kdebug("- start_code  %lx", current->mm->start_code);
	kdebug("- end_code    %lx", current->mm->end_code);
	kdebug("- start_data  %lx", current->mm->start_data);
	kdebug("- end_data    %lx", current->mm->end_data);
	kdebug("- start_brk   %lx", current->mm->start_brk);
	kdebug("- brk         %lx", current->mm->brk);
	kdebug("- start_stack %lx", current->mm->start_stack);

#ifdef ELF_FDPIC_PLAT_INIT
	/*
	 * The ABI may specify that certain registers be set up in special
	 * ways (on i386 %edx is the address of a DT_FINI function, for
	 * example.  This macro performs whatever initialization to
	 * the regs structure is required.
	 */
	dynaddr = interp_params.dynamic_addr ?: exec_params.dynamic_addr;
#if defined(CONFIG_SVM) && defined(CONFIG_MMU)
	/* The loader dereferences the stack-resident maps before setup of TLS. */
	ELF_FDPIC_PLAT_INIT(regs,
			    svm_stack_va_to_pa(current->mm, exec_params.map_addr),
			    svm_stack_va_to_pa(current->mm, interp_params.map_addr),
			    dynaddr);
#else
	ELF_FDPIC_PLAT_INIT(regs, exec_params.map_addr, interp_params.map_addr,
			    dynaddr);
#endif
#endif

	finalize_exec(bprm);
	/* everything is now ready... get the userspace context ready to roll */
	entryaddr = interp_params.entry_addr ?: exec_params.entry_addr;
#if defined(CONFIG_SVM) && defined(CONFIG_MMU)
	/* The initial stack pointer is a physical address. */
	start_thread(regs, entryaddr,
		     svm_stack_va_to_pa(current->mm, current->mm->start_stack));
#else
	start_thread(regs, entryaddr, current->mm->start_stack);
#endif

	retval = 0;

error:
	if (interpreter) {
		exe_file_allow_write_access(interpreter);
		fput(interpreter);
	}
	kfree(interpreter_name);
	kfree(exec_params.phdrs);
	kfree(exec_params.loadmap);
	kfree(interp_params.phdrs);
	kfree(interp_params.loadmap);
	return retval;
}

/*****************************************************************************/

#ifndef ELF_BASE_PLATFORM
/*
 * AT_BASE_PLATFORM indicates the "real" hardware/microarchitecture.
 * If the arch defines ELF_BASE_PLATFORM (in asm/elf.h), the value
 * will be copied to the user stack in the same manner as AT_PLATFORM.
 */
#define ELF_BASE_PLATFORM NULL
#endif

/*
 * present useful information to the program by shovelling it onto the new
 * process's stack
 */
#define DLINFO_ITEMS 15

static unsigned long elf_fdpic_auxv_nitems(struct linux_binprm *bprm)
{
	const char *k_platform = ELF_PLATFORM;
	const char *k_base_platform = ELF_BASE_PLATFORM;
	unsigned long n = 1 + DLINFO_ITEMS + (k_platform ? 1 : 0) +
		(k_base_platform ? 1 : 0) + AT_VECTOR_SIZE_ARCH +
		(bprm->have_execfd ? 1 : 0);
#ifdef ELF_HWCAP2
	n++;
#endif
#ifdef ELF_HWCAP3
	n++;
#endif
#ifdef ELF_HWCAP4
	n++;
#endif
	return n;
}

static int create_elf_fdpic_tables(struct linux_binprm *bprm,
				   struct mm_struct *mm,
				   struct elf_fdpic_params *exec_params,
				   struct elf_fdpic_params *interp_params)
{
	const struct cred *cred = current_cred();
	unsigned long sp, csp, nitems;
	elf_caddr_t __user *argv, *envp;
	size_t platform_len = 0, len;
	char *k_platform, *k_base_platform;
	char __user *u_platform, *u_base_platform, *p;
	int loop;
	int ei_index;
	elf_addr_t *elf_info;

#ifdef CONFIG_MMU
	/* In some cases (e.g. Hyper-Threading), we want to avoid L1 evictions
	 * by the processes running on the same package. One thing we can do is
	 * to shuffle the initial stack for them, so we give the architecture
	 * an opportunity to do so here.
	 */
	sp = arch_align_stack(bprm->p);
#else
	sp = mm->start_stack;

	/* stack the program arguments and environment */
	if (transfer_args_to_stack(bprm, &sp) < 0)
		return -EFAULT;
	sp &= ~15;
#endif

	/*
	 * If this architecture has a platform capability string, copy it
	 * to userspace.  In some cases (Sparc), this info is impossible
	 * for userspace to get any other way, in others (i386) it is
	 * merely difficult.
	 */
	k_platform = ELF_PLATFORM;
	u_platform = NULL;

	if (k_platform) {
		platform_len = strlen(k_platform) + 1;
		sp -= platform_len;
		u_platform = (char __user *) sp;
		if (copy_to_user(u_platform, k_platform, platform_len) != 0)
			return -EFAULT;
	}

	/*
	 * If this architecture has a "base" platform capability
	 * string, copy it to userspace.
	 */
	k_base_platform = ELF_BASE_PLATFORM;
	u_base_platform = NULL;

	if (k_base_platform) {
		platform_len = strlen(k_base_platform) + 1;
		sp -= platform_len;
		u_base_platform = (char __user *) sp;
		if (copy_to_user(u_base_platform, k_base_platform, platform_len) != 0)
			return -EFAULT;
	}

	sp &= ~7UL;

	/* stack the load map(s) */
	len = sizeof(struct elf_fdpic_loadmap);
	len += sizeof(struct elf_fdpic_loadseg) * exec_params->loadmap->nsegs;
	sp = (sp - len) & ~7UL;
	exec_params->map_addr = sp;

	if (copy_to_user((void __user *) sp, exec_params->loadmap, len) != 0)
		return -EFAULT;

	current->mm->context.exec_fdpic_loadmap = (unsigned long) sp;

	if (interp_params->loadmap) {
		len = sizeof(struct elf_fdpic_loadmap);
		len += sizeof(struct elf_fdpic_loadseg) *
			interp_params->loadmap->nsegs;
		sp = (sp - len) & ~7UL;
		interp_params->map_addr = sp;

		if (copy_to_user((void __user *) sp, interp_params->loadmap,
				 len) != 0)
			return -EFAULT;

		current->mm->context.interp_fdpic_loadmap = (unsigned long) sp;
	}

	/* force 16 byte _final_ alignment here for generality */
	nitems = elf_fdpic_auxv_nitems(bprm);

	csp = sp;
	sp -= nitems * 2 * sizeof(unsigned long);
	sp -= (bprm->envc + 1) * sizeof(char *);	/* envv[] */
	sp -= (bprm->argc + 1) * sizeof(char *);	/* argv[] */
	sp -= 1 * sizeof(unsigned long);		/* argc */

	csp -= sp & 15UL;
	sp -= sp & 15UL;

	/* Create the ELF interpreter info */
	elf_info = (elf_addr_t *)mm->saved_auxv;
	/* update AT_VECTOR_SIZE_BASE if the number of NEW_AUX_ENT() changes */
#define NEW_AUX_ENT(id, val) \
	do { \
		*elf_info++ = id; \
		*elf_info++ = val; \
	} while (0)

#ifdef ARCH_DLINFO
	/*
	 * ARCH_DLINFO must come first so PPC can do its special alignment of
	 * AUXV.
	 * update AT_VECTOR_SIZE_ARCH if the number of NEW_AUX_ENT() in
	 * ARCH_DLINFO changes
	 */
	ARCH_DLINFO;
#endif
	NEW_AUX_ENT(AT_HWCAP,	ELF_HWCAP);
#ifdef ELF_HWCAP2
	NEW_AUX_ENT(AT_HWCAP2,	ELF_HWCAP2);
#endif
#ifdef ELF_HWCAP3
	NEW_AUX_ENT(AT_HWCAP3,	ELF_HWCAP3);
#endif
#ifdef ELF_HWCAP4
	NEW_AUX_ENT(AT_HWCAP4,	ELF_HWCAP4);
#endif
	NEW_AUX_ENT(AT_PAGESZ,	PAGE_SIZE);
	NEW_AUX_ENT(AT_CLKTCK,	CLOCKS_PER_SEC);
	NEW_AUX_ENT(AT_PHDR,	exec_params->ph_addr);
	NEW_AUX_ENT(AT_PHENT,	sizeof(struct elf_phdr));
	NEW_AUX_ENT(AT_PHNUM,	exec_params->hdr.e_phnum);
	NEW_AUX_ENT(AT_BASE,	interp_params->elfhdr_addr);
	NEW_AUX_ENT(AT_FLAGS,	bprm_at_flags(bprm));
	NEW_AUX_ENT(AT_ENTRY,	exec_params->entry_addr);
	NEW_AUX_ENT(AT_UID,	(elf_addr_t) from_kuid_munged(cred->user_ns, cred->uid));
	NEW_AUX_ENT(AT_EUID,	(elf_addr_t) from_kuid_munged(cred->user_ns, cred->euid));
	NEW_AUX_ENT(AT_GID,	(elf_addr_t) from_kgid_munged(cred->user_ns, cred->gid));
	NEW_AUX_ENT(AT_EGID,	(elf_addr_t) from_kgid_munged(cred->user_ns, cred->egid));
	NEW_AUX_ENT(AT_SECURE,	bprm->secureexec);
	NEW_AUX_ENT(AT_EXECFN, elf_fdpic_stack_pointer(mm, bprm->exec));
	if (k_platform)
		NEW_AUX_ENT(AT_PLATFORM,
			    elf_fdpic_stack_pointer(mm, (unsigned long)u_platform));
	if (k_base_platform)
		NEW_AUX_ENT(AT_BASE_PLATFORM,
			    elf_fdpic_stack_pointer(mm, (unsigned long)u_base_platform));
	if (bprm->have_execfd)
		NEW_AUX_ENT(AT_EXECFD, bprm->execfd);
#undef NEW_AUX_ENT
	/* AT_NULL is zero; clear the rest too */
	memset(elf_info, 0, (char *)mm->saved_auxv +
	       sizeof(mm->saved_auxv) - (char *)elf_info);

	/* And advance past the AT_NULL entry.  */
	elf_info += 2;

	ei_index = elf_info - (elf_addr_t *)mm->saved_auxv;
	csp -= ei_index * sizeof(elf_addr_t);

	/* Put the elf_info on the stack in the right place.  */
	if (copy_to_user((void __user *)csp, mm->saved_auxv,
			 ei_index * sizeof(elf_addr_t)))
		return -EFAULT;

	/* allocate room for argv[] and envv[] */
	csp -= (bprm->envc + 1) * sizeof(elf_caddr_t);
	envp = (elf_caddr_t __user *) csp;
	csp -= (bprm->argc + 1) * sizeof(elf_caddr_t);
	argv = (elf_caddr_t __user *) csp;

	/* stack argc */
	csp -= sizeof(unsigned long);
	if (put_user(bprm->argc, (unsigned long __user *) csp))
		return -EFAULT;

	BUG_ON(csp != sp);

	/* fill in the argv[] array */
#ifdef CONFIG_MMU
	current->mm->arg_start = bprm->p;
#else
	current->mm->arg_start = current->mm->start_stack -
		(MAX_ARG_PAGES * PAGE_SIZE - bprm->p);
#endif

	p = (char __user *) current->mm->arg_start;
	for (loop = bprm->argc; loop > 0; loop--) {
		if (put_user((elf_caddr_t)elf_fdpic_stack_pointer(mm, (unsigned long)p), argv++))
			return -EFAULT;
		len = strnlen_user(p, MAX_ARG_STRLEN);
		if (!len || len > MAX_ARG_STRLEN)
			return -EINVAL;
		p += len;
	}
	if (put_user(NULL, argv))
		return -EFAULT;
	current->mm->arg_end = (unsigned long) p;

	/* fill in the envv[] array */
	current->mm->env_start = (unsigned long) p;
	for (loop = bprm->envc; loop > 0; loop--) {
		if (put_user((elf_caddr_t)elf_fdpic_stack_pointer(mm, (unsigned long)p), envp++))
			return -EFAULT;
		len = strnlen_user(p, MAX_ARG_STRLEN);
		if (!len || len > MAX_ARG_STRLEN)
			return -EINVAL;
		p += len;
	}
	if (put_user(NULL, envp))
		return -EFAULT;
	current->mm->env_end = (unsigned long) p;

	mm->start_stack = (unsigned long) sp;
	return 0;
}

#ifdef ELF_FDPIC_FIXED_STACK
/*
 * A fixed-size initial stack holds the argument block that
 * create_elf_fdpic_tables() builds.  The helpers below mirror its layout;
 * keep them in step with it.
 */

/* bytes of the argument and environment strings and the filename */
static unsigned long elf_fdpic_arg_bytes(struct linux_binprm *bprm)
{
#ifdef CONFIG_MMU
	return bprm->vma->vm_end - bprm->p;
#else
	return MAX_ARG_PAGES * PAGE_SIZE - bprm->p;
#endif
}

/* bytes of the argv/envp pointer arrays, their terminators and argc */
static int elf_fdpic_ptr_bytes(struct linux_binprm *bprm, unsigned long *bytes)
{
	unsigned long n;

	if (check_add_overflow((unsigned long)bprm->argc,
			       (unsigned long)bprm->envc, &n) ||
	    check_add_overflow(n, 2UL, &n) ||
	    check_mul_overflow(n, (unsigned long)sizeof(elf_caddr_t), &n) ||
	    check_add_overflow(n, (unsigned long)sizeof(unsigned long), &n))
		return -E2BIG;
	*bytes = n;
	return 0;
}

static unsigned long elf_fdpic_loadmap_bytes(unsigned long nsegs)
{
	return sizeof(struct elf32_fdpic_loadmap) +
		sizeof(struct elf32_fdpic_loadseg) * nsegs;
}

static unsigned long elf_fdpic_count_loads(struct elf_fdpic_params *params)
{
	unsigned long n = 0;
	int i;

	for (i = 0; i < params->hdr.e_phnum; i++)
		if (params->phdrs[i].p_type == PT_LOAD)
			n++;
	return n;
}

/*
 * Size the stack before the point of no return: the program's stack
 * budget (PT_GNU_STACK or the default, page-rounded, at least two pages)
 * PLUS an upper bound on what create_elf_fdpic_tables() puts on top of it
 * (cf. load_flat_binary()).  The bound is exact for every term except the
 * alignment, for which the worst case of each of the (up to) five
 * alignment steps is reserved.  Only arithmetic overflow fails.
 */
static int elf_fdpic_stack_size(struct linux_binprm *bprm,
				struct elf_fdpic_params *exec_params,
				struct elf_fdpic_params *interp_params,
				unsigned long stack_size,
				unsigned long *stack_base,
				unsigned long *stack_alloc)
{
	const char *k_platform = ELF_PLATFORM;
	const char *k_base_platform = ELF_BASE_PLATFORM;
	unsigned long base, need, n;

	if (check_add_overflow(stack_size, PAGE_SIZE - 1, &base))
		return -E2BIG;
	base &= PAGE_MASK;
	if (base < PAGE_SIZE * 2)
		base = PAGE_SIZE * 2;

	/* the strings, the filename and the initial pointer reservation */
	need = elf_fdpic_arg_bytes(bprm);
	/* worst-case alignment: 16 after the strings, 8 after the platform
	 * strings, 8 after each load map, 16 for the final SP */
	n = 15 + 7 + 7 + (interp_params ? 7 : 0) + 15;
	if (k_platform)
		n += strlen(k_platform) + 1;
	if (k_base_platform)
		n += strlen(k_base_platform) + 1;
	n += elf_fdpic_loadmap_bytes(elf_fdpic_count_loads(exec_params));
	if (interp_params)
		n += elf_fdpic_loadmap_bytes(elf_fdpic_count_loads(interp_params));
	n += elf_fdpic_auxv_nitems(bprm) * 2 * sizeof(unsigned long);
	if (check_add_overflow(need, n, &need))
		return -E2BIG;
	if (elf_fdpic_ptr_bytes(bprm, &n) ||
	    check_add_overflow(need, n, &need))
		return -E2BIG;

	if (check_add_overflow(base, need, &n) ||
	    check_add_overflow(n, PAGE_SIZE - 1, &n))
		return -E2BIG;
	*stack_base = base;
	*stack_alloc = n & PAGE_MASK;
	return 0;
}

/* move *sp down by n without going below floor */
static bool elf_fdpic_stack_down(unsigned long *sp, unsigned long floor,
				 unsigned long n)
{
	if (WARN_ON_ONCE(*sp < floor || *sp - floor < n))
		return false;
	*sp -= n;
	return true;
}

/*
 * Write-free dry run of the descending layout create_elf_fdpic_tables()
 * builds down from @top, using the mapped load maps and the actual
 * platform strings.  It must leave at least the program's stack budget
 * below the final initial SP.  This runs after the point of no return, so
 * a failure here is fatal to the task, but no user memory has been
 * written.
 */
static int elf_fdpic_check_stack(struct linux_binprm *bprm,
				 unsigned long top, unsigned long floor,
				 struct elf_fdpic_params *exec_params,
				 struct elf_fdpic_params *interp_params,
				 unsigned long stack_base)
{
	const char *k_platform = ELF_PLATFORM;
	const char *k_base_platform = ELF_BASE_PLATFORM;
	unsigned long sp = top, n;

	/* the strings (moved there already on SVM), then the 16-byte alignment */
#ifdef CONFIG_MMU
	n = top - bprm->p;
#else
	n = elf_fdpic_arg_bytes(bprm);
#endif
	if (!elf_fdpic_stack_down(&sp, floor, n) ||
	    !elf_fdpic_stack_down(&sp, floor, sp & 15))
		return -EFAULT;
	if (k_platform &&
	    !elf_fdpic_stack_down(&sp, floor, strlen(k_platform) + 1))
		return -EFAULT;
	if (k_base_platform &&
	    !elf_fdpic_stack_down(&sp, floor, strlen(k_base_platform) + 1))
		return -EFAULT;
	if (!elf_fdpic_stack_down(&sp, floor, sp & 7))
		return -EFAULT;
	n = elf_fdpic_loadmap_bytes(exec_params->loadmap->nsegs);
	if (!elf_fdpic_stack_down(&sp, floor, n) ||
	    !elf_fdpic_stack_down(&sp, floor, sp & 7))
		return -EFAULT;
	if (interp_params->loadmap) {
		n = elf_fdpic_loadmap_bytes(interp_params->loadmap->nsegs);
		if (!elf_fdpic_stack_down(&sp, floor, n) ||
		    !elf_fdpic_stack_down(&sp, floor, sp & 7))
			return -EFAULT;
	}
	n = elf_fdpic_auxv_nitems(bprm) * 2 * sizeof(unsigned long);
	if (!elf_fdpic_stack_down(&sp, floor, n))
		return -EFAULT;
	if (WARN_ON_ONCE(elf_fdpic_ptr_bytes(bprm, &n)) ||
	    !elf_fdpic_stack_down(&sp, floor, n) ||
	    !elf_fdpic_stack_down(&sp, floor, sp & 15))
		return -EFAULT;
	if (WARN_ON_ONCE(sp - floor < stack_base))
		return -EFAULT;
	return 0;
}
#endif /* ELF_FDPIC_FIXED_STACK */

/*****************************************************************************/
/*
 * load the appropriate binary image (executable or interpreter) into memory
 * - we assume no MMU is available
 * - if no other PIC bits are set in params->hdr->e_flags
 *   - we assume that the LOADable segments in the binary are independently relocatable
 *   - we assume R/O executable segments are shareable
 * - else
 *   - we assume the loadable parts of the image to require fixed displacement
 *   - the image is not shareable
 */
static int elf_fdpic_map_file(struct elf_fdpic_params *params,
			      struct file *file,
			      struct mm_struct *mm,
			      const char *what)
{
	struct elf_fdpic_loadmap *loadmap;
#ifdef CONFIG_MMU
	struct elf_fdpic_loadseg *mseg;
	unsigned long load_addr;
#endif
	struct elf_fdpic_loadseg *seg;
	struct elf_phdr *phdr;
	unsigned nloads, tmp;
	unsigned long stop;
	int loop, ret;

	/* allocate a load map table */
	nloads = 0;
	for (loop = 0; loop < params->hdr.e_phnum; loop++)
		if (params->phdrs[loop].p_type == PT_LOAD)
			nloads++;

	if (nloads == 0)
		return -ELIBBAD;

	loadmap = kzalloc_flex(*loadmap, segs, nloads);
	if (!loadmap)
		return -ENOMEM;

	params->loadmap = loadmap;

	loadmap->version = ELF_FDPIC_LOADMAP_VERSION;
	loadmap->nsegs = nloads;

	/* map the requested LOADs into the memory space */
	switch (params->flags & ELF_FDPIC_FLAG_ARRANGEMENT) {
	case ELF_FDPIC_FLAG_CONSTDISP:
	case ELF_FDPIC_FLAG_CONTIGUOUS:
#ifndef CONFIG_MMU
		ret = elf_fdpic_map_file_constdisp_on_uclinux(params, file, mm);
		if (ret < 0)
			return ret;
		break;
#endif
	default:
		ret = elf_fdpic_map_file_by_direct_mmap(params, file, mm);
		if (ret < 0)
			return ret;
		break;
	}

	/* map the entry point */
	if (params->hdr.e_entry) {
		seg = loadmap->segs;
		for (loop = loadmap->nsegs; loop > 0; loop--, seg++) {
			if (params->hdr.e_entry >= seg->p_vaddr &&
			    params->hdr.e_entry < seg->p_vaddr + seg->p_memsz) {
				params->entry_addr =
					(params->hdr.e_entry - seg->p_vaddr) +
					seg->addr;
				break;
			}
		}
	}

	/* determine where the program header table has wound up if mapped */
	stop = params->hdr.e_phoff;
	stop += params->hdr.e_phnum * sizeof (struct elf_phdr);
	phdr = params->phdrs;

	for (loop = 0; loop < params->hdr.e_phnum; loop++, phdr++) {
		if (phdr->p_type != PT_LOAD)
			continue;

		if (phdr->p_offset > params->hdr.e_phoff ||
		    phdr->p_offset + phdr->p_filesz < stop)
			continue;

		seg = loadmap->segs;
		for (loop = loadmap->nsegs; loop > 0; loop--, seg++) {
			if (phdr->p_vaddr >= seg->p_vaddr &&
			    phdr->p_vaddr + phdr->p_filesz <=
			    seg->p_vaddr + seg->p_memsz) {
				params->ph_addr =
					(phdr->p_vaddr - seg->p_vaddr) +
					seg->addr +
					params->hdr.e_phoff - phdr->p_offset;
				break;
			}
		}
		break;
	}

	/* determine where the dynamic section has wound up if there is one */
	phdr = params->phdrs;
	for (loop = 0; loop < params->hdr.e_phnum; loop++, phdr++) {
		if (phdr->p_type != PT_DYNAMIC)
			continue;

		seg = loadmap->segs;
		for (loop = loadmap->nsegs; loop > 0; loop--, seg++) {
			if (phdr->p_vaddr >= seg->p_vaddr &&
			    phdr->p_vaddr + phdr->p_memsz <=
			    seg->p_vaddr + seg->p_memsz) {
				Elf_Dyn __user *dyn;
				Elf_Sword d_tag;

				params->dynamic_addr =
					(phdr->p_vaddr - seg->p_vaddr) +
					seg->addr;

				/* check the dynamic section contains at least
				 * one item, and that the last item is a NULL
				 * entry */
				if (phdr->p_memsz == 0 ||
				    phdr->p_memsz % sizeof(Elf_Dyn) != 0)
					goto dynamic_error;

				tmp = phdr->p_memsz / sizeof(Elf_Dyn);
				dyn = (Elf_Dyn __user *)params->dynamic_addr;
				if (get_user(d_tag, &dyn[tmp - 1].d_tag) ||
				    d_tag != 0)
					goto dynamic_error;
				break;
			}
		}
		break;
	}

	/* now elide adjacent segments in the load map on MMU linux
	 * - on uClinux the holes between may actually be filled with system
	 *   stuff or stuff from other processes
	 */
#ifdef CONFIG_MMU
	nloads = loadmap->nsegs;
	mseg = loadmap->segs;
	seg = mseg + 1;
	for (loop = 1; loop < nloads; loop++) {
		/* see if we have a candidate for merging */
		if (seg->p_vaddr - mseg->p_vaddr == seg->addr - mseg->addr) {
			load_addr = PAGE_ALIGN(mseg->addr + mseg->p_memsz);
			if (load_addr == (seg->addr & PAGE_MASK)) {
				mseg->p_memsz +=
					load_addr -
					(mseg->addr + mseg->p_memsz);
				mseg->p_memsz += seg->addr & ~PAGE_MASK;
				mseg->p_memsz += seg->p_memsz;
				loadmap->nsegs--;
				continue;
			}
		}

		mseg++;
		if (mseg != seg)
			*mseg = *seg;
	}
#endif

	kdebug("Mapped Object [%s]:", what);
	kdebug("- elfhdr   : %lx", params->elfhdr_addr);
	kdebug("- entry    : %lx", params->entry_addr);
	kdebug("- PHDR[]   : %lx", params->ph_addr);
	kdebug("- DYNAMIC[]: %lx", params->dynamic_addr);
	seg = loadmap->segs;
	for (loop = 0; loop < loadmap->nsegs; loop++, seg++)
		kdebug("- LOAD[%d] : %08llx-%08llx [va=%llx ms=%llx]",
		       loop,
		       (unsigned long long) seg->addr,
		       (unsigned long long) seg->addr + seg->p_memsz - 1,
		       (unsigned long long) seg->p_vaddr,
		       (unsigned long long) seg->p_memsz);

	return 0;

dynamic_error:
	printk("ELF FDPIC %s with invalid DYNAMIC section (inode=%llu)\n",
	       what, file_inode(file)->i_ino);
	return -ELIBBAD;
}

/*****************************************************************************/
/*
 * map a file with constant displacement under uClinux
 */
#ifndef CONFIG_MMU
static int elf_fdpic_map_file_constdisp_on_uclinux(
	struct elf_fdpic_params *params,
	struct file *file,
	struct mm_struct *mm)
{
	struct elf_fdpic_loadseg *seg;
	struct elf_phdr *phdr;
	unsigned long load_addr, base = ULONG_MAX, top = 0, maddr = 0;
	int loop, ret;

	load_addr = params->load_addr;
	seg = params->loadmap->segs;

	/* determine the bounds of the contiguous overall allocation we must
	 * make */
	phdr = params->phdrs;
	for (loop = 0; loop < params->hdr.e_phnum; loop++, phdr++) {
		if (params->phdrs[loop].p_type != PT_LOAD)
			continue;

		if (base > phdr->p_vaddr)
			base = phdr->p_vaddr;
		if (top < phdr->p_vaddr + phdr->p_memsz)
			top = phdr->p_vaddr + phdr->p_memsz;
	}

	/* allocate one big anon block for everything */
	maddr = vm_mmap(NULL, load_addr, top - base,
			PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE, 0);
	if (IS_ERR_VALUE(maddr))
		return (int) maddr;

	if (load_addr != 0)
		load_addr += PAGE_ALIGN(top - base);

	/* and then load the file segments into it */
	phdr = params->phdrs;
	for (loop = 0; loop < params->hdr.e_phnum; loop++, phdr++) {
		if (params->phdrs[loop].p_type != PT_LOAD)
			continue;

		seg->addr = maddr + (phdr->p_vaddr - base);
		seg->p_vaddr = phdr->p_vaddr;
		seg->p_memsz = phdr->p_memsz;

		ret = read_code(file, seg->addr, phdr->p_offset,
				       phdr->p_filesz);
		if (ret < 0)
			return ret;

		/* map the ELF header address if in this segment */
		if (phdr->p_offset == 0)
			params->elfhdr_addr = seg->addr;

		/* clear any space allocated but not loaded */
		if (phdr->p_filesz < phdr->p_memsz) {
			if (clear_user((void *) (seg->addr + phdr->p_filesz),
				       phdr->p_memsz - phdr->p_filesz))
				return -EFAULT;
		}

		if (mm) {
			if (phdr->p_flags & PF_X) {
				if (!mm->start_code) {
					mm->start_code = seg->addr;
					mm->end_code = seg->addr +
						phdr->p_memsz;
				}
			} else if (!mm->start_data) {
				mm->start_data = seg->addr;
				mm->end_data = seg->addr + phdr->p_memsz;
			}
		}

		seg++;
	}

	return 0;
}
#endif

/*****************************************************************************/
/*
 * map a binary by direct mmap() of the individual PT_LOAD segments
 */
static int elf_fdpic_map_file_by_direct_mmap(struct elf_fdpic_params *params,
					     struct file *file,
					     struct mm_struct *mm)
{
	struct elf_fdpic_loadseg *seg;
	struct elf_phdr *phdr;
	unsigned long load_addr, delta_vaddr;
	int loop, dvset;

	load_addr = params->load_addr;
	delta_vaddr = 0;
	dvset = 0;

	seg = params->loadmap->segs;

	/* deal with each load segment separately */
	phdr = params->phdrs;
	for (loop = 0; loop < params->hdr.e_phnum; loop++, phdr++) {
		unsigned long maddr, disp, excess;
		int prot = 0, flags;
		bool k1;

		if (phdr->p_type != PT_LOAD)
			continue;

		kdebug("[LOAD] va=%lx of=%lx fs=%lx ms=%lx",
		       (unsigned long) phdr->p_vaddr,
		       (unsigned long) phdr->p_offset,
		       (unsigned long) phdr->p_filesz,
		       (unsigned long) phdr->p_memsz);

		/* determine the mapping parameters */
		if (phdr->p_flags & PF_R) prot |= PROT_READ;
		if (phdr->p_flags & PF_W) prot |= PROT_WRITE;
		if (phdr->p_flags & PF_X) prot |= PROT_EXEC;
		/* SVM: read-only segments are used by PA, so live at VA == PA */
		k1 = IS_ENABLED(CONFIG_SVM) && IS_ENABLED(CONFIG_MMU) &&
		     !(prot & PROT_WRITE);

		flags = MAP_PRIVATE;
		maddr = 0;

		switch (params->flags & ELF_FDPIC_FLAG_ARRANGEMENT) {
		case ELF_FDPIC_FLAG_INDEPENDENT:
			/* PT_LOADs are independently locatable. */
			if (IS_ENABLED(CONFIG_SVM) && IS_ENABLED(CONFIG_MMU) &&
			    mm && !mm->start_data && (prot & PROT_WRITE))
				/* Keep the initial brk below the mmap allocation area. */
				maddr = load_addr;
			break;

		case ELF_FDPIC_FLAG_HONOURVADDR:
			/* the specified virtual address must be honoured */
			maddr = phdr->p_vaddr;
			flags |= MAP_FIXED;
			break;

		case ELF_FDPIC_FLAG_CONSTDISP:
			/* constant displacement
			 * - can be mapped anywhere, but must be mapped as a
			 *   unit
			 */
			if (!dvset) {
				maddr = load_addr;
				delta_vaddr = phdr->p_vaddr;
				dvset = 1;
			} else {
				maddr = load_addr + phdr->p_vaddr - delta_vaddr;
				flags |= MAP_FIXED;
			}
			break;

		case ELF_FDPIC_FLAG_CONTIGUOUS:
			/* contiguity handled later */
			break;

		default:
			BUG();
		}

		maddr &= PAGE_MASK;

		/* create the mapping */
		disp = phdr->p_vaddr & ~PAGE_MASK;
		if (k1)
			maddr = svm_identity_map(file, phdr->p_offset - disp,
						 phdr->p_filesz + disp,
						 phdr->p_memsz + disp,
						 prot & PROT_EXEC);
#if defined(CONFIG_SVM) && defined(CONFIG_MMU)
		else if (prot & PROT_EXEC)
			maddr = -ELIBBAD;	/* W^X */
		else {
			/* FDPIC code uses direct offsets from the GOT across pages. */
			unsigned long len = phdr->p_memsz + disp;
			loff_t pos = phdr->p_offset;
			void *dst;

			maddr = vm_mmap(NULL, maddr, len, prot,
					flags | MAP_ANONYMOUS | MAP_SVM_AFFINE, 0);
			if (IS_ERR_VALUE(maddr))
				return maddr;
			dst = svm_stack_range_kaddr(current->mm, maddr, len);
			if (!dst || kernel_read(file, dst + disp, phdr->p_filesz,
						&pos) != phdr->p_filesz)
				return -ELIBBAD;
			k1 = true;	/* The remaining bytes are already zeroed. */
		}
#else
		else
			maddr = vm_mmap(file, maddr, phdr->p_memsz + disp,
					prot, flags, phdr->p_offset - disp);
#endif

		kdebug("mmap[%d] <file> sz=%llx pr=%x fl=%x of=%llx --> %08lx",
		       loop, (unsigned long long) phdr->p_memsz + disp,
		       prot, flags, (unsigned long long) phdr->p_offset - disp,
		       maddr);

		if (IS_ERR_VALUE(maddr))
			return (int) maddr;

		if ((params->flags & ELF_FDPIC_FLAG_ARRANGEMENT) ==
		    ELF_FDPIC_FLAG_CONTIGUOUS)
			load_addr += PAGE_ALIGN(phdr->p_memsz + disp);

		seg->addr = maddr + disp;
		seg->p_vaddr = phdr->p_vaddr;
		seg->p_memsz = phdr->p_memsz;

		/* map the ELF header address if in this segment */
		if (phdr->p_offset == 0)
			params->elfhdr_addr = seg->addr;

		/* clear the bit between beginning of mapping and beginning of
		 * PT_LOAD */
		if (prot & PROT_WRITE && disp > 0) {
			kdebug("clear[%d] ad=%lx sz=%lx", loop, maddr, disp);
			if (clear_user((void __user *) maddr, disp))
				return -EFAULT;
			maddr += disp;
		}

		/* clear any space allocated but not loaded
		 * - on uClinux we can just clear the lot
		 * - on MMU linux we'll get a SIGBUS beyond the last page
		 *   extant in the file
		 */
		excess = phdr->p_memsz - phdr->p_filesz;

#ifdef CONFIG_MMU
		unsigned long excess1
			= PAGE_SIZE - ((maddr + phdr->p_filesz) & ~PAGE_MASK);
		/* a K1 copy is zeroed to its end */
		if (!k1 && excess > excess1) {
			unsigned long xaddr = maddr + phdr->p_filesz + excess1;
			unsigned long xmaddr;

			flags |= MAP_FIXED | MAP_ANONYMOUS;
			xmaddr = vm_mmap(NULL, xaddr, excess - excess1,
					 prot, flags, 0);

			kdebug("mmap[%d] <anon>"
			       " ad=%lx sz=%lx pr=%x fl=%x of=0 --> %08lx",
			       loop, xaddr, excess - excess1, prot, flags,
			       xmaddr);

			if (xmaddr != xaddr)
				return -ENOMEM;
		}

		if (prot & PROT_WRITE && excess1 > 0) {
			kdebug("clear[%d] ad=%lx sz=%lx",
			       loop, maddr + phdr->p_filesz, excess1);
			if (clear_user((void __user *) maddr + phdr->p_filesz,
				       excess1))
				return -EFAULT;
		}

#else
		if (excess > 0) {
			kdebug("clear[%d] ad=%llx sz=%lx", loop,
			       (unsigned long long) maddr + phdr->p_filesz,
			       excess);
			if (clear_user((void *) maddr + phdr->p_filesz, excess))
				return -EFAULT;
		}
#endif

		if (mm) {
			if (phdr->p_flags & PF_X) {
				if (!mm->start_code) {
					mm->start_code = maddr;
					mm->end_code = maddr + phdr->p_memsz;
				}
			} else if (!mm->start_data && (!k1 || (prot & PROT_WRITE))) {
				/* brk follows data, never a VA == PA rodata copy */
				mm->start_data = maddr;
				mm->end_data = maddr + phdr->p_memsz;
			}
		}

		seg++;
	}

	return 0;
}

/*****************************************************************************/
/*
 * ELF-FDPIC core dumper
 *
 * Modelled on fs/exec.c:aout_core_dump()
 * Jeremy Fitzhardinge <jeremy@sw.oz.au>
 *
 * Modelled on fs/binfmt_elf.c core dumper
 */
#ifdef CONFIG_ELF_CORE

struct elf_prstatus_fdpic
{
	struct elf_prstatus_common	common;
	elf_gregset_t pr_reg;	/* GP registers */
	/* When using FDPIC, the loadmap addresses need to be communicated
	 * to GDB in order for GDB to do the necessary relocations.  The
	 * fields (below) used to communicate this information are placed
	 * immediately after ``pr_reg'', so that the loadmap addresses may
	 * be viewed as part of the register set if so desired.
	 */
	unsigned long pr_exec_fdpic_loadmap;
	unsigned long pr_interp_fdpic_loadmap;
	int pr_fpvalid;		/* True if math co-processor being used.  */
};

/* An ELF note in memory */
struct memelfnote
{
	const char *name;
	int type;
	unsigned int datasz;
	void *data;
};

static int notesize(struct memelfnote *en)
{
	int sz;

	sz = sizeof(struct elf_note);
	sz += roundup(strlen(en->name) + 1, 4);
	sz += roundup(en->datasz, 4);

	return sz;
}

/* #define DEBUG */

static int writenote(struct memelfnote *men, struct coredump_params *cprm)
{
	struct elf_note en;
	en.n_namesz = strlen(men->name) + 1;
	en.n_descsz = men->datasz;
	en.n_type = men->type;

	return dump_emit(cprm, &en, sizeof(en)) &&
		dump_emit(cprm, men->name, en.n_namesz) && dump_align(cprm, 4) &&
		dump_emit(cprm, men->data, men->datasz) && dump_align(cprm, 4);
}

static inline void fill_elf_fdpic_header(struct elfhdr *elf, int segs)
{
	memcpy(elf->e_ident, ELFMAG, SELFMAG);
	elf->e_ident[EI_CLASS] = ELF_CLASS;
	elf->e_ident[EI_DATA] = ELF_DATA;
	elf->e_ident[EI_VERSION] = EV_CURRENT;
	elf->e_ident[EI_OSABI] = ELF_OSABI;
	memset(elf->e_ident+EI_PAD, 0, EI_NIDENT-EI_PAD);

	elf->e_type = ET_CORE;
	elf->e_machine = ELF_ARCH;
	elf->e_version = EV_CURRENT;
	elf->e_entry = 0;
	elf->e_phoff = sizeof(struct elfhdr);
	elf->e_shoff = 0;
	elf->e_flags = ELF_FDPIC_CORE_EFLAGS;
	elf->e_ehsize = sizeof(struct elfhdr);
	elf->e_phentsize = sizeof(struct elf_phdr);
	elf->e_phnum = segs;
	elf->e_shentsize = 0;
	elf->e_shnum = 0;
	elf->e_shstrndx = 0;
	return;
}

static inline void fill_elf_note_phdr(struct elf_phdr *phdr, int sz, loff_t offset)
{
	phdr->p_type = PT_NOTE;
	phdr->p_offset = offset;
	phdr->p_vaddr = 0;
	phdr->p_paddr = 0;
	phdr->p_filesz = sz;
	phdr->p_memsz = 0;
	phdr->p_flags = 0;
	phdr->p_align = 4;
	return;
}

static inline void __fill_note(struct memelfnote *note, const char *name, int type,
			       unsigned int sz, void *data)
{
	note->name = name;
	note->type = type;
	note->datasz = sz;
	note->data = data;
	return;
}

#define fill_note(note, type, sz, data) \
	__fill_note(note, NN_ ## type, NT_ ## type, sz, data)

/*
 * fill up all the fields in prstatus from the given task struct, except
 * registers which need to be filled up separately.
 */
static void fill_prstatus(struct elf_prstatus_common *prstatus,
			  struct task_struct *p, long signr)
{
	prstatus->pr_info.si_signo = prstatus->pr_cursig = signr;
	prstatus->pr_sigpend = p->pending.signal.sig[0];
	prstatus->pr_sighold = p->blocked.sig[0];
	rcu_read_lock();
	prstatus->pr_ppid = task_pid_vnr(rcu_dereference(p->real_parent));
	rcu_read_unlock();
	prstatus->pr_pid = task_pid_vnr(p);
	prstatus->pr_pgrp = task_pgrp_vnr(p);
	prstatus->pr_sid = task_session_vnr(p);
	if (thread_group_leader(p)) {
		struct task_cputime cputime;

		/*
		 * This is the record for the group leader.  It shows the
		 * group-wide total, not its individual thread total.
		 */
		thread_group_cputime(p, &cputime);
		prstatus->pr_utime = ns_to_kernel_old_timeval(cputime.utime);
		prstatus->pr_stime = ns_to_kernel_old_timeval(cputime.stime);
	} else {
		u64 utime, stime;

		task_cputime(p, &utime, &stime);
		prstatus->pr_utime = ns_to_kernel_old_timeval(utime);
		prstatus->pr_stime = ns_to_kernel_old_timeval(stime);
	}
	prstatus->pr_cutime = ns_to_kernel_old_timeval(p->signal->cutime);
	prstatus->pr_cstime = ns_to_kernel_old_timeval(p->signal->cstime);
}

static int fill_psinfo(struct elf_prpsinfo *psinfo, struct task_struct *p,
		       struct mm_struct *mm)
{
	const struct cred *cred;
	unsigned int i, len;
	unsigned int state;

	/* first copy the parameters from user space */
	memset(psinfo, 0, sizeof(struct elf_prpsinfo));

	len = mm->arg_end - mm->arg_start;
	if (len >= ELF_PRARGSZ)
		len = ELF_PRARGSZ - 1;
	if (copy_from_user(&psinfo->pr_psargs,
		           (const char __user *) mm->arg_start, len))
		return -EFAULT;
	for (i = 0; i < len; i++)
		if (psinfo->pr_psargs[i] == 0)
			psinfo->pr_psargs[i] = ' ';
	psinfo->pr_psargs[len] = 0;

	rcu_read_lock();
	psinfo->pr_ppid = task_pid_vnr(rcu_dereference(p->real_parent));
	rcu_read_unlock();
	psinfo->pr_pid = task_pid_vnr(p);
	psinfo->pr_pgrp = task_pgrp_vnr(p);
	psinfo->pr_sid = task_session_vnr(p);

	state = READ_ONCE(p->__state);
	i = state ? ffz(~state) + 1 : 0;
	psinfo->pr_state = i;
	psinfo->pr_sname = (i > 5) ? '.' : "RSDTZW"[i];
	psinfo->pr_zomb = psinfo->pr_sname == 'Z';
	psinfo->pr_nice = task_nice(p);
	psinfo->pr_flag = p->flags;
	rcu_read_lock();
	cred = __task_cred(p);
	SET_UID(psinfo->pr_uid, from_kuid_munged(cred->user_ns, cred->uid));
	SET_GID(psinfo->pr_gid, from_kgid_munged(cred->user_ns, cred->gid));
	rcu_read_unlock();
	get_task_comm(psinfo->pr_fname, p);

	return 0;
}

/* Here is the structure in which status of each thread is captured. */
struct elf_thread_status
{
	struct elf_thread_status *next;
	struct elf_prstatus_fdpic prstatus;	/* NT_PRSTATUS */
	elf_fpregset_t fpu;		/* NT_PRFPREG */
	struct memelfnote notes[2];
	int num_notes;
};

/*
 * In order to add the specific thread information for the elf file format,
 * we need to keep a linked list of every thread's pr_status and then create
 * a single section for them in the final core file.
 */
static struct elf_thread_status *elf_dump_thread_status(long signr, struct task_struct *p, int *sz)
{
	const struct user_regset_view *view = task_user_regset_view(p);
	struct elf_thread_status *t;
	int i, ret;

	t = kzalloc_obj(struct elf_thread_status);
	if (!t)
		return t;

	fill_prstatus(&t->prstatus.common, p, signr);
	t->prstatus.pr_exec_fdpic_loadmap = p->mm->context.exec_fdpic_loadmap;
	t->prstatus.pr_interp_fdpic_loadmap = p->mm->context.interp_fdpic_loadmap;
	regset_get(p, &view->regsets[0],
		   sizeof(t->prstatus.pr_reg), &t->prstatus.pr_reg);

	fill_note(&t->notes[0], PRSTATUS, sizeof(t->prstatus), &t->prstatus);
	t->num_notes++;
	*sz += notesize(&t->notes[0]);

	for (i = 1; i < view->n; ++i) {
		const struct user_regset *regset = &view->regsets[i];
		if (regset->core_note_type != NT_PRFPREG)
			continue;
		if (regset->active && regset->active(p, regset) <= 0)
			continue;
		ret = regset_get(p, regset, sizeof(t->fpu), &t->fpu);
		if (ret >= 0)
			t->prstatus.pr_fpvalid = 1;
		break;
	}

	if (t->prstatus.pr_fpvalid) {
		fill_note(&t->notes[1], PRFPREG, sizeof(t->fpu), &t->fpu);
		t->num_notes++;
		*sz += notesize(&t->notes[1]);
	}
	return t;
}

static void fill_extnum_info(struct elfhdr *elf, struct elf_shdr *shdr4extnum,
			     elf_addr_t e_shoff, int segs)
{
	elf->e_shoff = e_shoff;
	elf->e_shentsize = sizeof(*shdr4extnum);
	elf->e_shnum = 1;
	elf->e_shstrndx = SHN_UNDEF;

	memset(shdr4extnum, 0, sizeof(*shdr4extnum));

	shdr4extnum->sh_type = SHT_NULL;
	shdr4extnum->sh_size = elf->e_shnum;
	shdr4extnum->sh_link = elf->e_shstrndx;
	shdr4extnum->sh_info = segs;
}

/*
 * dump the segments for an MMU process
 */
static bool elf_fdpic_dump_segments(struct coredump_params *cprm,
				    struct core_vma_metadata *vma_meta,
				    int vma_count)
{
	int i;

	for (i = 0; i < vma_count; i++) {
		struct core_vma_metadata *meta = vma_meta + i;

		if (!dump_user_range(cprm, meta->start, meta->dump_size))
			return false;
	}
	return true;
}

/*
 * Actual dumper
 *
 * This is a two-pass process; first we find the offsets of the bits,
 * and then they are actually written out.  If we run out of core limit
 * we just truncate.
 */
static bool elf_fdpic_core_dump(struct coredump_params *cprm)
{
	bool ret = false;
	int segs;
	int i;
	struct elfhdr *elf = NULL;
	loff_t offset = 0, dataoff;
	struct memelfnote psinfo_note, auxv_note;
	struct elf_prpsinfo *psinfo = NULL;	/* NT_PRPSINFO */
	struct elf_thread_status *thread_list = NULL;
	int thread_status_size = 0;
	elf_addr_t *auxv;
	struct elf_phdr *phdr4note = NULL;
	struct elf_shdr *shdr4extnum = NULL;
	Elf_Half e_phnum;
	elf_addr_t e_shoff;
	struct core_thread *ct;
	struct elf_thread_status *tmp;

	/* alloc memory for large data structures: too large to be on stack */
	elf = kmalloc_obj(*elf);
	if (!elf)
		goto end_coredump;
	psinfo = kmalloc_obj(*psinfo);
	if (!psinfo)
		goto end_coredump;

	for (ct = current->signal->core_state->tasks;
					ct; ct = ct->next) {
		tmp = elf_dump_thread_status(cprm->siginfo->si_signo,
					     ct->task, &thread_status_size);
		if (!tmp)
			goto end_coredump;

		tmp->next = thread_list;
		thread_list = tmp;
	}

	/* now collect the dump for the current */
	tmp = elf_dump_thread_status(cprm->siginfo->si_signo,
				     current, &thread_status_size);
	if (!tmp)
		goto end_coredump;
	tmp->next = thread_list;
	thread_list = tmp;

	segs = cprm->vma_count + elf_core_extra_phdrs(cprm);

	/* for notes section */
	segs++;

	/* If segs > PN_XNUM(0xffff), then e_phnum overflows. To avoid
	 * this, kernel supports extended numbering. Have a look at
	 * include/linux/elf.h for further information. */
	e_phnum = segs > PN_XNUM ? PN_XNUM : segs;

	/* Set up header */
	fill_elf_fdpic_header(elf, e_phnum);

	cprm->state |= COREDUMP_STATE_STARTED;
	/*
	 * Set up the notes in similar form to SVR4 core dumps made
	 * with info from their /proc.
	 */

	fill_psinfo(psinfo, current->group_leader, current->mm);
	fill_note(&psinfo_note, PRPSINFO, sizeof(*psinfo), psinfo);
	thread_status_size += notesize(&psinfo_note);

	auxv = (elf_addr_t *) current->mm->saved_auxv;
	i = 0;
	do
		i += 2;
	while (auxv[i - 2] != AT_NULL);
	fill_note(&auxv_note, AUXV, i * sizeof(elf_addr_t), auxv);
	thread_status_size += notesize(&auxv_note);

	offset = sizeof(*elf);				/* ELF header */
	offset += segs * sizeof(struct elf_phdr);	/* Program headers */

	/* Write notes phdr entry */
	phdr4note = kmalloc_obj(*phdr4note);
	if (!phdr4note)
		goto end_coredump;

	fill_elf_note_phdr(phdr4note, thread_status_size, offset);
	offset += thread_status_size;

	/* Page-align dumped data */
	dataoff = offset = roundup(offset, ELF_EXEC_PAGESIZE);

	offset += cprm->vma_data_size;
	offset += elf_core_extra_data_size(cprm);
	e_shoff = offset;

	if (e_phnum == PN_XNUM) {
		shdr4extnum = kmalloc_obj(*shdr4extnum);
		if (!shdr4extnum)
			goto end_coredump;
		fill_extnum_info(elf, shdr4extnum, e_shoff, segs);
	}

	offset = dataoff;

	if (!dump_emit(cprm, elf, sizeof(*elf)))
		goto end_coredump;

	if (!dump_emit(cprm, phdr4note, sizeof(*phdr4note)))
		goto end_coredump;

	/* write program headers for segments dump */
	for (i = 0; i < cprm->vma_count; i++) {
		struct core_vma_metadata *meta = cprm->vma_meta + i;
		struct elf_phdr phdr;
		size_t sz;

		sz = meta->end - meta->start;

		phdr.p_type = PT_LOAD;
		phdr.p_offset = offset;
		phdr.p_vaddr = meta->start;
		phdr.p_paddr = 0;
		phdr.p_filesz = meta->dump_size;
		phdr.p_memsz = sz;
		offset += phdr.p_filesz;
		phdr.p_flags = 0;
		if (meta->flags & VM_READ)
			phdr.p_flags |= PF_R;
		if (meta->flags & VM_WRITE)
			phdr.p_flags |= PF_W;
		if (meta->flags & VM_EXEC)
			phdr.p_flags |= PF_X;
		phdr.p_align = ELF_EXEC_PAGESIZE;

		if (!dump_emit(cprm, &phdr, sizeof(phdr)))
			goto end_coredump;
	}

	if (!elf_core_write_extra_phdrs(cprm, offset))
		goto end_coredump;

	/* write out the notes section */
	if (!writenote(thread_list->notes, cprm))
		goto end_coredump;
	if (!writenote(&psinfo_note, cprm))
		goto end_coredump;
	if (!writenote(&auxv_note, cprm))
		goto end_coredump;
	for (i = 1; i < thread_list->num_notes; i++)
		if (!writenote(thread_list->notes + i, cprm))
			goto end_coredump;

	/* write out the thread status notes section */
	for (tmp = thread_list->next; tmp; tmp = tmp->next) {
		for (i = 0; i < tmp->num_notes; i++)
			if (!writenote(&tmp->notes[i], cprm))
				goto end_coredump;
	}

	dump_skip_to(cprm, dataoff);

	if (!elf_fdpic_dump_segments(cprm, cprm->vma_meta, cprm->vma_count))
		goto end_coredump;

	if (!elf_core_write_extra_data(cprm))
		goto end_coredump;

	if (e_phnum == PN_XNUM) {
		if (!dump_emit(cprm, shdr4extnum, sizeof(*shdr4extnum)))
			goto end_coredump;
	}

	if (cprm->file->f_pos != offset) {
		/* Sanity check */
		printk(KERN_WARNING
		       "elf_core_dump: file->f_pos (%lld) != offset (%lld)\n",
		       cprm->file->f_pos, offset);
	}

	ret = true;

end_coredump:
	while (thread_list) {
		tmp = thread_list;
		thread_list = thread_list->next;
		kfree(tmp);
	}
	kfree(phdr4note);
	kfree(elf);
	kfree(psinfo);
	kfree(shdr4extnum);
	return ret;
}

#endif		/* CONFIG_ELF_CORE */
