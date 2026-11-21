/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef NOMMU_SVM_USER_H
#define NOMMU_SVM_USER_H

#include <stddef.h>

unsigned int svm_test_load(const unsigned int *address);
int svm_test_pointer_identity(void);
int svm_test_ptrdiff(void);
void svm_test_store(unsigned int *address, unsigned int value);
void *sv_virt2phys(const void *address, size_t size);
int svm_test_main(void);
long svm_test_clone_vm(unsigned long flags, void *stack,
		       int (*fn)(void *), void *arg);

void svm_test_zero_record(void *address);
int svm_test_atomics(void *address);

#endif /* NOMMU_SVM_USER_H */
