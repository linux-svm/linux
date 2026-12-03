// SPDX-License-Identifier: GPL-2.0-only
/* Actual current mappings and the bounded era-2 signal GOT transaction. */
#include <kunit/test.h>
#include <linux/kthread.h>
#include <linux/mm.h>
#include <linux/mman.h>
#include <linux/mmap_lock.h>
#include <linux/personality.h>
#include <linux/sched/mm.h>
#include <linux/sched/signal.h>
#include <linux/sched/task.h>
#include <linux/sched/task_stack.h>
#include <linux/svm_allocator.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <asm/opcodes.h>
#include <asm/ptrace.h>
#include <asm/svm_sigframe.h>
#include <asm/svm_table.h>
#include <asm/unistd.h>

#include "../kernel/signal.h"

enum got_map { GOT_TCB, GOT_STACK, GOT_A, GOT_B, GOT_C, GOT_FD, GOT_CODE, GOT_MAPS };

struct got_fixture {
	struct task_struct *task;
	struct pt_regs regs;
	unsigned long pa[GOT_MAPS];
	unsigned long va[GOT_MAPS];
};

static void got_mmput(void *data)
{
	mmput(data);
}

static struct got_fixture *got_fixture(struct kunit *test)
{
	struct got_fixture *f;
	struct mm_struct *mm;
	struct svm_allocator *allocator;
	unsigned int i;
	unsigned long source_va;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return NULL;
	}
	f = kunit_kzalloc(test, sizeof(*f), GFP_KERNEL);
	if (!f)
		return NULL;
	f->task = kunit_kzalloc(test, sizeof(*f->task), GFP_KERNEL);
	if (!f->task)
		return NULL;
	f->task->stack = kunit_kzalloc(test, THREAD_SIZE, GFP_KERNEL);
	if (!f->task->stack)
		return NULL;
	mm = mm_alloc();
	if (!mm || kunit_add_action_or_reset(test, got_mmput, mm))
		return NULL;
	f->task->mm = mm;
	f->task->personality = FDPIC_FUNCPTRS;
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	if (arm_svm_prepare_exec(mm))
		return NULL;
	kthread_use_mm(mm);
	for (i = 0; i < GOT_MAPS; i++)
		f->pa[i] = vm_mmap(NULL, 0, (i == GOT_STACK ? 8 : 1) * PAGE_SIZE,
				   PROT_READ | PROT_WRITE | (i == GOT_CODE ? PROT_EXEC : 0),
				   MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(mm);
	for (i = 0; i < GOT_MAPS; i++) {
		if (IS_ERR_VALUE(f->pa[i]))
			return NULL;
		mmap_read_lock(mm);
		ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, f->pa[i],
						   (i == GOT_STACK ? 8 : 1) * PAGE_SIZE, &f->va[i]);
		mmap_read_unlock(mm);
		if (ret)
			return NULL;
	}
	/* Fresh exec mappings must not have inherited-source aliases. */
	allocator = svm_pagetable_allocator(mm->svm_pagetable);
	if (!allocator)
		return NULL;
	for (i = 0; i < GOT_MAPS; i++) {
		ret = svm_allocator_resolve(allocator, f->pa[i],
					    (i == GOT_STACK ? 8 : 1) * PAGE_SIZE,
					    &source_va);
		if (ret != -ENOENT)
			return NULL;
	}
	task_thread_info(f->task)->tp_value[0] = f->pa[GOT_TCB] + 64;
	f->regs.ARM_r9 = f->pa[GOT_TCB] + 64;
	*(u32 *)(f->regs.ARM_r9 + 12) = f->pa[GOT_A] + 64;
	return f;
}

static u32 got_value(struct got_fixture *f)
{
	return *(u32 *)(f->pa[GOT_TCB] + 64 + 12);
}

static int got_prepare(struct got_fixture *f, struct arm_svm_sigframe_pending *p,
		       unsigned long frame, enum arm_svm_sigframe_kind kind)
{
	arm_svm_sigframe_begin(f->task, frame + 2048, kind, p);
	arm_svm_sigframe_set_location(p, frame, frame + p->record.frame_size);
	return arm_svm_sigframe_prepare(f->task, &f->regs, p);
}

static int got_deliver(struct got_fixture *f, unsigned long frame,
		       enum arm_svm_sigframe_kind kind, unsigned long handler)
{
	struct arm_svm_sigframe_pending p;
	int ret = got_prepare(f, &p, frame, kind);

	if (!ret)
		ret = arm_svm_sigframe_stage_got(f->task, &p, handler);
	return arm_svm_sigframe_complete(f->task, &f->regs, &p, ret);
}

static void got_nested_test(struct kunit *test)
{
	struct got_fixture *f = got_fixture(test);
	struct arm_svm_sigframe_ledger *l;
	struct arm_svm_sigframe_pending p;
	unsigned long outer, inner;
	u8 before[48];

	KUNIT_ASSERT_NOT_NULL(test, f);
	l = &f->task->thread.svm_sigframes;
	outer = f->pa[GOT_STACK] + 5 * PAGE_SIZE;
	inner = f->pa[GOT_STACK] + 3 * PAGE_SIZE;
	memcpy(before, (void *)f->regs.ARM_r9, sizeof(before));
	KUNIT_ASSERT_EQ(test, got_prepare(f, &p, outer, ARM_SVM_SIGFRAME_LEGACY), 0);
	KUNIT_ASSERT_EQ(test, arm_svm_sigframe_stage_got(f->task, &p,
							 f->pa[GOT_B] + 64), 0);
	KUNIT_EXPECT_EQ(test, memcmp(before, (void *)f->regs.ARM_r9, sizeof(before)), 0);
	KUNIT_ASSERT_EQ(test, arm_svm_sigframe_complete(f->task, &f->regs, &p, 0), 0);
	KUNIT_EXPECT_EQ(test, got_value(f), (u32)(f->pa[GOT_B] + 64));
	KUNIT_EXPECT_EQ(test, l->records[0].tcb_va, f->va[GOT_TCB] + 64);
	KUNIT_EXPECT_EQ(test, l->records[0].interrupted_got_va, f->va[GOT_A] + 64);
	KUNIT_ASSERT_EQ(test, got_deliver(f, inner, ARM_SVM_SIGFRAME_RT,
					  f->pa[GOT_C] + 64), 0);
	KUNIT_ASSERT_EQ(test, l->count, 2U);
	KUNIT_EXPECT_EQ(test, got_value(f), (u32)(f->pa[GOT_C] + 64));
	KUNIT_EXPECT_LT(test, arm_svm_sigframe_complete_return(f->task, &f->regs,
							       inner, ARM_SVM_SIGFRAME_LEGACY), 0);
	KUNIT_EXPECT_LT(test, arm_svm_sigframe_complete_return(f->task, &f->regs,
							       outer, ARM_SVM_SIGFRAME_LEGACY), 0);
	KUNIT_EXPECT_EQ(test, got_value(f), (u32)(f->pa[GOT_C] + 64));
	KUNIT_ASSERT_EQ(test, arm_svm_sigframe_complete_return(f->task, &f->regs,
							       inner, ARM_SVM_SIGFRAME_RT), 0);
	KUNIT_EXPECT_EQ(test, got_value(f), (u32)(f->pa[GOT_B] + 64));
	KUNIT_ASSERT_EQ(test, arm_svm_sigframe_complete_return(f->task, &f->regs,
							       outer, ARM_SVM_SIGFRAME_LEGACY), 0);
	KUNIT_EXPECT_EQ(test, memcmp(before, (void *)f->regs.ARM_r9, sizeof(before)), 0);
	KUNIT_EXPECT_EQ(test, l->count, 0U);
	KUNIT_EXPECT_EQ(test, f->regs.ARM_r9, f->pa[GOT_TCB] + 64);
	KUNIT_EXPECT_FALSE(test, f->task->mm->svm_runtime_ready);
	KUNIT_EXPECT_FALSE(test, svm_fork_enabled(f->task->mm));
}

static void got_zero_test(struct kunit *test)
{
	struct got_fixture *f = got_fixture(test);
	unsigned long frame;

	KUNIT_ASSERT_NOT_NULL(test, f);
	frame = f->pa[GOT_STACK] + PAGE_SIZE;
	*(u32 *)(f->regs.ARM_r9 + 12) = 0;
	KUNIT_ASSERT_EQ(test, got_deliver(f, frame, ARM_SVM_SIGFRAME_RT, 0), 0);
	KUNIT_EXPECT_EQ(test, got_value(f), 0U);
	KUNIT_ASSERT_EQ(test, arm_svm_sigframe_complete_return(f->task, &f->regs,
							       frame, ARM_SVM_SIGFRAME_RT), 0);
	KUNIT_EXPECT_EQ(test, f->task->thread.svm_sigframes.count, 0U);
}

static void got_setup_failure_test(struct kunit *test)
{
	unsigned int scenario;

	for (scenario = 0; scenario < 4; scenario++) {
		struct got_fixture *f = got_fixture(test);
		struct arm_svm_sigframe_pending p;
		struct mm_struct *mm;
		struct vm_area_struct *vma;
		u8 before[48];
		int ret;

		KUNIT_ASSERT_NOT_NULL(test, f);
		mm = f->task->mm;
		memcpy(before, (void *)f->regs.ARM_r9, sizeof(before));
		KUNIT_ASSERT_EQ(test, got_prepare(f, &p, f->pa[GOT_STACK] + PAGE_SIZE,
						  ARM_SVM_SIGFRAME_RT), 0);
		ret = arm_svm_sigframe_stage_got(f->task, &p,
						 scenario ? f->pa[GOT_B] + 64 : 0x1000);
		if (!scenario)
			KUNIT_EXPECT_LT(test, ret, 0);
		else
			KUNIT_ASSERT_EQ(test, ret, 0);
		if (scenario == 1) {
			mmap_write_lock(mm);
			vma = vma_lookup(mm, f->va[GOT_B]);
			vm_flags_clear(vma, VM_READ);
			mmap_write_unlock(mm);
		} else if (scenario == 2) {
			task_thread_info(f->task)->tp_value[0] += 4;
		} else if (scenario == 3) {
			ret = -EFAULT; /* Final invalid regs or failed frame stores. */
		}
		KUNIT_EXPECT_LT(test, arm_svm_sigframe_complete(f->task, &f->regs, &p, ret), 0);
		KUNIT_EXPECT_EQ(test, memcmp(before, (void *)f->regs.ARM_r9, sizeof(before)), 0);
		KUNIT_EXPECT_EQ(test, f->task->thread.svm_sigframes.count, 0U);
		KUNIT_EXPECT_FALSE(test, p.active);
		KUNIT_EXPECT_FALSE(test, p.got_prepared);
		KUNIT_EXPECT_FALSE(test, p.got_staged);
	}
}

static void got_tcb_proof_test(struct kunit *test)
{
	unsigned int scenario;

	for (scenario = 0; scenario < 6; scenario++) {
		struct got_fixture *f = got_fixture(test);
		struct arm_svm_sigframe_pending p;
		struct mm_struct *mm;
		struct vm_area_struct *vma;
		vm_flags_t flags;
		u32 before;
		int ret = 0;

		KUNIT_ASSERT_NOT_NULL(test, f);
		mm = f->task->mm;
		before = got_value(f);
		mmap_write_lock(mm);
		vma = vma_lookup(mm, f->va[GOT_TCB]);
		flags = vma->vm_flags;
		down_write(&nommu_region_sem);
		switch (scenario) {
		case 0:
			vm_flags_clear(vma, VM_WRITE);
			break;
		case 1:
			vm_flags_set(vma, VM_SHARED);
			break;
		case 2:
			vm_flags_clear(vma, VM_MAPPED_COPY);
			break;
		case 3:
			vma->vm_region->vm_usage++;
			break;
		case 4:
			ret = svm_pagetable_unmap(mm->svm_pagetable, f->va[GOT_TCB]);
			break;
		case 5:
			ret = svm_pagetable_set_cow(mm->svm_pagetable,
						    f->va[GOT_TCB], PAGE_SIZE, true);
			break;
		}
		up_write(&nommu_region_sem);
		mmap_write_unlock(mm);
		if (scenario == 5) {
			KUNIT_EXPECT_TRUE(test, svm_pagetable_cow_enabled(mm->svm_pagetable));
			KUNIT_ASSERT_EQ(test, ret, 0);
			ret = got_prepare(f, &p, f->pa[GOT_STACK] + PAGE_SIZE,
					  ARM_SVM_SIGFRAME_RT);
			KUNIT_EXPECT_LT(test, ret, 0);
			KUNIT_EXPECT_EQ(test, got_value(f), before);
			mmap_write_lock(mm);
			down_write(&nommu_region_sem);
			ret = svm_pagetable_set_cow(mm->svm_pagetable,
						    f->va[GOT_TCB], PAGE_SIZE, false);
			up_write(&nommu_region_sem);
			mmap_write_unlock(mm);
			KUNIT_EXPECT_EQ(test, ret, 0);
			continue;
		}
		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_EXPECT_LT(test, got_prepare(f, &p, f->pa[GOT_STACK] + PAGE_SIZE,
						  ARM_SVM_SIGFRAME_RT), 0);
		KUNIT_EXPECT_EQ(test, got_value(f), before);
		KUNIT_EXPECT_EQ(test, f->task->thread.svm_sigframes.count, 0U);
		/* Restore fixture ownership before mm teardown. */
		mmap_write_lock(mm);
		vm_flags_reset(vma, flags);
		down_write(&nommu_region_sem);
		if (scenario == 3)
			vma->vm_region->vm_usage--;
		else if (scenario == 4)
			ret = svm_pagetable_map(mm->svm_pagetable,
						f->va[GOT_TCB], f->pa[GOT_TCB]);
		up_write(&nommu_region_sem);
		mmap_write_unlock(mm);
		KUNIT_EXPECT_EQ(test, ret, 0);
	}
}

static void got_overlap_test(struct kunit *test)
{
	unsigned int scenario;

	for (scenario = 0; scenario < 2; scenario++) {
		struct got_fixture *f = got_fixture(test);
		struct arm_svm_sigframe_pending p;
		unsigned long frame;
		u8 before[48];

		KUNIT_ASSERT_NOT_NULL(test, f);
		memcpy(before, (void *)f->regs.ARM_r9, sizeof(before));
		/* Second case: frame starts after TCB; only exception scratch overlaps. */
		frame = f->regs.ARM_r9 + (scenario ? 64 : 0);
		KUNIT_EXPECT_LT(test, got_prepare(f, &p, frame, ARM_SVM_SIGFRAME_RT), 0);
		KUNIT_EXPECT_EQ(test, memcmp(before, (void *)f->regs.ARM_r9, sizeof(before)), 0);
		KUNIT_EXPECT_FALSE(test, p.got_prepared);
	}
}

static void got_return_failure_test(struct kunit *test)
{
	unsigned int scenario;

	for (scenario = 0; scenario < 6; scenario++) {
		struct got_fixture *f = got_fixture(test);
		struct mm_struct *mm;
		struct pt_regs restored;
		unsigned long frame;
		int ret = 0;

		KUNIT_ASSERT_NOT_NULL(test, f);
		mm = f->task->mm;
		frame = f->pa[GOT_STACK] + PAGE_SIZE;
		KUNIT_ASSERT_EQ(test, got_deliver(f, frame, ARM_SVM_SIGFRAME_RT,
						  f->pa[GOT_B] + 64), 0);
		restored = f->regs;
		if (!scenario) {
			restored.ARM_r9 += 4;
		} else if (scenario == 1) {
			task_thread_info(f->task)->tp_value[0] += 4;
		} else if (scenario == 2) {
			frame += 8;
		} else {
			unsigned int map = scenario == 3 ? GOT_A : GOT_B;

			mmap_write_lock(mm);
			ret = svm_pagetable_unmap(mm->svm_pagetable, f->va[map]);
			if (!ret && scenario == 5)
				ret = svm_pagetable_map(mm->svm_pagetable,
							f->va[map], f->pa[GOT_C]);
			mmap_write_unlock(mm);
		}
		KUNIT_ASSERT_EQ(test, ret, 0);
		ret = arm_svm_sigframe_complete_return(f->task, &restored, frame,
						       ARM_SVM_SIGFRAME_RT);
		KUNIT_EXPECT_LT(test, ret, 0);
		KUNIT_EXPECT_EQ(test, got_value(f), (u32)(f->pa[GOT_B] + 64));
		KUNIT_EXPECT_EQ(test, f->task->thread.svm_sigframes.count, 1U);
		if (scenario >= 3) {
			unsigned int map = scenario == 3 ? GOT_A : GOT_B;

			ret = 0;
			mmap_write_lock(mm);
			if (scenario == 5)
				ret = svm_pagetable_unmap(mm->svm_pagetable, f->va[map]);
			if (!ret)
				ret = svm_pagetable_map(mm->svm_pagetable,
							f->va[map], f->pa[map]);
			mmap_write_unlock(mm);
			KUNIT_ASSERT_EQ(test, ret, 0);
		}
	}
}

static void got_capacity_test(struct kunit *test)
{
	struct got_fixture *f = got_fixture(test);
	struct arm_svm_sigframe_pending p;
	unsigned int i;
	u32 before;

	KUNIT_ASSERT_NOT_NULL(test, f);
	for (i = 0; i < ARM_SVM_SIGFRAME_MAX; i++)
		KUNIT_ASSERT_EQ(test, got_deliver(f, f->pa[GOT_STACK] + 1024 + i * 1536,
						  ARM_SVM_SIGFRAME_RT, f->pa[GOT_B] + 64), 0);
	before = got_value(f);
	KUNIT_EXPECT_EQ(test, got_prepare(f, &p, f->pa[GOT_STACK] + 7 * PAGE_SIZE,
					  ARM_SVM_SIGFRAME_RT), -EOVERFLOW);
	KUNIT_EXPECT_EQ(test, got_value(f), before);
	KUNIT_EXPECT_EQ(test, f->task->thread.svm_sigframes.count, ARM_SVM_SIGFRAME_MAX);
	arm_svm_sigframe_reset_task(f->task);
	f->task->thread.svm_sigframes.uncertain = ARM_SVM_SIGFRAME_INHERITED;
	KUNIT_EXPECT_EQ(test, got_prepare(f, &p, f->pa[GOT_STACK] + PAGE_SIZE,
					  ARM_SVM_SIGFRAME_RT), -EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, got_value(f), before);
}

static void got_retained_test(struct kunit *test)
{
	struct got_fixture *f = got_fixture(test);
	struct arm_svm_sigframe_pending p;
	unsigned long frame, interrupted;

	KUNIT_ASSERT_NOT_NULL(test, f);
	frame = f->pa[GOT_STACK] + 5 * PAGE_SIZE;
	interrupted = f->pa[GOT_STACK] + PAGE_SIZE + 64;
	*(u32 *)(f->regs.ARM_r9 + 12) = interrupted;
	KUNIT_ASSERT_EQ(test, got_deliver(f, frame, ARM_SVM_SIGFRAME_LEGACY,
					  f->pa[GOT_B] + 64), 0);
	/* Reject before a new frame could overwrite the retained interrupted GOT. */
	KUNIT_EXPECT_LT(test, got_prepare(f, &p, interrupted, ARM_SVM_SIGFRAME_RT), 0);
	KUNIT_EXPECT_EQ(test, got_value(f), (u32)(f->pa[GOT_B] + 64));
	f->task->personality = 0;
	KUNIT_EXPECT_LT(test, got_prepare(f, &p, f->pa[GOT_STACK] + 3 * PAGE_SIZE,
					  ARM_SVM_SIGFRAME_RT), 0);
	KUNIT_EXPECT_LT(test, arm_svm_sigframe_complete_return(f->task, &f->regs,
							       frame, ARM_SVM_SIGFRAME_LEGACY), 0);
	KUNIT_EXPECT_EQ(test, got_value(f), (u32)(f->pa[GOT_B] + 64));
	KUNIT_EXPECT_EQ(test, f->task->thread.svm_sigframes.count, 1U);
	f->task->personality = FDPIC_FUNCPTRS;
	KUNIT_ASSERT_EQ(test, arm_svm_sigframe_complete_return(f->task, &f->regs,
							       frame, ARM_SVM_SIGFRAME_LEGACY), 0);
	KUNIT_EXPECT_EQ(test, got_value(f), (u32)interrupted);
}

static void got_other_abi_test(struct kunit *test)
{
	struct got_fixture *f = got_fixture(test);
	unsigned int era;
	u32 before;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, f);
	before = got_value(f);
	for (era = 0; era <= 2; era++) {
		f->task->mm->svm_abi_era = era;
		if (era == 2)
			f->task->personality = 0;
		KUNIT_EXPECT_FALSE(test, arm_svm_sigframe_got_mode(f->task));
		KUNIT_ASSERT_EQ(test, got_deliver(f, f->pa[GOT_STACK] + PAGE_SIZE,
						  ARM_SVM_SIGFRAME_RT, 0x1000), 0);
		KUNIT_EXPECT_EQ(test, got_value(f), before);
		ret = arm_svm_sigframe_complete_return(f->task, &f->regs,
						       f->pa[GOT_STACK] + PAGE_SIZE,
						       ARM_SVM_SIGFRAME_RT);
		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_EXPECT_EQ(test, f->task->thread.svm_sigframes.count, 0U);
	}
}

static void got_restorer_test(struct kunit *test)
{
	unsigned int scenario;

	for (scenario = 0; scenario < 10; scenario++) {
		struct got_fixture *f = got_fixture(test);
		struct arm_svm_sigframe_pending p;
		struct mm_struct *mm;
		struct vm_area_struct *vma;
		unsigned long frame;
		u32 *fd;
		u16 *code;
		int ret;

		KUNIT_ASSERT_NOT_NULL(test, f);
		mm = f->task->mm;
		frame = f->pa[GOT_STACK] + PAGE_SIZE;
		fd = (u32 *)(f->pa[GOT_FD] + 64);
		fd[0] = (f->pa[GOT_CODE] + 64) | 1;
		fd[1] = scenario == 1 ? 0 :
			(scenario == 9 ? f->pa[GOT_B] + 64 : f->pa[GOT_C] + 64);
		code = (u16 *)(f->pa[GOT_CODE] + 64);
		code[0] = __opcode_to_mem_thumb16(scenario >= 8 ? 0x4770 : 0xf04f);
		code[1] = __opcode_to_mem_thumb16(0x0700 | __NR_rt_sigreturn);
		code[2] = __opcode_to_mem_thumb16(0xdf00);
		/* Read-only descriptor is valid; no permission upgrade or rewriting. */
		mmap_write_lock(mm);
		vma = vma_lookup(mm, f->va[GOT_FD]);
		vm_flags_clear(vma, VM_WRITE);
		mmap_write_unlock(mm);
		KUNIT_ASSERT_EQ(test, got_prepare(f, &p, frame, ARM_SVM_SIGFRAME_RT), 0);
		KUNIT_ASSERT_EQ(test, arm_svm_sigframe_stage_restorer(f->task, &p,
								      (unsigned long)fd), 0);
		KUNIT_ASSERT_EQ(test, arm_svm_sigframe_stage_got(f->task, &p,
								 f->pa[GOT_B] + 64), 0);
		if (scenario >= 6 && scenario <= 8) {
			if (scenario == 6) {
				fd[1] = f->pa[GOT_B] + 64;
			} else if (scenario == 7) {
				ret = arm_svm_sigframe_stage_restorer(f->task, &p, 0x1000);
				KUNIT_EXPECT_LT(test, ret, 0);
				ret = arm_svm_sigframe_stage_got(f->task, &p,
								 f->pa[GOT_B] + 64);
				KUNIT_ASSERT_EQ(test, ret, 0);
			}
			ret = arm_svm_sigframe_complete(f->task, &f->regs, &p, 0);
			KUNIT_EXPECT_LT(test, ret, 0);
			KUNIT_EXPECT_EQ(test, got_value(f), (u32)(f->pa[GOT_A] + 64));
			KUNIT_EXPECT_EQ(test, f->task->thread.svm_sigframes.count, 0U);
			KUNIT_EXPECT_FALSE(test, p.active);
			continue;
		}
		KUNIT_ASSERT_EQ(test, arm_svm_sigframe_complete(f->task, &f->regs, &p, 0), 0);
		KUNIT_EXPECT_EQ(test, got_value(f), (u32)(f->pa[GOT_B] + 64));
		/* Direct restorer leaves the handler GOT selected until sigreturn. */
		if (scenario == 2) {
			fd[1] = f->pa[GOT_B] + 64;
		} else if (scenario == 3) {
			fd[0] += 2;
		} else if (scenario >= 4 && scenario <= 5) {
			mmap_write_lock(mm);
			ret = svm_pagetable_unmap(mm->svm_pagetable, f->va[GOT_FD]);
			if (!ret && scenario == 5)
				ret = svm_pagetable_map(mm->svm_pagetable,
							f->va[GOT_FD], f->pa[GOT_A]);
			mmap_write_unlock(mm);
			KUNIT_ASSERT_EQ(test, ret, 0);
		}
		ret = arm_svm_sigframe_complete_return(f->task, &f->regs, frame,
						       ARM_SVM_SIGFRAME_RT);
		if (scenario < 2 || scenario == 9) {
			KUNIT_EXPECT_EQ(test, ret, 0);
			KUNIT_EXPECT_EQ(test, got_value(f), (u32)(f->pa[GOT_A] + 64));
			KUNIT_EXPECT_EQ(test, f->task->thread.svm_sigframes.count, 0U);
		} else {
			KUNIT_EXPECT_LT(test, ret, 0);
			KUNIT_EXPECT_EQ(test, got_value(f), (u32)(f->pa[GOT_B] + 64));
			KUNIT_EXPECT_EQ(test, f->task->thread.svm_sigframes.count, 1U);
		}
		if (scenario >= 4 && scenario <= 5) {
			ret = 0;
			mmap_write_lock(mm);
			if (scenario == 5)
				ret = svm_pagetable_unmap(mm->svm_pagetable, f->va[GOT_FD]);
			if (!ret)
				ret = svm_pagetable_map(mm->svm_pagetable,
							f->va[GOT_FD], f->pa[GOT_FD]);
			mmap_write_unlock(mm);
			KUNIT_ASSERT_EQ(test, ret, 0);
		}
	}
}

static struct kunit_case got_cases[] = {
	KUNIT_CASE(got_nested_test),
	KUNIT_CASE(got_zero_test),
	KUNIT_CASE(got_setup_failure_test),
	KUNIT_CASE(got_tcb_proof_test),
	KUNIT_CASE(got_overlap_test),
	KUNIT_CASE(got_return_failure_test),
	KUNIT_CASE(got_capacity_test),
	KUNIT_CASE(got_other_abi_test),
	KUNIT_CASE(got_retained_test),
	KUNIT_CASE(got_restorer_test),
	{}
};

static struct kunit_suite got_suite = {
	.name = "arm-svm-signal-got",
	.test_cases = got_cases,
};

kunit_test_suite(got_suite);
MODULE_LICENSE("GPL");
