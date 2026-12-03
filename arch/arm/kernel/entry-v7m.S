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

	@ HardFault, NMI, BusFault, UsageFault and every other exception without
	@ its own handler.  A fault from user mode signals the task
	@ (do_v7m_invalid_entry()); anything else is reported and panics.
__invalid_entry:
	@ A stacking or unstacking fault (or a stack-limit violation) leaves no
	@ exception frame to read, and v7m_exception_entry reads one: report
	@ from the status registers alone.  CFSR is not cleared, so the post
	@ mortem sees what the hardware set.  Only r0-r3 are clobbered.
	ldr	r3, =BASEADDR_V7M_SCB
	ldr	r0, [r3, V7M_SCB_CFSR]
	ldr	r1, [r3, V7M_SCB_HFSR]
	ldr	r2, =V7M_SCB_CFSR_TERMINAL_NOFRAME
	tst	r0, r2
	bne	__invalid_entry_noframe

	v7m_exception_entry
#ifdef CONFIG_ARM_MPU_TRANSPARENT_EXPAND
	@ lr (EXC_RETURN) is needed below; {r2, lr} keeps sp 8-byte aligned.
	push	{r2, lr}
	bl	pmsav8_switch_to_kernel
	pop	{r2, lr}
#endif
	@ Non-zero: a signal is queued on current (or a first FP use was
	@ handled), and the task goes on.
	mov	r0, sp			@ struct pt_regs *
	mov	r1, lr			@ EXC_RETURN
	push	{r2, lr}
	bl	do_v7m_invalid_entry
	pop	{r2, lr}
	cmp	r0, #0
	bne	5f
#ifdef CONFIG_PRINTK
	@ Raise the console level first: these lines come before panic() does.
	bl	console_verbose
	adr	r0, strerr
	mrs	r1, ipsr
	ldr	r2, [sp, #S_LR]		@ the interrupted LR, from pt_regs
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
	adr	r0, strpanic
	bl	panic
1:	b	1b

5:
	@ A kernel exception-table fixup resumes the interrupted handler.
	cmp	r0, #2
	beq	6f
	@ Back to user mode through PendSV, which tail-chains, delivers the
	@ signal and installs the user MPU table (svm_mpu_ret_to_user,
	@ entry-common.S).  No other exception is active here: the gate above
	@ and do_v7m_invalid_entry() let only user-mode faults through.
	ldr	r1, =BASEADDR_V7M_SCB
	mov	r0, #V7M_SCB_ICSR_PENDSVSET
	str	r0, [r1, V7M_SCB_ICSR]

6:
	@ As at the end of __irq_entry: only r8-r11 need restoring.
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
	@ No exception frame: never read PSP or build pt_regs, only report.
	@ r0 = CFSR, r1 = HFSR, lr = EXC_RETURN, sp = MSP.
__invalid_entry_noframe:
	cpsid	i
	mov	r2, lr			@ EXC_RETURN
	mov	r3, sp			@ MSP
#ifdef CONFIG_ARM_MPU_TRANSPARENT_EXPAND
	@ printk() and panic() need the kernel table.
	push	{r0-r3}
	bl	pmsav8_switch_to_kernel
	pop	{r0-r3}
#endif
	bl	do_v7m_terminal_noframe	@ panics
1:	b	1b
ENDPROC(__invalid_entry_noframe)

	.align	2
#ifdef CONFIG_ARM_MPU_TRANSPARENT_EXPAND
	@ Exception entry: install the kernel's MPU table.  Whether the user
	@ table was installed before is remembered in this frame, for a nested
	@ return (label 4 of __irq_entry).  S_OLD_R0 holds the interrupted r0,
	@ which only system call paths read, and no v7-M exception frame
	@ reaches do_work_pending() with syscall != 0.
	@ sp is 8-byte aligned after v7m_exception_entry; every push around a
	@ call below is an even number of words, as the AAPCS asks.
	.macro	mpu_enter_kernel
	ldr	r0, =pmsav8_user_installed
	ldr	r1, [r0]
	str	r1, [sp, #S_OLD_R0]
	push	{r0, lr}
	bl	pmsav8_switch_to_kernel
	pop	{r0, lr}
	.endm

	@ Install the user MPU table of tsk->active_mm; preserves EXC_RETURN.
	.macro	mpu_exit_to_user
	push	{r0, lr}
	ldr	r0, [tsk, #TSK_ACTIVE_MM]
	bl	pmsav8_switch_to_user
	pop	{r0, lr}
	.endm
#else
	.macro	mpu_enter_kernel
	.endm
	.macro	mpu_exit_to_user
	.endm
#endif

__irq_entry:
	v7m_exception_entry
	mpu_enter_kernel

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

	@ __mpu_fault_entry joins here, with the same two words pushed.
__irq_exit:
	pop	{r0, lr}
	mov	sp, r0

	@
	@ Check for any pending work if returning to user
	@
	ldr	r1, =BASEADDR_V7M_SCB
	ldr	r0, [r1, V7M_SCB_ICSR]
	tst	r0, V7M_SCB_ICSR_RETTOBASE
	beq	4f			@ nested: back to another handler

	get_thread_info tsk
	ldr	r2, [tsk, #TI_FLAGS]
	movs	r2, r2, lsl #16
	beq	2f			@ no work pending
	mov	r0, #V7M_SCB_ICSR_PENDSVSET
	str	r0, [r1, V7M_SCB_ICSR]	@ raise PendSV
	@ PendSV tail-chains, and its return to user installs the user table
	@ (svm_mpu_ret_to_user, entry-common.S).
	b	3f

4:
#ifdef CONFIG_ARM_MPU_TRANSPARENT_EXPAND
	@ Nested return: back to the user table only if this exception
	@ interrupted a context that had it installed.
	ldr	r2, [sp, #S_OLD_R0]
	cmp	r2, #0
	beq	3f
	get_thread_info tsk
#endif
2:
	mpu_exit_to_user
3:
	@ registers r0-r3 and r12 are automatically restored on exception
	@ return. r4-r7 were not clobbered in v7m_exception_entry so for
	@ correctness they don't need to be restored. So only r8-r11 must be
	@ restored here. The easiest way to do so is to restore r0-r7, too.
	ldmia	sp!, {r0-r11}
	add	sp, #PT_REGS_SIZE-S_IP
	cpsie	i
	@ lr is the EXC_RETURN taken on entry. With FType 0 the hardware set
	@ FPCCR.LSPACT on entry, and nothing in an IRQ clears it (only kernel FP
	@ access does, see fpmve.c), so this return leaves the FP registers alone.
	bx	lr
ENDPROC(__irq_entry)

__pendsv_entry:
	v7m_exception_entry
#ifdef CONFIG_ARM_MPU_TRANSPARENT_EXPAND
	push	{r0, lr}
	bl	pmsav8_switch_to_kernel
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

#ifdef CONFIG_ARM_MPU_TRANSPARENT_EXPAND
	@ MemManage: an IRQ whose handler is pmsav8_fault_handler(regs,
	@ EXC_RETURN).  EXC_RETURN tells user from kernel even on an MSTKERR,
	@ where the CPU did not write the frame pt_regs is built from.
	.align	2
__mpu_fault_entry:
	v7m_exception_entry
	mpu_enter_kernel

	mov	r0, sp
	ldr_this_cpu sp, irq_stack_ptr, r1, r2
	subs	r2, sp, r0		@ on the IRQ stack already?
	rsbscs	r2, r2, #THREAD_SIZE
	movcs	sp, r0

	push	{r0, lr}		@ preserve LR and original SP
	mov	r1, lr
	bl	pmsav8_fault_handler
	b	__irq_exit
ENDPROC(__mpu_fault_entry)
#endif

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
#ifdef CONFIG_ARM_MPU_TRANSPARENT_EXPAND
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
