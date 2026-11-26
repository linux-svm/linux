/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef NOMMU_TAP_TIME_H
#define NOMMU_TAP_TIME_H

#include <time.h>

/* These PID 1 probes are linked without libc. */
static long long tap_clock_ns(void)
{
	struct timespec ts;

	if (raw_syscall(__NR_clock_gettime, CLOCK_MONOTONIC, (unsigned long)&ts,
			0, 0, 0, 0))
		return -1;
	return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void tap_write_elapsed(char *line, unsigned int len, long long elapsed)
{
	unsigned int pos = len - 1;

	do {
		line[--pos] = '0' + elapsed % 10;
		elapsed /= 10;
	} while (elapsed);
	raw_syscall(__NR_write, 1, (unsigned long)line, len, 0, 0, 0);
}

#define TAP_RESULT(start, status, number, detail) do {			\
	long long end = tap_clock_ns();					\
	char line[] = "# duration_ns " #number " 0000000000000000000\n";	\
	PRINT(status " " #number " " detail);				\
	if ((start) >= 0 && end >= (start))				\
		tap_write_elapsed(line, sizeof(line) - 1, end - (start));	\
	(start) = tap_clock_ns();					\
} while (0)

#endif
