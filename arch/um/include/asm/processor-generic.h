/* SPDX-License-Identifier: GPL-2.0 */
/* 
 * Copyright (C) 2000 - 2007 Jeff Dike (jdike@{addtoit,linux.intel}.com)
 */

#ifndef __UM_PROCESSOR_GENERIC_H
#define __UM_PROCESSOR_GENERIC_H

struct pt_regs;

struct task_struct;

#include <asm/ptrace.h>
#include <sysdep/archsetjmp.h>

#include <linux/prefetch.h>

#include <asm/cpufeatures.h>

struct mm_struct;

#if defined(CONFIG_UML_NOMMU_SAS) && defined(CONFIG_64BIT)
/* XSAVE/XRSTOR require a 64-byte-aligned per-task register image. */
#define ARCH_MIN_TASKALIGN 64
#endif

struct thread_struct {
	/* This task is waiting for its separate host userspace process. */
	bool user_running;
	/* Deferred SIGSYS text rewrite; consumed on this task's kernel stack. */
	unsigned long zpoline_pending_ip;
	/* Temporary INT3 used to emulate guest PTRACE_SINGLESTEP. */
	unsigned long single_step_addr;
	u8 single_step_opcode;
	bool single_step_active;
	struct pt_regs *segv_regs;
	struct task_struct *prev_sched;
	struct arch_thread arch;
	jmp_buf switch_buf;
	struct {
		struct {
			int (*proc)(void *);
			void *arg;
		} thread;
	} request;

	void *segv_continue;

	/* Contains variable sized FP registers */
#if defined(CONFIG_UML_NOMMU_SAS) && defined(CONFIG_64BIT)
	struct pt_regs regs __aligned(64);
#else
	struct pt_regs regs;
#endif
};

#define INIT_THREAD \
{ \
	.regs		   	= EMPTY_REGS,	\
	.prev_sched		= NULL, \
	.arch			= INIT_ARCH_THREAD, \
	.request		= { } \
}

/*
 * User space process size: 3GB (default).
 */
extern unsigned long task_size;

#ifdef CONFIG_UML_SVM_GENERIC_MMU
#include <nommu-svm.h>
#endif
#define TASK_SIZE (task_size)

#undef STACK_TOP
#undef STACK_TOP_MAX

extern unsigned long stacksizelim;

#define STACK_ROOM	(stacksizelim)
#ifdef CONFIG_UML_SVM_GENERIC_MMU
#define STACK_TOP	((unsigned long)UM_NOMMU_SVM_ALIAS_BASE - 2 * PAGE_SIZE)
#else
#define STACK_TOP	(TASK_SIZE - 2 * PAGE_SIZE)
#endif
#define STACK_TOP_MAX	STACK_TOP

/* This decides where the kernel will search for a free chunk of vm
 * space during mmap's.
 */
#ifdef CONFIG_UML_SVM_GENERIC_MMU
#define TASK_UNMAPPED_BASE	((unsigned long)UM_NOMMU_SVM_VA_BASE)
#else
#define TASK_UNMAPPED_BASE	(0x40000000)
#endif

extern void start_thread(struct pt_regs *regs, unsigned long entry, 
			 unsigned long stack);

struct cpuinfo_um {
	unsigned long loops_per_jiffy;
	int cache_alignment;
	union {
		__u32		x86_capability[NCAPINTS + NBUGINTS];
		unsigned long	x86_capability_alignment;
	};
};

extern struct cpuinfo_um boot_cpu_data;

#define cache_line_size()	(boot_cpu_data.cache_alignment)

#define KSTK_REG(tsk, reg) get_thread_reg(reg, &tsk->thread.switch_buf)
extern unsigned long __get_wchan(struct task_struct *p);

#endif
