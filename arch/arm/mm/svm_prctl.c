// SPDX-License-Identifier: GPL-2.0-only
/* ARM root publication uses the same common table and VMA ownership as mmap. */
#include <linux/errno.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/overflow.h>
#include <linux/sched.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_mmap.h>
#include <linux/svm_prctl.h>
#include <linux/svm_cow_stats.h>
#include <linux/svm_share.h>
#include <linux/svm_relro.h>
#include <linux/svm_registry.h>
#include <linux/svm_pin.h>
#include <linux/uaccess.h>
#include <asm/svm_table.h>
#include <asm/svm_cycles.h>
#include <linux/thread_info.h>

static long arm_svm_put_word(struct mm_struct *mm, unsigned long address,
			     unsigned long value)
{
	if (!arm_svm_validate_user_locked(mm, address, sizeof(value), true))
		return -EFAULT;
	return arm_svm_copy_user_locked(mm, &value, address, sizeof(value),
					true, false) ? -EFAULT : 0;
}

static long arm_svm_put_output_word(struct mm_struct *mm, unsigned long address,
				    unsigned long value)
{
	unsigned long va;

	if (svm_user_address(mm, address))
		return arm_svm_put_word(mm, address, value);
	/* A private stack may pass its current PA without a native-alias flag. */
	if (svm_resolve_current_backing_span(mm, address, sizeof(value), &va))
		return -EFAULT;
	return arm_svm_put_word(mm, va, value);
}

/* PHYS2VIRT is an explicit PA/source conversion, so inherited history must
 * win over a numerically reused current PA.  Resolve the complete input once;
 * after that, inspect only the selected canonical VMA and current backing.
 */
static int arm_svm_phys2virt_locked(struct mm_struct *mm, unsigned long source,
				    unsigned long size, unsigned long *va)
{
	struct svm_pagetable *pt = mm->svm_pagetable;
	struct vm_area_struct *vma;
	struct vm_region *region;
	unsigned long done = 0, end;
	int ret;

	if (check_add_overflow(source, size, &end))
		return -EINVAL;
	ret = svm_pagetable_resolve_source(pt, source, size, va);
	if (ret == -ENOENT)
		ret = svm_pagetable_reverse_lookup(pt, source, size, va);
	if (ret)
		return ret;
	vma = vma_lookup(mm, *va);
	if (!vma)
		return -ENOENT;
	if (size > vma->vm_end - *va)
		return -ERANGE;
	region = vma->vm_region;
	if (!region || (vma->vm_flags & (VM_IO | VM_PFNMAP)))
		return -ENOENT;
	while (done < size) {
		unsigned long address = *va + done, physical, chunk;

		chunk = min(size - done, PAGE_SIZE - offset_in_page(address));
		ret = svm_pagetable_lookup(pt, address, &physical);
		if (ret || physical != nommu_vma_backing(vma, address) ||
		    physical < region->vm_start || physical >= region->vm_end ||
		    chunk > region->vm_end - physical)
			return -ENOENT;
		done += chunk;
	}
	return 0;
}

static long arm_svm_got_request(struct mm_struct *mm, unsigned long start,
				unsigned long end, unsigned long type,
				unsigned long address)
{
	struct pr_svm_got_module_id identity;
	long ret;

	static_assert(sizeof(identity) == 24);
	if ((type != PR_SVM_GOT_MODULE && type != PR_SVM_GOT_POOL_CHUNK) ||
	    (type == PR_SVM_GOT_POOL_CHUNK && address))
		return -EINVAL;
	/* SVM usercopy checks ownership of the complete optional identity object. */
	if (address && copy_from_user(&identity, (void __user *)address, sizeof(identity)))
		return -EFAULT;
	mmap_write_lock(mm);
	down_read(&nommu_region_sem);
	ret = svm_got_register(mm, start, end, type, address ? &identity : NULL);
	up_read(&nommu_region_sem);
	mmap_write_unlock(mm);
	return ret;
}

static long arm_svm_registry_request(struct mm_struct *mm, unsigned long address,
				     unsigned long size, unsigned long reserved)
{
	struct pr_svm_module_registry request;
	long ret;

	static_assert(sizeof(request) == 96);
	if (size != sizeof(request) || reserved)
		return -EINVAL;
	if (copy_from_user(&request, (void __user *)address, sizeof(request)))
		return -EFAULT;
	mmap_write_lock(mm);
	down_read(&nommu_region_sem);
	/* Check the entire output before any cookie or typed metadata is changed. */
	if (!arm_svm_validate_user_locked(mm, address, sizeof(request), true)) {
		ret = -EFAULT;
		goto out;
	}
	ret = svm_module_registry(mm, &request);
	if (!ret && arm_svm_copy_user_locked(mm, &request, address, sizeof(request),
					     true, false))
		ret = -EFAULT;
out:
	up_read(&nommu_region_sem);
	mmap_write_unlock(mm);
	return ret;
}

static long arm_svm_pin_request(struct mm_struct *mm, unsigned int option,
				unsigned long address, unsigned long length,
				unsigned long output)
{
	struct svm_pin_out result;
	long ret;

	if (option == PR_SVM_UNPIN_SPAN && (length || output))
		return -EINVAL;
	mmap_write_lock(mm);
	if (option == PR_SVM_UNPIN_SPAN) {
		ret = svm_unpin_span(mm, address);
		goto unlock;
	}
	down_read(&nommu_region_sem);
	ret = arm_svm_validate_user_locked(mm, output, sizeof(result), true) ? 0 : -EFAULT;
	up_read(&nommu_region_sem);
	if (ret)
		goto unlock;
	ret = svm_pin_span(mm, address, length, &result);
	if (ret)
		goto unlock;
	down_read(&nommu_region_sem);
	ret = arm_svm_copy_user_locked(mm, &result, output, sizeof(result), true, false) ?
		-EFAULT : 0;
	up_read(&nommu_region_sem);
	if (ret)
		svm_unpin_span(mm, result.token);
unlock:
	mmap_write_unlock(mm);
	return ret;
}

long arm_svm_cycles_copyout_locked(struct mm_struct *mm, unsigned long output,
				   u64 cycles)
{
	if (!arm_svm_validate_user_locked(mm, output, sizeof(cycles), true))
		return -EFAULT;
	return arm_svm_copy_user_locked(mm, &cycles, output, sizeof(cycles),
					true, false) ? -EFAULT : 0;
}

static long arm_svm_cycles_request(struct mm_struct *mm, unsigned long output,
				   unsigned long action, unsigned long reserved)
{
	u64 cycles;
	long ret;

	if (reserved || !arm_svm_cycles_action_valid(action))
		return -EINVAL;
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	/* Reject a partial output before REBASE or READ changes counter state. */
	if (!arm_svm_validate_user_locked(mm, output, sizeof(cycles), true)) {
		ret = -EFAULT;
		goto out;
	}
	ret = arm_svm_cycles_read(&cycles, action);
	/* The counter spinlock is released before any owned usercopy. */
	if (!ret)
		ret = arm_svm_cycles_copyout_locked(mm, output, cycles);
out:
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	return ret;
}

long arch_svm_prctl(unsigned int option, unsigned long arg2,
		    unsigned long arg3, unsigned long arg4, unsigned long arg5)
{
	struct mm_struct *mm = current->mm;
	struct svm_pagetable *pt;
	unsigned long va, address, size;
	long ret = -EINVAL;

	if (!mm || !mm->svm_abi_era || !mm->context.svm_table ||
	    (arg5 && option != PR_SVM_PHYS2VIRT && option != PR_SVM_REGISTER_GOT))
		return -EINVAL;
	if (option == PR_SVM_REGISTER_RELRO)
		return svm_relro_request(mm, arg2, arg3, arg4, arg5);
	if (option == PR_SVM_SHARE_REGION)
		return svm_share_request(mm, arg2, arg3, arg4, arg5);
	if (option == PR_SVM_GET_CYCLES)
		return arm_svm_cycles_request(mm, arg2, arg3, arg4);
	if (option == PR_SVM_COW_STATS_CHECKPOINT)
		return svm_cow_stats_checkpoint(arg2, arg3, arg4, arg5);
	if (option == PR_SVM_REGISTER_GOT)
		return arm_svm_got_request(mm, arg2, arg3, arg4, arg5);
	if (option == PR_SVM_MODULE_REGISTRY)
		return arm_svm_registry_request(mm, arg2, arg3, arg4);
	if (option == PR_SVM_PIN_SPAN || option == PR_SVM_UNPIN_SPAN)
		return arm_svm_pin_request(mm, option, arg2, arg3, arg4);
	pt = arm_svm_mm_pagetable(mm);
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	switch (option) {
	case PR_GET_SVM_L1_TABLE:
		if (arg3 || arg4)
			break;
		/* ld.so uses an uninstrumented local on a private clone stack. */
		ret = arm_svm_put_output_word(mm, arg2,
					      svm_pagetable_user_root(pt));
		break;
	case PR_SVM_PHYS2VIRT:
		if (arg5 & ~(unsigned long)(PR_SVM_PHYS2VIRT_CURRENT |
					PR_SVM_PHYS2VIRT_WRITE))
			break;
		if ((arg5 & PR_SVM_PHYS2VIRT_WRITE) &&
		    !(arg5 & PR_SVM_PHYS2VIRT_CURRENT))
			break;
		size = arg3 ?: 1;
		if (arg5 & PR_SVM_PHYS2VIRT_CURRENT)
			ret = svm_resolve_current_backing_span(mm, arg2, size, &va);
		else
			ret = arm_svm_phys2virt_locked(mm, arg2, size, &va);
		if (ret)
			break;
		if (arg5 & PR_SVM_PHYS2VIRT_WRITE) {
			struct vm_area_struct *vma = vma_lookup(mm, va);

			if (!vma || !(vma->vm_flags & VM_WRITE)) {
				ret = -EACCES;
				break;
			}
		}
		ret = arm_svm_put_output_word(mm, arg4, va);
		break;
	case PR_SVM_INSTALL_L1_TLS:
		if (arg3 || arg4 || mm->svm_tcb_size < sizeof(unsigned long) ||
		    arg2 > mm->svm_tcb_size - sizeof(unsigned long) ||
		    !IS_ALIGNED(arg2, sizeof(unsigned long)))
			break;
		address = current_thread_info()->tp_value[0];
		if (!address || check_add_overflow(address, arg2, &address) ||
		    !IS_ALIGNED(address, sizeof(unsigned long))) {
			ret = -EFAULT;
			break;
		}
		ret = arm_svm_put_word(mm, address, svm_pagetable_user_root(pt));
		if (!ret)
			WRITE_ONCE(mm->svm_runtime_ready, true);
		break;
	}
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	return ret;
}
