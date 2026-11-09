// SPDX-License-Identifier: GPL-2.0-only
#include <stdio.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <unistd.h>
#include "nommu_svm_aggregate.h"

static int matches(const struct svm_aggregate *value, unsigned long seed)
{
	for (int i = 0; i < 12; i++)
		if (value->words[i] != seed + i)
			return 0;
	return 1;
}

static int is_virtual(void *pointer)
{
	return pointer != MAP_FAILED && (unsigned long)pointer >= 0x1000000000UL &&
		(unsigned long)pointer - 0x1000000000UL < 0x40000000UL;
}

int main(void)
{
	struct svm_aggregate local, *source, *destination;
	void *first, *second;
	int mapped, copied = 0, loaded = 0, stored = 0, released = 1;

	puts("TAP version 13\n1..5");
	first = mmap(NULL, 8192, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	second = mmap(NULL, 8192, PROT_READ | PROT_WRITE,
		      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	mapped = is_virtual(first) && is_virtual(second);
	printf("%s 1 aggregate fixtures use SVM VAs\n", mapped ? "ok" : "not ok");
	if (mapped) {
		/* Each copy crosses a page boundary with naturally aligned words. */
		source = (struct svm_aggregate *)((char *)first + 4096 - 16);
		destination = (struct svm_aggregate *)((char *)second + 4096 - 32);
		for (int i = 0; i < 12; i++)
			source->words[i] = 0x53564d00UL + i;
		svm_aggregate_copy(destination, source);
		copied = matches(destination, 0x53564d00UL);
		svm_aggregate_copy(destination, destination);
		copied &= matches(destination, 0x53564d00UL);
		svm_aggregate_copy(&local, source);
		loaded = matches(&local, 0x53564d00UL);
		for (int i = 0; i < 12; i++)
			local.words[i] = 0x1000UL + i;
		svm_aggregate_copy(destination, &local);
		stored = matches(destination, 0x1000UL);
	}
	printf("%s 2 heap aggregate copy spans pages\n", copied ? "ok" : "not ok");
	printf("%s 3 aggregate load into local storage\n", loaded ? "ok" : "not ok");
	printf("%s 4 aggregate store from local storage\n", stored ? "ok" : "not ok");
	if (first != MAP_FAILED)
		released &= !munmap(first, 8192);
	if (second != MAP_FAILED)
		released &= !munmap(second, 8192);
	printf("%s 5 aggregate mappings are released\n", released ? "ok" : "not ok");
	fflush(stdout);
	if (getpid() == 1)
		reboot(RB_POWER_OFF);
	return !mapped || !copied || !loaded || !stored || !released;
}
