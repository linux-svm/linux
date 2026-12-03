/* SPDX-License-Identifier: GPL-2.0 */
/*
 * "TLB" flushing for CONFIG_SVM.
 *
 * There is no TLB: nothing caches a translation in hardware.  What does
 * cache the user page tables is
 *   - the MPU: a region lets user code touch a physical range without asking,
 *   - user space: a thread may hold a physical address it translated earlier.
 * The MPU follows every user PTE store itself (set_ptes() in
 * arch/arm/mm/soft-mmu.c), stacks included (every page of a stack block
 * has a PTE). Bulk page-table moves also revoke the separate user-walk
 * cache through these flush hooks. The kernel has no page tables either.
 */
#ifndef _ASMARM_TLBFLUSH_SOFTMMU_H
#define _ASMARM_TLBFLUSH_SOFTMMU_H

#ifndef __ASSEMBLY__

struct mm_struct;
struct vm_area_struct;

#ifdef CONFIG_SVM_HARDWARE_PROTECTION
#include <asm/svm-user-walk.h>

static inline void flush_tlb_range(struct vm_area_struct *vma,
				   unsigned long start, unsigned long end)
{
	arm_svm_user_walk_flush_vma(vma);
}
static inline void flush_tlb_mm(struct mm_struct *mm)
{
	arm_svm_user_walk_flush_mm(mm);
}
static inline void flush_tlb_page(struct vm_area_struct *vma,
				  unsigned long uaddr)
{
	arm_svm_user_walk_flush_vma(vma);
}
#else
static inline void flush_tlb_range(struct vm_area_struct *vma,
				   unsigned long start, unsigned long end) { }
static inline void flush_tlb_mm(struct mm_struct *mm) { }
static inline void flush_tlb_page(struct vm_area_struct *vma,
				  unsigned long uaddr) { }
#endif

static inline void flush_tlb_all(void) { }
static inline void flush_tlb_kernel_page(unsigned long kaddr) { }
static inline void flush_tlb_kernel_range(unsigned long start,
					  unsigned long end) { }
static inline void flush_bp_all(void) { }

#define local_flush_tlb_all()			flush_tlb_all()
#define local_flush_tlb_mm(mm)			flush_tlb_mm(mm)
#define local_flush_tlb_page(vma, addr)		flush_tlb_page(vma, addr)
#define local_flush_tlb_range(vma, s, e)	flush_tlb_range(vma, s, e)
#define local_flush_tlb_kernel_page(addr)	flush_tlb_kernel_page(addr)
#define local_flush_tlb_kernel_range(s, e)	flush_tlb_kernel_range(s, e)
#define local_flush_bp_all()			flush_bp_all()

/* Nothing walks the first-level entries behind the kernel's back. */
static inline void flush_pmd_entry(void *pmd) { }
static inline void clean_pmd_entry(void *pmd) { }

/* A PTE was just installed by a fault: nothing to preload. */
#define update_mmu_cache_range(vmf, vma, addr, ptep, nr)	do { } while (0)
#define update_mmu_cache(vma, addr, ptep)			do { } while (0)
#define update_mmu_cache_pmd(vma, address, pmd)			do { } while (0)

#endif /* __ASSEMBLY__ */
#endif /* _ASMARM_TLBFLUSH_SOFTMMU_H */
