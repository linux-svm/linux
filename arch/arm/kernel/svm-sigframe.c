// SPDX-License-Identifier: GPL-2.0-only
/* Authoritative signal-delivery events, with conservative retained state. */
#include <linux/errno.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/personality.h>
#include <linux/sched/task_stack.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/overflow.h>
#include <linux/sched/signal.h>
#include <linux/string.h>
#include <asm/opcodes.h>
#include <asm/ptrace.h>
#include <asm/svm_sigframe.h>
#include <asm/unistd.h>

#include "signal.h"

static bool arm_svm_sigframe_task(const struct task_struct *task)
{
	return task->mm && task->mm->svm_abi_era;
}

static size_t arm_svm_sigframe_size(enum arm_svm_sigframe_kind kind)
{
	switch (kind) {
	case ARM_SVM_SIGFRAME_LEGACY:
		return sizeof(struct sigframe);
	case ARM_SVM_SIGFRAME_RT:
		return sizeof(struct rt_sigframe);
	default:
		return 0;
	}
}

void arm_svm_sigframe_begin(struct task_struct *task, unsigned long interrupted_sp,
			    enum arm_svm_sigframe_kind kind,
			    struct arm_svm_sigframe_pending *pending)
{
	memset(pending, 0, sizeof(*pending));
	if (!arm_svm_sigframe_task(task))
		return;
	pending->record.interrupted_sp = interrupted_sp;
	pending->record.ss_sp = task->sas_ss_sp;
	pending->record.ss_size = task->sas_ss_size;
	pending->record.ss_flags = task->sas_ss_flags;
	pending->record.kind = kind;
	pending->record.frame_size = arm_svm_sigframe_size(kind);
	pending->active = true;
	pending->got_mode = arm_svm_sigframe_got_mode(task);
}

void arm_svm_sigframe_finish(struct task_struct *task,
			     struct arm_svm_sigframe_pending *pending, int error)
{
	struct arm_svm_sigframe_ledger *ledger = &task->thread.svm_sigframes;
	struct arm_svm_sigframe_record record = pending->record;
	unsigned long end;
	bool active = pending->active;
	unsigned int i;

	/* A failed setup leaves no live row or reusable provisional state. */
	memset(pending, 0, sizeof(*pending));
	if (!active || error)
		return;
	if (!record.frame_source || !record.frame_size ||
	    check_add_overflow(record.frame_source, record.frame_size, &end)) {
		ledger->uncertain |= ARM_SVM_SIGFRAME_BAD_LAYOUT;
		return;
	}
	if (ledger->count == ARM_SVM_SIGFRAME_MAX) {
		/* Delivery may proceed, but no later fork can claim complete discovery. */
		ledger->uncertain |= ARM_SVM_SIGFRAME_OVERFLOW;
		return;
	}
	for (i = 0; i < ledger->count; i++) {
		const struct arm_svm_sigframe_record *old = &ledger->records[i];

		if (record.frame_source < old->frame_source + old->frame_size &&
		    old->frame_source < end)
			ledger->uncertain |= ARM_SVM_SIGFRAME_REUSED;
	}
	/* Never prune by SP ordering, user bytes, pending signals or guessed lifetime. */
	ledger->records[ledger->count++] = record;
}

void arm_svm_sigframe_return(struct task_struct *task, unsigned long frame,
			     enum arm_svm_sigframe_kind kind, int error)
{
	struct arm_svm_sigframe_ledger *ledger = &task->thread.svm_sigframes;
	unsigned int i;

	if (!arm_svm_sigframe_task(task))
		return;
	if (error) {
		ledger->uncertain |= ARM_SVM_SIGFRAME_FAILED_RETURN;
		return;
	}
	for (i = ledger->count; i > 0; i--) {
		struct arm_svm_sigframe_record *record = &ledger->records[i - 1];

		if (record->frame_source != frame || record->kind != kind)
			continue;
		if (i != ledger->count)
			ledger->uncertain |= ARM_SVM_SIGFRAME_NONLIFO;
		memmove(record, record + 1,
			(ledger->count - i) * sizeof(*record));
		memset(&ledger->records[--ledger->count], 0, sizeof(*record));
		return;
	}
	/* Includes fabricated frames, coordinate aliases and unknown escape paths. */
	ledger->uncertain |= ARM_SVM_SIGFRAME_UNKNOWN_RETURN;
}

void arm_svm_sigframe_reset_task(struct task_struct *task)
{
	memset(&task->thread.svm_sigframes, 0, sizeof(task->thread.svm_sigframes));
}

int arm_svm_sigframe_fork_precheck(const struct task_struct *parent,
				   const struct kernel_clone_args *args)
{
	const struct arm_svm_sigframe_ledger *ledger = &parent->thread.svm_sigframes;

	if (!args)
		return -EINVAL;
	if (args->fn || (args->flags & CLONE_VM) || !arm_svm_sigframe_task(parent))
		return 0;
	if (ledger->uncertain & ARM_SVM_SIGFRAME_OVERFLOW)
		return -EOVERFLOW;
	return ledger->count || ledger->uncertain ? -EOPNOTSUPP : 0;
}

int arm_svm_sigframe_init_child(struct task_struct *child,
				const struct task_struct *parent,
				const struct kernel_clone_args *args)
{
	const struct arm_svm_sigframe_ledger *source = &parent->thread.svm_sigframes;
	int ret;

	if (child == parent || !args)
		return -EINVAL;
	arm_svm_sigframe_reset_task(child);
	ret = arm_svm_sigframe_fork_precheck(parent, args);
	if (ret || args->fn || !arm_svm_sigframe_task(parent))
		return ret;
	if (source->count || source->uncertain)
		child->thread.svm_sigframes.uncertain = source->uncertain |
							ARM_SVM_SIGFRAME_INHERITED;
	return 0;
}

/* Era-2 r9 is physical TP; the module GOT lives in TCB word three. */
#define ARM_SVM_SIGNAL_TCB_SIZE 48UL
#define ARM_SVM_SIGNAL_GOT_OFFSET 12UL
#define ARM_SVM_SIGNAL_SCRATCH 32UL

bool arm_svm_sigframe_got_mode(const struct task_struct *task)
{
	return task->mm && task->mm->svm_abi_era == 2 &&
		IS_ENABLED(CONFIG_BINFMT_ELF_FDPIC) &&
		(task->personality & FDPIC_FUNCPTRS);
}

static bool arm_svm_signal_live_got(const struct task_struct *task)
{
	const struct arm_svm_sigframe_ledger *ledger = &task->thread.svm_sigframes;
	unsigned int i;

	for (i = 0; i < min(ledger->count, ARM_SVM_SIGFRAME_MAX); i++)
		if (ledger->records[i].got_active)
			return true;
	return false;
}

/* Known canonical input only. Never normalize it as an inherited source. */
static int arm_svm_signal_canonical(struct mm_struct *mm, unsigned long va,
				    unsigned long size, unsigned long permissions,
				    bool private, unsigned long *pa)
{
	struct svm_pagetable *pt = mm->svm_pagetable;
	struct vm_area_struct *vma;
	struct vm_region *region;
	unsigned long end, backing, done = 0;

	mmap_assert_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	if (!pt || !size || check_add_overflow(va, size, &end))
		return -EINVAL;
	vma = vma_lookup(mm, va);
	if (!vma || end > vma->vm_end ||
	    (vma->vm_flags & permissions) != permissions ||
	    (vma->vm_flags & (VM_IO | VM_PFNMAP)) || !vma->vm_region)
		return -EFAULT;
	region = vma->vm_region;
	backing = nommu_vma_backing(vma, va);
	if (backing < region->vm_start || backing >= region->vm_end ||
	    size > region->vm_end - backing)
		return -EFAULT;
	if (private && (!(vma->vm_flags & VM_MAPPED_COPY) ||
			vma->vm_flags & VM_SHARED || region->vm_usage != 1 ||
			is_nommu_shared_mapping(region->vm_flags)))
		return -EOPNOTSUPP;
	while (done < size) {
		unsigned long address = va + done, target;
		int ret = svm_pagetable_lookup(pt, address, &target);

		if (ret || target != backing + done)
			return ret ?: -ESTALE;
		if (private && svm_pagetable_cow(pt, address))
			return -EOPNOTSUPP;
		done += min(size - done, PAGE_SIZE - offset_in_page(address));
	}
	*pa = backing;
	return 0;
}

static bool arm_svm_signal_overlap(unsigned long a, unsigned long as,
				   unsigned long b, unsigned long bs)
{
	return a < b + bs && b < a + as;
}

static bool arm_svm_signal_tcb_overlap(const struct arm_svm_sigframe_record *r,
				       unsigned long va, unsigned long pa,
				      unsigned long size)
{
	return arm_svm_signal_overlap(r->tcb_va, ARM_SVM_SIGNAL_TCB_SIZE, va, size) ||
		arm_svm_signal_overlap(r->tcb_pa, ARM_SVM_SIGNAL_TCB_SIZE, pa, size);
}

static int arm_svm_signal_got(struct mm_struct *mm, unsigned long value,
			      unsigned long *va)
{
	unsigned long pa;
	int ret;

	*va = 0;
	if (!value)
		return 0;
	ret = svm_resolve_current_backing_span(mm, value, sizeof(u32), va);
	if (ret)
		return ret;
	ret = arm_svm_signal_canonical(mm, *va, sizeof(u32), VM_READ, false, &pa);
	return ret ?: (pa == value ? 0 : -ESTALE);
}

static int arm_svm_signal_tcb(struct task_struct *task,
			      const struct arm_svm_sigframe_record *record)
{
	unsigned long tp = task_thread_info(task)->tp_value[0], va, pa;
	struct mm_struct *mm = task->mm;
	int ret;

	if (mm->svm_tcb_size != ARM_SVM_SIGNAL_TCB_SIZE || !tp ||
	    !IS_ALIGNED(tp, sizeof(u32)) || tp != record->tcb_pa)
		return -EFAULT;
	ret = svm_resolve_current_backing_span(mm, tp, ARM_SVM_SIGNAL_TCB_SIZE, &va);
	if (ret || va != record->tcb_va)
		return ret ?: -ESTALE;
	ret = arm_svm_signal_canonical(mm, va, ARM_SVM_SIGNAL_TCB_SIZE,
				       VM_READ | VM_WRITE, true, &pa);
	return ret ?: (pa == tp ? 0 : -ESTALE);
}

static int arm_svm_signal_frame(struct task_struct *task,
				const struct arm_svm_sigframe_record *r)
{
	unsigned long pa, size = r->frame_size + ARM_SVM_SIGNAL_SCRATCH;
	int ret;

	if (!r->frame_size || r->frame_source < ARM_SVM_SIGNAL_SCRATCH ||
	    r->frame_va < ARM_SVM_SIGNAL_SCRATCH ||
	    r->frame_size != arm_svm_sigframe_size(r->kind))
		return -EFAULT;
	ret = arm_svm_signal_canonical(task->mm, r->frame_va - ARM_SVM_SIGNAL_SCRATCH,
				       size, VM_READ | VM_WRITE, false, &pa);
	if (ret || pa != r->frame_source - ARM_SVM_SIGNAL_SCRATCH)
		return ret ?: -ESTALE;
	return arm_svm_signal_tcb_overlap(r, r->frame_va - ARM_SVM_SIGNAL_SCRATCH,
					pa, size) ? -EINVAL : 0;
}

static bool arm_svm_signal_frame_overlap(const struct arm_svm_sigframe_record *r,
					 unsigned long va, unsigned long pa)
{
	return arm_svm_signal_overlap(r->frame_va - ARM_SVM_SIGNAL_SCRATCH,
				      r->frame_size + ARM_SVM_SIGNAL_SCRATCH,
				      va, sizeof(u32)) ||
		arm_svm_signal_overlap(r->frame_source - ARM_SVM_SIGNAL_SCRATCH,
				       r->frame_size + ARM_SVM_SIGNAL_SCRATCH,
				       pa, sizeof(u32));
}

static int arm_svm_signal_saved_got(struct task_struct *task,
				    const struct arm_svm_sigframe_record *r,
				    unsigned long va, unsigned long expected)
{
	unsigned long pa;
	int ret;

	if (!expected)
		return va ? -EINVAL : 0;
	ret = arm_svm_signal_canonical(task->mm, va, sizeof(u32), VM_READ, false, &pa);
	if (ret || pa != expected)
		return ret ?: -ESTALE;
	if (arm_svm_signal_tcb_overlap(r, va, pa, sizeof(u32)) ||
	    arm_svm_signal_frame_overlap(r, va, pa))
		return -EINVAL;
	return 0;
}

static int arm_svm_signal_restorer(struct task_struct *task,
				   const struct arm_svm_sigframe_record *r)
{
	unsigned long pa;
	u32 words[2];
	int ret;

	if (!r->restorer_active)
		return 0;
	ret = arm_svm_signal_canonical(task->mm, r->restorer_fd_va, sizeof(words),
				       VM_READ, false, &pa);
	if (ret || pa != r->restorer_fd_pa)
		return ret ?: -ESTALE;
	memcpy(words, (void *)pa, sizeof(words));
	if (words[0] != r->restorer_pc || words[1] != r->restorer_got_pa)
		return -ESTALE;
	if (arm_svm_signal_tcb_overlap(r, r->restorer_fd_va, pa, sizeof(words)) ||
	    arm_svm_signal_frame_overlap(r, r->restorer_fd_va, pa) ||
	    arm_svm_signal_frame_overlap(r, r->restorer_fd_va + sizeof(u32), pa + sizeof(u32)))
		return -EINVAL;
	ret = arm_svm_signal_canonical(task->mm, r->restorer_pc_va, r->restorer_pc_size,
				       VM_READ | VM_EXEC, false, &pa);
	if (ret || (pa | 1) != r->restorer_pc)
		return ret ?: -ESTALE;
	if (arm_svm_signal_tcb_overlap(r, r->restorer_pc_va, pa, r->restorer_pc_size) ||
	    arm_svm_signal_frame_overlap(r, r->restorer_pc_va, pa))
		return -EINVAL;
	return arm_svm_signal_saved_got(task, r, r->restorer_got_va, r->restorer_got_pa);
}

/* The supplied libc syscall stub does not dereference its descriptor GOT. */
static int arm_svm_signal_direct_restorer(struct task_struct *task,
					  const struct arm_svm_sigframe_record *r)
{
	u16 code[3];
	unsigned long pa;
	unsigned int nr;
	int ret;

	if (!r->restorer_active || r->restorer_got_pa == r->handler_got_pa)
		return 0;
	nr = r->kind == ARM_SVM_SIGFRAME_RT ? __NR_rt_sigreturn : __NR_sigreturn;
	if (nr > 255)
		return -EOPNOTSUPP;
	ret = arm_svm_signal_canonical(task->mm, r->restorer_pc_va,
				       sizeof(code), VM_READ | VM_EXEC, false, &pa);
	if (ret || (pa | 1) != r->restorer_pc)
		return ret ?: -ESTALE;
	if (arm_svm_signal_tcb_overlap(r, r->restorer_pc_va, pa, sizeof(code)) ||
	    arm_svm_signal_frame_overlap(r, r->restorer_pc_va, pa) ||
	    arm_svm_signal_frame_overlap(r, r->restorer_pc_va + sizeof(u32),
					 pa + sizeof(u32)))
		return -EINVAL;
	memcpy(code, (void *)pa, sizeof(code));
	return __mem_to_opcode_thumb16(code[0]) == 0xf04f &&
		__mem_to_opcode_thumb16(code[1]) == (0x0700 | nr) &&
		__mem_to_opcode_thumb16(code[2]) == 0xdf00 ? 0 : -EOPNOTSUPP;
}

static int arm_svm_signal_can_append(struct task_struct *task,
				     const struct arm_svm_sigframe_record *r)
{
	const struct arm_svm_sigframe_ledger *ledger = &task->thread.svm_sigframes;
	unsigned int i;

	if (ledger->uncertain)
		return -EOPNOTSUPP;
	if (ledger->count >= ARM_SVM_SIGFRAME_MAX)
		return -EOVERFLOW;
	for (i = 0; i < ledger->count; i++) {
		const struct arm_svm_sigframe_record *old = &ledger->records[i];

		if (!old->got_active || old->tcb_va != r->tcb_va || old->tcb_pa != r->tcb_pa)
			return -EOPNOTSUPP;
		/* A later frame store must preserve earlier return obligations. */
		if (old->restorer_active &&
		    (arm_svm_signal_frame_overlap(r, old->restorer_fd_va, old->restorer_fd_pa) ||
		     arm_svm_signal_frame_overlap(r, old->restorer_fd_va + sizeof(u32),
						  old->restorer_fd_pa + sizeof(u32)) ||
		     arm_svm_signal_frame_overlap(r, old->restorer_pc_va,
						  old->restorer_pc & ~1UL) ||
		     (old->restorer_got_pa &&
		      arm_svm_signal_frame_overlap(r, old->restorer_got_va, old->restorer_got_pa))))
			return -EINVAL;
		if ((old->interrupted_got_pa &&
		     arm_svm_signal_frame_overlap(r, old->interrupted_got_va,
						  old->interrupted_got_pa)) ||
		    (old->handler_got_pa &&
		     arm_svm_signal_frame_overlap(r, old->handler_got_va,
						  old->handler_got_pa)))
			return -EINVAL;
		if (arm_svm_signal_overlap(old->frame_source - ARM_SVM_SIGNAL_SCRATCH,
					   old->frame_size + ARM_SVM_SIGNAL_SCRATCH,
					  r->frame_source - ARM_SVM_SIGNAL_SCRATCH,
					  r->frame_size + ARM_SVM_SIGNAL_SCRATCH) ||
		    arm_svm_signal_overlap(old->frame_va - ARM_SVM_SIGNAL_SCRATCH,
					   old->frame_size + ARM_SVM_SIGNAL_SCRATCH,
					  r->frame_va - ARM_SVM_SIGNAL_SCRATCH,
					  r->frame_size + ARM_SVM_SIGNAL_SCRATCH))
			return -EINVAL;
	}
	return 0;
}

/* Before setup_sigframe's first user store, including TCB/frame aliases. */
int arm_svm_sigframe_prepare(struct task_struct *task, const struct pt_regs *regs,
			     struct arm_svm_sigframe_pending *pending)
{
	struct arm_svm_sigframe_record *r = &pending->record;
	struct mm_struct *mm = task->mm;
	unsigned long scratch;
	int ret;

	if (!pending->got_mode)
		return arm_svm_signal_live_got(task) ? -EOPNOTSUPP : 0;
	pending->got_prepared = false;
	pending->got_staged = false;
	if (!pending->active || !regs || !r->frame_size ||
	    r->frame_source < ARM_SVM_SIGNAL_SCRATCH || (r->frame_source & 7))
		return -EINVAL;
	r->tcb_pa = task_thread_info(task)->tp_value[0];
	if (regs->ARM_r9 != r->tcb_pa)
		return -EFAULT;
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	ret = svm_resolve_current_backing_span(mm, r->tcb_pa, ARM_SVM_SIGNAL_TCB_SIZE,
					       &r->tcb_va);
	if (ret)
		goto out;
	ret = arm_svm_signal_tcb(task, r);
	if (ret)
		goto out;
	ret = svm_resolve_current_backing_span(mm, r->frame_source - ARM_SVM_SIGNAL_SCRATCH,
					       r->frame_size + ARM_SVM_SIGNAL_SCRATCH,
					      &scratch);
	if (ret)
		goto out;
	r->frame_va = scratch + ARM_SVM_SIGNAL_SCRATCH;
	ret = arm_svm_signal_frame(task, r);
	if (ret)
		goto out;
	r->interrupted_got_pa = READ_ONCE(*(u32 *)(r->tcb_pa + ARM_SVM_SIGNAL_GOT_OFFSET));
	ret = arm_svm_signal_got(mm, r->interrupted_got_pa, &r->interrupted_got_va);
	if (!ret)
		ret = arm_svm_signal_saved_got(task, r, r->interrupted_got_va,
					       r->interrupted_got_pa);
	if (!ret)
		ret = arm_svm_signal_can_append(task, r);
	if (!ret)
		pending->got_prepared = true;
out:
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	return ret;
}

int arm_svm_sigframe_stage_got(struct task_struct *task,
			       struct arm_svm_sigframe_pending *pending,
			       unsigned long handler_got)
{
	struct arm_svm_sigframe_record *r = &pending->record;
	struct mm_struct *mm = task->mm;
	int ret;

	if (!pending->got_mode)
		return 0;
	pending->got_staged = false;
	if (!pending->got_prepared)
		return -EINVAL;
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	ret = arm_svm_signal_got(mm, handler_got, &r->handler_got_va);
	if (!ret) {
		r->handler_got_pa = handler_got;
		ret = arm_svm_signal_saved_got(task, r, r->handler_got_va, handler_got);
	}
	if (!ret)
		pending->got_staged = true;
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	return ret;
}

int arm_svm_sigframe_stage_restorer(struct task_struct *task,
				    struct arm_svm_sigframe_pending *pending,
				    unsigned long descriptor)
{
	struct arm_svm_sigframe_record *r = &pending->record;
	struct mm_struct *mm = task->mm;
	u32 words[2];
	u16 first;
	int ret;

	if (!pending->got_mode)
		return 0;
	r->restorer_active = false;
	pending->restorer_requested = true;
	pending->got_staged = false;
	if (!pending->got_prepared || !IS_ALIGNED(descriptor, sizeof(u32)))
		return -EINVAL;
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	ret = svm_resolve_current_backing_span(mm, descriptor, sizeof(words), &r->restorer_fd_va);
	if (ret)
		goto out;
	r->restorer_fd_pa = descriptor;
	ret = arm_svm_signal_canonical(mm, r->restorer_fd_va, sizeof(words), VM_READ,
				       false, &descriptor);
	if (ret || descriptor != r->restorer_fd_pa) {
		ret = ret ?: -ESTALE;
		goto out;
	}
	memcpy(words, (void *)descriptor, sizeof(words));
	r->restorer_pc = words[0];
	r->restorer_got_pa = words[1];
	if (!(r->restorer_pc & 1)) {
		ret = -EOPNOTSUPP;
		goto out;
	}
	ret = svm_resolve_current_backing_span(mm, r->restorer_pc & ~1UL,
					       sizeof(first), &r->restorer_pc_va);
	if (ret)
		goto out;
	ret = arm_svm_signal_canonical(mm, r->restorer_pc_va, sizeof(first),
				       VM_READ | VM_EXEC, false, &descriptor);
	if (ret)
		goto out;
	memcpy(&first, (void *)descriptor, sizeof(first));
	r->restorer_pc_size = __mem_to_opcode_thumb16(first) >= 0xe800 ? 4 : 2;
	ret = arm_svm_signal_got(mm, r->restorer_got_pa, &r->restorer_got_va);
	if (ret)
		goto out;
	r->restorer_active = true;
	ret = arm_svm_signal_restorer(task, r);
	if (ret)
		r->restorer_active = false;
out:
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	return ret;
}

int arm_svm_sigframe_complete(struct task_struct *task, const struct pt_regs *regs,
			      struct arm_svm_sigframe_pending *pending, int error)
{
	struct arm_svm_sigframe_record *r = &pending->record;
	struct arm_svm_sigframe_ledger *ledger = &task->thread.svm_sigframes;
	struct mm_struct *mm = task->mm;
	int ret = error;

	if (!pending->got_mode) {
		arm_svm_sigframe_finish(task, pending, error);
		return error;
	}
	if (error)
		goto clear;
	if (!pending->got_prepared || !pending->got_staged ||
	    (pending->restorer_requested && !r->restorer_active) || !regs ||
	    regs->ARM_r9 != r->tcb_pa) {
		ret = -EINVAL;
		goto clear;
	}
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	ret = arm_svm_signal_tcb(task, r);
	if (!ret)
		ret = arm_svm_signal_frame(task, r);
	if (!ret)
		ret = arm_svm_signal_saved_got(task, r, r->interrupted_got_va,
					       r->interrupted_got_pa);
	if (!ret)
		ret = arm_svm_signal_saved_got(task, r, r->handler_got_va, r->handler_got_pa);
	if (!ret)
		ret = arm_svm_signal_restorer(task, r);
	if (!ret)
		ret = arm_svm_signal_direct_restorer(task, r);
	if (!ret)
		ret = arm_svm_signal_can_append(task, r);
	if (!ret && READ_ONCE(*(u32 *)(r->tcb_pa + ARM_SVM_SIGNAL_GOT_OFFSET)) !=
	    r->interrupted_got_pa)
		ret = -ESTALE;
	if (!ret) {
		/* No fallible operation follows the first TCB store. */
		WRITE_ONCE(*(u32 *)(r->tcb_pa + ARM_SVM_SIGNAL_GOT_OFFSET), r->handler_got_pa);
		r->got_active = true;
		ledger->records[ledger->count++] = *r;
	}
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
clear:
	memset(pending, 0, sizeof(*pending));
	return ret;
}

int arm_svm_sigframe_check_return(struct task_struct *task, unsigned long frame,
				  enum arm_svm_sigframe_kind kind,
				  unsigned long *user_frame)
{
	const struct arm_svm_sigframe_ledger *ledger = &task->thread.svm_sigframes;
	const struct arm_svm_sigframe_record *r;
	int ret;

	if (!arm_svm_sigframe_got_mode(task)) {
		if (user_frame)
			*user_frame = frame;
		return arm_svm_signal_live_got(task) ? -EOPNOTSUPP : 0;
	}
	if (ledger->uncertain || !ledger->count || ledger->count > ARM_SVM_SIGFRAME_MAX)
		return -EOPNOTSUPP;
	r = &ledger->records[ledger->count - 1];
	if (!r->got_active || r->frame_source != frame || r->kind != kind)
		return -EOPNOTSUPP;
	if (!user_frame)
		return 0;
	mmap_read_lock(task->mm);
	down_read(&nommu_region_sem);
	ret = arm_svm_signal_frame(task, r);
	if (!ret)
		*user_frame = r->frame_va;
	up_read(&nommu_region_sem);
	mmap_read_unlock(task->mm);
	return ret;
}

int arm_svm_sigframe_complete_return(struct task_struct *task,
				     const struct pt_regs *restored,
				     unsigned long frame, enum arm_svm_sigframe_kind kind)
{
	struct arm_svm_sigframe_ledger *ledger = &task->thread.svm_sigframes;
	struct arm_svm_sigframe_record *r;
	struct mm_struct *mm = task->mm;
	int ret;

	ret = arm_svm_sigframe_check_return(task, frame, kind, NULL);
	if (ret)
		return ret;
	if (!arm_svm_sigframe_got_mode(task)) {
		arm_svm_sigframe_return(task, frame, kind, 0);
		return 0;
	}
	r = &ledger->records[ledger->count - 1];
	if (!restored || restored->ARM_r9 != r->tcb_pa)
		return -EFAULT;
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	ret = arm_svm_signal_tcb(task, r);
	if (!ret)
		ret = arm_svm_signal_frame(task, r);
	if (!ret)
		ret = arm_svm_signal_saved_got(task, r, r->interrupted_got_va,
					       r->interrupted_got_pa);
	if (!ret)
		ret = arm_svm_signal_saved_got(task, r, r->handler_got_va, r->handler_got_pa);
	if (!ret)
		ret = arm_svm_signal_restorer(task, r);
	if (!ret)
		ret = arm_svm_signal_direct_restorer(task, r);
	if (!ret && READ_ONCE(*(u32 *)(r->tcb_pa + ARM_SVM_SIGNAL_GOT_OFFSET)) !=
	    r->handler_got_pa)
		ret = -ESTALE;
	if (!ret) {
		WRITE_ONCE(*(u32 *)(r->tcb_pa + ARM_SVM_SIGNAL_GOT_OFFSET), r->interrupted_got_pa);
		memset(r, 0, sizeof(*r));
		ledger->count--;
	}
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	return ret;
}
