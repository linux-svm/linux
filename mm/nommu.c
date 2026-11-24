// SPDX-License-Identifier: GPL-2.0-only
/*
 *  linux/mm/nommu.c
 *
 *  Replacement code for mm functions to support CPU's that don't
 *  have any form of memory management unit (thus no virtual memory).
 *
 *  See Documentation/admin-guide/mm/nommu-mmap.rst
 *
 *  Copyright (c) 2004-2008 David Howells <dhowells@redhat.com>
 *  Copyright (c) 2000-2003 David McCullough <davidm@snapgear.com>
 *  Copyright (c) 2000-2001 D Jeff Dionne <jeff@uClinux.org>
 *  Copyright (c) 2002      Greg Ungerer <gerg@snapgear.com>
 *  Copyright (c) 2007-2010 Paul Mundt <lethal@linux-sh.org>
 */

#define pr_fmt(fmt) KBUILD_MODNAME ": " fmt

#include <linux/export.h>
#include <linux/mm.h>
#include <linux/svm_mmap.h>
#include <linux/svm_share.h>
#include <linux/svm_relro.h>
#include <linux/svm_cow_stats.h>
#include <linux/svm_pin.h>
#include <linux/svm_allocator.h>
#include <linux/svm_pagetable.h>
#include <linux/ramfs.h>
#include <linux/sched/mm.h>
#include <linux/sched/task_stack.h>
#include <linux/mman.h>
#include <linux/swap.h>
#include <linux/file.h>
#include <linux/highmem.h>
#include <linux/irqflags.h>
#include <linux/pagemap.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/backing-dev.h>
#include <linux/compiler.h>
#include <linux/mount.h>
#include <linux/personality.h>
#include <linux/security.h>
#include <linux/syscalls.h>
#include <linux/audit.h>
#include <linux/ptrace.h>
#include <linux/printk.h>

#include <linux/uaccess.h>
#include <linux/uio.h>
#include <asm/tlb.h>
#include <asm/tlbflush.h>
#include <asm/mmu_context.h>
#include "internal.h"

unsigned long highest_memmap_pfn;
int heap_stack_gap = 0;

atomic_long_t mmap_pages_allocated;


/* list of mapped, potentially shareable regions */
static struct kmem_cache *vm_region_jar;
struct rb_root nommu_region_tree = RB_ROOT;
DECLARE_RWSEM(nommu_region_sem);

const struct vm_operations_struct generic_file_vm_ops = {
};

/*
 * Return the total memory allocated for this pointer, not
 * just what the caller asked for.
 *
 * Doesn't have to be accurate, i.e. may have races.
 */
unsigned int kobjsize(const void *objp)
{
	struct folio *folio;

	/*
	 * If the object we have should not have ksize performed on it,
	 * return size of 0
	 */
	if (!objp || !virt_addr_valid(objp))
		return 0;

	folio = virt_to_folio(objp);

	/*
	 * If the allocator sets PageSlab, we know the pointer came from
	 * kmalloc().
	 */
	if (folio_test_slab(folio))
		return ksize(objp);

	/*
	 * If it's not a large folio, see if we have a matching VMA
	 * region. This test is intentionally done in reverse order,
	 * so if there's no VMA, we still fall through and hand back
	 * PAGE_SIZE for 0-order folios.
	 */
	if (!folio_test_large(folio)) {
		struct vm_area_struct *vma;

		vma = find_vma(current->mm, (unsigned long)objp);
		if (vma)
			return vma->vm_end - vma->vm_start;
	}

	/*
	 * The ksize() function is only guaranteed to work for pointers
	 * returned by kmalloc(). So handle arbitrary pointers here.
	 */
	return folio_size(folio);
}

void vfree(const void *addr)
{
	kfree(addr);
}
EXPORT_SYMBOL(vfree);

void *__vmalloc_noprof(unsigned long size, gfp_t gfp_mask)
{
	/*
	 *  You can't specify __GFP_HIGHMEM with kmalloc() since kmalloc()
	 * returns only a logical address.
	 */
	return kmalloc_noprof(size, (gfp_mask | __GFP_COMP) & ~__GFP_HIGHMEM);
}
EXPORT_SYMBOL(__vmalloc_noprof);

void *vrealloc_node_align_noprof(const void *p, size_t size, unsigned long align,
				 gfp_t flags, int node)
{
	return krealloc_noprof(p, size, (flags | __GFP_COMP) & ~__GFP_HIGHMEM);
}

void *__vmalloc_node_range_noprof(unsigned long size, unsigned long align,
		unsigned long start, unsigned long end, gfp_t gfp_mask,
		pgprot_t prot, unsigned long vm_flags, int node,
		const void *caller)
{
	return __vmalloc_noprof(size, gfp_mask);
}

void *__vmalloc_node_noprof(unsigned long size, unsigned long align, gfp_t gfp_mask,
		int node, const void *caller)
{
	return __vmalloc_noprof(size, gfp_mask);
}

static void *__vmalloc_user_flags(unsigned long size, gfp_t flags)
{
	void *ret;

	ret = __vmalloc(size, flags);
	if (ret) {
		struct vm_area_struct *vma;

		mmap_write_lock(current->mm);
		vma = find_vma(current->mm, (unsigned long)ret);
		if (vma)
			vm_flags_set(vma, VM_USERMAP);
		mmap_write_unlock(current->mm);
	}

	return ret;
}

void *vmalloc_user_noprof(unsigned long size)
{
	return __vmalloc_user_flags(size, GFP_KERNEL | __GFP_ZERO);
}
EXPORT_SYMBOL(vmalloc_user_noprof);

struct page *vmalloc_to_page(const void *addr)
{
	return virt_to_page(addr);
}
EXPORT_SYMBOL(vmalloc_to_page);

unsigned long vmalloc_to_pfn(const void *addr)
{
	return page_to_pfn(virt_to_page(addr));
}
EXPORT_SYMBOL(vmalloc_to_pfn);

long vread_iter(struct iov_iter *iter, const char *addr, size_t count)
{
	/* Don't allow overflow */
	if ((unsigned long) addr + count < count)
		count = -(unsigned long) addr;

	return copy_to_iter(addr, count, iter);
}

/*
 *	vmalloc  -  allocate virtually contiguous memory
 *
 *	@size:		allocation size
 *
 *	Allocate enough pages to cover @size from the page level
 *	allocator and map them into contiguous kernel virtual space.
 *
 *	For tight control over page level allocator and protection flags
 *	use __vmalloc() instead.
 */
void *vmalloc_noprof(unsigned long size)
{
	return __vmalloc_noprof(size, GFP_KERNEL);
}
EXPORT_SYMBOL(vmalloc_noprof);

/*
 *	vmalloc_huge_node  -  allocate virtually contiguous memory, on a node
 *
 *	@size:		allocation size
 *	@gfp_mask:	flags for the page level allocator
 *	@node:          node to use for allocation or NUMA_NO_NODE
 *
 *	Allocate enough pages to cover @size from the page level
 *	allocator and map them into contiguous kernel virtual space.
 *
 *	Due to NOMMU implications the node argument and HUGE page attribute is
 *	ignored.
 */
void *vmalloc_huge_node_noprof(unsigned long size, gfp_t gfp_mask, int node)
{
	return __vmalloc_noprof(size, gfp_mask);
}

/*
 *	vzalloc - allocate virtually contiguous memory with zero fill
 *
 *	@size:		allocation size
 *
 *	Allocate enough pages to cover @size from the page level
 *	allocator and map them into contiguous kernel virtual space.
 *	The memory allocated is set to zero.
 *
 *	For tight control over page level allocator and protection flags
 *	use __vmalloc() instead.
 */
void *vzalloc_noprof(unsigned long size)
{
	return __vmalloc_noprof(size, GFP_KERNEL | __GFP_ZERO);
}
EXPORT_SYMBOL(vzalloc_noprof);

/**
 * vmalloc_node - allocate memory on a specific node
 * @size:	allocation size
 * @node:	numa node
 *
 * Allocate enough pages to cover @size from the page level
 * allocator and map them into contiguous kernel virtual space.
 *
 * For tight control over page level allocator and protection flags
 * use __vmalloc() instead.
 */
void *vmalloc_node_noprof(unsigned long size, int node)
{
	return vmalloc_noprof(size);
}
EXPORT_SYMBOL(vmalloc_node_noprof);

/**
 * vzalloc_node - allocate memory on a specific node with zero fill
 * @size:	allocation size
 * @node:	numa node
 *
 * Allocate enough pages to cover @size from the page level
 * allocator and map them into contiguous kernel virtual space.
 * The memory allocated is set to zero.
 *
 * For tight control over page level allocator and protection flags
 * use __vmalloc() instead.
 */
void *vzalloc_node_noprof(unsigned long size, int node)
{
	return vzalloc_noprof(size);
}
EXPORT_SYMBOL(vzalloc_node_noprof);

/**
 * vmalloc_32  -  allocate virtually contiguous memory (32bit addressable)
 *	@size:		allocation size
 *
 *	Allocate enough 32bit PA addressable pages to cover @size from the
 *	page level allocator and map them into contiguous kernel virtual space.
 */
void *vmalloc_32_noprof(unsigned long size)
{
	return __vmalloc_noprof(size, GFP_KERNEL);
}
EXPORT_SYMBOL(vmalloc_32_noprof);

/**
 * vmalloc_32_user - allocate zeroed virtually contiguous 32bit memory
 *	@size:		allocation size
 *
 * The resulting memory area is 32bit addressable and zeroed so it can be
 * mapped to userspace without leaking data.
 *
 * VM_USERMAP is set on the corresponding VMA so that subsequent calls to
 * remap_vmalloc_range() are permissible.
 */
void *vmalloc_32_user_noprof(unsigned long size)
{
	/*
	 * We'll have to sort out the ZONE_DMA bits for 64-bit,
	 * but for now this can simply use vmalloc_user() directly.
	 */
	return vmalloc_user_noprof(size);
}
EXPORT_SYMBOL(vmalloc_32_user_noprof);

void *vmap(struct page **pages, unsigned int count, unsigned long flags, pgprot_t prot)
{
	BUG();
	return NULL;
}
EXPORT_SYMBOL(vmap);

void vunmap(const void *addr)
{
	BUG();
}
EXPORT_SYMBOL(vunmap);

void *vm_map_ram(struct page **pages, unsigned int count, int node)
{
	BUG();
	return NULL;
}
EXPORT_SYMBOL(vm_map_ram);

void vm_unmap_ram(const void *mem, unsigned int count)
{
	BUG();
}
EXPORT_SYMBOL(vm_unmap_ram);

void vm_unmap_aliases(void)
{
}
EXPORT_SYMBOL_GPL(vm_unmap_aliases);

void free_vm_area(struct vm_struct *area)
{
	BUG();
}
EXPORT_SYMBOL_GPL(free_vm_area);

int vm_insert_page(struct vm_area_struct *vma, unsigned long addr,
		   struct page *page)
{
	return -EINVAL;
}
EXPORT_SYMBOL(vm_insert_page);

int vm_insert_pages(struct vm_area_struct *vma, unsigned long addr,
			struct page **pages, unsigned long *num)
{
	return -EINVAL;
}
EXPORT_SYMBOL(vm_insert_pages);

int vm_map_pages(struct vm_area_struct *vma, struct page **pages,
			unsigned long num)
{
	return -EINVAL;
}
EXPORT_SYMBOL(vm_map_pages);

int vm_map_pages_zero(struct vm_area_struct *vma, struct page **pages,
				unsigned long num)
{
	return -EINVAL;
}
EXPORT_SYMBOL(vm_map_pages_zero);

/*
 *  sys_brk() for the most part doesn't need the global kernel
 *  lock, except when an application is doing something nasty
 *  like trying to un-brk an area that has already been mapped
 *  to a regular file.  in this case, the unmapping will need
 *  to invoke file system routines that need the global lock.
 */
SYSCALL_DEFINE1(brk, unsigned long, brk)
{
	struct mm_struct *mm = current->mm;

	if (brk < mm->start_brk || brk > mm->context.end_brk)
		return mm->brk;

	if (mm->brk == brk)
		return mm->brk;

	/*
	 * Always allow shrinking brk
	 */
	if (brk <= mm->brk) {
		mm->brk = brk;
		return brk;
	}

	/*
	 * Ok, looks good - let it rip.
	 */
	flush_icache_user_range(mm->brk, brk);
	return mm->brk = brk;
}

static int sysctl_nr_trim_pages = CONFIG_NOMMU_INITIAL_TRIM_EXCESS;

static const struct ctl_table nommu_table[] = {
	{
		.procname	= "nr_trim_pages",
		.data		= &sysctl_nr_trim_pages,
		.maxlen		= sizeof(sysctl_nr_trim_pages),
		.mode		= 0644,
		.proc_handler	= proc_dointvec_minmax,
		.extra1		= SYSCTL_ZERO,
	},
};

/*
 * initialise the percpu counter for VM and region record slabs, initialise VMA
 * state.
 */
void __init mmap_init(void)
{
	int ret;

	ret = percpu_counter_init(&vm_committed_as, 0, GFP_KERNEL);
	VM_BUG_ON(ret);
	vm_region_jar = KMEM_CACHE(vm_region, SLAB_PANIC|SLAB_ACCOUNT);
	register_sysctl_init("vm", nommu_table);
	vma_state_init();
}

/*
 * validate the region tree
 * - the caller must hold the region lock
 */
#ifdef CONFIG_DEBUG_NOMMU_REGIONS
static noinline void validate_nommu_regions(void)
{
	struct vm_region *region, *last;
	struct rb_node *p, *lastp;

	lastp = rb_first(&nommu_region_tree);
	if (!lastp)
		return;

	last = rb_entry(lastp, struct vm_region, vm_rb);
	BUG_ON(last->vm_end <= last->vm_start);
	BUG_ON(last->vm_top < last->vm_end);

	while ((p = rb_next(lastp))) {
		region = rb_entry(p, struct vm_region, vm_rb);
		last = rb_entry(lastp, struct vm_region, vm_rb);

		BUG_ON(region->vm_end <= region->vm_start);
		BUG_ON(region->vm_top < region->vm_end);
		BUG_ON(region->vm_start < last->vm_top);

		lastp = p;
	}
}
#else
static void validate_nommu_regions(void)
{
}
#endif

#ifdef CONFIG_SVM_USER_MAPPINGS
/* Serialized by nommu_region_sem. Zero means unknown, never a reused ID. */
static u64 svm_last_region_origin;

static u64 svm_next_region_origin(u64 last)
{
	return last == U64_MAX ? 0 : last + 1;
}

static void svm_region_assign_origin(struct vm_region *region)
{
	u64 next;

	lockdep_assert_held_write(&nommu_region_sem);
	if (region->svm_fork_origin)
		return;
	next = svm_next_region_origin(svm_last_region_origin);
	if (next) {
		region->svm_fork_origin = next;
		svm_last_region_origin = next;
	}
}
#else
static void svm_region_assign_origin(struct vm_region *region) { }
#endif

/*
 * add a region into the global tree
 */
static void add_nommu_region(struct vm_region *region)
{
	struct vm_region *pregion;
	struct rb_node **p, *parent;

	/* Fresh backing gets a new identity; split copies retain the old one. */
	svm_region_assign_origin(region);
	validate_nommu_regions();

	parent = NULL;
	p = &nommu_region_tree.rb_node;
	while (*p) {
		parent = *p;
		pregion = rb_entry(parent, struct vm_region, vm_rb);
		if (region->vm_start < pregion->vm_start)
			p = &(*p)->rb_left;
		else if (region->vm_start > pregion->vm_start)
			p = &(*p)->rb_right;
		else if (pregion == region)
			return;
		else
			BUG();
	}

	rb_link_node(&region->vm_rb, parent, p);
	rb_insert_color(&region->vm_rb, &nommu_region_tree);

	validate_nommu_regions();
}

/*
 * delete a region from the global tree
 */
static void delete_nommu_region(struct vm_region *region)
{
	BUG_ON(!nommu_region_tree.rb_node);

	validate_nommu_regions();
	rb_erase(&region->vm_rb, &nommu_region_tree);
	validate_nommu_regions();
}

/*
 * free a contiguous series of pages
 */
static void free_page_series(unsigned long from, unsigned long to)
{
	for (; from < to; from += PAGE_SIZE) {
		struct page *page = virt_to_page((void *)from);

		atomic_long_dec(&mmap_pages_allocated);
		put_page(page);
	}
}

/*
 * release a reference to a region
 * - the caller must hold the region semaphore for writing, which this releases
 * - the region may not have been added to the tree yet, in which case vm_top
 *   will equal vm_start
 */
static void __put_nommu_region(struct vm_region *region)
	__releases(nommu_region_sem)
{
	BUG_ON(!nommu_region_tree.rb_node);

	if (--region->vm_usage == 0) {
		if (region->vm_top > region->vm_start)
			delete_nommu_region(region);
		up_write(&nommu_region_sem);

		if (region->vm_file)
			fput(region->vm_file);

		/* IO memory and memory shared directly out of the pagecache
		 * from ramfs/tmpfs mustn't be released here */
		if (region->vm_flags & VM_MAPPED_COPY)
			free_page_series(region->vm_start, region->vm_top);
		kmem_cache_free(vm_region_jar, region);
	} else {
		up_write(&nommu_region_sem);
	}
}

/*
 * release a reference to a region
 */
static void put_nommu_region(struct vm_area_struct *vma)
{
	down_write(&nommu_region_sem);
	svm_cow_untrack_vma(vma);
	__put_nommu_region(vma->vm_region);
}

static void setup_vma_to_mm(struct vm_area_struct *vma, struct mm_struct *mm)
{
	vma->vm_mm = mm;

	/* add the VMA to the mapping */
	if (vma->vm_file) {
		struct address_space *mapping = vma->vm_file->f_mapping;

		i_mmap_lock_write(mapping);
		flush_dcache_mmap_lock(mapping);
		mapping_rmap_tree_insert(vma, mapping);
		flush_dcache_mmap_unlock(mapping);
		i_mmap_unlock_write(mapping);
	}
}

static void cleanup_vma_from_mm(struct vm_area_struct *vma)
{
	vma->vm_mm->map_count--;
	/* remove the VMA from the mapping */
	if (vma->vm_file) {
		struct address_space *mapping;
		mapping = vma->vm_file->f_mapping;

		i_mmap_lock_write(mapping);
		flush_dcache_mmap_lock(mapping);
		mapping_rmap_tree_remove(vma, mapping);
		flush_dcache_mmap_unlock(mapping);
		i_mmap_unlock_write(mapping);
	}
}

/*
 * delete a VMA from its owning mm_struct and address space
 */
static int delete_vma_from_mm(struct vm_area_struct *vma)
{
	VMA_ITERATOR(vmi, vma->vm_mm, vma->vm_start);

	vma_iter_config(&vmi, vma->vm_start, vma->vm_end);
	if (vma_iter_prealloc(&vmi, NULL)) {
		pr_warn("Allocation of vma tree for process %d failed\n",
		       current->pid);
		return -ENOMEM;
	}
	cleanup_vma_from_mm(vma);

	/* remove from the MM's tree and list */
	vma_iter_clear(&vmi);
	return 0;
}
/*
 * destroy a VMA record
 */
static void delete_vma(struct mm_struct *mm, struct vm_area_struct *vma)
{
	vma_close(vma);
	if (vma->vm_file)
		fput(vma->vm_file);
	put_nommu_region(vma);
	vm_area_free(vma);
}

struct vm_area_struct *find_vma_intersection(struct mm_struct *mm,
					     unsigned long start_addr,
					     unsigned long end_addr)
{
	unsigned long index = start_addr;

	mmap_assert_locked(mm);
	return mt_find(&mm->mm_mt, &index, end_addr - 1);
}
EXPORT_SYMBOL(find_vma_intersection);

/*
 * look up the first VMA in which addr resides, NULL if none
 * - should be called with mm->mmap_lock at least held readlocked
 */
struct vm_area_struct *find_vma(struct mm_struct *mm, unsigned long addr)
{
	VMA_ITERATOR(vmi, mm, addr);

	return vma_iter_load(&vmi);
}
EXPORT_SYMBOL(find_vma);

/*
 * expand a stack to a given address
 * - not supported under NOMMU conditions
 */
int expand_stack_locked(struct vm_area_struct *vma, unsigned long addr)
{
	return -ENOMEM;
}

struct vm_area_struct *expand_stack(struct mm_struct *mm, unsigned long addr)
{
	mmap_read_unlock(mm);
	return NULL;
}

/*
 * look up the first VMA exactly that exactly matches addr
 * - should be called with mm->mmap_lock at least held readlocked
 */
static struct vm_area_struct *find_vma_exact(struct mm_struct *mm,
					     unsigned long addr,
					     unsigned long len)
{
	struct vm_area_struct *vma;
	unsigned long end = addr + len;
	VMA_ITERATOR(vmi, mm, addr);

	vma = vma_iter_load(&vmi);
	if (!vma)
		return NULL;
	if (vma->vm_start != addr)
		return NULL;
	if (vma->vm_end != end)
		return NULL;

	return vma;
}

/*
 * determine whether a mapping should be permitted and, if so, what sort of
 * mapping we're capable of supporting
 */
static int validate_mmap_request(struct file *file,
				 unsigned long addr,
				 unsigned long len,
				 unsigned long prot,
				 unsigned long flags,
				 unsigned long pgoff,
				 unsigned long *_capabilities)
{
	unsigned long capabilities, rlen;
	int ret;

	/* do the simple checks first */
	if ((flags & MAP_FIXED) && !svm_mmap_enabled(current->mm))
		return -EINVAL;

	if ((flags & MAP_TYPE) != MAP_PRIVATE &&
	    (flags & MAP_TYPE) != MAP_SHARED)
		return -EINVAL;

	if (!len)
		return -EINVAL;

	/* Careful about overflows.. */
	rlen = PAGE_ALIGN(len);
	if (!rlen || rlen > TASK_SIZE)
		return -ENOMEM;

	/* offset overflow? */
	if ((pgoff + (rlen >> PAGE_SHIFT)) < pgoff)
		return -EOVERFLOW;

	if (file) {
		/* files must support mmap */
		if (!can_mmap_file(file))
			return -ENODEV;

		/* work out if what we've got could possibly be shared
		 * - we support chardevs that provide their own "memory"
		 * - we support files/blockdevs that are memory backed
		 */
		if (file->f_op->mmap_capabilities) {
			capabilities = file->f_op->mmap_capabilities(file);
		} else {
			/* no explicit capabilities set, so assume some
			 * defaults */
			switch (file_inode(file)->i_mode & S_IFMT) {
			case S_IFREG:
			case S_IFBLK:
				capabilities = NOMMU_MAP_COPY;
				break;

			case S_IFCHR:
				capabilities =
					NOMMU_MAP_DIRECT |
					NOMMU_MAP_READ |
					NOMMU_MAP_WRITE;
				break;

			default:
				return -EINVAL;
			}
		}

		/* eliminate any capabilities that we can't support on this
		 * device */
		if (!file->f_op->get_unmapped_area)
			capabilities &= ~NOMMU_MAP_DIRECT;
		if (!(file->f_mode & FMODE_CAN_READ))
			capabilities &= ~NOMMU_MAP_COPY;

		/* The file shall have been opened with read permission. */
		if (!(file->f_mode & FMODE_READ))
			return -EACCES;

		if (flags & MAP_SHARED) {
			/* do checks for writing, appending and locking */
			if ((prot & PROT_WRITE) &&
			    !(file->f_mode & FMODE_WRITE))
				return -EACCES;

			if (IS_APPEND(file_inode(file)) &&
			    (file->f_mode & FMODE_WRITE))
				return -EACCES;

			if (!(capabilities & NOMMU_MAP_DIRECT))
				return -ENODEV;

			/* we mustn't privatise shared mappings */
			capabilities &= ~NOMMU_MAP_COPY;
		} else {
			/* we're going to read the file into private memory we
			 * allocate */
			if (!(capabilities & NOMMU_MAP_COPY))
				return -ENODEV;

			/* we don't permit a private writable mapping to be
			 * shared with the backing device */
			if (prot & PROT_WRITE)
				capabilities &= ~NOMMU_MAP_DIRECT;
		}

		if (capabilities & NOMMU_MAP_DIRECT) {
			if (((prot & PROT_READ)  && !(capabilities & NOMMU_MAP_READ))  ||
			    ((prot & PROT_WRITE) && !(capabilities & NOMMU_MAP_WRITE)) ||
			    ((prot & PROT_EXEC)  && !(capabilities & NOMMU_MAP_EXEC))
			    ) {
				capabilities &= ~NOMMU_MAP_DIRECT;
				if (flags & MAP_SHARED) {
					pr_warn("MAP_SHARED not completely supported on !MMU\n");
					return -EINVAL;
				}
			}
		}

		/* handle executable mappings and implied executable
		 * mappings */
		if (path_noexec(&file->f_path)) {
			if (prot & PROT_EXEC)
				return -EPERM;
		} else if ((prot & PROT_READ) && !(prot & PROT_EXEC)) {
			/* handle implication of PROT_EXEC by PROT_READ */
			if (current->personality & READ_IMPLIES_EXEC) {
				if (capabilities & NOMMU_MAP_EXEC)
					prot |= PROT_EXEC;
			}
		} else if ((prot & PROT_READ) &&
			 (prot & PROT_EXEC) &&
			 !(capabilities & NOMMU_MAP_EXEC)
			 ) {
			/* backing file is not executable, try to copy */
			capabilities &= ~NOMMU_MAP_DIRECT;
		}
	} else {
		/* anonymous mappings are always memory backed and can be
		 * privately mapped
		 */
		capabilities = NOMMU_MAP_COPY;

		/* handle PROT_EXEC implication by PROT_READ */
		if ((prot & PROT_READ) &&
		    (current->personality & READ_IMPLIES_EXEC))
			prot |= PROT_EXEC;
	}

	/* allow the security API to have its say */
	ret = security_mmap_addr(addr);
	if (ret < 0)
		return ret;

	/* looks okay */
	*_capabilities = capabilities;
	return 0;
}

/*
 * we've determined that we can make the mapping, now translate what we
 * now know into VMA flags
 */
static vm_flags_t determine_vm_flags(struct file *file,
		unsigned long prot,
		unsigned long flags,
		unsigned long capabilities)
{
	vm_flags_t vm_flags;

	vm_flags = calc_vm_prot_bits(prot, 0) | calc_vm_flag_bits(file, flags);

	if (!file) {
		/* Native NOMMU has no fork; SVM can retain anonymous sharing. */
		vm_flags |= VM_MAYREAD | VM_MAYWRITE | VM_MAYEXEC;
		if ((flags & MAP_SHARED) && svm_mmap_enabled(current->mm))
			vm_flags |= VM_SHARED | VM_MAYSHARE;
	} else if (flags & MAP_PRIVATE) {
		/* MAP_PRIVATE file mapping */
		if (capabilities & NOMMU_MAP_DIRECT)
			vm_flags |= (capabilities & NOMMU_VMFLAGS);
		else
			vm_flags |= VM_MAYREAD | VM_MAYWRITE | VM_MAYEXEC;

		if (!(prot & PROT_WRITE) && !current->ptrace)
			/*
			 * R/O private file mapping which cannot be used to
			 * modify memory, especially also not via active ptrace
			 * (e.g., set breakpoints) or later by upgrading
			 * permissions (no mprotect()). We can try overlaying
			 * the file mapping, which will work e.g., on chardevs,
			 * ramfs/tmpfs/shmfs and romfs/cramf.
			 */
			vm_flags |= VM_MAYOVERLAY;
	} else {
		/* MAP_SHARED file mapping: NOMMU_MAP_DIRECT is set. */
		vm_flags |= VM_SHARED | VM_MAYSHARE |
			    (capabilities & NOMMU_VMFLAGS);
	}

	return vm_flags;
}

/*
 * set up a shared mapping on a file (the driver or filesystem provides and
 * pins the storage)
 */
static int do_mmap_shared_file(struct vm_area_struct *vma)
{
	int ret;

	ret = mmap_file(vma->vm_file, vma);
	if (ret == 0) {
		vma->vm_region->vm_top = vma->vm_region->vm_end;
		return 0;
	}
	if (ret != -ENOSYS)
		return ret;

	/* getting -ENOSYS indicates that direct mmap isn't possible (as
	 * opposed to tried but failed) so we can only give a suitable error as
	 * it's not possible to make a private copy if MAP_SHARED was given */
	return -ENODEV;
}

static void *svm_alloc_user_backing(struct mm_struct *mm, size_t length, gfp_t gfp)
{
#ifdef CONFIG_SVM_USER_MAPPINGS
	return svm_allocator_alloc_exact(svm_pagetable_allocator(mm->svm_pagetable),
					 length, gfp);
#else
	return alloc_pages_exact(length, gfp) ?: ERR_PTR(-ENOMEM);
#endif
}

/*
 * set up a private mapping or an anonymous shared mapping
 */
static int do_mmap_private(struct vm_area_struct *vma,
			   struct vm_region *region,
			   unsigned long len,
			   unsigned long capabilities)
{
	unsigned long total, point;
	void *base;
	int ret, order;

	/*
	 * Invoke the file's mapping function so that it can keep track of
	 * shared mappings on devices or memory. VM_MAYOVERLAY will be set if
	 * it may attempt to share, which will make is_nommu_shared_mapping()
	 * happy.
	 */
	if (capabilities & NOMMU_MAP_DIRECT) {
		ret = mmap_file(vma->vm_file, vma);
		/* shouldn't return success if we're not sharing */
		if (WARN_ON_ONCE(!is_nommu_shared_mapping(vma->vm_flags)))
			ret = -ENOSYS;
		if (ret == 0) {
			vma->vm_region->vm_top = vma->vm_region->vm_end;
			return 0;
		}
		if (ret != -ENOSYS)
			return ret;

		/* getting an ENOSYS error indicates that direct mmap isn't
		 * possible (as opposed to tried but failed) so we'll try to
		 * make a private copy of the data and map that instead */
	}


	/* allocate some memory to hold the mapping
	 * - note that this may not return a page-aligned address if the object
	 *   we're allocating is smaller than a page
	 */
	order = get_order(len);
	total = 1 << order;
	point = len >> PAGE_SHIFT;

	/* we don't want to allocate a power-of-2 sized page set */
	if (sysctl_nr_trim_pages && total - point >= sysctl_nr_trim_pages)
		total = point;

	base = svm_alloc_user_backing(vma->vm_mm, total << PAGE_SHIFT, GFP_KERNEL);
	if (IS_ERR(base)) {
		ret = PTR_ERR(base);
		if (ret == -ENOMEM)
			goto enomem;
		return ret;
	}

	atomic_long_add(total, &mmap_pages_allocated);

	vm_flags_set(vma, VM_MAPPED_COPY);
	region->vm_flags = vma->vm_flags;
	region->vm_start = (unsigned long) base;
	region->vm_end   = region->vm_start + len;
	region->vm_top   = region->vm_start + (total << PAGE_SHIFT);

	vma->vm_start = region->vm_start;
	vma->vm_end   = region->vm_start + len;

	if (vma->vm_file) {
		/* read the contents of a file into the copy */
		loff_t fpos;

		fpos = vma_start_pgoff(vma);
		fpos <<= PAGE_SHIFT;

		ret = kernel_read(vma->vm_file, base, len, &fpos);
		if (ret < 0)
			goto error_free;

		/* clear the last little bit */
		if (ret < len)
			memset(base + ret, 0, len - ret);

	} else {
		vma_set_anonymous(vma);
	}

	return 0;

error_free:
	free_page_series(region->vm_start, region->vm_top);
	region->vm_start = vma->vm_start = 0;
	region->vm_end   = vma->vm_end = 0;
	region->vm_top   = 0;
	return ret;

enomem:
	pr_err("Allocation of length %lu from process %d (%s) failed\n",
	       len, current->pid, current->comm);
	show_mem();
	return -ENOMEM;
}

/*
 * handle mapping creation for uClinux
 */
unsigned long do_mmap(struct file *file,
			unsigned long addr,
			unsigned long len,
			unsigned long prot,
			unsigned long flags,
			vma_flags_t vma_flags,
			unsigned long pgoff,
			unsigned long *populate,
			struct list_head *uf)
{
	vm_flags_t vm_flags = vma_flags_to_legacy(vma_flags);
	struct vm_area_struct *vma;
	struct vm_region *region;
	struct rb_node *rb;
	unsigned long capabilities, result;
	unsigned long requested_addr;
	bool force_private_copy = false;
	int ret;
	VMA_ITERATOR(vmi, current->mm, 0);

	*populate = 0;
	if (svm_mmap_bootstrap(current->mm))
		addr = untagged_addr(addr);
	requested_addr = addr;

	/* decide whether we should attempt the mapping, and if so what sort of
	 * mapping */
	ret = validate_mmap_request(file, addr, len, prot, flags, pgoff,
				    &capabilities);
	if (ret < 0)
		return ret;

	if (current->mm->map_count >= get_sysctl_max_map_count())
		return -ENOMEM;

	len = PAGE_ALIGN(len);
#ifdef CONFIG_SVM_USER_MAPPINGS
	/* The ramfs direct lookup only acquires and releases page-cache refs. */
	if (file && file->f_op == &ramfs_file_operations &&
	    (flags & MAP_PRIVATE) && !(prot & PROT_WRITE) && !current->ptrace &&
	    (capabilities & NOMMU_MAP_DIRECT) && svm_mmap_enabled(current->mm)) {
		struct svm_allocator *allocator =
			svm_pagetable_allocator(current->mm->svm_pagetable);
		unsigned long backing;

		if (allocator) {
			backing = file->f_op->get_unmapped_area(file, 0, len,
							       pgoff,
							       flags & ~(MAP_FIXED |
								 MAP_FIXED_NOREPLACE));
			if (!IS_ERR_VALUE(backing)) {
				ret = svm_allocator_reserved_overlap(allocator,
								     backing, len);
				if (ret < 0)
					return ret;
				if (ret) {
					capabilities &= ~NOMMU_MAP_DIRECT;
					force_private_copy = true;
				}
			}
		}
	}
#endif
	/* MAP_FIXED can unmap an existing VMA in svm_mmap_prepare(). */
	vm_flags |= determine_vm_flags(file, prot, flags, capabilities);
	if (mm_flags_test(MMF_HAS_MDWE, current->mm) &&
	    (vm_flags & (VM_WRITE | VM_EXEC)) == (VM_WRITE | VM_EXEC))
		return -EACCES;

	requested_addr = svm_mmap_prepare(current->mm, addr, len, flags);
	if (IS_ERR_VALUE(requested_addr))
		return requested_addr;
	/* Backing placement is independent of the task's virtual address. */
	addr = 0;
	if (svm_mmap_enabled(current->mm))
		flags &= ~(MAP_FIXED | MAP_FIXED_NOREPLACE);

	if (force_private_copy)
		vm_flags &= ~VM_MAYOVERLAY;


	/* we're going to need to record the mapping */
	region = kmem_cache_zalloc(vm_region_jar, GFP_KERNEL);
	if (!region)
		goto error_getting_region;

	vma = vm_area_alloc(current->mm);
	if (!vma)
		goto error_getting_vma;

	region->vm_usage = 1;
	region->vm_flags = vm_flags;
	region->vm_pgoff = pgoff;

	vm_flags_init(vma, vm_flags);
	vma_set_pgoff(vma, pgoff);

	if (file) {
		region->vm_file = get_file(file);
		vma->vm_file = get_file(file);
	}

	down_write(&nommu_region_sem);

	/* if we want to share, we need to check for regions created by other
	 * mmap() calls that overlap with our proposed mapping
	 * - we can only share with a superset match on most regular files
	 * - shared mappings on character devices and memory backed files are
	 *   permitted to overlap inexactly as far as we are concerned for in
	 *   these cases, sharing is handled in the driver or filesystem rather
	 *   than here
	 */
	if (file && is_nommu_shared_mapping(vm_flags)) {
		struct vm_region *pregion;
		unsigned long pglen, rpglen, pgend, rpgend, start;

		pglen = (len + PAGE_SIZE - 1) >> PAGE_SHIFT;
		pgend = pgoff + pglen;

		for (rb = rb_first(&nommu_region_tree); rb; rb = rb_next(rb)) {
			pregion = rb_entry(rb, struct vm_region, vm_rb);

			if (!pregion->vm_file || !is_nommu_shared_mapping(pregion->vm_flags))
				continue;

			/* search for overlapping mappings on the same file */
			if (file_inode(pregion->vm_file) !=
			    file_inode(file))
				continue;

			if (pregion->vm_pgoff >= pgend)
				continue;

			rpglen = pregion->vm_end - pregion->vm_start;
			rpglen = (rpglen + PAGE_SIZE - 1) >> PAGE_SHIFT;
			rpgend = pregion->vm_pgoff + rpglen;
			if (pgoff >= rpgend)
				continue;

			/* handle inexactly overlapping matches between
			 * mappings */
			if ((pregion->vm_pgoff != pgoff || rpglen != pglen) &&
			    !(pgoff >= pregion->vm_pgoff && pgend <= rpgend)) {
				/* new mapping is not a subset of the region */
				if (!(capabilities & NOMMU_MAP_DIRECT))
					goto sharing_violation;
				continue;
			}

			/* we've found a region we can share */
			pregion->vm_usage++;
			vma->vm_region = pregion;
			start = pregion->vm_start;
			start += (pgoff - pregion->vm_pgoff) << PAGE_SHIFT;
			vma->vm_start = start;
			vma->vm_end = start + len;

			if (pregion->vm_flags & VM_MAPPED_COPY)
				vm_flags_set(vma, VM_MAPPED_COPY);
			else {
				ret = do_mmap_shared_file(vma);
				if (ret < 0) {
					vma->vm_region = NULL;
					vma->vm_start = 0;
					vma->vm_end = 0;
					pregion->vm_usage--;
					pregion = NULL;
					goto error_just_free;
				}
			}
			fput(region->vm_file);
			kmem_cache_free(vm_region_jar, region);
			region = pregion;
			result = start;
			goto share;
		}

		/* obtain the address at which to make a shared mapping
		 * - this is the hook for quasi-memory character devices to
		 *   tell us the location of a shared mapping
		 */
		if (capabilities & NOMMU_MAP_DIRECT) {
			addr = file->f_op->get_unmapped_area(file, addr, len,
							     pgoff, flags);
			if (IS_ERR_VALUE(addr)) {
				ret = addr;
				if (ret != -ENOSYS)
					goto error_just_free;

				/* the driver refused to tell us where to site
				 * the mapping so we'll have to attempt to copy
				 * it */
				ret = -ENODEV;
				if (!(capabilities & NOMMU_MAP_COPY))
					goto error_just_free;

				capabilities &= ~NOMMU_MAP_DIRECT;
			} else {
				vma->vm_start = region->vm_start = addr;
				vma->vm_end = region->vm_end = addr + len;
			}
		}
	}

	vma->vm_region = region;

	/* set up the mapping
	 * - the region is filled in if NOMMU_MAP_DIRECT is still set
	 */
	if (file && vma->vm_flags & VM_SHARED)
		ret = do_mmap_shared_file(vma);
	else
		ret = do_mmap_private(vma, region, len, capabilities);
	if (ret < 0)
		goto error_just_free;

	/* clear anonymous mappings that don't ask for uninitialized data */
	if (!vma->vm_file &&
	    (!IS_ENABLED(CONFIG_MMAP_ALLOW_UNINITIALIZED) ||
	     !(flags & MAP_UNINITIALIZED)))
		memset((void *)region->vm_start, 0,
		       region->vm_end - region->vm_start);

	/* okay... we have a mapping; now we have to register it */
	result = vma->vm_start;

share:
	BUG_ON(!vma->vm_region);
	ret = svm_vma_map(vma, requested_addr);
	if (ret)
		goto error_mapping;
	result = vma->vm_start;
	vma_iter_config(&vmi, vma->vm_start, vma->vm_end);
	if (vma_iter_prealloc(&vmi, vma))
		goto error_vma_iter_prealloc;

	add_nommu_region(region);

	setup_vma_to_mm(vma, current->mm);
	svm_cow_track_vma(vma);
	current->mm->map_count++;
	/* add the VMA to the tree */
	vma_iter_store_new(&vmi, vma);
	current->mm->total_vm += len >> PAGE_SHIFT;

	/* we flush the region from the icache only when the first executable
	 * mapping of it is made  */
	if (vma->vm_flags & VM_EXEC && !region->vm_icache_flushed) {
		flush_icache_user_range(region->vm_start, region->vm_end);
		region->vm_icache_flushed = true;
	}

	up_write(&nommu_region_sem);

	return svm_mmap_result(current->mm, result);

error_just_free:
	vma_close(vma);
	/* if the error was from shared mapping/existing region, don't free the region.
	 * this has to be before releasing semaphore.
	 */
	if (region->vm_usage == 1) {
		if (region->vm_file)
			fput(region->vm_file);
		kmem_cache_free(vm_region_jar, region);

	} else
		region->vm_usage--;

	up_write(&nommu_region_sem);
	vma_iter_free(&vmi);

	if (vma->vm_file)
		fput(vma->vm_file);
	vm_area_free(vma);
	return ret;

sharing_violation:
	pr_warn("Attempt to share mismatched mappings\n");
	ret = -EINVAL;
	goto error_just_free;

error_vma_iter_prealloc:
	svm_vma_unmap(vma, vma->vm_start, vma->vm_end);
	pr_warn("Allocation of vma iterator for process %d failed\n", current->pid);
	show_mem();
	ret = -ENOMEM;

error_mapping:
	/* in case that the region is allocated via do_mmap_private() */
	if ((region->vm_usage == 1) && (region->vm_flags & VM_MAPPED_COPY))
		free_page_series(region->vm_start, region->vm_top);

	goto error_just_free;

error_getting_vma:
	kmem_cache_free(vm_region_jar, region);
	pr_warn("Allocation of vma for %lu byte allocation from process %d failed\n",
			len, current->pid);
	show_mem();
	return -ENOMEM;

error_getting_region:
	pr_warn("Allocation of vm region for %lu byte allocation from process %d failed\n",
			len, current->pid);
	show_mem();
	return -ENOMEM;
}

unsigned long ksys_mmap_pgoff(unsigned long addr, unsigned long len,
			      unsigned long prot, unsigned long flags,
			      unsigned long fd, unsigned long pgoff)
{
	struct file *file = NULL;
	unsigned long retval = -EBADF;

	audit_mmap_fd(fd, flags);
	if (!(flags & MAP_ANONYMOUS)) {
		file = fget(fd);
		if (!file)
			goto out;
	}

	retval = vm_mmap_pgoff(file, addr, len, prot, flags, pgoff);

	if (file)
		fput(file);
out:
	return retval;
}

SYSCALL_DEFINE6(mmap_pgoff, unsigned long, addr, unsigned long, len,
		unsigned long, prot, unsigned long, flags,
		unsigned long, fd, unsigned long, pgoff)
{
	return ksys_mmap_pgoff(addr, len, prot, flags, fd, pgoff);
}

#ifdef __ARCH_WANT_SYS_OLD_MMAP
struct mmap_arg_struct {
	unsigned long addr;
	unsigned long len;
	unsigned long prot;
	unsigned long flags;
	unsigned long fd;
	unsigned long offset;
};

SYSCALL_DEFINE1(old_mmap, struct mmap_arg_struct __user *, arg)
{
	struct mmap_arg_struct a;

	if (copy_from_user(&a, arg, sizeof(a)))
		return -EFAULT;
	if (offset_in_page(a.offset))
		return -EINVAL;

	return ksys_mmap_pgoff(a.addr, a.len, a.prot, a.flags, a.fd,
			       a.offset >> PAGE_SHIFT);
}
#endif /* __ARCH_WANT_SYS_OLD_MMAP */

static void nommu_file_range_prepare(struct vm_area_struct *vma)
{
	struct address_space *mapping;

	if (!vma->vm_file)
		return;
	mapping = vma->vm_file->f_mapping;
	i_mmap_lock_write(mapping);
	flush_dcache_mmap_lock(mapping);
	mapping_rmap_tree_remove(vma, mapping);
}

static void nommu_file_range_complete(struct vm_area_struct *vma)
{
	struct address_space *mapping;

	if (!vma->vm_file)
		return;
	mapping = vma->vm_file->f_mapping;
	mapping_rmap_tree_insert(vma, mapping);
	flush_dcache_mmap_unlock(mapping);
	i_mmap_unlock_write(mapping);
}

void vma_shrink_prepare(struct vma_prepare *vp, struct vm_area_struct *vma,
			unsigned long end)
{
	vp->vma = vma;
	nommu_file_range_prepare(vma);
}

void vma_shrink_complete(struct vma_prepare *vp, struct vma_iterator *vmi,
			 struct mm_struct *mm)
{
	nommu_file_range_complete(vp->vma);
}

/* NOMMU backing regions around the shared VMA split transaction. */
int vma_split_dup(struct vm_area_struct *vma, struct vm_area_struct *new)
{
	struct vm_region *region;

	down_write(&nommu_region_sem);
	if (vma->vm_file || (vma->vm_flags & VM_SHARED) || svm_share_write(vma) ||
	    vma->vm_region->vm_usage > 1) {
		/* COW siblings also retain the original region's complete bounds. */
		vma->vm_region->vm_usage++;
		up_write(&nommu_region_sem);
		return 0;
	}
	up_write(&nommu_region_sem);

	region = kmem_cache_alloc(vm_region_jar, GFP_KERNEL);
	if (!region)
		return -ENOMEM;

	*region = *vma->vm_region;
	svm_cow_region_init(region);
	new->vm_region = region;
	region->vm_start = nommu_vma_backing(vma, new->vm_start);
	region->vm_end = region->vm_start + new->vm_end - new->vm_start;
	region->vm_pgoff = vma_start_pgoff(new);
	if (new->vm_start == vma->vm_start)
		region->vm_top = region->vm_end;
	return 0;
}

void vma_split_prepare(struct vma_prepare *vp, struct vm_area_struct *vma,
		       struct vm_area_struct *new, unsigned long addr,
		       bool new_below)
{
	down_write(&nommu_region_sem);
	if (new->vm_region == vma->vm_region) {
		if (vma->vm_file)
			nommu_file_range_prepare(vma);
		return;
	}
	delete_nommu_region(vma->vm_region);
}

void vma_split_complete(struct vma_prepare *vp, struct vma_iterator *vmi,
			struct vm_area_struct *vma, struct vm_area_struct *new,
			bool new_below)
{
	struct vm_region *region = vma->vm_region;
	struct mm_struct *mm = vma->vm_mm;

	svm_cow_track_vma(new);
	if (new->vm_region == region) {
		if (vma->vm_file) {
			struct address_space *mapping = vma->vm_file->f_mapping;

			mapping_rmap_tree_insert(new, mapping);
			nommu_file_range_complete(vma);
		}
		up_write(&nommu_region_sem);
	} else {
		region->vm_start = nommu_vma_backing(vma, vma->vm_start);
		region->vm_end = region->vm_start + vma->vm_end - vma->vm_start;
		region->vm_pgoff = vma_start_pgoff(vma);
		if (!new_below)
			region->vm_top = region->vm_end;
		add_nommu_region(region);
		add_nommu_region(new->vm_region);
		up_write(&nommu_region_sem);

		setup_vma_to_mm(vma, mm);
		setup_vma_to_mm(new, mm);
	}
	vma_iter_store_new(vmi, new);
	mm->map_count++;
}

/*
 * Split exclusive anonymous backing, or retain backing shared by other VMAs.
 * Native NOMMU file mappings retain their existing split restriction.
 */
int __split_vma(struct vma_iterator *vmi, struct vm_area_struct *vma,
		unsigned long addr, int new_below)
{
	int ret;

	if (vma->vm_file && !svm_user_address(vma->vm_mm, vma->vm_start))
		return -ENOMEM;
	if (svm_user_address(vma->vm_mm, vma->vm_start) &&
	    vma->vm_ops && vma->vm_ops->may_split) {
		ret = vma->vm_ops->may_split(vma, addr);
		if (ret)
			return ret;
	}
	return vma_split_range(vmi, vma, addr, new_below);
}

static int split_vma(struct vma_iterator *vmi, struct vm_area_struct *vma,
		     unsigned long addr, int new_below)
{
	if (vma->vm_mm->map_count >= get_sysctl_max_map_count())
		return -ENOMEM;

	return __split_vma(vmi, vma, addr, new_below);
}

/*
 * shrink a VMA by removing the specified chunk from either the beginning or
 * the end
 */
static int vmi_shrink_vma(struct vma_iterator *vmi,
		      struct vm_area_struct *vma,
		      unsigned long from, unsigned long to)
{
	struct vm_region *region;
	struct svm_history *history;
	int ret;
	unsigned long backing_from = nommu_vma_backing(vma, from);
	unsigned long backing_to = nommu_vma_backing(vma, to);

	ret = svm_history_prepare_retire(vma->vm_mm, from, to, &history);
	if (ret)
		return ret;

	/* adjust the VMA's pointers, which may reposition it in the MM's tree
	 * and list */
	if (from > vma->vm_start) {
		ret = vma_shrink(vmi, vma, from);

		if (ret)
			goto abort_history;
	} else {
		if (vma_iter_clear_gfp(vmi, vma->vm_start, to, GFP_KERNEL)) {
			ret = -ENOMEM;
			goto abort_history;
		}
		vma_add_pgoff(vma, (to - vma->vm_start) >> PAGE_SHIFT);
		vma->vm_start = to;
	}
	svm_history_commit(vma->vm_mm, history);
	svm_vma_unmap(vma, from, to);

	/* cut the backing region down to size */
	region = vma->vm_region;
	BUG_ON(region->vm_usage != 1);

	down_write(&nommu_region_sem);
	delete_nommu_region(region);
	if (backing_from > region->vm_start) {
		backing_to = region->vm_top;
		region->vm_top = region->vm_end = backing_from;
	} else {
		region->vm_start = backing_to;
		region->vm_pgoff = vma_start_pgoff(vma);
	}
	add_nommu_region(region);
	up_write(&nommu_region_sem);

	free_page_series(backing_from, backing_to);
	vma->vm_mm->total_vm -= (to - from) >> PAGE_SHIFT;
	return 0;

abort_history:
	svm_history_abort(history);
	return ret;
}

/* Release NOMMU resources after the shared VMA removal commits. */
void vms_complete_munmap_vmas(struct vma_munmap_struct *vms,
			     struct ma_state *mas_detach)
{
	struct vm_area_struct *vma;
	struct mm_struct *mm = vms->vma->vm_mm;

	/* Keep the write lock until all table readers can safely run again. */
	mm->total_vm -= vms->nr_pages;
	mas_set(mas_detach, 0);
	mas_for_each(mas_detach, vma, ULONG_MAX) {
		svm_vma_unmap(vma, vma->vm_start, vma->vm_end);
		cleanup_vma_from_mm(vma);
		delete_vma(mm, vma);
	}
	__mt_destroy(mas_detach->tree);
	validate_mm(mm);
	if (vms->unlock)
		mmap_write_unlock(mm);
}

/*
 * release a mapping
 * - under NOMMU conditions the chunk to be unmapped must be backed by a single
 *   VMA, though it need not cover the whole VMA
 */
int do_munmap(struct mm_struct *mm, unsigned long start, size_t len, struct list_head *uf)
{
	VMA_ITERATOR(vmi, mm, start);
	struct vm_area_struct *vma;
	struct svm_history *history;
	unsigned long end;
	int ret = 0;

	if (svm_user_address(mm, start))
		return do_vmi_munmap(&vmi, mm, start, len, uf, false);

	len = PAGE_ALIGN(len);
	if (len == 0)
		return -EINVAL;

	end = start + len;

	/* find the first potentially overlapping VMA */
	vma = vma_find(&vmi, end);
	if (!vma) {
		static int limit;
		if (limit < 5) {
			pr_warn("munmap of memory not mmapped by process %d (%s): 0x%lx-0x%lx\n",
					current->pid, current->comm,
					start, start + len - 1);
			limit++;
		}
		return -EINVAL;
	}

	/* we're allowed to split an anonymous VMA but not a file-backed one */
	if (vma->vm_file) {
		do {
			if (start > vma->vm_start)
				return -EINVAL;
			if (end == vma->vm_end)
				goto erase_whole_vma;
			vma = vma_find(&vmi, end);
		} while (vma);
		return -EINVAL;
	} else {
		/* the chunk must be a subset of the VMA found */
		if (start == vma->vm_start && end == vma->vm_end)
			goto erase_whole_vma;
		if (start < vma->vm_start || end > vma->vm_end)
			return -EINVAL;
		if (offset_in_page(start))
			return -EINVAL;
		if (end != vma->vm_end && offset_in_page(end))
			return -EINVAL;
		if (start != vma->vm_start && end != vma->vm_end) {
			ret = split_vma(&vmi, vma, start, 1);
			if (ret < 0)
				return ret;
		}
		return vmi_shrink_vma(&vmi, vma, start, end);
	}

erase_whole_vma:
	ret = svm_history_prepare_retire(mm, vma->vm_start, vma->vm_end, &history);
	if (ret)
		return ret;
	if (delete_vma_from_mm(vma)) {
		svm_history_abort(history);
		ret = -ENOMEM;
	} else {
		svm_history_commit(mm, history);
		svm_vma_unmap(vma, vma->vm_start, vma->vm_end);
		mm->total_vm -= vma_pages(vma);
		delete_vma(mm, vma);
	}
	return ret;
}

int vm_munmap(unsigned long addr, size_t len)
{
	struct mm_struct *mm = current->mm;
	int ret;

	addr = untagged_addr(addr);
	mmap_write_lock(mm);
	ret = do_munmap(mm, addr, len, NULL);
	mmap_write_unlock(mm);
	return ret;
}
EXPORT_SYMBOL(vm_munmap);

SYSCALL_DEFINE2(munmap, unsigned long, addr, size_t, len)
{
	return vm_munmap(addr, len);
}

/*
 * release all the mappings made in a process's VM space
 */
void exit_mmap(struct mm_struct *mm)
{
	VMA_ITERATOR(vmi, mm, 0);
	struct vm_area_struct *vma;

	if (!mm)
		return;

	mm->total_vm = 0;

	/*
	 * Lock the mm to avoid assert complaining even though this is the only
	 * user of the mm
	 */
	mmap_write_lock(mm);
	svm_pin_release_mm(mm);
	for_each_vma(vmi, vma) {
		svm_vma_unmap(vma, vma->vm_start, vma->vm_end);
		cleanup_vma_from_mm(vma);
		delete_vma(mm, vma);
		cond_resched();
	}
	__mt_destroy(&mm->mm_mt);
	mmap_write_unlock(mm);
}

static struct vm_region *svm_alloc_backing(struct vm_area_struct *vma,
					   struct mm_struct *destination,
					   unsigned long length)
{
	struct vm_region *region;
	void *backing;

	region = kmem_cache_zalloc(vm_region_jar, GFP_KERNEL);
	if (!region)
		return ERR_PTR(-ENOMEM);
	backing = svm_alloc_user_backing(destination, length, GFP_KERNEL | __GFP_ZERO);
	if (IS_ERR(backing)) {
		kmem_cache_free(vm_region_jar, region);
		return backing;
	}
	region->vm_usage = 1;
	region->vm_flags = (vma->vm_flags | VM_MAPPED_COPY) &
			   ~(VM_SHARED | VM_MAYSHARE | VM_MAYOVERLAY);
	region->vm_pgoff = vma_start_pgoff(vma);
	region->vm_start = (unsigned long)backing;
	region->vm_end = region->vm_start + length;
	region->vm_top = region->vm_end;
	return region;
}

static void svm_free_unpublished_region(struct vm_region *region)
{
	free_pages_exact((void *)region->vm_start, region->vm_top - region->vm_start);
	kmem_cache_free(vm_region_jar, region);
}

static struct vm_region *svm_copy_backing(struct vm_area_struct *vma,
					  struct mm_struct *destination,
					  unsigned long length)
{
	struct vm_region *region = svm_alloc_backing(vma, destination, length);
	unsigned long old_length = vma->vm_end - vma->vm_start;
	unsigned long source;
	void *backing;
	ssize_t read;
	int ret = 0;
	loff_t fpos;

	if (IS_ERR(region))
		return region;
	backing = (void *)region->vm_start;
	down_read(&nommu_region_sem);
	source = nommu_vma_backing(vma, vma->vm_start);
	if (old_length > length || source < vma->vm_region->vm_start ||
	    source >= vma->vm_region->vm_end ||
	    old_length > vma->vm_region->vm_end - source) {
		ret = -EFAULT;
		goto unlock_source;
	}
#ifdef CONFIG_SVM_USER_MAPPINGS
	if (destination != vma->vm_mm) {
		struct svm_allocator *allocator =
			svm_pagetable_allocator(destination->svm_pagetable);
		unsigned long va;

		/* A shared-region change after the fork snapshot cannot invent history. */
		if (allocator) {
			ret = svm_allocator_resolve(allocator, source, old_length, &va);
			if (!ret && va != vma->vm_start)
				ret = -ESTALE;
			if (ret)
				goto unlock_source;
		}
	}
#endif
	memcpy(backing, (void *)source, old_length);
unlock_source:
	up_read(&nommu_region_sem);
	if (ret) {
		svm_free_unpublished_region(region);
		return ERR_PTR(ret);
	}
	if (vma->vm_file && length > old_length) {
		/* Preserve private writes; only the new, zero-filled tail is read. */
		fpos = (loff_t)vma_start_pgoff(vma) << PAGE_SHIFT;
		fpos += old_length;
		read = kernel_read(vma->vm_file, backing + old_length,
				   length - old_length, &fpos);
		if (read < 0) {
			svm_free_unpublished_region(region);
			return ERR_PTR(read);
		}
	}
	if (vma->vm_flags & VM_EXEC) {
		flush_icache_user_range(region->vm_start, region->vm_end);
		region->vm_icache_flushed = true;
	}
	return region;
}

/* Replace private backing only after the VMA tree has reserved its growth. */
static int svm_realloc_backing(struct vm_area_struct *vma, unsigned long length)
{
	struct vm_region *old = vma->vm_region, *region;
	int ret;

	region = svm_copy_backing(vma, vma->vm_mm, length);
	if (IS_ERR(region))
		return PTR_ERR(region);
	ret = svm_vma_reback(vma, region->vm_start, length);
	if (ret) {
		svm_free_unpublished_region(region);
		return ret;
	}

	/* No failure remains; the owning task cannot return through mmap_lock. */
	down_write(&nommu_region_sem);
	atomic_long_add(length >> PAGE_SHIFT, &mmap_pages_allocated);
	add_nommu_region(region);
	svm_cow_untrack_vma(vma);
	vma->vm_region = region;
	svm_cow_track_vma(vma);
	__put_nommu_region(old);
	return 0;
}

#ifdef CONFIG_SVM_USER_MAPPINGS
static int svm_private_needs_copy(struct vm_area_struct *vma)
{
	struct vm_region *region = vma->vm_region;
	int owned;

	lockdep_assert_held(&nommu_region_sem);
	if (is_nommu_shared_mapping(region->vm_flags) ||
	    !(vma->vm_flags & VM_MAPPED_COPY))
		return 1;
	if (region->vm_usage == 1)
		return 0;
	owned = svm_region_owned_private(vma);
	return owned < 0 ? owned : !owned;
}

static int svm_private_reuse(struct vm_area_struct *vma)
{
	unsigned long irqflags;
	int ret = 0;

	/* Fork/split/move keep the COW state uniform within each whole VMA. */
	if (svm_vma_cow(vma, vma->vm_start)) {
		local_irq_save(irqflags);
		ret = svm_vma_set_cow(vma, false);
		local_irq_restore(irqflags);
	}
	return ret;
}

/* ARM changes physical user identity; stage history and bytes before publishing. */
static int svm_private_reback_history(struct vm_area_struct *vma, bool nowait)
{
	struct mm_struct *mm = vma->vm_mm;
	struct svm_pagetable *pt = mm->svm_pagetable;
	struct svm_allocator *allocator = svm_pagetable_allocator(pt);
	struct svm_history *view = NULL, *draft = NULL;
	struct vm_region *old, *region = NULL;
	unsigned long length = vma->vm_end - vma->vm_start, source;
	unsigned long old_start, old_end, old_top, offset, mapped, irqflags;
	u64 sequence;
	int ret;

	ret = svm_allocator_reback_lock(allocator, nowait);
	if (ret)
		return ret;
	if (nowait) {
		if (!down_write_trylock(&nommu_region_sem)) {
			ret = -EAGAIN;
			goto out;
		}
	} else {
		down_write(&nommu_region_sem);
	}
	ret = svm_private_needs_copy(vma);
	if (ret < 0) {
		up_write(&nommu_region_sem);
		goto out;
	}
	if (!ret) {
		ret = svm_private_reuse(vma);
		up_write(&nommu_region_sem);
		goto out;
	}
	if (nowait) {
		ret = -EAGAIN;
		up_write(&nommu_region_sem);
		goto out;
	}
	old = vma->vm_region;
	source = nommu_vma_backing(vma, vma->vm_start);
	old_start = old->vm_start;
	old_end = old->vm_end;
	old_top = old->vm_top;
	sequence = svm_pagetable_sequence(pt);
	if (sequence >= U64_MAX - 1 || (sequence & 1)) {
		ret = sequence >= U64_MAX - 1 ? -EOVERFLOW : -EAGAIN;
		up_write(&nommu_region_sem);
		goto out;
	}
	up_write(&nommu_region_sem);
	/* No region/IRQ lock is held during descriptor/history/backing allocation. */
	ret = svm_allocator_prepare_reback(vma, &view, &draft);
	if (ret)
		goto out;
	region = svm_alloc_backing(vma, mm, length);
	if (IS_ERR(region)) {
		ret = PTR_ERR(region);
		region = NULL;
		goto out;
	}
	down_write(&nommu_region_sem);
	ret = svm_private_needs_copy(vma);
	if (ret < 0)
		goto unlock;
	if (!ret) {
		ret = svm_private_reuse(vma);
		goto unlock;
	}
	if (vma->vm_region != old || old->vm_start != old_start || old->vm_end != old_end ||
	    old->vm_top != old_top || source != nommu_vma_backing(vma, vma->vm_start) ||
	    sequence != svm_pagetable_sequence(pt) ||
	    !svm_allocator_history_matches(allocator, view)) {
		ret = -EAGAIN;
		goto unlock;
	}
	if (source < old_start || source >= old_end || length > old_end - source) {
		ret = -EFAULT;
		goto unlock;
	}
	for (offset = 0; offset < length; offset += PAGE_SIZE) {
		ret = svm_pagetable_lookup(pt, vma->vm_start + offset, &mapped);
		if (ret || mapped != source + offset) {
			ret = ret ?: -ESTALE;
			goto unlock;
		}
	}
	ret = svm_history_reserved_overlap(draft, region->vm_start, region->vm_top -
								  region->vm_start);
	if (ret) {
		ret = ret < 0 ? ret : -ESTALE;
		goto unlock;
	}
	ret = svm_pagetable_prepare_private(pt, vma->vm_start, region->vm_start, length);
	if (ret)
		goto unlock;
	memcpy((void *)region->vm_start, (void *)source, length);
	if (vma->vm_flags & VM_EXEC) {
		flush_icache_user_range(region->vm_start, region->vm_end);
		region->vm_icache_flushed = true;
	}
	/* Revalidate after the IRQ-enabled copy, before any old state is changed. */
	local_irq_save(irqflags);
	if (sequence != svm_pagetable_sequence(pt) ||
	    !svm_allocator_history_matches(allocator, view)) {
		ret = -EAGAIN;
		goto restore;
	}
	ret = svm_allocator_history_replace(allocator, draft);
	if (ret)
		goto restore;
	draft = NULL;
	/* Every fallible operation is complete; this existing-leaf commit cannot fail. */
	svm_pagetable_commit_private(pt, vma->vm_start, region->vm_start, length);
	atomic_long_add(length >> PAGE_SHIFT, &mmap_pages_allocated);
	add_nommu_region(region);
	svm_cow_untrack_vma(vma);
	vma->vm_region = region;
	svm_cow_track_vma(vma);
	vm_flags_mod(vma, VM_MAPPED_COPY, VM_MAYSHARE | VM_MAYOVERLAY);
	region = NULL;
	local_irq_restore(irqflags);
	__put_nommu_region(old); /* Releases nommu_region_sem. */
	ret = 0;
	goto out;
restore:
	local_irq_restore(irqflags);
unlock:
	up_write(&nommu_region_sem);
out:
	if (region)
		svm_free_unpublished_region(region);
	svm_history_put(draft);
	svm_history_put(view);
	svm_allocator_reback_unlock(allocator);
	return ret;
}

/*
 * Like a write fault under mmap_read_lock(), replace only the backing, not
 * the VMA layout or access permissions. The region semaphore serializes
 * copies and protects kernel backing readers until they copy or pin pages.
 */
int nommu_svm_prepare_write(struct vm_area_struct *vma, bool nowait)
{
	struct mm_struct *mm = vma->vm_mm;
	struct vm_region *old, *region;
	unsigned long irqflags, length = vma->vm_end - vma->vm_start;
	int ret;
	int copy;

	if (vma->svm_relro_sealed)
		return -EACCES;
	if (!svm_mmap_enabled(mm) || !svm_user_address(mm, vma->vm_start) ||
	    (vma->vm_flags & VM_SHARED) || svm_share_write(vma))
		return 0;
	mmap_assert_locked(mm);
	if (svm_pagetable_source_history_enabled(mm->svm_pagetable) &&
	    svm_pagetable_cow_enabled(mm->svm_pagetable) &&
	    (svm_region_cow_enabled() ||
	     (vma->vm_region && READ_ONCE(vma->vm_region->svm_cow_backing))))
		return svm_private_reback_history(vma, nowait);
	if (nowait) {
		if (!down_write_trylock(&nommu_region_sem))
			return -EAGAIN;
	} else {
		down_write(&nommu_region_sem);
	}
	copy = svm_private_needs_copy(vma);
	if (copy < 0) {
		up_write(&nommu_region_sem);
		return copy;
	}
	if (!copy) {
		ret = svm_private_reuse(vma);
		up_write(&nommu_region_sem);
		return ret;
	}
	up_write(&nommu_region_sem);
	if (nowait)
		return -EAGAIN;
	/* No region lock is held over allocation or reclaim. */
	region = svm_alloc_backing(vma, mm, length);
	if (IS_ERR(region))
		return PTR_ERR(region);
	down_write(&nommu_region_sem);
	copy = svm_private_needs_copy(vma);
	if (copy < 0) {
		up_write(&nommu_region_sem);
		svm_free_unpublished_region(region);
		return copy;
	}
	if (!copy) {
		ret = svm_private_reuse(vma);
		up_write(&nommu_region_sem);
		svm_free_unpublished_region(region);
		return ret;
	}
	old = vma->vm_region;
	/*
	 * No allocation remains. Keep the nonpreemptible UML usercopy reader
	 * from observing a partially replaced table or backing reference.
	 */
	local_irq_save(irqflags);
	memcpy((void *)region->vm_start,
	       (void *)nommu_vma_backing(vma, vma->vm_start), length);
	if (vma->vm_flags & VM_EXEC) {
		flush_icache_user_range(region->vm_start, region->vm_end);
		region->vm_icache_flushed = true;
	}
	ret = svm_vma_reback_private(vma, region->vm_start);
	if (!ret) {
		atomic_long_add(length >> PAGE_SHIFT, &mmap_pages_allocated);
		add_nommu_region(region);
		svm_cow_untrack_vma(vma);
		vma->vm_region = region;
		svm_cow_track_vma(vma);
		vm_flags_mod(vma, VM_MAPPED_COPY, VM_MAYSHARE | VM_MAYOVERLAY);
	}
	local_irq_restore(irqflags);
	if (ret) {
		up_write(&nommu_region_sem);
		svm_free_unpublished_region(region);
		return ret;
	}
	__put_nommu_region(old);
	return 0;
}
#endif /* CONFIG_SVM_USER_MAPPINGS */

static unsigned long svm_move_mapping(struct vm_area_struct *vma,
				      unsigned long length, unsigned long flags,
				     unsigned long address)
{
	VMA_ITERATOR(dst, vma->vm_mm, 0);
	VMA_ITERATOR(src, vma->vm_mm, vma->vm_start);

	struct mm_struct *mm = vma->vm_mm;
	struct vm_area_struct *new;
	struct vm_region *region = vma->vm_region;
	struct svm_history *history = NULL;
	unsigned long old_length = vma->vm_end - vma->vm_start;
	bool cow = svm_vma_cow(vma, vma->vm_start);
	bool copy = length > region->vm_end - nommu_vma_backing(vma, vma->vm_start) ||
		(cow && length > old_length);
	int ret;

	/* Driver-specific VMA operations cannot use a copied backing. */
	if ((vma->vm_ops && vma->vm_ops != &vma_dummy_vm_ops &&
	     vma->vm_ops != &generic_file_vm_ops) ||
	    mm->map_count >= get_sysctl_max_map_count())
		return -ENOMEM;
	if (flags & MREMAP_FIXED) {
		/* Check overlap before MAP_FIXED can remove the destination. */
		if (offset_in_page(address) || length > ULONG_MAX - address ||
		    (address < vma->vm_end && address + length > vma->vm_start))
			return -EINVAL;
		if (!svm_user_address(mm, address) ||
		    address >= svm_mmap_limit(mm) ||
		    length > svm_mmap_limit(mm) - address)
			return -ENOMEM;
	} else {
		address = svm_mmap_prepare(mm, 0, length, 0);
		if (IS_ERR_VALUE(address))
			return address;
	}
	new = vm_area_dup(vma);
	if (!new)
		return -ENOMEM;
	if (copy) {
		region = svm_copy_backing(vma, vma->vm_mm, length);
		if (IS_ERR(region)) {
			ret = PTR_ERR(region);
			goto free_vma;
		}
	}
	new->vm_start = address;
	new->vm_end = address + length;
	new->vm_region = region;
	ret = svm_history_prepare_move(mm, vma->vm_start, old_length,
				       address, length, &history);
	if (ret)
		goto free_backing;
	if (flags & MREMAP_FIXED) {
		/* Keep the destination intact if a new table leaf cannot be allocated. */
		ret = svm_vma_prepare_map(new, address);
		if (ret)
			goto free_backing;
		address = svm_mmap_prepare(mm, address, length, MAP_FIXED);
		if (IS_ERR_VALUE(address)) {
			ret = (long)address;
			goto free_backing;
		}
	} else {
		vma_iter_config(&dst, new->vm_start, new->vm_end);
		ret = vma_iter_prealloc(&dst, new);
		if (ret)
			goto free_backing;
	}
	ret = svm_vma_map(new, address);
	if (ret)
		goto free_backing;
	if (cow && !copy) {
		ret = svm_vma_set_cow(new, true);
		if (ret) {
			svm_vma_unmap(new, new->vm_start, new->vm_end);
			goto free_backing;
		}
	}

	svm_history_commit(mm, history);
	/* All fallible preparation is complete. Maple's erase retries allocation. */
	down_write(&nommu_region_sem);
	if (copy) {
		atomic_long_add(length >> PAGE_SHIFT, &mmap_pages_allocated);
		add_nommu_region(region);
	} else {
		region->vm_usage++;
	}
	svm_cow_track_vma(new);
	up_write(&nommu_region_sem);
	if (new->vm_file)
		get_file(new->vm_file);
	setup_vma_to_mm(new, mm);
	mm->map_count++;
	mm->total_vm += length >> PAGE_SHIFT;
	if (flags & MREMAP_FIXED) {
		/* The unmap changed the tree; reserve insertion nodes afterwards. */
		vma_iter_store_gfp(&dst, new, GFP_KERNEL | __GFP_NOFAIL);
	} else {
		vma_iter_store_new(&dst, new);
	}
	vma_start_write(vma);
	mas_erase(&src.mas);
	vma_mark_detached(vma);
	svm_vma_unmap(vma, vma->vm_start, vma->vm_end);
	cleanup_vma_from_mm(vma);
	mm->total_vm -= old_length >> PAGE_SHIFT;
	delete_vma(mm, vma);
	validate_mm(mm);
	return address;

free_backing:
	svm_history_abort(history);
	if (copy)
		svm_free_unpublished_region(region);
	vma_iter_free(&dst);
free_vma:
	vm_area_free(new);
	return ret;
}

/*
 * expand (or shrink) an existing mapping, potentially moving it at the same
 * time (controlled by the MREMAP_MAYMOVE flag and available VM space)
 *
 * Native NOMMU resizes only within retained backing. SVM may replace private
 * backing and move whole private VMAs to an available VA range.
 *
 * Native NOMMU retains its original MREMAP_FIXED restriction.
 */
static unsigned long do_mremap(unsigned long addr,
			unsigned long old_len, unsigned long new_len,
			unsigned long flags, unsigned long new_addr)
{
	struct vm_area_struct *vma;
	VMA_ITERATOR(vmi, current->mm, addr);
	unsigned long old_end, new_end;
	bool reallocate;

	/* insanity checks first */
	old_len = PAGE_ALIGN(old_len);
	new_len = PAGE_ALIGN(new_len);
	if (old_len == 0 || new_len == 0)
		return (unsigned long) -EINVAL;

	if (offset_in_page(addr))
		return -EINVAL;

	if (!svm_user_address(current->mm, addr) &&
	    flags & MREMAP_FIXED && new_addr != addr)
		return (unsigned long) -EINVAL;
	if (svm_user_address(current->mm, addr) &&
	    ((flags & ~(MREMAP_MAYMOVE | MREMAP_FIXED)) ||
	     ((flags & MREMAP_FIXED) && !(flags & MREMAP_MAYMOVE))))
		return -EINVAL;

	vma = find_vma_exact(current->mm, addr, old_len);
	if (!vma)
		return (unsigned long) -EINVAL;

	if (vma->vm_end != vma->vm_start + old_len)
		return (unsigned long) -EFAULT;

	if ((svm_share_write(vma) || svm_relro_sealed(vma)) &&
	    (new_len != old_len || (flags & MREMAP_FIXED)))
		return -EOPNOTSUPP;
	if (is_nommu_shared_mapping(vma->vm_flags))
		return (unsigned long) -EPERM;
	if (svm_user_address(current->mm, addr) && flags & MREMAP_FIXED)
		return svm_move_mapping(vma, new_len, flags, new_addr);

	reallocate = new_len > vma->vm_region->vm_end -
				      nommu_vma_backing(vma, vma->vm_start) ||
		(new_len > old_len && svm_vma_cow(vma, addr));
	if (reallocate &&
	    (!svm_user_address(current->mm, addr) ||
	     (vma->vm_file && vma->vm_ops &&
	      vma->vm_ops != &vma_dummy_vm_ops &&
	      vma->vm_ops != &generic_file_vm_ops)))
		return (unsigned long) -ENOMEM;
	if (svm_user_address(current->mm, addr) &&
	    new_len > svm_mmap_limit(current->mm) - addr) {
		if (flags & MREMAP_MAYMOVE)
			return svm_move_mapping(vma, new_len, flags, 0);
		return -ENOMEM;
	}

	/* Keep the Maple Tree range in sync with the VMA. */
	old_end = vma->vm_end;
	new_end = vma->vm_start + new_len;
	if (new_end < old_end) {
		struct svm_history *history;
		int ret;

		ret = svm_history_prepare_retire(current->mm, new_end, old_end, &history);
		if (ret)
			return ret;
		ret = vma_shrink(&vmi, vma, new_end);
		if (ret) {
			svm_history_abort(history);
			return ret;
		}
		svm_history_commit(current->mm, history);
		svm_vma_unmap(vma, new_end, old_end);
		current->mm->total_vm -= (old_end - new_end) >> PAGE_SHIFT;
		return vma->vm_start;
	} else if (new_end > old_end) {
		int ret;

		if (find_vma_intersection(current->mm, old_end, new_end)) {
			if (svm_user_address(current->mm, addr) && flags & MREMAP_MAYMOVE)
				return svm_move_mapping(vma, new_len, flags, 0);
			return (unsigned long)-ENOMEM;
		}
		vma_iter_config(&vmi, vma->vm_start, new_end);
		if (vma_iter_prealloc(&vmi, vma))
			return (unsigned long) -ENOMEM;
		ret = reallocate ? svm_realloc_backing(vma, new_len) :
				   svm_vma_expand(vma, new_end);
		if (ret) {
			vma_iter_free(&vmi);
			return ret;
		}
	}

	if (new_end > old_end) {
		nommu_file_range_prepare(vma);
		vma->vm_end = new_end;
		vma_iter_store_overwrite(&vmi, vma);
		nommu_file_range_complete(vma);
		current->mm->total_vm += (new_end - old_end) >> PAGE_SHIFT;
	}
	return vma->vm_start;
}

SYSCALL_DEFINE5(mremap, unsigned long, addr, unsigned long, old_len,
		unsigned long, new_len, unsigned long, flags,
		unsigned long, new_addr)
{
	unsigned long ret;

	if (old_len > ULONG_MAX - (PAGE_SIZE - 1) ||
	    new_len > ULONG_MAX - (PAGE_SIZE - 1))
		return -EINVAL;
	addr = untagged_addr(addr);
	new_addr = untagged_addr(new_addr);
	mmap_write_lock(current->mm);
	ret = do_mremap(addr, old_len, new_len, flags, new_addr);
	ret = svm_mmap_result(current->mm, ret);
	mmap_write_unlock(current->mm);
	return ret;
}

int remap_pfn_range(struct vm_area_struct *vma, unsigned long addr,
		unsigned long pfn, unsigned long size, pgprot_t prot)
{
	if (addr != (pfn << PAGE_SHIFT))
		return -EINVAL;

	vm_flags_set(vma, VM_IO | VM_PFNMAP | VM_DONTEXPAND | VM_DONTDUMP);
	return 0;
}
EXPORT_SYMBOL(remap_pfn_range);

int vm_iomap_memory(struct vm_area_struct *vma, phys_addr_t start, unsigned long len)
{
	unsigned long pfn = start >> PAGE_SHIFT;
	unsigned long vm_len = vma->vm_end - vma->vm_start;

	pfn += vma_start_pgoff(vma);
	return io_remap_pfn_range(vma, vma->vm_start, pfn, vm_len, vma->vm_page_prot);
}
EXPORT_SYMBOL(vm_iomap_memory);

int remap_vmalloc_range(struct vm_area_struct *vma, void *addr,
			unsigned long pgoff)
{
	unsigned int size = vma->vm_end - vma->vm_start;

	if (!(vma->vm_flags & VM_USERMAP))
		return -EINVAL;

	vma->vm_start = (unsigned long)(addr + (pgoff << PAGE_SHIFT));
	vma->vm_end = vma->vm_start + size;

	return 0;
}
EXPORT_SYMBOL(remap_vmalloc_range);

vm_fault_t filemap_fault(struct vm_fault *vmf)
{
	BUG();
	return 0;
}
EXPORT_SYMBOL(filemap_fault);

vm_fault_t filemap_map_pages(struct vm_fault *vmf,
		pgoff_t start_pgoff, pgoff_t end_pgoff)
{
	BUG();
	return 0;
}
EXPORT_SYMBOL(filemap_map_pages);

static int __access_remote_vm(struct mm_struct *mm, unsigned long addr,
			      void *buf, int len, unsigned int gup_flags)
{
	struct vm_area_struct *vma;
	int write = gup_flags & FOLL_WRITE;

	if (len <= 0 || addr + len < addr)
		return 0;

	/* A private SVM write may have to replace its shared file backing. */
	if (write ? mmap_write_lock_killable(mm) : mmap_read_lock_killable(mm))
		return 0;
	addr = untagged_addr_remote(mm, addr);
	if (svm_normalize_source(mm, addr, len, &addr)) {
		len = 0;
		goto out;
	}

	/* the access must start within one of the target process's mappings */
	vma = find_vma(mm, addr);
	if (vma && addr >= vma->vm_start) {
		unsigned long backing;
		bool svm = svm_mmap_enabled(mm) && svm_user_address(mm, addr);

		/* don't overrun this mapping */
		if (addr + len >= vma->vm_end)
			len = vma->vm_end - addr;

		/* only read or write mappings where it is permitted */
		if (write && vma->vm_flags & VM_MAYWRITE) {
			if (svm && !(vma->vm_flags & VM_WRITE) &&
			    ((vma->vm_flags & VM_SHARED) || svm_share_write(vma))) {
				len = 0;
				goto out;
			}
			if (nommu_svm_prepare_write(vma, false)) {
				len = 0;
				goto out;
			}
			if (svm)
				down_read(&nommu_region_sem);
			backing = nommu_vma_backing(vma, addr);
			copy_to_user_page(vma, NULL, addr,
					 (void *)backing, buf, len);
			if (svm)
				up_read(&nommu_region_sem);
		} else if (!write && vma->vm_flags & VM_MAYREAD) {
			if (svm)
				down_read(&nommu_region_sem);
			backing = nommu_vma_backing(vma, addr);
			copy_from_user_page(vma, NULL, addr,
					    buf, (void *)backing, len);
			if (svm)
				up_read(&nommu_region_sem);
		} else {
			len = 0;
		}
	} else {
		len = 0;
	}

out:
	if (write)
		mmap_write_unlock(mm);
	else
		mmap_read_unlock(mm);

	return len;
}

/**
 * access_remote_vm - access another process' address space
 * @mm:		the mm_struct of the target address space
 * @addr:	start address to access
 * @buf:	source or destination buffer
 * @len:	number of bytes to transfer
 * @gup_flags:	flags modifying lookup behaviour
 *
 * The caller must hold a reference on @mm.
 */
int access_remote_vm(struct mm_struct *mm, unsigned long addr,
		void *buf, int len, unsigned int gup_flags)
{
	return __access_remote_vm(mm, addr, buf, len, gup_flags);
}

/*
 * Access another process' address space.
 * - source/target buffer must be kernel space
 */
int access_process_vm(struct task_struct *tsk, unsigned long addr, void *buf, int len,
		unsigned int gup_flags)
{
	struct mm_struct *mm;

	mm = get_task_mm(tsk);
	if (!mm)
		return 0;

	len = __access_remote_vm(mm, addr, buf, len, gup_flags);

	mmput(mm);
	return len;
}
EXPORT_SYMBOL_GPL(access_process_vm);

#ifdef CONFIG_SVM_USER_MAPPINGS
static int svm_copy_remote_string(struct mm_struct *mm, unsigned long source,
				  char *buffer, unsigned long length)
{
	struct svm_history *view;
	unsigned long canonical, done = 0;
	bool historical;
	int ret;

	mmap_assert_locked(mm);
	view = svm_allocator_history_get(svm_pagetable_allocator(mm->svm_pagetable));
	ret = svm_history_resolve(view, source, 1, &canonical);
	historical = !ret;
	if (ret == -ENOENT) {
		canonical = source;
	} else if (ret) {
		ret = -EFAULT;
		goto out;
	}
	while (done < length) {
		struct vm_area_struct *vma;
		struct vm_region *region;
		unsigned long address, old, size, resolved, backing, mapped, offset;
		const char *nul;
		unsigned long copied;

		if (check_add_overflow(canonical, done, &address) ||
		    check_add_overflow(source, done, &old)) {
			ret = -EFAULT;
			goto out;
		}
		vma = vma_lookup(mm, address);
		if (!vma || !(vma->vm_flags & VM_MAYREAD)) {
			/* Match the legacy truncation at the end of readable VMAs. */
			ret = -EFAULT;
			if (done) {
				buffer[done - 1] = '\0';
				ret = done - 1;
			}
			goto out;
		}
		if (vma->vm_flags & (VM_IO | VM_PFNMAP)) {
			ret = -EFAULT;
			goto out;
		}
		size = min(length - done, vma->vm_end - address);
		size = min(size, PAGE_SIZE - offset_in_page(address));
		/* Probe a page at a time; shrink only at a history boundary. */
		for (;;) {
			ret = svm_history_resolve(view, old, size, &resolved);
			if (historical ? !ret && resolved == address : ret == -ENOENT)
				break;
			if (size == 1) {
				ret = -EFAULT;
				goto out;
			}
			size = (size + 1) / 2;
		}
		down_read(&nommu_region_sem);
		region = vma->vm_region;
		if (!region || vma->vm_pgoff < region->vm_pgoff ||
		    check_shl_overflow(vma->vm_pgoff - region->vm_pgoff,
				       PAGE_SHIFT, &offset) ||
		    check_add_overflow(region->vm_start, offset, &backing) ||
		    check_add_overflow(backing, address - vma->vm_start, &backing) ||
		    backing < region->vm_start || backing >= region->vm_end ||
		    region->vm_end > region->vm_top || size > region->vm_end - backing) {
			up_read(&nommu_region_sem);
			ret = -EFAULT;
			goto out;
		}
		if (svm_user_address(mm, address)) {
			ret = svm_pagetable_lookup(mm->svm_pagetable, address, &mapped);
			if (ret || mapped != backing) {
				up_read(&nommu_region_sem);
				ret = -EFAULT;
				goto out;
			}
		} else if (historical || backing != address) {
			up_read(&nommu_region_sem);
			ret = -EFAULT;
			goto out;
		}
		nul = memchr((void *)backing, 0, size);
		copied = nul ? nul - (char *)backing : size;
		copied = min(copied, length - done - 1);
		memcpy(buffer + done, (void *)backing, copied);
		done += copied;
		buffer[done] = '\0';
		up_read(&nommu_region_sem);
		if (nul || done == length - 1) {
			ret = done;
			goto out;
		}
	}
	ret = done;
out:
	svm_history_put(view);
	return ret;
}
#endif

/*
 * Copy a string from another process's address space as given in mm.
 * If there is any error return -EFAULT.
 */
int __copy_remote_mm_str(struct mm_struct *mm, unsigned long addr,
		void *buf, int len, unsigned int gup_flags)
{
	unsigned long addr_end;
	struct vm_area_struct *vma;
	int ret = -EFAULT;

	if (len <= 0)
		return ret;
	*(char *)buf = '\0';
	if (mmap_read_lock_killable(mm))
		return ret;
	addr = untagged_addr_remote(mm, addr);
#ifdef CONFIG_SVM_USER_MAPPINGS
	if (svm_mmap_enabled(mm)) {
		ret = svm_copy_remote_string(mm, addr, buf, len);
		goto out;
	}
#endif
	/* Native NOMMU keeps its existing single-VMA string contract. */
	vma = find_vma(mm, addr);
	if (!vma || addr < vma->vm_start ||
	    check_add_overflow(addr, len, &addr_end))
		goto out;
	if (addr_end > vma->vm_end)
		len = vma->vm_end - addr;
	if (vma->vm_flags & VM_MAYREAD) {
		ret = strscpy(buf, (char *)addr, len);
		if (ret < 0)
			ret = len - 1;
	}
out:
	mmap_read_unlock(mm);
	return ret;
}

/**
 * nommu_shrink_inode_mappings - Shrink the shared mappings on an inode
 * @inode: The inode to check
 * @size: The current filesize of the inode
 * @newsize: The proposed filesize of the inode
 *
 * Check the shared mappings on an inode on behalf of a shrinking truncate to
 * make sure that any outstanding VMAs aren't broken and then shrink the
 * vm_regions that extend beyond so that do_mmap() doesn't
 * automatically grant mappings that are too large.
 */
int nommu_shrink_inode_mappings(struct inode *inode, size_t size,
				size_t newsize)
{
	struct vm_area_struct *vma;
	struct vm_region *region;
	pgoff_t low, high;
	size_t r_size, r_top;

	low = newsize >> PAGE_SHIFT;
	high = (size + PAGE_SIZE - 1) >> PAGE_SHIFT;

	down_write(&nommu_region_sem);
	i_mmap_lock_read(inode->i_mapping);

	/* search for VMAs that fall within the dead zone */
	mapping_rmap_tree_foreach(vma, inode->i_mapping, low, high) {
		/* found one - only interested if it's shared out of the page
		 * cache */
		if (vma->vm_flags & VM_SHARED) {
			i_mmap_unlock_read(inode->i_mapping);
			up_write(&nommu_region_sem);
			return -ETXTBSY; /* not quite true, but near enough */
		}
	}

	/* reduce any regions that overlap the dead zone - if in existence,
	 * these will be pointed to by VMAs that don't overlap the dead zone
	 *
	 * we don't check for any regions that start beyond the EOF as there
	 * shouldn't be any
	 */
	mapping_rmap_tree_foreach(vma, inode->i_mapping, 0, ULONG_MAX) {
		if (!(vma->vm_flags & VM_SHARED))
			continue;

		region = vma->vm_region;
		r_size = region->vm_top - region->vm_start;
		r_top = (region->vm_pgoff << PAGE_SHIFT) + r_size;

		if (r_top > newsize) {
			region->vm_top -= r_top - newsize;
			if (region->vm_end > region->vm_top)
				region->vm_end = region->vm_top;
		}
	}

	i_mmap_unlock_read(inode->i_mapping);
	up_write(&nommu_region_sem);
	return 0;
}

/*
 * Initialise sysctl_user_reserve_kbytes.
 *
 * This is intended to prevent a user from starting a single memory hogging
 * process, such that they cannot recover (kill the hog) in OVERCOMMIT_NEVER
 * mode.
 *
 * The default value is min(3% of free memory, 128MB)
 * 128MB is enough to recover with sshd/login, bash, and top/kill.
 */
static int __meminit init_user_reserve(void)
{
	unsigned long free_kbytes;

	free_kbytes = K(global_zone_page_state(NR_FREE_PAGES));

	sysctl_user_reserve_kbytes = min(free_kbytes / 32, 1UL << 17);
	return 0;
}
subsys_initcall(init_user_reserve);

/*
 * Initialise sysctl_admin_reserve_kbytes.
 *
 * The purpose of sysctl_admin_reserve_kbytes is to allow the sys admin
 * to log in and kill a memory hogging process.
 *
 * Systems with more than 256MB will reserve 8MB, enough to recover
 * with sshd, bash, and top in OVERCOMMIT_GUESS. Smaller systems will
 * only reserve 3% of free pages by default.
 */
static int __meminit init_admin_reserve(void)
{
	unsigned long free_kbytes;

	free_kbytes = K(global_zone_page_state(NR_FREE_PAGES));

	sysctl_admin_reserve_kbytes = min(free_kbytes / 32, 1UL << 13);
	return 0;
}
subsys_initcall(init_admin_reserve);

static struct svm_fork_group *svm_fork_find_group(struct svm_fork_plan *plan,
						  struct vm_area_struct *vma)
{
#ifdef CONFIG_SVM_USER_MAPPINGS
	unsigned int low = 0, high = plan ? plan->count : 0;
	u64 origin = vma->vm_region->svm_fork_origin;

	while (low < high) {
		unsigned int mid = low + (high - low) / 2;
		struct svm_fork_group *group = &plan->groups[mid];

		if (group->origin == origin)
			return group->copied && group->count > 1 ? group : NULL;
		if (group->origin < origin)
			low = mid + 1;
		else
			high = mid;
	}
#endif
	return NULL;
}

/* Copy live pieces, never bytes belonging to a hole in the parent's hull. */
static struct vm_region *svm_copy_group(struct mm_struct *mm,
					struct svm_fork_plan *plan,
					struct svm_fork_group *group)
{
#ifdef CONFIG_SVM_USER_MAPPINGS
	struct svm_allocator *allocator = svm_pagetable_allocator(mm->svm_pagetable);
#endif
	struct svm_fork_piece *pieces = &plan->pieces[group->first];
	struct vm_region *region;
	unsigned int i;
	bool executable = false;
	int ret = 0;

	region = svm_alloc_backing(pieces[0].vma, mm, group->length);
	if (IS_ERR(region))
		return region;
	region->vm_pgoff = group->pgoff;
	down_read(&nommu_region_sem);
	for (i = 0; i < group->count; i++) {
		struct svm_fork_piece *piece = &pieces[i];
		struct vm_area_struct *vma = piece->vma;
		unsigned long source, length = vma->vm_end - vma->vm_start;
		void *destination = (void *)(region->vm_start + piece->source - group->source);

		ret = svm_resolve_canonical_span(vma->vm_mm, vma->vm_start,
						 length, 0, false, &source);
		if (!ret && source != piece->source)
			ret = -ESTALE;
#ifdef CONFIG_SVM_USER_MAPPINGS
		if (!ret && allocator) {
			unsigned long canonical;

			ret = svm_allocator_resolve(allocator, source, length, &canonical);
			if (!ret && canonical != vma->vm_start)
				ret = -ESTALE;
		}
#endif
		if (ret)
			break;
		/* Region bookkeeping covers every view; VMA permissions stay separate. */
		region->vm_flags |= vma->vm_flags & VM_ACCESS_FLAGS;
		if (!(vma->vm_flags & VM_WIPEONFORK))
			memcpy(destination, (void *)source, length);
		executable |= vma->vm_flags & VM_EXEC;
	}
	up_read(&nommu_region_sem);
	if (ret) {
		svm_free_unpublished_region(region);
		return ERR_PTR(ret);
	}
	if (executable) {
		flush_icache_user_range(region->vm_start, region->vm_end);
		region->vm_icache_flushed = true;
	}
	return region;
}

/* Backends with write-fault recovery may share eligible private backing. */
static int svm_dup_vma(struct mm_struct *mm, struct vm_area_struct *vma,
		       struct svm_fork_plan *plan, bool eager_private,
		       unsigned long active_stack_start)
{
	VMA_ITERATOR(vmi, mm, vma->vm_start);
	struct vm_area_struct *new;
	struct vm_region *region;
	unsigned long length = vma->vm_end - vma->vm_start;
	bool shared = vma->vm_flags & VM_SHARED, cow, reused = false;
	bool shareable, live_sp_excluded;
	struct svm_fork_group *group = NULL;
	unsigned long irqflags;
	int ret;

	if (vma->vm_flags & VM_DONTCOPY)
		return 0;
	if (!svm_user_address(vma->vm_mm, vma->vm_start) ||
	    (vma->vm_flags & (VM_IO | VM_PFNMAP)) ||
	    (vma->vm_ops && vma->vm_ops != &vma_dummy_vm_ops &&
	     vma->vm_ops != &generic_file_vm_ops))
		return -EINVAL;
	if (fatal_signal_pending(current))
		return -EINTR;
	/* WIPEONFORK has priority over explicit sharing. */
	shared |= svm_share_fork(vma) || svm_relro_fork(vma);
	group = svm_fork_find_group(plan, vma);
	/* PA-relative GOT offsets require each multi-piece lineage to stay contiguous. */
	/* The child returns through this stack before it can service a fault. */
	shareable = !shared && !group && svm_vma_cow_shareable(vma);
	live_sp_excluded = !eager_private && active_stack_start &&
			   vma->vm_start == active_stack_start && shareable;
	cow = !eager_private && vma->vm_start != active_stack_start && shareable;
	new = vm_area_dup(vma);
	if (!new)
		return -ENOMEM;
	new->vm_mm = mm;
	vma_iter_config(&vmi, new->vm_start, new->vm_end);
	ret = vma_iter_prealloc(&vmi, new);
	if (ret)
		goto free_vma;
	region = vma->vm_region;
	if (!shared && !cow) {
		if (group) {
			reused = group->region;
			region = reused ? group->region : svm_copy_group(mm, plan, group);
		} else {
			region = svm_copy_backing(vma, mm, length);
		}
		if (IS_ERR(region)) {
			ret = PTR_ERR(region);
			goto free_iterator;
		}
		if (!group && (vma->vm_flags & VM_WIPEONFORK)) {
			memset((void *)region->vm_start, 0, length);
			if (vma->vm_flags & VM_EXEC)
				flush_icache_user_range(region->vm_start, region->vm_end);
		}
		svm_share_detach(new);
		vm_flags_clear(new, VM_SHARED | VM_MAYSHARE | VM_MAYOVERLAY);
		vm_flags_set(new, VM_MAPPED_COPY);
	}
	new->vm_region = region;
	if (cow)
		ret = svm_vma_fork_cow_map(new, vma);
	else
		ret = svm_vma_fork_map(new);
	if (ret)
		goto free_region;

	/* All allocating preparation is complete before COW publication. */
	down_write(&nommu_region_sem);
	if (cow) {
		local_irq_save(irqflags);
		if (!svm_vma_cow_revalidate(vma)) {
			ret = -EAGAIN;
			local_irq_restore(irqflags);
			up_write(&nommu_region_sem);
			svm_vma_unmap(new, new->vm_start, new->vm_end);
			goto free_region;
		}
		ret = svm_vma_set_cow(new, true);
		if (!ret)
			ret = svm_vma_set_cow(vma, true);
		if (!ret) {
			region->vm_usage++;
			svm_cow_mark_region(region);
		}
		local_irq_restore(irqflags);
		if (ret) {
			up_write(&nommu_region_sem);
			svm_vma_unmap(new, new->vm_start, new->vm_end);
			goto free_region;
		}
	} else if (shared || reused) {
		region->vm_usage++;
	} else {
		atomic_long_add((region->vm_top - region->vm_start) >> PAGE_SHIFT,
				&mmap_pages_allocated);
		add_nommu_region(region);
		if (group)
			group->region = region;
	}
	svm_cow_track_vma(new);
	if (live_sp_excluded)
		svm_cow_note_live_sp_exclusion();
	up_write(&nommu_region_sem);
	if (new->vm_file)
		get_file(new->vm_file);
	if (new->vm_ops && new->vm_ops->open)
		new->vm_ops->open(new);
	setup_vma_to_mm(new, mm);
	mm->map_count++;
	mm->total_vm += length >> PAGE_SHIFT;
	vma_iter_store_new(&vmi, new);
	return 0;

free_region:
	if (!shared && !cow && !reused)
		svm_free_unpublished_region(region);
free_iterator:
	vma_iter_free(&vmi);
free_vma:
	vm_area_free(new);
	return ret;
}

#ifdef CONFIG_ARM_SVM_TABLE_KUNIT_TEST
u64 nommu_svm_test_next_origin(u64 last)
{
	return svm_next_region_origin(last);
}

int nommu_svm_test_dup_vma(struct mm_struct *child, struct vm_area_struct *parent,
			   struct svm_fork_plan *plan)
{
	mmap_assert_write_locked(child);
	mmap_assert_write_locked(parent->vm_mm);
	return svm_dup_vma(child, parent, plan, false, 0);
}
#endif

int dup_mmap(struct mm_struct *mm, struct mm_struct *oldmm,
	     unsigned long child_stack)
{
	VMA_ITERATOR(vmi, oldmm, 0);
	struct svm_fork_plan *plan = NULL;
	struct vm_area_struct *vma;
	bool eager_private = false;
	unsigned long active_stack_start = 0;
	int ret = 0;

#ifdef CONFIG_UML_SVM_TABLE_KUNIT_TEST
	svm_share_test_lock_hook(oldmm, SVM_SHARE_TEST_FORK, false);
#endif
	mmap_write_lock(oldmm);
#ifdef CONFIG_UML_SVM_TABLE_KUNIT_TEST
	svm_share_test_lock_hook(oldmm, SVM_SHARE_TEST_FORK, true);
#endif
	dup_mm_exe_file(mm, oldmm);
	if (!svm_fork_enabled(oldmm)) {
		/* Never publish an empty child mm for an active SVM runtime. */
		if (svm_mmap_enabled(oldmm))
			ret = -EINVAL;
		goto out;
	}
	mmap_write_lock_nested(mm, SINGLE_DEPTH_NESTING);
#ifdef CONFIG_ARM_SVM_TABLE
	if (child_stack) {
		unsigned long va, pa;

		/* The supplied SP is just past its first hardware frame. */
		if (!IS_ALIGNED(child_stack, sizeof(u32))) {
			ret = -EINVAL;
			goto unlock_child;
		}
		down_read(&nommu_region_sem);
		ret = svm_resolve_source_span(oldmm, child_stack - 1, 1,
					      VM_READ | VM_WRITE, false, &va, &pa);
		if (!ret) {
			vma = vma_lookup(oldmm, va);
			if (!vma || (vma->vm_flags &
			    (VM_DONTCOPY | VM_WIPEONFORK | VM_SHARED)) ||
			    svm_share_fork(vma))
				ret = -EOPNOTSUPP;
			else
				active_stack_start = vma->vm_start;
		}
		up_read(&nommu_region_sem);
		if (ret)
			goto unlock_child;
	} else {
		/* An inherited SP needs its frame records in the child copy. */
		down_read(&nommu_region_sem);
		ret = arm_svm_fork_eager_stack_locked(oldmm, task_pt_regs(current),
						      &active_stack_start);
		up_read(&nommu_region_sem);
		if (ret)
			goto unlock_child;
	}
	/* A sibling may return to a stack that is not current's active stack. */
	/*
	 * A zero start after a successful inherited-stack preflight means
	 * that the live split-stack chain crosses VMA boundaries.  Copy all
	 * private mappings eagerly so no inherited segment can remain COW.
	 */
	eager_private = !child_stack && !active_stack_start;
	eager_private |= atomic_read(&oldmm->mm_users) > 1;
	if (eager_private) {
		for_each_vma(vmi, vma) {
			if (!(vma->vm_flags & VM_WRITE) ||
			    (vma->vm_flags & VM_SHARED) ||
			    !svm_user_address(oldmm, vma->vm_start))
				continue;
			ret = nommu_svm_prepare_write(vma, false);
			if (ret)
				goto unlock_child;
		}
		vma_iter_init(&vmi, oldmm, 0);
	}
#endif
#ifdef CONFIG_UML_SVM_TABLE
	/* The child returns through its inherited stack before it can fault. */
	if (oldmm == current->mm) {
		unsigned long stack = child_stack ?: current_user_stack_pointer();

		down_read(&nommu_region_sem);
		vma = stack ? vma_lookup(oldmm, stack - 1) : NULL;
		if (vma)
			active_stack_start = vma->vm_start;
		else
			eager_private = true;
		up_read(&nommu_region_sem);
	}
#endif
	ret = svm_fork_prepare_mm(mm, oldmm, &plan);
	if (ret)
		goto unlock_child;
	mm->total_vm = 0;
	for_each_vma(vmi, vma) {
		ret = svm_dup_vma(mm, vma, plan, eager_private,
				      active_stack_start);
		if (ret)
			break;
	}
	if (!ret)
		ret = svm_fork_clone_metadata(mm, oldmm);
unlock_child:
	svm_fork_plan_destroy(plan);
	mmap_write_unlock(mm);
out:
	mmap_write_unlock(oldmm);
	return ret;
}
