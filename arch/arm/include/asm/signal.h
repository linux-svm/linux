/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASMARM_SIGNAL_H
#define _ASMARM_SIGNAL_H

#include <uapi/asm/signal.h>

/* Most things should be clean enough to redefine this at will, if care
   is taken to make libc match.  */

#define _NSIG		64
#define _NSIG_BPW	32
#define _NSIG_WORDS	(_NSIG / _NSIG_BPW)

typedef unsigned long old_sigset_t;		/* at least 32 bits */

typedef struct {
	unsigned long sig[_NSIG_WORDS];
} sigset_t;

#define __ARCH_UAPI_SA_FLAGS	(SA_THIRTYTWO | SA_RESTORER)

#define __ARCH_HAS_SA_RESTORER

#include <asm/sigcontext.h>

void do_rseq_syscall(struct pt_regs *regs);
int do_work_pending(struct pt_regs *regs, unsigned int thread_flags,
		    int syscall);

#ifdef CONFIG_ARM_SVM_TABLE
/* Process context only, without siglock and with IRQs enabled.
 * -1 means an ordinary mm. Top: 0 keeps SP, >0 selects top, <-1 fails.
 */
int arm_svm_on_sig_stack(unsigned long sp);
int arm_svm_sigaltstack_top(unsigned long sp, unsigned long *top);
#endif

#endif
