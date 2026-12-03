/* SPDX-License-Identifier: GPL-2.0 */
/*
 * SVM signal-frame ledger.  A signal frame lies on a stack block and its
 * saved context holds PAs into that stack (sp, the frame-record root).  A
 * fork child gets the block at a new PA, so the fork has to find every live
 * frame to rebase those values; the ledger is the list it uses.  It also
 * carries which register held the interrupted frame-record root, for the
 * next delivery after a sigreturn.
 */
#ifndef _LINUX_SVM_SIGFRAME_H
#define _LINUX_SVM_SIGFRAME_H

#include <linux/atomic.h>
#include <linux/types.h>

#define SVM_SIGFRAME_LEDGER_MAX 8

#if defined(CONFIG_SVM) && defined(CONFIG_MMU) && defined(CONFIG_ARM)
/* sched.h includes this header before task_struct is complete. */
unsigned int svm_current_abi_era(void);
static inline bool svm_era3_active(void)
{
	return svm_current_abi_era() == 3;
}
#endif

enum svm_sigframe_type {
	SVM_SIGFRAME_LEGACY = 0,
	SVM_SIGFRAME_RT = 1,
};

/* The syscall entry path has parked the interrupted D-278 root in ip. */
enum svm_sigframe_root_reg {
	SVM_SIGFRAME_ROOT_R7 = 0,
	SVM_SIGFRAME_ROOT_IP = 1,
	SVM_SIGFRAME_ROOT_IP_WINDOW = 2,
};

static inline unsigned long
svm_sigframe_chain_root(unsigned long r7, unsigned long ip,
			 enum svm_sigframe_root_reg root_reg)
{
	return root_reg == SVM_SIGFRAME_ROOT_IP ||
	       root_reg == SVM_SIGFRAME_ROOT_IP_WINDOW ? ip : r7;
}

struct svm_sigframe_record {
	unsigned long frame;	/* PA, as the handler's sp */
	u8 type;		/* enum svm_sigframe_type */
	u8 root_reg;		/* enum svm_sigframe_root_reg */
	bool altstack;		/* placed on the sigaltstack */
};

struct svm_sigframe_ledger {
	struct svm_sigframe_record records[SVM_SIGFRAME_LEDGER_MAX];
	u8 count;
	/* A frame went unrecorded: fork is refused until exec. */
	bool overflow;
	/* Zero means no carry; otherwise this is the root enum plus one. */
	u8 exit_root_reg_plus_one;
};

#if defined(CONFIG_SVM) && defined(CONFIG_MMU) && defined(CONFIG_ARM)
extern atomic_long_t svm_stats_sigframe_fork_repairs;
extern atomic_long_t svm_stats_sigframe_record_drops;
extern atomic_long_t svm_stats_sigframe_delivery_overflows;
extern atomic_long_t svm_stats_sigframe_fork_overflow_refusals;
extern atomic_long_t svm_stats_sigframe_root_window;
extern atomic_long_t svm_stats_sigframe_root_carry;
extern atomic_long_t svm_stats_sigframe_root_decode_faults;

/* Drop current's records that the live SP @sp proves dead. */
void svm_sigframe_prune_dead(unsigned long sp);

/*
 * Called by copy_process() before copy_mm(): a task whose ledger overflowed
 * cannot name every frame the child needs rebased.  Returns -EOVERFLOW or 0.
 */
int svm_fork_precheck(u64 clone_flags);
#else
static inline int svm_fork_precheck(u64 clone_flags)
{
	return 0;
}
#endif

#endif /* _LINUX_SVM_SIGFRAME_H */
