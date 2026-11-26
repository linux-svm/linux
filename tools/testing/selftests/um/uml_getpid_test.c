// SPDX-License-Identifier: GPL-2.0
/* A portable correctness loop and raw syscall timing for UML and native Linux. */
#define _GNU_SOURCE
#include <stdint.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "../kselftest.h"

static long raw_getpid(void)
{
#ifdef __x86_64__
	long result;

	asm volatile("syscall" : "=a"(result) : "0"((long)SYS_getpid)
		     : "rcx", "r11", "memory");
	return result;
#else
	return syscall(SYS_getpid);
#endif
}

int main(void)
{
	const unsigned long iterations = 10000;
	struct timespec start, end;
	long expected = getpid();
	uint64_t elapsed;
	int ok;

	ksft_print_header();
	ksft_set_plan(1);
	ok = expected > 0 && clock_gettime(CLOCK_MONOTONIC, &start) == 0;
	for (unsigned long i = 0; ok && i < iterations; i++)
		ok = raw_getpid() == expected;
	ok = ok && clock_gettime(CLOCK_MONOTONIC, &end) == 0;
	ksft_test_result(ok, "raw getpid returns the current pid 10000 times\n");
	if (ok) {
		elapsed = (uint64_t)(end.tv_sec - start.tv_sec) * 1000000000ULL +
			end.tv_nsec - start.tv_nsec;
		ksft_print_msg("duration_ns %u %llu\n", ksft_test_num(),
			       (unsigned long long)elapsed);
		ksft_print_msg("raw_getpid iterations=%lu elapsed_ns=%llu average_ns=%llu\n",
			       iterations, (unsigned long long)elapsed,
			       (unsigned long long)(elapsed / iterations));
	}
	ksft_finished();
}
