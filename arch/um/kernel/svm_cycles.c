// SPDX-License-Identifier: GPL-2.0-only
#include <linux/errno.h>
#include <linux/types.h>

int svm_cycles_read(u64 *cycles, unsigned long action)
{
	return -ENODEV;
}

const char *svm_cycles_source(void)
{
	return "absent";
}

bool svm_cycles_wrap_uncertain(void)
{
	return false;
}
