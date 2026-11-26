/* SPDX-License-Identifier: GPL-2.0 */
#ifndef NOMMU_H
#define NOMMU_H

#include <stdio.h>
#include <string.h>
#include <time.h>

static inline long long ksft_monotonic_ns(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts))
		return -1;
	return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/* The expression emits one TAP result. */
#define ksft_time_case(expr) do {					\
	long long start_ns = ksft_monotonic_ns();			\
	long long end_ns;						\
									\
	expr;								\
	end_ns = ksft_monotonic_ns();					\
	if (start_ns >= 0 && end_ns >= start_ns)				\
		ksft_print_msg("duration_ns %u %lld\n", ksft_test_num(),	\
			       end_ns - start_ns);				\
} while (0)

#define timed_result(test, ...) ksft_time_case(ksft_test_result(test, __VA_ARGS__))

/* Returns 1 for NOMMU, 0 for MMU, and -1 if /proc/meminfo is unavailable. */
static inline int ksft_is_nommu(void)
{
	FILE *fp;
	char line[256];
	int nommu = 0;

	fp = fopen("/proc/meminfo", "r");
	if (!fp)
		return -1;

	while (fgets(line, sizeof(line), fp)) {
		if (strncmp(line, "MmapCopy:", sizeof("MmapCopy:") - 1) == 0) {
			nommu = 1;
			break;
		}
	}

	if (ferror(fp))
		nommu = -1;
	fclose(fp);

	return nommu;
}

#endif
