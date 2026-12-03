/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SVM_COW_STATS_H
#define _LINUX_SVM_COW_STATS_H

#include <linux/types.h>

struct vm_area_struct;
struct vm_region;

struct svm_cow_stats {
	u64 regions_now;
	u64 regions_hw;
	u64 bytes_now;
	u64 bytes_hw;
	u64 excluded_live_sp_regions;
};

#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
bool svm_region_cow_enabled(void);
void svm_region_cow_set_enabled(bool enabled);
/* Region ownership operations require nommu_region_sem held for write. */
void svm_cow_region_init(struct vm_region *region);
void svm_cow_mark_region(struct vm_region *region);
void svm_cow_track_vma(struct vm_area_struct *vma);
void svm_cow_untrack_vma(struct vm_area_struct *vma);
/* Called with the region semaphore held for write after publishing the copy. */
void svm_cow_note_live_sp_exclusion(void);
/* With mmap and region locks held: 1 = reuse, 0 = copy, < 0 = reject. */
int svm_region_owned_private(struct vm_area_struct *vma);
/* Snapshot/checkpoint acquire the region semaphore; callers hold no region lock. */
void svm_cow_stats_read(struct svm_cow_stats *stats);
void svm_note_translation_unrepairable(void);
int svm_cow_stats_checkpoint(unsigned long arg2, unsigned long arg3,
			     unsigned long arg4, unsigned long arg5);
#else
static inline bool svm_region_cow_enabled(void) { return false; }
static inline void svm_region_cow_set_enabled(bool enabled) { }
static inline void svm_cow_region_init(struct vm_region *region) { }
static inline void svm_cow_mark_region(struct vm_region *region) { }
static inline void svm_cow_track_vma(struct vm_area_struct *vma) { }
static inline void svm_cow_untrack_vma(struct vm_area_struct *vma) { }
static inline void svm_cow_note_live_sp_exclusion(void) { }
static inline int svm_region_owned_private(struct vm_area_struct *vma)
{
	return 0;
}
#endif

#endif
