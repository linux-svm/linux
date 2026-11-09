// SPDX-License-Identifier: GPL-2.0-only
/* This file alone is compiled with the SVM GCC plugin. */

#include "nommu_svm_user.h"

unsigned int svm_test_load(const unsigned int *address)
{
	return *address;
}

void svm_test_store(unsigned int *address, unsigned int value)
{
	*address = value;
}

/* mallocng free_meta uses this aggregate-zeroing shape. */
void svm_test_zero_record(void *address)
{
	struct record { unsigned long words[5]; };
	*(struct record *)address = (struct record) { 0 };
}

/* These builtins lower after the plugin's ordinary load/store walk. */
int svm_test_atomics(void *address)
{
	unsigned char *byte = address;
	unsigned short *half = (void *)(byte + 8);
	unsigned int *word = (void *)(byte + 16);
	unsigned long *wide = (void *)(byte + 24);
	unsigned int *expected = (void *)(byte + 32);

	__atomic_store_n(byte, 1, __ATOMIC_RELEASE);
	__atomic_store_n(half, 2, __ATOMIC_RELEASE);
	__atomic_store_n(word, 3, __ATOMIC_RELEASE);
	__atomic_store_n(wide, 4, __ATOMIC_RELEASE);
	if (__atomic_load_n(byte, __ATOMIC_ACQUIRE) != 1 ||
	    __atomic_load_n(half, __ATOMIC_ACQUIRE) != 2 ||
	    __atomic_load_n(word, __ATOMIC_ACQUIRE) != 3 ||
	    __atomic_load_n(wide, __ATOMIC_ACQUIRE) != 4)
		return 0;
	if (__atomic_exchange_n(word, 5, __ATOMIC_SEQ_CST) != 3 ||
	    __atomic_fetch_add(wide, 2, __ATOMIC_RELAXED) != 4 ||
	    __atomic_load_n(wide, __ATOMIC_RELAXED) != 6)
		return 0;
	*expected = 0;
	if (__atomic_compare_exchange_n(word, expected, 9, 0,
					__ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST) ||
	    *expected != 5 ||
	    !__atomic_compare_exchange_n(word, expected, 9, 0,
					 __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
		return 0;
	if (__sync_fetch_and_add(word, 1) != 9 ||
	    !__sync_bool_compare_and_swap(word, 10, 11))
		return 0;
	__atomic_clear(byte, __ATOMIC_RELEASE);
	if (__atomic_test_and_set(byte, __ATOMIC_ACQUIRE))
		return 0;
	return __atomic_load_n(word, __ATOMIC_RELAXED) == 11;
}
