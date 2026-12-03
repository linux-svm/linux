// SPDX-License-Identifier: GPL-2.0-only
/* Actual old-PA operands use child backing, without scanning opaque words. */
#include <kunit/test.h>
#include <linux/err.h>
#include <linux/gfp.h>
#include <linux/mman.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/module.h>
#include <linux/sched/mm.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/svm_allocator.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_prctl.h>
#include <linux/syscalls.h>
#include <linux/uaccess.h>
#include <asm/mpu.h>
#include <asm/svm_cycles.h>
#include <asm/opcodes.h>
#include <asm/ptrace.h>
#include <asm/svm_table.h>
#include "svm_internal.h"

struct svm_history_storage {
	void *address;
	size_t length;
};

struct svm_history_fixture {
	struct mm_struct *mm;
	struct svm_history_storage old_code;
	struct svm_history_storage old_data;
	unsigned long code;
	unsigned long code_va;
	unsigned long data;
	unsigned long data_va;
};

static void svm_history_test_mmput(void *data)
{
	mmput(data);
}

static void svm_history_test_free(void *data)
{
	struct svm_history_storage *storage = data;

	free_pages_exact(storage->address, storage->length);
}

static int svm_history_test_storage(struct kunit *test, struct svm_history_storage *storage)
{
	storage->length = 2 * PAGE_SIZE;
	storage->address = alloc_pages_exact(storage->length, GFP_KERNEL);
	if (!storage->address)
		return -ENOMEM;
	memset(storage->address, 0xa5, storage->length);
	return kunit_add_action_or_reset(test, svm_history_test_free, storage);
}

static struct svm_history_fixture *svm_history_fixture(struct kunit *test)
{
	struct svm_history_fixture *fixture;
	struct svm_allocator *allocator;
	struct svm_history *view, *draft;
	struct mm_struct *mm;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return NULL;
	}
	fixture = kunit_kzalloc(test, sizeof(*fixture), GFP_KERNEL);
	if (!fixture)
		goto fail;
	mm = mm_alloc();
	if (!mm)
		goto fail;
	fixture->mm = mm;
	if (kunit_add_action_or_reset(test, svm_history_test_mmput, mm))
		goto fail;
	if (svm_history_test_storage(test, &fixture->old_code) ||
	    svm_history_test_storage(test, &fixture->old_data))
		goto fail;
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	if (arm_svm_prepare_exec(mm))
		goto fail;
	kthread_use_mm(mm);
	fixture->code = vm_mmap(NULL, 0, 2 * PAGE_SIZE, PROT_EXEC,
				MAP_PRIVATE | MAP_ANONYMOUS, 0);
	fixture->data = vm_mmap(NULL, 0, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE,
				MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(mm);
	if (IS_ERR_VALUE(fixture->code) || IS_ERR_VALUE(fixture->data))
		goto fail;
	mmap_read_lock(mm);
	ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, fixture->code,
					   2 * PAGE_SIZE, &fixture->code_va);
	if (!ret)
		ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, fixture->data,
						   2 * PAGE_SIZE, &fixture->data_va);
	mmap_read_unlock(mm);
	if (ret)
		goto fail;
	allocator = svm_pagetable_allocator(mm->svm_pagetable);
	if (!allocator)
		goto fail;
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (ret)
		goto fail;
	ret = svm_history_add(draft, (unsigned long)fixture->old_code.address,
			      fixture->code_va, 2 * PAGE_SIZE, GFP_KERNEL);
	if (!ret)
		ret = svm_history_add(draft, (unsigned long)fixture->old_data.address,
				      fixture->data_va, 2 * PAGE_SIZE, GFP_KERNEL);
	if (!ret)
		ret = svm_allocator_history_replace(allocator, draft);
	if (ret) {
		svm_history_put(draft);
		goto fail;
	}
	mmap_write_lock(mm);
	mm->svm_runtime_ready = true;
	mmap_write_unlock(mm);
	return fixture;

fail:
	KUNIT_FAIL(test, "history-backed instruction fixture setup failed");
	return NULL;
}

static void svm_history_opcode(struct svm_history_fixture *fixture, u16 first, u16 second)
{
	u16 *code = (void *)fixture->code;

	code[0] = __opcode_to_mem_thumb16(first);
	code[1] = __opcode_to_mem_thumb16(second);
}

static void svm_history_canaries(struct kunit *test, struct svm_history_fixture *fixture)
{
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv(fixture->old_data.address, 0xa5, 2 * PAGE_SIZE),
			    NULL);
	KUNIT_EXPECT_PTR_EQ(test, memchr_inv(fixture->old_code.address, 0xa5, 2 * PAGE_SIZE),
			    NULL);
	KUNIT_EXPECT_TRUE(test, svm_fork_enabled(fixture->mm));
}

static void svm_history_data_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	struct pt_regs regs;
	unsigned long source;
	u32 *data;
	unsigned int count;

	if (!fixture)
		return;
	source = (unsigned long)fixture->old_data.address;
	data = (void *)fixture->data;
	data[0] = 0x12345678;
	data[4] = 0x87654321;
	count = arm_svm_source_repair_count(ARM_SVM_REPAIR_DATA_PA);
	svm_history_opcode(fixture, 0x6801, 0); /* ldr r1,[r0] */
	regs = (struct pt_regs) { .ARM_pc = fixture->code, .ARM_r0 = source };
	KUNIT_ASSERT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r1, 0x12345678UL);
	KUNIT_EXPECT_EQ(test, regs.ARM_r0, source);
	KUNIT_EXPECT_EQ(test, regs.ARM_pc, fixture->code + 2);
	KUNIT_EXPECT_EQ(test, arm_svm_source_repair_count(ARM_SVM_REPAIR_DATA_PA), count + 1);
	svm_history_opcode(fixture, 0x6001, 0); /* str r1,[r0] */
	regs = (struct pt_regs) {
		.ARM_pc = fixture->code, .ARM_r0 = source + 32, .ARM_r1 = source + 16,
	};
	KUNIT_ASSERT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source + 32), 0);
	KUNIT_EXPECT_EQ(test, data[8], (u32)(source + 16));
	svm_history_opcode(fixture, 0x6801, 0);
	regs.ARM_pc = fixture->code;
	KUNIT_ASSERT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source + 32), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r1, source + 16);
	/* The loaded word stays opaque until it actually becomes an address. */
	svm_history_opcode(fixture, 0x680a, 0); /* ldr r2,[r1] */
	regs.ARM_pc = fixture->code;
	KUNIT_ASSERT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source + 16), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r2, 0x87654321UL);
	KUNIT_EXPECT_EQ(test, regs.ARM_r1, source + 16);
	svm_history_canaries(test, fixture);
}

static void svm_history_index_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	struct pt_regs regs;
	unsigned long source;
	u32 *data;
	int ret;

	if (!fixture)
		return;
	source = (unsigned long)fixture->old_data.address;
	data = (void *)fixture->data;
	data[PAGE_SIZE / 4 - 1] = 0x1234;
	svm_history_opcode(fixture, 0xf850, 0x1b04); /* ldr r1,[r0],#4 */
	regs = (struct pt_regs) {
		.ARM_pc = fixture->code, .ARM_r0 = source + PAGE_SIZE - 4,
	};
	KUNIT_ASSERT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, regs.ARM_r0), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r0, source + PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, regs.ARM_r1, 0x1234UL);
	svm_history_opcode(fixture, 0xf850, 0x1d04); /* ldr r1,[r0,#-4]! */
	regs.ARM_pc = fixture->code;
	ret = arm_svm_emulate_user(fixture->mm, &regs, source + PAGE_SIZE - 4);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r0, source + PAGE_SIZE - 4);
	data[1] = 0x5678;
	svm_history_opcode(fixture, 0xf850, 0x2023); /* ldr r2,[r0,r3,lsl #2] */
	regs = (struct pt_regs) { .ARM_pc = fixture->code, .ARM_r0 = source, .ARM_r3 = 1 };
	KUNIT_ASSERT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source + 4), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r2, 0x5678UL);
	KUNIT_EXPECT_EQ(test, regs.ARM_r3, 1UL);
	svm_history_opcode(fixture, 0xc003, 0); /* stmia r0!,{r0-r1} */
	regs = (struct pt_regs) { .ARM_pc = fixture->code, .ARM_r0 = source, .ARM_r1 = 0x42 };
	KUNIT_ASSERT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source), 0);
	KUNIT_EXPECT_EQ(test, data[0], (u32)source);
	KUNIT_EXPECT_EQ(test, data[1], 0x42U);
	KUNIT_EXPECT_EQ(test, regs.ARM_r0, source + 8);
	svm_history_canaries(test, fixture);
}

static void svm_history_ordered_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	struct pt_regs regs;
	unsigned long source;
	u32 *data;

	if (!fixture)
		return;
	source = (unsigned long)fixture->old_data.address;
	data = (void *)fixture->data;
	data[0] = 0x1234;
	svm_history_opcode(fixture, 0xe8d0, 0x1faf); /* lda r1,[r0] */
	regs = (struct pt_regs) { .ARM_pc = fixture->code, .ARM_r0 = source };
	KUNIT_ASSERT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r1, 0x1234UL);
	svm_history_opcode(fixture, 0xe8c0, 0x1faf); /* stl r1,[r0] */
	regs.ARM_pc = fixture->code;
	regs.ARM_r1 = 0x5678;
	KUNIT_ASSERT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source), 0);
	KUNIT_EXPECT_EQ(test, data[0], 0x5678U);
	svm_history_canaries(test, fixture);
}

static void svm_history_exclusive_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	struct pmsav8_svm_cache cache = {};
	struct pt_regs regs, before;
	unsigned long source;
	unsigned int count;
	int ret;

	if (!fixture)
		return;
	source = (unsigned long)fixture->old_data.address;
	count = arm_svm_source_repair_count(ARM_SVM_REPAIR_EXCLUSIVE_PA);
	svm_history_opcode(fixture, 0xe850, 0x1f04); /* ldrex r1,[r0,#16] */
	regs = (struct pt_regs) {
		.ARM_pc = fixture->code, .ARM_r0 = source, .ARM_r1 = 0x1234,
		.ARM_cpsr = PSR_Z_BIT | 0x0800,
	};
	before = regs;
	KUNIT_ASSERT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source + 16), 0);
	before.ARM_r0 = fixture->data;
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_source_repair_count(ARM_SVM_REPAIR_EXCLUSIVE_PA),
			count + 1);
	/* P-445: a stale PA held in LR must be repaired like another base. */
	svm_history_opcode(fixture, 0xe85e, 0x1f04); /* ldrex r1,[lr,#16] */
	regs = (struct pt_regs) {
		.ARM_pc = fixture->code, .ARM_lr = source, .ARM_r1 = 0x1234,
		.ARM_cpsr = PSR_Z_BIT | 0x0800,
	};
	before = regs;
	KUNIT_ASSERT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source + 16), 0);
	before.ARM_lr = fixture->data;
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_source_repair_count(ARM_SVM_REPAIR_EXCLUSIVE_PA),
			count + 2);
	/* Its next current-PA MPU miss must go to refill, without a no-op repair loop. */
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, fixture->data + 16),
			-EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_source_repair_count(ARM_SVM_REPAIR_EXCLUSIVE_PA),
			count + 2);
	mmap_read_lock(fixture->mm);
	down_read(&nommu_region_sem);
	ret = pmsav8_svm_refill_user(fixture->mm, &cache, fixture->data + 16, false);
	up_read(&nommu_region_sem);
	mmap_read_unlock(fixture->mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, cache.used, 1U);
	KUNIT_EXPECT_EQ(test, cache.va[0], fixture->data_va);
	svm_history_canaries(test, fixture);
}

static int svm_history_test_change(struct svm_history_fixture *fixture,
				   unsigned long address, bool reserve)
{
	struct svm_allocator *allocator = svm_pagetable_allocator(fixture->mm->svm_pagetable);
	struct svm_history *view, *draft;
	int ret;

	mmap_write_lock(fixture->mm);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (ret)
		goto out;
	ret = reserve ? svm_history_reserve(draft, address, 1, GFP_KERNEL) :
			svm_history_retire(draft, address, PAGE_SIZE, GFP_KERNEL);
	if (!ret)
		ret = svm_allocator_history_replace(allocator, draft);
	if (ret)
		svm_history_put(draft);
out:
	mmap_write_unlock(fixture->mm);
	return ret;
}

static void svm_history_cycles_output_test(struct kunit *test)
{
	struct svm_history_fixture *fixture;
	struct svm_pagetable *pt;
	unsigned long output;
	u64 cycles = 0, result;
	u64 sentinel = 0xa5a5a5a5a5a5a5a5ULL;
	int ret;

	if (arm_svm_cycles_read(&cycles, PR_SVM_CYCLES_READ) != -ENODEV) {
		kunit_skip(test, "requires a target without DT-authorized DWT");
		return;
	}
	fixture = svm_history_fixture(test);
	if (!fixture)
		return;
	memset((void *)fixture->data, 0xa5, 2 * PAGE_SIZE);
	pt = fixture->mm->svm_pagetable;
	output = fixture->data_va + PAGE_SIZE - 4;
	kthread_use_mm(fixture->mm);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_GET_CYCLES, output,
					     PR_SVM_CYCLES_READ, 0, 0), -ENODEV);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_GET_CYCLES, output,
					     PR_SVM_CYCLES_REBASE, 0, 0), -ENODEV);
	memcpy(&result, (void *)(fixture->data + PAGE_SIZE - 4), sizeof(result));
	KUNIT_EXPECT_EQ(test, result, sentinel);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_GET_CYCLES, output, 99, 0, 0), -EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_GET_CYCLES, output, 0, 1, 0), -EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_GET_CYCLES, output, 0, 0, 1), -EINVAL);
#ifndef CONFIG_SVM_DEBUG_SELFTEST
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_GET_CYCLES, output,
					     PR_SVM_CYCLES_SELFTEST_GAP, 0, 0), -EINVAL);
#endif
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_GET_CYCLES, 0, 0, 0, 0), -EFAULT);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_GET_CYCLES, ULONG_MAX - 3,
					     0, 0, 0), -EFAULT);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_GET_CYCLES, fixture->code_va,
					     0, 0, 0), -EFAULT);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_GET_CYCLES,
					     fixture->data_va + 2 * PAGE_SIZE - 4,
					     0, 0, 0), -EFAULT);
	/* Exercise the real success copyout without manufacturing DWT presence. */
	mmap_read_lock(fixture->mm);
	down_read(&nommu_region_sem);
	ret = arm_svm_cycles_copyout_locked(fixture->mm, output, 0x1122334455667788ULL);
	up_read(&nommu_region_sem);
	mmap_read_unlock(fixture->mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	memcpy(&result, (void *)(fixture->data + PAGE_SIZE - 4), sizeof(result));
	KUNIT_EXPECT_EQ(test, result, 0x1122334455667788ULL);
	KUNIT_EXPECT_EQ(test, *(u8 *)(fixture->data + PAGE_SIZE - 5), (u8)0xa5);
	KUNIT_EXPECT_EQ(test, *(u8 *)(fixture->data + PAGE_SIZE + 4), (u8)0xa5);
	fixture->mm->svm_abi_era = 0;
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_GET_CYCLES, output, 0, 0, 0), -EINVAL);
	fixture->mm->svm_abi_era = 2;
	kthread_unuse_mm(fixture->mm);

	mmap_write_lock(fixture->mm);
	ret = svm_pagetable_unmap(pt, fixture->data_va + PAGE_SIZE);
	mmap_write_unlock(fixture->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	kthread_use_mm(fixture->mm);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_GET_CYCLES, output, 0, 0, 0), -EFAULT);
	mmap_read_lock(fixture->mm);
	down_read(&nommu_region_sem);
	ret = arm_svm_cycles_copyout_locked(fixture->mm, output, 0);
	up_read(&nommu_region_sem);
	mmap_read_unlock(fixture->mm);
	KUNIT_EXPECT_EQ(test, ret, -EFAULT);
	memcpy(&result, (void *)(fixture->data + PAGE_SIZE - 4), sizeof(result));
	KUNIT_EXPECT_EQ(test, result, 0x1122334455667788ULL);
	kthread_unuse_mm(fixture->mm);
	/* Deliberate PTE holes must be restored before ordinary VMA teardown. */
	mmap_write_lock(fixture->mm);
	ret = svm_pagetable_map(pt, fixture->data_va + PAGE_SIZE, fixture->data + PAGE_SIZE);
	mmap_write_unlock(fixture->mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	svm_history_canaries(test, fixture);
}

static void svm_history_phys2virt_output_atomic_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	struct svm_pagetable *pt;
	u32 sentinel = 0x91e7c35a;
	int ret;

	if (!fixture)
		return;
	pt = fixture->mm->svm_pagetable;
	memcpy((void *)(fixture->data + PAGE_SIZE - 2), &sentinel, sizeof(sentinel));
	mmap_write_lock(fixture->mm);
	ret = svm_pagetable_unmap(pt, fixture->data_va + PAGE_SIZE);
	mmap_write_unlock(fixture->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	kthread_use_mm(fixture->mm);
	/* Default PR02, valid source, first output half owned and second absent. */
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->code + 4, 1,
					     fixture->data_va + PAGE_SIZE - 2, 0), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp((void *)(fixture->data + PAGE_SIZE - 2),
				     &sentinel, sizeof(sentinel)), 0);
	kthread_unuse_mm(fixture->mm);
	/* Restore the intentional PTE hole before ordinary VMA teardown. */
	mmap_write_lock(fixture->mm);
	ret = svm_pagetable_map(pt, fixture->data_va + PAGE_SIZE, fixture->data + PAGE_SIZE);
	mmap_write_unlock(fixture->mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	svm_history_canaries(test, fixture);
}

static int svm_history_current_collision(struct svm_history_fixture *fixture)
{
	struct svm_allocator *allocator = svm_pagetable_allocator(fixture->mm->svm_pagetable);
	struct svm_history *view, *draft;
	int ret;

	mmap_write_lock(fixture->mm);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (ret)
		goto out;
	/* The current data PA is also a declared old identity for owned code. */
	ret = svm_history_add(draft, fixture->data, fixture->code_va, 2 * PAGE_SIZE, GFP_KERNEL);
	if (!ret)
		ret = svm_allocator_history_replace(allocator, draft);
	if (ret)
		svm_history_put(draft);
out:
	mmap_write_unlock(fixture->mm);
	return ret;
}

static void svm_history_phys2virt_current_test(struct kunit *test)
{
	struct svm_history_fixture *fixture;
	struct svm_pagetable *pt;
	unsigned long output, alias;
	unsigned long *result;
	int ret;

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, 0, 1, 0,
					     PR_SVM_PHYS2VIRT_CURRENT), -EINVAL);
	fixture = svm_history_fixture(test);
	if (!fixture)
		return;
	pt = fixture->mm->svm_pagetable;
	KUNIT_ASSERT_EQ(test, svm_history_current_collision(fixture), 0);
	/* Use a canonical output, whose usercopy identity is separate from input. */
	output = fixture->data_va + 64;
	result = (void *)(fixture->data + 64);
	*result = 0x1234;
	kthread_use_mm(fixture->mm);
	ret = arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data + 16, PAGE_SIZE + 32, output, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret)
		KUNIT_EXPECT_EQ(test, *result, fixture->code_va + 16);
	ret = arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data + 16, PAGE_SIZE + 32,
			     output, PR_SVM_PHYS2VIRT_CURRENT);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret)
		KUNIT_EXPECT_EQ(test, *result, fixture->data_va + 16);
	/* A private stack passes its physical address to the libc helper. */
	*result = 0x1234;
	ret = arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data + 16, 1,
			     fixture->data + 64, PR_SVM_PHYS2VIRT_CURRENT);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret)
		KUNIT_EXPECT_EQ(test, *result, fixture->data_va + 16);
	*result = 0x1234;
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT,
					     fixture->data + 16, 1,
					     fixture->data + 64, 0), 0);
	/* Flag zero still resolves the colliding input through old history. */
	KUNIT_EXPECT_EQ(test, *result, fixture->code_va + 16);
	*result = 0x1234;
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT,
					     fixture->data + 16, 1,
					     fixture->code + 64,
					     PR_SVM_PHYS2VIRT_CURRENT), -EFAULT);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT,
					     fixture->data + 16, 1,
					     fixture->code + 64, 0), -EFAULT);
	KUNIT_EXPECT_EQ(test, *result, 0x1234UL);
	ret = arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data + 16, 0, output,
			     PR_SVM_PHYS2VIRT_CURRENT);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret)
		KUNIT_EXPECT_EQ(test, *result, fixture->data_va + 16);
	/* Conversion proves ownership, without requiring read permission on code. */
	ret = arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->code + 4, 1, output,
			     PR_SVM_PHYS2VIRT_CURRENT);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret)
		KUNIT_EXPECT_EQ(test, *result, fixture->code_va + 4);
	*result = 0x1234;
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT,
					     (unsigned long)fixture->old_data.address, 1,
					     output, PR_SVM_PHYS2VIRT_CURRENT), -ENOENT);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data + 16,
					     2 * PAGE_SIZE, output,
					     PR_SVM_PHYS2VIRT_CURRENT), -ERANGE);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data, 1,
					     output, 2), -EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data, 1,
					     output, 4), -EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_GET_SVM_L1_TABLE, output, 0, 0,
					     PR_SVM_PHYS2VIRT_CURRENT), -EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data, 1,
					     fixture->code_va,
					     PR_SVM_PHYS2VIRT_CURRENT), -EFAULT);
	KUNIT_EXPECT_EQ(test, *result, 0x1234UL);
	fixture->mm->svm_abi_era = 0;
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data, 1,
					     output, PR_SVM_PHYS2VIRT_CURRENT), -EINVAL);
	fixture->mm->svm_abi_era = 2;
	kthread_unuse_mm(fixture->mm);
	/* Retiring the old code identity cannot retire today's unrelated data PA. */
	KUNIT_ASSERT_EQ(test, svm_history_test_change(fixture, fixture->code_va, false), 0);
	kthread_use_mm(fixture->mm);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data + 16,
					     1, output, 0), -ESTALE);
	ret = arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data + 16, 1, output,
			     PR_SVM_PHYS2VIRT_CURRENT);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret)
		KUNIT_EXPECT_EQ(test, *result, fixture->data_va + 16);
	kthread_unuse_mm(fixture->mm);
	/* A real later-page hole invalidates the full input and output spans. */
	mmap_write_lock(fixture->mm);
	ret = svm_pagetable_unmap(pt, fixture->data_va + PAGE_SIZE);
	mmap_write_unlock(fixture->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	*result = 0x1234;
	kthread_use_mm(fixture->mm);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data + 16,
					     PAGE_SIZE + 32, output,
					     PR_SVM_PHYS2VIRT_CURRENT), -ERANGE);
	KUNIT_EXPECT_EQ(test, *result, 0x1234UL);
	kthread_unuse_mm(fixture->mm);
	mmap_write_lock(fixture->mm);
	ret = svm_pagetable_map(pt, fixture->data_va + PAGE_SIZE, fixture->data + PAGE_SIZE);
	mmap_write_unlock(fixture->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	/* Even an additional later-page backing alias makes the inverse ambiguous. */
	alias = fixture->data_va + 8 * PAGE_SIZE;
	mmap_write_lock(fixture->mm);
	ret = svm_pagetable_map(pt, alias, fixture->data + PAGE_SIZE);
	mmap_write_unlock(fixture->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	kthread_use_mm(fixture->mm);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data + 16,
					     PAGE_SIZE + 32, output,
					     PR_SVM_PHYS2VIRT_CURRENT), -ENOTUNIQ);
	KUNIT_EXPECT_EQ(test, *result, 0x1234UL);
	kthread_unuse_mm(fixture->mm);
	mmap_write_lock(fixture->mm);
	ret = svm_pagetable_unmap(pt, alias);
	mmap_write_unlock(fixture->mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	svm_history_canaries(test, fixture);
}

static void svm_history_phys2virt_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	unsigned long source, output;
	unsigned long *result;
	int ret;

	if (!fixture)
		return;
	source = (unsigned long)fixture->old_data.address;
	output = fixture->data + 64;
	result = (void *)output;
	kthread_use_mm(fixture->mm);
	/* Real prctl/usercopy: an inherited multi-page source returns current VA. */
	ret = arch_svm_prctl(PR_SVM_PHYS2VIRT, source + 16, PAGE_SIZE + 32, output, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret)
		KUNIT_EXPECT_EQ(test, *result, fixture->data_va + 16);
	/* Current physical and zero-length-as-one-byte callers remain compatible. */
	ret = arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data + 16, 0, output, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret)
		KUNIT_EXPECT_EQ(test, *result, fixture->data_va + 16);
	/* Address conversion requires ownership, not an extra VM_READ permission. */
	ret = arch_svm_prctl(PR_SVM_PHYS2VIRT,
			     (unsigned long)fixture->old_code.address + 4, 4, output, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret)
		KUNIT_EXPECT_EQ(test, *result, fixture->code_va + 4);
	*result = 0x1234;
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data_va,
					     1, output, 0), -ENOENT);
	KUNIT_EXPECT_EQ(test, *result, 0x1234UL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, source, 1,
					     fixture->code, 0), -EFAULT);
	KUNIT_EXPECT_EQ(test, *result, 0x1234UL);
	kthread_unuse_mm(fixture->mm);
	svm_history_canaries(test, fixture);
}

static void svm_history_phys2virt_ownership_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	struct svm_pagetable *pt;
	unsigned long source, output;
	unsigned long *result;
	int ret;

	if (!fixture)
		return;
	pt = fixture->mm->svm_pagetable;
	source = (unsigned long)fixture->old_data.address;
	output = fixture->data + 64;
	result = (void *)output;
	*result = 0x1234;
	mmap_write_lock(fixture->mm);
	ret = svm_pagetable_unmap(pt, fixture->data_va + PAGE_SIZE);
	mmap_write_unlock(fixture->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	kthread_use_mm(fixture->mm);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, source,
					     PAGE_SIZE + 1, output, 0), -ENOENT);
	KUNIT_EXPECT_EQ(test, *result, 0x1234UL);
	kthread_unuse_mm(fixture->mm);
	mmap_write_lock(fixture->mm);
	ret = svm_pagetable_map(pt, fixture->data_va + PAGE_SIZE,
				fixture->data + PAGE_SIZE);
	mmap_write_unlock(fixture->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	/* Reserved history rejects a plausible current native alias. */
	KUNIT_ASSERT_EQ(test, svm_history_test_change(fixture, fixture->data + 80, true), 0);
	kthread_use_mm(fixture->mm);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT,
					     fixture->data + 80, 1, output, 0), -ESTALE);
	KUNIT_EXPECT_EQ(test, *result, 0x1234UL);
	/* Unreserved current-native provenance keeps the original conversion. */
	ret = arch_svm_prctl(PR_SVM_PHYS2VIRT, fixture->data + 96, 1, output, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret)
		KUNIT_EXPECT_EQ(test, *result, fixture->data_va + 96);
	kthread_unuse_mm(fixture->mm);
	svm_history_canaries(test, fixture);
}

static void svm_history_stale_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	struct pt_regs regs, before;
	unsigned long source;
	unsigned int count;
	u32 *data;
	int ret;

	if (!fixture)
		return;
	source = (unsigned long)fixture->old_data.address;
	data = (void *)fixture->data;
	data[PAGE_SIZE / 4 - 1] = 0x1234;
	ret = svm_history_test_change(fixture, fixture->data_va + PAGE_SIZE, false);
	KUNIT_ASSERT_EQ(test, ret, 0);
	svm_history_opcode(fixture, 0xc006, 0); /* stmia r0!,{r1-r2} */
	regs = (struct pt_regs) {
		.ARM_pc = fixture->code, .ARM_r0 = source + PAGE_SIZE - 4,
		.ARM_r1 = 0x1111, .ARM_r2 = 0x2222,
	};
	before = regs;
	count = arm_svm_source_repair_count(ARM_SVM_REPAIR_DATA_PA);
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, regs.ARM_r0), -ESTALE);
	KUNIT_EXPECT_EQ(test, data[PAGE_SIZE / 4 - 1], 0x1234U);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_source_repair_count(ARM_SVM_REPAIR_DATA_PA), count);
	svm_history_canaries(test, fixture);
}

static void svm_history_native_alias_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	struct pmsav8_svm_cache cache = {};
	struct pt_regs regs, before;
	unsigned long source;
	int ret;

	if (!fixture)
		return;
	source = (unsigned long)fixture->old_data.address;
	*(u32 *)(fixture->data + 64) = 0x1234;
	/* A stale source has a plausible current native alias: history still wins. */
	KUNIT_ASSERT_EQ(test, svm_history_test_change(fixture, fixture->data + 64, true), 0);
	svm_history_opcode(fixture, 0x6801, 0);
	regs = (struct pt_regs) { .ARM_pc = fixture->code, .ARM_r0 = source + 64 };
	KUNIT_ASSERT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source + 64), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_r1, 0x1234UL);
	/* The checked child PA above must not be interpreted as a source a second time. */
	regs = (struct pt_regs) { .ARM_pc = fixture->code, .ARM_r0 = fixture->data + 64 };
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, regs.ARM_r0), -ESTALE);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	mmap_read_lock(fixture->mm);
	down_read(&nommu_region_sem);
	ret = pmsav8_svm_refill_user(fixture->mm, &cache, regs.ARM_r0, false);
	up_read(&nommu_region_sem);
	mmap_read_unlock(fixture->mm);
	KUNIT_EXPECT_EQ(test, ret, -ESTALE);
	KUNIT_EXPECT_EQ(test, cache.used, 0U);
	svm_history_canaries(test, fixture);
}

static void svm_history_exec_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	struct pt_regs regs, before;
	unsigned long source, code_source;
	unsigned int count;

	if (!fixture)
		return;
	source = (unsigned long)fixture->old_data.address;
	code_source = (unsigned long)fixture->old_code.address;
	*(u32 *)fixture->data = 0x1234;
	svm_history_opcode(fixture, 0x6801, 0);
	regs = (struct pt_regs) { .ARM_pc = code_source, .ARM_r0 = source };
	count = arm_svm_source_repair_count(ARM_SVM_REPAIR_EXEC_PA);
	KUNIT_ASSERT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_pc, fixture->code + 2);
	KUNIT_EXPECT_EQ(test, regs.ARM_r1, 0x1234UL);
	KUNIT_EXPECT_EQ(test, arm_svm_source_repair_count(ARM_SVM_REPAIR_EXEC_PA), count + 1);
	regs = (struct pt_regs) { .ARM_pc = code_source, .ARM_cpsr = PSR_Z_BIT };
	KUNIT_ASSERT_EQ(test, arm_svm_repair_exec(fixture->mm, &regs), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_pc, fixture->code);
	KUNIT_EXPECT_EQ(test, regs.ARM_cpsr, (unsigned long)PSR_Z_BIT);
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_repair_exec(fixture->mm, &regs), -EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_source_repair_count(ARM_SVM_REPAIR_EXEC_PA), count + 2);
	/* Data is not executable, even when its inherited source is live. */
	regs.ARM_pc = source;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_repair_exec(fixture->mm, &regs), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_source_repair_count(ARM_SVM_REPAIR_EXEC_PA), count + 2);
	svm_history_canaries(test, fixture);
}

static void svm_history_branch_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	struct pt_regs regs, before;
	unsigned long source, code_source;
	unsigned int data_count, code_count;
	u16 *target;

	if (!fixture)
		return;
	source = (unsigned long)fixture->old_data.address;
	code_source = (unsigned long)fixture->old_code.address;
	target = (void *)(fixture->code + 64);
	target[0] = __opcode_to_mem_thumb16(0x6801);
	*(u32 *)fixture->data = (code_source + 64) | 1;
	svm_history_opcode(fixture, 0xf8d0, 0xf000); /* ldr pc,[r0] */
	regs = (struct pt_regs) { .ARM_pc = fixture->code, .ARM_r0 = source };
	code_count = arm_svm_source_repair_count(ARM_SVM_REPAIR_EXEC_PA);
	KUNIT_ASSERT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_pc, fixture->code + 64);
	KUNIT_EXPECT_EQ(test, arm_svm_source_repair_count(ARM_SVM_REPAIR_EXEC_PA), code_count + 1);
	*(u32 *)fixture->data = source | 1;
	regs = (struct pt_regs) { .ARM_pc = fixture->code, .ARM_r0 = source };
	before = regs;
	data_count = arm_svm_source_repair_count(ARM_SVM_REPAIR_DATA_PA);
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source), -EFAULT);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_source_repair_count(ARM_SVM_REPAIR_DATA_PA), data_count);
	KUNIT_EXPECT_EQ(test, arm_svm_source_repair_count(ARM_SVM_REPAIR_EXEC_PA), code_count + 1);
	svm_history_canaries(test, fixture);
}

static void svm_history_wide_exec_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	struct pt_regs regs;
	u16 *code;
	int ret;

	if (!fixture)
		return;
	code = (void *)fixture->code;
	code[PAGE_SIZE / 2 - 1] = __opcode_to_mem_thumb16(0xf8d0);
	code[PAGE_SIZE / 2] = __opcode_to_mem_thumb16(0x1000);
	kthread_use_mm(fixture->mm);
	ret = sys_mprotect(fixture->code_va + PAGE_SIZE, PAGE_SIZE, PROT_EXEC);
	kthread_unuse_mm(fixture->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	regs = (struct pt_regs) {
		.ARM_pc = (unsigned long)fixture->old_code.address + PAGE_SIZE - 2,
	};
	KUNIT_ASSERT_EQ(test, arm_svm_repair_exec(fixture->mm, &regs), 0);
	KUNIT_EXPECT_EQ(test, regs.ARM_pc, fixture->code + PAGE_SIZE - 2);
	svm_history_canaries(test, fixture);
}

static void svm_history_policy_off_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	struct pt_regs regs, before;
	unsigned long source;
	unsigned int policy, data_count, exec_count, exclusive_count;

	if (!fixture)
		return;
	source = (unsigned long)fixture->old_data.address;
	*(u32 *)fixture->data = 0x1234;
	data_count = arm_svm_source_repair_count(ARM_SVM_REPAIR_DATA_PA);
	exec_count = arm_svm_source_repair_count(ARM_SVM_REPAIR_EXEC_PA);
	exclusive_count = arm_svm_source_repair_count(ARM_SVM_REPAIR_EXCLUSIVE_PA);
	policy = arm_svm_test_set_policy(0);
	svm_history_opcode(fixture, 0x6001, 0); /* str r1,[r0] */
	regs = (struct pt_regs) {
		.ARM_pc = fixture->code, .ARM_r0 = source, .ARM_r1 = 0x5678,
	};
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source), -EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	KUNIT_EXPECT_EQ(test, *(u32 *)fixture->data, 0x1234U);
	svm_history_opcode(fixture, 0xe850, 0x1f00); /* ldrex r1,[r0] */
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source), -EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	/* A skipped IT instruction needs no data repair, even with policy off. */
	regs.ARM_cpsr = 0x0800;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_emulate_user(fixture->mm, &regs, source), 0);
	before.ARM_pc += 4;
	before.ARM_cpsr = 0;
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	regs.ARM_pc = (unsigned long)fixture->old_code.address;
	before = regs;
	KUNIT_EXPECT_EQ(test, arm_svm_repair_exec(fixture->mm, &regs), -EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, memcmp(&before, &regs, sizeof(regs)), 0);
	arm_svm_test_set_policy(policy);
	KUNIT_EXPECT_EQ(test, arm_svm_source_repair_count(ARM_SVM_REPAIR_DATA_PA), data_count);
	KUNIT_EXPECT_EQ(test, arm_svm_source_repair_count(ARM_SVM_REPAIR_EXEC_PA), exec_count);
	KUNIT_EXPECT_EQ(test, arm_svm_source_repair_count(ARM_SVM_REPAIR_EXCLUSIVE_PA),
			exclusive_count);
	svm_history_canaries(test, fixture);
}

/* Exercise generic signal placement and public raw readback, not a model. */
static void svm_history_altstack_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	unsigned long saved_base = current->sas_ss_sp;
	size_t saved_size = current->sas_ss_size;
	unsigned int saved_flags = current->sas_ss_flags;
	unsigned long saved_sp = task_pt_regs(current)->ARM_sp;
	struct ksignal ksig = { .ka.sa.sa_flags = SA_ONSTACK };
	unsigned long sources[3], stack_pointers[3];
	stack_t __user *user_output;
	stack_t *output;
	unsigned int i, j;

	if (!fixture)
		return;
	sources[0] = fixture->data_va;
	sources[1] = (unsigned long)fixture->old_data.address;
	sources[2] = fixture->data;
	stack_pointers[0] = fixture->data_va + 64;
	stack_pointers[1] = sources[1] + 64;
	stack_pointers[2] = fixture->data + 64;
	output = (void *)(fixture->data + PAGE_SIZE);
	user_output = (void __user *)(fixture->data_va + PAGE_SIZE);
	kthread_use_mm(fixture->mm);
	for (i = 0; i < ARRAY_SIZE(sources); i++) {
		current->sas_ss_sp = sources[i];
		current->sas_ss_size = PAGE_SIZE;
		current->sas_ss_flags = 0;
		KUNIT_EXPECT_EQ(test, sigsp(0, &ksig), fixture->data + PAGE_SIZE);
		KUNIT_EXPECT_FALSE(test, on_sig_stack(0));
		for (j = 0; j < ARRAY_SIZE(stack_pointers); j++) {
			KUNIT_EXPECT_TRUE(test, on_sig_stack(stack_pointers[j]));
			KUNIT_EXPECT_EQ(test, sigsp(stack_pointers[j], &ksig), stack_pointers[j]);
		}
		/* Downward stacks exclude the base and include the exclusive top. */
		KUNIT_EXPECT_FALSE(test, on_sig_stack(sources[i]));
		KUNIT_EXPECT_TRUE(test, on_sig_stack(sources[i] + PAGE_SIZE));
		task_pt_regs(current)->ARM_sp = fixture->data + 64;
		memset(output, 0xa5, sizeof(*output));
		KUNIT_EXPECT_EQ(test, sys_sigaltstack(NULL, user_output), 0L);
		KUNIT_EXPECT_EQ(test, (unsigned long)output->ss_sp, sources[i]);
		KUNIT_EXPECT_EQ(test, output->ss_size, PAGE_SIZE);
		KUNIT_EXPECT_EQ(test, output->ss_flags, SS_ONSTACK);
		KUNIT_EXPECT_EQ(test, __save_altstack(user_output, fixture->data + 64), 0);
		KUNIT_EXPECT_EQ(test, (unsigned long)output->ss_sp, sources[i]);
		KUNIT_EXPECT_EQ(test, output->ss_flags, 0);
		KUNIT_EXPECT_EQ(test, current->sas_ss_sp, sources[i]);
		current->sas_ss_flags = SS_AUTODISARM;
		KUNIT_EXPECT_FALSE(test, on_sig_stack(fixture->data + 64));
		KUNIT_EXPECT_EQ(test, sigsp(fixture->data + 64, &ksig),
				fixture->data + PAGE_SIZE);
		current->sas_ss_flags = SS_DISABLE;
		current->sas_ss_size = 0;
		KUNIT_EXPECT_EQ(test, sigsp(fixture->data + 64, &ksig), fixture->data + 64);
	}
	current->sas_ss_sp = saved_base;
	current->sas_ss_size = saved_size;
	current->sas_ss_flags = saved_flags;
	task_pt_regs(current)->ARM_sp = saved_sp;
	kthread_unuse_mm(fixture->mm);
	svm_history_canaries(test, fixture);
}

static void svm_history_altstack_refusal_test(struct kunit *test)
{
	struct svm_history_fixture *fixture = svm_history_fixture(test);
	unsigned long saved_base = current->sas_ss_sp;
	size_t saved_size = current->sas_ss_size;
	unsigned int saved_flags = current->sas_ss_flags;
	unsigned long saved_sp = task_pt_regs(current)->ARM_sp;
	stack_t old, disabled = { .ss_flags = SS_DISABLE };
	unsigned long output;
	struct ksignal ksig = { .ka.sa.sa_flags = SA_ONSTACK };
	struct vm_area_struct *vma;
	unsigned long flags;
	int ret;

	if (!fixture)
		return;
	kthread_use_mm(fixture->mm);
	output = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
			 MAP_PRIVATE | MAP_ANONYMOUS, 0);
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(output));
	if (IS_ERR_VALUE(output))
		goto out;
	current->sas_ss_sp = (unsigned long)fixture->old_data.address;
	current->sas_ss_size = 2 * PAGE_SIZE;
	current->sas_ss_flags = 0;
	KUNIT_EXPECT_EQ(test, sigsp(0, &ksig), fixture->data + 2 * PAGE_SIZE);
	mmap_write_lock(fixture->mm);
	vma = vma_lookup(fixture->mm, fixture->data_va);
	flags = vma->vm_flags;
	vm_flags_reset(vma, flags & ~VM_WRITE);
	mmap_write_unlock(fixture->mm);
	KUNIT_EXPECT_EQ(test, sigsp(123, &ksig), 0UL);
	KUNIT_EXPECT_TRUE(test, on_sig_stack(fixture->data + 64));
	task_pt_regs(current)->ARM_sp = fixture->data + 64;
	KUNIT_EXPECT_EQ(test, sys_sigaltstack(NULL, (stack_t __user *)output), 0L);
	memset(&old, 0, sizeof(old));
	KUNIT_EXPECT_EQ(test, copy_from_user(&old, (void __user *)output, sizeof(old)), 0UL);
	KUNIT_EXPECT_EQ(test, old.ss_flags, SS_ONSTACK);
	KUNIT_EXPECT_EQ(test, (unsigned long)old.ss_sp, current->sas_ss_sp);
	ret = copy_to_user((void __user *)output, &disabled, sizeof(disabled));
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, sys_sigaltstack((stack_t __user *)output, NULL), -EPERM);
	mmap_write_lock(fixture->mm);
	vm_flags_reset(vma, flags);
	ret = svm_pagetable_unmap(fixture->mm->svm_pagetable,
				  fixture->data_va + PAGE_SIZE);
	mmap_write_unlock(fixture->mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, sigsp(123, &ksig), 0UL);
	KUNIT_EXPECT_FALSE(test, on_sig_stack(fixture->data + 64));
	/* A valid first page cannot conceal a later PTE hole. */
	current->sas_ss_size = PAGE_SIZE;
	KUNIT_EXPECT_EQ(test, sigsp(0, &ksig), fixture->data + PAGE_SIZE);
	current->sas_ss_sp = ULONG_MAX - 7;
	KUNIT_EXPECT_EQ(test, sigsp(123, &ksig), 0UL);
	KUNIT_EXPECT_FALSE(test, on_sig_stack(ULONG_MAX - 3));
	current->sas_ss_sp = (unsigned long)fixture->old_code.address;
	KUNIT_EXPECT_EQ(test, sigsp(123, &ksig), 0UL);
	/* No SA_ONSTACK leaves the supplied SP untouched even with a good range. */
	current->sas_ss_sp = fixture->data_va;
	ksig.ka.sa.sa_flags = 0;
	KUNIT_EXPECT_EQ(test, sigsp(123, &ksig), 123UL);
	/* Restore the deliberate hole before the normal VMA teardown. */
	mmap_write_lock(fixture->mm);
	ret = svm_pagetable_map(fixture->mm->svm_pagetable,
				fixture->data_va + PAGE_SIZE,
				fixture->data + PAGE_SIZE);
	mmap_write_unlock(fixture->mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
out:
	current->sas_ss_sp = saved_base;
	current->sas_ss_size = saved_size;
	current->sas_ss_flags = saved_flags;
	task_pt_regs(current)->ARM_sp = saved_sp;
	kthread_unuse_mm(fixture->mm);
	svm_history_canaries(test, fixture);
}

static struct kunit_case svm_history_cases[] = {
	KUNIT_CASE(svm_history_altstack_test),
	KUNIT_CASE(svm_history_altstack_refusal_test),
	KUNIT_CASE(svm_history_cycles_output_test),
	KUNIT_CASE(svm_history_phys2virt_output_atomic_test),
	KUNIT_CASE(svm_history_phys2virt_current_test),
	KUNIT_CASE(svm_history_phys2virt_test),
	KUNIT_CASE(svm_history_phys2virt_ownership_test),
	KUNIT_CASE(svm_history_data_test),
	KUNIT_CASE(svm_history_index_test),
	KUNIT_CASE(svm_history_ordered_test),
	KUNIT_CASE(svm_history_exclusive_test),
	KUNIT_CASE(svm_history_stale_test),
	KUNIT_CASE(svm_history_native_alias_test),
	KUNIT_CASE(svm_history_exec_test),
	KUNIT_CASE(svm_history_branch_test),
	KUNIT_CASE(svm_history_wide_exec_test),
	KUNIT_CASE(svm_history_policy_off_test),
	{}
};

static struct kunit_suite svm_history_suite = {
	.name = "arm_svm_history",
	.test_cases = svm_history_cases,
};

kunit_test_suite(svm_history_suite);

MODULE_LICENSE("GPL");
