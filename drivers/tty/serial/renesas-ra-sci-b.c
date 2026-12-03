// SPDX-License-Identifier: GPL-2.0
/*
 * Renesas RA SCI_B UART driver
 *
 * Minimal serial driver for Renesas RA8 SCI_B (Serial Communication
 * Interface Type B) UART. Supports polled earlycon and interrupt-driven
 * console for uClinux on EK-RA8P1.
 *
 * Register definitions derived from Renesas FSP R_SCI_B0_Type.
 */

#define pr_fmt(fmt)	"ra-sci-b: " fmt

#include <linux/bitops.h>
#include <linux/clk.h>
#include <linux/console.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/platform_device.h>
#include <linux/serial_core.h>
#include <linux/tty_flip.h>
#include <linux/idr.h>
#include <linux/timer.h>

#define DRIVER_NAME	"ra-sci-b-uart"
#define SERIAL_NAME	"ttySCIB"
#define MAX_PORTS	3

/* Port type (must not collide with existing PORT_* in serial_core.h) */
#define PORT_RA_SCIB	124

/* ----------------------------------------------------------------
 * SCI_B Register offsets (from FSP R_SCI_B0_Type)
 * ---------------------------------------------------------------- */
#define SCIB_RDR	0x00	/* Receive Data Register */
#define SCIB_TDR	0x04	/* Transmit Data Register */
#define SCIB_CCR0	0x08	/* Common Control Register 0 */
#define SCIB_CCR1	0x0C	/* Common Control Register 1 */
#define SCIB_CCR2	0x10	/* Common Control Register 2 (baud) */
#define SCIB_CCR3	0x14	/* Common Control Register 3 (format) */
#define SCIB_CCR4	0x18	/* Common Control Register 4 */
#define SCIB_CESR	0x1C	/* Communication Enable Status (8-bit) */
#define SCIB_FCR	0x24	/* FIFO Control Register */
#define SCIB_CSR	0x48	/* Common Status Register */
#define SCIB_CFCLR	0x68	/* Common Flag Clear Register */

/* TDR reserved bits, unused MPBT and TSYNC must be 1 (UM 39.2.3). */
#define SCIB_TDR_8BIT_MASK	0xfffffe00U

/* CCR0 bits */
#define CCR0_RE		BIT(0)	/* Receive Enable */
#define CCR0_TE		BIT(4)	/* Transmit Enable */
#define CCR0_RIE	BIT(16)	/* Receive Interrupt Enable */
#define CCR0_TIE	BIT(20)	/* Transmit Interrupt Enable */
#define CCR0_TEIE	BIT(21)	/* Transmit End Interrupt Enable */

/* CESR bits (8-bit register) */
#define CESR_RIST	BIT(0)	/* RE internal status */
#define CESR_TIST	BIT(4)	/* TE internal status */

/* CSR bits */
#define CSR_ORER	BIT(24)	/* Overrun Error */
#define CSR_PER		BIT(27)	/* Parity Error */
#define CSR_FER		BIT(28)	/* Framing Error */
#define CSR_TDRE	BIT(29)	/* Transmit Data Empty */
#define CSR_TEND	BIT(30)	/* Transmit End */
#define CSR_RDRF	BIT(31)	/* Receive Data Full */

/* CFCLR bits */
#define CFCLR_ORERC	BIT(24)
#define CFCLR_PERC	BIT(27)
#define CFCLR_FERC	BIT(28)
#define CFCLR_TDREC	BIT(29)
#define CFCLR_RDRFC	BIT(31)
#define CFCLR_ALL	0x9D070010U
#define CSR_ERRORS	(CSR_ORER | CSR_PER | CSR_FER)	/* CFCLR uses the same bits */

/*
 * The baud rate is the one the boot wrapper (FSP) programmed: CCR2/CCR3 use
 * BGDM/ABCS/MDDR settings that a plain BRR formula cannot reproduce, so the
 * driver does not reprogram it and reports this rate instead.
 */
#define RA_SCIB_BAUD	115200

struct ra_scib_port {
	struct uart_port port;
	struct clk *clk;
	struct timer_list rx_poll_timer;
	bool rx_poll_active;
};

static inline struct ra_scib_port *to_ra_scib(struct uart_port *port)
{
	return container_of(port, struct ra_scib_port, port);
}

static inline u32 scib_read(struct uart_port *port, unsigned int off)
{
	return readl_relaxed(port->membase + off);
}

static inline void scib_write(struct uart_port *port, u32 val, unsigned int off)
{
	writel_relaxed(val, port->membase + off);
}

static inline u8 scib_read8(struct uart_port *port, unsigned int off)
{
	return readb(port->membase + off);
}

/* ----------------------------------------------------------------
 * uart_ops
 * ---------------------------------------------------------------- */
static unsigned int ra_scib_tx_empty(struct uart_port *port)
{
	return (scib_read(port, SCIB_CSR) & CSR_TEND) ? TIOCSER_TEMT : 0;
}

static void ra_scib_set_mctrl(struct uart_port *port, unsigned int mctrl)
{
}

static unsigned int ra_scib_get_mctrl(struct uart_port *port)
{
	return TIOCM_CAR | TIOCM_CTS | TIOCM_DSR;
}

static void ra_scib_stop_tx(struct uart_port *port)
{
	u32 ccr0 = scib_read(port, SCIB_CCR0);

	ccr0 &= ~(CCR0_TIE | CCR0_TEIE);
	scib_write(port, ccr0, SCIB_CCR0);
}

static void ra_scib_tx_chars(struct uart_port *port)
{
	struct tty_port *tport = &port->state->port;
	unsigned char ch;

	while (scib_read(port, SCIB_CSR) & CSR_TDRE) {
		if (port->x_char) {
			scib_write(port, SCIB_TDR_8BIT_MASK | port->x_char, SCIB_TDR);
			port->x_char = 0;
			port->icount.tx++;
			continue;
		}

		/* uart_fifo_get() accounts icount.tx */
		if (uart_tx_stopped(port) || !uart_fifo_get(port, &ch))
			break;

		scib_write(port, SCIB_TDR_8BIT_MASK | ch, SCIB_TDR);
	}

	if (kfifo_len(&tport->xmit_fifo) < WAKEUP_CHARS)
		uart_write_wakeup(port);

	if (kfifo_is_empty(&tport->xmit_fifo))
		ra_scib_stop_tx(port);
}

static void ra_scib_start_tx(struct uart_port *port)
{
	u32 ccr0;

	/*
	 * TXI is raised only when TDR moves to TSR while TIE is 1; setting
	 * TIE while TE is already 1 raises nothing (UM 39.12.2).  Fill TDR
	 * first (the order that works on EK-RA8P1), then enable TIE if data
	 * remains.
	 */
	ra_scib_tx_chars(port);

	if (kfifo_is_empty(&port->state->port.xmit_fifo) && !port->x_char)
		return;

	ccr0 = scib_read(port, SCIB_CCR0);
	scib_write(port, ccr0 | CCR0_TIE, SCIB_CCR0);

	/*
	 * If TDR already moved to TSR before TIE was set, that transfer raised
	 * no TXI and TDR is empty again: refill it, so that the next transfer
	 * happens with TIE set.
	 */
	if (scib_read(port, SCIB_CSR) & CSR_TDRE)
		ra_scib_tx_chars(port);
}

static void ra_scib_stop_rx(struct uart_port *port)
{
	u32 ccr0 = scib_read(port, SCIB_CCR0);

	ccr0 &= ~(CCR0_RE | CCR0_RIE);
	scib_write(port, ccr0, SCIB_CCR0);
}

static void ra_scib_break_ctl(struct uart_port *port, int ctl)
{
}

static void ra_scib_rx_chars(struct uart_port *port)
{
	struct tty_port *tport = &port->state->port;
	u32 csr;

	/*
	 * In non-FIFO mode reading RDR clears RDRF; clearing it through CFCLR
	 * as well could drop a byte that arrived in between (UM 39.2.17).
	 */
	while ((csr = scib_read(port, SCIB_CSR)) & CSR_RDRF) {
		u8 ch = scib_read(port, SCIB_RDR) & 0xFF;
		unsigned int flag = TTY_NORMAL;

		port->icount.rx++;

		if (unlikely(csr & CSR_ERRORS)) {
			scib_write(port, csr & CSR_ERRORS, SCIB_CFCLR);
			if (csr & CSR_ORER)
				port->icount.overrun++;
			if (csr & CSR_FER)
				port->icount.frame++;
			if (csr & CSR_PER)
				port->icount.parity++;

			csr &= port->read_status_mask;
			if (csr & CSR_FER)
				flag = TTY_FRAME;
			else if (csr & CSR_PER)
				flag = TTY_PARITY;
		}

		if (uart_handle_sysrq_char(port, ch))
			continue;

		uart_insert_char(port, csr, CSR_ORER, ch, flag);
	}

	tty_flip_buffer_push(tport);
}

/* Clear error flags that are not attached to a received byte. */
static void ra_scib_handle_errors(struct uart_port *port)
{
	u32 csr = scib_read(port, SCIB_CSR) & CSR_ERRORS;

	if (!csr)
		return;

	scib_write(port, csr, SCIB_CFCLR);
	if (csr & CSR_ORER) {
		port->icount.overrun++;
		if (!(port->ignore_status_mask & CSR_ORER))
			tty_insert_flip_char(&port->state->port, 0, TTY_OVERRUN);
	}
	if (csr & CSR_FER)
		port->icount.frame++;
	if (csr & CSR_PER)
		port->icount.parity++;
	tty_flip_buffer_push(&port->state->port);
}

/* RXI interrupt handler */
static irqreturn_t ra_scib_rxi_irq(int irq, void *data)
{
	struct uart_port *port = data;

	uart_port_lock(port);
	ra_scib_rx_chars(port);
	uart_port_unlock(port);

	return IRQ_HANDLED;
}

/* RX polling timer — fallback for unreliable ICU RXI events */
#define RX_POLL_MS 10
static void ra_scib_rx_poll(struct timer_list *t)
{
	struct ra_scib_port *sp = timer_container_of(sp, t, rx_poll_timer);
	struct uart_port *port = &sp->port;
	unsigned long flags;

	/* The UART IRQ handlers take the same lock. */
	uart_port_lock_irqsave(port, &flags);
	ra_scib_handle_errors(port);
	ra_scib_rx_chars(port);
	uart_port_unlock_irqrestore(port, flags);

	if (sp->rx_poll_active)
		mod_timer(&sp->rx_poll_timer, jiffies + msecs_to_jiffies(RX_POLL_MS));
}

/* TXI interrupt handler */
static irqreturn_t ra_scib_txi_irq(int irq, void *data)
{
	struct uart_port *port = data;

	uart_port_lock(port);
	ra_scib_tx_chars(port);
	uart_port_unlock(port);

	return IRQ_HANDLED;
}

/* TEI (transmit end) interrupt handler */
static irqreturn_t ra_scib_tei_irq(int irq, void *data)
{
	struct uart_port *port = data;

	uart_port_lock(port);
	ra_scib_stop_tx(port);
	uart_port_unlock(port);

	return IRQ_HANDLED;
}

/* ERI (error) interrupt handler */
static irqreturn_t ra_scib_eri_irq(int irq, void *data)
{
	struct uart_port *port = data;

	/*
	 * With ORER/FER/PER set the SCI raises ERI instead of RXI (UM 39.12.2),
	 * and ERI stays asserted until all three flags are cleared.  Collect
	 * any received byte with its error flag, then clear what is left.
	 */
	uart_port_lock(port);
	ra_scib_rx_chars(port);
	ra_scib_handle_errors(port);
	uart_port_unlock(port);

	return IRQ_HANDLED;
}

static int ra_scib_startup(struct uart_port *port)
{
	int ret;
	int rxi_irq, txi_irq, tei_irq, eri_irq;

	rxi_irq = platform_get_irq_byname(to_platform_device(port->dev), "rxi");
	txi_irq = platform_get_irq_byname(to_platform_device(port->dev), "txi");
	tei_irq = platform_get_irq_byname(to_platform_device(port->dev), "tei");
	eri_irq = platform_get_irq_byname(to_platform_device(port->dev), "eri");

	/* If named IRQs not available, fall back to indexed */
	if (rxi_irq < 0) {
		rxi_irq = platform_get_irq(to_platform_device(port->dev), 0);
		txi_irq = platform_get_irq(to_platform_device(port->dev), 1);
		tei_irq = platform_get_irq(to_platform_device(port->dev), 2);
		eri_irq = platform_get_irq(to_platform_device(port->dev), 3);
	}

	ret = request_irq(rxi_irq, ra_scib_rxi_irq, 0, "ra-scib-rxi", port);
	if (ret)
		return ret;

	ret = request_irq(txi_irq, ra_scib_txi_irq, 0, "ra-scib-txi", port);
	if (ret)
		goto err_free_rxi;

	ret = request_irq(tei_irq, ra_scib_tei_irq, 0, "ra-scib-tei", port);
	if (ret)
		goto err_free_txi;

	ret = request_irq(eri_irq, ra_scib_eri_irq, 0, "ra-scib-eri", port);
	if (ret)
		goto err_free_tei;

	/* Clear all flags */
	scib_write(port, CFCLR_ALL, SCIB_CFCLR);

	/* Enable RX and TX with RX interrupt */
	scib_write(port, CCR0_RE | CCR0_TE | CCR0_RIE, SCIB_CCR0);

	/* Start RX polling timer as fallback */
	{
		struct ra_scib_port *sp = to_ra_scib(port);
		sp->rx_poll_active = true;
		mod_timer(&sp->rx_poll_timer, jiffies + msecs_to_jiffies(RX_POLL_MS));
	}

	return 0;

err_free_tei:
	free_irq(tei_irq, port);
err_free_txi:
	free_irq(txi_irq, port);
err_free_rxi:
	free_irq(rxi_irq, port);
	return ret;
}

static void ra_scib_shutdown(struct uart_port *port)
{
	struct ra_scib_port *sp = to_ra_scib(port);
	int rxi_irq, txi_irq, tei_irq, eri_irq;

	sp->rx_poll_active = false;
	timer_delete_sync(&sp->rx_poll_timer);

	/* Disable all interrupts and TX/RX */
	scib_write(port, 0, SCIB_CCR0);

	rxi_irq = platform_get_irq(to_platform_device(port->dev), 0);
	txi_irq = platform_get_irq(to_platform_device(port->dev), 1);
	tei_irq = platform_get_irq(to_platform_device(port->dev), 2);
	eri_irq = platform_get_irq(to_platform_device(port->dev), 3);

	free_irq(rxi_irq, port);
	free_irq(txi_irq, port);
	free_irq(tei_irq, port);
	free_irq(eri_irq, port);
}

static void ra_scib_set_termios(struct uart_port *port,
				struct ktermios *termios,
				const struct ktermios *old)
{
	unsigned int baud = RA_SCIB_BAUD;
	unsigned long flags;
	u32 ccr0;

	/* Only 8N1 at the boot-time baud rate is supported */
	termios->c_cflag &= ~(CSIZE | PARENB | CSTOPB | CRTSCTS | CMSPAR);
	termios->c_cflag |= CS8;

	uart_port_lock_irqsave(port, &flags);

	uart_update_timeout(port, termios->c_cflag, baud);

	port->read_status_mask = CSR_ORER | CSR_RDRF;
	if (termios->c_iflag & INPCK)
		port->read_status_mask |= CSR_FER | CSR_PER;

	port->ignore_status_mask = 0;
	if (termios->c_iflag & IGNPAR)
		port->ignore_status_mask |= CSR_FER | CSR_PER;
	if (!(termios->c_cflag & CREAD))
		port->ignore_status_mask |= CSR_RDRF;

	scib_write(port, CSR_ERRORS, SCIB_CFCLR);

	/* Keep TIE: a transmission may be in flight. */
	ccr0 = scib_read(port, SCIB_CCR0);
	scib_write(port, ccr0 | CCR0_RE | CCR0_TE | CCR0_RIE, SCIB_CCR0);

	uart_port_unlock_irqrestore(port, flags);

	tty_termios_encode_baud_rate(termios, baud, baud);
}

static const char *ra_scib_type(struct uart_port *port)
{
	return (port->type == PORT_RA_SCIB) ? DRIVER_NAME : NULL;
}

static void ra_scib_release_port(struct uart_port *port) {}
static int ra_scib_request_port(struct uart_port *port) { return 0; }

static void ra_scib_config_port(struct uart_port *port, int type)
{
	if (type & UART_CONFIG_TYPE)
		port->type = PORT_RA_SCIB;
}

static int ra_scib_verify_port(struct uart_port *port,
			       struct serial_struct *serinfo)
{
	return -EINVAL;
}

static const struct uart_ops ra_scib_ops = {
	.tx_empty	= ra_scib_tx_empty,
	.set_mctrl	= ra_scib_set_mctrl,
	.get_mctrl	= ra_scib_get_mctrl,
	.stop_tx	= ra_scib_stop_tx,
	.start_tx	= ra_scib_start_tx,
	.stop_rx	= ra_scib_stop_rx,
	.break_ctl	= ra_scib_break_ctl,
	.startup	= ra_scib_startup,
	.shutdown	= ra_scib_shutdown,
	.set_termios	= ra_scib_set_termios,
	.type		= ra_scib_type,
	.release_port	= ra_scib_release_port,
	.request_port	= ra_scib_request_port,
	.config_port	= ra_scib_config_port,
	.verify_port	= ra_scib_verify_port,
};

/* ----------------------------------------------------------------
 * Console support
 * ---------------------------------------------------------------- */
static DEFINE_IDR(scib_ports_idr);

#ifdef CONFIG_SERIAL_RENESAS_RA_SCIB_CONSOLE

static void ra_scib_console_putchar(struct uart_port *port, unsigned char ch)
{
	while (!(readl_relaxed(port->membase + SCIB_CSR) & CSR_TDRE))
		cpu_relax();

	writel_relaxed(SCIB_TDR_8BIT_MASK | ch, port->membase + SCIB_TDR);
}

static void ra_scib_console_write(struct console *co, const char *s,
				  unsigned int cnt)
{
	struct ra_scib_port *sp = idr_find(&scib_ports_idr, co->index);
	struct uart_port *port = &sp->port;
	unsigned long flags;
	bool locked = true;

	/* Serialise with the TXI handler writing TDR. */
	if (oops_in_progress)
		locked = uart_port_trylock_irqsave(port, &flags);
	else
		uart_port_lock_irqsave(port, &flags);

	uart_console_write(port, s, cnt, ra_scib_console_putchar);

	if (locked)
		uart_port_unlock_irqrestore(port, flags);
}

static int ra_scib_console_setup(struct console *co, char *options)
{
	struct ra_scib_port *sp;
	int baud = RA_SCIB_BAUD;
	int bits = 8;
	int parity = 'n';
	int flow = 'n';

	if (co->index < 0 || co->index >= MAX_PORTS)
		return -ENODEV;

	sp = idr_find(&scib_ports_idr, co->index);
	if (!sp)
		return -ENODEV;

	if (options)
		uart_parse_options(options, &baud, &parity, &bits, &flow);

	return uart_set_options(&sp->port, co, baud, parity, bits, flow);
}

static struct uart_driver ra_scib_uart_driver;

static struct console ra_scib_console = {
	.name	= SERIAL_NAME,
	.device	= uart_console_device,
	.write	= ra_scib_console_write,
	.setup	= ra_scib_console_setup,
	.flags	= CON_PRINTBUFFER,
	.index	= -1,
	.data	= &ra_scib_uart_driver,
};

#define RA_SCIB_CONSOLE	(&ra_scib_console)

/* Earlycon support */
static void ra_scib_early_putchar(struct uart_port *port, unsigned char ch)
{
	while (!(readl_relaxed(port->membase + SCIB_CSR) & CSR_TDRE))
		cpu_relax();

	writel_relaxed(SCIB_TDR_8BIT_MASK | ch, port->membase + SCIB_TDR);
}

static void ra_scib_early_write(struct console *con, const char *s,
				unsigned int n)
{
	struct earlycon_device *dev = con->data;

	uart_console_write(&dev->port, s, n, ra_scib_early_putchar);
}

static int __init ra_scib_early_setup(struct earlycon_device *device,
				      const char *opt)
{
	if (!device->port.membase)
		return -ENODEV;

	device->con->write = ra_scib_early_write;

	return 0;
}

OF_EARLYCON_DECLARE(ra_scib, "renesas,ra-sci-b-uart", ra_scib_early_setup);

#else
#define RA_SCIB_CONSOLE	NULL
#endif /* CONFIG_SERIAL_RENESAS_RA_SCIB_CONSOLE */

/* ----------------------------------------------------------------
 * Platform driver
 * ---------------------------------------------------------------- */
static struct uart_driver ra_scib_uart_driver = {
	.driver_name	= DRIVER_NAME,
	.dev_name	= SERIAL_NAME,
	.nr		= MAX_PORTS,
	.cons		= RA_SCIB_CONSOLE,
};

static int ra_scib_probe(struct platform_device *pdev)
{
	struct ra_scib_port *sp;
	struct resource *res;
	int id, ret;

	sp = devm_kzalloc(&pdev->dev, sizeof(*sp), GFP_KERNEL);
	if (!sp)
		return -ENOMEM;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	sp->port.membase = devm_ioremap_resource(&pdev->dev, res);
	if (IS_ERR(sp->port.membase))
		return PTR_ERR(sp->port.membase);

	sp->port.mapbase = res->start;
	sp->port.mapsize = resource_size(res);
	sp->port.iotype = UPIO_MEM;
	sp->port.flags = UPF_BOOT_AUTOCONF;
	sp->port.fifosize = 1;
	sp->port.ops = &ra_scib_ops;
	sp->port.dev = &pdev->dev;

	sp->clk = devm_clk_get_enabled(&pdev->dev, NULL);
	if (IS_ERR(sp->clk))
		return PTR_ERR(sp->clk);

	sp->port.uartclk = clk_get_rate(sp->clk);

	/* Port IRQ (use first IRQ for uart_port) */
	sp->port.irq = platform_get_irq(pdev, 0);

	timer_setup(&sp->rx_poll_timer, ra_scib_rx_poll, 0);

	id = of_alias_get_id(pdev->dev.of_node, "serial");
	if (id < 0)
		id = idr_alloc_cyclic(&scib_ports_idr, sp, 0, MAX_PORTS,
				      GFP_KERNEL);
	else
		id = idr_alloc(&scib_ports_idr, sp, id, id + 1, GFP_KERNEL);
	if (id < 0)
		return id;

	sp->port.line = id;

	/*
	 * Do NOT reconfigure CCR3 - boot wrapper/FSP already set it
	 * (CCR3=0x00009200: FM=0 (non-FIFO), RXDESEL=1, LSBF=1, 8N1).
	 * Writing 0x00000000 here would clear format bits and break UART.
	 */

	ret = uart_add_one_port(&ra_scib_uart_driver, &sp->port);
	if (ret) {
		idr_remove(&scib_ports_idr, id);
		return ret;
	}

	platform_set_drvdata(pdev, sp);

	return 0;
}

static const struct of_device_id ra_scib_match[] = {
	{ .compatible = "renesas,ra-sci-b-uart" },
	{ }
};

static struct platform_driver ra_scib_platform_driver = {
	.probe = ra_scib_probe,
	.driver = {
		.name = DRIVER_NAME,
		.of_match_table = ra_scib_match,
		.suppress_bind_attrs = true,
	},
};

static int __init ra_scib_init(void)
{
	int ret;

	ret = uart_register_driver(&ra_scib_uart_driver);
	if (ret)
		return ret;

	ret = platform_driver_register(&ra_scib_platform_driver);
	if (ret)
		uart_unregister_driver(&ra_scib_uart_driver);

	return ret;
}
arch_initcall(ra_scib_init);
