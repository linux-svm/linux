// SPDX-License-Identifier: GPL-2.0-only
/* Per-mm ownership of the SVM two-level table in SAS UML. */

#include <kunit/static_stub.h>
#include <kunit/visibility.h>
#include <linux/errno.h>
#include <linux/gfp.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/overflow.h>
#include <linux/pfn.h>
#include <linux/prctl.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <linux/svm_prctl.h>
#include <linux/svm_cow_stats.h>
#include <linux/svm_share.h>
#include <linux/uaccess.h>
#include <asm/mmu_context.h>
#include <asm/ptrace-abi.h>
#include <asm/svm_table.h>
#include <mem.h>
#include <nommu-svm.h>
#include <os.h>

static_assert(!(VM_UML_SVM_NATIVE_ALIAS & (VM_MAPPED_COPY | VM_MAYOVERLAY)));

struct uml_svm_table {
	struct svm_pagetable *pt;
	unsigned int next_slot;
	unsigned long *pages[SVM_PT_LEVEL_ENTRIES + 1];
};

/* CONFIG_SVM is single CPU, and user code runs in this host mm. */
static struct mm_struct *uml_svm_active_mm;
static unsigned int uml_svm_active_slots;
static unsigned long uml_svm_active_generation;

static void uml_svm_table_guard(void)
{
	int ret;

	ret = os_reserve_memory((void *)UM_NOMMU_SVM_TABLE_START,
				UM_NOMMU_SVM_TABLE_BYTES, 1);
	if (ret)
		panic("SVM: cannot guard table window: %d\n", ret);
	ret = os_reserve_memory((void *)UM_NOMMU_SVM_ALIAS_BASE, SVM_PT_SPAN, 1);
	if (ret)
		panic("SVM: cannot guard data alias window: %d\n", ret);
	uml_svm_active_mm = NULL;
	uml_svm_active_slots = 0;
}

static int uml_svm_data_activate(struct mm_struct *mm)
{
	VMA_ITERATOR(vmi, mm, UM_NOMMU_SVM_VA_BASE);

	struct vm_area_struct *vma;
	unsigned long backing, address, alias;
	unsigned long long offset;
	int fd, ret;

	for_each_vma_range(vmi, vma, UM_NOMMU_SVM_VA_BASE + SVM_PT_SPAN) {
		if (!svm_user_address(mm, vma->vm_start))
			continue;
		for (address = vma->vm_start; address < vma->vm_end; address += PAGE_SIZE) {
			ret = svm_pagetable_lookup(mm->svm_pagetable, address, &backing);
			if (ret)
				return ret;
			fd = phys_mapping(__pa(backing), &offset);
			if (fd < 0)
				return -EOPNOTSUPP;
			alias = address + SVM_PT_SPAN;
			ret = os_map_memory_file((void *)alias, fd, offset, PAGE_SIZE,
						 vma->vm_flags & VM_READ,
						 (vma->vm_flags & VM_WRITE) &&
						 !svm_vma_cow(vma, address),
						 vma->vm_flags & VM_EXEC);
			if (ret)
				return ret;
		}
	}
	return 0;
}

bool uml_svm_table_stale(struct mm_struct *mm)
{
	return mm && uml_svm_active_mm == mm && mm->svm_pagetable &&
		uml_svm_active_generation != svm_pagetable_generation(mm->svm_pagetable);
}

int uml_svm_table_activate_locked(struct mm_struct *mm)
{
	struct uml_svm_table *table = mm ? mm->context.svm_table : NULL;
	unsigned int slot;
	int fd, ret;
	unsigned long long offset;
	unsigned long generation = table ? svm_pagetable_generation(table->pt) : 0;

	if (mm)
		mmap_assert_locked(mm);

	if (uml_svm_active_mm == mm &&
	    (!table || (uml_svm_active_slots == table->next_slot &&
			uml_svm_active_generation == generation)))
		return 0;
	if (uml_svm_active_mm == mm && uml_svm_active_generation == generation) {
		/* A new leaf was allocated while the kernel handled a syscall. */
		slot = uml_svm_active_slots;
	} else {
		/* Clear old leaves, including slots absent from the next mm. */
		uml_svm_table_guard();
		slot = 0;
	}
	if (!table)
		return 0;
	for (; slot < table->next_slot; slot++) {
		fd = phys_mapping(__pa(table->pages[slot]), &offset);
		if (fd < 0) {
			ret = -EOPNOTSUPP;
			goto failed;
		}
		ret = os_map_memory_file((void *)(UM_NOMMU_SVM_TABLE_START +
						 slot * PAGE_SIZE), fd, offset,
						 PAGE_SIZE, 1, 0, 0);
		if (ret)
			goto failed;
	}
	ret = uml_svm_data_activate(mm);
	if (ret)
		goto failed;
	uml_svm_active_mm = mm;
	uml_svm_active_slots = table->next_slot;
	uml_svm_active_generation = generation;
	return 0;

failed:
	uml_svm_table_guard();
	return ret;
}

int uml_svm_table_activate(struct mm_struct *mm)
{
	int ret;

	/*
	 * A writer may schedule while changing VMAs and their table entries.
	 * Do not let a sibling return to user with that transaction unfinished.
	 */
	if (mm)
		mmap_read_lock(mm);
	ret = uml_svm_table_activate_locked(mm);
	if (mm)
		mmap_read_unlock(mm);
	return ret;
}

int uml_svm_cow_fault(struct mm_struct *mm, unsigned long address)
{
	struct vm_area_struct *vma;
	unsigned long va;
	int ret = 0;

	if (!mm || address < UM_NOMMU_SVM_ALIAS_BASE ||
	    address - UM_NOMMU_SVM_ALIAS_BASE >= SVM_PT_SPAN)
		return 0;
	va = uml_svm_alias_to_va(address);
	mmap_read_lock(mm);
	vma = vma_lookup(mm, va);
	if (!vma || !(vma->vm_flags & VM_WRITE) || !svm_vma_cow(vma, va))
		goto out;
	ret = nommu_svm_prepare_write(vma, false);
	if (!ret)
		ret = uml_svm_table_activate_locked(mm);
	if (!ret)
		ret = 1;
out:
	mmap_read_unlock(mm);
	return ret;
}

VISIBLE_IF_KUNIT void *uml_svm_table_alloc_page(void *context, unsigned long *user_addr)
{
	struct uml_svm_table *table = context;
	unsigned long page;

	KUNIT_STATIC_STUB_REDIRECT(uml_svm_table_alloc_page, context, user_addr);
	if (table->next_slot > SVM_PT_LEVEL_ENTRIES)
		return NULL;
	page = __get_free_page(GFP_KERNEL | __GFP_ZERO);
	if (!page)
		return NULL;
	table->pages[table->next_slot] = (void *)page;
	*user_addr = UM_NOMMU_SVM_TABLE_START +
		(table->next_slot++ << PAGE_SHIFT);
	return (void *)page;
}

static void uml_svm_table_free_page(void *context, void *page,
				    unsigned long user_addr)
{
	(void)context;
	(void)user_addr;
	free_page((unsigned long)page);
}

static unsigned long uml_svm_user_target(void *context, unsigned long va,
					 unsigned long backing)
{
	return va + SVM_PT_SPAN;
}

static const struct svm_pagetable_ops uml_svm_table_ops = {
	.allocate = uml_svm_table_alloc_page,
	.release = uml_svm_table_free_page,
	.user_target = uml_svm_user_target,
	.bootstrap_flags = VM_UML_SVM_NATIVE_ALIAS,
	.private_cow = true,
	.share_regions = true,
	.fork = true,
};

struct svm_pagetable *uml_svm_pagetable(struct mm_struct *mm)
{
	struct uml_svm_table *table;

	if (!mm)
		return NULL;
	table = mm->context.svm_table;
	return table ? table->pt : NULL;
}

static long uml_svm_put_user_word(struct mm_struct *mm,
				 struct svm_pagetable *pt, unsigned long value,
				 unsigned long user_address)
{
	struct vm_area_struct *vma;
	unsigned long user_last, phys, phys_last, permission_address = user_address;
	int ret;

	mmap_assert_locked(mm);
	user_address = uml_svm_alias_to_va(user_address);
	permission_address = user_address;
	if (check_add_overflow(user_address, sizeof(value) - 1, &user_last))
		return -EFAULT;
	if (user_address >= UM_NOMMU_SVM_VA_BASE) {
		if (svm_pagetable_lookup(pt, user_address, &phys) ||
		    svm_pagetable_lookup(pt, user_last, &phys_last))
			return -EFAULT;
	} else {
		phys = user_address;
		phys_last = user_last;
	}
	if (phys > ULONG_MAX - (sizeof(value) - 1) ||
	    phys_last != phys + sizeof(value) - 1)
		return -EFAULT;

	vma = find_vma(mm, permission_address);
	if ((!vma || permission_address < vma->vm_start) &&
	    !svm_pagetable_reverse_lookup(pt, phys, sizeof(value),
					  &permission_address))
		vma = find_vma(mm, permission_address);
	if (!vma || vma->vm_start > permission_address ||
	    permission_address >= vma->vm_end ||
	    sizeof(value) > vma->vm_end - permission_address || !(vma->vm_flags & VM_WRITE))
		return -EFAULT;
	ret = nommu_svm_prepare_write(vma, false);
	if (ret)
		return ret;
	if (svm_user_address(mm, permission_address)) {
		if (svm_pagetable_lookup(pt, permission_address, &phys) ||
		    svm_pagetable_lookup(pt, permission_address + sizeof(value) - 1,
					 &phys_last) || phys_last != phys + sizeof(value) - 1)
			return -EFAULT;
	}
	return put_user(value, (unsigned long __user *)phys) ? -EFAULT : 0;
}

long arch_svm_prctl(unsigned int option, unsigned long arg2,
		    unsigned long arg3, unsigned long arg4, unsigned long arg5)
{
	struct mm_struct *mm = current->mm;
	struct svm_pagetable *pt;
	struct vm_area_struct *vma;
	unsigned long va, size;
	long ret;

	if (!mm || !mm->svm_abi_era)
		return -EINVAL;
	pt = uml_svm_pagetable(mm);
	if (!pt)
		return -EINVAL;
	if (option == PR_SVM_SHARE_REGION) {
		unsigned long canonical = uml_svm_alias_to_va(arg2);

		if (arg2 && arg3 <= arg2)
			return -EINVAL;

		/* UML's converter produces this explicitly reserved user alias.
		 * Preserve the original span; never reinterpret an exclusive end.
		 */
		if (canonical != arg2 && arg3 > arg2)
			arg3 = canonical + (arg3 - arg2);
		return svm_share_request(mm, canonical, arg3, arg4, arg5);
	}
	if (option == PR_SVM_COW_STATS_CHECKPOINT)
		return svm_cow_stats_checkpoint(arg2, arg3, arg4, arg5);
	if (option == PR_SVM_INSTALL_L1_TLS) {
		unsigned long tp, address;

		if (arg3 || arg4 || arg5 ||
		    mm->svm_tcb_size < sizeof(unsigned long) ||
		    arg2 > mm->svm_tcb_size - sizeof(unsigned long) ||
		    !IS_ALIGNED(arg2, sizeof(unsigned long)))
			return -EINVAL;
		tp = current->thread.regs.regs.gp[FS_BASE / sizeof(unsigned long)];
		if (!tp || check_add_overflow(tp, arg2, &address) ||
		    !IS_ALIGNED(address, sizeof(unsigned long)))
			return -EFAULT;
		mmap_write_lock(mm);
		ret = uml_svm_put_user_word(mm, pt,
					   svm_pagetable_user_root(pt), address);
		if (!ret)
			WRITE_ONCE(mm->svm_runtime_ready, true);
		mmap_write_unlock(mm);
		return ret;
	}
	if (option == PR_GET_SVM_L1_TABLE) {
		if (arg3 || arg4 || arg5)
			return -EINVAL;
		mmap_read_lock(mm);
		ret = uml_svm_put_user_word(mm, pt,
					   svm_pagetable_user_root(pt), arg2);
		mmap_read_unlock(mm);
		return ret;
	}
	if (option != PR_SVM_PHYS2VIRT ||
	    (arg5 & ~(unsigned long)PR_SVM_PHYS2VIRT_CURRENT))
		return -EINVAL;
	size = arg3 ?: 1;
	mmap_read_lock(mm);
	if (arg5 & PR_SVM_PHYS2VIRT_CURRENT) {
		down_read(&nommu_region_sem);
		ret = svm_resolve_current_backing_span(mm, arg2, size, &va);
		up_read(&nommu_region_sem);
	} else {
		va = uml_svm_alias_to_va(arg2);
		if (va != arg2) {
			unsigned long backing;

			ret = svm_pagetable_lookup(pt, va, &backing);
		} else {
			ret = svm_pagetable_reverse_lookup(pt, arg2, size, &va);
		}
	}
	if (ret)
		goto out;
	vma = find_vma(mm, va);
	if (!vma || va < vma->vm_start || va >= vma->vm_end) {
		ret = -ENOENT;
		goto out;
	}
	if (vma->vm_flags & VM_UML_SVM_NATIVE_ALIAS) {
		/* Loader and pre-TLS allocations retain their original pointer ABI. */
		ret = -ENOENT;
		goto out;
	}
	if (size > vma->vm_end - va) {
		ret = -ERANGE;
		goto out;
	}
	ret = uml_svm_put_user_word(mm, pt, va, arg4);
out:
	mmap_read_unlock(mm);
	return ret;
}

int init_new_context(struct task_struct *task, struct mm_struct *mm)
{
	struct uml_svm_table *table;
	int ret;

	(void)task;
	table = kzalloc_obj(*table, GFP_KERNEL);
	if (!table)
		return -ENOMEM;
	ret = svm_pagetable_create(&uml_svm_table_ops, table,
				   UM_NOMMU_SVM_VA_BASE, &table->pt);
	if (ret) {
		kfree(table);
		return ret;
	}
	mm->context.svm_table = table;
	mm->svm_pagetable = table->pt;
	return 0;
}

void destroy_context(struct mm_struct *mm)
{
	struct uml_svm_table *table = mm->context.svm_table;

	if (!table)
		return;
	if (uml_svm_active_mm == mm)
		uml_svm_table_guard();
	mm->context.svm_table = NULL;
	mm->svm_pagetable = NULL;
	svm_pagetable_destroy(table->pt);
	kfree(table);
}
