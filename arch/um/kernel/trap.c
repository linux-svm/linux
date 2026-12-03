// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2000 - 2007 Jeff Dike (jdike@{addtoit,linux.intel}.com)
 */

#include <linux/mm.h>
#include <linux/mman.h>
#include <linux/nommu_svm.h>
#include <linux/sched/signal.h>
#include <linux/hardirq.h>
#include <linux/module.h>
#include <linux/uaccess.h>
#include <linux/sched/debug.h>
#include <asm/current.h>
#include <asm/ptrace.h>
#include <asm/sas-trap.h>
#include <asm/svm_table.h>
#include <asm/tlbflush.h>
#include <arch.h>
#include <as-layout.h>
#include <kern_util.h>
#include <os.h>
#include <skas.h>

static void show_segv_info(struct uml_pt_regs *regs)
{
	struct task_struct *tsk = current;
	struct faultinfo *fi = UPT_FAULTINFO(regs);

	if (!unhandled_signal(tsk, SIGSEGV))
		return;

	if (!printk_ratelimit())
		return;

	printk("%s%s[%d]: segfault at %lx ip %px sp %px error %x",
		task_pid_nr(tsk) > 1 ? KERN_INFO : KERN_EMERG,
		tsk->comm, task_pid_nr(tsk), FAULT_ADDRESS(*fi),
		(void *)UPT_IP(regs), (void *)UPT_SP(regs),
		fi->error_code);

	print_vma_addr(KERN_CONT " in ", UPT_IP(regs));
	printk(KERN_CONT "\n");
}

#ifndef CONFIG_UML_NOMMU_SAS
static void bad_segv(struct faultinfo fi, unsigned long ip)
{
	current->thread.arch.faultinfo = fi;
	force_sig_fault(SIGSEGV, SEGV_ACCERR, (void __user *) FAULT_ADDRESS(fi));
}
#endif

void fatal_sigsegv(void)
{
	force_fatal_sig(SIGSEGV);
	do_signal(&current->thread.regs);
	/*
	 * This is to tell gcc that we're not returning - do_signal
	 * can, in general, return, but in this case, it's not, since
	 * we just got a fatal SIGSEGV queued.
	 */
	os_dump_core();
}


/**
 * segv_handler() - the SIGSEGV handler
 * @sig:	the signal number
 * @unused_si:	the signal info struct; unused in this handler
 * @regs:	the ptrace register information
 * @mc:		the mcontext of the signal
 *
 * The handler first extracts the faultinfo from the UML ptrace regs struct.
 * If the userfault did not happen in an UML userspace process, bad_segv is called.
 * Otherwise the signal did happen in a cloned userspace process, handle it.
 */
void segv_handler(int sig, struct siginfo *unused_si, struct uml_pt_regs *regs,
		  void *mc)
{
	struct faultinfo * fi = UPT_FAULTINFO(regs);

#ifdef CONFIG_UML_NOMMU_SAS
#ifdef CONFIG_64BIT
	if (sas_zpoline_invalid_syscall(regs, unused_si, mc))
		return;
#endif

	/* SVM user instructions may live above the normal NOMMU range. */
	if (sas_user_ip(UPT_IP(regs)))
		regs->is_user = 1;
	else if (IS_ENABLED(CONFIG_UML_SVM_GENERIC_MMU) && FAULT_EXEC(*fi) &&
		 FAULT_ADDRESS(*fi) == UPT_IP(regs) &&
		 uml_svm_va_to_alias(UPT_IP(regs)) != UPT_IP(regs) &&
		 sas_user_ip(UPT_SP(regs)))
		regs->is_user = 1;
#endif

#ifdef CONFIG_SVM_PAGETABLE
	/* A repaired COW alias can retry the unchanged host instruction/frame. */
	if (UPT_IS_USER(regs) && SEGV_IS_FIXABLE(fi) &&
	    FAULT_WRITE(*fi) && !FAULT_EXEC(*fi) &&
	    uml_svm_cow_fault(current->mm, FAULT_ADDRESS(*fi)) > 0)
		return;
#endif

	if (UPT_IS_USER(regs) && !SEGV_IS_FIXABLE(fi)) {
		show_segv_info(regs);
#ifdef CONFIG_UML_NOMMU_SAS
		/*
		 * This host fault cannot be fixed by UML. Relay it through the
		 * NOMMU userspace trampoline so the guest process receives it.
		 * Returning directly leaves the host context at the faulting
		 * instruction and repeats the same SIGSEGV indefinitely.
		 */
		relay_signal(sig, unused_si, regs, mc);
#else
		bad_segv(*fi, UPT_IP(regs));
#endif
		return;
	}
#ifdef CONFIG_UML_SVM_GENERIC_MMU
	/* Fault handling can sleep, so leave the shared host signal stack. */
	if (UPT_IS_USER(regs)) {
		sas_save_user_regs(regs);
		sas_defer_page_fault(mc);
		return;
	}
#endif
	if (segv(*fi, UPT_IP(regs), UPT_IS_USER(regs), regs, mc) > 0) {
#ifdef CONFIG_UML_NOMMU_SAS
		/* Resume the interrupted instruction, not the preceding kernel entry. */
		sas_save_user_regs(regs);
		nommu_relay_signal(mc);
#endif
		return;
	}

#ifdef CONFIG_UML_NOMMU_SAS
	/* segv() has already repaired a recovered kernel fault's mcontext. */
	if (UPT_IS_USER(regs))
		relay_signal(sig, unused_si, regs, mc);
#endif
}

/*
 * We give a *copy* of the faultinfo in the regs to segv.
 * This must be done, since nesting SEGVs could overwrite
 * the info in the regs. A pointer to the info then would
 * give us bad data!
 */
unsigned long segv(struct faultinfo fi, unsigned long ip, int is_user,
		   struct uml_pt_regs *regs, void *mc)
{
	int si_code = SEGV_MAPERR;
	int err;
	bool alias_recovered = false;
	int is_write = FAULT_WRITE(fi);
	unsigned long address = FAULT_ADDRESS(fi);

	if (!is_user && regs)
		current->thread.segv_regs = container_of(regs, struct pt_regs, regs);

	if (!is_user && address >= start_vm && address < end_vm) {
		/*
		 * Kernel has pending updates from set_ptes that were not
		 * flushed yet. Syncing them should fix the pagefault (if not
		 * we'll get here again and panic).
		 */
		err = um_tlb_sync(&init_mm);
		if (err == -ENOMEM)
			report_enomem();
		if (err)
			panic("Failed to sync kernel TLBs: %d", err);
		goto out;
	}
	else if (current->pagefault_disabled) {
		if (!mc) {
			show_regs(container_of(regs, struct pt_regs, regs));
			panic("Segfault with pagefaults disabled but no mcontext");
		}
		if (!current->thread.segv_continue) {
			show_regs(container_of(regs, struct pt_regs, regs));
			panic("Segfault without recovery target");
		}
		mc_set_rip(mc, current->thread.segv_continue);
		current->thread.segv_continue = NULL;
		goto out;
	}
	else if (current->mm == NULL) {
		show_regs(container_of(regs, struct pt_regs, regs));
		panic("Segfault with no mm");
	}
	else if (!is_user && address > PAGE_SIZE && address < TASK_SIZE) {
		show_regs(container_of(regs, struct pt_regs, regs));
		panic("Kernel tried to access user memory at addr 0x%lx, ip 0x%lx",
		       address, ip);
	}

#ifdef CONFIG_NOMMU_SVM
	/* Retry a user instruction after restoring a displaced host alias. */
	if (is_user) {
		unsigned int access = FAULT_EXEC(fi) ? PROT_EXEC :
			(is_write ? PROT_WRITE : PROT_READ);

		err = nommu_svm_recover_alias_fault(current->mm,
						 address, access);
		if (err > 0) {
			alias_recovered = true;
			goto out;
		}

		/* Invalid CR2 can result from executing a displaced code alias. */
		if (ip != address) {
			err = nommu_svm_recover_alias_fault(current->mm, ip,
							     PROT_EXEC);
			if (err > 0) {
				alias_recovered = true;
				goto out;
			}
		}
	}
#endif

	if (is_user && IS_ENABLED(CONFIG_UML_SVM_GENERIC_MMU)) {
		unsigned long va = uml_svm_alias_to_va(address);

		if (va != address && SEGV_IS_FIXABLE(&fi)) {
			err = handle_page_fault(va, ip, is_write, FAULT_EXEC(fi), 1,
						&si_code);
		} else {
			/* A logical pointer is never a host instruction address. */
			if (FAULT_EXEC(fi) && uml_svm_va_to_alias(address) != address) {
				guard(mmap_read_lock)(current->mm);
				if (vma_lookup(current->mm, address))
					si_code = SEGV_ACCERR;
			}
			err = -EFAULT;
		}
	} else if (SEGV_IS_FIXABLE(&fi)) {
		err = handle_page_fault(address, ip, is_write, FAULT_EXEC(fi), is_user,
					&si_code);
	} else {
		err = -EFAULT;
		/*
		 * A thread accessed NULL, we get a fault, but CR2 is invalid.
		 * This code is used in __do_copy_from_user() of TT mode.
		 * XXX tt mode is gone, so maybe this isn't needed any more
		 */
		address = 0;
	}

	if (!err) {
		if (is_user && IS_ENABLED(CONFIG_UML_SVM_GENERIC_MMU))
			alias_recovered = true;
		goto out;
	}
	else if (!is_user && arch_fixup(ip, regs))
		goto out;

	if (!is_user) {
		show_regs(container_of(regs, struct pt_regs, regs));
		panic("Kernel mode fault at addr 0x%lx, ip 0x%lx",
		      address, ip);
	}

	show_segv_info(regs);

	if (err == -EACCES) {
		current->thread.arch.faultinfo = fi;
		force_sig_fault(SIGBUS, BUS_ADRERR, (void __user *)address);
	} else {
		BUG_ON(err != -EFAULT);
		current->thread.arch.faultinfo = fi;
		force_sig_fault(SIGSEGV, si_code, (void __user *) address);
	}

out:
	if (regs)
		current->thread.segv_regs = NULL;

	return alias_recovered;
}

void relay_signal(int sig, struct siginfo *si, struct uml_pt_regs *regs,
		  void *mc)
{
	int code, err;
	bool single_step = false;

#ifdef CONFIG_UML_NOMMU_SAS
	/* !MMU specific part; detection of userspace */
	/* mark is_user=1 when the IP is from userspace code. */
	if (sas_user_ip(UPT_IP(regs)))
		regs->is_user = 1;
#endif

	if (!UPT_IS_USER(regs)) {
		if (sig == SIGBUS)
			printk(KERN_ERR "Bus error - the host /dev/shm or /tmp "
			       "mount likely just ran out of space\n");
		panic("Kernel mode signal %d", sig);
	}

#if defined(CONFIG_UML_NOMMU_SAS) && defined(CONFIG_64BIT)
	single_step = uml_nommu_finish_single_step(sig, si->si_code, regs);
#endif

#ifdef CONFIG_NOMMU_SVM
	/* Retry SIGILL if a displaced code alias has just been restored. */
	if (sig == SIGILL &&
	    nommu_svm_recover_alias_fault(current->mm, UPT_IP(regs),
					    PROT_EXEC) > 0) {
#ifdef CONFIG_UML_NOMMU_SAS
		nommu_relay_signal(mc);
#endif
		return;
	}
#endif

	/* if is_user==1, set return to userspace sig handler to relay signal */
#ifdef CONFIG_UML_NOMMU_SAS
	sas_save_user_regs(regs);
	nommu_relay_signal(mc);
#endif

	arch_examine_signal(sig, regs);

	/* Is the signal layout for the signal known?
	 * Signal data must be scrubbed to prevent information leaks.
	 */
	code = single_step ? TRAP_TRACE : si->si_code;
	err = si->si_errno;
	if ((err == 0) && (siginfo_layout(sig, code) == SIL_FAULT)) {
		struct faultinfo *fi = UPT_FAULTINFO(regs);
		void __user *fault_address;

		current->thread.arch.faultinfo = *fi;
		fault_address = sig == SIGSEGV ?
			(void __user *)FAULT_ADDRESS(*fi) :
			(void __user *)UPT_IP(regs);
		force_sig_fault(sig, code, fault_address);
	} else if (err == 0 && sig == SIGTRAP && code == SI_KERNEL) {
		/* x86 reports an INT3 breakpoint with this host siginfo. */
		force_sig(sig);
	} else {
		printk(KERN_ERR "Attempted to relay unknown signal %d (si_code = %d) with errno %d\n",
		       sig, code, err);
		force_sig(sig);
	}
}

void winch(int sig, struct siginfo *unused_si, struct uml_pt_regs *regs,
	   void *mc)
{
	do_IRQ(WINCH_IRQ, regs);
}
