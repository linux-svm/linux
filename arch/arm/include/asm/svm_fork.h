/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __ASM_ARM_SVM_FORK_H
#define __ASM_ARM_SVM_FORK_H

#include <linux/types.h>

struct kernel_clone_args;
struct pt_regs;
struct mm_struct;
struct task_struct;
struct arm_svm_fork_plan;
struct arm_svm_child_plan;
struct arm_svm_sigaction_plan;

#define ARM_SVM_FORK_MAX_RECORDS 1024U
/* Existing libc ABI: kernel stamps cannot match inherited libc bindings. */
#define ARM_SVM_ANCHOR_STAMP_KERNEL 0x80000000U
#define ARM_SVM_FORK_ENTRY_CONTINUATION_OFFSET 0x1c
#define ARM_SVM_CLONE5_ENTRY_CONTINUATION_OFFSET 0x1e

enum arm_svm_fork_entry_kind {
	ARM_SVM_FORK_ENTRY_FORK = 1,
	ARM_SVM_FORK_ENTRY_CLONE5,
};

/*
 * Internal declaration, not a userspace ABI or an entry-discovery mechanism.
 * The registry must establish the owning module's identity and canonical code
 * addresses before supplying this descriptor. Instruction
 * validation detects layout drift; it does not establish that provenance.
 */
struct arm_svm_fork_entry {
	unsigned long entry_va;
	unsigned long continuation_va;
	enum arm_svm_fork_entry_kind kind;
};

#ifdef CONFIG_ARM_SVM_TABLE
/* Parent mmap write and region read locks; no parent mappings are changed. */
int arm_svm_fork_eager_stack_locked(struct mm_struct *mm,
				    const struct pt_regs *regs,
				    unsigned long *vma_start);
/* Called by copy_process before copy_mm, without mapping or signal locks. */
int arm_svm_fork_pre_mm(const struct task_struct *parent,
			const struct kernel_clone_args *args);
/* All fallible child staging precedes any TLS/frame/action/anchor commit. */
int arm_svm_fork_prepare_child(struct task_struct *child,
			       const struct kernel_clone_args *args);
/* Pure byte-layout check; canonical ownership must already be established. */
int arm_svm_validate_fork_entry(unsigned int kind, unsigned long va,
				const void *bytes, size_t size,
				 unsigned long *continuation);
/* Focused TLS/TID primitive; copy_thread uses the joint coordinator below. */
int arm_svm_fork_prepare_tls_tid(struct task_struct *child,
				 const struct kernel_clone_args *args);
/* Allocate before locking. No stage/commit allocation or runtime publication. */
int arm_svm_fork_plan_alloc(struct arm_svm_fork_plan **out);
void arm_svm_fork_plan_free(struct arm_svm_fork_plan *plan);
/*
 * Unborn child only; hold its mmap write lock and nommu_region_sem continuously
 * from stage through commit. A failed stage invalidates the plan and writes
 * neither child bytes nor registers. Commit of an invalid plan is a no-op.
 * The caller must not change the child's mappings or bytes between the calls.
 */
int arm_svm_fork_stage_frames_locked(struct task_struct *child,
				     const struct kernel_clone_args *args,
				     const struct arm_svm_fork_entry *entry,
				     struct arm_svm_fork_plan *plan);
void arm_svm_fork_commit_frames_locked(struct task_struct *child,
				       struct arm_svm_fork_plan *plan);
/* Reject canonical/physical overlap with protected frame and code spans. */
int arm_svm_fork_check_frame_span_locked(struct task_struct *child,
					 struct arm_svm_fork_plan *plan,
					 unsigned long va, unsigned long pa,
					 unsigned long size);
int arm_svm_child_plan_alloc(struct arm_svm_child_plan **out);
void arm_svm_child_plan_free(struct arm_svm_child_plan *plan);
/* Cancel cached writes without changing child state; later commit is a no-op. */
void arm_svm_child_plan_discard(struct arm_svm_child_plan *plan);
/*
 * Same unborn-child and continuous-lock contract as frame staging above.
 * Stage TCB/TID, frames and the bounded anchor before committing any of them.
 * These helpers do not activate private-mm fork or publish runtime readiness.
 */
int arm_svm_fork_stage_child_locked(struct task_struct *child,
				    const struct kernel_clone_args *args,
				    const struct arm_svm_fork_entry *entry,
				    struct arm_svm_child_plan *plan);
void arm_svm_fork_commit_child_locked(struct task_struct *child,
				      struct arm_svm_child_plan *plan);
/* Read/read code aliases are allowed; data and future scratch are protected. */
int arm_svm_fork_check_frame_data_span_locked(struct task_struct *child,
					      struct arm_svm_fork_plan *plan,
					      unsigned long va, unsigned long pa,
					      unsigned long size);
/* An empty read validates only the joint transaction and lock state. */
int arm_svm_fork_check_child_read_span_locked(struct task_struct *child,
					      struct arm_svm_child_plan *plan,
					      unsigned long va, unsigned long pa,
					      unsigned long size);
int arm_svm_sigaction_plan_alloc(struct arm_svm_sigaction_plan **out);
void arm_svm_sigaction_plan_free(struct arm_svm_sigaction_plan *plan);
/*
 * Unborn child with a private sighand and FDPIC descriptors only. Hold the
 * joint plan's locks continuously through both staging operations and commits.
 * Descriptor payloads must already be current child PAs after typed repair;
 * this plan only changes kernel action pointers, never descriptor bytes.
 * Canonical handlers retain their coordinate; direct restorers use child PAs.
 * A failed stage invalidates this plan; callers must explicitly discard the
 * joint plan with arm_svm_child_plan_discard() too. The copy_thread coordinator
 * consumes this plan; signal-frame repair and runtime publication stay separate.
 */
int arm_svm_fork_stage_sigactions_locked(struct task_struct *child,
					 const struct kernel_clone_args *args,
					 struct arm_svm_child_plan *joint,
					 struct arm_svm_sigaction_plan *plan);
void arm_svm_fork_commit_sigactions_locked(struct task_struct *child,
					   struct arm_svm_sigaction_plan *plan);
#else
static inline int
arm_svm_fork_prepare_child(struct task_struct *child,
			   const struct kernel_clone_args *args)
{
	return 0;
}

static inline int
arm_svm_fork_prepare_tls_tid(struct task_struct *child,
			     const struct kernel_clone_args *args)
{
	return 0;
}
#endif

#endif /* __ASM_ARM_SVM_FORK_H */
