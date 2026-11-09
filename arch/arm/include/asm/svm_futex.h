/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __ASM_ARM_SVM_FUTEX_H
#define __ASM_ARM_SVM_FUTEX_H

#include <linux/types.h>

struct mm_struct;

#ifdef CONFIG_ARM_SVM_TABLE
bool arm_svm_futex_active(struct mm_struct *mm);
int arm_svm_futex_cmpxchg(u32 *observed, u32 __user *address, u32 old, u32 new);
int arm_svm_futex_atomic_op(int op, int argument, int *observed, u32 __user *address);
/* Hold mmap_lock and nommu_region_sem through use of the resolved backing. */
int arm_svm_futex_resolve_locked(struct mm_struct *mm, unsigned long address,
				 unsigned int size, bool write, unsigned long *va,
				 unsigned long *pa);
#endif

#endif /* __ASM_ARM_SVM_FUTEX_H */
