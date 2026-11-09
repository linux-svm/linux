/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SVM_PRCTL_H
#define _LINUX_SVM_PRCTL_H

#include <uapi/linux/svm_prctl.h>

/*
 * Backends selecting SVM_USER_HELPERS implement the SVM prctl family.
 * They validate the process ABI, user arguments and architecture state,
 * and acquire the owning mm's mapping lock as needed.
 */
long arch_svm_prctl(unsigned int option, unsigned long arg2,
		    unsigned long arg3, unsigned long arg4, unsigned long arg5);

#endif /* _LINUX_SVM_PRCTL_H */
