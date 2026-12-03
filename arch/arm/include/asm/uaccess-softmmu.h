/* SPDX-License-Identifier: GPL-2.0 */
/*
 * User access for CONFIG_SVM.
 *
 * No hardware translates a user address for the kernel, so every access
 * walks the current mm's page table (arch/arm/mm/soft-uaccess.c), and asks
 * the mm to fault the page in when the walk finds no usable entry.  This is
 * the arch/um shape (arch/um/kernel/skas/uaccess.c).  Everything else --
 * get_user(), put_user(), access_ok() -- comes from asm-generic on top of
 * the two copy routines.
 */
#ifndef _ASMARM_UACCESS_SOFTMMU_H
#define _ASMARM_UACCESS_SOFTMMU_H

#include <linux/string.h>
#include <linux/errno.h>
#include <asm/extable.h>

unsigned long __must_check raw_copy_from_user(void *to, const void __user *from,
					      unsigned long n);
unsigned long __must_check raw_copy_to_user(void __user *to, const void *from,
					    unsigned long n);
unsigned long __must_check __clear_user(void __user *to, unsigned long n);
#define __clear_user __clear_user

/* No PAN / domain switching: user memory is never directly reachable. */
static inline unsigned int uaccess_save_and_enable(void)
{
	return 0;
}

static inline void uaccess_restore(unsigned int flags)
{
}

/* Kernel addresses must not be translated through the current user mm. */
static __always_inline int
arm_svm_kernel_copy_nofault(void *dst, const void *src, size_t size)
{
	unsigned char *to = dst;
	const unsigned char *from = src;

	while (size--) {
		unsigned long value;
		int err = 0;

		asm volatile(
			"1: ldrb %1, [%2]\n"
			"2: strb %1, [%3]\n"
			"3:\n"
			".pushsection .text.fixup,\"ax\"\n"
			".align 2\n"
			"4: mov %0, %4\n"
			"b 3b\n"
			".popsection\n"
			".pushsection __ex_table,\"a\"\n"
			".align 3\n"
			".long 1b, 4b\n"
			".long 2b, 4b\n"
			".popsection"
			: "+r" (err), "=&r" (value)
			: "r" (from), "r" (to), "i" (-EFAULT)
			: "cc", "memory");
		if (err)
			return err;
		to++;
		from++;
	}
	return 0;
}

#define __get_kernel_nofault(dst, src, type, label) \
do { \
	if (arm_svm_kernel_copy_nofault(dst, src, sizeof(type))) \
		goto label; \
} while (0)
#define __put_kernel_nofault(dst, src, type, label) \
do { \
	if (arm_svm_kernel_copy_nofault(dst, src, sizeof(type))) \
		goto label; \
} while (0)

#include <asm-generic/uaccess.h>

#endif /* _ASMARM_UACCESS_SOFTMMU_H */
