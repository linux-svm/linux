/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SVM_ALLOCATOR_H
#define _LINUX_SVM_ALLOCATOR_H

#include <linux/gfp_types.h>
#include <linux/types.h>

struct mm_struct;
struct vm_area_struct;
struct svm_allocator;
struct svm_history;

#define SVM_ALLOCATOR_DEFAULT_QUARANTINE_PAGES 4096U
#define SVM_ALLOCATOR_DEFAULT_QUARANTINE_ALLOCS 256U
#define SVM_ALLOCATOR_MAX_QUARANTINE_PAGES 4096U
#define SVM_ALLOCATOR_MAX_QUARANTINE_ALLOCS 256U

struct svm_allocator_limits {
	unsigned int history_intervals;
	unsigned int quarantine_pages;
	unsigned int quarantine_allocations;
};

extern const struct svm_allocator_limits svm_allocator_default_limits;

enum svm_allocation_kind {
	SVM_ALLOCATION_EXACT,
	SVM_ALLOCATION_ORDER,
};

/*
 * Allocation providers return NULL on failure and page-aligned, directly
 * addressable storage otherwise. @length is the complete retained allocation,
 * including order rounding. The provider and context must outlive the allocator
 * and accepted allocations. Accepted allocations remain owned by the caller;
 * only rejected candidates are released by svm_allocator_destroy().
 */
struct svm_allocator_ops {
	void *(*allocate)(void *context, size_t length, gfp_t gfp,
			  enum svm_allocation_kind kind);
	void (*release)(void *context, void *address, size_t length,
			enum svm_allocation_kind kind);
};

int svm_allocator_create(const struct svm_allocator_limits *limits,
			 struct svm_allocator **out);
int svm_allocator_create_with_ops(const struct svm_allocator_limits *limits,
				  const struct svm_allocator_ops *ops,
				  void *context, struct svm_allocator **out);
/* Requires all allocation/query users to have stopped. */
void svm_allocator_destroy(struct svm_allocator *allocator);
/* Serialize PA-changing rebacks by callers already holding this MM's mmap_lock. */
int svm_allocator_reback_lock(struct svm_allocator *allocator, bool nowait);
void svm_allocator_reback_unlock(struct svm_allocator *allocator);
bool svm_allocator_history_matches(struct svm_allocator *allocator,
				   const struct svm_history *view);
#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
/* Call with the reback lock and mmap_lock, without nommu_region_sem. */
int svm_allocator_prepare_reback(struct vm_area_struct *vma,
				 struct svm_history **view, struct svm_history **draft);
#endif

/*
 * A get returns a referenced immutable view, safe across a concurrent replace.
 * Clone/mutate only unpublished drafts, outside the NOMMU region semaphore and
 * allocator spinlock. mmap writers or the source-reback mutex serialize logical
 * transactions; the latter also permits same-MM mmap-read backing writers.
 * Replace seals and consumes the draft on success; failure retains ownership.
 * No parent mm, VMA, region, or target-PA pointers are stored in history.
 */
struct svm_history *svm_allocator_history_get(struct svm_allocator *allocator);
void svm_history_put(struct svm_history *history);
int svm_history_clone(const struct svm_history *source, gfp_t gfp,
		      struct svm_history **out);
int svm_history_add(struct svm_history *draft, unsigned long pa,
		    unsigned long va, unsigned long size, gfp_t gfp);
int svm_history_reserve(struct svm_history *draft, unsigned long pa,
			unsigned long size, gfp_t gfp);
int svm_history_retire(struct svm_history *draft, unsigned long va,
		       unsigned long size, gfp_t gfp);
int svm_history_move(struct svm_history *draft, unsigned long old_va,
		     unsigned long old_size, unsigned long new_va,
		     unsigned long new_size, gfp_t gfp);
int svm_allocator_history_replace(struct svm_allocator *allocator,
				  struct svm_history *draft);
int svm_history_resolve(const struct svm_history *history, unsigned long pa,
			unsigned long size, unsigned long *va);
int svm_history_reserved_overlap(const struct svm_history *history,
				 unsigned long pa, unsigned long size);
int svm_allocator_resolve(struct svm_allocator *allocator, unsigned long pa,
			  unsigned long size, unsigned long *va);
int svm_allocator_reserved_overlap(struct svm_allocator *allocator,
				   unsigned long pa, unsigned long size);

struct svm_source_span {
	unsigned long start;
	unsigned long size;
};

/*
 * Parent mmap write lock held, region semaphore not held. Snapshot inherited
 * history and immediate-parent backing before any child user-visible allocation.
 * All numeric VMA/retained-region bounds are captured and checked against PTEs
 * in one region-semaphore read section, using an array allocated beforehand.
 * Immediate-parent alias validation includes DONTCOPY VMAs. Install live
 * bindings before retiring exclusions and reserving complete retained regions;
 * otherwise a region's padding could shadow another VMA's valid source bytes.
 * Callers revalidate backing when later copying or publishing child mappings.
 * Extra architecture-owned source spans are permanently reserved without live
 * data bindings. Non-opted-in backends succeed with *@out == NULL.
 */
int svm_allocator_snapshot(struct mm_struct *parent,
			   const struct svm_source_span *extra, unsigned int nr_extra,
			   struct svm_allocator **out);

/*
 * Return storage or ERR_PTR. NULL allocator preserves native allocation policy.
 * Retained collisions remain owned until allocator destruction, bounded by both
 * limits. A collision that cannot be retained is freed and fails without retry;
 * a full quarantine still permits noncolliding allocations. No allocator lock
 * is held across provider allocation, release, or reclaim.
 */
void *svm_allocator_alloc_exact(struct svm_allocator *allocator,
				size_t length, gfp_t gfp);
void *svm_allocator_alloc_order(struct svm_allocator *allocator,
				unsigned int order, gfp_t gfp);

#endif /* _LINUX_SVM_ALLOCATOR_H */
