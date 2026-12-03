// SPDX-License-Identifier: GPL-2.0-only

#include <kunit/test.h>
#include <linux/err.h>
#include <linux/gfp.h>
#include <linux/limits.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/module.h>
#include <linux/svm_allocator.h>
#include <linux/svm_pagetable.h>

#define SVM_TEST_SLOTS 4

struct svm_allocator_test_slot {
	unsigned long address;
	size_t length;
	enum svm_allocation_kind kind;
	bool held;
	unsigned int releases;
};

struct svm_allocator_test_context {
	struct svm_allocator_test_slot slots[SVM_TEST_SLOTS];
	unsigned int nr_slots;
	unsigned int allocations;
	unsigned int releases;
	unsigned int bad_releases;
};

/* Like a buddy free list, return the first available candidate on every call. */
static void *svm_allocator_test_allocate(void *data, size_t length, gfp_t gfp,
					 enum svm_allocation_kind kind)
{
	struct svm_allocator_test_context *context = data;
	unsigned int i;

	context->allocations++;
	for (i = 0; i < context->nr_slots; i++) {
		struct svm_allocator_test_slot *slot = &context->slots[i];

		if (slot->held)
			continue;
		slot->held = true;
		slot->length = length;
		slot->kind = kind;
		return (void *)slot->address;
	}
	return NULL;
}

static void svm_allocator_test_release(void *data, void *address, size_t length,
				       enum svm_allocation_kind kind)
{
	struct svm_allocator_test_context *context = data;
	unsigned int i;

	for (i = 0; i < context->nr_slots; i++) {
		struct svm_allocator_test_slot *slot = &context->slots[i];

		if (slot->address != (unsigned long)address)
			continue;
		if (!slot->held || slot->length != length || slot->kind != kind)
			context->bad_releases++;
		slot->held = false;
		slot->releases++;
		context->releases++;
		return;
	}
	context->bad_releases++;
}

static const struct svm_allocator_ops svm_allocator_test_ops = {
	.allocate = svm_allocator_test_allocate,
	.release = svm_allocator_test_release,
};

static void svm_allocator_test_destroy(void *data)
{
	svm_allocator_destroy(data);
}

static void svm_allocator_test_put_history(void *data)
{
	svm_history_put(data);
}

static struct svm_allocator_test_context *svm_allocator_test_context(struct kunit *test)
{
	struct svm_allocator_test_context *context;
	unsigned int i;

	context = kunit_kzalloc(test, sizeof(*context), GFP_KERNEL);
	if (!context)
		return NULL;
	context->nr_slots = SVM_TEST_SLOTS;
	for (i = 0; i < SVM_TEST_SLOTS; i++)
		context->slots[i].address = 0x100000UL + i * 0x100000UL;
	return context;
}

static struct svm_allocator *svm_allocator_test_create(struct kunit *test,
						       struct svm_allocator_test_context *context,
						       unsigned int pages, unsigned int allocations)
{
	struct svm_allocator_limits limits = {
		.history_intervals = 16,
		.quarantine_pages = pages,
		.quarantine_allocations = allocations,
	};
	struct svm_allocator *allocator;

	if (svm_allocator_create_with_ops(&limits, &svm_allocator_test_ops,
					  context, &allocator))
		return NULL;
	if (kunit_add_action_or_reset(test, svm_allocator_test_destroy, allocator))
		return NULL;
	return allocator;
}

static struct svm_history *svm_allocator_test_draft(struct kunit *test,
						    struct svm_allocator *allocator)
{
	struct svm_history *view = svm_allocator_history_get(allocator), *draft;
	int ret = svm_history_clone(view, GFP_KERNEL, &draft);

	svm_history_put(view);
	if (ret)
		return NULL;
	if (kunit_add_action_or_reset(test, svm_allocator_test_put_history, draft))
		return NULL;
	return draft;
}

static int svm_allocator_test_publish(struct kunit *test,
				      struct svm_allocator *allocator,
				      struct svm_history *draft)
{
	int ret = svm_allocator_history_replace(allocator, draft);

	if (!ret)
		kunit_remove_action(test, svm_allocator_test_put_history, draft);
	return ret;
}

static void svm_allocator_collisions_test(struct kunit *test)
{
	struct svm_allocator_test_context *context = svm_allocator_test_context(test);
	struct svm_allocator *allocator;
	struct svm_history *draft;
	void *accepted;

	KUNIT_ASSERT_NOT_NULL(test, context);
	allocator = svm_allocator_test_create(test, context, 8, 4);
	KUNIT_ASSERT_NOT_NULL(test, allocator);
	draft = svm_allocator_test_draft(test, allocator);
	KUNIT_ASSERT_NOT_NULL(test, draft);
	KUNIT_ASSERT_EQ(test, svm_history_reserve(draft, context->slots[0].address + 23,
						  1, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_history_reserve(draft, context->slots[1].address +
						 PAGE_SIZE - 1, 1, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_allocator_test_publish(test, allocator, draft), 0);
	accepted = svm_allocator_alloc_exact(allocator, PAGE_SIZE, GFP_KERNEL);
	KUNIT_ASSERT_PTR_EQ(test, accepted, (void *)context->slots[2].address);
	KUNIT_EXPECT_EQ(test, context->allocations, 3U);
	KUNIT_EXPECT_EQ(test, context->releases, 0U);
	KUNIT_EXPECT_TRUE(test, context->slots[0].held);
	KUNIT_EXPECT_TRUE(test, context->slots[1].held);
	kunit_release_action(test, svm_allocator_test_destroy, allocator);
	KUNIT_EXPECT_EQ(test, context->releases, 2U);
	KUNIT_EXPECT_EQ(test, context->slots[0].releases, 1U);
	KUNIT_EXPECT_EQ(test, context->slots[1].releases, 1U);
	/* Accepted storage is not owned or released by allocator destruction. */
	KUNIT_EXPECT_TRUE(test, context->slots[2].held);
	svm_allocator_test_release(context, accepted, PAGE_SIZE, SVM_ALLOCATION_EXACT);
	KUNIT_EXPECT_EQ(test, context->bad_releases, 0U);
}

static void svm_allocator_full_span_test(struct kunit *test)
{
	struct svm_allocator_test_context *context = svm_allocator_test_context(test);
	struct svm_allocator *allocator;
	struct svm_history *draft;
	void *accepted;

	KUNIT_ASSERT_NOT_NULL(test, context);
	allocator = svm_allocator_test_create(test, context, 16, 4);
	KUNIT_ASSERT_NOT_NULL(test, allocator);
	draft = svm_allocator_test_draft(test, allocator);
	KUNIT_ASSERT_NOT_NULL(test, draft);
	/* Include a copied mapping's retained slack and an arena's rounded tail. */
	KUNIT_ASSERT_EQ(test, svm_history_reserve(draft, context->slots[0].address +
						 3 * PAGE_SIZE - 1, 1, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_history_reserve(draft, context->slots[2].address +
						 4 * PAGE_SIZE - 1, 1, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_allocator_test_publish(test, allocator, draft), 0);
	accepted = svm_allocator_alloc_exact(allocator, 3 * PAGE_SIZE - 10, GFP_KERNEL);
	KUNIT_ASSERT_PTR_EQ(test, accepted, (void *)context->slots[1].address);
	KUNIT_EXPECT_EQ(test, context->slots[0].length, (size_t)3 * PAGE_SIZE);
	/* Keep the accepted exact allocation held while allocating an order arena. */
	accepted = svm_allocator_alloc_order(allocator, 2, GFP_KERNEL);
	KUNIT_ASSERT_PTR_EQ(test, accepted, (void *)context->slots[3].address);
	KUNIT_EXPECT_EQ(test, context->slots[2].length, (size_t)4 * PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, context->slots[2].kind, SVM_ALLOCATION_ORDER);
	kunit_release_action(test, svm_allocator_test_destroy, allocator);
	KUNIT_EXPECT_EQ(test, context->slots[0].releases, 1U);
	KUNIT_EXPECT_EQ(test, context->slots[2].releases, 1U);
	KUNIT_EXPECT_EQ(test, context->slots[1].releases, 0U);
	KUNIT_EXPECT_EQ(test, context->slots[3].releases, 0U);
	KUNIT_EXPECT_EQ(test, context->bad_releases, 0U);
}

static void svm_allocator_page_bound_test(struct kunit *test)
{
	struct svm_allocator_test_context *context = svm_allocator_test_context(test);
	struct svm_allocator *allocator;
	struct svm_history *draft;
	void *result;
	unsigned int i;

	KUNIT_ASSERT_NOT_NULL(test, context);
	allocator = svm_allocator_test_create(test, context, 3, 4);
	KUNIT_ASSERT_NOT_NULL(test, allocator);
	draft = svm_allocator_test_draft(test, allocator);
	KUNIT_ASSERT_NOT_NULL(test, draft);
	for (i = 0; i < 2; i++)
		KUNIT_ASSERT_EQ(test, svm_history_reserve(draft, context->slots[i].address,
							  PAGE_SIZE, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_allocator_test_publish(test, allocator, draft), 0);
	result = svm_allocator_alloc_exact(allocator, 2 * PAGE_SIZE, GFP_KERNEL);
	KUNIT_EXPECT_PTR_EQ(test, result, ERR_PTR(-ENOSPC));
	/* Hold the first two-page collision; free the second once and do not retry. */
	KUNIT_EXPECT_EQ(test, context->allocations, 2U);
	KUNIT_EXPECT_EQ(test, context->releases, 1U);
	KUNIT_EXPECT_TRUE(test, context->slots[0].held);
	KUNIT_EXPECT_FALSE(test, context->slots[1].held);
	kunit_release_action(test, svm_allocator_test_destroy, allocator);
	KUNIT_EXPECT_EQ(test, context->slots[0].releases, 1U);
	KUNIT_EXPECT_EQ(test, context->slots[1].releases, 1U);
	KUNIT_EXPECT_EQ(test, context->bad_releases, 0U);
}

static void svm_allocator_record_bound_test(struct kunit *test)
{
	struct svm_allocator_test_context *context = svm_allocator_test_context(test);
	struct svm_allocator *allocator;
	struct svm_history *draft;
	void *result;
	unsigned int i;

	KUNIT_ASSERT_NOT_NULL(test, context);
	allocator = svm_allocator_test_create(test, context, 8, 2);
	KUNIT_ASSERT_NOT_NULL(test, allocator);
	draft = svm_allocator_test_draft(test, allocator);
	KUNIT_ASSERT_NOT_NULL(test, draft);
	for (i = 0; i < 3; i++)
		KUNIT_ASSERT_EQ(test, svm_history_reserve(draft, context->slots[i].address,
							  PAGE_SIZE, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_allocator_test_publish(test, allocator, draft), 0);
	result = svm_allocator_alloc_order(allocator, 0, GFP_KERNEL);
	KUNIT_EXPECT_PTR_EQ(test, result, ERR_PTR(-ENOSPC));
	KUNIT_EXPECT_EQ(test, context->allocations, 3U);
	KUNIT_EXPECT_EQ(test, context->releases, 1U);
	kunit_release_action(test, svm_allocator_test_destroy, allocator);
	KUNIT_EXPECT_EQ(test, context->releases, 3U);
	KUNIT_EXPECT_EQ(test, context->bad_releases, 0U);
}

static void svm_allocator_full_quarantine_success_test(struct kunit *test)
{
	struct svm_allocator_test_context *context = svm_allocator_test_context(test);
	struct svm_allocator *allocator;
	struct svm_history *draft;
	void *accepted;

	KUNIT_ASSERT_NOT_NULL(test, context);
	allocator = svm_allocator_test_create(test, context, 1, 1);
	KUNIT_ASSERT_NOT_NULL(test, allocator);
	draft = svm_allocator_test_draft(test, allocator);
	KUNIT_ASSERT_NOT_NULL(test, draft);
	KUNIT_ASSERT_EQ(test, svm_history_reserve(draft, context->slots[0].address,
						  PAGE_SIZE, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_allocator_test_publish(test, allocator, draft), 0);
	accepted = svm_allocator_alloc_exact(allocator, PAGE_SIZE, GFP_KERNEL);
	KUNIT_ASSERT_PTR_EQ(test, accepted, (void *)context->slots[1].address);
	KUNIT_EXPECT_EQ(test, context->allocations, 2U);
	KUNIT_EXPECT_EQ(test, context->releases, 0U);
	/* Neither page nor record capacity is needed for another accepted candidate. */
	accepted = svm_allocator_alloc_exact(allocator, 2 * PAGE_SIZE, GFP_KERNEL);
	KUNIT_ASSERT_PTR_EQ(test, accepted, (void *)context->slots[2].address);
	kunit_release_action(test, svm_allocator_test_destroy, allocator);
	KUNIT_EXPECT_EQ(test, context->releases, 1U);
	KUNIT_EXPECT_EQ(test, context->bad_releases, 0U);
}

static void svm_allocator_provider_failure_test(struct kunit *test)
{
	struct svm_allocator_test_context *context = svm_allocator_test_context(test);
	struct svm_allocator *allocator;
	struct svm_history *draft;
	void *result;

	KUNIT_ASSERT_NOT_NULL(test, context);
	context->nr_slots = 1;
	allocator = svm_allocator_test_create(test, context, 2, 2);
	KUNIT_ASSERT_NOT_NULL(test, allocator);
	draft = svm_allocator_test_draft(test, allocator);
	KUNIT_ASSERT_NOT_NULL(test, draft);
	KUNIT_ASSERT_EQ(test, svm_history_reserve(draft, context->slots[0].address,
						  PAGE_SIZE, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_allocator_test_publish(test, allocator, draft), 0);
	result = svm_allocator_alloc_exact(allocator, PAGE_SIZE, GFP_KERNEL);
	KUNIT_EXPECT_PTR_EQ(test, result, ERR_PTR(-ENOMEM));
	KUNIT_EXPECT_EQ(test, context->allocations, 2U);
	KUNIT_EXPECT_EQ(test, context->releases, 0U);
	context->nr_slots = 2;
	result = svm_allocator_alloc_order(allocator, 0, GFP_KERNEL);
	KUNIT_EXPECT_PTR_EQ(test, result, (void *)context->slots[1].address);
	kunit_release_action(test, svm_allocator_test_destroy, allocator);
	KUNIT_EXPECT_EQ(test, context->releases, 1U);
	KUNIT_EXPECT_EQ(test, context->bad_releases, 0U);
}

static void svm_allocator_history_view_test(struct kunit *test)
{
	struct svm_allocator_test_context *context = svm_allocator_test_context(test);
	struct svm_allocator *allocator;
	struct svm_history *draft, *old;
	unsigned long va = 0;

	KUNIT_ASSERT_NOT_NULL(test, context);
	allocator = svm_allocator_test_create(test, context, 2, 2);
	KUNIT_ASSERT_NOT_NULL(test, allocator);
	draft = svm_allocator_test_draft(test, allocator);
	KUNIT_ASSERT_NOT_NULL(test, draft);
	KUNIT_ASSERT_EQ(test, svm_history_add(draft, 0x1000, 0x10000,
					      PAGE_SIZE, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_allocator_test_publish(test, allocator, draft), 0);
	old = svm_allocator_history_get(allocator);
	KUNIT_ASSERT_NOT_NULL(test, old);
	KUNIT_ASSERT_EQ(test, kunit_add_action_or_reset(test,
							svm_allocator_test_put_history, old), 0);
	KUNIT_EXPECT_EQ(test, svm_history_retire(old, 0x10000, PAGE_SIZE, GFP_KERNEL),
			-EINVAL);
	draft = svm_allocator_test_draft(test, allocator);
	KUNIT_ASSERT_NOT_NULL(test, draft);
	KUNIT_ASSERT_EQ(test, svm_history_retire(draft, 0x10000, PAGE_SIZE, GFP_KERNEL), 0);
	/* Aborting a detached draft cannot change current history. */
	kunit_release_action(test, svm_allocator_test_put_history, draft);
	KUNIT_ASSERT_EQ(test, svm_allocator_resolve(allocator, 0x1020, 16, &va), 0);
	KUNIT_EXPECT_EQ(test, va, 0x10020UL);
	draft = svm_allocator_test_draft(test, allocator);
	KUNIT_ASSERT_NOT_NULL(test, draft);
	KUNIT_ASSERT_EQ(test, svm_history_retire(draft, 0x10000, PAGE_SIZE, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_allocator_test_publish(test, allocator, draft), 0);
	KUNIT_EXPECT_EQ(test, svm_allocator_resolve(allocator, 0x1020, 16, &va), -ESTALE);
	KUNIT_EXPECT_EQ(test, svm_history_resolve(old, 0x1020, 16, &va), 0);
	KUNIT_EXPECT_EQ(test, va, 0x10020UL);
	kunit_release_action(test, svm_allocator_test_destroy, allocator);
	/* The old view remains owned even after both swaps and allocator teardown. */
	KUNIT_EXPECT_EQ(test, svm_history_resolve(old, 0x1020, 16, &va), 0);
	KUNIT_EXPECT_EQ(test, va, 0x10020UL);
}

static void svm_allocator_validation_test(struct kunit *test)
{
	struct svm_allocator_test_context *context = svm_allocator_test_context(test);
	struct svm_allocator_limits limits = svm_allocator_default_limits;
	struct svm_allocator *allocator, *untouched = NULL;

	KUNIT_ASSERT_NOT_NULL(test, context);
	allocator = svm_allocator_test_create(test, context, 2, 2);
	KUNIT_ASSERT_NOT_NULL(test, allocator);
	KUNIT_EXPECT_PTR_EQ(test, svm_allocator_alloc_exact(allocator, 0, GFP_KERNEL),
			    ERR_PTR(-EINVAL));
	KUNIT_EXPECT_PTR_EQ(test, svm_allocator_alloc_exact(allocator, ULONG_MAX,
							    GFP_KERNEL), ERR_PTR(-EOVERFLOW));
	KUNIT_EXPECT_PTR_EQ(test, svm_allocator_alloc_order(allocator, BITS_PER_LONG,
							    GFP_KERNEL), ERR_PTR(-EINVAL));
	KUNIT_EXPECT_EQ(test, context->allocations, 0U);
	limits.quarantine_pages = SVM_ALLOCATOR_MAX_QUARANTINE_PAGES + 1;
	KUNIT_EXPECT_EQ(test, svm_allocator_create(&limits, &untouched), -EINVAL);
	KUNIT_EXPECT_PTR_EQ(test, untouched, NULL);
	KUNIT_EXPECT_EQ(test, svm_allocator_reserved_overlap(NULL, 0x1000, 1), 0);
	KUNIT_EXPECT_EQ(test, svm_allocator_resolve(NULL, 0x1000, 1,
						    &context->slots[0].address), -ENOENT);
}

#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
#define SVM_SNAPSHOT_BASE 0xc0000000UL

static void *svm_snapshot_test_page(void *context, unsigned long *user)
{
	*user = __get_free_page(GFP_KERNEL | __GFP_ZERO);
	return (void *)*user;
}

static void svm_snapshot_test_free_page(void *context, void *address,
					unsigned long user)
{
	free_page((unsigned long)address);
}

static const struct svm_pagetable_ops svm_snapshot_test_ops = {
	.allocate = svm_snapshot_test_page,
	.release = svm_snapshot_test_free_page,
	.source_history = true,
};

static const struct svm_pagetable_ops svm_snapshot_control_ops = {
	.allocate = svm_snapshot_test_page,
	.release = svm_snapshot_test_free_page,
};

/* These isolated numeric VMAs never own physical pages or global regions. */
static void svm_snapshot_test_destroy(void *data)
{
	struct mm_struct *mm = data;

	svm_pagetable_destroy(mm->svm_pagetable);
	mm->svm_pagetable = NULL;
	__mt_destroy(&mm->mm_mt);
}

static struct mm_struct *svm_snapshot_test_mm(struct kunit *test, bool history)
{
	struct mm_struct *mm = kunit_kzalloc(test, sizeof(*mm), GFP_KERNEL);
	int ret;

	if (!mm)
		return NULL;
	init_rwsem(&mm->mmap_lock);
	mt_init_flags(&mm->mm_mt, MM_MT_FLAGS);
	mt_set_external_lock(&mm->mm_mt, &mm->mmap_lock);
	ret = svm_pagetable_create(history ? &svm_snapshot_test_ops :
					    &svm_snapshot_control_ops,
				   NULL, SVM_SNAPSHOT_BASE, &mm->svm_pagetable);
	if (ret)
		return NULL;
	if (kunit_add_action_or_reset(test, svm_snapshot_test_destroy, mm))
		return NULL;
	return mm;
}

static int svm_snapshot_test_vma(struct kunit *test, struct mm_struct *mm,
				 unsigned long va, unsigned long backing,
				 vm_flags_t flags)
{
	struct vm_area_struct *vma = kunit_kzalloc(test, sizeof(*vma), GFP_KERNEL);
	struct vm_region *region = kunit_kzalloc(test, sizeof(*region), GFP_KERNEL);
	int ret;

	if (!vma || !region)
		return -ENOMEM;
	vma->vm_mm = mm;
	vma->vm_start = va;
	vma->vm_end = va + PAGE_SIZE;
	vma->vm_region = region;
	vm_flags_init(vma, flags);
	region->vm_start = backing;
	region->vm_end = backing + PAGE_SIZE;
	region->vm_top = region->vm_end;
	region->vm_usage = 1;
	mmap_write_lock(mm);
	ret = svm_pagetable_map_range(mm->svm_pagetable, va, backing, PAGE_SIZE);
	if (!ret)
		ret = mtree_store_range(&mm->mm_mt, va, vma->vm_end - 1, vma, GFP_KERNEL);
	mmap_write_unlock(mm);
	return ret;
}

static void svm_allocator_snapshot_test(struct kunit *test)
{
	struct svm_allocator_test_context *context = svm_allocator_test_context(test);
	struct mm_struct *parent = svm_snapshot_test_mm(test, true);
	struct svm_source_span extra = { .start = 0x900000, .size = 128 * PAGE_SIZE };
	struct svm_allocator *source, *child = NULL;
	struct svm_history *draft;
	unsigned long va;
	void *accepted;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, context);
	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_EQ(test, svm_snapshot_test_vma(test, parent, SVM_SNAPSHOT_BASE,
						    0x100000, VM_READ | VM_WRITE | VM_SHARED), 0);
	KUNIT_ASSERT_EQ(test, svm_snapshot_test_vma(test, parent,
						    SVM_SNAPSHOT_BASE + 2 * PAGE_SIZE, 0x200000,
						    VM_READ | VM_DONTCOPY), 0);
	KUNIT_ASSERT_EQ(test, svm_snapshot_test_vma(test, parent,
						    SVM_SNAPSHOT_BASE + 4 * PAGE_SIZE, 0x300000,
						    VM_READ | VM_WIPEONFORK), 0);
	source = svm_allocator_test_create(test, context, 4, 4);
	KUNIT_ASSERT_NOT_NULL(test, source);
	draft = svm_allocator_test_draft(test, source);
	KUNIT_ASSERT_NOT_NULL(test, draft);
	KUNIT_ASSERT_EQ(test, svm_history_add(draft, 0x500000, SVM_SNAPSHOT_BASE,
					      PAGE_SIZE, GFP_KERNEL), 0);
	/* Legitimate inherited shared backing already has this same live binding. */
	KUNIT_ASSERT_EQ(test, svm_history_add(draft, 0x100000, SVM_SNAPSHOT_BASE,
					      PAGE_SIZE, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_history_add(draft, 0x600000,
					      SVM_SNAPSHOT_BASE + 2 * PAGE_SIZE,
					      PAGE_SIZE, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_history_reserve(draft, 0x700000, PAGE_SIZE,
						  GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_allocator_test_publish(test, source, draft), 0);
	context->slots[0].address = 0x700000;
	context->slots[1].address = 0x800000;
	accepted = svm_allocator_alloc_exact(source, PAGE_SIZE, GFP_KERNEL);
	KUNIT_ASSERT_PTR_EQ(test, accepted, (void *)0x800000UL);
	KUNIT_ASSERT_EQ(test, svm_pagetable_install_allocator(parent->svm_pagetable,
							      source), 0);
	kunit_remove_action(test, svm_allocator_test_destroy, source);
	mmap_write_lock(parent);
	ret = svm_allocator_snapshot(parent, &extra, 1, &child);
	mmap_write_unlock(parent);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, child);
	KUNIT_ASSERT_EQ(test, kunit_add_action_or_reset(test,
							svm_allocator_test_destroy, child), 0);
	KUNIT_ASSERT_EQ(test, svm_allocator_resolve(child, 0x100020, 16, &va), 0);
	KUNIT_EXPECT_EQ(test, va, SVM_SNAPSHOT_BASE + 0x20);
	KUNIT_ASSERT_EQ(test, svm_allocator_resolve(child, 0x500020, 16, &va), 0);
	KUNIT_EXPECT_EQ(test, va, SVM_SNAPSHOT_BASE + 0x20);
	KUNIT_EXPECT_EQ(test, svm_allocator_resolve(child, 0x200000, 1, &va), -ESTALE);
	KUNIT_EXPECT_EQ(test, svm_allocator_resolve(child, 0x600000, 1, &va), -ESTALE);
	KUNIT_ASSERT_EQ(test, svm_allocator_resolve(child, 0x300000, 1, &va), 0);
	KUNIT_EXPECT_EQ(test, va, SVM_SNAPSHOT_BASE + 4 * PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, svm_allocator_resolve(child, extra.start, 1, &va), -ESTALE);
	KUNIT_EXPECT_EQ(test, svm_allocator_reserved_overlap(child, 0x700000, PAGE_SIZE), 1);
	/* Child destruction must not release the parent's quarantine allocations. */
	kunit_release_action(test, svm_allocator_test_destroy, child);
	KUNIT_EXPECT_EQ(test, context->releases, 0U);
	KUNIT_EXPECT_TRUE(test, context->slots[0].held);
	KUNIT_ASSERT_EQ(test, svm_allocator_resolve(source, 0x600000, 1, &va), 0);
	kunit_release_action(test, svm_snapshot_test_destroy, parent);
	KUNIT_EXPECT_EQ(test, context->releases, 1U);
	KUNIT_EXPECT_EQ(test, context->slots[0].releases, 1U);
	KUNIT_EXPECT_EQ(test, context->bad_releases, 0U);
}

static void svm_allocator_snapshot_retire_independent_test(struct kunit *test)
{
	struct svm_allocator_test_context *context = svm_allocator_test_context(test);
	struct mm_struct *parent = svm_snapshot_test_mm(test, true);
	struct svm_allocator *source, *child = NULL;
	struct svm_history *draft;
	unsigned long va;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, context);
	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_EQ(test, svm_snapshot_test_vma(test, parent, SVM_SNAPSHOT_BASE,
						    0x100000, VM_READ | VM_WRITE), 0);
	source = svm_allocator_test_create(test, context, 4, 4);
	KUNIT_ASSERT_NOT_NULL(test, source);
	draft = svm_allocator_test_draft(test, source);
	KUNIT_ASSERT_NOT_NULL(test, draft);
	KUNIT_ASSERT_EQ(test, svm_history_add(draft, 0x500000, SVM_SNAPSHOT_BASE,
					      PAGE_SIZE, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_allocator_test_publish(test, source, draft), 0);
	KUNIT_ASSERT_EQ(test, svm_pagetable_install_allocator(parent->svm_pagetable,
							      source), 0);
	kunit_remove_action(test, svm_allocator_test_destroy, source);
	mmap_write_lock(parent);
	ret = svm_allocator_snapshot(parent, NULL, 0, &child);
	mmap_write_unlock(parent);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, child);
	KUNIT_ASSERT_EQ(test, kunit_add_action_or_reset(test,
							svm_allocator_test_destroy, child), 0);
	KUNIT_ASSERT_EQ(test, svm_allocator_resolve(child, 0x500020, 1, &va), 0);
	KUNIT_EXPECT_EQ(test, va, SVM_SNAPSHOT_BASE + 0x20);
	KUNIT_ASSERT_EQ(test, svm_allocator_resolve(child, 0x100020, 1, &va), 0);
	KUNIT_EXPECT_EQ(test, va, SVM_SNAPSHOT_BASE + 0x20);

	/* Parent unmap retirement cannot invalidate a detached child's sources. */
	draft = svm_allocator_test_draft(test, source);
	KUNIT_ASSERT_NOT_NULL(test, draft);
	KUNIT_ASSERT_EQ(test, svm_history_retire(draft, SVM_SNAPSHOT_BASE,
						 PAGE_SIZE, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_allocator_test_publish(test, source, draft), 0);
	KUNIT_EXPECT_EQ(test, svm_allocator_resolve(source, 0x500020, 1, &va), -ESTALE);
	KUNIT_EXPECT_EQ(test, svm_allocator_resolve(child, 0x500020, 1, &va), 0);
	KUNIT_EXPECT_EQ(test, svm_allocator_resolve(child, 0x100020, 1, &va), 0);

	/* Child retirement must keep both inherited PAs permanently reserved. */
	draft = svm_allocator_test_draft(test, child);
	KUNIT_ASSERT_NOT_NULL(test, draft);
	KUNIT_ASSERT_EQ(test, svm_history_retire(draft, SVM_SNAPSHOT_BASE,
						 PAGE_SIZE, GFP_KERNEL), 0);
	KUNIT_ASSERT_EQ(test, svm_allocator_test_publish(test, child, draft), 0);
	KUNIT_EXPECT_EQ(test, svm_allocator_resolve(child, 0x500020, 1, &va), -ESTALE);
	KUNIT_EXPECT_EQ(test, svm_allocator_resolve(child, 0x100020, 1, &va), -ESTALE);
	ret = svm_allocator_reserved_overlap(child, 0x500000, PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, ret, 1);
	ret = svm_allocator_reserved_overlap(child, 0x100000, PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, ret, 1);
	draft = svm_allocator_test_draft(test, child);
	KUNIT_ASSERT_NOT_NULL(test, draft);
	KUNIT_EXPECT_EQ(test, svm_history_add(draft, 0x500000, SVM_SNAPSHOT_BASE,
					      PAGE_SIZE, GFP_KERNEL), -ESTALE);
	KUNIT_EXPECT_EQ(test, svm_history_add(draft, 0x100000, SVM_SNAPSHOT_BASE,
					      PAGE_SIZE, GFP_KERNEL), -ESTALE);
}

static void svm_allocator_snapshot_ambiguity_test(struct kunit *test)
{
	struct mm_struct *parent = svm_snapshot_test_mm(test, true);
	struct svm_allocator *child = NULL;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_EQ(test, svm_snapshot_test_vma(test, parent, SVM_SNAPSHOT_BASE,
						    0x100000, VM_READ | VM_SHARED), 0);
	KUNIT_ASSERT_EQ(test, svm_snapshot_test_vma(test, parent,
						    SVM_SNAPSHOT_BASE + PAGE_SIZE, 0x100000,
						    VM_READ | VM_SHARED), 0);
	mmap_write_lock(parent);
	ret = svm_allocator_snapshot(parent, NULL, 0, &child);
	mmap_write_unlock(parent);
	KUNIT_EXPECT_EQ(test, ret, -ENOTUNIQ);
	KUNIT_EXPECT_PTR_EQ(test, child, NULL);
	KUNIT_EXPECT_PTR_EQ(test, svm_pagetable_allocator(parent->svm_pagetable), NULL);
}

static void svm_allocator_snapshot_control_test(struct kunit *test)
{
	struct mm_struct *parent = svm_snapshot_test_mm(test, false);
	struct svm_allocator *child = NULL;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	mmap_write_lock(parent);
	ret = svm_allocator_snapshot(parent, NULL, 0, &child);
	mmap_write_unlock(parent);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_PTR_EQ(test, child, NULL);
}

static void svm_allocator_snapshot_excluded_alias_test(struct kunit *test)
{
	struct svm_allocator *child;
	struct mm_struct *parent;
	vm_flags_t first, second;
	unsigned int order;
	int ret;

	for (order = 0; order < 2; order++) {
		parent = svm_snapshot_test_mm(test, true);
		KUNIT_ASSERT_NOT_NULL(test, parent);
		first = VM_READ | VM_SHARED | (order ? 0 : VM_DONTCOPY);
		second = VM_READ | VM_SHARED | (order ? VM_DONTCOPY : 0);
		KUNIT_ASSERT_EQ(test, svm_snapshot_test_vma(test, parent, SVM_SNAPSHOT_BASE,
							    0x100000, first), 0);
		KUNIT_ASSERT_EQ(test, svm_snapshot_test_vma(test, parent,
							    SVM_SNAPSHOT_BASE + PAGE_SIZE,
							    0x100000, second), 0);
		child = NULL;
		mmap_write_lock(parent);
		ret = svm_allocator_snapshot(parent, NULL, 0, &child);
		mmap_write_unlock(parent);
		KUNIT_EXPECT_EQ(test, ret, -ENOTUNIQ);
		KUNIT_EXPECT_PTR_EQ(test, child, NULL);
	}
}

static void svm_allocator_snapshot_retained_region_test(struct kunit *test)
{
	struct mm_struct *parent = svm_snapshot_test_mm(test, true);
	struct svm_allocator *child = NULL;
	struct vm_area_struct *first, *second;
	unsigned long va;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_EQ(test, svm_snapshot_test_vma(test, parent, SVM_SNAPSHOT_BASE,
						    0x100000, VM_READ | VM_SHARED), 0);
	KUNIT_ASSERT_EQ(test, svm_snapshot_test_vma(test, parent,
						    SVM_SNAPSHOT_BASE + PAGE_SIZE,
						    0x100000 + PAGE_SIZE,
						    VM_READ | VM_SHARED), 0);
	mmap_write_lock(parent);
	first = vma_lookup(parent, SVM_SNAPSHOT_BASE);
	second = vma_lookup(parent, SVM_SNAPSHOT_BASE + PAGE_SIZE);
	/* Two split VMAs retain one four-page allocation with two visible pages. */
	first->vm_region->vm_end = 0x100000 + 2 * PAGE_SIZE;
	first->vm_region->vm_top = 0x100000 + 4 * PAGE_SIZE;
	first->vm_region->vm_usage = 2;
	second->vm_region = first->vm_region;
	second->vm_pgoff = 1;
	ret = svm_allocator_snapshot(parent, NULL, 0, &child);
	mmap_write_unlock(parent);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, child);
	KUNIT_ASSERT_EQ(test, kunit_add_action_or_reset(test,
							svm_allocator_test_destroy, child), 0);
	/* Reserving the first VMA's region must not shadow the second VMA. */
	KUNIT_ASSERT_EQ(test, svm_allocator_resolve(child, 0x100000,
						    2 * PAGE_SIZE, &va), 0);
	KUNIT_EXPECT_EQ(test, va, SVM_SNAPSHOT_BASE);
	KUNIT_ASSERT_EQ(test, svm_allocator_resolve(child, 0x100000 + PAGE_SIZE - 4,
						    8, &va), 0);
	KUNIT_EXPECT_EQ(test, va, SVM_SNAPSHOT_BASE + PAGE_SIZE - 4);
	KUNIT_EXPECT_EQ(test, svm_allocator_reserved_overlap(child, 0x100000,
							     4 * PAGE_SIZE), 1);
	KUNIT_EXPECT_EQ(test, svm_allocator_resolve(child, 0x100000 + 2 * PAGE_SIZE,
						    1, &va), -ESTALE);
	KUNIT_EXPECT_EQ(test, svm_allocator_resolve(child, 0x100000 + 4 * PAGE_SIZE - 1,
						    1, &va), -ESTALE);
	KUNIT_EXPECT_EQ(test, svm_allocator_reserved_overlap(child,
							     0x100000 + 4 * PAGE_SIZE, 1), 0);
}

static void svm_allocator_snapshot_bad_backing_test(struct kunit *test)
{
	struct mm_struct *parent = svm_snapshot_test_mm(test, true);
	struct svm_allocator *child = NULL;
	struct vm_area_struct *vma;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_EQ(test, svm_snapshot_test_vma(test, parent, SVM_SNAPSHOT_BASE,
						    0x100000, VM_READ), 0);
	mmap_write_lock(parent);
	ret = svm_pagetable_replace_range(parent->svm_pagetable, SVM_SNAPSHOT_BASE,
					  0x200000, PAGE_SIZE, PAGE_SIZE);
	if (!ret)
		ret = svm_allocator_snapshot(parent, NULL, 0, &child);
	mmap_write_unlock(parent);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	KUNIT_EXPECT_PTR_EQ(test, child, NULL);
	mmap_write_lock(parent);
	vma = vma_lookup(parent, SVM_SNAPSHOT_BASE);
	/* A wrapping region offset must fail, even if its sum appears in range. */
	vma->vm_region->vm_pgoff = 1;
	ret = svm_allocator_snapshot(parent, NULL, 0, &child);
	mmap_write_unlock(parent);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	KUNIT_EXPECT_PTR_EQ(test, child, NULL);
}
#endif

static struct kunit_case svm_allocator_test_cases[] = {
	KUNIT_CASE(svm_allocator_collisions_test),
	KUNIT_CASE(svm_allocator_full_span_test),
	KUNIT_CASE(svm_allocator_page_bound_test),
	KUNIT_CASE(svm_allocator_record_bound_test),
	KUNIT_CASE(svm_allocator_full_quarantine_success_test),
	KUNIT_CASE(svm_allocator_provider_failure_test),
	KUNIT_CASE(svm_allocator_history_view_test),
	KUNIT_CASE(svm_allocator_validation_test),
#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
	KUNIT_CASE(svm_allocator_snapshot_test),
	KUNIT_CASE(svm_allocator_snapshot_retire_independent_test),
	KUNIT_CASE(svm_allocator_snapshot_ambiguity_test),
	KUNIT_CASE(svm_allocator_snapshot_control_test),
	KUNIT_CASE(svm_allocator_snapshot_excluded_alias_test),
	KUNIT_CASE(svm_allocator_snapshot_retained_region_test),
	KUNIT_CASE(svm_allocator_snapshot_bad_backing_test),
#endif
	{}
};

static struct kunit_suite svm_allocator_test_suite = {
	.name = "svm-allocator",
	.test_cases = svm_allocator_test_cases,
};

kunit_test_suite(svm_allocator_test_suite);

MODULE_LICENSE("GPL");
