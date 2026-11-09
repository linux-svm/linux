/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __ASM_ARM_SVM_TABLE_H
#define __ASM_ARM_SVM_TABLE_H

struct arm_svm_table;
struct mm_struct;
struct svm_pagetable;
struct svm_allocator;
struct pt_regs;

#define VM_ARM_SVM_NATIVE_ALIAS VM_SVM_NATIVE_ALIAS

#define ARM_SVM_VA_BASE 0xc0000000UL
/* Prefix and L1 occupy two pages of a 512 KiB per-mm arena. */
#define ARM_SVM_EXEC_LEAVES 126

/*
 * A prefix page precedes the L1 page, followed by page-sized L2 slots.
 * The caller must install user-read-only MPU coverage before publishing
 * the root, and revoke that coverage and stop readers before destruction.
 * mm preparation attaches storage and initializes the runtime header.
 * Virtual mmap results still require validated root/TLS registration.
 */
int arm_svm_table_create(unsigned int max_leaves, struct arm_svm_table **out);
#ifdef CONFIG_ARM_SVM_TABLE_KUNIT_TEST
int arm_svm_test_table_create_cow(unsigned int max_leaves, struct arm_svm_table **out);
/* Installs caller-owned allocator only on success; accepted storage is native. */
int arm_svm_test_table_create_cow_allocator(unsigned int max_leaves,
					    struct svm_allocator *allocator,
					   struct arm_svm_table **out);
#endif
void arm_svm_table_destroy(struct arm_svm_table *table);
struct svm_pagetable *arm_svm_pagetable(struct arm_svm_table *table);
void arm_svm_table_bounds(const struct arm_svm_table *table,
			 unsigned long *start, unsigned long *size);
/* Expose only the final 32-byte prefix header alongside read-only L1/L2. */
void arm_svm_table_user_bounds(const struct arm_svm_table *table,
			       unsigned long *start, unsigned long *size);

/*
 * Prepare is serialized by mmap_write_lock and never resizes an existing
 * arena. Readers retain an mm reference; destruction follows the mm lifetime.
 */
int arm_svm_mm_prepare(struct mm_struct *mm, unsigned int max_leaves);
/* Both mmap write locks held; child stays detached from userspace execution. */
int arm_svm_mm_prepare_fork(struct mm_struct *child, struct mm_struct *parent,
			    struct svm_allocator *allocator);
int arm_svm_prepare_exec(struct mm_struct *mm);
struct svm_pagetable *arm_svm_mm_pagetable(struct mm_struct *mm);

/* mmap_lock and nommu_region_sem protect backing during a locked copy. */
bool arm_svm_validate_user_locked(struct mm_struct *mm, unsigned long user,
				  unsigned long length, bool write);
unsigned long arm_svm_copy_user_locked(struct mm_struct *mm, void *kernel,
				       unsigned long user, unsigned long length,
				       bool to_user, bool clear);
unsigned long arm_svm_copy_user_nofault(void *kernel, unsigned long user,
					unsigned long length, bool to_user,
					bool clear);
unsigned long arm_svm_copy_user(void *kernel, unsigned long user,
				unsigned long length, bool to_user, bool clear);

/* Current native write-COW access; preserves captured canonical identity. */
int arm_svm_emulate_cow(struct mm_struct *mm, struct pt_regs *regs, unsigned long fault,
			bool *claimed);
int arm_svm_emulate_user(struct mm_struct *mm, struct pt_regs *regs, unsigned long fault);
/* Resolve an actual instruction-fetch target before rebuilding its user bank. */
int arm_svm_repair_exec(struct mm_struct *mm, struct pt_regs *regs);

#endif /* __ASM_ARM_SVM_TABLE_H */
