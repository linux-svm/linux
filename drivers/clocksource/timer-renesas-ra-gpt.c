// SPDX-License-Identifier: GPL-2.0
/*
 * Renesas RA GPT (General Purpose Timer) clockevent/clocksource driver
 *
 * Uses two GPT channels:
 *   - Channel N (first reg range): freerunning clocksource + sched_clock
 *   - Channel N+1 (second reg range): one-shot clockevent
 *
 * DTS must provide two reg ranges and one IRQ (for the clockevent channel).
 *
 * Register definitions derived from Renesas FSP R_GPT0_Type.
 */

#include <linux/clk.h>
#include <linux/clockchips.h>
#include <linux/clocksource.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/sched_clock.h>

/* GPT register offsets (per channel, 0x100 apart) */
#define GPT_GTWP	0x00	/* Write Protection */
#define GPT_GTSTR	0x04	/* Software Start */
#define GPT_GTCR	0x2C	/* Control Register */
#define GPT_GTINTAD	0x38	/* Interrupt Output Setting */
#define GPT_GTST	0x3C	/* Status Register */
#define GPT_GTCNT	0x48	/* Counter */
#define GPT_GTPR	0x64	/* Cycle Setting (period) */

/* GTWP values */
#define GTWP_UNLOCK	0xA500
#define GTWP_LOCK	0xA501

/* GTCR bits */
#define GTCR_CST	BIT(0)	/* Count Start */
#define GTCR_MD_SAW	(0 << 16)

/* GTST bits */
#define GTST_TCFPO	BIT(6)	/* Overflow flag */

struct ra_gpt {
	void __iomem *cs_base;	/* clocksource channel */
	void __iomem *ce_base;	/* clockevent channel */
	struct clock_event_device evt;
	unsigned long rate;
};

static void __iomem *ra_gpt_cs_base;

static inline void gpt_ch_write(void __iomem *base, u32 val, u32 off)
{
	writel(val, base + off);
}

static inline u32 gpt_ch_read(void __iomem *base, u32 off)
{
	return readl(base + off);
}

/* ----------------------------------------------------------------
 * Clocksource (freerunning on channel 0)
 * ---------------------------------------------------------------- */
static u64 notrace ra_gpt_read_sched_clock(void)
{
	return readl_relaxed(ra_gpt_cs_base + GPT_GTCNT);
}

static u64 ra_gpt_clocksource_read(struct clocksource *cs)
{
	return readl_relaxed(ra_gpt_cs_base + GPT_GTCNT);
}

static struct clocksource ra_gpt_cs = {
	.name	= "ra-gpt-cs",
	.rating	= 200,
	.read	= ra_gpt_clocksource_read,
	.mask	= CLOCKSOURCE_MASK(32),
	.flags	= CLOCK_SOURCE_IS_CONTINUOUS,
};

/*
 * Start/stop a GPT channel via GTCR.CST.  The shared GTSTR/GTSTP/GTCLR
 * registers only act when the matching GTSSR/GTPSR/GTCSR source-enable bit
 * is set, and GTCSR.CCLR does not exist on GPT320-323 (UM 23.2.3-23.2.7),
 * so the counter is cleared by writing GTCNT while the channel is stopped.
 *
 * GTINTAD has no interrupt-enable bits on this GPT (bits 7:0 are reserved,
 * UM 23.2.15): the overflow request is always generated and reaches the CPU
 * only through the ICU event link, so stopping the counter is what silences
 * it.
 */
static inline void gpt_start(void __iomem *base)
{
	u32 cr = gpt_ch_read(base, GPT_GTCR);
	gpt_ch_write(base, cr | GTCR_CST, GPT_GTCR);
}

static inline void gpt_stop(void __iomem *base)
{
	u32 cr = gpt_ch_read(base, GPT_GTCR);
	gpt_ch_write(base, cr & ~GTCR_CST, GPT_GTCR);
}

/* ----------------------------------------------------------------
 * Clockevent (one-shot on channel 1)
 * ---------------------------------------------------------------- */
static int ra_gpt_set_next_event(unsigned long delta,
				 struct clock_event_device *evt)
{
	struct ra_gpt *gpt = container_of(evt, struct ra_gpt, evt);
	void __iomem *base = gpt->ce_base;

	/* Unlock write protection */
	gpt_ch_write(base, GTWP_UNLOCK, GPT_GTWP);

	/* Stop timer */
	gpt_stop(base);

	/* Configure */
	gpt_ch_write(base, 0, GPT_GTCNT);
	gpt_ch_write(base, delta - 1, GPT_GTPR);
	gpt_ch_write(base, 0, GPT_GTST);

	/* Start timer via GTCR.CST */
	gpt_start(base);

	gpt_ch_write(base, GTWP_LOCK, GPT_GTWP);

	/*
	 * Check if the timer already overflowed before we finished
	 * programming.  GTPR = delta-1, so GTCNT wraps to 0 on overflow
	 * and the counter value alone cannot detect the miss.  Use the
	 * TCFPO overflow flag instead.
	 */
	if (gpt_ch_read(base, GPT_GTST) & GTST_TCFPO) {
		/* Quiesce: stop, clear counter and status */
		gpt_ch_write(base, GTWP_UNLOCK, GPT_GTWP);
		gpt_stop(base);
		gpt_ch_write(base, 0, GPT_GTCNT);
		gpt_ch_write(base, 0, GPT_GTST);
		gpt_ch_write(base, GTWP_LOCK, GPT_GTWP);
		return -ETIME;
	}

	return 0;
}

static int ra_gpt_shutdown(struct clock_event_device *evt)
{
	struct ra_gpt *gpt = container_of(evt, struct ra_gpt, evt);
	void __iomem *base = gpt->ce_base;

	gpt_ch_write(base, GTWP_UNLOCK, GPT_GTWP);
	gpt_stop(base);
	gpt_ch_write(base, 0, GPT_GTST);
	gpt_ch_write(base, GTWP_LOCK, GPT_GTWP);

	return 0;
}

static int ra_gpt_set_oneshot(struct clock_event_device *evt)
{
	return 0;
}

static irqreturn_t ra_gpt_irq(int irq, void *dev_id)
{
	struct ra_gpt *gpt = dev_id;
	void __iomem *base = gpt->ce_base;

	if (!(gpt_ch_read(base, GPT_GTST) & GTST_TCFPO))
		return IRQ_NONE;

	/*
	 * One-shot: stop the counter (it wrapped to 0 on overflow) and clear
	 * the overflow flag.  The ICU IELSR.IR flag is cleared by the NVIC
	 * entry code.
	 */
	gpt_ch_write(base, GTWP_UNLOCK, GPT_GTWP);
	gpt_stop(base);
	gpt_ch_write(base, 0, GPT_GTCNT);
	gpt_ch_write(base, 0, GPT_GTST);	/* clear overflow flag */
	gpt_ch_write(base, GTWP_LOCK, GPT_GTWP);

	gpt->evt.event_handler(&gpt->evt);

	return IRQ_HANDLED;
}

/* ----------------------------------------------------------------
 * Initialization
 * ---------------------------------------------------------------- */
static void __init gpt_channel_init(void __iomem *base)
{
	gpt_ch_write(base, GTWP_UNLOCK, GPT_GTWP);
	gpt_ch_write(base, GTCR_MD_SAW, GPT_GTCR);	/* also clears CST */
	gpt_ch_write(base, 0xFFFFFFFF, GPT_GTPR);
	gpt_ch_write(base, 0, GPT_GTCNT);
	gpt_ch_write(base, 0, GPT_GTST);
	gpt_ch_write(base, 0, GPT_GTINTAD);
	gpt_ch_write(base, GTWP_LOCK, GPT_GTWP);
}

static int __init ra_gpt_timer_init(struct device_node *np)
{
	struct ra_gpt *gpt;
	struct clk *clk;
	int irq, ret;

	gpt = kzalloc(sizeof(*gpt), GFP_KERNEL);
	if (!gpt)
		return -ENOMEM;

	/* First reg range: clocksource channel */
	gpt->cs_base = of_iomap(np, 0);
	if (!gpt->cs_base) {
		ret = -ENXIO;
		goto err_free;
	}

	/* Second reg range: clockevent channel */
	gpt->ce_base = of_iomap(np, 1);
	if (!gpt->ce_base) {
		ret = -ENXIO;
		goto err_unmap_cs;
	}

	clk = of_clk_get(np, 0);
	if (IS_ERR(clk)) {
		ret = PTR_ERR(clk);
		goto err_unmap_ce;
	}

	ret = clk_prepare_enable(clk);
	if (ret)
		goto err_clk;

	gpt->rate = clk_get_rate(clk);

	irq = irq_of_parse_and_map(np, 0);
	if (!irq) {
		ret = -EINVAL;
		goto err_clk_disable;
	}

	/* Initialize both channels */
	gpt_channel_init(gpt->cs_base);
	gpt_channel_init(gpt->ce_base);

	/*
	 * Request the IRQ before registering anything: clocksource and
	 * sched_clock cannot be unregistered, so a later failure would leave
	 * them reading an unmapped channel.  The clockevent channel is
	 * stopped, so no overflow can arrive before the device is set up.
	 */
	ret = request_irq(irq, ra_gpt_irq, IRQF_TIMER | IRQF_IRQPOLL,
			  "ra-gpt-evt", gpt);
	if (ret)
		goto err_dispose;

	/* Start clocksource channel (freerunning via GTCR.CST) */
	ra_gpt_cs_base = gpt->cs_base;
	gpt_ch_write(gpt->cs_base, GTWP_UNLOCK, GPT_GTWP);
	gpt_start(gpt->cs_base);
	gpt_ch_write(gpt->cs_base, GTWP_LOCK, GPT_GTWP);

	ret = clocksource_register_hz(&ra_gpt_cs, gpt->rate);
	if (ret)
		goto err_free_irq;

	sched_clock_register(ra_gpt_read_sched_clock, 32, gpt->rate);

	/* Register clockevent on second channel */
	gpt->evt.name = "ra-gpt-evt";
	gpt->evt.rating = 300;
	gpt->evt.features = CLOCK_EVT_FEAT_ONESHOT;
	gpt->evt.set_next_event = ra_gpt_set_next_event;
	gpt->evt.set_state_shutdown = ra_gpt_shutdown;
	gpt->evt.set_state_oneshot = ra_gpt_set_oneshot;
	gpt->evt.cpumask = cpumask_of(0);

	clockevents_config_and_register(&gpt->evt, gpt->rate, 0xf, 0xFFFFFFFF);

	pr_info("Renesas RA GPT clocksource + clockevent, %lu Hz\n", gpt->rate);

	return 0;

err_free_irq:
	free_irq(irq, gpt);
err_dispose:
	irq_dispose_mapping(irq);
err_clk_disable:
	clk_disable_unprepare(clk);
err_clk:
	clk_put(clk);
err_unmap_ce:
	iounmap(gpt->ce_base);
err_unmap_cs:
	iounmap(gpt->cs_base);
err_free:
	kfree(gpt);
	return ret;
}

TIMER_OF_DECLARE(ra_gpt, "renesas,ra-gpt", ra_gpt_timer_init);
