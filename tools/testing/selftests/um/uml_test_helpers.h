/* SPDX-License-Identifier: GPL-2.0 */
#ifndef UML_TEST_HELPERS_H
#define UML_TEST_HELPERS_H

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../kselftest.h"

/* fs/proc/meminfo.c emits MmapCopy only for CONFIG_MMU=n. */
static inline int is_nommu(void)
{
	FILE *file = fopen("/proc/meminfo", "r");
	char line[256];
	int nommu = 0;

	if (!file)
		ksft_exit_fail_msg("cannot read /proc/meminfo: errno=%d\n", errno);
	while (fgets(line, sizeof(line), file))
		if (!strncmp(line, "MmapCopy:", 9))
			nommu = 1;
	if (ferror(file))
		ksft_exit_fail_msg("cannot determine MMU support from /proc/meminfo\n");
	fclose(file);
	return nommu;
}

#endif
