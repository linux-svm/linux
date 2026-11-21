// SPDX-License-Identifier: GPL-2.0
/*
 * PR_SVM_PIN_SPAN / PR_SVM_UNPIN_SPAN: keep the pages behind a user range
 * where they are, for as long as user code holds their physical addresses.
 *
 * User code reaches memory through PAs it translated earlier, so a page the
 * kernel moves under it leaves a stale PA behind.  The generic mm already
 * leaves a pinned page alone (pin_user_pages(FOLL_LONGTERM)):
 *   - fork copies a pinned anonymous page to the child at once instead of
 *     sharing it copy-on-write (folio_needs_cow_for_dma()), so the pinning
 *     process keeps its PA and no later first write moves it;
 *   - migration, compaction, KSM and reclaim skip a page with a pin.
 * Uses: the TCB and static TLS that r9 addresses by PA (FDPIC = PA(TLS)),
 * and later any range compiled code wants kept still (design note §13).
 *
 * No physical contiguity is asked for: the PA returned is that of @va; a
 * caller that addresses past the end of its page by PA must keep the range
 * within one page.
 *
 * A pin belongs to the mm.  At fork the child pins the same ranges again
 * (its copies), so they stay put across its own forks; the pins go with
 * the mm.
 */
#include <linux/mm.h>
#include <linux/overflow.h>
#include <linux/prctl.h>
#include <linux/slab.h>
#include <linux/svm.h>
#include <linux/svm_pin.h>
#include <linux/uaccess.h>

#define SVM_PIN_ENTRY_FREE	0
#define SVM_PIN_ENTRY_LIVE	2

typedef typeof(((struct mm_struct *)NULL)->svm_pin_table.entries[0]) svm_pin_entry_t;

/* The pages [*first, *first + *nr pages) that cover [va, va + len). */
static int svm_pin_pages_of(unsigned long va, unsigned long len,
			    unsigned long *first, unsigned int *nr)
{
	unsigned long last, end;

	if (!len || check_add_overflow(va, len - 1, &last) ||
	    check_add_overflow(last | ~PAGE_MASK, 1UL, &end) || !end)
		return -EINVAL;
	*first = va & PAGE_MASK;
	if ((end - *first) >> PAGE_SHIFT > UINT_MAX)
		return -EINVAL;
	*nr = (end - *first) >> PAGE_SHIFT;
	return 0;
}

static void svm_pin_entry_release(svm_pin_entry_t *e)
{
	if (e->pages) {
		unpin_user_pages(e->pages, e->nr_pages);
		kfree(e->pages);
	}
	memset(e, 0, sizeof(*e));
}

/* Pin [va, va + len) of @mm into @e.  mmap_lock held for read. */
static int svm_pin_entry_fill(struct mm_struct *mm, svm_pin_entry_t *e,
			      unsigned long va, unsigned long len)
{
	unsigned long first;
	unsigned int nr;
	long pinned;
	int ret;

	ret = svm_pin_pages_of(va, len, &first, &nr);
	if (ret)
		return ret;
	e->pages = kcalloc(nr, sizeof(*e->pages), GFP_KERNEL);
	if (!e->pages)
		return -ENOMEM;
	/* FOLL_WRITE unshares a copy-on-write page first: the pin is on ours. */
	pinned = pin_user_pages_mm(mm, first, nr, FOLL_WRITE | FOLL_LONGTERM,
				   e->pages);
	if (pinned != nr) {
		if (pinned > 0)
			unpin_user_pages(e->pages, pinned);
		kfree(e->pages);
		e->pages = NULL;
		return pinned < 0 ? pinned : -EFAULT;
	}
	e->va = va;
	e->len = len;
	e->first_off = va - first;
	e->nr_pages = nr;
	return 0;
}

static svm_pin_entry_t *svm_pin_free_entry(struct mm_struct *mm)
{
	unsigned int i;

	for (i = 0; i < SVM_PIN_TABLE_MAX; i++)
		if (mm->svm_pin_table.entries[i].state == SVM_PIN_ENTRY_FREE)
			return &mm->svm_pin_table.entries[i];
	return NULL;
}

static u32 svm_pin_new_token(struct mm_struct *mm)
{
	u32 token;
	unsigned int i;

again:
	token = ++mm->svm_pin_table.next_gen;
	if (!token)
		goto again;
	for (i = 0; i < SVM_PIN_TABLE_MAX; i++)
		if (mm->svm_pin_table.entries[i].state == SVM_PIN_ENTRY_LIVE &&
		    mm->svm_pin_table.entries[i].token == token)
			goto again;	/* at most SVM_PIN_TABLE_MAX rounds */
	return token;
}

int svm_pin_span(struct mm_struct *mm, unsigned long va, unsigned long len,
		 struct svm_pin_out __user *out)
{
	struct svm_pin_out result;
	svm_pin_entry_t *e;
	int ret;

	if (!mm || !out)
		return -EINVAL;
	if (mmap_write_lock_killable(mm))
		return -EINTR;
	e = svm_pin_free_entry(mm);
	ret = e ? svm_pin_entry_fill(mm, e, va, len) : -ENOMEM;
	if (!ret) {
		e->token = svm_pin_new_token(mm);
		e->state = SVM_PIN_ENTRY_LIVE;
		mm->svm_pin_table.live++;
		result.pa = page_to_phys(e->pages[0]) + e->first_off;
		result.token = e->token;
	}
	mmap_write_unlock(mm);
	if (ret)
		return ret;
	if (copy_to_user(out, &result, sizeof(result))) {
		svm_unpin_span(mm, result.token);
		return -EFAULT;
	}
	return 0;
}

int svm_unpin_span(struct mm_struct *mm, u32 token)
{
	unsigned int i;
	int ret = -EINVAL;

	if (!mm || !token)
		return -EINVAL;
	mmap_write_lock(mm);
	for (i = 0; i < SVM_PIN_TABLE_MAX; i++) {
		svm_pin_entry_t *e = &mm->svm_pin_table.entries[i];

		if (e->state == SVM_PIN_ENTRY_LIVE && e->token == token) {
			svm_pin_entry_release(e);
			mm->svm_pin_table.live--;
			ret = 0;
			break;
		}
	}
	mmap_write_unlock(mm);
	return ret;
}

/* The mm goes (__mmdrop()). */
void svm_pin_release_all(struct mm_struct *mm)
{
	unsigned int i;

	for (i = 0; i < SVM_PIN_TABLE_MAX; i++)
		if (mm->svm_pin_table.entries[i].state == SVM_PIN_ENTRY_LIVE)
			svm_pin_entry_release(&mm->svm_pin_table.entries[i]);
	mm->svm_pin_table.live = 0;
}

/*
 * End of dup_mmap(), both mmap_locks held for write: @mm holds the copies
 * of @oldmm's pinned pages (fork copied them, they were pinned).  Pin the
 * same ranges in @mm, under the same tokens.
 */
int svm_pin_dup_mmap(struct mm_struct *mm, struct mm_struct *oldmm)
{
	unsigned int i;
	int ret = 0;

	mmap_assert_write_locked(mm);
	mmap_assert_write_locked(oldmm);
	memset(&mm->svm_pin_table, 0, sizeof(mm->svm_pin_table));
	mm->svm_pin_table.next_gen = oldmm->svm_pin_table.next_gen;
	for (i = 0; i < SVM_PIN_TABLE_MAX; i++) {
		svm_pin_entry_t *parent = &oldmm->svm_pin_table.entries[i];
		svm_pin_entry_t *child = &mm->svm_pin_table.entries[i];

		if (parent->state != SVM_PIN_ENTRY_LIVE)
			continue;
		ret = svm_pin_entry_fill(mm, child, parent->va, parent->len);
		if (ret)
			break;
		child->token = parent->token;
		child->state = SVM_PIN_ENTRY_LIVE;
		mm->svm_pin_table.live++;
	}
	if (ret)
		svm_pin_release_all(mm);
	return ret;
}
