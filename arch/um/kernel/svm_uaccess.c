// SPDX-License-Identifier: GPL-2.0-only
/* Page-aware SVM usercopy for the single-CPU, nonpreemptible SAS backend. */

#include <linux/export.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/preempt.h>
#include <linux/sched.h>
#include <linux/string.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/uaccess.h>
#include <asm/svm_table.h>
#include <nommu-svm.h>

/* Reuse UML's nofault recovery, without reporting copied bytes as residual. */
static unsigned long svm_copy_native(void *kernel, unsigned long user,
				     unsigned long length, bool to_user, bool clear)
{
	unsigned long done = 0, value = 0;

	preempt_disable();
	while (done < length) {
		unsigned long chunk = min(length - done, sizeof(value));
		void *address = (void *)(user + done);
		long ret;

		/* One host page has uniform access rights for this whole chunk. */
		chunk = min(chunk, PAGE_SIZE - offset_in_page(user + done));
		if (to_user) {
			if (!clear)
				memcpy(&value, (char *)kernel + done, chunk);
			ret = copy_to_kernel_nofault(address, &value, chunk);
		} else {
			ret = copy_from_kernel_nofault(&value, address, chunk);
			if (!ret)
				memcpy((char *)kernel + done, &value, chunk);
		}
		if (ret)
			break;
		done += chunk;
	}
	preempt_enable();
	return length - done;
}

static int svm_prepare_user_write(struct mm_struct *mm, unsigned long user,
				  unsigned long length)
{
	struct vm_area_struct *vma;
	unsigned long done, chunk;
	int ret;

	for (done = 0; done < length; done += chunk) {
		vma = vma_lookup(mm, user + done);
		if (!vma || !(vma->vm_flags & VM_WRITE))
			return -EFAULT;
		if (svm_vma_cow(vma, user + done)) {
			ret = nommu_svm_prepare_write(vma, false);
			if (ret)
				return ret;
		}
		chunk = min(length - done, PAGE_SIZE - offset_in_page(user + done));
	}
	return 0;
}

static unsigned long svm_copy_user(void *kernel, unsigned long user,
				   unsigned long length, bool to_user, bool clear)
{
	struct svm_pagetable *pt;
	struct mm_struct *mm = current->mm;
	unsigned long done, phys, chunk;
	bool locked = false, faultable = !faulthandler_disabled();

	if (!length)
		return 0;
	/* Translated libc syscall arguments can point into the data alias window. */
	if (user >= UM_NOMMU_SVM_ALIAS_BASE &&
	    user - UM_NOMMU_SVM_ALIAS_BASE < SVM_PT_SPAN) {
		if (length > SVM_PT_SPAN - (user - UM_NOMMU_SVM_ALIAS_BASE))
			return length;
		user = uml_svm_alias_to_va(user);
	}
	if (user < UM_NOMMU_SVM_TABLE_START &&
	    length <= UM_NOMMU_SVM_TABLE_START - user)
		return svm_copy_native(kernel, user, length, to_user, clear);
	if (user < UM_NOMMU_SVM_VA_BASE ||
	    user - UM_NOMMU_SVM_VA_BASE >= SVM_PT_SPAN ||
	    length > SVM_PT_SPAN - (user - UM_NOMMU_SVM_VA_BASE))
		return length;

	/*
	 * Usercopy can run in atomic contexts or with mmap_lock already held.
	 * This backend excludes SMP and kernel preemption. Table pages live
	 * until mm teardown, and writers revoke PTEs before freeing backing.
	 */
retry:
	preempt_disable();
	pt = uml_svm_pagetable(mm);
	if (!pt)
		goto failed;
	/* Preflight avoids partial scalar writes and keeps failed get_user zero. */
	for (done = 0; done < length; done += chunk) {
		struct vm_area_struct *vma = vma_lookup(mm, user + done);

		/* No competing VMA writer can run on this nonpreemptible CPU. */
		if (!vma || !(vma->vm_flags & (to_user ? VM_WRITE : VM_READ)))
			goto failed;
		if (svm_pagetable_lookup(pt, user + done, &phys))
			goto failed;
		if (to_user && (svm_vma_cow(vma, user + done) ||
				(faultable && uml_svm_table_stale(mm)))) {
			preempt_enable();
			/* Locked/atomic callers must pre-resolve COW, as for MMU faults. */
			if (locked || !faultable || !mmap_read_trylock(mm))
				goto failed_unlocked;
			locked = true;
			if (svm_prepare_user_write(mm, user, length))
				goto failed_unlocked;
			/* Fault-in users can retry direct alias atomics before user return. */
			if (uml_svm_table_activate_locked(mm))
				goto failed_unlocked;
			goto retry;
		}
		chunk = min(length - done, PAGE_SIZE - offset_in_page(user + done));
	}
	for (done = 0; done < length; done += chunk) {
		if (WARN_ON_ONCE(svm_pagetable_lookup(pt, user + done, &phys)))
			goto failed;
		chunk = min(length - done, PAGE_SIZE - offset_in_page(user + done));
		if (clear)
			memset((void *)phys, 0, chunk);
		else if (to_user)
			memcpy((void *)phys, (char *)kernel + done, chunk);
		else
			memcpy((char *)kernel + done, (void *)phys, chunk);
	}
	preempt_enable();
	if (locked)
		mmap_read_unlock(mm);
	return 0;

failed:
	preempt_enable();
failed_unlocked:
	if (locked)
		mmap_read_unlock(mm);
	return length;
}

unsigned long raw_copy_from_user(void *to, const void __user *from,
				 unsigned long length)
{
	return svm_copy_user(to, (unsigned long)from, length, false, false);
}
EXPORT_SYMBOL(raw_copy_from_user);

unsigned long raw_copy_to_user(void __user *to, const void *from,
			       unsigned long length)
{
	return svm_copy_user((void *)from, (unsigned long)to, length, true, false);
}
EXPORT_SYMBOL(raw_copy_to_user);

unsigned long __clear_user(void __user *to, unsigned long length)
{
	return svm_copy_user(NULL, (unsigned long)to, length, true, true);
}
EXPORT_SYMBOL(__clear_user);
