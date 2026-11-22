// SPDX-License-Identifier: GPL-2.0
/*
 * SVM identity mappings: read-only segments at VA == PA.
 * See <linux/svm_identity.h>.
 *
 * One copy per (inode, file offset, file bytes, mapped length), taken while
 * the inode's mtime and size are unchanged; a later change makes the next
 * mapping take a new copy, and the old one goes with its last mapping.
 * Each VMA holds one reference; a VMA is never split or moved, so ->open
 * runs only for fork.
 *
 * TODO(svm-mmu): only exec comes here; mmap(PROT_EXEC) of a file (libraries
 * that ld.so loads) still gets ordinary page-cache pages at VA != PA.
 */
#include <linux/fs.h>
#include <linux/gfp.h>
#include <linux/io.h>
#include <linux/list.h>
#include <linux/mm.h>
#include <linux/mmzone.h>
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/svm_identity.h>
#include <asm/cacheflush.h>
#include "../internal.h"

struct svm_identity {
	struct list_head node;		/* svm_identities, under svm_identity_lock */
	unsigned int users;		/* VMAs, under svm_identity_lock */
	struct inode *inode;
	loff_t pos;
	size_t filesz;
	size_t len;
	struct timespec64 mtime;
	loff_t isize;
	void *kaddr;			/* the copy; its PA is virt_to_phys() */
};

static LIST_HEAD(svm_identities);
static DEFINE_MUTEX(svm_identity_lock);

static void svm_identity_put(struct svm_identity *id)
{
	bool last;

	mutex_lock(&svm_identity_lock);
	last = !--id->users;
	if (last)
		list_del_init(&id->node);
	mutex_unlock(&svm_identity_lock);
	if (!last)
		return;
	/* Pages still held by a pending TLB batch go when that drops them. */
	free_pages_exact(id->kaddr, id->len);
	iput(id->inode);
	kfree(id);
}

static bool svm_identity_fresh(const struct svm_identity *id,
			       const struct inode *inode)
{
	struct timespec64 mtime = inode_get_mtime(inode);

	return timespec64_equal(&id->mtime, &mtime) &&
	       id->isize == i_size_read(inode);
}

/* Find a fresh copy of the segment and take a reference, or make one. */
static struct svm_identity *svm_identity_get(struct file *file, loff_t pos,
					     size_t filesz, size_t len)
{
	struct inode *inode = file_inode(file);
	struct svm_identity *id, *tmp;
	loff_t rpos = pos;
	ssize_t n;

	mutex_lock(&svm_identity_lock);
	list_for_each_entry_safe(id, tmp, &svm_identities, node) {
		if (id->inode != inode || id->pos != pos ||
		    id->filesz != filesz || id->len != len)
			continue;
		if (!svm_identity_fresh(id, inode)) {
			list_del_init(&id->node);
			continue;
		}
		id->users++;
		goto out;
	}

	id = kzalloc(sizeof(*id), GFP_KERNEL);
	if (!id) {
		id = ERR_PTR(-ENOMEM);
		goto out;
	}
	id->kaddr = alloc_pages_exact(len, GFP_KERNEL | __GFP_ZERO);
	if (!id->kaddr) {
		kfree(id);
		id = ERR_PTR(-ENOMEM);
		goto out;
	}
	id->mtime = inode_get_mtime(inode);
	id->isize = i_size_read(inode);
	n = kernel_read(file, id->kaddr, filesz, &rpos);
	if (n != filesz) {
		free_pages_exact(id->kaddr, len);
		kfree(id);
		id = ERR_PTR(n < 0 ? n : -ELIBBAD);
		goto out;
	}
	/* The CPU fetches from the copy by its physical address. */
	flush_icache_range((unsigned long)id->kaddr,
			   (unsigned long)id->kaddr + len);
	ihold(inode);
	id->inode = inode;
	id->pos = pos;
	id->filesz = filesz;
	id->len = len;
	id->users = 1;
	list_add(&id->node, &svm_identities);
out:
	mutex_unlock(&svm_identity_lock);
	return id;
}

static void svm_identity_open(struct vm_area_struct *vma)
{
	struct svm_identity *id = vma->vm_private_data;

	mutex_lock(&svm_identity_lock);
	id->users++;
	mutex_unlock(&svm_identity_lock);
}

static void svm_identity_close(struct vm_area_struct *vma)
{
	svm_identity_put(vma->vm_private_data);
}

/* vm_start is the copy's PA, so the page behind an address is that PA's. */
static vm_fault_t svm_identity_fault(struct vm_fault *vmf)
{
	struct page *page = pfn_to_page(PHYS_PFN(vmf->address));

	get_page(page);
	vmf->page = page;
	return 0;
}

static int svm_identity_may_split(struct vm_area_struct *vma,
				  unsigned long addr)
{
	return -EINVAL;
}

static int svm_identity_mremap(struct vm_area_struct *vma)
{
	return -EINVAL;
}

static const struct vm_operations_struct svm_identity_vm_ops = {
	.open		= svm_identity_open,
	.close		= svm_identity_close,
	.fault		= svm_identity_fault,
	.may_split	= svm_identity_may_split,
	.mremap		= svm_identity_mremap,
};

bool svm_identity_contains(struct mm_struct *mm, unsigned long pa)
{
	struct vm_area_struct *vma;
	bool found;

	mmap_read_lock(mm);
	vma = vma_lookup(mm, pa);
	found = vma && vma->vm_ops == &svm_identity_vm_ops;
	mmap_read_unlock(mm);
	return found;
}

unsigned long svm_identity_map(struct file *file, loff_t pos, size_t filesz,
			       size_t len, bool exec)
{
	/* Shared and never writable: a forced (ptrace) write gets -EFAULT. */
	vm_flags_t flags = VM_READ | VM_MAYREAD | VM_SHARED | VM_MAYSHARE;
	struct mm_struct *mm = current->mm;
	struct vm_area_struct *vma;
	struct svm_identity *id;
	unsigned long pa;

	len = PAGE_ALIGN(len);
	if (!len || filesz > len)
		return -EINVAL;
	/* TODO(svm-mmu): one buddy block, so at most 4 MiB; larger needs CMA. */
	if (get_order(len) > MAX_PAGE_ORDER)
		return -ENOMEM;
	if (exec)
		flags |= VM_EXEC | VM_MAYEXEC;

	id = svm_identity_get(file, pos, filesz, len);
	if (IS_ERR(id))
		return PTR_ERR(id);
	pa = virt_to_phys(id->kaddr);
	if (pa + len > TASK_SIZE) {
		svm_identity_put(id);
		return -ENOMEM;
	}

	if (mmap_write_lock_killable(mm)) {
		svm_identity_put(id);
		return -EINTR;
	}
	/* Fails with -ENOMEM if anything is mapped there already. */
	vma = __install_special_mapping(mm, pa, len, flags, id,
					&svm_identity_vm_ops);
	mmap_write_unlock(mm);
	if (IS_ERR(vma)) {
		svm_identity_put(id);
		return PTR_ERR(vma);
	}
	return pa;
}
