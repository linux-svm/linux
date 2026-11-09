/* SPDX-License-Identifier: GPL-2.0-only */
/* A static PIE avoids depending on libc's SVM bootstrap support. */

#ifndef __x86_64__
#error "The initial SVM syscall fixture supports UML x86_64 only"
#endif

.section .note.svm,"a",@note
.balign 4
.long 4, 8, 1
.asciz "SVM"
.balign 4
.long 2, 48
.balign 4

.text
.global _start
.type _start, @function
_start:
	xorl %ebp, %ebp
	andq $-16, %rsp
	call svm_test_main
#ifdef SVM_TEST_INIT
	/* A successful fixture can be PID 1 in a libc-free CI rootfs. */
	testl %eax, %eax
	jnz 1f
	movl $39, %eax /* __NR_getpid, x86_64 */
	syscall
	cmpl $1, %eax
	je 2f
	xorl %eax, %eax
	jmp 1f
2:
	movl $169, %eax /* __NR_reboot, x86_64 */
	movl $0xfee1dead, %edi
	movl $0x28121969, %esi
	movl $0x4321fedc, %edx /* LINUX_REBOOT_CMD_POWER_OFF */
	xorl %r10d, %r10d
	syscall
1:
#endif
	movl %eax, %edi
	movl $60, %eax
	syscall
.size _start, .-_start

/* clone(flags, stack, fn, arg) with a separate user stack for CLONE_VM. */
.global svm_test_clone_vm
.type svm_test_clone_vm, @function
svm_test_clone_vm:
	subq $16, %rsi
	movq %rcx, (%rsi)
	movq %rdx, 8(%rsi)
	movl $56, %eax /* __NR_clone, x86_64 */
	xorl %edx, %edx
	xorl %r10d, %r10d
	xorl %r8d, %r8d
	syscall
	testq %rax, %rax
	jnz 1f
	popq %rdi
	popq %rax
	call *%rax
	movl %eax, %edi
	movl $60, %eax /* __NR_exit, x86_64 */
	syscall
1:
	ret
.size svm_test_clone_vm, .-svm_test_clone_vm

.section .note.GNU-stack,"",@progbits
