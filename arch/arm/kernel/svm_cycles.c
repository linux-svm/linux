// SPDX-License-Identifier: GPL-2.0
/* DT-gated DWT extension, adapted from donor cc652baa0323 svm_cycles.c. */
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/of.h>
#include <linux/spinlock.h>
#include <linux/svm_prctl.h>
#include <linux/timer.h>
#include <asm/svm_cycles.h>

/*
 * Donor bound: CYCCNT wraps in 4.295 s at <= 1 GHz. Allowing 20% timestamp
 * error leaves 3.44 s; a gap over 3 s cannot safely extend an unknown wrap.
 * Wall time detects uncertainty only: returned units are always CYCCNT ticks.
 */
#define SVM_CYCLES_MAX_GAP_NS 3000000000ULL

#if defined(CONFIG_CPU_V7M) || defined(CONFIG_ARM_SVM_TABLE_KUNIT_TEST)
struct arm_svm_cycles_state {
	u64 extended;
	u64 last_sample_ns;
	u32 last;
	bool uncertain;
};

/* Caller serializes state; supplied raw/time values also permit MMIO-free tests. */
static int arm_svm_cycles_update(struct arm_svm_cycles_state *state,
				 unsigned long action, u32 raw, u64 sample_ns,
				u64 *cycles)
{
	switch (action) {
	case PR_SVM_CYCLES_READ:
		if (sample_ns - state->last_sample_ns > SVM_CYCLES_MAX_GAP_NS)
			state->uncertain = true;
		if (raw < state->last)
			state->extended += 1ULL << 32;
		state->extended = (state->extended & ~0xffffffffULL) | raw;
		state->last = raw;
		state->last_sample_ns = sample_ns;
		*cycles = state->extended;
		return state->uncertain ? -EOVERFLOW : 0;
	case PR_SVM_CYCLES_REBASE:
		state->extended = raw;
		state->last = raw;
		state->last_sample_ns = sample_ns;
		state->uncertain = false;
		*cycles = raw;
		return 0;
#ifdef CONFIG_SVM_DEBUG_SELFTEST
	case PR_SVM_CYCLES_SELFTEST_GAP:
		state->last_sample_ns = sample_ns - 4000000000ULL;
		*cycles = state->extended;
		return 0;
#endif
	default:
		return -EINVAL;
	}
}
#endif

bool arm_svm_cycles_action_valid(unsigned long action)
{
	switch (action) {
	case PR_SVM_CYCLES_READ:
	case PR_SVM_CYCLES_REBASE:
#ifdef CONFIG_SVM_DEBUG_SELFTEST
	case PR_SVM_CYCLES_SELFTEST_GAP:
#endif
		return true;
	default:
		return false;
	}
}

#ifdef CONFIG_CPU_V7M
#define SVM_DEMCR_ADDR		0xe000edfc
#define SVM_DEMCR_TRCENA		BIT(24)
#define SVM_DWT_CTRL_ADDR	0xe0001000
#define SVM_DWT_CTRL_NOCYCCNT	BIT(25)
#define SVM_DWT_CTRL_CYCCNTENA	BIT(0)
#define SVM_DWT_CYCCNT_ADDR	0xe0001004

static DEFINE_RAW_SPINLOCK(svm_cycles_lock);
static struct timer_list svm_cycles_timer;
static struct arm_svm_cycles_state svm_cycles_state;
static bool svm_cycles_present;

static u32 svm_cycles_mmio_read(unsigned long address)
{
	return readl_relaxed((void __iomem *)address);
}

static void svm_cycles_mmio_write(u32 value, unsigned long address)
{
	writel_relaxed(value, (void __iomem *)address);
}

int arm_svm_cycles_read(u64 *cycles, unsigned long action)
{
	unsigned long flags;
	u64 sample_ns;
	u32 raw;
	int ret;

	if (!arm_svm_cycles_action_valid(action))
		return -EINVAL;
	if (!READ_ONCE(svm_cycles_present))
		return -ENODEV;
	raw_spin_lock_irqsave(&svm_cycles_lock, flags);
	sample_ns = ktime_get_ns();
	raw = svm_cycles_mmio_read(SVM_DWT_CYCCNT_ADDR);
	ret = arm_svm_cycles_update(&svm_cycles_state, action, raw, sample_ns, cycles);
	raw_spin_unlock_irqrestore(&svm_cycles_lock, flags);
	return ret;
}

static void svm_cycles_timer_fn(struct timer_list *unused)
{
	u64 cycles;

	arm_svm_cycles_read(&cycles, PR_SVM_CYCLES_READ);
	mod_timer(&svm_cycles_timer, jiffies + HZ);
}

static int __init arm_svm_cycles_init(void)
{
	struct device_node *cpu;
	u32 ctrl, demcr;
	u64 cycles;

	cpu = of_get_cpu_node(0, NULL);
	if (!cpu)
		return 0;
	if (!of_property_read_bool(cpu, "svm,dwt-cyccnt")) {
		of_node_put(cpu);
		return 0;
	}
	of_node_put(cpu);
	ctrl = svm_cycles_mmio_read(SVM_DWT_CTRL_ADDR);
	if (ctrl & SVM_DWT_CTRL_NOCYCCNT)
		return 0;
	demcr = svm_cycles_mmio_read(SVM_DEMCR_ADDR);
	svm_cycles_mmio_write(demcr | SVM_DEMCR_TRCENA, SVM_DEMCR_ADDR);
	svm_cycles_mmio_write(0, SVM_DWT_CYCCNT_ADDR);
	svm_cycles_mmio_write(ctrl | SVM_DWT_CTRL_CYCCNTENA, SVM_DWT_CTRL_ADDR);
	arm_svm_cycles_update(&svm_cycles_state, PR_SVM_CYCLES_REBASE,
			      svm_cycles_mmio_read(SVM_DWT_CYCCNT_ADDR), ktime_get_ns(), &cycles);
	timer_setup(&svm_cycles_timer, svm_cycles_timer_fn, 0);
	WRITE_ONCE(svm_cycles_present, true);
	mod_timer(&svm_cycles_timer, jiffies + HZ);
	return 0;
}

/* Timers and OF are ready before capability is offered to userspace. */
subsys_initcall(arm_svm_cycles_init);
#else
int arm_svm_cycles_read(u64 *cycles, unsigned long action)
{
	return arm_svm_cycles_action_valid(action) ? -ENODEV : -EINVAL;
}
#endif

#ifdef CONFIG_ARM_SVM_TABLE_KUNIT_TEST
#include <kunit/test.h>

static void arm_svm_cycles_wrap_test(struct kunit *test)
{
	struct arm_svm_cycles_state state = {};
	u64 cycles;

	KUNIT_ASSERT_EQ(test, arm_svm_cycles_update(&state, PR_SVM_CYCLES_REBASE,
						    0xfffffff0, 100, &cycles), 0);
	KUNIT_EXPECT_EQ(test, cycles, 0xfffffff0ULL);
	KUNIT_ASSERT_EQ(test, arm_svm_cycles_update(&state, PR_SVM_CYCLES_READ,
						    0x10, 200, &cycles), 0);
	KUNIT_EXPECT_EQ(test, cycles, 0x100000010ULL);
	KUNIT_ASSERT_EQ(test, arm_svm_cycles_update(&state, PR_SVM_CYCLES_READ,
						    0x20, 300, &cycles), 0);
	KUNIT_EXPECT_EQ(test, cycles, 0x100000020ULL);
	KUNIT_EXPECT_FALSE(test, state.uncertain);
}

static void arm_svm_cycles_gap_test(struct kunit *test)
{
	struct arm_svm_cycles_state state = {};
	u64 cycles, time = 100;

	KUNIT_ASSERT_EQ(test, arm_svm_cycles_update(&state, PR_SVM_CYCLES_REBASE,
						    7, time, &cycles), 0);
	time += SVM_CYCLES_MAX_GAP_NS;
	KUNIT_EXPECT_EQ(test, arm_svm_cycles_update(&state, PR_SVM_CYCLES_READ,
						    8, time, &cycles), 0);
	time += SVM_CYCLES_MAX_GAP_NS + 1;
	KUNIT_EXPECT_EQ(test, arm_svm_cycles_update(&state, PR_SVM_CYCLES_READ,
						    9, time, &cycles), -EOVERFLOW);
	KUNIT_EXPECT_EQ(test, arm_svm_cycles_update(&state, PR_SVM_CYCLES_READ,
						    10, time + 1, &cycles), -EOVERFLOW);
	KUNIT_EXPECT_TRUE(test, state.uncertain);
	KUNIT_EXPECT_EQ(test, cycles, 10ULL);
}

static void arm_svm_cycles_rebase_test(struct kunit *test)
{
	struct arm_svm_cycles_state state = {
		.extended = 0x200000004ULL, .last = 4, .uncertain = true,
	};
	struct arm_svm_cycles_state before;
	u64 cycles = 0x1122334455667788ULL;

	before = state;
	KUNIT_EXPECT_EQ(test, arm_svm_cycles_update(&state, 99, 5, 500, &cycles), -EINVAL);
	KUNIT_EXPECT_MEMEQ(test, &state, &before, sizeof(state));
	KUNIT_EXPECT_EQ(test, cycles, 0x1122334455667788ULL);
	KUNIT_ASSERT_EQ(test, arm_svm_cycles_update(&state, PR_SVM_CYCLES_REBASE,
						    30, 500, &cycles), 0);
	KUNIT_EXPECT_EQ(test, cycles, 30ULL);
	KUNIT_EXPECT_FALSE(test, state.uncertain);
	KUNIT_ASSERT_EQ(test, arm_svm_cycles_update(&state, PR_SVM_CYCLES_READ,
						    31, 501, &cycles), 0);
	KUNIT_EXPECT_EQ(test, cycles, 31ULL);
#ifdef CONFIG_SVM_DEBUG_SELFTEST
	KUNIT_ASSERT_EQ(test, arm_svm_cycles_update(&state, PR_SVM_CYCLES_SELFTEST_GAP,
						    99, 502, &cycles), 0);
	KUNIT_EXPECT_EQ(test, cycles, 31ULL);
	KUNIT_EXPECT_EQ(test, arm_svm_cycles_update(&state, PR_SVM_CYCLES_READ,
						    32, 503, &cycles), -EOVERFLOW);
	KUNIT_ASSERT_EQ(test, arm_svm_cycles_update(&state, PR_SVM_CYCLES_REBASE,
						    33, 504, &cycles), 0);
	KUNIT_EXPECT_FALSE(test, state.uncertain);
#endif
}

static struct kunit_case arm_svm_cycles_cases[] = {
	KUNIT_CASE(arm_svm_cycles_wrap_test),
	KUNIT_CASE(arm_svm_cycles_gap_test),
	KUNIT_CASE(arm_svm_cycles_rebase_test),
	{}
};

static struct kunit_suite arm_svm_cycles_suite = {
	.name = "arm_svm_cycles",
	.test_cases = arm_svm_cycles_cases,
};

kunit_test_suite(arm_svm_cycles_suite);
#endif
