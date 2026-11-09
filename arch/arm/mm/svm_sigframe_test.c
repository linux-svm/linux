// SPDX-License-Identifier: GPL-2.0-only
/* Task-owned signal event lifetime and conservative fork refusal. */
#include <kunit/test.h>
#include <linux/errno.h>
#include <linux/mm.h>
#include <linux/sched/signal.h>
#include <linux/string.h>
#include <linux/svm_mmap.h>
#include <asm/svm_sigframe.h>

static struct task_struct *arm_svm_sigframe_test_task(struct kunit *test)
{
	struct task_struct *task = kunit_kzalloc(test, sizeof(*task), GFP_KERNEL);
	struct mm_struct *mm = kunit_kzalloc(test, sizeof(*mm), GFP_KERNEL);

	if (!task || !mm)
		return NULL;
	task->mm = mm;
	mm->svm_abi_era = 2;
	return task;
}

static void arm_svm_sigframe_deliver(struct task_struct *task, unsigned long frame,
				     enum arm_svm_sigframe_kind kind)
{
	struct arm_svm_sigframe_pending pending;

	arm_svm_sigframe_begin(task, frame + 4096, kind, &pending);
	arm_svm_sigframe_set_location(&pending, frame, frame + 2048);
	arm_svm_sigframe_finish(task, &pending, 0);
}

static int arm_svm_sigframe_private_fork(struct task_struct *task)
{
	struct kernel_clone_args args = {};

	return arm_svm_sigframe_fork_precheck(task, &args);
}

static void arm_svm_sigframe_pair_test(struct kunit *test)
{
	struct task_struct *task = arm_svm_sigframe_test_task(test);
	struct arm_svm_sigframe_ledger *ledger;
	unsigned int kind;

	KUNIT_ASSERT_NOT_NULL(test, task);
	ledger = &task->thread.svm_sigframes;
	for (kind = ARM_SVM_SIGFRAME_LEGACY; kind <= ARM_SVM_SIGFRAME_RT; kind++) {
		KUNIT_EXPECT_EQ(test, arm_svm_sigframe_private_fork(task), 0);
		arm_svm_sigframe_deliver(task, 0x10000, kind);
		KUNIT_ASSERT_EQ(test, ledger->count, 1U);
		KUNIT_EXPECT_EQ(test, ledger->records[0].frame_source, 0x10000UL);
		KUNIT_EXPECT_EQ(test, ledger->records[0].kind, kind);
		KUNIT_EXPECT_GT(test, ledger->records[0].frame_size, (size_t)0);
		KUNIT_EXPECT_EQ(test, arm_svm_sigframe_private_fork(task), -EOPNOTSUPP);
		arm_svm_sigframe_return(task, 0x10000, kind, 0);
		KUNIT_EXPECT_EQ(test, ledger->count, 0U);
		KUNIT_EXPECT_EQ(test, ledger->uncertain, 0U);
		KUNIT_EXPECT_EQ(test, arm_svm_sigframe_private_fork(task), 0);
	}
	/* Native ARM signal events must not create SVM lifetime obligations. */
	task->mm->svm_abi_era = 0;
	arm_svm_sigframe_deliver(task, 0x10000, ARM_SVM_SIGFRAME_RT);
	arm_svm_sigframe_return(task, 0x20000, ARM_SVM_SIGFRAME_RT, -EFAULT);
	KUNIT_EXPECT_EQ(test, ledger->count, 0U);
	KUNIT_EXPECT_EQ(test, ledger->uncertain, 0U);
	KUNIT_EXPECT_FALSE(test, task->mm->svm_runtime_ready);
	KUNIT_EXPECT_FALSE(test, svm_fork_enabled(task->mm));
}

static void arm_svm_sigframe_setup_failure_test(struct kunit *test)
{
	struct task_struct *task = arm_svm_sigframe_test_task(test);
	struct arm_svm_sigframe_pending pending;
	struct arm_svm_sigframe_ledger *before;
	unsigned int scenario;

	KUNIT_ASSERT_NOT_NULL(test, task);
	arm_svm_sigframe_deliver(task, 0x10000, ARM_SVM_SIGFRAME_RT);
	before = kunit_kmalloc(test, sizeof(*before), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, before);
	memcpy(before, &task->thread.svm_sigframes, sizeof(*before));
	for (scenario = 0; scenario < 3; scenario++) {
		arm_svm_sigframe_begin(task, 0x8000, ARM_SVM_SIGFRAME_RT, &pending);
		if (scenario)
			arm_svm_sigframe_set_location(&pending, 0x7000, 0x8000);
		/* No frame selected, failed stores, or final invalid user registers. */
		arm_svm_sigframe_finish(task, &pending, scenario == 2 ? 1 : -EFAULT);
		KUNIT_EXPECT_EQ(test, memcmp(before, &task->thread.svm_sigframes,
					     sizeof(*before)), 0);
		KUNIT_EXPECT_PTR_EQ(test, memchr_inv(&pending, 0, sizeof(pending)), NULL);
	}
}

static void arm_svm_sigframe_altstack_nesting_test(struct kunit *test)
{
	struct task_struct *task = arm_svm_sigframe_test_task(test);
	struct arm_svm_sigframe_pending pending;
	struct arm_svm_sigframe_ledger *ledger;

	KUNIT_ASSERT_NOT_NULL(test, task);
	ledger = &task->thread.svm_sigframes;
	task->sas_ss_sp = 0xc0200000;
	task->sas_ss_size = 0x10000;
	task->sas_ss_flags = SS_AUTODISARM;
	arm_svm_sigframe_begin(task, 0x70010000, ARM_SVM_SIGFRAME_RT, &pending);
	/* Raw public ss_sp is canonical; actual placement is a checked PA. */
	arm_svm_sigframe_set_location(&pending, 0x7100e000, 0x71010000);
	arm_svm_sigframe_finish(task, &pending, 0);
	sas_ss_reset(task); /* signal_setup_done's successful autodisarm step. */
	arm_svm_sigframe_begin(task, 0x7100d000, ARM_SVM_SIGFRAME_LEGACY, &pending);
	arm_svm_sigframe_set_location(&pending, 0x7100b000, 0x7100d000);
	arm_svm_sigframe_finish(task, &pending, 0);
	KUNIT_ASSERT_EQ(test, ledger->count, 2U);
	KUNIT_EXPECT_EQ(test, ledger->records[0].ss_sp, 0xc0200000UL);
	KUNIT_EXPECT_EQ(test, ledger->records[0].ss_flags, (unsigned int)SS_AUTODISARM);
	KUNIT_EXPECT_EQ(test, ledger->records[0].stack_top, 0x71010000UL);
	KUNIT_EXPECT_EQ(test, ledger->records[0].interrupted_sp, 0x70010000UL);
	KUNIT_EXPECT_EQ(test, ledger->records[1].ss_flags, (unsigned int)SS_DISABLE);
	KUNIT_EXPECT_EQ(test, ledger->records[1].ss_sp, 0UL);
	arm_svm_sigframe_return(task, 0x7100b000, ARM_SVM_SIGFRAME_LEGACY, 0);
	KUNIT_EXPECT_EQ(test, ledger->count, 1U);
	KUNIT_EXPECT_EQ(test, ledger->records[0].ss_sp, 0xc0200000UL);
	arm_svm_sigframe_return(task, 0x7100e000, ARM_SVM_SIGFRAME_RT, 0);
	KUNIT_EXPECT_EQ(test, arm_svm_sigframe_private_fork(task), 0);
	/* The ledger does not replace restore_altstack or rewrite public state. */
	KUNIT_EXPECT_EQ(test, task->sas_ss_flags, (unsigned int)SS_DISABLE);
}

static void arm_svm_sigframe_longjmp_retained_test(struct kunit *test)
{
	struct task_struct *task = arm_svm_sigframe_test_task(test);
	struct arm_svm_sigframe_ledger *ledger;

	KUNIT_ASSERT_NOT_NULL(test, task);
	ledger = &task->thread.svm_sigframes;
	arm_svm_sigframe_deliver(task, 0x10000, ARM_SVM_SIGFRAME_RT);
	/* No return notification accompanies longjmp to a higher stack address. */
	arm_svm_sigframe_deliver(task, 0x40000, ARM_SVM_SIGFRAME_RT);
	KUNIT_ASSERT_EQ(test, ledger->count, 2U);
	KUNIT_EXPECT_EQ(test, ledger->records[0].frame_source, 0x10000UL);
	arm_svm_sigframe_return(task, 0x40000, ARM_SVM_SIGFRAME_RT, 0);
	KUNIT_EXPECT_EQ(test, ledger->count, 1U);
	KUNIT_EXPECT_EQ(test, arm_svm_sigframe_private_fork(task), -EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, ledger->uncertain, 0U);
}

static void arm_svm_sigframe_return_uncertainty_test(struct kunit *test)
{
	struct task_struct *task = arm_svm_sigframe_test_task(test);
	static const unsigned int expected[] = {
		ARM_SVM_SIGFRAME_UNKNOWN_RETURN, ARM_SVM_SIGFRAME_UNKNOWN_RETURN,
		ARM_SVM_SIGFRAME_FAILED_RETURN, ARM_SVM_SIGFRAME_NONLIFO,
	};
	struct arm_svm_sigframe_ledger *ledger;
	unsigned int scenario;

	KUNIT_ASSERT_NOT_NULL(test, task);
	ledger = &task->thread.svm_sigframes;
	for (scenario = 0; scenario < ARRAY_SIZE(expected); scenario++) {
		arm_svm_sigframe_reset_task(task); /* Start a new simulated exec epoch. */
		arm_svm_sigframe_deliver(task, 0x10000, ARM_SVM_SIGFRAME_LEGACY);
		arm_svm_sigframe_deliver(task, 0x20000, ARM_SVM_SIGFRAME_RT);
		switch (scenario) {
		case 0:
			arm_svm_sigframe_return(task, 0x30000, ARM_SVM_SIGFRAME_RT, 0);
			break;
		case 1:
			arm_svm_sigframe_return(task, 0x20000, ARM_SVM_SIGFRAME_LEGACY, 0);
			break;
		case 2:
			arm_svm_sigframe_return(task, 0x20000, ARM_SVM_SIGFRAME_RT, -EFAULT);
			break;
		case 3:
			arm_svm_sigframe_return(task, 0x10000, ARM_SVM_SIGFRAME_LEGACY, 0);
			break;
		}
		KUNIT_EXPECT_EQ(test, ledger->uncertain, expected[scenario]);
		KUNIT_EXPECT_EQ(test, ledger->count, scenario == 3 ? 1U : 2U);
		arm_svm_sigframe_return(task, 0x20000, ARM_SVM_SIGFRAME_RT, 0);
		if (scenario != 3)
			arm_svm_sigframe_return(task, 0x10000, ARM_SVM_SIGFRAME_LEGACY, 0);
		KUNIT_EXPECT_EQ(test, ledger->count, 0U);
		KUNIT_EXPECT_EQ(test, arm_svm_sigframe_private_fork(task), -EOPNOTSUPP);
	}
}

static void arm_svm_sigframe_overflow_test(struct kunit *test)
{
	struct task_struct *task = arm_svm_sigframe_test_task(test);
	struct arm_svm_sigframe_ledger *ledger;
	unsigned int i;

	KUNIT_ASSERT_NOT_NULL(test, task);
	ledger = &task->thread.svm_sigframes;
	for (i = 0; i <= ARM_SVM_SIGFRAME_MAX; i++)
		arm_svm_sigframe_deliver(task, 0x10000 + i * 0x10000, ARM_SVM_SIGFRAME_RT);
	KUNIT_EXPECT_EQ(test, ledger->count, ARM_SVM_SIGFRAME_MAX);
	KUNIT_EXPECT_TRUE(test, ledger->uncertain & ARM_SVM_SIGFRAME_OVERFLOW);
	KUNIT_EXPECT_EQ(test, arm_svm_sigframe_private_fork(task), -EOVERFLOW);
	for (i = ARM_SVM_SIGFRAME_MAX; i > 0; i--)
		arm_svm_sigframe_return(task, 0x10000 + (i - 1) * 0x10000,
					ARM_SVM_SIGFRAME_RT, 0);
	KUNIT_EXPECT_EQ(test, ledger->count, 0U);
	KUNIT_EXPECT_EQ(test, arm_svm_sigframe_private_fork(task), -EOVERFLOW);
	arm_svm_sigframe_reset_task(task);
	KUNIT_EXPECT_EQ(test, arm_svm_sigframe_private_fork(task), 0);
}

static void arm_svm_sigframe_reused_storage_test(struct kunit *test)
{
	struct task_struct *task = arm_svm_sigframe_test_task(test);
	struct arm_svm_sigframe_ledger *ledger;
	unsigned long offset;

	KUNIT_ASSERT_NOT_NULL(test, task);
	ledger = &task->thread.svm_sigframes;
	for (offset = 0; offset <= 8; offset += 8) {
		arm_svm_sigframe_reset_task(task);
		arm_svm_sigframe_deliver(task, 0x10000, ARM_SVM_SIGFRAME_RT);
		arm_svm_sigframe_deliver(task, 0x10000 + offset, ARM_SVM_SIGFRAME_RT);
		KUNIT_EXPECT_EQ(test, ledger->count, 2U);
		KUNIT_EXPECT_TRUE(test, ledger->uncertain & ARM_SVM_SIGFRAME_REUSED);
		arm_svm_sigframe_return(task, 0x10000 + offset, ARM_SVM_SIGFRAME_RT, 0);
		arm_svm_sigframe_return(task, 0x10000, ARM_SVM_SIGFRAME_RT, 0);
		KUNIT_EXPECT_EQ(test, ledger->count, 0U);
		KUNIT_EXPECT_EQ(test, arm_svm_sigframe_private_fork(task), -EOPNOTSUPP);
	}
}

static int arm_svm_sigframe_kernel_fn(void *arg)
{
	return 0;
}

static void arm_svm_sigframe_task_lifetime_test(struct kunit *test)
{
	struct task_struct *parent = arm_svm_sigframe_test_task(test);
	struct task_struct *child = arm_svm_sigframe_test_task(test);
	struct kernel_clone_args args = { .flags = CLONE_VM };
	struct arm_svm_sigframe_ledger *before;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	child->mm = parent->mm;
	arm_svm_sigframe_deliver(parent, 0x10000, ARM_SVM_SIGFRAME_RT);
	before = kunit_kmalloc(test, sizeof(*before), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, before);
	memcpy(before, &parent->thread.svm_sigframes, sizeof(*before));
	KUNIT_EXPECT_EQ(test, arm_svm_sigframe_init_child(child, parent, &args), 0);
	KUNIT_EXPECT_EQ(test, child->thread.svm_sigframes.count, 0U);
	KUNIT_EXPECT_TRUE(test,
			  child->thread.svm_sigframes.uncertain & ARM_SVM_SIGFRAME_INHERITED);
	arm_svm_sigframe_deliver(child, 0x20000, ARM_SVM_SIGFRAME_LEGACY);
	arm_svm_sigframe_return(child, 0x20000, ARM_SVM_SIGFRAME_LEGACY, 0);
	KUNIT_EXPECT_EQ(test, memcmp(before, &parent->thread.svm_sigframes,
				     sizeof(*before)), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_sigframe_private_fork(child), -EOPNOTSUPP);
	/* A real kernel entry cannot continue the inherited userspace context. */
	args.fn = arm_svm_sigframe_kernel_fn;
	KUNIT_EXPECT_EQ(test, arm_svm_sigframe_init_child(child, parent, &args), 0);
	KUNIT_EXPECT_EQ(test, child->thread.svm_sigframes.uncertain, 0U);
	args.fn = NULL;
	args.flags = 0;
	KUNIT_EXPECT_EQ(test, arm_svm_sigframe_init_child(child, parent, &args), -EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, memcmp(before, &parent->thread.svm_sigframes,
				     sizeof(*before)), 0);
	arm_svm_sigframe_reset_task(parent); /* Successful exec / terminal exit. */
	KUNIT_EXPECT_EQ(test, arm_svm_sigframe_init_child(child, parent, &args), 0);
	KUNIT_EXPECT_EQ(test, arm_svm_sigframe_private_fork(child), 0);
	KUNIT_EXPECT_FALSE(test, child->mm->svm_runtime_ready);
	KUNIT_EXPECT_FALSE(test, svm_fork_enabled(child->mm));
}

static struct kunit_case arm_svm_sigframe_cases[] = {
	KUNIT_CASE(arm_svm_sigframe_pair_test),
	KUNIT_CASE(arm_svm_sigframe_setup_failure_test),
	KUNIT_CASE(arm_svm_sigframe_altstack_nesting_test),
	KUNIT_CASE(arm_svm_sigframe_longjmp_retained_test),
	KUNIT_CASE(arm_svm_sigframe_return_uncertainty_test),
	KUNIT_CASE(arm_svm_sigframe_overflow_test),
	KUNIT_CASE(arm_svm_sigframe_reused_storage_test),
	KUNIT_CASE(arm_svm_sigframe_task_lifetime_test),
	{}
};

static struct kunit_suite arm_svm_sigframe_suite = {
	.name = "arm_svm_sigframe",
	.test_cases = arm_svm_sigframe_cases,
};

kunit_test_suite(arm_svm_sigframe_suite);

MODULE_LICENSE("GPL");
