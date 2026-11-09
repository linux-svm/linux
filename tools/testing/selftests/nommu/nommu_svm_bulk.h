/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef NOMMU_SVM_BULK_H
#define NOMMU_SVM_BULK_H

#include <stddef.h>

void *svm_bulk_clear(void *destination, size_t length);
void *svm_bulk_fill(void *destination, int value, size_t length);
void *svm_bulk_copy(void *destination, const void *source, size_t length);
void *svm_bulk_copy_end(void *destination, const void *source, size_t length);
void *svm_bulk_move(void *destination, const void *source, size_t length);

#endif /* NOMMU_SVM_BULK_H */
