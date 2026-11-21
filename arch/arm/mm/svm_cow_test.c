// SPDX-License-Identifier: GPL-2.0-only
/* Exercise real ARM table, MPU snapshot and checked-copy implementations. */
#include <kunit/test.h>
#include <linux/mm.h>
#include <linux/kthread.h>
#include <linux/mman.h>
#include <linux/sched/mm.h>
#include <linux/syscalls.h>
#include <linux/svm_allocator.h>
#include <linux/svm_cow_stats.h>
#include <linux/mmap_lock.h>
#include <linux/rcuwait.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <asm/mpu.h>
#include <asm/ptrace.h>
#include <asm/opcodes.h>
#include <asm/svm_table.h>
#include "svm_internal.h"

#define ARM_SVM_COW_AP_MASK (3U << 1)
#define ARM_SVM_COW_TEST_CODE (ARM_SVM_VA_BASE + 0x10000)
#define ARM_SVM_COW_TEST_STACK (ARM_SVM_VA_BASE + 0x20000)
#define ARM_SVM_COW_TEST_DATA (ARM_SVM_VA_BASE + 0x30000)

enum { ARM_SVM_COW_CODE, ARM_SVM_COW_STACK, ARM_SVM_COW_DATA, ARM_SVM_COW_PARTS };

struct arm_svm_cow_fixture {
	struct mm_struct *mm;
	struct arm_svm_table *table;
	struct vm_area_struct vma[ARM_SVM_COW_PARTS];
	struct vm_region region[ARM_SVM_COW_PARTS];
	unsigned long page[ARM_SVM_COW_PARTS];
	bool owned[ARM_SVM_COW_PARTS];
};

static void arm_svm_cow_cleanup(void *data)
{
	struct arm_svm_cow_fixture *f = data;
	unsigned int i;

	mtree_destroy(&f->mm->mm_mt);
	arm_svm_table_destroy(f->table);
	for (i = 0; i < ARM_SVM_COW_PARTS; i++)
		if (f->owned[i])
			free_pages(f->page[i], i == ARM_SVM_COW_DATA ? 1 : 0);
}

static struct arm_svm_cow_fixture *
arm_svm_cow_fixture(struct kunit *test, struct arm_svm_cow_fixture *shared)
{
	const unsigned long starts[] = { ARM_SVM_COW_TEST_CODE,
		ARM_SVM_COW_TEST_STACK, ARM_SVM_COW_TEST_DATA };
	struct arm_svm_cow_fixture *f;
	unsigned int i;
	int ret;

	f = kunit_kzalloc(test, sizeof(*f), GFP_KERNEL);
	if (!f)
		return NULL;
	f->mm = kunit_kzalloc(test, sizeof(*f->mm), GFP_KERNEL);
	if (!f->mm)
		return NULL;
	mt_init_flags(&f->mm->mm_mt, MT_FLAGS_ALLOC_RANGE);
	init_rwsem(&f->mm->mmap_lock);
	mm_lock_seqcount_init(f->mm);
	rcuwait_init(&f->mm->vma_writer_wait);
	ret = arm_svm_test_table_create_cow(4, &f->table);
	if (ret)
		return NULL;
	f->mm->context.svm_table = f->table;
	f->mm->svm_pagetable = arm_svm_pagetable(f->table);
	f->mm->svm_abi_era = 2;
	f->mm->svm_runtime_ready = true;
	ret = kunit_add_action_or_reset(test, arm_svm_cow_cleanup, f);
	if (ret)
		return NULL;
	for (i = 0; i < ARM_SVM_COW_PARTS; i++) {
		struct vm_area_struct *vma = &f->vma[i];
		struct vm_region *region = &f->region[i];
		unsigned long offset, length = PAGE_SIZE << (i == ARM_SVM_COW_DATA);

		if (shared && i == ARM_SVM_COW_DATA) {
			f->page[i] = shared->page[i];
			region = &shared->region[i];
			region->vm_usage++;
		} else {
			f->page[i] = __get_free_pages(GFP_KERNEL | __GFP_ZERO,
						      i == ARM_SVM_COW_DATA ? 1 : 0);
			if (!f->page[i])
				return NULL;
			f->owned[i] = true;
			region->vm_start = f->page[i];
			region->vm_end = f->page[i] + length;
			region->vm_top = region->vm_end;
			region->vm_usage = 1;
		}
		vma->vm_mm = f->mm;
		vma->vm_start = starts[i];
		vma->vm_end = starts[i] + length;
		vma->vm_region = region;
		vm_flags_init(vma, VM_MAPPED_COPY | VM_READ |
			      (i == ARM_SVM_COW_CODE ? VM_EXEC : VM_WRITE));
		ret = mtree_store_range(&f->mm->mm_mt, vma->vm_start,
					vma->vm_end - 1, vma, GFP_KERNEL);
		if (ret)
			return NULL;
		for (offset = 0; offset < length; offset += PAGE_SIZE) {
			ret = svm_pagetable_map(f->mm->svm_pagetable,
						vma->vm_start + offset, f->page[i] + offset);
			if (ret)
				return NULL;
		}
	}
	/* NOP, not a wide instruction. */
	*(u16 *)f->page[ARM_SVM_COW_CODE] = __opcode_to_mem_thumb16(0xbf00);
	return f;
}

static int arm_svm_cow_mark(struct arm_svm_cow_fixture *f, bool cow)
{
	int ret;

	mmap_write_lock(f->mm);
	down_write(&nommu_region_sem);
	ret = svm_vma_set_cow(&f->vma[ARM_SVM_COW_DATA], cow);
	up_write(&nommu_region_sem);
	mmap_write_unlock(f->mm);
	return ret;
}

static int arm_svm_cow_bank(struct arm_svm_cow_fixture *f, struct mpu_rgn_info *bank)
{
	struct pmsav8_svm_cache cache = { .va = { ARM_SVM_COW_TEST_DATA }, .used = 1 };
	struct pt_regs regs = { .ARM_pc = f->page[ARM_SVM_COW_CODE],
		.ARM_sp = f->page[ARM_SVM_COW_STACK] + PAGE_SIZE };
	int ret;

	mmap_read_lock(f->mm);
	down_read(&nommu_region_sem);
	ret = pmsav8_svm_build_user(f->mm, &regs, &cache, MPU_MAX_REGIONS, bank);
	up_read(&nommu_region_sem);
	mmap_read_unlock(f->mm);
	return ret;
}

static void arm_svm_cow_mpu_test(struct kunit *test)
{
	struct arm_svm_cow_fixture *f = arm_svm_cow_fixture(test, NULL);
	struct mpu_rgn_info bank;
	struct arm_svm_table *production;
	unsigned int i;
	bool found = false;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, f);
	/* Production tables expose COW capability without enabling the policy. */
	KUNIT_ASSERT_EQ(test, arm_svm_table_create(1, &production), 0);
	KUNIT_EXPECT_TRUE(test, svm_pagetable_cow_enabled(arm_svm_pagetable(production)));
	KUNIT_EXPECT_TRUE(test, svm_pagetable_fork_enabled(arm_svm_pagetable(production)));
	arm_svm_table_destroy(production);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_mark(f, true), 0);
	ret = arm_svm_cow_bank(f, &bank);
	KUNIT_ASSERT_EQ(test, ret, 0);
	/* A COW exception stack cannot receive the hardware return frame. */
	mmap_write_lock(f->mm);
	down_write(&nommu_region_sem);
	ret = svm_vma_set_cow(&f->vma[ARM_SVM_COW_STACK], true);
	up_write(&nommu_region_sem);
	mmap_write_unlock(f->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, arm_svm_cow_bank(f, &bank), -EOPNOTSUPP);
	mmap_write_lock(f->mm);
	down_write(&nommu_region_sem);
	ret = svm_vma_set_cow(&f->vma[ARM_SVM_COW_STACK], false);
	up_write(&nommu_region_sem);
	mmap_write_unlock(f->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_bank(f, &bank), 0);
	for (i = 0; i < bank.used; i++) {
		u32 base = bank.rgns[i].prbar;

		if ((base & ~(PMSAv8_MINALIGN - 1)) != f->page[ARM_SVM_COW_DATA])
			continue;
		found = true;
		KUNIT_EXPECT_EQ(test, base & ARM_SVM_COW_AP_MASK, (u32)PMSAv8_AP_PL1RO_PL0RO);
		KUNIT_EXPECT_TRUE(test, base & PMSAv8_BAR_XN);
		KUNIT_EXPECT_EQ(test, bank.rgns[i].prlar | (PMSAv8_MINALIGN - 1),
				(u32)(f->page[ARM_SVM_COW_DATA] + 2 * PAGE_SIZE - 1));
	}
	KUNIT_EXPECT_TRUE(test, found);
	/* A complete VMA grant cannot hide a missing PTE or mixed COW tail. */
	mmap_write_lock(f->mm);
	down_write(&nommu_region_sem);
	ret = svm_pagetable_unmap(f->mm->svm_pagetable, ARM_SVM_COW_TEST_DATA + PAGE_SIZE);
	up_write(&nommu_region_sem);
	mmap_write_unlock(f->mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret) {
		KUNIT_EXPECT_EQ(test, arm_svm_cow_bank(f, &bank), 0);
		KUNIT_EXPECT_FALSE(test,
				   pmsav8_svm_bank_contains(&bank, f->page[ARM_SVM_COW_DATA]));
		mmap_write_lock(f->mm);
		down_write(&nommu_region_sem);
		ret = svm_pagetable_map(f->mm->svm_pagetable, ARM_SVM_COW_TEST_DATA + PAGE_SIZE,
					f->page[ARM_SVM_COW_DATA] + PAGE_SIZE);
		up_write(&nommu_region_sem);
		mmap_write_unlock(f->mm);
		KUNIT_EXPECT_EQ(test, ret, 0);
		if (!ret) {
			KUNIT_EXPECT_EQ(test, arm_svm_cow_bank(f, &bank), 0);
			found = pmsav8_svm_bank_contains(&bank, f->page[ARM_SVM_COW_DATA]);
			KUNIT_EXPECT_FALSE(test, found);
		}
		KUNIT_EXPECT_EQ(test, arm_svm_cow_mark(f, true), 0);
	}
	/* A COW view retains its existing execute permission, without gaining WRITE. */
	mmap_write_lock(f->mm);
	vm_flags_set(&f->vma[ARM_SVM_COW_DATA], VM_EXEC);
	mmap_write_unlock(f->mm);
	KUNIT_EXPECT_EQ(test, arm_svm_cow_bank(f, &bank), 0);
	for (i = 0; i < bank.used; i++)
		if ((bank.rgns[i].prbar & ~(PMSAv8_MINALIGN - 1)) == f->page[ARM_SVM_COW_DATA]) {
			KUNIT_EXPECT_EQ(test, bank.rgns[i].prbar & ARM_SVM_COW_AP_MASK,
					(u32)PMSAv8_AP_PL1RO_PL0RO);
			KUNIT_EXPECT_FALSE(test, bank.rgns[i].prbar & PMSAv8_BAR_XN);
		}
	/* COW removal preserves the same range and restores normal writable access. */
	KUNIT_ASSERT_EQ(test, arm_svm_cow_mark(f, false), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_cow_bank(f, &bank), 0);
	for (i = 0; i < bank.used; i++)
		if ((bank.rgns[i].prbar & ~(PMSAv8_MINALIGN - 1)) == f->page[ARM_SVM_COW_DATA])
			KUNIT_EXPECT_EQ(test, bank.rgns[i].prbar & ARM_SVM_COW_AP_MASK,
					(u32)PMSAv8_AP_PL1RW_PL0RW);
}

static void arm_svm_cow_locked_copy_test(struct kunit *test)
{
	struct arm_svm_cow_fixture *parent = arm_svm_cow_fixture(test, NULL);
	struct arm_svm_cow_fixture *writer;
	u32 value = 0x12345678, copied = 0;
	unsigned long residual;
	bool valid;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	writer = arm_svm_cow_fixture(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, writer);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_mark(parent, true), 0);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_mark(writer, true), 0);
	WRITE_ONCE(*(u32 *)parent->page[ARM_SVM_COW_DATA], 0x77777777);
	mmap_read_lock(writer->mm);
	down_read(&nommu_region_sem);
	valid = arm_svm_validate_user_locked(writer->mm, ARM_SVM_COW_TEST_DATA,
					     sizeof(value), true);
	KUNIT_EXPECT_TRUE(test, valid);
	residual = arm_svm_copy_user_locked(writer->mm, &value, ARM_SVM_COW_TEST_DATA,
					    sizeof(value), true, false);
	KUNIT_EXPECT_EQ(test, residual, (unsigned long)sizeof(value));
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)parent->page[ARM_SVM_COW_DATA]), 0x77777777U);
	residual = arm_svm_copy_user_locked(writer->mm, NULL, ARM_SVM_COW_TEST_DATA,
					    sizeof(value), true, true);
	KUNIT_EXPECT_EQ(test, residual, (unsigned long)sizeof(value));
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)parent->page[ARM_SVM_COW_DATA]), 0x77777777U);
	residual = arm_svm_copy_user_locked(writer->mm, &copied, ARM_SVM_COW_TEST_DATA,
					    sizeof(copied), false, false);
	KUNIT_EXPECT_EQ(test, residual, 0UL);
	KUNIT_EXPECT_EQ(test, copied, 0x77777777U);
	up_read(&nommu_region_sem);
	mmap_read_unlock(writer->mm);
}

static void arm_svm_cow_mmput(void *data)
{
	mmput(data);
}

static struct mm_struct *arm_svm_cow_mm(struct kunit *test, bool prepare)
{
	struct mm_struct *mm = mm_alloc();
	struct arm_svm_table *table;
	int ret;

	if (!mm)
		return NULL;
	if (kunit_add_action_or_reset(test, arm_svm_cow_mmput, mm))
		return NULL;
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	if (!prepare)
		return mm;
	ret = arm_svm_table_create(8, &table);
	if (ret)
		return NULL;
	mm->context.svm_table = table;
	mm->svm_pagetable = arm_svm_pagetable(table);
	/* Exercise the production table capability through the fork/write fixture. */
	mm->svm_runtime_ready = true;
	return mm;
}

struct arm_svm_cow_real {
	struct mm_struct *mm;
	unsigned long code, stack, data;
};

static unsigned long arm_svm_cow_pa(struct mm_struct *mm, unsigned long va)
{
	unsigned long physical = 0;

	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	if (svm_pagetable_lookup(mm->svm_pagetable, va, &physical))
		physical = 0;
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	return physical;
}

static int arm_svm_cow_real_maps(struct arm_svm_cow_real *f)
{
	kthread_use_mm(f->mm);
	f->code = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_EXEC,
			  MAP_PRIVATE | MAP_ANONYMOUS, 0);
	f->stack = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
			   MAP_PRIVATE | MAP_ANONYMOUS, 0);
	f->data = vm_mmap(NULL, 0, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE,
			  MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(f->mm);
	if (IS_ERR_VALUE(f->code) || IS_ERR_VALUE(f->stack) || IS_ERR_VALUE(f->data))
		return -ENOMEM;
	return 0;
}

static int arm_svm_cow_real_init(struct kunit *test, struct arm_svm_cow_real *f)
{
	f->mm = arm_svm_cow_mm(test, true);
	return f->mm ? arm_svm_cow_real_maps(f) : -ENOMEM;
}

static int arm_svm_cow_real_fork(struct arm_svm_cow_real *parent,
				 struct mm_struct *child)
{
	VMA_ITERATOR(vmi, parent->mm, 0);
	struct vm_area_struct *vma;
	struct page *stack;
	unsigned long physical;
	int ret;

	mmap_write_lock(parent->mm);
	mmap_write_lock_nested(child, SINGLE_DEPTH_NESTING);
	ret = svm_fork_prepare_mm(child, parent->mm, NULL);
	if (ret)
		goto out;
	ret = svm_pagetable_lookup(parent->mm->svm_pagetable, parent->stack, &physical);
	if (ret)
		goto out;
	/* An explicit fixture pin provides eager hardware-stack transport. */
	stack = virt_to_page((void *)physical);
	get_page(stack);
	for_each_vma(vmi, vma) {
		ret = nommu_svm_test_dup_vma(child, vma, NULL);
		if (ret)
			break;
	}
	put_page(stack);
out:
	mmap_write_unlock(child);
	mmap_write_unlock(parent->mm);
	return ret;
}

static int arm_svm_cow_call(struct mm_struct *mm, struct pt_regs *regs,
			    unsigned long fault, bool *claimed)
{
	struct pmsav8_svm_cache saved = current_thread_info()->svm_mpu_cache;
	unsigned int policy = arm_svm_test_set_policy(0);
	int ret = arm_svm_emulate_cow(mm, regs, fault, claimed);

	arm_svm_test_set_policy(policy);
	current_thread_info()->svm_mpu_cache = saved;
	return ret;
}

static void arm_svm_cow_native_store_test(struct kunit *test)
{
	struct arm_svm_cow_real parent, generation;
	struct mm_struct *child, *grandchild, *sibling;
	struct svm_cow_stats before, shared, after;
	struct pt_regs regs = { .ARM_cpsr = USR_MODE | PSR_T_BIT };
	unsigned long code, stack, old, current_pa, canonical, tail;
	bool claimed;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	svm_cow_stats_read(&before);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_init(test, &parent), 0);
	code = arm_svm_cow_pa(parent.mm, parent.code);
	stack = arm_svm_cow_pa(parent.mm, parent.stack);
	old = arm_svm_cow_pa(parent.mm, parent.data);
	KUNIT_ASSERT_NE(test, code, 0UL);
	KUNIT_ASSERT_NE(test, stack, 0UL);
	KUNIT_ASSERT_NE(test, old, 0UL);
	*(u16 *)code = __opcode_to_mem_thumb16(0x6008); /* STR r0, [r1]. */
	*(u32 *)old = 0x77777777;
	*(u32 *)(old + PAGE_SIZE) = 0x88888888;
	child = arm_svm_cow_mm(test, false);
	KUNIT_ASSERT_NOT_NULL(test, child);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_fork(&parent, child), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_cow_pa(child, parent.data), old);
	KUNIT_EXPECT_NE(test, arm_svm_cow_pa(child, parent.stack), stack);
	KUNIT_EXPECT_FALSE(test, svm_pagetable_cow(child->svm_pagetable, parent.stack));
	svm_cow_stats_read(&shared);
	KUNIT_EXPECT_EQ(test, shared.regions_now, before.regions_now + 1);
	regs.ARM_pc = code;
	regs.ARM_sp = stack + PAGE_SIZE;
	regs.ARM_r0 = 0x12345678;
	regs.ARM_r1 = old;
	ret = arm_svm_cow_call(parent.mm, &regs, old, &claimed);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_TRUE(test, claimed);
	if (ret)
		return;
	current_pa = arm_svm_cow_pa(parent.mm, parent.data);
	KUNIT_EXPECT_NE(test, current_pa, old);
	KUNIT_EXPECT_EQ(test, regs.ARM_r1, current_pa);
	KUNIT_EXPECT_EQ(test, regs.ARM_pc, code + 2);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)current_pa), 0x12345678U);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)old), 0x77777777U);
	KUNIT_EXPECT_EQ(test, arm_svm_cow_pa(child, parent.data), old);
	KUNIT_EXPECT_FALSE(test, svm_pagetable_cow(parent.mm->svm_pagetable, parent.data));
	KUNIT_EXPECT_TRUE(test, svm_pagetable_cow(child->svm_pagetable, parent.data));
	mmap_read_lock(parent.mm);
	KUNIT_EXPECT_EQ(test, svm_pagetable_resolve_source(parent.mm->svm_pagetable,
							   old, 2 * PAGE_SIZE, &canonical), 0);
	KUNIT_EXPECT_EQ(test, canonical, parent.data);
	mmap_read_unlock(parent.mm);
	svm_cow_stats_read(&after);
	KUNIT_EXPECT_EQ(test, after.regions_now, before.regions_now);
	/* Child->grandchild shares the remaining old region; no owner inflation. */
	generation = parent;
	generation.mm = child;
	grandchild = arm_svm_cow_mm(test, false);
	KUNIT_ASSERT_NOT_NULL(test, grandchild);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_fork(&generation, grandchild), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_cow_pa(grandchild, parent.data), old);
	svm_cow_stats_read(&after);
	KUNIT_EXPECT_EQ(test, after.regions_now, before.regions_now + 1);
	/* Same-MM split reback retains both current_pa native bindings before moving. */
	sibling = arm_svm_cow_mm(test, false);
	KUNIT_ASSERT_NOT_NULL(test, sibling);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_fork(&parent, sibling), 0);
	kthread_use_mm(parent.mm);
	ret = sys_mprotect(parent.data, PAGE_SIZE, PROT_READ);
	if (!ret)
		ret = sys_mprotect(parent.data, PAGE_SIZE, PROT_READ | PROT_WRITE);
	kthread_unuse_mm(parent.mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	/* A real remote writer prepares the split VMA's private backing. */
	if (!ret) {
		u32 value = READ_ONCE(*(u32 *)current_pa);

		ret = access_remote_vm(parent.mm, parent.data, &value,
				       sizeof(value), FOLL_WRITE);
		KUNIT_EXPECT_EQ(test, ret, (int)sizeof(value));
	}
	tail = arm_svm_cow_pa(parent.mm, parent.data + PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, tail, current_pa + PAGE_SIZE);
	KUNIT_EXPECT_NE(test, arm_svm_cow_pa(parent.mm, parent.data), current_pa);
	mmap_read_lock(parent.mm);
	KUNIT_EXPECT_EQ(test, svm_pagetable_resolve_source(parent.mm->svm_pagetable,
							   current_pa, 1, &canonical), 0);
	KUNIT_EXPECT_EQ(test, canonical, parent.data);
	KUNIT_EXPECT_EQ(test, svm_pagetable_resolve_source(parent.mm->svm_pagetable,
							   tail, 1, &canonical), 0);
	KUNIT_EXPECT_EQ(test, canonical, parent.data + PAGE_SIZE);
	mmap_read_unlock(parent.mm);
	kunit_release_action(test, arm_svm_cow_mmput, sibling);
	svm_cow_stats_read(&after);
	KUNIT_EXPECT_EQ(test, after.regions_now, before.regions_now + 1);
	/* Last-owner reuse clears COW without changing the remaining child's PA. */
	kunit_release_action(test, arm_svm_cow_mmput, grandchild);
	regs.ARM_pc = arm_svm_cow_pa(child, parent.code);
	regs.ARM_sp = arm_svm_cow_pa(child, parent.stack) + PAGE_SIZE;
	regs.ARM_r0 = 0xabcdef01;
	regs.ARM_r1 = old;
	ret = arm_svm_cow_call(child, &regs, old, &claimed);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_TRUE(test, claimed);
	KUNIT_EXPECT_EQ(test, arm_svm_cow_pa(child, parent.data), old);
	KUNIT_EXPECT_FALSE(test, svm_pagetable_cow(child->svm_pagetable, parent.data));
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)old), 0xabcdef01U);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)arm_svm_cow_pa(parent.mm, parent.data)),
			0x12345678U);
	svm_cow_stats_read(&after);
	KUNIT_EXPECT_EQ(test, after.regions_now, before.regions_now);
}

static void arm_svm_cow_policy_test(struct kunit *test)
{
	struct arm_svm_cow_real parent;
	struct vm_area_struct *vma;

	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_init(test, &parent), 0);
	mmap_write_lock(parent.mm);
	vma = vma_lookup(parent.mm, parent.data);
	KUNIT_EXPECT_NOT_NULL(test, vma);
	if (!vma) {
		mmap_write_unlock(parent.mm);
		return;
	}
	svm_region_cow_set_enabled(false);
	KUNIT_EXPECT_FALSE(test, svm_vma_cow_shareable(vma));
	svm_region_cow_set_enabled(true);
	KUNIT_EXPECT_TRUE(test, svm_vma_cow_shareable(vma));
	mmap_write_unlock(parent.mm);
}

static void arm_svm_cow_policy_existing_share_test(struct kunit *test)
{
	struct arm_svm_cow_real parent;
	struct mm_struct *child;
	struct pt_regs regs = { .ARM_cpsr = USR_MODE | PSR_T_BIT };
	unsigned long code, stack, old;
	bool claimed = false;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_init(test, &parent), 0);
	code = arm_svm_cow_pa(parent.mm, parent.code);
	stack = arm_svm_cow_pa(parent.mm, parent.stack);
	old = arm_svm_cow_pa(parent.mm, parent.data);
	KUNIT_ASSERT_NE(test, code, 0UL);
	KUNIT_ASSERT_NE(test, stack, 0UL);
	KUNIT_ASSERT_NE(test, old, 0UL);
	*(u16 *)code = __opcode_to_mem_thumb16(0x6008);
	*(u32 *)old = 0x11223344;
	child = arm_svm_cow_mm(test, false);
	KUNIT_ASSERT_NOT_NULL(test, child);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_fork(&parent, child), 0);
	KUNIT_ASSERT_TRUE(test, svm_pagetable_cow(parent.mm->svm_pagetable,
						   parent.data));
	regs.ARM_pc = code;
	regs.ARM_sp = stack + PAGE_SIZE;
	regs.ARM_r0 = 0x55667788;
	regs.ARM_r1 = old;
	/* The knob controls new shares, not writes to an existing share. */
	svm_region_cow_set_enabled(false);
	ret = arm_svm_cow_call(parent.mm, &regs, old, &claimed);
	svm_region_cow_set_enabled(true);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_TRUE(test, claimed);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)old), 0x11223344U);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)arm_svm_cow_pa(parent.mm,
							 parent.data)), 0x55667788U);
	KUNIT_EXPECT_EQ(test, arm_svm_cow_pa(child, parent.data), old);
}

static void arm_svm_cow_history_reject_test(struct kunit *test)
{
	struct arm_svm_cow_real parent;
	struct mm_struct *child;
	struct svm_allocator *allocator;
	struct svm_history *view, *draft;
	struct pt_regs regs = { .ARM_cpsr = USR_MODE | PSR_T_BIT }, saved;
	unsigned long code, old, generation;
	bool claimed;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_init(test, &parent), 0);
	child = arm_svm_cow_mm(test, false);
	KUNIT_ASSERT_NOT_NULL(test, child);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_fork(&parent, child), 0);
	old = arm_svm_cow_pa(parent.mm, parent.data);
	code = arm_svm_cow_pa(parent.mm, parent.code);
	*(u16 *)code = __opcode_to_mem_thumb16(0x6008);
	*(u32 *)old = 0x77777777;
	allocator = svm_pagetable_allocator(parent.mm->svm_pagetable);
	mmap_write_lock(parent.mm);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (!ret) {
		ret = svm_history_add(draft, old, parent.code, PAGE_SIZE, GFP_KERNEL);
		if (!ret)
			ret = svm_allocator_history_replace(allocator, draft);
		if (ret)
			svm_history_put(draft);
	}
	generation = svm_pagetable_generation(parent.mm->svm_pagetable);
	mmap_write_unlock(parent.mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	regs.ARM_pc = code;
	regs.ARM_sp = arm_svm_cow_pa(parent.mm, parent.stack) + PAGE_SIZE;
	regs.ARM_r0 = 0x12345678;
	regs.ARM_r1 = old;
	saved = regs;
	ret = arm_svm_cow_call(parent.mm, &regs, old, &claimed);
	KUNIT_EXPECT_EQ(test, ret, -ESTALE);
	KUNIT_EXPECT_TRUE(test, claimed);
	KUNIT_EXPECT_EQ(test, memcmp(&regs, &saved, sizeof(regs)), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_cow_pa(parent.mm, parent.data), old);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)old), 0x77777777U);
	KUNIT_EXPECT_EQ(test, svm_pagetable_generation(parent.mm->svm_pagetable), generation);
	KUNIT_EXPECT_TRUE(test, svm_pagetable_cow(parent.mm->svm_pagetable, parent.data));
}

/* The decoded word is valid; a different tail owner rejects the history draft. */
static void arm_svm_cow_stage_abort_test(struct kunit *test)
{
	struct arm_svm_cow_real parent;
	struct mm_struct *child;
	struct svm_allocator *allocator;
	struct svm_history *view, *draft, *after;
	struct pt_regs regs = { .ARM_cpsr = USR_MODE | PSR_T_BIT }, saved;
	unsigned long code, old, canonical;
	u64 sequence;
	bool claimed;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_init(test, &parent), 0);
	child = arm_svm_cow_mm(test, false);
	KUNIT_ASSERT_NOT_NULL(test, child);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_fork(&parent, child), 0);
	old = arm_svm_cow_pa(parent.mm, parent.data);
	code = arm_svm_cow_pa(parent.mm, parent.code);
	*(u16 *)code = __opcode_to_mem_thumb16(0x6008);
	*(u32 *)old = 0x77777777;
	allocator = svm_pagetable_allocator(parent.mm->svm_pagetable);
	mmap_write_lock(parent.mm);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (!ret) {
		ret = svm_history_add(draft, old + PAGE_SIZE, parent.code,
				      PAGE_SIZE, GFP_KERNEL);
		if (!ret)
			ret = svm_allocator_history_replace(allocator, draft);
		if (ret)
			svm_history_put(draft);
	}
	view = svm_allocator_history_get(allocator);
	sequence = svm_pagetable_sequence(parent.mm->svm_pagetable);
	mmap_write_unlock(parent.mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	regs.ARM_pc = code;
	regs.ARM_sp = arm_svm_cow_pa(parent.mm, parent.stack) + PAGE_SIZE;
	regs.ARM_r0 = 0x12345678;
	regs.ARM_r1 = old;
	saved = regs;
	ret = arm_svm_cow_call(parent.mm, &regs, old, &claimed);
	KUNIT_EXPECT_EQ(test, ret, -ENOTUNIQ);
	KUNIT_EXPECT_TRUE(test, claimed);
	KUNIT_EXPECT_EQ(test, memcmp(&regs, &saved, sizeof(regs)), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_cow_pa(parent.mm, parent.data), old);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)old), 0x77777777U);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)arm_svm_cow_pa(child, parent.data)),
			0x77777777U);
	KUNIT_EXPECT_EQ(test, svm_pagetable_sequence(parent.mm->svm_pagetable), sequence);
	KUNIT_EXPECT_TRUE(test, svm_pagetable_cow(parent.mm->svm_pagetable, parent.data));
	after = svm_allocator_history_get(allocator);
	KUNIT_EXPECT_PTR_EQ(test, after, view);
	KUNIT_EXPECT_EQ(test, svm_history_resolve(after, old, sizeof(u32), &canonical),
			-ENOENT);
	KUNIT_EXPECT_EQ(test, svm_history_resolve(after, old + PAGE_SIZE, PAGE_SIZE,
						  &canonical), 0);
	KUNIT_EXPECT_EQ(test, canonical, parent.code);
	svm_history_put(after);
out:
	svm_history_put(view);
}

static void arm_svm_cow_wipe_test(struct kunit *test)
{
	struct arm_svm_cow_real parent;
	struct mm_struct *child;
	struct vm_area_struct *vma;
	unsigned long old, copied;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_init(test, &parent), 0);
	old = arm_svm_cow_pa(parent.mm, parent.data);
	memset((void *)old, 0x77, 2 * PAGE_SIZE);
	mmap_write_lock(parent.mm);
	vma = vma_lookup(parent.mm, parent.data);
	vm_flags_set(vma, VM_WIPEONFORK);
	mmap_write_unlock(parent.mm);
	child = arm_svm_cow_mm(test, false);
	KUNIT_ASSERT_NOT_NULL(test, child);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_fork(&parent, child), 0);
	copied = arm_svm_cow_pa(child, parent.data);
	KUNIT_EXPECT_NE(test, copied, old);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)copied, 0, 2 * PAGE_SIZE), NULL);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv((void *)old, 0x77, 2 * PAGE_SIZE), NULL);
	KUNIT_EXPECT_FALSE(test, svm_pagetable_cow(parent.mm->svm_pagetable, parent.data));
	KUNIT_EXPECT_FALSE(test, svm_pagetable_cow(child->svm_pagetable, parent.data));
}

struct arm_svm_cow_candidate {
	struct vm_area_struct *vma;
	bool armed;
	unsigned int fired;
	int error;
	u64 sequence;
};

static void *arm_svm_cow_candidate_alloc(void *context, size_t length, gfp_t gfp,
					 enum svm_allocation_kind kind)
{
	struct arm_svm_cow_candidate *candidate = context;
	unsigned long irqflags;

	if (candidate->armed) {
		candidate->armed = false;
		/* Actual detached-allocation window; preserve values, change the epoch. */
		down_write(&nommu_region_sem);
		local_irq_save(irqflags);
		candidate->error = svm_vma_set_cow(candidate->vma, false);
		if (!candidate->error)
			candidate->error = svm_vma_set_cow(candidate->vma, true);
		candidate->sequence = svm_pagetable_sequence(candidate->vma->vm_mm->svm_pagetable);
		local_irq_restore(irqflags);
		up_write(&nommu_region_sem);
		candidate->fired++;
	}
	if (kind == SVM_ALLOCATION_EXACT)
		return alloc_pages_exact(length, gfp);
	return (void *)__get_free_pages(gfp, get_order(length));
}

static void arm_svm_cow_candidate_free(void *context, void *address, size_t length,
				       enum svm_allocation_kind kind)
{
	if (kind == SVM_ALLOCATION_EXACT)
		free_pages_exact(address, length);
	else
		free_pages((unsigned long)address, get_order(length));
}

static const struct svm_allocator_ops arm_svm_cow_candidate_ops = {
	.allocate = arm_svm_cow_candidate_alloc,
	.release = arm_svm_cow_candidate_free,
};

static void arm_svm_cow_candidate_test(struct kunit *test)
{
	struct arm_svm_cow_real parent;
	struct arm_svm_cow_candidate *candidate;
	struct arm_svm_table *table;
	struct mm_struct *child;
	struct svm_allocator *allocator;
	struct svm_history *view, *after;
	struct pt_regs regs = { .ARM_cpsr = USR_MODE | PSR_T_BIT }, saved;
	unsigned long code, old;
	bool claimed;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	candidate = kunit_kzalloc(test, sizeof(*candidate), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, candidate);
	parent.mm = arm_svm_cow_mm(test, false);
	KUNIT_ASSERT_NOT_NULL(test, parent.mm);
	ret = svm_allocator_create_with_ops(&svm_allocator_default_limits,
					    &arm_svm_cow_candidate_ops, candidate, &allocator);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = arm_svm_test_table_create_cow_allocator(8, allocator, &table);
	if (ret)
		svm_allocator_destroy(allocator);
	KUNIT_ASSERT_EQ(test, ret, 0);
	parent.mm->context.svm_table = table;
	parent.mm->svm_pagetable = arm_svm_pagetable(table);
	parent.mm->svm_runtime_ready = true;
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_maps(&parent), 0);
	child = arm_svm_cow_mm(test, false);
	KUNIT_ASSERT_NOT_NULL(test, child);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_fork(&parent, child), 0);
	old = arm_svm_cow_pa(parent.mm, parent.data);
	code = arm_svm_cow_pa(parent.mm, parent.code);
	*(u16 *)code = __opcode_to_mem_thumb16(0x6008);
	*(u32 *)old = 0x77777777;
	mmap_write_lock(parent.mm);
	candidate->vma = vma_lookup(parent.mm, parent.data);
	candidate->armed = true;
	view = svm_allocator_history_get(allocator);
	mmap_write_unlock(parent.mm);
	regs.ARM_pc = code;
	regs.ARM_sp = arm_svm_cow_pa(parent.mm, parent.stack) + PAGE_SIZE;
	regs.ARM_r0 = 0x12345678;
	regs.ARM_r1 = old;
	saved = regs;
	ret = arm_svm_cow_call(parent.mm, &regs, old, &claimed);
	KUNIT_EXPECT_EQ(test, ret, -EAGAIN);
	KUNIT_EXPECT_TRUE(test, claimed);
	KUNIT_EXPECT_EQ(test, candidate->fired, 1U);
	KUNIT_EXPECT_EQ(test, candidate->error, 0);
	KUNIT_EXPECT_EQ(test, memcmp(&regs, &saved, sizeof(regs)), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_cow_pa(parent.mm, parent.data), old);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)old), 0x77777777U);
	KUNIT_EXPECT_EQ(test, svm_pagetable_sequence(parent.mm->svm_pagetable),
			candidate->sequence);
	KUNIT_EXPECT_TRUE(test, svm_pagetable_cow(parent.mm->svm_pagetable, parent.data));
	after = svm_allocator_history_get(allocator);
	KUNIT_EXPECT_PTR_EQ(test, view, after);
	svm_history_put(after);
	svm_history_put(view);
}

static void arm_svm_cow_exclusive_test(struct kunit *test)
{
	struct arm_svm_cow_real parent;
	struct mm_struct *child;
	struct pt_regs regs = { .ARM_cpsr = USR_MODE | PSR_T_BIT | PSR_Z_BIT | 0x800 };
	unsigned long code, old, current_pa;
	bool claimed;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_init(test, &parent), 0);
	child = arm_svm_cow_mm(test, false);
	KUNIT_ASSERT_NOT_NULL(test, child);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_fork(&parent, child), 0);
	old = arm_svm_cow_pa(parent.mm, parent.data);
	code = arm_svm_cow_pa(parent.mm, parent.code);
	((u16 *)code)[0] = __opcode_to_mem_thumb16(0xe841);
	((u16 *)code)[1] = __opcode_to_mem_thumb16(0x2000); /* STREX r0, r2, [r1]. */
	*(u32 *)old = 0x77777777;
	regs.ARM_pc = code;
	regs.ARM_sp = arm_svm_cow_pa(parent.mm, parent.stack) + PAGE_SIZE;
	regs.ARM_r0 = 0x55;
	regs.ARM_r1 = old;
	regs.ARM_r2 = 0x12345678;
	ret = arm_svm_cow_call(parent.mm, &regs, old, &claimed);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_TRUE(test, claimed);
	if (ret)
		return;
	current_pa = arm_svm_cow_pa(parent.mm, parent.data);
	KUNIT_EXPECT_NE(test, current_pa, old);
	KUNIT_EXPECT_EQ(test, regs.ARM_pc, code); /* Retry, no fabricated status/store. */
	KUNIT_EXPECT_EQ(test, regs.ARM_cpsr, (unsigned long)(USR_MODE | PSR_T_BIT |
							 PSR_Z_BIT | 0x800));
	KUNIT_EXPECT_EQ(test, regs.ARM_r1, current_pa);
	KUNIT_EXPECT_EQ(test, regs.ARM_r0, 0x55UL);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)current_pa), 0x77777777U);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)old), 0x77777777U);
}

static void arm_svm_cow_refusal_test(struct kunit *test)
{
	struct arm_svm_cow_real parent;
	struct mm_struct *child;
	struct vm_area_struct *vma;
	struct pt_regs regs = { .ARM_cpsr = USR_MODE | PSR_T_BIT }, saved;
	unsigned long old, code;
	u64 sequence;
	bool claimed;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_init(test, &parent), 0);
	child = arm_svm_cow_mm(test, false);
	KUNIT_ASSERT_NOT_NULL(test, child);
	KUNIT_ASSERT_EQ(test, arm_svm_cow_real_fork(&parent, child), 0);
	old = arm_svm_cow_pa(parent.mm, parent.data);
	code = arm_svm_cow_pa(parent.mm, parent.code);
	*(u32 *)old = 0x77777777;
	regs.ARM_pc = code;
	regs.ARM_sp = arm_svm_cow_pa(parent.mm, parent.stack) + PAGE_SIZE;
	regs.ARM_r0 = 0x12345678;
	regs.ARM_r1 = old;
	saved = regs;
	sequence = svm_pagetable_sequence(parent.mm->svm_pagetable);
	/* A read-only miss is not claimed as a write-COW instruction. */
	*(u16 *)code = __opcode_to_mem_thumb16(0x6808); /* LDR r0, [r1]. */
	ret = arm_svm_cow_call(parent.mm, &regs, old, &claimed);
	KUNIT_EXPECT_EQ(test, ret, -EOPNOTSUPP);
	KUNIT_EXPECT_FALSE(test, claimed);
	KUNIT_EXPECT_EQ(test, memcmp(&regs, &saved, sizeof(regs)), 0);
	/* Nonblocking kernel preparation never allocates or writes shared data. */
	mmap_read_lock(parent.mm);
	vma = vma_lookup(parent.mm, parent.data);
	ret = nommu_svm_prepare_write(vma, true);
	mmap_read_unlock(parent.mm);
	KUNIT_EXPECT_EQ(test, ret, -EAGAIN);
	/* Refuse an already COW hardware stack before any backing/operand write. */
	*(u16 *)code = __opcode_to_mem_thumb16(0x6008);
	mmap_write_lock(parent.mm);
	down_write(&nommu_region_sem);
	vma = vma_lookup(parent.mm, parent.stack);
	ret = svm_vma_set_cow(vma, true);
	up_write(&nommu_region_sem);
	mmap_write_unlock(parent.mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	ret = arm_svm_cow_call(parent.mm, &regs, old, &claimed);
	KUNIT_EXPECT_EQ(test, ret, -EOPNOTSUPP);
	KUNIT_EXPECT_TRUE(test, claimed);
	KUNIT_EXPECT_EQ(test, memcmp(&regs, &saved, sizeof(regs)), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_cow_pa(parent.mm, parent.data), old);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)old), 0x77777777U);
	mmap_write_lock(parent.mm);
	down_write(&nommu_region_sem);
	ret = svm_vma_set_cow(vma, false);
	up_write(&nommu_region_sem);
	mmap_write_unlock(parent.mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	/* Only the two deliberate stack-bit transitions changed the epoch. */
	KUNIT_EXPECT_EQ(test, svm_pagetable_sequence(parent.mm->svm_pagetable), sequence + 4);
}

static void arm_svm_cow_split_owner_test(struct kunit *test)
{
	struct mm_struct *mm, *other;
	struct vm_region *region;
	struct vm_area_struct *first, *second;

	mm = kunit_kzalloc(test, sizeof(*mm), GFP_KERNEL);
	other = kunit_kzalloc(test, sizeof(*other), GFP_KERNEL);
	region = kunit_kzalloc(test, sizeof(*region), GFP_KERNEL);
	first = kunit_kzalloc(test, sizeof(*first), GFP_KERNEL);
	second = kunit_kzalloc(test, sizeof(*second), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, mm);
	KUNIT_ASSERT_NOT_NULL(test, other);
	KUNIT_ASSERT_NOT_NULL(test, region);
	KUNIT_ASSERT_NOT_NULL(test, first);
	KUNIT_ASSERT_NOT_NULL(test, second);
	init_rwsem(&mm->mmap_lock);
	init_rwsem(&other->mmap_lock);
	region->vm_start = 0x100000;
	region->vm_end = region->vm_start + 2 * PAGE_SIZE;
	region->vm_top = region->vm_end;
	region->vm_usage = 2;
	first->vm_mm = mm;
	first->vm_region = region;
	first->vm_start = 0xc0010000;
	first->vm_end = first->vm_start + PAGE_SIZE;
	vm_flags_init(first, VM_MAPPED_COPY | VM_READ);
	second->vm_mm = mm;
	second->vm_region = region;
	second->vm_start = first->vm_end;
	second->vm_end = second->vm_start + PAGE_SIZE;
	second->vm_pgoff = 1;
	vm_flags_init(second, VM_MAPPED_COPY | VM_WRITE);

	mmap_write_lock(mm);
	down_write(&nommu_region_sem);
	svm_cow_track_vma(first);
	svm_cow_track_vma(second);
	KUNIT_EXPECT_EQ(test, svm_region_owned_private(first), 1);
	KUNIT_EXPECT_EQ(test, svm_region_owned_private(second), 1);
	second->vm_pgoff = 0;
	KUNIT_EXPECT_EQ(test, svm_region_owned_private(first), 0);
	second->vm_pgoff = 1;
	second->svm_share_write = true;
	KUNIT_EXPECT_EQ(test, svm_region_owned_private(first), 0);
	second->svm_share_write = false;
	svm_cow_untrack_vma(second);
	second->vm_mm = other;
	svm_cow_track_vma(second);
	KUNIT_EXPECT_EQ(test, svm_region_owned_private(first), 0);
	svm_cow_untrack_vma(second);
	second->vm_mm = mm;
	KUNIT_EXPECT_EQ(test, svm_region_owned_private(first), 0);
	svm_cow_track_vma(second);
	region->vm_usage = 33;
	KUNIT_EXPECT_EQ(test, svm_region_owned_private(first), -EOPNOTSUPP);
	region->vm_usage = 2;
	svm_cow_untrack_vma(second);
	svm_cow_untrack_vma(first);
	up_write(&nommu_region_sem);
	mmap_write_unlock(mm);
}

static struct kunit_case arm_svm_cow_cases[] = {
	KUNIT_CASE(arm_svm_cow_policy_test),
	KUNIT_CASE(arm_svm_cow_policy_existing_share_test),
	KUNIT_CASE(arm_svm_cow_native_store_test),
	KUNIT_CASE(arm_svm_cow_history_reject_test),
	KUNIT_CASE(arm_svm_cow_exclusive_test),
	KUNIT_CASE(arm_svm_cow_stage_abort_test),
	KUNIT_CASE(arm_svm_cow_wipe_test),
	KUNIT_CASE(arm_svm_cow_refusal_test),
	KUNIT_CASE(arm_svm_cow_candidate_test),
	KUNIT_CASE(arm_svm_cow_mpu_test),
	KUNIT_CASE(arm_svm_cow_locked_copy_test),
	KUNIT_CASE(arm_svm_cow_split_owner_test),
	{}
};

static int arm_svm_cow_test_init(struct kunit *test)
{
	bool *old_policy = kunit_kmalloc(test, sizeof(*old_policy), GFP_KERNEL);

	if (!old_policy)
		return -ENOMEM;
	*old_policy = svm_region_cow_enabled();
	test->priv = old_policy;
	svm_region_cow_set_enabled(true);
	return 0;
}

static void arm_svm_cow_test_exit(struct kunit *test)
{
	bool *old_policy = test->priv;

	svm_region_cow_set_enabled(*old_policy);
}

static struct kunit_suite arm_svm_cow_suite = {
	.name = "arm_svm_cow",
	.init = arm_svm_cow_test_init,
	.exit = arm_svm_cow_test_exit,
	.test_cases = arm_svm_cow_cases,
};

kunit_test_suite(arm_svm_cow_suite);
