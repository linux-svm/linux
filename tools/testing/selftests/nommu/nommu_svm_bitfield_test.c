// SPDX-License-Identifier: GPL-2.0-only
/* Merged field loads must retain stack identity and translate indirect VAs. */
#include <stdio.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <unistd.h>
#include "nommu_svm_bitfield.h"

void svm_bitfield_fill(struct svm_bitfield_context *context, int word, int flag)
{
	context->reserved_word = word;
	context->old_flag = flag;
}

static int local_fields(void)
{
	return svm_bitfield_local(0, 0) && !svm_bitfield_local(1, 0) &&
		!svm_bitfield_local(0, -1) && !svm_bitfield_local(-1, 1);
}

static int virtual_fields(struct svm_bitfield_context *context)
{
	int ok;

	svm_bitfield_fill(context, 0, 0);
	ok = svm_bitfield_indirect(context);
	svm_bitfield_fill(context, 1, 0);
	ok &= !svm_bitfield_indirect(context);
	svm_bitfield_fill(context, 0, -1);
	ok &= !svm_bitfield_indirect(context);
	return ok;
}

static void *thread_fields(void *unused)
{
	int ok;

	(void)unused;
	ok = local_fields() && svm_bitfield_varargs(8, 1, 2, 3, 4, 5, 6, 7, 8) == 36;
	return (void *)(long)ok;
}

int main(void)
{
	struct svm_bitfield_context *context;
	pthread_t thread;
	void *result = NULL;
	int local, mapped, indirect = 0, released = 0, child = 0;
	int global = 1, nested = 1;
	unsigned int i;

	puts("TAP version 13\n1..7");
	local = local_fields();
	printf("%s 1 merged local fields retain stack identity\n",
	       local ? "ok" : "not ok");
	context = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
		       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	mapped = context != MAP_FAILED &&
		(unsigned long)context >= 0x1000000000UL &&
		(unsigned long)context - 0x1000000000UL < 0x40000000UL;
	printf("%s 2 indirect fixture uses an SVM VA\n", mapped ? "ok" : "not ok");
	if (mapped)
		indirect = virtual_fields(context);
	printf("%s 3 indirect merged fields are translated\n",
	       indirect ? "ok" : "not ok");
	if (context != MAP_FAILED)
		released = !munmap(context, 4096);
	printf("%s 4 fixture mapping is released\n", released ? "ok" : "not ok");
	if (!pthread_create(&thread, NULL, thread_fields, NULL))
		child = !pthread_join(thread, &result) && (long)result == 1;
	printf("%s 5 child stack fields and varargs retain native access\n",
	       child ? "ok" : "not ok");
	for (i = 0; i < 6; i++) {
		int expected = i != 0 && i != 5;

		global &= svm_bitfield_global(i) == expected;
		nested &= svm_bitfield_nested(i / 3, i % 3) == expected;
	}
	printf("%s 6 global array merged fields retain dynamic offsets\n",
	       global ? "ok" : "not ok");
	printf("%s 7 nested global merged fields retain both indices\n",
	       nested ? "ok" : "not ok");
	fflush(stdout);
	if (getpid() == 1)
		reboot(RB_POWER_OFF);
	return !local || !mapped || !indirect || !released || !child || !global || !nested;
}
