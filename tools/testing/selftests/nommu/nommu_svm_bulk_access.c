// SPDX-License-Identifier: GPL-2.0-only
/* Separate compilation keeps memory-operation lengths unknown to GCC. */
#define _GNU_SOURCE
#include <string.h>
#include "nommu_svm_bulk.h"

void *svm_bulk_clear(void *destination, size_t length)
{
	return memset(destination, 0, length);
}

void *svm_bulk_fill(void *destination, int value, size_t length)
{
	return memset(destination, value, length);
}

void *svm_bulk_copy(void *destination, const void *source, size_t length)
{
	return memcpy(destination, source, length);
}

void *svm_bulk_move(void *destination, const void *source, size_t length)
{
	return memmove(destination, source, length);
}

void *svm_bulk_copy_end(void *destination, const void *source, size_t length)
{
	return mempcpy(destination, source, length);
}
