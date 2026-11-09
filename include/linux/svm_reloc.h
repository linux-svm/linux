/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SVM_RELOC_H
#define _LINUX_SVM_RELOC_H

#include <linux/gfp_types.h>
#include <linux/types.h>

#define SVM_RELOC_MAX_INTERVALS 4096U

struct svm_reloc;

/*
 * Per-mm source-PA history. Callers serialize all access with the owning mm's
 * mmap lock and NOMMU region lock; this object has no internal locking.
 * Ranges are byte based, nonempty, and have representable exclusive ends.
 * No target PA, parent mm or VMA pointers are retained.
 *
 * Each array is bounded by @limit (1..SVM_RELOC_MAX_INTERVALS). Mutations
 * allocate replacement arrays before publishing anything: -ENOMEM, -ENOSPC,
 * or validation failure leaves all old metadata unchanged. To stage alongside
 * PTE/VMA changes, clone, mutate the unpublished clone, then swap ownership.
 */
int svm_reloc_create(unsigned int limit, gfp_t gfp, struct svm_reloc **result);
int svm_reloc_clone(const struct svm_reloc *src, gfp_t gfp,
		    struct svm_reloc **result);
void svm_reloc_destroy(struct svm_reloc *reloc);

/*
 * Inherit by cloning the parent's source->VA bindings unchanged, then adding
 * each immediate parent's PA->same canonical VA. Overlapping active sources
 * must have identical affine semantics (-ENOTUNIQ otherwise). Reserved source
 * bytes without a live binding cannot be reactivated (-ESTALE).
 */
int svm_reloc_add(struct svm_reloc *reloc, unsigned long pa, unsigned long va,
		  unsigned long size, gfp_t gfp);
/* Reserve source bytes permanently, without creating or changing bindings. */
int svm_reloc_reserve(struct svm_reloc *reloc, unsigned long pa,
		      unsigned long size, gfp_t gfp);

/*
 * Resolve the WHOLE span with one affine binding; write @va only on success.
 * -ENOENT: no reserved source overlaps, so native lookup may be considered.
 * -ESTALE: reserved history overlaps but complete live coverage is absent.
 * -ENOTUNIQ: covered rows disagree about the span's affine semantics.
 * The caller must still check current VMA/PTE ownership, permissions and
 * physical contiguity. NULL objects act as empty history for these queries.
 */
int svm_reloc_resolve(const struct svm_reloc *reloc, unsigned long pa,
		      unsigned long size, unsigned long *va);
/* Returns 1 for any overlap, 0 for none, or a negative range-validation error. */
int svm_reloc_reserved_overlap(const struct svm_reloc *reloc, unsigned long pa,
			       unsigned long size);

/* Retire by destination VA before unmapping/reusing it; reservations persist. */
int svm_reloc_retire(struct svm_reloc *reloc, unsigned long va,
		     unsigned long size, gfp_t gfp);
/*
 * Move min(old_size, new_size), retire old truncation and destination bindings
 * atomically. Growth creates no new bindings. Distinct overlapping old/new
 * ranges are invalid. In-place shrink/growth is supported.
 */
int svm_reloc_move(struct svm_reloc *reloc, unsigned long old_va,
		   unsigned long old_size, unsigned long new_va,
		   unsigned long new_size, gfp_t gfp);

#endif /* _LINUX_SVM_RELOC_H */
