// SPDX-License-Identifier: GPL-2.0
/*
 * PMSAv8 MPU: the per-process MPU (CONFIG_ARM_MPU_TRANSPARENT_EXPAND).
 * Knows nothing of SVM.
 *
 * Its user says which physically contiguous ranges a process may access
 * with which rights (pmsav8_user_add() / _remove()); this file keeps
 * them as regions and the MPU holds as many as it has regions while the
 * task runs in user mode.  Its user today is SVM, which adds what the
 * user PTEs allow (pmsa-v8-svm.c); a plain NOMMU kernel could add its
 * vm_regions instead.
 *
 * A region is a range with one set of rights; ranges with equal rights that
 * are physically adjacent share one region.  Each mm keeps all its regions,
 * in a tree by physical address and in an LRU list; the first
 * mpu_max_regions of the LRU are what the hardware holds.  Regions are made
 * and removed only by add and remove.  The MemManage handler
 * (pmsa-v8-fault.c) only looks them up and moves one to the LRU head; what
 * no region covers is for SVM (pmsav8_svm_fault()).  A region that cannot
 * be allocated (GFP_ATOMIC) is missing until the range is added again.
 *
 * Add and remove run under the mm's PTE lock, as every user PTE store does
 * (v7-M has no split PTE locks, so that is mm->page_table_lock), and PTE
 * stores never come from interrupt context; regions are therefore allocated
 * with GFP_ATOMIC.  Lookup and reordering (touch, keep) also run in the
 * MemManage handler, which only a user-mode fault enters, and on the return
 * to user mode: a lock holder is never switched out halfway (v7-M is UP, and
 * a task switch happens only where kernel code sleeps or returns to user
 * mode, never at an IRQ exit into the kernel), so they never see a half
 * update.
 */

#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/pgtable.h>
#include <linux/rbtree.h>
#include <linux/sched.h>
#include <linux/sched/task_stack.h>
#include <linux/slab.h>

#include <asm/mpu.h>

#include "pmsa-v8.h"

/*
 * VM_{READ,WRITE,EXEC} -> RBAR AP and XN.  PMSAv8 has no execute-only
 * encoding, so PROT_EXEC alone is also PL0-readable.
 */
static const u32 pmsav8_protection_map[8] = {
	[VM_NONE]					= PMSAv8_AP_PL1RO_PL0NA|PMSAv8_BAR_XN,
	[VM_READ]					= PMSAv8_AP_PL1RO_PL0RO|PMSAv8_BAR_XN,
	[VM_WRITE]					= PMSAv8_AP_PL1RW_PL0RW|PMSAv8_BAR_XN,
	[VM_WRITE | VM_READ]				= PMSAv8_AP_PL1RW_PL0RW|PMSAv8_BAR_XN,
	[VM_EXEC]					= PMSAv8_AP_PL1RO_PL0RO,
	[VM_EXEC | VM_READ]				= PMSAv8_AP_PL1RO_PL0RO,
	/* D-115 strict W^X: fail safe to RW+XN if a W+X mapping reaches the map. */
	[VM_EXEC | VM_WRITE]				= PMSAv8_AP_PL1RW_PL0RW | PMSAv8_BAR_XN,
	[VM_EXEC | VM_WRITE | VM_READ]			= PMSAv8_AP_PL1RW_PL0RW | PMSAv8_BAR_XN,
};

/* Under the PTE lock: no sleeping allocation. */
static struct pmsav8_region *pmsav8_new(void)
{
	return kmalloc(sizeof(struct pmsav8_region), GFP_ATOMIC | __GFP_NOWARN);
}

/* A fork child's context is a copy of the parent's: never free from it. */
void pmsav8_user_init(struct mm_struct *mm)
{
	mm->context.pmsav8_region_tree = RB_ROOT;
	INIT_LIST_HEAD(&mm->context.pmsav8_region_lru);
	mm->context.pmsav8_regions_changed = true;
}

/* Free every region; the mm itself is freed next (__mmdrop()). */
void pmsav8_user_destroy(struct mm_struct *mm)
{
	struct pmsav8_region *r, *tmp;

	list_for_each_entry_safe(r, tmp, &mm->context.pmsav8_region_lru, lru_node)
		kfree(r);
}

/* The user table is the first mpu_max_regions regions of the mm's LRU list. */
static void pmsav8_user_build_table(struct mm_struct *mm,
				    struct pmsav8_hw_table *region_table)
{
	struct pmsav8_region *r;
	unsigned int idx = 0;

	if (!mm || !mpu_max_regions)
		return;

	list_for_each_entry(r, &mm->context.pmsav8_region_lru, lru_node) {
		if (idx >= mpu_max_regions)
			break;
		region_table->regs[idx++] = r->reg;
	}
	for (; idx < mpu_max_regions; idx++)
		region_table->regs[idx] = (struct pmsav8_region_reg) {0};
}

/* Equal attributes: the bits below the address in RBAR and RLAR. */
static bool pmsav8_same_attr(struct pmsav8_region_reg a,
			     struct pmsav8_region_reg b)
{
	return ((a.rbar ^ b.rbar) & (PMSAv8_MINALIGN - 1)) == 0 &&
	       ((a.rlar ^ b.rlar) & (PMSAv8_MINALIGN - 1)) == 0;
}

static struct pmsav8_region_reg pmsav8_make_reg(unsigned long pa,
						unsigned long len, u32 ap)
{
	struct pmsav8_region_reg reg;

	reg.rbar = ALIGN_DOWN(pa, PMSAv8_MINALIGN) | ap | PMSAv8_RGN_SHARED;
	reg.rlar = ((ALIGN(pa + len, PMSAv8_MINALIGN) - 1) &
		    ~(PMSAv8_MINALIGN - 1)) |
		   PMSAv8_LAR_IDX(PMSAv8_RGN_NORMAL) | PMSAv8_LAR_EN;
	return reg;
}

/*
 * Move @r to [lo, hi), keeping its attributes.  Both MINALIGN-aligned.  The
 * tree is keyed by lo, so the new range must keep @r between its neighbours.
 */
static void pmsav8_set_bounds(struct pmsav8_region *r, unsigned long lo,
			      unsigned long hi)
{
	r->reg.rbar = lo | (r->reg.rbar & (PMSAv8_MINALIGN - 1));
	r->reg.rlar = (hi - PMSAv8_MINALIGN) | (r->reg.rlar & (PMSAv8_MINALIGN - 1));
}

/* The region with the highest start <= @pa, whether it holds @pa or not. */
static struct pmsav8_region *pmsav8_floor(struct mm_struct *mm,
					  unsigned long pa)
{
	struct rb_node *n = mm->context.pmsav8_region_tree.rb_node;
	struct pmsav8_region *r, *best = NULL;

	while (n) {
		r = rb_entry(n, struct pmsav8_region, rb_node);
		if (pmsav8_region_start(r) <= pa) {
			best = r;
			n = n->rb_right;
		} else {
			n = n->rb_left;
		}
	}
	return best;
}

static struct pmsav8_region *pmsav8_find(struct mm_struct *mm,
					 unsigned long pa)
{
	struct pmsav8_region *r = pmsav8_floor(mm, pa);

	return r && pa < pmsav8_region_end(r) ? r : NULL;
}

static bool pmsav8_less(struct rb_node *a, const struct rb_node *b)
{
	return pmsav8_region_start(rb_entry(a, struct pmsav8_region, rb_node)) <
	       pmsav8_region_start(rb_entry(b, struct pmsav8_region, rb_node));
}

static void pmsav8_drop(struct mm_struct *mm, struct pmsav8_region *r)
{
	rb_erase(&r->rb_node, &mm->context.pmsav8_region_tree);
	list_del(&r->lru_node);
	kfree(r);
}

/*
 * The region of @mm that contains @pa, or NULL.  *@installed tells whether
 * it is among the regions the hardware holds now.
 */
struct pmsav8_region *pmsav8_user_lookup(struct mm_struct *mm,
					 unsigned long pa, bool *installed)
{
	struct pmsav8_region *r = pmsav8_find(mm, pa), *i;
	unsigned int idx = 0;

	*installed = false;
	if (!r)
		return NULL;
	list_for_each_entry(i, &mm->context.pmsav8_region_lru, lru_node) {
		if (idx++ >= mpu_max_regions)
			break;
		if (i == r) {
			*installed = true;
			break;
		}
	}
	return r;
}

/* LRU refill: @r goes to the head, so the next install programs it. */
void pmsav8_user_touch(struct mm_struct *mm, struct pmsav8_region *r)
{
	if (mm->context.pmsav8_region_lru.next != &r->lru_node) {
		list_move(&r->lru_node, &mm->context.pmsav8_region_lru);
		pmsav8_regions_mark_changed(mm);
	}
}

/*
 * User code of @mm may no longer access [pa, pa + len): each region that
 * holds part of it is shrunk at an edge, split in the middle, or removed.
 * A split that cannot get a region keeps only the lower part; the upper
 * one comes back by a fault.  Under the mm's PTE lock.
 */
void pmsav8_user_remove(struct mm_struct *mm, unsigned long pa,
			unsigned long len)
{
	unsigned long end = pa + len;
	struct pmsav8_region *r = pmsav8_floor(mm, pa), *n;
	struct rb_node *node, *next;
	bool changed = false;

	node = r ? &r->rb_node : rb_first(&mm->context.pmsav8_region_tree);
	for (; node; node = next) {
		unsigned long lo, hi;

		next = rb_next(node);
		r = rb_entry(node, struct pmsav8_region, rb_node);
		lo = pmsav8_region_start(r);
		hi = pmsav8_region_end(r);
		if (lo >= end)
			break;
		if (hi <= pa)
			continue;
		changed = true;
		if (lo < pa && hi > end) {
			n = pmsav8_new();
			if (n) {
				n->reg = r->reg;
				pmsav8_set_bounds(n, end, hi);
				rb_add(&n->rb_node, &mm->context.pmsav8_region_tree,
				       pmsav8_less);
				list_add(&n->lru_node, &r->lru_node);
			}
		}
		if (lo < pa)
			pmsav8_set_bounds(r, lo, pa);
		else if (hi > end)
			pmsav8_set_bounds(r, end, hi);
		else
			pmsav8_drop(mm, r);
	}
	if (changed)
		pmsav8_regions_mark_changed(mm);
}

/*
 * User code of @mm may access [pa, pa + len) with rights @vm (VM_*): the
 * range is taken out of any region that holds it, then becomes one region
 * at the LRU head, merged with a physically adjacent region of the same
 * attributes on either side.  False when no region could be allocated: the
 * range is then in no region.  Under the mm's PTE lock.
 */
bool pmsav8_user_add(struct mm_struct *mm, unsigned long pa,
		     unsigned long len, unsigned int vm)
{
	u32 ap = pmsav8_protection_map[vm & 7];
	struct pmsav8_region_reg reg = pmsav8_make_reg(pa, len, ap);
	struct pmsav8_region *left, *right, *r = NULL;
	unsigned long lo = pa, hi = pa + len;

	pmsav8_user_remove(mm, pa, len);

	left = lo ? pmsav8_find(mm, lo - 1) : NULL;
	right = pmsav8_find(mm, hi);
	if (left && pmsav8_same_attr(left->reg, reg)) {
		lo = pmsav8_region_start(left);
		rb_erase(&left->rb_node, &mm->context.pmsav8_region_tree);
		list_del(&left->lru_node);
		r = left;
	}
	if (right && pmsav8_same_attr(right->reg, reg)) {
		hi = pmsav8_region_end(right);
		rb_erase(&right->rb_node, &mm->context.pmsav8_region_tree);
		list_del(&right->lru_node);
		if (r)
			kfree(right);
		else
			r = right;
	}
	if (!r)
		r = pmsav8_new();
	if (r) {
		r->reg = pmsav8_make_reg(lo, hi - lo, ap);
		rb_add(&r->rb_node, &mm->context.pmsav8_region_tree, pmsav8_less);
		list_add(&r->lru_node, &mm->context.pmsav8_region_lru);
	}
	pmsav8_regions_mark_changed(mm);
	return r;
}


/*
 * Move the region that holds @pa among the installed ones, if there is one.
 * Nothing moves when it is installed already, so the table is not rebuilt
 * on every return.
 */
void pmsav8_user_keep(struct mm_struct *mm, unsigned long pa)
{
	struct pmsav8_region *r;
	bool installed;

	r = pmsav8_user_lookup(mm, pa, &installed);
	if (r && !installed)
		pmsav8_user_touch(mm, r);
}

/*
 * The regions under the user SP and PC stay installed (the original design's
 * MMFAR -> PC -> SP refresh).  Exception entry pushes its frame below SP and
 * has no handler to fix a fault there (MSTKERR); the return pops it there
 * (MUNSTKERR).  SP - 1 covers the whole frame: a split-stack segment keeps
 * BACKOFF (2048 bytes, libgcc morestack.S) below SP, so the frame (at most
 * 108 bytes) lies in SP's stack block, which is one region.  The PC's region
 * only saves the fetch fault that would otherwise follow.  SP first and PC
 * second leaves both installed.
 */
void pmsav8_user_keep_pc_sp(struct mm_struct *mm, struct pt_regs *regs)
{
	pmsav8_user_keep(mm, regs->ARM_sp - 1);
	pmsav8_user_keep(mm, regs->ARM_pc);
}

#ifdef CONFIG_SVM_DEBUG_MPU_READBACK
/* Debug only: a cache hit must equal a fresh build (a missed gen bump). */
static void pmsav8_check_cached_table(struct mm_struct *mm)
{
	struct pmsav8_hw_table fresh;
	bool stale;

	pmsav8_user_build_table(mm, &fresh);
	stale = memcmp(&fresh, &mm->context.pmsav8_hw_table,
		       mpu_max_regions * sizeof(fresh.regs[0]));
	pmsav8_readback_note_cache(stale);
	if (WARN_ONCE(stale, "mpu: stale cached user MPU table (pid=%d, comm=%s)\n",
		      current->pid, current->comm))
		mm->context.pmsav8_hw_table = fresh;
}
#else
static inline void pmsav8_check_cached_table(struct mm_struct *mm) { }
#endif

/*
 * Rebuild mm->context.pmsav8_hw_table only when the regions changed; always
 * write it to the MPU.  IRQs off, so that the test, the build and the install
 * are one step.
 */
void pmsav8_switch_to_user(struct mm_struct *mm)
{
	unsigned long flags;

	if (!mm) {
		pmsav8_switch_to_kernel();
		return;
	}

	local_irq_save(flags);
	/*
	 * PTE stores during the system call or fault put new regions at the
	 * LRU head and may have pushed the SP's out of the installed ones
	 * without any MemManage fault to bring it back.
	 */
	pmsav8_user_keep_pc_sp(mm, task_pt_regs(current));
	if (mm->context.pmsav8_regions_changed) {
		pmsav8_user_build_table(mm, &mm->context.pmsav8_hw_table);
		mm->context.pmsav8_regions_changed = false;
	} else {
		pmsav8_check_cached_table(mm);
	}
	pmsav8_switch_to(&mm->context.pmsav8_hw_table);
	local_irq_restore(flags);
	WRITE_ONCE(pmsav8_user_installed, 1);
}
