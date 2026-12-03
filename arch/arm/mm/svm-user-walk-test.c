// SPDX-License-Identifier: GPL-2.0-only
#include <kunit/test.h>
#include <linux/mm.h>
#include <linux/svm_hwprot.h>

#include <asm/svm-user-walk.h>
#include "pmsa-v8.h"

static void walk_mmput(void *arg)
{
	mmput(arg);
}

static struct mm_struct *walk_mm(struct kunit *test)
{
	struct mm_struct *mm = mm_alloc();

	if (mm && kunit_add_action_or_reset(test, walk_mmput, mm))
		return NULL;
	return mm;
}

static void user_walk_separate_readonly_root(struct kunit *test)
{
	struct mm_struct *mm = walk_mm(test);
	struct pmsav8_region *region;
	unsigned long root;
	bool installed;

	KUNIT_ASSERT_NOT_NULL(test, mm);
	root = arm_svm_user_walk_root(mm);
	KUNIT_ASSERT_TRUE(test, root > 1 && IS_ALIGNED(root, PAGE_SIZE));
	KUNIT_EXPECT_NE(test, root, (unsigned long)mm->pgd);
	KUNIT_EXPECT_EQ(test, root, arm_svm_user_walk_root(mm));
	region = pmsav8_user_lookup(mm, root, &installed);
	KUNIT_ASSERT_NOT_NULL(test, region);
	KUNIT_EXPECT_EQ(test, region->reg.rbar & PMSAv8_AP_MASK,
			(u32)PMSAv8_AP_PL1RO_PL0RO);
	KUNIT_EXPECT_TRUE(test, region->reg.rbar & PMSAv8_BAR_XN);
}

static void user_walk_revoke_all_pages(struct kunit *test)
{
	struct mm_struct *mm = walk_mm(test);
	u32 *root, *lo, *hi;
	unsigned long generation;

	KUNIT_ASSERT_NOT_NULL(test, mm);
	KUNIT_ASSERT_GT(test, arm_svm_user_walk_root(mm), 1UL);
	root = mm->context.svm_walk_root;
	lo = (u32 *)get_zeroed_page(GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, lo);
	root[0] = (unsigned long)lo | 1;
	hi = (u32 *)get_zeroed_page(GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, hi);
	root[1023] = (unsigned long)hi | 1;
	lo[0] = hi[1023] = 0x90000143;
	generation = mm->context.svm_walk_generation;
	arm_svm_user_walk_invalidate(mm);
	KUNIT_EXPECT_EQ(test, lo[0], 0U);
	KUNIT_EXPECT_EQ(test, hi[1023], 0U);
	KUNIT_EXPECT_EQ(test, mm->context.svm_walk_generation, generation + 1);
	/* Interrupted user walks may still hold these leaf pointers. */
	KUNIT_EXPECT_EQ(test, root[0] & PAGE_MASK, (unsigned long)lo);
	KUNIT_EXPECT_EQ(test, root[1023] & PAGE_MASK, (unsigned long)hi);
}

static void user_walk_child_owns_no_parent_root(struct kunit *test)
{
	struct mm_struct *parent = walk_mm(test), *child = walk_mm(test);
	unsigned long root;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	root = arm_svm_user_walk_root(parent);
	KUNIT_ASSERT_GT(test, root, 1UL);
	child->context.svm_walk_root = (u32 *)root;
	arch_svm_hwprot_mm_init(child);
	KUNIT_EXPECT_PTR_EQ(test, child->context.svm_walk_root, NULL);
	KUNIT_EXPECT_EQ(test, (unsigned long)parent->context.svm_walk_root, root);
	KUNIT_ASSERT_GT(test, arm_svm_user_walk_root(child), 1UL);
	KUNIT_EXPECT_NE(test, (unsigned long)child->context.svm_walk_root, root);
}

static void user_walk_flush_with_pte_lock_held(struct kunit *test)
{
	struct mm_struct *mm = walk_mm(test);
	u32 *leaf;

	KUNIT_ASSERT_NOT_NULL(test, mm);
	KUNIT_ASSERT_GT(test, arm_svm_user_walk_root(mm), 1UL);
	leaf = (u32 *)get_zeroed_page(GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, leaf);
	mm->context.svm_walk_root[0] = (unsigned long)leaf | 1;
	leaf[1] = 0x90000143;
	spin_lock(&mm->page_table_lock);
	arm_svm_user_walk_flush_mm(mm);
	spin_unlock(&mm->page_table_lock);
	KUNIT_EXPECT_EQ(test, leaf[1], 0U);
}

static struct kunit_case user_walk_cases[] = {
	KUNIT_CASE(user_walk_separate_readonly_root),
	KUNIT_CASE(user_walk_revoke_all_pages),
	KUNIT_CASE(user_walk_child_owns_no_parent_root),
	KUNIT_CASE(user_walk_flush_with_pte_lock_held),
	{}
};

static struct kunit_suite user_walk_suite = {
	.name = "arm_svm_user_walk",
	.test_cases = user_walk_cases,
};
kunit_test_suite(user_walk_suite);
