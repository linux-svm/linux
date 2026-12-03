// SPDX-License-Identifier: GPL-2.0-only
/* Validate SVM user pointers against common VMAs before touching ARM backing. */
#include <linux/errno.h>
#include <linux/export.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/overflow.h>
#include <linux/sched.h>
#include <linux/string.h>
#include <linux/svm_allocator.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_pin.h>
#include <linux/uaccess.h>
#include <asm/svm_table.h>
#include "svm_internal.h"

static unsigned long arm_svm_user_chunk(struct mm_struct *mm, unsigned long user,
					bool write, unsigned long *physical,
					unsigned long *canonical)
{
	struct vm_area_struct *vma;
	struct vm_region *region;
	unsigned long va = user, start, size, pin_span = 0;
	struct svm_pagetable *pt = mm->svm_pagetable;

	if (!svm_user_address(mm, user)) {
		arm_svm_table_user_bounds(mm->context.svm_table, &start, &size);
		if (user >= start && user - start < size) {
			if (write)
				return 0;
			*physical = user;
			return min(size - (user - start),
				   PAGE_SIZE - offset_in_page(user));
		}
		pin_span = svm_pins_user_span(svm_pagetable_pins(pt), user);
		if (svm_pagetable_reverse_lookup(pt, user, 1, &va))
			return 0;
	}
	vma = vma_lookup(mm, va);
	if (!vma || !(vma->vm_flags & (write ? VM_WRITE : VM_READ)) ||
	    (vma->vm_flags & (VM_IO | VM_PFNMAP)))
		return 0;
	if (user != va && !(vma->vm_flags & VM_ARM_SVM_NATIVE_ALIAS) && !pin_span)
		return 0;
	if (svm_pagetable_lookup(pt, va, physical))
		return 0;
	size = min(vma->vm_end - va, PAGE_SIZE - offset_in_page(va));
	region = vma->vm_region;
	if (!region || *physical != nommu_vma_backing(vma, va) ||
	    *physical < region->vm_start || *physical >= region->vm_end ||
	    size > region->vm_end - *physical)
		return 0;
	if (user != va && !(vma->vm_flags & VM_ARM_SVM_NATIVE_ALIAS))
		size = min(size, pin_span);
	if (canonical)
		*canonical = va;
	return size;
}

/* Keep one immutable view until the whole user request finishes. */
static int arm_svm_user_source(struct mm_struct *mm, unsigned long user,
			       unsigned long length, unsigned long *canonical,
			       struct svm_history **view)
{
	int ret;

	*view = svm_allocator_history_get(svm_pagetable_allocator(mm->svm_pagetable));
	ret = svm_history_resolve(*view, user, length, canonical);
	if (ret == -ENOENT) {
		/* No inherited identity: retain the native alias/live pin policy. */
		*canonical = user;
		return 0;
	}
	return ret ?: 1;
}

bool arm_svm_validate_user_locked(struct mm_struct *mm, unsigned long user,
				  unsigned long length, bool write)
{
	struct svm_history *view;
	unsigned long done = 0, last, canonical;
	bool valid = false;
	int inherited;

	mmap_assert_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	if (!length)
		return true;
	if (check_add_overflow(user, length - 1, &last))
		return false;
	inherited = arm_svm_user_source(mm, user, length, &canonical, &view);
	if (inherited < 0)
		goto out;
	while (done < length) {
		unsigned long physical, chunk;

		chunk = arm_svm_user_chunk(mm, canonical + done, write, &physical, NULL);
		if (!chunk || (inherited && physical != user + done &&
			       !arm_svm_source_repair_enabled()))
			goto out;
		done += min(chunk, length - done);
	}
	valid = true;
out:
	svm_history_put(view);
	return valid;
}

unsigned long arm_svm_copy_user_locked(struct mm_struct *mm, void *kernel,
				       unsigned long user, unsigned long length,
				       bool to_user, bool clear)
{
	struct svm_history *view;
	unsigned long done = 0, last, canonical;
	int inherited;

	mmap_assert_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	if (!length)
		return 0;
	if (check_add_overflow(user, length - 1, &last))
		return length;
	inherited = arm_svm_user_source(mm, user, length, &canonical, &view);
	if (inherited < 0)
		goto out;
	/* A region read lock cannot resolve COW or permit a shared-backing store. */
	if (to_user) {
		unsigned long checked = 0;

		while (checked < length) {
			unsigned long physical, va = 0, chunk;

			chunk = arm_svm_user_chunk(mm, canonical + checked, true, &physical, &va);
			if (!chunk)
				break; /* Preserve ordinary partial-copy semantics at a hole. */
			if (svm_pagetable_cow(mm->svm_pagetable, va))
				goto out;
			checked += min(chunk, length - checked);
		}
	}
	while (done < length) {
		unsigned long physical, chunk;

		chunk = arm_svm_user_chunk(mm, canonical + done, to_user, &physical, NULL);
		if (!chunk || (inherited && physical != user + done &&
			       !arm_svm_source_repair_enabled()))
			break;
		chunk = min(chunk, length - done);
		if (clear)
			memset((void *)physical, 0, chunk);
		else if (to_user)
			memcpy((void *)physical, (char *)kernel + done, chunk);
		else
			memcpy((char *)kernel + done, (void *)physical, chunk);
		if (inherited && physical != user + done)
			arm_svm_source_repair_note(ARM_SVM_REPAIR_USERCOPY_PA,
						   user + done, physical, chunk);
		done += chunk;
	}
out:
	svm_history_put(view);
	return length - done;
}

static int arm_svm_prepare_user_write(struct mm_struct *mm, unsigned long user,
				      unsigned long length)
{
	struct svm_history *view;
	unsigned long canonical, done = 0, last;
	int inherited, ret = 0;

	mmap_assert_locked(mm);
	if (check_add_overflow(user, length - 1, &last))
		return -EFAULT;
	down_read(&nommu_region_sem);
	inherited = arm_svm_user_source(mm, user, length, &canonical, &view);
	up_read(&nommu_region_sem);
	svm_history_put(view);
	if (inherited < 0)
		return inherited;
	while (done < length) {
		struct vm_area_struct *vma;
		unsigned long physical, va = 0, chunk;
		bool cow;

		down_read(&nommu_region_sem);
		chunk = arm_svm_user_chunk(mm, canonical + done, true,
					    &physical, &va);
		if (chunk && inherited && physical != user + done &&
		    !arm_svm_source_repair_enabled())
			chunk = 0;
		cow = chunk && svm_pagetable_cow(mm->svm_pagetable, va);
		vma = cow ? vma_lookup(mm, va) : NULL;
		up_read(&nommu_region_sem);
		if (!chunk)
			break;
		if (cow) {
			ret = nommu_svm_prepare_write(vma, false);
			if (ret)
				break;
		}
		done += min(chunk, length - done);
	}
	return ret;
}

static unsigned long arm_svm_copy_user_current(void *kernel, unsigned long user,
					       unsigned long length, bool to_user,
					       bool clear, bool nofault)
{
	struct mm_struct *mm = current->mm;
	unsigned long residual;

	if (!length)
		return 0;
	if (!mm || !mm->context.svm_table) {
		/* Preserve native NOMMU semantics for tasks without an SVM ABI note. */
		if (clear)
			memset((void *)user, 0, length);
		else if (to_user)
			memcpy((void *)user, kernel, length);
		else
			memcpy(kernel, (void *)user, length);
		return 0;
	}
	if (nofault) {
		if (!mmap_read_trylock(mm))
			return length;
		if (!down_read_trylock(&nommu_region_sem)) {
			mmap_read_unlock(mm);
			return length;
		}
	} else {
		mmap_read_lock(mm);
		if (to_user && arm_svm_prepare_user_write(mm, user, length)) {
			mmap_read_unlock(mm);
			return length;
		}
		down_read(&nommu_region_sem);
	}
	residual = arm_svm_copy_user_locked(mm, kernel, user, length, to_user, clear);
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	return residual;
}

unsigned long arm_svm_copy_user_nofault(void *kernel, unsigned long user,
					unsigned long length, bool to_user,
					bool clear)
{
	return arm_svm_copy_user_current(kernel, user, length, to_user, clear, true);
}

unsigned long arm_svm_copy_user(void *kernel, unsigned long user,
				unsigned long length, bool to_user, bool clear)
{
	return arm_svm_copy_user_current(kernel, user, length, to_user, clear,
					 faulthandler_disabled());
}
EXPORT_SYMBOL(arm_svm_copy_user);
