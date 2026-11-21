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

#include <asm-generic/uaccess.h>

#endif /* _ASMARM_UACCESS_SOFTMMU_H */
