/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The hardware half of SVM's user page tables: whatever lets user code reach
 * a physical page only while a PTE of its mm allows it, and traps every
 * other access through a physical address.  An MPU on Arm Cortex-M; host
 * mprotect() on a region of physical memory for nommu UML.  It caches what
 * the PTEs allow, like a TLB; it is never where rights are kept.
 *
 * CONFIG_SVM_HARDWARE_PROTECTION.  mm/svm/svm-hwprot.c is the common part.
 * The arch provides, in <asm/svm_hwprot.h>:
 *
 *   arch_svm_hwprot_mm_init(mm)
 *	@mm starts with nothing added (also a fork child, whose mm is a
 *	copy of the parent's).
 *   arch_svm_hwprot_mm_destroy(mm)
 *	free what is left of what @mm added.
 *   arch_svm_hwprot_add(mm, addr, pa, len, vm)
 *	user code of @mm may access [pa, pa + len) (mapped at @addr) with
 *	the rights @vm (VM_READ, VM_WRITE, VM_EXEC).  Under the PTE lock,
 *	never sleeps; false when it could not be recorded (no memory).
 *   arch_svm_hwprot_remove(mm, addr, pa)
 *	it may no longer access the page at @pa.  Under the PTE lock, never
 *	sleeps.
 *
 * The trap handler never sleeps.  An access it cannot settle by itself (the
 * mm has to find the page, break CoW, fault it in) is handed to a context
 * that may sleep, which calls svm_hwprot_fault() before user code runs
 * again: on Arm the return-to-user work.
 */
#ifndef _LINUX_SVM_HWPROT_H
#define _LINUX_SVM_HWPROT_H

#include <linux/pgtable.h>

struct mm_struct;

/* The access that trapped. */
#define SVM_HWPROT_LOAD		0
#define SVM_HWPROT_STORE	1
#define SVM_HWPROT_FETCH	2

#ifdef CONFIG_SVM_HARDWARE_PROTECTION
#include <asm/svm_hwprot.h>

/* What @pte lets user code do: VM_READ / VM_WRITE / VM_EXEC, or 0. */
unsigned int svm_pte_user_rights(pte_t pte);

/* A user PTE of @mm at @addr changes from @old to @new. */
void svm_hwprot_update(struct mm_struct *mm, unsigned long addr,
		       pte_t old, pte_t new);

/*
 * Add again, from the PTE of user address @va of @mm, the protection of the
 * page at @pa, extended over the PTEs of the same page-table page that map
 * physically consecutive pages with equal rights.  False when that PTE does
 * not map @pa, allows nothing, or the add failed.
 */
bool svm_hwprot_refill(struct mm_struct *mm, unsigned long va,
		       unsigned long pa);

/*
 * Settle a trapped access of @kind through physical address @pa of the
 * current mm: find the user address (reverse map), let the mm fault it in,
 * and refill the protection.  Sleeps.  0 to retry the access; -EAGAIN when the
 * page went again before the refill; else the error of svm_user_fault().
 */
int svm_hwprot_fault(unsigned long pa, unsigned int kind);
#else
/* No per-process protection: nothing to add, nothing traps. */
static inline void arch_svm_hwprot_mm_init(struct mm_struct *mm) { }
static inline void arch_svm_hwprot_mm_destroy(struct mm_struct *mm) { }
static inline void svm_hwprot_update(struct mm_struct *mm, unsigned long addr,
				     pte_t old, pte_t new) { }
static inline bool svm_hwprot_refill(struct mm_struct *mm, unsigned long va,
				     unsigned long pa) { return true; }
#endif

#endif /* _LINUX_SVM_HWPROT_H */
