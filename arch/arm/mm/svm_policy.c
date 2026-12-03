// SPDX-License-Identifier: GPL-2.0-only
/* ARM native exclusive retry and inherited-source actual-use control. */
#include <linux/atomic.h>
#include <linux/init.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/proc_fs.h>
#include <linux/ratelimit.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_pin.h>
#include <linux/uaccess.h>
#include <asm/svm_table.h>
#include "svm_internal.h"

enum arm_svm_retry_policy {
	ARM_SVM_RETRY_OFF,
	ARM_SVM_RETRY_ON,
	ARM_SVM_RETRY_DIAG,
};

static unsigned int arm_svm_retry_policy = ARM_SVM_RETRY_ON;
static atomic_t arm_svm_exclusive_repairs = ATOMIC_INIT(0);
static atomic_t arm_svm_source_repairs[ARM_SVM_REPAIR_COUNT];

#ifdef CONFIG_ARM_SVM_TABLE_KUNIT_TEST
unsigned int arm_svm_test_set_policy(unsigned int policy)
{
	unsigned int old = READ_ONCE(arm_svm_retry_policy);

	if (policy <= ARM_SVM_RETRY_DIAG)
		WRITE_ONCE(arm_svm_retry_policy, policy);
	return old;
}
#endif

bool arm_svm_source_repair_enabled(void)
{
	return READ_ONCE(arm_svm_retry_policy) != ARM_SVM_RETRY_OFF;
}

unsigned int arm_svm_source_repair_count(enum arm_svm_repair_kind kind)
{
	return (unsigned int)kind < ARM_SVM_REPAIR_COUNT ?
		atomic_read(&arm_svm_source_repairs[kind]) : 0;
}

void arm_svm_source_repair_note(enum arm_svm_repair_kind kind,
				unsigned long source, unsigned long target,
				unsigned long size)
{
	if ((unsigned int)kind >= ARM_SVM_REPAIR_COUNT || source == target)
		return;
	atomic_inc(&arm_svm_source_repairs[kind]);
	if (current->mm)
		atomic_inc(&current->mm->context.svm_translations_ok);
	if (READ_ONCE(arm_svm_retry_policy) == ARM_SVM_RETRY_DIAG)
		pr_warn_ratelimited("ARM SVM source repair kind=%u: %lx -> %lx size=%lu\n",
				    kind, source, target, size);
}

bool arm_svm_exclusive_retry_enabled(void)
{
	return arm_svm_source_repair_enabled();
}

void arm_svm_exclusive_retry_note(unsigned int rn, unsigned long va, unsigned long pa,
				  unsigned int size)
{
	atomic_inc(&arm_svm_exclusive_repairs);
	if (READ_ONCE(arm_svm_retry_policy) == ARM_SVM_RETRY_DIAG)
		pr_warn_ratelimited("ARM SVM exclusive retry r%u: %lx -> %lx size=%u\n",
				    rn, va, pa, size);
}

#ifdef CONFIG_PROC_FS
static int arm_svm_self_stats_show(struct seq_file *seq, void *unused)
{
	struct mm_struct *mm = current->mm;
	unsigned int pins;

	if (!mm)
		return -ESRCH;
	mmap_read_lock(mm);
	pins = svm_pins_live_count(svm_pagetable_pins(mm->svm_pagetable));
	mmap_read_unlock(mm);
	seq_printf(seq, "translations_ok: %d\n",
		   atomic_read(&mm->context.svm_translations_ok));
	seq_printf(seq, "pin_table_live: %u\n", pins);
	return 0;
}
DEFINE_PROC_SHOW_ATTRIBUTE(arm_svm_self_stats);

static int arm_svm_retry_show(struct seq_file *seq, void *unused)
{
	static const char * const names[] = { "off", "on", "diag" };

	seq_printf(seq, "policy: %s\n", names[READ_ONCE(arm_svm_retry_policy)]);
	seq_printf(seq, "excl_va_repairs: %d\n", atomic_read(&arm_svm_exclusive_repairs));
	seq_printf(seq, "data_pa_repairs: %u\n",
		   arm_svm_source_repair_count(ARM_SVM_REPAIR_DATA_PA));
	seq_printf(seq, "excl_pa_repairs: %u\n",
		   arm_svm_source_repair_count(ARM_SVM_REPAIR_EXCLUSIVE_PA));
	seq_printf(seq, "exec_pa_repairs: %u\n",
		   arm_svm_source_repair_count(ARM_SVM_REPAIR_EXEC_PA));
	seq_printf(seq, "usercopy_pa_repairs: %u\n",
		   arm_svm_source_repair_count(ARM_SVM_REPAIR_USERCOPY_PA));
	seq_puts(seq, "scope: exclusive-native-retry inherited-source-use\n");
	return 0;
}

static int arm_svm_retry_open(struct inode *inode, struct file *file)
{
	return single_open(file, arm_svm_retry_show, NULL);
}

static ssize_t arm_svm_retry_write(struct file *file, const char __user *user,
				   size_t count, loff_t *position)
{
	char buffer[16], *token;
	unsigned int policy;

	if (!count)
		return 0;
	if (count >= sizeof(buffer))
		return -EINVAL;
	if (copy_from_user(buffer, user, count))
		return -EFAULT;
	if (memchr(buffer, 0, count))
		return -EINVAL;
	buffer[count] = 0;
	token = strim(buffer);
	if (!strcmp(token, "off") || !strcmp(token, "0"))
		policy = ARM_SVM_RETRY_OFF;
	else if (!strcmp(token, "on") || !strcmp(token, "1"))
		policy = ARM_SVM_RETRY_ON;
	else if (!strcmp(token, "diag") || !strcmp(token, "2"))
		policy = ARM_SVM_RETRY_DIAG;
	else
		return -EINVAL;
	WRITE_ONCE(arm_svm_retry_policy, policy);
	return count;
}

static const struct proc_ops arm_svm_retry_ops = {
	.proc_open = arm_svm_retry_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = arm_svm_retry_write,
};

static int __init arm_svm_retry_init(void)
{
	/* Common SVM stats creates /proc/svm before this late initcall. */
	if (!proc_create("svm/lazy_pa_translation", 0644, NULL, &arm_svm_retry_ops))
		return -ENOMEM;
	if (!proc_create("svm/self_stats", 0444, NULL,
			 &arm_svm_self_stats_proc_ops))
		return -ENOMEM;
	return 0;
}
late_initcall(arm_svm_retry_init);
#endif
