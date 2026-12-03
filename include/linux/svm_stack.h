/* SPDX-License-Identifier: GPL-2.0 */
/*
 * SVM stack blocks (mm/svm/svm-stack.c).
 *
 * A stack is the one kind of user memory that is used through its physical
 * address: the CPU pushes exception frames through the stack pointer, and
 * compiled code addresses its frame by it.  The mm still manages it by
 * virtual address, as an ordinary VMA at a VA that never changes; what is
 * special is the backing: one physically contiguous block per VMA.
 *
 *	mmap(MAP_STACK_SEGMENT)
 *			  creates a block (exec's stack and every stack
 *			  segment a split-stack program adds). A private
 *			  anonymous MAP_STACK mapping also gets a block.
 *	fork		  the child's VMA stays at the same VA and gets a new
 *			  block, copied whole; nothing else moves a stack
 *	munmap		  frees the block; a stack VMA is not split or moved
 *
 * The per-mm list of blocks answers, by subtraction, what the rest of SVM
 * asks about stacks: PA -> VA for a stack pointer the kernel is handed, and
 * "this PA belonged to my parent's stack, where is that byte now" for the
 * registers and saved frame pointers a fork has to rebase.
 */
#ifndef _LINUX_SVM_STACK_H
#define _LINUX_SVM_STACK_H

#include <linux/types.h>

struct mm_struct;
struct vm_area_struct;

#if defined(CONFIG_SVM) && defined(CONFIG_MMU)
/* mmap(MAP_STACK_SEGMENT): give @vma its block.  Called while the VMA is created. */
int svm_stack_setup(struct vm_area_struct *vma);

/* The user VA of physical address @pa if a stack block of @mm holds it, else 0. */
unsigned long svm_stack_pa_to_va(struct mm_struct *mm, unsigned long pa);

/* The physical address behind user address @va if it lies in a stack block, else 0. */
unsigned long svm_stack_va_to_pa(struct mm_struct *mm, unsigned long va);

/* As svm_stack_va_to_pa(), but only if all of [@va, @va + @len) lies in that one block. */
unsigned long svm_stack_range_va_to_pa(struct mm_struct *mm, unsigned long va,
				       unsigned long len);

/*
 * The kernel address of [@va, @va + @len) if all of it lies in one stack
 * block of @mm, else NULL: for the kernel writing a block it has not
 * mapped into user space yet, without going through the PA.
 */
int svm_stack_allow_relro(struct mm_struct *mm, unsigned long va);
void *svm_stack_range_kaddr(struct mm_struct *mm, unsigned long va,
			    unsigned long len);

/*
 * The stack block of @mm that holds physical address @pa: its PA, length
 * and user VA.  Lockless, for the MPU fault handler (UP).
 */
bool svm_stack_block_of(struct mm_struct *mm, unsigned long pa,
			unsigned long *base, unsigned long *len, unsigned long *va);

/*
 * @old_pa was a stack address in the parent of @mm at the fork that created
 * @mm.  Stores what must be added to it to address the same byte in @mm.
 * Lockless, like svm_stack_block_of().
 */
bool svm_stack_fork_delta(struct mm_struct *mm, unsigned long old_pa, long *delta);

void svm_stack_mm_init(struct mm_struct *mm);

/* fork: give the child's stack blocks their PTEs (end of dup_mmap()). */
int svm_stack_dup_mmap(struct mm_struct *mm);

/*
 * do_mmap(MAP_STACK_SEGMENT) made the block at @start, mmap_lock held for
 * write: give it all its PTEs and their protection (ARCH_SVM_STACK_PREFAULT),
 * or unmap it and return -ENOMEM.
 */
int svm_stack_mmap_prefault(struct mm_struct *mm, unsigned long start,
			    struct list_head *uf);
#else
static inline int svm_stack_setup(struct vm_area_struct *vma)
{
	return -EINVAL;
}

static inline int svm_stack_dup_mmap(struct mm_struct *mm)
{
	return 0;
}
#endif

#endif /* _LINUX_SVM_STACK_H */
