// SPDX-License-Identifier: GPL-2.0-only
/* SVM virtual ranges use the owning mm's common VMA tree. */

#include <linux/errno.h>
#include <linux/mman.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/overflow.h>
#include <linux/slab.h>
#include <linux/sort.h>
#include <linux/svm_allocator.h>
#include <linux/svm_cow_stats.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_registry.h>
#include <linux/svm_pin.h>
#include <linux/svm_share.h>
#include <linux/svm_relro.h>

bool svm_fork_enabled(struct mm_struct *mm)
{
	return mm && mm->svm_pagetable && READ_ONCE(mm->svm_runtime_ready) &&
		svm_pagetable_fork_enabled(mm->svm_pagetable);
}

static int svm_fork_piece_compare(const void *left, const void *right)
{
	const struct svm_fork_piece *a = left, *b = right;

	if (a->origin != b->origin)
		return (a->origin > b->origin) - (a->origin < b->origin);
	return (a->source > b->source) - (a->source < b->source);
}

void svm_fork_plan_destroy(struct svm_fork_plan *plan)
{
	if (!plan)
		return;
	kvfree(plan->pieces);
	kvfree(plan->groups);
	kfree(plan);
}

/* A lineage can move as one private allocation, or remain entirely shared. */
static int svm_fork_plan_create(struct mm_struct *parent, struct svm_fork_plan **out)
{
	VMA_ITERATOR(vmi, parent, 0);
	struct svm_fork_plan *plan;
	struct svm_fork_piece *pieces;
	struct vm_area_struct *vma;
	unsigned int nr = 0, i = 0, first;
	int ret = 0;

	*out = NULL;
	mmap_assert_write_locked(parent);
	lockdep_assert_not_held(&nommu_region_sem);
	if (!IS_ENABLED(CONFIG_ARM_SVM_TABLE) ||
	    !svm_pagetable_source_history_enabled(parent->svm_pagetable))
		return 0;
	for_each_vma(vmi, vma)
		if (!(vma->vm_flags & VM_DONTCOPY))
			nr++;
	if (!nr)
		return 0;
	plan = kzalloc_obj(*plan);
	if (!plan)
		return -ENOMEM;
	plan->pieces = kvmalloc_array(nr, sizeof(*pieces), GFP_KERNEL);
	plan->groups = kvcalloc(nr, sizeof(*plan->groups), GFP_KERNEL);
	if (!plan->pieces || !plan->groups) {
		ret = -ENOMEM;
		goto out;
	}
	pieces = plan->pieces;
	vma_iter_init(&vmi, parent, 0);
	down_read(&nommu_region_sem);
	for_each_vma(vmi, vma) {
		if (vma->vm_flags & VM_DONTCOPY)
			continue;
		ret = svm_resolve_canonical_span(parent, vma->vm_start,
						 vma->vm_end - vma->vm_start,
						 0, false, &pieces[i].source);
		if (ret)
			break;
		pieces[i].vma = vma;
		pieces[i].origin = vma->vm_region->svm_fork_origin;
		if (!pieces[i].origin) {
			ret = -EOPNOTSUPP;
			break;
		}
		pieces[i++].copied = !(vma->vm_flags & VM_SHARED) &&
				     !svm_share_fork(vma) && !svm_relro_fork(vma);
	}
	up_read(&nommu_region_sem);
	if (ret)
		goto out;
	sort(pieces, nr, sizeof(*pieces), svm_fork_piece_compare, NULL);
	for (first = 0; first < nr; first = i) {
		struct svm_fork_group *group = &plan->groups[plan->count++];
		unsigned long end = pieces[first].source;

		group->origin = pieces[first].origin;
		group->source = end;
		group->pgoff = pieces[first].vma->vm_pgoff;
		group->first = first;
		group->copied = pieces[first].copied;
		for (i = first; i < nr && pieces[i].origin == group->origin; i++) {
			struct svm_fork_piece *piece = &pieces[i];

			vma = piece->vma;
			if (piece->copied != group->copied ||
			    (group->copied && (piece->source < end ||
			     vma->vm_pgoff < group->pgoff ||
			     vma->vm_pgoff - group->pgoff !=
			     (piece->source - group->source) >> PAGE_SHIFT))) {
				ret = -EOPNOTSUPP;
				goto out;
			}
			if (check_add_overflow(piece->source,
					       vma->vm_end - vma->vm_start, &end)) {
				ret = -EOVERFLOW;
				goto out;
			}
		}
		group->count = i - first;
		group->length = end - group->source;
	}
	*out = plan;
	return 0;
out:
	svm_fork_plan_destroy(plan);
	return ret;
}

int svm_fork_prepare_mm(struct mm_struct *child, struct mm_struct *parent,
			struct svm_fork_plan **out)
{
	struct svm_fork_plan *plan;
	struct svm_allocator *allocator;
	int ret;

	mmap_assert_write_locked(parent);
	mmap_assert_write_locked(child);
	if (out)
		*out = NULL;
	if (child == parent)
		return -EINVAL;
	ret = svm_fork_plan_create(parent, &plan);
	if (ret)
		return ret;
	/* A caller discarding the plan cannot safely duplicate grouped pieces. */
	if (!out && plan) {
		unsigned int i;

		for (i = 0; i < plan->count; i++) {
			if (plan->groups[i].copied && plan->groups[i].count > 1) {
				ret = -EOPNOTSUPP;
				goto free_plan;
			}
		}
	}
	/* Capture every inherited source before the first child arena allocation. */
	ret = svm_allocator_snapshot(parent, NULL, 0, &allocator);
	if (ret)
		goto free_plan;
	ret = svm_pagetable_prepare_fork(parent->svm_pagetable, child, parent,
					 allocator);
	if (ret)
		goto free_allocator;
	if (!child->svm_pagetable || child->svm_pagetable == parent->svm_pagetable) {
		ret = -EINVAL;
		goto free_allocator;
	}
	ret = svm_relro_clone(child, parent);
	if (ret)
		goto free_allocator;
	ret = svm_share_clone(child, parent);
	if (ret)
		goto free_allocator;
	if (allocator) {
		ret = svm_pagetable_install_allocator(child->svm_pagetable, allocator);
		if (ret)
			goto free_allocator;
	}
	if (out)
		*out = plan;
	else
		svm_fork_plan_destroy(plan);
	return 0;
free_allocator:
	svm_allocator_destroy(allocator);
free_plan:
	svm_fork_plan_destroy(plan);
	return ret;
}

int svm_normalize_source(struct mm_struct *mm, unsigned long source,
			 unsigned long length, unsigned long *canonical)
{
	struct svm_allocator *allocator;
	int ret;

	mmap_assert_locked(mm);
	allocator = svm_pagetable_allocator(mm->svm_pagetable);
	ret = svm_allocator_resolve(allocator, source, length, canonical);
	if (ret == -ENOENT) {
		*canonical = source;
		return 0;
	}
	return ret;
}

int svm_resolve_canonical_span(struct mm_struct *mm, unsigned long va,
			       unsigned long size, unsigned long permissions,
				bool require_private, unsigned long *current_pa)
{
	struct svm_pagetable *pt = mm->svm_pagetable;
	struct svm_allocator *allocator = svm_pagetable_allocator(pt);
	struct vm_area_struct *vma;
	struct vm_region *region;
	unsigned long address, end, backing, target;
	int ret;

	mmap_assert_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	if (!pt || !current_pa || !size || permissions & ~(VM_READ | VM_WRITE | VM_EXEC))
		return -EINVAL;
	if (check_add_overflow(va, size, &end))
		return -EOVERFLOW;
	backing = 0;
	for (address = va; address < end;) {
		unsigned long piece_end, piece_backing;

		vma = vma_lookup(mm, address);
		if (!vma || (vma->vm_flags & permissions) != permissions ||
		    vma->vm_flags & (VM_IO | VM_PFNMAP) || !vma->vm_region)
			return -EFAULT;
		region = vma->vm_region;
		piece_end = min(end, vma->vm_end);
		piece_backing = nommu_vma_backing(vma, address);
		if (piece_backing < region->vm_start || piece_backing >= region->vm_end ||
		    piece_end - address > region->vm_end - piece_backing)
			return -EFAULT;
		if (address == va) {
			backing = piece_backing;
			if (size > ULONG_MAX - backing)
				return -EOVERFLOW;
		} else if (piece_backing != backing + address - va) {
			return -ESTALE;
		}
		if (require_private) {
			/* Include retained slack, even if the requested bytes use one page. */
			if (!allocator || !(vma->vm_flags & VM_MAPPED_COPY) ||
			    vma->vm_flags & VM_SHARED ||
			    (region->vm_usage != 1 && svm_region_owned_private(vma) != 1) ||
			    is_nommu_shared_mapping(region->vm_flags) ||
			    region->vm_top <= region->vm_start)
				return -EOPNOTSUPP;
			ret = svm_allocator_reserved_overlap(allocator, region->vm_start,
							     region->vm_top - region->vm_start);
			if (ret)
				return ret < 0 ? ret : -EOPNOTSUPP;
		}
		while (address < piece_end) {
			ret = svm_pagetable_lookup(pt, address, &target);
			if (ret || target != backing + address - va)
				return ret ?: -ESTALE;
			if (require_private && svm_pagetable_cow(pt, address))
				return -EOPNOTSUPP;
			address += min(piece_end - address,
				       PAGE_SIZE - offset_in_page(address));
		}
	}

	*current_pa = backing;
	return 0;
}

int svm_resolve_source_span(struct mm_struct *mm, unsigned long source,
			    unsigned long size, unsigned long permissions,
			    bool require_private, unsigned long *va,
			    unsigned long *current_pa)
{
	struct svm_pagetable *pt = mm->svm_pagetable;
	unsigned long resolved, end;
	int ret;

	mmap_assert_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	if (!pt || !va || !current_pa || !size ||
	    permissions & ~(VM_READ | VM_WRITE | VM_EXEC) ||
	    check_add_overflow(source, size, &end))
		return -EINVAL;
	ret = svm_pagetable_resolve_source(pt, source, size, &resolved);
	if (ret == -ENOENT) {
		if (svm_user_address(mm, source)) {
			resolved = source;
		} else {
			ret = svm_pagetable_user_reverse_lookup(pt, source, size, &resolved);
			if (ret)
				return ret;
		}
	} else if (ret) {
		return ret;
	}
	ret = svm_resolve_canonical_span(mm, resolved, size, permissions,
					 require_private, current_pa);
	if (!ret)
		*va = resolved;
	return ret;
}

int svm_resolve_current_backing_span(struct mm_struct *mm, unsigned long physical,
				     unsigned long size, unsigned long *va)
{
	struct svm_pagetable *pt = mm->svm_pagetable;
	struct vm_area_struct *vma;
	struct vm_region *region;
	unsigned long resolved, span_va, end, done = 0;
	int ret;

	mmap_assert_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	if (!pt || !va || !size || check_add_overflow(physical, size, &end))
		return -EINVAL;
	/* Explicit physical provenance: neither history nor VA/alias guessing. */
	/* Resolve the first byte so the owning VMA bounds win over later aliases. */
	ret = svm_pagetable_reverse_lookup(pt, physical, 1, &resolved);
	if (ret)
		return ret;
	vma = vma_lookup(mm, resolved);
	if (!vma)
		return -ENOENT;
	if (size > vma->vm_end - resolved)
		return -ERANGE;
	ret = svm_pagetable_reverse_lookup(pt, physical, size, &span_va);
	if (ret)
		return ret;
	if (span_va != resolved)
		return -ENOTUNIQ;
	region = vma->vm_region;
	if (!region || (vma->vm_flags & (VM_IO | VM_PFNMAP)))
		return -ENOENT;
	while (done < size) {
		unsigned long address = resolved + done, backing, chunk;

		chunk = min(size - done, PAGE_SIZE - offset_in_page(address));
		ret = svm_pagetable_lookup(pt, address, &backing);
		if (ret || backing != physical + done ||
		    backing != nommu_vma_backing(vma, address) ||
		    backing < region->vm_start || backing >= region->vm_end ||
		    chunk > region->vm_end - backing)
			return -ENOENT;
		done += chunk;
	}
	*va = resolved;
	return 0;
}

static int svm_history_prepare(struct mm_struct *mm, struct svm_history **draft)
{
	struct svm_allocator *allocator = svm_pagetable_allocator(mm->svm_pagetable);
	struct svm_history *view;
	int ret;

	mmap_assert_write_locked(mm);
	lockdep_assert_not_held(&nommu_region_sem);
	*draft = NULL;
	if (!allocator)
		return 0;
	view = svm_allocator_history_get(allocator);
	ret = svm_history_clone(view, GFP_KERNEL, draft);
	svm_history_put(view);
	return ret;
}

int svm_history_prepare_retire(struct mm_struct *mm, unsigned long start,
			       unsigned long end, struct svm_history **draft)
{
	int ret;

	if (start >= end)
		return -EINVAL;
	ret = svm_history_prepare(mm, draft);
	if (ret || !*draft)
		return ret;
	ret = svm_history_retire(*draft, start, end - start, GFP_KERNEL);
	if (ret) {
		svm_history_put(*draft);
		*draft = NULL;
	}
	return ret;
}

int svm_history_prepare_move(struct mm_struct *mm, unsigned long old_va,
			     unsigned long old_size, unsigned long new_va,
			     unsigned long new_size, struct svm_history **draft)
{
	int ret = svm_history_prepare(mm, draft);

	if (ret || !*draft)
		return ret;
	ret = svm_history_move(*draft, old_va, old_size, new_va, new_size, GFP_KERNEL);
	if (ret) {
		svm_history_put(*draft);
		*draft = NULL;
	}
	return ret;
}

void svm_history_commit(struct mm_struct *mm, struct svm_history *draft)
{
	int ret;

	mmap_assert_write_locked(mm);
	if (!draft)
		return;
	ret = svm_allocator_history_replace(svm_pagetable_allocator(mm->svm_pagetable),
					    draft);
	/* A valid unpublished draft and its owning allocator cannot fail. */
	if (WARN_ON_ONCE(ret))
		svm_history_put(draft);
}

void svm_history_abort(struct svm_history *draft)
{
	svm_history_put(draft);
}

int svm_fork_clone_metadata(struct mm_struct *child, struct mm_struct *parent)
{
	struct svm_registry *registry;
	struct svm_pins *pins;
	int ret;

	mmap_assert_write_locked(parent);
	mmap_assert_write_locked(child);
	if (!child->svm_pagetable || !parent->svm_pagetable || child == parent ||
	    child->svm_pagetable == parent->svm_pagetable ||
	    svm_pagetable_registry(child->svm_pagetable) ||
	    svm_pagetable_pins(child->svm_pagetable))
		return -EINVAL;
	/* GUP may privatize child backing; finish it before typed-slot repair. */
	ret = svm_pins_clone(parent, child, &pins);
	if (ret)
		return ret;
	ret = svm_registry_clone(parent, child, &registry);
	if (ret) {
		svm_pins_destroy(pins);
		return ret;
	}
	/* No fallible metadata work remains; the child is not runnable yet. */
	svm_pagetable_set_pins(child->svm_pagetable, pins);
	svm_pagetable_set_registry(child->svm_pagetable, registry);
	svm_share_finish_clone(child);
	svm_relro_finish_clone(child);
	return 0;
}

/* New backing may not acquire an inherited physical identity by coincidence. */
static int svm_vma_check_backing(struct vm_area_struct *vma,
				 unsigned long va, unsigned long backing,
				 unsigned long length)
{
	struct svm_allocator *allocator = svm_pagetable_allocator(vma->vm_mm->svm_pagetable);
	unsigned long inherited;
	int ret;

	if (!allocator)
		return 0;
	ret = svm_allocator_reserved_overlap(allocator, backing, length);
	if (ret <= 0)
		return ret;
	/* Explicit shared adoption must preserve the entire live affine identity. */
	if (!(vma->vm_flags & VM_SHARED) &&
	    !svm_share_adopt(vma, va, backing, length) &&
	    !svm_relro_adopt(vma, va, backing, length))
		return -ESTALE;
	ret = svm_allocator_resolve(allocator, backing, length, &inherited);
	if (ret)
		return ret;
	return inherited == va ? 0 : -ESTALE;
}

int svm_vma_fork_map(struct vm_area_struct *vma)
{
	struct mm_struct *mm = vma->vm_mm;
	int ret;

	mmap_assert_write_locked(mm);
	if (!mm->svm_pagetable)
		return -EINVAL;
	ret = svm_vma_check_backing(vma, vma->vm_start,
				    nommu_vma_backing(vma, vma->vm_start),
				    vma->vm_end - vma->vm_start);
	if (ret)
		return ret;
	/* Preserve inherited alias flags; a detached child is not exec bootstrap. */
	return svm_pagetable_map_range(mm->svm_pagetable, vma->vm_start,
				      nommu_vma_backing(vma, vma->vm_start),
				      vma->vm_end - vma->vm_start);
}

bool svm_vma_cow_revalidate(struct vm_area_struct *vma)
{
	struct mm_struct *mm = vma->vm_mm;
	struct vm_region *region = vma->vm_region;
	unsigned long address, backing, target;
	bool cow;

	mmap_assert_write_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	if (!region || svm_share_write(vma) ||
	    !svm_pagetable_cow_enabled(mm->svm_pagetable) || vma->vm_file ||
	    !(vma->vm_flags & VM_WRITE) || !(vma->vm_flags & VM_MAPPED_COPY) ||
	    (vma->vm_flags & (VM_SHARED | VM_WIPEONFORK | VM_IO | VM_PFNMAP |
			     svm_pagetable_bootstrap_flags(mm->svm_pagetable))))
		return false;
	/* Native instruction/return addresses have no lazy PA-rebase contract. */
	if (svm_pagetable_source_history_enabled(mm->svm_pagetable) &&
	    (vma->vm_flags & VM_EXEC))
		return false;
	if (region->vm_start >= region->vm_end || region->vm_end > region->vm_top ||
	    is_nommu_shared_mapping(region->vm_flags) ||
	    nommu_vma_backing(vma, vma->vm_start) != region->vm_start ||
	    vma->vm_end - vma->vm_start != region->vm_end - region->vm_start)
		return false;
	cow = svm_vma_cow(vma, vma->vm_start);
	for (address = vma->vm_start; address < vma->vm_end; address += PAGE_SIZE) {
		backing = nommu_vma_backing(vma, address);
		if (svm_pagetable_lookup(mm->svm_pagetable, address, &target) ||
		    target != backing || svm_vma_cow(vma, address) != cow)
			return false;
	}
	/* Pins and retained allocation slack are checked again at publication. */
	for (address = region->vm_start; address < region->vm_top; address += PAGE_SIZE)
		if (page_count(virt_to_page((void *)address)) != 1)
			return false;
	return true;
}

bool svm_vma_cow_shareable(struct vm_area_struct *vma)
{
	bool share;

	mmap_assert_write_locked(vma->vm_mm);
	if (!svm_region_cow_enabled())
		return false;
	down_read(&nommu_region_sem);
	share = svm_vma_cow_revalidate(vma);
	up_read(&nommu_region_sem);
	return share;
}

/* Explicit private-COW adoption never broadens the normal reserved-PA rule. */
int svm_vma_fork_cow_map(struct vm_area_struct *child, struct vm_area_struct *parent)
{
	struct mm_struct *mm = child->vm_mm, *oldmm = parent->vm_mm;
	unsigned long length = parent->vm_end - parent->vm_start, source, canonical;
	int ret;

	mmap_assert_write_locked(mm);
	mmap_assert_write_locked(oldmm);
	/* Stable user-alias backends keep their existing ordinary mapping path. */
	if (!svm_pagetable_source_history_enabled(mm->svm_pagetable))
		return svm_vma_fork_map(child);
	if (mm == oldmm || mm->svm_runtime_ready ||
	    !svm_pagetable_source_history_enabled(mm->svm_pagetable) ||
	    !svm_pagetable_cow_enabled(mm->svm_pagetable) ||
	    child->vm_region != parent->vm_region || child->vm_start != parent->vm_start ||
	    child->vm_end != parent->vm_end || child->vm_pgoff != parent->vm_pgoff ||
	    child->vm_flags != parent->vm_flags)
		return -EINVAL;
	down_read(&nommu_region_sem);
	if (!svm_vma_cow_revalidate(parent)) {
		ret = -EOPNOTSUPP;
		goto unlock;
	}
	source = nommu_vma_backing(parent, parent->vm_start);
	ret = svm_resolve_current_backing_span(oldmm, source, length, &canonical);
	if (ret || canonical != parent->vm_start) {
		ret = ret ?: -ESTALE;
		goto unlock;
	}
	ret = svm_pagetable_resolve_source(mm->svm_pagetable, source, length, &canonical);
	if (ret || canonical != child->vm_start) {
		ret = ret ?: -ESTALE;
		goto unlock;
	}
unlock:
	up_read(&nommu_region_sem);
	if (ret)
		return ret;
	ret = svm_pagetable_prepare_map_range(mm->svm_pagetable, child->vm_start, source, length);
	if (ret)
		return ret;
	/* Leaf allocation is complete. Reprove the same source before publishing PTEs. */
	down_read(&nommu_region_sem);
	if (!svm_vma_cow_revalidate(parent) ||
	    source != nommu_vma_backing(parent, parent->vm_start)) {
		ret = -EAGAIN;
		goto prepared;
	}
	ret = svm_resolve_current_backing_span(oldmm, source, length, &canonical);
	if (ret || canonical != parent->vm_start) {
		ret = ret ?: -ESTALE;
		goto prepared;
	}
	ret = svm_pagetable_resolve_source(mm->svm_pagetable, source, length, &canonical);
	if (ret || canonical != child->vm_start) {
		ret = ret ?: -ESTALE;
		goto prepared;
	}
	ret = svm_pagetable_map_range(mm->svm_pagetable, child->vm_start, source, length);
prepared:
	up_read(&nommu_region_sem);
	return ret;
}

bool svm_vma_cow(struct vm_area_struct *vma, unsigned long address)
{
	return svm_pagetable_cow(vma->vm_mm->svm_pagetable, address);
}

int svm_vma_set_cow(struct vm_area_struct *vma, bool cow)
{
	mmap_assert_locked(vma->vm_mm);
	return svm_pagetable_set_cow(vma->vm_mm->svm_pagetable, vma->vm_start,
				    vma->vm_end - vma->vm_start, cow);
}

bool svm_mmap_enabled(struct mm_struct *mm)
{
	return mm->svm_pagetable &&
		(READ_ONCE(mm->svm_runtime_ready) || svm_mmap_bootstrap(mm));
}

bool svm_mmap_bootstrap(struct mm_struct *mm)
{
	return mm->svm_pagetable && mm->svm_abi_era &&
		!READ_ONCE(mm->svm_runtime_ready) &&
		svm_pagetable_bootstrap_flags(mm->svm_pagetable);
}

unsigned long svm_mmap_result(struct mm_struct *mm, unsigned long address)
{
	unsigned long target;

	if (IS_ERR_VALUE(address) || !svm_mmap_bootstrap(mm))
		return address;
	if (WARN_ON_ONCE(svm_pagetable_user_lookup(mm->svm_pagetable, address, &target)))
		return -EFAULT;
	return target;
}

bool svm_user_address(struct mm_struct *mm, unsigned long address)
{
	unsigned long base;

	if (!mm->svm_pagetable)
		return false;
	base = svm_pagetable_base(mm->svm_pagetable);
	return address >= base && address - base < SVM_PT_SPAN;
}

unsigned long svm_mmap_prepare(struct mm_struct *mm, unsigned long address,
			       unsigned long length, unsigned long flags)
{
	MA_STATE(mas, &mm->mm_mt, 0, 0);

	struct svm_pagetable *pt = mm->svm_pagetable;
	unsigned long base, limit;
	bool fixed = flags & (MAP_FIXED | MAP_FIXED_NOREPLACE);
	int ret;

	mmap_assert_write_locked(mm);
	if (!svm_mmap_enabled(mm))
		return 0;
	base = svm_pagetable_base(pt);
	limit = svm_pagetable_vma_limit(pt);
	if (fixed && offset_in_page(address))
		return -EINVAL;
	address &= PAGE_MASK;
	if (address >= base && address < limit && length <= limit - address) {
		if (!find_vma_intersection(mm, address, address + length))
			return address;
		if (flags & MAP_FIXED_NOREPLACE)
			return -EEXIST;
		if (fixed) {
			/* do_munmap may acquire nommu_region_sem while freeing backing. */
			ret = do_munmap(mm, address, length, NULL);
			return ret ? (unsigned long)ret : address;
		}
	} else if (fixed) {
		return -ENOMEM;
	}
	ret = mas_empty_area(&mas, base, limit - 1, length);
	if (ret)
		return -ENOMEM;
	return mas.index;
}

unsigned long svm_mmap_limit(struct mm_struct *mm)
{
	return mm->svm_pagetable ? svm_pagetable_vma_limit(mm->svm_pagetable) : 0;
}

int svm_vma_prepare_map(struct vm_area_struct *vma, unsigned long address)
{
	struct mm_struct *mm = vma->vm_mm;
	int ret;

	mmap_assert_write_locked(mm);
	if (!svm_mmap_enabled(mm))
		return 0;
	ret = svm_vma_check_backing(vma, address,
				    nommu_vma_backing(vma, vma->vm_start),
				    vma->vm_end - vma->vm_start);
	if (ret)
		return ret;
	return svm_pagetable_prepare_map_range(mm->svm_pagetable, address,
					nommu_vma_backing(vma, vma->vm_start),
					vma->vm_end - vma->vm_start);
}

int svm_vma_map(struct vm_area_struct *vma, unsigned long address)
{
	struct mm_struct *mm = vma->vm_mm;
	unsigned long length = vma->vm_end - vma->vm_start;
	int ret;

	mmap_assert_write_locked(mm);
	if (!svm_mmap_enabled(mm))
		return 0;
	ret = svm_vma_check_backing(vma, address,
				    nommu_vma_backing(vma, vma->vm_start), length);
	if (ret)
		return ret;
	/* The write lock keeps the prepared address free until publication. */
	ret = svm_pagetable_map_range(mm->svm_pagetable, address,
				      nommu_vma_backing(vma, vma->vm_start), length);
	if (ret)
		return ret;
	if (svm_mmap_bootstrap(mm))
		vm_flags_set(vma, svm_pagetable_bootstrap_flags(mm->svm_pagetable));
	vma->vm_start = address;
	vma->vm_end = address + length;
	return 0;
}

int svm_vma_expand(struct vm_area_struct *vma, unsigned long end)
{
	struct svm_pagetable *pt = vma->vm_mm->svm_pagetable;
	unsigned long base;
	int ret;

	mmap_assert_write_locked(vma->vm_mm);
	if (!pt)
		return 0;
	base = svm_pagetable_base(pt);
	if (vma->vm_start < base || vma->vm_start - base >= SVM_PT_SPAN)
		return 0;
	if (end > svm_pagetable_vma_limit(pt))
		return -ENOMEM;
	ret = svm_vma_check_backing(vma, vma->vm_end,
				    nommu_vma_backing(vma, vma->vm_end),
				    end - vma->vm_end);
	if (ret)
		return ret;
	return svm_pagetable_map_range(pt, vma->vm_end,
				      nommu_vma_backing(vma, vma->vm_end),
				      end - vma->vm_end);
}

static int __svm_vma_reback(struct vm_area_struct *vma, unsigned long backing,
			    unsigned long length)
{
	struct mm_struct *mm = vma->vm_mm;
	unsigned long limit;
	int ret;

	if (!svm_mmap_enabled(mm) || !svm_user_address(mm, vma->vm_start))
		return -EINVAL;
	limit = svm_pagetable_vma_limit(mm->svm_pagetable);
	if (vma->vm_start >= limit || length > limit - vma->vm_start)
		return -ENOMEM;
	ret = svm_vma_check_backing(vma, vma->vm_start, backing, length);
	if (ret)
		return ret;
	return svm_pagetable_replace_range(mm->svm_pagetable, vma->vm_start,
					   backing, vma->vm_end - vma->vm_start, length);
}

int svm_vma_reback(struct vm_area_struct *vma, unsigned long backing,
		   unsigned long length)
{
	mmap_assert_write_locked(vma->vm_mm);
	return __svm_vma_reback(vma, backing, length);
}

int svm_vma_reback_private(struct vm_area_struct *vma, unsigned long backing)
{
	mmap_assert_locked(vma->vm_mm);
	lockdep_assert_held_write(&nommu_region_sem);
	/* Existing entries imply existing leaves: no allocation is needed. */
	return __svm_vma_reback(vma, backing, vma->vm_end - vma->vm_start);
}

void svm_vma_unmap(struct vm_area_struct *vma, unsigned long start,
		   unsigned long end)
{
	struct svm_pagetable *pt = vma->vm_mm->svm_pagetable;
	unsigned long base;

	mmap_assert_write_locked(vma->vm_mm);
	if (!pt)
		return;
	base = svm_pagetable_base(pt);
	if (start < base || start - base >= SVM_PT_SPAN)
		return;
	/* No allocation or failure is possible for an existing VMA range. */
	WARN_ON_ONCE(svm_pagetable_unmap_range(pt, start, end - start));
}
