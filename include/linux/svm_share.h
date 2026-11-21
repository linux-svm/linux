/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SVM_SHARE_H
#define _LINUX_SVM_SHARE_H

#include <linux/errno.h>
#include <linux/types.h>

struct mm_struct;
struct vm_area_struct;
struct svm_shares;
struct seq_file;

#ifdef CONFIG_UML_SVM_TABLE_KUNIT_TEST
enum svm_share_test_lock_op {
	SVM_SHARE_TEST_REGISTER,
	SVM_SHARE_TEST_CLEAR,
	SVM_SHARE_TEST_FORK,
};

void svm_share_test_lock_hook(struct mm_struct *mm,
			      enum svm_share_test_lock_op op, bool acquired);
#endif

#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
/* Request owns mmap write locking; source is current backing/canonical only. */
int svm_share_request(struct mm_struct *mm, unsigned long start,
		      unsigned long end, unsigned long arg4, unsigned long arg5);
/* Detached metadata clone before child VMA mapping; both mmap write locks held. */
int svm_share_clone(struct mm_struct *child, struct mm_struct *parent);
void svm_share_finish_clone(struct mm_struct *child);
void svm_share_destroy(struct svm_shares *shares);
/* Nonallocating commit edge, before canonical ownership/backing is removed. */
void svm_share_invalidate(struct svm_shares *shares, unsigned long va, size_t size);
/* Exact policy identity, distinct from retained writer behavior. */
bool svm_share_fork(struct vm_area_struct *vma);
bool svm_share_adopt(struct vm_area_struct *vma, unsigned long va,
		     unsigned long backing, unsigned long length);
bool svm_share_write(const struct vm_area_struct *vma);
void svm_share_detach(struct vm_area_struct *vma);
void svm_share_stats_show(struct seq_file *seq);
enum svm_share_test_alloc_site {
	SVM_SHARE_TEST_DRAFT_ALLOC,
	SVM_SHARE_TEST_CLONE_ALLOC,
};

#ifdef CONFIG_UML_SVM_TABLE_KUNIT_TEST
void svm_share_test_fail_next_alloc(struct mm_struct *mm,
				    enum svm_share_test_alloc_site site);
bool svm_share_test_alloc_fault_pending(void);
#endif
#else
static inline int svm_share_request(struct mm_struct *mm, unsigned long start,
				    unsigned long end, unsigned long a4, unsigned long a5)
{
	return -EOPNOTSUPP;
}

static inline int svm_share_clone(struct mm_struct *child, struct mm_struct *parent)
{
	return 0;
}

static inline void svm_share_finish_clone(struct mm_struct *child) {}

static inline void svm_share_destroy(struct svm_shares *shares) {}

static inline void svm_share_invalidate(struct svm_shares *shares,
					unsigned long va, size_t size) {}

static inline bool svm_share_fork(struct vm_area_struct *vma) { return false; }

static inline bool svm_share_adopt(struct vm_area_struct *vma, unsigned long va,
				   unsigned long backing, unsigned long length)
{
	return false;
}

static inline bool svm_share_write(const struct vm_area_struct *vma) { return false; }

static inline void svm_share_detach(struct vm_area_struct *vma) {}

static inline void svm_share_stats_show(struct seq_file *seq) {}
#endif
#endif
