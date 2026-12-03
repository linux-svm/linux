// SPDX-License-Identifier: GPL-2.0
/*
 * SVM: kernel access to user memory by walking the user page table in
 * software.  Architecture-independent; an arch uses it by building its
 * uaccess on raw_copy_{from,to}_user() and __clear_user() from here (see
 * arch/arm/include/asm/uaccess-softmmu.h).  The model is
 * arch/um/kernel/skas/uaccess.c.
 */
#include <linux/mm.h>
#include <linux/pagemap.h>
#include <linux/sched.h>
#include <linux/uaccess.h>

#include <linux/pgtable.h>
#include <linux/svm_fault.h>
#include <linux/svm_stack.h>

/*
 * The kernel address of the page behind @addr, or NULL when the
 * page table has no entry that allows the access yet.  "Allows" follows the
 * rules user code walks by: present and young, and for a store
 * also writable and dirty.  Never sleeps.  The caller keeps preemption off
 * while it uses the result.
 */
void *svm_user_walk(struct mm_struct *mm, unsigned long addr, bool write)
{
	pgd_t *pgd;
	p4d_t *p4d;
	pud_t *pud;
	pmd_t *pmd;
	pte_t pte;

	addr = untagged_addr(addr);
	if (addr >= TASK_SIZE)		/* the pgd may cover no more */
		return NULL;
	pgd = pgd_offset(mm, addr);
	if (pgd_none(*pgd) || pgd_bad(*pgd))
		return NULL;
	p4d = p4d_offset(pgd, addr);
	if (p4d_none(*p4d) || p4d_bad(*p4d))
		return NULL;
	pud = pud_offset(p4d, addr);
	if (pud_none(*pud) || pud_bad(*pud))
		return NULL;
	pmd = pmd_offset(pud, addr);
	if (pmd_none(*pmd) || pmd_bad(*pmd))
		return NULL;
	pte = ptep_get(pte_offset_kernel(pmd, addr));
	if (!pte_present(pte) || !pte_young(pte) ||
	    !pte_access_permitted(pte, write))	/* also rejects PROT_NONE */
		return NULL;
	if (write && !pte_dirty(pte))
		return NULL;
	return page_address(pte_page(pte)) + offset_in_page(addr);
}

enum soft_user_op { SOFT_USER_READ, SOFT_USER_WRITE, SOFT_USER_CLEAR };

/*
 * One page at a time: translate, do the copy with preemption off, and on a
 * miss let the mm fault the page in and try again.  Returns the number of
 * bytes NOT done.
 *
 * shortcut: preemption off is what keeps the page from being unmapped
 * between the walk and the copy -- true on UP only; an SMP port must hold a
 * page reference or the PTE lock instead.
 */
static unsigned long soft_user_copy(unsigned long uaddr, void *kbuf,
				    unsigned long n, enum soft_user_op op)
{
	struct mm_struct *mm = current->mm;
	bool write = op != SOFT_USER_READ;

	if (!mm)
		return n;

	while (n) {
		unsigned long chunk = min(n, PAGE_SIZE - offset_in_page(uaddr));
		unsigned long addr = untagged_addr(uaddr);
		void *p;

retry:
		preempt_disable();
		p = svm_user_walk(mm, addr, write);
		if (!p && addr == uaddr) {
			/* The ARM stack pointer and its derived addresses are PAs. */
			long delta;

			addr = svm_stack_pa_to_va(mm, uaddr);
			if (!addr && svm_stack_fork_delta(mm, uaddr, &delta))
				addr = svm_stack_pa_to_va(mm, uaddr + delta);
			addr = addr ?: uaddr;
			if (addr != uaddr)
				p = svm_user_walk(mm, addr, write);
		}
		if (p) {
			if (op == SOFT_USER_READ)
				memcpy(kbuf, p, chunk);
			else if (op == SOFT_USER_WRITE)
				memcpy(p, kbuf, chunk);
			else
				memset(p, 0, chunk);
		}
		preempt_enable();

		if (!p) {
			if (!faulthandler_disabled() && addr == uaddr) {
				unsigned long va = svm_user_pa_to_va(mm, uaddr);

				if (va)
					addr = va;
			}
			if (faulthandler_disabled() ||
			    svm_user_fault(addr, write ? FAULT_FLAG_WRITE : 0, NULL))
				break;
			goto retry;
		}
		uaddr += chunk;
		kbuf += chunk;
		n -= chunk;
	}
	return n;
}

unsigned long raw_copy_from_user(void *to, const void __user *from,
				 unsigned long n)
{
	return soft_user_copy((unsigned long)from, to, n, SOFT_USER_READ);
}
EXPORT_SYMBOL(raw_copy_from_user);

unsigned long raw_copy_to_user(void __user *to, const void *from,
			       unsigned long n)
{
	return soft_user_copy((unsigned long)to, (void *)from, n,
			      SOFT_USER_WRITE);
}
EXPORT_SYMBOL(raw_copy_to_user);

unsigned long __clear_user(void __user *to, unsigned long n)
{
	return soft_user_copy((unsigned long)to, NULL, n, SOFT_USER_CLEAR);
}
EXPORT_SYMBOL(__clear_user);
