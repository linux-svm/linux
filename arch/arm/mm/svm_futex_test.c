// SPDX-License-Identifier: GPL-2.0-only
/* SVM futex identities and atomics against real owned child mappings. */
#include <kunit/test.h>
#include <linux/kthread.h>
#include <linux/mm.h>
#include <linux/mman.h>
#include <linux/mmap_lock.h>
#include <linux/sched/mm.h>
#include <linux/svm_allocator.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_pin.h>
#include <linux/syscalls.h>
#include <asm/svm_futex.h>
#include <asm/svm_table.h>

#ifdef CONFIG_FUTEX
#include "../../../kernel/futex/futex.h"

struct arm_svm_futex_fixture {
	struct mm_struct *mm[2];
	unsigned long source[2];
	unsigned long va[2];
	unsigned long pa[2];
};

static void arm_svm_futex_mmput(void *data)
{
	mmput(data);
}

static int arm_svm_futex_history(struct mm_struct *mm, unsigned long source,
				 unsigned long va, bool retire)
{
	struct svm_allocator *allocator = svm_pagetable_allocator(mm->svm_pagetable);
	struct svm_history *view, *draft;
	int ret;

	mmap_write_lock(mm);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (!ret) {
		ret = retire ? svm_history_retire(draft, va, sizeof(u32), GFP_KERNEL) :
			svm_history_add(draft, source, va, PAGE_SIZE, GFP_KERNEL);
		if (!ret)
			ret = svm_allocator_history_replace(allocator, draft);
		if (ret)
			svm_history_put(draft);
	}
	mmap_write_unlock(mm);
	return ret;
}

static struct arm_svm_futex_fixture *arm_svm_futex_fixture(struct kunit *test)
{
	struct arm_svm_futex_fixture *fixture;
	struct vm_area_struct *vma;
	struct mm_struct *mm;
	unsigned int i;
	int ret;

	if (current->mm)
		kunit_skip(test, "requires a kernel thread without an mm");
	fixture = kunit_kzalloc(test, sizeof(*fixture), GFP_KERNEL);
	if (!fixture)
		return NULL;
	for (i = 0; i < 2; i++) {
		fixture->source[i] = (unsigned long)kunit_kmalloc(test, PAGE_SIZE, GFP_KERNEL);
		if (!fixture->source[i])
			return NULL;
		memset((void *)fixture->source[i], 0xa5, PAGE_SIZE);
		mm = mm_alloc();
		if (!mm)
			return NULL;
		if (kunit_add_action_or_reset(test, arm_svm_futex_mmput, mm))
			return NULL;
		fixture->mm[i] = mm;
		mm->svm_abi_era = 2;
		mm->svm_tcb_size = 48;
		if (arm_svm_prepare_exec(mm))
			return NULL;
		kthread_use_mm(mm);
		fixture->pa[i] = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
					 MAP_PRIVATE | MAP_ANONYMOUS, 0);
		kthread_unuse_mm(mm);
		if (IS_ERR_VALUE(fixture->pa[i]))
			return NULL;
		mmap_write_lock(mm);
		ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, fixture->pa[i],
						   PAGE_SIZE, &fixture->va[i]);
		if (!ret) {
			vma = vma_lookup(mm, fixture->va[i]);
			vm_flags_clear(vma, VM_ARM_SVM_NATIVE_ALIAS);
		}
		mmap_write_unlock(mm);
		if (ret)
			return NULL;
		if (arm_svm_futex_history(mm, fixture->source[i], fixture->va[i], false))
			return NULL;
		*(u32 *)(fixture->pa[i] + 64) = 17;
	}
	return fixture;
}

static int arm_svm_futex_cmp(struct mm_struct *mm, unsigned long address,
			     u32 old, u32 new, u32 *observed)
{
	int ret;

	kthread_use_mm(mm);
	pagefault_disable();
	ret = futex_atomic_cmpxchg_inatomic(observed, (u32 __user *)address, old, new);
	pagefault_enable();
	kthread_unuse_mm(mm);
	return ret;
}

static int arm_svm_futex_op(struct mm_struct *mm, unsigned long address,
			    int op, int argument, int *observed)
{
	int ret;

	kthread_use_mm(mm);
	pagefault_disable();
	ret = arch_futex_atomic_op_inuser(op, argument, observed, (u32 __user *)address);
	pagefault_enable();
	kthread_unuse_mm(mm);
	return ret;
}

static int arm_svm_futex_key(struct mm_struct *mm, unsigned long address,
			     unsigned int flags, enum futex_access access,
			     union futex_key *key)
{
	int ret;

	kthread_use_mm(mm);
	ret = get_futex_key((u32 __user *)address, flags, key, access);
	kthread_unuse_mm(mm);
	return ret;
}

static void arm_svm_futex_atomic_test(struct kunit *test)
{
	struct arm_svm_futex_fixture *fixture = arm_svm_futex_fixture(test);
	static const struct { int op, argument; u32 expected; } operations[] = {
		{ FUTEX_OP_SET, -1, U32_MAX },
		{ FUTEX_OP_ADD, 1, 0 },
		{ FUTEX_OP_OR, 0x35, 0x35 },
		{ FUTEX_OP_ANDN, 0x30, 5 },
		{ FUTEX_OP_XOR, 7, 2 },
	};
	u32 observed, previous = 99;
	int old, ret;
	unsigned int i;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	observed = 0;
	ret = arm_svm_futex_cmp(fixture->mm[0], fixture->source[0] + 64, 17, 99, &observed);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, observed, 17U);
	KUNIT_EXPECT_EQ(test, *(u32 *)(fixture->pa[0] + 64), 99U);
	ret = arm_svm_futex_cmp(fixture->mm[0], fixture->va[0] + 64, 17, 101, &observed);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, observed, 99U);
	KUNIT_EXPECT_EQ(test, *(u32 *)(fixture->pa[0] + 64), 99U);
	for (i = 0; i < ARRAY_SIZE(operations); i++) {
		ret = arm_svm_futex_op(fixture->mm[0], fixture->source[0] + 64,
				       operations[i].op, operations[i].argument, &old);
		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_EXPECT_EQ(test, (u32)old, previous);
		KUNIT_EXPECT_EQ(test, *(u32 *)(fixture->pa[0] + 64), operations[i].expected);
		previous = operations[i].expected;
	}
	ret = arm_svm_futex_op(fixture->mm[0], fixture->va[0] + 64, 99, 0, &old);
	KUNIT_EXPECT_EQ(test, ret, -ENOSYS);
	KUNIT_EXPECT_EQ(test, *(u32 *)(fixture->pa[0] + 64), 2U);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)fixture->source[0], 0xa5, PAGE_SIZE), NULL);
	KUNIT_EXPECT_EQ(test, *(u32 *)(fixture->pa[1] + 64), 17U);
}

static void arm_svm_futex_refusal_test(struct kunit *test)
{
	struct arm_svm_futex_fixture *fixture = arm_svm_futex_fixture(test);
	struct mm_struct *mm;
	struct svm_pin_out pin;
	union futex_key key = FUTEX_KEY_INIT;
	u32 observed = 0x1234;
	int ret, op_ret, old = 0x1234;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	mm = fixture->mm[0];
	ret = arm_svm_futex_cmp(mm, fixture->source[0] + 65, 17, 99, &observed);
	KUNIT_EXPECT_EQ(test, ret, -EINVAL);
	ret = arm_svm_futex_cmp(mm, fixture->pa[0] + 64, 17, 99, &observed);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT); /* No native alias and no live pin. */
	mmap_write_lock(mm);
	ret = arm_svm_futex_cmp(mm, fixture->source[0] + 64, 17, 99, &observed);
	mmap_write_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	down_write(&nommu_region_sem);
	ret = arm_svm_futex_cmp(mm, fixture->source[0] + 64, 17, 99, &observed);
	op_ret = arm_svm_futex_op(mm, fixture->source[0] + 64, FUTEX_OP_ADD, 1, &old);
	up_write(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	KUNIT_EXPECT_EQ(test, op_ret, -EFAULT);
	KUNIT_EXPECT_EQ(test, observed, 0x1234U);
	KUNIT_EXPECT_EQ(test, old, 0x1234);
	KUNIT_EXPECT_EQ(test, *(u32 *)(fixture->pa[0] + 64), 17U);
	/* Once bucket/region locks are dropped, prepare and retry without a write. */
	kthread_use_mm(mm);
	ret = fault_in_user_writeable((u32 __user *)(fixture->source[0] + 64));
	kthread_unuse_mm(mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	ret = arm_svm_futex_cmp(mm, fixture->source[0] + 64, 17, 17, &observed);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, observed, 17U);

	mmap_write_lock(mm);
	ret = svm_pin_span(mm, fixture->va[0], PAGE_SIZE, &pin);
	mmap_write_unlock(mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = arm_svm_futex_cmp(mm, pin.pa + 64, 17, 23, &observed);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, observed, 17U);
	mmap_write_lock(mm);
	ret = svm_unpin_span(mm, pin.token);
	mmap_write_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	ret = arm_svm_futex_cmp(mm, fixture->pa[0] + 64, 23, 99, &observed);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	ret = arm_svm_futex_history(mm, 0, fixture->va[0] + 128, true);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = arm_svm_futex_cmp(mm, fixture->source[0] + 128, 0, 99, &observed);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	ret = arm_svm_futex_key(mm, fixture->source[0] + 128, FLAGS_SIZE_32,
				FUTEX_READ, &key);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	mm->svm_runtime_ready = true;
	kthread_use_mm(mm);
	ret = sys_mprotect(fixture->va[0], PAGE_SIZE, PROT_READ);
	kthread_unuse_mm(mm);
	mm->svm_runtime_ready = false;
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = arm_svm_futex_cmp(mm, fixture->source[0] + 64, 23, 99, &observed);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	ret = arm_svm_futex_op(mm, fixture->source[0] + 64, FUTEX_OP_SET, 99, &old);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	ret = arm_svm_futex_key(mm, fixture->source[0] + 64, FLAGS_SIZE_32,
				FUTEX_READ, &key);
	KUNIT_EXPECT_EQ(test, ret, 0);
	ret = arm_svm_futex_key(mm, fixture->source[0] + 64, FLAGS_SIZE_32,
				FUTEX_WRITE, &key);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	KUNIT_EXPECT_EQ(test, *(u32 *)(fixture->pa[0] + 64), 23U);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)fixture->source[0], 0xa5, PAGE_SIZE), NULL);
}

static void arm_svm_futex_private_key_test(struct kunit *test)
{
	struct arm_svm_futex_fixture *fixture = arm_svm_futex_fixture(test);
	union futex_key old[2], canonical[2], shared[2], shared_va, native, native_shared;
	unsigned int i, shared_flags, private_flags, flags2;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	KUNIT_ASSERT_EQ(test, fixture->va[0], fixture->va[1]);
	kthread_use_mm(fixture->mm[0]);
	shared_flags = futex_to_flags(FUTEX_WAIT | FUTEX_CLOCK_REALTIME);
	private_flags = futex_to_flags(FUTEX_WAIT | FUTEX_PRIVATE_FLAG | FUTEX_CLOCK_REALTIME);
	flags2 = futex2_to_flags(FUTEX2_SIZE_U32 | FUTEX2_NUMA);
	kthread_unuse_mm(fixture->mm[0]);
	KUNIT_EXPECT_EQ(test, shared_flags, FLAGS_SIZE_32 | FLAGS_SHARED | FLAGS_CLOCKRT);
	KUNIT_EXPECT_EQ(test, private_flags, FLAGS_SIZE_32 | FLAGS_CLOCKRT);
	KUNIT_EXPECT_EQ(test, flags2, FLAGS_SIZE_32 | FLAGS_SHARED | FLAGS_NUMA);
	for (i = 0; i < 2; i++) {
		old[i] = FUTEX_KEY_INIT;
		canonical[i] = FUTEX_KEY_INIT;
		shared[i] = FUTEX_KEY_INIT;
		ret = arm_svm_futex_key(fixture->mm[i], fixture->source[i] + 64,
					FLAGS_SIZE_32, FUTEX_READ, &old[i]);
		KUNIT_ASSERT_EQ(test, ret, 0);
		ret = arm_svm_futex_key(fixture->mm[i], fixture->va[i] + 64,
					FLAGS_SIZE_32, FUTEX_READ, &canonical[i]);
		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_EXPECT_TRUE(test, futex_match(&old[i], &canonical[i]));
		KUNIT_EXPECT_PTR_EQ(test, canonical[i].private.mm, fixture->mm[i]);
		ret = arm_svm_futex_key(fixture->mm[i], fixture->source[i] + 64,
					FLAGS_SIZE_32 | FLAGS_SHARED, FUTEX_READ, &shared[i]);
		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_EXPECT_TRUE(test, shared[i].both.offset & FUT_OFF_MMSHARED);
		KUNIT_EXPECT_NE(test, shared[i].private.mm_seq, 0ULL);
		shared_va = FUTEX_KEY_INIT;
		ret = arm_svm_futex_key(fixture->mm[i], fixture->va[i] + 64,
					FLAGS_SIZE_32 | FLAGS_SHARED, FUTEX_READ, &shared_va);
		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_EXPECT_TRUE(test, futex_match(&shared[i], &shared_va));
	}
	KUNIT_EXPECT_FALSE(test, futex_match(&old[0], &old[1]));
	KUNIT_EXPECT_FALSE(test, futex_match(&shared[0], &shared[1]));
	KUNIT_EXPECT_EQ(test, futex_to_flags(FUTEX_WAIT) & FLAGS_SHARED, 0U);
	KUNIT_EXPECT_EQ(test, futex2_to_flags(FUTEX2_SIZE_U32) & FLAGS_SHARED, 0U);
	/* Ordinary NOMMU retains a NULL-mm physical key for either requested mode. */
	native = FUTEX_KEY_INIT;
	native_shared = FUTEX_KEY_INIT;
	ret = get_futex_key((u32 __user *)(fixture->source[0] + 64), FLAGS_SIZE_32,
			    &native, FUTEX_READ);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = get_futex_key((u32 __user *)(fixture->source[0] + 64),
			    FLAGS_SIZE_32 | FLAGS_SHARED, &native_shared, FUTEX_READ);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_TRUE(test, futex_match(&native, &native_shared));
	KUNIT_EXPECT_PTR_EQ(test, native.private.mm, NULL);
}

static int arm_svm_futex_share(struct arm_svm_futex_fixture *fixture,
			       unsigned long *first_va, unsigned long *second_va,
			       unsigned long *physical)
{
	MA_STATE(mas, &fixture->mm[1]->mm_mt, 0, 0);

	struct mm_struct *first = fixture->mm[0], *second = fixture->mm[1];
	struct vm_area_struct *source, *copy;
	unsigned long pa;
	int ret;

	kthread_use_mm(first);
	pa = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_SHARED | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(first);
	if (IS_ERR_VALUE(pa))
		return (long)pa;
	mmap_write_lock(first);
	mmap_write_lock_nested(second, SINGLE_DEPTH_NESTING);
	ret = svm_pagetable_reverse_lookup(first->svm_pagetable, pa, PAGE_SIZE, first_va);
	if (ret)
		goto out;
	source = vma_lookup(first, *first_va);
	copy = vm_area_dup(source);
	if (!copy) {
		ret = -ENOMEM;
		goto out;
	}
	copy->vm_mm = second;
	copy->vm_start = fixture->va[1] + 8 * PAGE_SIZE;
	copy->vm_end = copy->vm_start + PAGE_SIZE;
	mas_set_range(&mas, copy->vm_start, copy->vm_end - 1);
	ret = mas_preallocate(&mas, copy, GFP_KERNEL);
	if (ret) {
		mas_destroy(&mas);
		goto free_vma;
	}
	ret = svm_vma_fork_map(copy);
	if (ret) {
		mas_destroy(&mas);
		goto free_vma;
	}
	down_write(&nommu_region_sem);
	copy->vm_region->vm_usage++;
	up_write(&nommu_region_sem);
	second->map_count++;
	second->total_vm++;
	mas_store_prealloc(&mas, copy);
	mas_destroy(&mas);
	*second_va = copy->vm_start;
	*physical = pa;
	goto out;

free_vma:
	vm_area_free(copy);
out:
	mmap_write_unlock(second);
	mmap_write_unlock(first);
	return ret;
}

static void arm_svm_futex_shared_key_test(struct kunit *test)
{
	struct arm_svm_futex_fixture *fixture = arm_svm_futex_fixture(test);
	union futex_key shared[2], private[2];
	unsigned long va[2], physical;
	unsigned int i;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	ret = arm_svm_futex_share(fixture, &va[0], &va[1], &physical);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NE(test, va[0], va[1]);
	for (i = 0; i < 2; i++) {
		shared[i] = FUTEX_KEY_INIT;
		private[i] = FUTEX_KEY_INIT;
		ret = arm_svm_futex_key(fixture->mm[i], va[i] + 64,
					FLAGS_SIZE_32 | FLAGS_SHARED, FUTEX_READ, &shared[i]);
		KUNIT_ASSERT_EQ(test, ret, 0);
		ret = arm_svm_futex_key(fixture->mm[i], va[i] + 64,
					FLAGS_SIZE_32, FUTEX_READ, &private[i]);
		KUNIT_ASSERT_EQ(test, ret, 0);
	}
	KUNIT_EXPECT_TRUE(test, futex_match(&shared[0], &shared[1]));
	KUNIT_EXPECT_FALSE(test, futex_match(&private[0], &private[1]));
	KUNIT_EXPECT_EQ(test, shared[0].private.mm_seq, 0ULL);
	KUNIT_EXPECT_EQ(test, shared[0].private.address, physical & PAGE_MASK);
}

static struct kunit_case arm_svm_futex_cases[] = {
	KUNIT_CASE(arm_svm_futex_atomic_test),
	KUNIT_CASE(arm_svm_futex_refusal_test),
	KUNIT_CASE(arm_svm_futex_private_key_test),
	KUNIT_CASE(arm_svm_futex_shared_key_test),
	{}
};

static struct kunit_suite arm_svm_futex_suite = {
	.name = "arm_svm_futex",
	.test_cases = arm_svm_futex_cases,
};

kunit_test_suite(arm_svm_futex_suite);
#endif /* CONFIG_FUTEX */

MODULE_LICENSE("GPL");
