// SPDX-License-Identifier: GPL-2.0-only
/* Preserve altstack user coordinates; resolve checked PA bounds at use. */
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/overflow.h>
#include <linux/sched/signal.h>
#include <linux/svm_mmap.h>
#include <asm/signal.h>

/* mmap_lock and nommu_region_sem protect the complete affine PA proof. */
static int arm_svm_altstack_range(struct mm_struct *mm, unsigned long permissions,
				  unsigned long *first, unsigned long *top)
{
	unsigned long va, pa;
	int ret;

	ret = svm_resolve_source_span(mm, current->sas_ss_sp,
				      current->sas_ss_size, permissions,
				      false, &va, &pa);
	if (ret)
		return ret;
	/* The exclusive end is not itself a byte belonging to the mapping. */
	if (check_add_overflow(pa, current->sas_ss_size, top))
		return -EOVERFLOW;
	*first = pa;
	return 0;
}

static bool arm_svm_altstack_contains(struct mm_struct *mm, unsigned long sp,
				      unsigned long first, unsigned long top)
{
	unsigned long va, last;

	/* A downward stack's SP may equal its exclusive top. Resolve SP-1. */
	if (!sp || svm_resolve_source_span(mm, sp - 1, 1, 0, false, &va, &last))
		return false;
	return last >= first && last < top;
}

/*
 * Current ARM callers run in process context with IRQs enabled: do_sigaltstack
 * checks before sigaltstack_lock; get_sigframe follows get_signal's unlock.
 * Do not call these helpers from a siglock/IRQ-side signal-state observer.
 */
int arm_svm_on_sig_stack(unsigned long sp)
{
	struct mm_struct *mm = current->mm;
	unsigned long first, top;
	bool on_stack = false;

	if (!mm || !svm_mmap_enabled(mm))
		return -1;
	if (!current->sas_ss_size || current->sas_ss_flags & SS_DISABLE)
		return 0;
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	if (!arm_svm_altstack_range(mm, 0, &first, &top))
		on_stack = arm_svm_altstack_contains(mm, sp, first, top);
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	return on_stack;
}

int arm_svm_sigaltstack_top(unsigned long sp, unsigned long *result)
{
	struct mm_struct *mm = current->mm;
	unsigned long first, top;
	int ret = 0;

	if (!mm || !svm_mmap_enabled(mm))
		return -1;
	if (!current->sas_ss_size || current->sas_ss_flags & SS_DISABLE)
		return 0;
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	if (arm_svm_altstack_range(mm, VM_WRITE, &first, &top)) {
		ret = -EFAULT;
		goto out;
	}
	if (!(current->sas_ss_flags & SS_AUTODISARM) &&
	    arm_svm_altstack_contains(mm, sp, first, top))
		goto out;
	*result = top;
	ret = 1;
out:
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	return ret;
}
