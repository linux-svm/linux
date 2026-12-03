// SPDX-License-Identifier: GPL-2.0
/* DT-gated, wrap-extended DWT cycle counter for SVM instrumentation. */

#include <linux/errno.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/of.h>
#include <linux/prctl.h>
#include <linux/spinlock.h>
#include <linux/svm.h>
#include <linux/timer.h>

#define SVM_DEMCR_ADDR		0xe000edfc
#define SVM_DEMCR_TRCENA	BIT(24)
#define SVM_DWT_CTRL_ADDR	0xe0001000
#define SVM_DWT_CTRL_NOCYCCNT	BIT(25)
#define SVM_DWT_CTRL_CYCCNTENA	BIT(0)
#define SVM_DWT_CYCCNT_ADDR	0xe0001004

/*
 * CYCCNT wraps in 4.295 s at 1 GHz.  Even with P-149's observed 20% wall
 * clock error, 4.295 * 0.8 = 3.44 s, so a 3 s timestamp gap remains below
 * one wrap.  A larger gap makes the number of wraps unknowable.
 */
#define SVM_CYCLES_MAX_GAP_NS	3000000000ULL

static DEFINE_RAW_SPINLOCK(svm_cycles_lock);
static struct timer_list svm_cycles_timer;
static u64 svm_cycles_extended;
static u32 svm_cycles_last;
static u64 svm_cycles_last_sample_ns;
static bool svm_cycles_present;
static bool svm_cycles_wrap_uncertain_flag;

static u32 svm_cycles_mmio_read(unsigned long address)
{
	return readl_relaxed((void __iomem *)address);
}

static void svm_cycles_mmio_write(u32 value, unsigned long address)
{
	writel_relaxed(value, (void __iomem *)address);
}

static u64 svm_cycles_sample_locked(void)
{
	u64 sample_ns = ktime_get_ns();
	u32 now = svm_cycles_mmio_read(SVM_DWT_CYCCNT_ADDR);

	if (sample_ns - svm_cycles_last_sample_ns > SVM_CYCLES_MAX_GAP_NS)
		svm_cycles_wrap_uncertain_flag = true;
	if (now < svm_cycles_last)
		svm_cycles_extended += 1ULL << 32;
	svm_cycles_extended = (svm_cycles_extended & ~0xffffffffULL) | now;
	svm_cycles_last = now;
	svm_cycles_last_sample_ns = sample_ns;
	return svm_cycles_extended;
}

static u64 svm_cycles_rebase_locked(void)
{
	u32 now = svm_cycles_mmio_read(SVM_DWT_CYCCNT_ADDR);

	svm_cycles_extended = now;
	svm_cycles_last = now;
	svm_cycles_last_sample_ns = ktime_get_ns();
	svm_cycles_wrap_uncertain_flag = false;
	return svm_cycles_extended;
}

static void svm_cycles_timer_fn(struct timer_list *unused)
{
	unsigned long flags;

	raw_spin_lock_irqsave(&svm_cycles_lock, flags);
	svm_cycles_sample_locked();
	raw_spin_unlock_irqrestore(&svm_cycles_lock, flags);
	mod_timer(&svm_cycles_timer, jiffies + HZ);
}

void svm_cycles_init(void)
{
#ifdef CONFIG_CPU_V7M
	struct device_node *cpu;
	u32 ctrl, demcr;

	cpu = of_get_cpu_node(0, NULL);
	if (!cpu)
		return;
	if (!of_property_read_bool(cpu, "svm,dwt-cyccnt")) {
		of_node_put(cpu);
		return;
	}
	of_node_put(cpu);

	ctrl = svm_cycles_mmio_read(SVM_DWT_CTRL_ADDR);
	if (ctrl & SVM_DWT_CTRL_NOCYCCNT)
		return;
	demcr = svm_cycles_mmio_read(SVM_DEMCR_ADDR);
	svm_cycles_mmio_write(demcr | SVM_DEMCR_TRCENA, SVM_DEMCR_ADDR);
	svm_cycles_mmio_write(0, SVM_DWT_CYCCNT_ADDR);
	svm_cycles_mmio_write(ctrl | SVM_DWT_CTRL_CYCCNTENA,
			      SVM_DWT_CTRL_ADDR);

	svm_cycles_last = svm_cycles_mmio_read(SVM_DWT_CYCCNT_ADDR);
	svm_cycles_extended = svm_cycles_last;
	svm_cycles_last_sample_ns = ktime_get_ns();
	svm_cycles_wrap_uncertain_flag = false;
	WRITE_ONCE(svm_cycles_present, true);
	timer_setup(&svm_cycles_timer, svm_cycles_timer_fn, 0);
	mod_timer(&svm_cycles_timer, jiffies + HZ);
#endif
}

int svm_cycles_read(u64 *cycles, unsigned long action)
{
	unsigned long flags;
	int ret = 0;

	if (!READ_ONCE(svm_cycles_present))
		return -ENODEV;
	raw_spin_lock_irqsave(&svm_cycles_lock, flags);
	switch (action) {
	case PR_SVM_CYCLES_READ:
		*cycles = svm_cycles_sample_locked();
		if (svm_cycles_wrap_uncertain_flag)
			ret = -EOVERFLOW;
		break;
	case PR_SVM_CYCLES_REBASE:
		*cycles = svm_cycles_rebase_locked();
		break;
#ifdef CONFIG_SVM_DEBUG_SELFTEST
	case PR_SVM_CYCLES_SELFTEST_GAP:
		/* The next real sample deterministically crosses the gap limit. */
		svm_cycles_last_sample_ns = ktime_get_ns() - 4000000000ULL;
		*cycles = svm_cycles_extended;
		break;
#endif
	default:
		ret = -EINVAL;
		break;
	}
	raw_spin_unlock_irqrestore(&svm_cycles_lock, flags);
	return ret;
}

const char *svm_cycles_source(void)
{
	return READ_ONCE(svm_cycles_present) ? "dwt" : "absent";
}

bool svm_cycles_wrap_uncertain(void)
{
	return READ_ONCE(svm_cycles_wrap_uncertain_flag);
}
