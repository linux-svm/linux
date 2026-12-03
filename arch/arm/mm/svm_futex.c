// SPDX-License-Identifier: GPL-2.0-only
/* Futex atomics operate on validated current backing, never inherited PAs. */
#include <linux/errno.h>
#include <linux/futex.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/sched.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <asm/cmpxchg.h>
#include <asm/svm_futex.h>
#include <asm/svm_table.h>

bool arm_svm_futex_active(struct mm_struct *mm)
{
	return mm && mm->svm_abi_era && mm->svm_pagetable && mm->context.svm_table;
}

int arm_svm_futex_resolve_locked(struct mm_struct *mm, unsigned long address,
				 unsigned int size, bool write,
				 unsigned long *va, unsigned long *pa)
{
	int ret;

	if ((size != sizeof(u32) && size != 2 * sizeof(u32)) ||
	    !IS_ALIGNED(address, size))
		return -EINVAL;
	/* Keep exactly the usercopy history, native-alias and live-pin policy. */
	if (!arm_svm_validate_user_locked(mm, address, size, write))
		return -EFAULT;
	ret = svm_resolve_source_span(mm, address, size, write ? VM_WRITE : VM_READ,
				      false, va, pa);
	if (ret)
		return -EFAULT;
	if (!IS_ALIGNED(*va, size) || !IS_ALIGNED(*pa, size))
		return -EINVAL;
	return 0;
}

static int arm_svm_futex_trylock(struct mm_struct *mm)
{
	if (!mmap_read_trylock(mm))
		return -EFAULT;
	if (!down_read_trylock(&nommu_region_sem)) {
		mmap_read_unlock(mm);
		return -EFAULT;
	}
	return 0;
}

static void arm_svm_futex_unlock(struct mm_struct *mm)
{
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
}

int arm_svm_futex_cmpxchg(u32 *observed, u32 __user *address, u32 old, u32 new)
{
	struct mm_struct *mm = current->mm;
	unsigned long va, pa;
	int ret;

	if (!arm_svm_futex_active(mm))
		return -EFAULT;
	ret = arm_svm_futex_trylock(mm);
	if (ret)
		return ret;
	ret = arm_svm_futex_resolve_locked(mm, (unsigned long)address, sizeof(u32),
					   true, &va, &pa);
	/* No atomic caller can break COW or allocate backing under a bucket lock. */
	if (!ret && svm_pagetable_cow(mm->svm_pagetable, va))
		ret = -EFAULT;
	if (!ret)
		*observed = cmpxchg((u32 *)pa, old, new);
	arm_svm_futex_unlock(mm);
	return ret;
}

int arm_svm_futex_atomic_op(int op, int argument, int *observed, u32 __user *address)
{
	struct mm_struct *mm = current->mm;
	unsigned long va, pa;
	u32 old, new, found;
	int ret;

	/* Match arch_futex_atomic_op_inuser()'s established unsupported-op result. */
	if (op < FUTEX_OP_SET || op > FUTEX_OP_XOR)
		return -ENOSYS;
	if (!arm_svm_futex_active(mm))
		return -EFAULT;
	ret = arm_svm_futex_trylock(mm);
	if (ret)
		return ret;
	ret = arm_svm_futex_resolve_locked(mm, (unsigned long)address, sizeof(u32),
					   true, &va, &pa);
	if (ret)
		goto out;
	if (svm_pagetable_cow(mm->svm_pagetable, va)) {
		ret = -EFAULT;
		goto out;
	}
	old = READ_ONCE(*(u32 *)pa);
	do {
		switch (op) {
		case FUTEX_OP_SET:
			new = (u32)argument;
			break;
		case FUTEX_OP_ADD:
			new = old + (u32)argument;
			break;
		case FUTEX_OP_OR:
			new = old | (u32)argument;
			break;
		case FUTEX_OP_ANDN:
			new = old & ~(u32)argument;
			break;
		default: /* FUTEX_OP_XOR */
			new = old ^ (u32)argument;
			break;
		}
		found = cmpxchg((u32 *)pa, old, new);
		if (found == old)
			break;
		old = found;
	} while (true);
	*observed = (int)old;
out:
	arm_svm_futex_unlock(mm);
	return ret;
}
