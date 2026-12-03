/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _MM_SVM_INTERNAL_H
#define _MM_SVM_INTERNAL_H

#include <linux/types.h>

struct file;
struct inode;

/* /proc/svm/lazy_pa_translation (svm-lazy-pa.c), registered by svm-stats.c. */
int svm_lazy_pa_proc_open(struct inode *inode, struct file *file);
ssize_t svm_lazy_pa_proc_write(struct file *file, const char __user *ubuf,
			       size_t count, loff_t *ppos);

#endif /* _MM_SVM_INTERNAL_H */
