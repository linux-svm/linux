// SPDX-License-Identifier: GPL-2.0-only
/* Architecture-neutral SVM L1/L2 page-table storage. */

#include <linux/compiler.h>
#include <linux/errno.h>
#include <linux/irqflags.h>
#include <linux/mm.h>
#include <linux/overflow.h>
#include <linux/sizes.h>
#include <linux/slab.h>
#include <linux/smp.h>
#include <linux/string.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_registry.h>
#include <linux/svm_pin.h>
#include <linux/svm_share.h>
#include <linux/svm_relro.h>
#include <linux/svm_allocator.h>

/* Kept in the kernel-only backing entries, never in user-visible leaves. */
#define SVM_PT_PRIVATE_COW	BIT(1)

struct svm_pt_leaf {
	unsigned long *kernel;
	unsigned long *backing;
	unsigned long user;
};

struct svm_pagetable {
	struct svm_allocator *allocator;
	struct svm_registry *registry;
	struct svm_pins *pins;
	struct svm_shares *shares;
	struct svm_relros *relros;
	const struct svm_pagetable_ops *ops;
	void *context;
	unsigned long base;
	unsigned long *root;
	unsigned long user_root;
	unsigned long generation;
	u64 sequence;
	unsigned int write_depth;
	/* L2 pages remain allocated until teardown, even after their last unmap. */
	struct svm_pt_leaf leaves[SVM_PT_LEVEL_ENTRIES];
};

/* Writers are serialized by the owning mapping/backing locks. */
static void svm_pt_publish_sequence(struct svm_pagetable *pt)
{
	if (pt->ops->publish_sequence)
		pt->ops->publish_sequence(pt->context, pt->sequence);
}

static void svm_pt_write_begin(struct svm_pagetable *pt)
{
	if (pt->write_depth++)
		return;
	if (pt->sequence != U64_MAX)
		pt->sequence++;
	svm_pt_publish_sequence(pt);
	/* Readers must see odd before any table mutation becomes visible. */
	smp_wmb();
}

static void svm_pt_write_end(struct svm_pagetable *pt)
{
	if (--pt->write_depth)
		return;
	/* Publish completed table stores before the next stable sequence. */
	smp_wmb();
	if (pt->sequence != U64_MAX) {
		pt->sequence++;
		/* Zero is reserved for invalid anchor bindings across epoch carry. */
		if (!lower_32_bits(pt->sequence))
			pt->sequence += 2;
	}
	svm_pt_publish_sequence(pt);
}

static bool svm_pt_in_range(const struct svm_pagetable *pt,
			    unsigned long va)
{
	return va >= pt->base && va - pt->base < SVM_PT_SPAN;
}

int svm_pagetable_create(const struct svm_pagetable_ops *ops, void *context,
			 unsigned long va_base, struct svm_pagetable **out)
{
	struct svm_pagetable *pt;
	unsigned long user_root;
	void *root;

	if (!ops || !ops->allocate || !ops->release || !out ||
	    !IS_ALIGNED(va_base, SVM_PT_SPAN))
		return -EINVAL;
	if (PAGE_SIZE != SZ_4K ||
	    SVM_PT_LEVEL_ENTRIES * sizeof(unsigned long) > PAGE_SIZE)
		return -EOPNOTSUPP;

	pt = kzalloc(sizeof(*pt), GFP_KERNEL);
	if (!pt)
		return -ENOMEM;
	root = ops->allocate(context, &user_root);
	if (!root) {
		kfree(pt);
		return -ENOMEM;
	}
	if (!IS_ALIGNED((unsigned long)root, PAGE_SIZE) ||
	    !IS_ALIGNED(user_root, PAGE_SIZE)) {
		ops->release(context, root, user_root);
		kfree(pt);
		return -EINVAL;
	}
	memset(root, 0, PAGE_SIZE);
	pt->ops = ops;
	pt->context = context;
	pt->base = va_base;
	pt->root = root;
	pt->user_root = user_root;
	pt->sequence = 2;
	svm_pt_publish_sequence(pt);
	*out = pt;
	return 0;
}

void svm_pagetable_destroy(struct svm_pagetable *pt)
{
	unsigned int i;

	if (!pt)
		return;
	for (i = 0; i < SVM_PT_LEVEL_ENTRIES; i++) {
		if (pt->leaves[i].kernel)
			pt->ops->release(pt->context, pt->leaves[i].kernel,
					   pt->leaves[i].user);
		kfree(pt->leaves[i].backing);
	}
	svm_share_destroy(pt->shares);
	svm_relro_destroy(pt->relros);
	svm_registry_destroy(pt->registry);
	svm_pins_destroy(pt->pins);
	svm_allocator_destroy(pt->allocator);
	pt->ops->release(pt->context, pt->root, pt->user_root);
	kfree(pt);
}

struct svm_allocator *svm_pagetable_allocator(const struct svm_pagetable *pt)
{
	return pt ? READ_ONCE(pt->allocator) : NULL;
}

bool svm_pagetable_source_history_enabled(const struct svm_pagetable *pt)
{
	return pt && pt->ops->source_history;
}

int svm_pagetable_install_allocator(struct svm_pagetable *pt,
				    struct svm_allocator *allocator)
{
	if (!svm_pagetable_source_history_enabled(pt) || !allocator || pt->allocator)
		return -EINVAL;
	WRITE_ONCE(pt->allocator, allocator);
	return 0;
}

int svm_pagetable_resolve_source(const struct svm_pagetable *pt,
				 unsigned long source, unsigned long size,
				 unsigned long *va)
{
	return svm_allocator_resolve(svm_pagetable_allocator(pt), source, size, va);
}

struct svm_registry *svm_pagetable_registry(const struct svm_pagetable *pt)
{
	return pt ? READ_ONCE(pt->registry) : NULL;
}

int svm_pagetable_validate_fork_entry(const struct svm_pagetable *pt,
				      unsigned int kind, unsigned long va,
				     const void *bytes, size_t size,
				     unsigned long *continuation)
{
	if (!pt || !pt->ops->validate_fork_entry)
		return -EOPNOTSUPP;
	return pt->ops->validate_fork_entry(kind, va, bytes, size, continuation);
}

void svm_pagetable_set_registry(struct svm_pagetable *pt, struct svm_registry *registry)
{
	WRITE_ONCE(pt->registry, registry);
}

struct svm_pins *svm_pagetable_pins(const struct svm_pagetable *pt)
{
	return pt ? READ_ONCE(pt->pins) : NULL;
}

void svm_pagetable_set_pins(struct svm_pagetable *pt, struct svm_pins *pins)
{
	WRITE_ONCE(pt->pins, pins);
}

struct svm_shares *svm_pagetable_shares(const struct svm_pagetable *pt)
{
	return pt ? pt->shares : NULL;
}

void svm_pagetable_set_shares(struct svm_pagetable *pt, struct svm_shares *shares)
{
	pt->shares = shares;
}

struct svm_relros *svm_pagetable_relros(const struct svm_pagetable *pt)
{
	return pt ? pt->relros : NULL;
}

void svm_pagetable_set_relros(struct svm_pagetable *pt, struct svm_relros *rows)
{
	pt->relros = rows;
}

bool svm_pagetable_relro_enabled(const struct svm_pagetable *pt)
{
	return pt && pt->ops->relro_regions;
}

bool svm_pagetable_share_enabled(const struct svm_pagetable *pt)
{
	return pt && pt->ops->share_regions;
}

bool svm_pagetable_pin_enabled(const struct svm_pagetable *pt)
{
	return pt && pt->ops->physical_pins;
}

unsigned long svm_pagetable_user_root(const struct svm_pagetable *pt)
{
	return pt->user_root;
}

unsigned long svm_pagetable_base(const struct svm_pagetable *pt)
{
	return pt->base;
}

u64 svm_pagetable_sequence(const struct svm_pagetable *pt)
{
	unsigned long flags;
	u64 sequence;

	local_irq_save(flags);
	sequence = READ_ONCE(pt->sequence);
	local_irq_restore(flags);
	return sequence;
}

unsigned long svm_pagetable_generation(const struct svm_pagetable *pt)
{
	return READ_ONCE(pt->generation);
}

void svm_pagetable_changed(struct svm_pagetable *pt)
{
	svm_pt_write_begin(pt);
	pt->generation++;
	svm_pt_write_end(pt);
}

unsigned long svm_pagetable_bootstrap_flags(const struct svm_pagetable *pt)
{
	return pt->ops->bootstrap_flags;
}

int svm_pagetable_prepare_fork(const struct svm_pagetable *parent_pt,
			       struct mm_struct *child, struct mm_struct *parent,
			       struct svm_allocator *allocator)
{
	if (!parent_pt)
		return -EINVAL;
	if (parent_pt->ops->prepare_fork)
		return parent_pt->ops->prepare_fork(child, parent, allocator);
	return 0;
}

static unsigned long svm_pt_user_target(const struct svm_pagetable *pt,
					unsigned long va, unsigned long backing)
{
	if (pt->ops->user_target)
		return pt->ops->user_target(pt->context, va, backing);
	return backing;
}

static unsigned long svm_pt_backing_entry(const struct svm_pt_leaf *leaf,
					  unsigned int index)
{
	if (leaf->backing)
		return READ_ONCE(leaf->backing[index]);
	return READ_ONCE(leaf->kernel[index]);
}

unsigned long svm_pagetable_vma_limit(const struct svm_pagetable *pt)
{
	unsigned long end;

	/* A VMA's exclusive end must fit in an unsigned long. */
	if (check_add_overflow(pt->base, SVM_PT_SPAN, &end))
		return ULONG_MAX & PAGE_MASK;
	return end;
}

static int svm_pt_prepare_leaf(struct svm_pagetable *pt, unsigned int l1)
{
	struct svm_pt_leaf *leaf = &pt->leaves[l1];
	unsigned long user_addr;
	void *page;

	if (leaf->kernel)
		return 0;
	if (pt->ops->user_target || pt->ops->private_cow) {
		leaf->backing = kzalloc_objs(*leaf->backing, SVM_PT_LEVEL_ENTRIES);
		if (!leaf->backing)
			return -ENOMEM;
	}
	page = pt->ops->allocate(pt->context, &user_addr);
	if (!page) {
		kfree(leaf->backing);
		leaf->backing = NULL;
		return -ENOMEM;
	}
	if (!IS_ALIGNED((unsigned long)page, PAGE_SIZE) ||
	    !IS_ALIGNED(user_addr, PAGE_SIZE)) {
		pt->ops->release(pt->context, page, user_addr);
		kfree(leaf->backing);
		leaf->backing = NULL;
		return -EINVAL;
	}
	memset(page, 0, PAGE_SIZE);
	leaf->kernel = page;
	leaf->user = user_addr;
	/* The backend publishes this alias before the mm returns to user. */
	smp_store_release(&pt->root[l1], user_addr | SVM_PT_VALID);
	return 0;
}

int svm_pagetable_map(struct svm_pagetable *pt, unsigned long va,
		      unsigned long target)
{
	struct svm_pt_leaf *leaf;
	unsigned long offset, user_target;
	unsigned int l1, l2;
	int ret;

	if (!pt || !svm_pt_in_range(pt, va) ||
	    !IS_ALIGNED(va, PAGE_SIZE) || !IS_ALIGNED(target, PAGE_SIZE))
		return -EINVAL;
	user_target = svm_pt_user_target(pt, va, target);
	if (!IS_ALIGNED(user_target, PAGE_SIZE))
		return -EINVAL;
	offset = va - pt->base;
	l1 = (offset >> SVM_PT_L1_SHIFT) & SVM_PT_INDEX_MASK;
	l2 = (offset >> SVM_PT_L2_SHIFT) & SVM_PT_INDEX_MASK;
	ret = svm_pt_prepare_leaf(pt, l1);
	if (ret)
		return ret;
	leaf = &pt->leaves[l1];
	if (READ_ONCE(leaf->kernel[l2]) & SVM_PT_VALID)
		return -EEXIST;
	svm_pt_write_begin(pt);
	if (leaf->backing)
		WRITE_ONCE(leaf->backing[l2], target | SVM_PT_VALID);
	WRITE_ONCE(leaf->kernel[l2], user_target | SVM_PT_VALID);
	pt->generation++;
	svm_pt_write_end(pt);
	return 0;
}

int svm_pagetable_unmap(struct svm_pagetable *pt, unsigned long va)
{
	struct svm_pt_leaf *leaf;
	unsigned long offset;
	unsigned int l1, l2;

	if (!pt || !svm_pt_in_range(pt, va) || !IS_ALIGNED(va, PAGE_SIZE))
		return -EINVAL;
	offset = va - pt->base;
	l1 = (offset >> SVM_PT_L1_SHIFT) & SVM_PT_INDEX_MASK;
	l2 = (offset >> SVM_PT_L2_SHIFT) & SVM_PT_INDEX_MASK;
	leaf = &pt->leaves[l1];
	if (!leaf->kernel || !(READ_ONCE(leaf->kernel[l2]) & SVM_PT_VALID))
		return -ENOENT;
	svm_pt_write_begin(pt);
	svm_share_invalidate(pt->shares, va, PAGE_SIZE);
	svm_relro_invalidate(pt->relros, va, PAGE_SIZE);
	svm_registry_invalidate(pt->registry, va, PAGE_SIZE);
	WRITE_ONCE(leaf->kernel[l2], 0);
	if (leaf->backing)
		WRITE_ONCE(leaf->backing[l2], 0);
	pt->generation++;
	svm_pt_write_end(pt);
	return 0;
}

static bool svm_pt_valid_range(const struct svm_pagetable *pt,
			       unsigned long va, size_t length)
{
	return pt && length && IS_ALIGNED(va, PAGE_SIZE) &&
	       IS_ALIGNED(length, PAGE_SIZE) && va >= pt->base &&
	       va - pt->base < SVM_PT_SPAN &&
	       length <= SVM_PT_SPAN - (va - pt->base);
}

bool svm_pagetable_fork_enabled(const struct svm_pagetable *pt)
{
	return pt && pt->ops->fork &&
	       (pt->ops->fork_with_metadata ||
		(!svm_registry_active(pt->registry) &&
		 !svm_pins_active(pt->pins)));
}

bool svm_pagetable_cow_enabled(const struct svm_pagetable *pt)
{
	return pt && pt->ops->private_cow;
}

bool svm_pagetable_cow(const struct svm_pagetable *pt, unsigned long va)
{
	const struct svm_pt_leaf *leaf;
	unsigned long offset, entry;
	unsigned int l1, l2;

	if (!svm_pagetable_cow_enabled(pt) || !svm_pt_in_range(pt, va))
		return false;
	offset = va - pt->base;
	l1 = (offset >> SVM_PT_L1_SHIFT) & SVM_PT_INDEX_MASK;
	l2 = (offset >> SVM_PT_L2_SHIFT) & SVM_PT_INDEX_MASK;
	leaf = &pt->leaves[l1];
	if (!leaf->backing)
		return false;
	entry = READ_ONCE(leaf->backing[l2]);
	return (entry & (SVM_PT_VALID | SVM_PT_PRIVATE_COW)) ==
		(SVM_PT_VALID | SVM_PT_PRIVATE_COW);
}

int svm_pagetable_set_cow(struct svm_pagetable *pt, unsigned long va,
			  size_t length, bool cow)
{
	unsigned long offset, entry, updated;
	unsigned int l1, l2;
	bool changed = false;
	size_t done;

	if (!svm_pagetable_cow_enabled(pt))
		return cow ? -EOPNOTSUPP : 0;
	if (!svm_pt_valid_range(pt, va, length))
		return -EINVAL;
	/* Validate the complete range before changing any private entry. */
	for (done = 0; done < length; done += PAGE_SIZE) {
		offset = va + done - pt->base;
		l1 = (offset >> SVM_PT_L1_SHIFT) & SVM_PT_INDEX_MASK;
		l2 = (offset >> SVM_PT_L2_SHIFT) & SVM_PT_INDEX_MASK;
		if (!pt->leaves[l1].backing ||
		    !(READ_ONCE(pt->leaves[l1].backing[l2]) & SVM_PT_VALID))
			return -ENOENT;
	}
	svm_pt_write_begin(pt);
	for (done = 0; done < length; done += PAGE_SIZE) {
		offset = va + done - pt->base;
		l1 = (offset >> SVM_PT_L1_SHIFT) & SVM_PT_INDEX_MASK;
		l2 = (offset >> SVM_PT_L2_SHIFT) & SVM_PT_INDEX_MASK;
		entry = READ_ONCE(pt->leaves[l1].backing[l2]);
		updated = cow ? entry | SVM_PT_PRIVATE_COW : entry & ~SVM_PT_PRIVATE_COW;
		WRITE_ONCE(pt->leaves[l1].backing[l2], updated);
		changed |= updated != entry;
	}
	if (changed)
		pt->generation++;
	svm_pt_write_end(pt);
	return 0;
}

int svm_pagetable_prepare_map_range(struct svm_pagetable *pt,
				    unsigned long va, unsigned long target,
				    size_t length)
{
	unsigned long offset;
	unsigned long user_target;
	unsigned int l1;
	size_t done;
	int ret;

	if (!svm_pt_valid_range(pt, va, length) ||
	    !IS_ALIGNED(target, PAGE_SIZE) ||
	    target > ULONG_MAX - (length - PAGE_SIZE))
		return -EINVAL;
	for (done = 0; done < length; done += PAGE_SIZE) {
		user_target = svm_pt_user_target(pt, va + done, target + done);
		if (!IS_ALIGNED(user_target, PAGE_SIZE))
			return -EINVAL;
	}
	for (done = 0; done < length; done += PAGE_SIZE) {
		offset = va + done - pt->base;
		l1 = (offset >> SVM_PT_L1_SHIFT) & SVM_PT_INDEX_MASK;
		ret = svm_pt_prepare_leaf(pt, l1);
		if (ret)
			return ret;
	}
	return 0;
}

int svm_pagetable_map_range(struct svm_pagetable *pt, unsigned long va,
			    unsigned long target, size_t length)
{
	size_t done;
	int ret;

	if (!svm_pt_valid_range(pt, va, length) ||
	    !IS_ALIGNED(target, PAGE_SIZE) ||
	    target > ULONG_MAX - (length - PAGE_SIZE))
		return -EINVAL;
	svm_pt_write_begin(pt);
	for (done = 0; done < length; done += PAGE_SIZE) {
		ret = svm_pagetable_map(pt, va + done, target + done);
		if (ret) {
			while (done) {
				done -= PAGE_SIZE;
				svm_pagetable_unmap(pt, va + done);
			}
			svm_pt_write_end(pt);
			return ret;
		}
	}
	svm_pt_write_end(pt);
	return 0;
}

int svm_pagetable_unmap_range(struct svm_pagetable *pt, unsigned long va,
			      size_t length)
{
	unsigned long target;
	size_t done;
	int ret;

	if (!svm_pt_valid_range(pt, va, length))
		return -EINVAL;
	/* A missing page must leave the rest of the mapping intact. */
	for (done = 0; done < length; done += PAGE_SIZE) {
		ret = svm_pagetable_lookup(pt, va + done, &target);
		if (ret)
			return ret;
	}
	svm_pt_write_begin(pt);
	for (done = 0; done < length; done += PAGE_SIZE)
		svm_pagetable_unmap(pt, va + done);
	svm_pt_write_end(pt);
	return 0;
}

static void svm_pt_commit_replace(struct svm_pagetable *pt, unsigned long va,
				  unsigned long target, size_t length)
{
	unsigned long offset;
	unsigned int l1, l2;
	size_t done;

	svm_pt_write_begin(pt);
	for (done = 0; done < length; done += PAGE_SIZE) {
		offset = va + done - pt->base;
		l1 = (offset >> SVM_PT_L1_SHIFT) & SVM_PT_INDEX_MASK;
		l2 = (offset >> SVM_PT_L2_SHIFT) & SVM_PT_INDEX_MASK;
		/* UML's user alias remains stable when its physical backing moves. */
		if ((READ_ONCE(pt->leaves[l1].kernel[l2]) & SVM_PT_VALID) &&
		    ((READ_ONCE(pt->leaves[l1].kernel[l2]) & SVM_PT_ADDR_MASK) !=
			     svm_pt_user_target(pt, va + done, target + done) ||
		     (pt->leaves[l1].backing &&
		      (READ_ONCE(pt->leaves[l1].backing[l2]) & SVM_PT_ADDR_MASK) !=
			      target + done))) {
			svm_share_invalidate(pt->shares, va + done, PAGE_SIZE);
			svm_relro_invalidate(pt->relros, va + done, PAGE_SIZE);
			svm_registry_invalidate(pt->registry, va + done, PAGE_SIZE);
		}
		if (pt->leaves[l1].backing)
			WRITE_ONCE(pt->leaves[l1].backing[l2], (target + done) | SVM_PT_VALID);
		WRITE_ONCE(pt->leaves[l1].kernel[l2],
			   svm_pt_user_target(pt, va + done, target + done) | SVM_PT_VALID);
	}
	pt->generation++;
	svm_pt_write_end(pt);
}

int svm_pagetable_prepare_private(struct svm_pagetable *pt, unsigned long va,
				  unsigned long target, size_t length)
{
	unsigned long offset, previous;
	unsigned int l1;
	size_t done;
	int ret;

	if (!svm_pt_valid_range(pt, va, length) || !IS_ALIGNED(target, PAGE_SIZE) ||
	    target > ULONG_MAX - (length - PAGE_SIZE))
		return -EINVAL;
	for (done = 0; done < length; done += PAGE_SIZE) {
		if (!IS_ALIGNED(svm_pt_user_target(pt, va + done, target + done), PAGE_SIZE))
			return -EINVAL;
		ret = svm_pagetable_lookup(pt, va + done, &previous);
		if (ret)
			return ret;
		offset = va + done - pt->base;
		l1 = (offset >> SVM_PT_L1_SHIFT) & SVM_PT_INDEX_MASK;
		if (!pt->leaves[l1].kernel)
			return -ENOENT;
	}
	return 0;
}

void svm_pagetable_commit_private(struct svm_pagetable *pt, unsigned long va,
				  unsigned long target, size_t length)
{
	svm_pt_commit_replace(pt, va, target, length);
}

int svm_pagetable_replace_range(struct svm_pagetable *pt, unsigned long va,
				unsigned long target, size_t old_length,
				size_t length)
{
	unsigned long offset, previous;
	unsigned int l1;
	size_t done;
	int ret;

	if (!svm_pt_valid_range(pt, va, length) || !old_length ||
	    !IS_ALIGNED(old_length, PAGE_SIZE) || old_length > length ||
	    !IS_ALIGNED(target, PAGE_SIZE) ||
	    target > ULONG_MAX - (length - PAGE_SIZE))
		return -EINVAL;
	/* All old pages must exist, and extension pages must be empty. */
	for (done = 0; done < length; done += PAGE_SIZE) {
		if (!IS_ALIGNED(svm_pt_user_target(pt, va + done, target + done),
				PAGE_SIZE))
			return -EINVAL;
		ret = svm_pagetable_lookup(pt, va + done, &previous);
		if (done < old_length) {
			if (ret)
				return ret;
		} else if (ret != -ENOENT) {
			return ret ? ret : -EEXIST;
		}
	}
	/* Finish every fallible allocation before changing any translation. */
	for (done = 0; done < length; done += PAGE_SIZE) {
		offset = va + done - pt->base;
		l1 = (offset >> SVM_PT_L1_SHIFT) & SVM_PT_INDEX_MASK;
		ret = svm_pt_prepare_leaf(pt, l1);
		if (ret)
			return ret;
	}
	svm_pt_commit_replace(pt, va, target, length);
	return 0;
}

static int svm_pt_lookup(const struct svm_pagetable *pt, unsigned long va,
			 unsigned long *target, bool user)
{
	unsigned long offset, entry;
	unsigned int l1, l2;

	if (!pt || !target || !svm_pt_in_range(pt, va))
		return -EINVAL;
	offset = va - pt->base;
	l1 = (offset >> SVM_PT_L1_SHIFT) & SVM_PT_INDEX_MASK;
	l2 = (offset >> SVM_PT_L2_SHIFT) & SVM_PT_INDEX_MASK;
	/* Pair with leaf publication before inspecting either target array. */
	if (!(smp_load_acquire(&pt->root[l1]) & SVM_PT_VALID))
		return -ENOENT;
	entry = user ? READ_ONCE(pt->leaves[l1].kernel[l2]) :
		       svm_pt_backing_entry(&pt->leaves[l1], l2);
	if (!(entry & SVM_PT_VALID))
		return -ENOENT;
	*target = (entry & SVM_PT_ADDR_MASK) |
		  (offset & ~SVM_PT_ADDR_MASK);
	return 0;
}

int svm_pagetable_lookup(const struct svm_pagetable *pt, unsigned long va,
			 unsigned long *target)
{
	return svm_pt_lookup(pt, va, target, false);
}

int svm_pagetable_user_lookup(const struct svm_pagetable *pt, unsigned long va,
			      unsigned long *target)
{
	return svm_pt_lookup(pt, va, target, true);
}

static int svm_pt_reverse_lookup(const struct svm_pagetable *pt,
				 unsigned long target, size_t size,
				 unsigned long *va, bool user)
{
	unsigned long found = 0, entry, mapped, end;
	unsigned int l1, l2;
	size_t done = 0;
	bool present = false;

	if (!pt || !va)
		return -EINVAL;
	if (!size)
		size = 1;
	if (check_add_overflow(target, size, &end))
		return -EINVAL;
	for (l1 = 0; l1 < SVM_PT_LEVEL_ENTRIES; l1++) {
		if (!pt->leaves[l1].kernel)
			continue;
		for (l2 = 0; l2 < SVM_PT_LEVEL_ENTRIES; l2++) {
			entry = user ? READ_ONCE(pt->leaves[l1].kernel[l2]) :
				svm_pt_backing_entry(&pt->leaves[l1], l2);
			if (!(entry & SVM_PT_VALID) ||
			    (entry & SVM_PT_ADDR_MASK) != (target & SVM_PT_ADDR_MASK))
				continue;
			if (present)
				return -ENOTUNIQ;
			found = pt->base + ((unsigned long)l1 << SVM_PT_L1_SHIFT) +
				((unsigned long)l2 << SVM_PT_L2_SHIFT) +
				(target & ~SVM_PT_ADDR_MASK);
			present = true;
		}
	}
	if (!present)
		return -ENOENT;
	if (size > SVM_PT_SPAN - (found - pt->base))
		return -ERANGE;
	/* An alias of a later page also makes the requested span ambiguous. */
	for (l1 = 0; l1 < SVM_PT_LEVEL_ENTRIES; l1++) {
		if (!pt->leaves[l1].kernel)
			continue;
		for (l2 = 0; l2 < SVM_PT_LEVEL_ENTRIES; l2++) {
			unsigned long phys_page, entry_va, expected_va;

			entry = user ? READ_ONCE(pt->leaves[l1].kernel[l2]) :
				svm_pt_backing_entry(&pt->leaves[l1], l2);
			phys_page = entry & SVM_PT_ADDR_MASK;
			if (!(entry & SVM_PT_VALID) ||
			    phys_page < (target & SVM_PT_ADDR_MASK) ||
			    phys_page > ((end - 1) & SVM_PT_ADDR_MASK))
				continue;
			entry_va = pt->base + ((unsigned long)l1 << SVM_PT_L1_SHIFT) +
				((unsigned long)l2 << SVM_PT_L2_SHIFT);
			expected_va = (found & SVM_PT_ADDR_MASK) +
				(phys_page - (target & SVM_PT_ADDR_MASK));
			if (entry_va != expected_va)
				return -ENOTUNIQ;
		}
	}
	while (done < size) {
		if (svm_pt_lookup(pt, found + done, &mapped, user) ||
		    mapped != target + done)
			return -ERANGE;
		done += min_t(size_t, size - done,
			      PAGE_SIZE - offset_in_page(found + done));
	}
	*va = found;
	return 0;
}

int svm_pagetable_reverse_lookup(const struct svm_pagetable *pt,
				 unsigned long target, size_t size, unsigned long *va)
{
	return svm_pt_reverse_lookup(pt, target, size, va, false);
}

int svm_pagetable_user_reverse_lookup(const struct svm_pagetable *pt,
				      unsigned long target, size_t size, unsigned long *va)
{
	return svm_pt_reverse_lookup(pt, target, size, va, true);
}

#if IS_ENABLED(CONFIG_SVM_PAGETABLE_KUNIT_TEST)
#include <kunit/test.h>

static void svm_sequence_carry_test(struct kunit *test)
{
	static const struct svm_pagetable_ops ops;
	struct svm_pagetable *pt = kunit_kzalloc(test, sizeof(*pt), GFP_KERNEL);

	KUNIT_ASSERT_NOT_NULL(test, pt);
	pt->ops = &ops;
	pt->sequence = U32_MAX - 1ULL;
	svm_pt_write_begin(pt);
	KUNIT_EXPECT_EQ(test, pt->sequence, (u64)U32_MAX);
	svm_pt_write_begin(pt);
	svm_pt_write_end(pt);
	KUNIT_EXPECT_EQ(test, pt->sequence, (u64)U32_MAX);
	svm_pt_write_end(pt);
	KUNIT_EXPECT_EQ(test, pt->sequence, (1ULL << 32) + 2);
	pt->sequence = U64_MAX - 1;
	svm_pt_write_begin(pt);
	svm_pt_write_end(pt);
	KUNIT_EXPECT_EQ(test, pt->sequence, U64_MAX);
	svm_pt_write_begin(pt);
	svm_pt_write_end(pt);
	KUNIT_EXPECT_EQ(test, pt->sequence, U64_MAX);
	KUNIT_EXPECT_EQ(test, pt->write_depth, 0U);
}

static struct kunit_case svm_sequence_cases[] = {
	KUNIT_CASE(svm_sequence_carry_test),
	{}
};

static struct kunit_suite svm_sequence_suite = {
	.name = "svm_sequence",
	.test_cases = svm_sequence_cases,
};

kunit_test_suite(svm_sequence_suite);
#endif
