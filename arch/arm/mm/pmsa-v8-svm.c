// SPDX-License-Identifier: GPL-2.0
/*
 * PMSAv8 MPU as the Arm backend of SVM_HARDWARE_PROTECTION
 * (include/linux/svm_hwprot.h): everything about the per-process MPU
 * (pmsa-v8-user.c, pmsa-v8-fault.c) that knows SVM.
 *
 *  - What is added follows the user PTEs: arch_svm_hwprot_add() / _remove()
 *    for every PTE store and for svm_hwprot_refill() (mm/svm/svm-hwprot.c).
 *  - pmsav8_svm_fault(): an access no region allows.  A stale PA into
 *    the parent's stack block that a fork child inherited is rebased in the
 *    faulting instruction's base register; anything else is pended
 *    (TIF_SVM_PEND, struct svm_pending_op) to pmsav8_svm_resume_work(),
 *    which svm_resume_work() calls before user code runs again: the mm
 *    finds the page (reverse map), faults it in, and the refill makes the
 *    region.
 *  - pmsav8_svm_mstkerr(): the exception frame of a task killed by a
 *    user MSTKERR, made valid in its stack block.
 *
 * TODO(svm-mmu): only the add/remove/mm_init/mm_destroy wrappers know
 * PMSAv8; the stale-stack repair, the pend and resume, the MSTKERR repair
 * and the counters are v7-M (M-profile) and SVM, whatever the MPU.  When a
 * second MPU (PMSAv7: Cortex-M3/M4/M7) is supported, abstract the region
 * calls and rename this file and its pmsav8_svm_* functions (for example
 * arch/arm/mm/svm-mpu.c, svm_mpu_*).
 */

#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/oom.h>
#include <linux/pgtable.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/sched/task_stack.h>
#include <linux/svm.h>
#include <linux/svm_fault.h>
#include <linux/svm_hwprot.h>
#include <linux/svm_mm.h>
#include <linux/svm_stack.h>

#include <asm/mpu.h>
#include <asm/v7m.h>
#include <asm/svm-user-walk.h>

#include "pmsa-v8.h"

static_assert(PMSAv8_ACCESS_LOAD == SVM_HWPROT_LOAD &&
	      PMSAv8_ACCESS_STORE == SVM_HWPROT_STORE &&
	      PMSAv8_ACCESS_FETCH == SVM_HWPROT_FETCH);

/*
 * Kinds of struct svm_pending_op for an MPU fault: SVM_PEND_MPU_BASE plus
 * the access.  Distinct from the kinds of <linux/svm.h>.
 */
#define SVM_PEND_MPU_BASE	0x10

void arch_svm_hwprot_mm_init(struct mm_struct *mm)
{
	pmsav8_user_init(mm);
	mm->context.svm_walk_root = NULL;
	mm->context.svm_walk_generation = 0;
}

void arch_svm_hwprot_mm_destroy(struct mm_struct *mm)
{
	pmsav8_user_destroy(mm);
	arm_svm_user_walk_destroy(mm);
}

bool arch_svm_hwprot_add(struct mm_struct *mm, unsigned long addr,
			 unsigned long pa, unsigned long len, unsigned int vm)
{
	return pmsav8_user_add(mm, pa, len, vm);
}

void arch_svm_hwprot_remove(struct mm_struct *mm, unsigned long addr,
			    unsigned long pa)
{
	pmsav8_user_remove(mm, pa, PAGE_SIZE);
}


static void pmsav8_svm_lazy_pa_count(atomic_t *ctr, unsigned int stat)
{
	atomic_inc(ctr);
	svm_mm_stat_inc(stat);
}

void pmsav8_svm_count(enum pmsav8_event ev)
{
	switch (ev) {
	case PMSAv8_EV_FAULT:
		atomic_long_inc(&svm_stats_mpu_fault_entries);
		svm_mm_stat_inc(SVM_MM_STAT_MPU_FAULT_ENTRIES);
		break;
	case PMSAv8_EV_LRU_REFILL:
		atomic_long_inc(&svm_stats_mpu_lru_refills);
		svm_mm_stat_inc(SVM_MM_STAT_MPU_LRU_REFILLS);
		break;
	case PMSAv8_EV_UNREPAIRABLE:
		pmsav8_svm_lazy_pa_count(&svm_lazy_pa_translations_unrepairable,
					 SVM_MM_STAT_LAZY_PA_TRANSLATIONS_UNREPAIRABLE);
		break;
	}
}

/* Hand the access to the return-to-user work: it may sleep. */
static enum pmsav8_fault_res pmsav8_svm_pend(struct pt_regs *regs,
					     unsigned int kind, unsigned long pa)
{
	struct svm_pending_op *op = &current->svm_pending_op;

	op->kind = SVM_PEND_MPU_BASE + kind;
	op->addr = svm_pa_from_ulong(pa);
	op->pc = svm_pa_from_ulong(regs->ARM_pc);
	set_thread_flag(TIF_SVM_PEND);
	return PMSAv8_FAULT_HANDLED;
}

/*
 * @pa is not this mm's, but was a stack address of the parent at
 * the fork that created it, and the child has the copy of that block.  The
 * base register of the faulting load/store still holds the parent's PA (a
 * value the fork did not rebase: spilled, or derived after the fork from
 * one that was): add the block's delta and retry.  The base must lie in the
 * same parent block (or point just past its end), so that one delta fits.
 */
static enum pmsav8_fault_res pmsav8_svm_stale_stack(struct pt_regs *regs,
						    unsigned long pa)
{
	struct mm_struct *mm = current->mm;
	unsigned int rn, ilen, span;
	unsigned long base;
	long delta, base_delta;
	int is_write;

	if (sysctl_svm_lazy_pa_policy == SVM_LAZY_PA_OFF ||
	    !svm_stack_fork_delta(mm, pa, &delta))
		return PMSAv8_FAULT_NEXT;

	/* lr is an ordinary base; sp was rebased by the fork, pc is not data. */
	if (svm_decode_ldst_base_reg(regs, &rn, &ilen, &is_write, &span) ||
	    !(rn < 13 || rn == 14)) {
		pmsav8_svm_lazy_pa_count(&svm_lazy_pa_translations_fail_decode,
					 SVM_MM_STAT_LAZY_PA_TRANSLATIONS_FAIL_DECODE);
		pr_err_ratelimited("svm: stale stack PA %08lx at pc=%08lx: base register not decodable\n",
				   pa, (unsigned long)regs->ARM_pc);
		return PMSAv8_FAULT_ERROR;
	}
	base = regs->uregs[rn];
	if (!(svm_stack_fork_delta(mm, base, &base_delta) ||
	      (base && svm_stack_fork_delta(mm, base - 1, &base_delta))) ||
	    base_delta != delta) {
		unsigned int rm;

		/* GCC may place the GOT PA in Rm and a small offset in Rn. */
		if (!svm_decode_ldst_index_reg(regs, &rm) && rm != rn &&
		    base + regs->uregs[rm] == pa &&
		    svm_stack_fork_delta(mm, regs->uregs[rm], &base_delta) &&
		    base_delta == delta) {
			rn = rm;
			base = regs->uregs[rm];
			goto repair;
		}
		pmsav8_svm_lazy_pa_count(&svm_lazy_pa_translations_fail_nomap,
					 SVM_MM_STAT_LAZY_PA_TRANSLATIONS_FAIL_NOMAP);
		pr_err_ratelimited("svm: stale stack PA %08lx at pc=%08lx: base r%u=%08lx is not in the same block\n",
				   pa, (unsigned long)regs->ARM_pc, rn, base);
		return PMSAv8_FAULT_ERROR;
	}

repair:
	/* Writes pt_regs and the exception frame on PSP. */
	svm_set_user_reg(regs, rn, base + delta);
	pmsav8_svm_lazy_pa_count(&svm_lazy_pa_translations_ok,
				 SVM_MM_STAT_LAZY_PA_TRANSLATIONS_OK);
	if (sysctl_svm_lazy_pa_policy == SVM_LAZY_PA_DIAG)
		pr_warn_ratelimited("svm: stale stack PA pc=%08lx mmfar=%08lx r%u %08lx -> %08lx\n",
				    (unsigned long)regs->ARM_pc, pa, rn, base,
				    base + delta);
	return PMSAv8_FAULT_HANDLED;
}

enum pmsav8_fault_res pmsav8_svm_fault(struct pt_regs *regs, unsigned int kind,
				       unsigned long pa)
{
	if (kind == PMSAv8_ACCESS_LOAD) {
		enum pmsav8_fault_res res = pmsav8_svm_stale_stack(regs, pa);

		if (res != PMSAv8_FAULT_NEXT)
			return res;
	}
	return pmsav8_svm_pend(regs, kind, pa);
}

/*
 * User-mode MSTKERR: the CPU faulted while pushing the exception frame, so the
 * words at PSP are stale.  The task is killed, but the tail-chained PendSV
 * still builds pt_regs from that frame, so it is made valid first: in place
 * when a stack block of the mm covers it, else at the top of the stack block
 * of the initial stack (PSP is redirected there), else panic.  The frame is
 * all zeros with xPSR.T set.
 *
 * TODO(svm-mmu): the SP's region is kept installed on every return to user
 * mode (pmsav8_user_keep_pc_sp()), but user code that moves PSP to another
 * stack segment and takes an exception before it touched that segment still
 * ends here, although nothing is wrong.
 */
static void pmsav8_svm_write_exc_frame(unsigned long psp, unsigned int words)
{
	u32 *frame = (u32 *)psp;
	unsigned int i;

	for (i = 0; i < words; i++)
		WRITE_ONCE(frame[i], 0);	/* r0-r3, r12, LR, PC, [S0-S15, FPSCR, resvd] */
	WRITE_ONCE(frame[7], PMSAv8_EXC_FRAME_XPSR_THUMB);
}

/* Does a stack block of @mm hold [pa, pa + len)? */
static bool pmsav8_svm_frame_in_stack(struct mm_struct *mm, unsigned long pa,
				      unsigned long len)
{
	unsigned long base, blen, va;

	return svm_stack_block_of(mm, pa, &base, &blen, &va) &&
	       len <= blen && pa - base <= blen - len;
}

/* The top of the stack block of the initial stack, room for @len, or 0. */
static unsigned long pmsav8_svm_scratch_frame(struct mm_struct *mm, unsigned long len)
{
	unsigned long base, blen, va;
	unsigned long pa = svm_stack_va_to_pa(mm, mm->start_stack);

	if (!pa || !svm_stack_block_of(mm, pa, &base, &blen, &va) ||
	    blen < len + 8)
		return 0;
	return (base + blen - len) & ~7UL;
}

/* On return the frame at PSP is valid (in place or redirected), or we have panicked. */
void pmsav8_svm_mstkerr(u32 exc_ret, u32 mmfar)
{
	struct mm_struct *mm = current->mm;
	unsigned int words = (exc_ret & EXC_RET_FTYPE_BASIC) ?
			     PMSAv8_EXC_FRAME_BASIC_WORDS : PMSAv8_EXC_FRAME_EXT_WORDS;
	unsigned long len = words * sizeof(u32);
	unsigned long psp = pmsav8_read_psp();
	/* Read AFTER PENDSVSET was written by the caller: witnesses bit 28. */
	u32 icsr = readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_ICSR);
	unsigned long scratch;
	const char *why;

	if (!mm)
		why = "no mm";
	else if (!psp || (psp & 7))
		why = "psp unaligned";
	else if (!pmsav8_svm_frame_in_stack(mm, psp, len))
		why = "no stack block covers the frame";
	else {
		pmsav8_svm_write_exc_frame(psp, words);
		pmsav8_user_keep(mm, psp);
		pmsav8_switch_to_user(mm);
		pr_emerg("svm: MSTKERR frame repaired in place at psp=%08lx (%u words) icsr_after_pendsvset=%08x\n",
			 psp, words, icsr);
		return;
	}

	atomic_long_inc(&svm_stats_mstkerr_frame_unrepairable);
	pr_emerg("svm: MSTKERR frame at psp=%08lx (%u words, mmfar=%08x) not repairable in place: %s\n",
		 psp, words, mmfar, why);

	if (mm && atomic_read(&mm->mm_users) > get_nr_threads(current))
		panic("user MSTKERR: frame unrepairable (psp=%08lx mmfar=%08x, %s) and mm shared beyond the thread group (mm_users=%d threads=%d) in %s(%d)",
		      psp, mmfar, why, atomic_read(&mm->mm_users),
		      get_nr_threads(current), current->comm, current->pid);

	scratch = mm ? pmsav8_svm_scratch_frame(mm, len) : 0;
	if (!scratch)
		panic("user MSTKERR: frame unrepairable (psp=%08lx mmfar=%08x, %s, no scratch frame) in %s(%d)",
		      psp, mmfar, why, current->comm, current->pid);

	pmsav8_svm_write_exc_frame(scratch, words);
	pmsav8_write_psp(scratch);
	pmsav8_user_keep(mm, scratch);
	pmsav8_switch_to_user(mm);
	atomic_long_inc(&svm_stats_mstkerr_frame_redirected);
	pr_emerg("svm: MSTKERR frame redirected psp=%08lx -> %08lx for %s(%d) icsr_after_pendsvset=%08x\n",
		 psp, scratch, current->comm, current->pid, icsr);
}

/* The sleeping half of an MPU fault the handler pended. */
bool pmsav8_svm_resume_work(struct svm_pending_op *op, unsigned int kind)
{
	unsigned long pa = svm_pa_to_ulong(op->addr);
	int err;

	if (kind < SVM_PEND_MPU_BASE + SVM_HWPROT_LOAD ||
	    kind > SVM_PEND_MPU_BASE + SVM_HWPROT_FETCH)
		return false;

	if (kind != SVM_PEND_MPU_BASE + SVM_HWPROT_FETCH) {
		struct pt_regs *regs = task_pt_regs(current);
		struct vm_area_struct *vma;
		unsigned int rn, len, span;
		unsigned long translated, last;
		int is_write;
		bool write, mapped = false;

		/* Uninstrumented libc code and RMW builtins still use VAs. */
		if (!svm_emulate_user_ldst(regs, pa)) {
			svm_pend_retry_reset(op);
			return true;
		}
		if (regs->ARM_pc != svm_pa_to_ulong(op->pc))
			goto refill;
		if (svm_decode_ldst_base_reg(regs, &rn, &len, &is_write, &span)) {
			if (svm_decode_exclusive_base_reg(regs, &rn, &write))
				goto refill;
			is_write = write;
		} else {
			write = is_write;
		}
		mmap_read_lock(current->mm);
		vma = vma_lookup(current->mm, pa);
		if (vma && span && pa + span - 1 >= pa &&
		    pa + span - 1 < vma->vm_end) {
			unsigned long base = regs->uregs[rn];
			unsigned int rm;

			mapped = rn < 15 && base >= vma->vm_start &&
				 base < vma->vm_end;
			if (!mapped && !svm_decode_ldst_index_reg(regs, &rm)) {
				base = regs->uregs[rm];
				mapped = base >= vma->vm_start && base < vma->vm_end;
				if (mapped)
					rn = rm;
			}
		}
		mmap_read_unlock(current->mm);
		/* A fork child may retain a PA into a private, non-stack VMA. */
		if (!mapped && rn < 15 && span && pa + span - 1 >= pa) {
			unsigned long base = regs->uregs[rn];
			unsigned long base_va = svm_user_pa_to_va(current->mm, base);
			unsigned long fault_va = svm_user_pa_to_va(current->mm, pa);

			if (base_va && fault_va && fault_va - base_va == pa - base) {
				mmap_read_lock(current->mm);
				vma = vma_lookup(current->mm, fault_va);
				mapped = vma && fault_va >= vma->vm_start &&
					fault_va + span - 1 >= fault_va &&
					fault_va + span - 1 < vma->vm_end;
				mmap_read_unlock(current->mm);
			}
		}
		if (mapped && !svm_user_resolve(pa, write, &translated, NULL) &&
		    !svm_user_resolve(pa + span - 1, write, &last, NULL) &&
		    last - translated == span - 1) {
			svm_set_user_reg(regs, rn, regs->uregs[rn] + translated - pa);
			pa = translated;
		}
	}
refill:

	err = svm_hwprot_fault(pa, kind - SVM_PEND_MPU_BASE);
	switch (err) {
	case 0:
		svm_pend_retry_reset(op);
		return true;
	case -EAGAIN:
		/* The page went again before the refill: retry, a few times. */
		if (++op->pend_count <= SVM_PEND_MAX_RETRIES)
			return true;
		break;
	case -EINTR:
		return true;	/* a signal first; the access is retried after it */
	case -ENOMEM:
		pagefault_out_of_memory();
		return true;
	}

	pr_warn_ratelimited("mpu: no user mapping allows the access at PA %08lx (kind=%#x err=%d pc=%08lx, pid=%d, comm=%s)\n",
			    pa, kind, err, svm_pa_to_ulong(op->pc),
			    current->pid, current->comm);
	svm_pend_retry_reset(op);
	force_sig_fault(SIGSEGV, SI_KERNEL,
			(void __user *)svm_pa_to_ulong(op->pc));
	return true;
}
