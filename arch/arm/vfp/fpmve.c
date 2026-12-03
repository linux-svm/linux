// SPDX-License-Identifier: GPL-2.0-only
/*
 * FP and MVE context for Arm M-profile.
 *
 * FP state lives in thread_info. A task gets it with its first FP instruction
 * (a NOCP UsageFault, TIF_USING_FPMVE). After that the registers belong to
 * fpmve_owner: a context switch saves nothing, it only marks the incoming task
 * TIF_FOREIGN_FPSTATE when it is not the owner, and do_work_pending() swaps the
 * state in before that task returns to user space. Kernel threads and tasks
 * without FP state in between cost nothing, and a task that comes back to an
 * untouched FPU reloads nothing.
 *
 * CP10/CP11 are enabled only for tasks with FP state, so another task's values
 * left in the registers cannot be read: its first FP instruction traps first.
 *
 * FPCCR.ASPEN and LSPEN stay set, so the hardware reserves an extended frame on
 * exception entry but does not store it, and the exception exit path never lets
 * it load one (see v7m_exception_slow_exit). Interrupt latency does not depend
 * on FP use, and nothing here depends on the user stack.
 *
 * Everything here works on S0-S31, so it fits a single-precision FPU as well.
 */
#include <linux/init.h>
#include <linux/io.h>
#include <linux/irqflags.h>
#include <linux/preempt.h>
#include <linux/sched.h>
#include <linux/string.h>

#include <asm/elf.h>
#include <asm/hwcap.h>
#include <asm/thread_info.h>
#include <asm/thread_notify.h>
#include <asm/user.h>
#include <asm/v7m.h>

#define FPSCR_LTPSIZE_MASK	(7 << 16)
#define FPSCR_LTPSIZE_NONE	(4 << 16)
#define VPR_MASK		0x00ffffff

static bool fpmve_present __ro_after_init;
static struct thread_info *fpmve_owner;	/* whose state the registers hold */
static bool fpmve_has_mve __ro_after_init;
static u32 fpmve_default_fpscr __ro_after_init;

static void fpmve_set_access(bool on)
{
	void __iomem *scb = BASEADDR_V7M_SCB;
	u32 cpacr = readl_relaxed(scb + V7M_SCB_CPACR);

	cpacr &= ~V7M_SCB_CPACR_FP;
	if (on)
		cpacr |= V7M_SCB_CPACR_FP;
	writel_relaxed(cpacr, scb + V7M_SCB_CPACR);
	isb();
}

/*
 * With ASPEN set, an FP instruction here would reset FPSCR and VPR first. With
 * LSPACT set, it would store S0-S15 to the frame of an earlier exception.
 */
static void fpmve_begin(void)
{
	void __iomem *scb = BASEADDR_V7M_SCB;
	u32 fpccr = readl_relaxed(scb + V7M_SCB_FPCCR);

	fpccr &= ~(V7M_SCB_FPCCR_ASPEN | V7M_SCB_FPCCR_LSPACT);
	writel_relaxed(fpccr, scb + V7M_SCB_FPCCR);
	isb();
}

static void fpmve_end(void)
{
	void __iomem *scb = BASEADDR_V7M_SCB;
	u32 fpccr = readl_relaxed(scb + V7M_SCB_FPCCR);

	writel_relaxed(fpccr | V7M_SCB_FPCCR_ASPEN, scb + V7M_SCB_FPCCR);
	isb();
}

/* Callers keep IRQs off, so nothing else moves the registers meanwhile. */
static void fpmve_save(struct thread_info *ti)
{
	struct vfp_hard_struct *hw = &ti->vfpstate.hard;

	fpmve_begin();
	asm volatile(".fpu	fpv4-sp-d16\n"
		     "vstmia	%1, {s0-s31}\n"
		     "vmrs	%0, fpscr\n"
		     : "=r" (hw->fpscr)
		     : "r" (hw->fpregs)
		     : "memory");
	if (fpmve_has_mve)
		asm volatile("mrc p10, 7, %0, c12, c0, 0" : "=r" (hw->vpr));
	fpmve_end();
}

static void fpmve_load(struct thread_info *ti)
{
	struct vfp_hard_struct *hw = &ti->vfpstate.hard;

	fpmve_begin();
	asm volatile(".fpu	fpv4-sp-d16\n"
		     "vldmia	%0, {s0-s31}\n"
		     "vmsr	fpscr, %1\n"
		     : /* no outputs */
		     : "r" (hw->fpregs), "r" (hw->fpscr)
		     : "memory");
	if (fpmve_has_mve)
		asm volatile("mcr p10, 7, %0, c12, c0, 0" : : "r" (hw->vpr));
	fpmve_end();
}

/* Put ti's state in the registers, saving the owner's first. */
static void fpmve_take(struct thread_info *ti)
{
	unsigned long flags;

	local_irq_save(flags);
	if (fpmve_owner != ti) {
		if (fpmve_owner)
			fpmve_save(fpmve_owner);
		fpmve_load(ti);
		fpmve_owner = ti;
	}
	clear_ti_thread_flag(ti, TIF_FOREIGN_FPSTATE);
	local_irq_restore(flags);
}

void fpmve_restore_current(void)
{
	fpmve_take(current_thread_info());
}

static void fpmve_flush_thread(struct thread_info *ti)
{
	struct vfp_hard_struct *hw = &ti->vfpstate.hard;

	if (fpmve_owner == ti)
		fpmve_owner = NULL;
	clear_ti_thread_flag(ti, TIF_FOREIGN_FPSTATE);
	if (test_and_clear_ti_thread_flag(ti, TIF_USING_FPMVE))
		fpmve_set_access(false);
	memset(hw, 0, sizeof(*hw));
	hw->fpscr = fpmve_default_fpscr;
}

static int fpmve_notifier(struct notifier_block *self, unsigned long cmd,
			  void *v)
{
	struct thread_info *ti = v, *cur = current_thread_info();
	bool from, to;

	switch (cmd) {
	case THREAD_NOTIFY_SWITCH:
		/* CP10 is open exactly when current has FP state. */
		from = test_ti_thread_flag(cur, TIF_USING_FPMVE);
		to = test_ti_thread_flag(ti, TIF_USING_FPMVE);
		if (from != to)
			fpmve_set_access(to);
		if (to && fpmve_owner != ti)
			set_ti_thread_flag(ti, TIF_FOREIGN_FPSTATE);
		break;

	case THREAD_NOTIFY_FLUSH:
		fpmve_flush_thread(ti);
		break;

	case THREAD_NOTIFY_EXIT:
		if (fpmve_owner == ti)
			fpmve_owner = NULL;
		break;

	case THREAD_NOTIFY_COPY:
		vfp_sync_hwstate(cur);
		ti->vfpstate = cur->vfpstate;
		break;
	}

	return NOTIFY_DONE;
}

static struct notifier_block fpmve_notifier_block = {
	.notifier_call	= fpmve_notifier,
};

bool fpmve_handle_nocp(void)
{
	struct thread_info *ti = current_thread_info();

	/* Set already means this NOCP is for another coprocessor. */
	if (!fpmve_present || test_ti_thread_flag(ti, TIF_USING_FPMVE))
		return false;

	set_ti_thread_flag(ti, TIF_USING_FPMVE);
	fpmve_set_access(true);
	fpmve_take(ti);
	return true;
}

/* Make ti's thread_info current; the owner need not be the running task. */
void vfp_sync_hwstate(struct thread_info *ti)
{
	unsigned long flags;

	local_irq_save(flags);
	if (fpmve_owner == ti)
		fpmve_save(ti);
	local_irq_restore(flags);
}

/* ti's thread_info changed: drop the register copy, reload on user return. */
void vfp_flush_hwstate(struct thread_info *ti)
{
	unsigned long flags;

	local_irq_save(flags);
	if (fpmve_owner == ti)
		fpmve_owner = NULL;
	if (test_ti_thread_flag(ti, TIF_USING_FPMVE))
		set_ti_thread_flag(ti, TIF_FOREIGN_FPSTATE);
	local_irq_restore(flags);
}

/*
 * Preemption stays off so that the owner does not change between the sync and
 * the flush. fpinst carries VPR between these helpers and signal.c.
 */
int vfp_preserve_user_clear_hwstate(struct user_vfp *ufp,
				    struct user_vfp_exc *ufp_exc)
{
	struct thread_info *ti = current_thread_info();
	struct vfp_hard_struct *hw = &ti->vfpstate.hard;

	preempt_disable();
	vfp_sync_hwstate(ti);
	memcpy(&ufp->fpregs, &hw->fpregs, sizeof(hw->fpregs));
	ufp->fpscr = hw->fpscr;
	ufp_exc->fpinst = hw->vpr;

	/* The handler must not start inside a predicated block or loop. */
	hw->vpr = 0;
	hw->fpscr = (hw->fpscr & ~FPSCR_LTPSIZE_MASK) |
		    (fpmve_default_fpscr & FPSCR_LTPSIZE_MASK);
	vfp_flush_hwstate(ti);
	preempt_enable();
	return 0;
}

int vfp_restore_user_hwstate(struct user_vfp *ufp, struct user_vfp_exc *ufp_exc)
{
	struct thread_info *ti = current_thread_info();
	struct vfp_hard_struct *hw = &ti->vfpstate.hard;

	preempt_disable();
	memcpy(&hw->fpregs, &ufp->fpregs, sizeof(hw->fpregs));
	hw->fpscr = ufp->fpscr;
	hw->vpr = ufp_exc->fpinst & VPR_MASK;
	vfp_flush_hwstate(ti);
	preempt_enable();
	return 0;
}

static int __init fpmve_init(void)
{
	void __iomem *scb = BASEADDR_V7M_SCB;
	u32 fpccr;

	if (!(readl_relaxed(scb + V7M_SCB_MVFR0) & V7M_SCB_MVFR0_SP))
		return 0;

	fpmve_has_mve = readl_relaxed(scb + V7M_SCB_MVFR1) & V7M_SCB_MVFR1_MVE;
	fpmve_default_fpscr = readl_relaxed(scb + V7M_SCB_FPDSCR);

	/* A boot stage may have left the FPU open or lazy stacking off. */
	fpmve_set_access(false);
	fpccr = readl_relaxed(scb + V7M_SCB_FPCCR);
	writel_relaxed(fpccr | V7M_SCB_FPCCR_ASPEN | V7M_SCB_FPCCR_LSPEN,
		       scb + V7M_SCB_FPCCR);
	isb();

	fpmve_present = true;
	thread_register_notifier(&fpmve_notifier_block);
	elf_hwcap |= HWCAP_VFP;

	pr_info("VFP: M-profile FP%s, default FPSCR %08x\n",
		fpmve_has_mve ? " and MVE" : "", fpmve_default_fpscr);
	return 0;
}
core_initcall(fpmve_init);
