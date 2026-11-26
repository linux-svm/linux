// SPDX-License-Identifier: GPL-2.0-only
/* PID-1 syscall interception probe for SAS native executable allocations. */
#include <asm/unistd.h>
#include <linux/reboot.h>
#include <sys/mman.h>
#include "nommu_svm_runner.h"

#define SAS_SYSCALL_PAGES 512
static void *pages[SAS_SYSCALL_PAGES];

static long raw_syscall(unsigned long nr, unsigned long a1, unsigned long a2,
			unsigned long a3, unsigned long a4, unsigned long a5,
			unsigned long a6)
{
	register unsigned long r10 __asm__("r10") = a4;
	register unsigned long r8 __asm__("r8") = a5;
	register unsigned long r9 __asm__("r9") = a6;

	__asm__ volatile("syscall" : "+a"(nr)
			 : "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8),
			   "r"(r9) : "rcx", "r11", "memory");
	return nr;
}

#define PRINT(message) raw_syscall(__NR_write, 1, (unsigned long)(message), \
				 sizeof(message) - 1, 0, 0, 0)

#include "nommu_tap_time.h"

static int mode_matches(const char *argument, const char *mode)
{
	while (*argument && *argument == *mode) {
		argument++;
		mode++;
	}
	return *argument == *mode;
}

int svm_runner_main(int argc, char **argv)
{
	long long start_ns;
	/* x86-64: mov $__NR_getpid,%eax; syscall; ret. */
	static const unsigned char code[] = {
		0xb8, __NR_getpid, 0, 0, 0, 0x0f, 0x05, 0xc3,
	};
	unsigned int n, count = 0;
	int ok = 1, rewritten = 1, expected = -1;

	if (argc == 2) {
		if (mode_matches(argv[1], "zpoline"))
			expected = 1;
		else if (mode_matches(argv[1], "seccomp"))
			expected = 0;
		else
			return 1;
	} else if (argc != 1) {
		return 1;
	}
	if (expected < 0)
		PRINT("TAP version 13\n1..2\n");
	else
		PRINT("TAP version 13\n1..3\n");
	start_ns = tap_clock_ns();
	if (raw_syscall(__NR_getpid, 0, 0, 0, 0, 0, 0) != 1) {
		TAP_RESULT(start_ns, "not ok", 1, "native PID1 syscall was not intercepted\n");
		return 1;
	}
	TAP_RESULT(start_ns, "ok", 1, "native PID1 syscall is intercepted\n");
	for (n = 0; n < SAS_SYSCALL_PAGES; n++) {
		unsigned char *page;
		unsigned int i;
		long address;

		address = raw_syscall(__NR_mmap, 0, 4096,
				      PROT_READ | PROT_WRITE | PROT_EXEC,
				      MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
		if (address < 0) {
			ok = 0;
			break;
		}
		page = (void *)address;
		for (i = 0; i < sizeof(code); i++)
			page[i] = code[i];
		pages[count++] = page;
		if (((long (*)(void))page)() != 1) {
			ok = 0;
			break;
		}
		if (expected >= 0) {
			rewritten &= page[5] == (expected ? 0xff : 0x0f) &&
				page[6] == (expected ? 0xd0 : 0x05);
			if (((long (*)(void))page)() != 1)
				rewritten = 0;
		}
	}
	for (n = 0; n < count; n++)
		if (raw_syscall(__NR_munmap, (unsigned long)pages[n],
				4096, 0, 0, 0, 0))
			ok = 0;
	if (ok)
		TAP_RESULT(start_ns, "ok", 2, "syscalls on 512 native executable pages are intercepted\n");
	else
		TAP_RESULT(start_ns, "not ok", 2, "executable page interception or cleanup failed\n");
	if (expected >= 0) {
		if (ok && rewritten)
			PRINT("ok 3 executable syscall bytes and repeat calls match mode\n");
		else
			PRINT("not ok 3 syscall rewriting does not match mode\n");
	}
	raw_syscall(__NR_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
		    LINUX_REBOOT_CMD_POWER_OFF, 0, 0, 0);
	return 1;
}
