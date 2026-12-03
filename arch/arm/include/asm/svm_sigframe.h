/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __ASM_ARM_SVM_SIGFRAME_H
#define __ASM_ARM_SVM_SIGFRAME_H

#include <linux/types.h>

struct kernel_clone_args;
struct task_struct;
struct pt_regs;

#define ARM_SVM_SIGFRAME_MAX 16U

enum arm_svm_sigframe_kind {
	ARM_SVM_SIGFRAME_LEGACY = 1,
	ARM_SVM_SIGFRAME_RT,
};

enum arm_svm_sigframe_uncertainty {
	ARM_SVM_SIGFRAME_OVERFLOW = 1U << 0,
	ARM_SVM_SIGFRAME_REUSED = 1U << 1,
	ARM_SVM_SIGFRAME_UNKNOWN_RETURN = 1U << 2,
	ARM_SVM_SIGFRAME_NONLIFO = 1U << 3,
	ARM_SVM_SIGFRAME_FAILED_RETURN = 1U << 4,
	ARM_SVM_SIGFRAME_INHERITED = 1U << 5,
	ARM_SVM_SIGFRAME_BAD_LAYOUT = 1U << 6,
};

struct arm_svm_sigframe_record {
	/* Exact kernel placement transport; no numeric VA/PA classification. */
	unsigned long frame_source;
	size_t frame_size;
	unsigned long interrupted_sp;
	unsigned long stack_top;
	/* Raw pre-delivery task altstack values, before SS_AUTODISARM. */
	unsigned long ss_sp;
	size_t ss_size;
	unsigned int ss_flags;
	enum arm_svm_sigframe_kind kind;
	/* Era-2 normal delivery only; current proofs, never source-history tokens. */
	unsigned long frame_va;
	unsigned long tcb_va;
	unsigned long tcb_pa;
	unsigned long interrupted_got_va;
	unsigned long interrupted_got_pa;
	unsigned long handler_got_va;
	unsigned long handler_got_pa;
	unsigned long restorer_fd_va;
	unsigned long restorer_fd_pa;
	unsigned long restorer_pc;
	unsigned long restorer_pc_va;
	size_t restorer_pc_size;
	unsigned long restorer_got_va;
	unsigned long restorer_got_pa;
	bool restorer_active;
	bool got_active;
};

/* Task-owned, including retained obligations after an unnotified longjmp. */
struct arm_svm_sigframe_ledger {
	struct arm_svm_sigframe_record records[ARM_SVM_SIGFRAME_MAX];
	unsigned int count;
	unsigned int uncertain;
};

struct arm_svm_sigframe_pending {
	struct arm_svm_sigframe_record record;
	bool active;
	bool got_mode;
	bool got_prepared;
	bool got_staged;
	bool restorer_requested;
};

/* Called by get_sigframe after its actual stack-placement calculation. */
static inline void
arm_svm_sigframe_set_location(struct arm_svm_sigframe_pending *pending,
			      unsigned long frame, unsigned long stack_top)
{
	pending->record.frame_source = frame;
	pending->record.stack_top = stack_top;
}

#ifdef CONFIG_ARM_SVM_TABLE
/* Bounded era-2 normal TP/GOT handoff; other ABIs retain discovery-only flow. */
bool arm_svm_sigframe_got_mode(const struct task_struct *task);
int arm_svm_sigframe_prepare(struct task_struct *task, const struct pt_regs *regs,
			     struct arm_svm_sigframe_pending *pending);
int arm_svm_sigframe_stage_got(struct task_struct *task,
			       struct arm_svm_sigframe_pending *pending,
			       unsigned long handler_got);
int arm_svm_sigframe_stage_restorer(struct task_struct *task,
				    struct arm_svm_sigframe_pending *pending,
				    unsigned long descriptor);
int arm_svm_sigframe_complete(struct task_struct *task, const struct pt_regs *regs,
			      struct arm_svm_sigframe_pending *pending, int error);
int arm_svm_sigframe_check_return(struct task_struct *task, unsigned long frame,
				  enum arm_svm_sigframe_kind kind,
				  unsigned long *user_frame);
int arm_svm_sigframe_complete_return(struct task_struct *task,
				     const struct pt_regs *restored,
				     unsigned long frame, enum arm_svm_sigframe_kind kind);
/* Current task only; begin/finish stage metadata without touching user bytes. */
void arm_svm_sigframe_begin(struct task_struct *task, unsigned long interrupted_sp,
			    enum arm_svm_sigframe_kind kind,
			    struct arm_svm_sigframe_pending *pending);
void arm_svm_sigframe_finish(struct task_struct *task,
			     struct arm_svm_sigframe_pending *pending, int error);
void arm_svm_sigframe_return(struct task_struct *task, unsigned long frame,
			     enum arm_svm_sigframe_kind kind, int error);
/* Only exec/exit may discard a task's retained obligations. */
void arm_svm_sigframe_reset_task(struct task_struct *task);
/* Defensive refusal only; this does not establish other fork prerequisites. */
int arm_svm_sigframe_fork_precheck(const struct task_struct *parent,
				   const struct kernel_clone_args *args);
int arm_svm_sigframe_init_child(struct task_struct *child,
				const struct task_struct *parent,
				const struct kernel_clone_args *args);
#else
static inline bool arm_svm_sigframe_got_mode(const struct task_struct *task)
{
	return false;
}

static inline int
arm_svm_sigframe_prepare(struct task_struct *task, const struct pt_regs *regs,
			 struct arm_svm_sigframe_pending *pending)
{
	return 0;
}

static inline int
arm_svm_sigframe_stage_got(struct task_struct *task,
			   struct arm_svm_sigframe_pending *pending,
			   unsigned long handler_got)
{
	return 0;
}

static inline int
arm_svm_sigframe_stage_restorer(struct task_struct *task,
				struct arm_svm_sigframe_pending *pending,
				unsigned long descriptor)
{
	return 0;
}

static inline int
arm_svm_sigframe_complete(struct task_struct *task, const struct pt_regs *regs,
			  struct arm_svm_sigframe_pending *pending, int error)
{
	return error;
}

static inline int
arm_svm_sigframe_check_return(struct task_struct *task, unsigned long frame,
			      enum arm_svm_sigframe_kind kind,
			      unsigned long *user_frame)
{
	if (user_frame)
		*user_frame = frame;
	return 0;
}

static inline int
arm_svm_sigframe_complete_return(struct task_struct *task,
				 const struct pt_regs *restored,
				 unsigned long frame, enum arm_svm_sigframe_kind kind)
{
	return 0;
}

static inline void
arm_svm_sigframe_begin(struct task_struct *task, unsigned long interrupted_sp,
		       enum arm_svm_sigframe_kind kind,
		       struct arm_svm_sigframe_pending *pending)
{
	pending->got_mode = false;
}

static inline void
arm_svm_sigframe_finish(struct task_struct *task,
			struct arm_svm_sigframe_pending *pending, int error) {}

static inline void
arm_svm_sigframe_return(struct task_struct *task, unsigned long frame,
			enum arm_svm_sigframe_kind kind, int error) {}

static inline void arm_svm_sigframe_reset_task(struct task_struct *task) {}

static inline int
arm_svm_sigframe_init_child(struct task_struct *child,
			    const struct task_struct *parent,
			    const struct kernel_clone_args *args)
{
	return 0;
}
#endif
#endif /* __ASM_ARM_SVM_SIGFRAME_H */
