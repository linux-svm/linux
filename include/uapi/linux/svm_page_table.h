/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef _UAPI_LINUX_SVM_PAGE_TABLE_H
#define _UAPI_LINUX_SVM_PAGE_TABLE_H

/*
 * SVM user-readable page table format. The root and each leaf occupy one
 * 4 KiB page. Each entry is an unsigned long in the task's native ABI, so
 * ARM32 uses 32-bit entries and UML x86_64 uses 64-bit entries.
 *
 * The virtual range starts at an architecture-defined, 1 GiB-aligned base.
 * Bits [29:21] select one of 512 root entries, bits [20:12] select one of
 * 512 leaf entries, and bits [11:0] are the page offset. A set valid bit
 * means that the remaining high bits name a page-aligned user-visible leaf
 * address (root) or translated address (leaf). An unset valid bit means no
 * mapping; the other bits must not be followed by userspace.
 *
 * The kernel must publish a leaf's user mapping before publishing its root
 * entry, and keep a published leaf alive until readers of that mm have
 * stopped. The architecture is responsible for exposing the table pages
 * read-only to the task and for switching host aliases between address spaces.
 */
#define SVM_PT_PAGE_SHIFT	12
#define SVM_PT_L1_SHIFT	21
#define SVM_PT_L2_SHIFT	12
#define SVM_PT_LEVEL_ENTRIES	512UL
#define SVM_PT_INDEX_MASK	(SVM_PT_LEVEL_ENTRIES - 1)
#define SVM_PT_SPAN		(1UL << 30)
#define SVM_PT_VALID		1UL
#define SVM_PT_ADDR_MASK	(~((1UL << SVM_PT_PAGE_SHIFT) - 1))

/* Optional stack-anchor header in the 32 bytes immediately before the root.
 * Publish stamp last before exposing the root. Generation writes are HI then
 * LO with release ordering; readers sample HI/LO/HI and reject odd values.
 * Completed generations have nonzero low words; exhaustion stays odd forever.
 * Header/table pages are read-only and non-executable to the owning task.
 */
#define SVM_STACK_HEADER_SIZE	32UL
#define SVM_STACK_HEADER_STAMP	0x53564d43U /* magic 0x53564d41 ^ version 2 */
#define SVM_STACK_POLICY_FORCE_VA 0U

#ifndef __ASSEMBLY__
#include <linux/types.h>

struct svm_stack_header {
	__u32 reserved0;
	__u32 gate_controls;
	__u32 reserved1;
	__u32 reserved2;
	__u32 gen_hi;
	__u32 gen_lo;
	__u32 policy;
	__u32 stamp;
};
#endif

#endif /* _UAPI_LINUX_SVM_PAGE_TABLE_H */
