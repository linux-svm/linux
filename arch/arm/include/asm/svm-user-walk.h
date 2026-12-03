/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __ASM_ARM_SVM_USER_WALK_H
#define __ASM_ARM_SVM_USER_WALK_H

#include <linux/types.h>

struct mm_struct;
struct vm_area_struct;
struct task_struct;

#ifdef CONFIG_SVM_HARDWARE_PROTECTION
unsigned long arm_svm_user_walk_root(struct mm_struct *mm);
void arm_svm_user_walk_destroy(struct mm_struct *mm);
void arm_svm_user_walk_invalidate(struct mm_struct *mm);
void arm_svm_user_walk_flush_mm(struct mm_struct *mm);
void arm_svm_user_walk_flush_vma(struct vm_area_struct *vma);
int arm_svm_user_walk_fault(unsigned long addr, bool write, int *signo);
int arm_svm_user_walk_fork(struct task_struct *task);
#else
static inline void arm_svm_user_walk_invalidate(struct mm_struct *mm) { }
#endif

#endif /* __ASM_ARM_SVM_USER_WALK_H */
