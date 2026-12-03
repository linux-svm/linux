// SPDX-License-Identifier: GPL-2.0-only

#include <kunit/test.h>
#include <linux/errno.h>
#include <linux/gfp.h>
#include <linux/limits.h>
#include <linux/module.h>
#include <linux/svm_reloc.h>

static void svm_reloc_test_destroy(void *data)
{
	svm_reloc_destroy(data);
}

static struct svm_reloc *svm_reloc_test_create(struct kunit *test,
					       unsigned int limit)
{
	struct svm_reloc *reloc;

	if (svm_reloc_create(limit, GFP_KERNEL, &reloc))
		return NULL;
	if (kunit_add_action_or_reset(test, svm_reloc_test_destroy, reloc))
		return NULL;
	return reloc;
}

static struct svm_reloc *svm_reloc_test_clone(struct kunit *test,
					      const struct svm_reloc *parent)
{
	struct svm_reloc *child;

	if (svm_reloc_clone(parent, GFP_KERNEL, &child))
		return NULL;
	if (kunit_add_action_or_reset(test, svm_reloc_test_destroy, child))
		return NULL;
	return child;
}

static void svm_reloc_expect(struct kunit *test, const struct svm_reloc *reloc,
			     unsigned long pa, unsigned long size, int result,
			     unsigned long expected_va)
{
	unsigned long va = ULONG_MAX;

	KUNIT_EXPECT_EQ(test, svm_reloc_resolve(reloc, pa, size, &va), result);
	KUNIT_EXPECT_EQ(test, va, result ? ULONG_MAX : expected_va);
}

static void svm_reloc_generations_test(struct kunit *test)
{
	struct svm_reloc *parent = svm_reloc_test_create(test, 8);
	struct svm_reloc *child, *grandchild;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(parent, 0x1000, 0x10000, 0x100,
					    GFP_KERNEL), 0);
	child = svm_reloc_test_clone(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(child, 0x3000, 0x10000, 0x100,
					    GFP_KERNEL), 0);
	grandchild = svm_reloc_test_clone(test, child);
	KUNIT_ASSERT_NOT_NULL(test, grandchild);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(grandchild, 0x5000, 0x10000, 0x100,
					    GFP_KERNEL), 0);
	svm_reloc_expect(test, grandchild, 0x1020, 0x80, 0, 0x10020);
	svm_reloc_expect(test, grandchild, 0x3020, 0x80, 0, 0x10020);
	svm_reloc_expect(test, grandchild, 0x5020, 0x80, 0, 0x10020);
	svm_reloc_expect(test, parent, 0x3020, 1, -ENOENT, 0);
	KUNIT_ASSERT_EQ(test, svm_reloc_retire(child, 0x10000, 0x100,
					       GFP_KERNEL), 0);
	svm_reloc_expect(test, parent, 0x1020, 1, 0, 0x10020);
	svm_reloc_expect(test, grandchild, 0x3020, 1, 0, 0x10020);
	svm_reloc_expect(test, child, 0x1020, 1, -ESTALE, 0);
}

static void svm_reloc_retire_reuse_test(struct kunit *test)
{
	struct svm_reloc *reloc = svm_reloc_test_create(test, 8);

	KUNIT_ASSERT_NOT_NULL(test, reloc);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0x1000, 0x10000, 0x300,
					    GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_reloc_retire(reloc, 0x10100, 0x100,
					       GFP_KERNEL), 0);
	svm_reloc_expect(test, reloc, 0x1000, 0x100, 0, 0x10000);
	svm_reloc_expect(test, reloc, 0x1100, 0x100, -ESTALE, 0);
	svm_reloc_expect(test, reloc, 0x1200, 0x100, 0, 0x10200);
	svm_reloc_expect(test, reloc, 0x1000, 0x300, -ESTALE, 0);
	/* MAP_FIXED reuses the VA with new physical storage. */
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0x5000, 0x10100, 0x100,
					    GFP_KERNEL), 0);
	svm_reloc_expect(test, reloc, 0x1100, 0x100, -ESTALE, 0);
	svm_reloc_expect(test, reloc, 0x5000, 0x100, 0, 0x10100);
	KUNIT_EXPECT_EQ(test, svm_reloc_add(reloc, 0x1100, 0x10100, 0x100,
					    GFP_KERNEL), -ESTALE);
	/* A new row cannot bridge the retired hole either. */
	KUNIT_EXPECT_EQ(test, svm_reloc_add(reloc, 0x1080, 0x10080, 0x200,
					    GFP_KERNEL), -ESTALE);
	KUNIT_EXPECT_EQ(test, svm_reloc_reserved_overlap(reloc, 0x1100, 0x100), 1);
	KUNIT_EXPECT_EQ(test, svm_reloc_reserved_overlap(reloc, 0x1300, 1), 0);
}

static void svm_reloc_move_shrink_test(struct kunit *test)
{
	struct svm_reloc *reloc = svm_reloc_test_create(test, 16);

	KUNIT_ASSERT_NOT_NULL(test, reloc);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0x1000, 0x10000, 0x500,
					    GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0x3000, 0x20100, 0x300,
					    GFP_KERNEL), 0);
	/* Split one row around the moved subrange and retire truncation. */
	KUNIT_ASSERT_EQ(test, svm_reloc_move(reloc, 0x10100, 0x300,
					     0x20100, 0x200, GFP_KERNEL), 0);
	svm_reloc_expect(test, reloc, 0x1000, 0x100, 0, 0x10000);
	svm_reloc_expect(test, reloc, 0x1100, 0x200, 0, 0x20100);
	svm_reloc_expect(test, reloc, 0x1300, 0x100, -ESTALE, 0);
	svm_reloc_expect(test, reloc, 0x1400, 0x100, 0, 0x10400);
	svm_reloc_expect(test, reloc, 0x3000, 0x200, -ESTALE, 0);
	svm_reloc_expect(test, reloc, 0x3200, 0x100, 0, 0x20300);
	KUNIT_ASSERT_EQ(test, svm_reloc_move(reloc, 0x20100, 0x200,
					     0x20100, 0x100, GFP_KERNEL), 0);
	svm_reloc_expect(test, reloc, 0x1100, 0x100, 0, 0x20100);
	svm_reloc_expect(test, reloc, 0x1200, 0x100, -ESTALE, 0);
	/* In-place growth must not revive retired source bytes. */
	KUNIT_ASSERT_EQ(test, svm_reloc_move(reloc, 0x20100, 0x100,
					     0x20100, 0x200, GFP_KERNEL), 0);
	svm_reloc_expect(test, reloc, 0x1200, 0x100, -ESTALE, 0);
	KUNIT_EXPECT_EQ(test, svm_reloc_move(reloc, 0x20100, 0x200,
					     0x20180, 0x200, GFP_KERNEL), -EINVAL);
	svm_reloc_expect(test, reloc, 0x1100, 0x100, 0, 0x20100);
	KUNIT_EXPECT_EQ(test, svm_reloc_reserved_overlap(reloc, 0x1300, 0x100), 1);
}

static void svm_reloc_overlap_test(struct kunit *test)
{
	struct svm_reloc *reloc = svm_reloc_test_create(test, 8);

	KUNIT_ASSERT_NOT_NULL(test, reloc);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0x1000, 0x10000, 0x100,
					    GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0x1200, 0x20000, 0x100,
					    GFP_KERNEL), 0);
	KUNIT_EXPECT_EQ(test, svm_reloc_add(reloc, 0x1050, 0x30000, 0x200,
					    GFP_KERNEL), -ENOTUNIQ);
	/* Compatible first overlap must not hide an ambiguous later row. */
	KUNIT_EXPECT_EQ(test, svm_reloc_add(reloc, 0x1050, 0x10050, 0x200,
					    GFP_KERNEL), -ENOTUNIQ);
	svm_reloc_expect(test, reloc, 0x1000, 0x100, 0, 0x10000);
	svm_reloc_expect(test, reloc, 0x1200, 0x100, 0, 0x20000);
	svm_reloc_expect(test, reloc, 0x1100, 0x100, -ENOENT, 0);
	/* Identical overlap, prefix insertion and adjacent affine merge. */
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0xf00, 0xff00, 0x180,
					    GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0x1100, 0x10100, 0x100,
					    GFP_KERNEL), 0);
	svm_reloc_expect(test, reloc, 0xf00, 0x300, 0, 0xff00);
	svm_reloc_expect(test, reloc, 0xf00, 0x400, -ENOTUNIQ, 0);
}

static void svm_reloc_full_span_test(struct kunit *test)
{
	struct svm_reloc *reloc = svm_reloc_test_create(test, 8);

	KUNIT_ASSERT_NOT_NULL(test, reloc);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0x1000, 0x10000, 0x100,
					    GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0x1200, 0x10200, 0x100,
					    GFP_KERNEL), 0);
	/* Both endpoints agree, but the middle is absent. */
	svm_reloc_expect(test, reloc, 0x1000, 0x300, -ESTALE, 0);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0x1100, 0x20000, 0x100,
					    GFP_KERNEL), 0);
	/* Both endpoints agree, but the middle has a different affine map. */
	svm_reloc_expect(test, reloc, 0x1000, 0x300, -ENOTUNIQ, 0);
	svm_reloc_expect(test, reloc, 0x1100, 0x100, 0, 0x20000);
	svm_reloc_expect(test, reloc, 0x1300, 1, -ENOENT, 0);
}

static void svm_reloc_capacity_test(struct kunit *test)
{
	struct svm_reloc *reloc = svm_reloc_test_create(test, 1);
	struct svm_reloc *copy;

	KUNIT_ASSERT_NOT_NULL(test, reloc);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0x1000, 0x10000, 0x100,
					    GFP_KERNEL), 0);
	/* Adjacent affine rows merge even when the table is at capacity. */
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0x1100, 0x10100, 0x100,
					    GFP_KERNEL), 0);
	KUNIT_EXPECT_EQ(test, svm_reloc_retire(reloc, 0x10080, 0x80,
					       GFP_KERNEL), -ENOSPC);
	svm_reloc_expect(test, reloc, 0x1000, 0x200, 0, 0x10000);
	KUNIT_EXPECT_EQ(test, svm_reloc_move(reloc, 0x10080, 0x80,
					     0x20000, 0x40, GFP_KERNEL), -ENOSPC);
	svm_reloc_expect(test, reloc, 0x1000, 0x200, 0, 0x10000);
	KUNIT_EXPECT_EQ(test, svm_reloc_add(reloc, 0x3000, 0x30000, 0x100,
					    GFP_KERNEL), -ENOSPC);
	KUNIT_EXPECT_EQ(test, svm_reloc_reserved_overlap(reloc, 0x3000, 1), 0);
	KUNIT_ASSERT_EQ(test, svm_reloc_retire(reloc, 0x10000, 0x200,
					       GFP_KERNEL), 0);
	/* Empty bindings do not free reservation capacity or source history. */
	KUNIT_EXPECT_EQ(test, svm_reloc_add(reloc, 0x3000, 0x30000, 0x100,
					    GFP_KERNEL), -ENOSPC);
	svm_reloc_expect(test, reloc, 0x1000, 0x200, -ESTALE, 0);
	copy = svm_reloc_test_clone(test, reloc);
	KUNIT_ASSERT_NOT_NULL(test, copy);
	svm_reloc_expect(test, copy, 0x1000, 0x200, -ESTALE, 0);
	KUNIT_EXPECT_EQ(test, svm_reloc_reserved_overlap(copy, 0x1000, 0x200), 1);
	KUNIT_EXPECT_EQ(test, svm_reloc_reserved_overlap(copy, 0x3000, 1), 0);
}

static void svm_reloc_overflow_test(struct kunit *test)
{
	struct svm_reloc *reloc = svm_reloc_test_create(test, 4);
	struct svm_reloc *untouched = NULL;

	KUNIT_ASSERT_NOT_NULL(test, reloc);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0x1000, 0x10000, 0x100,
					    GFP_KERNEL), 0);
	KUNIT_EXPECT_EQ(test, svm_reloc_create(0, GFP_KERNEL, &untouched), -EINVAL);
	KUNIT_EXPECT_PTR_EQ(test, untouched, NULL);
	KUNIT_EXPECT_EQ(test, svm_reloc_create(SVM_RELOC_MAX_INTERVALS + 1,
					       GFP_KERNEL, &untouched), -EINVAL);
	KUNIT_EXPECT_EQ(test, svm_reloc_add(reloc, ULONG_MAX, 0, 1, GFP_KERNEL),
			-EOVERFLOW);
	KUNIT_EXPECT_EQ(test, svm_reloc_add(reloc, 0, ULONG_MAX, 1, GFP_KERNEL),
			-EOVERFLOW);
	KUNIT_EXPECT_EQ(test, svm_reloc_add(reloc, 0, 0, 0, GFP_KERNEL), -EINVAL);
	KUNIT_EXPECT_EQ(test, svm_reloc_retire(reloc, ULONG_MAX, 1, GFP_KERNEL),
			-EOVERFLOW);
	KUNIT_EXPECT_EQ(test, svm_reloc_move(reloc, 0x10000, 0x100,
					     ULONG_MAX - 1, 2, GFP_KERNEL), -EOVERFLOW);
	KUNIT_EXPECT_EQ(test, svm_reloc_move(reloc, ULONG_MAX, 1,
					     0x20000, 1, GFP_KERNEL), -EOVERFLOW);
	svm_reloc_expect(test, reloc, ULONG_MAX, 1, -EOVERFLOW, 0);
	svm_reloc_expect(test, reloc, 0, 0, -EINVAL, 0);
	svm_reloc_expect(test, reloc, 0x1000, 0x100, 0, 0x10000);
	KUNIT_EXPECT_EQ(test, svm_reloc_reserved_overlap(reloc, ULONG_MAX, 1),
			-EOVERFLOW);
	/* Largest representable exclusive endpoint and canonical zero are valid. */
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, ULONG_MAX - 0x100, 0, 0x100,
					    GFP_KERNEL), 0);
	svm_reloc_expect(test, reloc, ULONG_MAX - 0x100, 0x100, 0, 0);
	svm_reloc_expect(test, NULL, 0, 1, -ENOENT, 0);
	KUNIT_EXPECT_EQ(test, svm_reloc_reserved_overlap(NULL, 0, 1), 0);
}

static void svm_reloc_reserve_only_test(struct kunit *test)
{
	struct svm_reloc *reloc = svm_reloc_test_create(test, 2);

	KUNIT_ASSERT_NOT_NULL(test, reloc);
	KUNIT_ASSERT_EQ(test, svm_reloc_add(reloc, 0x1000, 0x10000, 0x100,
					    GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_reloc_reserve(reloc, 0x1080, 0x180, GFP_KERNEL), 0);
	/* Reserving architecture storage cannot retire another live binding. */
	svm_reloc_expect(test, reloc, 0x1020, 0x80, 0, 0x10020);
	svm_reloc_expect(test, reloc, 0x1100, 1, -ESTALE, 0);
	KUNIT_EXPECT_EQ(test, svm_reloc_add(reloc, 0x1100, 0x10100, 1, GFP_KERNEL),
			-ESTALE);
	KUNIT_ASSERT_EQ(test, svm_reloc_reserve(reloc, 0x3000, 0x100, GFP_KERNEL), 0);
	KUNIT_EXPECT_EQ(test, svm_reloc_reserve(reloc, 0x5000, 0x100, GFP_KERNEL),
			-ENOSPC);
	KUNIT_EXPECT_EQ(test, svm_reloc_reserved_overlap(reloc, 0x5000, 1), 0);
	KUNIT_EXPECT_EQ(test, svm_reloc_reserve(reloc, ULONG_MAX, 1, GFP_KERNEL),
			-EOVERFLOW);
	svm_reloc_expect(test, reloc, 0x1020, 1, 0, 0x10020);
}

static struct kunit_case svm_reloc_test_cases[] = {
	KUNIT_CASE(svm_reloc_reserve_only_test),
	KUNIT_CASE(svm_reloc_generations_test),
	KUNIT_CASE(svm_reloc_retire_reuse_test),
	KUNIT_CASE(svm_reloc_move_shrink_test),
	KUNIT_CASE(svm_reloc_overlap_test),
	KUNIT_CASE(svm_reloc_full_span_test),
	KUNIT_CASE(svm_reloc_capacity_test),
	KUNIT_CASE(svm_reloc_overflow_test),
	{}
};

static struct kunit_suite svm_reloc_test_suite = {
	.name = "svm-reloc",
	.test_cases = svm_reloc_test_cases,
};

kunit_test_suite(svm_reloc_test_suite);

MODULE_LICENSE("GPL");
