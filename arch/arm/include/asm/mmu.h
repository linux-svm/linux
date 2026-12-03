/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __ARM_MMU_H
#define __ARM_MMU_H

#ifdef CONFIG_MMU

#ifdef CONFIG_ARM_MPU_TRANSPARENT_EXPAND
#include <linux/types.h>
#include <asm/mpu.h>
#endif

typedef struct {
#ifdef CONFIG_CPU_HAS_ASID
	atomic64_t	id;
#else
	int		switch_pending;
#endif
	atomic_t	vmalloc_seq;
	unsigned long	sigpage;
#ifdef CONFIG_VDSO
	unsigned long	vdso;
#endif
#ifdef CONFIG_BINFMT_ELF_FDPIC
	unsigned long	exec_fdpic_loadmap;
	unsigned long	interp_fdpic_loadmap;
#endif
#ifdef CONFIG_ARM_MPU_TRANSPARENT_EXPAND
	/*
	 * The per-process MPU (arch/arm/mm/pmsa-v8-user.c): every region of
	 * the mm, by physical address and most recently used first, without a
	 * lock (see the top of pmsa-v8-user.c).  pmsav8_hw_table caches the
	 * user table built from the LRU; pmsav8_regions_changed says it must be
	 * built again.
	 */
	struct rb_root	pmsav8_region_tree;
	struct list_head pmsav8_region_lru;
	bool		pmsav8_regions_changed;
	struct pmsav8_hw_table pmsav8_hw_table;
#ifdef CONFIG_SVM_HARDWARE_PROTECTION
	u32		*svm_walk_root;
	unsigned long	svm_walk_generation;
#endif
#endif
} mm_context_t;

#ifdef CONFIG_CPU_HAS_ASID
#define ASID_BITS	8
#define ASID_MASK	((~0ULL) << ASID_BITS)
#define ASID(mm)	((unsigned int)((mm)->context.id.counter & ~ASID_MASK))
#else
#define ASID(mm)	(0)
#endif

#else

/*
 * From nommu.h:
 *  Copyright (C) 2002, David McCullough <davidm@snapgear.com>
 *  modified for 2.6 by Hyok S. Choi <hyok.choi@samsung.com>
 */
typedef struct {
	unsigned long	end_brk;
#ifdef CONFIG_ARM_SVM_TABLE
	struct arm_svm_table *svm_table;
	/* Successful inherited-source repairs belonging to this address space. */
	atomic_t svm_translations_ok;
#endif
#ifdef CONFIG_BINFMT_ELF_FDPIC
	unsigned long	exec_fdpic_loadmap;
	unsigned long	interp_fdpic_loadmap;
#endif
} mm_context_t;

#endif

#endif
