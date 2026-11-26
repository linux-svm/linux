// SPDX-License-Identifier: GPL-2.0
#include <linux/mm.h>
#include <linux/pagewalk.h>
#include <linux/slab.h>
#include <mem.h>
#include <nommu-svm.h>
#include <os.h>
#include "sas-alias.h"

struct alias_pte {
	struct page *page;
	bool read;
	bool write;
	bool exec;
};

static int uml_svm_alias_pte(pte_t *ptep, unsigned long addr,
			     unsigned long next, struct mm_walk *walk)
{
	struct alias_pte *alias = walk->private;
	pte_t pte = ptep_get(ptep);
	struct page *page;

	if (!pte_present(pte))
		return 0;

	page = vm_normal_page(walk->vma, addr, pte);
	if (!page && is_zero_pfn(pte_pfn(pte)))
		page = pte_page(pte);
	if (!page)
		return -EOPNOTSUPP;

	get_page(page);
	alias->page = page;
	alias->read = pte_young(pte) && pte_read(pte);
	alias->write = pte_young(pte) && pte_dirty(pte) && pte_write(pte);
	alias->exec = pte_exec(pte);
	return 0;
}

static const struct mm_walk_ops uml_svm_alias_walk_ops = {
	.pte_entry = uml_svm_alias_pte,
	.walk_lock = PGWALK_RDLOCK,
};

/*
 * Serialize callers across the active window and hold mmap_lock when passing
 * a VMA. The walk takes the PTE lock for the snapshot, then releases it before
 * we change the host mapping. The slot owns the snapshot's page reference
 * until the host mapping has been replaced.
 */
static int uml_svm_alias_sync(struct vm_area_struct *vma, unsigned long addr,
		       struct page **slot)
{
	struct alias_pte pte = {};
	struct page *old = *slot;
	unsigned long alias;
	unsigned long long offset;
	int fd, ret;

	if (WARN_ON_ONCE(!PAGE_ALIGNED(addr) || addr < UM_NOMMU_SVM_VA_BASE ||
			 addr - UM_NOMMU_SVM_VA_BASE >= SVM_PT_SPAN))
		return -EINVAL;
	might_sleep();

	if (vma) {
		ret = walk_page_range_vma(vma, addr, addr + PAGE_SIZE,
					  &uml_svm_alias_walk_ops, &pte);
		if (ret)
			goto fail;
	}

	alias = addr + SVM_PT_SPAN;
	if (pte.page) {
		fd = phys_mapping(page_to_phys(pte.page), &offset);
		if (fd < 0) {
			ret = -EOPNOTSUPP;
			goto fail;
		}
		ret = os_map_memory_file((void *)alias, fd, offset, PAGE_SIZE,
					 pte.read, pte.write, pte.exec);
	} else if (old) {
		ret = os_reserve_memory((void *)alias, PAGE_SIZE, 1);
	} else {
		return 0;
	}
	if (ret)
		goto fail;

	*slot = pte.page;
	if (old)
		put_page(old);
	return 0;

fail:
	if (pte.page)
		put_page(pte.page);
	return ret;
}

struct sas_table_leaf {
	unsigned long *entries;
	struct page *backing[SVM_PT_LEVEL_ENTRIES];
};

/* The reserved windows show the translation table of the running mm. */
static unsigned long *sas_root;
static struct sas_table_leaf *sas_leaves[SVM_PT_LEVEL_ENTRIES];

static int sas_map_table_page(unsigned long addr, unsigned long **entries)
{
	unsigned long long offset;
	unsigned long page;
	int fd, ret;

	page = get_zeroed_page(GFP_KERNEL);
	if (!page)
		return -ENOMEM;
	fd = phys_mapping(__pa(page), &offset);
	if (fd < 0)
		ret = -EOPNOTSUPP;
	else
		ret = os_map_memory_file((void *)addr, fd, offset, PAGE_SIZE,
					 1, 0, 0);
	if (ret) {
		free_page(page);
		return ret;
	}

	*entries = (unsigned long *)page;
	return 0;
}

int uml_svm_alias_prepare(void)
{
	void *table = (void *)UM_NOMMU_SVM_TABLE_START;
	void *alias = (void *)UM_NOMMU_SVM_ALIAS_BASE;
	int ret;

	if (sas_root)
		return 0;

	ret = os_reserve_memory(table, UM_NOMMU_SVM_TABLE_BYTES, 0);
	if (ret)
		return ret;
	ret = os_reserve_memory(alias, SVM_PT_SPAN, 0);
	if (ret)
		goto unmap_table;
	ret = sas_map_table_page(UM_NOMMU_SVM_TABLE_START, &sas_root);
	if (!ret)
		return 0;

	os_unmap_memory(alias, SVM_PT_SPAN);
unmap_table:
	os_unmap_memory(table, UM_NOMMU_SVM_TABLE_BYTES);
	return ret;
}

static int sas_prepare_leaf(unsigned int index)
{
	struct sas_table_leaf *leaf;
	unsigned long addr;
	int ret;

	if (sas_leaves[index])
		return 0;

	ret = uml_svm_alias_prepare();
	if (ret)
		return ret;

	leaf = kzalloc_obj(*leaf);
	if (!leaf)
		return -ENOMEM;
	addr = UM_NOMMU_SVM_TABLE_START + (index + 1) * PAGE_SIZE;
	ret = sas_map_table_page(addr, &leaf->entries);
	if (ret) {
		kfree(leaf);
		return ret;
	}

	sas_leaves[index] = leaf;
	/* Publish the root entry only after installing its read-only leaf. */
	smp_store_release(&sas_root[index], addr | SVM_PT_VALID);
	return 0;
}

/*
 * The caller holds mmap_lock and serializes the active windows. Pages that
 * lost their VMA must still be processed, as the old alias may hold a ref.
 */
int uml_svm_alias_sync_range(struct mm_struct *mm, unsigned long start,
			     unsigned long end)
{
	struct vm_area_struct *vma;
	unsigned long addr, offset;
	unsigned int i, j;
	int ret;

	mmap_assert_locked(mm);
	start = max_t(unsigned long, start, UM_NOMMU_SVM_VA_BASE);
	end = min_t(unsigned long, end, UM_NOMMU_SVM_ALIAS_BASE);
	if (start >= end)
		return 0;

	vma = find_vma(mm, start);
	for (addr = start; addr < end; addr += PAGE_SIZE) {
		struct sas_table_leaf *leaf;
		struct vm_area_struct *cover;
		unsigned long entry = 0;

		if (vma && addr >= vma->vm_end)
			vma = find_vma(mm, addr);
		cover = vma && addr >= vma->vm_start ? vma : NULL;
		offset = addr - UM_NOMMU_SVM_VA_BASE;
		i = offset >> SVM_PT_L1_SHIFT;
		j = (offset >> PAGE_SHIFT) & SVM_PT_INDEX_MASK;
		leaf = sas_leaves[i];
		if (!leaf && !cover)
			continue;
		if (!leaf) {
			ret = sas_prepare_leaf(i);
			if (ret)
				return ret;
			leaf = sas_leaves[i];
		}
		ret = uml_svm_alias_sync(cover, addr, &leaf->backing[j]);
		if (ret)
			return ret;
		/*
		 * The legacy walker rejects a missing entry before accessing it.
		 * A permitted VMA without a resident PTE translates to a reserved
		 * host slot, where the access enters the common MM fault path.
		 */
		if (leaf->backing[j] ||
		    (cover && (cover->vm_flags & (VM_READ | VM_WRITE | VM_EXEC))))
			entry = (addr + SVM_PT_SPAN) | SVM_PT_VALID;
		WRITE_ONCE(leaf->entries[j], entry);
	}

	return 0;
}

int uml_svm_alias_reset(void)
{
	unsigned int i, j;
	int ret;

	if (!sas_root)
		return 0;
	ret = os_reserve_memory((void *)UM_NOMMU_SVM_ALIAS_BASE, SVM_PT_SPAN, 1);
	if (ret)
		return ret;

	for (i = 0; i < SVM_PT_LEVEL_ENTRIES; i++) {
		struct sas_table_leaf *leaf = sas_leaves[i];

		if (!leaf)
			continue;
		memset(leaf->entries, 0, PAGE_SIZE);
		for (j = 0; j < SVM_PT_LEVEL_ENTRIES; j++) {
			if (!leaf->backing[j])
				continue;
			put_page(leaf->backing[j]);
			leaf->backing[j] = NULL;
		}
	}
	return 0;
}
