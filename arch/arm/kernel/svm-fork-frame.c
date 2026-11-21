// SPDX-License-Identifier: GPL-2.0-only
/* Validate and stage declared ARM private-fork frame records. */
#include <linux/errno.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/overflow.h>
#include <linux/sched/task.h>
#include <linux/sched/task_stack.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/svm_mmap.h>
#include <linux/svm_registry.h>
#include <linux/svm_share.h>
#include <asm/opcodes.h>
#include <asm/svm_fork.h>
#include <asm/unistd.h>

#define ARM_SVM_STUB_SIZE 36UL
#define ARM_SVM_RECORD_SIZE 12UL

int arm_svm_fork_eager_stack_locked(struct mm_struct *mm,
				    const struct pt_regs *regs,
				    unsigned long *vma_start)
{
	struct vm_area_struct *first = NULL, *vma;
	unsigned long source, va, pa, size, scratch;
	bool split_stack = false;
	unsigned int i;
	int ret;

	if (!mm || !regs || !vma_start || !mm->svm_pagetable ||
	    !thumb_mode(regs) || !IS_ALIGNED(regs->ARM_sp, 4))
		return -EINVAL;
	mmap_assert_write_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	*vma_start = 0;
	scratch = 32 + (regs->ARM_sp & 4);
	if (check_sub_overflow(regs->ARM_sp, scratch, &source))
		return -EFAULT;
	for (i = 0; i < ARM_SVM_FORK_MAX_RECORDS; i++) {
		if (!IS_ALIGNED(source, sizeof(u32)))
			return -EINVAL;
		size = i ? ARM_SVM_RECORD_SIZE : scratch + ARM_SVM_STUB_SIZE;
		if (!i) {
			ret = svm_resolve_current_backing_span(mm, source, size,
							       &va);
			if (!ret)
				ret = svm_resolve_canonical_span(mm, va, size,
								 VM_READ | VM_WRITE,
								 true, &pa);
		} else {
			ret = svm_resolve_source_span(mm, source, size,
						      VM_READ | VM_WRITE,
						      true, &va, &pa);
		}
		if (ret)
			return ret;
		if (!IS_ALIGNED(va, sizeof(u32)) ||
		    !IS_ALIGNED(pa, sizeof(u32)))
			return -EINVAL;
		vma = vma_lookup(mm, va);
		if (!vma || size > vma->vm_end - va)
			return -EOPNOTSUPP;
		if (vma->vm_flags & (VM_DONTCOPY | VM_WIPEONFORK) ||
		    svm_share_fork(vma))
			return -EOPNOTSUPP;
		if (!first)
			first = vma;
		else if (vma != first)
			split_stack = true;
		/* Eager child copying cannot make a prior parent COW stack writable. */
		if (svm_vma_cow(vma, vma->vm_start))
			return -EOPNOTSUPP;
		if (!i) {
			pa += scratch;
			if (READ_ONCE(*(u32 *)pa) != regs->ARM_ip)
				return -EPROTO;
		}
		source = READ_ONCE(*(u32 *)pa);
		if (!source) {
			/*
			 * A split stack spans more than one VMA.  Its complete
			 * inherited chain must be copied before the child runs.
			 */
			*vma_start = split_stack ? 0 : first->vm_start;
			return 0;
		}
	}
	return -ELOOP;
}

struct arm_svm_frame_span {
	unsigned long va;
	unsigned long pa;
	unsigned long size;
};

struct arm_svm_frame_write {
	unsigned long va;
	unsigned long pa;
	u32 words[3];
	struct arm_svm_frame_span code;
};

struct arm_svm_fork_plan {
	struct task_struct *child;
	unsigned long sp, ip;
	struct arm_svm_frame_span entry_code;
	struct arm_svm_frame_span pc_code;
	unsigned long hardware_size;
	unsigned int count;
	bool staged;
	struct arm_svm_frame_write records[ARM_SVM_FORK_MAX_RECORDS];
};

/* Exact instruction halfwords witnessed in the target svm_fork_entry.os. */
static const u16 arm_svm_fork_code[] = {
	0xe92d, 0x0d70, 0xb083, 0x9700, 0xf8cd, 0xe008, 0xf8d9, 0xe00c,
	0xf8cd, 0xe004, 0x46bc, 0xf04f, 0x0702, 0xdf00, 0x4667, 0xf8dd,
	0xe004, 0xf8c9, 0xe00c, 0xf8dd, 0xe008, 0xb003, 0xe8bd, 0x0d70,
	0x4770,
};

static const u16 arm_svm_clone5_code[] = {
	0xe92d, 0x0d70, 0xb083, 0x9700, 0xf8cd, 0xe008, 0xf8d9, 0xe00c,
	0xf8cd, 0xe004, 0x9c09, 0x46bc, 0xf04f, 0x0778, 0xdf00, 0x4667,
	0xf8dd, 0xe004, 0xf8c9, 0xe00c, 0xf8dd, 0xe008, 0xb003, 0xe8bd,
	0x0d70, 0x4770,
};

int arm_svm_validate_fork_entry(unsigned int kind, unsigned long va,
				const void *bytes, size_t size,
				 unsigned long *continuation)
{
	const u16 *expected;
	unsigned long expected_size, offset;
	unsigned int i;

	static_assert(ARM_SVM_FORK_ENTRY_FORK == PR_SVM_FORK_ENTRY_FORK);
	static_assert(ARM_SVM_FORK_ENTRY_CLONE5 == PR_SVM_FORK_ENTRY_CLONE5);
	switch (kind) {
	case ARM_SVM_FORK_ENTRY_FORK:
		expected = arm_svm_fork_code;
		expected_size = sizeof(arm_svm_fork_code);
		offset = ARM_SVM_FORK_ENTRY_CONTINUATION_OFFSET;
		break;
	case ARM_SVM_FORK_ENTRY_CLONE5:
		expected = arm_svm_clone5_code;
		expected_size = sizeof(arm_svm_clone5_code);
		offset = ARM_SVM_CLONE5_ENTRY_CONTINUATION_OFFSET;
		break;
	default:
		return -EOPNOTSUPP;
	}
	if (!bytes || !continuation || !IS_ALIGNED(va, 2) || size != expected_size ||
	    check_add_overflow(va, offset, continuation))
		return -EINVAL;
	for (i = 0; i < size / sizeof(*expected); i++) {
		u16 word;

		memcpy(&word, bytes + i * sizeof(word), sizeof(word));
		if (__mem_to_opcode_thumb16(word) != expected[i])
			return -EPROTO;
	}
	return 0;
}

int arm_svm_fork_plan_alloc(struct arm_svm_fork_plan **out)
{
	if (!out)
		return -EINVAL;
	*out = kzalloc_obj(struct arm_svm_fork_plan);
	return *out ? 0 : -ENOMEM;
}

void arm_svm_fork_plan_free(struct arm_svm_fork_plan *plan)
{
	kfree(plan);
}

static int arm_svm_frame_code(struct mm_struct *mm, unsigned long source,
			      struct arm_svm_frame_span *span)
{
	u16 first;
	int ret;

	span->size = 0;
	if (!IS_ALIGNED(source, 2))
		return -EINVAL;
	ret = svm_resolve_source_span(mm, source, 2, VM_EXEC, false,
				      &span->va, &span->pa);
	if (ret)
		return ret;
	memcpy(&first, (void *)span->pa, sizeof(first));
	if (__mem_to_opcode_thumb16(first) >= 0xe800) {
		ret = svm_resolve_source_span(mm, source, 4, VM_EXEC, false,
					      &span->va, &span->pa);
		if (ret)
			return ret;
		span->size = 4;
	} else {
		span->size = 2;
	}
	return 0;
}

static int arm_svm_frame_entry(struct mm_struct *mm, const struct pt_regs *regs,
			       const struct arm_svm_fork_entry *entry,
			       struct arm_svm_fork_plan *plan)
{
	unsigned long offset, size, va, pa, continuation;
	u16 code[ARRAY_SIZE(arm_svm_clone5_code)];
	int ret;

	switch (entry->kind) {
	case ARM_SVM_FORK_ENTRY_FORK:
		size = sizeof(arm_svm_fork_code);
		offset = ARM_SVM_FORK_ENTRY_CONTINUATION_OFFSET;
		if (regs->ARM_r7 != __NR_fork)
			return -EPROTO;
		break;
	case ARM_SVM_FORK_ENTRY_CLONE5:
		size = sizeof(arm_svm_clone5_code);
		offset = ARM_SVM_CLONE5_ENTRY_CONTINUATION_OFFSET;
		if (regs->ARM_r7 != __NR_clone)
			return -EPROTO;
		break;
	default:
		return -EOPNOTSUPP;
	}
	if (!IS_ALIGNED(entry->entry_va, 2) ||
	    !svm_user_address(mm, entry->entry_va) ||
	    check_add_overflow(entry->entry_va, offset, &continuation) ||
	    continuation != entry->continuation_va)
		return -EINVAL;
	ret = arm_svm_frame_code(mm, regs->ARM_pc & ~1UL, &plan->pc_code);
	if (ret)
		return ret;
	if (plan->pc_code.va != continuation)
		return -EPROTO;
	ret = svm_resolve_source_span(mm, entry->entry_va, size, VM_EXEC,
				      false, &va, &pa);
	if (ret)
		return ret;
	/* The registered descriptor is canonical, not another opaque source. */
	if (va != entry->entry_va)
		return -EPROTO;
	plan->entry_code = (struct arm_svm_frame_span) { va, pa, size };
	memcpy(code, (void *)pa, size);
	return arm_svm_validate_fork_entry(entry->kind, entry->entry_va,
					  code, size, &continuation);
}

static bool arm_svm_frame_overlap(unsigned long first, unsigned long size,
				  unsigned long other, unsigned long other_size)
{
	return first < other + other_size && other < first + size;
}

static bool arm_svm_frame_spans_overlap(const struct arm_svm_frame_span *a,
					const struct arm_svm_frame_span *b)
{
	return a->size && b->size &&
	       (arm_svm_frame_overlap(a->va, a->size, b->va, b->size) ||
		arm_svm_frame_overlap(a->pa, a->size, b->pa, b->size));
}

static struct arm_svm_frame_span
arm_svm_frame_record_span(const struct arm_svm_fork_plan *plan, unsigned int i)
{
	const struct arm_svm_frame_write *record = &plan->records[i];
	struct arm_svm_frame_span span = { record->va, record->pa, ARM_SVM_RECORD_SIZE };

	if (!i) {
		span.va -= plan->hardware_size;
		span.pa -= plan->hardware_size;
		span.size = plan->hardware_size + ARM_SVM_STUB_SIZE;
	}
	return span;
}

static int arm_svm_frame_check_code(const struct arm_svm_fork_plan *plan,
				    const struct arm_svm_frame_span *span)
{
	unsigned int i;

	if (arm_svm_frame_spans_overlap(span, &plan->entry_code) ||
	    arm_svm_frame_spans_overlap(span, &plan->pc_code))
		return -EINVAL;
	for (i = 0; i < plan->count; i++)
		if (arm_svm_frame_spans_overlap(span, &plan->records[i].code))
			return -EINVAL;
	return 0;
}

static int arm_svm_frame_add(struct arm_svm_fork_plan *plan, unsigned long va,
			     unsigned long pa)
{
	unsigned int i;

	for (i = 0; i < plan->count; i++) {
		struct arm_svm_frame_write *record = &plan->records[i];
		unsigned long size = i ? ARM_SVM_RECORD_SIZE : ARM_SVM_STUB_SIZE;
		unsigned long start_va = record->va, start_pa = record->pa;

		if (!i) {
			unsigned long hardware_size = plan->hardware_size;

			/* Slow exception return overwrites the hardware frame below SP. */
			start_va -= hardware_size;
			start_pa -= hardware_size;
			size += hardware_size;
		}
		if (record->va == va)
			return -ELOOP;
		if (arm_svm_frame_overlap(va, ARM_SVM_RECORD_SIZE, start_va, size) ||
		    arm_svm_frame_overlap(pa, ARM_SVM_RECORD_SIZE, start_pa, size))
			return -EINVAL;
	}
	if (plan->count == ARM_SVM_FORK_MAX_RECORDS)
		return -E2BIG;
	plan->records[plan->count].va = va;
	plan->records[plan->count].pa = pa;
	plan->count++;
	return 0;
}

static int arm_svm_frame_words(struct mm_struct *mm, unsigned long *source,
			       struct arm_svm_frame_write *record)
{
	unsigned long va, pa;
	u32 original[3];
	int ret;

	record->code.size = 0;
	memcpy(original, (void *)record->pa, sizeof(original));
	memcpy(record->words, original, sizeof(original));
	*source = original[0];
	if (original[0]) {
		ret = svm_resolve_source_span(mm, original[0], ARM_SVM_RECORD_SIZE,
					      VM_READ | VM_WRITE, true, &va, &pa);
		if (ret)
			return ret;
		record->words[0] = pa;
	}
	if (original[1]) {
		ret = svm_resolve_source_span(mm, original[1], sizeof(u32), VM_READ,
					      false, &va, &pa);
		if (ret)
			return ret;
		record->words[1] = pa;
	}
	if (!original[2])
		return original[0] ? -EPROTO : 0;
	if (!(original[2] & 1))
		return -EPROTO;
	ret = arm_svm_frame_code(mm, original[2] & ~1UL, &record->code);
	if (!ret)
		record->words[2] = record->code.pa | 1;
	return ret;
}

int arm_svm_fork_stage_frames_locked(struct task_struct *child,
				     const struct kernel_clone_args *args,
				     const struct arm_svm_fork_entry *entry,
				     struct arm_svm_fork_plan *plan)
{
	struct mm_struct *mm = child->mm;
	struct pt_regs *regs = task_pt_regs(child);
	unsigned long source, start, va, pa, hardware_size;
	unsigned int i;
	int ret;

	if (!plan)
		return -EINVAL;
	plan->staged = false;
	plan->count = 0;
	if (!mm || !mm->svm_pagetable || mm->svm_abi_era != 2 ||
	    mm->svm_runtime_ready || !args)
		return -EINVAL;
	mmap_assert_write_locked(mm);
	lockdep_assert_held(&nommu_region_sem);
	if ((!entry && !args->stack) || args->fn || (args->flags & CLONE_VM))
		return -EOPNOTSUPP;
	if (!thumb_mode(regs) || !IS_ALIGNED(regs->ARM_sp, 4))
		return -EINVAL;
	hardware_size = 32 + (regs->ARM_sp & 4);
	if (args->stack) {
		/* A new stack has no inherited frame records to rewrite. */
		ret = arm_svm_frame_code(mm, regs->ARM_pc & ~1UL,
					 &plan->pc_code);
		if (ret)
			return ret;
		if (check_sub_overflow(regs->ARM_sp, hardware_size, &start))
			return -EFAULT;
		ret = svm_resolve_source_span(mm, start, hardware_size,
					      VM_READ | VM_WRITE, true,
					      &va, &pa);
		if (ret)
			return ret;
		plan->sp = pa + hardware_size;
		plan->ip = regs->ARM_ip;
		plan->child = child;
		plan->staged = true;
		return 0;
	}
	ret = arm_svm_frame_entry(mm, regs, entry, plan);
	if (ret)
		return ret;
	plan->hardware_size = hardware_size;
	if (check_sub_overflow(regs->ARM_sp, hardware_size, &start))
		return -EFAULT;
	ret = svm_resolve_source_span(mm, start, hardware_size + ARM_SVM_STUB_SIZE,
				      VM_READ | VM_WRITE, true, &va, &pa);
	if (ret)
		return ret;
	va += hardware_size;
	pa += hardware_size;
	plan->sp = pa;
	if (READ_ONCE(*(u32 *)pa) != regs->ARM_ip)
		return -EPROTO;
	for (;;) {
		if (!IS_ALIGNED(va, 4) || !IS_ALIGNED(pa, 4))
			return -EINVAL;
		ret = arm_svm_frame_add(plan, va, pa);
		if (ret)
			return ret;
		ret = arm_svm_frame_words(mm, &source, &plan->records[plan->count - 1]);
		if (ret)
			return ret;
		if (!source)
			break;
		ret = svm_resolve_source_span(mm, source, ARM_SVM_RECORD_SIZE,
					      VM_READ | VM_WRITE, true, &va, &pa);
		if (ret)
			return ret;
	}
	/* Retain every validated code span before checking possible write aliases. */
	for (i = 0; i < plan->count; i++) {
		struct arm_svm_frame_span span = arm_svm_frame_record_span(plan, i);

		ret = arm_svm_frame_check_code(plan, &span);
		if (ret)
			return ret;
	}
	plan->ip = plan->records[0].words[0];
	plan->child = child;
	plan->staged = true;
	return 0;
}

/* Data reservations exclude code so independent executable reads may alias. */
int arm_svm_fork_check_frame_data_span_locked(struct task_struct *child,
					      struct arm_svm_fork_plan *plan,
					      unsigned long va, unsigned long pa,
					      unsigned long size)
{
	struct arm_svm_frame_span span = { va, pa, size };
	unsigned long end;
	unsigned int i;

	if (!plan || !plan->staged || plan->child != child || !size ||
	    check_add_overflow(va, size, &end) ||
	    check_add_overflow(pa, size, &end))
		return -EINVAL;
	mmap_assert_write_locked(child->mm);
	lockdep_assert_held(&nommu_region_sem);
	for (i = 0; i < plan->count; i++) {
		struct arm_svm_frame_span record = arm_svm_frame_record_span(plan, i);

		if (arm_svm_frame_spans_overlap(&span, &record))
			return -EINVAL;
	}
	return 0;
}

/*
 * Protect every validated executable span and the first full entry stub plus
 * exception-return scratch. Commit writes only 12 bytes per frame record.
 */
int arm_svm_fork_check_frame_span_locked(struct task_struct *child,
					 struct arm_svm_fork_plan *plan,
					 unsigned long va, unsigned long pa,
					 unsigned long size)
{
	struct arm_svm_frame_span span = { va, pa, size };
	int ret;

	ret = arm_svm_fork_check_frame_data_span_locked(child, plan, va, pa, size);
	return ret ?: arm_svm_frame_check_code(plan, &span);
}

void arm_svm_fork_commit_frames_locked(struct task_struct *child,
				       struct arm_svm_fork_plan *plan)
{
	struct pt_regs *regs = task_pt_regs(child);
	unsigned int i;

	if (!plan || !plan->staged || plan->child != child)
		return;
	mmap_assert_write_locked(child->mm);
	lockdep_assert_held(&nommu_region_sem);
	for (i = 0; i < plan->count; i++)
		memcpy((void *)plan->records[i].pa, plan->records[i].words,
		       ARM_SVM_RECORD_SIZE);
	regs->ARM_pc = plan->pc_code.pa;
	regs->ARM_sp = plan->sp;
	regs->ARM_ip = plan->ip;
	plan->staged = false;
}
