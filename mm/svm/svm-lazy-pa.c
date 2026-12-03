// SPDX-License-Identifier: GPL-2.0-only
/* Lazy PA Translation: policy, counters and /proc/svm/lazy_pa_translation. */

#include <linux/export.h>
#include <linux/kernel.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/svm.h>
#include <linux/uaccess.h>

#include "svm-internal.h"

/*
 * T#62 Lazy PA Translation (formerly Option E) sysctl + counters.  Default is
 * ON: repairs and counters as in DIAG, without the per-repair and per-NOMAP
 * ratelimited lines.  DECLINE, DECODE_FAIL and unrepairable faults are loud
 * in both modes.  Write "diag" to /proc/svm/lazy_pa_translation to get the
 * PA2PA/NOMAP lines back for bottleneck analysis.
 */
int sysctl_svm_lazy_pa_policy = SVM_LAZY_PA_ON;
EXPORT_SYMBOL_GPL(sysctl_svm_lazy_pa_policy);

/* P-41b boot-wide learned TCB slot offset (see svm.h). */
unsigned long svm_l1_tls_offset_learned;
bool svm_l1_tls_offset_learned_valid;
atomic_t svm_lazy_pa_translations_ok = ATOMIC_INIT(0);
EXPORT_SYMBOL_GPL(svm_lazy_pa_translations_ok);
atomic_t svm_lazy_pa_translations_fail_decode = ATOMIC_INIT(0);
EXPORT_SYMBOL_GPL(svm_lazy_pa_translations_fail_decode);
atomic_t svm_lazy_pa_translations_fail_nomap = ATOMIC_INIT(0);
EXPORT_SYMBOL_GPL(svm_lazy_pa_translations_fail_nomap);
/*
 * P-247.  translations_fail_nomap counts ENTRY-GATE declines: every user
 * DACCVIOL whose MMFAR matched no ancestor tuple, INCLUDING the benign
 * MPU-window misses that the ordinary LRU refill then services successfully.
 * Its floor is therefore a function of the MPU region budget and it must not
 * be used as a correctness oracle.  translations_unrepairable is the loud
 * sibling: it is bumped only where such a fault is finally DELIVERED AS A
 * SIGNAL, so it is 0 on a healthy run at any region count.
 */
atomic_t svm_lazy_pa_translations_unrepairable = ATOMIC_INIT(0);
EXPORT_SYMBOL_GPL(svm_lazy_pa_translations_unrepairable);

/*
 * /proc/svm/lazy_pa_translation
 *   Read:  current policy name + counters (translations_ok,
 *          translations_fail_decode, translations_fail_nomap,
 *          translations_unrepairable).
 *          translations_fail_nomap = "Lazy PA lookup found no tuple
 *          (includes benign MPU-window misses serviced by the LRU refill)";
 *          translations_unrepairable = the subset finally delivered as a
 *          signal.
 *   Write: single token "off" / "on" / "diag" to switch policy.
 *          (Also accepted: 0/1/2 numeric values.)
 */
static int svm_lazy_pa_proc_show(struct seq_file *m, void *v)
{
	const char *name;

	switch (sysctl_svm_lazy_pa_policy) {
	case SVM_LAZY_PA_OFF:  name = "off"; break;
	case SVM_LAZY_PA_ON:   name = "on"; break;
	case SVM_LAZY_PA_DIAG: name = "diag"; break;
	default:             name = "unknown"; break;
	}
	seq_printf(m, "policy: %s\n", name);
	seq_printf(m, "translations_ok: %d\n",
		   atomic_read(&svm_lazy_pa_translations_ok));
	seq_printf(m, "translations_fail_decode: %d\n",
		   atomic_read(&svm_lazy_pa_translations_fail_decode));
	seq_printf(m, "translations_fail_nomap: %d\n",
		   atomic_read(&svm_lazy_pa_translations_fail_nomap));
	seq_printf(m, "translations_unrepairable: %d\n",
		   atomic_read(&svm_lazy_pa_translations_unrepairable));
	return 0;
}

int svm_lazy_pa_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, svm_lazy_pa_proc_show, NULL);
}

ssize_t svm_lazy_pa_proc_write(struct file *file,
				       const char __user *ubuf,
				       size_t count, loff_t *ppos)
{
	char buf[8];
	size_t n = min(count, sizeof(buf) - 1);

	if (copy_from_user(buf, ubuf, n))
		return -EFAULT;
	buf[n] = 0;
	/* strip trailing whitespace */
	while (n && (buf[n - 1] == '\n' || buf[n - 1] == ' ' ||
		     buf[n - 1] == '\t'))
		buf[--n] = 0;
	if (!strcmp(buf, "off") || !strcmp(buf, "0"))
		sysctl_svm_lazy_pa_policy = SVM_LAZY_PA_OFF;
	else if (!strcmp(buf, "on") || !strcmp(buf, "1"))
		sysctl_svm_lazy_pa_policy = SVM_LAZY_PA_ON;
	else if (!strcmp(buf, "diag") || !strcmp(buf, "2"))
		sysctl_svm_lazy_pa_policy = SVM_LAZY_PA_DIAG;
	else
		return -EINVAL;
	return count;
}
