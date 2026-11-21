/*
 * Based on linux/arch/arm/pmsa-v7.c
 *
 * ARM PMSAv8 supporting functions.
 */

#include <linux/irqflags.h>
#include <linux/memblock.h>
#ifdef CONFIG_ARM_SVM_TABLE
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/overflow.h>
#include <linux/sched/signal.h>
#include <linux/sched/task_stack.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_cow_stats.h>
#include <asm/ptrace.h>
#include <asm/opcodes.h>
#include <asm/svm_table.h>
#endif
#include <linux/range.h>

#include <asm/cp15.h>
#include <asm/cputype.h>
#include <asm/mpu.h>

#include <asm/page.h>
#include <asm/sections.h>

#include "mm.h"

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

static inline u32 prlar_read(void)
{
	return readl_relaxed(BASEADDR_V7M_SCB + PMSAv8_RLAR);
}

static inline u32 prbar_read(void)
{
	return readl_relaxed(BASEADDR_V7M_SCB + PMSAv8_RBAR);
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

static struct range __initdata io[MPU_MAX_REGIONS];
static struct range __initdata mem[MPU_MAX_REGIONS];

static unsigned int __initdata mpu_max_regions;

#ifdef CONFIG_ARM_SVM_TABLE
static unsigned int pmsav8_kernel_regions;
static u32 pmsav8_kernel_ctrl;

static struct mpu_rgn_info pmsav8_user_bank;
static struct mm_struct *pmsav8_user_mm;
unsigned int pmsav8_svm_user_committed;

/* PMSAv8 forbids overlaps: never rely on the PMSAv7 region priority rule. */
int pmsav8_svm_add_user_region(struct mpu_rgn_info *bank, unsigned int limit,
			       unsigned long start, unsigned long end,
			       unsigned long vm_flags)
{
	unsigned int i;
	u32 attributes;

	if (!limit || limit > MPU_MAX_REGIONS || bank->used > limit ||
	    start >= end || !IS_ALIGNED(start, PMSAv8_MINALIGN) ||
	    !IS_ALIGNED(end, PMSAv8_MINALIGN))
		return -EINVAL;
	if (!(vm_flags & (VM_READ | VM_WRITE | VM_EXEC)))
		return 0;
	attributes = PMSAv8_RGN_SHARED;
	attributes |= vm_flags & VM_WRITE ? PMSAv8_AP_PL1RW_PL0RW :
					  PMSAv8_AP_PL1RO_PL0RO;
	if (!(vm_flags & VM_EXEC))
		attributes |= PMSAv8_BAR_XN;
	for (i = 0; i < bank->used; i++) {
		unsigned long base = bank->rgns[i].prbar & ~(PMSAv8_MINALIGN - 1);
		unsigned long last = bank->rgns[i].prlar | (PMSAv8_MINALIGN - 1);

		if (start <= last && end > base)
			return -EEXIST;
	}
	if (bank->used == limit)
		return -ENOSPC;
	bank->rgns[bank->used].prbar = start | attributes;
	bank->rgns[bank->used].prlar = (end - PMSAv8_MINALIGN) |
		PMSAv8_LAR_IDX(PMSAv8_RGN_NORMAL) | PMSAv8_LAR_EN;
	bank->used++;
	return 0;
}

/* Install all hardware slots, clearing those unused by the selected bank. */
static void pmsav8_svm_install(const struct mpu_rgn_info *bank, u32 control)
{
	unsigned long flags;
	unsigned int i;

	if (!pmsav8_kernel_regions || !(control & MPU_CTRL_ENABLE))
		panic("ARM SVM MPU bank is unavailable");
	local_irq_save(flags);
	dsb();
	writel_relaxed(0, BASEADDR_V7M_SCB + MPU_CTRL);
	dsb();
	isb();
	for (i = 0; i < pmsav8_kernel_regions; i++) {
		prsel_write(i);
		prbar_write(bank->rgns[i].prbar);
		prlar_write(bank->rgns[i].prlar);
	}
	dsb();
	isb();
	for (i = 0; i < pmsav8_kernel_regions; i++) {
		prsel_write(i);
		isb();
		if (prbar_read() != bank->rgns[i].prbar ||
		    prlar_read() != bank->rgns[i].prlar)
			panic("ARM SVM MPU region %u mismatch", i);
	}
	writel_relaxed(control, BASEADDR_V7M_SCB + MPU_CTRL);
	dsb();
	isb();
	local_irq_restore(flags);
}

void pmsav8_svm_switch_to_kernel(void)
{
	WRITE_ONCE(pmsav8_svm_user_committed, 0);
	pmsav8_svm_install(&mpu_rgn_info, pmsav8_kernel_ctrl);
}

bool pmsav8_svm_bank_contains(const struct mpu_rgn_info *bank, unsigned long address)
{
	unsigned int i;

	for (i = 0; i < bank->used; i++) {
		unsigned long start = bank->rgns[i].prbar & ~(PMSAv8_MINALIGN - 1);
		unsigned long last = bank->rgns[i].prlar | (PMSAv8_MINALIGN - 1);

		if (address >= start && address <= last)
			return true;
	}
	return false;
}

static int pmsav8_svm_add_vma(struct mpu_rgn_info *bank, unsigned int limit,
			      struct vm_area_struct *vma)
{
	struct mpu_rgn_info entry = {};
	unsigned long start, end, address, target, flags = vma->vm_flags;
	bool cow = svm_vma_cow(vma, vma->vm_start);
	unsigned int i;
	int ret;

	if (!vma->vm_region || (vma->vm_flags & (VM_IO | VM_PFNMAP)))
		return -EACCES;
	start = nommu_vma_backing(vma, vma->vm_start);
	if (check_add_overflow(start, vma->vm_end - vma->vm_start, &end) ||
	    start < vma->vm_region->vm_start || end > vma->vm_region->vm_end)
		return -EFAULT;
	/* Hardware grants the whole VMA: every PTE and its COW state must agree. */
	for (address = vma->vm_start; address < vma->vm_end; address += PAGE_SIZE) {
		ret = svm_pagetable_lookup(vma->vm_mm->svm_pagetable, address, &target);
		if (ret || target != start + address - vma->vm_start)
			return -EFAULT;
		if (svm_vma_cow(vma, address) != cow)
			return -ESTALE;
	}
	if (cow)
		flags &= ~VM_WRITE;
	ret = pmsav8_svm_add_user_region(&entry, 1, start, end, flags);
	if (ret || !entry.used)
		return ret ? ret : -EACCES;
	/* The same VMA can contain PC, the exception frame and cached operands. */
	for (i = 0; i < bank->used; i++)
		if (bank->rgns[i].prbar == entry.rgns[0].prbar &&
		    bank->rgns[i].prlar == entry.rgns[0].prlar)
			return 0;
	return pmsav8_svm_add_user_region(bank, limit, start, end, flags);
}

static struct vm_area_struct *pmsav8_svm_physical_vma(struct mm_struct *mm,
						      unsigned long physical)
{
	struct vm_area_struct *vma;
	unsigned long va;

	if (svm_pagetable_reverse_lookup(mm->svm_pagetable, physical, 1, &va))
		return NULL;
	vma = vma_lookup(mm, va);
	if (!vma || !vma->vm_region || nommu_vma_backing(vma, va) != physical)
		return NULL;
	return vma;
}

static int pmsav8_svm_pin_span(struct mm_struct *mm, struct mpu_rgn_info *bank,
			       unsigned int limit, unsigned long start, unsigned long size,
			       unsigned long permissions)
{
	unsigned long end;

	if (check_add_overflow(start, size, &end))
		return -EFAULT;
	while (start < end) {
		struct vm_area_struct *vma = pmsav8_svm_physical_vma(mm, start);
		unsigned long last;
		int ret;

		if (!vma || (vma->vm_flags & permissions) != permissions)
			return -EACCES;
		/* The exception return must write its frame without a COW fault. */
		if ((permissions & VM_WRITE) && svm_vma_cow(vma, vma->vm_start))
			return -EOPNOTSUPP;
		ret = pmsav8_svm_add_vma(bank, limit, vma);
		if (ret)
			return ret;
		last = nommu_vma_backing(vma, vma->vm_end);
		start = min(last, end);
	}
	return 0;
}

/* Callers hold mmap_lock and nommu_region_sem throughout snapshot construction. */
int pmsav8_svm_build_user(struct mm_struct *mm, const struct pt_regs *regs,
			  const struct pmsav8_svm_cache *cache, unsigned int limit,
			  struct mpu_rgn_info *bank)
{
	unsigned long start, size, pc = regs->ARM_pc & ~1UL;
	unsigned int i;
	int ret;

	mmap_assert_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	if (cache->used > MPU_MAX_REGIONS || !IS_ALIGNED(regs->ARM_sp, 4))
		return -EINVAL;
	memset(bank, 0, sizeof(*bank));
	arm_svm_table_user_bounds(mm->context.svm_table, &start, &size);
	ret = pmsav8_svm_add_user_region(bank, limit, start, start + size, VM_READ);
	if (ret)
		return ret;
	/* Pin both halves of an actual wide instruction, including a VMA boundary. */
	ret = pmsav8_svm_pin_span(mm, bank, limit, pc, 2, VM_EXEC);
	if (ret)
		return ret;
	if (__mem_to_opcode_thumb16(*(u16 *)pc) >= 0xe800) {
		if (check_add_overflow(pc, 2UL, &start))
			return -EFAULT;
		ret = pmsav8_svm_pin_span(mm, bank, limit, start, 2, VM_EXEC);
		if (ret)
			return ret;
	}
	/* Slow exit writes the basic hardware frame, plus optional alignment word. */
	size = 32 + (regs->ARM_sp & 4);
	if (check_sub_overflow(regs->ARM_sp, size, &start))
		return -EFAULT;
	ret = pmsav8_svm_pin_span(mm, bank, limit, start, size, VM_READ | VM_WRITE);
	if (ret)
		return ret;
	/* MRU entries are VAs only: revalidate every backing and permission on exit. */
	for (i = 0; i < cache->used; i++) {
		struct vm_area_struct *vma = vma_lookup(mm, cache->va[i]);

		if (vma)
			pmsav8_svm_add_vma(bank, limit, vma);
	}
	return 0;
}

int pmsav8_svm_refill_user(struct mm_struct *mm, struct pmsav8_svm_cache *cache,
			   unsigned long address, bool execute)
{
	struct vm_area_struct *vma;
	unsigned long va, physical;
	unsigned int i, used;
	int ret;

	mmap_assert_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	/* A failed historical repair must never become a different native alias. */
	ret = svm_pagetable_resolve_source(mm->svm_pagetable, address, 1, &va);
	if (!ret) {
		ret = svm_resolve_source_span(mm, address, 1, 0, false, &va, &physical);
		if (ret || physical != address)
			return ret ?: -ESTALE;
	} else if (ret != -ENOENT) {
		return ret;
	}
	vma = pmsav8_svm_physical_vma(mm, address);
	if (!vma || (vma->vm_flags & (VM_IO | VM_PFNMAP)) ||
	    !(vma->vm_flags & (execute ? VM_EXEC : VM_READ | VM_WRITE)))
		return -EACCES;
	used = min_t(unsigned int, cache->used, MPU_MAX_REGIONS);
	for (i = 0; i < used; i++)
		if (cache->va[i] == vma->vm_start)
			break;
	if (i == used && used < MPU_MAX_REGIONS)
		used++;
	/* A full cache discards its oldest candidate, not a pinned return span. */
	for (i = min(i, (unsigned int)MPU_MAX_REGIONS - 1); i > 0; i--)
		cache->va[i] = cache->va[i - 1];
	cache->va[0] = vma->vm_start;
	cache->used = used;
	return 0;
}

/*
 * IRQs are off on entry. Revalidate per-thread VA candidates with sleeping
 * locks, then keep IRQs off from publication through exception return on UP.
 * Fast IRQ return only reinstalls the already validated snapshot.
 */
void pmsav8_svm_prepare_user(void)
{
	struct mm_struct *mm = current->mm;
	struct mpu_rgn_info bank;
	int ret;

	if (!mm || !mm->context.svm_table || signal_pending(current)) {
		pmsav8_user_mm = NULL;
		return;
	}
	local_irq_enable();
	mmap_read_lock(mm);
	down_read(&nommu_region_sem);
	ret = pmsav8_svm_build_user(mm, task_pt_regs(current),
				    &current_thread_info()->svm_mpu_cache,
				    pmsav8_kernel_regions, &bank);
	local_irq_disable();
	if (!ret) {
		pmsav8_user_bank = bank;
		pmsav8_user_mm = mm;
	} else {
		pmsav8_user_mm = NULL;
	}
	up_read(&nommu_region_sem);
	mmap_read_unlock(mm);
	if (ret) {
		pr_warn_ratelimited("ARM SVM user MPU preparation failed: %d\n", ret);
		force_exit_sig(SIGSEGV);
	}
}

void pmsav8_svm_switch_to_user(void)
{
	if (!pmsav8_user_mm || pmsav8_user_mm != current->mm)
		return;
	pmsav8_svm_install(&pmsav8_user_bank,
			   MPU_CTRL_PRIVDEFENA | MPU_CTRL_ENABLE);
	WRITE_ONCE(pmsav8_svm_user_committed, 1);
}

void __noreturn pmsav8_svm_bad_frame(u32 status, unsigned long exc_return)
{
	pmsav8_svm_switch_to_kernel();
	panic("ARM SVM MPU stacking fault: CFSR=%08x EXC_RETURN=%08lx",
	      status, exc_return);
}

void pmsav8_svm_fault(struct pt_regs *regs, unsigned long exc_return)
{
	u32 status = readl_relaxed(BASEADDR_V7M_SCB + 0x28);
	unsigned long address = regs->ARM_pc;
	unsigned long start, size;
	struct vm_area_struct *vma;
	int code = SEGV_MAPERR;
	bool miss;

	/* A stacking/unstacking fault has no trustworthy exception frame. */
	if (!(status & 3) || (status & 0x38) || !user_mode(regs) ||
	    (exc_return & 0xc) != 0xc || !current->mm ||
	    !current->mm->context.svm_table)
		panic("ARM SVM kernel MPU fault: CFSR=%08x EXC_RETURN=%08lx",
		      status, exc_return);
	if ((status & 0x83) == 0x82)
		address = readl_relaxed(BASEADDR_V7M_SCB + 0x34);
	/* Capture the faulting user bank before enabling IRQs or scheduling. */
	miss = pmsav8_user_mm == current->mm &&
		!pmsav8_svm_bank_contains(&pmsav8_user_bank, address);
	writel_relaxed(status & 0xff, BASEADDR_V7M_SCB + 0x28);
	local_irq_enable();
	if ((status & 0x83) == 0x82) {
		bool claimed = false;
		int ret = miss ? -EOPNOTSUPP :
			arm_svm_emulate_cow(current->mm, regs, address, &claimed);

		if (!ret || (!claimed && !arm_svm_emulate_user(current->mm, regs, address))) {
			local_irq_disable();
			return;
		}
		/* A claimed COW failure cannot become historical repair or RW refill. */
		if (claimed)
			goto signal_fault;
	}
	if ((status & 3) == 1 && !arm_svm_repair_exec(current->mm, regs)) {
		local_irq_disable();
		return;
	}
	if (miss && ((status & 0x83) == 0x82 || (status & 3) == 1)) {
		struct mpu_rgn_info refill_bank;
		int ret;

		mmap_read_lock(current->mm);
		down_read(&nommu_region_sem);
		ret = pmsav8_svm_refill_user(current->mm,
					     &current_thread_info()->svm_mpu_cache,
					     address, (status & 3) == 1);
		/* An overlap or slot shortage must fail, rather than retry forever. */
		if (!ret)
			ret = pmsav8_svm_build_user(current->mm, regs,
						    &current_thread_info()->svm_mpu_cache,
						    pmsav8_kernel_regions, &refill_bank);
		if (!ret && !pmsav8_svm_bank_contains(&refill_bank, address))
			ret = -EACCES;
		up_read(&nommu_region_sem);
		mmap_read_unlock(current->mm);
		if (!ret) {
			local_irq_disable();
			return;
		}
	}
signal_fault:
	if ((status & 0x83) == 0x82)
		svm_note_translation_unrepairable();
	mmap_read_lock(current->mm);
	{
		unsigned long va;

		if (svm_user_address(current->mm, address)) {
			if (vma_lookup(current->mm, address))
				code = SEGV_ACCERR;
		} else if (!svm_pagetable_reverse_lookup(current->mm->svm_pagetable,
						  address, 1, &va)) {
			vma = vma_lookup(current->mm, va);
			if (vma)
				code = SEGV_ACCERR;
		}
	}
	arm_svm_table_user_bounds(current->mm->context.svm_table, &start, &size);
	if (address >= start && address - start < size)
		code = SEGV_ACCERR;
	mmap_read_unlock(current->mm);
	force_sig_fault(SIGSEGV, code, (void __user *)address);
	local_irq_disable();
}

#endif

static __init bool is_region_fixed(int number)
{
	switch (number) {
	case PMSAv8_XIP_REGION:
	case PMSAv8_KERNEL_REGION:
		return true;
	default:
		return false;
	}
}

void __init pmsav8_adjust_lowmem_bounds(void)
{
	phys_addr_t mem_end;
	phys_addr_t reg_start, reg_end;
	bool first = true;
	u64 i;

	for_each_mem_range(i, &reg_start, &reg_end) {
		if (first) {
			phys_addr_t phys_offset = PHYS_OFFSET;

			/*
			 * Initially only use memory continuous from
			 * PHYS_OFFSET */
			if (reg_start != phys_offset)
				panic("First memory bank must be contiguous from PHYS_OFFSET");
			mem_end = reg_end;
			first = false;
		} else {
			/*
			 * memblock auto merges contiguous blocks, remove
			 * all blocks afterwards in one go (we can't remove
			 * blocks separately while iterating)
			 */
			pr_notice("Ignoring RAM after %pa, memory at %pa ignored\n",
				  &mem_end, &reg_start);
			memblock_remove(reg_start, 0 - reg_start);
			break;
		}
	}
}

static int __init __mpu_max_regions(void)
{
	static int max_regions;
	u32 mpuir;

	if (max_regions)
		return max_regions;

	mpuir = read_cpuid_mputype();

	max_regions  = (mpuir & MPUIR_DREGION_SZMASK) >> MPUIR_DREGION;

	return max_regions;
}

static int __init __pmsav8_setup_region(unsigned int number, u32 bar, u32 lar)
{
	/* MPUIR reports a count; the last valid region is count - 1. */
	if (number >= mpu_max_regions
	    || number >= MPU_MAX_REGIONS)
		return -ENOENT;

	dsb();
	prsel_write(number);
	isb();
	prbar_write(bar);
	prlar_write(lar);

	mpu_rgn_info.rgns[number].prbar = bar;
	mpu_rgn_info.rgns[number].prlar = lar;

	mpu_rgn_info.used++;

	return 0;
}

static int __init pmsav8_setup_ram(unsigned int number, phys_addr_t start,phys_addr_t end)
{
	u32 bar, lar;

	if (is_region_fixed(number))
		return -EINVAL;

	bar = start;
	lar = (end - 1) & ~(PMSAv8_MINALIGN - 1);

	bar |= PMSAv8_AP_PL1RW_PL0RW | PMSAv8_RGN_SHARED;
	lar |= PMSAv8_LAR_IDX(PMSAv8_RGN_NORMAL) | PMSAv8_LAR_EN;

	return __pmsav8_setup_region(number, bar, lar);
}

static int __init pmsav8_setup_io(unsigned int number, phys_addr_t start,phys_addr_t end)
{
	u32 bar, lar;

	if (is_region_fixed(number))
		return -EINVAL;

	bar = start;
	lar = (end - 1) & ~(PMSAv8_MINALIGN - 1);

	bar |= PMSAv8_AP_PL1RW_PL0RW | PMSAv8_RGN_SHARED | PMSAv8_BAR_XN;
	lar |= PMSAv8_LAR_IDX(PMSAv8_RGN_DEVICE_nGnRnE) | PMSAv8_LAR_EN;

	return __pmsav8_setup_region(number, bar, lar);
}

static int __init pmsav8_setup_fixed(unsigned int number, phys_addr_t start,phys_addr_t end)
{
	u32 bar, lar;

	if (!is_region_fixed(number))
		return -EINVAL;

	bar = start;
	lar = (end - 1) & ~(PMSAv8_MINALIGN - 1);

	bar |= PMSAv8_AP_PL1RW_PL0NA | PMSAv8_RGN_SHARED;
	lar |= PMSAv8_LAR_IDX(PMSAv8_RGN_NORMAL) | PMSAv8_LAR_EN;

	prsel_write(number);
	isb();

	if (prbar_read() != bar || prlar_read() != lar)
		return -EINVAL;

	/* Reserved region was set up early, we just need a record for secondaries */
	mpu_rgn_info.rgns[number].prbar = bar;
	mpu_rgn_info.rgns[number].prlar = lar;

	mpu_rgn_info.used++;

	return 0;
}

#ifndef CONFIG_CPU_V7M
static int __init pmsav8_setup_vector(unsigned int number, phys_addr_t start,phys_addr_t end)
{
	u32 bar, lar;

	if (number == PMSAv8_KERNEL_REGION)
		return -EINVAL;

	bar = start;
	lar = (end - 1) & ~(PMSAv8_MINALIGN - 1);

	bar |= PMSAv8_AP_PL1RW_PL0NA | PMSAv8_RGN_SHARED;
	lar |= PMSAv8_LAR_IDX(PMSAv8_RGN_NORMAL) | PMSAv8_LAR_EN;

	return __pmsav8_setup_region(number, bar, lar);
}
#endif

void __init pmsav8_setup(void)
{
	int i, err = 0;
	int region = PMSAv8_KERNEL_REGION;

	/* How many regions are supported ? */
	mpu_max_regions = __mpu_max_regions();

	/* RAM: single chunk of memory */
	add_range(mem,  ARRAY_SIZE(mem), 0,  memblock.memory.regions[0].base,
		  memblock.memory.regions[0].base + memblock.memory.regions[0].size);

	/* IO: cover full 4G range */
	add_range(io, ARRAY_SIZE(io), 0, 0, 0xffffffff);

	/* RAM and IO: exclude kernel */
	subtract_range(mem, ARRAY_SIZE(mem), __pa(KERNEL_START), __pa(KERNEL_END));
	subtract_range(io, ARRAY_SIZE(io),  __pa(KERNEL_START), __pa(KERNEL_END));

#ifdef CONFIG_XIP_KERNEL
	/* RAM and IO: exclude xip */
	subtract_range(mem, ARRAY_SIZE(mem), CONFIG_XIP_PHYS_ADDR, __pa(_exiprom));
	subtract_range(io, ARRAY_SIZE(io), CONFIG_XIP_PHYS_ADDR, __pa(_exiprom));
#endif

#ifndef CONFIG_CPU_V7M
	/* RAM and IO: exclude vectors */
	subtract_range(mem, ARRAY_SIZE(mem),  vectors_base, vectors_base + 2 * PAGE_SIZE);
	subtract_range(io, ARRAY_SIZE(io),  vectors_base, vectors_base + 2 * PAGE_SIZE);
#endif
	/* IO: exclude RAM */
	for (i = 0; i < ARRAY_SIZE(mem); i++)
		subtract_range(io, ARRAY_SIZE(io), mem[i].start, mem[i].end);

	/* Now program MPU */

#ifdef CONFIG_XIP_KERNEL
	/* ROM */
	err |= pmsav8_setup_fixed(PMSAv8_XIP_REGION, CONFIG_XIP_PHYS_ADDR, __pa(_exiprom));
#endif
	/* Kernel */
	err |= pmsav8_setup_fixed(region++, __pa(KERNEL_START), __pa(KERNEL_END));


	/* IO */
	for (i = 0; i < ARRAY_SIZE(io); i++) {
		if (!io[i].end)
			continue;

		err |= pmsav8_setup_io(region++, io[i].start, io[i].end);
	}

	/* RAM */
	for (i = 0; i < ARRAY_SIZE(mem); i++) {
		if (!mem[i].end)
			continue;

		err |= pmsav8_setup_ram(region++, mem[i].start, mem[i].end);
	}

	/* Vectors */
#ifndef CONFIG_CPU_V7M
	err |= pmsav8_setup_vector(region++, vectors_base, vectors_base + 2 * PAGE_SIZE);
#endif
	if (err)
		pr_warn("MPU region initialization failure! %d", err);
	else
		pr_info("Using ARM PMSAv8 Compliant MPU. Used %d of %d regions\n",
			mpu_rgn_info.used, mpu_max_regions);

#ifdef CONFIG_ARM_SVM_TABLE
	if (err || !mpu_max_regions || mpu_max_regions > MPU_MAX_REGIONS)
		panic("ARM SVM requires a complete PMSAv8 kernel MPU bank");
	pmsav8_kernel_regions = mpu_max_regions;
	pmsav8_kernel_ctrl = readl_relaxed(BASEADDR_V7M_SCB + MPU_CTRL);
	pmsav8_svm_switch_to_kernel();
	/* User faults run at the same schedulable priority as SVC/PendSV. */
	writel_relaxed((readl_relaxed(BASEADDR_V7M_SCB + V7M_SCB_SHPR1) & ~0xff) |
		      0x80, BASEADDR_V7M_SCB + V7M_SCB_SHPR1);
#endif
}
