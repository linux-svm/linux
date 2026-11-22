/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef _UAPI_ASM_ARM_SVM_FAULT_H
#define _UAPI_ASM_ARM_SVM_FAULT_H

/* Flags for __ARM_NR_svm_fault. */
#define __ARM_SVM_FAULT_WRITE		1
#define __ARM_SVM_FAULT_RESOLVE		2
#define __ARM_SVM_FAULT_RESOLVE_VA	4

/* Value of PR_GET_SVM_L1_TABLE when the MPU hides the page tables. */
#define __ARM_SVM_WALK_KERNEL		1

#endif
