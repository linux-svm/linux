// SPDX-License-Identifier: GPL-2.0-only
#include <kunit/test.h>
#include <linux/svm.h>

static void arm_svm_tcb_default_size(struct kunit *test)
{
	KUNIT_EXPECT_EQ(test, svm_mm_tcb_size(NULL), 48UL);
}

static struct kunit_case arm_svm_tcb_cases[] = {
	KUNIT_CASE(arm_svm_tcb_default_size),
	{}
};

static struct kunit_suite arm_svm_tcb_suite = {
	.name = "arm_svm_tcb",
	.test_cases = arm_svm_tcb_cases,
};

kunit_test_suite(arm_svm_tcb_suite);
