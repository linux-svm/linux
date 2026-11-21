/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SVM_MM_H
#define _LINUX_SVM_MM_H
#include <linux/atomic.h>
#include <linux/sched.h>
#include <linux/mm_types.h>

#if defined(CONFIG_SVM) && defined(CONFIG_MMU)
extern atomic_long_t svm_stats_prctl_compat_alias_hits;

/*
 * Per-mm counters (enum svm_mm_stat_id in <linux/svm.h>), charged next to
 * the boot-wide svm_stats_* globals.  Safe from any context, also noinstr
 * code and kernel threads (no mm): no lock, no allocation, one raw atomic.
 */
static __always_inline void svm_mm_stat_add(unsigned int id, long n)
{
	struct task_struct *tsk = current;
	struct mm_struct *mm;

	if (unlikely(id >= SVM_MM_STAT_NR) || !tsk)
		return;
	mm = tsk->mm;
	if (!mm)
		return;
	raw_atomic_long_add(n, &mm->svm_mm_stats[id]);
}

static __always_inline void svm_mm_stat_inc(unsigned int id)
{
	svm_mm_stat_add(id, 1);
}
#endif

#endif
