// SPDX-License-Identifier: GPL-2.0-only
/* Exact whole-owner fork policy, independent of retained shared-RW backing. */
#include <linux/atomic.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/overflow.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_share.h>

#define SVM_SHARE_MAX 16

struct svm_share_row {
	struct vm_region *region;
	unsigned long va, end;
	unsigned long backing, initialized, top;
};

struct svm_shares {
	unsigned int count;
	struct svm_share_row row[SVM_SHARE_MAX];
};

static atomic_long_t svm_share_auto_removed = ATOMIC_LONG_INIT(0);

#ifdef CONFIG_UML_SVM_TABLE_KUNIT_TEST
static struct mm_struct *svm_share_fault_mm;
static enum svm_share_test_alloc_site svm_share_fault_site;

/* Match one test-owned mm so unrelated allocation paths remain untouched. */
void svm_share_test_fail_next_alloc(struct mm_struct *mm,
				    enum svm_share_test_alloc_site site)
{
	WRITE_ONCE(svm_share_fault_site, site);
	WRITE_ONCE(svm_share_fault_mm, mm);
}

bool svm_share_test_alloc_fault_pending(void)
{
	return !!READ_ONCE(svm_share_fault_mm);
}

static bool svm_share_test_fail_alloc(struct mm_struct *mm,
				      enum svm_share_test_alloc_site site)
{
	return READ_ONCE(svm_share_fault_site) == site &&
		cmpxchg(&svm_share_fault_mm, mm, NULL) == mm;
}
#else
static bool svm_share_test_fail_alloc(struct mm_struct *mm,
				      enum svm_share_test_alloc_site site)
{
	(void)mm;
	(void)site;
	return false;
}
#endif

bool svm_share_write(const struct vm_area_struct *vma)
{
	return vma->svm_share_write;
}

void svm_share_detach(struct vm_area_struct *vma)
{
	/* Called only for a new, independently copied backing. */
	vma->svm_share_write = false;
}

static bool svm_share_identity(const struct svm_share_row *row,
			       struct vm_area_struct *vma, unsigned long va,
			       unsigned long backing, unsigned long length)
{
	struct vm_region *region = vma->vm_region;

	/* Compare the pointer before dereferencing the live VMA's region. A row
	 * neither pins an allocation nor authorizes a reused physical number.
	 */
	return region && row->region == region && length && va >= row->va &&
		va < row->end && length <= row->end - va &&
		row->backing == region->vm_start &&
		row->initialized == region->vm_end && row->top == region->vm_top &&
		backing == row->backing + va - row->va;
}

bool svm_share_adopt(struct vm_area_struct *vma, unsigned long va,
		     unsigned long backing, unsigned long length)
{
	struct svm_shares *shares = svm_pagetable_shares(vma->vm_mm->svm_pagetable);
	unsigned int i;

	mmap_assert_write_locked(vma->vm_mm);
	if (!shares || !svm_share_write(vma) || (vma->vm_flags & VM_WIPEONFORK))
		return false;
	for (i = 0; i < shares->count; i++)
		if (svm_share_identity(&shares->row[i], vma, va, backing, length))
			return true;
	return false;
}

bool svm_share_fork(struct vm_area_struct *vma)
{
	return svm_share_adopt(vma, vma->vm_start,
			       nommu_vma_backing(vma, vma->vm_start),
			       vma->vm_end - vma->vm_start);
}

void svm_share_invalidate(struct svm_shares *shares, unsigned long va, size_t size)
{
	unsigned long end;
	unsigned int i = 0;

	if (!shares || !size)
		return;
	if (check_add_overflow(va, size, &end))
		end = ULONG_MAX;
	while (i < shares->count) {
		struct svm_share_row *row = &shares->row[i];

		if (va < row->end && row->va < end) {
			memmove(row, row + 1, (--shares->count - i) * sizeof(*row));
			atomic_long_inc(&svm_share_auto_removed);
		} else {
			i++;
		}
	}
}

void svm_share_destroy(struct svm_shares *shares)
{
	/* Rows own no hidden vm_region references. VMA teardown owns backing. */
	kfree(shares);
}

static int svm_share_register_locked(struct mm_struct *mm, unsigned long source,
				     unsigned long size, struct svm_shares *draft)
{
	struct svm_pagetable *pt = mm->svm_pagetable;
	struct svm_shares *shares = svm_pagetable_shares(pt);
	struct vm_area_struct *vma;
	struct vm_region *region;
	unsigned long va, backing, target, offset;
	unsigned int i, at;
	int ret;

	mmap_assert_write_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	/* Only an opted-in backend's disjoint canonical/current backing spaces
	 * are accepted. No inherited-history lookup or second interpretation.
	 * UML's user alias is converted explicitly by its architecture wrapper.
	 */
	if (svm_user_address(mm, source)) {
		va = source;
	} else {
		ret = svm_resolve_current_backing_span(mm, source, size, &va);
		if (ret)
			return ret;
	}
	vma = vma_lookup(mm, va);
	if (!vma || vma->vm_start != va || size != vma->vm_end - va ||
	    !(vma->vm_flags & VM_READ) || vma->vm_flags & (VM_IO | VM_PFNMAP))
		return -ENOENT;
	region = vma->vm_region;
	if (!region || !IS_ALIGNED(va, PAGE_SIZE) ||
	    size != region->vm_top - region->vm_start ||
	    size != region->vm_end - region->vm_start ||
	    nommu_vma_backing(vma, va) != region->vm_start)
		return -ENOENT;
	backing = region->vm_start;
	for (offset = 0; offset < size; offset += PAGE_SIZE) {
		ret = svm_pagetable_lookup(pt, va + offset, &target);
		if (ret || target != backing + offset)
			return ret ?: -ESTALE;
		if (svm_pagetable_cow(pt, va + offset))
			return -EOPNOTSUPP;
	}
	at = shares ? shares->count : 0;
	for (i = 0; shares && i < shares->count; i++) {
		struct svm_share_row *row = &shares->row[i];

		if (va < row->end && row->va < va + size)
			return -EEXIST;
		if (va + size <= row->va && at == shares->count)
			at = i;
	}
	/* Never turn an existing private file-cache/COW alias into shared-RW.
	 * Already intentional sharing may be re-registered after clear.
	 */
	if (!(vma->vm_flags & (VM_MAPPED_COPY | VM_SHARED)) ||
	    (!(vma->vm_flags & VM_SHARED) && is_nommu_shared_mapping(region->vm_flags)) ||
	    (region->vm_usage != 1 && !(vma->vm_flags & VM_SHARED) &&
	     !svm_share_write(vma)))
		return -EOPNOTSUPP;
	if (shares && shares->count == SVM_SHARE_MAX)
		return -ENOSPC;
	if (!shares) {
		shares = draft;
		svm_pagetable_set_shares(pt, shares);
	}
	memmove(&shares->row[at + 1], &shares->row[at],
		(shares->count - at) * sizeof(shares->row[0]));
	shares->row[at] = (struct svm_share_row) {
		.region = region, .va = va, .end = va + size,
		.backing = backing, .initialized = region->vm_end, .top = region->vm_top,
	};
	shares->count++;
	/* No failure remains. This marker survives clear/partial unmap because
	 * already-shared bytes must not be silently privatized by a writer.
	 */
	vma->svm_share_write = true;
	return 0;
}

int svm_share_request(struct mm_struct *mm, unsigned long start,
		      unsigned long end, unsigned long arg4, unsigned long arg5)
{
	struct svm_shares *draft = NULL;
	int ret;

	if (!mm || arg4 || arg5 || (!start != !end) ||
	    (start && (start >= end || !IS_ALIGNED(start, PAGE_SIZE) ||
		       !IS_ALIGNED(end, PAGE_SIZE))))
		return -EINVAL;
	if (!svm_pagetable_share_enabled(mm->svm_pagetable))
		return -EOPNOTSUPP;
#ifdef CONFIG_UML_SVM_TABLE_KUNIT_TEST
	svm_share_test_lock_hook(mm, start ? SVM_SHARE_TEST_REGISTER :
					      SVM_SHARE_TEST_CLEAR, false);
#endif
	mmap_write_lock(mm);
#ifdef CONFIG_UML_SVM_TABLE_KUNIT_TEST
	svm_share_test_lock_hook(mm, start ? SVM_SHARE_TEST_REGISTER :
					      SVM_SHARE_TEST_CLEAR, true);
#endif
	if (!start) {
		struct svm_shares *shares = svm_pagetable_shares(mm->svm_pagetable);

		if (shares)
			shares->count = 0;
		ret = 0;
		goto out;
	}
	if (!svm_pagetable_shares(mm->svm_pagetable)) {
		draft = svm_share_test_fail_alloc(mm, SVM_SHARE_TEST_DRAFT_ALLOC) ?
			NULL : kzalloc_obj(*draft, GFP_KERNEL);
		if (!draft) {
			ret = -ENOMEM;
			goto out;
		}
	}
	down_read(&nommu_region_sem);
	ret = svm_share_register_locked(mm, start, end - start, draft);
	up_read(&nommu_region_sem);
	if (svm_pagetable_shares(mm->svm_pagetable) == draft)
		draft = NULL;
out:
	mmap_write_unlock(mm);
	kfree(draft);
	return ret;
}

int svm_share_clone(struct mm_struct *child, struct mm_struct *parent)
{
	struct svm_shares *old, *copy;

	mmap_assert_write_locked(child);
	mmap_assert_write_locked(parent);
	if (child == parent || !child->svm_pagetable || !parent->svm_pagetable ||
	    svm_pagetable_shares(child->svm_pagetable))
		return -EINVAL;
	old = svm_pagetable_shares(parent->svm_pagetable);
	if (!old || !old->count)
		return 0;
	if (!svm_pagetable_share_enabled(child->svm_pagetable))
		return -EOPNOTSUPP;
	copy = svm_share_test_fail_alloc(parent, SVM_SHARE_TEST_CLONE_ALLOC) ?
		NULL : kmemdup(old, sizeof(*copy), GFP_KERNEL);
	if (!copy)
		return -ENOMEM;
	svm_pagetable_set_shares(child->svm_pagetable, copy);
	return 0;
}

void svm_share_finish_clone(struct mm_struct *child)
{
	struct svm_shares *shares = svm_pagetable_shares(child->svm_pagetable);
	unsigned int i = 0;

	mmap_assert_write_locked(child);
	/* A WIPE/DONTCOPY/private piece prevents re-promoting uncovered siblings
	 * on the next fork. Retained shared views still preserve writer visibility.
	 */
	while (shares && i < shares->count) {
		struct svm_share_row *row = &shares->row[i];
		unsigned long va = row->va;
		bool complete = true;

		while (va < row->end) {
			struct vm_area_struct *vma = vma_lookup(child, va);
			unsigned long length;

			if (!vma) {
				complete = false;
				break;
			}
			length = min(row->end, vma->vm_end) - va;
			if (!svm_share_write(vma) ||
			    !svm_share_identity(row, vma, va, nommu_vma_backing(vma, va), length)) {
				complete = false;
				break;
			}
			va += length;
		}
		if (complete)
			i++;
		else
			memmove(row, row + 1, (--shares->count - i) * sizeof(*row));
	}
}

void svm_share_stats_show(struct seq_file *seq)
{
	seq_printf(seq, "share_reg_auto_unregistered: %ld\n",
		   atomic_long_read(&svm_share_auto_removed));
}
