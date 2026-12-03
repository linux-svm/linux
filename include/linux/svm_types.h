/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SVM_TYPES_H
#define _LINUX_SVM_TYPES_H

#include <linux/compiler_types.h>
#include <linux/types.h>

/*
 * Storage-form annotations for kernel-held SVM user addresses.  These are
 * sparse-only distinctions: GCC sees the same unsigned-long representation.
 * Keep raw representation crossings in these helpers so sparse can reject
 * accidental VA/PA mixing everywhere else.
 */
typedef unsigned long __bitwise svm_va_t;
typedef unsigned long __bitwise svm_pa_t;

union svm_va_pa_t {
	svm_va_t va;
	svm_pa_t pa;
};

static inline svm_va_t svm_va_from_ulong(unsigned long addr)
{
	return (__force svm_va_t)addr;
}

static inline unsigned long svm_va_to_ulong(svm_va_t addr)
{
	return (__force unsigned long)addr;
}

static inline svm_pa_t svm_pa_from_ulong(unsigned long addr)
{
	return (__force svm_pa_t)addr;
}

static inline unsigned long svm_pa_to_ulong(svm_pa_t addr)
{
	return (__force unsigned long)addr;
}

static inline union svm_va_pa_t svm_va_pa_from_ulong(unsigned long addr,
						      bool is_va)
{
	if (is_va)
		return (union svm_va_pa_t) { .va = svm_va_from_ulong(addr) };
	return (union svm_va_pa_t) { .pa = svm_pa_from_ulong(addr) };
}

static inline unsigned long svm_va_pa_to_ulong(union svm_va_pa_t addr)
{
	/* Both members have the same representation; the caller classifies it. */
	return (__force unsigned long)addr.va;
}

#endif /* _LINUX_SVM_TYPES_H */
