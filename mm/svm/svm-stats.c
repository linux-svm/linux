// SPDX-License-Identifier: GPL-2.0-only
/*
 * SVM counters and /proc/svm:
 *   stats                boot-wide counters
 *   self_stats           the reading process's own counters (mm->svm_mm_stats)
 *   lazy_pa_translation  Lazy PA policy (read/write) and its counters
 * arch/arm/mm/pmsa-v8-readback.c adds mpu_readback.
 */

#include <linux/init.h>
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/seq_file.h>
#include <linux/svm.h>
#include <linux/svm_mm.h>
#include <linux/svm_sigframe.h>
#include <uapi/linux/svm_prctl.h>

#include "svm-internal.h"

atomic_long_t svm_stats_get_tls_calls = ATOMIC_LONG_INIT(0);
atomic_long_t svm_stats_prctl_compat_alias_hits = ATOMIC_LONG_INIT(0);
atomic_long_t svm_stats_sigframe_fork_repairs = ATOMIC_LONG_INIT(0);
atomic_long_t svm_stats_sigframe_record_drops = ATOMIC_LONG_INIT(0);
atomic_long_t svm_stats_sigframe_delivery_overflows = ATOMIC_LONG_INIT(0);
atomic_long_t svm_stats_sigframe_fork_overflow_refusals = ATOMIC_LONG_INIT(0);
atomic_long_t svm_stats_sigframe_root_window = ATOMIC_LONG_INIT(0);
atomic_long_t svm_stats_sigframe_root_carry = ATOMIC_LONG_INIT(0);
atomic_long_t svm_stats_sigframe_root_decode_faults = ATOMIC_LONG_INIT(0);
atomic_long_t svm_stats_mpu_fault_entries = ATOMIC_LONG_INIT(0);
atomic_long_t svm_stats_mpu_lru_refills = ATOMIC_LONG_INIT(0);
atomic_long_t svm_stats_mstkerr_frame_unrepairable = ATOMIC_LONG_INIT(0);
atomic_long_t svm_stats_mstkerr_frame_redirected = ATOMIC_LONG_INIT(0);

#define SVM_STAT(name) \
	seq_printf(m, #name ": %ld\n", atomic_long_read(&svm_stats_##name))

static int svm_stats_proc_show(struct seq_file *m, void *v)
{
	u64 cycle_count = 0;

	svm_cycles_read(&cycle_count, PR_SVM_CYCLES_READ);
	seq_printf(m, "svm_cycles=%llu src=%s wrap_uncertain=%u\n", cycle_count,
		   svm_cycles_source(), svm_cycles_wrap_uncertain());
#ifdef CONFIG_SVM_FAULT_SELFTEST
	seq_printf(m, "base_decoder_selftest_failures: %d\n",
		   svm_base_decoder_selftest_status());
#else
	seq_puts(m, "base_decoder_selftest_failures: not-run\n");
#endif
	SVM_STAT(get_tls_calls);
	SVM_STAT(prctl_compat_alias_hits);
	SVM_STAT(sigframe_fork_repairs);
	SVM_STAT(sigframe_root_window);
	SVM_STAT(sigframe_root_carry);
	SVM_STAT(sigframe_root_decode_faults);
	SVM_STAT(sigframe_record_drops);
	SVM_STAT(sigframe_delivery_overflows);
	SVM_STAT(sigframe_fork_overflow_refusals);
	SVM_STAT(mpu_fault_entries);
	SVM_STAT(mpu_lru_refills);
	SVM_STAT(mstkerr_frame_unrepairable);
	SVM_STAT(mstkerr_frame_redirected);
	seq_printf(m, "translations_unrepairable: %d\n",
		   atomic_read(&svm_lazy_pa_translations_unrepairable));
	return 0;
}

#define SVM_SELF_STAT(key, id) \
	seq_printf(m, key ": %ld\n", atomic_long_read(&mm->svm_mm_stats[id]))

static int svm_self_stats_proc_show(struct seq_file *m, void *v)
{
	struct mm_struct *mm = current->mm;

	if (!mm)
		return -EINVAL;
	SVM_SELF_STAT("translations_ok", SVM_MM_STAT_LAZY_PA_TRANSLATIONS_OK);
	SVM_SELF_STAT("translations_fail_decode",
		      SVM_MM_STAT_LAZY_PA_TRANSLATIONS_FAIL_DECODE);
	SVM_SELF_STAT("translations_fail_nomap",
		      SVM_MM_STAT_LAZY_PA_TRANSLATIONS_FAIL_NOMAP);
	SVM_SELF_STAT("translations_unrepairable",
		      SVM_MM_STAT_LAZY_PA_TRANSLATIONS_UNREPAIRABLE);
	SVM_SELF_STAT("get_tls_calls", SVM_MM_STAT_GET_TLS_CALLS);
	SVM_SELF_STAT("mpu_fault_entries", SVM_MM_STAT_MPU_FAULT_ENTRIES);
	SVM_SELF_STAT("mpu_lru_refills", SVM_MM_STAT_MPU_LRU_REFILLS);
	seq_printf(m, "pin_table_live: %u\n", mm->svm_pin_table.live);
	seq_printf(m, "sigframe_ledger_count: %u\n",
		   current->svm_sigframes.count);
	seq_printf(m, "sigframe_ledger_overflow: %d\n",
		   current->svm_sigframes.overflow ? 1 : 0);
	return 0;
}

static int svm_stats_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, svm_stats_proc_show, NULL);
}

static int svm_self_stats_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, svm_self_stats_proc_show, NULL);
}

static const struct proc_ops svm_stats_proc_ops = {
	.proc_open	= svm_stats_proc_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

static const struct proc_ops svm_self_stats_proc_ops = {
	.proc_open	= svm_self_stats_proc_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

static const struct proc_ops svm_lazy_pa_proc_ops = {
	.proc_open	= svm_lazy_pa_proc_open,
	.proc_read	= seq_read,
	.proc_write	= svm_lazy_pa_proc_write,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

/* Before pmsa-v8-readback.c's late_initcall_sync() adds to the directory. */
static int __init svm_proc_init(void)
{
	struct proc_dir_entry *dir = proc_mkdir("svm", NULL);

	if (!dir)
		return -ENOMEM;
	proc_create("stats", 0444, dir, &svm_stats_proc_ops);
	proc_create("self_stats", 0444, dir, &svm_self_stats_proc_ops);
	proc_create("lazy_pa_translation", 0644, dir, &svm_lazy_pa_proc_ops);
	return 0;
}
late_initcall(svm_proc_init);
