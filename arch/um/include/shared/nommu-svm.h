/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __UM_NOMMU_SVM_H
#define __UM_NOMMU_SVM_H

#include <uapi/linux/svm_page_table.h>

#define UM_NOMMU_SVM_VA_BASE 0x1000000000ULL
#define UM_NOMMU_SVM_ALIAS_BASE (UM_NOMMU_SVM_VA_BASE + SVM_PT_SPAN)
#define UM_NOMMU_SVM_TABLE_BYTES \
	((SVM_PT_LEVEL_ENTRIES + 1) << SVM_PT_PAGE_SHIFT)
#define UM_NOMMU_SVM_TABLE_START \
	(UM_NOMMU_SVM_VA_BASE - UM_NOMMU_SVM_TABLE_BYTES)

static inline unsigned long uml_svm_va_to_alias(unsigned long address)
{
	if (address >= UM_NOMMU_SVM_VA_BASE && address < UM_NOMMU_SVM_ALIAS_BASE)
		return address + SVM_PT_SPAN;
	return address;
}

static inline unsigned long uml_svm_alias_to_va(unsigned long address)
{
	if (address >= UM_NOMMU_SVM_ALIAS_BASE &&
	    address - UM_NOMMU_SVM_ALIAS_BASE < SVM_PT_SPAN)
		return address - SVM_PT_SPAN;
	return address;
}

#endif
