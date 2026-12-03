/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __ASM_ARM_SVM_CYCLES_H
#define __ASM_ARM_SVM_CYCLES_H

#include <linux/types.h>

struct mm_struct;
bool arm_svm_cycles_action_valid(unsigned long action);
int arm_svm_cycles_read(u64 *cycles, unsigned long action);
/* Caller holds mmap_lock and nommu_region_sem; no counter lock is held. */
long arm_svm_cycles_copyout_locked(struct mm_struct *mm, unsigned long output,
				   u64 cycles);

#endif
