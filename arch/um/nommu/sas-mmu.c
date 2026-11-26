// SPDX-License-Identifier: GPL-2.0
#include <linux/mm.h>
#include <linux/mman.h>
#include <linux/mutex.h>
#include <linux/overflow.h>
#include <linux/panic.h>
#include <linux/sched/mm.h>
#include <linux/svm_prctl.h>
#include <linux/uaccess.h>
#include <asm/mmu_context.h>
#include <asm/ptrace-abi.h>
#include <asm/tlbflush.h>
#include <nommu-svm.h>
#include <skas.h>
#include "sas-alias.h"

static DEFINE_MUTEX(sas_alias_lock);
static struct mm_struct *sas_active_mm;

int init_new_context(struct task_struct *task, struct mm_struct *mm)
{
	spin_lock_init(&mm->context.sync_tlb_lock);
	return 0;
}

void destroy_context(struct mm_struct *mm)
{
	/*
	 * Teardown may run in atomic context. Alias refs keep the backing
	 * alive until the next user return clears the old host mappings.
	 */
	if (READ_ONCE(sas_active_mm) == mm)
		WRITE_ONCE(sas_active_mm, NULL);
}

static bool sas_take_dirty_range(struct mm_struct *mm,
				 unsigned long *start, unsigned long *end)
{
	guard(spinlock_irqsave)(&mm->context.sync_tlb_lock);
	*start = mm->context.sync_tlb_range_from;
	*end = mm->context.sync_tlb_range_to;
	mm->context.sync_tlb_range_from = 0;
	mm->context.sync_tlb_range_to = 0;
	return *start < *end;
}

static int sas_sync_aliases(struct mm_struct *mm)
{
	VMA_ITERATOR(vmi, mm, UM_NOMMU_SVM_VA_BASE);
	struct vm_area_struct *vma;
	unsigned long start, end;
	int ret;

	guard(mutex)(&sas_alias_lock);
	guard(mmap_read_lock)(mm);

	ret = uml_svm_alias_prepare();
	if (ret)
		return ret;
	if (READ_ONCE(sas_active_mm) != mm) {
		ret = uml_svm_alias_reset();
		if (ret)
			return ret;
		sas_take_dirty_range(mm, &start, &end);
		for_each_vma_range(vmi, vma, UM_NOMMU_SVM_ALIAS_BASE) {
			ret = uml_svm_alias_sync_range(mm, vma->vm_start, vma->vm_end);
			if (ret)
				return ret;
		}
		WRITE_ONCE(sas_active_mm, mm);
	}

	while (sas_take_dirty_range(mm, &start, &end)) {
		ret = uml_svm_alias_sync_range(mm, start, end);
		if (ret)
			return ret;
	}
	return 0;
}

void current_mm_sync(void)
{
	int ret;

	if (!current->mm)
		return;
	ret = sas_sync_aliases(current->mm);
	if (ret)
		panic("SAS: failed to sync user aliases: %d", ret);
}

int arch_mmap_check(unsigned long addr, unsigned long len, unsigned long flags)
{
	if (!(flags & (MAP_FIXED | MAP_FIXED_NOREPLACE)))
		return 0;
	if (addr >= UM_NOMMU_SVM_VA_BASE && addr < UM_NOMMU_SVM_ALIAS_BASE &&
	    len <= UM_NOMMU_SVM_ALIAS_BASE - addr)
		return 0;
	return -ENOMEM;
}

unsigned long arch_get_unmapped_area(struct file *filp, unsigned long addr,
				      unsigned long len, unsigned long pgoff,
				      unsigned long flags, vm_flags_t vm_flags)
{
	if (!(flags & MAP_FIXED)) {
		addr &= PAGE_MASK;
		if (addr < UM_NOMMU_SVM_VA_BASE)
			addr = 0;
	}
	if (len > SVM_PT_SPAN)
		return -ENOMEM;
	return generic_get_unmapped_area(filp, addr, len, pgoff, flags,
					 legacy_to_vma_flags(vm_flags));
}

#ifdef CONFIG_SVM
/* UML uses no architecture-specific pkeys. */
#define VM_SAS_BOOTSTRAP_ALIAS INIT_VM_FLAG(HIGH_ARCH_0)

static void sas_mark_bootstrap_aliases(struct mm_struct *mm)
{
	VMA_ITERATOR(vmi, mm, UM_NOMMU_SVM_VA_BASE);
	struct vm_area_struct *vma;

	guard(mmap_write_lock)(mm);
	if (READ_ONCE(mm->svm_l1_tls_valid))
		return;
	for_each_vma_range(vmi, vma, UM_NOMMU_SVM_ALIAS_BASE)
		vm_flags_set(vma, VM_SAS_BOOTSTRAP_ALIAS);
}

long arch_svm_prctl(unsigned int option, unsigned long arg2,
		    unsigned long arg3, unsigned long arg4, unsigned long arg5)
{
	struct mm_struct *mm = current->mm;
	unsigned long tp, addr;
	unsigned int tcb_size;

	if (!mm)
		return -EINVAL;
	switch (option) {
	case PR_GET_SVM_L1_TABLE:
		if (arg3 || arg4 || arg5)
			return -EINVAL;
		return put_user(UM_NOMMU_SVM_TABLE_START,
				(unsigned long __user *)arg2) ? -EFAULT : 0;
	case PR_SVM_INSTALL_L1_TLS:
		tcb_size = mm->svm_tcb_size ?: UML_SVM_TCB_SIZE_MUSL_126;
		if (arg2 > tcb_size - sizeof(unsigned long) ||
		    !IS_ALIGNED(arg2, sizeof(unsigned long)) || arg3 || arg4 || arg5)
			return -EINVAL;
		tp = current->thread.regs.regs.gp[FS_BASE / sizeof(unsigned long)];
		if (!tp || !IS_ALIGNED(tp, sizeof(unsigned long)) ||
		    check_add_overflow(tp, arg2, &addr))
			return -EFAULT;
		if (put_user(UM_NOMMU_SVM_TABLE_START, (unsigned long __user *)addr))
			return -EFAULT;
		sas_mark_bootstrap_aliases(mm);
		WRITE_ONCE(mm->svm_l1_tls_offset, arg2);
		WRITE_ONCE(mm->svm_l1_tls_valid, true);
		return 0;
	case PR_SVM_PHYS2VIRT: {
		struct vm_area_struct *vma;

		if (arg5 & ~(unsigned long)PR_SVM_PHYS2VIRT_CURRENT)
			return -EINVAL;
		addr = uml_svm_alias_to_va(arg2);
		if (addr == arg2)
			return -ENOENT;
		mmap_read_lock(mm);
		vma = vma_lookup(mm, addr);
		if (!vma || vma->vm_flags & VM_SAS_BOOTSTRAP_ALIAS ||
		    (addr >= mm->start_brk && addr < mm->brk) ||
		    (arg3 ?: 1) > vma->vm_end - addr) {
			mmap_read_unlock(mm);
			return -ENOENT;
		}
		mmap_read_unlock(mm);
		return put_user(addr, (unsigned long __user *)arg4) ? -EFAULT : 0;
	}
	default:
		return -EINVAL;
	}
}
#endif
