// SPDX-License-Identifier: GPL-2.0-only
/* Common SVM key identities, without architecture table or atomic helpers. */
#include <kunit/test.h>
#include <linux/kthread.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/sched/mm.h>
#include <linux/slab.h>
#include <linux/svm_allocator.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>

#include "futex.h"

#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
/* Keep canonical addresses distinct from the test kernel's native backing. */
#ifdef CONFIG_64BIT
#define SVM_KEY_BASE 0x1000000000UL
#else
#define SVM_KEY_BASE SVM_PT_SPAN
#endif
#define SVM_KEY_ALIAS_BASE (SVM_KEY_BASE + SVM_PT_SPAN)

struct svm_key_slot {
	struct mm_struct *mm;
	struct svm_pagetable *original_pt;
	struct svm_pagetable *pt;
	struct vm_area_struct *vma;
	struct vm_region *region;
	unsigned long backing;
	bool inserted;
	bool identity_alias;
};

struct svm_key_fixture {
	struct svm_key_slot slot[2];
	unsigned long source;
};

static void *svm_key_allocate(void *context, unsigned long *user)
{
	*user = __get_free_page(GFP_KERNEL | __GFP_ZERO);
	return (void *)*user;
}

static void svm_key_release(void *context, void *page, unsigned long user)
{
	free_page((unsigned long)page);
}

static unsigned long svm_key_user_target(void *context, unsigned long va,
					 unsigned long backing)
{
	struct svm_key_slot *slot = context;

	return slot->identity_alias ? backing : va - SVM_KEY_BASE + SVM_KEY_ALIAS_BASE;
}

static const struct svm_pagetable_ops svm_key_ops = {
	.allocate = svm_key_allocate,
	.release = svm_key_release,
	.user_target = svm_key_user_target,
	.bootstrap_flags = VM_SVM_NATIVE_ALIAS,
	.private_cow = true,
	.source_history = true,
};

static void svm_key_fixture_free(void *data)
{
	struct svm_key_fixture *fixture = data;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(fixture->slot); i++) {
		struct svm_key_slot *slot = &fixture->slot[i];

		if (slot->inserted) {
			VMA_ITERATOR(vmi, slot->mm, SVM_KEY_BASE);

			mmap_write_lock(slot->mm);
			mas_erase(&vmi.mas);
			slot->mm->map_count--;
			slot->mm->total_vm--;
			mmap_write_unlock(slot->mm);
		}
		if (slot->vma)
			vm_area_free(slot->vma);
		kfree(slot->region);
		if (slot->pt)
			svm_pagetable_destroy(slot->pt);
		if (slot->mm) {
			/* Restore the architecture-owned table before its mm exit hook. */
			slot->mm->svm_pagetable = slot->original_pt;
			slot->mm->svm_runtime_ready = false;
			mmput(slot->mm);
		}
		if (slot->backing)
			free_page(slot->backing);
	}
	if (fixture->source)
		free_page(fixture->source);
}

static int svm_key_add_history(struct svm_key_slot *slot, unsigned long source)
{
	struct svm_allocator *allocator;
	struct svm_history *view, *history;
	int ret;

	ret = svm_allocator_create(&svm_allocator_default_limits, &allocator);
	if (ret)
		return ret;
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &history);
	svm_history_put(view);
	if (ret)
		goto free_allocator;
	ret = svm_history_add(history, source, SVM_KEY_BASE, PAGE_SIZE, GFP_KERNEL);
	if (!ret)
		ret = svm_allocator_history_replace(allocator, history);
	if (ret) {
		svm_history_put(history);
		goto free_allocator;
	}
	mmap_write_lock(slot->mm);
	ret = svm_pagetable_install_allocator(slot->pt, allocator);
	mmap_write_unlock(slot->mm);
	if (!ret)
		return 0;
free_allocator:
	svm_allocator_destroy(allocator);
	return ret;
}

static struct svm_key_fixture *svm_key_fixture(struct kunit *test)
{
	struct svm_key_fixture *fixture;
	unsigned int i;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return NULL;
	}
	fixture = kunit_kzalloc(test, sizeof(*fixture), GFP_KERNEL);
	if (!fixture)
		return NULL;
	if (kunit_add_action_or_reset(test, svm_key_fixture_free, fixture))
		return NULL;
	fixture->source = __get_free_page(GFP_KERNEL);
	if (!fixture->source)
		return NULL;
	memset((void *)fixture->source, 0xa5, PAGE_SIZE);
	for (i = 0; i < ARRAY_SIZE(fixture->slot); i++) {
		struct svm_key_slot *slot = &fixture->slot[i];
		struct vm_area_struct *vma;
		int ret;

		slot->mm = mm_alloc();
		if (!slot->mm)
			return NULL;
		slot->original_pt = slot->mm->svm_pagetable;
		ret = svm_pagetable_create(&svm_key_ops, slot, SVM_KEY_BASE, &slot->pt);
		if (ret)
			return NULL;
		slot->mm->svm_pagetable = slot->pt;
		slot->mm->svm_runtime_ready = true;
		slot->backing = __get_free_page(GFP_KERNEL | __GFP_ZERO);
		slot->region = kzalloc_obj(*slot->region, GFP_KERNEL);
		slot->vma = vm_area_alloc(slot->mm);
		if (!slot->backing || !slot->region || !slot->vma)
			return NULL;
		vma = slot->vma;
		vma->vm_start = SVM_KEY_BASE;
		vma->vm_end = SVM_KEY_BASE + PAGE_SIZE;
		vm_flags_init(vma, VM_READ | VM_WRITE | VM_MAYREAD | VM_MAYWRITE |
			      VM_MAPPED_COPY);
		vma->vm_region = slot->region;
		vma->vm_pgoff = slot->backing >> PAGE_SHIFT;
		slot->region->vm_pgoff = vma->vm_pgoff;
		slot->region->vm_start = slot->backing;
		slot->region->vm_end = slot->backing + PAGE_SIZE;
		slot->region->vm_top = slot->region->vm_end;
		slot->region->vm_usage = 1;
		mmap_write_lock(slot->mm);
		{
			MA_STATE(mas, &slot->mm->mm_mt, vma->vm_start, vma->vm_end - 1);

			ret = mas_store_gfp(&mas, vma, GFP_KERNEL);
			mas_destroy(&mas);
		}
		if (!ret) {
			slot->inserted = true;
			slot->mm->map_count++;
			slot->mm->total_vm++;
			ret = svm_pagetable_map(slot->pt, SVM_KEY_BASE, slot->backing);
		}
		mmap_write_unlock(slot->mm);
		if (ret || svm_key_add_history(slot, fixture->source))
			return NULL;
	}
	return fixture;
}

static int svm_key_get(struct svm_key_slot *slot, unsigned long address,
		       unsigned int flags, enum futex_access access,
		       union futex_key *key)
{
	int ret;

	kthread_use_mm(slot->mm);
	ret = get_futex_key((u32 __user *)address, flags, key, access);
	kthread_unuse_mm(slot->mm);
	return ret;
}

static void svm_futex_common_private_test(struct kunit *test)
{
	struct svm_key_fixture *fixture = svm_key_fixture(test);
	union futex_key inherited[2], canonical[2], alias, shared[2], cow;
	unsigned int i;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	for (i = 0; i < ARRAY_SIZE(fixture->slot); i++) {
		struct svm_key_slot *slot = &fixture->slot[i];

		KUNIT_EXPECT_TRUE(test, futex_svm_mm(slot->mm));
		ret = svm_key_get(slot, fixture->source + 64, FLAGS_SIZE_32,
				  FUTEX_READ, &inherited[i]);
		KUNIT_ASSERT_EQ(test, ret, 0);
		ret = svm_key_get(slot, SVM_KEY_BASE + 64, FLAGS_SIZE_32,
				  FUTEX_READ, &canonical[i]);
		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_EXPECT_TRUE(test, futex_match(&inherited[i], &canonical[i]));
		KUNIT_EXPECT_PTR_EQ(test, canonical[i].private.mm, slot->mm);
		ret = svm_key_get(slot, SVM_KEY_ALIAS_BASE + 64, FLAGS_SIZE_32,
				  FUTEX_READ, &alias);
		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_EXPECT_TRUE(test, futex_match(&alias, &canonical[i]));
		ret = svm_key_get(slot, fixture->source + 64, FLAGS_SIZE_32 | FLAGS_SHARED,
				  FUTEX_WRITE, &shared[i]);
		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_EXPECT_NE(test, shared[i].private.mm_seq, 0ULL);
		mmap_write_lock(slot->mm);
		ret = svm_pagetable_set_cow(slot->pt, SVM_KEY_BASE, PAGE_SIZE, true);
		mmap_write_unlock(slot->mm);
		KUNIT_ASSERT_EQ(test, ret, 0);
		ret = svm_key_get(slot, fixture->source + 64, FLAGS_SIZE_32 | FLAGS_SHARED,
				  FUTEX_WRITE, &cow);
		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_EXPECT_TRUE(test, futex_match(&shared[i], &cow));
		KUNIT_EXPECT_TRUE(test, svm_pagetable_cow(slot->pt, SVM_KEY_BASE));
		ret = svm_key_get(slot, SVM_KEY_BASE + 64, FLAGS_SIZE_32, FUTEX_WRITE, &cow);
		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_EXPECT_TRUE(test, futex_match(&canonical[i], &cow));
	}
	KUNIT_EXPECT_FALSE(test, futex_match(&canonical[0], &canonical[1]));
	KUNIT_EXPECT_FALSE(test, futex_match(&shared[0], &shared[1]));
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)fixture->source, 0xa5, PAGE_SIZE), NULL);
}

static void svm_futex_common_single_history_test(struct kunit *test)
{
	struct svm_key_fixture *fixture = svm_key_fixture(test);
	struct svm_allocator *allocator;
	struct svm_history *view, *draft;
	struct svm_key_slot *slot;
	union futex_key key;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	slot = &fixture->slot[0];
	allocator = svm_pagetable_allocator(slot->pt);
	mmap_write_lock(slot->mm);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (!ret) {
		/* A canonical numeric value also has an unrelated opaque identity. */
		ret = svm_history_add(draft, SVM_KEY_BASE, SVM_KEY_BASE + PAGE_SIZE,
				      PAGE_SIZE, GFP_KERNEL);
		if (!ret)
			ret = svm_allocator_history_replace(allocator, draft);
		if (ret)
			svm_history_put(draft);
	}
	mmap_write_unlock(slot->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	/* Resolve the original source once, without interpreting its result again. */
	ret = svm_key_get(slot, fixture->source + 64, FLAGS_SIZE_32, FUTEX_READ, &key);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_PTR_EQ(test, key.private.mm, slot->mm);
	KUNIT_EXPECT_EQ(test, key.private.address, (unsigned long)SVM_KEY_BASE);
	KUNIT_EXPECT_EQ(test, key.both.offset, 64U);
}

static void svm_futex_common_shared_test(struct kunit *test)
{
	struct svm_key_fixture *fixture = svm_key_fixture(test);
	union futex_key shared[2], private[2];
	unsigned int i;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	for (i = 0; i < ARRAY_SIZE(fixture->slot); i++) {
		struct svm_key_slot *slot = &fixture->slot[i];
		unsigned long backing = fixture->slot[0].backing;

		mmap_write_lock(slot->mm);
		vm_flags_set(slot->vma, VM_SHARED);
		slot->vma->vm_pgoff = backing >> PAGE_SHIFT;
		slot->region->vm_pgoff = slot->vma->vm_pgoff;
		slot->region->vm_start = backing;
		slot->region->vm_end = backing + PAGE_SIZE;
		slot->region->vm_top = slot->region->vm_end;
		ret = svm_pagetable_replace_range(slot->pt, SVM_KEY_BASE, backing,
						  PAGE_SIZE, PAGE_SIZE);
		mmap_write_unlock(slot->mm);
		KUNIT_ASSERT_EQ(test, ret, 0);
		ret = svm_key_get(slot, fixture->source + 64, FLAGS_SIZE_32 | FLAGS_SHARED,
				  FUTEX_WRITE, &shared[i]);
		KUNIT_ASSERT_EQ(test, ret, 0);
		ret = svm_key_get(slot, SVM_KEY_BASE + 64, FLAGS_SIZE_32,
				  FUTEX_READ, &private[i]);
		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_EXPECT_EQ(test, shared[i].private.mm_seq, 0ULL);
		KUNIT_EXPECT_EQ(test, shared[i].private.address, backing & PAGE_MASK);
	}
	KUNIT_EXPECT_TRUE(test, futex_match(&shared[0], &shared[1]));
	KUNIT_EXPECT_FALSE(test, futex_match(&private[0], &private[1]));
}

static void svm_futex_common_refusal_test(struct kunit *test)
{
	struct svm_key_fixture *fixture = svm_key_fixture(test);
	struct svm_key_slot *slot;
	struct svm_history *draft;
	union futex_key key, native;
	unsigned int flags;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	slot = &fixture->slot[0];
	/* Kernel backing is not this backend's distinct exposed user alias. */
	ret = svm_key_get(slot, slot->backing + 64, FLAGS_SIZE_32, FUTEX_READ, &key);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	/* Even user_reverse_lookup of an identity leaf grants no raw PA access. */
	mmap_write_lock(slot->mm);
	slot->identity_alias = true;
	ret = svm_pagetable_replace_range(slot->pt, SVM_KEY_BASE, slot->backing,
					  PAGE_SIZE, PAGE_SIZE);
	mmap_write_unlock(slot->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = svm_key_get(slot, slot->backing + 64, FLAGS_SIZE_32, FUTEX_READ, &key);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	mmap_write_lock(slot->mm);
	vm_flags_set(slot->vma, VM_SVM_NATIVE_ALIAS);
	mmap_write_unlock(slot->mm);
	ret = svm_key_get(slot, slot->backing + 64, FLAGS_SIZE_32, FUTEX_READ, &key);
	KUNIT_EXPECT_EQ(test, ret, 0);
	mmap_write_lock(slot->mm);
	vm_flags_clear(slot->vma, VM_SVM_NATIVE_ALIAS | VM_WRITE);
	mmap_write_unlock(slot->mm);
	ret = svm_key_get(slot, fixture->source + 64, FLAGS_SIZE_32, FUTEX_WRITE, &key);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	ret = svm_key_get(slot, fixture->source + 64, FLAGS_SIZE_32, FUTEX_READ, &key);
	KUNIT_EXPECT_EQ(test, ret, 0);
	ret = svm_key_get(slot, fixture->source + 65, FLAGS_SIZE_32, FUTEX_READ, &key);
	KUNIT_EXPECT_EQ(test, ret, -EINVAL);
	mmap_write_lock(slot->mm);
	ret = svm_history_prepare_retire(slot->mm, SVM_KEY_BASE,
					 SVM_KEY_BASE + PAGE_SIZE, &draft);
	if (!ret)
		svm_history_commit(slot->mm, draft);
	mmap_write_unlock(slot->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	/* Retirement shadows even a currently valid native leaf. */
	mmap_write_lock(slot->mm);
	vm_flags_set(slot->vma, VM_SVM_NATIVE_ALIAS);
	slot->vma->vm_pgoff = fixture->source >> PAGE_SHIFT;
	slot->region->vm_pgoff = slot->vma->vm_pgoff;
	slot->region->vm_start = fixture->source;
	slot->region->vm_end = fixture->source + PAGE_SIZE;
	slot->region->vm_top = slot->region->vm_end;
	ret = svm_pagetable_replace_range(slot->pt, SVM_KEY_BASE, fixture->source,
					  PAGE_SIZE, PAGE_SIZE);
	mmap_write_unlock(slot->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = svm_key_get(slot, SVM_KEY_BASE + 64, FLAGS_SIZE_32, FUTEX_READ, &key);
	KUNIT_EXPECT_EQ(test, ret, 0);
	ret = svm_key_get(slot, fixture->source + 64, FLAGS_SIZE_32, FUTEX_READ, &key);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	kthread_use_mm(slot->mm);
	flags = futex_to_flags(FUTEX_WAIT);
	kthread_unuse_mm(slot->mm);
	KUNIT_EXPECT_EQ(test, flags & FLAGS_SHARED, FLAGS_SHARED);
	/* A native NOMMU mm keeps physical NULL-mm keys despite compiled-in SVM. */
	slot->mm->svm_runtime_ready = false;
	KUNIT_EXPECT_FALSE(test, futex_svm_mm(slot->mm));
	kthread_use_mm(slot->mm);
	flags = futex_to_flags(FUTEX_WAIT);
	kthread_unuse_mm(slot->mm);
	KUNIT_EXPECT_EQ(test, flags & FLAGS_SHARED, 0U);
	ret = svm_key_get(slot, fixture->source + 64, FLAGS_SIZE_32 | FLAGS_SHARED,
			  FUTEX_READ, &native);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_PTR_EQ(test, native.private.mm, NULL);
	KUNIT_EXPECT_EQ(test, native.private.address, fixture->source & PAGE_MASK);
	slot->mm->svm_runtime_ready = true;
	KUNIT_EXPECT_FALSE(test, futex_svm_mm(NULL));
	KUNIT_EXPECT_EQ(test, futex_to_flags(FUTEX_WAIT) & FLAGS_SHARED, 0U);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)fixture->source, 0xa5, PAGE_SIZE), NULL);
}

static void svm_futex_common_prepare_write_test(struct kunit *test)
{
	struct svm_key_fixture *fixture = svm_key_fixture(test);
	struct svm_key_slot *slot;
	struct svm_history *draft;
	union futex_key before, after;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	slot = &fixture->slot[0];
	WRITE_ONCE(*(u32 *)(slot->backing + 64), 0x12345678);
	ret = svm_key_get(slot, fixture->source + 64, FLAGS_SIZE_32,
			  FUTEX_WRITE, &before);
	KUNIT_ASSERT_EQ(test, ret, 0);
	kthread_use_mm(slot->mm);
	ret = fault_in_user_writeable((u32 __user *)(fixture->source + 64));
	kthread_unuse_mm(slot->mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, *(u32 *)(slot->backing + 64), 0x12345678U);
	/* An exclusive region can discard its COW marker without copying bytes. */
	mmap_write_lock(slot->mm);
	ret = svm_pagetable_set_cow(slot->pt, SVM_KEY_BASE, PAGE_SIZE, true);
	mmap_write_unlock(slot->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	kthread_use_mm(slot->mm);
	ret = fault_in_user_writeable((u32 __user *)(SVM_KEY_BASE + 64));
	kthread_unuse_mm(slot->mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_FALSE(test, svm_pagetable_cow(slot->pt, SVM_KEY_BASE));
	KUNIT_EXPECT_EQ(test, *(u32 *)(slot->backing + 64), 0x12345678U);
	ret = svm_key_get(slot, fixture->source + 64, FLAGS_SIZE_32,
			  FUTEX_WRITE, &after);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_TRUE(test, futex_match(&before, &after));
	mmap_write_lock(slot->mm);
	vm_flags_clear(slot->vma, VM_WRITE);
	mmap_write_unlock(slot->mm);
	kthread_use_mm(slot->mm);
	ret = fault_in_user_writeable((u32 __user *)(fixture->source + 64));
	kthread_unuse_mm(slot->mm);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	mmap_write_lock(slot->mm);
	vm_flags_set(slot->vma, VM_WRITE);
	ret = svm_history_prepare_retire(slot->mm, SVM_KEY_BASE,
					 SVM_KEY_BASE + PAGE_SIZE, &draft);
	if (!ret)
		svm_history_commit(slot->mm, draft);
	mmap_write_unlock(slot->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	kthread_use_mm(slot->mm);
	ret = fault_in_user_writeable((u32 __user *)(fixture->source + 64));
	kthread_unuse_mm(slot->mm);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	KUNIT_EXPECT_EQ(test, fault_in_user_writeable((u32 __user *)fixture->source), -EFAULT);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)fixture->source, 0xa5, PAGE_SIZE), NULL);
}

static struct kunit_case svm_futex_key_cases[] = {
	KUNIT_CASE(svm_futex_common_private_test),
	KUNIT_CASE(svm_futex_common_single_history_test),
	KUNIT_CASE(svm_futex_common_shared_test),
	KUNIT_CASE(svm_futex_common_refusal_test),
	KUNIT_CASE(svm_futex_common_prepare_write_test),
	{}
};

static struct kunit_suite svm_futex_key_suite = {
	.name = "svm_futex_key",
	.test_cases = svm_futex_key_cases,
};

kunit_test_suite(svm_futex_key_suite);
#endif /* NOMMU SVM */
MODULE_LICENSE("GPL");
