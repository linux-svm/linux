/* SPDX-License-Identifier: GPL-2.0 */
/* The hardware half of SVM's user page tables: the PMSAv8 MPU (arch/arm/mm/pmsa-v8-user.c). */
#ifndef __ASM_ARM_SVM_HWPROT_H
#define __ASM_ARM_SVM_HWPROT_H

#include <linux/types.h>

struct mm_struct;

void arch_svm_hwprot_mm_init(struct mm_struct *mm);
void arch_svm_hwprot_mm_destroy(struct mm_struct *mm);
bool arch_svm_hwprot_add(struct mm_struct *mm, unsigned long addr,
			 unsigned long pa, unsigned long len, unsigned int vm);
void arch_svm_hwprot_remove(struct mm_struct *mm, unsigned long addr,
			    unsigned long pa);

#endif /* __ASM_ARM_SVM_HWPROT_H */
