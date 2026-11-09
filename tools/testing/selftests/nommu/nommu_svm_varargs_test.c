// SPDX-License-Identifier: GPL-2.0-only
#include <pthread.h>
#include <stdio.h>
#include <sys/reboot.h>
#include <unistd.h>
#include "nommu_svm_varargs.h"

static int descriptor_virtual;

static int copy_arguments(int count, ...)
{
	va_list source;
	int ok;

	va_start(source, count);
	descriptor_virtual = svm_varargs_is_virtual(source);
	ok = svm_varargs_sum(count, source) == 36 && va_arg(source, int) == 1;
	va_end(source);
	return ok;
}

static int print_arguments(const char *format, ...)
{
	va_list source;
	int result;

	va_start(source, format);
	result = vfprintf(stdout, format, source);
	va_end(source);
	return result > 0;
}

static void *thread_arguments(void *unused)
{
	int result;

	(void)unused;
	result = copy_arguments(8, 1, 2, 3, 4, 5, 6, 7, 8);
	result |= print_arguments("# child va_copy: %s %d %.2f\n", "SVM", 42, 1.25) << 1;
	result |= descriptor_virtual << 2;
	return (void *)(long)result;
}

int main(void)
{
	pthread_t thread;
	void *result = NULL;
	int copied, printed, child = 0;

	puts("TAP version 13\n1..5");
	copied = copy_arguments(8, 1, 2, 3, 4, 5, 6, 7, 8);
	printed = print_arguments("# initial va_copy: %s %d %.2f\n", "SVM", 42, 1.25);
	printf("%s 1 copied lists are independent and retain register/stack arguments\n",
	       copied ? "ok" : "not ok");
	printf("%s 2 initial vfprintf accepts a forwarded list\n", printed ? "ok" : "not ok");
	if (!pthread_create(&thread, NULL, thread_arguments, NULL) &&
	    !pthread_join(thread, &result))
		child = (long)result;
	printf("%s 3 child va_copy accepts the forwarded descriptor\n",
	       child & 1 ? "ok" : "not ok");
	printf("%s 4 child vfprintf accepts the forwarded descriptor\n",
	       child & 2 ? "ok" : "not ok");
	printf("%s 5 child descriptor really uses an SVM VA\n", child & 4 ? "ok" : "not ok");
	fflush(stdout);
	if (getpid() == 1)
		reboot(RB_POWER_OFF);
	return !copied || !printed || child != 7;
}
