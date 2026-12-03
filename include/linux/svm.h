/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SVM_H
#define _LINUX_SVM_H

/*
 * Software Virtual Memory (SVM): user code translates its virtual addresses
 * to physical ones in software; the generic mm manages the address spaces
 * (CONFIG_SVM on CONFIG_MMU, mm/svm/).
 */

#include <linux/types.h>
#include <linux/atomic.h>
#include <linux/svm_types.h>

struct mm_struct;
struct pt_regs;

/*
 * The TCB of the era-2 FDPIC ABI, where PR_SVM_INSTALL_L1_TLS writes.  The
 * uClibc and compiler_plugin builds read these with awk: decimal literals.
 * TP+16..TP+28 are reserved (they held the retired stack-VA anchor).
 */
#define SVM_ARM_TCB_DTV_OFFSET		0UL
#define SVM_ARM_TCB_TABLE_ROOT_OFFSET	4UL
#define SVM_ARM_TCB_SPLIT_GUARD_OFFSET	8UL
#define SVM_ARM_TCB_GOT_PA_OFFSET	12UL
#define SVM_ARM_TCB_ALIGN		16UL
#define SVM_ARM_TCB_SIZE_ERA2		48UL
#define SVM_ARM_TCB_SIZE		48UL
#define SVM_ARM_TCB_RESERVED0_OFFSET	16UL
#define SVM_ARM_TCB_RESERVED1_OFFSET	20UL
#define SVM_ARM_TCB_RESERVED2_OFFSET	24UL
#define SVM_ARM_TCB_RESERVED3_OFFSET	28UL
#define SVM_ARM_TCB_SS_SP_OFFSET	32UL
#define SVM_ARM_TCB_SS_SP_PA_OFFSET	36UL
#define SVM_ARM_TCB_SS_SIZE_OFFSET	40UL
#define SVM_ARM_TCB_SS_FLAGS_OFFSET	44UL
unsigned long svm_mm_tcb_size(const struct mm_struct *mm);

/* Where fork's user-side stub keeps the frame chain (svm-fork-arm.c). */
#ifdef CONFIG_SVM_D278_ABI
#define SVM_FORK_STUB_FRAME_SIZE	36UL
#define SVM_FORK_STUB_CHAIN_OFFSET	0UL
#else
#define SVM_FORK_LIBC_R7_OFFSET		68UL
#define SVM_FORK_LIBC_LR_OFFSET		84UL
#endif

/*
 * The TCB offset of the table root, learned from the first successful
 * PR_SVM_INSTALL_L1_TLS, for clones of processes that never registered.
 */
extern unsigned long svm_l1_tls_offset_learned;
extern bool svm_l1_tls_offset_learned_valid;

/*
 * An access pended to the return-to-user work (TIF_SVM_PEND).  {kind, addr,
 * pc} identify it; kind is cleared before the work runs.  @pend_count counts
 * pends of the same (pc, addr), so that an access that keeps faulting is
 * killed after SVM_PEND_MAX_RETRIES.
 */
#define SVM_PEND_NONE		0
#define SVM_PEND_MAX_RETRIES	4

struct svm_pending_op {
	unsigned int kind;
	svm_pa_t addr;
	svm_pa_t pc;
	unsigned int pend_count;
};

static inline void svm_pend_retry_reset(struct svm_pending_op *op)
{
	op->pend_count = 0;
}

#if defined(CONFIG_SVM) && defined(CONFIG_MMU)

void svm_mm_init(struct mm_struct *mm);
void svm_mm_destroy(struct mm_struct *mm);

long svm_prctl(int option, unsigned long arg2, unsigned long arg3,
	       unsigned long arg4, unsigned long arg5);

/* Cycle counter for PR_SVM_GET_CYCLES (arch/arm/kernel/svm_cycles.c). */
void svm_cycles_init(void);
int svm_cycles_read(u64 *cycles, unsigned long action);
const char *svm_cycles_source(void);
bool svm_cycles_wrap_uncertain(void);

/*
 * The base register of the Thumb load/store at regs->ARM_pc
 * (arch/arm/mm/svm_fault.c): 0 with its number, the instruction length,
 * whether it writes and the bytes it touches; a negative errno otherwise.
 */
int svm_decode_ldst_base_reg(struct pt_regs *regs, unsigned int *rn_out,
			     unsigned int *len_out, int *is_write_out,
			     unsigned int *span_out);
#ifdef CONFIG_SVM_FAULT_HANDLER
int svm_base_decoder_selftest_status(void);
#else
static inline int svm_base_decoder_selftest_status(void)
{
	return -1;
}
#endif

int svm_decode_ldst_index_reg(struct pt_regs *regs, unsigned int *rm);

int svm_decode_exclusive_base_reg(struct pt_regs *regs, unsigned int *rn,
				bool *write);

int svm_emulate_user_ldst(struct pt_regs *regs, unsigned long fault);

/* Set user register @n in pt_regs and in the exception frame on PSP. */
void svm_set_user_reg(struct pt_regs *regs, unsigned int n, unsigned long val);

/* Lazy PA Translation: what a stale PA does (sysctl svm_lazy_pa_policy). */
enum svm_lazy_pa_policy {
	SVM_LAZY_PA_OFF  = 0,	/* fail loud */
	SVM_LAZY_PA_ON   = 1,	/* translate and retry */
	SVM_LAZY_PA_DIAG = 2,	/* translate, retry and warn */
};
extern int sysctl_svm_lazy_pa_policy;

/*
 * Per-mm counters (mm->svm_mm_stats, /proc/svm/self_stats), charged next to
 * the boot-wide ones with svm_mm_stat_add() (<linux/svm_mm.h>).  The index
 * of each id is user-visible: append only.
 */
enum svm_mm_stat_id {
	SVM_MM_STAT_LAZY_PA_TRANSLATIONS_OK = 0,
	SVM_MM_STAT_LAZY_PA_TRANSLATIONS_FAIL_DECODE,
	SVM_MM_STAT_LAZY_PA_TRANSLATIONS_FAIL_NOMAP,
	SVM_MM_STAT_LAZY_PA_EXCL_VA_REPAIRS,
	SVM_MM_STAT_LAZY_PA_UACCESS_PA2PA_REPAIRS,
	SVM_MM_STAT_SIGFRAME_FORK_REPAIRS,
	SVM_MM_STAT_SIGFRAME_RECORD_DROPS,
	SVM_MM_STAT_SIGFRAME_FORK_ABORTS,
	SVM_MM_STAT_SIGFRAME_DELIVERY_OVERFLOWS,
	SVM_MM_STAT_SIGFRAME_FORK_OVERFLOW_WARNINGS,
	SVM_MM_STAT_VA_ALIAS_ENOMEM,
	/* Retired ids, kept so that every later id keeps its index. */
	SVM_MM_STAT_RESERVED_11,
	SVM_MM_STAT_RESERVED_12,
	SVM_MM_STAT_GET_TLS_CALLS,
	SVM_MM_STAT_SIGFRAME_FORK_OVERFLOW_REFUSALS,
	SVM_MM_STAT_VA_EMUL_FAULTS,
	SVM_MM_STAT_VA_EMUL_FAULTS_BLOCK_LDM_STM_LDRD_STRD,
	SVM_MM_STAT_VA_EMUL_FAULTS_SINGLE_WORD_LOAD_STORE,
	SVM_MM_STAT_VA_EMUL_FAULTS_EXCLUSIVES,
	SVM_MM_STAT_VA_EMUL_FAULTS_OTHER_DECODE_FAIL,
	SVM_MM_STAT_UACCESS_EXCL_WINDOWS,
	SVM_MM_STAT_UACCESS_EXCL_CHUNKS,
	SVM_MM_STAT_ALTSTACK_PA_SPLIT_REGISTERED,
	SVM_MM_STAT_ALTSTACK_PA_SPLIT_IGNORED,
	SVM_MM_STAT_LAZY_PA_TRANSLATIONS_UNREPAIRABLE,
	SVM_MM_STAT_MPU_FAULT_ENTRIES,
	SVM_MM_STAT_MPU_LRU_REFILLS,
	SVM_MM_STAT_COW_SHARE_DECLINED_MPU_CHILD,
	SVM_MM_STAT_COW_BREAKS,
	SVM_MM_STAT_NR,
};

/* Boot-wide counters (mm/svm/svm-stats.c, svm-lazy-pa.c, /proc/svm/stats). */
extern atomic_t svm_lazy_pa_translations_ok;
extern atomic_t svm_lazy_pa_translations_fail_decode;
extern atomic_t svm_lazy_pa_translations_fail_nomap;
extern atomic_t svm_lazy_pa_translations_unrepairable;
extern atomic_long_t svm_stats_get_tls_calls;
extern atomic_long_t svm_stats_mpu_fault_entries;
extern atomic_long_t svm_stats_mpu_lru_refills;
extern atomic_long_t svm_stats_mstkerr_frame_unrepairable;
extern atomic_long_t svm_stats_mstkerr_frame_redirected;

#endif /* SVM with MMU */

#endif /* _LINUX_SVM_H */
