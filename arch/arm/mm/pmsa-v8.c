/*
 * Based on linux/arch/arm/pmsa-v7.c
 *
 * ARM PMSAv8 supporting functions.
 */

#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/memblock.h>
#include <linux/range.h>

#include <asm/cputype.h>
#include <asm/mpu.h>
#include <asm/page.h>
#include <asm/sections.h>

#include "mm.h"
#include "pmsa-v8.h"

static struct range __initdata io[MPU_MAX_REGIONS];
static struct range __initdata mem[MPU_MAX_REGIONS];

/* Not __initdata (unlike upstream): the per-mm region manager reads it at run time. */
unsigned int mpu_max_regions;
/* True only when pmsav8_setup() carved the kernel range out (A-profile, no transparent expand). */
static bool kernel_region_subtracted __ro_after_init;

bool pmsav8_keep_initmem(void)
{
	return kernel_region_subtracted;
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

static unsigned int __initdata mpu_max_regions_cap;

static int __init early_mpu_max_regions(char *p)
{
	unsigned int value;

	if (p && !kstrtouint(p, 0, &value))
		mpu_max_regions_cap = value;

	return 0;
}
early_param("mpu_max_regions", early_mpu_max_regions);

static int __init __mpu_max_regions(void)
{
	static int max_regions;
	u32 mpuir;

	if (max_regions)
		return max_regions;

	mpuir = read_cpuid_mputype();

	max_regions  = (mpuir & MPUIR_DREGION_SZMASK) >> MPUIR_DREGION;
	/*
	 * A user access must find its region still installed after the exit
	 * keeps SP and PC: up to two data regions (an access across a page
	 * boundary), SP's and PC's.
	 */
	if (IS_ENABLED(CONFIG_ARM_MPU_TRANSPARENT_EXPAND) && mpu_max_regions_cap)
		mpu_max_regions_cap = max(mpu_max_regions_cap, 4U);
	if (mpu_max_regions_cap && mpu_max_regions_cap < max_regions) {
		pr_warn("mpu: artificial cap: using %u of %d hardware regions (mpu_max_regions=%u)\n",
			mpu_max_regions_cap, max_regions, mpu_max_regions_cap);
		max_regions = mpu_max_regions_cap;
	}

	return max_regions;
}

/* The table the MPU holds while the kernel runs; built once by pmsav8_setup(). */
static struct pmsav8_hw_table pmsav8_kernel_hw_table;

/*
 * "Is a user MPU table installed right now?"  Set by switch_to_user(), cleared
 * by switch_to_kernel().  Exception entry (entry-v7m.S) snapshots it into the
 * new frame before it switches to the kernel table, and a nested return
 * restores the user table only when its own snapshot is non-zero.
 * UP only: a plain global, although the MPU is per-CPU state.
 */
unsigned int pmsav8_user_installed;

/*
 * With the per-process MPU, user code reaches RAM and IO only through the
 * regions of its mm (pmsa-v8-user.c); without it, user code may access both.
 */
#ifdef CONFIG_ARM_MPU_TRANSPARENT_EXPAND
#define PMSAv8_AP_KERNEL_RW	PMSAv8_AP_PL1RW_PL0NA
#else
#define PMSAv8_AP_KERNEL_RW	PMSAv8_AP_PL1RW_PL0RW
#endif

/* Add [start, end) to the kernel table: RBAR bits @attr, memory type @type. */
static int __init pmsav8_kernel_add(phys_addr_t start, phys_addr_t end,
				    u32 attr, unsigned int type)
{
	unsigned int i;

	for (i = 0; i < mpu_max_regions; i++)
		if (!pmsav8_kernel_hw_table.regs[i].rlar)
			break;
	if (i >= mpu_max_regions)
		return -ENOENT;

	pmsav8_kernel_hw_table.regs[i].rbar = start | attr | PMSAv8_RGN_SHARED;
	pmsav8_kernel_hw_table.regs[i].rlar =
		((end - 1) & ~(PMSAv8_MINALIGN - 1)) |
		PMSAv8_LAR_IDX(type) | PMSAv8_LAR_EN;

	mpu_rgn_info.rgns[i].prbar = pmsav8_kernel_hw_table.regs[i].rbar;
	mpu_rgn_info.rgns[i].prlar = pmsav8_kernel_hw_table.regs[i].rlar;
	mpu_rgn_info.used++;
	return 0;
}

/* Write @region_table to the MPU, with the MPU off meanwhile. */
void pmsav8_switch_to(struct pmsav8_hw_table *region_table)
{
	unsigned long flags;

	if (!mpu_max_regions)
		return;

	/* IRQs off: a nested exception must not reprogram a half-written MPU. */
	local_irq_save(flags);
	pctrl_write(0);
	dsb();
	isb();
	pmsav8_write_regions(region_table, mpu_max_regions);
	/* Debug only: verifies, repairs or panics -- CTRL is still 0 here. */
	pmsav8_readback(region_table, mpu_max_regions);
	pctrl_write(MPU_CTRL_PRIVDEFENA | MPU_CTRL_ENABLE);
	dsb();
	isb();
	local_irq_restore(flags);
}

#if defined(CONFIG_XIP_KERNEL) || defined(CONFIG_ROOTFS_XIP)
/* The flash span: the XIP kernel image, the gap and the XIP rootfs. */
static void __init pmsav8_flash_range(phys_addr_t *start, phys_addr_t *end)
{
#ifdef CONFIG_XIP_KERNEL
	*start = CONFIG_XIP_PHYS_ADDR;
#else
	*start = CONFIG_ROOTFS_XIP_FLASH_BASE;
#endif
#ifdef CONFIG_ROOTFS_XIP
	*end = CONFIG_ROOTFS_XIP_FLASH_BASE + CONFIG_ROOTFS_XIP_FLASH_SIZE;
#else
	*end = __pa(_exiprom);
#endif
}
#endif

void __init pmsav8_setup(void)
{
	int i, err = 0;
#if defined(CONFIG_XIP_KERNEL) || defined(CONFIG_ROOTFS_XIP)
	phys_addr_t flash_start, flash_end;
#endif

	/* How many regions are supported ? */
	mpu_max_regions = __mpu_max_regions();

	memset(&mpu_rgn_info, 0, sizeof(mpu_rgn_info));

	/* RAM: single chunk of memory */
	add_range(mem,  ARRAY_SIZE(mem), 0,  memblock.memory.regions[0].base,
		  memblock.memory.regions[0].base + memblock.memory.regions[0].size);

	/* IO: cover full 4G range */
	add_range(io, ARRAY_SIZE(io), 0, 0, 0xffffffff);

#if !defined(CONFIG_ARM_MPU_TRANSPARENT_EXPAND) && !defined(CONFIG_CPU_V7M)
	/* RAM and IO: exclude kernel (A-profile only; on V7M user mmap shares the kernel's RAM) */
	subtract_range(mem, ARRAY_SIZE(mem), __pa(KERNEL_START), __pa(KERNEL_END));
	subtract_range(io, ARRAY_SIZE(io),  __pa(KERNEL_START), __pa(KERNEL_END));
	/* Do not later give pages from this PL0-inaccessible span to userspace. */
	kernel_region_subtracted = true;
#endif

#if defined(CONFIG_XIP_KERNEL) || defined(CONFIG_ROOTFS_XIP)
	/* Remove the XIP image, the gap and the rootfs as one span to save an IO region */
	pmsav8_flash_range(&flash_start, &flash_end);
	subtract_range(mem, ARRAY_SIZE(mem), flash_start, flash_end);
	subtract_range(io, ARRAY_SIZE(io), flash_start, flash_end);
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
	err |= pmsav8_kernel_add(CONFIG_XIP_PHYS_ADDR, __pa(_exiprom),
				 PMSAv8_AP_PL1RO_PL0NA, PMSAv8_RGN_NORMAL);
#endif

#if !defined(CONFIG_ARM_MPU_TRANSPARENT_EXPAND) && !defined(CONFIG_CPU_V7M)
	/* Kernel (v6.1 compatible: PL0NA fixed region, A-profile only) */
	err |= pmsav8_kernel_add(__pa(KERNEL_START), __pa(KERNEL_END),
				 PMSAv8_AP_PL1RW_PL0NA, PMSAv8_RGN_NORMAL);
#endif

	/* IO */
	for (i = 0; i < ARRAY_SIZE(io); i++) {
		if (!io[i].end)
			continue;

		err |= pmsav8_kernel_add(io[i].start, io[i].end,
					 PMSAv8_AP_KERNEL_RW | PMSAv8_BAR_XN,
					 PMSAv8_RGN_DEVICE_nGnRnE);
	}

	/* RAM */
	for (i = 0; i < ARRAY_SIZE(mem); i++) {
		if (!mem[i].end)
			continue;

		err |= pmsav8_kernel_add(mem[i].start, mem[i].end,
					 PMSAv8_AP_KERNEL_RW, PMSAv8_RGN_NORMAL);
	}

#ifdef CONFIG_ROOTFS_XIP
	/* Flash rootfs window: read-only, executable Normal memory. */
	err |= pmsav8_kernel_add(CONFIG_ROOTFS_XIP_FLASH_BASE,
				 CONFIG_ROOTFS_XIP_FLASH_BASE +
				 CONFIG_ROOTFS_XIP_FLASH_SIZE,
				 PMSAv8_AP_PL1RO_PL0RO, PMSAv8_RGN_NORMAL);
#endif

	/* Vectors */
#ifndef CONFIG_CPU_V7M
	err |= pmsav8_kernel_add(vectors_base, vectors_base + 2 * PAGE_SIZE,
				 PMSAv8_AP_PL1RW_PL0NA, PMSAv8_RGN_NORMAL);
#endif
	if (err)
		panic("MPU region initialization failure! %d", err);
	pr_info("Using ARM PMSAv8 Compliant MPU. Used %d of %d regions\n",
		mpu_rgn_info.used, mpu_max_regions);

	for (i = 0; i < mpu_max_regions; i++)
		pr_info("region[%d]: rbar=%08x, rlar=%08x\n", i,
			pmsav8_kernel_hw_table.regs[i].rbar,
			pmsav8_kernel_hw_table.regs[i].rlar);
	pmsav8_switch_to(&pmsav8_kernel_hw_table);
}

#ifdef CONFIG_ARM_MPU_TRANSPARENT_EXPAND
void pmsav8_switch_to_kernel(void)
{
	WRITE_ONCE(pmsav8_user_installed, 0);
	pmsav8_switch_to(&pmsav8_kernel_hw_table);
}
#endif /* CONFIG_ARM_MPU_TRANSPARENT_EXPAND */
