/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Internal interfaces of the PMSAv8 MPU driver (arch/arm/mm/pmsa-v8*.c).
 */
#ifndef __ARM_MM_PMSA_V8_H
#define __ARM_MM_PMSA_V8_H

#include <linux/atomic.h>
#include <linux/mm_types.h>
#include <asm/mpu.h>
#include <asm/v7m.h>
#include <asm/cp15.h>

/* Number of MPU regions in use; set by pmsav8_setup(). */
extern unsigned int mpu_max_regions;

#ifndef CONFIG_CPU_V7M

#define PRSEL	__ACCESS_CP15(c6, 0, c2, 1)
#define PRBAR	__ACCESS_CP15(c6, 0, c3, 0)
#define PRLAR	__ACCESS_CP15(c6, 0, c3, 1)

static inline u32 prlar_read(void)
{
	return read_sysreg(PRLAR);
}

static inline u32 prbar_read(void)
{
	return read_sysreg(PRBAR);
}

static inline void prsel_write(u32 v)
{
	write_sysreg(v, PRSEL);
}

static inline void prbar_write(u32 v)
{
	write_sysreg(v, PRBAR);
}

static inline void prlar_write(u32 v)
{
	write_sysreg(v, PRLAR);
}
#else

static inline u32 pctrl_read(void)
{
	return readl_relaxed(BASEADDR_V7M_SCB + MPU_CTRL);
}

static inline u32 prlar_read(void)
{
	return readl_relaxed(BASEADDR_V7M_SCB + PMSAv8_RLAR);
}

static inline u32 prbar_read(void)
{
	return readl_relaxed(BASEADDR_V7M_SCB + PMSAv8_RBAR);
}

static inline void pctrl_write(u32 v)
{
	writel_relaxed(v, BASEADDR_V7M_SCB + MPU_CTRL);
}

static inline void prsel_write(u32 v)
{
	writel_relaxed(v, BASEADDR_V7M_SCB + PMSAv8_RNR);
}

static inline void prbar_write(u32 v)
{
	writel_relaxed(v, BASEADDR_V7M_SCB + PMSAv8_RBAR);
}

static inline void prlar_write(u32 v)
{
	writel_relaxed(v, BASEADDR_V7M_SCB + PMSAv8_RLAR);
}

#endif

/*
 * Write the whole table.  v8-M: RBAR_An/RLAR_An alias regions RNR[7:2]:n, so
 * one RNR write plus two 4-word copies programs four regions (the shape of
 * CMSIS ARM_MPU_Load()).  RNR is left at the last group base, not n - 1;
 * nothing reads RNR except the debug read-back.  A partial last group is
 * written region by region: selecting an unimplemented region is
 * UNPREDICTABLE.
 */
#ifdef CONFIG_CPU_V7M
static __always_inline void pmsav8_write_regions(const struct pmsav8_hw_table *t,
						 unsigned int n)
{
	const struct pmsav8_region_reg *src = t->regs;
	void __iomem *rbar = BASEADDR_V7M_SCB + PMSAv8_RBAR;
	unsigned int rgn;

	for (rgn = 0; rgn + 4 <= n; rgn += 4) {
		prsel_write(rgn);
		/* rgn, rgn+1 -> RBAR..RLAR_A1; rgn+2, rgn+3 -> RBAR_A2..RLAR_A3 */
		asm volatile(
		"	ldmia	%0!, {r0-r3}\n"
		"	stmia	%1, {r0-r3}\n"
		"	ldmia	%0!, {r0-r3}\n"
		"	stmia	%2, {r0-r3}\n"
		: "+&r" (src)
		: "r" (rbar), "r" (rbar + 16)
		: "r0", "r1", "r2", "r3", "memory");
	}
	if (rgn < n) {
		prsel_write(rgn);
		for (unsigned int a = 0; rgn + a < n; a++) {
			writel_relaxed(t->regs[rgn + a].rbar,
				       BASEADDR_V7M_SCB + PMSAv8_RBAR_A(a));
			writel_relaxed(t->regs[rgn + a].rlar,
				       BASEADDR_V7M_SCB + PMSAv8_RLAR_A(a));
		}
	}
}
#else
static __always_inline void pmsav8_write_regions(const struct pmsav8_hw_table *t,
						 unsigned int n)
{
	for (unsigned int rgn_i = 0; rgn_i < n; rgn_i++) {
		prsel_write(rgn_i);
		prbar_write(t->regs[rgn_i].rbar);
		prlar_write(t->regs[rgn_i].rlar);
	}
}
#endif

#ifdef CONFIG_SVM_DEBUG_MPU_READBACK
void pmsav8_readback(const struct pmsav8_hw_table *t, unsigned int n);
void pmsav8_readback_note_cache(bool stale);
#else
static inline void pmsav8_readback(const struct pmsav8_hw_table *t,
				   unsigned int n) { }
#endif

#ifdef CONFIG_ARM_MPU_TRANSPARENT_EXPAND

/*
 * pmsa-v8-user.c: the per-process MPU.  Its user (SVM) adds and removes
 * physical ranges with VM_READ / VM_WRITE / VM_EXEC rights, under the mm's
 * PTE lock (see the top of pmsa-v8-user.c).
 */
void pmsav8_user_init(struct mm_struct *mm);
void pmsav8_user_destroy(struct mm_struct *mm);
bool pmsav8_user_add(struct mm_struct *mm, unsigned long pa,
		     unsigned long len, unsigned int vm);
void pmsav8_user_remove(struct mm_struct *mm, unsigned long pa,
			unsigned long len);
struct pmsav8_region *pmsav8_user_lookup(struct mm_struct *mm,
					 unsigned long pa, bool *installed);
void pmsav8_user_touch(struct mm_struct *mm, struct pmsav8_region *r);
/* Move the region of @pa, if any, among the installed ones. */
void pmsav8_user_keep(struct mm_struct *mm, unsigned long pa);
struct pt_regs;
/* Keep the regions of the user SP and PC of @regs installed. */
void pmsav8_user_keep_pc_sp(struct mm_struct *mm, struct pt_regs *regs);

/*
 * Invalidate the cached mm->context.pmsav8_hw_table: every change to what
 * pmsav8_user_build_table() would return (LRU membership or order, or a
 * region's reg image) calls this.
 */
static inline void pmsav8_regions_mark_changed(struct mm_struct *mm)
{
	mm->context.pmsav8_regions_changed = true;
}

static inline unsigned long pmsav8_region_start(const struct pmsav8_region *r)
{
	return ALIGN_DOWN(r->reg.rbar, PMSAv8_MINALIGN);
}

static inline unsigned long pmsav8_region_end(const struct pmsav8_region *r)
{
	return ALIGN_DOWN(r->reg.rlar, PMSAv8_MINALIGN) + PMSAv8_MINALIGN;
}


/* The exception frame on PSP. */
#define PMSAv8_EXC_FRAME_BASIC_WORDS	8u
#define PMSAv8_EXC_FRAME_EXT_WORDS		26u
#define PMSAv8_EXC_FRAME_XPSR_THUMB	0x01000000u
#define EXC_RET_FTYPE_BASIC		(1u << 4)

static inline unsigned long pmsav8_read_psp(void)
{
	unsigned long psp;

	__asm__ volatile ("mrs %0, psp" : "=r" (psp));
	return psp;
}

static inline void pmsav8_write_psp(unsigned long psp)
{
	__asm__ volatile ("msr psp, %0" : : "r" (psp) : "memory");
}

/* The access that faulted.  MMFSR does not tell a load from a store. */
#define PMSAv8_ACCESS_LOAD	0
#define PMSAv8_ACCESS_STORE	1
#define PMSAv8_ACCESS_FETCH	2

enum pmsav8_fault_res {
	PMSAv8_FAULT_HANDLED,	/* return from the exception and retry */
	PMSAv8_FAULT_NEXT,		/* not this leg's case: try the next leg */
	PMSAv8_FAULT_ERROR,	/* SIGSEGV (user) or panic (kernel) */
};

enum pmsav8_event {
	PMSAv8_EV_FAULT,	/* a MemManage fault was entered */
	PMSAv8_EV_LRU_REFILL,	/* ... and settled by moving a region up */
	PMSAv8_EV_UNREPAIRABLE,	/* a user data access no one could settle */
};

/*
 * Called by the MemManage handler (pmsa-v8-fault.c), implemented by SVM
 * (pmsa-v8-svm.c), the user of the per-process MPU today: settle an access
 * no region allows, repair the frame of a user MSTKERR, count.  Interrupts
 * off, never sleep.  pmsav8_svm_mstkerr() returns only when the exception
 * frame at PSP (or a redirected PSP) is valid for the way out.
 */
#ifdef CONFIG_SVM_HARDWARE_PROTECTION
enum pmsav8_fault_res pmsav8_svm_fault(struct pt_regs *regs, unsigned int kind,
				       unsigned long pa);
void pmsav8_svm_mstkerr(u32 exc_ret, u32 mmfar);
void pmsav8_svm_count(enum pmsav8_event ev);
#else
static inline enum pmsav8_fault_res
pmsav8_svm_fault(struct pt_regs *regs, unsigned int kind, unsigned long pa)
{
	return PMSAv8_FAULT_ERROR;
}
static inline void pmsav8_svm_mstkerr(u32 exc_ret, u32 mmfar)
{
	panic("user MSTKERR: no exception frame to return through (mmfar=%08x)", mmfar);
}
static inline void pmsav8_svm_count(enum pmsav8_event ev) { }
#endif

#endif /* CONFIG_ARM_MPU_TRANSPARENT_EXPAND */

#endif /* __ARM_MM_PMSA_V8_H */
