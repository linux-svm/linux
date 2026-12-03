// SPDX-License-Identifier: GPL-2.0-only

#include <kunit/test.h>
#include <linux/completion.h>
#include <linux/errno.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/mount.h>
#include <linux/ramfs.h>
#include <linux/svm_relro.h>
#include <linux/mm.h>
#include <linux/mman.h>
#include <linux/personality.h>
#include <linux/kthread.h>
#include <linux/svm_prctl.h>
#include <linux/svm_registry.h>
#include <linux/svm_share.h>
#include <linux/svm_pin.h>
#include <linux/uaccess.h>
#include <linux/mmap_lock.h>
#include <linux/sched/mm.h>
#include <linux/sizes.h>
#include <linux/string.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_allocator.h>
#include <linux/sched/task.h>
#include <linux/sched/task_stack.h>
#include <linux/syscalls.h>
#include <asm/mmu_context.h>
#include <asm/mpu.h>
#include <asm/svm_table.h>
#include <asm/svm_fork.h>
#include "svm_internal.h"
#include <asm/opcodes.h>

static void arm_svm_test_destroy(void *data)
{
	arm_svm_table_destroy(data);
}

static struct arm_svm_table *arm_svm_test_create(struct kunit *test,
					       unsigned int leaves)
{
	struct arm_svm_table *table;
	int ret;

	ret = arm_svm_table_create(leaves, &table);
	if (ret)
		return NULL;
	ret = kunit_add_action_or_reset(test, arm_svm_test_destroy, table);
	return ret ? NULL : table;
}

static void arm_svm_layout_test(struct kunit *test)
{
	struct arm_svm_table *table = arm_svm_test_create(test, 2);
	struct svm_pagetable *pt;
	unsigned long *root;
	unsigned long start, size, user_start, user_size;

	KUNIT_ASSERT_NOT_NULL(test, table);
	pt = arm_svm_pagetable(table);
	arm_svm_table_bounds(table, &start, &size);
	arm_svm_table_user_bounds(table, &user_start, &user_size);
	KUNIT_EXPECT_EQ(test, size, 4 * PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, svm_pagetable_user_root(pt), start + PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, user_start, start + PAGE_SIZE - SVM_STACK_HEADER_SIZE);
	KUNIT_EXPECT_EQ(test, user_size, size - PAGE_SIZE + SVM_STACK_HEADER_SIZE);
	root = (unsigned long *)svm_pagetable_user_root(pt);
	KUNIT_ASSERT_EQ(test, svm_pagetable_map(pt, ARM_SVM_VA_BASE, 0x9000UL), 0);
	KUNIT_ASSERT_EQ(test, svm_pagetable_map(pt, ARM_SVM_VA_BASE + SZ_2M,
					     0xa000UL), 0);
	KUNIT_EXPECT_EQ(test, root[0] & SVM_PT_ADDR_MASK, start + 2 * PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, root[1] & SVM_PT_ADDR_MASK, start + 3 * PAGE_SIZE);
	/* Only the final header granule is published; the rest remains zero. */
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)start, 0,
					     PAGE_SIZE - SVM_STACK_HEADER_SIZE), NULL);
	{
		struct svm_stack_header *header = (void *)user_start;

		KUNIT_EXPECT_EQ(test, header->stamp, SVM_STACK_HEADER_STAMP);
		KUNIT_EXPECT_EQ(test, header->policy, SVM_STACK_POLICY_FORCE_VA);
		KUNIT_EXPECT_EQ(test, header->gen_hi, 0U);
		KUNIT_EXPECT_EQ(test, header->gen_lo, 6U);
		KUNIT_EXPECT_EQ(test, header->gate_controls, 0U);
	}
}

static void arm_svm_capacity_test(struct kunit *test)
{
	struct arm_svm_table *table = arm_svm_test_create(test, 1);
	struct svm_pagetable *pt;
	unsigned long target;
	unsigned long va = ARM_SVM_VA_BASE + SZ_2M - PAGE_SIZE;

	KUNIT_ASSERT_NOT_NULL(test, table);
	pt = arm_svm_pagetable(table);
	/* The second leaf fails; range rollback must clear the first PTE. */
	KUNIT_EXPECT_EQ(test, svm_pagetable_map_range(pt, va, 0x9000UL,
						   2 * PAGE_SIZE), -ENOMEM);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va, &target), -ENOENT);
	/* An empty retained leaf can still be reused without another slot. */
	KUNIT_ASSERT_EQ(test, svm_pagetable_map(pt, va, 0xa000UL), 0);
	KUNIT_ASSERT_EQ(test, svm_pagetable_lookup(pt, va, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0xa000UL);
}

static void arm_svm_ownership_test(struct kunit *test)
{
	struct arm_svm_table *first = arm_svm_test_create(test, 1);
	struct arm_svm_table *second = arm_svm_test_create(test, 1);
	struct svm_pagetable *a, *b;
	unsigned long target;

	KUNIT_ASSERT_NOT_NULL(test, first);
	KUNIT_ASSERT_NOT_NULL(test, second);
	a = arm_svm_pagetable(first);
	b = arm_svm_pagetable(second);
	KUNIT_EXPECT_NE(test, svm_pagetable_user_root(a), svm_pagetable_user_root(b));
	KUNIT_ASSERT_EQ(test, svm_pagetable_map(a, ARM_SVM_VA_BASE, 0x9000UL), 0);
	KUNIT_ASSERT_EQ(test, svm_pagetable_map(b, ARM_SVM_VA_BASE, 0xa000UL), 0);
	KUNIT_ASSERT_EQ(test, svm_pagetable_lookup(a, ARM_SVM_VA_BASE, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x9000UL);
	KUNIT_ASSERT_EQ(test, svm_pagetable_lookup(b, ARM_SVM_VA_BASE, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0xa000UL);
}

static void arm_svm_test_mmput(void *data)
{
	mmput(data);
}

static struct mm_struct *arm_svm_test_mm(struct kunit *test)
{
	struct mm_struct *mm = mm_alloc();

	if (!mm)
		return NULL;
	if (kunit_add_action_or_reset(test, arm_svm_test_mmput, mm))
		return NULL;
	return mm;
}

struct arm_svm_usercopy_lock {
	struct mm_struct *mm;
	struct completion locked;
	struct completion start;
	struct completion releasing;
	bool mmap_lock;
};

static int arm_svm_usercopy_lock_thread(void *data)
{
	struct arm_svm_usercopy_lock *lock = data;

	if (lock->mmap_lock)
		mmap_write_lock(lock->mm);
	else
		down_write(&nommu_region_sem);
	complete(&lock->locked);
	wait_for_completion(&lock->start);
	schedule_timeout_uninterruptible(1);
	complete(&lock->releasing);
	if (lock->mmap_lock)
		mmap_write_unlock(lock->mm);
	else
		up_write(&nommu_region_sem);
	/* Keep the task alive until the caller can safely stop it. */
	while (!kthread_should_stop())
		schedule_timeout_interruptible(MAX_SCHEDULE_TIMEOUT);
	return 0;
}

static void arm_svm_usercopy_contention(struct kunit *test, struct mm_struct *mm,
					unsigned long user, void *kernel,
					bool to_user, bool mmap_lock)
{
	struct arm_svm_usercopy_lock lock = {
		.mm = mm,
		.locked = COMPLETION_INITIALIZER_ONSTACK(lock.locked),
		.start = COMPLETION_INITIALIZER_ONSTACK(lock.start),
		.releasing = COMPLETION_INITIALIZER_ONSTACK(lock.releasing),
		.mmap_lock = mmap_lock,
	};
	struct task_struct *task;
	unsigned long residual;

	task = kthread_run(arm_svm_usercopy_lock_thread, &lock,
			   "arm-svm-usercopy-lock");
	KUNIT_ASSERT_FALSE(test, IS_ERR(task));
	if (!wait_for_completion_timeout(&lock.locked, HZ)) {
		complete(&lock.start);
		kthread_stop(task);
		KUNIT_FAIL_AND_ABORT(test, "usercopy lock thread timed out");
	}
	complete(&lock.start);
	if (to_user)
		residual = copy_to_user((void __user *)user, kernel, 8);
	else
		residual = copy_from_user(kernel, (void __user *)user, 8);
	KUNIT_EXPECT_TRUE(test, completion_done(&lock.releasing));
	KUNIT_EXPECT_EQ(test, residual, 0UL);
	kthread_stop(task);
}

static void arm_svm_mm_lifecycle_test(struct kunit *test)
{
	struct mm_struct *first = arm_svm_test_mm(test);
	struct mm_struct *second = arm_svm_test_mm(test);
	struct svm_pagetable *pt;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, first);
	KUNIT_ASSERT_NOT_NULL(test, second);
	KUNIT_EXPECT_PTR_EQ(test, arm_svm_mm_pagetable(first), NULL);
	KUNIT_EXPECT_PTR_EQ(test, arm_svm_mm_pagetable(second), NULL);
	mmap_write_lock(first);
	ret = arm_svm_mm_prepare(first, 1);
	mmap_write_unlock(first);
	KUNIT_ASSERT_EQ(test, ret, 0);
	pt = arm_svm_mm_pagetable(first);
	KUNIT_ASSERT_NOT_NULL(test, pt);
	KUNIT_EXPECT_PTR_EQ(test, first->svm_pagetable, pt);
	KUNIT_EXPECT_FALSE(test, svm_mmap_enabled(first));
	mmap_write_lock(first);
	ret = arm_svm_mm_prepare(first, 1);
	mmap_write_unlock(first);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_PTR_EQ(test, arm_svm_mm_pagetable(first), pt);
	KUNIT_EXPECT_PTR_EQ(test, first->svm_pagetable, pt);
	mmap_write_lock(first);
	ret = arm_svm_mm_prepare(first, ARM_SVM_EXEC_LEAVES);
	mmap_write_unlock(first);
	KUNIT_EXPECT_EQ(test, ret, -ENOSPC);
	KUNIT_EXPECT_PTR_EQ(test, arm_svm_mm_pagetable(first), pt);
	mmap_write_lock(second);
	ret = arm_svm_mm_prepare(second, 1);
	mmap_write_unlock(second);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_PTR_NE(test, arm_svm_mm_pagetable(second), pt);
	KUNIT_EXPECT_PTR_EQ(test, second->svm_pagetable,
			    arm_svm_mm_pagetable(second));
	/* mmput actions release both arenas through destroy_context(). */
}

static void arm_svm_copied_context_test(struct kunit *test)
{
	struct mm_struct *parent = arm_svm_test_mm(test);
	struct mm_struct *child = arm_svm_test_mm(test);
	struct svm_pagetable *pt;
	unsigned long target;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	mmap_write_lock(parent);
	ret = arm_svm_mm_prepare(parent, 1);
	mmap_write_unlock(parent);
	KUNIT_ASSERT_EQ(test, ret, 0);
	pt = arm_svm_mm_pagetable(parent);
	KUNIT_ASSERT_NOT_NULL(test, pt);
	mmap_write_lock(parent);
	ret = svm_pagetable_map(pt, ARM_SVM_VA_BASE, 0x9000UL);
	mmap_write_unlock(parent);
	KUNIT_ASSERT_EQ(test, ret, 0);
	parent->svm_abi_era = 3;
	parent->svm_tcb_size = 48;
	parent->svm_runtime_ready = true;
	/* Reproduce mm initialization after its context fields were copied. */
	child->context = parent->context;
	child->svm_pagetable = parent->svm_pagetable;
	child->svm_abi_era = parent->svm_abi_era;
	child->svm_tcb_size = parent->svm_tcb_size;
	child->svm_runtime_ready = parent->svm_runtime_ready;
	ret = init_new_context(NULL, child);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_PTR_EQ(test, arm_svm_mm_pagetable(child), NULL);
	KUNIT_EXPECT_PTR_EQ(test, child->svm_pagetable, NULL);
	KUNIT_EXPECT_FALSE(test, child->svm_runtime_ready);
	KUNIT_EXPECT_EQ(test, child->svm_abi_era, 3U);
	KUNIT_EXPECT_EQ(test, child->svm_tcb_size, 48U);
	KUNIT_EXPECT_PTR_EQ(test, arm_svm_mm_pagetable(parent), pt);
	KUNIT_EXPECT_PTR_EQ(test, parent->svm_pagetable, pt);
	/* Keep cleanup safe if a regression leaves the borrowed pointer intact. */
	if (child->context.svm_table == parent->context.svm_table)
		child->context.svm_table = NULL;
	if (child->svm_pagetable == parent->svm_pagetable)
		child->svm_pagetable = NULL;
	destroy_context(child);
	KUNIT_EXPECT_PTR_EQ(test, arm_svm_mm_pagetable(parent), pt);
	KUNIT_EXPECT_PTR_EQ(test, parent->svm_pagetable, pt);
	KUNIT_EXPECT_TRUE(test, parent->svm_runtime_ready);
	KUNIT_EXPECT_TRUE(test, svm_fork_enabled(parent));
	KUNIT_EXPECT_TRUE(test, svm_pagetable_cow_enabled(pt));
	KUNIT_EXPECT_EQ(test, parent->svm_abi_era, 3U);
	KUNIT_EXPECT_EQ(test, parent->svm_tcb_size, 48U);
	mmap_read_lock(parent);
	ret = svm_pagetable_lookup(pt, ARM_SVM_VA_BASE, &target);
	mmap_read_unlock(parent);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, target, 0x9000UL);
	/* This checks detached context state; it does not implement fork/COW. */
}

static void arm_svm_fork_prepare_test(struct kunit *test)
{
	struct mm_struct *parent = arm_svm_test_mm(test);
	struct mm_struct *child = arm_svm_test_mm(test);
	struct vm_region region = { .vm_start = 0xa000, .vm_end = 0xc000,
		.vm_top = 0xc000 };
	struct vm_area_struct vma = { .vm_mm = child, .vm_region = &region,
		.vm_start = ARM_SVM_VA_BASE, .vm_end = ARM_SVM_VA_BASE + PAGE_SIZE };
	struct svm_pagetable *parent_pt, *child_pt;
	unsigned long target;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	mmap_write_lock(parent);
	ret = arm_svm_mm_prepare(parent, 1);
	mmap_write_unlock(parent);
	KUNIT_ASSERT_EQ(test, ret, 0);
	parent_pt = parent->svm_pagetable;
	mmap_write_lock(parent);
	ret = svm_pagetable_map(parent_pt, ARM_SVM_VA_BASE, 0x9000UL);
	mmap_write_unlock(parent);
	KUNIT_ASSERT_EQ(test, ret, 0);
	parent->svm_runtime_ready = true;
	parent->svm_abi_era = 2;
	child->svm_abi_era = 2;
	parent->svm_tcb_size = 48;
	child->svm_tcb_size = 48;
	mmap_write_lock(parent);
	mmap_write_lock_nested(child, SINGLE_DEPTH_NESTING);
	ret = svm_fork_prepare_mm(child, parent, NULL);
	mmap_write_unlock(child);
	mmap_write_unlock(parent);
	KUNIT_ASSERT_EQ(test, ret, 0);
	child_pt = child->svm_pagetable;
	KUNIT_ASSERT_NOT_NULL(test, child_pt);
	KUNIT_EXPECT_PTR_NE(test, child_pt, parent_pt);
	KUNIT_EXPECT_NE(test, svm_pagetable_user_root(child_pt),
			svm_pagetable_user_root(parent_pt));
	KUNIT_EXPECT_FALSE(test, child->svm_runtime_ready);
	KUNIT_EXPECT_EQ(test, child->svm_abi_era, 2U);
	KUNIT_EXPECT_EQ(test, child->svm_tcb_size, 48U);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(child_pt, ARM_SVM_VA_BASE, &target), -ENOENT);
	/* Populate without treating a not-yet-ready fork child as exec bootstrap. */
	vm_flags_init(&vma, VM_READ | VM_WRITE | VM_MAPPED_COPY);
	mmap_write_lock(child);
	ret = svm_vma_fork_map(&vma);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_FALSE(test, vma.vm_flags & VM_ARM_SVM_NATIVE_ALIAS);
	vma.vm_start += PAGE_SIZE;
	vma.vm_end += PAGE_SIZE;
	vma.vm_pgoff = 1;
	vm_flags_set(&vma, VM_ARM_SVM_NATIVE_ALIAS);
	KUNIT_EXPECT_EQ(test, svm_vma_fork_map(&vma), 0);
	KUNIT_EXPECT_TRUE(test, vma.vm_flags & VM_ARM_SVM_NATIVE_ALIAS);
	/* Its parent's one-leaf capacity is copied, not expanded or borrowed. */
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(child_pt,
						ARM_SVM_VA_BASE + SZ_2M, 0xc000UL), -ENOMEM);
	mmap_write_unlock(child);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(child_pt, ARM_SVM_VA_BASE, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0xa000UL);
	destroy_context(child);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(parent_pt, ARM_SVM_VA_BASE, &target), 0);
	KUNIT_EXPECT_EQ(test, target, 0x9000UL);
	KUNIT_EXPECT_TRUE(test, parent->svm_runtime_ready);
	KUNIT_EXPECT_TRUE(test, svm_fork_enabled(parent));
}

struct arm_svm_tls_fixture {
	struct task_struct *child;
	unsigned long source;
	unsigned long pa;
	unsigned long va;
	unsigned long initial[12];
};

static struct arm_svm_tls_fixture *arm_svm_tls_fixture(struct kunit *test)
{
	struct arm_svm_tls_fixture *fixture;
	struct svm_history *view, *draft;
	struct svm_allocator *allocator;
	struct mm_struct *mm;
	unsigned long source, pa, va;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return NULL;
	}
	fixture = kunit_kzalloc(test, sizeof(*fixture), GFP_KERNEL);
	if (!fixture)
		return NULL;
	fixture->child = kunit_kzalloc(test, sizeof(*fixture->child), GFP_KERNEL);
	if (!fixture->child)
		return NULL;
	fixture->child->stack = kunit_kzalloc(test, THREAD_SIZE, GFP_KERNEL);
	source = (unsigned long)kunit_kmalloc(test, 2 * PAGE_SIZE, GFP_KERNEL);
	if (!fixture->child->stack || !source)
		return NULL;
	memset((void *)source, 0xa5, 2 * PAGE_SIZE);
	mm = arm_svm_test_mm(test);
	if (!mm)
		return NULL;
	fixture->child->mm = mm;
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	if (arm_svm_prepare_exec(mm))
		return NULL;
	kthread_use_mm(mm);
	pa = vm_mmap(NULL, 0, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(mm);
	if (IS_ERR_VALUE(pa))
		return NULL;
	mmap_read_lock(mm);
	ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, pa, 2 * PAGE_SIZE, &va);
	mmap_read_unlock(mm);
	if (ret)
		return NULL;
	allocator = svm_pagetable_allocator(mm->svm_pagetable);
	if (!allocator)
		return NULL;
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (ret)
		goto fail_fixture;
	ret = svm_history_add(draft, source, va, 2 * PAGE_SIZE, GFP_KERNEL);
	if (!ret)
		ret = svm_history_reserve(draft, 0x10000000UL, PAGE_SIZE, GFP_KERNEL);
	if (!ret)
		ret = svm_allocator_history_replace(allocator, draft);
	if (ret) {
		svm_history_put(draft);
		goto fail_fixture;
	}
	fixture->source = source;
	fixture->pa = pa;
	fixture->va = va;
	fixture->initial[0] = source + 8;
	fixture->initial[1] = 0xdeadbeef;
	fixture->initial[2] = source + 128;
	fixture->initial[3] = source + 256;
	fixture->initial[4] = source;
	fixture->initial[5] = va;
	fixture->initial[6] = source + PAGE_SIZE;
	fixture->initial[7] = 123;
	fixture->initial[8] = source + 512;
	fixture->initial[9] = source + 512;
	fixture->initial[10] = 64;
	fixture->initial[11] = 7;
	return fixture;

fail_fixture:
	return NULL;
}

static void arm_svm_tls_reset(struct arm_svm_tls_fixture *fixture)
{
	struct task_struct *child = fixture->child;

	memcpy((void *)(fixture->pa + 64), fixture->initial, sizeof(fixture->initial));
	task_thread_info(child)->tp_value[0] = fixture->source + 64;
	task_thread_info(child)->tp_value[1] = 0x1234;
	task_pt_regs(child)->ARM_r9 = fixture->source + 64;
	child->set_child_tid = (int __user *)(fixture->source + 16);
	child->clear_child_tid = (int __user *)(fixture->source + 20);
}

static int arm_svm_clone_as_parent(struct arm_svm_tls_fixture *f,
				   struct kernel_clone_args *args,
				   unsigned long parent_tp)
{
	unsigned long saved_tp = current_thread_info()->tp_value[0];
	int ret;

	kthread_use_mm(f->child->mm);
	current_thread_info()->tp_value[0] = parent_tp;
	ret = arm_svm_fork_prepare_child(f->child, args);
	current_thread_info()->tp_value[0] = saved_tp;
	kthread_unuse_mm(f->child->mm);
	return ret;
}

static void arm_svm_clone_tls_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *f = arm_svm_tls_fixture(test);
	struct kernel_clone_args args = { .flags = CLONE_VM | CLONE_SETTLS };
	struct task_struct *child;
	unsigned long inputs[2];
	unsigned int i;

	KUNIT_ASSERT_NOT_NULL(test, f);
	child = f->child;
	child->personality |= FDPIC_FUNCPTRS;
	inputs[0] = f->va + 64;
	inputs[1] = f->pa + 64;
	for (i = 0; i < ARRAY_SIZE(inputs); i++) {
		arm_svm_tls_reset(f);
		args.tls = inputs[i];
		KUNIT_ASSERT_EQ(test, arm_svm_clone_as_parent(f, &args, f->pa + 256), 0);
		KUNIT_EXPECT_EQ(test, task_thread_info(child)->tp_value[0], f->pa + 64);
		KUNIT_EXPECT_EQ(test, task_pt_regs(child)->ARM_r9, f->pa + 64);
		KUNIT_EXPECT_EQ(test, memcmp((void *)(f->pa + 64), f->initial,
					     sizeof(f->initial)), 0);
	}
}

static void arm_svm_clone_tls_refusal_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *f = arm_svm_tls_fixture(test);
	struct kernel_clone_args args = { .flags = CLONE_VM | CLONE_SETTLS };
	struct vm_area_struct *vma;
	struct task_struct *child;
	unsigned long inputs[5];
	unsigned int i;

	KUNIT_ASSERT_NOT_NULL(test, f);
	child = f->child;
	child->personality |= FDPIC_FUNCPTRS;
	inputs[0] = 0;
	inputs[1] = f->va + 65;
	inputs[2] = f->va + 2 * PAGE_SIZE - 16;
	inputs[3] = f->source + 64; /* Historical provenance is not current TLS. */
	inputs[4] = f->va + 4 * PAGE_SIZE;
	for (i = 0; i < ARRAY_SIZE(inputs); i++) {
		arm_svm_tls_reset(f);
		args.tls = inputs[i];
		KUNIT_EXPECT_LT(test, arm_svm_clone_as_parent(f, &args, f->pa + 256), 0);
		KUNIT_EXPECT_EQ(test, task_thread_info(child)->tp_value[0], f->source + 64);
		KUNIT_EXPECT_EQ(test, task_pt_regs(child)->ARM_r9, f->source + 64);
	}
	args.tls = f->va + 64;
	mmap_write_lock(child->mm);
	vma = vma_lookup(child->mm, f->va);
	vm_flags_clear(vma, VM_WRITE);
	mmap_write_unlock(child->mm);
	KUNIT_EXPECT_LT(test, arm_svm_clone_as_parent(f, &args, f->pa + 256), 0);
	mmap_write_lock(child->mm);
	vm_flags_set(vma, VM_WRITE | VM_SHARED);
	mmap_write_unlock(child->mm);
	KUNIT_EXPECT_EQ(test, arm_svm_clone_as_parent(f, &args, f->pa + 256), -EOPNOTSUPP);
	mmap_write_lock(child->mm);
	vm_flags_clear(vma, VM_SHARED);
	mmap_write_unlock(child->mm);
	KUNIT_EXPECT_EQ(test, task_pt_regs(child)->ARM_r9, f->source + 64);

	/* Non-FDPIC, era 3, and a shared-TCB clone keep their existing ABI. */
	args.tls = 0;
	child->personality &= ~FDPIC_FUNCPTRS;
	KUNIT_EXPECT_EQ(test, arm_svm_clone_as_parent(f, &args, f->pa + 256), 0);
	child->personality |= FDPIC_FUNCPTRS;
	child->mm->svm_abi_era = 3;
	KUNIT_EXPECT_EQ(test, arm_svm_clone_as_parent(f, &args, f->pa + 256), 0);
	child->mm->svm_abi_era = 2;
	args.flags = CLONE_VM;
	KUNIT_EXPECT_EQ(test, arm_svm_clone_as_parent(f, &args, f->pa + 256), 0);
	KUNIT_EXPECT_EQ(test, task_pt_regs(child)->ARM_r9, f->source + 64);
}

static void arm_svm_clone_tls_overlap_test(struct kunit *test)
{
	static const struct {
		int offset;
		int expected;
	} cases[] = {
		{ 0, -EINVAL }, { 16, -EINVAL }, { -16, -EINVAL },
		{ 44, -EINVAL }, { -44, -EINVAL }, { 48, 0 }, { -48, 0 },
	};
	struct arm_svm_tls_fixture *f = arm_svm_tls_fixture(test);
	struct kernel_clone_args args = { .flags = CLONE_VM | CLONE_SETTLS };
	struct task_struct *child;
	unsigned long bases[2], invalid[4], parent_tp;
	unsigned int i, coordinate, ready;
	u8 before[256];
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, f);
	child = f->child;
	f->child->personality |= FDPIC_FUNCPTRS;
	bases[0] = f->va + 128;
	bases[1] = f->pa + 128;
	invalid[0] = 0;
	invalid[1] = f->pa + 129;
	invalid[2] = f->source + 128;
	invalid[3] = f->va + 4 * PAGE_SIZE;
	for (ready = 0; ready < 2; ready++) {
		f->child->mm->svm_runtime_ready = ready;
		for (coordinate = 0; coordinate < ARRAY_SIZE(bases); coordinate++) {
			parent_tp = bases[coordinate];
			for (i = 0; i < ARRAY_SIZE(cases); i++) {
				arm_svm_tls_reset(f);
				memcpy(before, (void *)f->pa, sizeof(before));
				/* Mix parent VA/PA with the other child coordinate. */
				args.tls = bases[!coordinate] + cases[i].offset;
				ret = arm_svm_clone_as_parent(f, &args, parent_tp);
				KUNIT_EXPECT_EQ_MSG(test, ret, cases[i].expected,
						    "case=%u coordinate=%u ready=%u",
						    i, coordinate, ready);
				if (ret) {
					KUNIT_EXPECT_EQ(test, task_thread_info(child)->tp_value[0],
							f->source + 64);
					KUNIT_EXPECT_EQ(test, task_pt_regs(child)->ARM_r9,
							f->source + 64);
				}
				KUNIT_EXPECT_EQ(test, memcmp(before, (void *)f->pa,
							     sizeof(before)), 0);
			}
		}
	}
	args.tls = f->va + 64;
	for (i = 0; i < ARRAY_SIZE(invalid); i++) {
		arm_svm_tls_reset(f);
		KUNIT_EXPECT_LT(test, arm_svm_clone_as_parent(f, &args, invalid[i]), 0);
		KUNIT_EXPECT_EQ(test, task_thread_info(child)->tp_value[0], f->source + 64);
		KUNIT_EXPECT_EQ(test, task_pt_regs(child)->ARM_r9, f->source + 64);
	}
	/* Parent suspension retains the donor's vfork exception. */
	args.flags |= CLONE_VFORK;
	KUNIT_EXPECT_EQ(test, arm_svm_clone_as_parent(f, &args, f->pa + 64), 0);
	KUNIT_EXPECT_EQ(test, task_thread_info(child)->tp_value[0], f->pa + 64);
	KUNIT_EXPECT_EQ(test, task_pt_regs(child)->ARM_r9, f->pa + 64);
}

static void arm_svm_tls_tid_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *fixture = arm_svm_tls_fixture(test);
	struct kernel_clone_args args = {};
	struct task_struct *child;
	unsigned long *tcb;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	child = fixture->child;
	arm_svm_tls_reset(fixture);
	KUNIT_ASSERT_EQ(test, arm_svm_fork_prepare_tls_tid(child, &args), 0);
	tcb = (void *)(fixture->pa + 64);
	KUNIT_EXPECT_EQ(test, task_thread_info(child)->tp_value[0], fixture->pa + 64);
	KUNIT_EXPECT_EQ(test, task_thread_info(child)->tp_value[1], 0x1234UL);
	KUNIT_EXPECT_EQ(test, task_pt_regs(child)->ARM_r9, fixture->pa + 64);
	KUNIT_EXPECT_PTR_EQ(test, child->set_child_tid, (int __user *)(fixture->va + 16));
	KUNIT_EXPECT_PTR_EQ(test, child->clear_child_tid, (int __user *)(fixture->va + 20));
	KUNIT_EXPECT_EQ(test, tcb[1], svm_pagetable_user_root(child->mm->svm_pagetable));
	KUNIT_EXPECT_EQ(test, tcb[2], fixture->pa + 128);
	KUNIT_EXPECT_EQ(test, tcb[3], fixture->pa + 256);
	KUNIT_EXPECT_EQ(test, tcb[4], fixture->pa);
	KUNIT_EXPECT_EQ(test, tcb[6], fixture->pa + PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, tcb[7], 0UL);
	KUNIT_EXPECT_EQ(test, tcb[9], fixture->pa + 512);
	/* Ordinary pointers, raw addresses and scalar words keep their exact bits. */
	KUNIT_EXPECT_EQ(test, tcb[0], fixture->initial[0]);
	KUNIT_EXPECT_EQ(test, tcb[5], fixture->initial[5]);
	KUNIT_EXPECT_EQ(test, tcb[8], fixture->initial[8]);
	KUNIT_EXPECT_EQ(test, tcb[10], fixture->initial[10]);
	KUNIT_EXPECT_EQ(test, tcb[11], fixture->initial[11]);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)fixture->source, 0xa5, 2 * PAGE_SIZE), NULL);
	KUNIT_EXPECT_FALSE(test, child->mm->svm_runtime_ready);
	KUNIT_EXPECT_FALSE(test, svm_fork_enabled(child->mm));
}

static void arm_svm_tls_tid_refusal_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *fixture = arm_svm_tls_fixture(test);
	struct kernel_clone_args args = {};
	struct task_struct *child;
	struct vm_area_struct *vma;
	unsigned long *tcb;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	child = fixture->child;
	arm_svm_tls_reset(fixture);
	tcb = (void *)(fixture->pa + 64);
	/* A late TID failure must not seed even the otherwise valid TCB root. */
	child->clear_child_tid = (int __user *)0x10000010UL;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_prepare_tls_tid(child, &args), -ESTALE);
	KUNIT_EXPECT_EQ(test, memcmp(tcb, fixture->initial, sizeof(fixture->initial)), 0);
	KUNIT_EXPECT_EQ(test, task_thread_info(child)->tp_value[0], fixture->source + 64);
	KUNIT_EXPECT_EQ(test, task_pt_regs(child)->ARM_r9, fixture->source + 64);
	KUNIT_EXPECT_PTR_EQ(test, child->set_child_tid, (int __user *)(fixture->source + 16));
	arm_svm_tls_reset(fixture);
	task_thread_info(child)->tp_value[0] = fixture->source + 2 * PAGE_SIZE - 16;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_prepare_tls_tid(child, &args), -ESTALE);
	KUNIT_EXPECT_EQ(test, memcmp(tcb, fixture->initial, sizeof(fixture->initial)), 0);
	arm_svm_tls_reset(fixture);
	tcb[3] = 0x10000010UL;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_prepare_tls_tid(child, &args), -ESTALE);
	KUNIT_EXPECT_EQ(test, tcb[1], fixture->initial[1]);
	KUNIT_EXPECT_EQ(test, tcb[3], 0x10000010UL);
	arm_svm_tls_reset(fixture);
	mmap_write_lock(child->mm);
	vma = vma_lookup(child->mm, fixture->va);
	vm_flags_set(vma, VM_SHARED);
	mmap_write_unlock(child->mm);
	ret = arm_svm_fork_prepare_tls_tid(child, &args);
	mmap_write_lock(child->mm);
	vm_flags_clear(vma, VM_SHARED);
	mmap_write_unlock(child->mm);
	KUNIT_EXPECT_EQ(test, ret, -EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, memcmp(tcb, fixture->initial, sizeof(fixture->initial)), 0);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)fixture->source, 0xa5, 2 * PAGE_SIZE), NULL);
	KUNIT_EXPECT_FALSE(test, child->mm->svm_runtime_ready);
}

static void arm_svm_tls_tid_clone_vm_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *fixture = arm_svm_tls_fixture(test);
	struct kernel_clone_args args = { .flags = CLONE_VM };
	struct task_struct *child;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	child = fixture->child;
	arm_svm_tls_reset(fixture);
	/* Even an invalid inherited TCB is irrelevant on the unchanged shared path. */
	task_thread_info(child)->tp_value[0] = 1;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_prepare_tls_tid(child, &args), 0);
	args.flags |= CLONE_VFORK;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_prepare_tls_tid(child, &args), 0);
	KUNIT_EXPECT_EQ(test, task_thread_info(child)->tp_value[0], 1UL);
	KUNIT_EXPECT_EQ(test, task_pt_regs(child)->ARM_r9, fixture->source + 64);
	KUNIT_EXPECT_EQ(test,
			memcmp((void *)(fixture->pa + 64), fixture->initial,
			       sizeof(fixture->initial)), 0);
}

static void arm_svm_tls_bounds_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *fixture = arm_svm_tls_fixture(test);
	struct kernel_clone_args args = {};
	unsigned long before[12], *tcb;
	unsigned int i;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	tcb = (void *)(fixture->pa + 64);
	for (i = 0; i < 5; i++) {
		arm_svm_tls_reset(fixture);
		switch (i) {
		case 0:
			tcb[5] += 4; /* Canonical base disagrees with the PA span. */
			break;
		case 1:
			tcb[6] = tcb[4];
			break;
		case 2:
			tcb[6] = fixture->source + 2 * PAGE_SIZE + 4;
			break;
		case 3:
			tcb[9] = fixture->source + 2 * PAGE_SIZE - 32;
			break;
		case 4:
			tcb[10] = 0; /* A known altstack base needs a nonempty span. */
			break;
		}
		memcpy(before, tcb, sizeof(before));
		KUNIT_EXPECT_LT(test, arm_svm_fork_prepare_tls_tid(fixture->child, &args), 0);
		KUNIT_EXPECT_EQ(test, memcmp(tcb, before, sizeof(before)), 0);
		KUNIT_EXPECT_EQ(test, task_thread_info(fixture->child)->tp_value[0],
				fixture->source + 64);
	}
	arm_svm_tls_reset(fixture);
	tcb[2] = 0;
	tcb[3] = 0;
	tcb[4] = 0;
	tcb[5] = 0;
	tcb[6] = 0;
	tcb[9] = 0;
	KUNIT_ASSERT_EQ(test, arm_svm_fork_prepare_tls_tid(fixture->child, &args), 0);
	KUNIT_EXPECT_EQ(test, tcb[2], 0UL);
	KUNIT_EXPECT_EQ(test, tcb[3], 0UL);
	KUNIT_EXPECT_EQ(test, tcb[4], 0UL);
	KUNIT_EXPECT_EQ(test, tcb[6], 0UL);
	KUNIT_EXPECT_EQ(test, tcb[9], 0UL);
	KUNIT_EXPECT_EQ(test, tcb[10], fixture->initial[10]);
	KUNIT_EXPECT_FALSE(test, fixture->child->mm->svm_runtime_ready);
}

static void arm_svm_source_span_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *fixture = arm_svm_tls_fixture(test);
	struct svm_history *view, *draft;
	struct svm_allocator *allocator;
	struct vm_area_struct *vma;
	struct mm_struct *mm;
	unsigned long va = 0x1234, pa = 0x5678, collision;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	mm = fixture->child->mm;
	mmap_write_lock(mm);
	down_write(&nommu_region_sem);
	vma = vma_lookup(mm, fixture->va);
	/* A valid first PTE never licenses a hole in the remainder of the span. */
	ret = svm_pagetable_unmap(mm->svm_pagetable, fixture->va + PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, ret, 0);
	ret = svm_resolve_source_span(mm, fixture->source, 2 * PAGE_SIZE,
				      VM_READ, true, &va, &pa);
	KUNIT_EXPECT_EQ(test, ret, -ENOENT);
	KUNIT_EXPECT_EQ(test, va, 0x1234UL);
	KUNIT_EXPECT_EQ(test, pa, 0x5678UL);
	ret = svm_pagetable_map(mm->svm_pagetable, fixture->va + PAGE_SIZE,
				fixture->pa + PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, ret, 0);
	vma->vm_region->vm_usage++;
	ret = svm_resolve_source_span(mm, fixture->source, 48,
				      VM_READ | VM_WRITE, true, &va, &pa);
	vma->vm_region->vm_usage--;
	KUNIT_EXPECT_EQ(test, ret, -EOPNOTSUPP);
	vm_flags_clear(vma, VM_MAPPED_COPY);
	ret = svm_resolve_source_span(mm, fixture->source, 48,
				      VM_READ | VM_WRITE, true, &va, &pa);
	vm_flags_set(vma, VM_MAPPED_COPY);
	KUNIT_EXPECT_EQ(test, ret, -EOPNOTSUPP);
	/* The table can represent COW PTEs even when the runtime policy is off. */
	ret = svm_pagetable_set_cow(mm->svm_pagetable, fixture->va, PAGE_SIZE, true);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_TRUE(test, svm_pagetable_cow(mm->svm_pagetable, fixture->va));
	ret = svm_pagetable_set_cow(mm->svm_pagetable, fixture->va,
				    PAGE_SIZE, false);
	KUNIT_EXPECT_EQ(test, ret, 0);
	collision = vma->vm_region->vm_top - 1;
	up_write(&nommu_region_sem);
	mmap_write_unlock(mm);

	/* Reserve a byte outside the requested TCB, inside its retained backing. */
	allocator = svm_pagetable_allocator(mm->svm_pagetable);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = svm_history_reserve(draft, collision, 1, GFP_KERNEL);
	if (!ret)
		ret = svm_allocator_history_replace(allocator, draft);
	if (ret)
		svm_history_put(draft);
	KUNIT_ASSERT_EQ(test, ret, 0);
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	ret = svm_resolve_source_span(mm, fixture->source + 64, 48,
				      VM_READ | VM_WRITE, true, &va, &pa);
	KUNIT_EXPECT_EQ(test, ret, -EOPNOTSUPP);
	ret = svm_resolve_source_span(mm, fixture->source + 64, 48,
				      VM_READ | VM_WRITE, false, &va, &pa);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, va, fixture->va + 64);
	KUNIT_EXPECT_EQ(test, pa, fixture->pa + 64);
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
}

static void arm_svm_source_split_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *fixture = arm_svm_tls_fixture(test);
	struct mm_struct *mm;
	unsigned long va, pa;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	mm = fixture->child->mm;
	/* Exercise the real protection split while using this synthetic child mm. */
	mm->svm_runtime_ready = true;
	kthread_use_mm(mm);
	ret = sys_mprotect(fixture->va + PAGE_SIZE, PAGE_SIZE, PROT_READ);
	kthread_unuse_mm(mm);
	mm->svm_runtime_ready = false;
	KUNIT_ASSERT_EQ(test, ret, 0);
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	ret = svm_resolve_source_span(mm, fixture->source + PAGE_SIZE - 4, 8,
				      VM_READ, false, &va, &pa);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, va, fixture->va + PAGE_SIZE - 4);
	KUNIT_EXPECT_EQ(test, pa, fixture->pa + PAGE_SIZE - 4);
	va = 0x1234;
	pa = 0x5678;
	ret = svm_resolve_source_span(mm, fixture->source + PAGE_SIZE - 4, 8,
				      VM_WRITE, false, &va, &pa);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	KUNIT_EXPECT_EQ(test, va, 0x1234UL);
	KUNIT_EXPECT_EQ(test, pa, 0x5678UL);
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
}

static long arm_svm_test_munmap(struct mm_struct *mm, unsigned long address,
				unsigned long size)
{
	long ret;

	mm->svm_runtime_ready = true;
	kthread_use_mm(mm);
	ret = vm_munmap(address, size);
	kthread_unuse_mm(mm);
	mm->svm_runtime_ready = false;
	return ret;
}

static long arm_svm_test_mremap(struct mm_struct *mm, unsigned long address,
				unsigned long old_size, unsigned long new_size,
				unsigned long flags, unsigned long destination)
{
	long ret;

	mm->svm_runtime_ready = true;
	kthread_use_mm(mm);
	ret = sys_mremap(address, old_size, new_size, flags, destination);
	kthread_unuse_mm(mm);
	mm->svm_runtime_ready = false;
	return ret;
}

static void arm_svm_expect_source(struct kunit *test, struct mm_struct *mm,
				  unsigned long source, unsigned long size,
				  int expected, unsigned long expected_va,
				  unsigned long expected_pa)
{
	unsigned long va = 0x1234, pa = 0x5678;
	int ret;

	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	ret = svm_resolve_source_span(mm, source, size, VM_READ, false, &va, &pa);
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, expected);
	KUNIT_EXPECT_EQ(test, va, expected ? 0x1234UL : expected_va);
	KUNIT_EXPECT_EQ(test, pa, expected ? 0x5678UL : expected_pa);
}

struct arm_svm_retired_provider {
	unsigned long candidate;
	unsigned int calls;
	unsigned int releases;
};

static void *arm_svm_retired_allocate(void *context, size_t size, gfp_t gfp,
				      enum svm_allocation_kind kind)
{
	struct arm_svm_retired_provider *provider = context;

	return provider->calls++ ? NULL : (void *)provider->candidate;
}

static void arm_svm_retired_release(void *context, void *address, size_t size,
				    enum svm_allocation_kind kind)
{
	struct arm_svm_retired_provider *provider = context;

	/* The candidate is KUnit-owned; record provider release without freeing it. */
	provider->releases++;
}

static const struct svm_allocator_ops arm_svm_retired_ops = {
	.allocate = arm_svm_retired_allocate,
	.release = arm_svm_retired_release,
};

static void arm_svm_history_munmap_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *fixture = arm_svm_tls_fixture(test);
	struct arm_svm_retired_provider provider;
	struct svm_history *view, *draft;
	struct svm_allocator *allocator, *probe;
	struct mm_struct *mm;
	unsigned long target;
	void *candidate;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	mm = fixture->child->mm;
	KUNIT_EXPECT_EQ(test, arm_svm_test_munmap(mm, fixture->va + 1, PAGE_SIZE),
			-EINVAL);
	ret = arm_svm_test_mremap(mm, fixture->va, 2 * PAGE_SIZE, 2 * PAGE_SIZE,
				  MREMAP_FIXED | MREMAP_MAYMOVE, fixture->va + PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, ret, -EINVAL);
	arm_svm_expect_source(test, mm, fixture->source, 2 * PAGE_SIZE, 0,
			      fixture->va, fixture->pa);
	ret = arm_svm_test_munmap(mm, fixture->va + PAGE_SIZE, PAGE_SIZE);
	KUNIT_ASSERT_EQ(test, ret, 0);
	arm_svm_expect_source(test, mm, fixture->source, PAGE_SIZE, 0,
			      fixture->va, fixture->pa);
	arm_svm_expect_source(test, mm, fixture->source + PAGE_SIZE, PAGE_SIZE,
			      -ESTALE, 0, 0);
	mmap_read_lock(mm);
	ret = svm_pagetable_lookup(mm->svm_pagetable, fixture->va + PAGE_SIZE, &target);
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, -ENOENT);
	allocator = svm_pagetable_allocator(mm->svm_pagetable);
	ret = svm_allocator_reserved_overlap(allocator, fixture->source + PAGE_SIZE,
					     PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, ret, 1);

	/* Feed the retired physical source back through a deterministic provider. */
	provider = (struct arm_svm_retired_provider) {
		.candidate = fixture->source + PAGE_SIZE,
	};
	ret = svm_allocator_create_with_ops(&svm_allocator_default_limits,
					    &arm_svm_retired_ops, &provider, &probe);
	KUNIT_ASSERT_EQ(test, ret, 0);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (!ret) {
		ret = svm_allocator_history_replace(probe, draft);
		if (ret)
			svm_history_put(draft);
	}
	if (ret) {
		svm_allocator_destroy(probe);
		KUNIT_FAIL(test, "could not copy post-munmap history: %d", ret);
		return;
	}
	candidate = svm_allocator_alloc_exact(probe, PAGE_SIZE, GFP_KERNEL);
	KUNIT_EXPECT_TRUE(test, IS_ERR(candidate));
	KUNIT_EXPECT_EQ(test, PTR_ERR(candidate), -ENOMEM);
	KUNIT_EXPECT_EQ(test, provider.calls, 2U);
	KUNIT_EXPECT_EQ(test, provider.releases, 0U);
	svm_allocator_destroy(probe);
	KUNIT_EXPECT_EQ(test, provider.releases, 1U);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)fixture->source, 0xa5, 2 * PAGE_SIZE), NULL);
	KUNIT_EXPECT_FALSE(test, mm->svm_runtime_ready);
}

static void arm_svm_history_move_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *fixture = arm_svm_tls_fixture(test);
	struct mm_struct *mm;
	unsigned long destination, target;
	long ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	mm = fixture->child->mm;
	destination = fixture->va + 8 * PAGE_SIZE;
	ret = arm_svm_test_mremap(mm, fixture->va, 2 * PAGE_SIZE, 2 * PAGE_SIZE,
				  MREMAP_FIXED | MREMAP_MAYMOVE, destination);
	KUNIT_ASSERT_EQ(test, ret, (long)destination);
	arm_svm_expect_source(test, mm, fixture->source, 2 * PAGE_SIZE, 0,
			      destination, fixture->pa);
	mmap_read_lock(mm);
	ret = svm_pagetable_lookup(mm->svm_pagetable, fixture->va, &target);
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, -ENOENT);
	ret = arm_svm_test_mremap(mm, destination, 2 * PAGE_SIZE, PAGE_SIZE, 0, 0);
	KUNIT_ASSERT_EQ(test, ret, (long)destination);
	arm_svm_expect_source(test, mm, fixture->source, PAGE_SIZE, 0,
			      destination, fixture->pa);
	arm_svm_expect_source(test, mm, fixture->source + PAGE_SIZE, PAGE_SIZE,
			      -ESTALE, 0, 0);
	ret = svm_allocator_reserved_overlap(svm_pagetable_allocator(mm->svm_pagetable),
					     fixture->source + PAGE_SIZE, PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, ret, 1L);
	KUNIT_EXPECT_FALSE(test, mm->svm_runtime_ready);
}

static void arm_svm_history_replace_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *fixture = arm_svm_tls_fixture(test);
	struct svm_history *view, *draft;
	struct svm_allocator *allocator;
	struct mm_struct *mm;
	unsigned long destination, replaced;
	long ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	mm = fixture->child->mm;
	replaced = (unsigned long)kunit_kmalloc(test, 2 * PAGE_SIZE, GFP_KERNEL);
	KUNIT_ASSERT_NE(test, replaced, 0UL);
	mm->svm_runtime_ready = true;
	kthread_use_mm(mm);
	destination = vm_mmap(NULL, 0, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(mm);
	mm->svm_runtime_ready = false;
	KUNIT_ASSERT_FALSE(test, IS_ERR_VALUE(destination));
	allocator = svm_pagetable_allocator(mm->svm_pagetable);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = svm_history_add(draft, replaced, destination, 2 * PAGE_SIZE, GFP_KERNEL);
	if (!ret)
		ret = svm_allocator_history_replace(allocator, draft);
	if (ret)
		svm_history_put(draft);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = arm_svm_test_mremap(mm, fixture->va, 2 * PAGE_SIZE, 2 * PAGE_SIZE,
				  MREMAP_FIXED | MREMAP_MAYMOVE, destination);
	KUNIT_ASSERT_EQ(test, ret, (long)destination);
	arm_svm_expect_source(test, mm, fixture->source, 2 * PAGE_SIZE, 0,
			      destination, fixture->pa);
	arm_svm_expect_source(test, mm, replaced, 2 * PAGE_SIZE, -ESTALE, 0, 0);
	ret = svm_allocator_reserved_overlap(allocator, replaced, 2 * PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, ret, 1L);
	KUNIT_EXPECT_FALSE(test, mm->svm_runtime_ready);
}

static void arm_svm_history_usercopy_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *fixture = arm_svm_tls_fixture(test);
	struct mm_struct *mm;
	struct vm_area_struct *vma;
	unsigned long left;
	u32 value = 0x12345678, read = 0;
	char bytes[16];

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	mm = fixture->child->mm;
	mmap_write_lock(mm);
	vma = vma_lookup(mm, fixture->va);
	vm_flags_clear(vma, VM_ARM_SVM_NATIVE_ALIAS);
	mm->svm_runtime_ready = true;
	mmap_write_unlock(mm);
	memcpy((void *)fixture->pa, &value, sizeof(value));
	memset((void *)(fixture->pa + PAGE_SIZE - 8), 0x3c, sizeof(bytes));
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	KUNIT_EXPECT_TRUE(test, arm_svm_validate_user_locked(mm, fixture->source,
							     sizeof(value), false));
	left = arm_svm_copy_user_locked(mm, &read, fixture->source,
					sizeof(read), false, false);
	KUNIT_EXPECT_EQ(test, left, 0UL);
	KUNIT_EXPECT_EQ(test, read, value);
	left = arm_svm_copy_user_locked(mm, bytes, fixture->source + PAGE_SIZE - 8,
					sizeof(bytes), false, false);
	KUNIT_EXPECT_EQ(test, left, 0UL);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv(bytes, 0x3c, sizeof(bytes)), NULL);
	/* A current raw PA still needs the original native alias/pin policy. */
	read = 0;
	left = arm_svm_copy_user_locked(mm, &read, fixture->pa,
					sizeof(read), false, false);
	KUNIT_EXPECT_EQ(test, left, (unsigned long)sizeof(read));
	KUNIT_EXPECT_EQ(test, read, 0U);
	value = 0x89abcdef;
	left = arm_svm_copy_user_locked(mm, &value, fixture->source,
					sizeof(value), true, false);
	KUNIT_EXPECT_EQ(test, left, 0UL);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)fixture->pa), value);
	left = arm_svm_copy_user_locked(mm, NULL, fixture->source + 96,
					12, true, true);
	KUNIT_EXPECT_EQ(test, left, 0UL);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)(fixture->pa + 96), 0, 12), NULL);
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)fixture->source, 0xa5, 2 * PAGE_SIZE), NULL);
	mm->svm_runtime_ready = false;
}

static void arm_svm_history_usercopy_stale_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *fixture = arm_svm_tls_fixture(test);
	struct svm_history *view, *draft;
	struct svm_allocator *allocator;
	struct mm_struct *mm;
	unsigned long root, left;
	u32 value = 0x12345678;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	mm = fixture->child->mm;
	allocator = svm_pagetable_allocator(mm->svm_pagetable);
	root = svm_pagetable_user_root(mm->svm_pagetable);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = svm_history_reserve(draft, root, sizeof(value), GFP_KERNEL);
	if (!ret)
		ret = svm_allocator_history_replace(allocator, draft);
	if (ret)
		svm_history_put(draft);
	KUNIT_ASSERT_EQ(test, ret, 0);
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	/* A retired/reserved source wins even over the table-read native window. */
	left = arm_svm_copy_user_locked(mm, &value, root, sizeof(value), false, false);
	KUNIT_EXPECT_EQ(test, left, (unsigned long)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, 0x12345678U);
	memset((void *)(fixture->pa + 2 * PAGE_SIZE - 4), 0x3c, 4);
	left = arm_svm_copy_user_locked(mm, &value,
					fixture->source + 2 * PAGE_SIZE - 2,
					sizeof(value), true, false);
	KUNIT_EXPECT_EQ(test, left, (unsigned long)sizeof(value));
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)(fixture->pa + 2 * PAGE_SIZE - 4),
					     0x3c, 4), NULL);
	KUNIT_EXPECT_FALSE(test, arm_svm_validate_user_locked(mm,
							      fixture->source + 2 * PAGE_SIZE - 2,
							      sizeof(value), true));
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	/* Inject an inconsistent PTE: history must not turn it into parent access. */
	mmap_write_lock(mm);
	ret = svm_pagetable_replace_range(mm->svm_pagetable, fixture->va,
					  fixture->source, PAGE_SIZE, PAGE_SIZE);
	mmap_write_unlock(mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	left = arm_svm_copy_user_locked(mm, &value, fixture->source,
					sizeof(value), true, false);
	KUNIT_EXPECT_EQ(test, left, (unsigned long)sizeof(value));
	KUNIT_EXPECT_FALSE(test, arm_svm_validate_user_locked(mm, fixture->source,
							      sizeof(value), false));
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	mmap_write_lock(mm);
	ret = svm_pagetable_replace_range(mm->svm_pagetable, fixture->va,
					  fixture->pa, PAGE_SIZE, PAGE_SIZE);
	mmap_write_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)fixture->source, 0xa5, 2 * PAGE_SIZE), NULL);
}

static void arm_svm_history_gup_remote_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *fixture = arm_svm_tls_fixture(test);
	struct mm_struct *mm;
	struct page *page = NULL;
	u32 value = 0x12345678, read = 0;
	long nr;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	mm = fixture->child->mm;
	mm->svm_runtime_ready = true;
	memcpy((void *)fixture->pa, &value, sizeof(value));
	kthread_use_mm(mm);
	mmap_read_lock(mm);
	nr = get_user_pages(fixture->source + PAGE_SIZE + 8, 1, 0, &page);
	mmap_read_unlock(mm);
	kthread_unuse_mm(mm);
	KUNIT_EXPECT_EQ(test, nr, 1L);
	if (nr == 1) {
		KUNIT_EXPECT_PTR_EQ(test, page, virt_to_page((void *)(fixture->pa + PAGE_SIZE)));
		put_page(page);
	}
	ret = access_remote_vm(mm, fixture->source, &read, sizeof(read), 0);
	KUNIT_EXPECT_EQ(test, ret, (int)sizeof(read));
	KUNIT_EXPECT_EQ(test, read, value);
	value = 0x89abcdef;
	ret = access_remote_vm(mm, fixture->source, &value, sizeof(value), FOLL_WRITE);
	KUNIT_EXPECT_EQ(test, ret, (int)sizeof(value));
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)fixture->pa), value);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)fixture->source, 0xa5, 2 * PAGE_SIZE), NULL);
	mm->svm_runtime_ready = false;
}

static void arm_svm_remote_string_test(struct kunit *test)
{
	struct arm_svm_tls_fixture *fixture = arm_svm_tls_fixture(test);
	struct svm_allocator *allocator;
	struct svm_history *view, *draft;
	struct mm_struct *mm, *split_mm;
	struct page *held_page = NULL;
	unsigned long replacement, second_pa, first_pa, split_va;
	char text[32];
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	mm = fixture->child->mm;
	mm->svm_runtime_ready = true;
	strscpy((void *)fixture->pa, "child-string", sizeof(text));
	ret = copy_remote_mm_str(mm, fixture->source, text, sizeof(text), 0);
	KUNIT_EXPECT_EQ(test, ret, 12);
	KUNIT_EXPECT_STREQ(test, text, "child-string");
	ret = copy_remote_mm_str(mm, fixture->va, text, sizeof(text), 0);
	KUNIT_EXPECT_EQ(test, ret, 12);
	KUNIT_EXPECT_STREQ(test, text, "child-string");
	/* The maximum is not accessed when NUL precedes retired source bytes. */
	allocator = svm_pagetable_allocator(mm->svm_pagetable);
	mmap_write_lock(mm);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (!ret) {
		ret = svm_history_retire(draft, fixture->va + 16, 16, GFP_KERNEL);
		if (!ret)
			ret = svm_allocator_history_replace(allocator, draft);
		if (ret)
			svm_history_put(draft);
	}
	mmap_write_unlock(mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = copy_remote_mm_str(mm, fixture->source, text, sizeof(text), 0);
	KUNIT_EXPECT_EQ(test, ret, 12);
	KUNIT_EXPECT_STREQ(test, text, "child-string");
	ret = copy_remote_mm_str(mm, fixture->va, text, sizeof(text), 0);
	KUNIT_EXPECT_EQ(test, ret, 12);
	KUNIT_EXPECT_STREQ(test, text, "child-string");
	ret = copy_remote_mm_str(mm, fixture->source, text, 8, 0);
	KUNIT_EXPECT_EQ(test, ret, 7);
	KUNIT_EXPECT_STREQ(test, text, "child-s");
	ret = copy_remote_mm_str(mm, fixture->source, text, 1, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, text[0], '\0');
	text[0] = 'z';
	ret = copy_remote_mm_str(mm, fixture->source, text, 0, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, text[0], 'z');
	/* Reaching the retired suffix must fail rather than read a native alias. */
	memset((void *)fixture->pa, 'x', 16);
	ret = copy_remote_mm_str(mm, fixture->source, text, sizeof(text), 0);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv(text, 'x', 16), NULL);
	KUNIT_EXPECT_EQ(test, text[16], '\0');
	/* Read each side of a real VMA split, including forced MAYREAD access. */
	strscpy((void *)(fixture->pa + PAGE_SIZE - 4), "split-string", sizeof(text));
	kthread_use_mm(mm);
	ret = sys_mprotect(fixture->va + PAGE_SIZE, PAGE_SIZE, PROT_READ);
	kthread_unuse_mm(mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = copy_remote_mm_str(mm, fixture->source + PAGE_SIZE - 4,
				 text, sizeof(text), 0);
	KUNIT_EXPECT_EQ(test, ret, 12);
	KUNIT_EXPECT_STREQ(test, text, "split-string");
	kthread_use_mm(mm);
	ret = sys_mprotect(fixture->va + PAGE_SIZE, PAGE_SIZE, PROT_NONE);
	kthread_unuse_mm(mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = copy_remote_mm_str(mm, fixture->source + PAGE_SIZE - 4,
				 text, sizeof(text), FOLL_FORCE);
	KUNIT_EXPECT_EQ(test, ret, 12);
	KUNIT_EXPECT_STREQ(test, text, "split-string");
	mm->svm_runtime_ready = false;
	/* Build noncontiguous backing before this independent mm gets history. */
	split_mm = arm_svm_test_mm(test);
	KUNIT_ASSERT_NOT_NULL(test, split_mm);
	split_mm->svm_abi_era = 2;
	split_mm->svm_tcb_size = 48;
	KUNIT_ASSERT_EQ(test, arm_svm_prepare_exec(split_mm), 0);
	split_mm->svm_runtime_ready = true;
	kthread_use_mm(split_mm);
	split_va = vm_mmap(NULL, 0, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE,
			   MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(split_mm);
	KUNIT_ASSERT_FALSE(test, IS_ERR_VALUE(split_va));
	mmap_read_lock(split_mm);
	ret = svm_pagetable_lookup(split_mm->svm_pagetable, split_va, &first_pa);
	if (!ret)
		ret = svm_pagetable_lookup(split_mm->svm_pagetable,
					   split_va + PAGE_SIZE, &second_pa);
	if (!ret) {
		held_page = virt_to_page((void *)second_pa);
		get_page(held_page);
	}
	mmap_read_unlock(split_mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	kthread_use_mm(split_mm);
	replacement = vm_mmap(NULL, split_va + PAGE_SIZE, PAGE_SIZE,
			      PROT_READ | PROT_WRITE,
			      MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(split_mm);
	put_page(held_page);
	KUNIT_ASSERT_EQ(test, replacement, split_va + PAGE_SIZE);
	mmap_read_lock(split_mm);
	ret = svm_pagetable_lookup(split_mm->svm_pagetable, split_va, &first_pa);
	if (!ret)
		ret = svm_pagetable_lookup(split_mm->svm_pagetable, replacement, &second_pa);
	mmap_read_unlock(split_mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_NE(test, second_pa, first_pa + PAGE_SIZE);
	allocator = svm_pagetable_allocator(split_mm->svm_pagetable);
	KUNIT_ASSERT_NOT_NULL(test, allocator);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (!ret) {
		ret = svm_history_add(draft, fixture->source, split_va,
				      2 * PAGE_SIZE, GFP_KERNEL);
		if (!ret)
			ret = svm_allocator_history_replace(allocator, draft);
		if (ret)
			svm_history_put(draft);
	}
	KUNIT_ASSERT_EQ(test, ret, 0);
	memcpy((void *)(first_pa + PAGE_SIZE - 4), "spli", 4);
	strscpy((void *)second_pa, "t-string", sizeof(text));
	ret = copy_remote_mm_str(split_mm, fixture->source + PAGE_SIZE - 4,
				 text, sizeof(text), 0);
	KUNIT_EXPECT_EQ(test, ret, 12);
	KUNIT_EXPECT_STREQ(test, text, "split-string");
	ret = copy_remote_mm_str(split_mm, split_va + PAGE_SIZE - 4,
				 text, sizeof(text), 0);
	KUNIT_EXPECT_EQ(test, ret, 12);
	KUNIT_EXPECT_STREQ(test, text, "split-string");
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)fixture->source, 0xa5, 2 * PAGE_SIZE), NULL);
	split_mm->svm_runtime_ready = false;
}

static void arm_svm_exec_prepare_test(struct kunit *test)
{
	struct mm_struct *mm = arm_svm_test_mm(test);
	unsigned long start, size, user_start, user_size;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, mm);
	ret = arm_svm_prepare_exec(mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, mm->context.svm_table);
	KUNIT_EXPECT_PTR_EQ(test, mm->svm_pagetable,
			    arm_svm_mm_pagetable(mm));
	arm_svm_table_bounds(mm->context.svm_table, &start, &size);
	arm_svm_table_user_bounds(mm->context.svm_table, &user_start,
				  &user_size);
	KUNIT_EXPECT_EQ(test, size, SZ_512K);
	KUNIT_EXPECT_EQ(test, svm_pagetable_user_root(mm->svm_pagetable),
			start + PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, user_start, start + PAGE_SIZE - SVM_STACK_HEADER_SIZE);
	KUNIT_EXPECT_EQ(test, user_size, size - PAGE_SIZE + SVM_STACK_HEADER_SIZE);
	mm->svm_abi_era = 3;
	KUNIT_EXPECT_TRUE(test, svm_mmap_bootstrap(mm));
	KUNIT_EXPECT_TRUE(test, svm_mmap_enabled(mm));
	KUNIT_EXPECT_FALSE(test, svm_fork_enabled(mm));
}

static void arm_svm_mpu_bank_test(struct kunit *test)
{
	struct mpu_rgn_info bank = {};
	struct mpu_rgn_info before;
	int ret;

	/* The table/header bank is read-only and XN; lower prefix is excluded. */
	KUNIT_ASSERT_EQ(test, pmsav8_svm_add_user_region(&bank, 2,
							 0x20000fe0, 0x20004000, VM_READ), 0);
	KUNIT_EXPECT_EQ(test, bank.used, 1U);
	KUNIT_EXPECT_EQ(test, bank.rgns[0].prbar,
			(u32)(0x20000fe0 | PMSAv8_AP_PL1RO_PL0RO |
			     PMSAv8_RGN_SHARED | PMSAv8_BAR_XN));
	KUNIT_EXPECT_EQ(test, bank.rgns[0].prlar,
			(u32)(0x20003fe0 | PMSAv8_LAR_IDX(PMSAv8_RGN_NORMAL) |
			     PMSAv8_LAR_EN));
	before = bank;
	ret = pmsav8_svm_add_user_region(&bank, 2, 0x20002000, 0x20003000,
					 VM_READ | VM_WRITE);
	KUNIT_EXPECT_EQ(test, ret, -EEXIST);
	KUNIT_EXPECT_EQ(test, memcmp(&bank, &before, sizeof(bank)), 0);
	KUNIT_EXPECT_EQ(test, pmsav8_svm_add_user_region(&bank, 2,
							 0x20004001, 0x20005000, VM_READ), -EINVAL);
	KUNIT_EXPECT_EQ(test, pmsav8_svm_add_user_region(&bank, 2,
							 0x20004000, 0x20004000, VM_READ), -EINVAL);
	KUNIT_EXPECT_EQ(test, memcmp(&bank, &before, sizeof(bank)), 0);
	ret = pmsav8_svm_add_user_region(&bank, 2, 0x20004000, 0x20005000,
					 VM_READ | VM_WRITE);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, bank.rgns[1].prbar,
			(u32)(0x20004000 | PMSAv8_AP_PL1RW_PL0RW |
			     PMSAv8_RGN_SHARED | PMSAv8_BAR_XN));
	before = bank;
	KUNIT_EXPECT_EQ(test, pmsav8_svm_add_user_region(&bank, 2,
							 0x20005000, 0x20006000, VM_READ | VM_EXEC),
			-ENOSPC);
	KUNIT_EXPECT_EQ(test, memcmp(&bank, &before, sizeof(bank)), 0);
	KUNIT_EXPECT_EQ(test, pmsav8_svm_add_user_region(&bank, 2,
							 0x20005000, 0x20006000, 0), 0);
	KUNIT_EXPECT_EQ(test, memcmp(&bank, &before, sizeof(bank)), 0);
	memset(&bank, 0, sizeof(bank));
	KUNIT_ASSERT_EQ(test, pmsav8_svm_add_user_region(&bank, 1,
							 0x20005000, 0x20006000, VM_READ | VM_EXEC),
			0);
	KUNIT_EXPECT_EQ(test, bank.rgns[0].prbar,
			(u32)(0x20005000 | PMSAv8_AP_PL1RO_PL0RO |
			     PMSAv8_RGN_SHARED));
}

static void arm_svm_usercopy_prctl_test(struct kunit *test)
{
	struct mm_struct *mm;
	struct svm_pagetable *pt;
	unsigned long pa, va, next, ro, physical, root, value;
	unsigned long saved_tp;
	const char __user *pointer_value = NULL;
	u64 wide = 0;
	u8 input[8] = { 1, 2, 3, 4, 5, 6, 7, 8 }, output[8];
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	mm = arm_svm_test_mm(test);
	KUNIT_ASSERT_NOT_NULL(test, mm);
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	KUNIT_ASSERT_EQ(test, arm_svm_prepare_exec(mm), 0);
	pt = mm->svm_pagetable;
	root = svm_pagetable_user_root(pt);
	saved_tp = current_thread_info()->tp_value[0];
	kthread_use_mm(mm);
	pa = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(pa)) {
		KUNIT_FAIL(test, "bootstrap mmap failed: %ld", (long)pa);
		goto out;
	}
	mmap_read_lock(mm);
	ret = svm_pagetable_reverse_lookup(pt, pa, PAGE_SIZE, &va);
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, va, ARM_SVM_VA_BASE);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_GET_SVM_L1_TABLE, pa, 0, 0, 0), 0);
	KUNIT_EXPECT_EQ(test, *(unsigned long *)pa, root);
	KUNIT_EXPECT_EQ(test, get_user(pointer_value,
				       (const char __user * const __user *)pa), 0);
	KUNIT_EXPECT_PTR_EQ(test, pointer_value, (const char __user *)root);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_GET_SVM_L1_TABLE, pa, 1, 0, 0),
			-EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_GET_SVM_L1_TABLE, root, 0, 0, 0),
			-EFAULT);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, pa, PAGE_SIZE,
					     pa + 8, 0), 0);
	KUNIT_EXPECT_EQ(test, *(unsigned long *)(pa + 8), va);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, pa, PAGE_SIZE + 1,
					     pa + 8, 0), -ERANGE);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, pa, 1, 0, 0), -EFAULT);
	KUNIT_EXPECT_FALSE(test, mm->svm_runtime_ready);
	current_thread_info()->tp_value[0] = 0;
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_INSTALL_L1_TLS, 4, 0, 0, 0),
			-EFAULT);
	current_thread_info()->tp_value[0] = pa;
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_INSTALL_L1_TLS, 48, 0, 0, 0),
			-EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_INSTALL_L1_TLS, 1, 0, 0, 0),
			-EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_INSTALL_L1_TLS, 4, 1, 0, 0),
			-EINVAL);
	KUNIT_EXPECT_FALSE(test, mm->svm_runtime_ready);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_INSTALL_L1_TLS, 4, 0, 0, 0), 0);
	KUNIT_EXPECT_EQ(test, *(unsigned long *)(pa + 4), root);
	KUNIT_EXPECT_TRUE(test, mm->svm_runtime_ready);
	/* Runtime readiness enables the eager private-fork backend. */
	KUNIT_EXPECT_TRUE(test, svm_fork_enabled(mm));
	next = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
		       MAP_PRIVATE | MAP_ANONYMOUS, 0);
	ro = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(next) || IS_ERR_VALUE(ro)) {
		KUNIT_FAIL(test, "runtime mmap failed");
		goto out;
	}
	KUNIT_EXPECT_EQ(test, next, va + PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, ro, next + PAGE_SIZE);
	mmap_read_lock(mm);
	ret = svm_pagetable_lookup(pt, next, &physical);
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, copy_to_user((void __user *)next, input, sizeof(input)), 0UL);
	KUNIT_EXPECT_EQ(test, memcmp((void *)physical, input, sizeof(input)), 0);
	KUNIT_EXPECT_EQ(test, copy_from_user(output, (void __user *)next, sizeof(output)), 0UL);
	KUNIT_EXPECT_EQ(test, memcmp(input, output, sizeof(input)), 0);
	/* Only bootstrap aliases keep native PA acceptance after registration. */
	KUNIT_EXPECT_EQ(test, raw_copy_from_user(output, (void __user *)physical, 8), 8UL);
	KUNIT_EXPECT_EQ(test, copy_to_user((void __user *)(next + PAGE_SIZE - 4), input, 8),
			4UL);
	KUNIT_EXPECT_EQ(test, copy_to_user((void __user *)ro, input, 8), 8UL);
	KUNIT_EXPECT_EQ(test, clear_user((void __user *)next, 8), 0UL);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)physical, 0, 8), NULL);
	KUNIT_EXPECT_EQ(test, raw_copy_to_user((void __user *)root, input, 4), 4UL);
	KUNIT_EXPECT_EQ(test, raw_copy_from_user(output, (void __user *)root, 4), 0UL);
	KUNIT_EXPECT_EQ(test, get_user(value, (u32 __user *)(root - 4)), 0);
	KUNIT_EXPECT_EQ(test, value, (unsigned long)SVM_STACK_HEADER_STAMP);
	KUNIT_EXPECT_EQ(test, put_user(0U, (u32 __user *)(root - 4)), -EFAULT);
	KUNIT_EXPECT_EQ(test, get_user(value, (u32 __user *)(root - 36)), -EFAULT);
	value = ~0UL;
	KUNIT_EXPECT_EQ(test, get_user(value, (unsigned long __user *)(root - PAGE_SIZE)),
			-EFAULT);
	KUNIT_EXPECT_EQ(test, value, 0UL);
	KUNIT_EXPECT_EQ(test, put_user(123UL, (unsigned long __user *)next), 0);
	KUNIT_EXPECT_EQ(test, *(unsigned long *)physical, 123UL);
	KUNIT_EXPECT_EQ(test, get_user(value, (const unsigned long __user *)next), 0);
	KUNIT_EXPECT_EQ(test, value, 123UL);
	KUNIT_EXPECT_EQ(test, put_user(0xabU, (u8 __user *)next), 0);
	KUNIT_EXPECT_EQ(test, get_user(value, (const u8 __user *)next), 0);
	KUNIT_EXPECT_EQ(test, value, 0xabUL);
	KUNIT_EXPECT_EQ(test, put_user(0x12345678abcdef01ULL, (u64 __user *)(next + 8)), 0);
	KUNIT_EXPECT_EQ(test, get_user(wide, (const u64 __user *)(next + 8)), 0);
	KUNIT_EXPECT_EQ(test, wide, 0x12345678abcdef01ULL);
	memcpy((void *)physical, input, sizeof(input));
	memset(output, 0, sizeof(output));
	arm_svm_usercopy_contention(test, mm, next, output, false, true);
	KUNIT_EXPECT_EQ(test, memcmp(input, output, sizeof(input)), 0);
	arm_svm_usercopy_contention(test, mm, next, input, true, false);
	KUNIT_EXPECT_EQ(test, memcmp((void *)physical, input, sizeof(input)), 0);
	mmap_write_lock(mm);
	KUNIT_EXPECT_EQ(test, arm_svm_copy_user_nofault(output, next, 8, false, false),
			8UL);
	mmap_write_unlock(mm);
	down_write(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, arm_svm_copy_user_nofault(output, next, 8, false, false),
			8UL);
	up_write(&nommu_region_sem);
out:
	current_thread_info()->tp_value[0] = saved_tp;
	kthread_unuse_mm(mm);
}

static long arm_svm_test_registry_call(unsigned long buffer,
				       struct pr_svm_module_registry *request)
{
	long ret;

	memcpy((void *)buffer, request, sizeof(*request));
	ret = arch_svm_prctl(PR_SVM_MODULE_REGISTRY, buffer, sizeof(*request), 0, 0);
	memcpy(request, (void *)buffer, sizeof(*request));
	return ret;
}

/* The literal donor ABI keeps this negative-before case buildable before06. */
static void arm_svm_legacy_got_test(struct kunit *test)
{
	enum { legacy = 0x53764d06, module = 1, pool = 2 };
	struct { u64 dev, ino; u32 flags, reserved; } identity = { 0 };
	struct mm_struct *mm;
	unsigned long pa, address, got, va, backing;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	static_assert(sizeof(identity) == 24);
	mm = arm_svm_test_mm(test);
	KUNIT_ASSERT_NOT_NULL(test, mm);
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	KUNIT_ASSERT_EQ(test, arm_svm_prepare_exec(mm), 0);
	kthread_use_mm(mm);
	pa = vm_mmap(NULL, 0, 4 * PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(pa)) {
		KUNIT_FAIL(test, "legacy GOT mmap failed");
		goto out;
	}
	address = pa + PAGE_SIZE - sizeof(identity) / 2;
	got = pa + 2 * PAGE_SIZE + 256;
	memcpy((void *)address, &identity, sizeof(identity));
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(legacy, got, got + 4, module, 0x70008000),
			-EFAULT);
	KUNIT_EXPECT_PTR_EQ(test, svm_pagetable_registry(mm->svm_pagetable), NULL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(legacy, got, got + 4, module, address), 0L);
	KUNIT_EXPECT_TRUE(test, svm_registry_active(svm_pagetable_registry(mm->svm_pagetable)));
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(legacy, got, got + 4, module, address), 0L);
	identity.flags = 1; /* MAIN dev/ino is checked before idempotency. */
	memcpy((void *)address, &identity, sizeof(identity));
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(legacy, got, got + 4, module, address), -ESTALE);
	identity.flags = 0;
	identity.reserved = 1;
	memcpy((void *)address, &identity, sizeof(identity));
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(legacy, got, got + 4, module, address), -EINVAL);
	identity.reserved = 0;
	memcpy((void *)address, &identity, sizeof(identity));
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(legacy, got + 1, got + 5, module, 0), -EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(legacy, got, got + 8, module, 0), -EEXIST);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(legacy, pa + 3 * PAGE_SIZE,
					     pa + 4 * PAGE_SIZE, pool, address), -EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(legacy, pa + 3 * PAGE_SIZE,
					     pa + 4 * PAGE_SIZE, pool, 0), 0L);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(legacy, pa + 3 * PAGE_SIZE + 4,
					     pa + 4 * PAGE_SIZE + 4, pool, 0), -EINVAL);
	/* Optional identity must be completely owned, even for an existing row. */
	mmap_write_lock(mm);
	down_read(&nommu_region_sem);
	ret = svm_pagetable_user_reverse_lookup(mm->svm_pagetable, pa + PAGE_SIZE,
						PAGE_SIZE, &va);
	if (!ret)
		ret = svm_pagetable_lookup(mm->svm_pagetable, va, &backing);
	if (!ret)
		ret = svm_pagetable_unmap(mm->svm_pagetable, va);
	up_read(&nommu_region_sem);
	mmap_write_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret) {
		KUNIT_EXPECT_EQ(test, arch_svm_prctl(legacy, got, got + 4, module, address),
				-EFAULT);
		/* Restore the deliberately absent PTE before the MM teardown. */
		mmap_write_lock(mm);
		down_read(&nommu_region_sem);
		KUNIT_EXPECT_EQ(test, svm_pagetable_map(mm->svm_pagetable, va, backing), 0);
		up_read(&nommu_region_sem);
		mmap_write_unlock(mm);
	}
out:
	kthread_unuse_mm(mm);
}

static void arm_svm_registry_test(struct kunit *test)
{
	struct pr_svm_module_registry r = {
		.version = PR_SVM_REGISTRY_VERSION_1,
		.size = sizeof(r),
		.operation = PR_SVM_REG_REGISTER_MODULE,
	};
	struct pr_svm_module_registry module, typed, other, saved;
	struct pr_svm_module_cookie first, second;
	struct mm_struct *mm;
	unsigned long pa, ro, va;
	long ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	mm = arm_svm_test_mm(test);
	KUNIT_ASSERT_NOT_NULL(test, mm);
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	KUNIT_ASSERT_EQ(test, arm_svm_prepare_exec(mm), 0);
	kthread_use_mm(mm);
	pa = vm_mmap(NULL, 0, 3 * PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, 0);
	ro = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(pa) || IS_ERR_VALUE(ro)) {
		KUNIT_FAIL(test, "registry fixture mmap failed");
		goto out;
	}
	r.phys_start = pa + PAGE_SIZE + 256;
	r.phys_end = r.phys_start + 256;
	r.module_start = r.phys_start;
	module = r;
	memcpy((void *)ro, &r, sizeof(r));
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_MODULE_REGISTRY, ro, sizeof(r), 0, 0),
			-EFAULT);
	KUNIT_EXPECT_PTR_EQ(test, svm_pagetable_registry(mm->svm_pagetable), NULL);
	r.operation = 99;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), -EINVAL);
	KUNIT_EXPECT_PTR_EQ(test, svm_pagetable_registry(mm->svm_pagetable), NULL);
	r = (struct pr_svm_module_registry) {
		.version = 1, .size = sizeof(r), .operation = PR_SVM_REG_VALIDATE_COOKIE,
		.cookie = { 0, 1 }, .module_start = module.phys_start,
	};
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), -ESTALE);
	KUNIT_EXPECT_PTR_EQ(test, svm_pagetable_registry(mm->svm_pagetable), NULL);
	r = module;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	first = r.cookie;
	KUNIT_EXPECT_EQ(test, first.dense_slot, (u16)0);
	KUNIT_EXPECT_EQ(test, first.generation, (u16)1);
	r = module;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	KUNIT_EXPECT_EQ(test, r.cookie.generation, first.generation);
	r = module;
	r.module_ino++;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), -EEXIST);
	r = (struct pr_svm_module_registry) {
		.version = 1, .size = sizeof(r), .operation = PR_SVM_REG_VALIDATE_COOKIE,
		.cookie = first, .module_start = module.phys_start,
	};
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	r.module_start += 4;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), -EKEYREJECTED);
	r.module_start -= 4;
	r.cookie.generation++;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), -ESTALE);
	r = (struct pr_svm_module_registry) {
		.version = 1, .size = sizeof(r), .operation = PR_SVM_REG_REGISTER_TYPED,
		.type = PR_SVM_REG_PA_SLOT, .cookie = first, .stride = 8, .value_offset = 4,
		.phys_start = module.phys_start + 8, .phys_end = module.phys_start + 24,
		.module_start = module.phys_start,
	};
	typed = r;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	r.stride = 3;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), -EINVAL);
	r = typed;
	r.phys_start = module.phys_start - 4;
	r.phys_end = module.phys_start + 12;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), -EINVAL);
	r = module;
	r.phys_start = pa + 2 * PAGE_SIZE;
	r.phys_end = r.phys_start + PAGE_SIZE;
	r.module_start = r.phys_start;
	other = r;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	second = r.cookie;
	KUNIT_EXPECT_EQ(test, second.dense_slot, (u16)1);
	r = typed;
	r.phys_start = other.phys_start + 16;
	r.phys_end = other.phys_start + 32;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	saved = r;
	r = (struct pr_svm_module_registry) {
		.version = 1, .size = sizeof(r), .operation = PR_SVM_REG_UNREGISTER_MODULE,
		.cookie = second,
	};
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	r = saved;
	r.operation = PR_SVM_REG_UNREGISTER_TYPED;
	r.module_start = 0;
	r.stride = 0;
	r.value_offset = 0;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), -ENOENT);
	r = other;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	r = saved;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	mmap_read_lock(mm);
	ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, other.phys_start, 1, &va);
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, vm_munmap(va & PAGE_MASK, PAGE_SIZE), 0);
	r = other;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), -ENOENT);
	r = (struct pr_svm_module_registry) {
		.version = 1, .size = sizeof(r), .operation = PR_SVM_REG_VALIDATE_COOKIE,
		.cookie = first, .module_start = module.phys_start,
	};
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	r = saved;
	r.operation = PR_SVM_REG_UNREGISTER_TYPED;
	r.module_start = 0;
	r.stride = 0;
	r.value_offset = 0;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), -ENOENT);
	r = (struct pr_svm_module_registry) {
		.version = 1, .size = sizeof(r), .operation = PR_SVM_REG_REGISTER_TYPED,
		.type = PR_SVM_REG_SAVE_STACK, .owner_tp = pa,
		.phys_start = pa + 512, .phys_end = pa + 528, .stride = 8, .value_offset = 4,
	};
	saved = r;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	r = (struct pr_svm_module_registry) {
		.version = 1, .size = sizeof(r), .operation = PR_SVM_REG_UNREGISTER_MODULE,
		.cookie = first,
	};
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), -ESTALE);
	r = typed;
	r.operation = PR_SVM_REG_UNREGISTER_TYPED;
	r.module_start = 0;
	r.stride = 0;
	r.value_offset = 0;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), -ENOENT);
	r = saved;
	r.operation = PR_SVM_REG_UNREGISTER_TYPED;
	r.stride = 0;
	r.value_offset = 0;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	KUNIT_EXPECT_FALSE(test, svm_registry_active(svm_pagetable_registry(mm->svm_pagetable)));
	r = module;
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), 0L);
	KUNIT_EXPECT_EQ(test, r.cookie.dense_slot, first.dense_slot);
	KUNIT_EXPECT_EQ(test, r.cookie.generation, (u16)2);
	first = r.cookie;
	mmap_read_lock(mm);
	ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, module.phys_start, 1, &va);
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, vm_munmap(va & PAGE_MASK, PAGE_SIZE), 0);
	r = (struct pr_svm_module_registry) {
		.version = 1, .size = sizeof(r), .operation = PR_SVM_REG_VALIDATE_COOKIE,
		.cookie = first, .module_start = module.phys_start,
	};
	KUNIT_EXPECT_EQ(test, arm_svm_test_registry_call(pa, &r), -ESTALE);
out:
	kthread_unuse_mm(mm);
}

static void arm_svm_pin_test(struct kunit *test)
{
	struct mm_struct *mm;
	struct svm_pagetable *pt;
	struct vm_area_struct *vma;
	struct svm_pin_out result;
	struct page *page = NULL;
	unsigned long buffer, backing, ro, va, ro_va, got;
	u8 byte = 0;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	mm = arm_svm_test_mm(test);
	KUNIT_ASSERT_NOT_NULL(test, mm);
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	KUNIT_ASSERT_EQ(test, arm_svm_prepare_exec(mm), 0);
	pt = mm->svm_pagetable;
	kthread_use_mm(mm);
	buffer = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
			 MAP_PRIVATE | MAP_ANONYMOUS, 0);
	backing = vm_mmap(NULL, 0, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE,
			  MAP_PRIVATE | MAP_ANONYMOUS, 0);
	ro = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(buffer) || IS_ERR_VALUE(backing) || IS_ERR_VALUE(ro)) {
		KUNIT_FAIL(test, "pin fixture mmap failed");
		goto out;
	}
	mmap_write_lock(mm);
	ret = svm_pagetable_reverse_lookup(pt, backing, 2 * PAGE_SIZE, &va);
	if (!ret) {
		vma = vma_lookup(mm, va);
		vm_flags_clear(vma, VM_ARM_SVM_NATIVE_ALIAS);
		ret = svm_pagetable_reverse_lookup(pt, ro, PAGE_SIZE, &ro_va);
	}
	mmap_write_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, arm_svm_copy_user(&byte, backing + 16, 1, false, false), 1UL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PIN_SPAN, va, PAGE_SIZE, ro, 0), -EFAULT);
	KUNIT_EXPECT_PTR_EQ(test, svm_pagetable_pins(pt), NULL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PIN_SPAN, va, 0, buffer, 0), -EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PIN_SPAN, backing, 1, buffer, 0), -EFAULT);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PIN_SPAN, va, ULONG_MAX, buffer, 0),
			-EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PIN_SPAN, ro_va, 1, buffer, 0), -EFAULT);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PIN_SPAN, va, 3 * PAGE_SIZE, buffer, 0),
			-EFAULT);
	KUNIT_EXPECT_FALSE(test, svm_pins_active(svm_pagetable_pins(pt)));
	memset((void *)backing, 0x5a, 2 * PAGE_SIZE);
	ret = arch_svm_prctl(PR_SVM_PIN_SPAN, va + 16, PAGE_SIZE, buffer, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	memcpy(&result, (void *)buffer, sizeof(result));
	KUNIT_EXPECT_EQ(test, result.pa, (u32)(backing + 16));
	KUNIT_EXPECT_NE(test, result.token, 0U);
	page = virt_to_page((void *)backing);
	get_page(page);
	KUNIT_EXPECT_TRUE(test, folio_maybe_dma_pinned(page_folio(page)));
	KUNIT_EXPECT_EQ(test, arm_svm_copy_user(&byte, backing + 16, 1, false, false), 0UL);
	KUNIT_EXPECT_EQ(test, byte, (u8)0x5a);
	KUNIT_EXPECT_EQ(test, arm_svm_copy_user(&byte, backing + 15, 1, false, false), 1UL);
	KUNIT_EXPECT_EQ(test, arm_svm_copy_user(&byte, backing + PAGE_SIZE + 16, 1,
						false, false), 1UL);
	mmap_write_lock(mm);
	vma = vma_lookup(mm, va);
	vm_flags_clear(vma, VM_WRITE);
	mmap_write_unlock(mm);
	KUNIT_EXPECT_EQ(test, arm_svm_copy_user(&byte, backing + 16, 1, true, false), 1UL);
	mmap_write_lock(mm);
	vm_flags_set(vma, VM_WRITE);
	mmap_write_unlock(mm);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_UNPIN_SPAN, result.token, 1, 0, 0),
			-EINVAL);
	KUNIT_EXPECT_EQ(test, vm_munmap(va, 2 * PAGE_SIZE), 0);
	KUNIT_EXPECT_TRUE(test, folio_maybe_dma_pinned(page_folio(page)));
	KUNIT_EXPECT_EQ(test, *(u8 *)page_address(page), (u8)0x5a);
	KUNIT_EXPECT_EQ(test, arm_svm_copy_user(&byte, result.pa, 1, false, false), 1UL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_UNPIN_SPAN, result.token, 0, 0, 0), 0);
	KUNIT_EXPECT_FALSE(test, folio_maybe_dma_pinned(page_folio(page)));
	KUNIT_EXPECT_EQ(test, page_count(page), 1);
	KUNIT_EXPECT_FALSE(test, svm_pins_active(svm_pagetable_pins(pt)));
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_UNPIN_SPAN, result.token, 0, 0, 0),
			-EINVAL);
	mmap_read_lock(mm);
	ret = svm_pagetable_lookup(pt, va, &got);
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, -ENOENT);
out:
	kthread_unuse_mm(mm);
	if (page)
		put_page(page);
}

static void arm_svm_pin_capacity_test(struct kunit *test)
{
	struct mm_struct *mm;
	struct svm_pin_out result;
	struct page *page = NULL;
	unsigned long backing, va;
	u32 tokens[SVM_PIN_MAX_SPANS];
	unsigned int i;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	mm = arm_svm_test_mm(test);
	KUNIT_ASSERT_NOT_NULL(test, mm);
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	KUNIT_ASSERT_EQ(test, arm_svm_prepare_exec(mm), 0);
	kthread_use_mm(mm);
	backing = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
			  MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(backing)) {
		KUNIT_FAIL(test, "capacity fixture mmap failed");
		goto out;
	}
	mmap_write_lock(mm);
	ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, backing, PAGE_SIZE, &va);
	mmap_write_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	page = virt_to_page((void *)backing);
	get_page(page);
	for (i = 0; i < ARRAY_SIZE(tokens); i++) {
		ret = arch_svm_prctl(PR_SVM_PIN_SPAN, va, 16, backing, 0);
		KUNIT_EXPECT_EQ(test, ret, 0);
		if (ret)
			goto out;
		memcpy(&result, (void *)backing, sizeof(result));
		tokens[i] = result.token;
		KUNIT_EXPECT_EQ(test, result.token, i + 1);
	}
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PIN_SPAN, va, 16, backing, 0), -ENOMEM);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_UNPIN_SPAN, tokens[0], 0, 0, 0), 0);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PIN_SPAN, va, 16, backing, 0), 0);
	memcpy(&result, (void *)backing, sizeof(result));
	KUNIT_EXPECT_EQ(test, result.token, SVM_PIN_MAX_SPANS + 1U);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_UNPIN_SPAN, tokens[0], 0, 0, 0), -EINVAL);
out:
	kthread_unuse_mm(mm);
	/* Destroy a table with live pins: only the observer reference remains. */
	kunit_release_action(test, arm_svm_test_mmput, mm);
	if (page) {
		KUNIT_EXPECT_EQ(test, page_count(page), 1);
		KUNIT_EXPECT_FALSE(test, folio_maybe_dma_pinned(page_folio(page)));
		put_page(page);
	}
}

static void arm_svm_emulation_test(struct kunit *test)
{
	struct mm_struct *mm;
	struct pt_regs regs = {}, before;
	unsigned long code, data, ro, va, ro_va;
	u16 *instruction;
	u32 *words;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	mm = arm_svm_test_mm(test);
	KUNIT_ASSERT_NOT_NULL(test, mm);
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	KUNIT_ASSERT_EQ(test, arm_svm_prepare_exec(mm), 0);
	kthread_use_mm(mm);
	code = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_EXEC,
		       MAP_PRIVATE | MAP_ANONYMOUS, 0);
	data = vm_mmap(NULL, 0, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE,
		       MAP_PRIVATE | MAP_ANONYMOUS, 0);
	ro = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(code) || IS_ERR_VALUE(data) || IS_ERR_VALUE(ro)) {
		KUNIT_FAIL(test, "emulation fixture mmap failed");
		goto out;
	}
	mmap_read_lock(mm);
	ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, data, 2 * PAGE_SIZE, &va);
	if (!ret)
		ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, ro, PAGE_SIZE, &ro_va);
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, ro_va, va + 2 * PAGE_SIZE);
	instruction = (u16 *)code;
	words = (u32 *)data;
	instruction[0] = __opcode_to_mem_thumb16(0xe8a0); /* stmia r0!, {r4-r6} */
	instruction[1] = __opcode_to_mem_thumb16(0x0070);
	regs.ARM_pc = code;
	regs.ARM_r0 = va;
	regs.ARM_r4 = 0x1234;
	regs.ARM_r5 = 0x5678;
	regs.ARM_r6 = 0xabcd;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), 0);
	KUNIT_EXPECT_EQ(test, words[0], 0x1234U);
	KUNIT_EXPECT_EQ(test, words[1], 0x5678U);
	KUNIT_EXPECT_EQ(test, words[2], 0xabcdU);
	KUNIT_EXPECT_EQ(test, regs.ARM_r0, va + 12);
	KUNIT_EXPECT_EQ(test, regs.ARM_pc, code + 4);
	instruction[0] = __opcode_to_mem_thumb16(0xe8b0); /* ldmia r0!, {r4-r6} */
	regs.ARM_r0 = va;
	regs.ARM_pc = code;
	regs.ARM_r4 = 0;
	regs.ARM_r5 = 0;
	regs.ARM_r6 = 0;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va + 4), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r4, 0x1234UL);
	KUNIT_EXPECT_EQ(test, regs.ARM_r5, 0x5678UL);
	KUNIT_EXPECT_EQ(test, regs.ARM_r6, 0xabcdUL);
	KUNIT_EXPECT_EQ(test, regs.ARM_r0, va + 12);
	/* Load/writeback base aliases and SP/PC transfers must not commit. */
	instruction[1] = __opcode_to_mem_thumb16(0x0011);
	regs.ARM_r0 = va;
	regs.ARM_pc = code;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	instruction[1] = __opcode_to_mem_thumb16(0x2030);
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EOPNOTSUPP);
	instruction[1] = __opcode_to_mem_thumb16(0x8030);
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EOPNOTSUPP);
	/* Failed block loads retain all registers; stores retain earlier words. */
	instruction[1] = __opcode_to_mem_thumb16(0x0030);
	regs.ARM_r0 = ro_va + PAGE_SIZE - 4;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, regs.ARM_r0), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	instruction[0] = __opcode_to_mem_thumb16(0xe8a0);
	regs.ARM_r0 = ro_va - 4;
	regs.ARM_r4 = 0x11;
	regs.ARM_r5 = 0x22;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, regs.ARM_r0), -EFAULT);
	KUNIT_EXPECT_EQ(test, *(u32 *)(data + 2 * PAGE_SIZE - 4), 0x11U);
	KUNIT_EXPECT_EQ(test, *(u32 *)ro, 0U);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	/* Scalar post-index, negative pre-index and zero-extending byte load. */
	instruction[0] = __opcode_to_mem_thumb16(0xf850);
	instruction[1] = __opcode_to_mem_thumb16(0x4b04);
	regs.ARM_r0 = va;
	regs.ARM_pc = code;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r0, va + 4);
	KUNIT_EXPECT_EQ(test, regs.ARM_r4, 0x1234UL);
	instruction[0] = __opcode_to_mem_thumb16(0xf840);
	instruction[1] = __opcode_to_mem_thumb16(0x4d04);
	regs.ARM_pc = code;
	regs.ARM_r4 = 0x80;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), 0);
	KUNIT_EXPECT_EQ(test, words[0], 0x80U);
	KUNIT_EXPECT_EQ(test, regs.ARM_r0, va);
	*(u8 *)data = 0x80;
	instruction[0] = __opcode_to_mem_thumb16(0xf890);
	instruction[1] = __opcode_to_mem_thumb16(0x4000);
	regs.ARM_pc = code;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r4, 0x80UL);
	/* Thumb16 scalar forms, signed register loads and SP-relative data. */
	instruction[0] = __opcode_to_mem_thumb16(0x6001); /* str r1, [r0] */
	regs = (struct pt_regs) { .ARM_pc = code, .ARM_r0 = va, .ARM_r1 = 0x80 };
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), 0);
	KUNIT_EXPECT_EQ(test, words[0], 0x80U);
	KUNIT_EXPECT_EQ(test, regs.ARM_pc, code + 2);
	instruction[0] = __opcode_to_mem_thumb16(0x56c2); /* ldrsb r2, [r0, r3] */
	regs.ARM_pc = code;
	regs.ARM_r3 = 0;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r2, (unsigned long)-128);
	instruction[0] = __opcode_to_mem_thumb16(0x8041); /* strh r1, [r0, #2] */
	regs.ARM_pc = code;
	regs.ARM_r1 = 0x8001;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va + 2), 0);
	KUNIT_EXPECT_EQ(test, ((u16 *)data)[1], (u16)0x8001);
	instruction[0] = __opcode_to_mem_thumb16(0x5ec2); /* ldrsh r2, [r0, r3] */
	regs.ARM_pc = code;
	regs.ARM_r3 = 2;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va + 2), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r2, (unsigned long)-32767);
	instruction[0] = __opcode_to_mem_thumb16(0x7101); /* strb r1, [r0, #4] */
	regs.ARM_pc = code;
	regs.ARM_r1 = 0x45;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va + 4), 0);
	KUNIT_EXPECT_EQ(test, ((u8 *)data)[4], (u8)0x45);
	instruction[0] = __opcode_to_mem_thumb16(0x9a01); /* ldr r2, [sp, #4] */
	words[1] = 0x1234;
	regs.ARM_pc = code;
	regs.ARM_sp = va;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va + 4), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r2, 0x1234UL);
	KUNIT_EXPECT_EQ(test, regs.ARM_sp, va);
	/* STM stores the old base; LDM including its base suppresses writeback. */
	instruction[0] = __opcode_to_mem_thumb16(0xc003); /* stmia r0!, {r0-r1} */
	regs.ARM_pc = code;
	regs.ARM_r0 = va;
	regs.ARM_r1 = 0x1234;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), 0);
	KUNIT_EXPECT_EQ(test, words[0], (u32)va);
	KUNIT_EXPECT_EQ(test, words[1], 0x1234U);
	KUNIT_EXPECT_EQ(test, regs.ARM_r0, va + 8);
	instruction[0] = __opcode_to_mem_thumb16(0xc803); /* ldmia r0, {r0-r1} */
	regs.ARM_pc = code;
	regs.ARM_r0 = va;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va + 4), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r0, va);
	KUNIT_EXPECT_EQ(test, regs.ARM_r1, 0x1234UL);
	instruction[0] = __opcode_to_mem_thumb16(0xc103); /* base not lowest */
	regs.ARM_pc = code;
	regs.ARM_r1 = va;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	/* Ambiguous store/writeback aliases stay rejected before memory effects. */
	instruction[0] = __opcode_to_mem_thumb16(0xf840);
	instruction[1] = __opcode_to_mem_thumb16(0x0b04); /* str r0,[r0],#4 */
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	instruction[0] = __opcode_to_mem_thumb16(0xe8e0);
	instruction[1] = __opcode_to_mem_thumb16(0x0202); /* strd r0,r2,[r0],#8 */
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	/* A two-byte instruction at the final halfword needs no speculative fetch. */
	((u16 *)code)[PAGE_SIZE / 2 - 1] = __opcode_to_mem_thumb16(0x6801);
	regs.ARM_pc = code + PAGE_SIZE - 2; /* ldr r1, [r0] */
	regs.ARM_r0 = va;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_pc, code + PAGE_SIZE);
	((u16 *)code)[PAGE_SIZE / 2 - 1] = __opcode_to_mem_thumb16(0xf8d0);
	regs.ARM_pc = code + PAGE_SIZE - 2;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	/* Thumb32 signed immediates and shifted register offsets. */
	*(u8 *)data = 0x80;
	instruction[0] = __opcode_to_mem_thumb16(0xf990);
	instruction[1] = __opcode_to_mem_thumb16(0x2000); /* ldrsb.w r2, [r0] */
	regs.ARM_pc = code;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r2, (unsigned long)-128);
	instruction[0] = __opcode_to_mem_thumb16(0xf850);
	instruction[1] = __opcode_to_mem_thumb16(0x2023); /* ldr.w r2, [r0,r3,lsl #2] */
	regs.ARM_pc = code;
	regs.ARM_r3 = 1;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va + 4), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r2, 0x1234UL);
	/* Dual register order is encoded, not a sorted mask. */
	instruction[0] = __opcode_to_mem_thumb16(0xe9c0);
	instruction[1] = __opcode_to_mem_thumb16(0x4202); /* strd r4,r2,[r0,#8] */
	regs.ARM_pc = code;
	regs.ARM_r4 = 0x42;
	regs.ARM_r2 = 0x24;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va + 8), 0);
	KUNIT_EXPECT_EQ(test, words[2], 0x42U);
	KUNIT_EXPECT_EQ(test, words[3], 0x24U);
	instruction[0] = __opcode_to_mem_thumb16(0xe9d0);
	regs.ARM_pc = code;
	regs.ARM_r4 = 0;
	regs.ARM_r2 = 0;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va + 12), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r4, 0x42UL);
	KUNIT_EXPECT_EQ(test, regs.ARM_r2, 0x24UL);
	/* Failed dual loads retain both destinations and base writeback. */
	instruction[0] = __opcode_to_mem_thumb16(0xe8f0);
	instruction[1] = __opcode_to_mem_thumb16(0x4202); /* ldrd post-index */
	regs.ARM_pc = code;
	regs.ARM_r0 = ro_va + PAGE_SIZE - 4;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, regs.ARM_r0), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	/* IT execution advances state while preserving NZCV; false means no access. */
	instruction[0] = __opcode_to_mem_thumb16(0xf8d0);
	instruction[1] = __opcode_to_mem_thumb16(0x1004);
	regs = (struct pt_regs) { .ARM_pc = code, .ARM_r0 = va,
		.ARM_cpsr = PSR_Z_BIT | 0x0c00 }; /* ITE EQ, first slot */
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va + 4), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r1, 0x1234UL);
	KUNIT_EXPECT_EQ(test, regs.ARM_cpsr, PSR_Z_BIT | 0x1800UL);
	instruction[0] = __opcode_to_mem_thumb16(0xf840);
	instruction[1] = __opcode_to_mem_thumb16(0x1b04); /* strne r1,[r0],#4 */
	regs.ARM_pc = code;
	regs.ARM_r0 = ro_va;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, ro_va), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r0, ro_va);
	KUNIT_EXPECT_EQ(test, *(u32 *)ro, 0U);
	KUNIT_EXPECT_EQ(test, regs.ARM_cpsr, (unsigned long)PSR_Z_BIT);
	/* FDPIC-style PC loads branch only to Thumb targets, in the last IT slot. */
	instruction[0] = __opcode_to_mem_thumb16(0xf8d0);
	instruction[1] = __opcode_to_mem_thumb16(0xf000);
	words[0] = code | 1;
	regs = (struct pt_regs) { .ARM_pc = code, .ARM_r0 = va };
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_pc, code);
	words[0] = code;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	words[0] = code | 1;
	regs.ARM_cpsr = PSR_Z_BIT | 0x0c00;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	regs.ARM_cpsr = 0;
	/* Word release stores and acquire loads retain common permissions. */
	instruction[0] = __opcode_to_mem_thumb16(0xe8c0);
	instruction[1] = __opcode_to_mem_thumb16(0x1faf); /* stl r1, [r0] */
	regs = (struct pt_regs) { .ARM_pc = code, .ARM_r0 = va, .ARM_r1 = 0x63 };
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), 0);
	KUNIT_EXPECT_EQ(test, words[0], 0x63U);
	KUNIT_EXPECT_EQ(test, regs.ARM_r0, va);
	KUNIT_EXPECT_EQ(test, regs.ARM_pc, code + 4);
	instruction[0] = __opcode_to_mem_thumb16(0xe8d0);
	instruction[1] = __opcode_to_mem_thumb16(0x2faf); /* lda r2, [r0] */
	regs.ARM_pc = code;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r2, 0x63UL);
	regs.ARM_pc = code;
	regs.ARM_r0 = ro_va;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, ro_va), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r2, 0UL);
	instruction[0] = __opcode_to_mem_thumb16(0xe8c0);
	regs.ARM_pc = code;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, ro_va), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	KUNIT_EXPECT_EQ(test, *(u32 *)ro, 0U);
	instruction[0] = __opcode_to_mem_thumb16(0xe8d0);
	instruction[1] = __opcode_to_mem_thumb16(0xdfaf); /* lda sp denied */
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, ro_va), -EOPNOTSUPP);
	instruction[1] = __opcode_to_mem_thumb16(0x2fee); /* malformed ldaex */
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, ro_va), -EOPNOTSUPP);
	instruction[0] = __opcode_to_mem_thumb16(0xe8c0);
	instruction[1] = __opcode_to_mem_thumb16(0xffaf); /* stl pc denied */
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, ro_va), -EOPNOTSUPP);
	regs.ARM_r0 = va;
	/* Keep malformed exclusives, unprivileged accesses and SP destinations rejected. */
	instruction[0] = __opcode_to_mem_thumb16(0xe850);
	instruction[1] = __opcode_to_mem_thumb16(0x1e00);
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EOPNOTSUPP);
	instruction[0] = __opcode_to_mem_thumb16(0xf850);
	instruction[1] = __opcode_to_mem_thumb16(0x1e00);
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EOPNOTSUPP);
	instruction[1] = __opcode_to_mem_thumb16(0xd000);
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EOPNOTSUPP);
	instruction[1] = __opcode_to_mem_thumb16(0x1000);
	/* A non-executable instruction source and unrelated MMFAR are denied. */
	regs.ARM_pc = data;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	regs.ARM_pc = code;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, ro_va), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
out:
	kthread_unuse_mm(mm);
}

static int arm_svm_test_mpu_build(struct mm_struct *mm, struct pt_regs *regs,
				  struct pmsav8_svm_cache *cache, struct mpu_rgn_info *bank)
{
	int ret;

	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	ret = pmsav8_svm_build_user(mm, regs, cache, 5, bank);
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	return ret;
}

static int arm_svm_test_mpu_refill(struct mm_struct *mm, struct pmsav8_svm_cache *cache,
				   unsigned long address, bool execute)
{
	int ret;

	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	ret = pmsav8_svm_refill_user(mm, cache, address, execute);
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	return ret;
}

static void arm_svm_mpu_refill_test(struct kunit *test)
{
	struct pmsav8_svm_cache cache = {};
	struct mpu_rgn_info bank;
	struct pt_regs regs = {};
	struct mm_struct *mm;
	struct page *held = NULL;
	unsigned long code, stack, none, data[20], va, replacement, start, size;
	unsigned int i;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	mm = arm_svm_test_mm(test);
	KUNIT_ASSERT_NOT_NULL(test, mm);
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	KUNIT_ASSERT_EQ(test, arm_svm_prepare_exec(mm), 0);
	kthread_use_mm(mm);
	code = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_EXEC,
		       MAP_PRIVATE | MAP_ANONYMOUS, 0);
	stack = vm_mmap(NULL, 0, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE,
			MAP_PRIVATE | MAP_ANONYMOUS, 0);
	none = vm_mmap(NULL, 0, PAGE_SIZE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(code) || IS_ERR_VALUE(stack) || IS_ERR_VALUE(none)) {
		KUNIT_FAIL(test, "MPU refill fixture mmap failed");
		goto out;
	}
	*(u16 *)code = __opcode_to_mem_thumb16(0xbf00);
	regs.ARM_pc = code;
	regs.ARM_sp = stack + 2 * PAGE_SIZE;
	KUNIT_EXPECT_EQ(test, arm_svm_test_mpu_build(mm, &regs, &cache, &bank), 0);
	KUNIT_EXPECT_EQ(test, bank.used, 3U);
	KUNIT_EXPECT_TRUE(test, pmsav8_svm_bank_contains(&bank, code));
	KUNIT_EXPECT_TRUE(test, pmsav8_svm_bank_contains(&bank, regs.ARM_sp - 32));
	arm_svm_table_user_bounds(mm->context.svm_table, &start, &size);
	KUNIT_EXPECT_TRUE(test, pmsav8_svm_bank_contains(&bank, start));
	KUNIT_EXPECT_FALSE(test, pmsav8_svm_bank_contains(&bank, start - 1));
	for (i = 0; i < ARRAY_SIZE(data); i++) {
		data[i] = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
				  MAP_PRIVATE | MAP_ANONYMOUS, 0);
		if (IS_ERR_VALUE(data[i])) {
			KUNIT_FAIL(test, "MPU refill data mmap failed");
			goto out;
		}
		KUNIT_EXPECT_FALSE(test, pmsav8_svm_bank_contains(&bank, data[i]));
		KUNIT_EXPECT_EQ(test, arm_svm_test_mpu_refill(mm, &cache, data[i], false), 0);
		KUNIT_EXPECT_EQ(test, arm_svm_test_mpu_build(mm, &regs, &cache, &bank), 0);
		KUNIT_EXPECT_TRUE(test, pmsav8_svm_bank_contains(&bank, data[i]));
		KUNIT_EXPECT_TRUE(test, pmsav8_svm_bank_contains(&bank, code));
		KUNIT_EXPECT_TRUE(test, pmsav8_svm_bank_contains(&bank, stack));
		KUNIT_EXPECT_LE(test, bank.used, 5U);
	}
	KUNIT_EXPECT_EQ(test, cache.used, (unsigned int)MPU_MAX_REGIONS);
	KUNIT_EXPECT_FALSE(test, pmsav8_svm_bank_contains(&bank, data[0]));
	KUNIT_EXPECT_EQ(test, arm_svm_test_mpu_refill(mm, &cache, data[0], true), -EACCES);
	KUNIT_EXPECT_EQ(test, arm_svm_test_mpu_refill(mm, &cache, none, false), -EACCES);
	KUNIT_EXPECT_EQ(test, arm_svm_test_mpu_refill(mm, &cache, start - 1, false), -EACCES);
	KUNIT_EXPECT_EQ(test, arm_svm_test_mpu_refill(mm, &cache, start, false), -EACCES);
	/* Retain the old page so replacement cannot accidentally reuse its PA. */
	held = virt_to_page((void *)data[ARRAY_SIZE(data) - 1]);
	get_page(held);
	va = cache.va[0];
	KUNIT_EXPECT_EQ(test, vm_munmap(va, PAGE_SIZE), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_test_mpu_build(mm, &regs, &cache, &bank), 0);
	KUNIT_EXPECT_FALSE(test, pmsav8_svm_bank_contains(&bank, data[ARRAY_SIZE(data) - 1]));
	replacement = vm_mmap(NULL, va, PAGE_SIZE, PROT_READ | PROT_WRITE,
			      MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(replacement)) {
		KUNIT_FAIL(test, "MPU backing replacement failed");
		goto out;
	}
	KUNIT_EXPECT_NE(test, replacement, data[ARRAY_SIZE(data) - 1]);
	KUNIT_EXPECT_EQ(test, arm_svm_test_mpu_build(mm, &regs, &cache, &bank), 0);
	KUNIT_EXPECT_TRUE(test, pmsav8_svm_bank_contains(&bank, replacement));
	KUNIT_EXPECT_FALSE(test, pmsav8_svm_bank_contains(&bank, data[ARRAY_SIZE(data) - 1]));
	/* NX PC and an invalid exception-stack frame fail before user-bank install. */
	regs.ARM_pc = replacement;
	KUNIT_EXPECT_EQ(test, arm_svm_test_mpu_build(mm, &regs, &cache, &bank), -EACCES);
	regs.ARM_pc = code;
	regs.ARM_sp = code + PAGE_SIZE;
	KUNIT_EXPECT_EQ(test, arm_svm_test_mpu_build(mm, &regs, &cache, &bank), -EACCES);
	regs.ARM_sp = 16;
	ret = arm_svm_test_mpu_build(mm, &regs, &cache, &bank);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
out:
	if (held)
		put_page(held);
	kthread_unuse_mm(mm);
}

static void arm_svm_exclusive_test(struct kunit *test)
{
	static const u16 encodings[][2] = {
		{ 0xe850, 0x1f04 }, { 0xe840, 0x2304 },
		{ 0xe8d0, 0x1f4f }, { 0xe8c0, 0x2f43 },
		{ 0xe8d0, 0x1f5f }, { 0xe8c0, 0x2f53 },
		{ 0xe8d0, 0x1fcf }, { 0xe8c0, 0x2fc3 },
		{ 0xe8d0, 0x1fdf }, { 0xe8c0, 0x2fd3 },
		{ 0xe8d0, 0x1fef }, { 0xe8c0, 0x2fe3 },
	};
	static const u16 rejected[][2] = {
		{ 0xe85d, 0x1f00 }, { 0xe850, 0xdf00 }, { 0xe850, 0xff00 },
		{ 0xe840, 0x2d00 }, { 0xe840, 0x2000 }, { 0xe840, 0x0300 },
		{ 0xe850, 0x1e00 }, { 0xe8d0, 0x1fee }, { 0xe8c0, 0x2fe2 },
		{ 0xe8d0, 0x1f7f }, { 0xe8d0, 0x1fff },
	};
	struct pt_regs regs, before;
	struct mm_struct *mm;
	unsigned long code, data, ro, va, ro_va, offset;
	u16 *instruction;
	unsigned int i;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	KUNIT_ASSERT_TRUE(test, arm_svm_exclusive_retry_enabled());
	mm = arm_svm_test_mm(test);
	KUNIT_ASSERT_NOT_NULL(test, mm);
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	KUNIT_ASSERT_EQ(test, arm_svm_prepare_exec(mm), 0);
	kthread_use_mm(mm);
	code = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_EXEC,
		       MAP_PRIVATE | MAP_ANONYMOUS, 0);
	data = vm_mmap(NULL, 0, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE,
		       MAP_PRIVATE | MAP_ANONYMOUS, 0);
	ro = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(code) || IS_ERR_VALUE(data) || IS_ERR_VALUE(ro)) {
		KUNIT_FAIL(test, "exclusive fixture mmap failed");
		goto out;
	}
	mmap_read_lock(mm);
	ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, data, 2 * PAGE_SIZE, &va);
	if (!ret)
		ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, ro, PAGE_SIZE, &ro_va);
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	instruction = (u16 *)code;
	*(u32 *)data = 0x12345678;
	for (i = 0; i < ARRAY_SIZE(encodings); i++) {
		instruction[0] = __opcode_to_mem_thumb16(encodings[i][0]);
		instruction[1] = __opcode_to_mem_thumb16(encodings[i][1]);
		regs = (struct pt_regs) { .ARM_pc = code, .ARM_r0 = va,
			.ARM_r1 = 0x11, .ARM_r2 = 0x22, .ARM_r3 = 0x33,
			.ARM_cpsr = PSR_Z_BIT | 0x0800 };
		before = regs;
		offset = i < 2 ? 16 : 0;
		KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va + offset), 0);
		before.ARM_r0 = data;
		KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
		KUNIT_EXPECT_EQ(test, *(u32 *)data, 0x12345678U);
	}
	for (i = 0; i < ARRAY_SIZE(rejected); i++) {
		instruction[0] = __opcode_to_mem_thumb16(rejected[i][0]);
		instruction[1] = __opcode_to_mem_thumb16(rejected[i][1]);
		regs = (struct pt_regs) { .ARM_pc = code, .ARM_r0 = va, .ARM_sp = va };
		before = regs;
		KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EOPNOTSUPP);
		KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	}
	instruction[0] = __opcode_to_mem_thumb16(0xe850);
	instruction[1] = __opcode_to_mem_thumb16(0x1fff); /* ldrex r1,[r0,#1020] */
	regs = (struct pt_regs) { .ARM_pc = code, .ARM_r0 = va + PAGE_SIZE - 512 };
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, regs.ARM_r0 + 1020), 0);
	before.ARM_r0 = data + PAGE_SIZE - 512;
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	regs = (struct pt_regs) { .ARM_pc = code, .ARM_r0 = ro_va + PAGE_SIZE - 512 };
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, regs.ARM_r0 + 1020), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	/* Misalignment, mismatched MMFAR and read-only stores do not commit. */
	instruction[1] = __opcode_to_mem_thumb16(0x1f00);
	regs = (struct pt_regs) { .ARM_pc = code, .ARM_r0 = va + 1 };
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va + 1), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	regs.ARM_r0 = va;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va + 4), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	regs.ARM_r0 = ro_va;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, ro_va), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r0, ro);
	instruction[0] = __opcode_to_mem_thumb16(0xe840);
	instruction[1] = __opcode_to_mem_thumb16(0x2300);
	regs.ARM_r0 = ro_va;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, ro_va), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	/* A skipped IT slot advances once, without translating even an absent span. */
	regs = (struct pt_regs) { .ARM_pc = code, .ARM_r0 = ro_va + PAGE_SIZE,
		.ARM_cpsr = 0x0800 };
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, regs.ARM_r0), 0);
	before.ARM_pc += 4;
	before.ARM_cpsr = 0;
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	/* A second PTE identity makes native base repair ambiguous. */
	mmap_write_lock(mm);
	ret = svm_pagetable_map(mm->svm_pagetable, va + SZ_2M, data);
	mmap_write_unlock(mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	instruction[0] = __opcode_to_mem_thumb16(0xe850);
	instruction[1] = __opcode_to_mem_thumb16(0x1f00);
	regs = (struct pt_regs) { .ARM_pc = code, .ARM_r0 = va };
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(mm, &regs, va), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
out:
	kthread_unuse_mm(mm);
}

static int arm_svm_clone_test_thread(void *unused)
{
	return 0;
}

static void arm_svm_clone_contract_test(struct kunit *test)
{
	static const struct {
		u32 era;
		u64 flags;
		int expected;
	} cases[] = {
		{ 0, CLONE_VM, 0 },
		{ 1, CLONE_VM, 0 },
		{ 2, CLONE_VM, -EINVAL },
		{ 3, CLONE_VM, -EINVAL },
		{ 2, CLONE_VM | CLONE_VFORK, 0 },
		{ 3, CLONE_VM | CLONE_VFORK, 0 },
		{ 2, CLONE_VM | CLONE_SETTLS, 0 },
		{ 3, CLONE_VM | CLONE_SETTLS, 0 },
		{ 2, CLONE_VM | CLONE_VFORK | CLONE_SETTLS, 0 },
	};
	struct kernel_clone_args args = {};
	struct task_struct *parent;
	struct mm_struct *mm;
	unsigned int i, ready;

	parent = kunit_kzalloc(test, sizeof(*parent), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, parent);
	mm = kunit_kzalloc(test, sizeof(*mm), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, mm);
	parent->mm = mm;
	for (ready = 0; ready < 2; ready++) {
		mm->svm_runtime_ready = ready;
		for (i = 0; i < ARRAY_SIZE(cases); i++) {
			mm->svm_abi_era = cases[i].era;
			args.flags = cases[i].flags;
			KUNIT_EXPECT_EQ_MSG(test, arm_svm_fork_pre_mm(parent, &args),
					    cases[i].expected, "case=%u ready=%u", i, ready);
		}
	}
	/* Kernel callbacks and tasks with no user MM keep their bypass. */
	args.flags = CLONE_VM;
	args.fn = arm_svm_clone_test_thread;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_pre_mm(parent, &args), 0);
	args.fn = NULL;
	parent->mm = NULL;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_pre_mm(parent, &args), 0);
	/* Era2 private fork admits a child stack; dup_mmap validates its address. */
	parent->mm = mm;
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	args.flags = 0;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_pre_mm(parent, &args), 0);
	args.stack = 1;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_pre_mm(parent, &args), 0);
}

static void arm_svm_eager_copy_test(struct kunit *test)
{
	struct mm_struct *parent, *child;
	struct vm_area_struct *vma;
	struct pt_regs regs = { .ARM_cpsr = PSR_T_BIT };
	unsigned long va, va2, pa, pa2, copy, start, before;
	unsigned int i;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	parent = arm_svm_test_mm(test);
	KUNIT_ASSERT_NOT_NULL(test, parent);
	parent->svm_abi_era = 2;
	parent->svm_tcb_size = 48;
	mmap_write_lock(parent);
	ret = arm_svm_mm_prepare(parent, 1);
	mmap_write_unlock(parent);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, svm_pagetable_allocator(parent->svm_pagetable));
	KUNIT_EXPECT_TRUE(test, svm_pagetable_cow_enabled(parent->svm_pagetable));
	parent->svm_runtime_ready = true;
	kthread_use_mm(parent);
	va = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(parent);
	KUNIT_ASSERT_FALSE(test, IS_ERR_VALUE(va));
	mmap_read_lock(parent);
	ret = svm_pagetable_lookup(parent->svm_pagetable, va, &pa);
	mmap_read_unlock(parent);
	KUNIT_ASSERT_EQ(test, ret, 0);
	*(u32 *)pa = 0x13572468;
	regs.ARM_sp = pa + 256;
	mmap_write_lock(parent);
	down_read(&nommu_region_sem);
	ret = arm_svm_fork_eager_stack_locked(parent, &regs, &start);
	up_read(&nommu_region_sem);
	mmap_write_unlock(parent);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, start, va);

	/* Preflight refuses non-inherited/shared stacks before allocating a child. */
	mmap_write_lock(parent);
	vma = vma_lookup(parent, va);
	for (i = 0; i < 3; i++) {
		vm_flags_t flag = i == 0 ? VM_DONTCOPY :
				  i == 1 ? VM_WIPEONFORK : VM_SHARED;

		vm_flags_set(vma, flag);
		down_read(&nommu_region_sem);
		ret = arm_svm_fork_eager_stack_locked(parent, &regs, &start);
		up_read(&nommu_region_sem);
		vm_flags_clear(vma, flag);
		KUNIT_EXPECT_EQ(test, ret, -EOPNOTSUPP);
		KUNIT_EXPECT_EQ(test, start, 0UL);
	}
	*(u32 *)regs.ARM_sp = 4;
	down_read(&nommu_region_sem);
	ret = arm_svm_fork_eager_stack_locked(parent, &regs, &start);
	up_read(&nommu_region_sem);
	*(u32 *)regs.ARM_sp = 0;
	KUNIT_EXPECT_EQ(test, ret, -EPROTO);
	mmap_write_unlock(parent);

	/* A live split-stack link may leave the initial stack VMA. */
	kthread_use_mm(parent);
	va2 = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
		      MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(parent);
	KUNIT_ASSERT_FALSE(test, IS_ERR_VALUE(va2));
	mmap_read_lock(parent);
	ret = svm_pagetable_lookup(parent->svm_pagetable, va2, &pa2);
	mmap_read_unlock(parent);
	KUNIT_ASSERT_EQ(test, ret, 0);
	mmap_read_lock(parent);
	ret = vma_lookup(parent, va) != vma_lookup(parent, va2);
	mmap_read_unlock(parent);
	KUNIT_ASSERT_TRUE(test, ret);
	regs.ARM_ip = va2 + 128;
	*(u32 *)regs.ARM_sp = regs.ARM_ip;
	*(u32 *)(pa2 + 128) = 0;
	mmap_write_lock(parent);
	down_read(&nommu_region_sem);
	ret = arm_svm_fork_eager_stack_locked(parent, &regs, &start);
	up_read(&nommu_region_sem);
	mmap_write_unlock(parent);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, start, 0UL);
	*(u32 *)regs.ARM_sp = 0;
	regs.ARM_ip = 0;

	/* Successful eager copy, followed by repeated failure after backing copy. */
	for (i = 0; i < 9; i++) {
		child = arm_svm_test_mm(test);
		KUNIT_ASSERT_NOT_NULL(test, child);
		child->svm_abi_era = 2;
		child->svm_tcb_size = 48;
		mmap_write_lock(parent);
		mmap_write_lock_nested(child, SINGLE_DEPTH_NESTING);
		ret = svm_fork_prepare_mm(child, parent, NULL);
		if (!ret && i)
			ret = svm_pagetable_map(child->svm_pagetable,
						ARM_SVM_VA_BASE + SZ_2M, pa);
		vma = vma_lookup(parent, va);
		before = atomic_long_read(&mmap_pages_allocated);
		if (!ret)
			ret = nommu_svm_test_dup_vma(child, vma, NULL);
		if (i) {
			/* The sole leaf slot is occupied: copied backing must unwind. */
			KUNIT_EXPECT_EQ(test, ret, -ENOMEM);
			KUNIT_EXPECT_EQ(test, child->map_count, 0);
			KUNIT_EXPECT_EQ(test, atomic_long_read(&mmap_pages_allocated), before);
			KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(child->svm_pagetable,
								   va, &copy), -ENOENT);
		} else if (!ret) {
			ret = svm_pagetable_lookup(child->svm_pagetable, va, &copy);
			KUNIT_EXPECT_EQ(test, ret, 0);
			if (!ret) {
				KUNIT_EXPECT_NE(test, copy, pa);
				KUNIT_EXPECT_EQ(test, *(u32 *)copy, 0x13572468U);
				*(u32 *)copy = 0xaabbccdd;
				KUNIT_EXPECT_EQ(test, *(u32 *)pa, 0x13572468U);
			}
		} else {
			KUNIT_FAIL(test, "eager copy failed: %d", ret);
		}
		KUNIT_EXPECT_EQ(test, vma->vm_region->vm_usage, 1);
		KUNIT_EXPECT_FALSE(test, svm_vma_cow(vma, va));
		mmap_write_unlock(child);
		mmap_write_unlock(parent);
		kunit_release_action(test, arm_svm_test_mmput, child);
		KUNIT_EXPECT_EQ(test, *(u32 *)pa, 0x13572468U);
	}
}

static void arm_svm_check_copied_group(struct kunit *test, struct mm_struct *child,
				       unsigned long va, unsigned long tail,
				       unsigned long copy, unsigned int mode,
				       unsigned long before)
{
	struct vm_area_struct *first = vma_lookup(child, va);
	struct vm_area_struct *last = vma_lookup(child, tail);
	struct vm_area_struct *middle = vma_lookup(child, va + PAGE_SIZE);
	void *padding = (void *)(copy + PAGE_SIZE);

	KUNIT_EXPECT_PTR_EQ(test, first->vm_region, last->vm_region);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&mmap_pages_allocated), before + 3);
	if (mode == 2) {
		KUNIT_EXPECT_PTR_EQ(test, middle, NULL);
		KUNIT_EXPECT_PTR_EQ(test, memchr_inv(padding, 0, PAGE_SIZE), NULL);
	} else {
		KUNIT_ASSERT_NOT_NULL(test, middle);
		KUNIT_EXPECT_FALSE(test, middle->vm_flags & VM_WRITE);
		KUNIT_EXPECT_EQ(test, *(u8 *)padding, mode == 11 ? (u8)0 : (u8)0x5a);
	}
}

/* Exercise real protection splits, holes and the actual fork preparation. */
static void arm_svm_eager_geometry_test(struct kunit *test)
{
	unsigned int mode;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	/* ID exhaustion must not wrap to a previously issued identity. */
	KUNIT_EXPECT_EQ(test, nommu_svm_test_next_origin(0), 1ULL);
	KUNIT_EXPECT_EQ(test, nommu_svm_test_next_origin(U64_MAX - 1), U64_MAX);
	KUNIT_EXPECT_EQ(test, nommu_svm_test_next_origin(U64_MAX), 0ULL);
	for (mode = 0; mode < 14; mode++) {
		struct mm_struct *parent = arm_svm_test_mm(test), *child;
		struct vm_area_struct *vma;
		struct svm_fork_plan *plan = NULL;
		struct vma_iterator vmi;
		unsigned long va, pa, last, copy, copy_last, before, tail, extra = 0;
		u64 origin;
		long moved;
		int ret;

		KUNIT_ASSERT_NOT_NULL(test, parent);
		parent->svm_abi_era = 2;
		parent->svm_tcb_size = 48;
		mmap_write_lock(parent);
		ret = arm_svm_mm_prepare(parent, mode >= 8 && mode != 13 ? 4 : 1);
		mmap_write_unlock(parent);
		KUNIT_ASSERT_EQ(test, ret, 0);
		parent->svm_runtime_ready = true;
		kthread_use_mm(parent);
		va = vm_mmap(NULL, 0, 3 * PAGE_SIZE, PROT_READ | PROT_WRITE,
			     MAP_PRIVATE | MAP_ANONYMOUS, 0);
		kthread_unuse_mm(parent);
		KUNIT_ASSERT_FALSE(test, IS_ERR_VALUE(va));
		mmap_read_lock(parent);
		ret = svm_pagetable_lookup(parent->svm_pagetable, va, &pa);
		mmap_read_unlock(parent);
		KUNIT_ASSERT_EQ(test, ret, 0);
		memset((void *)pa, 0x5a, 3 * PAGE_SIZE);
		if (mode == 6 || mode == 8) {
			kthread_use_mm(parent);
			extra = vm_mmap(NULL, va + SZ_1M, PAGE_SIZE, PROT_READ | PROT_WRITE,
					MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, 0);
			kthread_unuse_mm(parent);
			KUNIT_ASSERT_EQ(test, extra, va + SZ_1M);
		} else if ((mode && mode < 6) || mode == 9 || mode >= 11) {
			kthread_use_mm(parent);
			if (mode == 2)
				ret = vm_munmap(va + PAGE_SIZE, PAGE_SIZE);
			else
				ret = sys_mprotect(va + PAGE_SIZE, PAGE_SIZE, PROT_READ);
			kthread_unuse_mm(parent);
			KUNIT_ASSERT_EQ(test, ret, 0);
		}
		tail = va + 2 * PAGE_SIZE;
		if (mode == 8) {
			unsigned long low, target, extra_pa;

			mmap_read_lock(parent);
			ret = svm_pagetable_lookup(parent->svm_pagetable, va, &pa);
			KUNIT_EXPECT_EQ(test, ret, 0);
			ret = svm_pagetable_lookup(parent->svm_pagetable, extra, &extra_pa);
			KUNIT_EXPECT_EQ(test, ret, 0);
			mmap_read_unlock(parent);
			/* Independent allocations, deliberately identical VA-to-PA delta. */
			low = min(pa, extra_pa);
			target = ARM_SVM_VA_BASE + SZ_16M + pa - low;
			moved = arm_svm_test_mremap(parent, va, 3 * PAGE_SIZE,
						    3 * PAGE_SIZE, MREMAP_MAYMOVE | MREMAP_FIXED,
						    target);
			KUNIT_ASSERT_EQ(test, moved, (long)target);
			va = target;
			tail = va + 2 * PAGE_SIZE;
			target = ARM_SVM_VA_BASE + SZ_16M + extra_pa - low;
			moved = arm_svm_test_mremap(parent, extra, PAGE_SIZE,
						    PAGE_SIZE, MREMAP_MAYMOVE | MREMAP_FIXED,
						    target);
			KUNIT_ASSERT_EQ(test, moved, (long)target);
			extra = target;
			parent->svm_runtime_ready = true;
		} else if (mode == 9 || mode == 12) {
			unsigned long target = va + SZ_16M;

			/* Moving a split view must not hide its original allocation. */
			moved = arm_svm_test_mremap(parent, tail, PAGE_SIZE,
						    PAGE_SIZE, MREMAP_MAYMOVE | MREMAP_FIXED,
						    target);
			KUNIT_ASSERT_EQ(test, moved, (long)target);
			tail = target;
			parent->svm_runtime_ready = true;
		}
		if (mode == 10) {
			/* A replacement backing allocation must not inherit the old ID. */
			mmap_read_lock(parent);
			origin = vma_lookup(parent, va)->vm_region->svm_fork_origin;
			mmap_read_unlock(parent);
			moved = arm_svm_test_mremap(parent, va, 3 * PAGE_SIZE,
						    4 * PAGE_SIZE, 0, 0);
			KUNIT_ASSERT_EQ(test, moved, (long)va);
			mmap_read_lock(parent);
			KUNIT_EXPECT_NE(test, vma_lookup(parent, va)->vm_region->svm_fork_origin,
					origin);
			mmap_read_unlock(parent);
			parent->svm_runtime_ready = true;
		}
		child = arm_svm_test_mm(test);
		KUNIT_ASSERT_NOT_NULL(test, child);
		child->svm_abi_era = 2;
		child->svm_tcb_size = 48;
		mmap_write_lock(parent);
		mmap_write_lock_nested(child, SINGLE_DEPTH_NESTING);
		origin = vma_lookup(parent, va)->vm_region->svm_fork_origin;
		KUNIT_EXPECT_NE(test, origin, 0ULL);
		vma_iter_init(&vmi, parent, 0);
		for_each_vma(vmi, vma) {
			if ((mode == 6 || mode == 8) && vma->vm_start == extra)
				KUNIT_EXPECT_NE(test, vma->vm_region->svm_fork_origin, origin);
			else
				KUNIT_EXPECT_EQ(test, vma->vm_region->svm_fork_origin, origin);
			KUNIT_EXPECT_FALSE(test, vma->svm_relro_sealed);
			/* Same fork policy as ordinary shared and excluded mappings. */
			if (mode == 4 || (mode == 3 && vma->vm_start != va))
				vm_flags_set(vma, VM_SHARED);
			if (mode == 5 && vma->vm_start != va)
				vm_flags_set(vma, VM_DONTCOPY);
			if (mode == 11 && vma->vm_start == va + PAGE_SIZE)
				vm_flags_set(vma, VM_WIPEONFORK);
		}
		ret = svm_pagetable_lookup(parent->svm_pagetable, va, &pa);
		KUNIT_EXPECT_EQ(test, ret, 0);
		ret = svm_pagetable_lookup(parent->svm_pagetable,
					   tail, &last);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_EQ(test, last - pa, 2UL * PAGE_SIZE);
		if (mode == 6 || mode == 8) {
			ret = svm_pagetable_lookup(parent->svm_pagetable, extra, &copy);
			KUNIT_EXPECT_EQ(test, ret, 0);
			if (mode == 8)
				KUNIT_EXPECT_EQ(test, copy - extra, pa - va);
			else
				KUNIT_EXPECT_NE(test, copy - extra, pa - va);
		}
		if (mode == 9 || mode == 12)
			KUNIT_EXPECT_NE(test, last - tail, pa - va);
		before = atomic_long_read(&mmap_pages_allocated);
		if (mode == 7) {
			down_write(&nommu_region_sem);
			vma_lookup(parent, va)->vm_region->svm_fork_origin = 0;
			up_write(&nommu_region_sem);
		}
		ret = svm_fork_prepare_mm(child, parent, &plan);
		if (mode == 7) {
			down_write(&nommu_region_sem);
			vma_lookup(parent, va)->vm_region->svm_fork_origin = origin;
			up_write(&nommu_region_sem);
		}
		/* Mixed sharing and unknown origins still fail before child allocation. */
		if (mode == 3 || mode == 7) {
			KUNIT_EXPECT_EQ(test, ret, -EOPNOTSUPP);
			KUNIT_EXPECT_PTR_EQ(test, child->svm_pagetable, NULL);
			KUNIT_EXPECT_EQ(test, child->map_count, 0);
			KUNIT_EXPECT_EQ(test, atomic_long_read(&mmap_pages_allocated), before);
		} else {
			KUNIT_EXPECT_EQ(test, ret, 0);
		}
		if (!ret) {
			if (mode == 12 || mode == 13) {
				unsigned int leaves = mode == 12 ? 3 : 1, j;

				/* Exhaust table capacity before the first or a later slice. */
				for (j = 0; j < leaves; j++) {
					ret = svm_pagetable_map(child->svm_pagetable,
								va + SZ_32M + j * SZ_2M,
								0x8000UL + j * PAGE_SIZE);
					KUNIT_EXPECT_EQ(test, ret, 0);
				}
			}
			vma_iter_init(&vmi, parent, 0);
			for_each_vma(vmi, vma) {
				ret = nommu_svm_test_dup_vma(child, vma, plan);
				if (ret)
					break;
			}
			KUNIT_EXPECT_EQ(test, ret, mode >= 12 ? -ENOMEM : 0);
			if (mode >= 12)
				KUNIT_EXPECT_EQ(test, child->map_count, mode == 12 ? 2 : 0);
			if (!ret) {
				u64 child_origin;

				child_origin = vma_lookup(child, va)->vm_region->svm_fork_origin;

				KUNIT_EXPECT_NE(test, child_origin, 0ULL);
				if (mode == 4)
					KUNIT_EXPECT_EQ(test, child_origin, origin);
				else
					KUNIT_EXPECT_NE(test, child_origin, origin);
			}
			if (!ret && mode != 5) {
				ret = svm_pagetable_lookup(child->svm_pagetable, va, &copy);
				KUNIT_EXPECT_EQ(test, ret, 0);
				ret = svm_pagetable_lookup(child->svm_pagetable,
							   tail, &copy_last);
				KUNIT_EXPECT_EQ(test, ret, 0);
				kunit_info(test, "mode=%u parent_delta=%lx child_first=%lx child_last=%lx\n",
					   mode, pa - va, copy - va,
					   copy_last - va - 2 * PAGE_SIZE);
				KUNIT_EXPECT_EQ(test, copy_last - copy, 2UL * PAGE_SIZE);
				KUNIT_EXPECT_EQ(test, *(u8 *)copy, (u8)0x5a);
				KUNIT_EXPECT_EQ(test, *(u8 *)copy_last, (u8)0x5a);
				if (mode != 4) {
					KUNIT_EXPECT_NE(test, copy, pa);
					*(u8 *)copy = 0xa5;
					KUNIT_EXPECT_EQ(test, *(u8 *)pa, (u8)0x5a);
				}
				if (mode == 1 || mode == 2 || mode == 9 || mode == 11)
					arm_svm_check_copied_group(test, child, va, tail,
								   copy, mode, before);
			}
		}
		svm_fork_plan_destroy(plan);
		mmap_write_unlock(child);
		mmap_write_unlock(parent);
		kunit_release_action(test, arm_svm_test_mmput, child);
		KUNIT_EXPECT_EQ(test, atomic_long_read(&mmap_pages_allocated), before);
		kunit_release_action(test, arm_svm_test_mmput, parent);
	}
}

/* Each mapping is backed by a real private file copy, not synthetic metadata. */
static void arm_svm_relro_file_put(void *data)
{
	fput(data);
}

static void arm_svm_relro_unmount(void *data)
{
	kern_unmount(data);
}

static struct file *arm_svm_relro_file(struct kunit *test)
{
	struct file_system_type *type;
	struct vfsmount *mnt;
	struct inode *inode;
	struct file *file;
	char *data;
	loff_t pos = 0;
	ssize_t written;

	/* Built-in KUnit runs before the initramfs root is available. */
	type = get_fs_type("ramfs");
	if (!type)
		return NULL;
	mnt = kern_mount(type);
	put_filesystem(type);
	if (IS_ERR(mnt))
		return NULL;
	if (kunit_add_action_or_reset(test, arm_svm_relro_unmount, mnt))
		return NULL;
	inode = ramfs_get_inode(mnt->mnt_sb, NULL, S_IFREG | 0600, 0);
	if (!inode)
		return NULL;
	file = alloc_file_pseudo(inode, mnt, "kunit-svm-relro", O_RDWR,
				 &ramfs_file_operations);
	if (IS_ERR(file)) {
		iput(inode);
		return NULL;
	}
	if (kunit_add_action_or_reset(test, arm_svm_relro_file_put, file))
		return NULL;
	data = kunit_kmalloc(test, 2 * PAGE_SIZE, GFP_KERNEL);
	if (!data)
		return NULL;
	memset(data, 0x5a, 2 * PAGE_SIZE);
	written = kernel_write(file, data, 2 * PAGE_SIZE, &pos);
	if (written != 2 * PAGE_SIZE)
		return NULL;
	return file;
}

static struct mm_struct *arm_svm_relro_mm(struct kunit *test)
{
	struct mm_struct *mm = arm_svm_test_mm(test);
	int ret;

	if (!mm)
		return NULL;
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	mmap_write_lock(mm);
	ret = arm_svm_mm_prepare(mm, 2);
	mmap_write_unlock(mm);
	if (ret)
		return NULL;
	mm->svm_runtime_ready = true;
	return mm;
}

static unsigned long arm_svm_relro_map(struct mm_struct *mm, struct file *file,
				       unsigned long size)
{
	unsigned long va;

	kthread_use_mm(mm);
	va = vm_mmap(file, 0, size, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | (file ? 0 : MAP_ANONYMOUS), 0);
	kthread_unuse_mm(mm);
	return va;
}

static void arm_svm_relro_seal_test(struct kunit *test)
{
	struct file *file;
	unsigned int mode;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	file = arm_svm_relro_file(test);
	KUNIT_ASSERT_NOT_NULL(test, file);
	for (mode = 0; mode < 10; mode++) {
		struct mm_struct *mm = arm_svm_relro_mm(test);
		struct vm_area_struct *vma;
		struct page *page = NULL;
		unsigned long va, pa, start;
		u64 sequence;
		u32 value = 0x12345678;
		long nr;
		int ret, expected = 0;

		KUNIT_ASSERT_NOT_NULL(test, mm);
		va = arm_svm_relro_map(mm, mode == 5 ? NULL : file, 2 * PAGE_SIZE);
		KUNIT_ASSERT_FALSE(test, IS_ERR_VALUE(va));
		mmap_write_lock(mm);
		vma = vma_lookup(mm, va);
		ret = svm_pagetable_lookup(mm->svm_pagetable, va, &pa);
		KUNIT_EXPECT_EQ(test, ret, 0);
		if (mode == 7) {
			ret = svm_pagetable_set_cow(mm->svm_pagetable, va, PAGE_SIZE, true);
			KUNIT_EXPECT_EQ(test, ret, 0);
			KUNIT_EXPECT_TRUE(test, svm_pagetable_cow(mm->svm_pagetable, va));
			expected = -EOPNOTSUPP;
		} else if (mode == 8) {
			down_read(&nommu_region_sem);
			ret = svm_got_register(mm, pa, pa + 4, PR_SVM_GOT_MODULE, NULL);
			up_read(&nommu_region_sem);
			KUNIT_EXPECT_EQ(test, ret, 0);
			expected = -EBUSY;
		}
		if (mode == 9) {
			ret = svm_pagetable_map(mm->svm_pagetable, va + SZ_16M, pa);
			KUNIT_EXPECT_EQ(test, ret, 0);
			expected = -ENOTUNIQ;
		}
		sequence = svm_pagetable_sequence(mm->svm_pagetable);
		mmap_write_unlock(mm);
		memset((void *)pa, 0x5a, 2 * PAGE_SIZE);
		start = mode == 1 ? pa : va;
		if (mode == 2 || mode == 3) {
			svm_relro_test_fail_next(mm, mode == 2 ?
						SVM_RELRO_TEST_ALLOC : SVM_RELRO_TEST_COMMIT);
			expected = mode == 2 ? -ENOMEM : -EIO;
		} else if (mode == 4) {
			get_page(virt_to_page((void *)pa));
			expected = -EBUSY;
		} else if (mode == 5 || mode == 6) {
			expected = -ENOENT;
		}
		ret = svm_relro_request(mm, start,
					start + (mode == 6 ? PAGE_SIZE : 2 * PAGE_SIZE), 0, 0);
		KUNIT_EXPECT_EQ_MSG(test, ret, expected, "mode=%u", mode);
		if (mode == 4)
			put_page(virt_to_page((void *)pa));
		mmap_write_lock(mm);
		KUNIT_EXPECT_EQ(test, vma->vm_region->vm_usage, 1);
		KUNIT_EXPECT_EQ(test, *(u8 *)pa, (u8)0x5a);
		if (expected) {
			KUNIT_EXPECT_FALSE(test, vma->svm_relro_sealed);
			KUNIT_EXPECT_TRUE(test, vma->vm_flags & VM_WRITE);
			KUNIT_EXPECT_TRUE(test, vma->vm_flags & VM_MAYWRITE);
			KUNIT_EXPECT_FALSE(test, svm_relro_fork(vma));
			KUNIT_EXPECT_EQ(test, svm_pagetable_sequence(mm->svm_pagetable), sequence);
		} else {
			KUNIT_EXPECT_TRUE(test, vma->svm_relro_sealed);
			KUNIT_EXPECT_FALSE(test, vma->vm_flags & (VM_WRITE | VM_MAYWRITE));
			KUNIT_EXPECT_TRUE(test, svm_relro_fork(vma));
			KUNIT_EXPECT_EQ(test, nommu_svm_prepare_write(vma, false), -EACCES);
			down_read(&nommu_region_sem);
			ret = svm_got_register(mm, pa, pa + 4, PR_SVM_GOT_MODULE, NULL);
			KUNIT_EXPECT_EQ(test, ret, -EACCES);
			up_read(&nommu_region_sem);
		}
		mmap_write_unlock(mm);
		if (!expected) {
			KUNIT_EXPECT_EQ(test, svm_relro_request(mm, va, va + 2 * PAGE_SIZE, 0, 0),
					-EEXIST);
			kthread_use_mm(mm);
			ret = sys_mprotect(va, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE);
			mmap_read_lock(mm);
			nr = get_user_pages(va, 1, FOLL_WRITE | FOLL_FORCE, &page);
			mmap_read_unlock(mm);
			kthread_unuse_mm(mm);
			KUNIT_EXPECT_EQ(test, ret, -EACCES);
			KUNIT_EXPECT_LT(test, nr, 0L);
			if (nr == 1)
				put_page(page);
			ret = access_remote_vm(mm, va, &value, sizeof(value),
					       FOLL_WRITE | FOLL_FORCE);
			KUNIT_EXPECT_EQ(test, ret, 0);
			kthread_use_mm(mm);
			ret = sys_mprotect(va + PAGE_SIZE, PAGE_SIZE, PROT_NONE);
			kthread_unuse_mm(mm);
			KUNIT_EXPECT_EQ(test, ret, 0);
			mmap_write_lock(mm);
			KUNIT_EXPECT_TRUE(test, vma_lookup(mm, va)->svm_relro_sealed);
			KUNIT_EXPECT_TRUE(test, vma_lookup(mm, va + PAGE_SIZE)->svm_relro_sealed);
			KUNIT_EXPECT_TRUE(test, svm_relro_fork(vma_lookup(mm, va)));
			KUNIT_EXPECT_TRUE(test, svm_relro_fork(vma_lookup(mm, va + PAGE_SIZE)));
			mmap_write_unlock(mm);
			KUNIT_EXPECT_EQ(test, svm_relro_request(mm, 0, 0, 0, 0), 0);
			kthread_use_mm(mm);
			ret = sys_mprotect(va, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE);
			kthread_unuse_mm(mm);
			KUNIT_EXPECT_EQ(test, ret, -EACCES);
			mmap_write_lock(mm);
			vma = vma_lookup(mm, va);
			KUNIT_EXPECT_TRUE(test, vma->svm_relro_sealed);
			KUNIT_EXPECT_FALSE(test, svm_relro_fork(vma));
			mmap_write_unlock(mm);
		}
		kunit_release_action(test, arm_svm_test_mmput, mm);
	}
}

static void arm_svm_relro_fork_test(struct kunit *test)
{
	struct file *file;
	unsigned int mode;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	file = arm_svm_relro_file(test);
	KUNIT_ASSERT_NOT_NULL(test, file);
	for (mode = 0; mode < 4; mode++) {
		struct mm_struct *parent = arm_svm_relro_mm(test), *child;
		struct svm_fork_plan *plan = NULL;
		struct vm_area_struct *vma;
		unsigned long va, pa, copy, before;
		int ret;

		KUNIT_ASSERT_NOT_NULL(test, parent);
		va = arm_svm_relro_map(parent, file, PAGE_SIZE);
		KUNIT_ASSERT_FALSE(test, IS_ERR_VALUE(va));
		KUNIT_ASSERT_EQ(test, svm_relro_request(parent, va, va + PAGE_SIZE, 0, 0), 0);
		if (mode == 3)
			KUNIT_EXPECT_EQ(test, svm_relro_request(parent, 0, 0, 0, 0), 0);
		child = arm_svm_test_mm(test);
		KUNIT_ASSERT_NOT_NULL(test, child);
		child->svm_abi_era = 2;
		child->svm_tcb_size = 48;
		mmap_write_lock(parent);
		mmap_write_lock_nested(child, SINGLE_DEPTH_NESTING);
		vma = vma_lookup(parent, va);
		before = atomic_long_read(&mmap_pages_allocated);
		KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(parent->svm_pagetable, va, &pa), 0);
		if (mode == 1)
			svm_relro_test_fail_next(parent, SVM_RELRO_TEST_CLONE);
		ret = svm_fork_prepare_mm(child, parent, &plan);
		KUNIT_EXPECT_EQ(test, ret, mode == 1 ? -ENOMEM : 0);
		if (!ret) {
			if (mode == 2) {
				unsigned int j;

				for (j = 0; j < 2; j++) {
					ret = svm_pagetable_map(child->svm_pagetable,
								va + SZ_32M + j * SZ_2M,
								0x8000UL + j * PAGE_SIZE);
					KUNIT_EXPECT_EQ(test, ret, 0);
				}
			}
			ret = nommu_svm_test_dup_vma(child, vma, plan);
			KUNIT_EXPECT_EQ(test, ret, mode == 2 ? -ENOMEM : 0);
			if (!ret) {
				struct vm_area_struct *new = vma_lookup(child, va);

				svm_relro_finish_clone(child);
				ret = svm_pagetable_lookup(child->svm_pagetable, va, &copy);
				KUNIT_EXPECT_EQ(test, ret, 0);
				if (mode == 3) {
					KUNIT_EXPECT_NE(test, pa, copy);
					KUNIT_EXPECT_FALSE(test, svm_relro_fork(new));
					KUNIT_EXPECT_EQ(test, vma->vm_region->vm_usage, 1);
				} else {
					KUNIT_EXPECT_EQ(test, pa, copy);
					KUNIT_EXPECT_TRUE(test, svm_relro_fork(new));
					KUNIT_EXPECT_EQ(test, vma->vm_region->vm_usage, 2);
				}
				KUNIT_EXPECT_TRUE(test, new->svm_relro_sealed);
				KUNIT_EXPECT_FALSE(test, new->vm_flags & VM_MAYWRITE);
			}
		}
		svm_fork_plan_destroy(plan);
		mmap_write_unlock(child);
		mmap_write_unlock(parent);
		kunit_release_action(test, arm_svm_test_mmput, child);
		KUNIT_EXPECT_EQ(test, atomic_long_read(&mmap_pages_allocated), before);
		KUNIT_EXPECT_EQ(test, vma->vm_region->vm_usage, 1);
		KUNIT_EXPECT_TRUE(test, vma->svm_relro_sealed);
		KUNIT_EXPECT_EQ(test, *(u8 *)pa, (u8)0x5a);
		kunit_release_action(test, arm_svm_test_mmput, parent);
	}
}

static const struct vm_operations_struct arm_svm_reject_vm_ops;

static void arm_svm_partial_child_cleanup_test(struct kunit *test)
{
	struct svm_fork_plan *plan = NULL;
	struct mm_struct *parent, *child;
	struct vm_area_struct *first, *reject;
	unsigned long first_va, reject_va, before;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	parent = arm_svm_relro_mm(test);
	KUNIT_ASSERT_NOT_NULL(test, parent);
	first_va = arm_svm_relro_map(parent, NULL, PAGE_SIZE);
	KUNIT_ASSERT_FALSE(test, IS_ERR_VALUE(first_va));
	reject_va = arm_svm_relro_map(parent, NULL, PAGE_SIZE);
	KUNIT_ASSERT_FALSE(test, IS_ERR_VALUE(reject_va));
	KUNIT_ASSERT_NE(test, first_va, reject_va);
	KUNIT_ASSERT_EQ(test, svm_share_request(parent, first_va,
						first_va + PAGE_SIZE, 0, 0), 0);
	child = arm_svm_test_mm(test);
	KUNIT_ASSERT_NOT_NULL(test, child);
	child->svm_abi_era = 2;
	child->svm_tcb_size = 48;

	mmap_write_lock(parent);
	mmap_write_lock_nested(child, SINGLE_DEPTH_NESTING);
	first = vma_lookup(parent, first_va);
	reject = vma_lookup(parent, reject_va);
	KUNIT_ASSERT_NOT_NULL(test, first);
	KUNIT_ASSERT_NOT_NULL(test, reject);
	reject->vm_ops = &arm_svm_reject_vm_ops;
	before = atomic_long_read(&mmap_pages_allocated);
	ret = svm_fork_prepare_mm(child, parent, &plan);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, nommu_svm_test_dup_vma(child, first, plan), 0);
	KUNIT_EXPECT_EQ(test, first->vm_region->vm_usage, 2);
	KUNIT_EXPECT_EQ(test, nommu_svm_test_dup_vma(child, reject, plan), -EINVAL);
	KUNIT_EXPECT_NOT_NULL(test, vma_lookup(child, first_va));
	KUNIT_EXPECT_PTR_EQ(test, vma_lookup(child, reject_va), NULL);
	svm_fork_plan_destroy(plan);
	mmap_write_unlock(child);
	mmap_write_unlock(parent);

	kunit_release_action(test, arm_svm_test_mmput, child);
	KUNIT_EXPECT_EQ(test, first->vm_region->vm_usage, 1);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&mmap_pages_allocated), before);
	kunit_release_action(test, arm_svm_test_mmput, parent);
}

static struct kunit_case arm_svm_table_cases[] = {
	KUNIT_CASE(arm_svm_relro_seal_test),
	KUNIT_CASE(arm_svm_relro_fork_test),
	KUNIT_CASE(arm_svm_partial_child_cleanup_test),
	KUNIT_CASE(arm_svm_eager_geometry_test),
	KUNIT_CASE(arm_svm_eager_copy_test),
	KUNIT_CASE(arm_svm_clone_contract_test),
	KUNIT_CASE(arm_svm_layout_test),
	KUNIT_CASE(arm_svm_mpu_bank_test),
	KUNIT_CASE(arm_svm_mpu_refill_test),
	KUNIT_CASE(arm_svm_usercopy_prctl_test),
	KUNIT_CASE(arm_svm_legacy_got_test),
	KUNIT_CASE(arm_svm_registry_test),
	KUNIT_CASE(arm_svm_pin_test),
	KUNIT_CASE(arm_svm_pin_capacity_test),
	KUNIT_CASE(arm_svm_emulation_test),
	KUNIT_CASE(arm_svm_exclusive_test),
	KUNIT_CASE(arm_svm_capacity_test),
	KUNIT_CASE(arm_svm_ownership_test),
	KUNIT_CASE(arm_svm_mm_lifecycle_test),
	KUNIT_CASE(arm_svm_copied_context_test),
	KUNIT_CASE(arm_svm_exec_prepare_test),
	KUNIT_CASE(arm_svm_fork_prepare_test),
	KUNIT_CASE(arm_svm_clone_tls_overlap_test),
	KUNIT_CASE(arm_svm_clone_tls_test),
	KUNIT_CASE(arm_svm_clone_tls_refusal_test),
	KUNIT_CASE(arm_svm_tls_tid_test),
	KUNIT_CASE(arm_svm_tls_tid_refusal_test),
	KUNIT_CASE(arm_svm_tls_tid_clone_vm_test),
	KUNIT_CASE(arm_svm_tls_bounds_test),
	KUNIT_CASE(arm_svm_source_span_test),
	KUNIT_CASE(arm_svm_source_split_test),
	KUNIT_CASE(arm_svm_history_munmap_test),
	KUNIT_CASE(arm_svm_history_move_test),
	KUNIT_CASE(arm_svm_history_replace_test),
	KUNIT_CASE(arm_svm_history_usercopy_test),
	KUNIT_CASE(arm_svm_history_usercopy_stale_test),
	KUNIT_CASE(arm_svm_history_gup_remote_test),
	KUNIT_CASE(arm_svm_remote_string_test),
	{}
};

static struct kunit_suite arm_svm_table_suite = {
	.name = "arm_svm_table",
	.test_cases = arm_svm_table_cases,
};

kunit_test_suite(arm_svm_table_suite);

MODULE_LICENSE("GPL");
