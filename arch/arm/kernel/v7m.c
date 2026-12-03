// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2013 Uwe Kleine-Koenig for Pengutronix
 */
#include <linux/build_bug.h>
#include <linux/extable.h>
#include <linux/io.h>
#include <linux/panic.h>
#include <linux/printk.h>
#include <linux/reboot.h>
#include <linux/sched/signal.h>
#include <linux/signal.h>
#include <asm/barrier.h>
#include <asm/ptrace.h>
#include <asm/v7m.h>

/*
 * P-232.  Every ARMv7-M fault vector except MemManage -- which the SVM MPU
 * port takes over in __mpu_fault_entry -- lands in __invalid_entry, and
 * __invalid_entry panics.  That is correct for a kernel-mode fault and wrong
 * for a user-mode one: Linux kills the offending process with a signal and
 * keeps running.  The observed failure (EK-RA8P1 silicon, HW-B'' 4.2) was a
 * USER `pop {..., pc}' into an even address -- UsageFault INVSTATE, IPSR 6,
 * CFSR 0x00020000, xPSR.T 0, PC in user space -- taking the whole box down
 * with "unhandled ARMv7-M exception (see IPSR/CFSR above)".
 *
 * Contract with __invalid_entry:
 *
 *   return 1  the fault was attributed to the current user task, a signal is
 *             queued on it, and the hardware exception frame at PSP is intact,
 *             so the caller MAY pend PendSV and return through the frame.
 *   return 2  a kernel data access matched the exception table; resume it
 *             through the repaired handler frame without pending PendSV.
 *   return 0  stay terminal: the caller falls through to the pre-existing
 *             IPSR/LR line, show_regs() and panic(), byte for byte.
 *
 * Three disjoint outcomes, in the order they are decided (P-232 round 2):
 *
 *   PANIC (return 0)  every unmatched kernel-mode fault; every fault with no user mm;
 *                     vectors that are not 3/4/5/6; a HardFault that is not a
 *                     pure escalation (HFSR.VECTTBL or HFSR.DEBUGEVT set, or
 *                     HFSR.FORCED clear); and a CFSR with no NAMED cause bit.
 *   SIGNAL            every remaining named cause: an ordinary catchable
 *     (return 1)      SIGILL / SIGBUS / SIGSEGV / SIGFPE with si_code and
 *                     si_addr per the table in v7m_classify_*() below.
 *
 * Round 3 (astra r2 HIGH-1, HIGH-2) removed a third outcome that used to live
 * here.  The classes with no provable exception frame -- M/STKERR, M/UNSTKERR,
 * M/LSPERR and UFSR.STKOF, i.e. V7M_SCB_CFSR_TERMINAL_NOFRAME -- are now
 * diverted in ASSEMBLY, at the very top of __invalid_entry, BEFORE
 * v7m_exception_entry builds pt_regs from PSP.  They go to
 * do_v7m_terminal_noframe() below, which panics from status registers alone.
 * This function is therefore never entered with any of those bits set, and it
 * is entered only with a pt_regs the hardware is known to have written; the
 * defensive re-test below exists so that a future caller cannot quietly
 * reintroduce the hazard.
 */

/*
 * si_addr conventions (astra finding 2).  POSIX wants the address of the
 * faulting *reference*.  The Armv8-M ARM records it in MMFAR (MemManage) or
 * BFAR (BusFault) and ONLY when the matching valid bit is set; for the
 * instruction-class UsageFaults the reference IS the instruction, i.e. the PC.
 * Where the architecture records nothing -- UNALIGNED, IMPRECISERR, and any
 * *FAR whose valid bit is clear -- this code delivers 0, never the PC dressed
 * up as a data address.
 */
#define V7M_ADDR_UNKNOWN	0UL

struct v7m_fault_class {
	int sig;
	int code;
	unsigned long addr;
	bool fatal;		/* uncatchable: force_fatal_sig() */
	const char *what;
};

static bool v7m_classify_mmfsr(u32 cfsr, u32 mmfar, struct pt_regs *regs,
			       struct v7m_fault_class *c)
{
	if (cfsr & V7M_SCB_CFSR_MMFSR_IACCVIOL) {
		/* Execute permission denied: the reference is the PC itself. */
		c->sig = SIGSEGV; c->code = SEGV_ACCERR;
		c->addr = instruction_pointer(regs);
		c->what = "IACCVIOL";
		return true;
	}
	if (cfsr & V7M_SCB_CFSR_MMFSR_DACCVIOL) {
		c->sig = SIGSEGV; c->code = SEGV_ACCERR;
		if (cfsr & V7M_SCB_CFSR_MMFSR_MMARVALID) {
			c->addr = mmfar;
			c->what = "DACCVIOL";
		} else {
			c->addr = V7M_ADDR_UNKNOWN;
			c->what = "DACCVIOL(!MMARVALID)";
		}
		return true;
	}
	return false;
}

static bool v7m_classify_bfsr(u32 cfsr, u32 bfar, struct pt_regs *regs,
			      struct v7m_fault_class *c)
{
	if (cfsr & V7M_SCB_CFSR_BFSR_IBUSERR) {
		/*
		 * Instruction prefetch abort.  BFAR is architecturally NOT
		 * valid for IBUSERR, but the reference is the fetch at the PC,
		 * so the PC is the true faulting address here -- not a stand-in.
		 */
		c->sig = SIGBUS; c->code = BUS_ADRERR;
		c->addr = instruction_pointer(regs);
		c->what = "IBUSERR";
		return true;
	}
	if (cfsr & V7M_SCB_CFSR_BFSR_PRECISERR) {
		c->sig = SIGBUS; c->code = BUS_ADRERR;
		if (cfsr & V7M_SCB_CFSR_BFSR_BFARVALID) {
			c->addr = bfar;
			c->what = "PRECISERR";
		} else {
			c->addr = V7M_ADDR_UNKNOWN;
			c->what = "PRECISERR(!BFARVALID)";
		}
		return true;
	}
	if (cfsr & V7M_SCB_CFSR_BFSR_IMPRECISERR) {
		/*
		 * Asynchronous: the architecture cannot name the instruction
		 * OR the address, and (astra) cannot even prove the write that
		 * failed belonged to the interrupted context.  It is reported
		 * against the task that was running because that is the only
		 * context available; address unknown by construction.
		 *
		 * BUS_OBJERR, not BUS_ADRERR (P-232 round 3b).  BUS_ADRERR is
		 * "nonexistent physical address" and comes with an address in
		 * si_addr; this class has none to give -- BFAR is
		 * architecturally not valid for an imprecise BusFault -- and
		 * what the core is reporting is a completion error on an
		 * already-retired access, i.e. an "object-specific hardware
		 * error".  BUS_OBJERR is the si_code the rest of Linux uses
		 * for an asynchronous/deferred bus abort, and it does not
		 * promise the si_addr = 0 delivered here is a real address.
		 */
		c->sig = SIGBUS; c->code = BUS_OBJERR;
		c->addr = V7M_ADDR_UNKNOWN;
		c->what = "IMPRECISERR";
		return true;
	}
	return false;
}

static bool v7m_classify_ufsr(u32 cfsr, struct pt_regs *regs,
			      struct v7m_fault_class *c)
{
	c->addr = instruction_pointer(regs);

	if (cfsr & V7M_SCB_CFSR_UFSR_UNDEFINSTR) {
		c->sig = SIGILL; c->code = ILL_ILLOPC; c->what = "UNDEFINSTR";
	} else if (cfsr & V7M_SCB_CFSR_UFSR_INVSTATE) {
		c->sig = SIGILL; c->code = ILL_ILLOPC; c->what = "INVSTATE";
	} else if (cfsr & V7M_SCB_CFSR_UFSR_INVPC) {
		/*
		 * Illegal EXC_RETURN / integrity-check failure on an exception
		 * return.  ILL_BADSTK is only meaningful once the fault has
		 * been attributed to a user task AND the frame proved intact --
		 * both established before this function is reached.
		 *
		 * BEST-EFFORT MAPPING (P-232 round 3b), not an architectural
		 * correspondence.  ILL_BADSTK is generic Linux's "bad stack"
		 * si_code and there is no M-profile si_code for "the
		 * EXC_RETURN value or the frame integrity signature was
		 * rejected".  It is the closest of the existing SIGILL codes
		 * because the usual cause IS a corrupted or wrong exception
		 * frame, but a userspace handler must not read it as a
		 * statement about SP.  INVPC has never been live-measured on
		 * these lanes (REPORT-p232.md §R3.11 caveat 4), so nothing
		 * downstream depends on the choice yet.
		 */
		c->sig = SIGILL; c->code = ILL_BADSTK; c->what = "INVPC";
	} else if (cfsr & V7M_SCB_CFSR_UFSR_NOCP) {
		c->sig = SIGILL; c->code = ILL_COPROC; c->what = "NOCP";
	} else if (cfsr & V7M_SCB_CFSR_UFSR_UNALIGNED) {
		/*
		 * The data address is not recorded anywhere on M-profile: BFAR
		 * is a BusFault register and MMFAR a MemManage one, and neither
		 * is written for a UsageFault.  Deliver "unknown".
		 */
		c->sig = SIGBUS; c->code = BUS_ADRALN;
		c->addr = V7M_ADDR_UNKNOWN;
		c->what = "UNALIGNED";
	} else if (cfsr & V7M_SCB_CFSR_UFSR_DIVBYZERO) {
		c->sig = SIGFPE; c->code = FPE_INTDIV; c->what = "DIVBYZERO";
	} else {
		return false;
	}
	return true;
}

asmlinkage int do_v7m_invalid_entry(struct pt_regs *regs, u32 exc_ret)
{
	struct v7m_fault_class c = { };
	u32 cfsr, hfsr = 0, mmfar, bfar;
	unsigned int vect;
	bool classified;

	/*
	 * astra finding 5.  The user/kernel witness must test EXACTLY bits 3:2
	 * of EXC_RETURN -- bit 3 "return to Thread mode", bit 2 "use the
	 * process stack".  Bit 4 (basic vs extended/FP frame), bit 6 (Secure)
	 * and the SBOP bits above must NOT participate, or an FP-frame or
	 * Secure return would be misread.  EXC_RET_THREADMODE_PROCESSSTACK is
	 * (3 << 2) at arch/arm/include/asm/v7m.h:76; assert that here so a
	 * future edit to that macro cannot silently widen the test.
	 */
	BUILD_BUG_ON(EXC_RET_THREADMODE_PROCESSSTACK != (3u << 2));

	/*
	 * EXC_RETURN, not user_mode(regs).  On v7-M user_mode() tests
	 * (xPSR & 0xf) == 0 and this port runs the kernel inside exceptions,
	 * so a fault taken under an external IRQ whose number is a multiple
	 * of 16 (IPSR 16, 32, ...) would read as "user".  It is also frame-
	 * derived, and on a stacking failure the frame is stale.  Handler-mode
	 * activations -- a nested fault, including one taken inside SVCall --
	 * therefore stay KERNEL faults and panic.  This is the same witness,
	 * for the same reason, as pmsav8_fault_from_user() (arch/arm/mm/pmsa-v8.c).
	 */
	if ((exc_ret & EXC_RET_THREADMODE_PROCESSSTACK) !=
	    EXC_RET_THREADMODE_PROCESSSTACK) {
		vect = readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_ICSR) &
		       V7M_SCB_ICSR_VECTACTIVE;
		hfsr = readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_HFSR);
		cfsr = readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_CFSR);
		if (IS_ENABLED(CONFIG_SVM) &&
		    (vect == 5 || (vect == 3 && hfsr == V7M_SCB_HFSR_FORCED)) &&
		    (cfsr & V7M_SCB_CFSR_BFSR_PRECISERR) &&
		    !(cfsr & ~(V7M_SCB_CFSR_BFSR_PRECISERR |
			       V7M_SCB_CFSR_BFSR_BFARVALID)) &&
		    fixup_exception(regs)) {
			/* The hardware frame follows pt_regs on the handler stack. */
			u32 *frame = (u32 *)(regs + 1);

			frame[6] = regs->ARM_pc;
			frame[7] = regs->ARM_cpsr;
			writel_relaxed(cfsr, BASEADDR_V7M_SCB + V7M_SCB_CFSR);
			if (vect == 3)
				writel_relaxed(V7M_SCB_HFSR_FORCED,
					       BASEADDR_V7M_SCB + V7M_SCB_HFSR);
			return 2;
		}
		return 0;
	}
	if (!current->mm)
		return 0;

	vect = readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_ICSR) &
		V7M_SCB_ICSR_VECTACTIVE;

	/*
	 * Read EVERY status word before any W1C write (astra finding 2):
	 * MMFAR/BFAR are only meaningful next to the MMARVALID/BFARVALID bits
	 * of the same CFSR snapshot, and clearing CFSR first would throw the
	 * valid bits away.
	 */
	cfsr = readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_CFSR);
	mmfar = readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_MMFAR);
	bfar = readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_BFAR);

	/*
	 * Defence in depth (astra r2 HIGH-1/HIGH-2).  Unreachable as the tree
	 * stands: __invalid_entry's gate (entry-v7m.S) tests exactly this mask
	 * before v7m_exception_entry runs, so control never arrives here with
	 * any of those bits set.  Re-testing costs one AND and one branch and
	 * makes the invariant local: if a future caller wires some other vector
	 * into this function without the gate, it stays terminal instead of
	 * silently dereferencing a frame the hardware never wrote.
	 *
	 * Note that no stale bit can slip past the gate either.  MMFSR's three
	 * bits are W1C-cleared by the SVM MemManage handler on every MemManage
	 * (pmsa-v8.c:2087-2095, read then immediate write-back), and BFSR's
	 * three can only be set by a BusFault, which lands here -- and either
	 * leaves through the terminal path (nothing cleared, box gone) or is
	 * cleared by the W1C below as part of the whole-CFSR write-back.
	 */
	if (cfsr & V7M_SCB_CFSR_TERMINAL_NOFRAME) {
		pr_emerg("v7m: frame-unsafe CFSR %08x reached the frame-consuming path -- staying terminal (P-232)\n",
			 cfsr);
		return 0;
	}

	/*
	 * A task's first FP instruction traps: give it FP state and retry.
	 * (From the playground's v7m_invalid_entry(), which this file replaces.)
	 */
	if (IS_ENABLED(CONFIG_ARM_M_FPMVE) && vect == 6 &&
	    (cfsr & V7M_SCB_CFSR_UFSR_NOCP) && fpmve_handle_nocp()) {
		writel_relaxed(V7M_SCB_CFSR_UFSR_NOCP,
			       BASEADDR_V7M_SCB + V7M_SCB_CFSR);
		return 1;
	}

	switch (vect) {
	case 3:		/* HardFault */
		hfsr = readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_HFSR);
		/*
		 * astra finding 4.  FORCED alone is not a licence to recover.
		 * VECTTBL (a vector-table read error: the vector fetch itself
		 * failed, so control flow is already undefined) and DEBUGEVT
		 * (a debug event escalated because the DebugMonitor is
		 * disabled) are non-recoverable COMPANIONS: if either is set
		 * the activation is terminal whatever the CFSR says, and it is
		 * rejected BEFORE anything is cleared, so a subsequent dump
		 * still shows every bit the hardware set.
		 */
		if (hfsr & (V7M_SCB_HFSR_VECTTBL | V7M_SCB_HFSR_DEBUGEVT))
			return 0;
		/*
		 * A bare HardFault -- neither FORCED nor a companion -- carries
		 * no CFSR class that can be attributed to the task.
		 */
		if (!(hfsr & V7M_SCB_HFSR_FORCED))
			return 0;
		break;
	case 4:		/* MemManage, when the SVM MPU handler is not built */
	case 5:		/* BusFault */
	case 6:		/* UsageFault */
		break;
	default:
		/* NMI, SysTick, DebugMonitor, reserved: not the task's doing. */
		return 0;
	}

	switch (vect) {

	/*
	 * The active vector says which sub-register is AUTHORITATIVE, so the
	 * decode order is not a guess: a UsageFault is described by UFSR, a
	 * BusFault by BFSR, a MemManage by MMFSR.  Only an escalated HardFault
	 * has to try all three, and it does so most-specific first.
	 */
	case 6:
		classified = v7m_classify_ufsr(cfsr, regs, &c);
		break;
	case 5:
		classified = v7m_classify_bfsr(cfsr, bfar, regs, &c);
		break;
	case 4:
		classified = v7m_classify_mmfsr(cfsr, mmfar, regs, &c);
		break;
	default:	/* vect == 3, HFSR.FORCED escalation */
		classified = v7m_classify_mmfsr(cfsr, mmfar, regs, &c) ||
			     v7m_classify_bfsr(cfsr, bfar, regs, &c) ||
			     v7m_classify_ufsr(cfsr, regs, &c);
		break;
	}

	/*
	 * No NAMED cause bit for this vector: reserved bits, or an
	 * address-valid flag with nothing beside it, are not causes.  Nothing
	 * to attribute, nothing cleared, stay terminal.
	 */
	if (!classified)
		return 0;

	/*
	 * W1C, exactly as pmsav8_fault_handler() does for MMFSR: writing
	 * back the value just read clears precisely the bits that were set --
	 * including MMARVALID/BFARVALID -- so the next fault's status, and the
	 * next *FAR, are its own.  Done only now, after every non-recoverable
	 * companion has been rejected with the bits still standing.
	 */
	writel_relaxed(cfsr, BASEADDR_V7M_SCB + V7M_SCB_CFSR);
	if (hfsr)
		writel_relaxed(hfsr, BASEADDR_V7M_SCB + V7M_SCB_HFSR);

	/*
	 * KERN_EMERG for the same reason the MemManage handler uses it: the
	 * hwtest harnesses run the guest at loglevel=1, and this line is the
	 * only record that a task died of a hardware fault rather than exiting.
	 */
	pr_emerg("v7m: %s from user (vect=%u cfsr=%08x hfsr=%08x mmfar=%08x bfar=%08x) in %s(%d) pc=%08lx lr=%08lx sp=%08lx xpsr=%08lx -- delivering %s signal %d code %d addr=%08lx (was panic)\n",
		 c.what, vect, cfsr, hfsr, mmfar, bfar,
		 current->comm, current->pid,
		 (unsigned long)regs->ARM_pc, (unsigned long)regs->ARM_lr,
		 (unsigned long)regs->ARM_sp, (unsigned long)regs->ARM_cpsr,
		 c.fatal ? "FATAL" : "catchable", c.sig, c.code, c.addr);

	current->thread.error_code = cfsr;
	current->thread.trap_no = vect;

	/*
	 * No class reaching here sets .fatal any more: the only one that ever
	 * did was STKOF, which round 3 moved to the terminal, no-frame path
	 * (astra r2 HIGH-2).  The field and this arm are kept because the
	 * distinction is real -- a signal whose handler would need a sigframe on
	 * a stack the fault just proved unusable must not be catchable -- and
	 * any future class in that shape must use it rather than reinvent it.
	 */
	if (c.fatal)
		force_fatal_sig(c.sig);
	else
		force_sig_fault(c.sig, c.code, (void __user *)c.addr);
	return 1;
}

/*
 * P-232 round 3 (astra r2 HIGH-1 and HIGH-2).  The terminal, STATUS-ONLY path.
 *
 * Called from __invalid_entry_noframe (arch/arm/kernel/entry-v7m.S), which is
 * reached from a six-instruction gate at the very top of __invalid_entry --
 * BEFORE v7m_exception_entry, i.e. before anything has looked at the hardware
 * exception frame.  That ordering is the whole point: on these classes the
 * frame at PSP is not proven to exist, so
 *
 *   - there is no `struct pt_regs' argument, because none has been built;
 *   - PSP and MSP are REPORTED as numbers and never dereferenced;
 *   - show_regs() is not called: a dump of a frame the hardware never wrote is
 *     not "extra information", it is a fabricated PC/LR/SP/xPSR that the next
 *     reader will believe;
 *   - CFSR, HFSR, MMFAR and BFAR are NOT cleared, so a debugger attached after
 *     the panic still sees exactly what the hardware set.
 *
 * The six frame bits (V7M_SCB_CFSR_FRAME_UNSAFE) say the CPU faulted while
 * pushing the frame (M/STKERR), while popping one on an exception return
 * (M/UNSTKERR), or during the lazy-FP half of either (M/LSPERR).  UFSR.STKOF
 * joins them for the architectural reason recorded at the definition of
 * V7M_SCB_CFSR_TERMINAL_NOFRAME in <asm/v7m.h>: after a stack-limit violation
 * during exception entry the frame is at best partial AND the stack pointer
 * has been set to the LIMIT rather than to the frame, so PSP does not even
 * address it.
 *
 * This is the same verdict round 2 reached, but round 2 reached it after
 * v7m_exception_entry had already dereferenced PSP -- which, inside a
 * HardFault handler, is a second fault at execution priority -1, i.e. LOCKUP:
 * the box dies with no output at all.  Round 3 decides first and prints.
 */
asmlinkage void __noreturn do_v7m_terminal_noframe(u32 cfsr, u32 hfsr,
						   u32 exc_ret, u32 msp)
{
	u32 ipsr, psp, mmfar, bfar, vect;
	bool from_user;

	/*
	 * The gate in entry-v7m.S loads this constant with `ldr r2, =...' and
	 * tests it with TST.  Pin both halves of the contract here: the six
	 * frame bits are 0x3838, and the mask the assembly tests is those plus
	 * UFSR.STKOF (bit 20).
	 */
	BUILD_BUG_ON(V7M_SCB_CFSR_FRAME_UNSAFE != 0x3838);
	BUILD_BUG_ON(V7M_SCB_CFSR_TERMINAL_NOFRAME != 0x00103838);

	asm volatile ("mrs %0, ipsr" : "=r" (ipsr));
	asm volatile ("mrs %0, psp"  : "=r" (psp));
	vect = ipsr & V7M_xPSR_EXCEPTIONNO;

	/* Read-only.  Nothing on this path performs a W1C. */
	mmfar = readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_MMFAR);
	bfar = readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_BFAR);

	from_user = (exc_ret & EXC_RET_THREADMODE_PROCESSSTACK) ==
		    EXC_RET_THREADMODE_PROCESSSTACK;

	/*
	 * console_verbose() first, for the same reason __invalid_entry does it:
	 * the harnesses run the guest at loglevel=1 and panic() raises the
	 * console level only after its own message.
	 */
	console_verbose();

	pr_emerg("v7m: EXCEPTION-FRAME FAILURE -- status-only diagnostics, no frame is read (P-232)\n");
	pr_emerg("v7m:   causes:%s%s%s%s%s%s\n",
		 (cfsr & V7M_SCB_CFSR_MMFSR_MSTKERR)   ? " MSTKERR"   : "",
		 (cfsr & V7M_SCB_CFSR_MMFSR_MUNSTKERR) ? " MUNSTKERR" : "",
		 (cfsr & V7M_SCB_CFSR_MMFSR_MLSPERR)   ? " MLSPERR"   : "",
		 (cfsr & V7M_SCB_CFSR_BFSR_STKERR)     ? " STKERR"    : "",
		 (cfsr & V7M_SCB_CFSR_BFSR_UNSTKERR)   ? " UNSTKERR"  : "",
		 (cfsr & V7M_SCB_CFSR_BFSR_LSPERR)     ? " LSPERR"    : "");
	if (cfsr & V7M_SCB_CFSR_UFSR_STKOF)
		pr_emerg("v7m:   causes: STKOF (stack-limit violation; SP was set to the limit, not to the frame)\n");
	pr_emerg("v7m:   ipsr=%08x vect=%u cfsr=%08x hfsr=%08x\n",
		 ipsr, vect, cfsr, hfsr);
	pr_emerg("v7m:   mmfar=%08x (%s) bfar=%08x (%s)\n",
		 mmfar, (cfsr & V7M_SCB_CFSR_MMFSR_MMARVALID) ? "MMARVALID" : "invalid",
		 bfar,  (cfsr & V7M_SCB_CFSR_BFSR_BFARVALID)  ? "BFARVALID"  : "invalid");
	pr_emerg("v7m:   exc_ret=%08x (%s) psp=%08x msp=%08x -- RAW, not dereferenced\n",
		 exc_ret, from_user ? "user thread on PSP" : "kernel/handler",
		 psp, msp);
	pr_emerg("v7m:   no register dump: the hardware did not complete the frame, so pt_regs was never built (astra r2 HIGH-1)\n");

	/*
	 * current is a plain kernel pointer on this port and the MPU has been
	 * put back on the kernel table by the caller, so this is safe -- but it
	 * is printed LAST, after every architectural fact is already out.
	 */
	pr_emerg("v7m:   task: %s(%d)\n", current->comm, current->pid);

	panic("unhandled ARMv7-M exception: exception-frame failure, CFSR=%08x (no valid frame; see status above)",
	      cfsr);
}

void armv7m_restart(enum reboot_mode mode, const char *cmd)
{
	dsb();
	__raw_writel(V7M_SCB_AIRCR_VECTKEY | V7M_SCB_AIRCR_SYSRESETREQ,
			BASEADDR_V7M_SCB + V7M_SCB_AIRCR);
	dsb();
}
