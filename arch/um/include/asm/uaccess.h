/* SPDX-License-Identifier: GPL-2.0 */
/* 
 * Copyright (C) 2002 Jeff Dike (jdike@karaya.com)
 * Copyright (C) 2015 Richard Weinberger (richard@nod.at)
 */

#ifndef __UM_UACCESS_H
#define __UM_UACCESS_H

#include <asm/elf.h>
#include <linux/unaligned.h>
#include <nommu-svm.h>
#include <sysdep/faultinfo.h>

#define __under_task_size(addr, size) \
	(((unsigned long) (addr) < TASK_SIZE) && \
	 (((unsigned long) (addr) + (size)) < TASK_SIZE))

#define __addr_range_nowrap(addr, size) \
	((unsigned long) (addr) <= ((unsigned long) (addr) + (size)))

#ifdef CONFIG_MMU
extern unsigned long raw_copy_from_user(void *to, const void __user *from, unsigned long n);
extern unsigned long raw_copy_to_user(void __user *to, const void *from, unsigned long n);
extern unsigned long __clear_user(void __user *mem, unsigned long len);
static inline int __access_ok(const void __user *ptr, unsigned long size);

/* Teach asm-generic/uaccess.h that we have C functions for these. */
#define __access_ok __access_ok
#define __clear_user __clear_user

#define INLINE_COPY_USER

static inline int __access_ok(const void __user *ptr, unsigned long size)
{
	unsigned long addr = (unsigned long)ptr;

	if (IS_ENABLED(CONFIG_UML_SVM_GENERIC_MMU))
		addr = uml_svm_alias_to_va(addr);
	return __addr_range_nowrap(addr, size) && __under_task_size(addr, size);
}
#endif

#if defined(CONFIG_SVM_PAGETABLE) || defined(CONFIG_UML_SVM_GENERIC_MMU)
#define untagged_addr(addr) \
	((__typeof__(addr))uml_svm_alias_to_va((unsigned long)(addr)))
#endif

#ifdef CONFIG_SVM_PAGETABLE
extern unsigned long raw_copy_from_user(void *to, const void __user *from,
					unsigned long n);
extern unsigned long raw_copy_to_user(void __user *to, const void *from,
				      unsigned long n);
extern unsigned long __clear_user(void __user *to, unsigned long n);
#define __clear_user __clear_user
#define INLINE_COPY_USER
#endif

#ifdef CONFIG_NOMMU_SVM

static inline bool
um_nommu_svm_address(unsigned long address)
{
	return address >= UM_NOMMU_SVM_VA_BASE;
}

extern int nommu_svm_copy_to_user(void __user *address,
				    const void *source,
				    size_t size);

extern int nommu_svm_copy_from_user(void *destination,
				      const void __user *address,
				      size_t size);
extern bool nommu_svm_usercopy_requires_translation(unsigned long address);

static inline __must_check unsigned long
raw_copy_to_user(void __user *to,
		 const void *from,
		 unsigned long n)
{
	int ret;

	if (!nommu_svm_usercopy_requires_translation((unsigned long)to)) {
		memcpy((void __force *)to, from, n);
		return 0;
	}

	ret = nommu_svm_copy_to_user(to, from, n);
	if (ret != -EOPNOTSUPP)
		return ret ? n : 0;

	memcpy((void __force *)to, from, n);
	return 0;
}

static inline __must_check unsigned long
raw_copy_from_user(void *to,
		   const void __user *from,
		   unsigned long n)
{
	int ret;

	if (!nommu_svm_usercopy_requires_translation((unsigned long)from)) {
		memcpy(to, (const void __force *)from, n);
		return 0;
	}

	ret = nommu_svm_copy_from_user(to, from, n);
	if (ret != -EOPNOTSUPP)
		return ret ? n : 0;

	memcpy(to, (const void __force *)from, n);
	return 0;
}

static inline unsigned long
um_nommu_svm_clear_user(void __user *to, unsigned long n)
{
	static const unsigned char zeroes[PAGE_SIZE];
	unsigned long address = (unsigned long)to;
	unsigned long done = 0;

	while (done < n) {
		unsigned long cur = address + done;
		unsigned long offset = cur & (PAGE_SIZE - 1);
		unsigned long chunk = PAGE_SIZE - offset;
		int ret;

		if (chunk > n - done)
			chunk = n - done;

		ret = nommu_svm_copy_to_user((void __user *)cur, zeroes, chunk);
		if (ret)
			return n - done;

		done += chunk;
	}

	return 0;
}

/*
 * asm-generic/uaccess.h defines its direct-memset fallback only if this
 * macro isn't defined. Do this before including that header.
 */
#define __clear_user um_nommu_svm_clear_user

#endif /* CONFIG_NOMMU_SVM */

#include <asm-generic/uaccess.h>

#ifdef CONFIG_SVM_PAGETABLE
static __always_inline int uml_svm_get_user_fn(size_t size,
					     const void __user *ptr, void *value)
{
	if (unlikely(raw_copy_from_user(value, ptr, size))) {
		memset(value, 0, size);
		return -EFAULT;
	}
	return 0;
}

/* A failed scalar read must be zero even after a partial native copy. */
#undef __get_user_fn
#define __get_user_fn(sz, u, k) uml_svm_get_user_fn(sz, u, k)
#endif

/*
 * Keep UML's fault-recovery nofault accessors available without MMU too.
 * Override the asm-generic direct-dereference fallback after including it.
 */
#undef __get_kernel_nofault
#define __get_kernel_nofault(dst, src, type, err_label)			\
do {									\
	int __faulted;							\
									\
	___backtrack_faulted(__faulted);				\
	if (__faulted) {						\
		*((type *)dst) = (type) 0;				\
		goto err_label;						\
	}								\
	*((type *)dst) = get_unaligned((type *)(src));			\
	barrier();							\
	current->thread.segv_continue = NULL;				\
} while (0)

#undef __put_kernel_nofault
#define __put_kernel_nofault(dst, src, type, err_label)			\
do {									\
	int __faulted;							\
									\
	___backtrack_faulted(__faulted);				\
	if (__faulted)							\
		goto err_label;						\
	put_unaligned(*((type *)src), (type *)(dst));			\
	barrier();							\
	current->thread.segv_continue = NULL;				\
} while (0)

#endif
