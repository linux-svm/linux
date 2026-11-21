// SPDX-License-Identifier: MIT
/* Copyright (c) 2025 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nommu_svm_user.h"

/* Force runtime input and an observable output across the compiler probe. */
volatile uint32_t ptrdiff_seed = 123456u;
static volatile unsigned int consumed;

__attribute__((noinline)) void sink_ptr(unsigned char *p, size_t n)
{
	consumed = n == 6 ? p[0] + p[n - 1] : 0;
}

__attribute__((noinline)) size_t fmt_dec(unsigned char *out, uint32_t v)
{
	unsigned char temp[21];
	unsigned char *p = temp + 20;
	size_t len;

	do {
		*--p = (unsigned char)(v % 10u + '0');
	} while (v /= 10u);
	len = (size_t)((temp + 20) - p);
	if (len != 6)
		return len;
	memcpy(out, p, len);
	sink_ptr(p, len);
	return len;
}

/* Both incoming local addresses must retain a PHI at -O2. The endpoint
 * leg also exercises a lookup that must not include bytes past temp.
 */
#define LARGE_FORMAT(NAME, OFFSET) \
__attribute__((noinline)) size_t NAME(unsigned char *out, uint32_t v) \
{ \
	unsigned char temp[2048]; \
	unsigned char *p = temp + (OFFSET); \
	size_t len; \
	do { \
		*--p = (unsigned char)(v % 10u + '0'); \
	} while (v /= 10u); \
	len = (size_t)((temp + (OFFSET)) - p); \
	if (len != 6) \
		return len; \
	memcpy(out, p, len); \
	sink_ptr(p, len); \
	return len; \
}

LARGE_FORMAT(fmt_mid_2k, 1024)
LARGE_FORMAT(fmt_end_2k, 2048)

static int check_result(unsigned char *out, size_t len)
{
	return len == 6 && memcmp(out, "123456", 6) == 0 && out[6] == 0 &&
	       consumed == '1' + '6';
}

int svm_test_ptrdiff(void)
{
	unsigned char out[16] = {0};
	size_t len = fmt_dec(out, ptrdiff_seed);

	if (!check_result(out, len)) {
		printf("FAIL: ptrdiff_provenance_test len=%zu\n", len);
		return 1;
	}
	len = fmt_mid_2k(out, ptrdiff_seed);
	if (!check_result(out, len))
		return 2;
	len = fmt_end_2k(out, ptrdiff_seed);
	if (!check_result(out, len))
		return 3;
	return 0;
}

#ifdef SVM_PTRDIFF_STANDALONE
int main(void)
{
	int rc = svm_test_ptrdiff();

	if (!rc)
		puts("PASS: ptrdiff_provenance_test");
	return rc;
}
#endif
