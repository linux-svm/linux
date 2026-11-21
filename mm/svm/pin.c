// SPDX-License-Identifier: GPL-2.0-only
/* Physical page lifetime for SVM PA TLS and stack anchors. */
#include <linux/errno.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/overflow.h>
#include <linux/slab.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_pin.h>

struct svm_pin_entry {
	struct page **pages;
	unsigned long nr_pages;
	unsigned long pa;
	unsigned long va;
	unsigned long length;
	u32 token;
};

struct svm_pins {
	struct svm_pin_entry entries[SVM_PIN_MAX_SPANS];
	u32 next_token;
	unsigned int live;
};

static void svm_pin_release(struct svm_pins *pins, struct svm_pin_entry *entry)
{
	unpin_user_pages_dirty_lock(entry->pages, entry->nr_pages, true);
	kvfree(entry->pages);
	memset(entry, 0, sizeof(*entry));
	pins->live--;
}

unsigned int svm_pins_live_count(const struct svm_pins *pins)
{
	return pins ? READ_ONCE(pins->live) : 0;
}

bool svm_pins_active(const struct svm_pins *pins)
{
	return svm_pins_live_count(pins) != 0;
}

unsigned long svm_pins_user_span(const struct svm_pins *pins, unsigned long pa)
{
	unsigned long remaining = 0;
	unsigned int i, live;

	if (!pins)
		return 0;
	for (i = 0, live = pins->live; i < SVM_PIN_MAX_SPANS && live; i++) {
		const struct svm_pin_entry *entry = &pins->entries[i];

		if (!entry->token)
			continue;
		live--;
		if (pa >= entry->pa && pa - entry->pa < entry->length)
			remaining = max(remaining, entry->length - (pa - entry->pa));
	}
	return remaining;
}

int svm_pin_span(struct mm_struct *mm, unsigned long va, unsigned long length,
		 struct svm_pin_out *result)
{
	struct svm_pagetable *pt = mm->svm_pagetable;
	struct svm_pins *pins = svm_pagetable_pins(pt);
	struct vm_area_struct *vma;
	struct page **pages;
	unsigned long first = va & PAGE_MASK, last, nr, i, pa, mapped;
	unsigned int slot;
	long pinned;
	int ret = -EFAULT;

	mmap_assert_write_locked(mm);
	if (!svm_pagetable_pin_enabled(pt))
		return -EOPNOTSUPP;
	if (!length || check_add_overflow(va, length - 1, &last))
		return -EINVAL;
	if (!svm_user_address(mm, va) || last >= svm_pagetable_vma_limit(pt))
		return -EFAULT;
	vma = vma_lookup(mm, va);
	if (!vma || last >= vma->vm_end || !(vma->vm_flags & VM_WRITE) ||
	    (vma->vm_flags & (VM_IO | VM_PFNMAP)) || !vma->vm_region)
		return -EFAULT;
	if (!pins) {
		pins = kzalloc_obj(*pins);
		if (!pins)
			return -ENOMEM;
		svm_pagetable_set_pins(pt, pins);
	}
	if (pins->next_token == U32_MAX)
		return -EOVERFLOW;
	for (slot = 0; slot < SVM_PIN_MAX_SPANS; slot++)
		if (!pins->entries[slot].token)
			break;
	if (slot == SVM_PIN_MAX_SPANS)
		return -ENOMEM;
	nr = ((last - first) >> PAGE_SHIFT) + 1;
	pages = kvmalloc_array(nr, sizeof(*pages), GFP_KERNEL);
	if (!pages)
		return -ENOMEM;
	/* GUP prepares private writable backing before taking long-term pins. */
	pinned = pin_user_pages_remote(mm, first, nr, FOLL_WRITE | FOLL_LONGTERM,
				       pages, NULL);
	if (pinned != nr) {
		ret = pinned < 0 ? pinned : -EFAULT;
		if (pinned > 0)
			unpin_user_pages(pages, pinned);
		goto free_pages;
	}
	down_read(&nommu_region_sem);
	pa = (unsigned long)page_address(pages[0]);
	for (i = 0; i < nr; i++) {
		if ((unsigned long)page_address(pages[i]) != pa + i * PAGE_SIZE ||
		    svm_pagetable_lookup(pt, first + i * PAGE_SIZE, &mapped) ||
		    mapped != pa + i * PAGE_SIZE)
			goto unlock;
	}
	pa += offset_in_page(va);
	if (pa > U32_MAX || length - 1 > U32_MAX - pa) {
		ret = -ERANGE;
		goto unlock;
	}
	pins->entries[slot] = (struct svm_pin_entry) {
		.pages = pages, .nr_pages = nr, .pa = pa, .va = va,
		.length = length,
		.token = ++pins->next_token,
	};
	pins->live++;
	result->pa = pa;
	result->token = pins->next_token;
	up_read(&nommu_region_sem);
	return 0;
unlock:
	up_read(&nommu_region_sem);
	unpin_user_pages(pages, nr);
free_pages:
	kvfree(pages);
	return ret;
}

static int svm_pin_fork_mapping(struct mm_struct *mm,
				const struct svm_pin_entry *entry,
				unsigned long *pa, bool *shared)
{
	struct vm_area_struct *vma;
	struct vm_region *region;
	unsigned long first = entry->va & PAGE_MASK, last, backing, mapped, va;
	unsigned long i;
	int ret;

	if (!entry->length ||
	    check_add_overflow(entry->va, entry->length - 1, &last))
		return -ESTALE;
	vma = vma_lookup(mm, entry->va);
	if (!vma || last >= vma->vm_end || !(vma->vm_flags & VM_WRITE) ||
	    (vma->vm_flags & (VM_IO | VM_PFNMAP | VM_DONTCOPY | VM_WIPEONFORK)))
		return -EOPNOTSUPP;
	region = vma->vm_region;
	if (!region)
		return -ESTALE;
	backing = nommu_vma_backing(vma, entry->va);
	if (backing < region->vm_start || backing >= region->vm_top ||
	    entry->length > region->vm_top - backing)
		return -ESTALE;
	if (entry->nr_pages != ((last - first) >> PAGE_SHIFT) + 1)
		return -ESTALE;
	*pa = backing;
	for (i = 0; i < entry->nr_pages; i++) {
		ret = svm_pagetable_lookup(mm->svm_pagetable,
					   first + i * PAGE_SIZE, &mapped);
		if (ret || mapped != (backing & PAGE_MASK) + i * PAGE_SIZE)
			return -ESTALE;
		ret = svm_pagetable_user_lookup(mm->svm_pagetable,
						first + i * PAGE_SIZE, &mapped);
		if (ret || mapped != (backing & PAGE_MASK) + i * PAGE_SIZE)
			return -EOPNOTSUPP;
	}
	ret = svm_pagetable_user_reverse_lookup(mm->svm_pagetable, *pa,
						entry->length, &va);
	if (ret)
		return ret;
	if (va != entry->va)
		return -ESTALE;
	*shared = vma->vm_flags & VM_SHARED;
	return 0;
}

static int svm_pin_fork_source(struct mm_struct *parent,
			       const struct svm_pin_entry *entry, bool *shared)
{
	unsigned long pa, i;
	int ret;

	ret = svm_pin_fork_mapping(parent, entry, &pa, shared);
	if (ret)
		return ret;
	if (pa != entry->pa)
		return -ESTALE;
	for (i = 0; i < entry->nr_pages; i++)
		if ((unsigned long)page_address(entry->pages[i]) !=
		    (pa & PAGE_MASK) + i * PAGE_SIZE)
			return -ESTALE;
	return 0;
}

static int svm_pin_clone_entry(struct mm_struct *parent, struct mm_struct *child,
			       const struct svm_pin_entry *source,
			       struct svm_pin_entry *copy)
{
	unsigned long pa, first = source->va & PAGE_MASK, i, found;
	bool parent_shared, child_shared;
	struct page **pages;
	long pinned;
	int ret;

	down_read(&nommu_region_sem);
	ret = svm_pin_fork_source(parent, source, &parent_shared);
	if (!ret)
		ret = svm_pin_fork_mapping(child, source, &pa, &child_shared);
	if (!ret && parent_shared != child_shared)
		ret = -EOPNOTSUPP;
	up_read(&nommu_region_sem);
	if (ret)
		return ret;
	pages = kvmalloc_array(source->nr_pages, sizeof(*pages), GFP_KERNEL);
	if (!pages)
		return -ENOMEM;
	/* GUP may take nommu_region_sem for write while preparing private backing. */
	pinned = pin_user_pages_remote(child, first, source->nr_pages,
				       FOLL_WRITE | FOLL_LONGTERM, pages, NULL);
	if (pinned != source->nr_pages) {
		ret = pinned < 0 ? pinned : -EFAULT;
		if (pinned > 0)
			unpin_user_pages(pages, pinned);
		goto free_pages;
	}
	down_read(&nommu_region_sem);
	ret = svm_pin_fork_source(parent, source, &parent_shared);
	if (!ret)
		ret = svm_pin_fork_mapping(child, source, &pa, &child_shared);
	if (ret)
		goto unlock;
	if (pa > U32_MAX || source->length - 1 > U32_MAX - pa) {
		ret = -ERANGE;
		goto unlock;
	}
	for (i = 0; i < source->nr_pages; i++) {
		unsigned long address = (unsigned long)page_address(pages[i]);

		if (address != (pa & PAGE_MASK) + i * PAGE_SIZE) {
			ret = -ESTALE;
			goto unlock;
		}
		if (parent_shared && child_shared)
			continue;
		/* A private child pin must not retain any parent-mapped page. */
		ret = svm_pagetable_reverse_lookup(parent->svm_pagetable,
						   address, PAGE_SIZE, &found);
		if (ret != -ENOENT) {
			ret = ret ?: -EOPNOTSUPP;
			goto unlock;
		}
	}
	*copy = *source;
	copy->pages = pages;
	copy->pa = pa;
	up_read(&nommu_region_sem);
	return 0;
unlock:
	up_read(&nommu_region_sem);
	unpin_user_pages(pages, source->nr_pages);
free_pages:
	kvfree(pages);
	return ret;
}

int svm_pins_clone(struct mm_struct *parent, struct mm_struct *child,
		   struct svm_pins **out)
{
	const struct svm_pins *source;
	struct svm_pins *copy;
	unsigned int i;
	int ret;

	if (!out)
		return -EINVAL;
	*out = NULL;
	if (!parent || !child || parent == child ||
	    !parent->svm_pagetable || !child->svm_pagetable)
		return -EINVAL;
	mmap_assert_write_locked(parent);
	mmap_assert_write_locked(child);
	lockdep_assert_not_held(&nommu_region_sem);
	source = svm_pagetable_pins(parent->svm_pagetable);
	if (!source)
		return 0;
	if (source->live && !svm_pagetable_pin_enabled(child->svm_pagetable))
		return -EOPNOTSUPP;
	copy = kzalloc_obj(*copy);
	if (!copy)
		return -ENOMEM;
	copy->next_token = source->next_token;
	for (i = 0; i < SVM_PIN_MAX_SPANS; i++) {
		if (!source->entries[i].token)
			continue;
		ret = svm_pin_clone_entry(parent, child, &source->entries[i],
					  &copy->entries[i]);
		if (ret) {
			svm_pins_destroy(copy);
			return ret;
		}
		copy->live++;
	}
	*out = copy;
	return 0;
}

int svm_unpin_span(struct mm_struct *mm, u32 token)
{
	struct svm_pins *pins = svm_pagetable_pins(mm->svm_pagetable);
	unsigned int i;

	mmap_assert_write_locked(mm);
	if (!token || !pins)
		return -EINVAL;
	for (i = 0; i < SVM_PIN_MAX_SPANS; i++) {
		if (pins->entries[i].token == token) {
			svm_pin_release(pins, &pins->entries[i]);
			return 0;
		}
	}
	return -EINVAL;
}

static void svm_pins_release_all(struct svm_pins *pins)
{
	unsigned int i;

	if (!pins)
		return;
	for (i = 0; i < SVM_PIN_MAX_SPANS; i++)
		if (pins->entries[i].token)
			svm_pin_release(pins, &pins->entries[i]);
}

void svm_pin_release_mm(struct mm_struct *mm)
{
	mmap_assert_write_locked(mm);
	svm_pins_release_all(svm_pagetable_pins(mm->svm_pagetable));
}

void svm_pins_destroy(struct svm_pins *pins)
{
	svm_pins_release_all(pins);
	kfree(pins);
}

#if IS_ENABLED(CONFIG_SVM_PAGETABLE_KUNIT_TEST)
#include <kunit/test.h>
#include <linux/rcuwait.h>

#define SVM_PIN_TEST_VA 0x40000000UL

struct svm_pin_fixture {
	struct mm_struct *mm;
	struct vm_area_struct vma;
	struct vm_region region;
	unsigned long page;
};

static void *svm_pin_test_allocate(void *context, unsigned long *user)
{
	unsigned long page = get_zeroed_page(GFP_KERNEL);

	*user = page;
	return (void *)page;
}

static void svm_pin_test_release(void *context, void *page, unsigned long user)
{
	free_page((unsigned long)page);
}

static const struct svm_pagetable_ops svm_pin_test_ops = {
	.allocate = svm_pin_test_allocate,
	.release = svm_pin_test_release,
	.physical_pins = true,
};

static void svm_pins_fork_gate_test(struct kunit *test)
{
	struct svm_pagetable_ops ops = svm_pin_test_ops;
	struct svm_pins *pins;
	struct svm_pagetable *pt;
	int ret;

	pins = kunit_kzalloc(test, sizeof(*pins), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, pins);
	ops.fork = true;
	ret = svm_pagetable_create(&ops, NULL, SVM_PIN_TEST_VA, &pt);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_TRUE(test, svm_pagetable_fork_enabled(pt));
	pins->live = 1;
	svm_pagetable_set_pins(pt, pins);
	KUNIT_EXPECT_FALSE(test, svm_pagetable_fork_enabled(pt));
	ops.fork_with_metadata = true;
	KUNIT_EXPECT_TRUE(test, svm_pagetable_fork_enabled(pt));
	ops.fork = false;
	KUNIT_EXPECT_FALSE(test, svm_pagetable_fork_enabled(pt));
	/* The synthetic pin state belongs to KUnit, not the page table. */
	svm_pagetable_set_pins(pt, NULL);
	svm_pagetable_destroy(pt);
}

static void svm_pin_test_cleanup(void *data)
{
	struct svm_pin_fixture *f = data;

	mtree_destroy(&f->mm->mm_mt);
	svm_pagetable_destroy(f->mm->svm_pagetable);
	free_page(f->page);
}

static struct svm_pin_fixture *svm_pin_test_mm(struct kunit *test)
{
	struct svm_pin_fixture *f;
	int ret;

	f = kunit_kzalloc(test, sizeof(*f), GFP_KERNEL);
	if (!f)
		return NULL;
	f->mm = kunit_kzalloc(test, sizeof(*f->mm), GFP_KERNEL);
	if (!f->mm)
		return NULL;
	f->page = get_zeroed_page(GFP_KERNEL);
	if (!f->page)
		return NULL;
	mt_init_flags(&f->mm->mm_mt, MT_FLAGS_ALLOC_RANGE);
	init_rwsem(&f->mm->mmap_lock);
	mm_lock_seqcount_init(f->mm);
	rcuwait_init(&f->mm->vma_writer_wait);
	ret = kunit_add_action_or_reset(test, svm_pin_test_cleanup, f);
	if (ret)
		return NULL;
	ret = svm_pagetable_create(&svm_pin_test_ops, NULL, SVM_PIN_TEST_VA,
				   &f->mm->svm_pagetable);
	if (ret)
		return NULL;
	f->vma.vm_mm = f->mm;
	f->vma.vm_start = SVM_PIN_TEST_VA;
	f->vma.vm_end = SVM_PIN_TEST_VA + PAGE_SIZE;
	vm_flags_init(&f->vma, VM_READ | VM_WRITE);
	f->vma.vm_region = &f->region;
	f->region.vm_start = f->page;
	f->region.vm_top = f->page + PAGE_SIZE;
	f->region.vm_end = f->region.vm_top;
	ret = mtree_store_range(&f->mm->mm_mt, f->vma.vm_start,
				f->vma.vm_end - 1, &f->vma, GFP_KERNEL);
	if (ret)
		return NULL;
	ret = svm_pagetable_map(f->mm->svm_pagetable, SVM_PIN_TEST_VA, f->page);
	return ret ? NULL : f;
}

static void svm_pins_clone_test(struct kunit *test)
{
	struct svm_pin_fixture *parent = svm_pin_test_mm(test);
	struct svm_pin_fixture *child = svm_pin_test_mm(test);
	struct svm_pins *source, *copy = NULL;
	struct svm_pin_out first, second;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	if (parent->page > U32_MAX || child->page > U32_MAX) {
		kunit_skip(test, "Physical pin ABI requires 32-bit backing addresses");
		return;
	}
	mmap_write_lock(parent->mm);
	mmap_write_lock_nested(child->mm, SINGLE_DEPTH_NESTING);
	ret = svm_pin_span(parent->mm, SVM_PIN_TEST_VA + 8, 16, &first);
	if (!ret)
		ret = svm_pin_span(parent->mm, SVM_PIN_TEST_VA + 8, 16, &second);
	if (!ret)
		ret = svm_unpin_span(parent->mm, first.token);
	if (!ret)
		ret = svm_pins_clone(parent->mm, child->mm, &copy);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret && copy) {
		source = svm_pagetable_pins(parent->mm->svm_pagetable);
		KUNIT_EXPECT_EQ(test, copy->next_token, second.token);
		KUNIT_EXPECT_EQ(test, copy->entries[1].token, second.token);
		KUNIT_EXPECT_EQ(test, copy->entries[1].va, SVM_PIN_TEST_VA + 8);
		KUNIT_EXPECT_EQ(test, copy->entries[1].pa, child->page + 8);
		KUNIT_EXPECT_PTR_NE(test, copy->entries[1].pages,
				    source->entries[1].pages);
		KUNIT_EXPECT_PTR_NE(test, copy->entries[1].pages[0],
				    source->entries[1].pages[0]);
		svm_pagetable_set_pins(child->mm->svm_pagetable, copy);
		KUNIT_EXPECT_EQ(test, svm_unpin_span(child->mm, second.token), 0);
		KUNIT_EXPECT_TRUE(test, svm_pins_active(source));
		KUNIT_EXPECT_EQ(test, svm_unpin_span(parent->mm, second.token), 0);
		/* All released tokens still occupy the inherited token history. */
		svm_pagetable_set_pins(child->mm->svm_pagetable, NULL);
		svm_pins_destroy(copy);
		copy = NULL;
		source->next_token = U32_MAX;
		KUNIT_EXPECT_EQ(test, svm_pins_clone(parent->mm, child->mm, &copy), 0);
		if (copy) {
			KUNIT_EXPECT_EQ(test, copy->next_token, U32_MAX);
			KUNIT_EXPECT_FALSE(test, svm_pins_active(copy));
			svm_pins_destroy(copy);
		}
	}
	mmap_write_unlock(child->mm);
	mmap_write_unlock(parent->mm);
}

static void svm_pins_clone_failure_test(struct kunit *test)
{
	struct svm_pin_fixture *parent = svm_pin_test_mm(test);
	struct svm_pin_fixture *child = svm_pin_test_mm(test);
	struct svm_pins *source, *copy = NULL;
	struct svm_pin_out result;
	int ret, refs;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	if (parent->page > U32_MAX || child->page > U32_MAX) {
		kunit_skip(test, "Physical pin ABI requires 32-bit backing addresses");
		return;
	}
	mmap_write_lock(parent->mm);
	mmap_write_lock_nested(child->mm, SINGLE_DEPTH_NESTING);
	ret = svm_pin_span(parent->mm, SVM_PIN_TEST_VA, 16, &result);
	if (!ret)
		ret = svm_pin_span(parent->mm, SVM_PIN_TEST_VA, 16, &result);
	KUNIT_EXPECT_EQ(test, ret, 0);
	source = svm_pagetable_pins(parent->mm->svm_pagetable);
	if (!ret && source) {
		refs = page_ref_count(virt_to_page((void *)child->page));
		source->entries[1].pa++;
		KUNIT_EXPECT_EQ(test, svm_pins_clone(parent->mm, child->mm, &copy),
				-ESTALE);
		KUNIT_EXPECT_PTR_EQ(test, copy, NULL);
		KUNIT_EXPECT_EQ(test, page_ref_count(virt_to_page((void *)child->page)),
				refs);
		source->entries[1].pa--;
		KUNIT_EXPECT_EQ(test,
				svm_pagetable_map(parent->mm->svm_pagetable,
						  SVM_PIN_TEST_VA + PAGE_SIZE, parent->page), 0);
		KUNIT_EXPECT_EQ(test, svm_pins_clone(parent->mm, child->mm, &copy),
				-ENOTUNIQ);
		KUNIT_EXPECT_PTR_EQ(test, copy, NULL);
		KUNIT_EXPECT_EQ(test, svm_pagetable_unmap(parent->mm->svm_pagetable,
							  SVM_PIN_TEST_VA + PAGE_SIZE), 0);
		KUNIT_EXPECT_EQ(test, svm_pagetable_unmap(parent->mm->svm_pagetable,
							  SVM_PIN_TEST_VA), 0);
		KUNIT_EXPECT_EQ(test, svm_pins_clone(parent->mm, child->mm, &copy),
				-ESTALE);
		KUNIT_EXPECT_PTR_EQ(test, copy, NULL);
		KUNIT_EXPECT_EQ(test, svm_pagetable_map(parent->mm->svm_pagetable,
							SVM_PIN_TEST_VA, parent->page), 0);
		vm_flags_set(&parent->vma, VM_DONTCOPY);
		KUNIT_EXPECT_EQ(test, svm_pins_clone(parent->mm, child->mm, &copy),
				-EOPNOTSUPP);
		vm_flags_clear(&parent->vma, VM_DONTCOPY);
		vm_flags_set(&child->vma, VM_WIPEONFORK);
		KUNIT_EXPECT_EQ(test, svm_pins_clone(parent->mm, child->mm, &copy),
				-EOPNOTSUPP);
		vm_flags_clear(&child->vma, VM_WIPEONFORK);
		child->region.vm_start = parent->page;
		child->region.vm_top = parent->page + PAGE_SIZE;
		child->region.vm_end = child->region.vm_top;
		KUNIT_EXPECT_EQ(test,
				svm_pagetable_replace_range(child->mm->svm_pagetable,
							    SVM_PIN_TEST_VA, parent->page,
							    PAGE_SIZE, PAGE_SIZE), 0);
		KUNIT_EXPECT_EQ(test, svm_pins_clone(parent->mm, child->mm, &copy),
				-EOPNOTSUPP);
		KUNIT_EXPECT_PTR_EQ(test, copy, NULL);
		vm_flags_set(&parent->vma, VM_SHARED);
		vm_flags_set(&child->vma, VM_SHARED);
		KUNIT_EXPECT_EQ(test, svm_pins_clone(parent->mm, child->mm, &copy), 0);
		if (copy) {
			KUNIT_EXPECT_PTR_NE(test, copy->entries[0].pages,
					    source->entries[0].pages);
			KUNIT_EXPECT_PTR_EQ(test, copy->entries[0].pages[0],
					    source->entries[0].pages[0]);
			svm_pins_destroy(copy);
		}
		KUNIT_EXPECT_TRUE(test, svm_pins_active(source));
	}
	mmap_write_unlock(child->mm);
	mmap_write_unlock(parent->mm);
}

static struct kunit_case svm_pins_cases[] = {
	KUNIT_CASE(svm_pins_fork_gate_test),
	KUNIT_CASE(svm_pins_clone_test),
	KUNIT_CASE(svm_pins_clone_failure_test),
	{}
};

static struct kunit_suite svm_pins_suite = {
	.name = "svm_pins",
	.test_cases = svm_pins_cases,
};

kunit_test_suite(svm_pins_suite);
#endif
