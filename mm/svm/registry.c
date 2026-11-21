// SPDX-License-Identifier: GPL-2.0-only
/*
 * Per-table legacy GOT declarations, module cookies and PA-slot ownership.
 * Legacy06 semantics adapted from mm/svm/svm-registry.c and svm-fork.c in
 * donor cc652baa0323b8b84401945d2b4411cea4a74c3a (GPL-2.0-only).
 */
#include <linux/atomic.h>
#include <linux/errno.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/kdev_t.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/overflow.h>
#include <linux/sched/mm.h>
#include <linux/slab.h>
#include <linux/seq_file.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_allocator.h>
#include <linux/svm_mmap.h>
#include <linux/svm_registry.h>

#define SVM_REG_MAX_ROWS 256U
#define SVM_REG_MAX_BYTES (256UL * 1024)
#define SVM_REG_MAX_ENTRIES 32U
#define SVM_REG_MAX_ENTRY_BYTES 64UL

static atomic_long_t svm_got_modules_registered = ATOMIC_LONG_INIT(0);
static atomic_long_t svm_got_pools_registered = ATOMIC_LONG_INIT(0);
static atomic_long_t svm_got_register_rejected = ATOMIC_LONG_INIT(0);
static atomic_long_t svm_typed_slots_s2_masked = ATOMIC_LONG_INIT(0);

static int svm_registry_byte_limit(void)
{
	atomic_long_inc(&svm_got_register_rejected);
	return -E2BIG;
}

enum svm_cookie_state { SVM_COOKIE_UNUSED, SVM_COOKIE_LIVE,
			SVM_COOKIE_FREE, SVM_COOKIE_RETIRED };

struct svm_module {
	struct pr_svm_module_registry identity;
	unsigned long va;
	enum svm_cookie_state state;
};

struct svm_typed_range {
	struct pr_svm_module_registry identity;
	unsigned long va;
	unsigned long owner_va;
};

struct svm_legacy_range {
	unsigned long start, end, va;
	unsigned int type;
};

struct svm_declared_entry {
	struct pr_svm_module_cookie owner;
	struct svm_fork_entry code;
	unsigned long size;
};

struct svm_registry {
	struct svm_legacy_range *legacy;
	unsigned int legacy_count, legacy_capacity;
	struct svm_module *modules;
	struct svm_typed_range *typed;
	unsigned int slots, module_capacity, typed_count, typed_capacity, live;
	unsigned int entry_count;
	struct svm_declared_entry entries[SVM_REG_MAX_ENTRIES];
};

static bool svm_overlap(unsigned long a, unsigned long b,
			unsigned long c, unsigned long d)
{
	return a < d && c < b;
}

/* A malformed stored span must never grant permission to seal its holder. */
static bool svm_registry_span_overlap(unsigned long va, unsigned long end,
				      unsigned long start, unsigned long size)
{
	unsigned long limit;

	return !size || check_add_overflow(start, size, &limit) ||
		svm_overlap(va, end, start, limit);
}

bool svm_registry_overlaps(struct mm_struct *mm, unsigned long va, size_t size)
{
	struct svm_registry *r = svm_pagetable_registry(mm->svm_pagetable);
	unsigned long end;
	unsigned int i;

	mmap_assert_write_locked(mm);
	if (check_add_overflow(va, size, &end))
		return true;
	if (!r)
		return false;
	for (i = 0; i < r->slots; i++) {
		struct svm_module *m = &r->modules[i];

		if (m->state == SVM_COOKIE_LIVE &&
		    svm_registry_span_overlap(va, end, m->va,
					      m->identity.phys_end - m->identity.phys_start))
			return true;
	}
	for (i = 0; i < r->typed_count; i++) {
		struct svm_typed_range *t = &r->typed[i];

		if (svm_registry_span_overlap(va, end, t->va,
					      t->identity.phys_end - t->identity.phys_start))
			return true;
	}
	for (i = 0; i < r->legacy_count; i++) {
		struct svm_legacy_range *l = &r->legacy[i];

		if (svm_registry_span_overlap(va, end, l->va, l->end - l->start))
			return true;
	}
	for (i = 0; i < r->entry_count; i++)
		if (svm_registry_span_overlap(va, end, r->entries[i].code.entry_va,
					      r->entries[i].size))
			return true;
	return false;
}

static unsigned long svm_intersection(unsigned long a, unsigned long b,
				      unsigned long c, unsigned long d)
{
	return svm_overlap(a, b, c, d) ? min(b, d) - max(a, c) : 0;
}

static int svm_registry_owned(struct mm_struct *mm, unsigned long start,
			      unsigned long end, unsigned long *va)
{
	struct vm_area_struct *vma;
	struct vm_region *region;
	unsigned long backing;
	int ret;

	if (start >= end || !IS_ALIGNED(start, sizeof(u32)) ||
	    !IS_ALIGNED(end, sizeof(u32)))
		return -EINVAL;
	ret = svm_pagetable_user_reverse_lookup(mm->svm_pagetable, start, end - start, va);
	if (ret)
		return ret;
	vma = vma_lookup(mm, *va);
	if (!vma || end - start > vma->vm_end - *va ||
	    !(vma->vm_flags & VM_READ) || (vma->vm_flags & (VM_IO | VM_PFNMAP)))
		return -ENOENT;
	if (vma->svm_relro_sealed)
		return -EACCES;
	region = vma->vm_region;
	if (!region)
		return -ENOENT;
	backing = nommu_vma_backing(vma, *va);
	if (backing < region->vm_start || backing >= region->vm_top ||
	    end - start > region->vm_top - backing)
		return -ENOENT;
	return 0;
}

static int svm_registry_main_identity(struct mm_struct *mm,
				      const struct pr_svm_module_registry *r)
{
	struct file *exe;
	struct inode *inode;
	bool matches;

	if (!(r->module_flags & PR_SVM_GOT_ID_MAIN))
		return 0;
	exe = get_mm_exe_file(mm);
	if (!exe)
		return -ESTALE;
	inode = file_inode(exe);
	matches = (r->module_dev == huge_encode_dev(inode->i_sb->s_dev) ||
		   r->module_dev == new_encode_dev(inode->i_sb->s_dev)) &&
		  r->module_ino == inode->i_ino;
	fput(exe);
	return matches ? 0 : -ESTALE;
}

static struct svm_module *svm_registry_cookie(struct svm_registry *registry,
					      struct pr_svm_module_cookie cookie)
{
	struct svm_module *module;

	if (!registry || cookie.dense_slot >= registry->slots || !cookie.generation)
		return NULL;
	module = &registry->modules[cookie.dense_slot];
	return module->state == SVM_COOKIE_LIVE &&
	       module->identity.cookie.generation == cookie.generation ? module : NULL;
}

/* Kernel-owned rows carry current native identity, never old-source input. */
static int svm_registry_owner(struct svm_registry *registry,
			      const struct pr_svm_module_registry *r,
			      struct svm_module **owner)
{
	*owner = svm_registry_cookie(registry, r->cookie);
	if (!*owner)
		return -ESTALE;
	return (*owner)->identity.phys_start == r->module_start ? 0 : -EKEYREJECTED;
}

static int svm_registry_request_owner(struct mm_struct *mm, struct svm_registry *registry,
				      const struct pr_svm_module_registry *r,
				      struct svm_module **owner)
{
	struct svm_module *module;
	struct vm_area_struct *vma;
	unsigned long length, va, current_va, done = 0;
	int ret;

	ret = svm_registry_owner(registry, r, owner);
	if (ret != -EKEYREJECTED)
		return ret;
	module = *owner;
	/* Only the caller's different, explicitly supplied source base is old. */
	length = module->identity.phys_end - module->identity.phys_start;
	ret = svm_pagetable_resolve_source(mm->svm_pagetable, r->module_start, length, &va);
	if (ret)
		return ret == -ENOENT ? -EKEYREJECTED : ret;
	if (va != module->va)
		return -EKEYREJECTED;
	/* The stored identity is current native metadata, never a second source.
	 * Require its complete live and uniquely owned user mapping as well as
	 * the canonical coordinates selected by the cookie and history.
	 */
	ret = svm_registry_owned(mm, module->identity.phys_start,
				 module->identity.phys_end, &current_va);
	if (ret)
		return ret == -ENOENT ? -ESTALE : ret;
	if (current_va != module->va)
		return -ESTALE;
	vma = vma_lookup(mm, va);
	while (done < length) {
		unsigned long address = va + done, mapped, user;

		ret = svm_pagetable_lookup(mm->svm_pagetable, address, &mapped);
		if (ret || mapped != nommu_vma_backing(vma, address))
			return -ESTALE;
		ret = svm_pagetable_user_lookup(mm->svm_pagetable, address, &user);
		if (ret || user != module->identity.phys_start + done)
			return -ESTALE;
		done += min(length - done, PAGE_SIZE - offset_in_page(address));
	}
	return 0;
}

static void svm_registry_remove_typed(struct svm_registry *registry, unsigned int i)
{
	registry->typed[i] = registry->typed[--registry->typed_count];
}

static void svm_registry_remove_entry(struct svm_registry *registry, unsigned int i)
{
	registry->entries[i] = registry->entries[--registry->entry_count];
}

/* Copy only current canonical mappings; descriptor addresses are not sources. */
static int svm_registry_entry_bytes(struct mm_struct *mm, unsigned long va,
				    unsigned long size, void *bytes)
{
	unsigned long address = va, end;

	if (!size || size > SVM_REG_MAX_ENTRY_BYTES ||
	    check_add_overflow(va, size, &end) ||
	    !svm_user_address(mm, va) || !svm_user_address(mm, end - 1))
		return -EINVAL;
	while (address < end) {
		struct vm_area_struct *vma = vma_lookup(mm, address);
		struct vm_region *region;
		unsigned long size, backing, offset, mapped;

		if (!vma || !(vma->vm_flags & VM_EXEC) ||
		    vma->vm_flags & (VM_IO | VM_PFNMAP) || !vma->vm_region)
			return -EFAULT;
		if (vma->svm_relro_sealed)
			return -EACCES;
		region = vma->vm_region;
		size = min(end - address, vma->vm_end - address);
		size = min(size, PAGE_SIZE - offset_in_page(address));
		if (vma->vm_pgoff < region->vm_pgoff ||
		    check_shl_overflow(vma->vm_pgoff - region->vm_pgoff,
				       PAGE_SHIFT, &offset) ||
		    check_add_overflow(region->vm_start, offset, &backing) ||
		    check_add_overflow(backing, address - vma->vm_start, &backing) ||
		    backing < region->vm_start || backing >= region->vm_end ||
		    region->vm_end > region->vm_top || size > region->vm_end - backing ||
		    svm_pagetable_lookup(mm->svm_pagetable, address, &mapped) ||
		    mapped != backing)
			return -ESTALE;
		memcpy(bytes + address - va, (void *)backing, size);
		address += size;
	}
	return 0;
}

static int svm_registry_check_entry(struct mm_struct *mm,
				    const struct svm_declared_entry *entry)
{
	u8 bytes[SVM_REG_MAX_ENTRY_BYTES];
	unsigned long continuation;
	int ret;

	ret = svm_registry_entry_bytes(mm, entry->code.entry_va, entry->size, bytes);
	if (ret)
		return ret;
	ret = svm_pagetable_validate_fork_entry(mm->svm_pagetable, entry->code.kind,
						entry->code.entry_va, bytes, entry->size,
					       &continuation);
	return ret ?: (continuation == entry->code.continuation_va ? 0 : -EPROTO);
}

static int svm_registry_add_entry(struct mm_struct *mm, struct svm_registry *registry,
				  const struct pr_svm_module_registry *r)
{
	struct svm_declared_entry entry = {
		.owner = r->cookie,
		.code.kind = r->type,
		.size = r->phys_end - r->phys_start,
	};
	struct svm_module *owner;
	u8 bytes[SVM_REG_MAX_ENTRY_BYTES];
	unsigned int i;
	int ret;

	ret = svm_registry_request_owner(mm, registry, r, &owner);
	if (ret)
		return ret;
	/* Normalize the complete original span once, before canonical validation. */
	ret = svm_pagetable_resolve_source(mm->svm_pagetable, r->phys_start,
					   entry.size, &entry.code.entry_va);
	if (ret == -ENOENT) {
		if (svm_user_address(mm, r->phys_start)) {
			entry.code.entry_va = r->phys_start;
			ret = 0;
		} else {
			ret = svm_pagetable_user_reverse_lookup(mm->svm_pagetable,
								r->phys_start, entry.size,
							 &entry.code.entry_va);
		}
	}
	if (ret)
		return ret;
	ret = svm_registry_entry_bytes(mm, entry.code.entry_va, entry.size, bytes);
	if (ret)
		return ret;
	ret = svm_pagetable_validate_fork_entry(mm->svm_pagetable, entry.code.kind,
						entry.code.entry_va, bytes, entry.size,
					       &entry.code.continuation_va);
	if (ret)
		return ret;
	for (i = 0; i < registry->entry_count; i++) {
		const struct svm_declared_entry *old = &registry->entries[i];

		if (old->owner.dense_slot == entry.owner.dense_slot &&
		    old->owner.generation == entry.owner.generation &&
		    old->code.kind == entry.code.kind) {
			if (old->code.entry_va == entry.code.entry_va &&
			    old->code.continuation_va == entry.code.continuation_va &&
			    old->size == entry.size)
				return 0;
			return -EEXIST;
		}
		if (old->code.continuation_va == entry.code.continuation_va)
			return -EEXIST;
	}
	if (registry->entry_count == SVM_REG_MAX_ENTRIES)
		return -ENOSPC;
	registry->entries[registry->entry_count++] = entry;
	return 0;
}

int svm_registry_fork_entry(struct mm_struct *mm, unsigned long continuation_va,
			    struct svm_fork_entry *entry)
{
	struct svm_registry *registry;
	unsigned int i;
	int ret;

	if (!mm || !mm->svm_pagetable || !entry ||
	    !svm_user_address(mm, continuation_va))
		return -EINVAL;
	mmap_assert_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	registry = svm_pagetable_registry(mm->svm_pagetable);
	if (!registry)
		return -ENOENT;
	for (i = 0; i < registry->entry_count; i++) {
		const struct svm_declared_entry *declared = &registry->entries[i];

		if (declared->code.continuation_va != continuation_va)
			continue;
		if (!svm_registry_cookie(registry, declared->owner))
			return -ESTALE;
		ret = svm_registry_check_entry(mm, declared);
		if (ret)
			return ret;
		*entry = declared->code;
		return 0;
	}
	return -ENOENT;
}

static int svm_registry_release(struct svm_registry *registry,
				struct pr_svm_module_cookie cookie)
{
	struct svm_module *module = svm_registry_cookie(registry, cookie);
	unsigned int i;

	if (!module)
		return -ESTALE;
	for (i = 0; i < registry->typed_count; ) {
		struct pr_svm_module_registry *r = &registry->typed[i].identity;

		if (r->type == PR_SVM_REG_PA_SLOT &&
		    r->cookie.dense_slot == cookie.dense_slot &&
		    r->cookie.generation == cookie.generation) {
			svm_registry_remove_typed(registry, i);
			continue;
		}
		i++;
	}
	memset(&module->identity, 0, sizeof(module->identity));
	module->identity.cookie = cookie;
	module->va = 0;
	if (cookie.generation == U16_MAX) {
		module->state = SVM_COOKIE_RETIRED;
	} else {
		module->identity.cookie.generation++;
		module->state = SVM_COOKIE_FREE;
	}
	registry->live--;
	for (i = 0; i < registry->entry_count; ) {
		const struct pr_svm_module_cookie *owner = &registry->entries[i].owner;

		if (owner->dense_slot == cookie.dense_slot &&
		    owner->generation == cookie.generation) {
			svm_registry_remove_entry(registry, i);
			continue;
		}
		i++;
	}
	return 0;
}

static void svm_registry_remove_legacy(struct svm_registry *registry, unsigned int i)
{
	registry->legacy[i] = registry->legacy[--registry->legacy_count];
}

static unsigned int svm_registry_rows(const struct svm_registry *registry)
{
	return registry->slots + registry->typed_count + registry->legacy_count;
}

/* MODULE rows are disjoint; only complete typed record spans may overlay them. */
static unsigned long svm_registry_bytes(const struct svm_registry *registry)
{
	unsigned long bytes = 0;
	unsigned int i, j;

	for (i = 0; i < registry->typed_count; i++)
		bytes += registry->typed[i].identity.phys_end -
			 registry->typed[i].identity.phys_start;
	for (i = 0; i < registry->slots; i++) {
		const struct svm_module *module = &registry->modules[i];

		if (module->state != SVM_COOKIE_LIVE)
			continue;
		bytes += module->identity.phys_end - module->identity.phys_start;
		for (j = 0; j < registry->typed_count; j++) {
			const struct pr_svm_module_registry *r = &registry->typed[j].identity;

			bytes -= svm_intersection(module->identity.phys_start,
				module->identity.phys_end, r->phys_start, r->phys_end);
		}
	}
	for (i = 0; i < registry->legacy_count; i++) {
		const struct svm_legacy_range *row = &registry->legacy[i];

		bytes += row->end - row->start;
		if (row->type != PR_SVM_GOT_MODULE)
			continue;
		for (j = 0; j < registry->typed_count; j++)
			bytes -= svm_intersection(row->start, row->end,
				registry->typed[j].identity.phys_start,
				registry->typed[j].identity.phys_end);
	}
	return bytes;
}

#ifdef CONFIG_PROC_FS
void svm_registry_stats_show(struct seq_file *seq)
{
	struct mm_struct *mm = current->mm;
	unsigned long bytes = 0;
	unsigned int rows = 0;

	if (mm && mm->svm_pagetable) {
		struct svm_registry *registry;

		mmap_read_lock(mm);
		registry = svm_pagetable_registry(mm->svm_pagetable);
		if (registry) {
			bytes = svm_registry_bytes(registry);
			rows = svm_registry_rows(registry);
		}
		mmap_read_unlock(mm);
	}
	seq_printf(seq, "got_regions_registered: %ld\n",
		   atomic_long_read(&svm_got_modules_registered));
	seq_printf(seq, "got_pool_chunks_registered: %ld\n",
		   atomic_long_read(&svm_got_pools_registered));
	seq_printf(seq, "got_register_rejected: %ld\n",
		   atomic_long_read(&svm_got_register_rejected));
	seq_printf(seq, "got_registered_bytes_current: %lu\n", bytes);
	seq_printf(seq, "got_ranges_current: %u\n", rows);
	seq_printf(seq, "typed_slots_s2_masked: %ld\n",
		   atomic_long_read(&svm_typed_slots_s2_masked));
}
#endif

static int svm_registry_budget(struct svm_registry *registry,
			       const struct pr_svm_module_registry *r, bool module)
{
	unsigned long bytes = svm_registry_bytes(registry);
	unsigned long added = r->phys_end - r->phys_start;
	unsigned int i;

	if (added > SVM_REG_MAX_BYTES)
		return svm_registry_byte_limit();
	if (module) {
		for (i = 0; i < registry->typed_count; i++) {
			const struct pr_svm_module_registry *old = &registry->typed[i].identity;

			if (old->type != PR_SVM_REG_PA_SLOT &&
			    svm_overlap(r->phys_start, r->phys_end, old->phys_start, old->phys_end))
				return -EEXIST;
			added -= svm_intersection(r->phys_start, r->phys_end,
						 old->phys_start, old->phys_end);
		}
	} else {
		for (i = 0; i < registry->slots; i++) {
			const struct svm_module *old = &registry->modules[i];
			unsigned long overlap;

			if (old->state != SVM_COOKIE_LIVE)
				continue;
			overlap = svm_intersection(r->phys_start, r->phys_end,
						   old->identity.phys_start,
						   old->identity.phys_end);
			if (overlap && r->type != PR_SVM_REG_PA_SLOT)
				return -EEXIST;
			added -= overlap;
		}
	}
	for (i = 0; i < registry->legacy_count; i++) {
		const struct svm_legacy_range *old = &registry->legacy[i];
		unsigned long overlap = svm_intersection(r->phys_start, r->phys_end,
							old->start, old->end);

		if (!overlap)
			continue;
		if (old->type == PR_SVM_GOT_POOL_CHUNK ||
		    (!module && r->type != PR_SVM_REG_PA_SLOT) ||
		    (module && (old->start != r->phys_start || old->end != r->phys_end)))
			return -EEXIST;
		if (module) {
			/* Exact legacy MODULE promotion adds no union coverage. */
			added = 0;
			break;
		}
		added -= overlap;
	}
	return added > SVM_REG_MAX_BYTES - bytes ? svm_registry_byte_limit() : 0;
}

static int svm_registry_add_module(struct mm_struct *mm, struct svm_registry *registry,
				   struct pr_svm_module_registry *r)
{
	unsigned long va;
	unsigned int slot, i, promotion = registry->legacy_count;
	struct svm_module *module;
	int ret;

	ret = svm_registry_owned(mm, r->phys_start, r->phys_end, &va);
	if (ret)
		return ret;
	ret = svm_registry_main_identity(mm, r);
	if (ret)
		return ret;
	for (slot = 0; slot < registry->slots; slot++) {
		module = &registry->modules[slot];
		if (module->state != SVM_COOKIE_LIVE)
			continue;
		if (module->identity.phys_start == r->phys_start &&
		    module->identity.phys_end == r->phys_end) {
			if (module->identity.module_dev != r->module_dev ||
			    module->identity.module_ino != r->module_ino ||
			    module->identity.module_flags != r->module_flags)
				return -EEXIST;
			r->cookie = module->identity.cookie;
			return 0;
		}
		if (svm_overlap(r->phys_start, r->phys_end,
				module->identity.phys_start, module->identity.phys_end))
			return -EEXIST;
	}
	for (i = 0; i < registry->legacy_count; i++)
		if (registry->legacy[i].type == PR_SVM_GOT_MODULE &&
		    registry->legacy[i].start == r->phys_start &&
		    registry->legacy[i].end == r->phys_end)
			promotion = i;
	ret = svm_registry_budget(registry, r, true);
	if (ret)
		return ret;
	for (slot = 0; slot < registry->slots; slot++)
		if (registry->modules[slot].state == SVM_COOKIE_FREE)
			break;
	if (slot == registry->slots) {
		if (svm_registry_rows(registry) == SVM_REG_MAX_ROWS &&
		    promotion == registry->legacy_count)
			return -ENOSPC;
		if (registry->slots == registry->module_capacity) {
			unsigned int capacity = min(max(8U, registry->slots * 2), SVM_REG_MAX_ROWS);
			struct svm_module *resized;

			resized = krealloc_array(registry->modules, capacity, sizeof(*resized),
						 GFP_KERNEL | __GFP_ZERO);
			if (!resized)
				return -ENOMEM;
			registry->modules = resized;
			registry->module_capacity = capacity;
		}
		registry->modules[slot].identity.cookie.generation = 1;
		registry->slots++;
	}
	module = &registry->modules[slot];
	r->cookie.dense_slot = slot;
	r->cookie.generation = module->identity.cookie.generation;
	module->identity = *r;
	module->va = va;
	module->state = SVM_COOKIE_LIVE;
	registry->live++;
	if (promotion < registry->legacy_count)
		svm_registry_remove_legacy(registry, promotion);
	else
		atomic_long_inc(&svm_got_modules_registered);
	return 0;
}

static int svm_registry_add_typed(struct mm_struct *mm, struct svm_registry *registry,
				  struct pr_svm_module_registry *r)
{
	struct svm_module *owner;
	struct svm_typed_range *range;
	unsigned long va, owner_va = ULONG_MAX;
	unsigned int i;
	int ret;

	if (r->type == PR_SVM_REG_PA_SLOT) {
		ret = svm_registry_request_owner(mm, registry, r, &owner);
		if (ret)
			return ret;
		if (svm_overlap(r->phys_start, r->phys_end,
				owner->identity.phys_start, owner->identity.phys_end) &&
		    (r->phys_start < owner->identity.phys_start ||
		     r->phys_end > owner->identity.phys_end))
			return -EINVAL;
		if (r->owner_tp || r->stride < sizeof(u32) ||
		    !IS_ALIGNED(r->stride, sizeof(u32)) ||
		    r->value_offset > r->stride - sizeof(u32) ||
		    !IS_ALIGNED(r->value_offset, sizeof(u32)) ||
		    (unsigned long)(r->phys_end - r->phys_start) % r->stride)
			return -EINVAL;
	} else if (r->type == PR_SVM_REG_SAVE_STACK) {
		if (r->cookie.dense_slot || r->cookie.generation || r->module_start ||
		    !r->owner_tp || r->stride != 8 || r->value_offset != 4 ||
		    (unsigned long)(r->phys_end - r->phys_start) % 8)
			return -EINVAL;
		/* owner_tp is a caller's thread tag, not a kernel dereference. */
		if (svm_pagetable_user_reverse_lookup(mm->svm_pagetable,
						      r->owner_tp, 1, &owner_va))
			owner_va = ULONG_MAX;
	} else {
		return -EINVAL;
	}
	ret = svm_registry_owned(mm, r->phys_start, r->phys_end, &va);
	if (ret)
		return ret;
	for (i = 0; i < registry->typed_count; i++) {
		struct pr_svm_module_registry *old = &registry->typed[i].identity;

		if (r->phys_start == old->phys_start && r->phys_end == old->phys_end &&
		    r->type == old->type) {
			if (r->cookie.dense_slot == old->cookie.dense_slot &&
			    r->cookie.generation == old->cookie.generation &&
			    r->owner_tp == old->owner_tp && r->stride == old->stride &&
			    r->value_offset == old->value_offset)
				return 0;
			return -EEXIST;
		}
		if (svm_overlap(r->phys_start, r->phys_end, old->phys_start, old->phys_end))
			return -EEXIST;
	}
	ret = svm_registry_budget(registry, r, false);
	if (ret)
		return ret;
	if (svm_registry_rows(registry) == SVM_REG_MAX_ROWS)
		return -ENOSPC;
	if (registry->typed_count == registry->typed_capacity) {
		unsigned int capacity = min(max(8U, registry->typed_count * 2), SVM_REG_MAX_ROWS);
		struct svm_typed_range *resized;

		resized = krealloc_array(registry->typed, capacity, sizeof(*resized), GFP_KERNEL);
		if (!resized)
			return -ENOMEM;
		registry->typed = resized;
		registry->typed_capacity = capacity;
	}
	range = &registry->typed[registry->typed_count++];
	range->identity = *r;
	if (r->type == PR_SVM_REG_PA_SLOT)
		range->identity.module_start = owner->identity.phys_start;
	range->va = va;
	range->owner_va = owner_va;
	return 0;
}

/* Legacy declarations identify storage in current native coordinates only. */
int svm_got_register(struct mm_struct *mm, unsigned long start, unsigned long end,
		     unsigned int type, const struct pr_svm_got_module_id *identity)
{
	struct pr_svm_module_registry request = {
		.phys_start = start, .phys_end = end,
	};
	struct svm_registry *registry;
	struct vm_area_struct *vma;
	unsigned long va, backing, mapped, done = 0;
	unsigned int i;
	int ret;

	if (!mm || !mm->svm_pagetable || start >= end ||
	    !IS_ALIGNED(start, sizeof(u32)) || !IS_ALIGNED(end, sizeof(u32)) ||
	    (type != PR_SVM_GOT_MODULE && type != PR_SVM_GOT_POOL_CHUNK) ||
	    (type == PR_SVM_GOT_POOL_CHUNK &&
	     (identity || !PAGE_ALIGNED(start) || end - start != PAGE_SIZE)) ||
	    (identity && (identity->reserved || (identity->flags & ~PR_SVM_GOT_ID_MAIN))))
		return -EINVAL;
	mmap_assert_write_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	ret = svm_pagetable_user_reverse_lookup(mm->svm_pagetable, start, end - start, &va);
	if (ret)
		return ret;
	vma = vma_lookup(mm, va);
	if (!vma || end - start > vma->vm_end - va || !vma->vm_region ||
	    (vma->vm_flags & (VM_IO | VM_PFNMAP)))
		return -ENOENT;
	if (vma->svm_relro_sealed)
		return -EACCES;
	backing = nommu_vma_backing(vma, va);
	if (backing < vma->vm_region->vm_start || backing >= vma->vm_region->vm_top ||
	    end - start > vma->vm_region->vm_top - backing)
		return -ENOENT;
	while (done < end - start) {
		ret = svm_pagetable_lookup(mm->svm_pagetable, va + done, &mapped);
		if (ret || mapped != backing + done)
			return -ENOENT;
		done += min(end - start - done, PAGE_SIZE - offset_in_page(va + done));
	}
	if (identity) {
		request.module_dev = identity->dev;
		request.module_ino = identity->ino;
		request.module_flags = identity->flags;
	}
	ret = svm_registry_main_identity(mm, &request);
	if (ret)
		return ret;
	registry = svm_pagetable_registry(mm->svm_pagetable);
	if (!registry) {
		registry = kzalloc_obj(*registry);
		if (!registry)
			return -ENOMEM;
		svm_pagetable_set_registry(mm->svm_pagetable, registry);
	}
	for (i = 0; i < registry->slots; i++) {
		const struct svm_module *module = &registry->modules[i];

		if (module->state != SVM_COOKIE_LIVE)
			continue;
		if (type == PR_SVM_GOT_MODULE && module->identity.phys_start == start &&
		    module->identity.phys_end == end)
			return 0;
		if (svm_overlap(start, end, module->identity.phys_start,
				module->identity.phys_end))
			return -EEXIST;
	}
	for (i = 0; i < registry->legacy_count; i++) {
		const struct svm_legacy_range *row = &registry->legacy[i];

		if (row->start == start && row->end == end && row->type == type)
			return 0;
		if (svm_overlap(start, end, row->start, row->end))
			return -EEXIST;
	}
	if (type == PR_SVM_GOT_POOL_CHUNK) {
		for (i = 0; i < registry->typed_count; i++)
			if (svm_overlap(start, end, registry->typed[i].identity.phys_start,
					registry->typed[i].identity.phys_end))
				return -EEXIST;
		/* Disjoint pool pages use the same byte budget without typed overlays. */
		if (end - start > SVM_REG_MAX_BYTES - svm_registry_bytes(registry))
			return svm_registry_byte_limit();
	} else {
		/* Legacy overlap errors precede the byte-cap check. */
		for (i = 0; i < registry->typed_count; i++)
			if (registry->typed[i].identity.type != PR_SVM_REG_PA_SLOT &&
			    svm_overlap(start, end, registry->typed[i].identity.phys_start,
					registry->typed[i].identity.phys_end))
				return -EEXIST;
		ret = svm_registry_budget(registry, &request, true);
		if (ret)
			return ret;
	}
	if (svm_registry_rows(registry) == SVM_REG_MAX_ROWS)
		return -ENOSPC;
	if (registry->legacy_count == registry->legacy_capacity) {
		unsigned int capacity = min(max(8U, registry->legacy_count * 2), SVM_REG_MAX_ROWS);
		struct svm_legacy_range *resized;

		resized = krealloc_array(registry->legacy, capacity, sizeof(*resized), GFP_KERNEL);
		if (!resized)
			return -ENOMEM;
		registry->legacy = resized;
		registry->legacy_capacity = capacity;
	}
	registry->legacy[registry->legacy_count++] = (struct svm_legacy_range) {
		.start = start, .end = end, .va = va, .type = type,
	};
	if (type == PR_SVM_GOT_MODULE)
		atomic_long_inc(&svm_got_modules_registered);
	else
		atomic_long_inc(&svm_got_pools_registered);
	return 0;
}

static bool svm_registry_request_valid(const struct pr_svm_module_registry *r)
{
	if (r->version != PR_SVM_REGISTRY_VERSION_1 || r->size != sizeof(*r) ||
	    r->flags || r->reserved0 || r->reserved[0] || r->reserved[1] ||
	    r->phys_start > ULONG_MAX || r->phys_end > ULONG_MAX ||
	    r->module_start > ULONG_MAX || r->owner_tp > ULONG_MAX ||
	    (r->module_flags & ~PR_SVM_GOT_ID_MAIN))
		return false;
	switch (r->operation) {
	case PR_SVM_REG_REGISTER_MODULE:
		return !r->type && !r->cookie.dense_slot && !r->cookie.generation &&
		       !r->stride && !r->value_offset && !r->owner_tp &&
		       r->phys_start < r->phys_end && r->module_start == r->phys_start &&
		       IS_ALIGNED(r->phys_start, sizeof(u32)) &&
		       IS_ALIGNED(r->phys_end, sizeof(u32));
	case PR_SVM_REG_UNREGISTER_MODULE:
		return !r->type && !r->stride && !r->value_offset && !r->phys_start &&
		       !r->phys_end && !r->module_start && !r->owner_tp &&
		       !r->module_dev && !r->module_ino && !r->module_flags;
	case PR_SVM_REG_VALIDATE_COOKIE:
		return !r->type && !r->stride && !r->value_offset && !r->phys_start &&
		       !r->phys_end && !r->owner_tp && !r->module_dev &&
		       !r->module_ino && !r->module_flags && r->module_start;
	case PR_SVM_REG_REGISTER_TYPED:
		if (r->phys_start >= r->phys_end || r->module_dev || r->module_ino ||
		    r->module_flags || !IS_ALIGNED(r->phys_start, sizeof(u32)) ||
		    !IS_ALIGNED(r->phys_end, sizeof(u32)))
			return false;
		if (r->type == PR_SVM_REG_PA_SLOT)
			return true;
		return r->type == PR_SVM_REG_SAVE_STACK && !r->cookie.dense_slot &&
		       !r->cookie.generation && !r->module_start && r->owner_tp &&
		       r->stride == 8 && r->value_offset == 4 &&
		       !((unsigned long)(r->phys_end - r->phys_start) % 8);
	case PR_SVM_REG_UNREGISTER_TYPED:
		return (r->type == PR_SVM_REG_PA_SLOT || r->type == PR_SVM_REG_SAVE_STACK) &&
		       r->phys_start < r->phys_end && !r->stride && !r->value_offset &&
		       !r->module_start && !r->module_dev && !r->module_ino && !r->module_flags;
	case PR_SVM_REG_REGISTER_ENTRY:
	case PR_SVM_REG_UNREGISTER_ENTRY:
		if ((r->type != PR_SVM_FORK_ENTRY_FORK &&
		     r->type != PR_SVM_FORK_ENTRY_CLONE5) ||
		    !r->cookie.generation || !r->module_start || r->stride ||
		    r->value_offset || r->owner_tp || r->module_dev ||
		    r->module_ino || r->module_flags)
			return false;
		if (r->operation == PR_SVM_REG_UNREGISTER_ENTRY)
			return !r->phys_start && !r->phys_end;
		return r->phys_start < r->phys_end &&
		       r->phys_end - r->phys_start <= SVM_REG_MAX_ENTRY_BYTES;
	default:
		return false;
	}
}

int svm_module_registry(struct mm_struct *mm, struct pr_svm_module_registry *r)
{
	struct svm_registry *registry;
	struct svm_module *owner;
	unsigned int i;

	if (!mm || !mm->svm_pagetable || !r || !svm_registry_request_valid(r))
		return -EINVAL;
	mmap_assert_write_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	registry = svm_pagetable_registry(mm->svm_pagetable);
	if (!registry) {
		if (r->operation == PR_SVM_REG_UNREGISTER_TYPED)
			return -ENOENT;
		if (r->operation == PR_SVM_REG_UNREGISTER_MODULE ||
		    r->operation == PR_SVM_REG_VALIDATE_COOKIE ||
		    r->operation == PR_SVM_REG_REGISTER_ENTRY ||
		    r->operation == PR_SVM_REG_UNREGISTER_ENTRY ||
		    (r->operation == PR_SVM_REG_REGISTER_TYPED && r->type == PR_SVM_REG_PA_SLOT))
			return -ESTALE;
		registry = kzalloc_obj(*registry);
		if (!registry)
			return -ENOMEM;
		svm_pagetable_set_registry(mm->svm_pagetable, registry);
	}
	switch (r->operation) {
	case PR_SVM_REG_REGISTER_MODULE:
		return svm_registry_add_module(mm, registry, r);
	case PR_SVM_REG_UNREGISTER_MODULE:
		return svm_registry_release(registry, r->cookie);
	case PR_SVM_REG_VALIDATE_COOKIE:
		return svm_registry_request_owner(mm, registry, r, &owner);
	case PR_SVM_REG_REGISTER_TYPED:
		return svm_registry_add_typed(mm, registry, r);
	case PR_SVM_REG_REGISTER_ENTRY:
		return svm_registry_add_entry(mm, registry, r);
	case PR_SVM_REG_UNREGISTER_ENTRY:
		{
			int ret = svm_registry_request_owner(mm, registry, r, &owner);

			if (ret)
				return ret;
		}
		for (i = 0; i < registry->entry_count; i++) {
			struct svm_declared_entry *entry = &registry->entries[i];

			if (entry->owner.dense_slot == r->cookie.dense_slot &&
			    entry->owner.generation == r->cookie.generation &&
			    entry->code.kind == r->type) {
				svm_registry_remove_entry(registry, i);
				return 0;
			}
		}
		return -ENOENT;
	case PR_SVM_REG_UNREGISTER_TYPED:
		for (i = 0; i < registry->typed_count; i++) {
			struct pr_svm_module_registry *old = &registry->typed[i].identity;

			if (old->type == r->type && old->phys_start == r->phys_start &&
			    old->phys_end == r->phys_end && old->owner_tp == r->owner_tp &&
			    old->cookie.dense_slot == r->cookie.dense_slot &&
			    old->cookie.generation == r->cookie.generation) {
				svm_registry_remove_typed(registry, i);
				return 0;
			}
		}
		return -ENOENT;
	default:
		return -EINVAL;
	}
}

void svm_registry_invalidate(struct svm_registry *registry, unsigned long va, size_t size)
{
	unsigned long end;
	unsigned int i;

	if (!registry || !size)
		return;
	end = size > ULONG_MAX - va ? ULONG_MAX : va + size;
	for (i = 0; i < registry->legacy_count; ) {
		struct svm_legacy_range *row = &registry->legacy[i];

		if (svm_overlap(va, end, row->va, row->va + row->end - row->start)) {
			svm_registry_remove_legacy(registry, i);
			continue;
		}
		i++;
	}
	for (i = 0; i < registry->slots; i++) {
		struct svm_module *module = &registry->modules[i];
		unsigned long module_end = module->va + module->identity.phys_end -
					   module->identity.phys_start;

		if (module->state == SVM_COOKIE_LIVE &&
		    svm_overlap(va, end, module->va, module_end))
			svm_registry_release(registry, module->identity.cookie);
	}
	for (i = 0; i < registry->typed_count; ) {
		struct svm_typed_range *range = &registry->typed[i];
		unsigned long range_end = range->va + range->identity.phys_end -
					  range->identity.phys_start;

		if (svm_overlap(va, end, range->va, range_end) ||
		    (range->identity.type == PR_SVM_REG_SAVE_STACK &&
		     range->owner_va >= va && range->owner_va < end)) {
			svm_registry_remove_typed(registry, i);
			continue;
		}
		i++;
	}
	for (i = 0; i < registry->entry_count; ) {
		struct svm_declared_entry *entry = &registry->entries[i];

		if (svm_overlap(va, end, entry->code.entry_va,
				entry->code.entry_va + entry->size)) {
			svm_registry_remove_entry(registry, i);
			continue;
		}
		i++;
	}
}

bool svm_registry_active(const struct svm_registry *registry)
{
	return registry && (READ_ONCE(registry->legacy_count) || READ_ONCE(registry->live) ||
			    READ_ONCE(registry->typed_count) || READ_ONCE(registry->entry_count));
}

static int svm_registry_copy(const struct svm_registry *source,
			     struct svm_registry **out)
{
	struct svm_registry *copy;

	if (!out)
		return -EINVAL;
	*out = NULL;
	if (!source)
		return 0;
	copy = kzalloc_obj(*copy);
	if (!copy)
		return -ENOMEM;
	if (source->legacy_count) {
		copy->legacy = kmemdup(source->legacy, source->legacy_count * sizeof(*copy->legacy),
				       GFP_KERNEL);
		if (!copy->legacy)
			goto free_copy;
		copy->legacy_count = source->legacy_count;
		copy->legacy_capacity = source->legacy_count;
	}
	if (source->module_capacity) {
		copy->modules = kcalloc(source->module_capacity,
					sizeof(*copy->modules), GFP_KERNEL);
		if (!copy->modules)
			goto free_copy;
		memcpy(copy->modules, source->modules,
		       source->slots * sizeof(*copy->modules));
	}
	if (source->typed_capacity) {
		copy->typed = kcalloc(source->typed_capacity,
				      sizeof(*copy->typed), GFP_KERNEL);
		if (!copy->typed)
			goto free_copy;
	}
	if (source->typed_count)
		memcpy(copy->typed, source->typed,
		       source->typed_count * sizeof(*copy->typed));
	copy->typed_count = source->typed_count;
	copy->entry_count = source->entry_count;
	memcpy(copy->entries, source->entries,
	       source->entry_count * sizeof(*copy->entries));
	copy->live = source->live;
	copy->slots = source->slots;
	copy->module_capacity = source->module_capacity;
	copy->typed_capacity = source->typed_capacity;
	*out = copy;
	return 0;

free_copy:
	svm_registry_destroy(copy);
	return -ENOMEM;
}

struct svm_registry_write {
	u32 *address;
	u32 value;
};

static int svm_registry_fork_mapping(struct mm_struct *mm, unsigned long va,
				     unsigned long length,
				     unsigned long *user,
				     unsigned long *backing)
{
	struct vm_area_struct *vma = vma_lookup(mm, va);
	struct vm_region *region;
	unsigned long done = 0, mapped, found;
	int ret;

	if (!length || !vma || length > vma->vm_end - va ||
	    !(vma->vm_flags & VM_READ) ||
	    (vma->vm_flags & (VM_IO | VM_PFNMAP | VM_DONTCOPY | VM_WIPEONFORK)))
		return -EOPNOTSUPP;
	region = vma->vm_region;
	if (!region)
		return -ESTALE;
	*backing = nommu_vma_backing(vma, va);
	if (*backing < region->vm_start || *backing >= region->vm_top ||
	    length > region->vm_top - *backing)
		return -ESTALE;
	ret = svm_pagetable_user_lookup(mm->svm_pagetable, va, user);
	if (ret)
		return ret;
	if (length - 1 > ULONG_MAX - *user)
		return -ERANGE;
	while (done < length) {
		ret = svm_pagetable_lookup(mm->svm_pagetable, va + done, &mapped);
		if (ret || mapped != *backing + done)
			return -ESTALE;
		ret = svm_pagetable_user_lookup(mm->svm_pagetable, va + done, &mapped);
		if (ret || mapped != *user + done)
			return -ESTALE;
		done += min(length - done, PAGE_SIZE - offset_in_page(va + done));
	}
	ret = svm_pagetable_user_reverse_lookup(mm->svm_pagetable, *user,
						length, &found);
	return ret ?: (found == va ? 0 : -ESTALE);
}

static int svm_registry_fork_span(struct mm_struct *parent, struct mm_struct *child,
				  unsigned long va, unsigned long old,
				  unsigned long length, unsigned long *user,
				  unsigned long *backing)
{
	struct vm_area_struct *pvma, *cvma;
	unsigned long parent_user, parent_backing;
	unsigned long permissions = VM_READ | VM_WRITE | VM_EXEC | VM_SHARED;
	int ret;

	ret = svm_registry_fork_mapping(parent, va, length, &parent_user,
					&parent_backing);
	if (ret)
		return ret;
	if (parent_user != old)
		return -ESTALE;
	ret = svm_registry_fork_mapping(child, va, length, user, backing);
	if (ret)
		return ret;
	pvma = vma_lookup(parent, va);
	cvma = vma_lookup(child, va);
	if ((pvma->vm_flags & permissions) != (cvma->vm_flags & permissions))
		return -EOPNOTSUPP;
	return 0;
}

static int svm_registry_fork_value(struct mm_struct *parent,
				   struct mm_struct *child, u32 value, u32 *new)
{
	unsigned long va, user, backing, parent_user;
	int ret;

	*new = value;
	if (!value)
		return 0;
	if (svm_user_address(parent, value)) {
		/* A typed slot can already contain its canonical VA. */
		ret = svm_registry_fork_mapping(parent, value, 1,
						&parent_user, &backing);
		if (ret)
			return ret;
		return svm_registry_fork_span(parent, child, value, parent_user,
						     1, &user, &backing);
	}
	ret = svm_pagetable_user_reverse_lookup(parent->svm_pagetable, value, 1, &va);
	if (ret)
		return ret;
	ret = svm_registry_fork_span(parent, child, va, value, 1, &user, &backing);
	if (ret)
		return ret;
	if (user > U32_MAX)
		return -ERANGE;
	*new = user;
	return 0;
}

static int svm_registry_fork_entry_check(struct mm_struct *parent,
					 struct mm_struct *child,
					 const struct svm_declared_entry *entry)
{
	unsigned long address = entry->code.entry_va, end = address + entry->size;
	int ret;

	if (child->svm_runtime_ready)
		return -EINVAL;
	while (address < end) {
		struct vm_area_struct *pvma = vma_lookup(parent, address);
		struct vm_area_struct *cvma = vma_lookup(child, address);

		if (!pvma || !cvma ||
		    (pvma->vm_flags | cvma->vm_flags) & (VM_DONTCOPY | VM_WIPEONFORK))
			return -EOPNOTSUPP;
		address = min(end, min(pvma->vm_end, cvma->vm_end));
	}
	ret = svm_registry_check_entry(parent, entry);
	return ret ?: svm_registry_check_entry(child, entry);
}

/* The source row still names parent PAs while its child's writes are planned. */
static int svm_registry_fork_typed(struct mm_struct *parent,
				   struct mm_struct *child,
				   struct svm_registry *copy,
				   struct svm_typed_range *range,
				   struct svm_registry_write *writes,
				   unsigned int *nr_writes)
{
	struct pr_svm_module_registry *r = &range->identity;
	struct svm_module *owner;
	unsigned long length = r->phys_end - r->phys_start;
	unsigned long user, backing, offset, found;
	u32 value;
	int ret;

	if (r->type != PR_SVM_REG_PA_SLOT)
		return -EOPNOTSUPP;
	ret = svm_registry_owner(copy, r, &owner);
	if (ret)
		return ret;
	ret = svm_registry_fork_span(parent, child, range->va, r->phys_start,
				     length, &user, &backing);
	if (ret)
		return ret;
	if (!r->stride || r->stride < sizeof(u32) ||
	    r->value_offset > r->stride - sizeof(u32) || length % r->stride ||
	    !IS_ALIGNED(r->stride, sizeof(u32)) ||
	    !IS_ALIGNED(r->value_offset, sizeof(u32)))
		return -EINVAL;
	for (offset = r->value_offset; offset < length; offset += r->stride) {
		/* The copied child word is the snapshot, still in parent PA coordinates. */
		ret = svm_registry_fork_value(parent, child,
					      READ_ONCE(*(u32 *)(backing + offset)), &value);
		if (ret)
			return ret;
		if (value == READ_ONCE(*(u32 *)(backing + offset)))
			continue;
		if (vma_lookup(child, range->va)->vm_flags & VM_SHARED)
			return -EOPNOTSUPP;
		/* Never patch backing accessible through any parent VA alias. */
		ret = svm_pagetable_reverse_lookup(parent->svm_pagetable,
						   backing + offset, sizeof(u32), &found);
		if (ret != -ENOENT)
			return ret ?: -EOPNOTSUPP;
		ret = svm_pagetable_reverse_lookup(child->svm_pagetable,
						   backing + offset, sizeof(u32), &found);
		if (ret || found != range->va + offset)
			return ret ?: -ESTALE;
		writes[*nr_writes].address = (u32 *)(backing + offset);
		writes[(*nr_writes)++].value = value;
	}
	return 0;
}

/* A legacy payload is explicitly an old PA candidate, never a canonical VA. */
static int svm_registry_legacy_value(struct mm_struct *parent, struct mm_struct *child,
				     u32 value, u32 *new)
{
	unsigned long va, old_user, old_backing, user, backing;
	int ret;

	*new = value;
	if (!value)
		return 0;
	ret = svm_pagetable_resolve_source(parent->svm_pagetable, value, 1, &va);
	if (ret == -ENOENT)
		ret = svm_pagetable_user_reverse_lookup(parent->svm_pagetable, value, 1, &va);
	/* Nonmatching words are scalars. An identified but stale source is not. */
	if (ret == -ENOENT)
		return 0;
	if (ret)
		return ret;
	ret = svm_registry_fork_mapping(parent, va, 1, &old_user, &old_backing);
	if (ret)
		return ret;
	ret = svm_registry_fork_span(parent, child, va, old_user, 1, &user, &backing);
	if (ret)
		return ret;
	if (user > U32_MAX)
		return -ERANGE;
	*new = user;
	return 0;
}

static bool svm_registry_legacy_masked(const struct svm_registry *registry,
				       unsigned long va)
{
	unsigned int i;

	/* Mask headers, cookies and scalar fields too, not only value_offset. */
	for (i = 0; i < registry->typed_count; i++) {
		const struct svm_typed_range *row = &registry->typed[i];

		if (va >= row->va && va - row->va < row->identity.phys_end -
							 row->identity.phys_start)
			return true;
	}
	return false;
}

static int svm_registry_fork_legacy(struct mm_struct *parent, struct mm_struct *child,
				    const struct svm_registry *registry,
				    unsigned long va, unsigned long start,
				    unsigned long length,
				    struct svm_registry_write *writes,
				    unsigned int *nr_writes,
				    unsigned long *masked)
{
	unsigned long user, backing, parent_user, parent_backing, offset, found;
	int ret;

	ret = svm_registry_fork_span(parent, child, va, start, length, &user, &backing);
	if (ret)
		return ret;
	ret = svm_registry_fork_mapping(parent, va, length, &parent_user, &parent_backing);
	if (ret)
		return ret;
	/* Shared or otherwise unmoved storage is retained without scanning. */
	if (backing == parent_backing)
		return 0;
	if (vma_lookup(child, va)->vm_flags & VM_SHARED)
		return -EOPNOTSUPP;
	for (offset = 0; offset < length; offset += sizeof(u32)) {
		u32 old, value;

		if (svm_registry_legacy_masked(registry, va + offset)) {
			(*masked)++;
			continue;
		}
		old = READ_ONCE(*(u32 *)(backing + offset));
		ret = svm_registry_legacy_value(parent, child, old, &value);
		if (ret)
			return ret;
		if (value == old)
			continue;
		/* Even a private VMA may alias storage still reachable by the parent. */
		ret = svm_pagetable_reverse_lookup(parent->svm_pagetable,
						   backing + offset, sizeof(u32), &found);
		if (ret != -ENOENT)
			return ret ?: -EOPNOTSUPP;
		ret = svm_pagetable_reverse_lookup(child->svm_pagetable,
						   backing + offset, sizeof(u32), &found);
		if (ret || found != va + offset)
			return ret ?: -ESTALE;
		writes[*nr_writes].address = (u32 *)(backing + offset);
		writes[(*nr_writes)++].value = value;
	}
	return 0;
}

int svm_registry_clone(struct mm_struct *parent, struct mm_struct *child,
		       struct svm_registry **out)
{
	const struct svm_registry *source;
	struct svm_registry_write *writes = NULL;
	struct svm_registry *copy;
	unsigned long user, backing, length;
	unsigned long masked = 0;
	unsigned int i, capacity = 0, nr_writes = 0;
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
	source = svm_pagetable_registry(parent->svm_pagetable);
	ret = svm_registry_copy(source, &copy);
	if (ret || !copy)
		return ret;
	for (i = 0; i < copy->typed_count; i++) {
		const struct pr_svm_module_registry *r = &copy->typed[i].identity;

		if (r->type != PR_SVM_REG_PA_SLOT) {
			ret = -EOPNOTSUPP;
			goto free_copy;
		}
		capacity += (r->phys_end - r->phys_start) / sizeof(u32);
	}
	for (i = 0; i < copy->slots; i++)
		if (copy->modules[i].state == SVM_COOKIE_LIVE)
			capacity += (copy->modules[i].identity.phys_end -
				     copy->modules[i].identity.phys_start) / sizeof(u32);
	for (i = 0; i < copy->legacy_count; i++)
		capacity += (copy->legacy[i].end - copy->legacy[i].start) / sizeof(u32);
	if (capacity) {
		writes = kvmalloc_array(capacity, sizeof(*writes), GFP_KERNEL);
		if (!writes) {
			ret = -ENOMEM;
			goto free_copy;
		}
	}
	down_read(&nommu_region_sem);
	for (i = 0; i < copy->typed_count; i++) {
		ret = svm_registry_fork_typed(parent, child, copy, &copy->typed[i],
					      writes, &nr_writes);
		if (ret)
			goto unlock;
	}
	for (i = 0; i < copy->legacy_count; i++) {
		const struct svm_legacy_range *row = &copy->legacy[i];

		ret = svm_registry_fork_legacy(parent, child, copy, row->va, row->start,
					       row->end - row->start, writes, &nr_writes,
					       &masked);
		if (ret)
			goto unlock;
	}
	for (i = 0; i < copy->slots; i++) {
		const struct svm_module *module = &copy->modules[i];

		if (module->state != SVM_COOKIE_LIVE)
			continue;
		ret = svm_registry_fork_legacy(parent, child, copy, module->va,
					       module->identity.phys_start,
					       module->identity.phys_end -
					       module->identity.phys_start, writes, &nr_writes,
					       &masked);
		if (ret)
			goto unlock;
	}
	/* Rebase only after every payload was consumed in parent coordinates. */
	for (i = 0; i < copy->legacy_count; i++) {
		struct svm_legacy_range *row = &copy->legacy[i];

		length = row->end - row->start;
		ret = svm_registry_fork_span(parent, child, row->va, row->start, length,
					     &user, &backing);
		if (ret)
			goto unlock;
		if (length > ULONG_MAX - user) {
			ret = -ERANGE;
			goto unlock;
		}
		row->start = user;
		row->end = user + length;
	}
	for (i = 0; i < copy->slots; i++) {
		struct svm_module *module = &copy->modules[i];

		if (module->state != SVM_COOKIE_LIVE)
			continue;
		length = module->identity.phys_end - module->identity.phys_start;
		ret = svm_registry_fork_span(parent, child, module->va,
					     module->identity.phys_start, length,
					     &user, &backing);
		if (ret)
			goto unlock;
		if (length > ULONG_MAX - user) {
			ret = -ERANGE;
			goto unlock;
		}
		module->identity.phys_start = user;
		module->identity.phys_end = user + length;
		module->identity.module_start = user;
	}
	for (i = 0; i < copy->typed_count; i++) {
		struct svm_typed_range *range = &copy->typed[i];

		length = range->identity.phys_end - range->identity.phys_start;
		ret = svm_registry_fork_span(parent, child, range->va,
					     range->identity.phys_start, length,
					     &user, &backing);
		if (ret)
			goto unlock;
		if (length > ULONG_MAX - user) {
			ret = -ERANGE;
			goto unlock;
		}
		range->identity.phys_start = user;
		range->identity.phys_end = user + length;
		range->identity.module_start =
			copy->modules[range->identity.cookie.dense_slot].identity.phys_start;
	}
	for (i = 0; i < copy->entry_count; i++) {
		if (!svm_registry_cookie(copy, copy->entries[i].owner)) {
			ret = -ESTALE;
			goto unlock;
		}
		ret = svm_registry_fork_entry_check(parent, child, &copy->entries[i]);
		if (ret)
			goto unlock;
	}
	for (i = 0; i < nr_writes; i++)
		WRITE_ONCE(*writes[i].address, writes[i].value);
	atomic_long_add(masked, &svm_typed_slots_s2_masked);
	*out = copy;
	ret = 0;
unlock:
	up_read(&nommu_region_sem);
	kvfree(writes);
	if (!ret)
		return 0;
free_copy:
	svm_registry_destroy(copy);
	return ret;
}

void svm_registry_destroy(struct svm_registry *registry)
{
	if (!registry)
		return;
	kfree(registry->legacy);
	kfree(registry->modules);
	kfree(registry->typed);
	kfree(registry);
}

#if IS_ENABLED(CONFIG_SVM_PAGETABLE_KUNIT_TEST)
#include <kunit/test.h>
#include <linux/anon_inodes.h>
#include <linux/rcuwait.h>

static void svm_registry_generation_test(struct kunit *test)
{
	struct svm_module module = {
		.identity = { .cookie = { .dense_slot = 0, .generation = U16_MAX } },
		.state = SVM_COOKIE_LIVE,
	};
	struct svm_registry registry = { .modules = &module, .slots = 1, .live = 1 };
	struct pr_svm_module_cookie old = module.identity.cookie;

	KUNIT_EXPECT_EQ(test, svm_registry_release(&registry, old), 0);
	KUNIT_EXPECT_EQ(test, module.state, SVM_COOKIE_RETIRED);
	KUNIT_EXPECT_EQ(test, module.identity.cookie.generation, (u16)U16_MAX);
	KUNIT_EXPECT_PTR_EQ(test, svm_registry_cookie(&registry, old), NULL);
	KUNIT_EXPECT_FALSE(test, svm_registry_active(&registry));
	KUNIT_EXPECT_EQ(test, svm_registry_release(&registry, old), -ESTALE);
}

static void svm_registry_overlay_budget_test(struct kunit *test)
{
	struct svm_module modules[2] = {
		{ .identity = { .phys_start = 0x1000, .phys_end = 0x1100,
			.cookie = { 0, 1 } }, .state = SVM_COOKIE_LIVE },
		{ .identity = { .phys_start = 0x3000, .phys_end = 0x3100,
			.cookie = { 1, 1 } }, .state = SVM_COOKIE_LIVE },
	};
	struct svm_typed_range typed = { .identity = {
		.phys_start = 0x3020, .phys_end = 0x3030,
		.type = PR_SVM_REG_PA_SLOT, .cookie = { 0, 1 },
	} };
	struct svm_registry registry = {
		.modules = modules, .slots = 2, .live = 2,
		.typed = &typed, .typed_count = 1,
	};
	struct pr_svm_module_registry too_large = {
		.phys_start = 0x100000, .phys_end = 0x100000 + SVM_REG_MAX_BYTES,
	};

	KUNIT_EXPECT_EQ(test, svm_registry_bytes(&registry), 512UL);
	KUNIT_EXPECT_EQ(test, svm_registry_budget(&registry, &too_large, true), -E2BIG);
	KUNIT_EXPECT_EQ(test, svm_registry_release(&registry, modules[1].identity.cookie), 0);
	KUNIT_EXPECT_EQ(test, registry.typed_count, 1U);
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(&registry), 272UL);
	KUNIT_EXPECT_EQ(test, svm_registry_release(&registry, modules[0].identity.cookie), 0);
	KUNIT_EXPECT_EQ(test, registry.typed_count, 0U);
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(&registry), 0UL);
}

static void svm_registry_history_clone_test(struct kunit *test)
{
	struct svm_module modules[3] = {
		{ .identity.cookie = { 0, 17 }, .state = SVM_COOKIE_LIVE },
		{ .identity.cookie = { 1, U16_MAX }, .state = SVM_COOKIE_LIVE },
	};
	struct svm_registry source = {
		.modules = modules, .slots = 2, .module_capacity = 3, .live = 2,
		.typed_capacity = 8,
	};
	struct svm_registry *copy;
	struct pr_svm_module_cookie cookie = modules[0].identity.cookie;

	KUNIT_ASSERT_EQ(test, svm_registry_release(&source, cookie), 0);
	KUNIT_ASSERT_EQ(test, svm_registry_release(&source,
						   modules[1].identity.cookie), 0);
	KUNIT_ASSERT_EQ(test, svm_registry_copy(&source, &copy), 0);
	KUNIT_ASSERT_NOT_NULL(test, copy);
	KUNIT_EXPECT_PTR_NE(test, copy->modules, source.modules);
	KUNIT_EXPECT_NOT_NULL(test, copy->typed);
	KUNIT_EXPECT_EQ(test, copy->slots, 2U);
	KUNIT_EXPECT_EQ(test, copy->module_capacity, 3U);
	KUNIT_EXPECT_EQ(test, copy->typed_capacity, 8U);
	KUNIT_EXPECT_EQ(test, copy->modules[0].state, SVM_COOKIE_FREE);
	KUNIT_EXPECT_EQ(test, copy->modules[0].identity.cookie.generation, (u16)18);
	KUNIT_EXPECT_EQ(test, copy->modules[1].state, SVM_COOKIE_RETIRED);
	KUNIT_EXPECT_EQ(test, copy->modules[1].identity.cookie.generation, (u16)U16_MAX);
	KUNIT_EXPECT_PTR_EQ(test, svm_registry_cookie(copy, cookie), NULL);
	/* Model reuse, then unregister only the child's cookie. */
	copy->modules[0].state = SVM_COOKIE_LIVE;
	copy->live = 1;
	cookie = copy->modules[0].identity.cookie;
	KUNIT_EXPECT_EQ(test, svm_registry_release(copy, cookie), 0);
	KUNIT_EXPECT_EQ(test, copy->modules[0].identity.cookie.generation, (u16)19);
	KUNIT_EXPECT_EQ(test, modules[0].identity.cookie.generation, (u16)18);
	KUNIT_EXPECT_EQ(test, modules[0].state, SVM_COOKIE_FREE);
	svm_registry_destroy(copy);
}

#define SVM_REG_TEST_VA 0x40000000UL

struct svm_registry_fixture {
	struct mm_struct *mm;
	struct vm_area_struct vma;
	struct vm_region region;
	unsigned long page;
	unsigned long user;
	unsigned int order;
};

static void *svm_registry_test_allocate(void *context, unsigned long *user)
{
	unsigned long page = get_zeroed_page(GFP_KERNEL);

	*user = page;
	return (void *)page;
}

static void svm_registry_test_release(void *context, void *page,
				      unsigned long user)
{
	free_page((unsigned long)page);
}

static unsigned long svm_registry_test_target(void *context, unsigned long va,
					      unsigned long backing)
{
	struct svm_registry_fixture *f = context;

	return f->user + va - SVM_REG_TEST_VA;
}

#define SVM_REG_TEST_ENTRY_WORD 0x1234abcdU

static int svm_registry_test_layout(unsigned int kind, unsigned long va,
				    const void *bytes, size_t size,
				    unsigned long *continuation)
{
	u32 word;

	if (kind != PR_SVM_FORK_ENTRY_FORK && kind != PR_SVM_FORK_ENTRY_CLONE5)
		return -EOPNOTSUPP;
	if (size != sizeof(word) || !IS_ALIGNED(va, 2))
		return -EINVAL;
	memcpy(&word, bytes, sizeof(word));
	if (word != SVM_REG_TEST_ENTRY_WORD)
		return -EPROTO;
	return check_add_overflow(va, 2UL, continuation) ? -EOVERFLOW : 0;
}

static const struct svm_pagetable_ops svm_registry_test_ops = {
	.allocate = svm_registry_test_allocate,
	.release = svm_registry_test_release,
	.user_target = svm_registry_test_target,
	.validate_fork_entry = svm_registry_test_layout,
	.source_history = true,
};

static void svm_registry_fork_gate_test(struct kunit *test)
{
	struct svm_pagetable_ops ops = svm_registry_test_ops;
	struct svm_registry *registry;
	struct svm_pagetable *pt;
	int ret;

	registry = kunit_kzalloc(test, sizeof(*registry), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, registry);
	ops.fork = true;
	ret = svm_pagetable_create(&ops, NULL, SVM_REG_TEST_VA, &pt);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_TRUE(test, svm_pagetable_fork_enabled(pt));
	registry->legacy_count = 1;
	svm_pagetable_set_registry(pt, registry);
	KUNIT_EXPECT_FALSE(test, svm_pagetable_fork_enabled(pt));
	ops.fork_with_metadata = true;
	KUNIT_EXPECT_TRUE(test, svm_pagetable_fork_enabled(pt));
	ops.fork = false;
	KUNIT_EXPECT_FALSE(test, svm_pagetable_fork_enabled(pt));
	/* The synthetic registry belongs to KUnit, not the page table. */
	svm_pagetable_set_registry(pt, NULL);
	svm_pagetable_destroy(pt);
}

static void svm_registry_test_cleanup(void *data)
{
	struct svm_registry_fixture *f = data;

	mtree_destroy(&f->mm->mm_mt);
	svm_pagetable_destroy(f->mm->svm_pagetable);
	free_pages(f->page, f->order);
}

static struct svm_registry_fixture *
svm_registry_test_mm_order(struct kunit *test, unsigned long user, unsigned int order)
{
	struct svm_registry_fixture *f;
	unsigned long offset, length = PAGE_SIZE << order;
	int ret;

	f = kunit_kzalloc(test, sizeof(*f), GFP_KERNEL);
	if (!f)
		return NULL;
	f->mm = kunit_kzalloc(test, sizeof(*f->mm), GFP_KERNEL);
	if (!f->mm)
		return NULL;
	f->page = __get_free_pages(GFP_KERNEL | __GFP_ZERO, order);
	f->order = order;
	if (!f->page)
		return NULL;
	f->user = user;
	mt_init_flags(&f->mm->mm_mt, MT_FLAGS_ALLOC_RANGE);
	init_rwsem(&f->mm->mmap_lock);
	mm_lock_seqcount_init(f->mm);
	rcuwait_init(&f->mm->vma_writer_wait);
	ret = kunit_add_action_or_reset(test, svm_registry_test_cleanup, f);
	if (ret)
		return NULL;
	ret = svm_pagetable_create(&svm_registry_test_ops, f, SVM_REG_TEST_VA,
				   &f->mm->svm_pagetable);
	if (ret)
		return NULL;
	f->vma.vm_mm = f->mm;
	f->vma.vm_start = SVM_REG_TEST_VA;
	f->vma.vm_end = SVM_REG_TEST_VA + length;
	vm_flags_init(&f->vma, VM_READ | VM_WRITE);
	f->vma.vm_region = &f->region;
	f->region.vm_start = f->page;
	f->region.vm_top = f->page + length;
	f->region.vm_end = f->region.vm_top;
	ret = mtree_store_range(&f->mm->mm_mt, f->vma.vm_start,
				f->vma.vm_end - 1, &f->vma, GFP_KERNEL);
	if (ret)
		return NULL;
	for (offset = 0; offset < length; offset += PAGE_SIZE) {
		ret = svm_pagetable_map(f->mm->svm_pagetable, SVM_REG_TEST_VA + offset,
					f->page + offset);
		if (ret)
			return NULL;
	}
	return f;
}

static struct svm_registry_fixture *svm_registry_test_mm(struct kunit *test,
							 unsigned long user)
{
	return svm_registry_test_mm_order(test, user, 0);
}

static int svm_registry_test_register(struct svm_registry_fixture *f)
{
	struct pr_svm_module_registry r = {
		.version = PR_SVM_REGISTRY_VERSION_1, .size = sizeof(r),
		.operation = PR_SVM_REG_REGISTER_MODULE,
		.phys_start = f->user, .phys_end = f->user + PAGE_SIZE,
		.module_start = f->user,
	};
	int ret;

	down_read(&nommu_region_sem);
	ret = svm_module_registry(f->mm, &r);
	if (!ret) {
		r.operation = PR_SVM_REG_REGISTER_TYPED;
		r.type = PR_SVM_REG_PA_SLOT;
		r.phys_end = f->user + 8;
		r.stride = sizeof(u32);
		ret = svm_module_registry(f->mm, &r);
	}
	up_read(&nommu_region_sem);
	return ret;
}

static void svm_registry_live_clone_test(struct kunit *test)
{
	struct svm_registry_fixture *parent = svm_registry_test_mm(test, 0x10000000);
	struct svm_registry_fixture *child = svm_registry_test_mm(test, 0x20000000);
	struct svm_registry *source, *copy = NULL;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	*(u32 *)parent->page = parent->user + 16;
	memcpy((void *)child->page, (void *)parent->page, PAGE_SIZE);
	mmap_write_lock(parent->mm);
	mmap_write_lock_nested(child->mm, SINGLE_DEPTH_NESTING);
	ret = svm_registry_test_register(parent);
	if (!ret)
		ret = svm_registry_clone(parent->mm, child->mm, &copy);
	mmap_write_unlock(child->mm);
	mmap_write_unlock(parent->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, copy);
	source = svm_pagetable_registry(parent->mm->svm_pagetable);
	KUNIT_EXPECT_EQ(test, *(u32 *)parent->page, (u32)(parent->user + 16));
	KUNIT_EXPECT_EQ(test, *(u32 *)child->page, (u32)(child->user + 16));
	KUNIT_EXPECT_EQ(test, copy->modules[0].identity.phys_start, (u64)child->user);
	KUNIT_EXPECT_EQ(test, copy->typed[0].identity.module_start, (u64)child->user);
	KUNIT_EXPECT_EQ(test, svm_registry_release(copy,
						   copy->modules[0].identity.cookie), 0);
	KUNIT_EXPECT_TRUE(test, svm_registry_active(source));
	KUNIT_EXPECT_EQ(test, source->typed_count, 1U);
	svm_registry_destroy(copy);
}

static void svm_registry_canonical_typed_clone_test(struct kunit *test)
{
	struct svm_registry_fixture *parent = svm_registry_test_mm(test, 0x10000000);
	struct svm_registry_fixture *child = svm_registry_test_mm(test, 0x20000000);
	struct svm_registry *copy = NULL;
	u32 *parent_words, *child_words;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	parent_words = (u32 *)parent->page;
	child_words = (u32 *)child->page;
	parent_words[0] = SVM_REG_TEST_VA + 16;
	parent_words[1] = parent->user + 20;
	memcpy(child_words, parent_words, PAGE_SIZE);
	mmap_write_lock(parent->mm);
	mmap_write_lock_nested(child->mm, SINGLE_DEPTH_NESTING);
	ret = svm_registry_test_register(parent);
	if (!ret)
		ret = svm_registry_clone(parent->mm, child->mm, &copy);
	if (ret || !copy) {
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, copy);
		goto unlock;
	}
	KUNIT_EXPECT_EQ(test, child_words[0], (u32)(SVM_REG_TEST_VA + 16));
	KUNIT_EXPECT_EQ(test, child_words[1], (u32)(child->user + 20));
	KUNIT_EXPECT_EQ(test, parent_words[1], (u32)(parent->user + 20));
	svm_registry_destroy(copy);
	copy = NULL;

	/* An address in the SVM span without a mapping must fail closed. */
	parent_words[0] = SVM_REG_TEST_VA + PAGE_SIZE;
	child_words[0] = parent_words[0];
	child_words[1] = parent_words[1];
	KUNIT_EXPECT_EQ(test, svm_registry_clone(parent->mm, child->mm, &copy),
			-EOPNOTSUPP);
	KUNIT_EXPECT_PTR_EQ(test, copy, NULL);
	KUNIT_EXPECT_EQ(test, child_words[0], parent_words[0]);
	KUNIT_EXPECT_EQ(test, child_words[1], parent_words[1]);
unlock:
	svm_registry_destroy(copy);
	mmap_write_unlock(child->mm);
	mmap_write_unlock(parent->mm);
}

static void svm_registry_typed_child_alias_test(struct kunit *test)
{
	struct svm_registry_fixture *parent = svm_registry_test_mm(test, 0x10000000);
	struct svm_registry_fixture *child = svm_registry_test_mm_order(test, 0x20000000, 1);
	struct svm_registry *copy = NULL;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	*(u32 *)parent->page = parent->user + 16;
	memcpy((void *)child->page, (void *)parent->page, PAGE_SIZE);
	mmap_write_lock(parent->mm);
	mmap_write_lock_nested(child->mm, SINGLE_DEPTH_NESTING);
	ret = svm_registry_test_register(parent);
	if (ret)
		goto unlock;
	down_read(&nommu_region_sem);
	ret = svm_pagetable_unmap(child->mm->svm_pagetable,
				  SVM_REG_TEST_VA + PAGE_SIZE);
	if (!ret)
		ret = svm_pagetable_map(child->mm->svm_pagetable,
					SVM_REG_TEST_VA + PAGE_SIZE, child->page);
	up_read(&nommu_region_sem);
	if (ret)
		goto unlock;
	KUNIT_EXPECT_EQ(test, svm_registry_clone(parent->mm, child->mm, &copy),
			-ENOTUNIQ);
	KUNIT_EXPECT_PTR_EQ(test, copy, NULL);
	KUNIT_EXPECT_EQ(test, *(u32 *)child->page, (u32)(parent->user + 16));
	if (copy) {
		svm_registry_destroy(copy);
		copy = NULL;
	}
	down_read(&nommu_region_sem);
	ret = svm_pagetable_unmap(child->mm->svm_pagetable,
				  SVM_REG_TEST_VA + PAGE_SIZE);
	up_read(&nommu_region_sem);
	if (ret)
		goto unlock;
	ret = svm_registry_clone(parent->mm, child->mm, &copy);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret) {
		KUNIT_EXPECT_EQ(test, *(u32 *)child->page, (u32)(child->user + 16));
		svm_registry_destroy(copy);
	}
unlock:
	mmap_write_unlock(child->mm);
	mmap_write_unlock(parent->mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
}

static int svm_registry_test_legacy(struct svm_registry_fixture *f,
				    unsigned long offset, unsigned long length,
				    unsigned int type)
{
	int ret;

	down_read(&nommu_region_sem);
	ret = svm_got_register(f->mm, f->user + offset, f->user + offset + length,
			       type, NULL);
	up_read(&nommu_region_sem);
	return ret;
}

static void svm_registry_test_main_identity(struct kunit *test,
					    struct svm_registry_fixture *f)
{
	static const struct file_operations operations;
	struct pr_svm_got_module_id identity = { .flags = PR_SVM_GOT_ID_MAIN };
	struct file *file = anon_inode_getfile("svm-registry-main", &operations, NULL, O_RDONLY);
	struct inode *inode;
	int ret;

	KUNIT_EXPECT_FALSE(test, IS_ERR(file));
	if (IS_ERR(file))
		return;
	ret = set_mm_exe_file(f->mm, file);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto put;
	inode = file_inode(file);
	identity.dev = huge_encode_dev(inode->i_sb->s_dev);
	identity.ino = inode->i_ino;
	down_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, svm_got_register(f->mm, f->user, f->user + 64,
					       PR_SVM_GOT_MODULE, &identity), 0);
	identity.dev = new_encode_dev(inode->i_sb->s_dev);
	KUNIT_EXPECT_EQ(test, svm_got_register(f->mm, f->user, f->user + 64,
					       PR_SVM_GOT_MODULE, &identity), 0);
	identity.ino++;
	KUNIT_EXPECT_EQ(test, svm_got_register(f->mm, f->user, f->user + 64,
					       PR_SVM_GOT_MODULE, &identity), -ESTALE);
	up_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, set_mm_exe_file(f->mm, NULL), 0);
put:
	fput(file);
}

static void svm_registry_legacy_registration_test(struct kunit *test)
{
	struct svm_registry_fixture *f = svm_registry_test_mm_order(test, 0x10000000, 1);
	struct pr_svm_module_registry r = {
		.version = 1, .size = sizeof(r), .operation = PR_SVM_REG_REGISTER_MODULE,
	};
	struct pr_svm_got_module_id identity = { .flags = PR_SVM_GOT_ID_MAIN };
	struct svm_registry *registry;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, f);
	mmap_write_lock(f->mm);
	ret = svm_registry_test_legacy(f, 0, 64, PR_SVM_GOT_MODULE);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	registry = svm_pagetable_registry(f->mm->svm_pagetable);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, 0, 64, PR_SVM_GOT_MODULE), 0);
	KUNIT_EXPECT_EQ(test, svm_registry_rows(registry), 1U);
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(registry), 64UL);
	down_read(&nommu_region_sem);
	/* MAIN validation precedes the identical legacy registration shortcut. */
	KUNIT_EXPECT_EQ(test, svm_got_register(f->mm, f->user, f->user + 64,
					       PR_SVM_GOT_MODULE, &identity), -ESTALE);
	up_read(&nommu_region_sem);
	svm_registry_test_main_identity(test, f);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, 4, 64, PR_SVM_GOT_MODULE), -EEXIST);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, 1, 4, PR_SVM_GOT_MODULE), -EINVAL);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, 0, 64, PR_SVM_GOT_POOL_CHUNK), -EINVAL);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, 0, PAGE_SIZE,
						       PR_SVM_GOT_POOL_CHUNK), -EEXIST);
	r.phys_start = f->user;
	r.phys_end = f->user + 64;
	r.module_start = f->user;
	down_read(&nommu_region_sem);
	ret = svm_module_registry(f->mm, &r);
	up_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	KUNIT_EXPECT_EQ(test, registry->legacy_count, 0U);
	KUNIT_EXPECT_EQ(test, svm_registry_rows(registry), 1U);
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(registry), 64UL);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, 0, 64, PR_SVM_GOT_MODULE), 0);
	KUNIT_EXPECT_EQ(test, svm_registry_rows(registry), 1U);
	/* A FREE cookie row is reused when a later legacy owner is promoted. */
	KUNIT_EXPECT_EQ(test, svm_registry_release(registry, r.cookie), 0);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, 0, 64, PR_SVM_GOT_MODULE), 0);
	KUNIT_EXPECT_EQ(test, svm_registry_rows(registry), 2U);
	r.cookie = (struct pr_svm_module_cookie) { 0 };
	down_read(&nommu_region_sem);
	ret = svm_module_registry(f->mm, &r);
	up_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, svm_registry_rows(registry), 1U);
	KUNIT_EXPECT_EQ(test, r.cookie.generation, (u16)2);
	/* Full invalidation retains only cookie history; PA reuse does not revive it. */
	down_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, svm_pagetable_unmap(f->mm->svm_pagetable, SVM_REG_TEST_VA), 0);
	KUNIT_EXPECT_FALSE(test, svm_registry_active(registry));
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(f->mm->svm_pagetable,
						SVM_REG_TEST_VA, f->page), 0);
	up_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, registry->legacy_count, 0U);
	KUNIT_EXPECT_PTR_EQ(test, svm_registry_cookie(registry, r.cookie), NULL);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, 0, PAGE_SIZE,
						       PR_SVM_GOT_POOL_CHUNK), 0);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, 0, PAGE_SIZE,
						       PR_SVM_GOT_POOL_CHUNK), 0);
	r.cookie = (struct pr_svm_module_cookie) { 0 };
	down_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &r), -EEXIST);
	up_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, registry->legacy_count, 1U);
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(registry), PAGE_SIZE);
	r = (struct pr_svm_module_registry) { .version = 1, .size = sizeof(r),
		.operation = PR_SVM_REG_REGISTER_MODULE, .phys_start = f->user + PAGE_SIZE,
		.phys_end = f->user + PAGE_SIZE + 16, .module_start = f->user + PAGE_SIZE };
	down_read(&nommu_region_sem);
	ret = svm_module_registry(f->mm, &r);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret) {
		up_read(&nommu_region_sem);
		goto out;
	}
	r.operation = PR_SVM_REG_REGISTER_TYPED;
	r.type = PR_SVM_REG_PA_SLOT;
	r.phys_start = f->user + 128;
	r.phys_end = f->user + 256;
	r.stride = sizeof(u32);
	KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &r), -EEXIST);
	svm_registry_invalidate(registry, SVM_REG_TEST_VA, PAGE_SIZE);
	ret = svm_module_registry(f->mm, &r);
	KUNIT_EXPECT_EQ(test, ret, 0);
	up_read(&nommu_region_sem);
	if (ret)
		goto out;
	/* Foreign typed overlays charge their union in either admission order. */
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, 128, 64, PR_SVM_GOT_MODULE), 0);
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(registry), 144UL);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, 256, 64, PR_SVM_GOT_MODULE), 0);
	r.phys_start = f->user + 288;
	r.phys_end = f->user + 352;
	down_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &r), 0);
	up_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(registry), 240UL);
	/* Retire intersecting legacy/typed storage, retaining its foreign owner. */
	svm_registry_invalidate(registry, SVM_REG_TEST_VA + 160, 4);
	KUNIT_EXPECT_EQ(test, registry->legacy_count, 1U);
	KUNIT_EXPECT_EQ(test, registry->typed_count, 1U);
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(registry), 112UL);
	KUNIT_EXPECT_NOT_NULL(test, svm_registry_cookie(registry, r.cookie));
	svm_registry_invalidate(registry, SVM_REG_TEST_VA + 260, 4);
	KUNIT_EXPECT_EQ(test, registry->legacy_count, 0U);
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(registry), 80UL);
	KUNIT_EXPECT_NOT_NULL(test, svm_registry_cookie(registry, r.cookie));
	KUNIT_EXPECT_EQ(test, svm_registry_release(registry, r.cookie), 0);
	KUNIT_EXPECT_EQ(test, registry->typed_count, 0U);
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(registry), 0UL);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, 2 * PAGE_SIZE, 4,
						       PR_SVM_GOT_MODULE), -ENOENT);
out:
	mmap_write_unlock(f->mm);
}

static void svm_registry_legacy_limits_test(struct kunit *test)
{
	struct svm_registry_fixture *f = svm_registry_test_mm_order(test, 0x10000000, 7);
	struct svm_registry *registry;
	struct pr_svm_module_registry r = { .version = 1, .size = sizeof(r),
		.operation = PR_SVM_REG_REGISTER_MODULE };
	long modules = atomic_long_read(&svm_got_modules_registered);
	long pools = atomic_long_read(&svm_got_pools_registered);
	long rejected = atomic_long_read(&svm_got_register_rejected);
	unsigned int i;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, f);
	mmap_write_lock(f->mm);
	ret = svm_registry_test_legacy(f, 0, SVM_REG_MAX_BYTES, PR_SVM_GOT_MODULE);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto out;
	registry = svm_pagetable_registry(f->mm->svm_pagetable);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&svm_got_modules_registered), modules + 1);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, 0, SVM_REG_MAX_BYTES,
						       PR_SVM_GOT_MODULE), 0);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&svm_got_modules_registered), modules + 1);
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(registry), SVM_REG_MAX_BYTES);
	r.phys_start = f->user;
	r.phys_end = f->user + SVM_REG_MAX_BYTES;
	r.module_start = f->user;
	down_read(&nommu_region_sem);
	ret = svm_module_registry(f->mm, &r);
	/* Exact06->07 promotion retains one row, one union charge and one event. */
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&svm_got_modules_registered), modules + 1);
	if (!ret) {
		r.operation = PR_SVM_REG_REGISTER_TYPED;
		r.type = PR_SVM_REG_PA_SLOT;
		r.stride = sizeof(u32);
		KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &r), 0);
		KUNIT_EXPECT_EQ(test, svm_registry_bytes(registry), SVM_REG_MAX_BYTES);
	}
	up_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, SVM_REG_MAX_BYTES, PAGE_SIZE,
						       PR_SVM_GOT_POOL_CHUNK), -E2BIG);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&svm_got_register_rejected), rejected + 1);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&svm_got_pools_registered), pools);
	/* Partial removal retires the intersecting owner and its owned overlay. */
	svm_registry_invalidate(registry, SVM_REG_TEST_VA + PAGE_SIZE, PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(registry), 0UL);
	KUNIT_EXPECT_EQ(test, svm_registry_rows(registry), 1U); /* FREE cookie history */
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, SVM_REG_MAX_BYTES, PAGE_SIZE,
						       PR_SVM_GOT_POOL_CHUNK), 0);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, SVM_REG_MAX_BYTES, PAGE_SIZE,
						       PR_SVM_GOT_POOL_CHUNK), 0);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&svm_got_pools_registered), pools + 1);
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(registry), PAGE_SIZE);
	svm_registry_invalidate(registry, SVM_REG_TEST_VA + SVM_REG_MAX_BYTES, PAGE_SIZE);
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(registry), 0UL);
	for (i = 0; i < SVM_REG_MAX_ROWS - 1; i++) {
		ret = svm_registry_test_legacy(f, i * 4, 4, PR_SVM_GOT_MODULE);
		if (ret)
			break;
	}
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, i, SVM_REG_MAX_ROWS - 1);
	KUNIT_EXPECT_EQ(test, svm_registry_rows(registry), SVM_REG_MAX_ROWS);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, 0, 4, PR_SVM_GOT_MODULE), 0);
	KUNIT_EXPECT_EQ(test, svm_registry_test_legacy(f, i * 4, 4, PR_SVM_GOT_MODULE), -ENOSPC);
	KUNIT_EXPECT_EQ(test, atomic_long_read(&svm_got_register_rejected), rejected + 1);
	/* Promotion at a full table reuses the FREE cookie, freeing one row. */
	r = (struct pr_svm_module_registry) { .version = 1, .size = sizeof(r),
		.operation = PR_SVM_REG_REGISTER_MODULE, .phys_start = f->user,
		.phys_end = f->user + 4, .module_start = f->user };
	down_read(&nommu_region_sem);
	ret = svm_module_registry(f->mm, &r);
	up_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, svm_registry_rows(registry), SVM_REG_MAX_ROWS - 1);
	svm_registry_invalidate(registry, SVM_REG_TEST_VA, PAGE_SIZE << f->order);
	KUNIT_EXPECT_FALSE(test, svm_registry_active(registry));
	KUNIT_EXPECT_EQ(test, svm_registry_bytes(registry), 0UL);
	KUNIT_EXPECT_EQ(test, svm_registry_rows(registry), 1U);
out:
	mmap_write_unlock(f->mm);
}

static int svm_registry_test_history(struct svm_registry_fixture *f,
				     unsigned long old, unsigned long va, size_t size)
{
	struct svm_allocator *allocator;
	struct svm_history *view, *draft;
	int ret;

	ret = svm_allocator_create(&svm_allocator_default_limits, &allocator);
	if (ret)
		return ret;
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (ret)
		goto destroy;
	ret = svm_history_add(draft, old, va, size, GFP_KERNEL);
	if (!ret)
		ret = svm_allocator_history_replace(allocator, draft);
	if (ret) {
		svm_history_put(draft);
		goto destroy;
	}
	ret = svm_pagetable_install_allocator(f->mm->svm_pagetable, allocator);
	if (!ret)
		return 0;
destroy:
	svm_allocator_destroy(allocator);
	return ret;
}

static void svm_registry_legacy_clone_test(struct kunit *test)
{
	struct svm_registry_fixture *parent = svm_registry_test_mm(test, 0x10000000);
	struct svm_registry_fixture *child = svm_registry_test_mm(test, 0x20000000);
	struct svm_registry_fixture *next = svm_registry_test_mm(test, 0x30000000);
	struct svm_registry *copy = NULL, *nested = NULL;
	struct pr_svm_module_registry r = {
		.version = 1, .size = sizeof(r), .operation = PR_SVM_REG_REGISTER_MODULE,
	};
	u32 *words;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	KUNIT_ASSERT_NOT_NULL(test, next);
	words = (u32 *)parent->page;
	words[0] = parent->user + 16;
	words[1] = 0x12345678;
	words[2] = parent->user + 20;
	words[3] = words[2]; /* Same numeric PA, but a typed scalar field. */
	memcpy((void *)child->page, words, PAGE_SIZE);
	mmap_write_lock(parent->mm);
	mmap_write_lock_nested(child->mm, SINGLE_DEPTH_NESTING);
	ret = svm_registry_test_legacy(parent, 0, 64, PR_SVM_GOT_MODULE);
	down_read(&nommu_region_sem);
	r.phys_start = parent->user;
	r.phys_end = parent->user + 64;
	r.module_start = parent->user;
	if (!ret)
		ret = svm_module_registry(parent->mm, &r);
	r.operation = PR_SVM_REG_REGISTER_TYPED;
	r.type = PR_SVM_REG_PA_SLOT;
	r.phys_start = parent->user + 8;
	r.phys_end = parent->user + 16;
	r.stride = 8;
	if (!ret)
		ret = svm_module_registry(parent->mm, &r);
	up_read(&nommu_region_sem);
	if (!ret)
		ret = svm_registry_clone(parent->mm, child->mm, &copy);
	if (!ret)
		svm_pagetable_set_registry(child->mm->svm_pagetable, copy);
	mmap_write_unlock(child->mm);
	mmap_write_unlock(parent->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, copy);
	KUNIT_EXPECT_EQ(test, ((u32 *)child->page)[0], (u32)(child->user + 16));
	KUNIT_EXPECT_EQ(test, ((u32 *)child->page)[1], 0x12345678U);
	KUNIT_EXPECT_EQ(test, ((u32 *)child->page)[2], (u32)(child->user + 20));
	KUNIT_EXPECT_EQ(test, ((u32 *)child->page)[3], (u32)(parent->user + 20));
	KUNIT_EXPECT_EQ(test, words[0], (u32)(parent->user + 16));
	/* Reused current PA is also an inherited source for another canonical byte. */
	mmap_write_lock(child->mm);
	ret = svm_registry_test_history(child, child->user, SVM_REG_TEST_VA + 128, 64);
	mmap_write_unlock(child->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	memcpy((void *)next->page, (void *)child->page, PAGE_SIZE);
	mmap_write_lock(child->mm);
	mmap_write_lock_nested(next->mm, SINGLE_DEPTH_NESTING);
	ret = svm_registry_clone(child->mm, next->mm, &nested);
	mmap_write_unlock(next->mm);
	mmap_write_unlock(child->mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret && nested) {
		KUNIT_EXPECT_EQ(test, ((u32 *)next->page)[0], (u32)(next->user + 144));
		/* Typed07 deliberately consumes current PA, never legacy history. */
		KUNIT_EXPECT_EQ(test, ((u32 *)next->page)[2], (u32)(next->user + 20));
		KUNIT_EXPECT_EQ(test, ((u32 *)next->page)[3], (u32)(parent->user + 20));
		KUNIT_EXPECT_EQ(test, nested->modules[0].va, SVM_REG_TEST_VA);
		KUNIT_EXPECT_EQ(test, nested->modules[0].identity.phys_start, (u64)next->user);
		svm_registry_destroy(nested);
	}
	/* A retired historical source never falls back to a coincident current PA. */
	{
		struct svm_allocator *allocator = svm_pagetable_allocator(child->mm->svm_pagetable);
		struct svm_history *view, *draft;

		mmap_write_lock(child->mm);
		view = svm_allocator_history_get(allocator);
		ret = svm_history_clone(view, GFP_KERNEL, &draft);
		svm_history_put(view);
		if (!ret) {
			ret = svm_history_retire(draft, SVM_REG_TEST_VA + 128, 64, GFP_KERNEL);
			if (!ret)
				ret = svm_allocator_history_replace(allocator, draft);
			if (ret)
				svm_history_put(draft);
		}
		mmap_write_unlock(child->mm);
		KUNIT_ASSERT_EQ(test, ret, 0);
	}
	memcpy((void *)next->page, (void *)child->page, PAGE_SIZE);
	mmap_write_lock(child->mm);
	mmap_write_lock_nested(next->mm, SINGLE_DEPTH_NESTING);
	ret = svm_registry_clone(child->mm, next->mm, &nested);
	mmap_write_unlock(next->mm);
	mmap_write_unlock(child->mm);
	KUNIT_EXPECT_EQ(test, ret, -ESTALE);
	KUNIT_EXPECT_PTR_EQ(test, nested, NULL);
	KUNIT_EXPECT_EQ(test, ((u32 *)next->page)[0], (u32)(child->user + 16));
	KUNIT_EXPECT_EQ(test, ((u32 *)next->page)[2], (u32)(child->user + 20));
	if (nested)
		svm_registry_destroy(nested);
}

static void svm_registry_legacy_pool_test(struct kunit *test)
{
	struct svm_registry_fixture *parent = svm_registry_test_mm(test, 0x10000000);
	struct svm_registry_fixture *child = svm_registry_test_mm(test, 0x20000000);
	struct svm_registry *copy = NULL;
	unsigned long saved;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	((u32 *)parent->page)[0] = parent->user + 64;
	((u32 *)parent->page)[1] = 0xdeadbeef;
	/* A copied private descriptor may already have final read-only protection. */
	vm_flags_clear(&parent->vma, VM_WRITE);
	vm_flags_clear(&child->vma, VM_WRITE);
	memcpy((void *)child->page, (void *)parent->page, PAGE_SIZE);
	mmap_write_lock(parent->mm);
	mmap_write_lock_nested(child->mm, SINGLE_DEPTH_NESTING);
	ret = svm_registry_test_legacy(parent, 0, PAGE_SIZE, PR_SVM_GOT_POOL_CHUNK);
	if (!ret)
		ret = svm_registry_clone(parent->mm, child->mm, &copy);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret && copy) {
		KUNIT_EXPECT_EQ(test, ((u32 *)child->page)[0], (u32)(child->user + 64));
		KUNIT_EXPECT_EQ(test, ((u32 *)child->page)[1], 0xdeadbeefU);
		KUNIT_EXPECT_EQ(test, copy->legacy[0].start, child->user);
		svm_registry_destroy(copy);
		copy = NULL;
	}
	/* Child storage aliases cannot turn one declared repair into a hidden write. */
	memcpy((void *)child->page, (void *)parent->page, PAGE_SIZE);
	down_read(&nommu_region_sem);
	ret = svm_pagetable_map(child->mm->svm_pagetable,
				SVM_REG_TEST_VA + PAGE_SIZE, child->page);
	up_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret) {
		KUNIT_EXPECT_EQ(test, svm_registry_clone(parent->mm, child->mm, &copy), -ENOTUNIQ);
		KUNIT_EXPECT_PTR_EQ(test, copy, NULL);
		KUNIT_EXPECT_EQ(test, ((u32 *)child->page)[0], (u32)(parent->user + 64));
		if (copy) {
			svm_registry_destroy(copy);
			copy = NULL;
		}
		down_read(&nommu_region_sem);
		KUNIT_EXPECT_EQ(test, svm_pagetable_unmap(child->mm->svm_pagetable,
							  SVM_REG_TEST_VA + PAGE_SIZE), 0);
		up_read(&nommu_region_sem);
	}
	/* A private child's destination can still be reachable via a parent alias. */
	memcpy((void *)child->page, (void *)parent->page, PAGE_SIZE);
	down_read(&nommu_region_sem);
	ret = svm_pagetable_map(parent->mm->svm_pagetable,
				SVM_REG_TEST_VA + PAGE_SIZE, child->page);
	up_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret) {
		KUNIT_EXPECT_EQ(test, svm_registry_clone(parent->mm, child->mm, &copy),
				-EOPNOTSUPP);
		KUNIT_EXPECT_PTR_EQ(test, copy, NULL);
		if (copy) {
			svm_registry_destroy(copy);
			copy = NULL;
		}
		KUNIT_EXPECT_EQ(test, ((u32 *)child->page)[0], (u32)(parent->user + 64));
		down_read(&nommu_region_sem);
		KUNIT_EXPECT_EQ(test, svm_pagetable_unmap(parent->mm->svm_pagetable,
							  SVM_REG_TEST_VA + PAGE_SIZE), 0);
		up_read(&nommu_region_sem);
	}
	/* Shared unmoved storage is not scanned, even with matching payload words. */
	saved = child->region.vm_start;
	child->region.vm_start = parent->page;
	child->region.vm_end = parent->page + PAGE_SIZE;
	child->region.vm_top = child->region.vm_end;
	child->user = parent->user;
	vm_flags_set(&child->vma, VM_SHARED);
	vm_flags_set(&parent->vma, VM_SHARED);
	down_read(&nommu_region_sem);
	ret = svm_pagetable_unmap(child->mm->svm_pagetable, SVM_REG_TEST_VA);
	if (!ret)
		ret = svm_pagetable_map(child->mm->svm_pagetable, SVM_REG_TEST_VA, parent->page);
	up_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret) {
		KUNIT_EXPECT_EQ(test, svm_registry_clone(parent->mm, child->mm, &copy), 0);
		KUNIT_EXPECT_EQ(test, ((u32 *)parent->page)[0], (u32)(parent->user + 64));
		svm_registry_destroy(copy);
	}
	down_read(&nommu_region_sem);
	KUNIT_EXPECT_EQ(test, svm_pagetable_unmap(child->mm->svm_pagetable, SVM_REG_TEST_VA), 0);
	KUNIT_EXPECT_EQ(test, svm_pagetable_map(child->mm->svm_pagetable,
						SVM_REG_TEST_VA, child->page), 0);
	up_read(&nommu_region_sem);
	child->region.vm_start = saved;
	child->region.vm_end = saved + PAGE_SIZE;
	child->region.vm_top = child->region.vm_end;
	mmap_write_unlock(child->mm);
	mmap_write_unlock(parent->mm);
}

static void svm_registry_historical_owner_test(struct kunit *test)
{
	struct svm_registry_fixture *parent = svm_registry_test_mm(test, 0x10000000);
	struct svm_registry_fixture *child = svm_registry_test_mm(test, 0x20000000);
	struct svm_registry_fixture *grandchild = svm_registry_test_mm(test, 0x50000000);
	struct svm_registry *copy = NULL, *next = NULL;
	struct svm_allocator *allocator;
	struct svm_history *view, *draft = NULL;
	struct pr_svm_module_registry r = {
		.version = PR_SVM_REGISTRY_VERSION_1, .size = sizeof(r),
		.operation = PR_SVM_REG_VALIDATE_COOKIE,
	};
	struct pr_svm_module_cookie cookie;
	bool typed_registered;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	KUNIT_ASSERT_NOT_NULL(test, grandchild);
	/* Model an explicitly declared cached module-base word in copied bytes. */
	WRITE_ONCE(*(u32 *)parent->page, (u32)parent->user);
	memcpy((void *)child->page, (void *)parent->page, PAGE_SIZE);
	mmap_write_lock(parent->mm);
	mmap_write_lock_nested(child->mm, SINGLE_DEPTH_NESTING);
	ret = svm_registry_test_register(parent);
	if (!ret)
		ret = svm_registry_clone(parent->mm, child->mm, &copy);
	if (!ret)
		svm_pagetable_set_registry(child->mm->svm_pagetable, copy);
	mmap_write_unlock(child->mm);
	mmap_write_unlock(parent->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, copy);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)parent->page), (u32)parent->user);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)child->page), (u32)child->user);
	cookie = copy->modules[0].identity.cookie;
	KUNIT_ASSERT_EQ(test, svm_allocator_create(&svm_allocator_default_limits,
						   &allocator), 0);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (!ret)
		ret = svm_history_add(draft, parent->user, SVM_REG_TEST_VA,
				      PAGE_SIZE, GFP_KERNEL);
	if (!ret)
		ret = svm_history_add(draft, 0x08000000, SVM_REG_TEST_VA,
				      PAGE_SIZE, GFP_KERNEL);
	if (!ret)
		ret = svm_history_add(draft, 0x30000000, SVM_REG_TEST_VA,
				      PAGE_SIZE / 2, GFP_KERNEL);
	if (!ret)
		ret = svm_allocator_history_replace(allocator, draft);
	if (ret) {
		if (draft)
			svm_history_put(draft);
		svm_allocator_destroy(allocator);
		KUNIT_FAIL(test, "historical module fixture setup failed");
		return;
	}
	mmap_write_lock(child->mm);
	ret = svm_pagetable_install_allocator(child->mm->svm_pagetable, allocator);
	mmap_write_unlock(child->mm);
	if (ret) {
		svm_allocator_destroy(allocator);
		KUNIT_FAIL(test, "historical module allocator install failed");
		return;
	}
	mmap_write_lock(child->mm);
	down_read(&nommu_region_sem);
	r.cookie = cookie;
	r.module_start = child->user;
	KUNIT_EXPECT_EQ(test, svm_module_registry(child->mm, &r), 0);
	r.module_start = parent->user;
	KUNIT_EXPECT_EQ(test, svm_module_registry(child->mm, &r), 0);
	r.module_start = 0x08000000;
	KUNIT_EXPECT_EQ(test, svm_module_registry(child->mm, &r), 0);
	r.module_start = parent->user + 4;
	KUNIT_EXPECT_EQ(test, svm_module_registry(child->mm, &r), -ESTALE);
	r.module_start = 0x30000000;
	KUNIT_EXPECT_EQ(test, svm_module_registry(child->mm, &r), -ESTALE);
	r.module_start = SVM_REG_TEST_VA;
	KUNIT_EXPECT_EQ(test, svm_module_registry(child->mm, &r), -EKEYREJECTED);
	r.module_start = parent->user;
	r.cookie.generation++;
	KUNIT_EXPECT_EQ(test, svm_module_registry(child->mm, &r), -ESTALE);
	r.cookie = cookie;
	/* Same shape as a later libc typed request: current storage, cached owner. */
	r.operation = PR_SVM_REG_REGISTER_TYPED;
	r.type = PR_SVM_REG_PA_SLOT;
	r.phys_start = child->user + 16;
	r.phys_end = child->user + 24;
	r.stride = sizeof(u32);
	WRITE_ONCE(*(u32 *)(child->page + 16), (u32)child->user);
	ret = svm_module_registry(child->mm, &r);
	typed_registered = !ret;
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, copy->modules[0].identity.phys_start, (u64)child->user);
	KUNIT_EXPECT_EQ(test, copy->modules[0].identity.cookie.generation, cookie.generation);
	if (typed_registered && copy->typed_count > 1)
		KUNIT_EXPECT_EQ(test, copy->typed[1].identity.module_start, (u64)child->user);
	up_read(&nommu_region_sem);
	mmap_write_unlock(child->mm);
	/* Internal clone consumes only canonicalized current-native row identity. */
	memcpy((void *)grandchild->page, (void *)child->page, PAGE_SIZE);
	mmap_write_lock(child->mm);
	mmap_write_lock_nested(grandchild->mm, SINGLE_DEPTH_NESTING);
	ret = svm_registry_clone(child->mm, grandchild->mm, &next);
	mmap_write_unlock(grandchild->mm);
	mmap_write_unlock(child->mm);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret && next) {
		KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)grandchild->page), (u32)grandchild->user);
		if (typed_registered)
			KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)(grandchild->page + 16)),
					(u32)grandchild->user);
		KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)child->page), (u32)child->user);
		if (typed_registered && next->typed_count > 1)
			KUNIT_EXPECT_EQ(test, next->typed[1].identity.module_start,
					(u64)grandchild->user);
		svm_registry_destroy(next);
	}
	/* Unmap retires ownership; remapping must never revive the old cookie. */
	mmap_write_lock(child->mm);
	down_read(&nommu_region_sem);
	r.operation = PR_SVM_REG_VALIDATE_COOKIE;
	r.type = 0;
	r.phys_start = 0;
	r.phys_end = 0;
	r.stride = 0;
	ret = svm_pagetable_unmap(child->mm->svm_pagetable, SVM_REG_TEST_VA);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_FALSE(test, svm_registry_active(copy));
	KUNIT_EXPECT_EQ(test, copy->typed_count, 0U);
	KUNIT_EXPECT_EQ(test, svm_module_registry(child->mm, &r), -ESTALE);
	ret = svm_pagetable_map(child->mm->svm_pagetable, SVM_REG_TEST_VA, child->page);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, svm_module_registry(child->mm, &r), -ESTALE);
	up_read(&nommu_region_sem);
	mmap_write_unlock(child->mm);
}

static void svm_registry_readonly_descriptor_clone_test(struct kunit *test)
{
	struct svm_registry_fixture *parent = svm_registry_test_mm(test, 0x10000000);
	struct svm_registry_fixture *child = svm_registry_test_mm(test, 0x20000000);
	struct svm_registry *copy = NULL;
	u32 *old, *new;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	old = (void *)parent->page;
	new = (void *)child->page;
	old[0] = parent->user + 17; /* Thumb code pointer. */
	old[1] = parent->user + 32; /* GOT pointer. */
	memcpy(new, old, PAGE_SIZE);
	mmap_write_lock(parent->mm);
	mmap_write_lock_nested(child->mm, SINGLE_DEPTH_NESTING);
	vm_flags_clear(&parent->vma, VM_WRITE);
	vm_flags_clear(&child->vma, VM_WRITE);
	vm_flags_set(&parent->vma, VM_EXEC);
	vm_flags_set(&child->vma, VM_EXEC);
	ret = svm_registry_test_register(parent);
	if (!ret)
		ret = svm_registry_clone(parent->mm, child->mm, &copy);
	mmap_write_unlock(child->mm);
	mmap_write_unlock(parent->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, copy);
	KUNIT_EXPECT_EQ(test, old[0], (u32)(parent->user + 17));
	KUNIT_EXPECT_EQ(test, old[1], (u32)(parent->user + 32));
	KUNIT_EXPECT_EQ(test, new[0], (u32)(child->user + 17));
	KUNIT_EXPECT_EQ(test, new[1], (u32)(child->user + 32));
	KUNIT_EXPECT_FALSE(test, child->vma.vm_flags & VM_WRITE);
	KUNIT_EXPECT_FALSE(test, parent->vma.vm_flags & VM_WRITE);
	KUNIT_EXPECT_FALSE(test, child->mm->svm_runtime_ready);
	svm_registry_destroy(copy);
}

static void svm_registry_fork_snapshot_test(struct kunit *test)
{
	struct svm_registry_fixture *parent = svm_registry_test_mm(test, 0x10000000);
	struct svm_registry_fixture *child = svm_registry_test_mm(test, 0x20000000);
	struct svm_registry *copy = NULL;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	WRITE_ONCE(*(u32 *)parent->page, parent->user + 16);
	memcpy((void *)child->page, (void *)parent->page, PAGE_SIZE);
	mmap_write_lock(parent->mm);
	mmap_write_lock_nested(child->mm, SINGLE_DEPTH_NESTING);
	ret = svm_registry_test_register(parent);
	/* A sibling can change parent bytes after the child snapshot was taken. */
	WRITE_ONCE(*(u32 *)parent->page, parent->user + 32);
	if (!ret)
		ret = svm_registry_clone(parent->mm, child->mm, &copy);
	mmap_write_unlock(child->mm);
	mmap_write_unlock(parent->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, copy);
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)child->page), (u32)(child->user + 16));
	KUNIT_EXPECT_EQ(test, READ_ONCE(*(u32 *)parent->page), (u32)(parent->user + 32));
	svm_registry_destroy(copy);
}

static void svm_registry_clone_failure_test(struct kunit *test)
{
	struct svm_registry_fixture *parent = svm_registry_test_mm(test, 0x10000000);
	struct svm_registry_fixture *child = svm_registry_test_mm(test, 0x20000000);
	struct svm_registry *source, *copy = NULL;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	((u32 *)parent->page)[0] = parent->user + 16;
	((u32 *)parent->page)[1] = 0x30000000;
	memcpy((void *)child->page, (void *)parent->page, PAGE_SIZE);
	mmap_write_lock(parent->mm);
	mmap_write_lock_nested(child->mm, SINGLE_DEPTH_NESTING);
	ret = svm_registry_test_register(parent);
	if (!ret)
		ret = svm_registry_clone(parent->mm, child->mm, &copy);
	KUNIT_EXPECT_EQ(test, ret, -ENOENT);
	KUNIT_EXPECT_PTR_EQ(test, copy, NULL);
	KUNIT_EXPECT_EQ(test, *(u32 *)child->page, (u32)(parent->user + 16));
	source = svm_pagetable_registry(parent->mm->svm_pagetable);
	if (source && source->typed_count) {
		((u32 *)child->page)[1] = 0;
		((u32 *)parent->page)[1] = ((u32 *)child->page)[1];
		vm_flags_set(&parent->vma, VM_SHARED);
		vm_flags_set(&child->vma, VM_SHARED);
		KUNIT_EXPECT_EQ(test, svm_registry_clone(parent->mm, child->mm, &copy),
				-EOPNOTSUPP);
		KUNIT_EXPECT_PTR_EQ(test, copy, NULL);
		KUNIT_EXPECT_EQ(test, *(u32 *)child->page, (u32)(parent->user + 16));
		vm_flags_clear(&parent->vma, VM_SHARED);
		vm_flags_clear(&child->vma, VM_SHARED);
		source->modules[0].va += PAGE_SIZE;
		KUNIT_EXPECT_NE(test, svm_registry_clone(parent->mm, child->mm, &copy), 0);
		KUNIT_EXPECT_PTR_EQ(test, copy, NULL);
		KUNIT_EXPECT_EQ(test, *(u32 *)child->page, (u32)(parent->user + 16));
		source->typed[0].identity.type = PR_SVM_REG_SAVE_STACK;
		source->typed[0].owner_va = ULONG_MAX;
		KUNIT_EXPECT_EQ(test, svm_registry_clone(parent->mm, child->mm, &copy),
				-EOPNOTSUPP);
	}
	mmap_write_unlock(child->mm);
	mmap_write_unlock(parent->mm);
}

/* Synthetic backend: test declaration ownership independently of ARM opcodes. */
static int svm_registry_test_declare(struct svm_registry_fixture *f,
				     unsigned long offset,
				     struct pr_svm_module_registry *r)
{
	int ret;

	*r = (struct pr_svm_module_registry) {
		.version = PR_SVM_REGISTRY_VERSION_1, .size = sizeof(*r),
		.operation = PR_SVM_REG_REGISTER_MODULE,
		.phys_start = f->user + offset, .phys_end = f->user + offset + 32,
		.module_start = f->user + offset,
	};
	ret = svm_module_registry(f->mm, r);
	if (ret)
		return ret;
	vm_flags_set(&f->vma, VM_EXEC);
	WRITE_ONCE(*(u32 *)(f->page + offset + 32), SVM_REG_TEST_ENTRY_WORD);
	r->operation = PR_SVM_REG_REGISTER_ENTRY;
	r->type = PR_SVM_FORK_ENTRY_FORK;
	r->phys_start = f->user + offset + 32;
	r->phys_end = r->phys_start + sizeof(u32);
	return svm_module_registry(f->mm, r);
}

static void svm_registry_legacy_atomic_test(struct kunit *test)
{
	struct svm_registry_fixture *parent = svm_registry_test_mm(test, 0x10000000);
	struct svm_registry_fixture *child = svm_registry_test_mm(test, 0x20000000);
	struct svm_registry *copy = NULL;
	struct pr_svm_module_registry r;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	mmap_write_lock(parent->mm);
	mmap_write_lock_nested(child->mm, SINGLE_DEPTH_NESTING);
	ret = svm_registry_test_legacy(parent, 0, 16, PR_SVM_GOT_MODULE);
	down_read(&nommu_region_sem);
	if (!ret)
		ret = svm_registry_test_declare(parent, 64, &r);
	if (!ret) {
		r.operation = PR_SVM_REG_REGISTER_TYPED;
		r.type = PR_SVM_REG_PA_SLOT;
		r.phys_start = parent->user + 64;
		r.phys_end = parent->user + 72;
		r.stride = 8;
		ret = svm_module_registry(parent->mm, &r);
	}
	up_read(&nommu_region_sem);
	vm_flags_set(&child->vma, VM_EXEC);
	((u32 *)parent->page)[0] = parent->user + 16;
	((u32 *)parent->page)[16] = parent->user + 20;
	memcpy((void *)child->page, (void *)parent->page, PAGE_SIZE);
	/* Every typed and legacy repair stages before this final code-witness failure. */
	WRITE_ONCE(*(u32 *)(child->page + 96), 0);
	if (!ret)
		ret = svm_registry_clone(parent->mm, child->mm, &copy);
	KUNIT_EXPECT_EQ(test, ret, -EPROTO);
	KUNIT_EXPECT_PTR_EQ(test, copy, NULL);
	KUNIT_EXPECT_EQ(test, ((u32 *)child->page)[0], (u32)(parent->user + 16));
	KUNIT_EXPECT_EQ(test, ((u32 *)child->page)[16], (u32)(parent->user + 20));
	WRITE_ONCE(*(u32 *)(child->page + 96), SVM_REG_TEST_ENTRY_WORD);
	ret = svm_registry_clone(parent->mm, child->mm, &copy);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret) {
		KUNIT_EXPECT_EQ(test, ((u32 *)child->page)[0], (u32)(child->user + 16));
		KUNIT_EXPECT_EQ(test, ((u32 *)child->page)[16], (u32)(child->user + 20));
		svm_registry_destroy(copy);
	}
	KUNIT_EXPECT_EQ(test, ((u32 *)parent->page)[0], (u32)(parent->user + 16));
	KUNIT_EXPECT_EQ(test, ((u32 *)parent->page)[16], (u32)(parent->user + 20));
	mmap_write_unlock(child->mm);
	mmap_write_unlock(parent->mm);
}

static void svm_registry_entry_lifecycle_test(struct kunit *test)
{
	struct svm_registry_fixture *f = svm_registry_test_mm(test, 0x10000000);
	struct pr_svm_module_registry r;
	struct svm_fork_entry entry;
	struct svm_registry *registry;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, f);
	mmap_write_lock(f->mm);
	down_read(&nommu_region_sem);
	ret = svm_registry_test_declare(f, 0, &r);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &r), 0);
	registry = svm_pagetable_registry(f->mm->svm_pagetable);
	if (registry) {
		KUNIT_EXPECT_EQ(test, registry->entry_count, 1U);
		ret = svm_registry_fork_entry(f->mm, SVM_REG_TEST_VA + 34, &entry);
		KUNIT_EXPECT_EQ(test, ret, 0);
		if (!ret) {
			KUNIT_EXPECT_EQ(test, entry.entry_va, SVM_REG_TEST_VA + 32);
			KUNIT_EXPECT_EQ(test, entry.kind, PR_SVM_FORK_ENTRY_FORK);
		}
		/* Executable permission and witness bytes are rechecked at use. */
		vm_flags_clear(&f->vma, VM_EXEC);
		ret = svm_registry_fork_entry(f->mm, SVM_REG_TEST_VA + 34, &entry);
		KUNIT_EXPECT_EQ(test, ret, -EFAULT);
		vm_flags_set(&f->vma, VM_EXEC);
		WRITE_ONCE(*(u32 *)(f->page + 32), 0);
		ret = svm_registry_fork_entry(f->mm, SVM_REG_TEST_VA + 34, &entry);
		KUNIT_EXPECT_EQ(test, ret, -EPROTO);
		WRITE_ONCE(*(u32 *)(f->page + 32), SVM_REG_TEST_ENTRY_WORD);
		r.operation = PR_SVM_REG_UNREGISTER_ENTRY;
		r.phys_start = 0;
		r.phys_end = 0;
		KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &r), 0);
		KUNIT_EXPECT_EQ(test, registry->entry_count, 0U);
		r.operation = PR_SVM_REG_REGISTER_ENTRY;
		r.phys_start = f->user + 32;
		r.phys_end = r.phys_start + sizeof(u32);
		KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &r), 0);
		/* The existing unmap hook invalidates exact canonical code ranges. */
		svm_registry_invalidate(registry, SVM_REG_TEST_VA + 32, 4);
		KUNIT_EXPECT_EQ(test, registry->entry_count, 0U);
		KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &r), 0);
		KUNIT_EXPECT_EQ(test, svm_registry_release(registry, r.cookie), 0);
		KUNIT_EXPECT_EQ(test, registry->entry_count, 0U);
	}
	up_read(&nommu_region_sem);
	mmap_write_unlock(f->mm);
}

static void svm_registry_entry_reject_test(struct kunit *test)
{
	struct svm_registry_fixture *f = svm_registry_test_mm(test, 0x10000000);
	struct pr_svm_module_registry r, wrong;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, f);
	mmap_write_lock(f->mm);
	down_read(&nommu_region_sem);
	ret = svm_registry_test_declare(f, 0, &r);
	KUNIT_EXPECT_EQ(test, ret, 0);
	wrong = r;
	wrong.cookie.generation++;
	KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &wrong), -ESTALE);
	wrong = r;
	wrong.module_start += 4;
	KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &wrong), -EKEYREJECTED);
	wrong = r;
	wrong.phys_end++;
	KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &wrong), -EINVAL);
	wrong = r;
	wrong.phys_start += 4;
	wrong.phys_end += 4;
	WRITE_ONCE(*(u32 *)(f->page + 36), SVM_REG_TEST_ENTRY_WORD);
	KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &wrong), -EEXIST);
	vm_flags_clear(&f->vma, VM_EXEC);
	KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &r), -EFAULT);
	vm_flags_set(&f->vma, VM_EXEC);
	WRITE_ONCE(*(u32 *)(f->page + 32), 0);
	KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &r), -EPROTO);
	up_read(&nommu_region_sem);
	mmap_write_unlock(f->mm);
}

static void svm_registry_entry_bound_test(struct kunit *test)
{
	struct svm_registry_fixture *f = svm_registry_test_mm(test, 0x10000000);
	struct pr_svm_module_registry r, first = {};
	unsigned int i;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, f);
	mmap_write_lock(f->mm);
	down_read(&nommu_region_sem);
	for (i = 0; i <= SVM_REG_MAX_ENTRIES; i++) {
		ret = svm_registry_test_declare(f, i * 64, &r);
		KUNIT_EXPECT_EQ(test, ret, i == SVM_REG_MAX_ENTRIES ? -ENOSPC : 0);
		if (!i)
			first = r;
	}
	/* A full table still accepts an identical declaration. */
	KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &first), 0);
	up_read(&nommu_region_sem);
	mmap_write_unlock(f->mm);
}

static void svm_registry_entry_clone_test(struct kunit *test)
{
	struct svm_registry_fixture *parent = svm_registry_test_mm(test, 0x10000000);
	struct svm_registry_fixture *child = svm_registry_test_mm(test, 0x20000000);
	struct pr_svm_module_registry r;
	struct svm_registry *copy = NULL;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, parent);
	KUNIT_ASSERT_NOT_NULL(test, child);
	mmap_write_lock(parent->mm);
	mmap_write_lock_nested(child->mm, SINGLE_DEPTH_NESTING);
	down_read(&nommu_region_sem);
	ret = svm_registry_test_declare(parent, 0, &r);
	vm_flags_set(&child->vma, VM_EXEC);
	memcpy((void *)child->page, (void *)parent->page, PAGE_SIZE);
	up_read(&nommu_region_sem);
	if (!ret)
		ret = svm_registry_clone(parent->mm, child->mm, &copy);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (!ret) {
		KUNIT_EXPECT_EQ(test, copy->entry_count, 1U);
		KUNIT_EXPECT_EQ(test, copy->entries[0].code.entry_va, SVM_REG_TEST_VA + 32);
		KUNIT_EXPECT_FALSE(test, child->mm->svm_runtime_ready);
		svm_registry_destroy(copy);
	}
	copy = NULL;
	WRITE_ONCE(*(u32 *)(child->page + 32), 0);
	KUNIT_EXPECT_EQ(test, svm_registry_clone(parent->mm, child->mm, &copy), -EPROTO);
	KUNIT_EXPECT_PTR_EQ(test, copy, NULL);
	WRITE_ONCE(*(u32 *)(child->page + 32), SVM_REG_TEST_ENTRY_WORD);
	vm_flags_set(&parent->vma, VM_DONTCOPY);
	KUNIT_EXPECT_EQ(test, svm_registry_clone(parent->mm, child->mm, &copy), -EOPNOTSUPP);
	KUNIT_EXPECT_PTR_EQ(test, copy, NULL);
	mmap_write_unlock(child->mm);
	mmap_write_unlock(parent->mm);
}

static void svm_registry_entry_source_test(struct kunit *test)
{
	struct svm_registry_fixture *f = svm_registry_test_mm(test, 0x10000000);
	struct pr_svm_module_registry r;
	struct svm_allocator *allocator;
	struct svm_history *view, *draft;
	struct svm_fork_entry entry;
	int ret;

	KUNIT_ASSERT_NOT_NULL(test, f);
	mmap_write_lock(f->mm);
	down_read(&nommu_region_sem);
	ret = svm_registry_test_declare(f, 0, &r);
	up_read(&nommu_region_sem);
	mmap_write_unlock(f->mm);
	KUNIT_ASSERT_EQ(test, ret, 0);
	ret = svm_allocator_create(&svm_allocator_default_limits, &allocator);
	KUNIT_ASSERT_EQ(test, ret, 0);
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, &draft);
	svm_history_put(view);
	if (!ret) {
		ret = svm_history_reserve(draft, f->user + 32, 4, GFP_KERNEL);
		if (!ret)
			ret = svm_history_reserve(draft, SVM_REG_TEST_VA + 32, 4, GFP_KERNEL);
		if (!ret)
			ret = svm_allocator_history_replace(allocator, draft);
		if (ret)
			svm_history_put(draft);
	}
	if (!ret) {
		mmap_write_lock(f->mm);
		ret = svm_pagetable_install_allocator(f->mm->svm_pagetable, allocator);
		mmap_write_unlock(f->mm);
	}
	if (ret)
		svm_allocator_destroy(allocator);
	KUNIT_ASSERT_EQ(test, ret, 0);
	mmap_write_lock(f->mm);
	down_read(&nommu_region_sem);
	/* New opaque inputs honor reservation before a current native alias. */
	KUNIT_EXPECT_EQ(test, svm_module_registry(f->mm, &r), -ESTALE);
	/* A stored canonical descriptor is never interpreted as another source. */
	KUNIT_EXPECT_EQ(test, svm_registry_fork_entry(f->mm,
						      SVM_REG_TEST_VA + 34, &entry), 0);
	up_read(&nommu_region_sem);
	mmap_write_unlock(f->mm);
}

static struct kunit_case svm_registry_cases[] = {
	KUNIT_CASE(svm_registry_fork_gate_test),
	KUNIT_CASE(svm_registry_legacy_limits_test),
	KUNIT_CASE(svm_registry_legacy_atomic_test),
	KUNIT_CASE(svm_registry_legacy_registration_test),
	KUNIT_CASE(svm_registry_legacy_clone_test),
	KUNIT_CASE(svm_registry_legacy_pool_test),
	KUNIT_CASE(svm_registry_historical_owner_test),
	KUNIT_CASE(svm_registry_entry_source_test),
	KUNIT_CASE(svm_registry_entry_lifecycle_test),
	KUNIT_CASE(svm_registry_entry_reject_test),
	KUNIT_CASE(svm_registry_entry_bound_test),
	KUNIT_CASE(svm_registry_entry_clone_test),
	KUNIT_CASE(svm_registry_generation_test),
	KUNIT_CASE(svm_registry_overlay_budget_test),
	KUNIT_CASE(svm_registry_history_clone_test),
	KUNIT_CASE(svm_registry_live_clone_test),
	KUNIT_CASE(svm_registry_canonical_typed_clone_test),
	KUNIT_CASE(svm_registry_typed_child_alias_test),
	KUNIT_CASE(svm_registry_fork_snapshot_test),
	KUNIT_CASE(svm_registry_readonly_descriptor_clone_test),
	KUNIT_CASE(svm_registry_clone_failure_test),
	{}
};

static struct kunit_suite svm_registry_suite = {
	.name = "svm_registry",
	.test_cases = svm_registry_cases,
};

kunit_test_suite(svm_registry_suite);
#endif
