/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __UM_MMAN_H
#define __UM_MMAN_H

#include <uapi/asm/mman.h>

#ifdef CONFIG_UML_SVM_GENERIC_MMU
#include <nommu-svm.h>

#define arch_brk_address(addr) uml_svm_alias_to_va(addr)
#define arch_brk_result(addr) uml_svm_va_to_alias(addr)
#define HAVE_ARCH_UNMAPPED_AREA
#define arch_mmap_check arch_mmap_check
int arch_mmap_check(unsigned long addr, unsigned long len, unsigned long flags);
#endif

#endif
