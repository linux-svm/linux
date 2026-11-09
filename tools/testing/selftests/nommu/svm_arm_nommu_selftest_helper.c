// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	if (argc != 2)
		return 2;

	if (!strcmp(argv[1], "mount")) {
		if (mount("proc", "/proc", "proc", 0, NULL)) {
			printf("T18_ARM_PROC_MOUNT_ERRNO=%d\n", errno);
			return 1;
		}
		puts("T18_ARM_PROC_MOUNT_PASS");
		return 0;
	}

	if (!strcmp(argv[1], "halt")) {
		sync();
		if (reboot(RB_HALT_SYSTEM)) {
			printf("T18_ARM_HALT_ERRNO=%d\n", errno);
			return 1;
		}
		return 0;
	}

	return 2;
}
