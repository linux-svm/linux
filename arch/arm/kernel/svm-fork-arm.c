// SPDX-License-Identifier: GPL-2.0-only
/*
 * SVM fork on ARM: rebase the stack addresses a fork child inherits.
 *
 * The child's stack blocks are copies at new PAs (mm/svm/svm-stack.c), but
 * its registers, the frame-record chain on its stacks and the saved
 * contexts of its live signal frames still hold PAs into the parent's
 * blocks.  Each of them is moved by svm_stack_fork_delta().  Everything
 * else the child holds is a VA and stays as it is.
 */
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/printk.h>
#include <linux/ptrace.h>
#include <linux/sched.h>
#include <linux/sched/task_stack.h>
#include <linux/svm.h>
#include <linux/svm_sigframe.h>
#include <linux/svm_stack.h>

#include <asm/svm-fork-arm.h>

#include "signal.h"

/* Links followed from one root before the walk gives up. */
#define SVM_FORK_CHAIN_MAX	4096

/* The libc fork stub's save area at the child's sp, and its root slot. */
#ifdef CONFIG_SVM_D278_ABI
#define SVM_FORK_SAVE_SIZE	SVM_FORK_STUB_FRAME_SIZE
#define SVM_FORK_ROOT_OFFSET	SVM_FORK_STUB_CHAIN_OFFSET
#else
#define SVM_FORK_SAVE_SIZE	(SVM_FORK_LIBC_LR_OFFSET + sizeof(long))
#define SVM_FORK_ROOT_OFFSET	SVM_FORK_LIBC_R7_OFFSET
#endif

unsigned int svm_current_abi_era(void)
{
	return current->mm ? current->mm->svm_abi_era : 0;
}

/*
 * The kernel address of the child's word at @pa, if it lies in one of the
 * child's stack blocks.  The child mm is not visible to anyone else yet, so
 * its block list is stable without mmap_lock.
 */
static unsigned long *svm_fork_child_word(struct mm_struct *mm, unsigned long pa)
{
	unsigned long va = svm_stack_pa_to_va(mm, pa);

	if (!IS_ALIGNED(pa, sizeof(long)) || !va ||
	    svm_stack_range_va_to_pa(mm, va, sizeof(long)) != pa)
		return NULL;
	return phys_to_virt(pa);
}

/* Move *@v into the child if it points into one of the parent's stack blocks. */
static bool svm_fork_rebase(struct mm_struct *mm, unsigned long *v)
{
	long delta;

	if (!svm_stack_fork_delta(mm, *v, &delta))
		return false;
	*v += delta;
	return true;
}

static void svm_fork_rebase_words(struct mm_struct *mm, unsigned long pa,
				  unsigned int words)
{
	unsigned int i;

	for (i = 0; i < words; i++) {
		unsigned long *w = svm_fork_child_word(mm, pa + i * sizeof(long));

		if (w)
			svm_fork_rebase(mm, w);
	}
}

/*
 * Follow the frame-record chain from @root, a child stack address, rebasing
 * each link (the first word of a record in both the legacy and the D-278
 * ABI).  A link that is already a child address ends the walk, so walking
 * a chain again from another root that joins it does no harm.
 */
static void svm_fork_walk_chain(struct mm_struct *mm, unsigned long root)
{
	unsigned int steps;

	for (steps = 0; steps < SVM_FORK_CHAIN_MAX; steps++) {
		unsigned long *link = svm_fork_child_word(mm, root);

		if (!link || !svm_fork_rebase(mm, link))
			return;
		root = *link;
	}
}

/*
 * Rebase the saved context of each recorded signal frame and the chain it
 * roots; drop the records whose stack the child did not get.
 */
static void svm_fork_rebase_sigframes(struct task_struct *p)
{
	struct svm_sigframe_ledger *ledger = &p->svm_sigframes;
	struct mm_struct *mm = p->mm;
	unsigned int i, kept = 0;

	for (i = 0; i < ledger->count; i++) {
		struct svm_sigframe_record r = ledger->records[i];
		unsigned long *r7, *ip, sc;

		if (!svm_fork_rebase(mm, &r.frame)) {
			atomic_long_inc(&svm_stats_sigframe_record_drops);
			continue;
		}
		sc = r.frame + (r.type == SVM_SIGFRAME_RT ?
			offsetof(struct rt_sigframe, sig.uc.uc_mcontext) :
			offsetof(struct sigframe, uc.uc_mcontext));
		/* arm_r0 .. arm_lr: 15 consecutive words of struct sigcontext. */
		svm_fork_rebase_words(mm, sc + offsetof(struct sigcontext, arm_r0), 15);
		r7 = svm_fork_child_word(mm, sc + offsetof(struct sigcontext, arm_r7));
		ip = svm_fork_child_word(mm, sc + offsetof(struct sigcontext, arm_ip));
		if (r7 && ip)
			svm_fork_walk_chain(mm, svm_sigframe_chain_root(*r7, *ip,
								  r.root_reg));
		ledger->records[kept++] = r;
	}
	atomic_long_add(kept, &svm_stats_sigframe_fork_repairs);
	memset(&ledger->records[kept], 0,
	       (ledger->count - kept) * sizeof(ledger->records[0]));
	ledger->count = kept;
	ledger->exit_root_reg_plus_one = 0;
}

void svm_fork_rebase_child(struct task_struct *p, struct pt_regs *regs,
			   bool stub)
{
	struct mm_struct *mm = p->mm;
	unsigned int i;

	/* r0-r12, sp and lr (an in-frame sigreturn trampoline); pc is text. */
	for (i = 0; i <= 14; i++)
		svm_fork_rebase(mm, &regs->uregs[i]);

	if (stub) {
		unsigned long *root;

		svm_fork_rebase_words(mm, regs->ARM_sp,
				      SVM_FORK_SAVE_SIZE / sizeof(long));
		root = svm_fork_child_word(mm, regs->ARM_sp + SVM_FORK_ROOT_OFFSET);
		if (root)
			svm_fork_walk_chain(mm, *root);
	}
	/* r7 is the legacy root, ip the root parked across a D-278 syscall. */
	svm_fork_walk_chain(mm, regs->ARM_r7);
	svm_fork_walk_chain(mm, regs->ARM_ip);

	svm_fork_rebase_sigframes(p);
}

int svm_fork_precheck(u64 clone_flags)
{
	if (clone_flags & CLONE_VM)
		return 0;
	/* Records a siglongjmp left behind must not count against the fork. */
	svm_sigframe_prune_dead(current_user_stack_pointer());
	if (!current->svm_sigframes.overflow)
		return 0;

	atomic_long_inc(&svm_stats_sigframe_fork_overflow_refusals);
	pr_warn_ratelimited("svm: fork refused, pid %d lost track of a signal frame\n",
			    task_pid_nr(current));
	return -EOVERFLOW;
}
