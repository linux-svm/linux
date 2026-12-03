// SPDX-License-Identifier: GPL-2.0
/*
 * SVM-specific prctl operations, for SVM on CONFIG_MMU.
 *
 * User addresses are virtual addresses that the generic mm manages, so the
 * operations that existed to tell the kernel about physical ranges are gone:
 *
 *   PR_SVM_REGISTER_RELRO, PR_SVM_SHARE_REGION
 *	read-only and shared ranges are VMAs with those protections
 *	(mprotect(), MAP_SHARED); fork shares them without help.
 *   PR_SVM_REGISTER_GOT, PR_SVM_MODULE_REGISTRY
 *	fork no longer moves GOTs: they are addressed by VA.
 *   PR_SVM_COW_STATS_CHECKPOINT
 *	region CoW is replaced by the generic page CoW.
 *
 * They return -EOPNOTSUPP so that an old user space fails loudly.  uaccess
 * needs no ownership or CoW pre-checks here any more: it walks the page
 * table and faults like any other user access (mm/svm/svm-uaccess.c).
 *
 * PR_SVM_PHYS2VIRT (0x53764d02) is removed outright: user code no longer
 * converts stack PAs to VAs.  Its number stays reserved and falls through
 * to -EINVAL.
 */

#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/overflow.h>
#include <linux/prctl.h>
#include <linux/sched.h>
#include <linux/svm.h>
#include <linux/svm_fault.h>
#include <linux/svm_mm.h>
#include <linux/svm_pin.h>
#include <linux/uaccess.h>

#ifdef CONFIG_ARM
#include <uapi/asm/svm_fault.h>
#include <asm/svm-user-walk.h>
#elif defined(CONFIG_UML)
#include <asm/ptrace-abi.h>
#endif

static unsigned long svm_thread_pointer(void)
{
#ifdef CONFIG_UML
	return current->thread.regs.regs.gp[FS_BASE / sizeof(unsigned long)];
#else
	return current_thread_info()->tp_value[0];
#endif
}

/*
 * The root of the table that user code walks (__svm_walk in
 * compiler_plugin/svm_walk.S): the page directory itself, 10/10/12 with
 * Linux PTEs (asm/pgtable-2level.h).
 *
 * With an MPU, publish a separate read-only cache of checked translations.
 * The kernel page tables remain inaccessible in user mode.
 */
static unsigned long svm_user_table_root(struct mm_struct *mm)
{
#if defined(CONFIG_ARM) && defined(CONFIG_SVM_HARDWARE_PROTECTION)
	return arm_svm_user_walk_root(mm);
#else
	return (unsigned long)mm->pgd;
#endif
}

long svm_prctl(int option, unsigned long arg2, unsigned long arg3,
	       unsigned long arg4, unsigned long arg5)
{
	struct mm_struct *mm = current->mm;
	long error = 0;

	/* SVM operations require the ABI established by the exec note. */
	if (!mm || !mm->svm_abi_era)
		return -EINVAL;

	switch (option) {
	case PR_GET_SVM_L1_TABLE:
		if (arg3 || arg4 || arg5) {
			/* P-32: an old libc passes junk in the reserved arguments. */
			pr_warn_once("svm: prctl(PR_GET_SVM_L1_TABLE) rejected: reserved args must be zero (got %lx/%lx/%lx) -- kernel/libc ABI skew, rebuild uClibc\n",
				     arg3, arg4, arg5);
			error = -EINVAL;
			break;
		}
		if (put_user(svm_user_table_root(mm),
			     (unsigned long __user *)arg2))
			error = -EFAULT;
		break;
	case PR_SVM_INSTALL_L1_TLS: {
		/* Store the table root into the TCB slot at TP + arg2. */
		unsigned long root = svm_user_table_root(mm);
		unsigned long addr;

		if (arg3 || arg4 || arg5) {
			pr_warn_once("svm: prctl(PR_SVM_INSTALL_L1_TLS) rejected: reserved args must be zero (got %lx/%lx/%lx) -- kernel/libc ABI skew, rebuild uClibc\n",
				     arg3, arg4, arg5);
			error = -EINVAL;
			break;
		}
		/* P-29: one aligned word inside the TCB. */
		if (arg2 > svm_mm_tcb_size(mm) - sizeof(root) ||
		    !IS_ALIGNED(arg2, sizeof(root)) ||
		    check_add_overflow(svm_thread_pointer(),
				       arg2, &addr)) {
			error = -EINVAL;
			break;
		}
		if (put_user(root, (unsigned long __user *)addr)) {
			error = -EFAULT;
			break;
		}
		WRITE_ONCE(mm->svm_l1_tls_offset, arg2);
		WRITE_ONCE(mm->svm_l1_tls_valid, true);
		/* P-41b: remember the ABI offset boot-wide. */
		if (!READ_ONCE(svm_l1_tls_offset_learned_valid)) {
			WRITE_ONCE(svm_l1_tls_offset_learned, arg2);
			WRITE_ONCE(svm_l1_tls_offset_learned_valid, true);
		}
		break;
	}
	case PR_SVM_PIN_SPAN:
		if (arg5) {
			error = -EINVAL;
			break;
		}
		error = svm_pin_span(mm, arg2, arg3,
				     (struct svm_pin_out __user *)arg4);
		break;
	case PR_SVM_UNPIN_SPAN:
		if (arg3 || arg4 || arg5) {
			error = -EINVAL;
			break;
		}
		error = svm_unpin_span(mm, (u32)arg2);
		break;
	case PR_SVM_GET_CYCLES: {
		u64 cycles;

		if (arg4 || arg5) {
			error = -EINVAL;
			break;
		}
		error = svm_cycles_read(&cycles, arg3);
		if (!error && put_user(cycles, (u64 __user *)arg2))
			error = -EFAULT;
		break;
	}
	case PR_SVM_REGISTER_RELRO:
	case PR_SVM_SHARE_REGION:
	case PR_SVM_REGISTER_GOT:
	case PR_SVM_COW_STATS_CHECKPOINT:
	case PR_SVM_MODULE_REGISTRY:
		error = -EOPNOTSUPP;	/* see the top of this file */
		break;
	default:
		error = -EINVAL;
		break;
	}

	return error;
}
