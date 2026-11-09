/* SPDX-License-Identifier: GPL-2.0 */
#ifdef __i386__
#include "faultinfo_32.h"
#else
#include "faultinfo_64.h"
#endif

/* x86 page-fault error-code bit 4 identifies instruction fetches. */
#define FAULT_EXEC(fi) ((fi).error_code & 0x10)
