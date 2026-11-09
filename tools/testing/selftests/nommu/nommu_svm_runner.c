// SPDX-License-Identifier: GPL-2.0-only
/* Libc-free PID-1 runner for the packaged SVM userspace CI cases. */
#include <asm/unistd.h>
#include <linux/reboot.h>
#include "nommu_svm_runner.h"

static long syscall4(unsigned long nr, unsigned long a1, unsigned long a2,
		     unsigned long a3, unsigned long a4)
{
	register unsigned long r10 __asm__("r10") = a4;
	register unsigned long r8 __asm__("r8") = 0;

	__asm__ volatile("syscall" : "+a"(nr)
			 : "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8)
			 : "rcx", "r11", "memory");
	return nr;
}

#define PRINT(s) syscall4(__NR_write, 1, (unsigned long)(s), sizeof(s) - 1, 0)


int svm_runner_main(int argc, char **argv)
{
	static const char paths[][32] = {
		"/bootstrap-static", "/bootstrap-dynamic",
		"/pthread-static", "/pthread-dynamic",
	};
	static const char pass[][64] = {
		"ok 1 static bootstrap and malloc\n",
		"ok 2 dynamic bootstrap and malloc\n",
		"ok 3 static pthread\n",
		"ok 4 dynamic pthread\n",
	};
	static const char fail[][64] = {
		"not ok 1 static bootstrap and malloc\n",
		"not ok 2 dynamic bootstrap and malloc\n",
		"not ok 3 static pthread\n",
		"not ok 4 dynamic pthread\n",
	};
	int failed = 0;

	if (syscall4(__NR_getpid, 0, 0, 0, 0) != 1) {
		PRINT("1..0 # SKIP userspace runner requires guest PID 1\n");
		return 4;
	}
	/* Run a real kselftest as a child so its exit cannot kill guest PID 1. */
	if (argc == 2) {
		int status = -1;
		long pid, waited;

		if (syscall4(__NR_mount, 0, (unsigned long)"/proc",
			     (unsigned long)"proc", 0))
			return 1;
		/* The upstream NOMMU tests need contiguous RAM-backed /tmp files. */
		if (syscall4(__NR_mount, 0, (unsigned long)"/tmp",
			     (unsigned long)"ramfs", 0))
			return 1;
		pid = svm_runner_spawn(argv[1]);
		waited = pid > 0 ? syscall4(__NR_wait4, pid,
					 (unsigned long)&status, 0, 0) : -1;
		if (waited == pid && pid > 0 && status == 0)
			PRINT("SVM_KSELFTEST_CHILD_PASS\n");
		else if (waited == pid && pid > 0 && status == (4 << 8))
			PRINT("SVM_KSELFTEST_CHILD_SKIP\n");
		else
			PRINT("SVM_KSELFTEST_CHILD_FAIL\n");
		syscall4(__NR_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
			 LINUX_REBOOT_CMD_POWER_OFF, 0);
		return 1;
	}
	PRINT("TAP version 13\n1..4\n");
	for (unsigned int i = 0; i < 4; i++) {
		int status = -1;
		long pid = svm_runner_spawn(paths[i]);
		long waited = pid > 0 ? syscall4(__NR_wait4, pid,
					(unsigned long)&status, 0, 0) : -1;
		const char *message;
		unsigned long length = 0;

		if (waited == pid && pid > 0 && status == 0) {
			message = pass[i];
		} else {
			message = fail[i];
			failed++;
		}
		while (message[length])
			length++;
		syscall4(__NR_write, 1, (unsigned long)message, length, 0);
	}
	if (failed)
		return 1;
	syscall4(__NR_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
		 LINUX_REBOOT_CMD_POWER_OFF, 0);
	return 1;
}
