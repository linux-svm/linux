/* SPDX-License-Identifier: GPL-2.0 */
#include <asm/errno.h>

#include <linux/linkage.h>
#include <asm/percpu.h>
#include <asm/desc.h>

#include "../entry/calling.h"

/* x86-64 Linux user selectors; UML's asm/segment.h is not assembly-safe. */
#define UM_NOMMU_USER_CS	0x33
#define UM_NOMMU_USER_DS	0x2b

#ifdef CONFIG_SMP
#error need to stash these variables somewhere else
#endif

#define UM_GLOBAL_VAR(x) .data; .align 8; .globl x; x:; .quad 0

UM_GLOBAL_VAR(current_top_of_stack)
UM_GLOBAL_VAR(current_ptregs)
UM_GLOBAL_VAR(user_resume_ip)

.code64
.section .entry.text, "ax"

.align 8
#undef ENTRY
#define ENTRY(x) .text; .globl x; .type x,%function; x:
#undef END
#define END(x)   .size x, . - x

/*
 * %rcx has the return address (we set it before entering __kernel_vsyscall).
 *
 * Registers on entry:
 * rax  system call number
 * rcx  return address
 * rdi  arg0
 * rsi  arg1
 * rdx  arg2
 * r10  arg3
 * r8   arg4
 * r9   arg5
 *
 * r11 is scratch on entry and receives the saved user flags as on SYSCALL.
 */
ENTRY(__kernel_vsyscall)

	movq	%rsp, %r11

	/* Point rsp to the top of the ptregs array, so we can
           just fill it with a bunch of push'es. */
	movq	current_ptregs, %rsp

	/* 8 bytes * 20 registers (plus 8 for the push) */
	leaq	168(%rsp), %rsp

	/* Construct struct pt_regs on stack */
	pushq	$UM_NOMMU_USER_DS /* pt_regs->ss (index 20) */
	pushq   %r11		/* pt_regs->sp */
	pushfq			/* pt_regs->flags */
	movq	(%rsp), %r11
	pushq	$UM_NOMMU_USER_CS /* pt_regs->cs */
	pushq	%rcx		/* pt_regs->ip */
	pushq	%rax		/* pt_regs->orig_ax */

	PUSH_AND_CLEAR_REGS rax=$-ENOSYS
	cld

	mov %rsp, %rdi
	mov %rdi, %r12

	/*
	 * Switch to current top of stack, so "current->" points
	 * to the right task.
	 */
	movq	current_top_of_stack, %rsp
	call	arch_save_guest_fp
	call	um_syscall_enter
	mov %r12, %rdi

	call	do_syscall_64

	jmp	userspace

END(__kernel_vsyscall)

#ifdef CONFIG_UML_SVM_GENERIC_MMU
/* The host signal return restored the interrupted guest FP registers. */
ENTRY(sas_fault_resume)
	call	arch_save_guest_fp
	jmp	userspace
END(sas_fault_resume)

ENTRY(sas_deferred_fault)
	call	arch_save_guest_fp
	call	os_x86_set_hostfs
	call	sas_handle_deferred_fault
	jmp	userspace
END(sas_deferred_fault)
#endif

/*
 * common userspace returning routine
 *
 * all procedures like syscalls, signal handlers, umh processes, will gate
 * this routine to properly configure registers/stacks.
 *
 * void userspace(struct uml_pt_regs *regs)
 */
ENTRY(userspace)

	/* set stack and pt_regs to the current task */
	call	arch_set_stack_to_current
	/* clear direction flag to meet ABI */
	cld
	/* align the stack for x86_64 ABI */
	and     $-0x10, %rsp
	/* Handle any immediate reschedules or signals */
	call	interrupt_end

	call	arch_set_stack_to_current
	call	arch_restore_guest_fs

	movq	current_ptregs, %rsp

	POP_REGS

	addq	$8, %rsp	/* skip orig_ax */
	popq	user_resume_ip(%rip) /* pt_regs->ip; preserve guest rcx */
	addq	$8, %rsp	/* skip cs */
	popfq			/* pt_regs->flags */
	popq	%rsp

	/*
	* not return w/ ret but w/ jmp as the stack is already popped before
	* entering __kernel_vsyscall
	*/
	jmp	*user_resume_ip(%rip)

END(userspace)
