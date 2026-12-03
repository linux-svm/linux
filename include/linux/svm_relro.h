/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SVM_RELRO_H
#define _LINUX_SVM_RELRO_H
#include <linux/types.h>
struct mm_struct;
struct vm_area_struct;
struct svm_relros;
#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
int svm_relro_request(struct mm_struct *mm, unsigned long start,
		      unsigned long end, unsigned long arg4, unsigned long arg5);
int svm_relro_clone(struct mm_struct *child, struct mm_struct *parent);
void svm_relro_finish_clone(struct mm_struct *mm);
void svm_relro_destroy(struct svm_relros *rows);
void svm_relro_invalidate(struct svm_relros *rows, unsigned long va, size_t size);
bool svm_relro_adopt(struct vm_area_struct *vma, unsigned long va,
		     unsigned long backing, unsigned long size);
bool svm_relro_fork(struct vm_area_struct *vma);
bool svm_relro_sealed(struct vm_area_struct *vma);
enum svm_relro_test_fault {
	SVM_RELRO_TEST_ALLOC,
	SVM_RELRO_TEST_COMMIT,
	SVM_RELRO_TEST_CLONE,
};

#ifdef CONFIG_ARM_SVM_TABLE_KUNIT_TEST
void svm_relro_test_fail_next(struct mm_struct *mm, enum svm_relro_test_fault site);
#endif
#else
static inline void svm_relro_destroy(struct svm_relros *rows) {}
static inline void svm_relro_invalidate(struct svm_relros *rows,
					unsigned long va, size_t size) {}
static inline bool svm_relro_fork(struct vm_area_struct *vma) { return false; }
static inline bool svm_relro_sealed(struct vm_area_struct *vma) { return false; }
#endif
#endif
