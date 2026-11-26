/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __KSELFTEST_TIME_H
#define __KSELFTEST_TIME_H

#include <time.h>

#include "kselftest.h"

static inline long long ksft_monotonic_ns(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts))
		return -1;
	return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static inline void ksft_print_elapsed_ns(long long start_ns)
{
	long long end_ns = ksft_monotonic_ns();

	if (start_ns >= 0 && end_ns >= start_ns)
		ksft_print_msg("duration_ns %u %lld\n", ksft_test_num(),
			       end_ns - start_ns);
}

/* The expression emits one TAP result. */
#define ksft_time_case(expr) do {					\
	long long start_ns = ksft_monotonic_ns();			\
	expr;								\
	ksft_print_elapsed_ns(start_ns);				\
} while (0)

#define timed_result(test, ...) ksft_time_case(ksft_test_result(test, __VA_ARGS__))

#endif
