// SPDX-License-Identifier: GPL-2.0-only
/* Real UML common-MM fork and writer paths; no ARM readiness is enabled. */
#include <kunit/test.h>
#include <linux/completion.h>
#include <linux/kthread.h>
#include <linux/mman.h>
#include <linux/sched/mm.h>
#include <linux/slab.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_prctl.h>
#include <linux/svm_share.h>
#include <linux/syscalls.h>
#include <linux/uaccess.h>
#include <asm/svm_table.h>
#include <nommu-svm.h>
#include "../../../mm/internal.h"
#include "svm_region_cow_test.h"
#ifdef CONFIG_FUTEX
#include "../../../kernel/futex/futex.h"
#endif

static struct mm_struct *share_mm(void)
{
	struct mm_struct *mm = mm_alloc();

	if (mm) {
		mm->svm_runtime_ready = true;
		mm->svm_abi_era = 2;
	}
	return mm;
}

static unsigned long share_map(struct mm_struct *mm, unsigned int pages)
{
	unsigned long va;

	kthread_use_mm(mm);
	va = vm_mmap(NULL, 0, pages * PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(mm);
	return va;
}

static unsigned long share_backing(struct mm_struct *mm, unsigned long va)
{
	unsigned long backing = 0;

	if (svm_pagetable_lookup(mm->svm_pagetable, va, &backing))
		return 0;
	return backing;
}

static int share_call(struct mm_struct *mm, unsigned long start, unsigned long end)
{
	int ret;

	kthread_use_mm(mm);
	ret = arch_svm_prctl(PR_SVM_SHARE_REGION, start, end, 0, 0);
	kthread_unuse_mm(mm);
	return ret;
}

static void uml_svm_share_visibility_test(struct kunit *test)
{
	struct mm_struct *parent, *child = NULL, *third = NULL;
	struct vm_area_struct *vma;
	unsigned long va, canary, backing, private_backing;
	u32 value = 0x11223344, replacement = 0xaabbccdd;
	int ret;
#ifdef CONFIG_FUTEX
	union futex_key parent_key = FUTEX_KEY_INIT, child_key = FUTEX_KEY_INIT;
	u32 observed;
	u32 __user *futex_word;
#endif

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	parent = share_mm();
	KUNIT_ASSERT_NOT_NULL(test, parent);
	child = share_mm();
	third = share_mm();
	if (!child || !third) {
		KUNIT_FAIL(test, "child allocation");
		goto out;
	}
	va = share_map(parent, 1);
	canary = share_map(parent, 1);
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(va));
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(canary));
	if (IS_ERR_VALUE(va) || IS_ERR_VALUE(canary))
		goto out;
	backing = share_backing(parent, va);
	private_backing = share_backing(parent, canary);
	KUNIT_EXPECT_NE(test, backing, 0UL);
	KUNIT_EXPECT_NE(test, private_backing, 0UL);
	if (!backing || !private_backing)
		goto out;
	*(u32 *)backing = value;
	*(u32 *)private_backing = 0x55667788;
	KUNIT_EXPECT_EQ(test, share_call(parent, backing, backing + PAGE_SIZE), 0);
	mmap_write_lock(parent);
	vma = vma_lookup(parent, va);
	KUNIT_EXPECT_TRUE(test, svm_share_write(vma));
	KUNIT_EXPECT_TRUE(test, svm_share_fork(vma));
	mmap_write_unlock(parent);
	KUNIT_EXPECT_EQ(test, share_call(parent, va, va + PAGE_SIZE), -EEXIST);
	ret = dup_mmap(child, parent, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	ret = dup_mmap(third, child, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, share_backing(child, va), backing);
	KUNIT_EXPECT_EQ(test, share_backing(third, va), backing);
	if (!share_backing(child, va) || !share_backing(third, va))
		goto out;
	KUNIT_EXPECT_FALSE(test, svm_pagetable_cow(child->svm_pagetable, va));
	mmap_read_lock(parent);
	down_read(&nommu_region_sem);
	vma = vma_lookup(parent, va);
	KUNIT_EXPECT_FALSE(test, !!(vma->vm_flags & VM_SHARED));
	KUNIT_EXPECT_EQ(test, vma->vm_region->vm_usage, 3);
	up_read(&nommu_region_sem);
	mmap_read_unlock(parent);
	/* Actual current-mm kernel writer keeps all three mappings on one PA. */
	kthread_use_mm(child);
	KUNIT_EXPECT_EQ(test, copy_to_user((void __user *)va, &replacement,
					   sizeof(replacement)), 0UL);
	KUNIT_EXPECT_EQ(test, copy_to_user((void __user *)canary, &replacement,
					   sizeof(replacement)), 0UL);
	kthread_unuse_mm(child);
	KUNIT_EXPECT_EQ(test, *(u32 *)backing, replacement);
	KUNIT_EXPECT_EQ(test, *(u32 *)private_backing, 0x55667788U);
	KUNIT_EXPECT_NE(test, share_backing(child, canary), private_backing);
	/* Canonical remote writes have ordinary UML shared-map semantics. This
	 * is not the separate ARM quarantined-PA refusal contract.
	 */
	KUNIT_EXPECT_EQ(test, access_remote_vm(third, va, &value, sizeof(value),
					       FOLL_WRITE), (int)sizeof(value));
	KUNIT_EXPECT_EQ(test, *(u32 *)backing, value);
	KUNIT_EXPECT_EQ(test, uml_svm_table_activate(parent), 0);
	KUNIT_EXPECT_EQ(test, copy_to_kernel_nofault((void *)(va + SVM_PT_SPAN),
						     &replacement, sizeof(replacement)), 0L);
	KUNIT_EXPECT_EQ(test, *(u32 *)share_backing(child, va), replacement);
#ifdef CONFIG_FUTEX
	kthread_use_mm(parent);
	ret = get_futex_key((u32 __user *)va, FLAGS_SHARED | FLAGS_SIZE_32,
			    &parent_key, FUTEX_WRITE);
	KUNIT_EXPECT_EQ(test, ret, 0);
	kthread_unuse_mm(parent);
	kthread_use_mm(child);
	ret = uml_svm_table_activate(child);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret) {
		kthread_unuse_mm(child);
		goto out;
	}
	futex_word = (u32 __user *)(va + SVM_PT_SPAN);
	ret = get_futex_key(futex_word, FLAGS_SHARED | FLAGS_SIZE_32,
			    &child_key, FUTEX_WRITE);
	KUNIT_EXPECT_EQ(test, ret, 0);
	ret = futex_atomic_cmpxchg_inatomic(&observed, futex_word, replacement, value);
	KUNIT_EXPECT_EQ(test, ret, 0);
	kthread_unuse_mm(child);
	KUNIT_EXPECT_EQ(test, parent_key.both.ptr, child_key.both.ptr);
	KUNIT_EXPECT_EQ(test, parent_key.both.word, child_key.both.word);
	KUNIT_EXPECT_EQ(test, parent_key.both.offset, child_key.both.offset);
	KUNIT_EXPECT_EQ(test, observed, replacement);
	KUNIT_EXPECT_EQ(test, *(u32 *)backing, value);
#endif
out:
	uml_svm_table_activate(NULL);
	if (third)
		mmput(third);
	if (child)
		mmput(child);
	mmput(parent);
}

static void uml_svm_share_clear_wipe_test(struct kunit *test)
{
	struct mm_struct *parent, *old = NULL, *next = NULL, *wipe = NULL;
	struct vm_area_struct *vma;
	unsigned long va, backing;
	u32 replacement = 0xaabbccdd;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	parent = share_mm();
	KUNIT_ASSERT_NOT_NULL(test, parent);
	old = share_mm();
	next = share_mm();
	wipe = share_mm();
	if (!old || !next || !wipe) {
		KUNIT_FAIL(test, "child allocation");
		goto out;
	}
	va = share_map(parent, 1);
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(va));
	if (IS_ERR_VALUE(va))
		goto out;
	backing = share_backing(parent, va);
	KUNIT_EXPECT_NE(test, backing, 0UL);
	if (!backing)
		goto out;
	*(u32 *)backing = 0x12345678;
	KUNIT_EXPECT_EQ(test, share_call(parent, backing, backing + PAGE_SIZE), 0);
	ret = dup_mmap(old, parent, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, share_call(parent, 0, 0), 0);
	ret = access_remote_vm(parent, va, &replacement, sizeof(replacement), FOLL_WRITE);
	KUNIT_EXPECT_EQ(test, ret, (int)sizeof(replacement));
	if (!share_backing(old, va)) {
		KUNIT_FAIL(test, "existing child mapping vanished");
		goto out;
	}
	KUNIT_EXPECT_EQ(test, *(u32 *)share_backing(old, va), replacement);
	ret = dup_mmap(next, parent, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_NE(test, share_backing(next, va), backing);
	if (!share_backing(next, va))
		goto out;
	KUNIT_EXPECT_FALSE(test, svm_pagetable_cow(parent->svm_pagetable, va));
	KUNIT_EXPECT_FALSE(test, svm_pagetable_cow(next->svm_pagetable, va));
	KUNIT_EXPECT_EQ(test, *(u32 *)share_backing(next, va), replacement);
	/* Re-register the still-intentionally-shared live owner, then WIPE wins. */
	KUNIT_EXPECT_EQ(test, share_call(parent, va, va + PAGE_SIZE), 0);
	mmap_write_lock(parent);
	vma = vma_lookup(parent, va);
	vm_flags_set(vma, VM_WIPEONFORK);
	mmap_write_unlock(parent);
	ret = dup_mmap(wipe, parent, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_NE(test, share_backing(wipe, va), backing);
	if (!share_backing(wipe, va))
		goto out;
	KUNIT_EXPECT_EQ(test, *(u32 *)share_backing(wipe, va), 0U);
	KUNIT_EXPECT_EQ(test, *(u32 *)backing, replacement);
	mmap_write_lock(wipe);
	vma = vma_lookup(wipe, va);
	KUNIT_EXPECT_FALSE(test, svm_share_write(vma));
	KUNIT_EXPECT_FALSE(test, svm_share_fork(vma));
	mmap_write_unlock(wipe);
out:
	uml_svm_table_activate(NULL);
	if (wipe)
		mmput(wipe);
	if (next)
		mmput(next);
	if (old)
		mmput(old);
	mmput(parent);
}

static void uml_svm_share_split_lifetime_test(struct kunit *test)
{
	struct mm_struct *parent, *child = NULL;
	struct vm_area_struct *vma;
	struct page *page = NULL;
	unsigned long va, destination, backing, child_backing;
	u32 replacement = 0xaabbccdd;
	int ret;
	long pinned;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	parent = share_mm();
	KUNIT_ASSERT_NOT_NULL(test, parent);
	child = share_mm();
	if (!child) {
		KUNIT_FAIL(test, "child allocation");
		goto out;
	}
	va = share_map(parent, 4);
	destination = share_map(parent, 1);
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(va));
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(destination));
	if (IS_ERR_VALUE(va) || IS_ERR_VALUE(destination))
		goto out;
	backing = share_backing(parent, va);
	KUNIT_EXPECT_NE(test, backing, 0UL);
	if (!backing)
		goto out;
	*(u32 *)backing = 0x12345678;
	*(u32 *)(backing + PAGE_SIZE) = 0x55667788;
	*(u32 *)share_backing(parent, destination) = 0x87654321;
	KUNIT_EXPECT_EQ(test, share_call(parent, backing, backing + 4 * PAGE_SIZE), 0);
	kthread_use_mm(parent);
	KUNIT_EXPECT_EQ(test, sys_mprotect(va + PAGE_SIZE, PAGE_SIZE, PROT_READ), 0L);
	kthread_unuse_mm(parent);
	ret = dup_mmap(child, parent, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, share_backing(child, va), backing);
	KUNIT_EXPECT_EQ(test, share_backing(child, va + 3 * PAGE_SIZE),
			backing + 3 * PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, access_remote_vm(child, va + PAGE_SIZE, &replacement,
					       sizeof(replacement), FOLL_WRITE | FOLL_FORCE), 0);
	kthread_use_mm(child);
	mmap_read_lock(child);
	pinned = get_user_pages(va + PAGE_SIZE, 1, FOLL_WRITE | FOLL_FORCE, &page);
	mmap_read_unlock(child);
	KUNIT_EXPECT_LT(test, pinned, 0L);
	if (pinned == 1)
		put_page(page);
	KUNIT_EXPECT_EQ(test, vm_munmap(va + PAGE_SIZE, PAGE_SIZE), 0);
	KUNIT_EXPECT_EQ(test, copy_to_user((void __user *)va, &replacement,
					   sizeof(replacement)), 0UL);
	kthread_unuse_mm(child);
	KUNIT_EXPECT_EQ(test, *(u32 *)backing, replacement);
	KUNIT_EXPECT_EQ(test, *(u32 *)(backing + PAGE_SIZE), 0x55667788U);
	mmap_write_lock(child);
	vma = vma_lookup(child, va);
	KUNIT_EXPECT_TRUE(test, svm_share_write(vma));
	KUNIT_EXPECT_FALSE(test, svm_share_fork(vma));
	mmap_write_unlock(child);
	/* Refuse before MAP_FIXED can destroy an existing destination mapping. */
	kthread_use_mm(parent);
	ret = sys_mremap(va, PAGE_SIZE, PAGE_SIZE,
			 MREMAP_MAYMOVE | MREMAP_FIXED, destination);
	KUNIT_EXPECT_EQ(test, ret, -EOPNOTSUPP);
	ret = sys_mremap(va, PAGE_SIZE, 2 * PAGE_SIZE, 0, 0);
	KUNIT_EXPECT_EQ(test, ret, -EOPNOTSUPP);
	kthread_unuse_mm(parent);
	KUNIT_EXPECT_EQ(test, *(u32 *)share_backing(parent, destination), 0x87654321U);
	/* Full teardown followed by another mapping must not inherit a policy,
	 * whether or not the allocator happens to reuse the old physical pages.
	 */
	kthread_use_mm(child);
	KUNIT_EXPECT_EQ(test, vm_munmap(va, PAGE_SIZE), 0);
	KUNIT_EXPECT_EQ(test, vm_munmap(va + 2 * PAGE_SIZE, 2 * PAGE_SIZE), 0);
	child_backing = vm_mmap(NULL, va, PAGE_SIZE, PROT_READ | PROT_WRITE,
				MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, 0);
	kthread_unuse_mm(child);
	KUNIT_EXPECT_EQ(test, child_backing, va);
	if (child_backing == va) {
		mmap_write_lock(child);
		vma = vma_lookup(child, va);
		KUNIT_EXPECT_FALSE(test, svm_share_write(vma));
		KUNIT_EXPECT_FALSE(test, svm_share_fork(vma));
		mmap_write_unlock(child);
	}
out:
	uml_svm_table_activate(NULL);
	if (child)
		mmput(child);
	mmput(parent);
}

static void uml_svm_share_draft_oom_test(struct kunit *test)
{
	struct mm_struct *parent, *child = NULL;
	struct vm_area_struct *vma;
	unsigned long va, backing, child_backing;
	u32 replacement = 0xaabbccdd;
	bool injected;
	int ret;

	KUNIT_ASSERT_EQ(test, uml_svm_test_enable_region_cow(test), 0);

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	parent = share_mm();
	KUNIT_ASSERT_NOT_NULL(test, parent);
	child = share_mm();
	if (!child) {
		KUNIT_FAIL(test, "child allocation");
		goto out;
	}
	va = share_map(parent, 1);
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(va));
	if (IS_ERR_VALUE(va))
		goto out;
	backing = share_backing(parent, va);
	KUNIT_EXPECT_NE(test, backing, 0UL);
	if (!backing)
		goto out;
	*(u32 *)backing = 0x12345678;
	svm_share_test_fail_next_alloc(parent, SVM_SHARE_TEST_DRAFT_ALLOC);
	ret = share_call(parent, backing, backing + PAGE_SIZE);
	injected = !svm_share_test_alloc_fault_pending();
	svm_share_test_fail_next_alloc(NULL, SVM_SHARE_TEST_DRAFT_ALLOC);
	KUNIT_EXPECT_TRUE(test, injected);
	KUNIT_EXPECT_EQ(test, ret, -ENOMEM);
	KUNIT_EXPECT_PTR_EQ(test, svm_pagetable_shares(parent->svm_pagetable), NULL);
	mmap_write_lock(parent);
	vma = vma_lookup(parent, va);
	KUNIT_EXPECT_NOT_NULL(test, vma);
	if (vma) {
		KUNIT_EXPECT_FALSE(test, svm_share_write(vma));
		down_read(&nommu_region_sem);
		KUNIT_EXPECT_EQ(test, vma->vm_region->vm_usage, 1);
		up_read(&nommu_region_sem);
	}
	mmap_write_unlock(parent);
	KUNIT_EXPECT_EQ(test, share_backing(parent, va), backing);
	KUNIT_EXPECT_EQ(test, *(u32 *)backing, 0x12345678U);
	if (ret != -ENOMEM || !injected)
		goto out;
	ret = dup_mmap(child, parent, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_PTR_EQ(test, svm_pagetable_shares(child->svm_pagetable), NULL);
	KUNIT_EXPECT_TRUE(test, svm_pagetable_cow(child->svm_pagetable, va));
	kthread_use_mm(child);
	KUNIT_EXPECT_EQ(test, copy_to_user((void __user *)va, &replacement,
					   sizeof(replacement)), 0UL);
	kthread_unuse_mm(child);
	child_backing = share_backing(child, va);
	KUNIT_EXPECT_NE(test, child_backing, backing);
	if (!child_backing)
		goto out;
	KUNIT_EXPECT_EQ(test, *(u32 *)backing, 0x12345678U);
	KUNIT_EXPECT_EQ(test, *(u32 *)child_backing, replacement);
out:
	svm_share_test_fail_next_alloc(NULL, SVM_SHARE_TEST_DRAFT_ALLOC);
	uml_svm_table_activate(NULL);
	if (child)
		mmput(child);
	mmput(parent);
}

static void uml_svm_share_clone_oom_test(struct kunit *test)
{
	struct mm_struct *parent, *failed = NULL, *next = NULL;
	struct vm_area_struct *vma;
	unsigned long va, backing;
	bool injected;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	parent = share_mm();
	KUNIT_ASSERT_NOT_NULL(test, parent);
	failed = share_mm();
	if (!failed) {
		KUNIT_FAIL(test, "child allocation");
		goto out;
	}
	va = share_map(parent, 1);
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(va));
	if (IS_ERR_VALUE(va))
		goto out;
	backing = share_backing(parent, va);
	KUNIT_EXPECT_NE(test, backing, 0UL);
	if (!backing)
		goto out;
	*(u32 *)backing = 0x12345678;
	ret = share_call(parent, backing, backing + PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	svm_share_test_fail_next_alloc(parent, SVM_SHARE_TEST_CLONE_ALLOC);
	ret = dup_mmap(failed, parent, 0);
	injected = !svm_share_test_alloc_fault_pending();
	svm_share_test_fail_next_alloc(NULL, SVM_SHARE_TEST_CLONE_ALLOC);
	KUNIT_EXPECT_TRUE(test, injected);
	KUNIT_EXPECT_EQ(test, ret, -ENOMEM);
	if (!failed->svm_pagetable) {
		KUNIT_FAIL(test, "failed child has no prepared page table");
		goto out;
	}
	KUNIT_EXPECT_PTR_EQ(test, svm_pagetable_shares(failed->svm_pagetable), NULL);
	KUNIT_EXPECT_EQ(test, failed->map_count, 0);
	mmap_read_lock(failed);
	KUNIT_EXPECT_PTR_EQ(test, vma_lookup(failed, va), NULL);
	mmap_read_unlock(failed);
	mmap_write_lock(parent);
	vma = vma_lookup(parent, va);
	KUNIT_EXPECT_NOT_NULL(test, vma);
	if (vma) {
		KUNIT_EXPECT_TRUE(test, svm_share_fork(vma));
		down_read(&nommu_region_sem);
		KUNIT_EXPECT_EQ(test, vma->vm_region->vm_usage, 1);
		up_read(&nommu_region_sem);
	}
	mmap_write_unlock(parent);
	KUNIT_EXPECT_EQ(test, share_backing(parent, va), backing);
	KUNIT_EXPECT_EQ(test, *(u32 *)backing, 0x12345678U);
	if (ret != -ENOMEM || !injected)
		goto out;
	mmput(failed);
	failed = NULL;
	next = share_mm();
	if (!next) {
		KUNIT_FAIL(test, "retry child allocation");
		goto out;
	}
	ret = dup_mmap(next, parent, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, share_backing(next, va), backing);
	KUNIT_EXPECT_NOT_NULL(test, svm_pagetable_shares(next->svm_pagetable));
	KUNIT_EXPECT_FALSE(test, svm_pagetable_cow(next->svm_pagetable, va));
	mmap_read_lock(parent);
	vma = vma_lookup(parent, va);
	KUNIT_EXPECT_NOT_NULL(test, vma);
	if (vma) {
		down_read(&nommu_region_sem);
		KUNIT_EXPECT_EQ(test, vma->vm_region->vm_usage, 2);
		up_read(&nommu_region_sem);
	}
	mmap_read_unlock(parent);
out:
	svm_share_test_fail_next_alloc(NULL, SVM_SHARE_TEST_CLONE_ALLOC);
	uml_svm_table_activate(NULL);
	if (next)
		mmput(next);
	if (failed)
		mmput(failed);
	mmput(parent);
}

struct share_order_ctx {
	struct mm_struct *parent;
	enum svm_share_test_lock_op first, second;
	struct completion first_acquired, second_entered, release;
	atomic_t acquired_count;
	enum svm_share_test_lock_op acquired[2];
	bool timed_out;
};

static struct share_order_ctx *share_order_active;

void svm_share_test_lock_hook(struct mm_struct *mm,
			      enum svm_share_test_lock_op op, bool acquired)
{
	struct share_order_ctx *ctx = READ_ONCE(share_order_active);
	int index;

	if (!ctx || ctx->parent != mm ||
	    (op != ctx->first && op != ctx->second))
		return;
	if (!acquired) {
		if (op == ctx->second)
			complete(&ctx->second_entered);
		return;
	}
	index = atomic_inc_return(&ctx->acquired_count) - 1;
	if (index < ARRAY_SIZE(ctx->acquired))
		ctx->acquired[index] = op;
	if (op == ctx->first) {
		complete(&ctx->first_acquired);
		if (!wait_for_completion_timeout(&ctx->release, 5 * HZ))
			WRITE_ONCE(ctx->timed_out, true);
	}
}

struct share_order_actor {
	struct mm_struct *parent, *child;
	unsigned long start, end;
	struct completion done;
	int ret;
};

struct share_order_run {
	struct share_order_ctx ctx;
	struct share_order_actor share, fork;
};

static int share_order_share_thread(void *arg)
{
	struct share_order_actor *actor = arg;

	actor->ret = share_call(actor->parent, actor->start, actor->end);
	complete(&actor->done);
	return 0;
}

static int share_order_fork_thread(void *arg)
{
	struct share_order_actor *actor = arg;

	actor->ret = dup_mmap(actor->child, actor->parent, 0);
	complete(&actor->done);
	return 0;
}

static void uml_svm_share_order_case(struct kunit *test, bool clear,
				     bool share_first)
{
	struct share_order_run *run = kzalloc(sizeof(*run), GFP_KERNEL);
	struct share_order_ctx *ctx;
	struct share_order_actor *share, *fork;
	struct task_struct *first, *second;
	unsigned long va, backing, child_backing, waited, uncopied;
	u32 replacement = 0xaabbccdd;
	bool register_ok, cow;
	bool first_started = false, second_started = false;
	bool first_done = true, second_done = true;
	bool expected_shared = clear ? !share_first : share_first;

	KUNIT_ASSERT_NOT_NULL(test, run);
	ctx = &run->ctx;
	share = &run->share;
	fork = &run->fork;
	ctx->first = share_first ? (clear ? SVM_SHARE_TEST_CLEAR :
					 SVM_SHARE_TEST_REGISTER) : SVM_SHARE_TEST_FORK;
	ctx->second = share_first ? SVM_SHARE_TEST_FORK :
					   (clear ? SVM_SHARE_TEST_CLEAR :
					    SVM_SHARE_TEST_REGISTER);
	ctx->parent = share_mm();
	if (!ctx->parent) {
		KUNIT_FAIL(test, "parent allocation");
		goto out;
	}
	fork->child = share_mm();
	if (!fork->child) {
		KUNIT_FAIL(test, "child allocation");
		goto out;
	}
	va = share_map(ctx->parent, 1);
	if (IS_ERR_VALUE(va)) {
		KUNIT_FAIL(test, "parent mapping");
		goto out;
	}
	backing = share_backing(ctx->parent, va);
	if (!backing) {
		KUNIT_FAIL(test, "parent backing");
		goto out;
	}
	*(u32 *)backing = 0x12345678;
	if (clear && share_call(ctx->parent, backing, backing + PAGE_SIZE)) {
		KUNIT_FAIL(test, "initial registration");
		goto out;
	}
	share->parent = ctx->parent;
	fork->parent = ctx->parent;
	share->start = clear ? 0 : backing;
	share->end = clear ? 0 : backing + PAGE_SIZE;
	init_completion(&ctx->first_acquired);
	init_completion(&ctx->second_entered);
	init_completion(&ctx->release);
	init_completion(&share->done);
	init_completion(&fork->done);
	atomic_set(&ctx->acquired_count, 0);
	WRITE_ONCE(share_order_active, ctx);
	first = kthread_run(share_first ? share_order_share_thread :
			    share_order_fork_thread,
			    share_first ? share : fork, "svm-share-first");
	if (IS_ERR(first)) {
		KUNIT_FAIL(test, "first worker");
		goto clear_hook;
	}
	first_started = true;
	if (!wait_for_completion_timeout(&ctx->first_acquired, 5 * HZ)) {
		KUNIT_FAIL(test, "first lock acquisition");
		goto release;
	}
	second = kthread_run(share_first ? share_order_fork_thread :
			     share_order_share_thread,
			     share_first ? fork : share, "svm-share-second");
	if (IS_ERR(second)) {
		KUNIT_FAIL(test, "second worker");
		goto release;
	}
	second_started = true;
	waited = wait_for_completion_timeout(&ctx->second_entered, 5 * HZ);
	KUNIT_EXPECT_NE(test, waited, 0UL);
	KUNIT_EXPECT_EQ(test, atomic_read(&ctx->acquired_count), 1);
release:
	complete(&ctx->release);
	if (first_started) {
		first_done = wait_for_completion_timeout(share_first ?
					&share->done : &fork->done, 5 * HZ) != 0;
		KUNIT_EXPECT_TRUE(test, first_done);
	}
	if (second_started) {
		second_done = wait_for_completion_timeout(share_first ?
					&fork->done : &share->done, 5 * HZ) != 0;
		KUNIT_EXPECT_TRUE(test, second_done);
	}
	if (first_done && second_done && second_started) {
		KUNIT_EXPECT_FALSE(test, READ_ONCE(ctx->timed_out));
		KUNIT_EXPECT_EQ(test, atomic_read(&ctx->acquired_count), 2);
		KUNIT_EXPECT_EQ(test, ctx->acquired[0], ctx->first);
		KUNIT_EXPECT_EQ(test, ctx->acquired[1], ctx->second);
		KUNIT_EXPECT_EQ(test, fork->ret, 0);
		if (clear || share_first) {
			KUNIT_EXPECT_EQ(test, share->ret, 0);
		} else {
			register_ok = share->ret == 0 ||
				      share->ret == -EOPNOTSUPP;
			KUNIT_EXPECT_TRUE(test, register_ok);
		}
		if (expected_shared) {
			KUNIT_EXPECT_EQ(test, share_backing(fork->child, va),
					backing);
			cow = svm_pagetable_cow(fork->child->svm_pagetable, va);
			KUNIT_EXPECT_FALSE(test, cow);
		} else {
			/* A private COW child can initially use the same backing. */
			kthread_use_mm(fork->child);
			uncopied = copy_to_user((void __user *)va, &replacement,
						sizeof(replacement));
			KUNIT_EXPECT_EQ(test, uncopied, 0UL);
			kthread_unuse_mm(fork->child);
			child_backing = share_backing(fork->child, va);
			KUNIT_EXPECT_EQ(test, *(u32 *)backing, 0x12345678U);
			KUNIT_EXPECT_NE(test, child_backing, 0UL);
			if (child_backing)
				KUNIT_EXPECT_EQ(test, *(u32 *)child_backing,
						replacement);
			KUNIT_EXPECT_NE(test, child_backing, backing);
		}
	}
clear_hook:
	WRITE_ONCE(share_order_active, NULL);
out:
	/* A stuck worker still owns this test-only state and mm reference. */
	if (!first_done || !second_done)
		return;
	if (fork->child)
		mmput(fork->child);
	if (ctx->parent)
		mmput(ctx->parent);
	kfree(run);
}

static void uml_svm_share_lock_order_test(struct kunit *test)
{
	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	uml_svm_share_order_case(test, false, true);
	uml_svm_share_order_case(test, false, false);
	uml_svm_share_order_case(test, true, true);
	uml_svm_share_order_case(test, true, false);
}

static struct kunit_case uml_svm_share_cases[] = {
	KUNIT_CASE(uml_svm_share_visibility_test),
	KUNIT_CASE(uml_svm_share_clear_wipe_test),
	KUNIT_CASE(uml_svm_share_split_lifetime_test),
	KUNIT_CASE(uml_svm_share_draft_oom_test),
	KUNIT_CASE(uml_svm_share_clone_oom_test),
	KUNIT_CASE(uml_svm_share_lock_order_test),
	{}
};

static struct kunit_suite uml_svm_share_suite = {
	.name = "uml-svm-share",
	.test_cases = uml_svm_share_cases,
};

kunit_test_suite(uml_svm_share_suite);
MODULE_LICENSE("GPL");
