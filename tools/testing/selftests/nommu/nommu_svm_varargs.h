/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef NOMMU_SVM_VARARGS_H
#define NOMMU_SVM_VARARGS_H

#include <stdarg.h>

long svm_varargs_sum(int count, va_list source);
int svm_varargs_is_virtual(va_list source);

#endif /* NOMMU_SVM_VARARGS_H */
