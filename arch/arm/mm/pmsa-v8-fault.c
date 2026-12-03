// SPDX-License-Identifier: GPL-2.0
/*
 * PMSAv8 MPU: the MemManage fault handler of the per-process MPU
 * (CONFIG_ARM_MPU_TRANSPARENT_EXPAND).  Knows nothing of SVM.
 *
 * User code reaches memory through physical addresses, so a user MemManage
 * fault names a PA: MMFAR for a data access, the PC for a fetch, PSP for an
 * unstacking.  The handler never sleeps and never makes or removes a
 * region (pmsa-v8-user.c): it only moves one to the LRU head.  In order:
 *  1. a region of the mm covers the PA but is not installed: move it to the
 *     LRU head;
 *  2. an installed region covers the PA and still the access faulted: MMFSR
 *     does not tell a load from a store, so a "load" refused by a read-only
 *     region was a store;
 *  3. SVM (pmsav8_svm_fault(), pmsa-v8-svm.c) settles a store refused that
 *     way and any access no region covers, or says it cannot.
 * Kernel-mode MPU faults are fatal; a user MSTKERR kills the task, and SVM
 * makes the exception frame valid for the way out (pmsav8_svm_mstkerr()).
 * Without SVM_HARDWARE_PROTECTION these are stubs: SIGSEGV, and a panic on
 * a user MSTKERR.
 */

#include <linux/kernel.h>
#include <linux/extable.h>
#include <linux/mm.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>

#include <asm/mpu.h>
#include <asm/opcodes.h>
#include <asm/v7m.h>

#include "pmsa-v8.h"

#define MMFSR_IACCVIOL	0x01
#define MMFSR_DACCVIOL	0x02
#define MMFSR_MUNSTKERR	0x08
#define MMFSR_MSTKERR	0x10
#define MMFSR_MMARVALID	0x80

/* A data access faulted and MMFAR holds its address. */
static inline bool pmsav8_fault_is_data(u8 mmfsr)
{
	return (mmfsr & (MMFSR_MMARVALID | MMFSR_DACCVIOL)) ==
	       (MMFSR_MMARVALID | MMFSR_DACCVIOL);
}

/*
 * User or kernel?  Decided from EXC_RETURN alone (Thread mode + PSP).  On an
 * MSTKERR pt_regs is built from a frame the CPU never wrote, so
 * user_mode(regs) cannot be trusted.
 */
static bool pmsav8_fault_from_user(u32 exc_ret)
{
	return (exc_ret & EXC_RET_THREADMODE_PROCESSSTACK) ==
	       EXC_RET_THREADMODE_PROCESSSTACK;
}

/*
 * Make the access of @kind (PMSAv8_ACCESS_*) at @pa possible, or say why
 * not.  Legs 1 to 3 of the comment at the top.
 */
static enum pmsav8_fault_res pmsav8_fault_resolve(struct pt_regs *regs,
						  unsigned int kind, unsigned long pa)
{
	struct mm_struct *mm = current->mm;
	struct pmsav8_region *r;
	bool installed;

	r = pmsav8_user_lookup(mm, pa, &installed);
	if (r && !installed) {
		pmsav8_user_touch(mm, r);
		pmsav8_svm_count(PMSAv8_EV_LRU_REFILL);
		return PMSAv8_FAULT_HANDLED;
	}
	if (r) {
		/* Installed, and still the access faulted. */
		if (kind == PMSAv8_ACCESS_FETCH &&
		    pa + sizeof(u16) == pmsav8_region_end(r) &&
		    !(r->reg.rbar & PMSAv8_BAR_XN) &&
		    (r->reg.rbar & PMSAv8_AP_MASK) != PMSAv8_AP_PL1RO_PL0NA &&
		    __opcode_is_thumb32((u32)__mem_to_opcode_thumb16(
				    READ_ONCE(*(u16 *)pa)) << 16)) {
			bool next_installed;

			/* IACCVIOL names the first halfword even if the second faults. */
			if (!pmsav8_user_lookup(mm, pa + sizeof(u16), &next_installed) ||
			    !next_installed)
				return pmsav8_fault_resolve(regs, kind, pa + sizeof(u16));
		}
		if (kind == PMSAv8_ACCESS_LOAD &&
		    (r->reg.rbar & PMSAv8_AP_MASK) != PMSAv8_AP_PL1RW_PL0RW)
			return pmsav8_svm_fault(regs, PMSAv8_ACCESS_STORE, pa);
		pr_warn_ratelimited("mpu: access at %08lx refused by region [%08lx,%08lx) rbar=%08x (pc=%08lx, pid=%d, comm=%s)\n",
				    pa, pmsav8_region_start(r), pmsav8_region_end(r),
				    r->reg.rbar, (unsigned long)regs->ARM_pc,
				    current->pid, current->comm);
		return PMSAv8_FAULT_ERROR;
	}
	return pmsav8_svm_fault(regs, kind, pa);
}

/* MSTKERR diagnostics: was the stack's region known, and was it installed? */
static void pmsav8_fault_report_mstkerr(struct pt_regs *regs, u8 mmfsr, u32 mmfar)
{
	struct pmsav8_region *r = NULL;
	bool installed = false;

	if (current->mm)
		r = pmsav8_user_lookup(current->mm, mmfar, &installed);
	pr_emerg("mpu: MSTKERR mmfsr=%02x mmfar=%08x region=%s icsr=%08x shcsr=%08x psp=%08lx pc=%08lx sp=%08lx\n",
		 mmfsr, mmfar,
		 !r ? "none" : installed ? "installed" : "evicted",
		 readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_ICSR),
		 readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_SHCSR),
		 pmsav8_read_psp(), (unsigned long)regs->ARM_pc,
		 (unsigned long)regs->ARM_sp);
}

/*
 * MUNSTKERR: the frame at PSP could not be popped on the return to user
 * mode.  It is intact; make its lowest word, else its highest, accessible.
 */
static enum pmsav8_fault_res pmsav8_fault_unstack(struct pt_regs *regs, u32 exc_ret)
{
	unsigned long psp = pmsav8_read_psp();
	unsigned int words = (exc_ret & EXC_RET_FTYPE_BASIC) ?
			     PMSAv8_EXC_FRAME_BASIC_WORDS : PMSAv8_EXC_FRAME_EXT_WORDS;
	struct pmsav8_region *r;
	bool installed;

	r = pmsav8_user_lookup(current->mm, psp, &installed);
	if (r && installed)
		psp += (words - 1) * sizeof(u32);
	return pmsav8_fault_resolve(regs, PMSAv8_ACCESS_LOAD, psp);
}

/*
 * No leg could repair the fault.  User: SIGSEGV.  Kernel: panic() -- die()
 * would schedule out of the active MemManage, which v7-M does not survive.
 */
static void pmsav8_fault_fail(struct pt_regs *regs, u32 exc_ret, u8 mmfsr,
			      u32 mmfar)
{
	if (!pmsav8_fault_from_user(exc_ret)) {
		pr_emerg("MPU fault in KERNEL mode: pc=%08lx lr=%08lx sp=%08lx psr=%08lx mmfsr=%02x mmfar=%08x exc_ret=%08x task=%s(%d)\n",
			 (unsigned long)regs->ARM_pc, (unsigned long)regs->ARM_lr,
			 (unsigned long)regs->ARM_sp, (unsigned long)regs->ARM_cpsr,
			 mmfsr, mmfar, exc_ret, current->comm, current->pid);
		panic("MPU Fault (kernel mode, mmfsr=%02x mmfar=%08x pc=%08lx)",
		      mmfsr, mmfar, (unsigned long)regs->ARM_pc);
	}

	if (pmsav8_fault_is_data(mmfsr) && current->mm)
		pmsav8_svm_count(PMSAv8_EV_UNREPAIRABLE);
	/* KERN_EMERG: hwtest boots with loglevel=1. */
	pr_emerg("MPU fault in user task %s (pid=%d) pc=%08lx mmfsr=%02x mmfar=%08x sp=%08lx%s -- delivering SIGSEGV\n",
		 current->comm, current->pid,
		 (unsigned long)regs->ARM_pc,
		 mmfsr, mmfar, (unsigned long)regs->ARM_sp,
		 (mmfsr & MMFSR_MMARVALID) ? "" : " (mmfar invalid)");

	if (!(mmfsr & MMFSR_MSTKERR)) {
		force_sig_fault(SIGSEGV, SI_KERNEL,
				(void __user *)instruction_pointer(regs));
		return;
	}

	/*
	 * MSTKERR: the user stack could not take the exception frame, so it
	 * cannot take a sigframe either: the signal must not be catchable.
	 * PendSV is pended here because __mpu_fault_entry skips its work check
	 * when RETTOBASE is 0; the task then dies in PendSV.
	 */
	force_fatal_sig(SIGSEGV);
	writel_relaxed(V7M_SCB_ICSR_PENDSVSET, BASEADDR_V7M_SCB + V7M_SCB_ICSR);
	pmsav8_svm_mstkerr(exc_ret, mmfar);
}

asmlinkage void noinstr pmsav8_fault_handler(struct pt_regs *regs,
					     u32 exc_ret)
{
	enum pmsav8_fault_res res = PMSAv8_FAULT_ERROR;
	unsigned long flags;
	u8 mmfsr;
	u32 mmfar;

	pmsav8_svm_count(PMSAv8_EV_FAULT);

	mmfsr = readb_relaxed(BASEADDR_V7M_SCB + V7M_SCB_MMFSR);
	mmfar = readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_MMFAR);
	/* W1C.  Real cores do not update MMFAR while MMARVALID stays set. */
	writeb_relaxed(mmfsr, BASEADDR_V7M_SCB + V7M_SCB_MMFSR);

	local_irq_save(flags);
	if (IS_ENABLED(CONFIG_SVM) && !pmsav8_fault_from_user(exc_ret) &&
	    (mmfsr & MMFSR_DACCVIOL) &&
	    !(mmfsr & ~(MMFSR_DACCVIOL | MMFSR_MMARVALID)) &&
	    fixup_exception(regs)) {
		u32 *frame = (u32 *)(regs + 1);

		frame[6] = regs->ARM_pc;
		frame[7] = regs->ARM_cpsr;
		local_irq_restore(flags);
		return;
	}
	if (mmfsr & MMFSR_MSTKERR)
		pmsav8_fault_report_mstkerr(regs, mmfsr, mmfar);
	else if (!pmsav8_fault_from_user(exc_ret) || !current->mm)
		;	/* the kernel runs on its own table: a fault is a bug */
	else if (pmsav8_fault_is_data(mmfsr))
		res = pmsav8_fault_resolve(regs, PMSAv8_ACCESS_LOAD, mmfar);
	else if (mmfsr & MMFSR_IACCVIOL)
		res = pmsav8_fault_resolve(regs, PMSAv8_ACCESS_FETCH,
					   regs->ARM_pc);
	else if (mmfsr & MMFSR_MUNSTKERR)
		res = pmsav8_fault_unstack(regs, exc_ret);

	if (res != PMSAv8_FAULT_HANDLED)
		pmsav8_fault_fail(regs, exc_ret, mmfsr, mmfar);
	else
		pmsav8_user_keep_pc_sp(current->mm, regs);
	local_irq_restore(flags);
}
