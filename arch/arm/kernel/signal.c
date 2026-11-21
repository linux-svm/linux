// SPDX-License-Identifier: GPL-2.0-only
/*
 *  linux/arch/arm/kernel/signal.c
 *
 *  Copyright (C) 1995-2009 Russell King
 */
#include <linux/errno.h>
#include <linux/mm.h>
#include <linux/random.h>
#include <linux/signal.h>
#include <linux/personality.h>
#include <linux/uaccess.h>
#include <linux/resume_user_mode.h>
#include <linux/uprobes.h>
#include <linux/syscalls.h>
#include <linux/svm_sigframe.h>
#include <linux/svm_stack.h>

#include <asm/elf.h>
#include <asm/cacheflush.h>
#include <asm/traps.h>
#include <asm/mpu.h>
#include <asm/unistd.h>
#include <asm/vfp.h>
#include <asm/v7m.h>
#include <asm/syscalls.h>

#include "signal.h"

extern const unsigned long sigreturn_codes[17];

static unsigned long signal_return_offset;

/*
 * spec_fdpic-pa-tls §2.4: the frame stays 8-byte aligned after the
 * svm_saved_got_pa/svm_pad pair, and svm_saved_got_pa sits exactly one word
 * past retcode[] so setup_return() can reach it through @rc for either frame
 * kind.
 */
static_assert(sizeof(struct sigframe) % 8 == 0);
static_assert(sizeof(struct rt_sigframe) % 8 == 0);
static_assert(offsetof(struct sigframe, svm_saved_got_pa) ==
	      offsetof(struct sigframe, retcode) + 4 * sizeof(unsigned long));
static_assert(offsetof(struct sigframe, uc) == 0);

#ifdef CONFIG_SVM
/* §2.4: tcbhead_t.__got_pa, the word r9 used to carry. */
#define SVM_TCB_GOT_PA_OFFSET	0xcUL

/*
 * An era-2 FDPIC mm hands the GOT to a handler through the TCB instead of
 * r9.  Only execve() changes the era, so a frame is returned from under the
 * era it was set up under.
 */
static bool svm_era2_gotpa_active(void)
{
	return current->mm && current->mm->svm_abi_era == 2 &&
	       IS_ENABLED(CONFIG_BINFMT_ELF_FDPIC) &&
	       (current->personality & FDPIC_FUNCPTRS);
}

/*
 * The TCB __got_pa word of current.
 * TODO(svm-mmu): tp_value[0] is taken as a user VA; confirm the era-2 TLS
 * ABI on the generic mm.
 */
static unsigned long __user *svm_tcb_got_word(void)
{
	return (unsigned long __user *)(current_thread_info()->tp_value[0] +
					SVM_TCB_GOT_PA_OFFSET);
}
#else
static inline bool svm_era2_gotpa_active(void) { return false; }
#endif /* CONFIG_SVM */

/*
 * spec_era3-module-table §2.3: an era-3 mm takes handler and restorer as
 * plain entry PAs, has no GOT handoff, and gets the frame's two reserved
 * words written 0.  FDPIC_FUNCPTRS stays set for era 3, so the era decides.
 */
static inline bool svm_signal_era3(void)
{
#ifdef CONFIG_SVM
	return svm_era3_active();
#else
	return false;
#endif
}

/* Where get_sigframe() put the frame. */
struct sigframe_place {
	unsigned long sp;	/* the frame as the handler's sp: a PA under SVM */
	bool altstack;		/* SVM: the frame is on the sigaltstack */
};

#ifdef CONFIG_SVM
/*
 * The user VA of [@pa, @pa + @size) on a stack block of current, or NULL if
 * the range is not inside one block.  The CPU addresses a frame by PA (it
 * becomes sp); the kernel writes and reads it by VA through uaccess.
 */
static void __user *svm_sigframe_va(unsigned long pa, unsigned long size)
{
	struct mm_struct *mm = current->mm;
	unsigned long va;

	mmap_read_lock(mm);
	va = svm_stack_pa_to_va(mm, pa);
	if (va && svm_stack_range_va_to_pa(mm, va, size) != pa)
		va = 0;
	mmap_read_unlock(mm);
	return (void __user *)va;
}

/*
 * The syscall==0 delivery takes its D-278 root from ip iff the interrupted
 * PC is the return address of a returning svc (ip still holds the root the
 * site parked before loading the syscall number into r7): the halfword
 * before pc is svc 0, and the one before that does not start a 32-bit
 * encoding.  A fault reading the text answers no (r7 is the root).
 */
static bool svm_sigframe_pc_in_ip_window(const struct pt_regs *regs)
{
	unsigned long pc = regs->ARM_pc;
	u16 svc, before;

	if (!thumb_mode(regs) || (pc & 1) || pc < 4)
		return false;
	if (get_user(svc, (u16 __user *)(pc - 2)) ||
	    get_user(before, (u16 __user *)(pc - 4))) {
		atomic_long_inc(&svm_stats_sigframe_root_decode_faults);
		return false;
	}
	return svc == 0xDF00 && (before >> 11) < 0x1D;
}

static void svm_sigframe_remove(struct svm_sigframe_ledger *ledger,
				unsigned int i)
{
	memmove(&ledger->records[i], &ledger->records[i + 1],
		(ledger->count - i - 1) * sizeof(ledger->records[0]));
	ledger->count--;
	memset(&ledger->records[ledger->count], 0, sizeof(ledger->records[0]));
}

/* @a and @b lie in the same stack block of @mm.  Caller holds mmap_lock. */
static bool svm_same_stack_block(struct mm_struct *mm, unsigned long a,
				 unsigned long b)
{
	unsigned long lo = min(a, b), hi = max(a, b);
	unsigned long va = svm_stack_pa_to_va(mm, lo);

	return va && svm_stack_range_va_to_pa(mm, va, hi - lo + 1) == lo;
}

/*
 * A record is dead when its stack block is gone, or when it lies below the
 * live SP in the same block: frames nest downward, so a frame below the SP
 * was left by a siglongjmp.  The SP rule is off while any recorded frame
 * is on the altstack: an altstack carved out of another stack block, or
 * disarmed by SS_AUTODISARM, makes its handler's SP look like a deeper SP
 * of the block it lies in.
 */
void svm_sigframe_prune_dead(unsigned long sp)
{
	struct svm_sigframe_ledger *ledger = &current->svm_sigframes;
	struct mm_struct *mm = current->mm;
	bool by_sp = true;
	unsigned int i;

	if (!mm || !ledger->count)
		return;
	for (i = 0; i < ledger->count; i++)
		by_sp &= !ledger->records[i].altstack;

	mmap_read_lock(mm);
	for (i = 0; i < ledger->count;) {
		unsigned long frame = ledger->records[i].frame;

		if (!svm_stack_pa_to_va(mm, frame) ||
		    (by_sp && frame < sp && svm_same_stack_block(mm, frame, sp)))
			svm_sigframe_remove(ledger, i);
		else
			i++;
	}
	mmap_read_unlock(mm);
}

/* A fresh delivery reuses the altstack top: no older frame on [@lo, @hi) is live. */
static void svm_sigframe_drop_altstack(unsigned long lo, unsigned long hi)
{
	struct svm_sigframe_ledger *ledger = &current->svm_sigframes;
	unsigned int i;

	for (i = 0; i < ledger->count;) {
		const struct svm_sigframe_record *r = &ledger->records[i];

		if (r->altstack && r->frame >= lo && r->frame < hi)
			svm_sigframe_remove(ledger, i);
		else
			i++;
	}
}

static void svm_sigframe_record_delivery(const struct sigframe_place *place,
					 unsigned long interrupted_sp,
					 enum svm_sigframe_type type,
					 enum svm_sigframe_root_reg root_reg)
{
	struct svm_sigframe_ledger *ledger = &current->svm_sigframes;

	svm_sigframe_prune_dead(interrupted_sp);
	if (ledger->count == SVM_SIGFRAME_LEDGER_MAX) {
		ledger->overflow = true;
		atomic_long_inc(&svm_stats_sigframe_delivery_overflows);
		return;
	}
	ledger->records[ledger->count++] = (struct svm_sigframe_record) {
		.frame = place->sp,
		.type = type,
		.root_reg = root_reg,
		.altstack = place->altstack,
	};
}

/* sigreturn from the frame at @frame: drop its record, carry its root. */
static void svm_sigframe_consume(unsigned long frame)
{
	struct svm_sigframe_ledger *ledger = &current->svm_sigframes;
	unsigned int i;

	ledger->exit_root_reg_plus_one = 0;
	for (i = ledger->count; i-- > 0;) {
		if (ledger->records[i].frame == frame) {
			ledger->exit_root_reg_plus_one =
				ledger->records[i].root_reg + 1;
			/*
			 * The carry is valid for this sigreturn's exit only;
			 * TIF_NOTIFY_RESUME sends the exit through
			 * do_work_pending(), which clears it on every return.
			 */
			set_thread_flag(TIF_NOTIFY_RESUME);
			svm_sigframe_remove(ledger, i);
			return;
		}
	}
}
#else
static inline void __user *svm_sigframe_va(unsigned long pa, unsigned long size)
{
	return (void __user *)pa;
}
#endif /* CONFIG_SVM */

#ifdef CONFIG_IWMMXT

static int preserve_iwmmxt_context(struct iwmmxt_sigframe __user *frame)
{
	char kbuf[sizeof(*frame) + 8];
	struct iwmmxt_sigframe *kframe;
	int err = 0;

	/* the iWMMXt context must be 64 bit aligned */
	kframe = (struct iwmmxt_sigframe *)((unsigned long)(kbuf + 8) & ~7);

	if (test_thread_flag(TIF_USING_IWMMXT)) {
		kframe->magic = IWMMXT_MAGIC;
		kframe->size = IWMMXT_STORAGE_SIZE;
		iwmmxt_task_copy(current_thread_info(), &kframe->storage);
	} else {
		/*
		 * For bug-compatibility with older kernels, some space
		 * has to be reserved for iWMMXt even if it's not used.
		 * Set the magic and size appropriately so that properly
		 * written userspace can skip it reliably:
		 */
		*kframe = (struct iwmmxt_sigframe) {
			.magic = DUMMY_MAGIC,
			.size  = IWMMXT_STORAGE_SIZE,
		};
	}

	err = __copy_to_user(frame, kframe, sizeof(*kframe));

	return err;
}

static int restore_iwmmxt_context(char __user **auxp)
{
	struct iwmmxt_sigframe __user *frame =
		(struct iwmmxt_sigframe __user *)*auxp;
	char kbuf[sizeof(*frame) + 8];
	struct iwmmxt_sigframe *kframe;

	/* the iWMMXt context must be 64 bit aligned */
	kframe = (struct iwmmxt_sigframe *)((unsigned long)(kbuf + 8) & ~7);
	if (__copy_from_user(kframe, frame, sizeof(*frame)))
		return -1;

	/*
	 * For non-iWMMXt threads: a single iwmmxt_sigframe-sized dummy
	 * block is discarded for compatibility with setup_sigframe() if
	 * present, but we don't mandate its presence.  If some other
	 * magic is here, it's not for us:
	 */
	if (!test_thread_flag(TIF_USING_IWMMXT) &&
	    kframe->magic != DUMMY_MAGIC)
		return 0;

	if (kframe->size != IWMMXT_STORAGE_SIZE)
		return -1;

	if (test_thread_flag(TIF_USING_IWMMXT)) {
		if (kframe->magic != IWMMXT_MAGIC)
			return -1;

		iwmmxt_task_restore(current_thread_info(), &kframe->storage);
	}

	*auxp += IWMMXT_STORAGE_SIZE;
	return 0;
}

#endif

#ifdef CONFIG_VFP

static int preserve_vfp_context(struct vfp_sigframe __user *frame)
{
	struct vfp_sigframe kframe;
#ifdef CONFIG_ARM_M_FPMVE
	struct mve_sigframe kmve = {
		.magic = MVE_MAGIC,
		.size = MVE_STORAGE_SIZE,
	};
#endif
	int err = 0;

	memset(&kframe, 0, sizeof(kframe));
	kframe.magic = VFP_MAGIC;
	kframe.size = VFP_STORAGE_SIZE;

	err = vfp_preserve_user_clear_hwstate(&kframe.ufp, &kframe.ufp_exc);
	if (err)
		return err;

#ifdef CONFIG_ARM_M_FPMVE
	/* The V7M VFP code carries VPR in fpinst. */
	kmve.vpr = kframe.ufp_exc.fpinst;
	kframe.ufp_exc.fpinst = 0;
	if (__copy_to_user(frame + 1, &kmve, sizeof(kmve)))
		return -EFAULT;
#endif

	return __copy_to_user(frame, &kframe, sizeof(kframe));
}

static int restore_vfp_context(char __user **auxp)
{
	struct vfp_sigframe frame;
#ifdef CONFIG_ARM_M_FPMVE
	struct mve_sigframe mve;
#endif
	int err;

	err = __copy_from_user(&frame, *auxp, sizeof(frame));
	if (err)
		return err;

	if (frame.magic != VFP_MAGIC || frame.size != VFP_STORAGE_SIZE)
		return -EINVAL;

	*auxp += sizeof(frame);

#ifdef CONFIG_ARM_M_FPMVE
	err = __copy_from_user(&mve, *auxp, sizeof(mve));
	if (err)
		return err;
	if (mve.magic != MVE_MAGIC || mve.size != MVE_STORAGE_SIZE)
		return -EINVAL;
	*auxp += sizeof(mve);
	/* VPR and the VFP registers go back in one step, see fpmve.c. */
	frame.ufp_exc.fpinst = mve.vpr;
#endif

	return vfp_restore_user_hwstate(&frame.ufp, &frame.ufp_exc);
}

#endif

/*
 * Do a signal return; undo the signal stack.  These are aligned to 64-bit.
 */

static int restore_sigframe(struct pt_regs *regs, struct sigframe __user *sf)
{
	struct sigcontext context;
	char __user *aux;
	sigset_t set;
	int err;

	err = __copy_from_user(&set, &sf->uc.uc_sigmask, sizeof(set));
	if (err == 0)
		set_current_blocked(&set);

	err |= __copy_from_user(&context, &sf->uc.uc_mcontext, sizeof(context));
	if (err == 0) {
		regs->ARM_r0 = context.arm_r0;
		regs->ARM_r1 = context.arm_r1;
		regs->ARM_r2 = context.arm_r2;
		regs->ARM_r3 = context.arm_r3;
		regs->ARM_r4 = context.arm_r4;
		regs->ARM_r5 = context.arm_r5;
		regs->ARM_r6 = context.arm_r6;
		regs->ARM_r7 = context.arm_r7;
		regs->ARM_r8 = context.arm_r8;
		regs->ARM_r9 = context.arm_r9;
		regs->ARM_r10 = context.arm_r10;
		regs->ARM_fp = context.arm_fp;
		regs->ARM_ip = context.arm_ip;
		regs->ARM_sp = context.arm_sp;
		regs->ARM_lr = context.arm_lr;
		regs->ARM_pc = context.arm_pc;
		regs->ARM_cpsr = context.arm_cpsr;
	}

	err |= !valid_user_regs(regs);

	aux = (char __user *) sf->uc.uc_regspace;
#ifdef CONFIG_IWMMXT
	if (err == 0)
		err |= restore_iwmmxt_context(&aux);
#endif
#ifdef CONFIG_VFP
	if (err == 0)
		err |= restore_vfp_context(&aux);
#endif

#ifdef CONFIG_SVM
	/* §2.4: republish the interrupted GOT into the TCB; failure is a bad frame. */
	if (err == 0 && svm_era2_gotpa_active()) {
		unsigned long saved;

		if (__get_user(saved, &sf->svm_saved_got_pa) ||
		    put_user(saved, svm_tcb_got_word()))
			return 1;
	}
#endif

	return err;
}

asmlinkage int sys_sigreturn(struct pt_regs *regs)
{
	struct sigframe __user *frame;
	unsigned long frame_pa = regs->ARM_sp;

	/* Always make any pending restarted system calls return -EINTR */
	current->restart_block.fn = do_no_restart_syscall;

	/*
	 * Since we stacked the signal on a 64-bit boundary,
	 * then 'sp' should be word aligned here.  If it's
	 * not, then the user is trying to mess with us.
	 */
	if (regs->ARM_sp & 7)
		goto badframe;

	frame = svm_sigframe_va(frame_pa, sizeof(*frame));

	if (!frame || !access_ok(frame, sizeof (*frame)))
		goto badframe;

	if (restore_sigframe(regs, frame))
		goto badframe;

#ifdef CONFIG_SVM
	svm_sigframe_consume(frame_pa);
#endif

	return regs->ARM_r0;

badframe:
	force_sig(SIGSEGV);
	return 0;
}

asmlinkage int sys_rt_sigreturn(struct pt_regs *regs)
{
	struct rt_sigframe __user *frame;
	unsigned long frame_pa = regs->ARM_sp;

	/* Always make any pending restarted system calls return -EINTR */
	current->restart_block.fn = do_no_restart_syscall;

	/*
	 * Since we stacked the signal on a 64-bit boundary,
	 * then 'sp' should be word aligned here.  If it's
	 * not, then the user is trying to mess with us.
	 */
	if (regs->ARM_sp & 7)
		goto badframe;

	frame = svm_sigframe_va(frame_pa, sizeof(*frame));

	if (!frame || !access_ok(frame, sizeof (*frame)))
		goto badframe;

	if (restore_sigframe(regs, &frame->sig))
		goto badframe;

	if (restore_altstack(&frame->sig.uc.uc_stack))
		goto badframe;

#ifdef CONFIG_SVM
	svm_sigframe_consume(frame_pa);
#endif

	return regs->ARM_r0;

badframe:
	force_sig(SIGSEGV);
	return 0;
}

static int
setup_sigframe(struct sigframe __user *sf, struct pt_regs *regs, sigset_t *set)
{
	struct aux_sigframe __user *aux;
	struct sigcontext context;
	int err = 0;

	context = (struct sigcontext) {
		.arm_r0        = regs->ARM_r0,
		.arm_r1        = regs->ARM_r1,
		.arm_r2        = regs->ARM_r2,
		.arm_r3        = regs->ARM_r3,
		.arm_r4        = regs->ARM_r4,
		.arm_r5        = regs->ARM_r5,
		.arm_r6        = regs->ARM_r6,
		.arm_r7        = regs->ARM_r7,
		.arm_r8        = regs->ARM_r8,
		.arm_r9        = regs->ARM_r9,
		.arm_r10       = regs->ARM_r10,
		.arm_fp        = regs->ARM_fp,
		.arm_ip        = regs->ARM_ip,
		.arm_sp        = regs->ARM_sp,
		.arm_lr        = regs->ARM_lr,
		.arm_pc        = regs->ARM_pc,
		.arm_cpsr      = regs->ARM_cpsr,

		.trap_no       = current->thread.trap_no,
		.error_code    = current->thread.error_code,
		.fault_address = current->thread.address,
		.oldmask       = set->sig[0],
	};

	err |= __copy_to_user(&sf->uc.uc_mcontext, &context, sizeof(context));

	err |= __copy_to_user(&sf->uc.uc_sigmask, set, sizeof(*set));

	aux = (struct aux_sigframe __user *) sf->uc.uc_regspace;
#ifdef CONFIG_IWMMXT
	if (err == 0)
		err |= preserve_iwmmxt_context(&aux->iwmmxt);
#endif
#ifdef CONFIG_VFP
	if (err == 0)
		err |= preserve_vfp_context(&aux->vfp);
#endif
	err |= put_user(0, &aux->end_magic);

	return err;
}

static inline void __user *
get_sigframe(struct ksignal *ksig, struct pt_regs *regs, int framesize,
	     struct sigframe_place *place)
{
	unsigned long sp = sigsp(regs->ARM_sp, ksig);
	void __user *frame;

	/*
	 * ATPCS B01 mandates 8-byte alignment
	 */
	place->sp = (sp - framesize) & ~7;
#ifdef CONFIG_SVM
	place->altstack = sp != regs->ARM_sp || on_sig_stack(regs->ARM_sp);
	if (sp != regs->ARM_sp)
		svm_sigframe_drop_altstack(sp - current->sas_ss_size, sp);
#endif
	frame = svm_sigframe_va(place->sp, framesize);

	/*
	 * Check that we can actually write to the signal frame.
	 */
	if (!access_ok(frame, framesize))
		frame = NULL;

	return frame;
}

static int
setup_return(struct pt_regs *regs, struct ksignal *ksig,
	     unsigned long __user *rc, void __user *frame,
	     const struct sigframe_place *place,
	     enum svm_sigframe_type sigframe_type,
	     enum svm_sigframe_root_reg root_reg)
{
	unsigned long handler = (unsigned long)ksig->ka.sa.sa_handler;
	unsigned long handler_fdpic_GOT = 0;
	unsigned long retcode;
	unsigned int idx, thumb = 0;
	unsigned long cpsr = regs->ARM_cpsr & ~(PSR_f | PSR_E_BIT);
	bool fdpic = IS_ENABLED(CONFIG_BINFMT_ELF_FDPIC) &&
		     (current->personality & FDPIC_FUNCPTRS);
	/* §2.4: era 2 hands the GOT over through the TCB, not through r9. */
	bool era2_gotpa = fdpic && svm_era2_gotpa_active();
	/* era3 §2.3: no descriptors, no GOT handoff (the mm's era, not fdpic). */
	bool era3 = svm_signal_era3();
#ifdef CONFIG_SVM_D278_ABI
	/* setup_sigframe() has already saved BOTH interrupted registers. */
	unsigned long interrupted_root = svm_sigframe_chain_root(
		regs->ARM_r7, regs->ARM_ip, root_reg);
#endif
#ifdef CONFIG_SVM
	/* The live SP before ARM_sp is pointed at the frame below. */
	unsigned long interrupted_sp = regs->ARM_sp;
#endif

	/* era3 §2.3 (a): sa_handler is already the entry PA. */
	if (fdpic && !era3) {
		unsigned long __user *fdpic_func_desc =
					(unsigned long __user *)handler;
		if (get_user(handler, &fdpic_func_desc[0]) ||
		    get_user(handler_fdpic_GOT, &fdpic_func_desc[1]))
			return 1;
	}

	if (IS_ENABLED(CONFIG_CPU_ENDIAN_BE8))
		cpsr |= PSR_E_BIT;

	/*
	 * Maybe we need to deliver a 32-bit signal to a 26-bit task.
	 */
	if (ksig->ka.sa.sa_flags & SA_THIRTYTWO)
		cpsr = (cpsr & ~MODE_MASK) | USR_MODE;

#ifdef CONFIG_ARM_THUMB
	if (elf_hwcap & HWCAP_THUMB) {
		/*
		 * The LSB of the handler determines if we're going to
		 * be using THUMB or ARM mode for this signal handler.
		 */
		thumb = handler & 1;

		/*
		 * Clear the If-Then Thumb-2 execution state.  ARM spec
		 * requires this to be all 000s in ARM mode.  Snapdragon
		 * S4/Krait misbehaves on a Thumb=>ARM signal transition
		 * without this.
		 *
		 * We must do this whenever we are running on a Thumb-2
		 * capable CPU, which includes ARMv6T2.  However, we elect
		 * to always do this to simplify the code; this field is
		 * marked UNK/SBZP for older architectures.
		 */
		cpsr &= ~PSR_IT_MASK;

		if (thumb) {
			cpsr |= PSR_T_BIT;
		} else
			cpsr &= ~PSR_T_BIT;
	}
#endif

	if (ksig->ka.sa.sa_flags & SA_RESTORER) {
		retcode = (unsigned long)ksig->ka.sa.sa_restorer;
		/*
		 * era3 §2.3 (b): sa_restorer is a plain entry PA, entered
		 * directly -- no restorer_fd[0] read, no bounce thunk.
		 */
		if (fdpic && !era3) {
#if !defined(CONFIG_MMU) || defined(CONFIG_SVM)
			/*
			 * NoMMU or SVM + W^X: there is no sigpage the CPU can
			 * run, so the FDPIC bounce thunk would have to live in
			 * frame->retcode[] on the user stack -- and the stack
			 * is not executable.  The thunk does nothing but load
			 * the restorer's function descriptor (code, GOT) and
			 * branch to it, so do the descriptor load here and
			 * enter the restorer directly in its own executable
			 * text mapping.
			 *
			 * r9 is deliberately left pointing at the handler's
			 * GOT: the restorer is a leaf syscall stub
			 * (mov r7,#__NR_sigreturn; svc 0) and never touches
			 * it, and sys_sigreturn restores the whole register
			 * set from the frame anyway.
			 */
			unsigned long __user *restorer_fd =
					(unsigned long __user *)retcode;
			unsigned long restorer_code;

			if (__get_user(restorer_code, &restorer_fd[0]))
				return 1;
			retcode = restorer_code;
#else
			/*
			 * We need code to load the function descriptor.
			 * That code follows the standard sigreturn code
			 * (6 words), and is made of 3 + 2 words for each
			 * variant. The 4th copied word is the actual FD
			 * address that the assembly code expects.
			 */
			idx = 6 + thumb * 3;
			if (ksig->ka.sa.sa_flags & SA_SIGINFO)
				idx += 5;
			scoped_user_write_access_size(rc, 4 * sizeof(*rc), efault) {
				unsafe_put_user(sigreturn_codes[idx],   rc,   efault);
				unsafe_put_user(sigreturn_codes[idx+1], rc+1, efault);
				unsafe_put_user(sigreturn_codes[idx+2], rc+2, efault);
				unsafe_put_user(retcode,                rc+3, efault);
			}
			goto rc_finish;
#endif
		}
	} else {
		idx = thumb << 1;
		if (ksig->ka.sa.sa_flags & SA_SIGINFO)
			idx += 3;

		/*
		 * Put the sigreturn code on the stack no matter which return
		 * mechanism we use in order to remain ABI compliant
		 */
		scoped_user_write_access_size(rc, 2 * sizeof(*rc), efault) {
			unsafe_put_user(sigreturn_codes[idx],   rc,   efault);
			unsafe_put_user(sigreturn_codes[idx+1], rc+1, efault);
		}

rc_finish: __maybe_unused;
#ifdef CONFIG_MMU
		if (cpsr & MODE32_BIT) {
			struct mm_struct *mm = current->mm;

			/*
			 * 32-bit code can use the signal return page
			 * except when the MPU has protected the vectors
			 * page from PL0
			 */
			retcode = mm->context.sigpage + signal_return_offset +
				  (idx << 2) + thumb;
		} else
#endif
		{
			/* rc as the CPU sees it, in the frame at place->sp. */
			unsigned long rc_cpu = place->sp +
				((unsigned long)rc - (unsigned long)frame);

			/*
			 * Ensure that the instruction cache sees
			 * the return code written onto the stack.
			 */
			flush_icache_range(rc_cpu, rc_cpu + 3 * sizeof(*rc));

			retcode = rc_cpu + thumb;
		}
	}

#ifdef CONFIG_SVM
	/*
	 * spec_fdpic-pa-tls §2.4: save the TCB's __got_pa in the frame and
	 * publish the handler's GOT there; r9 keeps naming the TCB.  A failed
	 * access fails the delivery.
	 */
	if (era2_gotpa) {
		unsigned long saved;

		if (get_user(saved, svm_tcb_got_word()) ||
		    __put_user(saved, rc + 4) || __put_user(0UL, rc + 5) ||
		    put_user(handler_fdpic_GOT, svm_tcb_got_word()))
			return 1;
	}
#endif
#ifdef CONFIG_SVM
	/* era3 §2.3 (c): the two reserved frame words are written 0. */
	if (era3 && (__put_user(0UL, rc + 4) || __put_user(0UL, rc + 5)))
		return 1;
#endif

#ifdef CONFIG_SVM
	/* Every step that can fail the delivery is above this point. */
	svm_sigframe_record_delivery(place, interrupted_sp, sigframe_type,
				     root_reg);
#endif

	regs->ARM_r0 = ksig->sig;
	regs->ARM_sp = place->sp;
	regs->ARM_lr = retcode;
	regs->ARM_pc = handler;
	/*
	 * §2.4: era 2 deletes this write -- r9 is the thread-constant TCB
	 * pointer, and the handler takes its GOT from the TCB word published
	 * above.  Era 0/1 keep it verbatim.  era3 §2.3 (d): era 3 never writes
	 * r9 either (the thread-constant TCB; the handler loads its own GOT
	 * from MT[id]).
	 */
	if (fdpic && !era2_gotpa && !era3)
		regs->ARM_r9 = handler_fdpic_GOT;
	regs->ARM_cpsr = cpsr;

#ifdef CONFIG_SVM_D278_ABI
	/*
	 * The handler's first D-278 prologue saves this live r7 as its link.
	 * On a syscall return the interrupted r7 contains the syscall number,
	 * while ip contains the parked root; otherwise the root is r7.  This
	 * also seeds a nested handler from its own interrupted chain.  The
	 * saved sigcontext above retains the original r7 and ip for sigreturn.
	 */
	regs->ARM_r7 = interrupted_root;
#endif

	return 0;

efault:
	return 1;
}

static int
setup_frame(struct ksignal *ksig, sigset_t *set, struct pt_regs *regs,
	    enum svm_sigframe_root_reg root_reg)
{
	struct sigframe_place place;
	struct sigframe __user *frame = get_sigframe(ksig, regs, sizeof(*frame),
						     &place);
	int err = 0;

	if (!frame)
		return 1;

	/*
	 * Set uc.uc_flags to a value which sc.trap_no would never have.
	 */
	err = put_user(0x5ac3c35a, &frame->uc.uc_flags);

	err |= setup_sigframe(frame, regs, set);
	if (err == 0)
		err = setup_return(regs, ksig, frame->retcode, frame, &place,
				   SVM_SIGFRAME_LEGACY, root_reg);

	return err;
}

static int
setup_rt_frame(struct ksignal *ksig, sigset_t *set, struct pt_regs *regs,
	       enum svm_sigframe_root_reg root_reg)
{
	struct sigframe_place place;
	struct rt_sigframe __user *frame = get_sigframe(ksig, regs,
							sizeof(*frame), &place);
	int err = 0;

	if (!frame)
		return 1;

	err |= copy_siginfo_to_user(&frame->info, &ksig->info);

	scoped_user_write_access(frame, efault) {
		unsafe_put_user(0, &frame->sig.uc.uc_flags, efault);
		unsafe_put_user(NULL, &frame->sig.uc.uc_link, efault);
	}

	err |= __save_altstack(&frame->sig.uc.uc_stack, regs->ARM_sp);
	err |= setup_sigframe(&frame->sig, regs, set);
	if (err == 0)
		err = setup_return(regs, ksig, frame->sig.retcode, frame, &place,
				   SVM_SIGFRAME_RT, root_reg);

	if (err == 0) {
		/*
		 * For realtime signals we must also set the second and third
		 * arguments for the signal handler.
		 *   -- Peter Maydell <pmaydell@chiark.greenend.org.uk> 2000-12-06
		 */
		/* As the handler addresses the frame: through its sp. */
		regs->ARM_r1 = place.sp + offsetof(struct rt_sigframe, info);
		regs->ARM_r2 = place.sp + offsetof(struct rt_sigframe, sig.uc);
	}

	return err;

efault:
	return -EFAULT;
}

/*
 * OK, we're invoking a handler
 */	
static void handle_signal(struct ksignal *ksig, struct pt_regs *regs,
			  int syscall)
{
	sigset_t *oldset = sigmask_to_save();
	enum svm_sigframe_root_reg root_reg = SVM_SIGFRAME_ROOT_R7;
	int ret;

	if (syscall) {
		root_reg = SVM_SIGFRAME_ROOT_IP;
#ifdef CONFIG_SVM
	} else if (current->svm_sigframes.exit_root_reg_plus_one) {
		root_reg = current->svm_sigframes.exit_root_reg_plus_one - 1;
		atomic_long_inc(&svm_stats_sigframe_root_carry);
	} else if (svm_sigframe_pc_in_ip_window(regs)) {
		root_reg = SVM_SIGFRAME_ROOT_IP_WINDOW;
		atomic_long_inc(&svm_stats_sigframe_root_window);
#endif
	}
#ifdef CONFIG_SVM
	/* The carry describes the context replaced by this delivery only. */
	current->svm_sigframes.exit_root_reg_plus_one = 0;
#endif

	/*
	 * Perform fixup for the pre-signal frame.
	 */
	rseq_signal_deliver(ksig, regs);

	/*
	 * Set up the stack frame
	 */
	if (ksig->ka.sa.sa_flags & SA_SIGINFO)
		ret = setup_rt_frame(ksig, oldset, regs, root_reg);
	else
		ret = setup_frame(ksig, oldset, regs, root_reg);

	/*
	 * Check that the resulting registers are actually sane.
	 */
	ret |= !valid_user_regs(regs);

	signal_setup_done(ret, ksig, 0);
}

/*
 * Note that 'init' is a special process: it doesn't get signals it doesn't
 * want to handle. Thus you cannot kill init even with a SIGKILL even by
 * mistake.
 *
 * Note that we go through the signals twice: once to check the signals that
 * the kernel can handle, and then we build all the user-level signal handling
 * stack-frames in one go after that.
 */
static int do_signal(struct pt_regs *regs, int syscall)
{
	unsigned int retval = 0, continue_addr = 0, restart_addr = 0;
	struct ksignal ksig;
	int restart = 0;

	/*
	 * If we were from a system call, check for system call restarting...
	 */
	if (syscall) {
		continue_addr = regs->ARM_pc;
		restart_addr = continue_addr - (thumb_mode(regs) ? 2 : 4);
		retval = regs->ARM_r0;

		/*
		 * Prepare for system call restart.  We do this here so that a
		 * debugger will see the already changed PSW.
		 */
		switch (retval) {
		case -ERESTART_RESTARTBLOCK:
			restart -= 2;
			fallthrough;
		case -ERESTARTNOHAND:
		case -ERESTARTSYS:
		case -ERESTARTNOINTR:
			restart++;
			regs->ARM_r0 = regs->ARM_ORIG_r0;
			regs->ARM_pc = restart_addr;
			break;
		}
	}

	/*
	 * Get the signal to deliver.  When running under ptrace, at this
	 * point the debugger may change all our registers ...
	 */
	/*
	 * Depending on the signal settings we may need to revert the
	 * decision to restart the system call.  But skip this if a
	 * debugger has chosen to restart at a different PC.
	 */
	if (get_signal(&ksig)) {
		/* handler */
		if (unlikely(restart) && regs->ARM_pc == restart_addr) {
			if (retval == -ERESTARTNOHAND ||
			    retval == -ERESTART_RESTARTBLOCK
			    || (retval == -ERESTARTSYS
				&& !(ksig.ka.sa.sa_flags & SA_RESTART))) {
				regs->ARM_r0 = -EINTR;
				regs->ARM_pc = continue_addr;
			}
		}
		handle_signal(&ksig, regs, syscall);
	} else {
		/* no handler */
		restore_saved_sigmask();
		if (unlikely(restart) && regs->ARM_pc == restart_addr) {
			regs->ARM_pc = continue_addr;
			return restart;
		}
	}
	return 0;
}

asmlinkage int
do_work_pending(struct pt_regs *regs, unsigned int thread_flags, int syscall)
{
	/*
	 * The assembly code enters us with IRQs off, but it hasn't
	 * informed the tracing code of that for efficiency reasons.
	 * Update the trace code with the current status.
	 */
	trace_hardirqs_off();
	do {
		if (likely(thread_flags & _TIF_NEED_RESCHED)) {
			schedule();
		} else {
			if (unlikely(!user_mode(regs))) {
#ifdef CONFIG_SVM
				/* L-53 X-1: no exit keeps the sigreturn carry. */
				current->svm_sigframes.exit_root_reg_plus_one = 0;
#endif
				return 0;
			}
			local_irq_enable();
			if (thread_flags & _TIF_SVM_PEND) {
				/*
				 * An access the MPU stopped and its handler
				 * could not settle without sleeping: let the mm
				 * fault it in now, ahead of the signal branch,
				 * so that it runs against the faulting frame.
				 */
				clear_thread_flag(TIF_SVM_PEND);
#ifdef CONFIG_SVM_FAULT_HANDLER
				{
					struct svm_pending_op *op =
						&current->svm_pending_op;
					unsigned int kind = op->kind;

					op->kind = SVM_PEND_NONE;
					if (!fatal_signal_pending(current))
						pmsav8_svm_resume_work(op, kind);
				}
#endif
			} else if (thread_flags & (_TIF_SIGPENDING | _TIF_NOTIFY_SIGNAL)) {
				int restart = do_signal(regs, syscall);
				if (unlikely(restart)) {
					/*
					 * Restart without handlers.
					 * Deal with it without leaving
					 * the kernel space.
					 */
#ifdef CONFIG_SVM
					current->svm_sigframes.exit_root_reg_plus_one = 0;
#endif
					return restart;
				}
				syscall = 0;
			} else if (thread_flags & _TIF_UPROBE) {
				uprobe_notify_resume(regs);
			} else if (IS_ENABLED(CONFIG_ARM_M_FPMVE) &&
				   (thread_flags & _TIF_FOREIGN_FPSTATE)) {
				fpmve_restore_current();
			} else {
				resume_user_mode_work(regs);
			}
		}
		local_irq_disable();
		thread_flags = read_thread_flags();
	} while (thread_flags & _TIF_WORK_MASK);
#ifdef CONFIG_SVM
	current->svm_sigframes.exit_root_reg_plus_one = 0;
#endif
	return 0;
}

struct page *get_signal_page(void)
{
	unsigned long ptr;
	unsigned offset;
	struct page *page;
	void *addr;

	page = alloc_pages(GFP_KERNEL, 0);

	if (!page)
		return NULL;

	addr = page_address(page);

	/* Poison the entire page */
	memset32(addr, __opcode_to_mem_arm(0xe7fddef1),
		 PAGE_SIZE / sizeof(u32));

	/* Give the signal return code some randomness */
	offset = 0x200 + (get_random_u16() & 0x7fc);
	signal_return_offset = offset;

	/* Copy signal return handlers into the page */
	memcpy(addr + offset, sigreturn_codes, sizeof(sigreturn_codes));

	/* Flush out all instructions in this page */
	ptr = (unsigned long)addr;
	flush_icache_range(ptr, ptr + PAGE_SIZE);

	return page;
}

#ifdef CONFIG_DEBUG_RSEQ
asmlinkage void do_rseq_syscall(struct pt_regs *regs)
{
	rseq_syscall(regs);
}
#endif

/*
 * Compile-time assertions for siginfo_t offsets. Check NSIG* as well, as
 * changes likely come with new fields that should be added below.
 */
static_assert(NSIGILL	== 11);
static_assert(NSIGFPE	== 15);
static_assert(NSIGSEGV	== 10);
static_assert(NSIGBUS	== 5);
static_assert(NSIGTRAP	== 6);
static_assert(NSIGCHLD	== 6);
static_assert(NSIGSYS	== 2);
static_assert(sizeof(siginfo_t) == 128);
static_assert(__alignof__(siginfo_t) == 4);
static_assert(offsetof(siginfo_t, si_signo)	== 0x00);
static_assert(offsetof(siginfo_t, si_errno)	== 0x04);
static_assert(offsetof(siginfo_t, si_code)	== 0x08);
static_assert(offsetof(siginfo_t, si_pid)	== 0x0c);
static_assert(offsetof(siginfo_t, si_uid)	== 0x10);
static_assert(offsetof(siginfo_t, si_tid)	== 0x0c);
static_assert(offsetof(siginfo_t, si_overrun)	== 0x10);
static_assert(offsetof(siginfo_t, si_status)	== 0x14);
static_assert(offsetof(siginfo_t, si_utime)	== 0x18);
static_assert(offsetof(siginfo_t, si_stime)	== 0x1c);
static_assert(offsetof(siginfo_t, si_value)	== 0x14);
static_assert(offsetof(siginfo_t, si_int)	== 0x14);
static_assert(offsetof(siginfo_t, si_ptr)	== 0x14);
static_assert(offsetof(siginfo_t, si_addr)	== 0x0c);
static_assert(offsetof(siginfo_t, si_addr_lsb)	== 0x10);
static_assert(offsetof(siginfo_t, si_lower)	== 0x14);
static_assert(offsetof(siginfo_t, si_upper)	== 0x18);
static_assert(offsetof(siginfo_t, si_pkey)	== 0x14);
static_assert(offsetof(siginfo_t, si_perf_data)	== 0x10);
static_assert(offsetof(siginfo_t, si_perf_type)	== 0x14);
static_assert(offsetof(siginfo_t, si_perf_flags) == 0x18);
static_assert(offsetof(siginfo_t, si_band)	== 0x0c);
static_assert(offsetof(siginfo_t, si_fd)	== 0x10);
static_assert(offsetof(siginfo_t, si_call_addr)	== 0x0c);
static_assert(offsetof(siginfo_t, si_syscall)	== 0x10);
static_assert(offsetof(siginfo_t, si_arch)	== 0x14);
