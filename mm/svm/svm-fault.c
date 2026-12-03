// SPDX-License-Identifier: GPL-2.0
/*
 * SVM page faults: the way from a failed software page-table walk, or from
 * an MPU fault, into the generic mm.  See <linux/svm_fault.h>.
 */
#include <linux/mm.h>
#include <linux/overflow.h>
#include <linux/io.h>
#include <linux/pagemap.h>
#include <linux/rmap.h>
#include <linux/sched/signal.h>
#include <linux/svm_fault.h>
#include <linux/svm_identity.h>
#include <linux/svm_stack.h>

int svm_user_fault(unsigned long addr, unsigned int flags, int *signo)
{
	struct mm_struct *mm = current->mm;
	struct vm_area_struct *vma;
	vm_fault_t fault;

	if (!mm)
		return -EFAULT;
	flags |= FAULT_FLAG_ALLOW_RETRY | FAULT_FLAG_KILLABLE;

retry:
	mmap_read_lock(mm);
	vma = find_vma(mm, addr);
	/* No stack growth: an SVM stack is one contiguous block of fixed size. */
	if (!vma || vma->vm_start > addr)
		goto bad;
	if (flags & FAULT_FLAG_WRITE) {
		if (!(vma->vm_flags & VM_WRITE))
			goto bad;
	} else if (!(vma->vm_flags & (VM_READ | VM_EXEC | VM_WRITE))) {
		goto bad;
	}

	fault = handle_mm_fault(vma, addr, flags, NULL);

	if (fault & VM_FAULT_COMPLETED)
		return 0;		/* likewise */
	if (fault & VM_FAULT_RETRY) {
		if (fatal_signal_pending(current))
			return -EINTR;	/* the lock is already released */
		flags |= FAULT_FLAG_TRIED;
		goto retry;
	}
	mmap_read_unlock(mm);

	if (fault & VM_FAULT_OOM)
		return -ENOMEM;
	if (signo && (fault & VM_FAULT_SIGBUS))
		*signo = SIGBUS;
	if (fault & VM_FAULT_ERROR)
		return -EFAULT;
	return 0;
bad:
	mmap_read_unlock(mm);
	return -EFAULT;
}

/*
 * Physical to virtual, through the reverse map.  This is what replaces the
 * PA -> VA tree of the old mm/svm (svm-revmap.c) for everything the generic
 * mm maps.
 */
struct svm_pa_to_va {
	struct mm_struct *mm;
	unsigned long va;
	unsigned long offset;
	bool ambiguous;
};

static bool svm_pa_to_va_one(struct folio *folio, struct vm_area_struct *vma,
			     unsigned long address, void *arg)
{
	struct svm_pa_to_va *q = arg;

	if (vma->vm_mm != q->mm)
		return true;		/* keep looking */
	if (check_add_overflow(address, q->offset, &address) ||
	    address < vma->vm_start || address >= vma->vm_end)
		return true;
	if (q->va && q->va != address) {
		q->ambiguous = true;
		return false;
	}
	q->va = address;
	return true;
}

unsigned long svm_user_pa_to_va(struct mm_struct *mm, unsigned long pa)
{
	struct svm_pa_to_va q = { .mm = mm };
	struct rmap_walk_control rwc = {
		.rmap_one = svm_pa_to_va_one,
		.arg = &q,
	};
	unsigned long pfn = PHYS_PFN(pa);
	struct folio *folio;

	/* A stack block is not in the reverse map; its list answers. */
	q.va = svm_stack_pa_to_va(mm, pa);
	if (!q.va) {
		long delta;

		if (svm_stack_fork_delta(mm, pa, &delta))
			q.va = svm_stack_pa_to_va(mm, pa + delta);
	}
	if (q.va)
		return q.va;

	/* Identity-backed text can fault before a PTE exists for rmap. */
	if (svm_identity_contains(mm, pa))
		return pa;

	if (!pfn_valid(pfn))
		return 0;
	folio = pfn_folio(pfn);
	if (!folio_try_get(folio))
		return 0;
	q.offset = (pfn - folio_pfn(folio)) << PAGE_SHIFT;
	if (folio_mapped(folio)) {
		folio_lock(folio);
		rmap_walk(folio, &rwc);
		folio_unlock(folio);
	}
	if (q.ambiguous)
		q.va = 0;
	if (q.va)
		q.va += offset_in_page(pa);
	folio_put(folio);
	return q.va;
}

int svm_user_resolve(unsigned long va, bool write, unsigned long *pa, int *signo)
{
	struct mm_struct *mm = current->mm;
	int tries, err;

	if (!mm)
		return -EFAULT;
	for (tries = 0; tries < 3; tries++) {
		void *p;

		preempt_disable();
		p = svm_user_walk(mm, va, write);
		if (!p && tries == 0) {
			unsigned long stack_va = svm_stack_pa_to_va(mm, va);
			long delta;

			if (!stack_va && svm_stack_fork_delta(mm, va, &delta))
				stack_va = svm_stack_pa_to_va(mm, va + delta);
			if (stack_va) {
				va = stack_va;
				p = svm_user_walk(mm, va, write);
			}
		}
		preempt_enable();
		if (p) {
			*pa = virt_to_phys(p);
			return 0;
		}
		if (tries == 0) {
			unsigned long mapped = svm_user_pa_to_va(mm, va);

			if (mapped)
				va = mapped;
		}
		err = svm_user_fault(va, write ? FAULT_FLAG_WRITE : 0, signo);
		if (err)
			return err;
	}
	return -EFAULT;
}
