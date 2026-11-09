// SPDX-License-Identifier: GPL-2.0-only
/* SVM protection uses the common VMA tree and NOMMU backing ownership. */

#include <linux/cacheflush.h>
#include <linux/mman.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/personality.h>
#include <linux/pkeys.h>
#include <linux/security.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/syscalls.h>
#include <linux/uaccess.h>
#include "../internal.h"

static int svm_protect_vma(struct vma_iterator *vmi, struct vm_area_struct *vma,
			   unsigned long start, unsigned long end,
			   unsigned long requested)
{
	unsigned long prot = requested;
	vm_flags_t flags;
	vma_flags_t new_flags;
	int ret;

	if ((current->personality & READ_IMPLIES_EXEC) &&
	    (prot & PROT_READ) && (vma->vm_flags & VM_MAYEXEC))
		prot |= PROT_EXEC;
	flags = (vma->vm_flags & ~(VM_ACCESS_FLAGS | VM_FLAGS_CLEAR)) |
		calc_vm_prot_bits(prot, 0);
	if ((flags & ~(flags >> 4)) & VM_ACCESS_FLAGS)
		return -EACCES;
	new_flags = legacy_to_vma_flags(flags);
	if (map_deny_write_exec(&vma->flags, &new_flags))
		return -EACCES;
	if (!arch_validate_flags(flags))
		return -EINVAL;
	if (vma->vm_flags & (VM_IO | VM_PFNMAP))
		return -EOPNOTSUPP;
	ret = security_file_mprotect(vma, requested, prot);
	if (ret)
		return ret;
	if (vma->vm_ops && vma->vm_ops->mprotect) {
		ret = vma->vm_ops->mprotect(vma, start, end, flags);
		if (ret)
			return ret;
	}
	if (start > vma->vm_start) {
		if (vma->vm_mm->map_count >= get_sysctl_max_map_count())
			return -ENOMEM;
		ret = __split_vma(vmi, vma, start, 1);
		if (ret)
			return ret;
	}
	if (end < vma->vm_end) {
		if (vma->vm_mm->map_count >= get_sysctl_max_map_count())
			return -ENOMEM;
		ret = __split_vma(vmi, vma, end, 0);
		if (ret)
			return ret;
	}
	if ((flags & VM_WRITE) && !(flags & VM_SHARED)) {
		ret = nommu_svm_prepare_write(vma, false);
		if (ret)
			return ret;
		flags = (flags | VM_MAPPED_COPY) & ~(VM_MAYSHARE | VM_MAYOVERLAY);
	}
	vma_start_write(vma);
	vm_flags_reset(vma, flags);
	if ((flags & VM_EXEC) && !vma->vm_region->vm_icache_flushed) {
		flush_icache_user_range(nommu_vma_backing(vma, start),
					nommu_vma_backing(vma, end));
		vma->vm_region->vm_icache_flushed = true;
	}
	svm_pagetable_changed(vma->vm_mm->svm_pagetable);
	return 0;
}

SYSCALL_DEFINE3(mprotect, unsigned long, start, size_t, length, unsigned long, prot)
{
	struct mm_struct *mm = current->mm;
	struct vm_area_struct *vma;
	struct vma_iterator vmi;
	unsigned long end, next;
	unsigned long grows = prot & (PROT_GROWSDOWN | PROT_GROWSUP);
	int ret = 0;

	start = untagged_addr(start);
	/* Native mappings retain the plain NOMMU syscall contract. */
	if (!svm_mmap_enabled(mm) || !svm_user_address(mm, start))
		return sys_ni_syscall();
	prot &= ~(PROT_GROWSDOWN | PROT_GROWSUP);
	if (grows == (PROT_GROWSDOWN | PROT_GROWSUP) || offset_in_page(start))
		return -EINVAL;
	if (!length)
		return 0;
	if (length > ULONG_MAX - (PAGE_SIZE - 1))
		return -ENOMEM;
	length = PAGE_ALIGN(length);
	if (length > svm_mmap_limit(mm) - start)
		return -ENOMEM;
	if (!arch_validate_prot(prot, start))
		return -EINVAL;
	end = start + length;
	if (mmap_write_lock_killable(mm))
		return -EINTR;
	vma_iter_init(&vmi, mm, start);
	vma = vma_find(&vmi, end);
	if (!vma) {
		ret = -ENOMEM;
		goto out;
	}
	ret = vma_mprotect_adjust_range(vma, &start, &end,
					grows & PROT_GROWSDOWN, grows & PROT_GROWSUP);
	if (ret)
		goto out;
	while (start < end) {
		vma_iter_init(&vmi, mm, start);
		vma = vma_find(&vmi, end);
		if (!vma || vma->vm_start > start) {
			ret = -ENOMEM;
			break;
		}
		next = min(end, vma->vm_end);
		ret = svm_protect_vma(&vmi, vma, start, next, prot);
		if (ret)
			break;
		start = next;
	}
out:
	mmap_write_unlock(mm);
	return ret;
}
