// SPDX-License-Identifier: GPL-2.0-only
/* Bulk libc operations must accept SVM VAs and return the original VA. */
#include <stdio.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <unistd.h>
#include "nommu_svm_bulk.h"

#define BULK_MAPPING 12288
#define BULK_LENGTH (8192 + 96)

static int is_virtual(const void *pointer)
{
	return pointer != MAP_FAILED &&
		(unsigned long)pointer >= 0x1000000000UL &&
		(unsigned long)pointer - 0x1000000000UL < 0x40000000UL;
}

static unsigned char pattern(size_t index)
{
	return (unsigned char)(index ^ 0x5a);
}

static int check_pattern(const unsigned char *pointer)
{
	for (size_t i = 0; i < BULK_LENGTH; i++)
		if (pointer[i] != pattern(i))
			return 0;
	return 1;
}

int main(void)
{
	unsigned char *source, *destination;
	int mapped, cleared = 0, filled = 0, copied = 0, copied_end = 0;
	int moved = 0, moved_back = 0, released = 1;

	puts("TAP version 13\n1..8");
	source = mmap(NULL, BULK_MAPPING, PROT_READ | PROT_WRITE,
		      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	destination = mmap(NULL, BULK_MAPPING, PROT_READ | PROT_WRITE,
			   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	mapped = is_virtual(source) && is_virtual(destination);
	printf("%s 1 bulk fixtures use SVM VAs\n", mapped ? "ok" : "not ok");
	if (mapped) {
		for (size_t i = 0; i < BULK_LENGTH; i++) {
			source[i] = pattern(i);
			destination[i] = 0xff;
		}
		cleared = svm_bulk_clear(destination, BULK_LENGTH) == destination;
		for (size_t i = 0; i < BULK_LENGTH; i++)
			cleared &= destination[i] == 0;
		filled = svm_bulk_fill(destination, 0x1234, BULK_LENGTH) ==
			 destination;
		for (size_t i = 0; i < BULK_LENGTH; i++)
			filled &= destination[i] == 0x34;
		copied = svm_bulk_copy(destination, source, BULK_LENGTH) == destination &&
			check_pattern(destination);
		copied_end = svm_bulk_copy_end(destination, source, BULK_LENGTH) ==
			destination + BULK_LENGTH && check_pattern(destination);
		moved = svm_bulk_move(destination + 32, destination, BULK_LENGTH) ==
			destination + 32 && check_pattern(destination + 32);
		moved_back = svm_bulk_copy(destination, source, BULK_LENGTH) ==
			     destination;
		moved_back &= svm_bulk_move(destination, destination + 32,
					    BULK_LENGTH - 32) == destination;
		for (size_t i = 0; i < BULK_LENGTH; i++)
			moved_back &= destination[i] ==
					(i < BULK_LENGTH - 32 ? pattern(i + 32) :
					 pattern(i));
	}
	printf("%s 2 variable memset spans pages and returns its VA\n",
	       cleared ? "ok" : "not ok");
	printf("%s 3 nonzero memset writes the low byte across pages\n",
	       filled ? "ok" : "not ok");
	printf("%s 4 variable memcpy preserves bytes and its VA\n",
	       copied ? "ok" : "not ok");
	printf("%s 5 variable mempcpy returns the end VA\n",
	       copied_end ? "ok" : "not ok");
	printf("%s 6 forward overlapping memmove preserves bytes and its VA\n",
	       moved ? "ok" : "not ok");
	printf("%s 7 backward overlapping memmove preserves bytes and its VA\n",
	       moved_back ? "ok" : "not ok");
	if (source != MAP_FAILED)
		released &= !munmap(source, BULK_MAPPING);
	if (destination != MAP_FAILED)
		released &= !munmap(destination, BULK_MAPPING);
	printf("%s 8 bulk mappings are released\n", released ? "ok" : "not ok");
	fflush(stdout);
	if (getpid() == 1)
		reboot(RB_POWER_OFF);
	return !mapped || !cleared || !filled || !copied || !copied_end || !moved ||
	       !moved_back || !released;
}
