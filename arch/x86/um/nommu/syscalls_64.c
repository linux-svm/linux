// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2003 - 2007 Jeff Dike (jdike@{addtoit,linux.intel}.com)
 * Copyright 2003 PathScale, Inc.
 *
 * Licensed under the GPL
 */

#include <linux/sched.h>
#include <linux/sched/mm.h>
#include <linux/syscalls.h>
#include <linux/uaccess.h>
#include <linux/nommu_svm.h>
#include <asm/fsgsbase.h>
#include <asm/prctl.h> /* XXX This should get the constants from libc */
#include <asm/svm_table.h>
#include <registers.h>
#include <os.h>
#include "syscalls.h"

/*
 * The guest libc can change FS, which confuses the host libc.
 * In fact, changing FS directly is not supported (check
 * man arch_prctl). So, whenever we make a host syscall,
 * we should be changing FS to the original FS (not the
 * one set by the guest libc). This original FS is stored
 * in host_fs.
 */
long long host_fs = -1;

static u64 sas_xstate_mask;
static u32 sas_mxcsr_mask = 0xffbf;
static bool sas_xgetbv1;

static u64 sas_fp_inuse(void)
{
	u32 low, high;

	asm volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(1));
	return (u64)high << 32 | low;
}

static void __init sas_cpuid(u32 leaf, u32 subleaf, u32 regs[4])
{
	asm volatile("cpuid"
		     : "=a"(regs[0]), "=b"(regs[1]),
		       "=c"(regs[2]), "=d"(regs[3])
		     : "0"(leaf), "2"(subleaf));
}

static int __init um_nommu_init_fp(void)
{
	u32 regs[4], low, high;
	u64 enabled;
	u32 legacy[128] __aligned(16);
	unsigned int bit;

	BUILD_BUG_ON(offsetof(struct task_struct, thread.regs.regs.fp) % 64);
	asm volatile("fxsaveq %0" : "=m"(legacy));
	if (legacy[7])
		sas_mxcsr_mask = legacy[7];
	sas_cpuid(1, 0, regs);
	if ((regs[2] & ((1U << 26) | (1U << 27))) !=
	    ((1U << 26) | (1U << 27)) || host_fp_size < 576)
		return 0;

	asm volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
	enabled = (u64)high << 32 | low;
	sas_xstate_mask = enabled & 3;
	/* Include only user components represented in the host's saved layout. */
	for (bit = 2; bit < 64; bit++) {
		if (!(enabled & (1ULL << bit)))
			continue;
		sas_cpuid(0xd, bit, regs);
		if (regs[0] && !(regs[2] & 1) &&
		    (u64)regs[1] + regs[0] <= host_fp_size)
			sas_xstate_mask |= 1ULL << bit;
	}
	sas_cpuid(0xd, 1, regs);
	sas_xgetbv1 = regs[0] & (1U << 2);
	pr_info("SAS: xstate mask %#llx, context size %lu bytes\n",
		sas_xstate_mask, host_fp_size);
	return 0;
}
arch_initcall(um_nommu_init_fp);

void um_sas_setup_new_exec(void)
{
	struct uml_pt_regs *regs = &current->thread.regs.regs;
	u32 *legacy = (void *)regs->fp;

	/* SAS does not perform a host exec to reset the architectural FP state. */
	/* Keep the ptrace software-reserved bytes in the legacy area intact. */
	memset(regs->fp, 0, 464);
	if (host_fp_size > 512)
		memset((char *)regs->fp + 512, 0, host_fp_size - 512);
	legacy[0] = 0x037f;
	legacy[6] = 0x1f80;
	legacy[7] = sas_mxcsr_mask;
}

int arch_validate_guest_fp(const void *fp)
{
	const u32 *legacy = fp;
	const u64 *header = (const u64 *)((const char *)fp + 512);
	unsigned int i;

	if (legacy[6] & ~sas_mxcsr_mask)
		return -EINVAL;
	if (!sas_xstate_mask)
		return 0;
	/* XRSTOR accepts only the standard, enabled user-state layout. */
	if ((header[0] & ~sas_xstate_mask) || header[1])
		return -EINVAL;
	for (i = 2; i < 8; i++)
		if (header[i])
			return -EINVAL;
	return 0;
}

int os_x86_arch_prctl(int pid, int option, unsigned long *arg2)
{
	if (!host_has_fsgsbase)
		return os_arch_prctl(pid, option, arg2);

	switch (option) {
	case ARCH_SET_FS:
		/* ARCH_SET_FS takes the base itself, not a pointer to it. */
		wrfsbase((unsigned long)arg2);
		break;
	case ARCH_SET_GS:
		/* ARCH_SET_GS takes the base itself, not a pointer to it. */
		wrgsbase((unsigned long)arg2);
		break;
	case ARCH_GET_FS:
		*arg2 = rdfsbase();
		break;
	case ARCH_GET_GS:
		*arg2 = rdgsbase();
		break;
	default:
		pr_warn("%s: unsupported option: 0x%x", __func__, option);
		break;
	}

	return 0;
}

void arch_save_guest_fp(void)
{
	/* Save before alias activation or any other scheduling host operation. */
	struct uml_pt_regs *regs = &current->thread.regs.regs;
	u64 inuse, *header = (void *)((char *)regs->fp + 512);
	unsigned int i;

	/* An absent extended component represents its architectural init state. */
	if (sas_xgetbv1 &&
	    !((inuse = sas_fp_inuse()) & (sas_xstate_mask & ~3ULL))) {
		asm volatile("fxsaveq %0" : "=m"(regs->fp) : : "memory");
		header[0] = inuse & 3;
		for (i = 1; i < 8; i++)
			header[i] = 0;
		return;
	}

	if (sas_xstate_mask)
		asm volatile("xsaveq %0" : "=m"(regs->fp)
			     : "a"((u32)sas_xstate_mask),
			       "d"((u32)(sas_xstate_mask >> 32)) : "memory");
	else
		asm volatile("fxsaveq %0" : "=m"(regs->fp) : : "memory");
}

void arch_set_stack_to_current(void)
{
	current_top_of_stack = task_top_of_stack(current);
	current_ptregs = (long)task_pt_regs(current);
	os_x86_set_hostfs();
	current_mm_sync();

#if IS_ENABLED(CONFIG_SVM_PAGETABLE)
	if (uml_svm_table_activate(current->mm))
		panic("SVM: failed to activate table aliases\n");
#endif

#if IS_ENABLED(CONFIG_NOMMU_SVM)
	if (nommu_svm_activate_mm(current->mm))
		panic("NOMMU SVM: failed to activate host aliases\n");
#endif
}

void arch_restore_guest_fs(void)
{
	struct uml_pt_regs *regs = &current->thread.regs.regs;
	unsigned long fs;

	if (!current->mm)
		return;

	fs = current->thread.regs.regs.gp[FS_BASE / sizeof(unsigned long)];

	os_x86_arch_prctl(0, ARCH_SET_FS, (void __user *)fs);

	/* Pending work and alias activation can schedule and change host FP. */
	if (sas_xgetbv1 &&
	    !(((const u64 *)((const char *)regs->fp + 512))[0] &
	      (sas_xstate_mask & ~3ULL)) &&
	    !(sas_fp_inuse() & (sas_xstate_mask & ~3ULL)))
		asm volatile("fxrstorq %0" : : "m"(regs->fp) : "memory");
	else if (sas_xstate_mask)
		asm volatile("xrstorq %0" : : "m"(regs->fp),
			     "a"((u32)sas_xstate_mask),
			     "d"((u32)(sas_xstate_mask >> 32)) : "memory");
	else
		asm volatile("fxrstorq %0" : : "m"(regs->fp) : "memory");
}

void arch_switch_to(struct task_struct *to)
{
	/*
	 * In !CONFIG_MMU, it doesn't ptrace thus,
	 * The FS_BASE registers are saved here.
	 */
	current_top_of_stack = task_top_of_stack(to);
	current_ptregs = (long)task_pt_regs(to);

	os_x86_set_hostfs();
}

/* The runtime host-FS fallback also calls this initializer. */
static int um_nommu_setup_hostfs(void)
{
	/* initialize the host_fs value at boottime */
	os_x86_arch_prctl(0, ARCH_GET_FS, (void *)&host_fs);

	return 0;
}
arch_initcall(um_nommu_setup_hostfs);

void os_x86_set_hostfs(void)
{
	if (host_fs == -1)
		um_nommu_setup_hostfs();

	os_x86_arch_prctl(0, ARCH_SET_FS, (void *)host_fs);
}
