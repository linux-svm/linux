// SPDX-License-Identifier: GPL-2.0-only

#include <kunit/test.h>
#include <linux/errno.h>
#include <linux/gfp.h>
#include <linux/mm.h>
#include <linux/sizes.h>
#include <linux/svm_pagetable.h>

#if BITS_PER_LONG == 64
#define TEST_BASE 0x1000000000UL
#else
#define TEST_BASE 0xC0000000UL
#endif

struct svm_test_context {
	unsigned long alias_delta;
	unsigned long last_user_addr;
	unsigned int allocation_budget;
	unsigned int live_pages;
	bool fail_allocations;
};

static void *svm_test_alloc_page(void *context, unsigned long *user_addr)
{
	struct svm_test_context *ctx = context;
	unsigned long page;

	if (ctx && ctx->fail_allocations) {
		if (!ctx->allocation_budget)
			return NULL;
		ctx->allocation_budget--;
	}
	page = __get_free_page(GFP_KERNEL | __GFP_ZERO);

	*user_addr = page + (ctx ? ctx->alias_delta : 0);
	if (ctx && page) {
		ctx->last_user_addr = *user_addr;
		ctx->live_pages++;
	}
	return (void *)page;
}

static void svm_test_free_page(void *context, void *page,
			       unsigned long user_addr)
{
	struct svm_test_context *ctx = context;

	if (ctx)
		ctx->live_pages--;
	free_page((unsigned long)page);
}

static const struct svm_pagetable_ops svm_test_ops = {
	.allocate = svm_test_alloc_page,
	.release = svm_test_free_page,
};

static void svm_test_destroy(void *data)
{
	svm_pagetable_destroy(data);
}

static struct svm_pagetable *svm_test_create(struct kunit *test)
{
	struct svm_pagetable *pt = NULL;
	int ret;

	ret = svm_pagetable_create(&svm_test_ops, NULL, TEST_BASE, &pt);
	if (ret)
		return NULL;
	ret = kunit_add_action_or_reset(test, svm_test_destroy, pt);
	if (ret)
		return NULL;
	return pt;
}

static void svm_pagetable_map_test(struct kunit *test)
{
	struct svm_pagetable *pt = svm_test_create(test);
	unsigned long *root, *leaf;
	unsigned long target;

	KUNIT_ASSERT_NOT_NULL(test, pt);
	KUNIT_EXPECT_NE(test, svm_pagetable_user_root(pt), 0UL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(pt, TEST_BASE, 0x12345000UL), 0);
	/* The libc fast path follows the same two pointer-sized entries. */
	root = (unsigned long *)svm_pagetable_user_root(pt);
	KUNIT_ASSERT_EQ(test, root[0] & SVM_PT_VALID, SVM_PT_VALID);
	leaf = (unsigned long *)(root[0] & SVM_PT_ADDR_MASK);
	KUNIT_EXPECT_EQ(test, leaf[0], 0x12345000UL | SVM_PT_VALID);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, TEST_BASE + 123,
						   &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x1234507bUL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(pt, TEST_BASE, 0x2000UL),
			-EEXIST);
	KUNIT_EXPECT_EQ(test, svm_pagetable_unmap(pt, TEST_BASE), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, TEST_BASE, &target),
			-ENOENT);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(pt, TEST_BASE, 0x2000UL), 0);
}

static void svm_pagetable_distinct_user_addr_test(struct kunit *test)
{
	struct svm_test_context *ctx;
	struct svm_pagetable *pt;
	unsigned long *kernel_root;
	unsigned long user_root;
	int ret;

	ctx = kunit_kzalloc(test, sizeof(*ctx), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, ctx);
	ctx->alias_delta = SZ_1G;
	ret = svm_pagetable_create(&svm_test_ops, ctx, TEST_BASE, &pt);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = kunit_add_action_or_reset(test, svm_test_destroy, pt);
	KUNIT_ASSERT_EQ(test, ret, 0);
	user_root = svm_pagetable_user_root(pt);
	kernel_root = (unsigned long *)(user_root - ctx->alias_delta);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(pt, TEST_BASE, 0x9000UL), 0);
	KUNIT_EXPECT_EQ(test, kernel_root[0], ctx->last_user_addr | 1UL);
}

static unsigned long svm_test_user_target(void *context, unsigned long va,
					  unsigned long backing)
{
	return va - TEST_BASE + SZ_1G;
}

static void svm_pagetable_data_alias_test(struct kunit *test)
{
	struct svm_pagetable_ops ops = svm_test_ops;
	struct svm_pagetable *pt;
	unsigned long *root, *leaf;
	unsigned long backing, va, generation;
	int ret;

	ops.user_target = svm_test_user_target;
	ops.bootstrap_flags = VM_ARCH_1;
	ret = svm_pagetable_create(&ops, NULL, TEST_BASE, &pt);
	KUNIT_ASSERT_EQ(test, ret, 0);
	/* The callback table stays on this stack until explicit destruction. */
	KUNIT_EXPECT_EQ(test, svm_pagetable_bootstrap_flags(pt), VM_ARCH_1);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map_range(pt, TEST_BASE, 0x1000, 2 * PAGE_SIZE), 0);
	root = (unsigned long *)svm_pagetable_user_root(pt);
	leaf = (unsigned long *)(root[0] & SVM_PT_ADDR_MASK);
	KUNIT_EXPECT_EQ(test, leaf[0], (unsigned long)(SZ_1G | SVM_PT_VALID));
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, TEST_BASE + 123, &backing), 0);
	KUNIT_EXPECT_EQ(test, backing, 0x107bUL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_user_lookup(pt, TEST_BASE + 123, &va), 0);
	KUNIT_EXPECT_EQ(test, va, (unsigned long)SZ_1G + 123);
	KUNIT_EXPECT_EQ(test, svm_pagetable_reverse_lookup(pt, 0x107b, 4096, &va), 0);
	KUNIT_EXPECT_EQ(test, va, TEST_BASE + 123);
	generation = svm_pagetable_generation(pt);
	KUNIT_EXPECT_EQ(test, svm_pagetable_replace_range(pt, TEST_BASE, 0x8000,
							  2 * PAGE_SIZE, 3 * PAGE_SIZE), 0);
	KUNIT_EXPECT_NE(test, svm_pagetable_generation(pt), generation);
	KUNIT_EXPECT_EQ(test, leaf[0], (unsigned long)(SZ_1G | SVM_PT_VALID));
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, TEST_BASE, &backing), 0);
	KUNIT_EXPECT_EQ(test, backing, 0x8000UL);
	generation = svm_pagetable_generation(pt);
	KUNIT_EXPECT_EQ(test, svm_pagetable_unmap_range(pt, TEST_BASE, 3 * PAGE_SIZE), 0);
	KUNIT_EXPECT_NE(test, svm_pagetable_generation(pt), generation);
	KUNIT_EXPECT_EQ(test, leaf[0], 0UL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, TEST_BASE, &backing), -ENOENT);
	KUNIT_EXPECT_EQ(test, svm_pagetable_user_lookup(pt, TEST_BASE, &va), -ENOENT);
	svm_pagetable_destroy(pt);
}

static void svm_pagetable_boundaries_test(struct kunit *test)
{
	struct svm_pagetable *pt = svm_test_create(test);
	struct svm_pagetable *top;
	unsigned long target;
	unsigned long top_base = ULONG_MAX & ~(SVM_PT_SPAN - 1);
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, pt);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(pt, TEST_BASE + SZ_2M - PAGE_SIZE,
						  0x3000UL), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(pt, TEST_BASE + SZ_2M,
						  0x4000UL), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(pt,
					TEST_BASE + SVM_PT_SPAN - PAGE_SIZE,
					0x5000UL), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt,
					TEST_BASE + SVM_PT_SPAN - 1, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x5fffUL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(pt, TEST_BASE + SVM_PT_SPAN,
						  0x6000UL), -EINVAL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(pt, TEST_BASE - PAGE_SIZE,
						  0x6000UL), -EINVAL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, TEST_BASE + SZ_2M,
						   &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x4000UL);
	/* The top native window can store a page whose VMA end would wrap. */
	ret = svm_pagetable_create(&svm_test_ops, NULL, top_base, &top);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = kunit_add_action_or_reset(test, svm_test_destroy, top);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_vma_limit(top),
			ULONG_MAX & PAGE_MASK);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(top, ULONG_MAX & PAGE_MASK,
						0x6000UL), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(top, ULONG_MAX, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x6fffUL);
}

static void svm_pagetable_range_test(struct kunit *test)
{
	struct svm_pagetable *pt = svm_test_create(test);
	unsigned long va = TEST_BASE + SZ_2M - PAGE_SIZE;
	unsigned long target;

	KUNIT_ASSERT_NOT_NULL(test, pt);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map_range(pt, va,
						 0x12345000UL, 3 * PAGE_SIZE), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va + 2 * PAGE_SIZE + 7,
						     &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x12347007UL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_unmap_range(pt, va,
						   3 * PAGE_SIZE), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va, &target), -ENOENT);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map_range(pt,
						 TEST_BASE + SVM_PT_SPAN - PAGE_SIZE,
						 0x3000UL, 2 * PAGE_SIZE), -EINVAL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_unmap_range(pt,
						   TEST_BASE + SVM_PT_SPAN - PAGE_SIZE,
						   2 * PAGE_SIZE), -EINVAL);
}

static void svm_pagetable_range_rollback_test(struct kunit *test)
{
	struct svm_pagetable *pt = svm_test_create(test);
	struct svm_test_context *ctx;
	unsigned long va = TEST_BASE + SZ_2M - PAGE_SIZE;
	unsigned long target;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, pt);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(pt, va + PAGE_SIZE,
						   0x8000UL), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map_range(pt, va,
						 0x5000UL, 3 * PAGE_SIZE),
			-EEXIST);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va, &target), -ENOENT);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va + PAGE_SIZE,
						     &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x8000UL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_unmap_range(pt, va,
						   2 * PAGE_SIZE), -ENOENT);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va + PAGE_SIZE,
						     &target), 0);
	KUNIT_ASSERT_EQ(test, svm_pagetable_map(pt, va, 0x5000UL), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_replace_range(pt, va, 0x9000UL,
							  PAGE_SIZE, 2 * PAGE_SIZE), -EEXIST);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x5000UL);

	/* Fail L2 allocation across a root boundary before replacing old pages. */
	ctx = kunit_kzalloc(test, sizeof(*ctx), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, ctx);
	ctx->fail_allocations = true;
	ctx->allocation_budget = 2;
	ret = svm_pagetable_create(&svm_test_ops, ctx, TEST_BASE, &pt);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = kunit_add_action_or_reset(test, svm_test_destroy, pt);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_EQ(test, svm_pagetable_map(pt, va, 0x7000UL), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_replace_range(pt, va, 0x9000UL,
							  PAGE_SIZE, 2 * PAGE_SIZE), -ENOMEM);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x7000UL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va + PAGE_SIZE, &target), -ENOENT);
	ctx->allocation_budget = 1;
	KUNIT_EXPECT_EQ(test, svm_pagetable_replace_range(pt, va, 0x9000UL,
							  PAGE_SIZE, 2 * PAGE_SIZE), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x9000UL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va + PAGE_SIZE, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0xa000UL);
}

/* Sweep root and both leaf allocation points as in the old SWMMU suite. */
static void svm_pagetable_allocation_sweep_test(struct kunit *test)
{
	unsigned long va = TEST_BASE + SZ_2M - PAGE_SIZE;
	unsigned int budget;

	for (budget = 0; budget <= 3; budget++) {
		struct svm_test_context ctx = {
			.fail_allocations = true, .allocation_budget = budget,
		};
		struct svm_pagetable *pt = NULL;
		unsigned long target;
		int ret;

		ret = svm_pagetable_create(&svm_test_ops, &ctx, TEST_BASE, &pt);
		KUNIT_EXPECT_EQ(test, ret, budget ? 0 : -ENOMEM);
		if (pt) {
			ret = svm_pagetable_map_range(pt, va, PAGE_SIZE, 2 * PAGE_SIZE);
			KUNIT_EXPECT_EQ(test, ret, budget == 3 ? 0 : -ENOMEM);
			if (ret) {
				KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va, &target), -ENOENT);
				KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va + PAGE_SIZE,
									  &target), -ENOENT);
				ctx.fail_allocations = false;
				KUNIT_EXPECT_EQ(test, svm_pagetable_map_range(pt, va, PAGE_SIZE,
									     2 * PAGE_SIZE), 0);
			}
			svm_pagetable_destroy(pt);
		}
		KUNIT_EXPECT_EQ(test, ctx.live_pages, 0U);
	}
}

static void svm_pagetable_map_allocation_rollback_test(struct kunit *test)
{
	static const struct svm_pagetable_ops ops = {
		.allocate = svm_test_alloc_page,
		.release = svm_test_free_page,
		.user_target = svm_test_user_target,
		.private_cow = true,
	};
	struct svm_test_context *ctx;
	struct svm_pagetable *pt;
	unsigned long va = TEST_BASE + SZ_2M - PAGE_SIZE;
	unsigned long target;
	int ret;

	ctx = kunit_kzalloc(test, sizeof(*ctx), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, ctx);
	ctx->fail_allocations = true;
	ctx->allocation_budget = 2;
	ret = svm_pagetable_create(&ops, ctx, TEST_BASE, &pt);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = kunit_add_action_or_reset(test, svm_test_destroy, pt);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_EQ(test, svm_pagetable_map(pt, va - PAGE_SIZE, 0x3000UL), 0);
	KUNIT_ASSERT_EQ(test, svm_pagetable_set_cow(pt, va - PAGE_SIZE,
						    PAGE_SIZE, true), 0);

	/*
	 * The existing leaf gains a provisional entry. The next leaf allocates
	 * its backing array, then fails its backend page allocation.
	 */
	KUNIT_EXPECT_EQ(test, svm_pagetable_map_range(pt, va, 0x5000UL,
						2 * PAGE_SIZE), -ENOMEM);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va, &target), -ENOENT);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va + PAGE_SIZE,
						      &target), -ENOENT);
	KUNIT_EXPECT_EQ(test, svm_pagetable_user_lookup(pt, va, &target), -ENOENT);
	KUNIT_EXPECT_EQ(test, svm_pagetable_user_lookup(pt, va + PAGE_SIZE,
							&target), -ENOENT);
	KUNIT_EXPECT_TRUE(test, svm_pagetable_cow(pt, va - PAGE_SIZE));
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va - PAGE_SIZE, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x3000UL);

	ctx->allocation_budget = 1;
	KUNIT_EXPECT_EQ(test, svm_pagetable_map_range(pt, va, 0x5000UL,
						2 * PAGE_SIZE), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x5000UL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va + PAGE_SIZE,
						      &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x6000UL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_user_lookup(pt, va, &target), 0);
	KUNIT_EXPECT_EQ(test, target, (unsigned long)SZ_1G + va - TEST_BASE);
	KUNIT_EXPECT_EQ(test, svm_pagetable_user_lookup(pt, va + PAGE_SIZE,
							&target), 0);
	KUNIT_EXPECT_EQ(test, target,
			(unsigned long)SZ_1G + va + PAGE_SIZE - TEST_BASE);
}

static void svm_pagetable_fixed_move_prepare_test(struct kunit *test)
{
	struct svm_test_context *ctx;
	struct svm_pagetable *pt;
	unsigned long va = TEST_BASE + SZ_2M - PAGE_SIZE;
	unsigned long target;
	int ret;

	ctx = kunit_kzalloc(test, sizeof(*ctx), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, ctx);
	ctx->fail_allocations = true;
	ctx->allocation_budget = 2;
	ret = svm_pagetable_create(&svm_test_ops, ctx, TEST_BASE, &pt);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = kunit_add_action_or_reset(test, svm_test_destroy, pt);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_EQ(test, svm_pagetable_map(pt, va, 0x7000UL), 0);

	/* The destination must survive an allocation failure in the next leaf. */
	ret = svm_pagetable_prepare_map_range(pt, va, 0x9000UL, 2 * PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, ret, -ENOMEM);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x7000UL);
	ctx->allocation_budget = 1;
	ret = svm_pagetable_prepare_map_range(pt, va, 0x9000UL, 2 * PAGE_SIZE);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ctx->allocation_budget = 0;
	KUNIT_ASSERT_EQ(test, svm_pagetable_unmap(pt, va), 0);
	ret = svm_pagetable_map_range(pt, va, 0x9000UL, 2 * PAGE_SIZE);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x9000UL);
	ret = svm_pagetable_lookup(pt, va + PAGE_SIZE, &target);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, target, 0xa000UL);
}

static void svm_pagetable_reverse_test(struct kunit *test)
{
	struct svm_pagetable *pt = svm_test_create(test);
	unsigned long va;

	KUNIT_ASSERT_NOT_NULL(test, pt);
	KUNIT_ASSERT_EQ(test, svm_pagetable_map_range(pt, TEST_BASE,
						 0x12345000UL, 2 * PAGE_SIZE), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_reverse_lookup(pt, 0x1234507bUL,
						      PAGE_SIZE, &va), 0);
	KUNIT_EXPECT_EQ(test, va, TEST_BASE + 0x7b);
	KUNIT_EXPECT_EQ(test, svm_pagetable_reverse_lookup(pt, 0x1234507bUL,
						      0, &va), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_reverse_lookup(pt, 0x12346fffUL,
						      2, &va), -ERANGE);
	KUNIT_EXPECT_EQ(test, svm_pagetable_reverse_lookup(pt, 0x99999000UL,
						      1, &va), -ENOENT);
	KUNIT_EXPECT_EQ(test, svm_pagetable_reverse_lookup(pt, ULONG_MAX,
						      1, &va), -EINVAL);
	KUNIT_ASSERT_EQ(test, svm_pagetable_map(pt, TEST_BASE + 4 * PAGE_SIZE,
						 0x12346000UL), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_reverse_lookup(pt, 0x12345000UL,
						      2 * PAGE_SIZE, &va), -ENOTUNIQ);
	KUNIT_ASSERT_EQ(test, svm_pagetable_unmap(pt,
					      TEST_BASE + 4 * PAGE_SIZE), 0);
	KUNIT_ASSERT_EQ(test, svm_pagetable_map(pt, TEST_BASE + 4 * PAGE_SIZE,
						 0x12345000UL), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_reverse_lookup(pt, 0x1234507bUL,
						      1, &va), -ENOTUNIQ);
}

#if BITS_PER_LONG == 64
static void svm_pagetable_64bit_target_test(struct kunit *test)
{
	struct svm_pagetable *pt = svm_test_create(test);
	unsigned long *root, *leaf;
	unsigned long target;

	KUNIT_ASSERT_NOT_NULL(test, pt);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(pt, TEST_BASE,
						  0x123456789000UL), 0);
	root = (unsigned long *)svm_pagetable_user_root(pt);
	leaf = (unsigned long *)(root[0] & SVM_PT_ADDR_MASK);
	KUNIT_EXPECT_EQ(test, leaf[0] & SVM_PT_ADDR_MASK,
			0x123456789000UL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, TEST_BASE + 0x321,
						   &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x123456789321UL);
}
#endif

struct svm_sequence_observer {
	struct svm_test_context allocation;
	struct svm_pagetable *pt;
	u64 sequences[16];
	int lookups[16];
	unsigned int count;
};

static void svm_test_publish_sequence(void *context, u64 sequence)
{
	struct svm_sequence_observer *observer = context;
	unsigned long target;
	unsigned int i = observer->count++;

	if (i >= ARRAY_SIZE(observer->sequences))
		return;
	observer->sequences[i] = sequence;
	observer->lookups[i] = observer->pt ?
		svm_pagetable_lookup(observer->pt, TEST_BASE, &target) : -ENOENT;
}

static void svm_pagetable_sequence_test(struct kunit *test)
{
	static const struct svm_pagetable_ops ops = {
		.allocate = svm_test_alloc_page,
		.release = svm_test_free_page,
		.publish_sequence = svm_test_publish_sequence,
	};
	struct svm_sequence_observer observer = {};
	struct svm_pagetable *pt;
	unsigned long target;

	KUNIT_ASSERT_EQ(test, svm_pagetable_create(&ops, &observer, TEST_BASE, &pt), 0);
	observer.pt = pt;
	KUNIT_ASSERT_EQ(test, kunit_add_action_or_reset(test, svm_test_destroy, pt), 0);
	KUNIT_EXPECT_EQ(test, observer.count, 1U);
	KUNIT_EXPECT_EQ(test, observer.sequences[0], 2ULL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map_range(pt, TEST_BASE, 0x1000, 2 * PAGE_SIZE), 0);
	KUNIT_EXPECT_EQ(test, observer.count, 3U);
	KUNIT_EXPECT_EQ(test, observer.sequences[1], 3ULL);
	KUNIT_EXPECT_EQ(test, observer.lookups[1], -ENOENT);
	KUNIT_EXPECT_EQ(test, observer.sequences[2], 4ULL);
	KUNIT_EXPECT_EQ(test, observer.lookups[2], 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_unmap_range(pt, TEST_BASE, 2 * PAGE_SIZE), 0);
	KUNIT_EXPECT_EQ(test, observer.count, 5U);
	KUNIT_EXPECT_EQ(test, observer.sequences[3], 5ULL);
	KUNIT_EXPECT_EQ(test, observer.lookups[3], 0);
	KUNIT_EXPECT_EQ(test, observer.sequences[4], 6ULL);
	KUNIT_EXPECT_EQ(test, observer.lookups[4], -ENOENT);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(pt, TEST_BASE + PAGE_SIZE, 0x5000), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map_range(pt, TEST_BASE, 0x1000, 2 * PAGE_SIZE),
			-EEXIST);
	KUNIT_EXPECT_EQ(test, observer.count, 9U);
	KUNIT_EXPECT_EQ(test, observer.sequences[7], 9ULL);
	KUNIT_EXPECT_EQ(test, observer.lookups[7], -ENOENT);
	KUNIT_EXPECT_EQ(test, observer.sequences[8], 10ULL);
	KUNIT_EXPECT_EQ(test, observer.lookups[8], -ENOENT);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, TEST_BASE + PAGE_SIZE, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x5000UL);
}

static struct kunit_case svm_pagetable_cases[] = {
	KUNIT_CASE(svm_pagetable_map_test),
	KUNIT_CASE(svm_pagetable_distinct_user_addr_test),
	KUNIT_CASE(svm_pagetable_data_alias_test),
	KUNIT_CASE(svm_pagetable_boundaries_test),
	KUNIT_CASE(svm_pagetable_range_test),
	KUNIT_CASE(svm_pagetable_range_rollback_test),
	KUNIT_CASE(svm_pagetable_map_allocation_rollback_test),
	KUNIT_CASE(svm_pagetable_allocation_sweep_test),
	KUNIT_CASE(svm_pagetable_fixed_move_prepare_test),
	KUNIT_CASE(svm_pagetable_reverse_test),
	KUNIT_CASE(svm_pagetable_sequence_test),
#if BITS_PER_LONG == 64
	KUNIT_CASE(svm_pagetable_64bit_target_test),
#endif
	{}
};

static struct kunit_suite svm_pagetable_suite = {
	.name = "svm_pagetable",
	.test_cases = svm_pagetable_cases,
};

kunit_test_suite(svm_pagetable_suite);
