/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef _UAPI_LINUX_SVM_PRCTL_H
#define _UAPI_LINUX_SVM_PRCTL_H

#define PR_SVM_BASE			0x53764d00
#define PR_GET_SVM_L1_TABLE		0x53764d01

/*
 * arg2: PA, arg3: byte span (0 means 1), arg4: unsigned long *VA output,
 * arg5: 0 preserves the existing source conversion; CURRENT requests an inverse of
 * known-current physical backing only, bypassing inherited history. No other
 * WRITE requires CURRENT and a writable current VMA for the complete span.
 * No other flag bits are accepted. Returns EACCES for a read-only VMA,
 * ENOENT if no mapping covers the PA,
 * ERANGE if the span is not covered, or ENOTUNIQ if the PA has VA aliases.
 */
#define PR_SVM_PHYS2VIRT			0x53764d02
#define PR_SVM_PHYS2VIRT_CURRENT		1
#define PR_SVM_PHYS2VIRT_WRITE		2

/*
 * arg2: root word offset from the thread pointer; args3-5 must be zero.
 * Installs the root in writable TLS within the ELF note's TCB size, then
 * enables SVM virtual addresses for subsequent user mmap calls.
 */
#define PR_SVM_INSTALL_L1_TLS		0x53764d03

/*
 * Exact immutable file-backed owner, ARM era2 only. Current canonical or
 * unambiguous current PA bounds [arg2,arg3), page aligned; args4/5 zero.
 * Only an exclusive whole initialized/allocated region with no aliases,
 * pins, repair registrations or same-origin sibling is admitted. Success
 * removes WRITE and MAYWRITE permanently and permits unchanged-PA fork
 * inheritance. (0,0) clears future sharing only; existing seals remain.
 * Subranges/anonymous owners return ENOENT, unsupported ownership EOPNOTSUPP,
 * outstanding page references/repair rows EBUSY, duplicates EEXIST; limit16.
 */
#define PR_SVM_REGISTER_RELRO		0x53764d04

/*
 * Whole-region share-on-fork compatibility policy. arg2/arg3 are the source
 * start/exclusive end; args4/5 must be zero. (0,0) clears future fork policy,
 * preserving write visibility of already shared backing. The backend must
 * opt in; ARM is unsupported. Registration proves exact current canonical
 * and backing ownership; subranges, active private COW and aliases refuse.
 * Retained shared mappings cannot be moved/resized by mremap in this version.
 * RELRO sealing is the separate helper04 contract, never implied here.
 */
#define PR_SVM_SHARE_REGION		0x53764d05

/*
 * Legacy declared GOT storage: arg2/arg3 are current owned PA bounds [start,end),
 * arg4 is MODULE or POOL_CHUNK. MODULE optionally takes a module_id at arg5;
 * POOL_CHUNK requires arg5 zero and exactly one aligned page. u32-aligned
 * identical registrations are idempotent. Only MODULE may overlay PA_SLOT.
 * Limits shared with 07 are 256 rows (including cookie history) and 256 KiB of
 * union coverage. MAIN checks executable dev/ino before idempotency.
 * Private child storage is value-matched as u32 words against known moved
 * sources; nonmatching words and complete typed overlays remain unchanged.
 * Exec/teardown clears all rows; unmap/replacement removes intersecting rows.
 * Registration does not enable fork or make SAVE_STACK inheritance supported.
 */
#define PR_SVM_REGISTER_GOT		0x53764d06
#define PR_SVM_GOT_MODULE		1
#define PR_SVM_GOT_POOL_CHUNK		2

/*
 * Versioned, in/out module-cookie and exact PA-slot registration object.
 * arg2 points to the object, arg3 is its size; args4-5 must be zero.
 * Repeated identical live registration is idempotent. Retired cookies return
 * ESTALE; a live cookie with another module base returns EKEYREJECTED.
 *
 * MODULE supplies a disjoint, readable, owned physical span and matching
 * module_start. MAIN checks dev/ino against the current executable. REGISTER
 * returns a slot/generation cookie; UNREGISTER takes only that cookie.
 * VALIDATE takes the cookie and module_start. Zero all unused fields.
 * Cookie-owned operations also accept a declared inherited module_start when
 * its complete source span selects exactly that cookie's live canonical owner.
 * Cookie generation, exact owner base and current mapping checks still apply.
 *
 * TYPED PA_SLOT supplies its owner cookie/base and a disjoint owned span of
 * u32 values at value_offset in stride-byte records. It may lie entirely
 * inside or outside its owner span. SAVE_STACK uses stride 8/value_offset 4,
 * a nonzero owner_tp tag, and no cookie/base. UNREGISTER_TYPED matches the
 * exact span, type and cookie/tag, with stride/value_offset zero.
 *
 * Each table permits 256 module/typed rows and 256 KiB of union coverage.
 * Cookies reuse the lowest free slot with an incremented generation; a slot
 * at generation 65535 is permanently retired. Module release removes its
 * PA_SLOT rows, but not another owner's standalone rows or SAVE_STACK rows.
 * Unmap or user-visible backing replacement retires intersecting modules
 * and typed spans. Fork with live registrations is currently unsupported.
 */
#define PR_SVM_MODULE_REGISTRY		0x53764d07
#define PR_SVM_REGISTRY_VERSION_1	1
#define PR_SVM_REG_REGISTER_MODULE	1
#define PR_SVM_REG_UNREGISTER_MODULE	2
#define PR_SVM_REG_REGISTER_TYPED	3
#define PR_SVM_REG_VALIDATE_COOKIE	4
#define PR_SVM_REG_UNREGISTER_TYPED	5
/*
 * Explicit process ABI declarations, not instruction discovery. REGISTER_ENTRY
 * uses type FORK_ENTRY_* and an existing owner cookie/module_start. phys_start
 * is a code source address (canonical SVM VA or checked PA), phys_end is its
 * exclusive end in the same coordinates. The entire span must resolve once
 * to owned executable bytes of the exact architecture-supported layout.
 * UNREGISTER_ENTRY uses only type, cookie and module_start. Other fields zero.
 * Each module/kind has one declaration; identical declarations are idempotent.
 * The table permits 32 entries of at most 64 bytes each. Entry declarations
 * neither enable fork nor publish a runnable child. Unsupported backends fail.
 */
#define PR_SVM_REG_REGISTER_ENTRY		6
#define PR_SVM_REG_UNREGISTER_ENTRY	7
#define PR_SVM_FORK_ENTRY_FORK		1
#define PR_SVM_FORK_ENTRY_CLONE5		2
#define PR_SVM_REG_PA_SLOT		3
#define PR_SVM_REG_SAVE_STACK		4
#define PR_SVM_GOT_ID_MAIN		(1U << 0)

/*
 * Reset global unique shared-COW backing-region high-water gauges to their
 * current values. arg2..arg5 must be zero. This is one serialized checkpoint
 * of both bytes and regions, independent of the caller's own mappings.
 */
#define PR_SVM_COW_STATS_CHECKPOINT	0x53764d08

/*
 * PIN_SPAN: arg2 is an SVM VA, arg3 a nonzero byte length, arg4 points to
 * svm_pin_out; arg5 must be zero. Retain writable, contiguous physical pages
 * until UNPIN_SPAN takes the returned nonzero token in arg2 (args3-5 zero).
 * Up to SVM_PIN_MAX_SPANS tokens may be live per table. Tokens are never
 * recycled within a table; overflow fails. Exit/exec releases remaining pins.
 * Pinning retains pages, not VMA permissions: unmap/replacement still revoke
 * user access to the old backing. Fork inheritance is not yet supported.
 */
#define PR_SVM_PIN_SPAN			0x53764d09
#define PR_SVM_UNPIN_SPAN		0x53764d0a
#define SVM_PIN_MAX_SPANS		128

/*
 * Read a wrap-extended DWT cycle count into the owned writable u64 at arg2.
 * arg3 selects READ or REBASE; args4-5 must be zero. Missing DT-authorized
 * hardware returns ENODEV. A missed-wrap gap returns EOVERFLOW until REBASE.
 * No output bytes change on failure. This never substitutes wall-clock ns.
 * SELFTEST_GAP is reserved for CONFIG_SVM_DEBUG_SELFTEST builds.
 */
#define PR_SVM_GET_CYCLES		0x53764d0b
#define PR_SVM_CYCLES_READ		0
#define PR_SVM_CYCLES_REBASE		1
#define PR_SVM_CYCLES_SELFTEST_GAP	2

#ifndef __ASSEMBLY__
#include <linux/types.h>

/* Donor legacy06 identity layout; zero reserved and unknown flags. */
struct pr_svm_got_module_id {
	__u64 dev;
	__u64 ino;
	__u32 flags;
	__u32 reserved;
};

struct svm_pin_out {
	__u32 pa;
	__u32 token;
};

struct pr_svm_module_cookie {
	__u16 dense_slot;
	__u16 generation;
};

struct pr_svm_module_registry {
	__u16 version;
	__u16 size;
	__u16 operation;
	__u16 type;
	__u32 flags;
	struct pr_svm_module_cookie cookie;
	__u32 stride;
	__u32 value_offset;
	__aligned_u64 phys_start;
	__aligned_u64 phys_end;
	__aligned_u64 module_start;
	__aligned_u64 owner_tp;
	__aligned_u64 module_dev;
	__aligned_u64 module_ino;
	__u32 module_flags;
	__u32 reserved0;
	__aligned_u64 reserved[2];
};
#endif

#define PR_SVM_COMPAT_GET_SVM_L1_TABLE		65
#define PR_SVM_COMPAT_INSTALL_L1_TLS		67
#define PR_SVM_COMPAT_REGISTER_RELRO		68
#define PR_SVM_COMPAT_SHARE_REGION		69
#define PR_SVM_COMPAT_REGISTER_GOT		70
#define PR_SVM_COMPAT_MODULE_REGISTRY		71
#define PR_SVM_COMPAT_COW_STATS_CHECKPOINT		72
#define PR_SVM_COMPAT_PIN_SPAN		73
#define PR_SVM_COMPAT_UNPIN_SPAN		74
#define PR_SVM_COMPAT_GET_CYCLES		75

#endif /* _UAPI_LINUX_SVM_PRCTL_H */
