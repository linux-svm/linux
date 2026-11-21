// SPDX-License-Identifier: GPL-2.0-only
/* Per-mm source history and bounded ownership of colliding allocations. */

#include <linux/err.h>
#include <linux/gfp.h>
#include <linux/limits.h>
#include <linux/list.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/mutex.h>
#include <linux/svm_mmap.h>
#include <linux/overflow.h>
#include <linux/refcount.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/svm_allocator.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_reloc.h>

struct svm_history {
	refcount_t references;
	struct svm_reloc *reloc;
	bool sealed;
};

struct svm_quarantine {
	struct list_head list;
	void *address;
	size_t length;
	enum svm_allocation_kind kind;
};

struct svm_allocator {
	/* Serializes same-MM PA-changing transactions outside region/spin locks. */
	struct mutex reback_lock;
	/* Protects history ownership and retained quarantine accounting. */
	spinlock_t lock;
	struct svm_history *history;
	struct list_head quarantine;
	struct svm_allocator_limits limits;
	unsigned int used_pages;
	unsigned int used_allocations;
	const struct svm_allocator_ops *ops;
	void *context;
};

const struct svm_allocator_limits svm_allocator_default_limits = {
	.history_intervals = SVM_RELOC_MAX_INTERVALS,
	.quarantine_pages = SVM_ALLOCATOR_DEFAULT_QUARANTINE_PAGES,
	.quarantine_allocations = SVM_ALLOCATOR_DEFAULT_QUARANTINE_ALLOCS,
};

static int svm_history_create(unsigned int limit, struct svm_history **out)
{
	struct svm_history *history;
	int ret;

	history = kzalloc_obj(*history);
	if (!history)
		return -ENOMEM;
	ret = svm_reloc_create(limit, GFP_KERNEL, &history->reloc);
	if (ret) {
		kfree(history);
		return ret;
	}
	refcount_set(&history->references, 1);
	*out = history;
	return 0;
}

void svm_history_put(struct svm_history *history)
{
	if (!history || !refcount_dec_and_test(&history->references))
		return;
	svm_reloc_destroy(history->reloc);
	kfree(history);
}

struct svm_history *svm_allocator_history_get(struct svm_allocator *allocator)
{
	struct svm_history *history;
	unsigned long flags;

	if (!allocator)
		return NULL;
	spin_lock_irqsave(&allocator->lock, flags);
	history = allocator->history;
	refcount_inc(&history->references);
	spin_unlock_irqrestore(&allocator->lock, flags);
	return history;
}

int svm_history_clone(const struct svm_history *source, gfp_t gfp,
		      struct svm_history **out)
{
	struct svm_history *copy;
	int ret;

	if (!source || !out)
		return -EINVAL;
	copy = kzalloc_obj(*copy, gfp);
	if (!copy)
		return -ENOMEM;
	ret = svm_reloc_clone(source->reloc, gfp, &copy->reloc);
	if (ret) {
		kfree(copy);
		return ret;
	}
	refcount_set(&copy->references, 1);
	*out = copy;
	return 0;
}

static bool svm_history_is_draft(const struct svm_history *history)
{
	return history && !history->sealed &&
		refcount_read(&history->references) == 1;
}

int svm_history_add(struct svm_history *draft, unsigned long pa,
		    unsigned long va, unsigned long size, gfp_t gfp)
{
	if (!svm_history_is_draft(draft))
		return -EINVAL;
	return svm_reloc_add(draft->reloc, pa, va, size, gfp);
}

int svm_history_reserve(struct svm_history *draft, unsigned long pa,
			unsigned long size, gfp_t gfp)
{
	if (!svm_history_is_draft(draft))
		return -EINVAL;
	return svm_reloc_reserve(draft->reloc, pa, size, gfp);
}

int svm_history_retire(struct svm_history *draft, unsigned long va,
		       unsigned long size, gfp_t gfp)
{
	if (!svm_history_is_draft(draft))
		return -EINVAL;
	return svm_reloc_retire(draft->reloc, va, size, gfp);
}

int svm_history_move(struct svm_history *draft, unsigned long old_va,
		     unsigned long old_size, unsigned long new_va,
		     unsigned long new_size, gfp_t gfp)
{
	if (!svm_history_is_draft(draft))
		return -EINVAL;
	return svm_reloc_move(draft->reloc, old_va, old_size, new_va, new_size, gfp);
}

int svm_allocator_history_replace(struct svm_allocator *allocator,
				  struct svm_history *draft)
{
	struct svm_history *previous;
	unsigned long flags;

	if (!allocator || !svm_history_is_draft(draft))
		return -EINVAL;
	draft->sealed = true;
	spin_lock_irqsave(&allocator->lock, flags);
	previous = allocator->history;
	allocator->history = draft;
	spin_unlock_irqrestore(&allocator->lock, flags);
	svm_history_put(previous);
	return 0;
}

int svm_history_resolve(const struct svm_history *history, unsigned long pa,
			unsigned long size, unsigned long *va)
{
	return svm_reloc_resolve(history ? history->reloc : NULL, pa, size, va);
}

int svm_history_reserved_overlap(const struct svm_history *history,
				 unsigned long pa, unsigned long size)
{
	return svm_reloc_reserved_overlap(history ? history->reloc : NULL, pa, size);
}

int svm_allocator_resolve(struct svm_allocator *allocator, unsigned long pa,
			  unsigned long size, unsigned long *va)
{
	struct svm_history *view = svm_allocator_history_get(allocator);
	int ret = svm_history_resolve(view, pa, size, va);

	svm_history_put(view);
	return ret;
}

int svm_allocator_reserved_overlap(struct svm_allocator *allocator,
				   unsigned long pa, unsigned long size)
{
	struct svm_history *view = svm_allocator_history_get(allocator);
	int ret = svm_history_reserved_overlap(view, pa, size);

	svm_history_put(view);
	return ret;
}

static void *svm_native_allocate(void *context, size_t length, gfp_t gfp,
				 enum svm_allocation_kind kind)
{
	if (kind == SVM_ALLOCATION_EXACT)
		return alloc_pages_exact(length, gfp);
	return (void *)__get_free_pages(gfp, get_order(length));
}

static void svm_native_release(void *context, void *address, size_t length,
			       enum svm_allocation_kind kind)
{
	if (kind == SVM_ALLOCATION_EXACT)
		free_pages_exact(address, length);
	else
		free_pages((unsigned long)address, get_order(length));
}

static const struct svm_allocator_ops svm_native_ops = {
	.allocate = svm_native_allocate,
	.release = svm_native_release,
};

int svm_allocator_create_with_ops(const struct svm_allocator_limits *limits,
				  const struct svm_allocator_ops *ops,
				  void *context, struct svm_allocator **out)
{
	struct svm_allocator *allocator;
	int ret;

	if (!limits || !ops || !ops->allocate || !ops->release || !out ||
	    !limits->history_intervals ||
	    limits->history_intervals > SVM_RELOC_MAX_INTERVALS ||
	    !limits->quarantine_pages ||
	    limits->quarantine_pages > SVM_ALLOCATOR_MAX_QUARANTINE_PAGES ||
	    !limits->quarantine_allocations ||
	    limits->quarantine_allocations > SVM_ALLOCATOR_MAX_QUARANTINE_ALLOCS)
		return -EINVAL;
	allocator = kzalloc_obj(*allocator);
	if (!allocator)
		return -ENOMEM;
	ret = svm_history_create(limits->history_intervals, &allocator->history);
	if (ret) {
		kfree(allocator);
		return ret;
	}
	allocator->history->sealed = true;
	spin_lock_init(&allocator->lock);
	mutex_init(&allocator->reback_lock);
	INIT_LIST_HEAD(&allocator->quarantine);
	allocator->limits = *limits;
	allocator->ops = ops;
	allocator->context = context;
	*out = allocator;
	return 0;
}

int svm_allocator_create(const struct svm_allocator_limits *limits,
			 struct svm_allocator **out)
{
	return svm_allocator_create_with_ops(limits, &svm_native_ops, NULL, out);
}

void svm_allocator_destroy(struct svm_allocator *allocator)
{
	struct svm_quarantine *entry, *next;

	if (!allocator)
		return;
	list_for_each_entry_safe(entry, next, &allocator->quarantine, list) {
		allocator->ops->release(allocator->context, entry->address,
					entry->length, entry->kind);
		kfree(entry);
	}
	svm_history_put(allocator->history);
	kfree(allocator);
}

int svm_allocator_reback_lock(struct svm_allocator *allocator, bool nowait)
{
	if (!allocator)
		return -EOPNOTSUPP;
	if (nowait)
		return mutex_trylock(&allocator->reback_lock) ? 0 : -EAGAIN;
	mutex_lock(&allocator->reback_lock);
	return 0;
}

void svm_allocator_reback_unlock(struct svm_allocator *allocator)
{
	mutex_unlock(&allocator->reback_lock);
}

bool svm_allocator_history_matches(struct svm_allocator *allocator,
				   const struct svm_history *view)
{
	unsigned long flags;
	bool matches;

	spin_lock_irqsave(&allocator->lock, flags);
	matches = allocator->history == view;
	spin_unlock_irqrestore(&allocator->lock, flags);
	return matches;
}

static void *svm_allocator_allocate(struct svm_allocator *allocator,
				    size_t length, gfp_t gfp,
				    enum svm_allocation_kind kind)
{
	struct svm_quarantine *entry;
	unsigned long flags, end, pages = length >> PAGE_SHIFT;
	void *address;
	int ret;

	if (!allocator) {
		address = svm_native_allocate(NULL, length, gfp, kind);
		return address ?: ERR_PTR(-ENOMEM);
	}
	for (;;) {
		entry = kzalloc_obj(*entry, gfp);
		if (!entry)
			return ERR_PTR(-ENOMEM);
		address = allocator->ops->allocate(allocator->context, length, gfp, kind);
		if (!address)
			ret = -ENOMEM;
		else if (!IS_ALIGNED((unsigned long)address, PAGE_SIZE) ||
			 check_add_overflow((unsigned long)address, length, &end))
			ret = -EINVAL;
		else
			ret = 0;

		spin_lock_irqsave(&allocator->lock, flags);
		if (!ret)
			ret = svm_history_reserved_overlap(allocator->history,
							   (unsigned long)address, length);
		if (ret == 1) {
			if (pages > allocator->limits.quarantine_pages -
							 allocator->used_pages ||
			    allocator->used_allocations ==
					allocator->limits.quarantine_allocations) {
				/* Never release a collision and retry the same allocation. */
				ret = -ENOSPC;
			} else {
				allocator->used_pages += pages;
				allocator->used_allocations++;
				entry->address = address;
				entry->length = length;
				entry->kind = kind;
				list_add_tail(&entry->list, &allocator->quarantine);
			}
		}
		spin_unlock_irqrestore(&allocator->lock, flags);
		if (ret == 1)
			continue;
		kfree(entry);
		if (ret < 0 && address)
			allocator->ops->release(allocator->context, address, length, kind);
		return ret ? ERR_PTR(ret) : address;
	}
}

void *svm_allocator_alloc_exact(struct svm_allocator *allocator,
				size_t length, gfp_t gfp)
{
	size_t rounded;

	if (!length)
		return ERR_PTR(-EINVAL);
	if (check_add_overflow(length, (size_t)PAGE_SIZE - 1, &rounded))
		return ERR_PTR(-EOVERFLOW);
	rounded &= PAGE_MASK;
	if (get_order(rounded) > MAX_PAGE_ORDER)
		return ERR_PTR(-ENOMEM);
	return svm_allocator_allocate(allocator, rounded, gfp, SVM_ALLOCATION_EXACT);
}

void *svm_allocator_alloc_order(struct svm_allocator *allocator,
				unsigned int order, gfp_t gfp)
{
	if (order > MAX_PAGE_ORDER || order >= BITS_PER_LONG - PAGE_SHIFT)
		return ERR_PTR(-EINVAL);
	return svm_allocator_allocate(allocator, PAGE_SIZE << order, gfp,
				       SVM_ALLOCATION_ORDER);
}

#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
struct svm_source_mapping {
	unsigned long pa;
	unsigned long va;
	unsigned long size;
	unsigned long region_start;
	unsigned long region_size;
	bool dontcopy;
};

/* Copy only numeric metadata while the global backing lock is held. */
static int svm_snapshot_vma(struct vm_area_struct *vma,
			    struct svm_source_mapping *mapping, bool fork)
{
	struct svm_pagetable *pt = vma->vm_mm->svm_pagetable;
	struct vm_region *region = vma->vm_region;
	unsigned long address, mapped, offset, end;
	int ret;

	lockdep_assert_held(&nommu_region_sem);
	if (!region || vma->vm_end <= vma->vm_start ||
	    !IS_ALIGNED(vma->vm_start, PAGE_SIZE) ||
	    !IS_ALIGNED(vma->vm_end, PAGE_SIZE))
		return -EINVAL;
	mapping->va = vma->vm_start;
	mapping->size = vma->vm_end - vma->vm_start;
	mapping->dontcopy = fork && (vma->vm_flags & VM_DONTCOPY);
	if (vma->vm_pgoff < region->vm_pgoff ||
	    check_shl_overflow(vma->vm_pgoff - region->vm_pgoff,
			       PAGE_SHIFT, &offset) ||
	    check_add_overflow(region->vm_start, offset, &mapping->pa) ||
	    !IS_ALIGNED(mapping->pa, PAGE_SIZE) ||
	    check_add_overflow(mapping->pa, mapping->size, &end) ||
	    region->vm_start >= region->vm_end ||
	    region->vm_end > region->vm_top || end > region->vm_end)
		return -EFAULT;
	mapping->region_start = region->vm_start;
	mapping->region_size = region->vm_top - region->vm_start;
	/* DONTCOPY can omit a native VMA that has no software PTEs. */
	if (mapping->dontcopy)
		return 0;
	for (address = vma->vm_start; address < vma->vm_end; address += PAGE_SIZE) {
		ret = svm_pagetable_lookup(pt, address, &mapped);
		if (ret)
			return ret;
		if (mapped != mapping->pa + address - vma->vm_start)
			return -EFAULT;
	}
	return 0;
}

/*
 * Reback is not fork: DONTCOPY views still belong to this live MM. Capture every
 * view of the exact retained region before reserving its allocation/slack.
 */
int svm_allocator_prepare_reback(struct vm_area_struct *vma,
				 struct svm_history **view, struct svm_history **draft)
{
	struct mm_struct *mm = vma->vm_mm;
	struct svm_allocator *allocator = svm_pagetable_allocator(mm->svm_pagetable);
	struct vm_region *region = vma->vm_region;
	struct svm_source_mapping *mappings;
	struct vm_area_struct *entry;
	struct vma_iterator vmi;
	unsigned int nr = 0, i = 0;
	unsigned long canonical;
	int ret;

	mmap_assert_locked(mm);
	lockdep_assert_not_held(&nommu_region_sem);
	if (!allocator || !view || !draft || !region)
		return -EINVAL;
	lockdep_assert_held(&allocator->reback_lock);
	*view = NULL;
	*draft = NULL;
	vma_iter_init(&vmi, mm, 0);
	for_each_vma(vmi, entry) {
		if (entry->vm_region != region)
			continue;
		if (nr == UINT_MAX)
			return -EOVERFLOW;
		nr++;
	}
	if (!nr)
		return -ENOENT;
	mappings = kvmalloc_array(nr, sizeof(*mappings), GFP_KERNEL);
	if (!mappings)
		return -ENOMEM;
	*view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(*view, GFP_KERNEL, draft);
	if (ret)
		goto out;
	vma_iter_init(&vmi, mm, 0);
	down_read(&nommu_region_sem);
	for_each_vma(vmi, entry) {
		if (entry->vm_region != region)
			continue;
		if (!svm_user_address(mm, entry->vm_start) ||
		    (entry->vm_flags & (VM_IO | VM_PFNMAP))) {
			ret = -EOPNOTSUPP;
			break;
		}
		ret = svm_snapshot_vma(entry, &mappings[i++], false);
		if (ret)
			break;
	}
	up_read(&nommu_region_sem);
	if (!ret && i != nr)
		ret = -EAGAIN;
	if (ret)
		goto out;
	for (i = 0; i < nr; i++) {
		ret = svm_history_add(*draft, mappings[i].pa, mappings[i].va,
				      mappings[i].size, GFP_KERNEL);
		if (ret)
			goto out;
	}
	/* Adding a current numeric collision must not invent a different owner. */
	for (i = 0; i < nr; i++) {
		ret = svm_history_resolve(*draft, mappings[i].pa, mappings[i].size, &canonical);
		if (ret || canonical != mappings[i].va) {
			ret = ret ?: -ESTALE;
			goto out;
		}
	}
	ret = svm_history_reserve(*draft, mappings[0].region_start,
				  mappings[0].region_size, GFP_KERNEL);
out:
	kvfree(mappings);
	if (ret) {
		svm_history_put(*draft);
		svm_history_put(*view);
		*draft = NULL;
		*view = NULL;
	}
	return ret;
}
#endif

int svm_allocator_snapshot(struct mm_struct *parent,
			   const struct svm_source_span *extra, unsigned int nr_extra,
			   struct svm_allocator **out)
{
#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
	struct svm_allocator *allocator, *source;
	struct svm_history *view, *draft;
	struct svm_reloc *parent_map;
	struct svm_source_mapping *mappings = NULL;
	struct vm_area_struct *vma;
	struct vma_iterator vmi;
	unsigned int i, nr = 0;
	int ret;

	if (!parent || !out || (nr_extra && !extra) ||
	    nr_extra > SVM_RELOC_MAX_INTERVALS)
		return -EINVAL;
	mmap_assert_write_locked(parent);
	lockdep_assert_not_held(&nommu_region_sem);
	vma_iter_init(&vmi, parent, 0);
	*out = NULL;
	if (!svm_pagetable_source_history_enabled(parent->svm_pagetable))
		return 0;
	source = svm_pagetable_allocator(parent->svm_pagetable);
	ret = svm_allocator_create(source ? &source->limits :
					 &svm_allocator_default_limits, &allocator);
	if (ret)
		return ret;
	view = svm_allocator_history_get(source ?: allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (ret)
		goto free_allocator;
	ret = svm_reloc_create(allocator->limits.history_intervals, GFP_KERNEL, &parent_map);
	if (ret)
		goto free_draft;
	/* The mmap write lock stabilizes the tree across descriptor allocation. */
	for_each_vma(vmi, vma) {
		if (nr == UINT_MAX) {
			ret = -EOVERFLOW;
			goto free_current;
		}
		nr++;
	}
	if (nr) {
		mappings = kvmalloc_array(nr, sizeof(*mappings), GFP_KERNEL);
		if (!mappings) {
			ret = -ENOMEM;
			goto free_current;
		}
	}
	vma_iter_init(&vmi, parent, 0);
	i = 0;
	down_read(&nommu_region_sem);
	for_each_vma(vmi, vma) {
		ret = svm_snapshot_vma(vma, &mappings[i++], true);
		if (ret)
			break;
	}
	up_read(&nommu_region_sem);
	if (ret)
		goto free_mappings;
	/* Excluded aliases are still ambiguous parent physical identities. */
	for (i = 0; i < nr; i++) {
		ret = svm_reloc_add(parent_map, mappings[i].pa, mappings[i].va,
				    mappings[i].size, GFP_KERNEL);
		if (ret)
			goto free_mappings;
	}
	/* Install every live binding before any retained span becomes reserved-only. */
	for (i = 0; i < nr; i++) {
		if (mappings[i].dontcopy)
			continue;
		ret = svm_history_add(draft, mappings[i].pa, mappings[i].va,
				      mappings[i].size, GFP_KERNEL);
		if (ret)
			goto free_mappings;
	}
	for (i = 0; i < nr; i++) {
		if (!mappings[i].dontcopy)
			continue;
		ret = svm_history_retire(draft, mappings[i].va, mappings[i].size, GFP_KERNEL);
		if (ret)
			goto free_mappings;
	}
	for (i = 0; i < nr; i++) {
		ret = svm_history_reserve(draft, mappings[i].region_start,
					  mappings[i].region_size, GFP_KERNEL);
		if (ret)
			goto free_mappings;
	}
	for (i = 0; i < nr_extra; i++) {
		ret = svm_history_reserve(draft, extra[i].start, extra[i].size,
					  GFP_KERNEL);
		if (ret)
			goto free_mappings;
	}
	ret = svm_allocator_history_replace(allocator, draft);
	if (ret)
		goto free_mappings;
	kvfree(mappings);
	svm_reloc_destroy(parent_map);
	*out = allocator;
	return 0;

free_mappings:
	kvfree(mappings);
free_current:
	svm_reloc_destroy(parent_map);
free_draft:
	svm_history_put(draft);
free_allocator:
	svm_allocator_destroy(allocator);
	return ret;
#else
	if (!out)
		return -EINVAL;
	*out = NULL;
	return 0;
#endif
}
