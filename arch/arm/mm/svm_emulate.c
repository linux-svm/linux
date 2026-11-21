// SPDX-License-Identifier: GPL-2.0-only
/* Thumb fallback accesses use common SVM ownership, not unchecked PA stores. */
#include <linux/bitops.h>
#include <linux/errno.h>
#include <linux/mm.h>
#include <linux/mmap_lock.h>
#include <linux/overflow.h>
#include <linux/svm_cow_stats.h>
#include <linux/svm_mmap.h>
#include <linux/svm_pagetable.h>
#include <asm/barrier.h>
#include <asm/ptrace.h>
#include <asm/opcodes.h>
#include <asm/svm_table.h>
#include <asm/mpu.h>
#include "svm_internal.h"

struct arm_svm_transfer {
	unsigned long start;
	unsigned long writeback;
	u8 registers[16];
	u8 count;
	u8 rn;
	u8 size;
	bool load;
	bool wb;
	bool sign;
	bool ordered;
	bool exclusive;
};

static void arm_svm_register_list(struct arm_svm_transfer *transfer, u16 list)
{
	unsigned int n;

	for (n = 0; n < 16; n++)
		if (list & BIT(n))
			transfer->registers[transfer->count++] = n;
}

static int arm_svm_index_transfer(struct pt_regs *regs,
				  struct arm_svm_transfer *transfer,
				  unsigned long offset, bool pre, bool add)
{
	unsigned long base = regs->uregs[transfer->rn];

	if (add ? check_add_overflow(base, offset, &transfer->writeback) :
		  check_sub_overflow(base, offset, &transfer->writeback))
		return -EFAULT;
	transfer->start = pre ? transfer->writeback : base;
	return 0;
}

static int arm_svm_decode_exclusive(struct pt_regs *regs, u16 first, u16 second,
				    struct arm_svm_transfer *transfer)
{
	unsigned int rt = second >> 12, rd = (second >> 8) & 15;
	unsigned long offset = 0;
	unsigned int op;

	/* LR is a general base here; SP and PC cannot be repaired safely. */
	if (transfer->rn == 13 || transfer->rn == 15 || rt == 13 || rt == 15)
		return -EOPNOTSUPP;
	transfer->load = first & BIT(4);
	if ((first & 0xffe0) == 0xe840) {
		transfer->size = 4;
		offset = (second & 255) * 4;
		if (transfer->load && rd != 15)
			return -EOPNOTSUPP;
	} else {
		if (rd != 15)
			return -EOPNOTSUPP;
		op = (second >> 4) & 15;
		switch (op) {
		case 4:
		case 12:
			transfer->size = 1;
			break;
		case 5:
		case 13:
			transfer->size = 2;
			break;
		case 14:
			transfer->size = 4;
			break;
		default:
			return -EOPNOTSUPP;
		}
		rd = second & 15;
		if (transfer->load && rd != 15)
			return -EOPNOTSUPP;
	}
	/* Do not change a store's data/status operand when repairing its base. */
	if (!transfer->load && (rd == 13 || rd == 15 || rd == transfer->rn ||
				rd == rt || rt == transfer->rn))
		return -EOPNOTSUPP;
	transfer->exclusive = true;
	transfer->registers[transfer->count++] = rt;
	return arm_svm_index_transfer(regs, transfer, offset, true, true);
}

static int arm_svm_decode_thumb16(struct pt_regs *regs, u16 instruction,
				  struct arm_svm_transfer *transfer)
{
	unsigned long offset;
	unsigned int op, rn = (instruction >> 3) & 7, rt = instruction & 7;

	if ((instruction & 0xf000) == 0xc000) {
		u16 list = instruction & 255;

		rn = (instruction >> 8) & 7;
		transfer->load = instruction & BIT(11);
		if (!list || (!transfer->load && (list & BIT(rn)) && __ffs(list) != rn))
			return -EOPNOTSUPP;
		transfer->rn = rn;
		transfer->size = 4;
		transfer->wb = !transfer->load || !(list & BIT(rn));
		arm_svm_register_list(transfer, list);
		return arm_svm_index_transfer(regs, transfer, transfer->count * 4, false, true);
	}
	transfer->size = 4;
	if ((instruction & 0xf000) == 0x5000) {
		op = (instruction >> 9) & 7;
		transfer->load = op >= 3;
		transfer->sign = op == 3 || op == 7;
		transfer->size = (op == 0 || op == 4) ? 4 :
				(op == 1 || op == 5 || op == 7) ? 2 : 1;
		offset = regs->uregs[(instruction >> 6) & 7];
	} else if ((instruction & 0xe000) == 0x6000 ||
		   (instruction & 0xf000) == 0x8000) {
		transfer->load = instruction & BIT(11);
		transfer->size = (instruction & 0x8000) ? 2 :
				(instruction & BIT(12)) ? 1 : 4;
		offset = ((instruction >> 6) & 31) * transfer->size;
	} else if ((instruction & 0xf000) == 0x9000) {
		rn = 13;
		rt = (instruction >> 8) & 7;
		transfer->load = instruction & BIT(11);
		offset = (instruction & 255) * 4;
	} else {
		/* Literal loads and stack-changing PUSH/POP are not VA accesses. */
		return -EOPNOTSUPP;
	}
	transfer->rn = rn;
	transfer->registers[transfer->count++] = rt;
	return arm_svm_index_transfer(regs, transfer, offset, true, true);
}

static int arm_svm_decode_thumb32(struct pt_regs *regs, u16 first, u16 second,
				  struct arm_svm_transfer *transfer)
{
	unsigned int rn = first & 15, rt = second >> 12, rt2, rm;
	unsigned long offset;
	bool pre, add;

	transfer->rn = rn;
	if (rn == 15)
		return -EOPNOTSUPP;
	if ((first & 0xfe40) == 0xe800) {
		/* IA/DB block transfers only; exclude RFE/SRS and special regs. */
		pre = first & BIT(8);
		add = first & BIT(7);
		if (pre == add || (second & (BIT(13) | BIT(15))) || hweight16(second) < 2)
			return -EOPNOTSUPP;
		transfer->size = 4;
		transfer->load = first & BIT(4);
		transfer->wb = first & BIT(5);
		if (transfer->wb && (rn == 13 || (second & BIT(rn))))
			return -EOPNOTSUPP;
		arm_svm_register_list(transfer, second);
		return arm_svm_index_transfer(regs, transfer, transfer->count * 4, pre, add);
	}
	/* Word LDA/STL only; exclusive monitors must remain hardware-managed. */
	if ((first & 0xffe0) == 0xe8c0 && (second & 0xfff) == 0xfaf) {
		transfer->load = first & BIT(4);
		if (rt == 15 || (transfer->load && rt == 13))
			return -EOPNOTSUPP;
		transfer->ordered = true;
		transfer->size = 4;
		transfer->registers[transfer->count++] = rt;
		return arm_svm_index_transfer(regs, transfer, 0, true, true);
	}
	if ((first & 0xffe0) == 0xe840 || (first & 0xffe0) == 0xe8c0)
		return arm_svm_decode_exclusive(regs, first, second, transfer);
	if ((first & 0xfe40) == 0xe840) {
		pre = first & BIT(8);
		add = first & BIT(7);
		transfer->wb = first & BIT(5);
		transfer->load = first & BIT(4);
		rt2 = (second >> 8) & 15;
		/* P=W=0 belongs to the exclusive/ordered/table-branch subgroup. */
		if ((!pre && !transfer->wb) || rt == 15 || rt2 == 15 ||
		    (transfer->wb && (rn == 13 || rn == rt || rn == rt2)) ||
		    (transfer->load && (rt == 13 || rt2 == 13 || rt == rt2)))
			return -EOPNOTSUPP;
		transfer->size = 4;
		/* Dual operands have encoding order, which need not be ascending. */
		transfer->registers[transfer->count++] = rt;
		transfer->registers[transfer->count++] = rt2;
		return arm_svm_index_transfer(regs, transfer, (second & 255) * 4, pre, add);
	}
	if ((first & 0xfe00) != 0xf800 || ((first >> 5) & 3) == 3)
		return -EOPNOTSUPP;
	transfer->load = first & BIT(4);
	transfer->size = 1U << ((first >> 5) & 3);
	transfer->sign = first & BIT(8);
	if ((transfer->sign && (!transfer->load || transfer->size == 4)) ||
	    (rt == 15 && (!transfer->load || transfer->sign || transfer->size != 4)) ||
	    (rt == 13 && (transfer->load || transfer->size != 4)))
		return -EOPNOTSUPP;
	transfer->registers[transfer->count++] = rt;
	if (first & BIT(7))
		return arm_svm_index_transfer(regs, transfer, second & 0xfff, true, true);
	if ((second & 0xfc0) == 0) {
		rm = second & 15;
		if (rm == 13 || rm == 15)
			return -EOPNOTSUPP;
		/* Architectural address arithmetic wraps, but wrapped VA spans fail. */
		offset = regs->uregs[rm] << ((second >> 4) & 3);
		return arm_svm_index_transfer(regs, transfer, offset, true, true);
	}
	if ((second & 0xf00) != 0xc00 && (second & 0x900) != 0x900)
		return -EOPNOTSUPP;
	pre = second & BIT(10);
	add = second & BIT(9);
	transfer->wb = second & BIT(8);
	if (transfer->wb && (rn == 13 || rn == rt))
		return -EOPNOTSUPP;
	return arm_svm_index_transfer(regs, transfer, second & 255, pre, add);
}

/* Call with both mapping locks held; never fetch bytes from the old PA. */
static int arm_svm_fetch_locked(struct mm_struct *mm, unsigned long pc, u16 *words,
				unsigned long *physical, bool *historical)
{
	unsigned long va, source_va, pa;
	unsigned int length = 2;
	int ret;

	if (!IS_ALIGNED(pc, 2))
		return -EFAULT;
	ret = svm_resolve_source_span(mm, pc, 2, VM_EXEC, false, &va, &pa);
	if (ret)
		return ret == -ENOENT || ret == -ENOTUNIQ ? -EFAULT : ret;
	ret = svm_pagetable_resolve_source(mm->svm_pagetable, pc, 2, &source_va);
	if (ret && ret != -ENOENT)
		return ret;
	if (!ret && pa != pc && !arm_svm_source_repair_enabled())
		return -EOPNOTSUPP;
	memcpy(words, (void *)pa, 2);
	if (__mem_to_opcode_thumb16(words[0]) >= 0xe800) {
		length = 4;
		ret = svm_resolve_source_span(mm, pc, length, VM_EXEC, false, &va, &pa);
		if (ret)
			return ret == -ENOENT || ret == -ENOTUNIQ || ret == -ERANGE ?
				-EFAULT : ret;
		memcpy(words, (void *)pa, length);
	}
	ret = svm_pagetable_resolve_source(mm->svm_pagetable, pc, length, &source_va);
	if (ret && ret != -ENOENT)
		return ret;
	*historical = !ret && pa != pc;
	if (*historical && !arm_svm_source_repair_enabled())
		return -EOPNOTSUPP;
	*physical = pa;
	return length;
}

int arm_svm_repair_exec(struct mm_struct *mm, struct pt_regs *regs)
{
	unsigned long source = regs->ARM_pc & ~1UL, physical;
	bool historical;
	u16 words[2];
	int ret;

	if (!mm || !mm->svm_abi_era || !mm->svm_pagetable || !user_mode(regs))
		return -EOPNOTSUPP;
	mmap_write_lock(mm);
	down_read(&nommu_region_sem);
	ret = arm_svm_fetch_locked(mm, source, words, &physical, &historical);
	if (ret > 0) {
		if (physical == source) {
			/* A current native MPU miss belongs to the refill path. */
			ret = -EOPNOTSUPP;
		} else {
			regs->ARM_pc = physical;
			if (historical)
				arm_svm_source_repair_note(ARM_SVM_REPAIR_EXEC_PA,
							   source, physical, ret);
			ret = 0;
		}
	}
	up_read(&nommu_region_sem);
	mmap_write_unlock(mm);
	return ret;
}

/* Classify the complete effective span before any fragment can become native. */
static int arm_svm_transfer_source(struct mm_struct *mm, unsigned long source,
				   unsigned long size, bool *historical,
				   unsigned long *canonical)
{
	unsigned long va, pa, done = 0;
	bool changed = false;
	int ret;

	ret = svm_pagetable_resolve_source(mm->svm_pagetable, source, size, &va);
	if (ret == -ENOENT) {
		*historical = false;
		*canonical = source;
		return svm_user_address(mm, source) &&
			source < svm_mmap_limit(mm) &&
			size <= svm_mmap_limit(mm) - source ? 0 : -EOPNOTSUPP;
	}
	if (ret)
		return ret;
	*canonical = va;
	down_read(&nommu_region_sem);
	while (done < size) {
		unsigned long piece = min(size - done,
					 PAGE_SIZE - offset_in_page(source + done));

		ret = svm_resolve_canonical_span(mm, *canonical + done, piece, 0, false, &pa);
		if (ret)
			break;
		changed |= pa != source + done;
		done += piece;
	}
	up_read(&nommu_region_sem);
	if (ret)
		return ret;
	if (!changed || !arm_svm_source_repair_enabled())
		return -EOPNOTSUPP;
	*historical = true;
	return 0;
}

/* Keep acquire/release as one aligned access, independent of memcpy lowering. */
static int arm_svm_ordered_word(unsigned long physical,
				bool load, unsigned long *value)
{
	if (!IS_ALIGNED(physical, sizeof(u32)))
		return -EFAULT;
	if (load) {
		*value = READ_ONCE(*(u32 *)physical);
		dmb(ish);
	} else {
		dmb(ish);
		WRITE_ONCE(*(u32 *)physical, (u32)*value);
	}
	return 0;
}

static int arm_svm_exclusive_span(struct mm_struct *mm, unsigned long base,
				  unsigned long size, unsigned long address,
				  unsigned int width, bool load, unsigned long *physical,
				  unsigned long *access_va, unsigned long *base_va)
{
	unsigned long reverse, va, pa, canonical;
	int ret = -EFAULT;

	down_read(&nommu_region_sem);
	if (!svm_resolve_source_span(mm, base, size, VM_READ, false, &va, physical) &&
	    !svm_resolve_source_span(mm, address, width, load ? VM_READ : VM_WRITE,
				     false, &canonical, &pa) &&
	    canonical == va + address - base && pa == *physical + address - base &&
	    !svm_pagetable_reverse_lookup(mm->svm_pagetable, *physical, size, &reverse) &&
	    reverse == va) {
		*access_va = canonical;
		*base_va = va;
		ret = 0;
	}
	up_read(&nommu_region_sem);
	return ret;
}

/* The original source was classified before prepare_write changed its history. */
static int arm_svm_exclusive_current(struct mm_struct *mm, unsigned long base_va,
				     unsigned long span, unsigned long access_va,
				     unsigned int width, bool load,
				     unsigned long *physical)
{
	unsigned long reverse, pa;
	int ret;

	down_read(&nommu_region_sem);
	ret = svm_resolve_canonical_span(mm, base_va, span, VM_READ, false, physical);
	if (!ret)
		ret = svm_resolve_canonical_span(mm, access_va, width,
						 load ? VM_READ : VM_WRITE, false, &pa);
	if (!ret && pa != *physical + access_va - base_va)
		ret = -ESTALE;
	if (!ret)
		ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, *physical, span,
						   &reverse);
	if (!ret && reverse != base_va)
		ret = -ESTALE;
	up_read(&nommu_region_sem);
	return ret;
}

static int arm_svm_retry_exclusive(struct mm_struct *mm, struct pt_regs *regs,
				   const struct arm_svm_transfer *transfer,
				   unsigned long instruction_pc, bool historical)
{
	struct vm_area_struct *vma;
	struct pt_regs next = *regs;
	unsigned long base = regs->uregs[transfer->rn], physical, access_va, base_va;
	unsigned long span = transfer->start - base + transfer->size;
	int ret;

	if (!arm_svm_exclusive_retry_enabled())
		return -EOPNOTSUPP;
	ret = arm_svm_exclusive_span(mm, base, span, transfer->start, transfer->size,
				     transfer->load, &physical, &access_va, &base_va);
	if (ret)
		return ret;
	if (physical == base)
		return -EOPNOTSUPP;
	vma = vma_lookup(mm, access_va);
	/* Resolve writable private backing before LDREX establishes its monitor. */
	if (vma->vm_flags & VM_WRITE) {
		ret = nommu_svm_prepare_write(vma, false);
		if (ret)
			return ret;
	}
	ret = arm_svm_exclusive_current(mm, base_va, span, access_va, transfer->size,
					transfer->load, &physical);
	if (ret)
		return ret;
	if (physical == base)
		return -EOPNOTSUPP;
	next.uregs[transfer->rn] = physical;
	next.ARM_pc = instruction_pc;
	/* Retry at the current instruction PA; leave IT/data/status for hardware.
	 * Exception return clears the monitor, so a retried STREX fails normally.
	 */
	*regs = next;
	if (historical)
		arm_svm_source_repair_note(ARM_SVM_REPAIR_EXCLUSIVE_PA,
					   base, physical, transfer->size);
	else
		arm_svm_exclusive_retry_note(transfer->rn, base, physical, transfer->size);
	return 0;
}

/* The CPU already fetched this instruction: prove its current physical identity. */
static int arm_svm_fetch_current_locked(struct mm_struct *mm, unsigned long pc,
					u16 *words, unsigned long *physical)
{
	unsigned long va, found, historical;
	unsigned int size = 2;
	int ret;

	if (!IS_ALIGNED(pc, 2))
		return -EFAULT;
	ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, pc, size, &va);
	if (ret)
		return ret;
	ret = svm_resolve_canonical_span(mm, va, size, VM_EXEC, false, physical);
	if (ret || *physical != pc)
		return ret ?: -ESTALE;
	memcpy(words, (void *)pc, size);
	if (__mem_to_opcode_thumb16(words[0]) >= 0xe800) {
		size = 4;
		ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, pc, size, &found);
		if (ret || found != va)
			return ret ?: -ESTALE;
		ret = svm_resolve_canonical_span(mm, va, size, VM_EXEC, false, physical);
		if (ret || *physical != pc)
			return ret ?: -ESTALE;
		memcpy(words, (void *)pc, size);
	}
	ret = svm_pagetable_resolve_source(mm->svm_pagetable, pc, size, &historical);
	if (!ret && historical != va)
		return -ESTALE;
	return ret && ret != -ENOENT ? ret : size;
}

struct arm_svm_cow_access {
	unsigned long va;
	unsigned long base_va;
	unsigned long base_pa;
	unsigned long writeback;
};

static bool arm_svm_affine(unsigned long a, unsigned long b,
			   unsigned long canonical_a, unsigned long canonical_b)
{
	if (a >= b)
		return canonical_a >= canonical_b && a - b == canonical_a - canonical_b;
	return canonical_a < canonical_b && b - a == canonical_b - canonical_a;
}

/* Actual current native coordinates, not a second interpretation of old input. */
static int arm_svm_cow_access(struct mm_struct *mm, struct pt_regs *regs,
			      const struct arm_svm_transfer *transfer,
			      struct arm_svm_cow_access *access)
{
	struct vm_area_struct *vma;
	unsigned long base = regs->uregs[transfer->rn], historical;
	unsigned long size = transfer->count * transfer->size, physical, start, limit;
	unsigned long frame, frame_va, frame_size = 32 + (regs->ARM_sp & 4), at;
	int ret;

	/* Hardware stack/code state is not a relocatable general-purpose base. */
	if (transfer->load || transfer->rn == 13 || transfer->rn == 15)
		return -EOPNOTSUPP;
	down_read(&nommu_region_sem);
	ret = svm_resolve_current_backing_span(mm, transfer->start, size, &access->va);
	if (ret)
		goto unlock;
	vma = vma_lookup(mm, access->va);
	if (!(vma->vm_flags & VM_WRITE) || (vma->vm_flags & (VM_SHARED | VM_EXEC)) ||
	    !svm_vma_cow(vma, access->va)) {
		ret = -EOPNOTSUPP;
		goto unlock;
	}
	/* Never move the actual hardware-frame VMA, regardless of the decoded Rn. */
	if (check_sub_overflow(regs->ARM_sp, frame_size, &frame)) {
		ret = -EFAULT;
		goto unlock;
	}
	ret = svm_resolve_current_backing_span(mm, frame, frame_size, &frame_va);
	if (ret)
		goto unlock;
	if (vma_lookup(mm, frame_va) == vma) {
		ret = -EOPNOTSUPP;
		goto unlock;
	}
	for (at = frame_va; at < frame_va + frame_size;
	     at += min(frame_va + frame_size - at, PAGE_SIZE - offset_in_page(at))) {
		if (svm_pagetable_cow(mm->svm_pagetable, at)) {
			ret = -EOPNOTSUPP;
			goto unlock;
		}
	}
	for (at = vma->vm_start; at < vma->vm_end; at += PAGE_SIZE) {
		if (!svm_vma_cow(vma, at)) {
			ret = -ESTALE;
			goto unlock;
		}
	}
	ret = svm_resolve_current_backing_span(mm, base, 1, &access->base_va);
	if (ret)
		goto unlock;
	if (vma_lookup(mm, access->base_va) != vma ||
	    !arm_svm_affine(transfer->start, base, access->va, access->base_va)) {
		ret = -ESTALE;
		goto unlock;
	}
	/* A translated writeback must stay within this proved region, or one past it. */
	start = nommu_vma_backing(vma, vma->vm_start);
	if (check_add_overflow(start, vma->vm_end - vma->vm_start, &limit) ||
	    (transfer->wb && (transfer->writeback < start || transfer->writeback > limit))) {
		ret = -EOPNOTSUPP;
		goto unlock;
	}
	ret = svm_pagetable_resolve_source(mm->svm_pagetable, transfer->start, size, &historical);
	if (!ret && historical != access->va)
		ret = -ESTALE;
	if (ret && ret != -ENOENT)
		goto unlock;
	ret = svm_pagetable_resolve_source(mm->svm_pagetable, base, 1, &historical);
	if (!ret && historical != access->base_va)
		ret = -ESTALE;
	if (ret == -ENOENT)
		ret = 0;
unlock:
	up_read(&nommu_region_sem);
	if (ret)
		return ret;
	ret = nommu_svm_prepare_write(vma, false);
	if (ret)
		return ret;
	down_read(&nommu_region_sem);
	/* Keep the captured canonical identities across the history/PTE transition. */
	ret = svm_resolve_canonical_span(mm, access->va, size, VM_WRITE, false, &physical);
	if (ret)
		goto resolved;
	if (!(vma->vm_flags & VM_MAPPED_COPY) || (vma->vm_flags & VM_SHARED) ||
	    (vma->vm_region->vm_usage != 1 &&
	     svm_region_owned_private(vma) != 1) ||
	    is_nommu_shared_mapping(vma->vm_region->vm_flags) ||
	    svm_vma_cow(vma, access->va)) {
		ret = -EOPNOTSUPP;
		goto resolved;
	}
	ret = svm_resolve_canonical_span(mm, access->base_va, 1, 0, false, &access->base_pa);
	if (ret)
		goto resolved;
	if (!arm_svm_affine(physical, access->base_pa, transfer->start, base)) {
		ret = -ESTALE;
		goto resolved;
	}
	access->writeback = access->base_pa;
	if (transfer->wb) {
		if (transfer->writeback >= base) {
			if (check_add_overflow(access->base_pa, transfer->writeback - base,
					       &access->writeback))
				ret = -EOVERFLOW;
		} else if (check_sub_overflow(access->base_pa, base - transfer->writeback,
					      &access->writeback)) {
			ret = -EOVERFLOW;
		}
	}
	if (!ret)
		ret = pmsav8_svm_refill_user(mm, &current_thread_info()->svm_mpu_cache,
					     physical, false);
resolved:
	up_read(&nommu_region_sem);
	return ret;
}

static int __arm_svm_emulate_user(struct mm_struct *mm, struct pt_regs *regs,
				  unsigned long fault, bool current_cow, bool *claimed)
{
	struct arm_svm_transfer transfer = {};
	struct arm_svm_cow_access cow = {};
	struct pt_regs next = *regs;
	unsigned long address, end, value, instruction_pc, instruction_source, access_va;
	unsigned long physical, canonical;
	unsigned long data_source = 0, data_target = 0, branch_source = 0, branch_target = 0;
	unsigned int n, length;
	bool execute = true, historical = false, code_history, branch_history = false;
	u16 words[2];
	int ret;

	if (!mm || !mm->svm_abi_era || !mm->svm_pagetable || !user_mode(regs))
		return -EOPNOTSUPP;
	instruction_source = regs->ARM_pc & ~1UL;
	mmap_write_lock(mm);
	if (current_cow) {
		struct vm_area_struct *vma;

		down_read(&nommu_region_sem);
		ret = svm_pagetable_reverse_lookup(mm->svm_pagetable, fault, 1, &canonical);
		if (ret == -ENOTUNIQ) {
			/* An ambiguous current owner must not become history repair. */
			*claimed = true;
			up_read(&nommu_region_sem);
			goto out;
		}
		vma = ret ? NULL : vma_lookup(mm, canonical);
		if (!ret && vma && svm_vma_cow(vma, canonical)) {
			*claimed = true;
			ret = svm_resolve_current_backing_span(mm, fault, 1, &canonical);
			if (!ret && !(vma->vm_flags & VM_WRITE))
				ret = -EACCES;
		} else {
			ret = -EOPNOTSUPP;
		}
		up_read(&nommu_region_sem);
		if (ret)
			goto out;
	} else if (!svm_user_address(mm, fault)) {
		ret = svm_pagetable_resolve_source(mm->svm_pagetable, fault, 1, &canonical);
		if (ret == -ENOENT) {
			ret = -EOPNOTSUPP;
			goto out;
		}
		/* Defer stale-span rejection until after a skipped IT slot is decoded. */
	}
	down_read(&nommu_region_sem);
	if (current_cow) {
		ret = arm_svm_fetch_current_locked(mm, regs->ARM_pc & ~1UL, words, &instruction_pc);
		code_history = false;
	} else {
		ret = arm_svm_fetch_locked(mm, regs->ARM_pc & ~1UL, words,
					   &instruction_pc, &code_history);
	}
	up_read(&nommu_region_sem);
	if (ret < 0)
		goto out;
	length = ret;
	if (regs->ARM_cpsr & PSR_IT_MASK) {
		u32 condition = (regs->ARM_cpsr & 0xf000) << 16;

		execute = arm_check_condition(condition, regs->ARM_cpsr) ==
			  ARM_OPCODE_CONDTEST_PASS;
		next.ARM_cpsr = it_advance(regs->ARM_cpsr);
	}
	ret = length == 2 ? arm_svm_decode_thumb16(regs, __mem_to_opcode_thumb16(words[0]),
						 &transfer) :
		arm_svm_decode_thumb32(regs, __mem_to_opcode_thumb16(words[0]),
				       __mem_to_opcode_thumb16(words[1]), &transfer);
	if (ret && (ret != -EFAULT || execute))
		goto out;
	ret = -EFAULT;
	if (check_add_overflow(instruction_pc, (unsigned long)length, &next.ARM_pc))
		goto out;
	if (!execute)
		goto commit;
	if (current_cow && transfer.load) {
		/* A read/LDREX miss belongs to ordinary read-only MPU refill. */
		*claimed = false;
		ret = -EOPNOTSUPP;
		goto out;
	}
	/* A branch may only terminate an IT block. */
	if (transfer.registers[0] == 15 && (next.ARM_cpsr & PSR_IT_MASK)) {
		ret = -EOPNOTSUPP;
		goto out;
	}
	address = transfer.start;
	/* M-profile permits unaligned ordinary single-register transfers. */
	if ((!IS_ALIGNED(address, transfer.size) &&
	     (transfer.count != 1 || transfer.exclusive || transfer.ordered)) ||
	    check_add_overflow(address, transfer.count * transfer.size, &end) ||
	    fault < address || fault >= end ||
	    (transfer.count != 1 && (fault - address) % transfer.size))
		goto out;
	if (current_cow)
		ret = arm_svm_cow_access(mm, regs, &transfer, &cow);
	else
		ret = arm_svm_transfer_source(mm, address, end - address, &historical, &access_va);
	if (ret)
		goto out;
	if (current_cow && transfer.exclusive) {
		/* Exception entry cleared the monitor: hardware retries STREX normally. */
		next.uregs[transfer.rn] = cow.base_pa;
		next.ARM_pc = instruction_pc;
		next.ARM_cpsr = regs->ARM_cpsr; /* Hardware must execute the same IT slot. */
		goto commit;
	}
	if (transfer.exclusive) {
		ret = arm_svm_retry_exclusive(mm, regs, &transfer, instruction_pc, historical);
		if (!ret && code_history)
			arm_svm_source_repair_note(ARM_SVM_REPAIR_EXEC_PA,
						   instruction_source, instruction_pc, length);
		goto out;
	}
	for (n = 0; n < transfer.count; n++) {
		struct vm_area_struct *vma;
		u8 *bytes = (u8 *)&value;
		unsigned int reg = transfer.registers[n];

		down_read(&nommu_region_sem);
		if (current_cow) {
			canonical = cow.va + address - transfer.start;
			ret = svm_resolve_canonical_span(mm, canonical, transfer.size,
							 VM_WRITE, false, &physical);
		} else {
			canonical = access_va + address - transfer.start;
			ret = svm_resolve_canonical_span(mm, canonical, transfer.size,
							 transfer.load ? VM_READ : VM_WRITE,
						      false, &physical);
		}
		up_read(&nommu_region_sem);
		if (ret)
			goto out;
		if (!transfer.load && !current_cow) {
			vma = vma_lookup(mm, canonical);
			ret = nommu_svm_prepare_write(vma, false);
			if (ret)
				goto out;
		}
		value = transfer.load ? 0 : regs->uregs[reg];
		if (IS_ENABLED(CONFIG_CPU_BIG_ENDIAN))
			bytes += sizeof(value) - transfer.size;
		down_read(&nommu_region_sem);
		/* prepare_write() may have replaced backing: resolve again under its lock. */
		if (current_cow) {
			canonical = cow.va + address - transfer.start;
			ret = svm_resolve_canonical_span(mm, canonical, transfer.size,
							 VM_WRITE, false, &physical);
		} else {
			canonical = access_va + address - transfer.start;
			ret = svm_resolve_canonical_span(mm, canonical, transfer.size,
							 transfer.load ? VM_READ : VM_WRITE,
						      false, &physical);
		}
		if (!ret) {
			if (transfer.ordered)
				ret = arm_svm_ordered_word(physical, transfer.load, &value);
			else if (transfer.load)
				memcpy(bytes, (void *)physical, transfer.size);
			else
				memcpy((void *)physical, bytes, transfer.size);
		}
		up_read(&nommu_region_sem);
		if (ret)
			goto out;
		if (historical && physical != address && !data_target) {
			data_source = address;
			data_target = physical;
		}
		if (transfer.load) {
			if (transfer.sign)
				value = transfer.size == 1 ? (long)(s8)value : (long)(s16)value;
			if (reg == 15) {
				/* M-profile exception return requires a Thumb target. */
				if (!(value & 1)) {
					ret = -EFAULT;
					goto out;
				}
				value &= ~1UL;
				branch_source = value;
				down_read(&nommu_region_sem);
				ret = arm_svm_fetch_locked(mm, value, words, &branch_target,
							   &branch_history);
				up_read(&nommu_region_sem);
				if (ret < 0)
					goto out;
				value = branch_target;
			}
			next.uregs[reg] = value;
		}
		address += transfer.size;
	}
	if (current_cow)
		next.uregs[transfer.rn] = cow.writeback;
	else if (transfer.wb)
		next.uregs[transfer.rn] = transfer.writeback;
commit:
	/* This fault always takes v7m_exception_slow_exit, which rebuilds the
	 * hardware frame from pt_regs. Do not patch a possibly relocated PSP.
	 */
	*regs = next;
	if (data_target)
		arm_svm_source_repair_note(ARM_SVM_REPAIR_DATA_PA,
					   data_source, data_target, transfer.size);
	if (code_history)
		arm_svm_source_repair_note(ARM_SVM_REPAIR_EXEC_PA,
					   instruction_source, instruction_pc, length);
	if (branch_history)
		arm_svm_source_repair_note(ARM_SVM_REPAIR_EXEC_PA,
					   branch_source, branch_target, 2);
	ret = 0;
out:
	mmap_write_unlock(mm);
	return ret;
}

int arm_svm_emulate_user(struct mm_struct *mm, struct pt_regs *regs, unsigned long fault)
{
	return __arm_svm_emulate_user(mm, regs, fault, false, NULL);
}

int arm_svm_emulate_cow(struct mm_struct *mm, struct pt_regs *regs, unsigned long fault,
			bool *claimed)
{
	if (!claimed)
		return -EINVAL;
	*claimed = false;
	if (!mm || !svm_pagetable_cow_enabled(mm->svm_pagetable))
		return -EOPNOTSUPP;
	return __arm_svm_emulate_user(mm, regs, fault, true, claimed);
}
