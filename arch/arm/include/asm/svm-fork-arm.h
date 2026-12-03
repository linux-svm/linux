/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __ASM_ARM_SVM_FORK_ARM_H
#define __ASM_ARM_SVM_FORK_ARM_H

#include <linux/types.h>

#ifdef CONFIG_SVM
struct pt_regs;
struct task_struct;

/*
 * copy_thread(): move the stack PAs the fork child @p inherited into its
 * own stack blocks.  @stub: the child returns into the libc fork stub on
 * the copied stack (no new stack was given).
 */
void svm_fork_rebase_child(struct task_struct *p, struct pt_regs *regs,
			   bool stub);
#endif

#endif /* __ASM_ARM_SVM_FORK_ARM_H */
