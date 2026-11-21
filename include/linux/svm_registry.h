/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SVM_REGISTRY_H
#define _LINUX_SVM_REGISTRY_H

#include <linux/types.h>
#include <uapi/linux/svm_prctl.h>

struct mm_struct;
struct svm_pagetable;
struct svm_registry;
struct seq_file;

/* Already canonical: never pass these addresses through source normalization. */
struct svm_fork_entry {
	unsigned long entry_va;
	unsigned long continuation_va;
	unsigned int kind;
};

#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
/* Caller holds mmap_lock for write and nommu_region_sem for read. */
int svm_module_registry(struct mm_struct *mm, struct pr_svm_module_registry *request);
int svm_got_register(struct mm_struct *mm, unsigned long start, unsigned long end,
		     unsigned int type, const struct pr_svm_got_module_id *identity);
void svm_registry_destroy(struct svm_registry *registry);
void svm_registry_invalidate(struct svm_registry *registry, unsigned long va, size_t size);
bool svm_registry_active(const struct svm_registry *registry);
/* Caller holds mmap write lock; canonical overlap including entries. */
bool svm_registry_overlaps(struct mm_struct *mm, unsigned long va, size_t size);
#ifdef CONFIG_PROC_FS
/* Prints real legacy counters and a coherent current-MM row/union snapshot. */
void svm_registry_stats_show(struct seq_file *seq);
#endif
/* mmap lock and region semaphore held; validates owner/code before returning. */
int svm_registry_fork_entry(struct mm_struct *mm, unsigned long continuation_va,
			    struct svm_fork_entry *entry);
/*
 * Both mmap_locks held for write, without nommu_region_sem. Child mappings
 * must already be final. Cache and validate all declared legacy and PA-slot repairs
 * before writing child bytes. Success returns detached storage in *out;
 * failure returns NULL there. SAVE_STACK inheritance is unsupported.
 */
int svm_registry_clone(struct mm_struct *parent, struct mm_struct *child,
		       struct svm_registry **out);
#else
static inline void svm_registry_destroy(struct svm_registry *registry) {}
static inline void svm_registry_invalidate(struct svm_registry *registry,
					   unsigned long va, size_t size) {}
static inline bool svm_registry_active(const struct svm_registry *registry)
{
	return false;
}
#endif
#endif
