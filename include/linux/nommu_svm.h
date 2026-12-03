/* svm-runtime.h */
#ifndef SVM_RUNTIME_H
#define SVM_RUNTIME_H

#include <linux/types.h>
#include <linux/errno.h>
#include <linux/maple_tree.h>
#include <linux/refcount.h>
#include <linux/gfp_types.h>
#include <linux/rwsem.h>
#include <uapi/linux/nommu_svm.h>
#include <vdso/limits.h>

#define SVM_PAGE_SIZE 4096UL

struct nommu_svm_space;
struct svm_pte;
struct svm_pagetable;
struct svm_pagetable_range;
struct page;
struct vm_area_struct;
struct vm_region;

enum nommu_svm_map_mode {
	NOMMU_SVM_MAP_AUTO,
	NOMMU_SVM_MAP_HINT,
	NOMMU_SVM_MAP_FIXED,
	NOMMU_SVM_MAP_FIXED_NOREPLACE,
};

struct nommu_svm_mem_ops {
	void *(*zalloc)(size_t size, gfp_t gfp);
	void (*dealloc)(void *ptr);

	struct page *(*page_alloc)(gfp_t gfp);
	void (*page_free)(struct page *pte);

	int (*page_copy)(struct page *dst,
			const struct page *src);
};

struct nommu_svm_host_ops {
	/* Immutable, exclusively guest-owned alias window, or -EOPNOTSUPP. */
	int (*direct_window)(unsigned long *start, unsigned long *end);
	/* Return false when an alias would cover UML-owned host mappings. */
	bool (*alias_range_allowed)(unsigned long address, unsigned long length);
	int (*map_page)(unsigned long address, struct page *page,
			unsigned int prot);
	/* Optional bulk map of consecutive PFNs with identical protections. */
	int (*map_pages)(unsigned long address, struct page *page,
			 unsigned long nr_pages, unsigned int prot);
	void (*unmap_page)(unsigned long address);
	/* Optional bulk equivalent, including restoration of alias guards. */
	void (*unmap_range)(unsigned long address, unsigned long length);
	int (*protect_range)(unsigned long address, unsigned long length,
			unsigned int prot);
};

const struct nommu_svm_host_ops *nommu_svm_arch_host_ops(void);

int nommu_svm_copy_to_user(void __user *address,
			     const void *source,
			     size_t size);

int nommu_svm_copy_from_user(void *destination,
			       const void __user *address,
			       size_t size);

bool nommu_svm_usercopy_requires_translation(unsigned long address);
#if IS_ENABLED(CONFIG_NOMMU_SVM)
int nommu_svm_get_user_pages(unsigned long start, int nr_pages,
			       unsigned int gup_flags, bool pin,
			       struct page **pages);
#else
static inline int nommu_svm_get_user_pages(unsigned long start,
		int nr_pages, unsigned int gup_flags, bool pin,
		struct page **pages)
{
	return -EOPNOTSUPP;
}
#endif

/* mapping API */
int nommu_svm_activate_mm(struct mm_struct *mm);
/* Kernel-only text replacement through private SVM backing, never user VA. */
int nommu_svm_patch_text(struct mm_struct *mm, unsigned long address,
			 const void *expected, const void *replacement, size_t size);
int nommu_svm_recover_alias_fault(struct mm_struct *mm,
				   unsigned long address,
				   unsigned int access);

#ifdef CONFIG_DEBUG_VM_MAPLE_TREE
/*
 * Validate the committed SVM/VMA state.
 *
 * The caller must hold mmap_lock. The SVM space read lock
 * is acquired internally.
 */
void nommu_svm_validate(struct mm_struct *mm);
#else
static inline void nommu_svm_validate(struct mm_struct *mm)
{
}
#endif

#endif
