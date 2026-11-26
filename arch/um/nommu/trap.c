// SPDX-License-Identifier: GPL-2.0
/* SAS-only host fault classification and zpoline instruction recovery.
 * Common guest signal delivery stays in arch/um/kernel/trap.c.
 */
#include <linux/mm.h>
#include <linux/uaccess.h>
#include <asm/ptrace.h>
#include <asm/unistd.h>
#include <asm/sas-trap.h>
#include <as-layout.h>
#include <kern_util.h>
#include <os.h>
#include <nommu-svm.h>

void sas_save_user_regs(struct uml_pt_regs *regs)
{
	struct uml_pt_regs *saved = &current->thread.regs.regs;
	unsigned long fs_base = saved->gp[FS_BASE / sizeof(unsigned long)];
	unsigned long gs_base = saved->gp[GS_BASE / sizeof(unsigned long)];

	memcpy(saved->gp, regs->gp, sizeof(saved->gp));
	saved->gp[FS_BASE / sizeof(unsigned long)] = fs_base;
	saved->gp[GS_BASE / sizeof(unsigned long)] = gs_base;
	saved->faultinfo = regs->faultinfo;
	UPT_SYSCALL_NR(saved) = -1;
	UPT_IS_USER(saved) = 1;
}

bool sas_user_ip(unsigned long ip)
{
#ifdef CONFIG_UML_SVM_GENERIC_MMU
	return current->mm && uml_svm_alias_to_va(ip) != ip;
#endif
	if (ip > uml_reserved && ip < high_physmem)
		return true;
#ifdef CONFIG_SVM_PAGETABLE
	if (ip >= UM_NOMMU_SVM_ALIAS_BASE &&
	    ip - UM_NOMMU_SVM_ALIAS_BASE < SVM_PT_SPAN)
		return true;
#endif
#ifdef CONFIG_NOMMU_SVM
	if (um_nommu_svm_address(ip) && ip < um_nommu_svm_user_end)
		return true;
#endif
	return false;
}

#ifdef CONFIG_UML_SVM_GENERIC_MMU
void sas_handle_deferred_fault(void)
{
	struct uml_pt_regs *regs = &current->thread.regs.regs;

	segv(regs->faultinfo, UPT_IP(regs), 1, regs, NULL);
}
#endif

#ifdef CONFIG_64BIT
/*
 * zpoline rewrites syscall to call *%rax through the low-address trampoline.
 * An invalid number such as -1 faults at that target before reaching the
 * syscall dispatcher. Recognize only that rewritten call and emulate the
 * kernel's -ENOSYS return; unrelated faults keep the normal signal path.
 */
bool sas_zpoline_invalid_syscall(struct uml_pt_regs *regs,
						 struct siginfo *si, void *mc)
{
	struct faultinfo *fi = UPT_FAULTINFO(regs);
	unsigned long nr = UPT_AX(regs);
	unsigned long sp = UPT_SP(regs);
	unsigned long return_ip;
	u16 instruction;

	if (!um_zpoline_enabled || !si || !mc)
		return false;
	if ((long)nr >= 0 && nr < NR_syscalls)
		return false;
	if (UPT_IP(regs) != nr || si->si_addr != (void *)nr)
		return false;
	/* An indirect call into a guest VMA can fault in its text normally. */
	if (IS_ENABLED(CONFIG_UML_SVM_GENERIC_MMU) && sas_user_ip(nr))
		return false;
	/* The target fault must be a user-mode instruction fetch. */
	if (fi->trap_no != 14 || (fi->error_code & 0x14) != 0x14)
		return false;
	if (sp > ULONG_MAX - sizeof(return_ip) ||
	    !sas_user_ip(sp) || !sas_user_ip(sp + sizeof(return_ip) - 1))
		return false;
	if (copy_from_user_nofault(&return_ip, (void __user *)sp,
				   sizeof(return_ip)))
		return false;
	if (return_ip < 2 || !sas_user_ip(return_ip) ||
	    !sas_user_ip(return_ip - 2))
		return false;
	if (copy_from_user_nofault(&instruction,
				   (void __user *)(return_ip - 2),
				   sizeof(instruction)))
		return false;
	if (instruction != 0xd0ff)
		return false;

	zpoline_set_invalid_syscall_return(mc, return_ip, sp);
	return true;
}
#endif
