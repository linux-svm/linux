// SPDX-License-Identifier: GPL-2.0-only
/* Stage inherited FDPIC signal action transport, without activating fork. */
#include <linux/errno.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/personality.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/svm_mmap.h>
#include <asm/opcodes.h>
#include <asm/svm_fork.h>

struct arm_svm_sigaction_plan {
	struct task_struct *child;
	struct sighand_struct *sighand;
	bool staged;
	struct k_sigaction actions[_NSIG];
};

int arm_svm_sigaction_plan_alloc(struct arm_svm_sigaction_plan **out)
{
	if (!out)
		return -EINVAL;
	*out = kzalloc_obj(struct arm_svm_sigaction_plan);
	return *out ? 0 : -ENOMEM;
}

void arm_svm_sigaction_plan_free(struct arm_svm_sigaction_plan *plan)
{
	kfree(plan);
}

static int arm_svm_sigaction_code(struct task_struct *child,
				  struct arm_svm_child_plan *joint,
				  unsigned long value)
{
	unsigned long va, pa, size = 2;
	u16 first;
	int ret;

	/* ARM_SVM_TABLE currently selects the Thumb-only M-profile backend. */
	if (!(value & 1))
		return -EOPNOTSUPP;
	ret = svm_resolve_source_span(child->mm, value & ~1UL, size, VM_EXEC,
				      false, &va, &pa);
	if (ret)
		return ret;
	memcpy(&first, (void *)pa, sizeof(first));
	if (__mem_to_opcode_thumb16(first) >= 0xe800) {
		size = 4;
		ret = svm_resolve_source_span(child->mm, value & ~1UL, size,
					      VM_EXEC, false, &va, &pa);
		if (ret)
			return ret;
	}
	/* Descriptor payload repair belongs to the declared PA-slot transaction. */
	if ((pa | 1) != value)
		return -EOPNOTSUPP;
	return arm_svm_fork_check_child_read_span_locked(child, joint, va, pa, size);
}

static int arm_svm_sigaction_descriptor(struct task_struct *child,
					struct arm_svm_child_plan *joint,
					unsigned long source, bool direct,
					unsigned long *destination)
{
	unsigned long words[2], va, pa, got_va, got_pa;
	int ret;

	if (!IS_ALIGNED(source, sizeof(*words)))
		return -EFAULT;
	/* Descriptors may be read-only: this plan never mutates user bytes. */
	ret = svm_resolve_source_span(child->mm, source, sizeof(words), VM_READ,
				      false, &va, &pa);
	if (ret)
		return ret;
	ret = arm_svm_fork_check_child_read_span_locked(child, joint, va, pa,
							sizeof(words));
	if (ret)
		return ret;
	memcpy(words, (void *)pa, sizeof(words));
	ret = arm_svm_sigaction_code(child, joint, words[0]);
	if (ret)
		return ret;
	if (words[1]) {
		ret = svm_resolve_source_span(child->mm, words[1], sizeof(*words),
					      VM_READ, false, &got_va, &got_pa);
		if (ret)
			return ret;
		if (got_pa != words[1])
			return -EOPNOTSUPP;
		ret = arm_svm_fork_check_child_read_span_locked(child, joint,
								got_va, got_pa, sizeof(*words));
		if (ret)
			return ret;
	}
	/* Preserve canonical get_user transport; the restorer bounce needs a PA. */
	*destination = !direct && source == va ? va : pa;
	return 0;
}

int arm_svm_fork_stage_sigactions_locked(struct task_struct *child,
					 const struct kernel_clone_args *args,
					 struct arm_svm_child_plan *joint,
					 struct arm_svm_sigaction_plan *plan)
{
	struct mm_struct *mm = child->mm;
	unsigned long destination;
	unsigned int i;
	int ret;

	if (!plan)
		return -EINVAL;
	plan->staged = false;
	if (!mm || !mm->svm_pagetable || mm->svm_abi_era != 2 ||
	    mm->svm_runtime_ready || !args || !joint || !child->sighand)
		return -EINVAL;
	mmap_assert_write_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	if (args->fn || (args->flags & (CLONE_VM | CLONE_SIGHAND)) ||
	    refcount_read(&child->sighand->count) != 1 ||
	    !IS_ENABLED(CONFIG_BINFMT_ELF_FDPIC) ||
	    !(child->personality & FDPIC_FUNCPTRS))
		return -EOPNOTSUPP;
	ret = arm_svm_fork_check_child_read_span_locked(child, joint, 0, 0, 0);
	if (ret)
		return ret;
	/* The child is unborn and the sighand is private, with no concurrent reader. */
	memcpy(plan->actions, child->sighand->action, sizeof(plan->actions));
	for (i = 0; i < ARRAY_SIZE(plan->actions); i++) {
		struct sigaction *action = &plan->actions[i].sa;

		if (action->sa_handler == SIG_DFL || action->sa_handler == SIG_IGN)
			continue;
		ret = arm_svm_sigaction_descriptor(child, joint,
						   (unsigned long)action->sa_handler,
						   false, &destination);
		if (ret)
			return ret;
		action->sa_handler = (__sighandler_t)destination;
		if (!(action->sa_flags & SA_RESTORER))
			continue;
		ret = arm_svm_sigaction_descriptor(child, joint,
						   (unsigned long)action->sa_restorer,
						   true, &destination);
		if (ret)
			return ret;
		action->sa_restorer = (__sigrestore_t)destination;
	}
	plan->child = child;
	plan->sighand = child->sighand;
	plan->staged = true;
	return 0;
}

void arm_svm_fork_commit_sigactions_locked(struct task_struct *child,
					   struct arm_svm_sigaction_plan *plan)
{
	if (!plan || !plan->staged || plan->child != child ||
	    plan->sighand != child->sighand)
		return;
	mmap_assert_write_locked(child->mm);
	lockdep_assert_held(&nommu_region_sem);
	memcpy(child->sighand->action, plan->actions, sizeof(plan->actions));
	plan->staged = false;
}
