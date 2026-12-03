// SPDX-License-Identifier: GPL-2.0-only

#include <kunit/test.h>
#include <kunit/static_stub.h>
#include <linux/completion.h>
#include <linux/errno.h>
#include <linux/file.h>
#include <linux/jiffies.h>
#include <linux/kthread.h>
#include <linux/mman.h>
#include <linux/prctl.h>
#include <linux/sched/mm.h>
#include <linux/shmem_fs.h>
#include <linux/svm_mmap.h>
#include <linux/svm_cow_stats.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_prctl.h>
#include <linux/syscalls.h>
#include <linux/uaccess.h>
#include <asm/svm_table.h>
#include <asm/ptrace-abi.h>
#include <nommu-svm.h>
#include <os.h>

#include "../../../mm/internal.h"
#include "svm_region_cow_test.h"

static void uml_svm_mm_table_test(struct kunit *test)
{
	struct mm_struct *first, *second;
	struct svm_pagetable *first_pt, *second_pt;
	unsigned long target;

	first = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, first);
	second = mm_alloc();
	if (!second) {
		mmput(first);
		KUNIT_FAIL(test, "second mm allocation failed");
		return;
	}
	first_pt = uml_svm_pagetable(first);
	second_pt = uml_svm_pagetable(second);
	KUNIT_EXPECT_NOT_NULL(test, first_pt);
	KUNIT_EXPECT_NOT_NULL(test, second_pt);
	if (!first_pt || !second_pt)
		goto out;
	KUNIT_EXPECT_PTR_NE(test, first_pt, second_pt);
	KUNIT_EXPECT_EQ(test, svm_pagetable_user_root(first_pt),
			(unsigned long)UM_NOMMU_SVM_TABLE_START);
	KUNIT_EXPECT_EQ(test, svm_pagetable_user_root(second_pt),
			(unsigned long)UM_NOMMU_SVM_TABLE_START);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(first_pt,
			UM_NOMMU_SVM_VA_BASE, 0x12345000UL), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(second_pt,
						   UM_NOMMU_SVM_VA_BASE, &target), -ENOENT);
out:
	mmput(second);
	mmput(first);
}

static void uml_svm_table_activation_test(struct kunit *test)
{
	struct mm_struct *first, *second;
	struct svm_pagetable *first_pt, *second_pt;
	unsigned long root = UM_NOMMU_SVM_TABLE_START;
	unsigned long leaf = root + PAGE_SIZE;
	unsigned long first_entry = UM_NOMMU_SVM_ALIAS_BASE | SVM_PT_VALID;
	unsigned long second_entry = first_entry;
	int ret;

	first = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, first);
	second = mm_alloc();
	if (!second) {
		KUNIT_FAIL(test, "second mm allocation failed");
		goto out_first;
	}
	first_pt = uml_svm_pagetable(first);
	second_pt = uml_svm_pagetable(second);
	ret = svm_pagetable_map(first_pt, UM_NOMMU_SVM_VA_BASE,
				 0x12345000UL);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	ret = svm_pagetable_map(second_pt, UM_NOMMU_SVM_VA_BASE,
				 0x56789000UL);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;

	ret = uml_svm_table_activate(first);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(unsigned long *)root),
			(unsigned long)(leaf | SVM_PT_VALID));
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(unsigned long *)leaf), first_entry);
	ret = uml_svm_table_activate(first);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	ret = svm_pagetable_map(first_pt,
			UM_NOMMU_SVM_VA_BASE + (1UL << SVM_PT_L1_SHIFT),
			0x9abc0000UL);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	ret = uml_svm_table_activate(first);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(unsigned long *)(root +
			sizeof(unsigned long))),
			(unsigned long)((leaf + PAGE_SIZE) | SVM_PT_VALID));
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(unsigned long *)(leaf + PAGE_SIZE)),
			(unsigned long)((UM_NOMMU_SVM_ALIAS_BASE +
					 (1UL << SVM_PT_L1_SHIFT)) | SVM_PT_VALID));

	ret = uml_svm_table_activate(second);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(unsigned long *)root),
			(unsigned long)(leaf | SVM_PT_VALID));
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(unsigned long *)leaf), second_entry);
out:
	uml_svm_table_activate(NULL);
	mmput(second);
out_first:
	mmput(first);
}

static void uml_svm_root_prctl_test(struct kunit *test)
{
	struct mm_struct *mm;
	struct svm_pagetable *pt;
	unsigned long addr, ro_addr, va, next_addr, next_va;
	int ret;

	if (current->mm) {
		kunit_skip(test, "test requires a kernel thread without an mm");
		return;
	}
	mm = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, mm);
	kthread_use_mm(mm);
	addr = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
		       MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(addr)) {
		KUNIT_FAIL(test, "anonymous mapping failed: %ld", (long)addr);
		goto out_mm;
	}
	pt = uml_svm_pagetable(mm);
	mm->svm_abi_era = 2;
	mm->svm_tcb_size = 48;
	ret = arch_svm_prctl(PR_GET_SVM_L1_TABLE, addr, 0, 0, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(unsigned long *)addr),
			svm_pagetable_user_root(pt));
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_GET_SVM_L1_TABLE,
					     addr, 1, 0, 0), -EINVAL);
	KUNIT_EXPECT_FALSE(test, mm->svm_runtime_ready);
	{
		unsigned long saved_tp;

		saved_tp = current->thread.regs.regs.gp[FS_BASE / sizeof(unsigned long)];
		current->thread.regs.regs.gp[FS_BASE / sizeof(unsigned long)] = addr;
		KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_INSTALL_L1_TLS,
						     48, 0, 0, 0), -EINVAL);
		KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_INSTALL_L1_TLS,
						     1, 0, 0, 0), -EINVAL);
		KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_INSTALL_L1_TLS,
						     40, 1, 0, 0), -EINVAL);
		KUNIT_EXPECT_FALSE(test, mm->svm_runtime_ready);
		current->thread.regs.regs.gp[FS_BASE / sizeof(unsigned long)] = 0;
		KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_INSTALL_L1_TLS,
						     40, 0, 0, 0), -EFAULT);
		current->thread.regs.regs.gp[FS_BASE / sizeof(unsigned long)] = addr;
		KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_INSTALL_L1_TLS,
						     40, 0, 0, 0), 0);
		KUNIT_EXPECT_TRUE(test, mm->svm_runtime_ready);
		KUNIT_EXPECT_EQ(test, READ_ONCE(*(unsigned long *)(addr + 40)),
				svm_pagetable_user_root(pt));
		current->thread.regs.regs.gp[FS_BASE / sizeof(unsigned long)] = saved_tp;
	}
	ro_addr = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ,
			  MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(ro_addr)) {
		KUNIT_FAIL(test, "read-only mapping failed: %ld",
			   (long)ro_addr);
	} else {
		KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_GET_SVM_L1_TABLE,
						     ro_addr, 0, 0, 0),
				-EFAULT);
		vm_munmap(ro_addr, PAGE_SIZE);
	}
	/* The same VMA tree now carries virtual ranges and physical backing. */
	va = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (!IS_ERR_VALUE(va)) {
		unsigned long backing;

		KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(pt, va, &backing), 0);
		addr = backing;
	}
	KUNIT_EXPECT_EQ(test, va, (unsigned long)UM_NOMMU_SVM_VA_BASE);
	if (IS_ERR_VALUE(va))
		goto out_mm;
	ret = arch_svm_prctl(PR_GET_SVM_L1_TABLE,
			     va, 0, 0, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	ret = arch_svm_prctl(PR_SVM_PHYS2VIRT, addr, PAGE_SIZE,
			     addr + sizeof(unsigned long), 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, READ_ONCE(((unsigned long *)addr)[1]), va);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT,
					     addr, PAGE_SIZE + 1, addr + sizeof(unsigned long), 0),
			-ERANGE);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT,
					     addr, 1, 0, 0), -EFAULT);
	ret = arch_svm_prctl(PR_SVM_PHYS2VIRT, addr, PAGE_SIZE,
			     addr + sizeof(unsigned long), PR_SVM_PHYS2VIRT_CURRENT);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, READ_ONCE(((unsigned long *)addr)[1]), va);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT,
					     addr, 1, addr + sizeof(unsigned long), 2), -EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, addr, 1,
					     addr + sizeof(unsigned long),
					     1UL << (BITS_PER_LONG - 1)), -EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, addr, PAGE_SIZE + 1,
					     addr + sizeof(unsigned long),
					     PR_SVM_PHYS2VIRT_CURRENT), -ERANGE);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, addr, 1, 0,
					     PR_SVM_PHYS2VIRT_CURRENT), -EFAULT);
	/* The current-only inverse must never take UML's legacy alias fast path. */
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, va + SVM_PT_SPAN,
					     1, addr + sizeof(unsigned long), 0), 0);
	WRITE_ONCE(((unsigned long *)addr)[1], 0x1234);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, va + SVM_PT_SPAN,
					     1, addr + sizeof(unsigned long),
					     PR_SVM_PHYS2VIRT_CURRENT), -ENOENT);
	KUNIT_EXPECT_EQ(test, READ_ONCE(((unsigned long *)addr)[1]), 0x1234UL);
	KUNIT_EXPECT_EQ(test, sys_mprotect(va, PAGE_SIZE, PROT_READ), 0);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, addr, 1,
					     addr + sizeof(unsigned long),
					     PR_SVM_PHYS2VIRT_CURRENT), -EFAULT);
	KUNIT_EXPECT_EQ(test, READ_ONCE(((unsigned long *)addr)[1]), 0x1234UL);
	KUNIT_EXPECT_EQ(test, sys_mprotect(va, PAGE_SIZE, PROT_READ | PROT_WRITE), 0);
	ret = vm_munmap(va, PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out_mm;
	next_addr = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
			    MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(next_addr)) {
		KUNIT_FAIL(test, "second anonymous mapping failed");
	} else {
		next_va = next_addr;
		KUNIT_EXPECT_EQ(test, next_va, va);
		if (!IS_ERR_VALUE(next_va))
			KUNIT_EXPECT_EQ(test,
				vm_munmap(next_va, PAGE_SIZE), 0);
	}
	mm->svm_abi_era = 0;
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_PHYS2VIRT, 0, 1, 0,
					     PR_SVM_PHYS2VIRT_CURRENT), -EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_GET_SVM_L1_TABLE,
					     addr, 0, 0, 0), -EINVAL);
out_mm:
	kthread_unuse_mm(mm);
	mmput(mm);
}

static void uml_svm_data_alias_test(struct kunit *test)
{
	static const u8 code[] = {
		0xf3, 0x0f, 0x1e, 0xfa, /* endbr64 */
		0xb8, 0x2a, 0x00, 0x00, 0x00, /* mov $42, %eax */
		0xc3, /* ret */
	};
	struct mm_struct *first, *second;
	unsigned long va, second_va, first_backing, second_backing;
	void *alias = (void *)UM_NOMMU_SVM_ALIAS_BASE;
	int (*execute)(void);
	u32 value = 0, replacement = 0xaabbccdd;
	long ret;

	if (current->mm) {
		kunit_skip(test, "test requires a kernel thread without an mm");
		return;
	}
	first = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, first);
	second = mm_alloc();
	if (!second) {
		KUNIT_FAIL(test, "second mm allocation failed");
		goto out_first;
	}
	kthread_use_mm(first);
	first->svm_runtime_ready = true;
	va = vm_mmap(NULL, 0, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(first);
	if (IS_ERR_VALUE(va)) {
		KUNIT_FAIL(test, "first alias VMA allocation failed");
		goto out;
	}
	ret = svm_pagetable_lookup(first->svm_pagetable, va, &first_backing);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	if (ret)
		goto out;
	*(u32 *)first_backing = 0x12345678;
	*(u32 *)(first_backing + PAGE_SIZE) = 0xabcdef01;
	kthread_use_mm(second);
	second->svm_runtime_ready = true;
	second_va = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ,
			    MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(second);
	KUNIT_EXPECT_EQ(test, second_va, va);
	if (IS_ERR_VALUE(second_va))
		goto out;
	ret = svm_pagetable_lookup(second->svm_pagetable, second_va, &second_backing);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	if (ret)
		goto out;
	*(u32 *)second_backing = 0x87654321;
	ret = uml_svm_table_activate(first);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, copy_from_kernel_nofault(&value, alias, sizeof(value)), 0L);
	KUNIT_EXPECT_EQ(test, value, 0x12345678U);
	KUNIT_EXPECT_EQ(test, copy_to_kernel_nofault(alias, &replacement, sizeof(replacement)), 0L);
	KUNIT_EXPECT_EQ(test, *(u32 *)first_backing, replacement);
	ret = uml_svm_table_activate(second);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, copy_from_kernel_nofault(&value, alias, sizeof(value)), 0L);
	KUNIT_EXPECT_EQ(test, value, 0x87654321U);
	KUNIT_EXPECT_EQ(test, copy_to_kernel_nofault(alias, &replacement, sizeof(replacement)),
						     (long)-EFAULT);
	KUNIT_EXPECT_EQ(test, *(u32 *)second_backing, 0x87654321U);
	KUNIT_EXPECT_EQ(test, copy_from_kernel_nofault(&value,
						       alias + PAGE_SIZE, sizeof(value)),
						       (long)-EFAULT);
	kthread_use_mm(first);
	ret = vm_munmap(va, PAGE_SIZE);
	kthread_unuse_mm(first);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	ret = uml_svm_table_activate(first);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, copy_from_kernel_nofault(&value, alias, sizeof(value)),
			(long)-EFAULT);
	KUNIT_EXPECT_EQ(test, copy_from_kernel_nofault(&value,
						       alias + PAGE_SIZE, sizeof(value)), 0L);
	KUNIT_EXPECT_EQ(test, value, 0xabcdef01U);
	kthread_use_mm(first);
	ret = sys_mprotect(va + PAGE_SIZE, PAGE_SIZE, PROT_NONE);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	value = U32_MAX;
	KUNIT_EXPECT_EQ(test, get_user(value, (u32 __user *)(va + PAGE_SIZE)), -EFAULT);
	KUNIT_EXPECT_EQ(test, value, 0U);
	KUNIT_EXPECT_EQ(test, copy_to_user(alias + PAGE_SIZE, &replacement,
					   sizeof(replacement)), sizeof(replacement));
	kthread_unuse_mm(first);
	ret = uml_svm_table_activate(first);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, copy_from_kernel_nofault(&value, alias + PAGE_SIZE, sizeof(value)),
			(long)-EFAULT);
	kthread_use_mm(first);
	ret = sys_mprotect(va + PAGE_SIZE, PAGE_SIZE, PROT_READ | PROT_WRITE);
	kthread_unuse_mm(first);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	ret = uml_svm_table_activate(first);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	if (!ret) {
		KUNIT_EXPECT_EQ(test, copy_from_kernel_nofault(&value, alias + PAGE_SIZE,
							       sizeof(value)), 0L);
		KUNIT_EXPECT_EQ(test, value, 0xabcdef01U);
	}
	if (ret)
		goto out;
	memcpy((void *)(first_backing + PAGE_SIZE), code, sizeof(code));
	kthread_use_mm(first);
	ret = sys_mprotect(va + PAGE_SIZE, PAGE_SIZE, PROT_READ | PROT_EXEC);
	kthread_unuse_mm(first);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	if (ret)
		goto out;
	ret = uml_svm_table_activate(first);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	if (ret)
		goto out;
	/* Execute through the host alias, not the guest virtual address. */
	execute = alias + PAGE_SIZE;
	KUNIT_EXPECT_EQ(test, execute(), 42);
out:
	uml_svm_table_activate(NULL);
	mmput(second);
out_first:
	mmput(first);
}

struct uml_svm_activation_context {
	struct mm_struct *mm;
	struct completion started;
	struct completion done;
	int result;
};

static int uml_svm_activation_thread(void *data)
{
	struct uml_svm_activation_context *context = data;

	complete(&context->started);
	context->result = uml_svm_table_activate(context->mm);
	complete(&context->done);
	while (!kthread_should_stop())
		schedule_timeout_interruptible(HZ);
	return 0;
}

static void uml_svm_table_writer_test(struct kunit *test)
{
	struct uml_svm_activation_context context;
	struct task_struct *task;
	unsigned long completed;

	context.mm = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, context.mm);
	init_completion(&context.started);
	init_completion(&context.done);
	context.result = -EINPROGRESS;
	mmap_write_lock(context.mm);
	task = kthread_run(uml_svm_activation_thread, &context,
			   "svm-activate-test");
	if (IS_ERR(task)) {
		mmap_write_unlock(context.mm);
		mmput(context.mm);
		KUNIT_FAIL(test, "activation thread creation failed");
		return;
	}
	completed = wait_for_completion_timeout(&context.started, HZ);
	KUNIT_EXPECT_NE(test, completed, 0UL);
	completed = wait_for_completion_timeout(&context.done,
						msecs_to_jiffies(20));
	KUNIT_EXPECT_EQ(test, completed, 0UL);
	mmap_write_unlock(context.mm);
	completed = wait_for_completion_timeout(&context.done, HZ);
	KUNIT_EXPECT_NE(test, completed, 0UL);
	kthread_stop(task);
	KUNIT_EXPECT_EQ(test, context.result, 0);
	uml_svm_table_activate(NULL);
	mmput(context.mm);
}

static void uml_svm_usercopy_test(struct kunit *test)
{
	const unsigned char source[4] = { 0x12, 0x34, 0x56, 0x78 };
	const unsigned char zeroes[4] = {};
	static const char text[4] = "abc";
	unsigned char destination[4];
	char string[4];
	struct mm_struct *mm;
	unsigned long phys, va;
	u32 value;
	int ret;

	if (current->mm) {
		kunit_skip(test, "test requires a kernel thread without an mm");
		return;
	}
	mm = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, mm);
	kthread_use_mm(mm);
	mm->svm_abi_era = 2;
	value = U32_MAX;
	KUNIT_EXPECT_EQ(test, get_user(value, (u32 __user *)0x211b), -EFAULT);
	KUNIT_EXPECT_EQ(test, value, 0U);
	KUNIT_EXPECT_EQ(test, put_user(U32_MAX, (u32 __user *)0x211b), -EFAULT);
	KUNIT_EXPECT_EQ(test, clear_user((void __user *)0x211b, sizeof(value)),
			(unsigned long)sizeof(value));
	memset(destination, 0xff, sizeof(destination));
	KUNIT_EXPECT_EQ(test, copy_from_user(destination,
		(const void __user *)0x211b, sizeof(destination)),
		(unsigned long)sizeof(destination));
	KUNIT_EXPECT_MEMEQ(test, destination, zeroes, sizeof(destination));
	KUNIT_EXPECT_EQ(test, strncpy_from_user(string,
		(const char __user *)0x211b, sizeof(string)), -EFAULT);
	mm->svm_runtime_ready = true;
	va = vm_mmap(NULL, 0, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(va)) {
		KUNIT_FAIL(test, "usercopy mapping allocation failed");
		goto out;
	}
	ret = svm_pagetable_lookup(uml_svm_pagetable(mm), va, &phys);
	if (ret) {
		KUNIT_FAIL(test, "usercopy VA assignment failed");
		goto out;
	}
	KUNIT_EXPECT_EQ(test, copy_to_user((void __user *)(va + PAGE_SIZE - 2),
					   source, sizeof(source)), 0UL);
	KUNIT_EXPECT_EQ(test, copy_from_user(destination,
		(const void __user *)(va + PAGE_SIZE - 2), sizeof(destination)), 0UL);
	KUNIT_EXPECT_MEMEQ(test, destination, source, sizeof(source));
	KUNIT_EXPECT_EQ(test, copy_to_user((void __user *)(va + PAGE_SIZE - 2),
					   text, sizeof(text)), 0UL);
	KUNIT_EXPECT_EQ(test, strnlen_user(
		(const char __user *)(va + PAGE_SIZE - 2), sizeof(text)), 4L);
	KUNIT_EXPECT_EQ(test, strncpy_from_user(string,
		(const char __user *)(va + PAGE_SIZE - 2), sizeof(string)), 3L);
	KUNIT_EXPECT_MEMEQ(test, string, text, sizeof(text));
	KUNIT_EXPECT_EQ(test, put_user(0xaabbccddU, (u32 __user *)va), 0);
	KUNIT_EXPECT_EQ(test, get_user(value, (u32 __user *)va), 0);
	KUNIT_EXPECT_EQ(test, value, 0xaabbccddU);
	KUNIT_EXPECT_EQ(test, clear_user((void __user *)va, sizeof(value)), 0UL);
	KUNIT_EXPECT_EQ(test, get_user(value, (u32 __user *)va), 0);
	KUNIT_EXPECT_EQ(test, value, 0U);
	/* Native copies must report the exact residual across a host fault. */
	ret = os_protect_memory((void *)(phys + PAGE_SIZE), PAGE_SIZE, 0, 0, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret) {
		const unsigned char partial[4] = { 'a', 'b', 0xa5, 0xa5 };

		memset(destination, 0xa5, sizeof(destination));
		KUNIT_EXPECT_EQ(test, raw_copy_from_user(destination,
			(const void __user *)(phys + PAGE_SIZE - 2),
			sizeof(destination)), 2UL);
		KUNIT_EXPECT_MEMEQ(test, destination, partial, sizeof(partial));
		value = U32_MAX;
		KUNIT_EXPECT_EQ(test, get_user(value,
			(u32 __user *)(phys + PAGE_SIZE - 2)), -EFAULT);
		KUNIT_EXPECT_EQ(test, value, 0U);
		KUNIT_EXPECT_EQ(test, raw_copy_to_user(
			(void __user *)(phys + PAGE_SIZE - 2), source,
			sizeof(source)), 2UL);
		KUNIT_EXPECT_EQ(test, clear_user(
			(void __user *)(phys + PAGE_SIZE - 2), sizeof(value)), 2UL);
		KUNIT_EXPECT_EQ(test, *(u16 *)(phys + PAGE_SIZE - 2), (u16)0);
		KUNIT_EXPECT_EQ(test, os_protect_memory((void *)(phys + PAGE_SIZE),
						PAGE_SIZE, 1, 1, 1), 0);
		memcpy((void *)(phys + PAGE_SIZE - 2), text, sizeof(text));
	}
	ret = vm_munmap(va + PAGE_SIZE, PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, ret, 0);
	memset(destination, 0xff, sizeof(destination));
	KUNIT_EXPECT_EQ(test, copy_from_user(destination,
		(const void __user *)(va + PAGE_SIZE - 2), sizeof(destination)),
		(unsigned long)sizeof(destination));
	KUNIT_EXPECT_MEMEQ(test, destination, zeroes, sizeof(destination));
	value = U32_MAX;
	KUNIT_EXPECT_EQ(test, get_user(value,
		(u32 __user *)(va + PAGE_SIZE - 2)), -EFAULT);
	KUNIT_EXPECT_EQ(test, value, 0U);
	KUNIT_EXPECT_EQ(test, put_user(U32_MAX,
		(u32 __user *)(va + PAGE_SIZE - 2)), -EFAULT);
	KUNIT_EXPECT_EQ(test, *(u16 *)(phys + PAGE_SIZE - 2), (u16)0x6261);
	KUNIT_EXPECT_EQ(test, strnlen_user(
		(const char __user *)(va + PAGE_SIZE - 2), sizeof(text)), 0L);
out:
	kthread_unuse_mm(mm);
	mmput(mm);
}

static void uml_svm_vma_backing_test(struct kunit *test)
{
	struct mm_struct *mm;
	struct vm_area_struct *vma;
	struct page *page = NULL;
	unsigned long va, backing, replacement;
	u32 value = 0x1234abcd, copied = 0;
	long ret;

	if (current->mm) {
		kunit_skip(test, "test requires a kernel thread without an mm");
		return;
	}
	mm = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, mm);
	kthread_use_mm(mm);
	mm->svm_abi_era = 2;
	mm->svm_runtime_ready = true;
	va = vm_mmap(NULL, 0, 4 * PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (IS_ERR_VALUE(va)) {
		KUNIT_FAIL(test, "virtual VMA allocation failed");
		goto out;
	}
	ret = svm_pagetable_lookup(uml_svm_pagetable(mm), va, &backing);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	if (ret)
		goto out;
	KUNIT_EXPECT_NE(test, va, backing);
	{
		unsigned long total_vm = mm->total_vm;
		int map_count = mm->map_count;
		long allocated = atomic_long_read(&mmap_pages_allocated);

		ret = vm_mmap(NULL, va, PAGE_SIZE, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, 0);
		KUNIT_EXPECT_EQ(test, ret, (long)-EEXIST);
		KUNIT_EXPECT_EQ(test, mm->total_vm, total_vm);
		KUNIT_EXPECT_EQ(test, mm->map_count, map_count);
		KUNIT_EXPECT_EQ(test, atomic_long_read(&mmap_pages_allocated), allocated);
	}
	mmap_read_lock(mm);
	vma = find_vma(mm, va);
	KUNIT_EXPECT_NOT_NULL(test, vma);
	if (vma) {
		KUNIT_EXPECT_EQ(test, vma->vm_start, va);
		KUNIT_EXPECT_EQ(test, vma->vm_end, va + 4 * PAGE_SIZE);
		KUNIT_EXPECT_EQ(test, vma->vm_region->vm_start, backing);
	}
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, access_remote_vm(mm, va + 3 * PAGE_SIZE,
					      &value, sizeof(value), FOLL_WRITE),
			(int)sizeof(value));
	KUNIT_EXPECT_EQ(test, *(u32 *)(backing + 3 * PAGE_SIZE), value);
	mmap_read_lock(mm);
	ret = get_user_pages(va + 3 * PAGE_SIZE, 1, FOLL_WRITE, &page);
	KUNIT_EXPECT_EQ(test, ret, 1L);
	if (ret == 1) {
		KUNIT_EXPECT_PTR_EQ(test, page, virt_to_page(backing + 3 * PAGE_SIZE));
		put_page(page);
	}
	mmap_read_unlock(mm);
	/* Front removal then an interior split must retain backing offsets. */
	KUNIT_EXPECT_EQ(test, vm_munmap(va, PAGE_SIZE), 0);
	KUNIT_EXPECT_EQ(test, vm_munmap(va + 2 * PAGE_SIZE, PAGE_SIZE), 0);
	mmap_read_lock(mm);
	vma = find_vma(mm, va + 3 * PAGE_SIZE);
	KUNIT_EXPECT_NOT_NULL(test, vma);
	if (vma) {
		KUNIT_EXPECT_EQ(test, vma->vm_start, va + 3 * PAGE_SIZE);
		KUNIT_EXPECT_EQ(test, nommu_vma_backing(vma, vma->vm_start),
				backing + 3 * PAGE_SIZE);
		KUNIT_EXPECT_EQ(test, vma->vm_region->vm_start, backing + 3 * PAGE_SIZE);
	}
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, access_remote_vm(mm, va + 3 * PAGE_SIZE,
					      &copied, sizeof(copied), 0),
			(int)sizeof(copied));
	KUNIT_EXPECT_EQ(test, copied, value);
	replacement = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE | MAP_ANONYMOUS, 0);
	KUNIT_EXPECT_EQ(test, replacement, va);
out:
	kthread_unuse_mm(mm);
	mmput(mm);
}

static void uml_svm_vma_accounting_test(struct kunit *test)
{
	struct mm_struct *mm;
	unsigned long address, ready;
	long ret;

	if (current->mm) {
		kunit_skip(test, "test requires a kernel thread without an mm");
		return;
	}
	for (ready = 0; ready < 2; ready++) {
		mm = mm_alloc();
		KUNIT_ASSERT_NOT_NULL(test, mm);
		kthread_use_mm(mm);
		mm->svm_abi_era = 2;
		mm->svm_runtime_ready = ready;
		address = vm_mmap(NULL, 0, 4 * PAGE_SIZE, PROT_READ | PROT_WRITE,
				  MAP_PRIVATE | MAP_ANONYMOUS, 0);
		KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(address));
		if (IS_ERR_VALUE(address))
			goto out;
		KUNIT_EXPECT_EQ(test, mm->total_vm, 4UL);
		ret = sys_mremap(address, 4 * PAGE_SIZE, 2 * PAGE_SIZE, 0, 0);
		KUNIT_EXPECT_EQ(test, ret, (long)address);
		KUNIT_EXPECT_EQ(test, mm->total_vm, 2UL);
		ret = sys_mremap(address, 2 * PAGE_SIZE, 4 * PAGE_SIZE, 0, 0);
		KUNIT_EXPECT_EQ(test, ret, (long)address);
		KUNIT_EXPECT_EQ(test, mm->total_vm, 4UL);
		if (ready) {
			struct vm_area_struct *vma;
			struct page *pinned = NULL;
			unsigned long old_backing, new_backing;

			mmap_read_lock(mm);
			vma = find_vma(mm, address);
			old_backing = nommu_vma_backing(vma, address);
			*(u32 *)old_backing = 0x1234abcd;
			mmap_read_unlock(mm);
			mmap_read_lock(mm);
			ret = get_user_pages(address, 1, FOLL_WRITE, &pinned);
			mmap_read_unlock(mm);
			KUNIT_EXPECT_EQ(test, ret, 1L);
			ret = sys_mremap(address, 4 * PAGE_SIZE, 6 * PAGE_SIZE, 0, 0);
			KUNIT_EXPECT_EQ(test, ret, (long)address);
			KUNIT_EXPECT_EQ(test, mm->total_vm, 6UL);
			mmap_read_lock(mm);
			vma = find_vma(mm, address);
			new_backing = nommu_vma_backing(vma, address);
			KUNIT_EXPECT_NE(test, new_backing, old_backing);
			KUNIT_EXPECT_EQ(test, *(u32 *)new_backing, 0x1234abcdU);
			if (pinned) {
				KUNIT_EXPECT_EQ(test, *(u32 *)page_address(pinned), 0x1234abcdU);
				put_page(pinned);
			}
			mmap_read_unlock(mm);
			ret = sys_mremap(address, 6 * PAGE_SIZE, 4 * PAGE_SIZE, 0, 0);
			KUNIT_EXPECT_EQ(test, ret, (long)address);
			KUNIT_EXPECT_EQ(test, mm->total_vm, 4UL);
			{
				unsigned long neighbor, moved;

				neighbor = vm_mmap(NULL, address + 4 * PAGE_SIZE, PAGE_SIZE,
						   PROT_READ | PROT_WRITE,
						   MAP_PRIVATE | MAP_ANONYMOUS |
						   MAP_FIXED_NOREPLACE, 0);
				KUNIT_EXPECT_EQ(test, neighbor, address + 4 * PAGE_SIZE);
				if (IS_ERR_VALUE(neighbor))
					goto out;
				ret = sys_mremap(address, 4 * PAGE_SIZE, 5 * PAGE_SIZE,
						 MREMAP_MAYMOVE, 0);
				KUNIT_EXPECT_GE(test, ret, 0L);
				if (ret < 0)
					goto out;
				moved = ret;
				KUNIT_EXPECT_NE(test, moved, address);
				KUNIT_EXPECT_EQ(test, mm->total_vm, 6UL);
				KUNIT_EXPECT_EQ(test, mm->map_count, 2);
				mmap_read_lock(mm);
				vma = find_vma_intersection(mm, address, address + 4 * PAGE_SIZE);
				KUNIT_EXPECT_PTR_EQ(test, vma, NULL);
				vma = find_vma(mm, moved);
				KUNIT_EXPECT_EQ(test, nommu_vma_backing(vma, moved), new_backing);
				mmap_read_unlock(mm);
				ret = sys_mremap(moved, 5 * PAGE_SIZE, 4 * PAGE_SIZE,
						 MREMAP_MAYMOVE | MREMAP_FIXED, address);
				KUNIT_EXPECT_EQ(test, ret, (long)address);
				if (ret != (long)address)
					goto out;
				KUNIT_EXPECT_EQ(test, mm->total_vm, 5UL);
				KUNIT_EXPECT_EQ(test, mm->map_count, 2);
				KUNIT_EXPECT_EQ(test, vm_munmap(neighbor, PAGE_SIZE), 0);
				KUNIT_EXPECT_EQ(test, mm->total_vm, 4UL);
			}
		}
		ret = sys_mremap(address, 4 * PAGE_SIZE, ULONG_MAX, 0, 0);
		KUNIT_EXPECT_EQ(test, ret, (long)-EINVAL);
		KUNIT_EXPECT_EQ(test, mm->total_vm, 4UL);
		KUNIT_EXPECT_EQ(test, vm_munmap(address, PAGE_SIZE), 0);
		KUNIT_EXPECT_EQ(test, mm->total_vm, 3UL);
		KUNIT_EXPECT_EQ(test, vm_munmap(address + 2 * PAGE_SIZE, PAGE_SIZE), 0);
		KUNIT_EXPECT_EQ(test, mm->total_vm, 2UL);
		KUNIT_EXPECT_EQ(test, vm_munmap(address + PAGE_SIZE, PAGE_SIZE), 0);
		KUNIT_EXPECT_EQ(test, vm_munmap(address + 3 * PAGE_SIZE, PAGE_SIZE), 0);
		KUNIT_EXPECT_EQ(test, mm->total_vm, 0UL);
out:
		kthread_unuse_mm(mm);
		mmput(mm);
	}
}

static void uml_svm_remote_private_test(struct kunit *test)
{
	struct mm_struct *mm;
	struct file *file;
	unsigned long first, second, shared;
	u32 initial = 0x12345678, replacement = 0xaabbccdd, value = 0;
	u32 shared_value = 0x11223344;
	loff_t pos = 0;
	long ret;

	if (current->mm) {
		kunit_skip(test, "test requires a kernel thread without an mm");
		return;
	}
	file = shmem_kernel_file_setup("svm-remote-private", PAGE_SIZE,
				       EMPTY_VMA_FLAGS);
	KUNIT_ASSERT_FALSE(test, IS_ERR(file));
	ret = kernel_write(file, &initial, sizeof(initial), &pos);
	KUNIT_EXPECT_EQ(test, ret, (long)sizeof(initial));
	if (ret != sizeof(initial))
		goto out_file;
	mm = mm_alloc();
	if (!mm) {
		KUNIT_FAIL(test, "mm allocation failed");
		goto out_file;
	}
	kthread_use_mm(mm);
	mm->svm_runtime_ready = true;
	first = vm_mmap(file, 0, PAGE_SIZE, PROT_READ, MAP_PRIVATE, 0);
	second = vm_mmap(file, 0, PAGE_SIZE, PROT_READ, MAP_PRIVATE, 0);
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(first));
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(second));
	if (IS_ERR_VALUE(first) || IS_ERR_VALUE(second))
		goto out_mm;
	KUNIT_EXPECT_EQ(test, access_remote_vm(mm, first, &replacement,
					       sizeof(replacement), FOLL_WRITE | FOLL_FORCE),
			(int)sizeof(replacement));
	KUNIT_EXPECT_EQ(test, access_remote_vm(mm, first, &value, sizeof(value), 0),
			(int)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, replacement);
	KUNIT_EXPECT_EQ(test, access_remote_vm(mm, second, &value, sizeof(value), 0),
			(int)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, initial);
	pos = 0;
	KUNIT_EXPECT_EQ(test, kernel_read(file, &value, sizeof(value), &pos),
			(ssize_t)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, initial);
	KUNIT_EXPECT_EQ(test, vm_munmap(second, PAGE_SIZE), 0);
	second = vm_mmap(file, 0, PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, 0);
	shared = vm_mmap(file, 0, PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, 0);
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(second));
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(shared));
	if (IS_ERR_VALUE(second) || IS_ERR_VALUE(shared))
		goto out_mm;
	KUNIT_EXPECT_EQ(test, access_remote_vm(mm, second, &shared_value,
					       sizeof(shared_value), FOLL_WRITE),
			(int)sizeof(shared_value));
	KUNIT_EXPECT_EQ(test, access_remote_vm(mm, shared, &value, sizeof(value), 0),
			(int)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, shared_value);
	pos = 0;
	KUNIT_EXPECT_EQ(test, kernel_read(file, &value, sizeof(value), &pos),
			(ssize_t)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, shared_value);
	KUNIT_EXPECT_EQ(test, access_remote_vm(mm, first, &value, sizeof(value), 0),
			(int)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, replacement);
out_mm:
	kthread_unuse_mm(mm);
	mmput(mm);
out_file:
	fput(file);
}

static void uml_svm_gup_private_test(struct kunit *test)
{
	struct mm_struct *mm;
	struct file *file;
	struct page *page = NULL;
	unsigned long first, second, shared, original_backing, copied_backing;
	u32 initial = 0x12345678, replacement = 0xaabbccdd, value = 0;
	u32 pinned_value = 0x11223344;
	loff_t pos = PAGE_SIZE;
	long ret;

	if (current->mm) {
		kunit_skip(test, "test requires a kernel thread without an mm");
		return;
	}
	file = shmem_kernel_file_setup("svm-gup-private", 2 * PAGE_SIZE,
				       EMPTY_VMA_FLAGS);
	KUNIT_ASSERT_FALSE(test, IS_ERR(file));
	ret = kernel_write(file, &initial, sizeof(initial), &pos);
	KUNIT_EXPECT_EQ(test, ret, (long)sizeof(initial));
	if (ret != sizeof(initial))
		goto out_file;
	mm = mm_alloc();
	if (!mm) {
		KUNIT_FAIL(test, "mm allocation failed");
		goto out_file;
	}
	kthread_use_mm(mm);
	mm->svm_runtime_ready = true;
	first = vm_mmap(file, 0, PAGE_SIZE, PROT_READ, MAP_PRIVATE, PAGE_SIZE);
	second = vm_mmap(file, 0, PAGE_SIZE, PROT_READ, MAP_PRIVATE, PAGE_SIZE);
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(first));
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(second));
	if (IS_ERR_VALUE(first) || IS_ERR_VALUE(second))
		goto out_mm;
	mmap_read_lock(mm);
	ret = svm_pagetable_lookup(mm->svm_pagetable, first, &original_backing);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	if (ret) {
		mmap_read_unlock(mm);
		goto out_mm;
	}
	/* NOWAIT must neither wait for a competing region writer nor expose it. */
	down_write(&nommu_region_sem);
	ret = get_user_pages(first, 1, FOLL_WRITE | FOLL_FORCE | FOLL_NOWAIT, &page);
	up_write(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, ret, (long)-EAGAIN);
	KUNIT_EXPECT_PTR_EQ(test, page, NULL);
	ret = get_user_pages(first, 1, 0, &page);
	KUNIT_EXPECT_EQ(test, ret, 1L);
	if (ret == 1) {
		KUNIT_EXPECT_PTR_EQ(test, page_address(page), (void *)original_backing);
		put_page(page);
	}
	ret = get_user_pages(first, 1, FOLL_WRITE | FOLL_FORCE, &page);
	KUNIT_EXPECT_EQ(test, ret, 1L);
	if (ret == 1) {
		KUNIT_EXPECT_EQ(test, *(u32 *)page_address(page), initial);
		*(u32 *)page_address(page) = replacement;
		put_page(page);
	}
	ret = svm_pagetable_lookup(mm->svm_pagetable, first, &copied_backing);
	KUNIT_EXPECT_EQ(test, ret, 0L);
	KUNIT_EXPECT_NE(test, copied_backing, original_backing);
	page = NULL;
	/* Forced GUP must not turn the user VMA writable. */
	KUNIT_EXPECT_EQ(test, get_user_pages(first, 1, FOLL_WRITE, &page), (long)-EFAULT);
	KUNIT_EXPECT_PTR_EQ(test, page, NULL);
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, access_remote_vm(mm, first, &value, sizeof(value), 0),
			(int)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, replacement);
	KUNIT_EXPECT_EQ(test, access_remote_vm(mm, second, &value, sizeof(value), 0),
			(int)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, initial);
	pos = PAGE_SIZE;
	KUNIT_EXPECT_EQ(test, kernel_read(file, &value, sizeof(value), &pos),
			(ssize_t)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, initial);
	mmap_read_lock(mm);
	ret = pin_user_pages(second, 1, FOLL_WRITE | FOLL_FORCE, &page);
	KUNIT_EXPECT_EQ(test, ret, 1L);
	if (ret == 1) {
		KUNIT_EXPECT_EQ(test, *(u32 *)page_address(page), initial);
		*(u32 *)page_address(page) = pinned_value;
		unpin_user_page(page);
	}
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, access_remote_vm(mm, first, &value, sizeof(value), 0),
			(int)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, replacement);
	KUNIT_EXPECT_EQ(test, access_remote_vm(mm, second, &value, sizeof(value), 0),
			(int)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, pinned_value);
	pos = PAGE_SIZE;
	KUNIT_EXPECT_EQ(test, kernel_read(file, &value, sizeof(value), &pos),
			(ssize_t)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, initial);
	shared = vm_mmap(file, 0, PAGE_SIZE, PROT_READ, MAP_SHARED, PAGE_SIZE);
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(shared));
	if (IS_ERR_VALUE(shared))
		goto out_mm;
	mmap_read_lock(mm);
	page = NULL;
	KUNIT_EXPECT_EQ(test, get_user_pages(shared, 1, FOLL_WRITE | FOLL_FORCE, &page),
			(long)-EFAULT);
	KUNIT_EXPECT_PTR_EQ(test, page, NULL);
	mmap_read_unlock(mm);
	KUNIT_EXPECT_EQ(test, access_remote_vm(mm, shared, &replacement,
					       sizeof(replacement), FOLL_WRITE | FOLL_FORCE), 0);
	KUNIT_EXPECT_EQ(test, sys_mprotect(shared, PAGE_SIZE, PROT_READ | PROT_WRITE), 0);
	mmap_read_lock(mm);
	ret = pin_user_pages(shared, 1, FOLL_WRITE, &page);
	KUNIT_EXPECT_EQ(test, ret, 1L);
	if (ret == 1) {
		*(u32 *)page_address(page) = replacement;
		unpin_user_page(page);
	}
	mmap_read_unlock(mm);
	pos = PAGE_SIZE;
	KUNIT_EXPECT_EQ(test, kernel_read(file, &value, sizeof(value), &pos),
			(ssize_t)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, replacement);
out_mm:
	kthread_unuse_mm(mm);
	mmput(mm);
out_file:
	fput(file);
}

static void uml_svm_expect_cow_stats(struct kunit *test,
				     const struct svm_cow_stats *base,
				     u64 regions, u64 bytes)
{
	struct svm_cow_stats stats;

	svm_cow_stats_read(&stats);
	KUNIT_EXPECT_EQ(test, stats.regions_now, base->regions_now + regions);
	KUNIT_EXPECT_EQ(test, stats.bytes_now, base->bytes_now + bytes);
	KUNIT_EXPECT_GE(test, stats.regions_hw, stats.regions_now);
	KUNIT_EXPECT_GE(test, stats.bytes_hw, stats.bytes_now);
}

static void uml_svm_cow_split(struct kunit *test, bool unmap)
{
	const u32 initial[] = { 0x1234abcd, 0x5678ef01, 0x90abcdef };
	struct mm_struct *parent, *child;
	struct svm_cow_stats baseline;
	struct vm_area_struct *vma;
	struct vm_region *region;
	unsigned long va, backing, start, end, top, pgoff;
	u32 replacement = 0xaabbccdd, value;
	long allocated, mapped;
	int ret, i;

	svm_cow_stats_read(&baseline);
	allocated = atomic_long_read(&mmap_pages_allocated);
	parent = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, parent);
	child = mm_alloc();
	if (!child) {
		KUNIT_FAIL(test, "child mm allocation failed");
		goto out_parent;
	}
	parent->svm_runtime_ready = true;
	child->svm_runtime_ready = true;
	kthread_use_mm(parent);
	va = vm_mmap(NULL, 0, 3 * PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(parent);
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(va));
	if (IS_ERR_VALUE(va))
		goto out;
	mmap_read_lock(parent);
	vma = find_vma(parent, va);
	region = vma->vm_region;
	start = region->vm_start;
	end = region->vm_end;
	top = region->vm_top;
	pgoff = region->vm_pgoff;
	mmap_read_unlock(parent);
	for (i = 0; i < ARRAY_SIZE(initial); i++) {
		ret = svm_pagetable_lookup(parent->svm_pagetable,
					   va + i * PAGE_SIZE, &backing);
		KUNIT_EXPECT_EQ(test, ret, 0);
		if (ret)
			goto out;
		*(u32 *)backing = initial[i];
	}
	mapped = atomic_long_read(&mmap_pages_allocated);
	ret = dup_mmap(child, parent, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, atomic_long_read(&mmap_pages_allocated), mapped);
	uml_svm_expect_cow_stats(test, &baseline, 1, 3 * PAGE_SIZE);
	kthread_use_mm(parent);
	if (unmap)
		ret = vm_munmap(va + PAGE_SIZE, PAGE_SIZE);
	else
		ret = sys_mprotect(va + PAGE_SIZE, PAGE_SIZE, PROT_READ);
	kthread_unuse_mm(parent);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	/* Multiple same-mm split references still describe one cross-mm share. */
	uml_svm_expect_cow_stats(test, &baseline, 1, 3 * PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, parent->total_vm, unmap ? 2UL : 3UL);
	KUNIT_EXPECT_EQ(test, parent->map_count, unmap ? 2 : 3);
	KUNIT_EXPECT_EQ(test, child->total_vm, 3UL);
	KUNIT_EXPECT_EQ(test, child->map_count, 1);
	mmap_read_lock(parent);
	down_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, region->vm_start, start);
	KUNIT_EXPECT_EQ(test, region->vm_end, end);
	KUNIT_EXPECT_EQ(test, region->vm_top, top);
	KUNIT_EXPECT_EQ(test, region->vm_pgoff, pgoff);
	KUNIT_EXPECT_EQ(test, region->vm_usage, unmap ? 3 : 4);
	for (i = 0; i < ARRAY_SIZE(initial); i++) {
		vma = find_vma(parent, va + i * PAGE_SIZE);
		if (unmap && i == 1) {
			KUNIT_EXPECT_PTR_EQ(test, vma, NULL);
			continue;
		}
		KUNIT_EXPECT_NOT_NULL(test, vma);
		if (vma)
			KUNIT_EXPECT_PTR_EQ(test, vma->vm_region, region);
	}
	up_read(&nommu_region_sem);
	mmap_read_unlock(parent);
	mmap_read_lock(child);
	vma = find_vma(child, va);
	KUNIT_EXPECT_NOT_NULL(test, vma);
	if (vma)
		KUNIT_EXPECT_PTR_EQ(test, vma->vm_region, region);
	mmap_read_unlock(child);
	/* The sibling still owns every byte, including the parent's removed page. */
	for (i = 0; i < ARRAY_SIZE(initial); i++) {
		value = 0;
		ret = access_remote_vm(child, va + i * PAGE_SIZE,
				       &value, sizeof(value), 0);
		KUNIT_EXPECT_EQ(test, ret, (int)sizeof(value));
		KUNIT_EXPECT_EQ(test, value, initial[i]);
	}
	ret = access_remote_vm(child, va, &replacement, sizeof(replacement), FOLL_WRITE);
	uml_svm_expect_cow_stats(test, &baseline, 0, 0);
	KUNIT_EXPECT_EQ(test, ret, (int)sizeof(replacement));
	for (i = 0; i < ARRAY_SIZE(initial); i++) {
		value = 0;
		ret = access_remote_vm(child, va + i * PAGE_SIZE,
				       &value, sizeof(value), 0);
		KUNIT_EXPECT_EQ(test, ret, (int)sizeof(value));
		KUNIT_EXPECT_EQ(test, value, i ? initial[i] : replacement);
	}
	value = 0;
	ret = access_remote_vm(parent, va, &value, sizeof(value), 0);
	KUNIT_EXPECT_EQ(test, ret, (int)sizeof(value));
	KUNIT_EXPECT_EQ(test, value, initial[0]);
out:
	mmput(child);
out_parent:
	mmput(parent);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&mmap_pages_allocated), allocated);
	uml_svm_expect_cow_stats(test, &baseline, 0, 0);
}

static void uml_svm_cow_split_test(struct kunit *test)
{
	KUNIT_ASSERT_EQ(test, uml_svm_test_enable_region_cow(test), 0);

	if (current->mm) {
		kunit_skip(test, "test requires a kernel thread without an mm");
		return;
	}
	uml_svm_cow_split(test, false);
	uml_svm_cow_split(test, true);
}

static void uml_svm_fork_cow_test(struct kunit *test)
{
	struct mm_struct *parent, *child, *third;
	struct svm_cow_stats baseline;
	unsigned long va, moved, parent_backing, child_backing, third_backing, copied;
	unsigned long alias = UM_NOMMU_SVM_ALIAS_BASE;
	u32 replacement = 0xaabbccdd, value;
	long allocated, moved_result;
	int ret;

	KUNIT_ASSERT_EQ(test, uml_svm_test_enable_region_cow(test), 0);

	if (current->mm) {
		kunit_skip(test, "test requires a kernel thread without an mm");
		return;
	}
	svm_cow_stats_read(&baseline);
	parent = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, parent);
	child = mm_alloc();
	if (!child) {
		KUNIT_FAIL(test, "child mm allocation failed");
		goto out_parent;
	}
	third = mm_alloc();
	if (!third) {
		KUNIT_FAIL(test, "third mm allocation failed");
		goto out_child;
	}
	parent->svm_runtime_ready = true;
	child->svm_runtime_ready = true;
	third->svm_runtime_ready = true;
	kthread_use_mm(parent);
	va = vm_mmap(NULL, 0, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(parent);
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(va));
	if (IS_ERR_VALUE(va))
		goto out;
	ret = svm_pagetable_lookup(parent->svm_pagetable, va, &parent_backing);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	*(u32 *)parent_backing = 0x12345678;
	allocated = atomic_long_read(&mmap_pages_allocated);
	ret = dup_mmap(child, parent, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	ret = svm_pagetable_lookup(child->svm_pagetable, va, &child_backing);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, child_backing, parent_backing);
	uml_svm_expect_cow_stats(test, &baseline, 1, 2 * PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&mmap_pages_allocated), allocated);
	ret = dup_mmap(third, parent, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	ret = svm_pagetable_lookup(third->svm_pagetable, va, &third_backing);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, third_backing, parent_backing);
	uml_svm_expect_cow_stats(test, &baseline, 1, 2 * PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&mmap_pages_allocated), allocated);
	KUNIT_EXPECT_TRUE(test, svm_pagetable_cow(parent->svm_pagetable, va));
	kthread_use_mm(child);
	mmap_write_lock(child);
	KUNIT_EXPECT_EQ(test, raw_copy_to_user((void __user *)va, &replacement,
					       sizeof(replacement)), sizeof(replacement));
	mmap_write_unlock(child);
	pagefault_disable();
	KUNIT_EXPECT_EQ(test, raw_copy_to_user((void __user *)va, &replacement,
					       sizeof(replacement)), sizeof(replacement));
	KUNIT_EXPECT_EQ(test, __clear_user((void __user *)va, sizeof(value)), sizeof(value));
	pagefault_enable();
	KUNIT_EXPECT_EQ(test, *(u32 *)parent_backing, 0x12345678U);
	KUNIT_EXPECT_EQ(test, copy_to_user((void __user *)va, &replacement,
					   sizeof(replacement)), 0UL);
	ret = svm_pagetable_lookup(child->svm_pagetable, va, &copied);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret) {
		kthread_unuse_mm(child);
		goto out;
	}
	KUNIT_EXPECT_NE(test, copied, parent_backing);
	KUNIT_EXPECT_EQ(test, *(u32 *)copied, replacement);
	KUNIT_EXPECT_EQ(test, *(u32 *)parent_backing, 0x12345678U);
	KUNIT_EXPECT_FALSE(test, svm_pagetable_cow(child->svm_pagetable, va));
	kthread_unuse_mm(child);
	uml_svm_expect_cow_stats(test, &baseline, 1, 2 * PAGE_SIZE);
	/* Moving retained backing must preserve its private COW protection. */
	moved = va + 8 * PAGE_SIZE;
	kthread_use_mm(parent);
	moved_result = sys_mremap(va, 2 * PAGE_SIZE, 2 * PAGE_SIZE,
				  MREMAP_MAYMOVE | MREMAP_FIXED, moved);
	kthread_unuse_mm(parent);
	KUNIT_EXPECT_EQ(test, moved_result, (long)moved);
	if (moved_result != moved)
		goto out;
	alias = moved + SVM_PT_SPAN;
	KUNIT_EXPECT_TRUE(test, svm_pagetable_cow(parent->svm_pagetable, moved));
	uml_svm_expect_cow_stats(test, &baseline, 1, 2 * PAGE_SIZE);
	ret = uml_svm_table_activate(parent);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(unsigned long *)(UM_NOMMU_SVM_TABLE_START +
			 PAGE_SIZE + 8 * sizeof(unsigned long))), alias | SVM_PT_VALID);
	KUNIT_EXPECT_EQ(test, copy_to_kernel_nofault((void *)alias, &replacement,
						     sizeof(replacement)), (long)-EFAULT);
	KUNIT_EXPECT_EQ(test, uml_svm_cow_fault(parent, alias), 1);
	uml_svm_expect_cow_stats(test, &baseline, 0, 0);
	ret = svm_pagetable_lookup(parent->svm_pagetable, moved, &copied);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_NE(test, copied, third_backing);
	KUNIT_EXPECT_EQ(test, copy_to_kernel_nofault((void *)alias, &replacement,
						     sizeof(replacement)), 0L);
	KUNIT_EXPECT_EQ(test, *(u32 *)copied, replacement);
	KUNIT_EXPECT_EQ(test, *(u32 *)third_backing, 0x12345678U);
	KUNIT_EXPECT_EQ(test, uml_svm_cow_fault(parent, alias), 0);
	/* The final sharer only restores write access, without allocating. */
	allocated = atomic_long_read(&mmap_pages_allocated);
	alias = va + SVM_PT_SPAN;
	KUNIT_EXPECT_EQ(test, uml_svm_table_activate(third), 0);
	KUNIT_EXPECT_EQ(test, uml_svm_cow_fault(third, alias), 1);
	ret = svm_pagetable_lookup(third->svm_pagetable, va, &copied);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, copied, third_backing);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&mmap_pages_allocated), allocated);
	kthread_use_mm(third);
	KUNIT_EXPECT_EQ(test, clear_user((void __user *)va, sizeof(value)), 0UL);
	KUNIT_EXPECT_EQ(test, get_user(value, (u32 __user *)va), 0);
	KUNIT_EXPECT_EQ(test, value, 0U);
	kthread_unuse_mm(third);
out:
	uml_svm_table_activate(NULL);
	mmput(third);
out_child:
	mmput(child);
out_parent:
	mmput(parent);
	uml_svm_expect_cow_stats(test, &baseline, 0, 0);
}

static void uml_svm_cow_exclusions_test(struct kunit *test)
{
	struct mm_struct *parent, *child;
	struct svm_cow_stats baseline;
	struct vm_area_struct *vma;
	struct page *pin = NULL;
	unsigned long pinned, bootstrap, backing, target;
	int ret;

	if (current->mm) {
		kunit_skip(test, "test requires a kernel thread without an mm");
		return;
	}
	svm_cow_stats_read(&baseline);
	parent = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, parent);
	child = mm_alloc();
	if (!child) {
		KUNIT_FAIL(test, "child mm allocation failed");
		goto out_parent;
	}
	parent->svm_runtime_ready = true;
	child->svm_runtime_ready = true;
	kthread_use_mm(parent);
	pinned = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
			 MAP_PRIVATE | MAP_ANONYMOUS, 0);
	bootstrap = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
			    MAP_PRIVATE | MAP_ANONYMOUS, 0);
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(pinned));
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(bootstrap));
	if (IS_ERR_VALUE(pinned) || IS_ERR_VALUE(bootstrap)) {
		kthread_unuse_mm(parent);
		goto out;
	}
	mmap_write_lock(parent);
	vma = vma_lookup(parent, bootstrap);
	vm_flags_set(vma, VM_UML_SVM_NATIVE_ALIAS);
	mmap_write_unlock(parent);
	mmap_read_lock(parent);
	ret = pin_user_pages(pinned, 1, FOLL_WRITE, &pin);
	mmap_read_unlock(parent);
	kthread_unuse_mm(parent);
	KUNIT_EXPECT_EQ(test, ret, 1);
	if (ret != 1)
		goto out;
	*(u32 *)page_address(pin) = 0x12345678;
	ret = dup_mmap(child, parent, 0);
	uml_svm_expect_cow_stats(test, &baseline, 0, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	ret = svm_pagetable_lookup(child->svm_pagetable, pinned, &target);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_PTR_NE(test, (void *)target, page_address(pin));
	KUNIT_EXPECT_FALSE(test, svm_pagetable_cow(parent->svm_pagetable, pinned));
	*(u32 *)page_address(pin) = 0xaabbccdd;
	KUNIT_EXPECT_EQ(test, *(u32 *)target, 0x12345678U);
	ret = svm_pagetable_lookup(parent->svm_pagetable, bootstrap, &backing);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	ret = svm_pagetable_lookup(child->svm_pagetable, bootstrap, &target);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_NE(test, target, backing);
	KUNIT_EXPECT_FALSE(test, svm_pagetable_cow(parent->svm_pagetable, bootstrap));
out:
	if (pin)
		unpin_user_page(pin);
	mmput(child);
out_parent:
	mmput(parent);
	uml_svm_expect_cow_stats(test, &baseline, 0, 0);
}

static void uml_svm_cow_kernel_writers_test(struct kunit *test)
{
	struct mm_struct *parent, *child = NULL;
	unsigned long va, backing, copied, expected, replacement = 0xaabbccdd;
	int kind, ret;

	if (current->mm) {
		kunit_skip(test, "test requires a kernel thread without an mm");
		return;
	}
	parent = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, parent);
	parent->svm_runtime_ready = true;
	kthread_use_mm(parent);
	va = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(parent);
	KUNIT_EXPECT_FALSE(test, IS_ERR_VALUE(va));
	if (IS_ERR_VALUE(va))
		goto out;
	ret = svm_pagetable_lookup(parent->svm_pagetable, va, &backing);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	*(unsigned long *)backing = 0x12345678;
	for (kind = 0; kind < 3; kind++) {
		child = mm_alloc();
		KUNIT_EXPECT_NOT_NULL(test, child);
		if (!child)
			goto out;
		child->svm_runtime_ready = true;
		child->svm_abi_era = 2;
		ret = dup_mmap(child, parent, 0);
		KUNIT_EXPECT_EQ(test, ret, 0);
		if (ret)
			goto out;
		kthread_use_mm(child);
		if (kind == 0) {
			expected = replacement;
			ret = copy_to_user((void __user *)va, &replacement, sizeof(replacement));
		} else if (kind == 1) {
			expected = 0;
			ret = clear_user((void __user *)va, sizeof(replacement));
		} else {
			expected = svm_pagetable_user_root(child->svm_pagetable);
			ret = arch_svm_prctl(PR_GET_SVM_L1_TABLE, va, 0, 0, 0);
		}
		kthread_unuse_mm(child);
		KUNIT_EXPECT_EQ(test, ret, 0);
		ret = svm_pagetable_lookup(child->svm_pagetable, va, &copied);
		KUNIT_EXPECT_EQ(test, ret, 0);
		if (ret)
			goto out;
		KUNIT_EXPECT_NE(test, copied, backing);
		KUNIT_EXPECT_EQ(test, *(unsigned long *)copied, expected);
		KUNIT_EXPECT_EQ(test, *(unsigned long *)backing, 0x12345678UL);
		mmput(child);
		child = NULL;
	}
out:
	if (child)
		mmput(child);
	mmput(parent);
}

/* Split before the first fork: private physical subregions charge once each. */
static void uml_svm_cow_presplit_stats_test(struct kunit *test)
{
	struct svm_cow_stats baseline;
	struct mm_struct *parent, *child;
	struct vm_area_struct *vma, *unpublished;
	unsigned long va;
	u32 replacement = 42;
	int ret;

	KUNIT_ASSERT_EQ(test, uml_svm_test_enable_region_cow(test), 0);

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	svm_cow_stats_read(&baseline);
	parent = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, parent);
	child = mm_alloc();
	if (!child) {
		KUNIT_FAIL(test, "child allocation failed");
		goto out_parent;
	}
	parent->svm_runtime_ready = true;
	child->svm_runtime_ready = true;
	kthread_use_mm(parent);
	va = vm_mmap(NULL, 0, 3 * PAGE_SIZE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, 0);
	if (!IS_ERR_VALUE(va))
		ret = sys_mprotect(va + PAGE_SIZE, PAGE_SIZE, PROT_READ);
	else
		ret = (long)va;
	kthread_unuse_mm(parent);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	uml_svm_expect_cow_stats(test, &baseline, 0, 0);
	mmap_write_lock(parent);
	vma = vma_lookup(parent, va);
	KUNIT_EXPECT_NOT_NULL(test, vma);
	if (!vma) {
		mmap_write_unlock(parent);
		goto out;
	}
	unpublished = vm_area_dup(vma);
	KUNIT_EXPECT_NOT_NULL(test, unpublished);
	if (unpublished) {
		KUNIT_EXPECT_TRUE(test, list_empty(&unpublished->svm_cow_link));
		vm_area_free(unpublished);
	}
	mmap_write_unlock(parent);
	ret = dup_mmap(child, parent, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	uml_svm_expect_cow_stats(test, &baseline, 2, 2 * PAGE_SIZE);
	kthread_use_mm(parent);
	ret = vm_munmap(va, PAGE_SIZE);
	kthread_unuse_mm(parent);
	KUNIT_EXPECT_EQ(test, ret, 0);
	uml_svm_expect_cow_stats(test, &baseline, 1, PAGE_SIZE);
	ret = access_remote_vm(child, va + 2 * PAGE_SIZE, &replacement,
			       sizeof(replacement), FOLL_WRITE);
	KUNIT_EXPECT_EQ(test, ret, (int)sizeof(replacement));
	uml_svm_expect_cow_stats(test, &baseline, 0, 0);
out:
	mmput(child);
out_parent:
	mmput(parent);
	uml_svm_expect_cow_stats(test, &baseline, 0, 0);
}

static const struct vm_operations_struct uml_svm_unsupported_cow_ops;

static void uml_svm_cow_rollback_stats_test(struct kunit *test)
{
	struct svm_cow_stats baseline, stats;
	struct mm_struct *parent, *child;
	struct vm_area_struct *vma;
	unsigned long first, second;
	int ret;

	KUNIT_ASSERT_EQ(test, uml_svm_test_enable_region_cow(test), 0);

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	svm_cow_stats_read(&baseline);
	parent = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, parent);
	child = mm_alloc();
	if (!child) {
		KUNIT_FAIL(test, "child allocation failed");
		goto out_parent;
	}
	parent->svm_runtime_ready = true;
	child->svm_runtime_ready = true;
	kthread_use_mm(parent);
	first = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
			MAP_PRIVATE | MAP_ANONYMOUS, 0);
	second = vm_mmap(NULL, 0, PAGE_SIZE, PROT_READ | PROT_WRITE,
			 MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(parent);
	if (IS_ERR_VALUE(first) || IS_ERR_VALUE(second)) {
		KUNIT_FAIL(test, "mapping allocation failed");
		goto out;
	}
	/* Refuse the higher VMA after the lower VMA has actually shared. */
	mmap_write_lock(parent);
	vma = vma_lookup(parent, max(first, second));
	KUNIT_EXPECT_NOT_NULL(test, vma);
	if (!vma) {
		mmap_write_unlock(parent);
		goto out;
	}
	vma->vm_ops = &uml_svm_unsupported_cow_ops;
	mmap_write_unlock(parent);
	KUNIT_ASSERT_EQ(test, svm_cow_stats_checkpoint(0, 0, 0, 0), 0);
	ret = dup_mmap(child, parent, 0);
	KUNIT_EXPECT_EQ(test, ret, -EINVAL);
	KUNIT_EXPECT_EQ(test, child->map_count, 1);
	uml_svm_expect_cow_stats(test, &baseline, 1, PAGE_SIZE);
	/* Failed fork retains its unpublished MM until the real unwind releases it. */
	mmput(child);
	child = NULL;
	uml_svm_expect_cow_stats(test, &baseline, 0, 0);
	svm_cow_stats_read(&stats);
	KUNIT_EXPECT_EQ(test, stats.regions_hw, baseline.regions_now + 1);
	KUNIT_EXPECT_EQ(test, stats.bytes_hw, baseline.bytes_now + PAGE_SIZE);
out:
	if (child)
		mmput(child);
out_parent:
	mmput(parent);
	uml_svm_expect_cow_stats(test, &baseline, 0, 0);
}

static void uml_svm_cow_checkpoint_stats_test(struct kunit *test)
{
	struct svm_cow_stats baseline, stats, before;
	struct mm_struct *parent, *child;
	unsigned long first, second;
	u32 replacement = 42;
	int ret;

	KUNIT_ASSERT_EQ(test, uml_svm_test_enable_region_cow(test), 0);

	if (current->mm) {
		kunit_skip(test, "requires a kernel thread without an mm");
		return;
	}
	svm_cow_stats_read(&baseline);
	parent = mm_alloc();
	KUNIT_ASSERT_NOT_NULL(test, parent);
	child = mm_alloc();
	if (!child) {
		KUNIT_FAIL(test, "child allocation failed");
		goto out_parent;
	}
	parent->svm_runtime_ready = true;
	parent->svm_abi_era = 2;
	child->svm_runtime_ready = true;
	kthread_use_mm(parent);
	first = vm_mmap(NULL, 0, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE,
			MAP_PRIVATE | MAP_ANONYMOUS, 0);
	second = vm_mmap(NULL, 0, 3 * PAGE_SIZE, PROT_READ | PROT_WRITE,
			 MAP_PRIVATE | MAP_ANONYMOUS, 0);
	kthread_unuse_mm(parent);
	if (IS_ERR_VALUE(first) || IS_ERR_VALUE(second)) {
		KUNIT_FAIL(test, "mapping allocation failed");
		goto out;
	}
	ret = dup_mmap(child, parent, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	uml_svm_expect_cow_stats(test, &baseline, 2, 5 * PAGE_SIZE);
	kthread_use_mm(parent);
	ret = arch_svm_prctl(PR_SVM_COW_STATS_CHECKPOINT, 0, 0, 0, 0);
	kthread_unuse_mm(parent);
	KUNIT_EXPECT_EQ(test, ret, 0);
	svm_cow_stats_read(&stats);
	KUNIT_EXPECT_EQ(test, stats.regions_hw, stats.regions_now);
	KUNIT_EXPECT_EQ(test, stats.bytes_hw, stats.bytes_now);
	ret = access_remote_vm(child, first, &replacement, sizeof(replacement), FOLL_WRITE);
	KUNIT_EXPECT_EQ(test, ret, (int)sizeof(replacement));
	uml_svm_expect_cow_stats(test, &baseline, 1, 3 * PAGE_SIZE);
	svm_cow_stats_read(&before);
	kthread_use_mm(parent);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_COW_STATS_CHECKPOINT, 1, 0, 0, 0), -EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_COW_STATS_CHECKPOINT, 0, 1, 0, 0), -EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_COW_STATS_CHECKPOINT, 0, 0, 1, 0), -EINVAL);
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_COW_STATS_CHECKPOINT, 0, 0, 0, 1), -EINVAL);
	parent->svm_abi_era = 0;
	KUNIT_EXPECT_EQ(test, arch_svm_prctl(PR_SVM_COW_STATS_CHECKPOINT, 0, 0, 0, 0), -EINVAL);
	parent->svm_abi_era = 2;
	kthread_unuse_mm(parent);
	svm_cow_stats_read(&stats);
	KUNIT_EXPECT_MEMEQ(test, &stats, &before, sizeof(stats));
	kthread_use_mm(parent);
	ret = arch_svm_prctl(PR_SVM_COW_STATS_CHECKPOINT, 0, 0, 0, 0);
	kthread_unuse_mm(parent);
	KUNIT_EXPECT_EQ(test, ret, 0);
	svm_cow_stats_read(&stats);
	KUNIT_EXPECT_EQ(test, stats.regions_hw, baseline.regions_now + 1);
	KUNIT_EXPECT_EQ(test, stats.bytes_hw, baseline.bytes_now + 3 * PAGE_SIZE);
	mmput(child);
	child = NULL;
	uml_svm_expect_cow_stats(test, &baseline, 0, 0);
	KUNIT_EXPECT_EQ(test, svm_cow_stats_checkpoint(0, 0, 0, 0), 0);
	svm_cow_stats_read(&stats);
	KUNIT_EXPECT_EQ(test, stats.regions_hw, baseline.regions_now);
	KUNIT_EXPECT_EQ(test, stats.bytes_hw, baseline.bytes_now);
out:
	if (child)
		mmput(child);
out_parent:
	mmput(parent);
	uml_svm_expect_cow_stats(test, &baseline, 0, 0);
}

KUNIT_DEFINE_ACTION_WRAPPER(uml_test_mmput, mmput, struct mm_struct *);

static struct mm_struct *uml_rollback_mm(struct kunit *test)
{
	struct mm_struct *mm = mm_alloc();

	KUNIT_ASSERT_NOT_NULL(test, mm);
	KUNIT_ASSERT_EQ(test, kunit_add_action_or_reset(test, uml_test_mmput, mm), 0);
	mm->svm_runtime_ready = true;
	return mm;
}

/* Read-only private VMAs force a real fork copy even with region COW enabled. */
static unsigned long uml_rollback_page(struct kunit *test, struct mm_struct *mm,
				       unsigned long va, u32 value)
{
	unsigned long addr, pa;

	kthread_use_mm(mm);
	addr = vm_mmap(NULL, va, PAGE_SIZE, PROT_READ,
		       MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, 0);
	kthread_unuse_mm(mm);
	KUNIT_ASSERT_EQ(test, addr, va);
	KUNIT_ASSERT_EQ(test, svm_pagetable_lookup(mm->svm_pagetable, va, &pa), 0);
	*(u32 *)pa = value;
	return pa;
}

static void *uml_fail_table_page(void *context, unsigned long *user_addr)
{
	return NULL;
}

static void uml_expect_page(struct kunit *test, struct mm_struct *mm, unsigned long va,
			    unsigned long original, u32 value, bool copied)
{
	unsigned long pa;

	KUNIT_ASSERT_EQ(test, svm_pagetable_lookup(mm->svm_pagetable, va, &pa), 0);
	if (copied)
		KUNIT_EXPECT_NE(test, pa, original);
	else
		KUNIT_EXPECT_EQ(test, pa, original);
	KUNIT_EXPECT_EQ(test, *(u32 *)pa, value);
}

static void uml_svm_fork_alloc_rollback_test(struct kunit *test)
{
	struct mm_struct *parent = uml_rollback_mm(test), *child = uml_rollback_mm(test);
	unsigned long first = UM_NOMMU_SVM_VA_BASE, second = first + BIT(SVM_PT_L1_SHIFT);
	unsigned long p1 = uml_rollback_page(test, parent, first, 17);
	unsigned long p2 = uml_rollback_page(test, parent, second, 29), unused;
	long pages = atomic_long_read(&mmap_pages_allocated);

	/* Reserve the first leaf so the second allocation fails after one VMA copy. */
	KUNIT_ASSERT_EQ(test, svm_pagetable_prepare_map_range(child->svm_pagetable,
							      first, p1, PAGE_SIZE), 0);
	kunit_activate_static_stub(test, uml_svm_table_alloc_page, uml_fail_table_page);
	KUNIT_EXPECT_EQ(test, dup_mmap(child, parent, 0), -ENOMEM);
	kunit_deactivate_static_stub(test, uml_svm_table_alloc_page);
	KUNIT_EXPECT_EQ(test, child->map_count, 1);
	KUNIT_EXPECT_EQ(test, child->total_vm, 1UL);
	uml_expect_page(test, child, first, p1, 17, true);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(child->svm_pagetable, second, &unused),
			-ENOENT);
	/* The failed fork drops the partial mm in dup_mm()'s error path. */
	kunit_release_action(test, uml_test_mmput, child);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&mmap_pages_allocated), pages);
	uml_expect_page(test, parent, first, p1, 17, false);
	uml_expect_page(test, parent, second, p2, 29, false);
	child = uml_rollback_mm(test);
	KUNIT_ASSERT_EQ(test, dup_mmap(child, parent, 0), 0);
	uml_expect_page(test, child, second, p2, 29, true);
}

static void uml_svm_replace_alloc_rollback_test(struct kunit *test)
{
	struct mm_struct *mm = uml_rollback_mm(test);
	unsigned long src = UM_NOMMU_SVM_VA_BASE;
	unsigned long dst = src + BIT(SVM_PT_L1_SHIFT) - PAGE_SIZE;
	unsigned long p1 = uml_rollback_page(test, mm, src, 17);
	unsigned long p2 = uml_rollback_page(test, mm, dst, 29), unused;
	long pages = atomic_long_read(&mmap_pages_allocated);
	unsigned long ret;

	/* The enlarged copy needs a new leaf beyond the occupied destination. */
	kthread_use_mm(mm);
	kunit_activate_static_stub(test, uml_svm_table_alloc_page, uml_fail_table_page);
	ret = sys_mremap(src, PAGE_SIZE, 2 * PAGE_SIZE, MREMAP_FIXED | MREMAP_MAYMOVE, dst);
	kunit_deactivate_static_stub(test, uml_svm_table_alloc_page);
	kthread_unuse_mm(mm);
	KUNIT_EXPECT_EQ(test, (long)ret, -ENOMEM);
	KUNIT_EXPECT_EQ(test, mm->map_count, 2);
	KUNIT_EXPECT_EQ(test, mm->total_vm, 2UL);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&mmap_pages_allocated), pages);
	uml_expect_page(test, mm, src, p1, 17, false);
	uml_expect_page(test, mm, dst, p2, 29, false);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(mm->svm_pagetable, dst + PAGE_SIZE,
						   &unused), -ENOENT);
	kthread_use_mm(mm);
	ret = sys_mremap(src, PAGE_SIZE, 2 * PAGE_SIZE, MREMAP_FIXED | MREMAP_MAYMOVE, dst);
	kthread_unuse_mm(mm);
	KUNIT_ASSERT_EQ(test, ret, dst);
	KUNIT_EXPECT_EQ(test, mm->map_count, 1);
	KUNIT_EXPECT_EQ(test, mm->total_vm, 2UL);
	KUNIT_EXPECT_EQ(test, svm_pagetable_lookup(mm->svm_pagetable, src, &unused), -ENOENT);
	uml_expect_page(test, mm, dst, p1, 17, true);
}

static struct kunit_case uml_svm_table_cases[] = {
	KUNIT_CASE(uml_svm_fork_alloc_rollback_test),
	KUNIT_CASE(uml_svm_replace_alloc_rollback_test),
	KUNIT_CASE(uml_svm_cow_presplit_stats_test),
	KUNIT_CASE(uml_svm_cow_rollback_stats_test),
	KUNIT_CASE(uml_svm_cow_checkpoint_stats_test),
	KUNIT_CASE(uml_svm_cow_split_test),
	KUNIT_CASE(uml_svm_fork_cow_test),
	KUNIT_CASE(uml_svm_cow_exclusions_test),
	KUNIT_CASE(uml_svm_cow_kernel_writers_test),
	KUNIT_CASE(uml_svm_gup_private_test),
	KUNIT_CASE(uml_svm_remote_private_test),
	KUNIT_CASE(uml_svm_vma_accounting_test),
	KUNIT_CASE(uml_svm_vma_backing_test),
	KUNIT_CASE(uml_svm_mm_table_test),
	KUNIT_CASE(uml_svm_table_activation_test),
	KUNIT_CASE(uml_svm_data_alias_test),
	KUNIT_CASE(uml_svm_root_prctl_test),
	KUNIT_CASE(uml_svm_table_writer_test),
	KUNIT_CASE(uml_svm_usercopy_test),
	{}
};

static struct kunit_suite uml_svm_table_suite = {
	.name = "uml_svm_table",
	.test_cases = uml_svm_table_cases,
};

kunit_test_suite(uml_svm_table_suite);
