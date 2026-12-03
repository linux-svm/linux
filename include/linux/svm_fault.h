/* SPDX-License-Identifier: GPL-2.0 */
/*
 * SVM page faults.  Architecture-independent (mm/svm/svm-fault.c).
 *
 * In an MMU kernel with SVM, user page tables are walked by
 * software only.  "Page fault" therefore means: some walk found no entry
 * that allows the access, and the mm must provide one (first touch, CoW,
 * young/dirty tracking).  The handler sleeps, so it runs in a context that
 * may sleep.  There are three ways in:
 *
 *  1. The kernel's own walk in uaccess (mm/svm/svm-uaccess.c) calls
 *     svm_user_fault() directly.
 *  2. User code whose walk missed issues a system call that the arch routes
 *     to svm_user_fault().  This is the only user entry on a machine with no
 *     memory protection hardware (for example UML).
 *  3. An access through a physical address user code already holds is
 *     stopped by the memory protection hardware (for example a store to a
 *     page that is shared copy-on-write).  Its trap handler does not
 *     sleep: it hands the physical address to svm_hwprot_fault()
 *     (include/linux/svm_hwprot.h), called from a context that may.
 */
#ifndef _LINUX_SVM_FAULT_H
#define _LINUX_SVM_FAULT_H

struct mm_struct;

/*
 * Make user virtual address @addr of the current mm usable for a load
 * (@flags 0) or a store (FAULT_FLAG_WRITE).  Returns 0 when the access can
 * be retried, -EFAULT when the address or the access is invalid, -ENOMEM,
 * or -EINTR. On VM_FAULT_SIGBUS, set *@signo to SIGBUS if supplied.
 */
int svm_user_fault(unsigned long addr, unsigned int flags, int *signo);

/*
 * The user virtual address at which @mm maps physical address @pa, or 0.
 * Sleeps (takes the folio lock for the reverse-map walk).
 */
unsigned long svm_user_pa_to_va(struct mm_struct *mm, unsigned long pa);

/*
 * One software walk of @mm's page table (mm/svm/svm-uaccess.c): the kernel
 * address of the byte at user address @addr, or NULL when no entry allows
 * the access yet.  Does not sleep and does not fault anything in.
 */
void *svm_user_walk(struct mm_struct *mm, unsigned long addr, bool write);

/*
 * Walk, fault in and walk again: the physical address behind user address
 * @va of the current mm.  Sleeps.  0, or the error of svm_user_fault().
 */
int svm_user_resolve(unsigned long va, bool write, unsigned long *pa, int *signo);

#endif /* _LINUX_SVM_FAULT_H */
