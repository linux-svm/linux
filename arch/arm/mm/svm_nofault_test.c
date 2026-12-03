// SPDX-License-Identifier: GPL-2.0-only
#include <kunit/test.h>
#include <linux/uaccess.h>

static void arm_svm_kernel_nofault_copy(struct kunit *test)
{
	unsigned char src[16], dst[16];
	unsigned int size;

	memset(src, 0x5a, sizeof(src));
	for (size = 1; size <= 8; size *= 2) {
		memset(dst, 0, sizeof(dst));
		KUNIT_ASSERT_EQ(test, copy_from_kernel_nofault(dst + 1, src + 1, size), 0L);
		KUNIT_EXPECT_EQ(test, memcmp(dst + 1, src + 1, size), 0);
		memset(dst, 0, sizeof(dst));
		KUNIT_ASSERT_EQ(test, copy_to_kernel_nofault(dst + 1, src + 1, size), 0L);
		KUNIT_EXPECT_EQ(test, memcmp(dst + 1, src + 1, size), 0);
	}
	KUNIT_EXPECT_LT(test, copy_from_kernel_nofault(dst, (void *)(ULONG_MAX - 1), 8), 0L);
}

static struct kunit_case arm_svm_nofault_cases[] = {
	KUNIT_CASE(arm_svm_kernel_nofault_copy),
	{}
};

static struct kunit_suite arm_svm_nofault_suite = {
	.name = "arm_svm_nofault",
	.test_cases = arm_svm_nofault_cases,
};
kunit_test_suite(arm_svm_nofault_suite);
