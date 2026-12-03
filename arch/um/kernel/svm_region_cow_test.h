/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __UM_SVM_REGION_COW_TEST_H
#define __UM_SVM_REGION_COW_TEST_H

#include <kunit/test.h>
#include <linux/svm_cow_stats.h>

static inline void uml_svm_restore_region_cow(void *enabled)
{
	svm_region_cow_set_enabled(!!enabled);
}

static inline int uml_svm_test_enable_region_cow(struct kunit *test)
{
	void *old_policy = (void *)(unsigned long)svm_region_cow_enabled();
	int ret;

	ret = kunit_add_action_or_reset(test, uml_svm_restore_region_cow,
					old_policy);
	if (!ret)
		svm_region_cow_set_enabled(true);
	return ret;
}

#endif
