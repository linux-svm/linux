// SPDX-License-Identifier: GPL-2.0
/*
 * CONFIG_SVM: the user side of an mm whose page tables no hardware
 * walks (Cortex-M, SVM direction A).
 *
 * The kernel side is unchanged from !MMU (nommu.c): the kernel runs on
 * physical addresses, ioremap() is the identity, there are no kernel page
 * tables.  This file holds what the generic mm needs for USER page tables:
 * page protections, page copy and clear, and the flush hooks that stand in
 * for a TLB.
 */
#include <linux/mm.h>
#include <linux/highmem.h>
#include <linux/pagemap.h>
#include <linux/string.h>

#include <linux/memblock.h>
#include <linux/io.h>

#include <asm/cacheflush.h>
#include <asm/fixmap.h>
#include <asm/mach/arch.h>
#include <asm/mmu_context.h>
#include <linux/svm_hwprot.h>
#include <asm/mpu.h>
#include <asm/pgalloc.h>
#include <asm/setup.h>
#include <asm/svm-user-walk.h>
#include <asm/page.h>
#include <asm/pgtable.h>
#include <asm/tlbflush.h>

#include "mm.h"
#ifdef CONFIG_ARM_MPU_TRANSPARENT_EXPAND
#include "pmsa-v8.h"
#endif

/*
 * User pages are reached through their physical address, so copy and clear
 * need no per-colour kernel mapping.
 */
void softmmu_clear_user_highpage(struct page *page, unsigned long vaddr)
{
	clear_page(page_address(page));
}

void softmmu_copy_user_highpage(struct page *to, struct page *from,
				unsigned long vaddr, struct vm_area_struct *vma)
{
	copy_page(page_address(to), page_address(from));
}

/*
 * The page table is 10/10/12 with Linux PTEs only (asm/pgtable-2level.h).
 * Without hardware protection user code walks it as it is: a pgd entry is
 * the PTE page's PA plus low bits, and a page is reachable once its PTE is
 * present and young, and writable once it is also writable and dirty.
 */
void cpu_v7m_set_pte_ext(pte_t *ptep, pte_t pte, unsigned int ext)
{
	WRITE_ONCE(*ptep, pte);
}

void set_ptes(struct mm_struct *mm, unsigned long addr,
	      pte_t *ptep, pte_t pteval, unsigned int nr)
{
	/* TODO(soft-mmu): I/D cache sync for a newly executable page. */
	for (;;) {
		if (mm != &init_mm) {
			if (pte_val(ptep_get(ptep)) != pte_val(pteval))
				arm_svm_user_walk_invalidate(mm);
			svm_hwprot_update(mm, addr, ptep_get(ptep), pteval);
		}
		set_pte_ext(ptep, pteval, 0);
		if (--nr == 0)
			break;
		ptep++;
		addr += PAGE_SIZE;
		pteval = pte_next_pfn(pteval);
	}
}

pgprot_t pgprot_user = __pgprot(L_PTE_PRESENT | L_PTE_YOUNG);
pgprot_t pgprot_kernel = __pgprot(L_PTE_PRESENT | L_PTE_YOUNG | L_PTE_DIRTY);
pmdval_t user_pmd_table = _PAGE_USER_TABLE;

static pgprot_t protection_map[16] __ro_after_init = {
	[VM_NONE]					= __PAGE_NONE,
	[VM_READ]					= __PAGE_READONLY,
	[VM_WRITE]					= __PAGE_COPY,
	[VM_WRITE | VM_READ]				= __PAGE_COPY,
	[VM_EXEC]					= __PAGE_READONLY_EXEC,
	[VM_EXEC | VM_READ]				= __PAGE_READONLY_EXEC,
	[VM_EXEC | VM_WRITE]				= __PAGE_COPY_EXEC,
	[VM_EXEC | VM_WRITE | VM_READ]			= __PAGE_COPY_EXEC,
	[VM_SHARED]					= __PAGE_NONE,
	[VM_SHARED | VM_READ]				= __PAGE_READONLY,
	[VM_SHARED | VM_WRITE]				= __PAGE_SHARED,
	[VM_SHARED | VM_WRITE | VM_READ]		= __PAGE_SHARED,
	[VM_SHARED | VM_EXEC]				= __PAGE_READONLY_EXEC,
	[VM_SHARED | VM_EXEC | VM_READ]			= __PAGE_READONLY_EXEC,
	[VM_SHARED | VM_EXEC | VM_WRITE]		= __PAGE_SHARED_EXEC,
	[VM_SHARED | VM_EXEC | VM_WRITE | VM_READ]	= __PAGE_SHARED_EXEC
};
DECLARE_VM_GET_PAGE_PROT

/*
 * init_mm needs a pgd, and pgd_alloc() copies the "kernel" entries from it.
 * The kernel maps nothing through page tables, so it stays empty.
 */
pgd_t swapper_pg_dir[PTRS_PER_PGD];

/* Things the hardware-MMU files provide and the rest of arch/arm expects. */
long long arch_phys_to_idmap_offset __ro_after_init;

void __check_vmalloc_seq(struct mm_struct *mm)
{
}

void __init init_default_cache_policy(unsigned long pmd)
{
}

void __init early_mm_init(const struct machine_desc *mdesc)
{
}

/* TODO(soft-mmu): no fixmap; early_ioremap() must become the identity. */
void __init early_fixmap_init(void)
{
}

void __init early_ioremap_init(void);
void __init early_ioremap_init(void)
{
}

void __set_fixmap(enum fixed_addresses idx, phys_addr_t phys, pgprot_t prot)
{
}

bool arch_memremap_can_ram_remap(resource_size_t offset, size_t size,
				 unsigned long flags)
{
	return memblock_is_map_memory(offset);
}

/* One address space, no cache aliases between user and kernel views. */
void __flush_anon_page(struct vm_area_struct *vma, struct page *page,
		       unsigned long vmaddr);
void __flush_anon_page(struct vm_area_struct *vma, struct page *page,
		       unsigned long vmaddr)
{
}
