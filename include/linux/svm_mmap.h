/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SVM_MMAP_H
#define _LINUX_SVM_MMAP_H

#include <linux/errno.h>
#include <linux/types.h>

struct mm_struct;
struct vm_area_struct;
struct svm_history;
struct vm_region;

/* Unpublished fork planning state; published regions belong to child VMAs. */
struct svm_fork_piece {
	struct vm_area_struct *vma;
	unsigned long source;
	u64 origin;
	bool copied;
};

struct svm_fork_group {
	u64 origin;
	unsigned long source, length;
	pgoff_t pgoff;
	unsigned int first, count;
	bool copied;
	struct vm_region *region;
};

struct svm_fork_plan {
	struct svm_fork_piece *pieces;
	struct svm_fork_group *groups;
	unsigned int count;
};

#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
/* Ensure exclusive private backing; caller holds mmap_lock, read or write. */
int nommu_svm_prepare_write(struct vm_area_struct *vma, bool nowait);
bool svm_mmap_enabled(struct mm_struct *mm);
bool svm_fork_enabled(struct mm_struct *mm);
int svm_fork_prepare_mm(struct mm_struct *child, struct mm_struct *parent,
			struct svm_fork_plan **plan);
void svm_fork_plan_destroy(struct svm_fork_plan *plan);
int svm_fork_clone_metadata(struct mm_struct *child, struct mm_struct *parent);
/* mmap_lock and nommu_region_sem held through use of the resolved backing. */
/* Already canonical: do not classify or normalize these coordinates again. */
int svm_resolve_canonical_span(struct mm_struct *mm, unsigned long va,
			       unsigned long size, unsigned long permissions,
				bool require_private, unsigned long *current_pa);
int svm_resolve_source_span(struct mm_struct *mm, unsigned long source,
			    unsigned long size, unsigned long permissions,
			    bool require_private, unsigned long *va,
			    unsigned long *current_pa);

/* Explicit known-current physical inverse; never consult inherited history. */
int svm_resolve_current_backing_span(struct mm_struct *mm, unsigned long physical,
				     unsigned long size, unsigned long *va);

int svm_vma_fork_map(struct vm_area_struct *vma);
/* History-only normalization; no historical match preserves the original value. */
int svm_normalize_source(struct mm_struct *mm, unsigned long source,
			 unsigned long length, unsigned long *canonical);
/* Prepare before a fallible VMA transaction; commit only after tree success. */
int svm_history_prepare_retire(struct mm_struct *mm, unsigned long start,
			       unsigned long end, struct svm_history **draft);
int svm_history_prepare_move(struct mm_struct *mm, unsigned long old_va,
			     unsigned long old_size, unsigned long new_va,
			     unsigned long new_size, struct svm_history **draft);
void svm_history_commit(struct mm_struct *mm, struct svm_history *draft);
void svm_history_abort(struct svm_history *draft);

bool svm_vma_cow_shareable(struct vm_area_struct *vma);
/* Same eligibility, with MM write and region read/write locks already held. */
bool svm_vma_cow_revalidate(struct vm_area_struct *vma);
/* Narrow inherited private-COW source adoption, both MM write locks held. */
int svm_vma_fork_cow_map(struct vm_area_struct *child, struct vm_area_struct *parent);
#ifdef CONFIG_ARM_SVM_TABLE_KUNIT_TEST
u64 nommu_svm_test_next_origin(u64 last);
/* Exercise real single-VMA duplication. */
int nommu_svm_test_dup_vma(struct mm_struct *child, struct vm_area_struct *parent,
			   struct svm_fork_plan *plan);
#endif
bool svm_vma_cow(struct vm_area_struct *vma, unsigned long address);
int svm_vma_set_cow(struct vm_area_struct *vma, bool cow);
bool svm_mmap_bootstrap(struct mm_struct *mm);
unsigned long svm_mmap_result(struct mm_struct *mm, unsigned long address);
bool svm_user_address(struct mm_struct *mm, unsigned long address);
unsigned long svm_mmap_limit(struct mm_struct *mm);
/* Reserve a VA choice before taking the NOMMU backing-region lock. */
unsigned long svm_mmap_prepare(struct mm_struct *mm, unsigned long address,
			       unsigned long length, unsigned long flags);
/* Called with mmap_lock held for write, before publishing the new VMA. */
int svm_vma_prepare_map(struct vm_area_struct *vma, unsigned long address);
int svm_vma_map(struct vm_area_struct *vma, unsigned long address);
int svm_vma_expand(struct vm_area_struct *vma, unsigned long end);
int svm_vma_reback(struct vm_area_struct *vma, unsigned long backing,
		   unsigned long length);
/* Same-size copy under mmap_lock and the exclusive NOMMU region semaphore. */
int svm_vma_reback_private(struct vm_area_struct *vma, unsigned long backing);
void svm_vma_unmap(struct vm_area_struct *vma, unsigned long start,
		   unsigned long end);
#else
static inline int svm_resolve_canonical_span(struct mm_struct *mm, unsigned long va,
					     unsigned long size, unsigned long permissions,
					    bool require_private, unsigned long *current_pa)
{
	return -EOPNOTSUPP;
}

static inline int svm_resolve_current_backing_span(struct mm_struct *mm,
						   unsigned long physical,
						   unsigned long size, unsigned long *va)
{
	return -EOPNOTSUPP;
}

static inline int svm_resolve_source_span(struct mm_struct *mm, unsigned long source,
					  unsigned long size, unsigned long permissions,
					  bool require_private, unsigned long *va,
					  unsigned long *current_pa)
{
	return -EOPNOTSUPP;
}

static inline int svm_normalize_source(struct mm_struct *mm, unsigned long source,
				       unsigned long length, unsigned long *canonical)
{
	*canonical = source;
	return 0;
}

static inline int svm_history_prepare_retire(struct mm_struct *mm,
					     unsigned long start, unsigned long end,
					     struct svm_history **draft)
{
	*draft = NULL;
	return 0;
}

static inline int svm_history_prepare_move(struct mm_struct *mm,
					   unsigned long old_va, unsigned long old_size,
					   unsigned long new_va, unsigned long new_size,
					   struct svm_history **draft)
{
	*draft = NULL;
	return 0;
}

static inline void svm_history_commit(struct mm_struct *mm, struct svm_history *draft)
{
}

static inline void svm_history_abort(struct svm_history *draft)
{
}

static inline int nommu_svm_prepare_write(struct vm_area_struct *vma, bool nowait)
{
	return 0;
}

static inline bool svm_fork_enabled(struct mm_struct *mm)
{
	return false;
}

static inline int svm_fork_prepare_mm(struct mm_struct *child, struct mm_struct *parent,
				      struct svm_fork_plan **plan)
{
	return 0;
}

static inline int svm_vma_fork_map(struct vm_area_struct *vma)
{
	return 0;
}

static inline void svm_fork_plan_destroy(struct svm_fork_plan *plan) { }

static inline int svm_fork_clone_metadata(struct mm_struct *child,
					  struct mm_struct *parent)
{
	return 0;
}

static inline bool svm_vma_cow_shareable(struct vm_area_struct *vma)
{
	return false;
}

static inline bool svm_vma_cow_revalidate(struct vm_area_struct *vma)
{
	return false;
}

static inline int svm_vma_fork_cow_map(struct vm_area_struct *child,
				       struct vm_area_struct *parent)
{
	return -EOPNOTSUPP;
}

static inline bool svm_vma_cow(struct vm_area_struct *vma, unsigned long address)
{
	return false;
}

static inline int svm_vma_set_cow(struct vm_area_struct *vma, bool cow)
{
	return 0;
}

static inline bool svm_mmap_enabled(struct mm_struct *mm)
{
	return false;
}

static inline bool svm_mmap_bootstrap(struct mm_struct *mm)
{
	return false;
}

static inline unsigned long svm_mmap_result(struct mm_struct *mm, unsigned long address)
{
	return address;
}

static inline bool svm_user_address(struct mm_struct *mm, unsigned long address)
{
	return false;
}

static inline unsigned long svm_mmap_limit(struct mm_struct *mm)
{
	return 0;
}

static inline unsigned long svm_mmap_prepare(struct mm_struct *mm,
					     unsigned long address, unsigned long length,
					     unsigned long flags)
{
	return 0;
}

static inline int svm_vma_map(struct vm_area_struct *vma, unsigned long address)
{
	return 0;
}

static inline int svm_vma_prepare_map(struct vm_area_struct *vma,
				      unsigned long address)
{
	return 0;
}

static inline int svm_vma_expand(struct vm_area_struct *vma, unsigned long end)
{
	return 0;
}

static inline int svm_vma_reback(struct vm_area_struct *vma,
				 unsigned long backing, unsigned long length)
{
	return 0;
}

static inline int svm_vma_reback_private(struct vm_area_struct *vma,
					 unsigned long backing)
{
	return 0;
}

static inline void svm_vma_unmap(struct vm_area_struct *vma, unsigned long start,
				 unsigned long end)
{
}
#endif

#endif /* _LINUX_SVM_MMAP_H */
