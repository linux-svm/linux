// SPDX-License-Identifier: GPL-2.0
#include <unistd.h>
#include <stdint.h>

int main(void)
{
	uint64_t value;

	asm volatile("movq %%xmm15, %0" : "=r"(value));
	return getpid() <= 0 || value != UINT64_C(0x0123456789abcdef);
}
