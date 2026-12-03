/* SPDX-License-Identifier: GPL-2.0 */

	.text
	.globl _start
	.type _start,@function
_start:
	call gdb_step_linear
	call gdb_step_taken
	/* Revisit the branch so GDB can also test clearing ZF. */
	call gdb_step_taken
	call gdb_step_not_taken
	call gdb_step_jump
	call gdb_step_call
	call gdb_step_near_taken
	call gdb_step_backward
	call gdb_step_indirect_jump
	call gdb_step_indirect_call
	call gdb_step_syscall

	/* Install a restorer-backed SIGUSR1 handler without libc. */
	sub $32,%rsp
	lea gdb_step_signal_handler(%rip),%rax
	mov %rax,0(%rsp)
	movq $0x04000000,8(%rsp)
	lea gdb_step_signal_restorer(%rip),%rax
	mov %rax,16(%rsp)
	movq $0,24(%rsp)
	mov $13,%eax
	mov $10,%edi
	mov %rsp,%rsi
	xor %edx,%edx
	mov $8,%r10d
	syscall
	add $32,%rsp
	mov $39,%eax
	syscall
	mov %eax,%edi
	mov $10,%esi
	mov $62,%eax
	syscall

	mov $60,%eax
	xor %edi,%edi
	syscall
	ud2

	.globl gdb_step_linear
	.type gdb_step_linear,@function
gdb_step_linear:
	.globl gdb_step_linear_insn
gdb_step_linear_insn:
	nop
	.globl gdb_step_linear_next
gdb_step_linear_next:
	ret

	.globl gdb_step_taken
	.type gdb_step_taken,@function
gdb_step_taken:
	xor %eax,%eax
	.globl gdb_step_taken_insn
gdb_step_taken_insn:
	je gdb_step_taken_target
	.globl gdb_step_taken_next
gdb_step_taken_next:
	ret
	.globl gdb_step_taken_target
gdb_step_taken_target:
	ret

	.globl gdb_step_not_taken
	.type gdb_step_not_taken,@function
gdb_step_not_taken:
	mov $1,%eax
	test %eax,%eax
	.globl gdb_step_not_taken_insn
gdb_step_not_taken_insn:
	je gdb_step_not_taken_target
	.globl gdb_step_not_taken_next
gdb_step_not_taken_next:
	ret
gdb_step_not_taken_target:
	ud2

	.globl gdb_step_jump
	.type gdb_step_jump,@function
gdb_step_jump:
	.globl gdb_step_jump_insn
gdb_step_jump_insn:
	jmp gdb_step_jump_target
	ud2
	.globl gdb_step_jump_target
gdb_step_jump_target:
	ret

	.globl gdb_step_call
	.type gdb_step_call,@function
gdb_step_call:
	.globl gdb_step_call_insn
gdb_step_call_insn:
	call gdb_step_callee
	.globl gdb_step_call_return
gdb_step_call_return:
	ret
	.globl gdb_step_callee
	.globl gdb_step_return_insn
	.type gdb_step_callee,@function
gdb_step_callee:
gdb_step_return_insn:
	ret

	.globl gdb_step_near_taken
	.type gdb_step_near_taken,@function
gdb_step_near_taken:
	xor %eax,%eax
	.globl gdb_step_near_taken_insn
gdb_step_near_taken_insn:
	je gdb_step_near_taken_target
	.space 128,0x90
	ud2
	.globl gdb_step_near_taken_target
gdb_step_near_taken_target:
	ret

	.globl gdb_step_backward
	.type gdb_step_backward,@function
gdb_step_backward:
	jmp gdb_step_backward_prepare
	.globl gdb_step_backward_target
gdb_step_backward_target:
	ret
gdb_step_backward_prepare:
	xor %eax,%eax
	.globl gdb_step_backward_insn
gdb_step_backward_insn:
	je gdb_step_backward_target
	ud2

	.globl gdb_step_indirect_jump
	.type gdb_step_indirect_jump,@function
gdb_step_indirect_jump:
	lea gdb_step_indirect_jump_target(%rip),%rax
	.globl gdb_step_indirect_jump_insn
gdb_step_indirect_jump_insn:
	jmp *%rax
	ud2
	.globl gdb_step_indirect_jump_target
gdb_step_indirect_jump_target:
	ret

	.globl gdb_step_indirect_call
	.type gdb_step_indirect_call,@function
gdb_step_indirect_call:
	lea gdb_step_indirect_callee(%rip),%rax
	.globl gdb_step_indirect_call_insn
gdb_step_indirect_call_insn:
	call *%rax
gdb_step_indirect_call_return:
	ret
	.globl gdb_step_indirect_callee
gdb_step_indirect_callee:
	ret

	.globl gdb_step_syscall
	.type gdb_step_syscall,@function
gdb_step_syscall:
	mov $39,%eax
	.globl gdb_step_syscall_insn
gdb_step_syscall_insn:
	syscall
	.globl gdb_step_syscall_next
gdb_step_syscall_next:
	ret

	.globl gdb_step_signal_handler
	.type gdb_step_signal_handler,@function
gdb_step_signal_handler:
	.globl gdb_step_signal_insn
gdb_step_signal_insn:
	nop
	.globl gdb_step_signal_next
gdb_step_signal_next:
	ret

	.type gdb_step_signal_restorer,@function
gdb_step_signal_restorer:
	mov $15,%eax
	syscall
	ud2
