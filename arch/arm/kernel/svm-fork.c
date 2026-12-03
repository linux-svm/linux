// SPDX-License-Identifier: GPL-2.0-only
/* Stage private child control state without activating the SVM runtime. */
#include <linux/errno.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/overflow.h>
#include <linux/sched/task.h>
#include <linux/sched/task_stack.h>
#include <linux/slab.h>
#include <linux/smp.h>
#include <linux/string.h>
#include <linux/svm_abi.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_registry.h>
#include <asm/svm_fork.h>
#include <asm/svm_sigframe.h>
#include <asm/svm_table.h>
#include <asm/unistd.h>

/* Era-2 PA TLS: witnessed by the target libc's compiled fork.os symbols. */
enum arm_svm_tcb_word {
	SVM_TCB_DTV,
	SVM_TCB_ROOT,
	SVM_TCB_GUARD,
	SVM_TCB_GOT,
	SVM_TCB_BASE_PA,
	SVM_TCB_BASE_VA,
	SVM_TCB_LIMIT_PA,
	SVM_TCB_GENERATION,
	SVM_TCB_SS_SP,
	SVM_TCB_SS_PA,
	SVM_TCB_SS_SIZE,
	SVM_TCB_SS_FLAGS,
	SVM_TCB_WORDS,
};

static int arm_svm_fork_pa(struct mm_struct *mm, unsigned long *value,
			   unsigned long size, unsigned long permissions)
{
	unsigned long va, pa, source = *value;
	int ret;

	if (!source)
		return 0;
	ret = svm_resolve_source_span(mm, source, size, permissions, false, &va, &pa);
	if (ret)
		return ret;
	*value = pa;
	return 0;
}

static int arm_svm_fork_segment(struct mm_struct *mm, unsigned long *tcb)
{
	unsigned long base = tcb[SVM_TCB_BASE_PA], limit = tcb[SVM_TCB_LIMIT_PA];
	unsigned long va, pa, size;
	int ret;

	/* An absent segment has no physical or canonical bounds. */
	if (!base && !limit && !tcb[SVM_TCB_BASE_VA])
		return 0;
	if (!base || limit <= base)
		return -EINVAL;
	size = limit - base;
	ret = svm_resolve_source_span(mm, base, size, VM_READ | VM_WRITE, false,
				      &va, &pa);
	if (ret)
		return ret;
	if (va != tcb[SVM_TCB_BASE_VA] || check_add_overflow(pa, size, &limit))
		return -EINVAL;
	tcb[SVM_TCB_BASE_PA] = pa;
	tcb[SVM_TCB_LIMIT_PA] = limit;
	return 0;
}

struct arm_svm_child_span {
	unsigned long va;
	unsigned long pa;
	unsigned long size;
};

struct arm_svm_tls_tid_plan {
	struct arm_svm_child_span tcb_span;
	struct arm_svm_child_span set_tid;
	struct arm_svm_child_span clear_tid;
	unsigned long tcb[SVM_TCB_WORDS];
	u32 inherited_stamp;
};

struct arm_svm_child_plan {
	struct task_struct *child;
	struct arm_svm_fork_plan *frames;
	struct arm_svm_tls_tid_plan tls_tid;
	u32 anchor_stamp;
	bool staged;
};

static int arm_svm_fork_tid(struct mm_struct *mm, int __user *source,
			    struct arm_svm_child_span *span)
{
	int ret;

	if (!source)
		return 0;
	ret = svm_resolve_source_span(mm, (unsigned long)source, sizeof(*source),
				      VM_WRITE, false, &span->va, &span->pa);
	if (!ret)
		span->size = sizeof(*source);
	return ret;
}

static int arm_svm_fork_stage_tls_tid_locked(struct task_struct *child,
					     struct arm_svm_tls_tid_plan *plan)
{
	struct mm_struct *mm = child->mm;
	struct thread_info *thread = task_thread_info(child);
	unsigned long *tcb = plan->tcb;
	int ret;

	static_assert(sizeof(plan->tcb) == SVM_ABI_TCB_SIZE);
	memset(plan, 0, sizeof(*plan));
	if (!mm || mm->svm_abi_era != 2 ||
	    mm->svm_tcb_size != sizeof(plan->tcb) || !mm->svm_pagetable ||
	    mm->svm_runtime_ready)
		return -EINVAL;
	mmap_assert_write_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	if (!IS_ALIGNED(thread->tp_value[0], sizeof(*tcb)))
		return -EFAULT;

	/* No parent lookup: copy_mm() has already released the parent's lock. */
	ret = svm_resolve_source_span(mm, thread->tp_value[0], sizeof(plan->tcb),
				      VM_READ | VM_WRITE, true,
				      &plan->tcb_span.va, &plan->tcb_span.pa);
	if (ret)
		return ret;
	plan->tcb_span.size = sizeof(plan->tcb);
	/* Copied child bytes still carry PA payloads in source coordinates. */
	memcpy(tcb, (void *)plan->tcb_span.pa, sizeof(plan->tcb));
	plan->inherited_stamp = tcb[SVM_TCB_GENERATION];
	tcb[SVM_TCB_ROOT] = svm_pagetable_user_root(mm->svm_pagetable);
	ret = arm_svm_fork_pa(mm, &tcb[SVM_TCB_GUARD], sizeof(*tcb),
			      VM_READ | VM_WRITE);
	if (ret)
		return ret;
	ret = arm_svm_fork_pa(mm, &tcb[SVM_TCB_GOT], sizeof(*tcb), VM_READ);
	if (ret)
		return ret;
	ret = arm_svm_fork_segment(mm, tcb);
	if (ret)
		return ret;
	/* Zero is the ABI's unknown/disabled PA cache, even if size is retained. */
	if (tcb[SVM_TCB_SS_PA] && !tcb[SVM_TCB_SS_SIZE])
		return -EINVAL;
	ret = arm_svm_fork_pa(mm, &tcb[SVM_TCB_SS_PA], tcb[SVM_TCB_SS_SIZE],
			      VM_READ | VM_WRITE);
	if (ret)
		return ret;
	/* Joint staging may bind this re-proved extent to a fresh kernel stamp. */
	tcb[SVM_TCB_GENERATION] = 0;
	ret = arm_svm_fork_tid(mm, child->set_child_tid, &plan->set_tid);
	if (ret)
		return ret;
	return arm_svm_fork_tid(mm, child->clear_child_tid, &plan->clear_tid);
}

static void arm_svm_fork_commit_tls_tid_locked(struct task_struct *child,
					       struct arm_svm_tls_tid_plan *plan)
{
	unsigned long tp = plan->tcb_span.pa;

	mmap_assert_write_locked(child->mm);
	lockdep_assert_held(&nommu_region_sem);
	/* Preserve the ABI publication order, even for an unborn child. */
	WRITE_ONCE(((u32 *)tp)[SVM_TCB_GENERATION], 0);
	/* Readers must see invalid before any anchor payload changes. */
	smp_wmb();
	memcpy((void *)tp, plan->tcb, sizeof(plan->tcb));
	task_thread_info(child)->tp_value[0] = tp;
	task_pt_regs(child)->ARM_r9 = tp;
	child->set_child_tid = (int __user *)plan->set_tid.va;
	child->clear_child_tid = (int __user *)plan->clear_tid.va;
}

int arm_svm_fork_prepare_tls_tid(struct task_struct *child,
				 const struct kernel_clone_args *args)
{
	struct mm_struct *mm = child->mm;
	struct arm_svm_tls_tid_plan plan;
	int ret;

	if (args->fn || (args->flags & CLONE_VM) || !mm || !mm->svm_abi_era)
		return 0;
	mmap_write_lock(mm);
	down_read(&nommu_region_sem);
	ret = arm_svm_fork_stage_tls_tid_locked(child, &plan);
	if (!ret)
		arm_svm_fork_commit_tls_tid_locked(child, &plan);
	up_read(&nommu_region_sem);
	mmap_write_unlock(mm);
	return ret;
}

static bool arm_svm_child_spans_overlap(const struct arm_svm_child_span *a,
					const struct arm_svm_child_span *b)
{
	if (!a->size || !b->size)
		return false;
	/* All spans have already passed resolver range and overflow checks. */
	return (a->va < b->va + b->size && b->va < a->va + a->size) ||
	       (a->pa < b->pa + b->size && b->pa < a->pa + a->size);
}

static int arm_svm_fork_check_child_spans_locked(struct task_struct *child,
						 struct arm_svm_child_plan *plan)
{
	struct arm_svm_tls_tid_plan *tls = &plan->tls_tid;
	const struct arm_svm_child_span *spans[] = {
		&tls->tcb_span, &tls->set_tid, &tls->clear_tid,
	};
	unsigned int i;
	int ret;

	/* set_child_tid and clear_child_tid may designate the same word. */
	if (arm_svm_child_spans_overlap(&tls->tcb_span, &tls->set_tid) ||
	    arm_svm_child_spans_overlap(&tls->tcb_span, &tls->clear_tid))
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(spans); i++) {
		if (!spans[i]->size)
			continue;
		ret = arm_svm_fork_check_frame_span_locked(child, plan->frames,
							   spans[i]->va, spans[i]->pa,
							   spans[i]->size);
		if (ret)
			return ret;
	}
	return 0;
}

/* Protect external control-state reads from this transaction's future writes. */
int arm_svm_fork_check_child_read_span_locked(struct task_struct *child,
					      struct arm_svm_child_plan *plan,
					      unsigned long va, unsigned long pa,
					      unsigned long size)
{
	struct arm_svm_child_span span = { va, pa, size };
	unsigned long end;

	if (!plan || !plan->staged || plan->child != child ||
	    check_add_overflow(va, size, &end) ||
	    check_add_overflow(pa, size, &end))
		return -EINVAL;
	mmap_assert_write_locked(child->mm);
	lockdep_assert_held(&nommu_region_sem);
	if (!size)
		return 0;
	if (arm_svm_child_spans_overlap(&span, &plan->tls_tid.tcb_span) ||
	    arm_svm_child_spans_overlap(&span, &plan->tls_tid.set_tid) ||
	    arm_svm_child_spans_overlap(&span, &plan->tls_tid.clear_tid))
		return -EINVAL;
	return arm_svm_fork_check_frame_data_span_locked(child, plan->frames,
							va, pa, size);
}

/* The fixed TCB supplies a narrowing hint, never permission to widen a VMA. */
static int arm_svm_fork_stage_anchor_locked(struct task_struct *child,
					    struct arm_svm_child_plan *plan)
{
	struct arm_svm_tls_tid_plan *tls = &plan->tls_tid;
	struct mm_struct *mm = child->mm;
	unsigned long *tcb = tls->tcb;
	unsigned long base = tcb[SVM_TCB_BASE_PA], limit = tcb[SVM_TCB_LIMIT_PA];
	unsigned long canonical = tcb[SVM_TCB_BASE_VA], size, va, pa, sp_va, sp_pa;
	unsigned long guard = tcb[SVM_TCB_GUARD], root, alt_top;
	struct svm_stack_header *header;
	u32 hi, lo;
	int ret;

	/* The old stamp establishes only that userspace had published a hint. */
	if (!tls->inherited_stamp || !base || limit <= base)
		return 0;
	size = limit - base;
	/* The source PA was normalized once by TLS staging; reprove canonical VA. */
	ret = svm_resolve_source_span(mm, canonical, size, VM_READ | VM_WRITE,
				      true, &va, &pa);
	if (ret || va != canonical || pa != base)
		return 0;
	ret = svm_resolve_source_span(mm, task_pt_regs(child)->ARM_sp, 1,
				      VM_READ | VM_WRITE, true, &sp_va, &sp_pa);
	if (ret)
		return ret;
	if (sp_va < canonical || sp_va - canonical >= size ||
	    sp_pa < base || sp_pa >= limit)
		return 0;
	/* A nonzero typed guard was independently re-proved into child PA space. */
	if (guard && (guard < base || guard > limit - sizeof(u32)))
		return 0;

	/* SS_AUTODISARM changes delivery policy, not actual storage membership. */
	if (child->sas_ss_size) {
		ret = svm_resolve_source_span(mm, child->sas_ss_sp, child->sas_ss_size,
					      0, false, &va, &pa);
		if (ret || check_add_overflow(pa, child->sas_ss_size, &alt_top))
			return 0;
		if (sp_pa > pa && sp_pa <= alt_top)
			return 0;
	}

	root = svm_pagetable_user_root(mm->svm_pagetable);
	if (root < SVM_STACK_HEADER_SIZE)
		return -EFAULT;
	header = (void *)(root - SVM_STACK_HEADER_SIZE);
	/* Reject any future joint write that would corrupt this control read. */
	ret = arm_svm_fork_check_child_read_span_locked(child, plan,
							(unsigned long)header,
							(unsigned long)header, sizeof(*header));
	if (ret)
		return ret;
	/* Both mapping/backing locks keep this child-owned header stable. */
	if (READ_ONCE(header->stamp) != SVM_STACK_HEADER_STAMP ||
	    READ_ONCE(header->policy) != SVM_STACK_POLICY_FORCE_VA)
		return -EPROTO;
	hi = READ_ONCE(header->gen_hi);
	lo = READ_ONCE(header->gen_lo);
	if (hi != READ_ONCE(header->gen_hi) || !lo || (lo & 1))
		return -EAGAIN;
	/* A fresh mm has no bound libc kernel stamp; libc must revalidate first. */
	plan->anchor_stamp = ARM_SVM_ANCHOR_STAMP_KERNEL | 1U;
	return 0;
}

int arm_svm_child_plan_alloc(struct arm_svm_child_plan **out)
{
	struct arm_svm_child_plan *plan;
	int ret;

	if (!out)
		return -EINVAL;
	*out = NULL;
	plan = kzalloc_obj(struct arm_svm_child_plan);
	if (!plan)
		return -ENOMEM;
	ret = arm_svm_fork_plan_alloc(&plan->frames);
	if (ret) {
		kfree(plan);
		return ret;
	}
	*out = plan;
	return 0;
}

void arm_svm_child_plan_free(struct arm_svm_child_plan *plan)
{
	if (!plan)
		return;
	arm_svm_fork_plan_free(plan->frames);
	kfree(plan);
}

void arm_svm_child_plan_discard(struct arm_svm_child_plan *plan)
{
	if (!plan)
		return;
	plan->staged = false;
	plan->child = NULL;
	plan->anchor_stamp = 0;
}

int arm_svm_fork_stage_child_locked(struct task_struct *child,
				    const struct kernel_clone_args *args,
				    const struct arm_svm_fork_entry *entry,
				    struct arm_svm_child_plan *plan)
{
	int ret;

	if (!plan)
		return -EINVAL;
	plan->staged = false;
	plan->child = NULL;
	plan->anchor_stamp = 0;
	ret = arm_svm_sigframe_fork_precheck(child, args);
	if (ret)
		return ret;
	ret = arm_svm_fork_stage_frames_locked(child, args, entry, plan->frames);
	if (ret)
		return ret;
	ret = arm_svm_fork_stage_tls_tid_locked(child, &plan->tls_tid);
	if (ret)
		return ret;
	ret = arm_svm_fork_check_child_spans_locked(child, plan);
	if (ret)
		return ret;
	plan->child = child;
	plan->staged = true;
	/* The inherited anchor describes the parent's live stack only. */
	if (args->stack)
		return 0;
	ret = arm_svm_fork_stage_anchor_locked(child, plan);
	if (ret)
		arm_svm_child_plan_discard(plan);
	return ret;
}

void arm_svm_fork_commit_child_locked(struct task_struct *child,
				      struct arm_svm_child_plan *plan)
{
	if (!plan || !plan->staged || plan->child != child)
		return;
	mmap_assert_write_locked(child->mm);
	lockdep_assert_held(&nommu_region_sem);
	arm_svm_fork_commit_tls_tid_locked(child, &plan->tls_tid);
	arm_svm_fork_commit_frames_locked(child, plan->frames);
	/* All child repairs precede the only nonzero anchor publication. */
	smp_wmb();
	WRITE_ONCE(((u32 *)plan->tls_tid.tcb_span.pa)[SVM_TCB_GENERATION],
		   plan->anchor_stamp);
	plan->staged = false;
	/* Private stack-cache observation and runtime publication stay separate. */
}

/* Fixed static donors publish the correct TLS root without INSTALL_L1_TLS. */
static int arm_svm_fork_promote_fixed_donor(const struct task_struct *parent)
{
	struct mm_struct *mm = parent->mm;
	unsigned long address, root;

	if (READ_ONCE(mm->svm_runtime_ready) || !svm_mmap_bootstrap(mm))
		return 0;
	if (!task_thread_info(parent)->tp_value[0] ||
	    check_add_overflow(task_thread_info(parent)->tp_value[0],
			       SVM_TCB_ROOT * sizeof(root), &address))
		return -EFAULT;
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	if (!arm_svm_validate_user_locked(mm, address, sizeof(root), true) ||
	    arm_svm_copy_user_locked(mm, &root, address, sizeof(root),
				     false, false))
		root = 0;
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	if (root != svm_pagetable_user_root(mm->svm_pagetable))
		return -EFAULT;
	WRITE_ONCE(mm->svm_runtime_ready, true);
	return 0;
}

static int arm_svm_fork_precheck(const struct task_struct *parent,
				 const struct kernel_clone_args *args)
{
	int ret;

	if (!parent || !args)
		return -EINVAL;
	ret = arm_svm_sigframe_fork_precheck(parent, args);
	if (ret)
		return ret;
	/* Era2+ tasks must not run concurrently with a shared TCB. */
	if (!args->fn && parent->mm && parent->mm->svm_abi_era >= 2 &&
	    (args->flags & (CLONE_VM | CLONE_VFORK | CLONE_SETTLS)) ==
	    CLONE_VM)
		return -EINVAL;
	if (args->fn || (args->flags & CLONE_VM) || !parent->mm ||
	    !parent->mm->svm_abi_era)
		return 0;
	/* Initial support is an era2, original-TLS private fork. */
	if (parent->mm->svm_abi_era != 2 ||
	    parent->mm->svm_tcb_size != SVM_ABI_TCB_SIZE ||
	    (args->flags & CLONE_SETTLS))
		return -EOPNOTSUPP;
	return 0;
}

int arm_svm_fork_pre_mm(const struct task_struct *parent,
			const struct kernel_clone_args *args)
{
	int ret;

	ret = arm_svm_fork_precheck(parent, args);
	if (ret || args->fn || (args->flags & CLONE_VM) || !parent->mm ||
	    !parent->mm->svm_abi_era)
		return ret;
	return arm_svm_fork_promote_fixed_donor(parent);
}

/* CLONE_SETTLS supplies current coordinates, never a historical fork root. */
static int arm_svm_clone_tcb_pa_locked(struct mm_struct *mm, unsigned long tls,
				       unsigned long *tcb_pa)
{
	struct vm_area_struct *vma;
	unsigned long va = tls, pa, reverse, address;
	int ret;

	if (!tls || !IS_ALIGNED(tls, sizeof(u32)))
		return -EFAULT;

	if (!svm_user_address(mm, tls)) {
		ret = svm_resolve_current_backing_span(mm, tls, SVM_ABI_TCB_SIZE,
						       &va);
		if (ret)
			return ret;
	}
	ret = svm_resolve_canonical_span(mm, va, SVM_ABI_TCB_SIZE,
					 VM_READ | VM_WRITE, false, &pa);
	if (ret)
		return ret;
	/* Match signal delivery's private TCB rule without fork-only history. */
	vma = vma_lookup(mm, va);
	if (!vma || SVM_ABI_TCB_SIZE > vma->vm_end - va)
		return -EFAULT;
	if (!(vma->vm_flags & VM_MAPPED_COPY) || vma->vm_flags & VM_SHARED ||
	    vma->vm_region->vm_usage != 1 ||
	    is_nommu_shared_mapping(vma->vm_region->vm_flags))
		return -EOPNOTSUPP;
	for (address = va; address < va + SVM_ABI_TCB_SIZE;
	     address += min(va + SVM_ABI_TCB_SIZE - address,
			    PAGE_SIZE - offset_in_page(address))) {
		if (svm_vma_cow(vma, address))
			return -EOPNOTSUPP;
	}
	/* A physical TP must identify a unique, complete current TCB. */
	ret = svm_resolve_current_backing_span(mm, pa, SVM_ABI_TCB_SIZE, &reverse);
	if (ret)
		return ret;
	if (reverse != va || (!svm_user_address(mm, tls) && pa != tls))
		return -ESTALE;

	*tcb_pa = pa;
	return 0;
}

static int arm_svm_clone_prepare_tls(struct task_struct *child,
				     const struct kernel_clone_args *args)
{
	struct mm_struct *mm = child->mm;
	unsigned long pa, parent_pa, parent_tp;
	int ret;

	if (!(args->flags & CLONE_SETTLS) || !arm_svm_sigframe_got_mode(child))
		return 0;
	if (!mm->svm_pagetable || mm->svm_tcb_size != SVM_ABI_TCB_SIZE)
		return -EINVAL;

	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	ret = arm_svm_clone_tcb_pa_locked(mm, args->tls, &pa);
	if (ret)
		goto unlock;
	/* vfork suspends the parent; other shared-MM children need their own TCB. */
	if (!(args->flags & CLONE_VFORK)) {
		if (current->mm != mm) {
			ret = -EINVAL;
			goto unlock;
		}
		parent_tp = current_thread_info()->tp_value[0];
		ret = arm_svm_clone_tcb_pa_locked(mm, parent_tp, &parent_pa);
		if (ret)
			goto unlock;
		/* Both complete spans were checked for overflow during resolution. */
		if (pa < parent_pa + SVM_ABI_TCB_SIZE &&
		    parent_pa < pa + SVM_ABI_TCB_SIZE) {
			ret = -EINVAL;
			goto unlock;
		}
	}

	/* libc's clone trampoline writes its GOT through r9 before calling C. */
	task_thread_info(child)->tp_value[0] = pa;
	task_pt_regs(child)->ARM_r9 = pa;
unlock:
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	return ret;
}

/* Fixed donor ABI: fork stubs predate registry entry operations 6 and 7. */
static int arm_svm_fork_legacy_entry(unsigned long syscall,
				     unsigned long continuation,
				     struct arm_svm_fork_entry *entry)
{
	unsigned long offset;

	switch (syscall) {
	case __NR_fork:
		entry->kind = ARM_SVM_FORK_ENTRY_FORK;
		offset = ARM_SVM_FORK_ENTRY_CONTINUATION_OFFSET;
		break;
	case __NR_clone:
		entry->kind = ARM_SVM_FORK_ENTRY_CLONE5;
		offset = ARM_SVM_CLONE5_ENTRY_CONTINUATION_OFFSET;
		break;
	default:
		return -EOPNOTSUPP;
	}
	if (continuation < offset)
		return -EINVAL;
	entry->entry_va = continuation - offset;
	entry->continuation_va = continuation;
	return 0;
}

int arm_svm_fork_prepare_child(struct task_struct *child,
			       const struct kernel_clone_args *args)
{
	struct arm_svm_sigaction_plan *actions = NULL;
	struct arm_svm_child_plan *joint = NULL;
	struct arm_svm_fork_entry entry;
	const struct arm_svm_fork_entry *entry_ptr = &entry;
	struct svm_fork_entry declared;
	struct mm_struct *mm;
	unsigned long continuation, pa, syscall_nr;
	int ret;

	if (!child || !args)
		return -EINVAL;
	mm = child->mm;
	if (args->fn || !mm || !mm->svm_abi_era)
		return 0;
	if (args->flags & CLONE_VM)
		return arm_svm_clone_prepare_tls(child, args);
	ret = arm_svm_fork_precheck(child, args);
	if (ret)
		return ret;
	if (mm->svm_runtime_ready || !mm->svm_pagetable)
		return -EINVAL;
	/* Allocate every plan before taking child mapping/backing locks. */
	ret = arm_svm_child_plan_alloc(&joint);
	if (ret)
		return ret;
	ret = arm_svm_sigaction_plan_alloc(&actions);
	if (ret)
		goto free_plans;
	mmap_write_lock(mm);
	down_read(&nommu_region_sem);
	/* Resolve the return site before checking inherited-stack entry records. */
	ret = svm_resolve_source_span(mm, task_pt_regs(child)->ARM_pc, 2,
				      VM_EXEC, false, &continuation, &pa);
	if (ret)
		goto discard;
	if (args->stack) {
		/* A fresh stack has no inherited entry frames to rewrite. */
		syscall_nr = task_pt_regs(child)->ARM_r7;
		ret = syscall_nr == __NR_clone || syscall_nr == __NR_clone3 ?
			0 : -EOPNOTSUPP;
		entry_ptr = NULL;
	} else {
		ret = svm_registry_fork_entry(mm, continuation, &declared);
		if (ret == -ENOENT) {
			syscall_nr = task_pt_regs(child)->ARM_r7;
			ret = arm_svm_fork_legacy_entry(syscall_nr, continuation,
						&entry);
		} else if (!ret) {
			entry.entry_va = declared.entry_va;
			entry.continuation_va = declared.continuation_va;
			entry.kind = declared.kind;
		}
	}
	if (ret)
		goto discard;
	ret = arm_svm_fork_stage_child_locked(child, args, entry_ptr, joint);
	if (ret)
		goto discard;
	ret = arm_svm_fork_stage_sigactions_locked(child, args, joint, actions);
	if (ret)
		goto discard;

	/* No fallible work remains; a fresh child inherits no MPU candidate cache. */
	memset(&task_thread_info(child)->svm_mpu_cache, 0,
	       sizeof(task_thread_info(child)->svm_mpu_cache));
	/* Signal transport commits first: joint commit publishes the anchor LAST. */
	arm_svm_fork_commit_sigactions_locked(child, actions);
	arm_svm_fork_commit_child_locked(child, joint);
	/* Backend fork and runtime readiness deliberately remain disabled. */
	goto unlock;
discard:
	arm_svm_child_plan_discard(joint);
unlock:
	up_read(&nommu_region_sem);
	mmap_write_unlock(mm);
free_plans:
	arm_svm_sigaction_plan_free(actions);
	arm_svm_child_plan_free(joint);
	return ret;
}
