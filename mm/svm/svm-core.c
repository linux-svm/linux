// SPDX-License-Identifier: GPL-2.0-only
/*
 * Per-mm SVM state: set up with the mm and freed with it.
 */

#include <linux/mm.h>
#include <linux/string.h>
#include <linux/svm.h>
#include <linux/svm_hwprot.h>
#include <linux/svm_pin.h>
#include <linux/svm_stack.h>

/*
 * Every per-mm SVM field to its empty state.  Called from mm_init(): for the
 * fresh mm of an exec and, in dup_mm(), right after the child's mm_struct
 * was memcpy'd from the parent's.  Whatever still points at the parent's
 * memory is reset here, before anything in the fork can fail, so that the
 * child's teardown never frees it.
 */
void svm_mm_init(struct mm_struct *mm)
{
	arch_svm_hwprot_mm_init(mm);
	svm_stack_mm_init(mm);
	memset(&mm->svm_pin_table, 0, sizeof(mm->svm_pin_table));
	memset(mm->svm_mm_stats, 0, sizeof(mm->svm_mm_stats));
}

/* __mmdrop(): free what the mm still owns of SVM state. */
void svm_mm_destroy(struct mm_struct *mm)
{
	arch_svm_hwprot_mm_destroy(mm);
	svm_pin_release_all(mm);
}

/* The TCB that PR_SVM_INSTALL_L1_TLS writes into: the era-2 layout. */
unsigned long svm_mm_tcb_size(const struct mm_struct *mm)
{
	return SVM_ARM_TCB_SIZE_ERA2;
}
