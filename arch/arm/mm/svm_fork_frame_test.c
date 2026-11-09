// SPDX-License-Identifier: GPL-2.0-only
/* Declared fork-frame staging against real child VMAs and source history. */
#include <kunit/test.h>
#include <linux/kthread.h>
#include <linux/mm.h>
#include <linux/mman.h>
#include <linux/mmap_lock.h>
#include <linux/personality.h>
#include <linux/sched/signal.h>
#include <linux/sched/mm.h>
#include <linux/sched/task.h>
#include <linux/sched/task_stack.h>
#include <linux/svm_allocator.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_registry.h>
#include <linux/svm_share.h>
#include <asm/opcodes.h>
#include <asm/svm_fork.h>
#include <asm/svm_table.h>
#include <asm/unistd.h>

enum arm_svm_frame_mapping { FRAME_STACK, FRAME_OTHER, FRAME_CODE, FRAME_MAPS };

static const unsigned long arm_svm_frame_sizes[] = {
	4 * PAGE_SIZE, PAGE_SIZE, PAGE_SIZE,
};

/* Independent fixtures transcribed from the audited libc object disassembly. */
static const u16 arm_svm_frame_fork_fixture[] = {
	0xe92d, 0x0d70, 0xb083, 0x9700, 0xf8cd, 0xe008, 0xf8d9, 0xe00c,
	0xf8cd, 0xe004, 0x46bc, 0xf04f, 0x0702, 0xdf00, 0x4667, 0xf8dd,
	0xe004, 0xf8c9, 0xe00c, 0xf8dd, 0xe008, 0xb003, 0xe8bd, 0x0d70,
	0x4770,
};

static const u16 arm_svm_frame_clone_fixture[] = {
	0xe92d, 0x0d70, 0xb083, 0x9700, 0xf8cd, 0xe008, 0xf8d9, 0xe00c,
	0xf8cd, 0xe004, 0x9c09, 0x46bc, 0xf04f, 0x0778, 0xdf00, 0x4667,
	0xf8dd, 0xe004, 0xf8c9, 0xe00c, 0xf8dd, 0xe008, 0xb003, 0xe8bd,
	0x0d70, 0x4770,
};

struct arm_svm_frame_fixture {
	struct task_struct *child;
	struct arm_svm_fork_plan *plan;
	struct arm_svm_fork_entry entry;
	unsigned long source[FRAME_MAPS];
	unsigned long va[FRAME_MAPS];
	unsigned long pa[FRAME_MAPS];
	void *before[2];
	bool unchanged_before_commit;
};

static void arm_svm_frame_mmput(void *data)
{
	mmput(data);
}

static void arm_svm_frame_free_plan(void *data)
{
	arm_svm_fork_plan_free(data);
}

static struct arm_svm_frame_fixture *arm_svm_frame_fixture(struct kunit *test)
{
	struct arm_svm_frame_fixture *fixture;
	struct svm_allocator *allocator;
	struct svm_history *view, *draft;
	struct mm_struct *mm;
	unsigned int i;
	int ret;

	if (current->mm)
		kunit_skip(test, "requires a kernel thread without an mm");
	fixture = kunit_kzalloc(test, sizeof(*fixture), GFP_KERNEL);
	if (!fixture)
		return NULL;
	fixture->child = kunit_kzalloc(test, sizeof(*fixture->child), GFP_KERNEL);
	if (!fixture->child)
		return NULL;
	fixture->child->stack = kunit_kzalloc(test, THREAD_SIZE, GFP_KERNEL);
	if (!fixture->child->stack)
		return NULL;
	for (i = 0; i < FRAME_MAPS; i++) {
		fixture->source[i] = (unsigned long)kunit_kmalloc(test,
						arm_svm_frame_sizes[i], GFP_KERNEL);
		if (!fixture->source[i])
			return NULL;
		memset((void *)fixture->source[i], 0xa5, arm_svm_frame_sizes[i]);
	}
	for (i = 0; i < ARRAY_SIZE(fixture->before); i++) {
		fixture->before[i] = kunit_kmalloc(test, arm_svm_frame_sizes[i], GFP_KERNEL);
		if (!fixture->before[i])
			return NULL;
	}
	mm = mm_alloc();
	if (!mm)
		return NULL;
	if (kunit_add_action_or_reset(test, arm_svm_frame_mmput, mm))
		return NULL;
	fixture->child->mm = mm;
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	if (arm_svm_prepare_exec(mm))
		return NULL;
	kthread_use_mm(mm);
	for (i = 0; i < FRAME_MAPS; i++)
		fixture->pa[i] = vm_mmap(NULL, 0, arm_svm_frame_sizes[i],
					 PROT_READ | (i == FRAME_CODE ? PROT_EXEC : PROT_WRITE),
					 MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(mm);
	for (i = 0; i < FRAME_MAPS; i++) {
		if (IS_ERR_VALUE(fixture->pa[i]))
			return NULL;
		mmap_read_lock(mm);
		ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, fixture->pa[i],
						   arm_svm_frame_sizes[i], &fixture->va[i]);
		mmap_read_unlock(mm);
		if (ret)
			return NULL;
	}
	allocator = svm_pagetable_allocator(mm->svm_pagetable);
	if (!allocator)
		return NULL;
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (ret)
		goto fail_fixture;
	for (i = 0; i < FRAME_MAPS && !ret; i++)
		ret = svm_history_add(draft, fixture->source[i], fixture->va[i],
				      arm_svm_frame_sizes[i], GFP_KERNEL);
	/* Another ancestor PA for the same canonical stack, never dereferenced. */
	if (!ret)
		ret = svm_history_add(draft, 0x10000000, fixture->va[FRAME_STACK],
				      arm_svm_frame_sizes[FRAME_STACK], GFP_KERNEL);
	if (!ret)
		ret = svm_allocator_history_replace(allocator, draft);
	if (ret) {
		svm_history_put(draft);
		goto fail_fixture;
	}
	ret = arm_svm_fork_plan_alloc(&fixture->plan);
	if (ret)
		return NULL;
	if (kunit_add_action_or_reset(test, arm_svm_frame_free_plan, fixture->plan))
		return NULL;
	return fixture;

fail_fixture:
	return NULL;
}

static void arm_svm_frame_emit(unsigned long pa, const u16 *code, size_t count)
{
	u16 *out = (void *)pa;
	size_t i;

	for (i = 0; i < count; i++)
		out[i] = __opcode_to_mem_thumb16(code[i]);
}

static void arm_svm_frame_reset(struct arm_svm_frame_fixture *fixture,
				enum arm_svm_fork_entry_kind kind)
{
	struct pt_regs *regs = task_pt_regs(fixture->child);
	unsigned long code = fixture->source[FRAME_CODE];
	unsigned long stack = fixture->source[FRAME_STACK];
	u32 *stub = (void *)(fixture->pa[FRAME_STACK] + 128);
	u32 *first = (void *)(fixture->pa[FRAME_STACK] + 512);
	u32 *last = (void *)(fixture->pa[FRAME_OTHER] + 64);
	unsigned int i;

	memset((void *)fixture->pa[FRAME_STACK], 0x5a, arm_svm_frame_sizes[FRAME_STACK]);
	memset((void *)fixture->pa[FRAME_OTHER], 0x5a, PAGE_SIZE);
	memset((void *)fixture->pa[FRAME_CODE], 0, PAGE_SIZE);
	arm_svm_frame_emit(fixture->pa[FRAME_CODE], arm_svm_frame_fork_fixture,
			   ARRAY_SIZE(arm_svm_frame_fork_fixture));
	arm_svm_frame_emit(fixture->pa[FRAME_CODE] + 64, arm_svm_frame_clone_fixture,
			   ARRAY_SIZE(arm_svm_frame_clone_fixture));
	*(u16 *)(fixture->pa[FRAME_CODE] + 128) = __opcode_to_mem_thumb16(0xbf00);
	stub[0] = stack + 512;
	stub[1] = fixture->source[FRAME_OTHER] + 128;
	stub[2] = code + 129;
	for (i = 3; i < 9; i++)
		stub[i] = stack + i * 4;
	first[0] = fixture->va[FRAME_OTHER] + 64;
	first[1] = stack + 1024;
	first[2] = code + 129;
	last[0] = 0;
	last[1] = 0;
	last[2] = code + 129;
	memset(regs, 0, sizeof(*regs));
	for (i = 0; i < 16; i++)
		regs->uregs[i] = stack + 256 + i * 4;
	regs->ARM_cpsr = USR_MODE | PSR_T_BIT;
	regs->ARM_sp = stack + 128;
	regs->ARM_ip = stub[0];
	regs->ARM_lr = stub[1]; /* Live LR is GOT data, not executable code. */
	fixture->entry.kind = kind;
	fixture->entry.entry_va = fixture->va[FRAME_CODE];
	if (kind == ARM_SVM_FORK_ENTRY_FORK) {
		regs->ARM_pc = code + 0x1c;
		regs->ARM_r7 = __NR_fork;
		fixture->entry.continuation_va = fixture->va[FRAME_CODE] + 0x1c;
	} else {
		regs->ARM_pc = code + 64 + 0x1e;
		regs->ARM_r7 = __NR_clone;
		fixture->entry.entry_va += 64;
		fixture->entry.continuation_va = fixture->entry.entry_va + 0x1e;
	}
}

static int arm_svm_frame_run(struct arm_svm_frame_fixture *fixture,
			     const struct arm_svm_fork_entry *entry)
{
	struct kernel_clone_args args = {};
	struct mm_struct *mm = fixture->child->mm;
	struct pt_regs original = *task_pt_regs(fixture->child);
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(fixture->before); i++)
		memcpy(fixture->before[i], (void *)fixture->pa[i], arm_svm_frame_sizes[i]);
	mmap_write_lock(mm);
	down_read(&nommu_region_sem);
	ret = arm_svm_fork_stage_frames_locked(fixture->child, &args, entry, fixture->plan);
	fixture->unchanged_before_commit =
		!memcmp(&original, task_pt_regs(fixture->child), sizeof(original));
	for (i = 0; i < ARRAY_SIZE(fixture->before); i++)
		fixture->unchanged_before_commit &= !memcmp(fixture->before[i],
				(void *)fixture->pa[i], arm_svm_frame_sizes[i]);
	/* Failed staging invalidates the plan; committing it must write nothing. */
	arm_svm_fork_commit_frames_locked(fixture->child, fixture->plan);
	up_read(&nommu_region_sem);
	mmap_write_unlock(mm);
	return ret;
}

static void arm_svm_frame_positive_test(struct kunit *test)
{
	struct arm_svm_frame_fixture *fixture = arm_svm_frame_fixture(test);
	struct pt_regs expected;
	struct pt_regs *regs;
	u32 saved[6], *stub, *first, *last;
	unsigned int kind, i;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	regs = task_pt_regs(fixture->child);
	/* Executable code needs no userspace data-read permission. */
	mmap_write_lock(fixture->child->mm);
	vm_flags_clear(vma_lookup(fixture->child->mm, fixture->va[FRAME_CODE]), VM_READ);
	mmap_write_unlock(fixture->child->mm);
	for (kind = ARM_SVM_FORK_ENTRY_FORK; kind <= ARM_SVM_FORK_ENTRY_CLONE5; kind++) {
		arm_svm_frame_reset(fixture, kind);
		expected = *task_pt_regs(fixture->child);
		stub = (void *)(fixture->pa[FRAME_STACK] + 128);
		first = (void *)(fixture->pa[FRAME_STACK] + 512);
		last = (void *)(fixture->pa[FRAME_OTHER] + 64);
		memcpy(saved, stub + 3, sizeof(saved));
		KUNIT_ASSERT_EQ(test, arm_svm_frame_run(fixture, &fixture->entry), 0);
		KUNIT_EXPECT_TRUE(test, fixture->unchanged_before_commit);
		expected.ARM_pc = fixture->pa[FRAME_CODE] +
			(fixture->entry.continuation_va - fixture->va[FRAME_CODE]);
		expected.ARM_sp = fixture->pa[FRAME_STACK] + 128;
		expected.ARM_ip = fixture->pa[FRAME_STACK] + 512;
		KUNIT_EXPECT_EQ(test, memcmp(&expected, regs, sizeof(expected)), 0);
		KUNIT_EXPECT_EQ(test, memcmp(saved, stub + 3, sizeof(saved)), 0);
		KUNIT_EXPECT_EQ(test, stub[0], (u32)(fixture->pa[FRAME_STACK] + 512));
		KUNIT_EXPECT_EQ(test, stub[1], (u32)(fixture->pa[FRAME_OTHER] + 128));
		KUNIT_EXPECT_EQ(test, stub[2], (u32)(fixture->pa[FRAME_CODE] + 129));
		KUNIT_EXPECT_EQ(test, first[0], (u32)(fixture->pa[FRAME_OTHER] + 64));
		KUNIT_EXPECT_EQ(test, first[1], (u32)(fixture->pa[FRAME_STACK] + 1024));
		KUNIT_EXPECT_EQ(test, first[2], (u32)(fixture->pa[FRAME_CODE] + 129));
		KUNIT_EXPECT_EQ(test, last[0], 0U);
		KUNIT_EXPECT_EQ(test, last[2], (u32)(fixture->pa[FRAME_CODE] + 129));
		for (i = 0; i < FRAME_MAPS; i++)
			KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)fixture->source[i], 0xa5,
							     arm_svm_frame_sizes[i]), NULL);
		KUNIT_EXPECT_FALSE(test, fixture->child->mm->svm_runtime_ready);
		KUNIT_EXPECT_FALSE(test, svm_fork_enabled(fixture->child->mm));
	}
}

static void arm_svm_frame_refusal_test(struct kunit *test)
{
	struct arm_svm_frame_fixture *fixture = arm_svm_frame_fixture(test);
	struct pt_regs original;
	struct pt_regs *regs;
	u32 *last;
	unsigned int scenario, i;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	regs = task_pt_regs(fixture->child);
	for (scenario = 0; scenario < 9; scenario++) {
		arm_svm_frame_reset(fixture, ARM_SVM_FORK_ENTRY_CLONE5);
		last = (void *)(fixture->pa[FRAME_OTHER] + 64);
		switch (scenario) {
		case 0:
			last[2] &= ~1U; /* Invalid LR after two valid records. */
			break;
		case 1:
			last[0] = 0x10000000 + 512; /* Ancestor alias of the first record. */
			break;
		case 2:
			last[0] = fixture->source[FRAME_STACK] + 516;
			break;
		case 3:
			task_pt_regs(fixture->child)->ARM_ip += 4;
			break;
		case 4:
			last[2] = (fixture->source[FRAME_STACK] + 1024) | 1;
			break;
		case 5:
			*(u16 *)(fixture->pa[FRAME_CODE] + PAGE_SIZE - 2) =
				__opcode_to_mem_thumb16(0xf000);
			last[2] = fixture->source[FRAME_CODE] + PAGE_SIZE - 1;
			break;
		case 6:
			last[0] = fixture->source[FRAME_STACK] + 140; /* Opaque stub save area. */
			break;
		case 7:
			/* Hardware exception frame. */
			last[0] = fixture->source[FRAME_STACK] + 116;
			break;
		case 8:
			last[0] = fixture->source[FRAME_STACK] + 92; /* Cross its lower boundary. */
			break;
		}
		original = *task_pt_regs(fixture->child);
		ret = arm_svm_frame_run(fixture, &fixture->entry);
		KUNIT_EXPECT_LT(test, ret, 0);
		if (scenario == 1)
			KUNIT_EXPECT_EQ(test, ret, -ELOOP);
		KUNIT_EXPECT_TRUE(test, fixture->unchanged_before_commit);
		KUNIT_EXPECT_EQ(test, memcmp(&original, regs, sizeof(original)), 0);
		for (i = 0; i < ARRAY_SIZE(fixture->before); i++)
			KUNIT_EXPECT_EQ(test, memcmp(fixture->before[i], (void *)fixture->pa[i],
						     arm_svm_frame_sizes[i]), 0);
	}
}

static void arm_svm_frame_declaration_test(struct kunit *test)
{
	struct arm_svm_frame_fixture *fixture = arm_svm_frame_fixture(test);
	struct svm_allocator *allocator;
	struct svm_history *view, *draft;
	struct mm_struct *mm;
	struct pt_regs original;
	unsigned long other_pa, other_va;
	unsigned int scenario;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	for (scenario = 0; scenario < 3; scenario++) {
		arm_svm_frame_reset(fixture, ARM_SVM_FORK_ENTRY_FORK);
		if (scenario == 1)
			fixture->entry.continuation_va += 2;
		if (scenario == 2)
			*(u16 *)(fixture->pa[FRAME_CODE] + 0x1c) =
				__opcode_to_mem_thumb16(0xbf00);
		ret = arm_svm_frame_run(fixture, scenario ? &fixture->entry : NULL);
		KUNIT_EXPECT_LT(test, ret, 0);
		if (!scenario)
			KUNIT_EXPECT_EQ(test, ret, -EOPNOTSUPP);
		KUNIT_EXPECT_TRUE(test, fixture->unchanged_before_commit);
	}
	arm_svm_frame_reset(fixture, ARM_SVM_FORK_ENTRY_FORK);
	mm = fixture->child->mm;
	original = *task_pt_regs(fixture->child);
	kthread_use_mm(mm);
	other_pa = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_EXEC,
			   MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(mm);
	KUNIT_ASSERT_FALSE(test, IS_ERR_VALUE(other_pa));
	mmap_write_lock(mm);
	ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, other_pa, PAGE_SIZE,
					   &other_va);
	mmap_write_unlock(mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NE(test, other_va, fixture->entry.entry_va);
	arm_svm_frame_emit(other_pa, arm_svm_frame_fork_fixture,
			   ARRAY_SIZE(arm_svm_frame_fork_fixture));
	/* Only the other executable mapping still contains the declared layout. */
	*(u16 *)fixture->pa[FRAME_CODE] = __opcode_to_mem_thumb16(0xbf00);
	allocator = svm_pagetable_allocator(mm->svm_pagetable);
	mmap_write_lock(mm);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (!ret) {
		/* The descriptor is canonical; the saved PC retains its original PA. */
		ret = svm_history_add(draft, fixture->entry.entry_va, other_va,
				      PAGE_SIZE, GFP_KERNEL);
		if (!ret)
			ret = svm_allocator_history_replace(allocator, draft);
		if (ret)
			svm_history_put(draft);
	}
	mmap_write_unlock(mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_EQ(test, original.ARM_pc, fixture->source[FRAME_CODE] + 0x1c);
	ret = arm_svm_frame_run(fixture, &fixture->entry);
	KUNIT_EXPECT_EQ(test, ret, -EPROTO);
	KUNIT_EXPECT_TRUE(test, fixture->unchanged_before_commit);
	KUNIT_EXPECT_EQ(test, memcmp(&original, task_pt_regs(fixture->child), sizeof(original)), 0);
}

static void arm_svm_frame_capacity_test(struct kunit *test)
{
	struct arm_svm_frame_fixture *fixture = arm_svm_frame_fixture(test);
	unsigned int count, i;
	u32 *record;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	for (count = ARM_SVM_FORK_MAX_RECORDS - 1; count <= ARM_SVM_FORK_MAX_RECORDS; count++) {
		arm_svm_frame_reset(fixture, ARM_SVM_FORK_ENTRY_FORK);
		for (i = 0; i < count; i++) {
			record = (void *)(fixture->pa[FRAME_STACK] + 512 + 12 * i);
			record[0] = i + 1 == count ? 0 :
				fixture->source[FRAME_STACK] + 512 + 12 * (i + 1);
			record[1] = 0;
			record[2] = fixture->source[FRAME_CODE] + 129;
		}
		ret = arm_svm_frame_run(fixture, &fixture->entry);
		KUNIT_EXPECT_EQ(test, ret, count == ARM_SVM_FORK_MAX_RECORDS ? -E2BIG : 0);
		KUNIT_EXPECT_TRUE(test, fixture->unchanged_before_commit);
	}
}

struct arm_svm_child_fixture {
	struct arm_svm_frame_fixture *frames;
	struct arm_svm_child_plan *plan;
	void *before[FRAME_MAPS];
	struct pt_regs regs;
	unsigned long tp[2];
	int __user *set_tid;
	int __user *clear_tid;
};

static void arm_svm_child_free_plan(void *data)
{
	arm_svm_child_plan_free(data);
}

static struct arm_svm_child_fixture *arm_svm_child_fixture(struct kunit *test)
{
	struct arm_svm_child_fixture *fixture;
	struct svm_allocator *allocator;
	struct svm_history *view, *draft;
	struct mm_struct *mm;
	unsigned int i;
	int ret;

	fixture = kunit_kzalloc(test, sizeof(*fixture), GFP_KERNEL);
	if (!fixture)
		return NULL;
	fixture->frames = arm_svm_frame_fixture(test);
	if (!fixture->frames)
		return NULL;
	ret = arm_svm_child_plan_alloc(&fixture->plan);
	if (ret)
		return NULL;
	if (kunit_add_action_or_reset(test, arm_svm_child_free_plan, fixture->plan))
		return NULL;
	for (i = 0; i < FRAME_MAPS; i++) {
		fixture->before[i] = kunit_kmalloc(test, arm_svm_frame_sizes[i], GFP_KERNEL);
		if (!fixture->before[i])
			return NULL;
	}
	mm = fixture->frames->child->mm;
	allocator = svm_pagetable_allocator(mm->svm_pagetable);
	mmap_write_lock(mm);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (!ret) {
		ret = svm_history_reserve(draft, 0x20000000, PAGE_SIZE, GFP_KERNEL);
		if (!ret)
			ret = svm_allocator_history_replace(allocator, draft);
		if (ret)
			svm_history_put(draft);
	}
	mmap_write_unlock(mm);
	return ret ? NULL : fixture;
}

static void arm_svm_child_place_tcb(struct arm_svm_child_fixture *fixture,
				    unsigned int map, unsigned long offset)
{
	struct arm_svm_frame_fixture *frames = fixture->frames;
	struct task_struct *child = frames->child;
	unsigned long *tcb = (void *)(frames->pa[map] + offset);

	memset(tcb, 0, 48);
	tcb[7] = 123;
	task_thread_info(child)->tp_value[0] = frames->source[map] + offset;
	task_thread_info(child)->tp_value[1] = 0x1234;
	task_pt_regs(child)->ARM_r9 = frames->source[map] + offset;
}

static void arm_svm_child_reset(struct arm_svm_child_fixture *fixture,
				enum arm_svm_fork_entry_kind kind)
{
	struct arm_svm_frame_fixture *frames = fixture->frames;
	unsigned long source = frames->source[FRAME_OTHER];
	unsigned long *tcb = (void *)(frames->pa[FRAME_OTHER] + 256);

	arm_svm_frame_reset(frames, kind);
	arm_svm_child_place_tcb(fixture, FRAME_OTHER, 256);
	frames->child->set_child_tid = (int __user *)(source + 512);
	frames->child->clear_child_tid = (int __user *)(source + 516);
	tcb[0] = source + 32;
	tcb[1] = 0xdeadbeef;
	tcb[2] = source + 600;
	tcb[3] = source + 604;
	tcb[4] = source + 1024;
	tcb[5] = frames->va[FRAME_OTHER] + 1024;
	tcb[6] = source + 1536;
	tcb[8] = source + 2048;
	tcb[9] = source + 2048;
	tcb[10] = 64;
	tcb[11] = 7;
}

static void arm_svm_child_snapshot(struct arm_svm_child_fixture *fixture)
{
	struct arm_svm_frame_fixture *frames = fixture->frames;
	struct task_struct *child = frames->child;
	unsigned int i;

	fixture->regs = *task_pt_regs(child);
	memcpy(fixture->tp, task_thread_info(child)->tp_value, sizeof(fixture->tp));
	fixture->set_tid = child->set_child_tid;
	fixture->clear_tid = child->clear_child_tid;
	for (i = 0; i < FRAME_MAPS; i++)
		memcpy(fixture->before[i], (void *)frames->pa[i], arm_svm_frame_sizes[i]);
}

static bool arm_svm_child_unchanged(struct arm_svm_child_fixture *fixture)
{
	struct arm_svm_frame_fixture *frames = fixture->frames;
	struct task_struct *child = frames->child;
	unsigned int i;

	if (memcmp(&fixture->regs, task_pt_regs(child), sizeof(fixture->regs)) ||
	    memcmp(fixture->tp, task_thread_info(child)->tp_value, sizeof(fixture->tp)) ||
	    fixture->set_tid != child->set_child_tid ||
	    fixture->clear_tid != child->clear_child_tid)
		return false;
	for (i = 0; i < FRAME_MAPS; i++)
		if (memcmp(fixture->before[i], (void *)frames->pa[i], arm_svm_frame_sizes[i]))
			return false;
	return true;
}

static int arm_svm_child_run(struct kunit *test, struct arm_svm_child_fixture *fixture)
{
	struct arm_svm_frame_fixture *frames = fixture->frames;
	struct kernel_clone_args args = {};
	struct mm_struct *mm = frames->child->mm;
	int ret;

	arm_svm_child_snapshot(fixture);
	mmap_write_lock(mm);
	down_read(&nommu_region_sem);
	ret = arm_svm_fork_stage_child_locked(frames->child, &args,
					      &frames->entry, fixture->plan);
	KUNIT_EXPECT_TRUE(test, arm_svm_child_unchanged(fixture));
	/* A refused transaction must remain inert even when committed. */
	arm_svm_fork_commit_child_locked(frames->child, fixture->plan);
	if (ret)
		KUNIT_EXPECT_TRUE(test, arm_svm_child_unchanged(fixture));
	up_read(&nommu_region_sem);
	mmap_write_unlock(mm);
	KUNIT_EXPECT_FALSE(test, mm->svm_runtime_ready);
	KUNIT_EXPECT_FALSE(test, svm_fork_enabled(mm));
	return ret;
}

static void arm_svm_child_positive_test(struct kunit *test)
{
	struct arm_svm_child_fixture *fixture = arm_svm_child_fixture(test);
	struct arm_svm_frame_fixture *frames;
	struct pt_regs expected;
	unsigned long tcb[12], pa;
	u32 saved[6], *stub, *first, *last;
	unsigned int kind, i;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->frames;
	pa = frames->pa[FRAME_OTHER];
	for (kind = ARM_SVM_FORK_ENTRY_FORK; kind <= ARM_SVM_FORK_ENTRY_CLONE5; kind++) {
		arm_svm_child_reset(fixture, kind);
		/* Linux permits one word to serve both child TID operations. */
		if (kind == ARM_SVM_FORK_ENTRY_CLONE5)
			frames->child->clear_child_tid = frames->child->set_child_tid;
		expected = *task_pt_regs(frames->child);
		stub = (void *)(frames->pa[FRAME_STACK] + 128);
		first = (void *)(frames->pa[FRAME_STACK] + 512);
		last = (void *)(pa + 64);
		memcpy(saved, stub + 3, sizeof(saved));
		memcpy(tcb, (void *)(pa + 256), sizeof(tcb));
		tcb[1] = svm_pagetable_user_root(frames->child->mm->svm_pagetable);
		tcb[2] = pa + 600;
		tcb[3] = pa + 604;
		tcb[4] = pa + 1024;
		tcb[6] = pa + 1536;
		tcb[7] = 0;
		tcb[9] = pa + 2048;
		KUNIT_ASSERT_EQ(test, arm_svm_child_run(test, fixture), 0);
		expected.ARM_pc = frames->pa[FRAME_CODE] +
			(frames->entry.continuation_va - frames->va[FRAME_CODE]);
		expected.ARM_sp = frames->pa[FRAME_STACK] + 128;
		expected.ARM_ip = frames->pa[FRAME_STACK] + 512;
		expected.ARM_r9 = pa + 256;
		KUNIT_EXPECT_EQ(test, memcmp(&expected, task_pt_regs(frames->child),
					     sizeof(expected)), 0);
		KUNIT_EXPECT_EQ(test, memcmp(tcb, (void *)(pa + 256), sizeof(tcb)), 0);
		KUNIT_EXPECT_EQ(test, memcmp(saved, stub + 3, sizeof(saved)), 0);
		KUNIT_EXPECT_EQ(test, task_thread_info(frames->child)->tp_value[0], pa + 256);
		KUNIT_EXPECT_EQ(test, task_thread_info(frames->child)->tp_value[1], 0x1234UL);
		KUNIT_EXPECT_PTR_EQ(test, frames->child->set_child_tid,
				    (int __user *)(frames->va[FRAME_OTHER] + 512));
		KUNIT_EXPECT_PTR_EQ(test, frames->child->clear_child_tid,
				    (int __user *)(frames->va[FRAME_OTHER] +
						  (kind == ARM_SVM_FORK_ENTRY_CLONE5 ? 512 : 516)));
		KUNIT_EXPECT_EQ(test, stub[0], (u32)(frames->pa[FRAME_STACK] + 512));
		KUNIT_EXPECT_EQ(test, stub[1], (u32)(pa + 128));
		KUNIT_EXPECT_EQ(test, stub[2], (u32)(frames->pa[FRAME_CODE] + 129));
		KUNIT_EXPECT_EQ(test, first[0], (u32)(pa + 64));
		KUNIT_EXPECT_EQ(test, first[1], (u32)(frames->pa[FRAME_STACK] + 1024));
		KUNIT_EXPECT_EQ(test, first[2], (u32)(frames->pa[FRAME_CODE] + 129));
		KUNIT_EXPECT_EQ(test, last[0], 0U);
		KUNIT_EXPECT_EQ(test, last[2], (u32)(frames->pa[FRAME_CODE] + 129));
		for (i = 0; i < FRAME_MAPS; i++)
			KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)frames->source[i], 0xa5,
							     arm_svm_frame_sizes[i]), NULL);
	}
}

static void arm_svm_child_late_failure_test(struct kunit *test)
{
	struct arm_svm_child_fixture *fixture = arm_svm_child_fixture(test);
	struct arm_svm_frame_fixture *frames;
	unsigned long *tcb;
	u32 *last;
	unsigned int scenario;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->frames;
	for (scenario = 0; scenario < 3; scenario++) {
		arm_svm_child_reset(fixture, ARM_SVM_FORK_ENTRY_FORK);
		tcb = (void *)(frames->pa[FRAME_OTHER] + 256);
		last = (void *)(frames->pa[FRAME_OTHER] + 64);
		if (!scenario)
			frames->child->clear_child_tid = (int __user *)0x20000010;
		else if (scenario == 1)
			tcb[3] = 0x20000010;
		else
			last[2] &= ~1U;
		KUNIT_EXPECT_EQ(test, arm_svm_child_run(test, fixture),
				scenario == 2 ? -EPROTO : -ESTALE);
	}
}

static void arm_svm_child_restage_failure_test(struct kunit *test)
{
	struct arm_svm_child_fixture *fixture = arm_svm_child_fixture(test);
	struct kernel_clone_args args = {};
	struct mm_struct *mm;
	int first, second;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	arm_svm_child_reset(fixture, ARM_SVM_FORK_ENTRY_FORK);
	mm = fixture->frames->child->mm;
	mmap_write_lock(mm);
	down_read(&nommu_region_sem);
	first = arm_svm_fork_stage_child_locked(fixture->frames->child, &args,
						&fixture->frames->entry, fixture->plan);
	fixture->frames->child->clear_child_tid = (int __user *)0x20000010;
	arm_svm_child_snapshot(fixture);
	second = arm_svm_fork_stage_child_locked(fixture->frames->child, &args,
						 &fixture->frames->entry, fixture->plan);
	arm_svm_fork_commit_child_locked(fixture->frames->child, fixture->plan);
	KUNIT_EXPECT_TRUE(test, arm_svm_child_unchanged(fixture));
	up_read(&nommu_region_sem);
	mmap_write_unlock(mm);
	KUNIT_EXPECT_EQ(test, first, 0);
	KUNIT_EXPECT_EQ(test, second, -ESTALE);
	KUNIT_EXPECT_FALSE(test, mm->svm_runtime_ready);
	KUNIT_EXPECT_FALSE(test, svm_fork_enabled(mm));
}

static void arm_svm_child_tcb_overlap_test(struct kunit *test)
{
	static const struct {
		unsigned int map;
		unsigned long offset;
	} placements[] = {
		{ FRAME_OTHER, 64 }, /* Terminal record. */
		{ FRAME_STACK, 512 }, /* Intermediate record. */
		{ FRAME_STACK, 128 }, /* Initial record. */
		{ FRAME_STACK, 140 }, /* Opaque stub saves. */
		{ FRAME_STACK, 64 }, /* Hardware scratch only. */
		{ FRAME_STACK, 52 }, /* Cross scratch's lower boundary. */
		{ FRAME_OTHER, 20 }, /* Final TCB word touches a record. */
	};
	struct arm_svm_child_fixture *fixture = arm_svm_child_fixture(test);
	struct arm_svm_frame_fixture *frames;
	unsigned int i;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->frames;
	for (i = 0; i < ARRAY_SIZE(placements); i++) {
		arm_svm_child_reset(fixture, ARM_SVM_FORK_ENTRY_FORK);
		arm_svm_child_place_tcb(fixture, placements[i].map, placements[i].offset);
		task_pt_regs(frames->child)->ARM_ip =
			*(u32 *)(frames->pa[FRAME_STACK] + 128);
		KUNIT_EXPECT_EQ(test, arm_svm_child_run(test, fixture), -EINVAL);
	}
}

static void arm_svm_child_tid_overlap_test(struct kunit *test)
{
	static const struct {
		unsigned int map;
		unsigned long offset;
	} placements[] = {
		{ FRAME_OTHER, 64 }, { FRAME_STACK, 512 }, { FRAME_STACK, 128 },
		{ FRAME_STACK, 140 }, { FRAME_STACK, 96 }, { FRAME_OTHER, 256 },
	};
	struct arm_svm_child_fixture *fixture = arm_svm_child_fixture(test);
	struct arm_svm_frame_fixture *frames;
	unsigned int i, clear;
	int __user *tid;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->frames;
	for (clear = 0; clear < 2; clear++) {
		for (i = 0; i < ARRAY_SIZE(placements); i++) {
			arm_svm_child_reset(fixture, ARM_SVM_FORK_ENTRY_FORK);
			tid = (int __user *)(frames->source[placements[i].map] +
					     placements[i].offset);
			if (clear)
				frames->child->clear_child_tid = tid;
			else
				frames->child->set_child_tid = tid;
			KUNIT_EXPECT_EQ(test, arm_svm_child_run(test, fixture), -EINVAL);
		}
	}
}

static void arm_svm_child_boundary_test(struct kunit *test)
{
	struct arm_svm_child_fixture *fixture = arm_svm_child_fixture(test);
	struct arm_svm_frame_fixture *frames;
	unsigned long stub_end;
	unsigned int padded, scenario;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->frames;
	for (padded = 0; padded < 2; padded++) {
		for (scenario = 0; scenario < 4; scenario++) {
			arm_svm_child_reset(fixture, ARM_SVM_FORK_ENTRY_FORK);
			if (padded) {
				memmove((void *)(frames->pa[FRAME_STACK] + 132),
					(void *)(frames->pa[FRAME_STACK] + 128), 36);
				task_pt_regs(frames->child)->ARM_sp += 4;
			}
			stub_end = 128 + 4 * padded + 36;
			switch (scenario) {
			case 0:
				/* TCB ends exactly at the hardware scratch's start. */
				arm_svm_child_place_tcb(fixture, FRAME_STACK, 48);
				break;
			case 1:
				arm_svm_child_place_tcb(fixture, FRAME_STACK, stub_end);
				break;
			case 2:
				frames->child->set_child_tid =
					(int __user *)(frames->source[FRAME_STACK] + 92);
				frames->child->clear_child_tid =
					(int __user *)(frames->source[FRAME_STACK] + stub_end);
				break;
			case 3:
				frames->child->set_child_tid = NULL;
				frames->child->clear_child_tid = NULL;
				break;
			}
			KUNIT_EXPECT_EQ(test, arm_svm_child_run(test, fixture), 0);
		}
	}
}

static void arm_svm_child_code_overlap_test(struct kunit *test)
{
	struct arm_svm_child_fixture *fixture = arm_svm_child_fixture(test);
	struct arm_svm_frame_fixture *frames;
	struct mm_struct *mm;
	unsigned long *tcb;
	u32 *stub, *record;
	unsigned int scenario;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->frames;
	mm = frames->child->mm;
	mmap_write_lock(mm);
	/* An RWX mapping permits the resolver to accept both roles. */
	vm_flags_set(vma_lookup(mm, frames->va[FRAME_CODE]), VM_WRITE);
	vm_flags_set(vma_lookup(mm, frames->va[FRAME_STACK]), VM_EXEC);
	mmap_write_unlock(mm);
	for (scenario = 0; scenario < 7; scenario++) {
		arm_svm_child_reset(fixture, ARM_SVM_FORK_ENTRY_FORK);
		stub = (void *)(frames->pa[FRAME_STACK] + 128);
		record = (void *)(frames->pa[FRAME_OTHER] + 64);
		switch (scenario) {
		case 0:
			/* TCB would overwrite an independently validated saved LR. */
			arm_svm_child_place_tcb(fixture, FRAME_CODE, 256);
			tcb = (void *)(frames->pa[FRAME_CODE] + 256);
			*(u16 *)tcb = __opcode_to_mem_thumb16(0xbf00);
			record[2] = frames->source[FRAME_CODE] + 257;
			break;
		case 1:
			/* TID later writes the final halfword of the whole entry. */
			frames->child->set_child_tid =
				(int __user *)(frames->source[FRAME_CODE] + 48);
			break;
		case 2:
			/* An RWX record aliases its own validated 16-bit LR code. */
			record = (void *)(frames->pa[FRAME_CODE] + 256);
			record[0] = 0;
			record[1] = 0;
			record[2] = frames->source[FRAME_CODE] + 257;
			stub[0] = frames->source[FRAME_CODE] + 256;
			task_pt_regs(frames->child)->ARM_ip = stub[0];
			break;
		case 3:
			/* Exception-return scratch would clobber retained LR code. */
			*(u16 *)(frames->pa[FRAME_STACK] + 96) =
				__opcode_to_mem_thumb16(0xbf00);
			record[2] = frames->source[FRAME_STACK] + 97;
			break;
		case 4:
			/* TID aliases only the second half of a saved 32-bit LR. */
			*(u16 *)(frames->pa[FRAME_CODE] + 256) =
				__opcode_to_mem_thumb16(0xf000);
			*(u16 *)(frames->pa[FRAME_CODE] + 258) =
				__opcode_to_mem_thumb16(0xf800);
			record[2] = frames->source[FRAME_CODE] + 257;
			frames->child->clear_child_tid =
				(int __user *)(frames->source[FRAME_CODE] + 258);
			break;
		case 5:
			frames->child->set_child_tid =
				(int __user *)(frames->source[FRAME_CODE] + 28);
			break;
		case 6:
			/* Opaque stub saves are also protected against code aliases. */
			*(u16 *)(frames->pa[FRAME_STACK] + 140) =
				__opcode_to_mem_thumb16(0xbf00);
			record[2] = frames->source[FRAME_STACK] + 141;
			break;
		}
		KUNIT_EXPECT_EQ(test, arm_svm_child_run(test, fixture), -EINVAL);
	}
}

static void arm_svm_frame_span_coordinates_test(struct kunit *test)
{
	static const struct {
		unsigned int map;
		unsigned long offset;
		unsigned long size;
	} spans[] = {
		{ FRAME_CODE, 48, 2 }, /* Whole declared entry, outside initial PC. */
		{ FRAME_CODE, 28, 2 }, /* Initial PC instruction. */
		{ FRAME_CODE, 128, 2 }, /* Saved 16-bit LR. */
		{ FRAME_CODE, 258, 2 }, /* Second half of saved 32-bit LR. */
		{ FRAME_STACK, 512, 12 }, { FRAME_STACK, 140, 4 },
		{ FRAME_STACK, 96, 4 },
		{ FRAME_STACK, 512, 48 }, /* Full TCB over a record. */
		{ FRAME_STACK, 52, 48 }, /* TCB overlaps only hardware scratch. */
		{ FRAME_CODE, 256, 48 }, /* Full TCB over retained code. */
	};
	static const struct {
		unsigned int map;
		unsigned long offset;
	} disjoint[] = {
		{ FRAME_CODE, 50 }, { FRAME_CODE, 130 }, { FRAME_CODE, 260 },
		{ FRAME_STACK, 94 }, { FRAME_STACK, 164 }, { FRAME_STACK, 524 },
	};
	struct arm_svm_frame_fixture *fixture = arm_svm_frame_fixture(test);
	struct kernel_clone_args args = {};
	struct mm_struct *mm;
	unsigned long va, pa, away_va, away_pa;
	u32 *last;
	unsigned int i, coordinate;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	arm_svm_frame_reset(fixture, ARM_SVM_FORK_ENTRY_FORK);
	last = (void *)(fixture->pa[FRAME_OTHER] + 64);
	last[2] = fixture->source[FRAME_CODE] + 257;
	*(u16 *)(fixture->pa[FRAME_CODE] + 256) = __opcode_to_mem_thumb16(0xf000);
	*(u16 *)(fixture->pa[FRAME_CODE] + 258) = __opcode_to_mem_thumb16(0xf800);
	mm = fixture->child->mm;
	away_va = fixture->va[FRAME_OTHER] + 3000;
	away_pa = fixture->pa[FRAME_OTHER] + 3000;
	mmap_write_lock(mm);
	down_read(&nommu_region_sem);
	ret = arm_svm_fork_stage_frames_locked(fixture->child, &args,
					       &fixture->entry, fixture->plan);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret) {
		for (coordinate = 0; coordinate < 2; coordinate++) {
			for (i = 0; i < ARRAY_SIZE(spans); i++) {
				va = coordinate ? away_va :
					fixture->va[spans[i].map] + spans[i].offset;
				pa = coordinate ?
					fixture->pa[spans[i].map] + spans[i].offset : away_pa;
				ret = arm_svm_fork_check_frame_span_locked(fixture->child,
									   fixture->plan, va, pa,
									   spans[i].size);
				KUNIT_EXPECT_EQ(test, ret, -EINVAL);
			}
			for (i = 0; i < ARRAY_SIZE(disjoint); i++) {
				va = coordinate ? away_va :
					fixture->va[disjoint[i].map] + disjoint[i].offset;
				pa = coordinate ?
					fixture->pa[disjoint[i].map] + disjoint[i].offset : away_pa;
				ret = arm_svm_fork_check_frame_span_locked(fixture->child,
									   fixture->plan, va, pa,
									   2);
				KUNIT_EXPECT_EQ(test, ret, 0);
			}
		}
	}
	up_read(&nommu_region_sem);
	mmap_write_unlock(mm);
	KUNIT_EXPECT_FALSE(test, mm->svm_runtime_ready);
	KUNIT_EXPECT_FALSE(test, svm_fork_enabled(mm));
}

struct arm_svm_signal_fixture {
	struct arm_svm_child_fixture *child;
	struct arm_svm_sigaction_plan *plan;
	struct k_sigaction actions[_NSIG];
};

static void arm_svm_signal_free_plan(void *data)
{
	arm_svm_sigaction_plan_free(data);
}

static struct arm_svm_signal_fixture *arm_svm_signal_fixture(struct kunit *test)
{
	struct arm_svm_signal_fixture *fixture;
	struct task_struct *child;

	if (!IS_ENABLED(CONFIG_BINFMT_ELF_FDPIC))
		kunit_skip(test, "requires FDPIC signal descriptors");
	fixture = kunit_kzalloc(test, sizeof(*fixture), GFP_KERNEL);
	if (!fixture)
		return NULL;
	fixture->child = arm_svm_child_fixture(test);
	if (!fixture->child)
		return NULL;
	child = fixture->child->frames->child;
	child->sighand = kunit_kzalloc(test, sizeof(*child->sighand), GFP_KERNEL);
	if (!child->sighand)
		return NULL;
	refcount_set(&child->sighand->count, 1);
	spin_lock_init(&child->sighand->siglock);
	child->personality |= FDPIC_FUNCPTRS;
	if (arm_svm_sigaction_plan_alloc(&fixture->plan))
		return NULL;
	if (kunit_add_action_or_reset(test, arm_svm_signal_free_plan, fixture->plan))
		return NULL;
	return fixture;
}

static void arm_svm_signal_reset(struct arm_svm_signal_fixture *fixture)
{
	struct arm_svm_frame_fixture *frames = fixture->child->frames;
	struct sigaction *action = &frames->child->sighand->action[0].sa;
	unsigned long *descriptor = (void *)(frames->pa[FRAME_CODE] + 256);

	arm_svm_child_reset(fixture->child, ARM_SVM_FORK_ENTRY_FORK);
	memset(frames->child->sighand->action, 0, sizeof(fixture->actions));
	refcount_set(&frames->child->sighand->count, 1);
	/* Payloads represent the completed typed PA-slot repair, in read-only code. */
	descriptor[0] = frames->pa[FRAME_CODE] + 129;
	descriptor[1] = frames->pa[FRAME_OTHER] + 600;
	descriptor[4] = frames->pa[FRAME_CODE] + 129;
	descriptor[5] = frames->pa[FRAME_OTHER] + 600;
	action->sa_handler = (__sighandler_t)(frames->source[FRAME_CODE] + 256);
	action->sa_restorer = (__sigrestore_t)(frames->source[FRAME_CODE] + 272);
	action->sa_flags = SA_RESTORER | SA_SIGINFO | SA_ONSTACK;
	sigaddset(&action->sa_mask, SIGUSR1);
	/* Inactive restorer bits are opaque and do not identify callable objects. */
	frames->child->sighand->action[1].sa.sa_handler = SIG_IGN;
	frames->child->sighand->action[1].sa.sa_restorer = (__sigrestore_t)0x12345678;
	frames->child->sighand->action[1].sa.sa_flags = SA_RESTORER;
	frames->child->sighand->action[2].sa.sa_restorer = (__sigrestore_t)0x87654320;
}

static int arm_svm_signal_run(struct kunit *test, struct arm_svm_signal_fixture *fixture)
{
	struct arm_svm_child_fixture *joint = fixture->child;
	struct arm_svm_frame_fixture *frames = joint->frames;
	struct kernel_clone_args args = {};
	struct task_struct *child = frames->child;
	struct mm_struct *mm = child->mm;
	int prepared, ret;

	arm_svm_child_snapshot(joint);
	memcpy(fixture->actions, child->sighand->action, sizeof(fixture->actions));
	mmap_write_lock(mm);
	down_read(&nommu_region_sem);
	prepared = arm_svm_fork_stage_child_locked(child, &args, &frames->entry, joint->plan);
	ret = prepared ?: arm_svm_fork_stage_sigactions_locked(child, &args,
							      joint->plan, fixture->plan);
	KUNIT_EXPECT_TRUE(test, arm_svm_child_unchanged(joint));
	KUNIT_EXPECT_EQ(test, memcmp(fixture->actions, child->sighand->action,
				     sizeof(fixture->actions)), 0);
	/* Explicitly cancel both components before testing their no-op commits. */
	if (ret)
		arm_svm_child_plan_discard(joint->plan);
	arm_svm_fork_commit_child_locked(child, joint->plan);
	arm_svm_fork_commit_sigactions_locked(child, fixture->plan);
	if (ret) {
		KUNIT_EXPECT_TRUE(test, arm_svm_child_unchanged(joint));
		KUNIT_EXPECT_EQ(test, memcmp(fixture->actions, child->sighand->action,
					     sizeof(fixture->actions)), 0);
	}
	up_read(&nommu_region_sem);
	mmap_write_unlock(mm);
	KUNIT_EXPECT_EQ(test, prepared, 0);
	KUNIT_EXPECT_EQ(test, memcmp(joint->before[FRAME_CODE],
				     (void *)frames->pa[FRAME_CODE], PAGE_SIZE), 0);
	KUNIT_EXPECT_FALSE(test, mm->svm_runtime_ready);
	KUNIT_EXPECT_FALSE(test, svm_fork_enabled(mm));
	return ret;
}

static void arm_svm_signal_readonly_descriptor_test(struct kunit *test)
{
	struct arm_svm_signal_fixture *fixture = arm_svm_signal_fixture(test);
	struct arm_svm_frame_fixture *frames;
	struct k_sigaction *expected;
	struct vm_area_struct *vma;
	unsigned long handler, restorer;
	unsigned int transport;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->child->frames;
	expected = kunit_kmalloc(test, sizeof(fixture->actions), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, expected);
	for (transport = 0; transport < 3; transport++) {
		arm_svm_signal_reset(fixture);
		if (transport == 1)
			frames->child->sighand->action[0].sa.sa_restorer =
				(__sigrestore_t)(unsigned long)
					frames->child->sighand->action[0].sa.sa_handler;
		if (transport == 2) {
			frames->child->sighand->action[0].sa.sa_handler =
				(__sighandler_t)(frames->va[FRAME_CODE] + 256);
			frames->child->sighand->action[0].sa.sa_restorer =
				(__sigrestore_t)(frames->va[FRAME_CODE] + 272);
		}
		memcpy(expected, frames->child->sighand->action, sizeof(fixture->actions));
		handler = (transport == 2 ? frames->va[FRAME_CODE] :
			   frames->pa[FRAME_CODE]) + 256;
		restorer = frames->pa[FRAME_CODE] + (transport == 1 ? 256 : 272);
		expected[0].sa.sa_handler = (__sighandler_t)handler;
		expected[0].sa.sa_restorer = (__sigrestore_t)restorer;
		KUNIT_ASSERT_EQ(test, arm_svm_signal_run(test, fixture), 0);
		KUNIT_EXPECT_EQ(test, memcmp(expected, frames->child->sighand->action,
					     sizeof(fixture->actions)), 0);
		mmap_read_lock(frames->child->mm);
		vma = vma_lookup(frames->child->mm, frames->va[FRAME_CODE]);
		KUNIT_EXPECT_FALSE(test, vma->vm_flags & VM_WRITE);
		mmap_read_unlock(frames->child->mm);
	}
}

static void arm_svm_signal_unrepaired_descriptor_test(struct kunit *test)
{
	struct arm_svm_signal_fixture *fixture = arm_svm_signal_fixture(test);
	struct arm_svm_frame_fixture *frames;
	unsigned long *descriptor;
	unsigned int scenario;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->child->frames;
	for (scenario = 0; scenario < 3; scenario++) {
		arm_svm_signal_reset(fixture);
		descriptor = (void *)(frames->pa[FRAME_CODE] + 256);
		if (!scenario) {
			descriptor[0] = frames->source[FRAME_CODE] + 129;
		} else if (scenario == 1) {
			descriptor[1] = frames->source[FRAME_OTHER] + 600;
		} else {
			/* The last action fails after the first action staged successfully. */
			frames->child->sighand->action[_NSIG - 1] =
				frames->child->sighand->action[0];
			frames->child->sighand->action[_NSIG - 1].sa.sa_restorer =
				(__sigrestore_t)(frames->source[FRAME_CODE] + PAGE_SIZE - 4);
		}
		if (scenario < 2)
			KUNIT_EXPECT_EQ(test, arm_svm_signal_run(test, fixture), -EOPNOTSUPP);
		else
			KUNIT_EXPECT_LT(test, arm_svm_signal_run(test, fixture), 0);
	}
}

static void arm_svm_signal_joint_overlap_test(struct kunit *test)
{
	struct arm_svm_signal_fixture *fixture = arm_svm_signal_fixture(test);
	struct arm_svm_frame_fixture *frames;
	struct mm_struct *mm;
	unsigned long *descriptor, *tcb;
	unsigned int scenario;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->child->frames;
	mm = frames->child->mm;
	mmap_write_lock(mm);
	vm_flags_set(vma_lookup(mm, frames->va[FRAME_OTHER]), VM_EXEC);
	vm_flags_set(vma_lookup(mm, frames->va[FRAME_STACK]), VM_EXEC);
	mmap_write_unlock(mm);
	for (scenario = 0; scenario < 4; scenario++) {
		arm_svm_signal_reset(fixture);
		descriptor = (void *)(frames->pa[FRAME_CODE] + 256);
		switch (scenario) {
		case 0:
			/* TCB commit would replace the descriptor's second word. */
			tcb = (void *)(frames->pa[FRAME_OTHER] + 256);
			tcb[0] = descriptor[0];
			tcb[1] = descriptor[1];
			frames->child->sighand->action[0].sa.sa_handler =
				(__sighandler_t)(frames->source[FRAME_OTHER] + 256);
			break;
		case 1:
			memcpy((void *)(frames->pa[FRAME_STACK] + 140), descriptor, 8);
			frames->child->sighand->action[0].sa.sa_handler =
				(__sighandler_t)(frames->source[FRAME_STACK] + 140);
			break;
		case 2:
			*(u16 *)(frames->pa[FRAME_OTHER] + 256) =
				__opcode_to_mem_thumb16(0xbf00);
			descriptor[0] = frames->pa[FRAME_OTHER] + 257;
			break;
		case 3:
			*(u16 *)(frames->pa[FRAME_STACK] + 96) =
				__opcode_to_mem_thumb16(0xbf00);
			descriptor[0] = frames->pa[FRAME_STACK] + 97;
			break;
		}
		KUNIT_EXPECT_EQ(test, arm_svm_signal_run(test, fixture), -EINVAL);
	}
}

static void arm_svm_signal_restage_failure_test(struct kunit *test)
{
	struct arm_svm_signal_fixture *fixture = arm_svm_signal_fixture(test);
	struct kernel_clone_args args = {};
	struct arm_svm_frame_fixture *frames;
	struct task_struct *child;
	struct mm_struct *mm;
	int prepared, first, second;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	arm_svm_signal_reset(fixture);
	frames = fixture->child->frames;
	child = frames->child;
	mm = child->mm;
	mmap_write_lock(mm);
	down_read(&nommu_region_sem);
	arm_svm_child_snapshot(fixture->child);
	memcpy(fixture->actions, child->sighand->action, sizeof(fixture->actions));
	prepared = arm_svm_fork_stage_child_locked(child, &args, &frames->entry,
						   fixture->child->plan);
	first = prepared ?: arm_svm_fork_stage_sigactions_locked(child, &args,
								fixture->child->plan,
								fixture->plan);
	KUNIT_EXPECT_TRUE(test, arm_svm_child_unchanged(fixture->child));
	KUNIT_EXPECT_EQ(test, memcmp(fixture->actions, child->sighand->action,
				     sizeof(fixture->actions)), 0);
	child->sighand->action[_NSIG - 1] = child->sighand->action[0];
	child->sighand->action[_NSIG - 1].sa.sa_restorer =
		(__sigrestore_t)(frames->source[FRAME_CODE] + PAGE_SIZE - 4);
	arm_svm_child_snapshot(fixture->child);
	memcpy(fixture->actions, child->sighand->action, sizeof(fixture->actions));
	second = arm_svm_fork_stage_sigactions_locked(child, &args,
						      fixture->child->plan, fixture->plan);
	arm_svm_child_plan_discard(fixture->child->plan);
	/* The earlier successful signal stage and joint stage must both be inert. */
	arm_svm_fork_commit_child_locked(child, fixture->child->plan);
	arm_svm_fork_commit_sigactions_locked(child, fixture->plan);
	KUNIT_EXPECT_TRUE(test, arm_svm_child_unchanged(fixture->child));
	KUNIT_EXPECT_EQ(test, memcmp(fixture->actions, child->sighand->action,
				     sizeof(fixture->actions)), 0);
	up_read(&nommu_region_sem);
	mmap_write_unlock(mm);
	KUNIT_EXPECT_EQ(test, prepared, 0);
	KUNIT_EXPECT_EQ(test, first, 0);
	KUNIT_EXPECT_LT(test, second, 0);
	KUNIT_EXPECT_FALSE(test, mm->svm_runtime_ready);
	KUNIT_EXPECT_FALSE(test, svm_fork_enabled(mm));
}

static void arm_svm_signal_private_sighand_test(struct kunit *test)
{
	struct arm_svm_signal_fixture *fixture = arm_svm_signal_fixture(test);

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	arm_svm_signal_reset(fixture);
	refcount_set(&fixture->child->frames->child->sighand->count, 2);
	KUNIT_EXPECT_EQ(test, arm_svm_signal_run(test, fixture), -EOPNOTSUPP);
	refcount_set(&fixture->child->frames->child->sighand->count, 1);
}

/* Explicit fixed-TCB usable extent; no struct pthread or libgcc offsets. */
static void arm_svm_child_active_stack(struct arm_svm_child_fixture *fixture)
{
	struct arm_svm_frame_fixture *frames = fixture->frames;
	u32 *tcb = (void *)(frames->pa[FRAME_OTHER] + 256);

	tcb[2] = frames->source[FRAME_STACK] + 80;
	tcb[4] = frames->source[FRAME_STACK] + 64;
	tcb[5] = frames->va[FRAME_STACK] + 64;
	tcb[6] = frames->source[FRAME_STACK] + arm_svm_frame_sizes[FRAME_STACK];
	tcb[7] = 123;
}

static void arm_svm_child_anchor_test(struct kunit *test)
{
	struct arm_svm_child_fixture *fixture = arm_svm_child_fixture(test);
	struct arm_svm_frame_fixture *frames;
	u32 *tcb;
	unsigned int kind, i;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->frames;
	tcb = (void *)(frames->pa[FRAME_OTHER] + 256);
	for (kind = ARM_SVM_FORK_ENTRY_FORK; kind <= ARM_SVM_FORK_ENTRY_CLONE5; kind++) {
		arm_svm_child_reset(fixture, kind);
		arm_svm_child_active_stack(fixture);
		KUNIT_ASSERT_EQ(test, arm_svm_child_run(test, fixture), 0);
		KUNIT_EXPECT_EQ(test, tcb[2], (u32)(frames->pa[FRAME_STACK] + 80));
		KUNIT_EXPECT_EQ(test, tcb[4], (u32)(frames->pa[FRAME_STACK] + 64));
		KUNIT_EXPECT_EQ(test, tcb[5], (u32)(frames->va[FRAME_STACK] + 64));
		KUNIT_EXPECT_EQ(test, tcb[6], (u32)(frames->pa[FRAME_STACK] +
						 arm_svm_frame_sizes[FRAME_STACK]));
		/* Independent expected value from the existing libc stamp ABI. */
		KUNIT_EXPECT_EQ(test, tcb[7], 0x80000001U);
		for (i = 0; i < FRAME_MAPS; i++)
			KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)frames->source[i], 0xa5,
							     arm_svm_frame_sizes[i]), NULL);
	}
}

static void arm_svm_child_anchor_suppression_test(struct kunit *test)
{
	struct arm_svm_child_fixture *fixture = arm_svm_child_fixture(test);
	struct arm_svm_frame_fixture *frames;
	u32 *tcb;
	unsigned int scenario;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->frames;
	tcb = (void *)(frames->pa[FRAME_OTHER] + 256);
	for (scenario = 0; scenario < 6; scenario++) {
		arm_svm_child_reset(fixture, ARM_SVM_FORK_ENTRY_FORK);
		arm_svm_child_active_stack(fixture);
		frames->child->sas_ss_sp = 0;
		frames->child->sas_ss_size = 0;
		frames->child->sas_ss_flags = SS_DISABLE;
		switch (scenario) {
		case 0:
			tcb[7] = 0;
			break;
		case 1:
			/* No widening to the VMA merely because SP is in that VMA. */
			tcb[4] += 256;
			tcb[5] += 256;
			break;
		case 2:
			/* An owned but different segment's guard is not active proof. */
			tcb[2] = frames->source[FRAME_OTHER] + 600;
			break;
		case 3:
		case 4:
			frames->child->sas_ss_sp = frames->source[FRAME_STACK];
			frames->child->sas_ss_size = arm_svm_frame_sizes[FRAME_STACK];
			frames->child->sas_ss_flags = scenario == 4 ? SS_AUTODISARM : 0;
			break;
		case 5:
			/* Unresolved enabled task state cannot authorize an anchor. */
			frames->child->sas_ss_sp = 0x20000010;
			frames->child->sas_ss_size = PAGE_SIZE;
			break;
		}
		KUNIT_ASSERT_EQ(test, arm_svm_child_run(test, fixture), 0);
		KUNIT_EXPECT_EQ(test, tcb[7], 0U);
	}
}

static void arm_svm_child_anchor_generation_test(struct kunit *test)
{
	struct arm_svm_child_fixture *fixture = arm_svm_child_fixture(test);
	struct arm_svm_frame_fixture *frames;
	struct svm_stack_header *header, saved;
	struct mm_struct *mm;
	unsigned int scenario;
	int expected;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->frames;
	mm = frames->child->mm;
	header = (void *)(svm_pagetable_user_root(mm->svm_pagetable) - SVM_STACK_HEADER_SIZE);
	saved = *header;
	for (scenario = 0; scenario < 7; scenario++) {
		arm_svm_child_reset(fixture, ARM_SVM_FORK_ENTRY_FORK);
		arm_svm_child_active_stack(fixture);
		mmap_write_lock(mm);
		*header = saved;
		header->gen_hi = 0;
		header->gen_lo = 6;
		expected = 0;
		switch (scenario) {
		case 1:
			header->gen_lo = 7;
			expected = -EAGAIN;
			break;
		case 2:
			header->gen_lo = 0;
			expected = -EAGAIN;
			break;
		case 3:
			header->policy = 1;
			expected = -EPROTO;
			break;
		case 4:
			header->stamp = 0;
			expected = -EPROTO;
			break;
		case 5:
			header->gen_hi = U32_MAX;
			header->gen_lo = U32_MAX;
			expected = -EAGAIN;
			break;
		case 6:
			/* Same low word, another full64 epoch; never copy stamp6. */
			header->gen_hi = 1;
			break;
		}
		mmap_write_unlock(mm);
		KUNIT_EXPECT_EQ(test, arm_svm_child_run(test, fixture), expected);
	}
	mmap_write_lock(mm);
	*header = saved;
	mmap_write_unlock(mm);
}

static void arm_svm_child_anchor_discard_test(struct kunit *test)
{
	struct arm_svm_child_fixture *fixture = arm_svm_child_fixture(test);
	struct kernel_clone_args args = {};
	struct arm_svm_frame_fixture *frames;
	struct mm_struct *mm;
	unsigned int scenario;
	unsigned long va, pa;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->frames;
	mm = frames->child->mm;
	va = frames->va[FRAME_OTHER] + 284;
	pa = frames->pa[FRAME_OTHER] + 284;
	for (scenario = 0; scenario < 3; scenario++) {
		arm_svm_child_reset(fixture, ARM_SVM_FORK_ENTRY_FORK);
		arm_svm_child_active_stack(fixture);
		mmap_write_lock(mm);
		down_read(&nommu_region_sem);
		arm_svm_child_snapshot(fixture);
		ret = arm_svm_fork_stage_child_locked(frames->child, &args,
						      &frames->entry, fixture->plan);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_TRUE(test, arm_svm_child_unchanged(fixture));
		if (!scenario) {
			ret = arm_svm_fork_check_child_read_span_locked(frames->child,
									fixture->plan, va, pa,
									sizeof(u32));
			KUNIT_EXPECT_EQ(test, ret, -EINVAL);
			arm_svm_child_plan_discard(fixture->plan);
		} else if (scenario == 1) {
			frames->child->clear_child_tid = (int __user *)0x20000010;
			arm_svm_child_snapshot(fixture);
			ret = arm_svm_fork_stage_child_locked(frames->child, &args,
							      &frames->entry, fixture->plan);
			KUNIT_EXPECT_EQ(test, ret, -ESTALE);
		} else {
			arm_svm_child_plan_discard(fixture->plan);
		}
		arm_svm_fork_commit_child_locked(frames->child, fixture->plan);
		KUNIT_EXPECT_TRUE(test, arm_svm_child_unchanged(fixture));
		up_read(&nommu_region_sem);
		mmap_write_unlock(mm);
		KUNIT_EXPECT_FALSE(test, mm->svm_runtime_ready);
		KUNIT_EXPECT_FALSE(test, svm_fork_enabled(mm));
	}
}

static int arm_svm_coordinator_register(struct arm_svm_frame_fixture *frames)
{
	struct mm_struct *mm = frames->child->mm;
	struct pr_svm_module_registry request = {
		.version = PR_SVM_REGISTRY_VERSION_1, .size = sizeof(request),
		.operation = PR_SVM_REG_REGISTER_MODULE,
		.phys_start = frames->pa[FRAME_OTHER],
		.phys_end = frames->pa[FRAME_OTHER] + PAGE_SIZE,
		.module_start = frames->pa[FRAME_OTHER],
	};
	struct pr_svm_module_cookie cookie;
	unsigned int kind;
	int ret;

	mmap_write_lock(mm);
	down_read(&nommu_region_sem);
	ret = svm_module_registry(mm, &request);
	cookie = request.cookie;
	for (kind = PR_SVM_FORK_ENTRY_FORK; !ret && kind <= PR_SVM_FORK_ENTRY_CLONE5; kind++) {
		memset(&request, 0, sizeof(request));
		request.version = PR_SVM_REGISTRY_VERSION_1;
		request.size = sizeof(request);
		request.operation = PR_SVM_REG_REGISTER_ENTRY;
		request.type = kind;
		request.cookie = cookie;
		request.module_start = frames->pa[FRAME_OTHER];
		request.phys_start = frames->pa[FRAME_CODE] +
			(kind == PR_SVM_FORK_ENTRY_CLONE5 ? 64 : 0);
		request.phys_end = request.phys_start +
			(kind == PR_SVM_FORK_ENTRY_CLONE5 ? 52 : 50);
		ret = svm_module_registry(mm, &request);
	}
	up_read(&nommu_region_sem);
	mmap_write_unlock(mm);
	return ret;
}

static void arm_svm_coordinator_test(struct kunit *test)
{
	struct arm_svm_signal_fixture *fixture = arm_svm_signal_fixture(test);
	struct kernel_clone_args args = {};
	struct arm_svm_frame_fixture *frames;
	struct pmsav8_svm_cache *cache;
	struct sigaction *action;
	u32 *tcb;
	unsigned int kind;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->child->frames;
	arm_svm_signal_reset(fixture);
	KUNIT_ASSERT_EQ(test, arm_svm_coordinator_register(frames), 0);
	cache = &task_thread_info(frames->child)->svm_mpu_cache;
	tcb = (void *)(frames->pa[FRAME_OTHER] + 256);
	for (kind = ARM_SVM_FORK_ENTRY_FORK; kind <= ARM_SVM_FORK_ENTRY_CLONE5; kind++) {
		arm_svm_signal_reset(fixture);
		if (kind == ARM_SVM_FORK_ENTRY_CLONE5) {
			task_pt_regs(frames->child)->ARM_pc =
				frames->source[FRAME_CODE] + 64 + 0x1e;
			task_pt_regs(frames->child)->ARM_r7 = __NR_clone;
		}
		arm_svm_child_active_stack(fixture->child);
		KUNIT_EXPECT_EQ(test, task_pt_regs(frames->child)->ARM_pc,
				frames->source[FRAME_CODE] +
				(kind == ARM_SVM_FORK_ENTRY_CLONE5 ? 64 + 0x1e : 0x1c));
		memset(cache, 0xa5, sizeof(*cache));
		KUNIT_ASSERT_EQ(test, arm_svm_fork_prepare_child(frames->child, &args), 0);
		action = &frames->child->sighand->action[0].sa;
		KUNIT_EXPECT_EQ(test, (unsigned long)action->sa_handler,
				frames->pa[FRAME_CODE] + 256);
		KUNIT_EXPECT_EQ(test, (unsigned long)action->sa_restorer,
				frames->pa[FRAME_CODE] + 272);
		KUNIT_EXPECT_EQ(test, tcb[7], 0x80000001U);
		KUNIT_EXPECT_EQ(test, task_pt_regs(frames->child)->ARM_pc,
				frames->pa[FRAME_CODE] +
				(kind == ARM_SVM_FORK_ENTRY_CLONE5 ? 64 + 0x1e : 0x1c));
		KUNIT_EXPECT_EQ(test, task_pt_regs(frames->child)->ARM_sp,
				frames->pa[FRAME_STACK] + 128);
		KUNIT_EXPECT_PTR_EQ(test, memchr_inv(cache, 0, sizeof(*cache)), NULL);
		KUNIT_EXPECT_FALSE(test, frames->child->mm->svm_runtime_ready);
		KUNIT_EXPECT_FALSE(test, svm_fork_enabled(frames->child->mm));
	}
}

static void arm_svm_coordinator_fixed_donor_test(struct kunit *test)
{
	struct arm_svm_signal_fixture *fixture = arm_svm_signal_fixture(test);
	struct arm_svm_frame_fixture *frames;
	struct svm_fork_entry declared;
	struct kernel_clone_args args = {};
	int ret;
	unsigned int kind;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->child->frames;
	for (kind = ARM_SVM_FORK_ENTRY_FORK; kind <= ARM_SVM_FORK_ENTRY_CLONE5; kind++) {
		unsigned long continuation = frames->va[FRAME_CODE] +
			(kind == ARM_SVM_FORK_ENTRY_CLONE5 ?
			 64 + ARM_SVM_CLONE5_ENTRY_CONTINUATION_OFFSET :
			 ARM_SVM_FORK_ENTRY_CONTINUATION_OFFSET);

		arm_svm_signal_reset(fixture);
		if (kind == ARM_SVM_FORK_ENTRY_CLONE5) {
			task_pt_regs(frames->child)->ARM_pc =
				frames->source[FRAME_CODE] + 64 +
				ARM_SVM_CLONE5_ENTRY_CONTINUATION_OFFSET;
			task_pt_regs(frames->child)->ARM_r7 = __NR_clone;
		}
		arm_svm_child_active_stack(fixture->child);
		mmap_read_lock(frames->child->mm);
		down_read(&nommu_region_sem);
		ret = svm_registry_fork_entry(frames->child->mm, continuation,
					      &declared);
		up_read(&nommu_region_sem);
		mmap_read_unlock(frames->child->mm);
		KUNIT_EXPECT_EQ(test, ret, -ENOENT);
		KUNIT_ASSERT_EQ(test,
				arm_svm_fork_prepare_child(frames->child, &args), 0);
		KUNIT_EXPECT_EQ(test, task_pt_regs(frames->child)->ARM_pc,
				frames->pa[FRAME_CODE] +
				(kind == ARM_SVM_FORK_ENTRY_CLONE5 ?
				 64 + ARM_SVM_CLONE5_ENTRY_CONTINUATION_OFFSET :
				 ARM_SVM_FORK_ENTRY_CONTINUATION_OFFSET));
		KUNIT_EXPECT_EQ(test, ((u32 *)(frames->pa[FRAME_OTHER] + 256))[7],
				0x80000001U);
		KUNIT_EXPECT_FALSE(test, frames->child->mm->svm_runtime_ready);
		KUNIT_EXPECT_FALSE(test, svm_fork_enabled(frames->child->mm));
	}
}

static void arm_svm_coordinator_failure_test(struct kunit *test)
{
	struct arm_svm_signal_fixture *fixture = arm_svm_signal_fixture(test);
	struct kernel_clone_args args = {};
	struct arm_svm_frame_fixture *frames;
	struct pmsav8_svm_cache *cache, before;
	u32 *descriptor;
	unsigned int scenario;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->child->frames;
	arm_svm_signal_reset(fixture);
	cache = &task_thread_info(frames->child)->svm_mpu_cache;
	/* A code-shaped PC with no explicit declaration must not run a repair. */
	task_pt_regs(frames->child)->ARM_r7 = __NR_execve;
	arm_svm_child_snapshot(fixture->child);
	ret = arm_svm_fork_prepare_child(frames->child, &args);
	KUNIT_EXPECT_EQ(test, ret, -EOPNOTSUPP);
	KUNIT_EXPECT_TRUE(test, arm_svm_child_unchanged(fixture->child));
	KUNIT_ASSERT_EQ(test, arm_svm_coordinator_register(frames), 0);
	for (scenario = 0; scenario < 3; scenario++) {
		arm_svm_signal_reset(fixture);
		arm_svm_child_active_stack(fixture->child);
		memset(cache, 0xa5, sizeof(*cache));
		before = *cache;
		if (!scenario) {
			/* Final action fails after all joint writes have been staged. */
			descriptor = (void *)(frames->pa[FRAME_CODE] + 256);
			descriptor[0] = frames->source[FRAME_CODE] + 129;
			mmap_write_lock(frames->child->mm);
			down_read(&nommu_region_sem);
			ret = arm_svm_fork_stage_child_locked(frames->child, &args,
							      &frames->entry, fixture->child->plan);
			KUNIT_EXPECT_EQ(test, ret, 0);
			arm_svm_child_plan_discard(fixture->child->plan);
			up_read(&nommu_region_sem);
			mmap_write_unlock(frames->child->mm);
		} else if (scenario == 1) {
			frames->child->thread.svm_sigframes.count = 1;
		} else {
			args.stack = frames->source[FRAME_STACK] + 128;
		}
		arm_svm_child_snapshot(fixture->child);
		memcpy(fixture->actions, frames->child->sighand->action, sizeof(fixture->actions));
		ret = arm_svm_fork_prepare_child(frames->child, &args);
		KUNIT_EXPECT_EQ(test, ret, -EOPNOTSUPP);
		KUNIT_EXPECT_TRUE(test, arm_svm_child_unchanged(fixture->child));
		KUNIT_EXPECT_EQ(test, memcmp(&before, cache, sizeof(before)), 0);
		KUNIT_EXPECT_EQ(test, memcmp(fixture->actions, frames->child->sighand->action,
					     sizeof(fixture->actions)), 0);
		KUNIT_EXPECT_FALSE(test, frames->child->mm->svm_runtime_ready);
		frames->child->thread.svm_sigframes.count = 0;
		args.stack = 0;
	}
}

static int arm_svm_coordinator_worker(void *data)
{
	return 0;
}

static void arm_svm_coordinator_pre_mm_test(struct kunit *test)
{
	struct arm_svm_frame_fixture *frames = arm_svm_frame_fixture(test);
	struct kernel_clone_args args = {};

	KUNIT_ASSERT_NOT_NULL(test, frames);
	frames->child->mm->svm_runtime_ready = true;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_pre_mm(frames->child, &args), 0);
	frames->child->thread.svm_sigframes.count = 1;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_pre_mm(frames->child, &args), -EOPNOTSUPP);
	frames->child->thread.svm_sigframes.uncertain = ARM_SVM_SIGFRAME_OVERFLOW;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_pre_mm(frames->child, &args), -EOVERFLOW);
	args.flags = CLONE_VM;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_pre_mm(frames->child, &args), -EINVAL);
	args.flags |= CLONE_SETTLS;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_pre_mm(frames->child, &args), 0);
	args.flags = 0;
	args.fn = arm_svm_coordinator_worker;
	KUNIT_EXPECT_EQ(test, arm_svm_fork_pre_mm(frames->child, &args), 0);
	frames->child->thread.svm_sigframes.count = 0;
	frames->child->thread.svm_sigframes.uncertain = 0;
	frames->child->mm->svm_runtime_ready = false;
}

static void arm_svm_fixed_donor_pre_mm_test(struct kunit *test)
{
	struct arm_svm_child_fixture *fixture = arm_svm_child_fixture(test);
	struct kernel_clone_args args = {};
	struct arm_svm_frame_fixture *frames;
	unsigned long *tcb;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	frames = fixture->frames;
	arm_svm_child_reset(fixture, ARM_SVM_FORK_ENTRY_FORK);
	tcb = (void *)(frames->pa[FRAME_OTHER] + 256);
	tcb[1] = svm_pagetable_user_root(frames->child->mm->svm_pagetable);
	KUNIT_EXPECT_FALSE(test, frames->child->mm->svm_runtime_ready);
	KUNIT_EXPECT_EQ(test, arm_svm_fork_pre_mm(frames->child, &args), 0);
	KUNIT_EXPECT_TRUE(test, frames->child->mm->svm_runtime_ready);
}

static void arm_svm_share_fork_test(struct kunit *test)
{
	struct arm_svm_frame_fixture *fixture = arm_svm_frame_fixture(test);
	struct mm_struct *parent, *child;
	struct vm_area_struct *parent_vma, *child_vma;
	struct svm_fork_plan *plan = NULL;
	unsigned long share_start = 0, share_end = 0;
	unsigned long parent_backing = 0, child_backing = 0;
	bool child_shared = false;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, fixture);
	parent = fixture->child->mm;
	mmap_write_lock(parent);
	parent_vma = vma_lookup(parent, fixture->va[FRAME_OTHER]);
	if (parent_vma && parent_vma->vm_region) {
		share_start = parent_vma->vm_region->vm_start;
		share_end = parent_vma->vm_region->vm_top;
	}
	mmap_write_unlock(parent);
	KUNIT_ASSERT_NOT_NULL(test, parent_vma);
	KUNIT_ASSERT_NE(test, share_start, 0UL);
	KUNIT_ASSERT_GT(test, share_end, share_start);

	/* A duplicate request must fail without removing the donor-backed row. */
	ret = svm_share_request(parent, share_start, share_end, 0, 0);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = svm_share_request(parent, share_start, share_end, 0, 0);
	KUNIT_EXPECT_EQ(test, ret, -EEXIST);
	mmap_write_lock(parent);
	parent_vma = vma_lookup(parent, fixture->va[FRAME_OTHER]);
	if (parent_vma)
		parent_backing = nommu_vma_backing(parent_vma, parent_vma->vm_start);
	KUNIT_EXPECT_TRUE(test, parent_vma && svm_share_fork(parent_vma));
	mmap_write_unlock(parent);
	KUNIT_ASSERT_NOT_NULL(test, parent_vma);

	child = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, child);
	ret = kunit_add_action_or_reset(test, arm_svm_frame_mmput, child);
	KUNIT_ASSERT_EQ(test, ret, 0);
	mmap_write_lock(parent);
	mmap_write_lock(child);
	ret = svm_fork_prepare_mm(child, parent, &plan);
	if (!ret)
		ret = nommu_svm_test_dup_vma(child, parent_vma, plan);
	if (!ret)
		ret = svm_fork_clone_metadata(child, parent);
	child_vma = ret ? NULL : vma_lookup(child, parent_vma->vm_start);
	if (child_vma) {
		child_backing = nommu_vma_backing(child_vma, child_vma->vm_start);
		child_shared = svm_share_fork(child_vma);
	}
	mmap_write_unlock(child);
	mmap_write_unlock(parent);
	svm_fork_plan_destroy(plan);

	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, child_vma);
	KUNIT_EXPECT_TRUE(test, child_vma->vm_region == parent_vma->vm_region);
	KUNIT_EXPECT_EQ(test, child_backing, parent_backing);
	KUNIT_EXPECT_EQ(test, child_backing, share_start);
	KUNIT_EXPECT_TRUE(test, child_shared);
}

static struct kunit_case arm_svm_frame_cases[] = {
	KUNIT_CASE(arm_svm_coordinator_test),
	KUNIT_CASE(arm_svm_coordinator_fixed_donor_test),
	KUNIT_CASE(arm_svm_coordinator_failure_test),
	KUNIT_CASE(arm_svm_coordinator_pre_mm_test),
	KUNIT_CASE(arm_svm_fixed_donor_pre_mm_test),
	KUNIT_CASE(arm_svm_share_fork_test),
	KUNIT_CASE(arm_svm_child_anchor_test),
	KUNIT_CASE(arm_svm_child_anchor_suppression_test),
	KUNIT_CASE(arm_svm_child_anchor_generation_test),
	KUNIT_CASE(arm_svm_child_anchor_discard_test),
	KUNIT_CASE(arm_svm_frame_positive_test),
	KUNIT_CASE(arm_svm_frame_refusal_test),
	KUNIT_CASE(arm_svm_frame_declaration_test),
	KUNIT_CASE(arm_svm_frame_capacity_test),
	KUNIT_CASE(arm_svm_child_positive_test),
	KUNIT_CASE(arm_svm_child_late_failure_test),
	KUNIT_CASE(arm_svm_child_restage_failure_test),
	KUNIT_CASE(arm_svm_child_tcb_overlap_test),
	KUNIT_CASE(arm_svm_child_tid_overlap_test),
	KUNIT_CASE(arm_svm_child_boundary_test),
	KUNIT_CASE(arm_svm_child_code_overlap_test),
	KUNIT_CASE(arm_svm_frame_span_coordinates_test),
	KUNIT_CASE(arm_svm_signal_readonly_descriptor_test),
	KUNIT_CASE(arm_svm_signal_unrepaired_descriptor_test),
	KUNIT_CASE(arm_svm_signal_joint_overlap_test),
	KUNIT_CASE(arm_svm_signal_private_sighand_test),
	KUNIT_CASE(arm_svm_signal_restage_failure_test),
	{}
};

static struct kunit_suite arm_svm_frame_suite = {
	.name = "arm_svm_fork_frame",
	.test_cases = arm_svm_frame_cases,
};

kunit_test_suite(arm_svm_frame_suite);

MODULE_LICENSE("GPL");
