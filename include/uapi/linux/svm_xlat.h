/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef _UAPI_LINUX_SVM_XLAT_H
#define _UAPI_LINUX_SVM_XLAT_H

/* Spec 1.3 TP-relative ABI base for the kernel, uClibc and compiler_plugin.
 * Era 3 uses this constant; era-2 consumers use -4*SVM_XLAT_WORDS. */
#define SVM_XLAT_INLINE_BASE (-320)
#define SVM_XLAT_INLINE_WORD(base, word) ((base) + 4 * (word))

#endif
