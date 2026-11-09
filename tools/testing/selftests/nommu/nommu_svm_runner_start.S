/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __x86_64__
#error "The SVM userspace CI runner supports UML x86_64 only"
#endif

.text
.global _start
.type _start, @function
_start:
	xorl %ebp, %ebp
	movq (%rsp), %rdi
	leaq 8(%rsp), %rsi
	andq $-16, %rsp
	call svm_runner_main
	movl %eax, %edi
	movl $60, %eax
	syscall
.size _start, .-_start

/* Keep the vfork child in assembly until exec/exit: no parent C frame writes. */
.global svm_runner_spawn
.type svm_runner_spawn, @function
svm_runner_spawn:
	movq %rdi, %r8
	movl $58, %eax /* __NR_vfork */
	syscall
	testq %rax, %rax
	jnz 1f
	subq $24, %rsp
	movq %r8, (%rsp)
	movq $0, 8(%rsp)
	movq %r8, %rdi
	movq %rsp, %rsi
	leaq 8(%rsp), %rdx
	movl $59, %eax /* __NR_execve */
	syscall
	movl $127, %edi
	movl $60, %eax
	syscall
1:
	ret
.size svm_runner_spawn, .-svm_runner_spawn

.section .note.GNU-stack,"",@progbits
