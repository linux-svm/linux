/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Common defines for v7m cpus
 */
#define V7M_SCS_ICTR			IOMEM(0xe000e004)
#define V7M_SCS_ICTR_INTLINESNUM_MASK		0x0000000f

#define BASEADDR_V7M_SCB		IOMEM(0xe000ed00)

#define V7M_SCB_CPUID			0x00

#define V7M_SCB_ICSR			0x04
#define V7M_SCB_ICSR_PENDSVSET			(1 << 28)
#define V7M_SCB_ICSR_PENDSVCLR			(1 << 27)
#define V7M_SCB_ICSR_RETTOBASE			(1 << 11)
#define V7M_SCB_ICSR_VECTACTIVE			0x000001ff

#define V7M_SCB_VTOR			0x08

#define V7M_SCB_AIRCR			0x0c
#define V7M_SCB_AIRCR_VECTKEY			(0x05fa << 16)
#define V7M_SCB_AIRCR_SYSRESETREQ		(1 << 2)

#define V7M_SCB_SCR			0x10
#define V7M_SCB_SCR_SLEEPDEEP			(1 << 2)

#define V7M_SCB_CCR			0x14
#define V7M_SCB_CCR_STKALIGN			(1 << 9)
#define V7M_SCB_CCR_DC				(1 << 16)
#define V7M_SCB_CCR_IC				(1 << 17)
#define V7M_SCB_CCR_BP				(1 << 18)

#define V7M_SCB_SHPR2			0x1c
#define V7M_SCB_SHPR3			0x20

#define V7M_SCB_SHCSR			0x24
#define V7M_SCB_SHCSR_USGFAULTENA		(1 << 18)
#define V7M_SCB_SHCSR_BUSFAULTENA		(1 << 17)
#define V7M_SCB_SHCSR_MEMFAULTENA		(1 << 16)

#define V7M_SCB_CPACR			0x88
#define V7M_SCB_CPACR_FP			(0xf << 20)	/* CP10, CP11 */

#define V7M_SCB_FPCCR			0x234
#define V7M_SCB_FPCCR_ASPEN			(1U << 31)
#define V7M_SCB_FPCCR_LSPEN			(1 << 30)
#define V7M_SCB_FPCCR_LSPACT			(1 << 0)

#define V7M_SCB_FPDSCR			0x23c
#define V7M_SCB_MVFR0			0x240
#define V7M_SCB_MVFR0_SP			0x000000f0
#define V7M_SCB_MVFR1			0x244
#define V7M_SCB_MVFR1_MVE			0x00000f00

#define V7M_SCB_MMFSR			0x28
#define V7M_SCB_MMFAR			0x34

/*
 * P-232.  The Configurable Fault Status Register is the 32-bit view of the
 * MMFSR / BFSR / UFSR byte triple that starts at 0x28 (MMFSR above is the
 * byte view of the same address).  Every bit below is a named CAUSE or a
 * named address-VALID flag from the Armv8-M ARM (D1.2.x, "CFSR"); the
 * reserved bits in between are deliberately absent, because a whole-byte
 * mask would turn MMARVALID / BFARVALID -- and any bit a future core
 * defines -- into a "fault cause" and mis-signal the task (P-232 round 2,
 * astra finding 3).
 */
#define V7M_SCB_CFSR			0x28
#define V7M_SCB_CFSR_MMFSR_MASK			0x000000ff
#define V7M_SCB_CFSR_BFSR_MASK			0x0000ff00
#define V7M_SCB_CFSR_UFSR_MASK			0xffff0000

/* MMFSR == CFSR[7:0] */
#define V7M_SCB_CFSR_MMFSR_IACCVIOL		(1 << 0)
#define V7M_SCB_CFSR_MMFSR_DACCVIOL		(1 << 1)
#define V7M_SCB_CFSR_MMFSR_MUNSTKERR		(1 << 3)
#define V7M_SCB_CFSR_MMFSR_MSTKERR		(1 << 4)
#define V7M_SCB_CFSR_MMFSR_MLSPERR		(1 << 5)
#define V7M_SCB_CFSR_MMFSR_MMARVALID		(1 << 7)

/* BFSR == CFSR[15:8] */
#define V7M_SCB_CFSR_BFSR_IBUSERR		(1 << 8)
#define V7M_SCB_CFSR_BFSR_PRECISERR		(1 << 9)
#define V7M_SCB_CFSR_BFSR_IMPRECISERR		(1 << 10)
#define V7M_SCB_CFSR_BFSR_UNSTKERR		(1 << 11)
#define V7M_SCB_CFSR_BFSR_STKERR		(1 << 12)
#define V7M_SCB_CFSR_BFSR_LSPERR		(1 << 13)
#define V7M_SCB_CFSR_BFSR_BFARVALID		(1 << 15)

/* UFSR == CFSR[31:16].  STKOF is Armv8-M only (RES0 on Armv7-M). */
#define V7M_SCB_CFSR_UFSR_UNDEFINSTR		(1 << 16)
#define V7M_SCB_CFSR_UFSR_INVSTATE		(1 << 17)
#define V7M_SCB_CFSR_UFSR_INVPC			(1 << 18)
#define V7M_SCB_CFSR_UFSR_NOCP			(1 << 19)
#define V7M_SCB_CFSR_UFSR_STKOF			(1 << 20)
#define V7M_SCB_CFSR_UFSR_UNALIGNED		(1 << 24)
#define V7M_SCB_CFSR_UFSR_DIVBYZERO		(1 << 25)

/*
 * P-232.  The set of CFSR causes for which the hardware exception frame at
 * PSP is NOT trustworthy: the CPU failed while pushing it (M/STKERR), while
 * popping it (M/UNSTKERR), or while doing the lazy FP part of either
 * (M/LSPERR).  Nothing on this path may dereference pt_regs or return
 * through the frame once one of these is set.
 */
#define V7M_SCB_CFSR_FRAME_UNSAFE					\
	(V7M_SCB_CFSR_MMFSR_MUNSTKERR | V7M_SCB_CFSR_MMFSR_MSTKERR |	\
	 V7M_SCB_CFSR_MMFSR_MLSPERR | V7M_SCB_CFSR_BFSR_UNSTKERR |	\
	 V7M_SCB_CFSR_BFSR_STKERR | V7M_SCB_CFSR_BFSR_LSPERR)

/*
 * P-232 round 3, astra r2 HIGH-2.  The set of causes for which __invalid_entry
 * must NOT run v7m_exception_entry at all, because no valid exception frame is
 * proven to exist at PSP.  It is V7M_SCB_CFSR_FRAME_UNSAFE plus UFSR.STKOF.
 *
 * STKOF is in this set on architectural grounds, not out of caution.  In
 * Armv8-M (DDI0553B.z) exception-entry stacking is PushStack() (E2.1.335),
 * which computes `frameptr = (SP - framesize) AND NOT 0b100' and writes the
 * frame words with Stack() (E2.1, "Stack"); Stack() states that "if the
 * address of access is below the limit the access is not performed regardless
 * of the stack pointer value", and returns NO fault when it skips the write --
 * so the words below the limit are architecturally NOT written, and whether
 * the words above it are written is IMPLEMENTATION DEFINED.  The limit
 * violation is reported only afterwards, by the stack-pointer write-back
 * `_SP(spName, TRUE, FALSE, frameptr)', and _SP() (E2.1.12) then does
 * `if excEntry then _RName[spreg] = LookUpSPLim(spreg)' -- i.e. SP is set to
 * the LIMIT, not to frameptr, before UFSR.STKOF is set and the derived
 * UsageFault is created.
 *
 * Two consequences, both fatal to any "the frame is intact" claim:
 *   1. the frame is at best partial (below-limit words definitely absent,
 *      above-limit words IMPLEMENTATION DEFINED), and
 *   2. PSP, as the handler observes it, is PSPLIM -- it does not even address
 *      the partial frame at frameptr.
 * Reading pt_regs from PSP after a STKOF is therefore reading unrelated
 * memory, and returning through it is returning to an invented context.
 * Terminal, status-only, no frame access.
 */
#define V7M_SCB_CFSR_TERMINAL_NOFRAME					\
	(V7M_SCB_CFSR_FRAME_UNSAFE | V7M_SCB_CFSR_UFSR_STKOF)

#define V7M_SCB_HFSR			0x2c
#define V7M_SCB_HFSR_VECTTBL			(1 << 1)
#define V7M_SCB_HFSR_FORCED			(1 << 30)
#define V7M_SCB_HFSR_DEBUGEVT			(1U << 31)

#define V7M_SCB_BFAR			0x38

#define V7M_xPSR_FRAMEPTRALIGN			0x00000200
#define V7M_xPSR_EXCEPTIONNO			V7M_SCB_ICSR_VECTACTIVE

/*
 * When branching to an address that has bits [31:28] == 0xf an exception return
 * occurs. Bits [27:5] are reserved (SBOP). If the processor implements the FP
 * extension Bit [4] (FType) defines if the exception frame has space allocated
 * for FP state information (0 -> extended), SBOP otherwise. Bit [3] defines
 * the mode that is returned to (0 -> handler mode; 1 -> thread mode). Bit [2] defines which sp is used
 * (0 -> msp; 1 -> psp). Bits [1:0] are fixed to 0b01.
 */
#define EXC_RET_STACK_MASK			0x00000004
#define EXC_RET_FTYPE_MASK			0x00000010
#define EXC_RET_THREADMODE_PROCESSSTACK		(3 << 2)

/* S0-S15, FPSCR and VPR or a reserved word, above the basic frame. */
#define V7M_FP_FRAME_SIZE			0x48

/* Cache related definitions */

#define	V7M_SCB_CLIDR		0x78	/* Cache Level ID register */
#define	V7M_SCB_CTR		0x7c	/* Cache Type register */
#define	V7M_SCB_CCSIDR		0x80	/* Cache size ID register */
#define	V7M_SCB_CSSELR		0x84	/* Cache size selection register */

/* Memory-mapped MPU registers for M-class */
#define MPU_TYPE		0x90
#define MPU_CTRL		0x94
#define MPU_CTRL_ENABLE		1
#define MPU_CTRL_PRIVDEFENA	(1 << 2)

#define PMSAv7_RNR		0x98
#define PMSAv7_RBAR		0x9c
#define PMSAv7_RASR		0xa0

#define PMSAv8_RNR		0x98
#define PMSAv8_RBAR		0x9c
#define PMSAv8_RLAR		0xa0
#define PMSAv8_RBAR_A(n)	(PMSAv8_RBAR + 8*(n))
#define PMSAv8_RLAR_A(n)	(PMSAv8_RLAR + 8*(n))
#define PMSAv8_MAIR0		0xc0
#define PMSAv8_MAIR1		0xc4

/* Cache opeartions */
#define	V7M_SCB_ICIALLU		0x250	/* I-cache invalidate all to PoU */
#define	V7M_SCB_ICIMVAU		0x258	/* I-cache invalidate by MVA to PoU */
#define	V7M_SCB_DCIMVAC		0x25c	/* D-cache invalidate by MVA to PoC */
#define	V7M_SCB_DCISW		0x260	/* D-cache invalidate by set-way */
#define	V7M_SCB_DCCMVAU		0x264	/* D-cache clean by MVA to PoU */
#define	V7M_SCB_DCCMVAC		0x268	/* D-cache clean by MVA to PoC */
#define	V7M_SCB_DCCSW		0x26c	/* D-cache clean by set-way */
#define	V7M_SCB_DCCIMVAC	0x270	/* D-cache clean and invalidate by MVA to PoC */
#define	V7M_SCB_DCCISW		0x274	/* D-cache clean and invalidate by set-way */
#define	V7M_SCB_BPIALL		0x278	/* D-cache clean and invalidate by set-way */

#ifndef __ASSEMBLY__

#include <linux/compiler_attributes.h>
#include <linux/linkage.h>
#include <linux/types.h>

enum reboot_mode;
struct pt_regs;

void armv7m_restart(enum reboot_mode mode, const char *cmd);
bool fpmve_handle_nocp(void);
void fpmve_restore_current(void);

/*
 * P-232.  Both are called from assembly only (arch/arm/kernel/entry-v7m.S),
 * so nothing else declares them; without these prototypes a `make W=1' build
 * of arch/arm/kernel/v7m.o reports -Wmissing-prototypes for each.  Declared
 * here, next to the CFSR/HFSR definitions they consume, rather than in a new
 * private header.
 *
 *   do_v7m_invalid_entry()      classifies an __invalid_entry activation and
 *                               returns 1 iff it queued a signal on a user
 *                               task and the frame is safe to return through.
 *   do_v7m_terminal_noframe()   the status-only panic for the classes with no
 *                               provable exception frame; never returns and
 *                               never dereferences a frame.
 */
asmlinkage int do_v7m_invalid_entry(struct pt_regs *regs, u32 exc_ret);
asmlinkage void __noreturn do_v7m_terminal_noframe(u32 cfsr, u32 hfsr,
						   u32 exc_ret, u32 msp);

#endif /* __ASSEMBLY__ */
