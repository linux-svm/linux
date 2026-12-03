// SPDX-License-Identifier: GPL-2.0-only
/*
 * User-readable 10/10/12 translations, separate from the kernel page tables.
 * Cache only full-page results checked by the existing resolver, including
 * physical stack inputs. Every PTE change revokes all cached results before
 * the MPU permissions change. Retain the pages until mm teardown: a signal
 * can interrupt a user walk while it holds a pointer to a leaf.
 */
#include <linux/gfp.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/overflow.h>
#include <linux/sched.h>
#include <linux/sched/task_stack.h>
#include <linux/svm.h>
#include <linux/svm_fault.h>

#include <asm/svm-user-walk.h>
#include <uapi/asm/svm_fault.h>

#include "pmsa-v8.h"

#define SVM_WALK_ENTRIES (PAGE_SIZE / sizeof(u32))

unsigned long arm_svm_user_walk_root(struct mm_struct *mm)
{
	u32 *root = READ_ONCE(mm->context.svm_walk_root);
	unsigned long page;

	if (root)
		return (unsigned long)root;
	page = get_zeroed_page(GFP_KERNEL_ACCOUNT);
	if (!page)
		return __ARM_SVM_WALK_KERNEL;

	spin_lock(&mm->page_table_lock);
	root = mm->context.svm_walk_root;
	if (!root && pmsav8_user_add(mm, page, PAGE_SIZE, VM_READ)) {
		root = (u32 *)page;
		WRITE_ONCE(mm->context.svm_walk_root, root);
		page = 0;
	}
	spin_unlock(&mm->page_table_lock);
	if (page)
		free_page(page);
	return root ? (unsigned long)root : __ARM_SVM_WALK_KERNEL;
}

void arm_svm_user_walk_destroy(struct mm_struct *mm)
{
	u32 *root = mm->context.svm_walk_root;
	unsigned int i;

	if (!root)
		return;
	for (i = 0; i < SVM_WALK_ENTRIES; i++)
		if (root[i])
			free_page(root[i] & PAGE_MASK);
	free_page((unsigned long)root);
	mm->context.svm_walk_root = NULL;
}

void arm_svm_user_walk_invalidate(struct mm_struct *mm)
{
	u32 *root = mm->context.svm_walk_root;
	unsigned int i;

	mm->context.svm_walk_generation++;
	if (!root)
		return;
	for (i = 0; i < SVM_WALK_ENTRIES; i++)
		if (root[i])
			memset((void *)(root[i] & PAGE_MASK), 0, PAGE_SIZE);
}

/* mremap can move a whole PMD without calling set_ptes(). */
void arm_svm_user_walk_flush_mm(struct mm_struct *mm)
{
	/* PMSAv8 is UP; callers may already hold the PTE lock. */
	preempt_disable();
	arm_svm_user_walk_invalidate(mm);
	preempt_enable();
}

void arm_svm_user_walk_flush_vma(struct vm_area_struct *vma)
{
	arm_svm_user_walk_flush_mm(vma->vm_mm);
}

static u32 *arm_svm_user_walk_leaf(struct mm_struct *mm, unsigned long addr)
{
	u32 *root = mm->context.svm_walk_root;
	unsigned int index = addr >> PGDIR_SHIFT;
	unsigned long page;
	u32 entry;

	entry = READ_ONCE(root[index]);
	if (entry)
		return (u32 *)(entry & PAGE_MASK);
	page = get_zeroed_page(GFP_KERNEL_ACCOUNT);
	if (!page)
		return NULL;
	spin_lock(&mm->page_table_lock);
	entry = root[index];
	if (!entry && pmsav8_user_add(mm, page, PAGE_SIZE, VM_READ)) {
		entry = page | 1;
		/* Publish only after the zeroed leaf has read-only MPU coverage. */
		smp_store_release(&root[index], entry);
		page = 0;
	}
	spin_unlock(&mm->page_table_lock);
	if (page)
		free_page(page);
	return entry ? (u32 *)(entry & PAGE_MASK) : NULL;
}

/* Allocation pressure must retain the checked per-access resolver. */
static int arm_svm_user_walk_fallback(void)
{
	struct mm_struct *mm = current->mm;
	unsigned long tp = current_thread_info()->tp_value[0], slot, va;
	void *p;
	int err = -EFAULT;

	if (!IS_ALIGNED(tp, sizeof(u32)) ||
	    check_add_overflow(tp, sizeof(u32), &slot))
		return -EFAULT;
	va = svm_user_pa_to_va(mm, tp);
	if (!va || check_add_overflow(va, sizeof(u32), &va))
		return -EFAULT;
	/* TP is a PA: do not interpret a numerically equal VA as the TCB. */
	preempt_disable();
	p = svm_user_walk(mm, va, true);
	if (p && virt_to_phys(p) == slot) {
		WRITE_ONCE(*(u32 *)p, __ARM_SVM_WALK_KERNEL);
		err = 0;
	}
	preempt_enable();
	return err;
}

int arm_svm_user_walk_fault(unsigned long addr, bool write, int *signo)
{
	struct mm_struct *mm = current->mm;
	unsigned long base = addr & PAGE_MASK, first, last, generation;
	unsigned long read_first, read_last;
	u32 *leaf, pte;
	int err;

	if (!mm)
		return -EFAULT;
	if (!mm->context.svm_walk_root) {
		unsigned long pa;

		return svm_user_resolve(addr, write, &pa, signo);
	}
	generation = READ_ONCE(mm->context.svm_walk_generation);
	err = svm_user_resolve(base, write, &first, signo);
	if (err)
		return err;
	err = svm_user_resolve(base + PAGE_SIZE - 1, write, &last, signo);
	if (err)
		return err;
	if (!IS_ALIGNED(first, PAGE_SIZE) || last - first != PAGE_SIZE - 1)
		return -EFAULT;
	if (write) {
		err = svm_user_resolve(base, false, &read_first, signo);
		if (err)
			return err;
		err = svm_user_resolve(base + PAGE_SIZE - 1, false, &read_last, signo);
		if (err)
			return err;
		/* One entry cannot represent different read and write targets. */
		if (read_first != first || read_last != last)
			return arm_svm_user_walk_fallback();
	}
	/* Invalid requests must not allocate user-visible metadata. */
	leaf = arm_svm_user_walk_leaf(mm, addr);
	if (!leaf)
		return arm_svm_user_walk_fallback();

	/* A fault above may have changed a PTE; retry against the new state. */
	spin_lock(&mm->page_table_lock);
	if (generation != mm->context.svm_walk_generation) {
		err = -EAGAIN;
	} else {
		pte = first | L_PTE_PRESENT | L_PTE_YOUNG | L_PTE_USER;
		pte |= write ? L_PTE_DIRTY : L_PTE_RDONLY;
		WRITE_ONCE(leaf[pte_index(addr)], pte);
	}
	spin_unlock(&mm->page_table_lock);
	return err;
}

/* A private child must never retain the parent's user-table root in its TCB. */
int arm_svm_user_walk_fork(struct task_struct *task)
{
	struct mm_struct *mm = task->mm;
	unsigned long tp = task_thread_info(task)->tp_value[0];
	unsigned long va, root;
	struct vm_area_struct *vma;
	vm_fault_t fault;
	void *slot, *tcb, *end;
	int err = -EFAULT;

	va = svm_user_pa_to_va(current->mm, tp);
	if (!va || !IS_ALIGNED(va, sizeof(u32)))
		return -EFAULT;
	root = arm_svm_user_walk_root(mm);
	mmap_read_lock(mm);
	vma = vma_lookup(mm, va);
	/* Private SVM stacks use VM_SHARED to suppress ordinary PTE CoW. */
	if (!vma || !(vma->vm_flags & VM_WRITE) ||
	    ((vma->vm_flags & VM_SHARED) &&
	     !(vma->vm_flags & VM_SVM_STACK)) ||
	    va + SVM_ARM_TCB_SIZE_ERA2 < va ||
	    va + SVM_ARM_TCB_SIZE_ERA2 > vma->vm_end)
		goto out;
	fault = handle_mm_fault(vma, va + sizeof(u32), FAULT_FLAG_WRITE |
				FAULT_FLAG_REMOTE, NULL);
	if (fault & VM_FAULT_ERROR) {
		err = fault & VM_FAULT_OOM ? -ENOMEM : -EFAULT;
		goto out;
	}
	tcb = svm_user_walk(mm, va, false);
	slot = svm_user_walk(mm, va + sizeof(u32), true);
	end = svm_user_walk(mm, va + SVM_ARM_TCB_SIZE_ERA2 - 1, false);
	if (!tcb || !slot || !end || slot != tcb + sizeof(u32) ||
	    end != tcb + SVM_ARM_TCB_SIZE_ERA2 - 1)
		goto out;
	WRITE_ONCE(*(u32 *)slot, root);
	task_thread_info(task)->tp_value[0] = virt_to_phys(tcb);
	task_pt_regs(task)->ARM_r9 = virt_to_phys(tcb);
	err = 0;
out:
	mmap_read_unlock(mm);
	return err;
}
