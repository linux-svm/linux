// SPDX-License-Identifier: GPL-2.0
/*
 * PMSAv8 MPU: debug read-back of every table install (CONFIG_SVM_DEBUG_MPU_READBACK).
 */

#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>

#include <asm/mpu.h>

#include "pmsa-v8.h"

/*
 * Debug read-back of every install (default n).  Runs with IRQs masked and the
 * MPU still disabled.  A mismatch is repaired by rewriting the whole table, at
 * most PMSAv8_RB_REWRITES times; if it still does not verify, panic before the
 * MPU is re-enabled.  /proc/svm/mpu_readback shows the counters; writing N
 * arms N injected corruptions, "stuck" arms one that survives every rewrite.
 */
#define PMSAv8_RB_REWRITES	3

struct pmsav8_rb_bad {
	unsigned int rgn;
	u32 want_rbar, want_rlar, got_rbar, got_rlar;
};

static struct {
	unsigned long checks;		/* installs verified */
	unsigned long mismatches;	/* installs with >= 1 bad region */
	unsigned long bad_regions;	/* bad regions, summed */
	unsigned long rnr_bad;		/* final RNR != (n - 1) & ~3 */
	unsigned long inject_armed;	/* RED: one-shot corruptions still to inject */
	unsigned long injected;		/* RED: corruptions injected (both kinds) */
	unsigned long repaired;		/* mismatching installs rewritten and re-verified */
	unsigned long rewrite_retries;	/* whole-table rewrites that still failed */
	unsigned long cache_checks;	/* user-table cache hits rebuilt and compared */
	unsigned long cache_stale;	/* ... that differed from the fresh build */
	bool stuck_armed;		/* RED-terminal: next corruption survives every rewrite */
	unsigned int n_last;
	bool first_valid;
	struct {
		unsigned long check;
		unsigned int n, rgn, rnr;
		u32 want_rbar, want_rlar, got_rbar, got_rlar;
	} first;
	struct pmsav8_rb_bad fatal;	/* latched before the terminal panic */
} pmsav8_rb;

static void pmsav8_readback_latch(unsigned int n, unsigned int rgn, u32 rnr,
				  u32 want_rbar, u32 want_rlar,
				  u32 got_rbar, u32 got_rlar)
{
	if (pmsav8_rb.first_valid)
		return;
	pmsav8_rb.first_valid = true;
	pmsav8_rb.first.check = pmsav8_rb.checks;
	pmsav8_rb.first.n = n;
	pmsav8_rb.first.rgn = rgn;
	pmsav8_rb.first.rnr = rnr;
	pmsav8_rb.first.want_rbar = want_rbar;
	pmsav8_rb.first.want_rlar = want_rlar;
	pmsav8_rb.first.got_rbar = got_rbar;
	pmsav8_rb.first.got_rlar = got_rlar;
}

static unsigned int pmsav8_readback_compare(const struct pmsav8_hw_table *t,
					    unsigned int n, u32 rnr, bool latch,
					    struct pmsav8_rb_bad *bad0)
{
	unsigned int bad = 0;

	for (unsigned int i = 0; i < n; i++) {
		u32 rbar, rlar;

		prsel_write(i);
		rbar = prbar_read();
		rlar = prlar_read();
		if (rbar == t->regs[i].rbar &&
		    rlar == t->regs[i].rlar)
			continue;
		if (!bad++)
			*bad0 = (struct pmsav8_rb_bad) {
				.rgn = i,
				.want_rbar = t->regs[i].rbar,
				.want_rlar = t->regs[i].rlar,
				.got_rbar = rbar, .got_rlar = rlar,
			};
		if (latch)
			pmsav8_readback_latch(n, i, rnr,
					      t->regs[i].rbar,
					      t->regs[i].rlar, rbar, rlar);
	}
	return bad;
}

/* RED: write one region wrong, the way a wrong alias or base would. */
static void pmsav8_readback_corrupt(const struct pmsav8_hw_table *t,
				    unsigned int rgn)
{
	prsel_write(rgn);
	prbar_write(t->regs[rgn].rbar ^ BIT(5));
}

void pmsav8_readback(const struct pmsav8_hw_table *t, unsigned int n)
{
	/* RNR first: the read-back itself moves it. */
	u32 rnr = readl_relaxed(BASEADDR_V7M_SCB + PMSAv8_RNR);
	u32 want_rnr = (n - 1) & ~3U;
	unsigned int bad, inj = n > 1 ? 1 : 0;
	struct pmsav8_rb_bad bad0;
	bool stuck = false;

	pmsav8_rb.checks++;
	pmsav8_rb.n_last = n;
	if (rnr != want_rnr) {
		pmsav8_rb.rnr_bad++;
		pmsav8_readback_latch(n, ~0U, rnr, want_rnr, 0, rnr, 0);
	}

	if (pmsav8_rb.stuck_armed) {
		/* RED-terminal: re-applied after every rewrite below. */
		pmsav8_rb.stuck_armed = false;
		stuck = true;
		pmsav8_readback_corrupt(t, inj);
		pmsav8_rb.injected++;
	} else if (pmsav8_rb.inject_armed) {
		pmsav8_rb.inject_armed--;
		pmsav8_readback_corrupt(t, inj);
		pmsav8_rb.injected++;
	}

	bad = pmsav8_readback_compare(t, n, rnr, true, &bad0);
	if (!bad)
		goto out;
	pmsav8_rb.mismatches++;
	pmsav8_rb.bad_regions += bad;

	for (int attempt = 0; attempt < PMSAv8_RB_REWRITES; attempt++) {
		pmsav8_write_regions(t, n);
		if (stuck)
			pmsav8_readback_corrupt(t, inj);
		bad = pmsav8_readback_compare(t, n, rnr, false, &bad0);
		if (!bad) {
			pmsav8_rb.repaired++;
			rnr = want_rnr;		/* what the rewrite left */
			goto out;
		}
		pmsav8_rb.rewrite_retries++;
	}

	pmsav8_rb.fatal = bad0;
	panic("mpu readback: table does not verify after %d whole-table rewrites: n=%u bad_regions=%u first rgn=%u want=%08x/%08x got=%08x/%08x CTRL=%08x (MPU disabled at the panic point)",
	      PMSAv8_RB_REWRITES, n, bad, bad0.rgn, bad0.want_rbar, bad0.want_rlar,
	      bad0.got_rbar, bad0.got_rlar, pctrl_read());
out:
	/* Leave RNR as the production writer does. */
	prsel_write(rnr);
}

static int pmsav8_readback_show(struct seq_file *m, void *v)
{
	unsigned long flags;
	typeof(pmsav8_rb) s;

	local_irq_save(flags);
	s = pmsav8_rb;
	local_irq_restore(flags);

	seq_printf(m, "checks: %lu\nmismatches: %lu\nbad_regions: %lu\nrnr_bad: %lu\n"
		   "n_last: %u\ninject_armed: %lu\nstuck_armed: %d\ninjected: %lu\n"
		   "repaired: %lu\nrewrite_retries: %lu\n",
		   s.checks, s.mismatches, s.bad_regions, s.rnr_bad, s.n_last,
		   s.inject_armed, s.stuck_armed, s.injected, s.repaired,
		   s.rewrite_retries);
	if (s.first_valid)
		seq_printf(m, "first: check=%lu n=%u rgn=%d rnr=%u want=%08x/%08x got=%08x/%08x\n",
			   s.first.check, s.first.n, (int)s.first.rgn, s.first.rnr,
			   s.first.want_rbar, s.first.want_rlar,
			   s.first.got_rbar, s.first.got_rlar);
	else
		seq_puts(m, "first: none\n");
	seq_printf(m, "cache_checks: %lu\ncache_stale: %lu\n",
		   s.cache_checks, s.cache_stale);
	return 0;
}

static int pmsav8_readback_open(struct inode *inode, struct file *file)
{
	return single_open(file, pmsav8_readback_show, NULL);
}

static ssize_t pmsav8_readback_write(struct file *file, const char __user *buf,
				     size_t count, loff_t *ppos)
{
	char kbuf[16];
	unsigned long flags, v = 0;
	bool stuck;
	size_t len = min(count, sizeof(kbuf) - 1);

	if (copy_from_user(kbuf, buf, len))
		return -EFAULT;
	kbuf[len] = '\0';
	stuck = sysfs_streq(kbuf, "stuck");
	if (!stuck) {
		int ret = kstrtoul(strim(kbuf), 0, &v);

		if (ret)
			return ret;
	}
	local_irq_save(flags);
	if (stuck)
		pmsav8_rb.stuck_armed = true;
	else
		pmsav8_rb.inject_armed = v;
	local_irq_restore(flags);
	return count;
}

static const struct proc_ops pmsav8_readback_proc_ops = {
	.proc_open    = pmsav8_readback_open,
	.proc_read    = seq_read,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
	.proc_write   = pmsav8_readback_write,
};

/* After svm_proc_init() (late_initcall) has created /proc/svm. */
static int __init pmsav8_readback_proc_init(void)
{
	if (!proc_create("svm/mpu_readback", 0644, NULL, &pmsav8_readback_proc_ops))
		return -ENOMEM;
	return 0;
}
late_initcall_sync(pmsav8_readback_proc_init);

/* The cached user table was compared with a fresh build: count it. */
void pmsav8_readback_note_cache(bool stale)
{
	pmsav8_rb.cache_checks++;
	if (stale)
		pmsav8_rb.cache_stale++;
}
