// SPDX-License-Identifier: GPL-2.0
/*
 * SVM stack blocks: physically contiguous backing for stack VMAs.
 * See <linux/svm_stack.h>.
 */
#include <linux/gfp.h>
#include <linux/io.h>
#include <linux/list.h>
#include <linux/mm.h>
#include <linux/rculist.h>
#include <linux/refcount.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/svm_fault.h>
#include <linux/svm_hwprot.h>
#include <linux/svm_stack.h>

struct svm_stack_ancestor {
	refcount_t refs;
	unsigned long pa;
	struct svm_stack_ancestor *next;
};

struct svm_stack_block {
	/*
	 * mm->svm_stack_blocks: changed under mmap_lock with the RCU list
	 * primitives, so that the MPU fault handler may read it locklessly.
	 */
	struct list_head node;
	struct mm_struct *mm;
	unsigned long va;		/* == vma->vm_start; never changes */
	unsigned long len;
	void *kaddr;			/* the block; its PA is virt_to_phys() */
	refcount_t vmas;
	bool affine;
	struct svm_stack_ancestor *ancestors;
};

static unsigned long svm_stack_block_pa(const struct svm_stack_block *blk)
{
	return virt_to_phys(blk->kaddr);
}

static struct svm_stack_block *svm_stack_block_new(struct mm_struct *mm,
						   unsigned long va,
						   unsigned long len)
{
	struct svm_stack_block *blk = kzalloc(sizeof(*blk), GFP_KERNEL);

	if (!blk)
		return NULL;
	blk->kaddr = alloc_pages_exact(len, GFP_KERNEL | __GFP_ZERO);
	if (!blk->kaddr) {
		kfree(blk);
		return NULL;
	}
	blk->mm = mm;
	blk->va = va;
	blk->len = len;
	refcount_set(&blk->vmas, 1);
	list_add_rcu(&blk->node, &mm->svm_stack_blocks);
	return blk;
}

/*
 * fork: dup_mmap() duplicated the VMA for the child and calls ->open() on
 * the copy, which still points at the parent's block.  Give the child its
 * own block and copy the parent's stack into it.  The parent is the forking
 * thread, in a system call, so its stack does not change underneath.
 *
 * ->open() cannot fail.  If the block cannot be allocated the child's VMA is
 * left without one, and svm_stack_dup_mmap() then fails the fork.
 */
static void svm_stack_open(struct vm_area_struct *vma)
{
	struct svm_stack_block *parent = vma->vm_private_data;
	struct svm_stack_block *blk;
	struct svm_stack_ancestor *ancestor;

	if (!parent)
		return;
	if (parent->mm == vma->vm_mm) {
		refcount_inc(&parent->vmas);
		return;
	}
	if (parent->affine) {
		list_for_each_entry(blk, &vma->vm_mm->svm_stack_blocks, node) {
			if (!blk->ancestors ||
			    blk->ancestors->pa != svm_stack_block_pa(parent))
				continue;
			refcount_inc(&blk->vmas);
			vma->vm_private_data = blk;
			return;
		}
	}

	ancestor = kmalloc(sizeof(*ancestor), GFP_KERNEL);
	if (!ancestor) {
		vma->vm_private_data = NULL;
		return;
	}
	blk = svm_stack_block_new(vma->vm_mm, parent->va, parent->len);
	if (blk) {
		memcpy(blk->kaddr, parent->kaddr, parent->len);
		refcount_set(&ancestor->refs, 1);
		ancestor->pa = svm_stack_block_pa(parent);
		ancestor->next = parent->ancestors;
		if (ancestor->next)
			refcount_inc(&ancestor->next->refs);
		blk->ancestors = ancestor;
		blk->affine = parent->affine;
	} else {
		kfree(ancestor);
	}
	vma->vm_private_data = blk;
}

static void svm_stack_close(struct vm_area_struct *vma)
{
	struct svm_stack_block *blk = vma->vm_private_data;

	if (!blk || blk->mm != vma->vm_mm)
		return;
	vma->vm_private_data = NULL;
	if (!refcount_dec_and_test(&blk->vmas))
		return;
	/* The unmap has cleared the PTEs, and with them the MPU windows. */
	list_del_rcu(&blk->node);
	/*
	 * The pages go when the last PTE reference is dropped by the unmap.
	 * shortcut: no grace period before kfree(); a lockless reader is the
	 * MPU fault handler, which runs to completion from user mode: UP only.
	 */
	free_pages_exact(blk->kaddr, blk->len);
	while (blk->ancestors && refcount_dec_and_test(&blk->ancestors->refs)) {
		struct svm_stack_ancestor *ancestor = blk->ancestors;

		blk->ancestors = ancestor->next;
		kfree(ancestor);
	}
	kfree(blk);
}

static vm_fault_t svm_stack_fault(struct vm_fault *vmf)
{
	struct svm_stack_block *blk = vmf->vma->vm_private_data;
	unsigned long off;
	struct page *page;

	if (!blk || blk->mm != vmf->vma->vm_mm)
		return VM_FAULT_SIGBUS;
	off = vmf->address - blk->va;
	if (off >= blk->len)
		return VM_FAULT_SIGBUS;
	page = virt_to_page(blk->kaddr + (off & PAGE_MASK));
	get_page(page);
	vmf->page = page;
	return 0;
}

/* The ELF interpreter may protect RELRO without moving either fragment. */
static int svm_stack_may_split(struct vm_area_struct *vma, unsigned long addr)
{
	struct svm_stack_block *blk = vma->vm_private_data;

	return blk && blk->affine ? 0 : -EINVAL;
}

static int svm_stack_mremap(struct vm_area_struct *vma)
{
	return -EINVAL;
}

static const struct vm_operations_struct svm_stack_vm_ops = {
	.open		= svm_stack_open,
	.close		= svm_stack_close,
	.fault		= svm_stack_fault,
	.may_split	= svm_stack_may_split,
	.mremap		= svm_stack_mremap,
};

int svm_stack_setup(struct vm_area_struct *vma)
{
	struct svm_stack_block *blk;

	blk = svm_stack_block_new(vma->vm_mm, vma->vm_start,
				  vma->vm_end - vma->vm_start);
	if (!blk)
		return -ENOMEM;
	vma->vm_private_data = blk;
	vma->vm_ops = &svm_stack_vm_ops;
	return 0;
}

int svm_stack_allow_relro(struct mm_struct *mm, unsigned long va)
{
	struct vm_area_struct *vma = vma_lookup(mm, va);
	struct svm_stack_block *blk;

	mmap_assert_write_locked(mm);
	if (WARN_ON_ONCE(!vma || vma->vm_ops != &svm_stack_vm_ops))
		return -EFAULT;
	blk = vma->vm_private_data;
	blk->affine = true;
	return 0;
}

unsigned long svm_stack_pa_to_va(struct mm_struct *mm, unsigned long pa)
{
	struct svm_stack_block *blk;

	list_for_each_entry(blk, &mm->svm_stack_blocks, node) {
		unsigned long base = svm_stack_block_pa(blk);

		if (pa >= base && pa - base < blk->len)
			return blk->va + (pa - base);
	}
	return 0;
}

unsigned long svm_stack_va_to_pa(struct mm_struct *mm, unsigned long va)
{
	struct svm_stack_block *blk;

	list_for_each_entry(blk, &mm->svm_stack_blocks, node)
		if (va >= blk->va && va - blk->va < blk->len)
			return svm_stack_block_pa(blk) + (va - blk->va);
	return 0;
}

unsigned long svm_stack_range_va_to_pa(struct mm_struct *mm, unsigned long va,
				       unsigned long len)
{
	struct svm_stack_block *blk;

	list_for_each_entry(blk, &mm->svm_stack_blocks, node)
		if (va >= blk->va && va - blk->va < blk->len)
			return len && len <= blk->len - (va - blk->va) ?
			       svm_stack_block_pa(blk) + (va - blk->va) : 0;
	return 0;
}

void *svm_stack_range_kaddr(struct mm_struct *mm, unsigned long va,
			    unsigned long len)
{
	struct svm_stack_block *blk;

	list_for_each_entry(blk, &mm->svm_stack_blocks, node)
		if (va >= blk->va && va - blk->va < blk->len)
			return len && len <= blk->len - (va - blk->va) ?
			       blk->kaddr + (va - blk->va) : NULL;
	return NULL;
}

bool svm_stack_block_of(struct mm_struct *mm, unsigned long pa,
			unsigned long *base, unsigned long *len, unsigned long *va)
{
	struct svm_stack_block *blk;

	list_for_each_entry_lockless(blk, &mm->svm_stack_blocks, node) {
		unsigned long b = svm_stack_block_pa(blk);

		if (pa >= b && pa - b < blk->len) {
			*base = b;
			*len = blk->len;
			*va = blk->va;
			return true;
		}
	}
	return false;
}

bool svm_stack_fork_delta(struct mm_struct *mm, unsigned long old_pa, long *delta)
{
	struct svm_stack_block *blk;

	/* A live block takes precedence over an ancestor whose PA was reused. */
	list_for_each_entry_lockless(blk, &mm->svm_stack_blocks, node) {
		unsigned long base = svm_stack_block_pa(blk);

		if (old_pa >= base && old_pa - base < blk->len)
			return false;
	}

	list_for_each_entry_lockless(blk, &mm->svm_stack_blocks, node) {
		struct svm_stack_ancestor *ancestor;

		/* Spilled pointers may still name a grandparent after nested fork. */
		for (ancestor = blk->ancestors; ancestor; ancestor = ancestor->next) {
			if (old_pa < ancestor->pa || old_pa - ancestor->pa >= blk->len)
				continue;
			*delta = (long)(svm_stack_block_pa(blk) - ancestor->pa);
			return true;
		}
	}
	return false;
}

/*
 * ARCH_SVM_STACK_PREFAULT: the CPU pushes exception frames onto a stack block
 * without a fault to repair a miss, so before anything runs on the block
 * every page must map it writable (and dirty: a clean PTE allows no store)
 * and be covered by the hardware protection.  Adding it there can fail (it
 * allocates with GFP_ATOMIC under the PTE lock), so each page-table page of
 * the block is added again here and checked.  -ENOMEM when the block
 * cannot be made whole.
 */
static int svm_stack_prefault(struct vm_area_struct *vma)
{
	struct svm_stack_block *blk = vma->vm_private_data;
	struct mm_struct *mm = vma->vm_mm;
	bool write = vma->vm_flags & VM_WRITE;
	unsigned int flags = write ? FAULT_FLAG_WRITE : 0;
	unsigned long addr, end = vma->vm_end;

	if (!blk || blk->mm != mm)
		return -ENOMEM;
	if (!(vma->vm_flags & (VM_READ | VM_WRITE)))
		return 0;
	if (mm != current->mm)
		flags |= FAULT_FLAG_REMOTE;
	for (addr = vma->vm_start; addr < end; addr += PAGE_SIZE) {
		if (handle_mm_fault(vma, addr, flags, NULL) & VM_FAULT_ERROR)
			return -ENOMEM;
		if (svm_user_walk(mm, addr, write) != blk->kaddr + (addr - blk->va))
			return -ENOMEM;
	}
	for (addr = vma->vm_start; addr < end; addr = pmd_addr_end(addr, end))
		if (!svm_hwprot_refill(mm, addr,
				       svm_stack_block_pa(blk) + (addr - blk->va)))
			return -ENOMEM;
	return 0;
}

int svm_stack_mmap_prefault(struct mm_struct *mm, unsigned long start,
			    struct list_head *uf)
{
	struct vm_area_struct *vma = vma_lookup(mm, start);
	int err;

	mmap_assert_write_locked(mm);
	if (WARN_ON_ONCE(!vma || !vma_test(vma, VMA_SVM_STACK_BIT)))
		return -ENOMEM;
	err = svm_stack_prefault(vma);
	if (err)
		do_munmap(mm, vma->vm_start, vma->vm_end - vma->vm_start, uf);
	return err;
}

/*
 * End of dup_mmap(), both mmap_locks held for write.  Every stack block of
 * the child @mm must have its own block (svm_stack_open() cannot fail, so a
 * failed allocation shows here and fails the fork); with
 * ARCH_SVM_STACK_PREFAULT it also gets all its PTEs and protection now.
 * fork does not copy the PTEs of a stack block: it is a shared mapping, and
 * its pages are the child's own copy anyway.
 */
int svm_stack_dup_mmap(struct mm_struct *mm)
{
	struct vm_area_struct *vma;
	VMA_ITERATOR(vmi, mm, 0);

	mmap_assert_write_locked(mm);
	for_each_vma(vmi, vma) {
		struct svm_stack_block *blk = vma->vm_private_data;

		if (!vma_test(vma, VMA_SVM_STACK_BIT))
			continue;
		if (!blk || blk->mm != mm)
			return -ENOMEM;
		if (IS_ENABLED(CONFIG_ARCH_SVM_STACK_PREFAULT) &&
		    svm_stack_prefault(vma))
			return -ENOMEM;
	}
	return 0;
}

void svm_stack_mm_init(struct mm_struct *mm)
{
	INIT_LIST_HEAD(&mm->svm_stack_blocks);
}
