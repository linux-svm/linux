/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * linux/arch/arm/kernel/entry-v7m.S
 *
 * Copyright (C) 2008 ARM Ltd.
 *
 * Low-level vector interface routines for the ARMv7-M architecture
 */
#include <asm/page.h>
#include <asm/glue.h>
#include <asm/thread_notify.h>
#include <asm/v7m.h>

#include "entry-header.S"

#ifdef CONFIG_TRACE_IRQFLAGS
#error "CONFIG_TRACE_IRQFLAGS not supported on the current ARMv7M implementation"
#endif

__invalid_entry:
	@ ==================== P-232 round 3 (astra r2 HIGH-1) ====================
	@ THE FRAME-SAFETY GATE.  These six instructions are the first thing the
	@ vector does; nothing above them and nothing below them up to the `bne'
	@ touches the hardware exception frame.
	@
	@ Why it has to be here and not in C.  v7m_exception_entry
	@ (entry-header.S:76-120) IS the frame-consuming step: entry-header.S:82-84
	@ picks MSP or PSP out of EXC_RETURN and entry-header.S:89
	@ (`ldmia r12!, {r0-r3}') DEREFERENCES it, then :101 (`ldmia r9!, {r8,
	@ r10-r12}') reads the rest and :114-119 copies the lot into pt_regs.  On
	@ a stacking/unstacking failure -- or a stack-limit violation -- that
	@ pointer is exactly the one the hardware could not use.
	@
	@ What the round-3 A/B actually MEASURED (round-2 kernel, same trigger,
	@ same lane; REPORT-p232.md §R3.10): those loads SUCCEEDED and fabricated
	@ a user context.  entry-header.S:89 runs in Handler mode, i.e.
	@ privileged, and the Private Peripheral Bus refuses only UNprivileged
	@ access, so PSP = 0xe000f000 was read and eight words of PPB register
	@ file were copied into pt_regs and printed by show_regs() as
	@ `PC is at 0x00000005' / `psr: 000000b1' / `sp : e000f000' -- a PC that
	@ is not code, presented to the next reader as the faulting context.
	@
	@ LOCKUP is the GENERAL hazard of this read, not the measured one: a
	@ second fault inside a handler at execution priority -1 is architectural
	@ LOCKUP (no message, no panic, a dead box), and that is what happens when
	@ PSP addresses genuinely unmapped memory -- or, on
	@ CONFIG_ARM_SVM_TABLE=y, memory an MPU region denies to PL1,
	@ since v7m_exception_entry runs BEFORE pmsav8_svm_switch_to_kernel below.
	@ That outcome is UNPROVEN here and is not claimed: the A/B did not lock
	@ up.  Both outcomes are removed the same way -- by never doing the read.
	@
	@ Round 2 put the class test in do_v7m_invalid_entry(), i.e. AFTER
	@ v7m_exception_entry had already done the reads -- correct verdict,
	@ reached too late.  Astra r2 HIGH-1.
	@
	@ Register state at this instruction: lr = EXC_RETURN; sp = MSP exactly as
	@ the hardware left it (8-byte aligned -- CCR.STKALIGN is set by
	@ proc-v7m.S:157-159, and the hardware pushes a whole number of 8-byte
	@ units on top of that); r0-r3 and r12 already destroyed by the hardware's
	@ stacking; r4-r11 still hold the interrupted context.  We clobber only
	@ r0-r3, which the exception return restores anyway.
	@
	@ CFSR is only READ here, never written: the terminal path below must
	@ leave every bit the hardware set standing for the post-mortem.
	ldr	r3, =BASEADDR_V7M_SCB
	ldr	r0, [r3, V7M_SCB_CFSR]		@ 0xE000ED28, status only
	ldr	r1, [r3, V7M_SCB_HFSR]		@ 0xE000ED2C, status only
	ldr	r2, =V7M_SCB_CFSR_TERMINAL_NOFRAME	@ 0x00103838
	tst	r0, r2
	bne	__invalid_entry_noframe
	@ ================== end of the frame-safety gate ==================
	@ Past this point the frame is proven safe to consume: none of
	@ M/STKERR, M/UNSTKERR, M/LSPERR or UFSR.STKOF is set, so the hardware
	@ completed its push (or its pop) and PSP addresses a real frame.
	v7m_exception_entry
#ifdef CONFIG_ARM_SVM_TABLE
	@ P-232.  lr (EXC_RETURN) is now live past this call -- it is the
	@ user-vs-kernel witness handed to do_v7m_invalid_entry below -- so it
	@ has to survive it.  {r2, lr} rather than {lr} keeps sp 8-byte
	@ aligned for the AAPCS callee; r2 is dead here (the hardware reloads
	@ it on exception return, and label 5 reloads it from pt_regs).
	push	{r2, lr}
	bl	pmsav8_svm_switch_to_kernel
	pop	{r2, lr}
#endif
	@ P-232.  A fault taken from user mode must kill the process, not the
	@ box: only a kernel-mode fault panics.  do_v7m_invalid_entry
	@ (arch/arm/kernel/v7m.c) classifies the activation from EXC_RETURN +
	@ IPSR + CFSR and returns non-zero only once it has queued the matching
	@ signal on current; every other case falls through to the pre-existing
	@ dump and panic below, unchanged.
	mov	r0, sp			@ struct pt_regs *
	mov	r1, lr			@ EXC_RETURN
	push	{r2, lr}
	bl	do_v7m_invalid_entry
	pop	{r2, lr}
	cmp	r0, #0
	bne	5f
#ifdef CONFIG_PRINTK
	@ P-205 instruments.  panic() below raises the console loglevel, but it
	@ does so AFTER the IPSR/CFSR lines and show_regs() have already been
	@ emitted, and those print at CONFIG_MESSAGE_LOGLEVEL_DEFAULT.  The
	@ correctness battery runs the whole suite under `dmesg -n 1'
	@ (run-benchmarks.sh), so on the one path where the register dump is
	@ indispensable it was guaranteed to be discarded -- P-209 cost three
	@ extra QEMU campaigns purely to recover it from the guest's __log_buf.
	@ Raise the console level FIRST, and tag the two asm-side lines
	@ KERN_EMERG so they survive even a console that verbose() cannot lift.
	@ P-205 round 2 (review K4).  `mov r2, lr' reported the LR of whoever
	@ called into this label, which `bl console_verbose' (and, when
	@ CONFIG_ARM_SVM_TABLE=y, the switch_to_kernel call above)
	@ has already clobbered.  Read the interrupted context's LR out of the
	@ pt_regs frame v7m_exception_entry just built instead -- the value the
	@ message always meant.
	bl	console_verbose
	adr	r0, strerr
	mrs	r1, ipsr
	ldr	r2, [sp, #S_LR]
	bl	_printk
#endif
	mov	r0, sp
	bl	show_regs
#ifdef CONFIG_PRINTK
	adr	r0, strerr_status
	ldr	r1, =#0xE000ED28
	ldr	r1, [r1]
	bl	_printk
#endif
	@ P-192(d) K-C.  What was here was `1: b 1b'.  Every unhandled
	@ exception -- HardFault (including a BusFault or UsageFault escalated
	@ by HFSR.FORCED because it was raised while another handler was
	@ active), NMI, UsageFault from user code -- ended in that spin with
	@ PRIMASK = 1: no panic, no reset, no watchdog, a dead console and a
	@ guest indistinguishable from a benign hang to every timeout-based
	@ harness.  That silence is the single reason the P-192(d) chain took a
	@ live GDB session to see at all.
	@
	@ The register state has already been printed by show_regs and by the
	@ CFSR line above, so panic() is purely additive: it emits the
	@ greppable "Kernel panic - not syncing" marker and honours
	@ panic_timeout.  It cannot return, so the spin below is dead code
	@ kept only so the label survives; a fault raised while THIS handler
	@ (HardFault or an escalated fault at HardFault priority) is active
	@ is architectural LOCKUP, not a return to that spin.
	adr	r0, strpanic
	bl	panic
1:	b	1b

5:
	@ P-232 user-fault return.  Reached ONLY when do_v7m_invalid_entry
	@ returned 1, which it does only after it has (a) proved from
	@ EXC_RETURN bits 3:2 that the interrupted context was user Thread mode
	@ on the process stack, and (b) queued a signal on current.
	@
	@ Round 3 (astra r2 HIGH-1/HIGH-2): the frame-unsafe classes -- the six
	@ stacking/unstacking/lazy-FP bits AND UFSR.STKOF -- can no longer reach
	@ ANY of this.  They are diverted by the gate at the top of this file,
	@ before v7m_exception_entry runs, to __invalid_entry_noframe, which
	@ panics from status registers alone.  So by the time control is here,
	@ the frame this `bx lr' unstacks has been proven to exist.
	@
	@ Given that, two things follow, and they are why this exit is shorter
	@ than __irq_entry's.  First, no other exception can be active
	@ (ICSR.RETTOBASE == 1), so __irq_entry's nested-return leg (label 4)
	@ cannot arise.  Second, TIF_SIGPENDING is set by construction, so
	@ __irq_entry's work-pending test cannot fail: pend PendSV
	@ unconditionally instead of testing.
	@
	@ HardFault (fixed -1), MemManage/BusFault/UsageFault (SHPR1 at
	@ 0xE000ED18 is never written, so priority 0) all outrank PendSV's 0x80
	@ (proc-v7m.S sets SHPR3 = 0x00800000), so PendSV tail-chains on this
	@ exception return -- the CPU does not unstack and re-stack -- and
	@ __pendsv_entry (entry-v7m.S) -> ret_to_user_from_irq
	@ (entry-common.S) -> slow_work_pending/do_work_pending() delivers
	@ the signal from a context this port IS designed to schedule out of.
	@ svm_mpu_ret_to_user (entry-common.S, at no_work_pending) then calls
	@ mpu_pmsav8_switch_to_user(tsk->active_mm) before restore_user_regs,
	@ which is what reloads the user MPU table and the per-task SVM region
	@ state -- and is why the entry-side switch_to_kernel above needs no
	@ counterpart on this path.  On CONFIG_ARM_SVM_TABLE=n
	@ that leg compiles out and there is nothing to restore.
	@
	@ This is exactly the shape __irq_entry already uses for its own
	@ work-pending leg, and the shape the SVM MemManage handler uses for its
	@ user-fault leg (pmsa-v8.c, V7M_SCB_ICSR_PENDSVSET), so nothing here is
	@ a new mechanism.
	ldr	r1, =BASEADDR_V7M_SCB
	mov	r0, #V7M_SCB_ICSR_PENDSVSET
	str	r0, [r1, V7M_SCB_ICSR]

	@ __irq_entry's exit, verbatim: r0-r3 and r12 are restored by the
	@ hardware on exception return and r4-r7 were never clobbered, so only
	@ r8-r11 must be restored -- popping r0-r11 is the cheapest way.
	ldmia	sp!, {r0-r11}
	add	sp, #PT_REGS_SIZE-S_IP
	cpsie	i
	bx	lr
ENDPROC(__invalid_entry)

	@ KERN_EMERG == KERN_SOH "0" == "\001" "0" (include/linux/kern_levels.h).
strerr:	.asciz	"\0010Unhandled exception: IPSR = %08lx LR = %08lx\n"
strerr_status:	.asciz	"\0010Fault Status Registers (0xE000ED28): %08lx\n"
strpanic:	.asciz	"unhandled ARMv7-M exception (see IPSR/CFSR above)"

	.align	2
	@ P-232 round 3.  The terminal, STATUS-ONLY path for the classes with no
	@ provable exception frame (astra r2 HIGH-1 and HIGH-2).
	@
	@ Reached ONLY from the gate at the top of __invalid_entry, which is
	@ before v7m_exception_entry, so on this path:
	@   * pt_regs is never built and never dereferenced;
	@   * PSP is never dereferenced -- it is only REPORTED, as a number;
	@   * show_regs() is never called (there is nothing valid to show, and a
	@     "stale frame" dump is worse than no dump: it invites the reader to
	@     believe a PC that the hardware never stored);
	@   * CFSR/HFSR/MMFAR/BFAR are never W1C-cleared, so whoever reads the
	@     console or attaches a debugger afterwards sees exactly what the
	@     hardware set.
	@
	@ On entry: r0 = CFSR, r1 = HFSR (both sampled by the gate before
	@ anything was touched), lr = EXC_RETURN, sp = MSP.
__invalid_entry_noframe:
	@ Match v7m_exception_entry's `cpsid i' (entry-header.S:92): the panic
	@ below must not be preempted mid-print by a lower-priority interrupt.
	@ This touches no frame.
	cpsid	i
	mov	r2, lr			@ EXC_RETURN, the origin witness
	mov	r3, sp			@ MSP, exactly as the hardware left it
#ifdef CONFIG_ARM_SVM_TABLE
	@ The MPU may still hold the faulting task's user table, under which the
	@ kernel text and data that printk()/panic() need are not PL1-accessible.
	@ Loading the kernel table touches no exception frame and no pt_regs, so
	@ it is allowed here; the four status words ride across the call on MSP.
	@ {r0-r3} is 16 bytes, so MSP stays 8-byte aligned for the AAPCS callee.
	push	{r0-r3}
	bl	pmsav8_svm_switch_to_kernel
	pop	{r0-r3}
#endif
	@ void do_v7m_terminal_noframe(u32 cfsr, u32 hfsr, u32 exc_ret, u32 msp)
	@ -- __noreturn; it reads IPSR/PSP/MMFAR/BFAR itself (none of which the
	@ code above has changed) and calls panic().
	bl	do_v7m_terminal_noframe
1:	b	1b			@ unreachable; panic() cannot return
ENDPROC(__invalid_entry_noframe)

	.align	2
__irq_entry:
	v7m_exception_entry
#ifdef CONFIG_ARM_SVM_TABLE
	@ The interrupted r4 is already stacked; keep bank state per frame in r4.
	@ This also covers an IRQ in the final privileged user-bank exit window.
	ldr	r0, =pmsav8_svm_user_committed
	ldr	r4, [r0]
	push	{r0, lr}
	bl	pmsav8_svm_switch_to_kernel
	pop	{r0, lr}
#endif

	@
	@ Invoke the IRQ handler
	@
	mov	r0, sp
	ldr_this_cpu sp, irq_stack_ptr, r1, r2

	@
	@ If we took the interrupt while running in the kernel, we may already
	@ be using the IRQ stack, so revert to the original value in that case.
	@
	subs	r2, sp, r0		@ SP above bottom of IRQ stack?
	rsbscs	r2, r2, #THREAD_SIZE	@ ... and below the top?
	movcs	sp, r0

	push	{r0, lr}		@ preserve LR and original SP

	@ routine called with r0 = struct pt_regs *
	bl	generic_handle_arch_irq

	pop	{r0, lr}
	mov	sp, r0

	@
	@ Check for any pending work if returning to user
	@
	ldr	r1, =BASEADDR_V7M_SCB
	ldr	r0, [r1, V7M_SCB_ICSR]
	tst	r0, V7M_SCB_ICSR_RETTOBASE
	beq	2f

	get_thread_info tsk
	ldr	r2, [tsk, #TI_FLAGS]
	movs	r2, r2, lsl #16
	beq	2f			@ no work pending
	mov	r0, #V7M_SCB_ICSR_PENDSVSET
	str	r0, [r1, V7M_SCB_ICSR]	@ raise PendSV

2:
#ifdef CONFIG_ARM_SVM_TABLE
	cmp	r4, #0
	beq	3f
	push	{r0, lr}
	bl	pmsav8_svm_switch_to_user
	pop	{r0, lr}
3:
#endif
	@ registers r0-r3 and r12 are automatically restored on exception
	@ return. r4-r7 were not clobbered in v7m_exception_entry so for
	@ correctness they don't need to be restored. So only r8-r11 must be
	@ restored here. The easiest way to do so is to restore r0-r7, too.
	ldmia	sp!, {r0-r11}
	add	sp, #PT_REGS_SIZE-S_IP
	cpsie	i
	bx	lr
ENDPROC(__irq_entry)

__pendsv_entry:
	v7m_exception_entry
#ifdef CONFIG_ARM_SVM_TABLE
	push	{r0, lr}
	bl	pmsav8_svm_switch_to_kernel
	pop	{r0, lr}
#endif

	ldr	r1, =BASEADDR_V7M_SCB
	mov	r0, #V7M_SCB_ICSR_PENDSVCLR
	str	r0, [r1, V7M_SCB_ICSR]	@ clear PendSV

	@ execute the pending work, including reschedule
	get_thread_info tsk
	mov	why, #0
	b	ret_to_user_from_irq
ENDPROC(__pendsv_entry)

#ifdef CONFIG_ARM_SVM_TABLE
__mpu_fault_entry:
	@ Do not read a hardware frame after stacking/unstacking failed.
	ldr	r12, =BASEADDR_V7M_SCB
	ldr	r12, [r12, #0x28]
	tst	r12, #0x38
	bne	1f
	v7m_exception_entry
	push	{r0, lr}
	bl	pmsav8_svm_switch_to_kernel
	pop	{r0, lr}
	mov	r0, sp
	mov	r1, lr
	bl	pmsav8_svm_fault
	get_thread_info tsk
	mov	why, #0
	b	ret_to_user_from_irq
1:
	cpsid	i
	mov	r0, r12
	mov	r1, lr
	bl	pmsav8_svm_bad_frame
ENDPROC(__mpu_fault_entry)
#endif

/*
 * Register switch for ARMv7-M processors.
 * r0 = previous task_struct, r1 = previous thread_info, r2 = next thread_info
 * previous and next are guaranteed not to be the same.
 */
ENTRY(__switch_to)
	.fnstart
	.cantunwind
	add	ip, r1, #TI_CPU_SAVE
	stmia	ip!, {r4 - r11}		@ Store most regs on stack
	str	sp, [ip], #4
	str	lr, [ip], #4
	mov	r5, r0
	mov	r6, r2			@ Preserve 'next'
	add	r4, r2, #TI_CPU_SAVE
	ldr	r0, =thread_notify_head
	mov	r1, #THREAD_NOTIFY_SWITCH
	bl	atomic_notifier_call_chain
	mov	r0, r5
	mov	r1, r6
	ldmia	r4, {r4 - r12, lr}	@ Load all regs saved previously
	set_current r1, r2
	mov	sp, ip
	bx	lr
	.fnend
ENDPROC(__switch_to)

	.data
#if CONFIG_CPU_V7M_NUM_IRQ <= 112
	.align	9
#else
	.align	10
#endif

/*
 * Vector table (Natural alignment need to be ensured)
 */
ENTRY(vector_table)
	.long	0			@ 0 - Reset stack pointer
	.long	__invalid_entry		@ 1 - Reset
	.long	__invalid_entry		@ 2 - NMI
	.long	__invalid_entry		@ 3 - HardFault
#ifdef CONFIG_ARM_SVM_TABLE
	.long	__mpu_fault_entry	@ 4 - MemManage
#else
	.long	__invalid_entry		@ 4 - MemManage
#endif
	.long	__invalid_entry		@ 5 - BusFault
	.long	__invalid_entry		@ 6 - UsageFault
	.long	__invalid_entry		@ 7 - Reserved
	.long	__invalid_entry		@ 8 - Reserved
	.long	__invalid_entry		@ 9 - Reserved
	.long	__invalid_entry		@ 10 - Reserved
	.long	vector_swi		@ 11 - SVCall
	.long	__invalid_entry		@ 12 - Debug Monitor
	.long	__invalid_entry		@ 13 - Reserved
	.long	__pendsv_entry		@ 14 - PendSV
	.long	__invalid_entry		@ 15 - SysTick
	.rept	CONFIG_CPU_V7M_NUM_IRQ
	.long	__irq_entry		@ External Interrupts
	.endr
	.align	2
	.globl	exc_ret
exc_ret:
	.space	4
