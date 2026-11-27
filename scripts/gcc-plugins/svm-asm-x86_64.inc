/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Translate an explicitly selected SVM access before issuing the load/store.
 * Input: %rdi = logical address, %rsi = width in bytes. Output: %rax.
 * Follow SysV call alignment and preserve live caller-saved registers/flags.
 * The span must fit one translated mapping. Reserve or stage larger accesses
 * in the caller. Use the hidden translator only when building libc itself.
 */
.macro svm_translate_span translator=sv_virt2phys
	call \translator
.endm
