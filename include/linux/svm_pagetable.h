/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SVM_PAGETABLE_H
#define _LINUX_SVM_PAGETABLE_H

#include <linux/types.h>
#include <uapi/linux/svm_page_table.h>

struct svm_pagetable;
struct svm_registry;
struct svm_pins;
struct svm_shares;
struct svm_allocator;
struct mm_struct;

/*
 * Each allocated page has a kernel address and an address at which the
 * instrumented task can read it. The architecture owns the mapping and must
 * make all allocated pages readable whenever the owning mm runs in user mode.
 */
struct svm_pagetable_ops {
	void *(*allocate)(void *context, unsigned long *user_addr);
	void (*release)(void *context, void *page, unsigned long user_addr);
	/* Optional pure translation to a user alias; kernel lookups keep backing. */
	unsigned long (*user_target)(void *context, unsigned long va,
				     unsigned long backing);
	/* Arch VMA flags preserving native identity for pre-TLS data aliases. */
	unsigned long bootstrap_flags;
	/* Backend supplies private write-fault recovery before enabling this. */
	bool private_cow;
	/* Backend opts into exact-region SHARE05, without ARM readiness. */
	bool share_regions;
	bool relro_regions;
	/* Register, TLS and native bootstrap pointers are repaired by this arch. */
	bool fork;
	/* Backend can clone active registry and pin metadata before child publication. */
	bool fork_with_metadata;
	/* Opt in only when native physical numbers require inherited history. */
	bool source_history;
	/* Pure layout check: bytes already owned/checked, va already canonical. */
	int (*validate_fork_entry)(unsigned int kind, unsigned long va,
				   const void *bytes, size_t size,
				   unsigned long *continuation);
	/* Prepare child storage before common VMA duplication; no root publication. */
	int (*prepare_fork)(struct mm_struct *child, struct mm_struct *parent,
			    struct svm_allocator *allocator);
	/* User-visible leaf targets are directly addressable physical RAM. */
	bool physical_pins;
	/* Publish the odd/even 64-bit mapping sequence to an optional header. */
	void (*publish_sequence)(void *context, u64 sequence);
};

/*
 * Map, unmap and growing replace require the owning mm's exclusive mapping
 * lock. A same-size private backing replacement may instead hold mmap_lock
 * for read and nommu_region_sem for write, excluding other backing writers.
 * Kernel backing readers must hold the region semaphore until copying or
 * pinning, or use the architecture's nonpreemptible publication discipline.
 * The root and every L2 page stay allocated until destroy, which requires all
 * task readers to have stopped. Runtime readers acquire-load L1 before L2.
 */

int svm_pagetable_create(const struct svm_pagetable_ops *ops, void *context,
			 unsigned long va_base, struct svm_pagetable **out);
void svm_pagetable_destroy(struct svm_pagetable *pt);
struct svm_allocator *svm_pagetable_allocator(const struct svm_pagetable *pt);
bool svm_pagetable_source_history_enabled(const struct svm_pagetable *pt);
int svm_pagetable_validate_fork_entry(const struct svm_pagetable *pt,
				      unsigned int kind, unsigned long va,
				     const void *bytes, size_t size,
				     unsigned long *continuation);
/* Success transfers ownership; a failed installation retains caller ownership. */
int svm_pagetable_install_allocator(struct svm_pagetable *pt,
				    struct svm_allocator *allocator);
int svm_pagetable_resolve_source(const struct svm_pagetable *pt,
				 unsigned long source, unsigned long size,
				 unsigned long *va);
struct svm_registry *svm_pagetable_registry(const struct svm_pagetable *pt);
void svm_pagetable_set_registry(struct svm_pagetable *pt, struct svm_registry *registry);
struct svm_pins *svm_pagetable_pins(const struct svm_pagetable *pt);
void svm_pagetable_set_pins(struct svm_pagetable *pt, struct svm_pins *pins);
bool svm_pagetable_pin_enabled(const struct svm_pagetable *pt);
struct svm_shares *svm_pagetable_shares(const struct svm_pagetable *pt);
void svm_pagetable_set_shares(struct svm_pagetable *pt, struct svm_shares *shares);
bool svm_pagetable_share_enabled(const struct svm_pagetable *pt);
struct svm_relros;
struct svm_relros *svm_pagetable_relros(const struct svm_pagetable *pt);
void svm_pagetable_set_relros(struct svm_pagetable *pt, struct svm_relros *rows);
bool svm_pagetable_relro_enabled(const struct svm_pagetable *pt);
unsigned long svm_pagetable_user_root(const struct svm_pagetable *pt);
unsigned long svm_pagetable_base(const struct svm_pagetable *pt);
unsigned long svm_pagetable_generation(const struct svm_pagetable *pt);
/* Caller also holds mapping/backing locks; IRQ protection avoids torn UP reads. */
u64 svm_pagetable_sequence(const struct svm_pagetable *pt);
unsigned long svm_pagetable_bootstrap_flags(const struct svm_pagetable *pt);
bool svm_pagetable_fork_enabled(const struct svm_pagetable *pt);
int svm_pagetable_prepare_fork(const struct svm_pagetable *parent_pt,
			       struct mm_struct *child, struct mm_struct *parent,
			       struct svm_allocator *allocator);
bool svm_pagetable_cow_enabled(const struct svm_pagetable *pt);
bool svm_pagetable_cow(const struct svm_pagetable *pt, unsigned long va);
int svm_pagetable_set_cow(struct svm_pagetable *pt, unsigned long va,
			  size_t length, bool cow);
int svm_pagetable_user_lookup(const struct svm_pagetable *pt, unsigned long va,
			      unsigned long *target);
/* Caller holds the owning mm's write lock while changing VMA permissions. */
void svm_pagetable_changed(struct svm_pagetable *pt);
/* Exclusive, page-aligned VMA end; reserve the last page on address overflow. */
unsigned long svm_pagetable_vma_limit(const struct svm_pagetable *pt);
int svm_pagetable_map(struct svm_pagetable *pt, unsigned long va,
		      unsigned long target);
int svm_pagetable_unmap(struct svm_pagetable *pt, unsigned long va);
int svm_pagetable_map_range(struct svm_pagetable *pt, unsigned long va,
			    unsigned long target, size_t length);
int svm_pagetable_prepare_map_range(struct svm_pagetable *pt,
				    unsigned long va, unsigned long target,
				    size_t length);
int svm_pagetable_unmap_range(struct svm_pagetable *pt, unsigned long va,
			      size_t length);
/* Replace old pages and grow into an empty tail; failure keeps old targets. */
int svm_pagetable_replace_range(struct svm_pagetable *pt, unsigned long va,
				unsigned long target, size_t old_length,
				size_t length);
/* Existing-leaf same-size replacement: stage may fail, commit never allocates. */
int svm_pagetable_prepare_private(struct svm_pagetable *pt, unsigned long va,
				  unsigned long target, size_t length);
void svm_pagetable_commit_private(struct svm_pagetable *pt, unsigned long va,
				  unsigned long target, size_t length);
int svm_pagetable_lookup(const struct svm_pagetable *pt, unsigned long va,
			 unsigned long *target);
int svm_pagetable_reverse_lookup(const struct svm_pagetable *pt,
				 unsigned long target, size_t size,
				 unsigned long *va);

int svm_pagetable_user_reverse_lookup(const struct svm_pagetable *pt,
				      unsigned long target, size_t size, unsigned long *va);

#endif /* _LINUX_SVM_PAGETABLE_H */
