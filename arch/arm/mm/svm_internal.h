/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __ARM_MM_SVM_INTERNAL_H
#define __ARM_MM_SVM_INTERNAL_H

#include <linux/types.h>

enum arm_svm_repair_kind {
	ARM_SVM_REPAIR_DATA_PA,
	ARM_SVM_REPAIR_EXCLUSIVE_PA,
	ARM_SVM_REPAIR_EXEC_PA,
	ARM_SVM_REPAIR_USERCOPY_PA,
	ARM_SVM_REPAIR_COUNT,
};

bool arm_svm_source_repair_enabled(void);
void arm_svm_source_repair_note(enum arm_svm_repair_kind kind,
				unsigned long source, unsigned long target,
				unsigned long size);
unsigned int arm_svm_source_repair_count(enum arm_svm_repair_kind kind);
#ifdef CONFIG_ARM_SVM_TABLE_KUNIT_TEST
/* Return the old policy; tests must restore it before returning. */
unsigned int arm_svm_test_set_policy(unsigned int policy);
#endif
bool arm_svm_exclusive_retry_enabled(void);
void arm_svm_exclusive_retry_note(unsigned int rn, unsigned long va, unsigned long pa,
				  unsigned int size);

#endif
