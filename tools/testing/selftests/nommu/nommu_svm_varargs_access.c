// SPDX-License-Identifier: GPL-2.0-only
#include "nommu_svm_varargs.h"

long svm_varargs_sum(int count, va_list source)
{
	va_list first, second;
	long left = 0, right = 0;

	va_copy(first, source);
	va_copy(second, source);
	for (int i = 0; i < count; i++) {
		left += va_arg(first, int);
		right += va_arg(second, int);
	}
	va_end(second);
	va_end(first);
	return left == right ? left : -1;
}

int svm_varargs_is_virtual(va_list source)
{
	return (unsigned long)source >= 0x1000000000UL &&
		(unsigned long)source - 0x1000000000UL < 0x40000000UL;
}
