/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __UM_SVM_TABLE_H
#define __UM_SVM_TABLE_H

#include <linux/types.h>

struct mm_struct;
struct svm_pagetable;

/* Pre-TLS pointers keep native alias identity after the root is installed. */
#define VM_UML_SVM_NATIVE_ALIAS VM_SVM_NATIVE_ALIAS

struct svm_pagetable *uml_svm_pagetable(struct mm_struct *mm);
int uml_svm_table_activate(struct mm_struct *mm);
int uml_svm_table_activate_locked(struct mm_struct *mm);
bool uml_svm_table_stale(struct mm_struct *mm);
int uml_svm_cow_fault(struct mm_struct *mm, unsigned long address);

#ifdef CONFIG_KUNIT
void *uml_svm_table_alloc_page(void *context, unsigned long *user_addr);
#endif

#endif /* __UM_SVM_TABLE_H */
