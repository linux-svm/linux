// SPDX-License-Identifier: GPL-2.0-only
/* ARM-owned contiguous storage for the common SVM page table. */

#include <linux/errno.h>
#include <linux/gfp.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/slab.h>
#include <linux/smp.h>
#include <linux/svm_allocator.h>
#include <linux/svm_pagetable.h>
#include <asm/svm_table.h>
#include <asm/svm_fork.h>

struct arm_svm_table {
	struct svm_pagetable_ops ops;
	struct svm_pagetable *pt;
	unsigned long arena;
	unsigned int order;
	unsigned int next_slot;
	unsigned int slots;
};

static void *arm_svm_alloc_page(void *context, unsigned long *user_addr)
{
	struct arm_svm_table *table = context;
	unsigned long page;

	if (table->next_slot == table->slots)
		return NULL;
	page = table->arena + table->next_slot++ * PAGE_SIZE;
	/* NOMMU ARM has no separate host alias for table pages. */
	*user_addr = page;
	return (void *)page;
}

static void arm_svm_release_page(void *context, void *page,
				 unsigned long user_addr)
{
	/* The owning arena is freed once, after all common-table releases. */
}

static void arm_svm_publish_sequence(void *context, u64 sequence)
{
	struct arm_svm_table *table = context;
	struct svm_stack_header *header = (void *)(table->arena + PAGE_SIZE -
						 SVM_STACK_HEADER_SIZE);

	/* HI first: a reader across carry may overshoot, never undershoot. */
	smp_store_release(&header->gen_hi, upper_32_bits(sequence));
	/* Release LO after HI so hi/lo/hi cannot observe a carried undershoot. */
	smp_store_release(&header->gen_lo, lower_32_bits(sequence));
}

static_assert(!(VM_ARM_SVM_NATIVE_ALIAS & (VM_MAPPED_COPY | VM_MAYOVERLAY |
					 VM_UFFD_WP)));

static const struct svm_pagetable_ops arm_svm_table_ops = {
	.allocate = arm_svm_alloc_page,
	.release = arm_svm_release_page,
	.physical_pins = true,
	.relro_regions = true,
	.share_regions = true,
	.source_history = true,
	.validate_fork_entry = arm_svm_validate_fork_entry,
	.publish_sequence = arm_svm_publish_sequence,
	.bootstrap_flags = VM_ARM_SVM_NATIVE_ALIAS,
	.prepare_fork = arm_svm_mm_prepare_fork,
	/* Eager private fork uses the staged registry/pin and frame repair. */
	.fork = true,
	.fork_with_metadata = true,
};

static int arm_svm_table_alloc(unsigned int max_leaves,
			       struct svm_allocator *allocator, bool private_cow,
			       struct arm_svm_table **out)
{
	struct arm_svm_table *table;
	struct svm_stack_header *header;
	int ret;

	if (!out || !max_leaves || max_leaves > SVM_PT_LEVEL_ENTRIES)
		return -EINVAL;
	*out = NULL;
	table = kzalloc_obj(*table);
	if (!table)
		return -ENOMEM;
	/* One metadata prefix page, one root page, then bounded leaf slots. */
	table->slots = max_leaves + 2;
	table->order = get_order(table->slots * PAGE_SIZE);
	table->arena = (unsigned long)svm_allocator_alloc_order(allocator, table->order,
							     GFP_KERNEL | __GFP_ZERO);
	if (IS_ERR_VALUE(table->arena)) {
		ret = (long)table->arena;
		goto free_table;
	}
	table->next_slot = 1;
	table->ops = arm_svm_table_ops;
	table->ops.private_cow = private_cow;
	ret = svm_pagetable_create(&table->ops, table, ARM_SVM_VA_BASE,
				   &table->pt);
	if (ret)
		goto free_arena;
	/* Source identity and private-span validation also serve eager fork. */
	if (table->ops.source_history && !allocator) {
		struct svm_allocator *initial;

		ret = svm_allocator_create(&svm_allocator_default_limits, &initial);
		if (ret)
			goto destroy_pt;
		ret = svm_pagetable_install_allocator(table->pt, initial);
		if (ret) {
			svm_allocator_destroy(initial);
			goto destroy_pt;
		}
	}
	static_assert(sizeof(*header) == SVM_STACK_HEADER_SIZE);
	header = (void *)(table->arena + PAGE_SIZE - SVM_STACK_HEADER_SIZE);
	WRITE_ONCE(header->policy, SVM_STACK_POLICY_FORCE_VA);
	/* Sequence and policy are initialized before publishing a valid stamp. */
	smp_store_release(&header->stamp, SVM_STACK_HEADER_STAMP);
	*out = table;
	return 0;

destroy_pt:
	svm_pagetable_destroy(table->pt);
free_arena:
	free_pages(table->arena, table->order);
free_table:
	kfree(table);
	return ret;
}

int arm_svm_table_create(unsigned int max_leaves, struct arm_svm_table **out)
{
	return arm_svm_table_alloc(max_leaves, NULL, true, out);
}

#ifdef CONFIG_ARM_SVM_TABLE_KUNIT_TEST
/* Detached COW fixtures; production capability is gated by runtime policy. */
int arm_svm_test_table_create_cow(unsigned int max_leaves, struct arm_svm_table **out)
{
	return arm_svm_table_alloc(max_leaves, NULL, true, out);
}

int arm_svm_test_table_create_cow_allocator(unsigned int max_leaves,
					    struct svm_allocator *allocator,
					   struct arm_svm_table **out)
{
	int ret;

	if (!allocator)
		return -EINVAL;
	ret = arm_svm_table_alloc(max_leaves, allocator, true, out);
	if (ret)
		return ret;
	ret = svm_pagetable_install_allocator((*out)->pt, allocator);
	if (ret) {
		arm_svm_table_destroy(*out);
		*out = NULL;
	}
	return ret;
}
#endif

void arm_svm_table_destroy(struct arm_svm_table *table)
{
	if (!table)
		return;
	svm_pagetable_destroy(table->pt);
	free_pages(table->arena, table->order);
	kfree(table);
}

struct svm_pagetable *arm_svm_pagetable(struct arm_svm_table *table)
{
	return table->pt;
}

void arm_svm_table_bounds(const struct arm_svm_table *table,
			 unsigned long *start, unsigned long *size)
{
	*start = table->arena;
	*size = PAGE_SIZE << table->order;
}

void arm_svm_table_user_bounds(const struct arm_svm_table *table,
			       unsigned long *start, unsigned long *size)
{
	*start = svm_pagetable_user_root(table->pt) - SVM_STACK_HEADER_SIZE;
	*size = (PAGE_SIZE << table->order) - PAGE_SIZE + SVM_STACK_HEADER_SIZE;
}

int arm_svm_mm_prepare(struct mm_struct *mm, unsigned int max_leaves)
{
	struct arm_svm_table *table;
	int ret;

	mmap_assert_write_locked(mm);
	if (!max_leaves || max_leaves > SVM_PT_LEVEL_ENTRIES)
		return -EINVAL;
	table = mm->context.svm_table;
	if (table)
		return max_leaves <= table->slots - 2 ? 0 : -ENOSPC;
	ret = arm_svm_table_create(max_leaves, &table);
	if (!ret) {
		mm->svm_pagetable = table->pt;
		smp_store_release(&mm->context.svm_table, table);
	}
	return ret;
}

int arm_svm_mm_prepare_fork(struct mm_struct *child, struct mm_struct *parent,
			    struct svm_allocator *allocator)
{
	struct arm_svm_table *table, *copy;
	struct svm_history *view, *draft;
	int ret;

	mmap_assert_write_locked(parent);
	mmap_assert_write_locked(child);
	if (child == parent || child->context.svm_table || child->svm_pagetable ||
	    child->svm_runtime_ready)
		return -EINVAL;
	table = parent->context.svm_table;
	if (!table || parent->svm_pagetable != table->pt)
		return -EINVAL;
	if (allocator) {
		/* Reserve the complete parent arena, including unexposed prefix/slack. */
		view = svm_allocator_history_get(allocator);
		ret = svm_history_clone(view, GFP_KERNEL, &draft);
		svm_history_put(view);
		if (ret)
			return ret;
		ret = svm_history_reserve(draft, table->arena,
					  PAGE_SIZE << table->order, GFP_KERNEL);
		if (!ret)
			ret = svm_allocator_history_replace(allocator, draft);
		if (ret) {
			svm_history_put(draft);
			return ret;
		}
	}
	/* Own a fresh root/header and the same bounded leaf capacity, not its PTEs. */
	ret = arm_svm_table_alloc(table->slots - 2, allocator, table->ops.private_cow, &copy);
	if (!ret) {
		child->svm_pagetable = copy->pt;
		/* Publish only after the private root/header are fully initialized. */
		smp_store_release(&child->context.svm_table, copy);
	}
	return ret;
}

int arm_svm_prepare_exec(struct mm_struct *mm)
{
	int ret;

	mmap_write_lock(mm);
	ret = arm_svm_mm_prepare(mm, ARM_SVM_EXEC_LEAVES);
	mmap_write_unlock(mm);
	return ret;
}

struct svm_pagetable *arm_svm_mm_pagetable(struct mm_struct *mm)
{
	struct arm_svm_table *table = smp_load_acquire(&mm->context.svm_table);

	/* The arena is never replaced or freed while this mm has readers. */
	return table ? table->pt : NULL;
}
