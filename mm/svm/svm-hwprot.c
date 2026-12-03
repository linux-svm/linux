// SPDX-License-Identifier: GPL-2.0
/*
 * The hardware half of SVM's user page tables, common part
 * (include/linux/svm_hwprot.h).
 */

#include <linux/mm.h>
#include <linux/sched.h>
#include <linux/svm_fault.h>
#include <linux/svm_hwprot.h>

unsigned int svm_pte_user_rights(pte_t pte)
{
	unsigned int vm;

	/* An old (not young) PTE traps the first access: young tracking. */
	if (!pte_access_permitted(pte, false) || !pte_young(pte))
		return 0;
	vm = VM_READ;
	/* A clean PTE traps the first store: dirty tracking. */
	if (pte_access_permitted(pte, true) && pte_dirty(pte))
		vm |= VM_WRITE;
	if (pte_exec(pte))
		vm |= VM_EXEC;
	return vm;
}

void svm_hwprot_update(struct mm_struct *mm, unsigned long addr,
		       pte_t old, pte_t new)
{
	unsigned int ovm = svm_pte_user_rights(old);
	unsigned int nvm = svm_pte_user_rights(new);

	if (ovm && ovm == nvm && pte_pfn(old) == pte_pfn(new))
		return;
	if (ovm)
		arch_svm_hwprot_remove(mm, addr, PFN_PHYS(pte_pfn(old)));
	if (nvm)
		arch_svm_hwprot_add(mm, addr, PFN_PHYS(pte_pfn(new)), PAGE_SIZE,
				    nvm);
}

bool svm_hwprot_refill(struct mm_struct *mm, unsigned long va,
		       unsigned long pa)
{
	unsigned long pfn = PHYS_PFN(pa);
	unsigned int idx, lo, hi, vm;
	pte_t *ptep, *table;
	spinlock_t *ptl;
	pmd_t *pmd;
	bool ok = false;

	pmd = pmd_offset(pud_offset(p4d_offset(pgd_offset(mm, va), va), va), va);
	if (pmd_none(*pmd) || pmd_bad(*pmd))
		return false;
	/* Under the PTE lock, like every other add. */
	ptep = pte_offset_map_lock(mm, pmd, va, &ptl);
	if (!ptep)
		return false;
	idx = pte_index(va);
	table = ptep - idx;
	vm = svm_pte_user_rights(ptep_get(ptep));
	if (!vm || pte_pfn(ptep_get(ptep)) != pfn)
		goto out;

	for (lo = idx; lo > 0; lo--) {
		pte_t pte = ptep_get(&table[lo - 1]);

		if (svm_pte_user_rights(pte) != vm ||
		    pte_pfn(pte) != pfn - (idx - lo + 1))
			break;
	}
	for (hi = idx + 1; hi < PTRS_PER_PTE; hi++) {
		pte_t pte = ptep_get(&table[hi]);

		if (svm_pte_user_rights(pte) != vm ||
		    pte_pfn(pte) != pfn + (hi - idx))
			break;
	}
	ok = arch_svm_hwprot_add(mm, (va & PAGE_MASK) - ((idx - lo) << PAGE_SHIFT),
				 PFN_PHYS(pfn - (idx - lo)),
				 (unsigned long)(hi - lo) << PAGE_SHIFT, vm);
out:
	pte_unmap_unlock(ptep, ptl);
	return ok;
}

static const unsigned int svm_hwprot_fault_flags[] = {
	[SVM_HWPROT_LOAD]	= FAULT_FLAG_USER,
	[SVM_HWPROT_STORE]	= FAULT_FLAG_USER | FAULT_FLAG_WRITE,
	[SVM_HWPROT_FETCH]	= FAULT_FLAG_USER | FAULT_FLAG_INSTRUCTION,
};

int svm_hwprot_fault(unsigned long pa, unsigned int kind)
{
	struct mm_struct *mm = current->mm;
	unsigned long va;
	int err;

	if (!mm || kind >= ARRAY_SIZE(svm_hwprot_fault_flags))
		return -EFAULT;
	/* TODO(svm-mmu): a stale PA (Lazy PA Translation) is repaired here. */
	va = svm_user_pa_to_va(mm, pa);
	if (!va)
		return -EFAULT;
	err = svm_user_fault(va, svm_hwprot_fault_flags[kind], NULL);
	if (err)
		return err;
	return svm_hwprot_refill(mm, va, pa) ? 0 : -EAGAIN;
}
