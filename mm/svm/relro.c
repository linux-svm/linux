// SPDX-License-Identifier: GPL-2.0-only
/* Exact immutable fork owners; independent of SHARE05's writable policy. */
#include <linux/mm.h>
#include <linux/mman.h>
#include <linux/mmap_lock.h>
#include <linux/overflow.h>
#include <linux/security.h>
#include <linux/slab.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_registry.h>
#include <linux/svm_relro.h>

#define SVM_RELRO_MAX 16

struct svm_relro_row {
	struct vm_region *region;
	unsigned long va, end, backing;
};

struct svm_relros {
	unsigned int count;
	struct svm_relro_row row[SVM_RELRO_MAX];
};

#ifdef CONFIG_ARM_SVM_TABLE_KUNIT_TEST
static struct mm_struct *svm_relro_fault_mm;
static enum svm_relro_test_fault svm_relro_fault_site;

void svm_relro_test_fail_next(struct mm_struct *mm, enum svm_relro_test_fault site)
{
	WRITE_ONCE(svm_relro_fault_site, site);
	WRITE_ONCE(svm_relro_fault_mm, mm);
}

static bool svm_relro_fail(struct mm_struct *mm, enum svm_relro_test_fault site)
{
	return READ_ONCE(svm_relro_fault_site) == site &&
		cmpxchg(&svm_relro_fault_mm, mm, NULL) == mm;
}
#else
static bool svm_relro_fail(struct mm_struct *mm, enum svm_relro_test_fault site)
{
	return false;
}
#endif

static bool svm_relro_identity(const struct svm_relro_row *row,
			       struct vm_area_struct *vma, unsigned long va,
			       unsigned long backing, unsigned long size)
{
	struct vm_region *region = vma->vm_region;

	return region && region == row->region && vma->svm_relro_sealed &&
		!(vma->vm_flags & (VM_WRITE | VM_MAYWRITE | VM_WIPEONFORK)) &&
		size && va >= row->va && va < row->end && size <= row->end - va &&
		region->vm_start == row->backing &&
		region->vm_end - region->vm_start == row->end - row->va &&
		region->vm_end == region->vm_top &&
		backing == row->backing + va - row->va;
}

bool svm_relro_adopt(struct vm_area_struct *vma, unsigned long va,
		     unsigned long backing, unsigned long size)
{
	struct svm_relros *rows = svm_pagetable_relros(vma->vm_mm->svm_pagetable);
	unsigned int i;

	mmap_assert_write_locked(vma->vm_mm);
	for (i = 0; rows && i < rows->count; i++)
		if (svm_relro_identity(&rows->row[i], vma, va, backing, size))
			return true;
	return false;
}

bool svm_relro_sealed(struct vm_area_struct *vma)
{
	return vma->svm_relro_sealed;
}

bool svm_relro_fork(struct vm_area_struct *vma)
{
	return svm_relro_adopt(vma, vma->vm_start,
			       nommu_vma_backing(vma, vma->vm_start),
			       vma->vm_end - vma->vm_start);
}

void svm_relro_destroy(struct svm_relros *rows)
{
	/* VMA ownership, never a row, retains the backing allocation. */
	kfree(rows);
}

void svm_relro_invalidate(struct svm_relros *rows, unsigned long va, size_t size)
{
	unsigned long end;
	unsigned int i = 0;

	if (!rows || !size)
		return;
	if (check_add_overflow(va, size, &end))
		end = ULONG_MAX;
	while (i < rows->count) {
		if (va < rows->row[i].end && rows->row[i].va < end)
			rows->row[i] = rows->row[--rows->count];
		else
			i++;
	}
}

static int svm_relro_validate(struct mm_struct *mm, unsigned long source,
			      unsigned long size, struct vm_area_struct **out)
{
	struct svm_pagetable *pt = mm->svm_pagetable;
	struct vm_area_struct *vma, *other;
	struct vm_region *region;
	unsigned long va, pa, offset, mapped, unique;
	int ret;

	VMA_ITERATOR(vmi, mm, 0);

	if (svm_user_address(mm, source)) {
		va = source;
	} else {
		ret = svm_resolve_current_backing_span(mm, source, size, &va);
		if (ret)
			return ret;
	}
	vma = vma_lookup(mm, va);
	if (!vma || !vma->vm_file || vma->vm_start != va ||
	    size != vma->vm_end - va || !(vma->vm_flags & VM_READ))
		return -ENOENT;
	region = vma->vm_region;
	if (!region || size != region->vm_end - region->vm_start ||
	    region->vm_end != region->vm_top ||
	    nommu_vma_backing(vma, va) != region->vm_start)
		return -ENOENT;
	if (!(vma->vm_flags & VM_MAPPED_COPY) ||
	    vma->vm_flags & (VM_SHARED | VM_IO | VM_PFNMAP | VM_WIPEONFORK |
			     VM_DONTCOPY) || vma->svm_share_write ||
	    region->vm_usage != 1 || is_nommu_shared_mapping(region->vm_flags) ||
	    !region->svm_fork_origin || (vma->vm_ops && vma->vm_ops->mprotect))
		return -EOPNOTSUPP;
	for_each_vma(vmi, other)
		if (other != vma && other->vm_region &&
		    other->vm_region->svm_fork_origin == region->svm_fork_origin)
			return -EOPNOTSUPP;
	pa = region->vm_start;
	ret = svm_pagetable_reverse_lookup(pt, pa, size, &unique);
	if (ret || unique != va)
		return ret ?: -ESTALE;
	for (offset = 0; offset < size; offset += PAGE_SIZE) {
		struct page *page = virt_to_page((void *)(pa + offset));

		ret = svm_pagetable_lookup(pt, va + offset, &mapped);
		if (ret || mapped != pa + offset)
			return ret ?: -ESTALE;
		if (svm_pagetable_cow(pt, va + offset))
			return -EOPNOTSUPP;
		/* Both FOLL_GET and FOLL_PIN may retain a pre-seal writer. */
		if (PageReserved(page) || page_count(page) != 1)
			return -EBUSY;
	}
	if (svm_registry_overlaps(mm, va, size))
		return -EBUSY;
	ret = security_file_mprotect(vma, PROT_READ,
				     PROT_READ | ((vma->vm_flags & VM_EXEC) ? PROT_EXEC : 0));
	if (ret)
		return ret;
	*out = vma;
	return 0;
}

int svm_relro_request(struct mm_struct *mm, unsigned long start,
		      unsigned long end, unsigned long arg4, unsigned long arg5)
{
	struct svm_relros *rows, *draft = NULL;
	struct vm_area_struct *vma;
	unsigned int i;
	int ret;

	if (!mm || arg4 || arg5 || (!start != !end) ||
	    (start && (start >= end || !PAGE_ALIGNED(start) || !PAGE_ALIGNED(end))))
		return -EINVAL;
	if (!svm_pagetable_relro_enabled(mm->svm_pagetable) || mm->svm_abi_era != 2)
		return -EOPNOTSUPP;
	mmap_write_lock(mm);
	rows = svm_pagetable_relros(mm->svm_pagetable);
	if (!start) {
		if (rows)
			rows->count = 0;
		ret = 0;
		goto unlock;
	}
	if (!rows) {
		draft = svm_relro_fail(mm, SVM_RELRO_TEST_ALLOC) ? NULL :
			kzalloc_obj(*draft);
		if (!draft) {
			ret = -ENOMEM;
			goto unlock;
		}
		rows = draft;
	}
	down_write(&nommu_region_sem);
	ret = svm_relro_validate(mm, start, end - start, &vma);
	if (ret)
		goto region_unlock;
	for (i = 0; i < rows->count; i++) {
		if (vma->vm_start < rows->row[i].end && rows->row[i].va < vma->vm_end) {
			ret = -EEXIST;
			goto region_unlock;
		}
	}
	if (rows->count == SVM_RELRO_MAX) {
		ret = -ENOSPC;
		goto region_unlock;
	}
	if (svm_relro_fail(mm, SVM_RELRO_TEST_COMMIT)) {
		ret = -EIO;
		goto region_unlock;
	}
	/* All fallible work is complete. Every ARM user return rebuilds its MPU
	 * bank from locked VMA permissions; no cached PA grants survive this edge.
	 * No split changes the bank's interval count. MAYWRITE also closes FORCE
	 * GUP and remote writes. The seal survives clear and VMA duplication.
	 */
	vma_start_write(vma);
	vm_flags_clear(vma, VM_WRITE | VM_MAYWRITE);
	vma->vm_region->vm_flags &= ~(VM_WRITE | VM_MAYWRITE);
	vma->svm_relro_sealed = true;
	svm_pagetable_changed(mm->svm_pagetable);
	rows->row[rows->count++] = (struct svm_relro_row) {
		.region = vma->vm_region, .va = vma->vm_start, .end = vma->vm_end,
		.backing = vma->vm_region->vm_start,
	};
	if (draft) {
		svm_pagetable_set_relros(mm->svm_pagetable, draft);
		draft = NULL;
	}
	ret = 0;
region_unlock:
	up_write(&nommu_region_sem);
unlock:
	mmap_write_unlock(mm);
	kfree(draft);
	return ret;
}

int svm_relro_clone(struct mm_struct *child, struct mm_struct *parent)
{
	struct svm_relros *old = svm_pagetable_relros(parent->svm_pagetable), *copy;

	mmap_assert_write_locked(child);
	mmap_assert_write_locked(parent);
	if (!old || !old->count)
		return 0;
	if (!svm_pagetable_relro_enabled(child->svm_pagetable) ||
	    svm_pagetable_relros(child->svm_pagetable))
		return -EOPNOTSUPP;
	copy = svm_relro_fail(parent, SVM_RELRO_TEST_CLONE) ? NULL :
		kmemdup(old, sizeof(*copy), GFP_KERNEL);
	if (!copy)
		return -ENOMEM;
	svm_pagetable_set_relros(child->svm_pagetable, copy);
	return 0;
}

void svm_relro_finish_clone(struct mm_struct *mm)
{
	struct svm_relros *rows = svm_pagetable_relros(mm->svm_pagetable);
	unsigned int i = 0;

	mmap_assert_write_locked(mm);
	while (rows && i < rows->count) {
		struct svm_relro_row *row = &rows->row[i];
		unsigned long va = row->va;

		while (va < row->end) {
			struct vm_area_struct *vma = vma_lookup(mm, va);
			unsigned long size;

			if (!vma)
				break;
			size = min(row->end, vma->vm_end) - va;
			if (!svm_relro_identity(row, vma, va, nommu_vma_backing(vma, va), size))
				break;
			va += size;
		}
		if (va == row->end)
			i++;
		else
			rows->row[i] = rows->row[--rows->count];
	}
}
