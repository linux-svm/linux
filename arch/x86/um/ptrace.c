// SPDX-License-Identifier: GPL-2.0

#include <linux/mm.h>
#include <linux/ptrace.h>
#include <linux/sched.h>
#include <linux/elf.h>
#include <linux/regset.h>
#include <linux/slab.h>
#include <asm/user32.h>
#include <asm/sigcontext.h>
#include <asm/insn.h>
#include <asm/processor-flags.h>

#if defined(CONFIG_UML_NOMMU_SAS) && defined(CONFIG_64BIT)
#include "nommu/syscalls.h"

static long insn_signed_immediate(const struct insn *insn)
{
	switch (insn->immediate.nbytes) {
	case 1:
		return (s8)insn->immediate.value;
	case 2:
		return (s16)insn->immediate.value;
	case 4:
		return (s32)insn->immediate.value;
	default:
		return 0;
	}
}

static long insn_signed_displacement(const struct insn *insn)
{
	switch (insn->displacement.nbytes) {
	case 1:
		return (s8)insn->displacement.value;
	case 2:
		return (s16)insn->displacement.value;
	case 4:
		return (s32)insn->displacement.value;
	default:
		return 0;
	}
}

static unsigned long uml_nommu_x86_reg(struct task_struct *child,
					       unsigned int reg)
{
	struct uml_pt_regs *regs = &child->thread.regs.regs;

	switch (reg) {
	case 0: return UPT_AX(regs);
	case 1: return UPT_CX(regs);
	case 2: return UPT_DX(regs);
	case 3: return UPT_BX(regs);
	case 4: return UPT_SP(regs);
	case 5: return UPT_BP(regs);
	case 6: return UPT_SI(regs);
	case 7: return UPT_DI(regs);
	case 8: return regs->gp[HOST_R8];
	case 9: return regs->gp[HOST_R9];
	case 10: return regs->gp[HOST_R10];
	case 11: return regs->gp[HOST_R11];
	case 12: return regs->gp[HOST_R12];
	case 13: return regs->gp[HOST_R13];
	case 14: return regs->gp[HOST_R14];
	case 15: return regs->gp[HOST_R15];
	default: return 0;
	}
}

static unsigned long uml_nommu_indirect_target(struct task_struct *child,
						struct insn *insn,
						unsigned long sequential)
{
	u8 modrm = insn->modrm.value;
	u8 mod = X86_MODRM_MOD(modrm);
	u8 rm = X86_MODRM_RM(modrm);
	u8 rex = insn->rex_prefix.value;
	unsigned long address = 0, target;

	if (mod == 3)
		return uml_nommu_x86_reg(child, rm + 8 * !!X86_REX_B(rex));
	if (insn->addr_bytes != 8)
		return 0;

	if (rm == 4) {
		u8 sib = insn->sib.value;
		u8 base = X86_SIB_BASE(sib);
		u8 index = X86_SIB_INDEX(sib);

		if (mod || base != 5)
			address = uml_nommu_x86_reg(child,
					base + 8 * !!X86_REX_B(rex));
		if (index != 4 || X86_REX_X(rex))
			address += uml_nommu_x86_reg(child,
					 index + 8 * !!X86_REX_X(rex))
				   << X86_SIB_SCALE(sib);
	} else if (!mod && rm == 5) {
		address = sequential;
	} else {
		address = uml_nommu_x86_reg(child,
					    rm + 8 * !!X86_REX_B(rex));
	}

	address += insn_signed_displacement(insn);
	if (access_process_vm(child, address, &target, sizeof(target),
			      FOLL_FORCE) != sizeof(target))
		return 0;
	return target;
}

static bool x86_condition_true(u8 condition, unsigned long flags)
{
	bool cf = flags & X86_EFLAGS_CF;
	bool pf = flags & X86_EFLAGS_PF;
	bool zf = flags & X86_EFLAGS_ZF;
	bool sf = flags & X86_EFLAGS_SF;
	bool of = flags & X86_EFLAGS_OF;

	switch (condition) {
	case 0x0: return of;
	case 0x1: return !of;
	case 0x2: return cf;
	case 0x3: return !cf;
	case 0x4: return zf;
	case 0x5: return !zf;
	case 0x6: return cf || zf;
	case 0x7: return !cf && !zf;
	case 0x8: return sf;
	case 0x9: return !sf;
	case 0xa: return pf;
	case 0xb: return !pf;
	case 0xc: return sf != of;
	case 0xd: return sf == of;
	case 0xe: return zf || sf != of;
	case 0xf: return !zf && sf == of;
	}
	return false;
}

static unsigned long uml_nommu_single_step_next(struct task_struct *child,
						 struct insn *insn,
						 unsigned long sequential)
{
	u8 opcode = insn->opcode.bytes[0];
	unsigned long flags = UPT_EFLAGS(&child->thread.regs.regs);
	unsigned long target;

	/* Short and near conditional branches. */
	if (opcode >= 0x70 && opcode <= 0x7f) {
		if (x86_condition_true(opcode & 0xf, flags))
			return sequential + insn_signed_immediate(insn);
		return sequential;
	}
	if (opcode == 0x0f && insn->opcode.nbytes >= 2 &&
	    insn->opcode.bytes[1] >= 0x80 && insn->opcode.bytes[1] <= 0x8f) {
		if (x86_condition_true(insn->opcode.bytes[1] & 0xf, flags))
			return sequential + insn_signed_immediate(insn);
		return sequential;
	}

	/* Direct CALL and short/near JMP use a relative immediate. */
	if (opcode == 0xe8 || opcode == 0xe9 || opcode == 0xeb)
		return sequential + insn_signed_immediate(insn);

	/* Indirect near CALL and JMP use the ModRM r/m operand. */
	if (opcode == 0xff &&
	    (X86_MODRM_REG(insn->modrm.value) == 2 ||
	     X86_MODRM_REG(insn->modrm.value) == 4))
		return uml_nommu_indirect_target(child, insn, sequential);

	/* RET obtains its successor from the tracee's current stack. */
	if (opcode == 0xc2 || opcode == 0xc3) {
		unsigned long sp = UPT_SP(&child->thread.regs.regs);

		if (access_process_vm(child, sp, &target, sizeof(target),
				      FOLL_FORCE) == sizeof(target))
			return target;
	}

	return sequential;
}
#endif

void user_enable_single_step(struct task_struct *child)
{
	if (IS_ENABLED(CONFIG_UML_NOMMU_SAS) && IS_ENABLED(CONFIG_64BIT)) {
		struct insn insn;
		unsigned long ip = UPT_IP(&child->thread.regs.regs);
		unsigned long next;
		u8 bytes[MAX_INSN_SIZE];
		u8 breakpoint = 0xcc;

		child->thread.single_step_active = false;
		if (access_process_vm(child, ip, bytes, sizeof(bytes),
				      FOLL_FORCE) != sizeof(bytes))
			return;
		insn_init(&insn, bytes, sizeof(bytes), 1);
		insn_get_length(&insn);
		if (!insn.length)
			return;
		next = ip + insn.length;
#if defined(CONFIG_UML_NOMMU_SAS) && defined(CONFIG_64BIT)
		next = uml_nommu_single_step_next(child, &insn, next);
#endif
		if (!next || access_process_vm(child, next,
						   &child->thread.single_step_opcode,
						   sizeof(child->thread.single_step_opcode),
						   FOLL_FORCE) != 1)
			return;
		if (access_process_vm(child, next, &breakpoint, sizeof(breakpoint),
				      FOLL_FORCE | FOLL_WRITE) != 1)
			return;
		child->thread.single_step_addr = next;
		child->thread.single_step_active = true;
	}
	set_tsk_thread_flag(child, TIF_SINGLESTEP);

#ifdef SUBARCH_SET_SINGLESTEPPING
	SUBARCH_SET_SINGLESTEPPING(child, 1);
#endif
}

void user_disable_single_step(struct task_struct *child)
{
	if (child->thread.single_step_active) {
		u8 opcode = child->thread.single_step_opcode;

		access_process_vm(child, child->thread.single_step_addr,
				  &opcode, sizeof(opcode),
				  FOLL_FORCE | FOLL_WRITE);
	}
	clear_tsk_thread_flag(child, TIF_SINGLESTEP);
	child->thread.single_step_active = false;

#ifdef SUBARCH_SET_SINGLESTEPPING
	SUBARCH_SET_SINGLESTEPPING(child, 0);
#endif
}

#if defined(CONFIG_UML_NOMMU_SAS) && defined(CONFIG_64BIT)
int uml_nommu_finish_single_step(int sig, int code,
				 struct uml_pt_regs *regs)
{
	unsigned long address = current->thread.single_step_addr;
	u8 opcode = current->thread.single_step_opcode;

	if (!current->thread.single_step_active || sig != SIGTRAP ||
	    code != SI_KERNEL || UPT_IP(regs) != address + 1)
		return false;

	current->thread.single_step_active = false;
	clear_thread_flag(TIF_SINGLESTEP);
	if (access_process_vm(current, address, &opcode, sizeof(opcode),
			      FOLL_FORCE | FOLL_WRITE) != 1)
		return false;
	UPT_IP(regs) = address;
	return true;
}
#endif

#ifdef CONFIG_X86_32
/*
 * FPU tag word conversions.
 */

static inline unsigned short twd_i387_to_fxsr(unsigned short twd)
{
	unsigned int tmp; /* to avoid 16 bit prefixes in the code */

	/* Transform each pair of bits into 01 (valid) or 00 (empty) */
	tmp = ~twd;
	tmp = (tmp | (tmp>>1)) & 0x5555; /* 0V0V0V0V0V0V0V0V */
	/* and move the valid bits to the lower byte. */
	tmp = (tmp | (tmp >> 1)) & 0x3333; /* 00VV00VV00VV00VV */
	tmp = (tmp | (tmp >> 2)) & 0x0f0f; /* 0000VVVV0000VVVV */
	tmp = (tmp | (tmp >> 4)) & 0x00ff; /* 00000000VVVVVVVV */
	return tmp;
}

static inline unsigned long
twd_fxsr_to_i387(const struct user_fxsr_struct *fxsave)
{
	struct _fpxreg *st = NULL;
	unsigned long twd = (unsigned long) fxsave->twd;
	unsigned long tag;
	unsigned long ret = 0xffff0000;
	int i;

#define FPREG_ADDR(f, n)	((char *)&(f)->st_space + (n) * 16)

	for (i = 0; i < 8; i++) {
		if (twd & 0x1) {
			st = (struct _fpxreg *) FPREG_ADDR(fxsave, i);

			switch (st->exponent & 0x7fff) {
			case 0x7fff:
				tag = 2;		/* Special */
				break;
			case 0x0000:
				if (!st->significand[0] &&
				    !st->significand[1] &&
				    !st->significand[2] &&
				    !st->significand[3]) {
					tag = 1;	/* Zero */
				} else {
					tag = 2;	/* Special */
				}
				break;
			default:
				if (st->significand[3] & 0x8000)
					tag = 0;	/* Valid */
				else
					tag = 2;	/* Special */
				break;
			}
		} else {
			tag = 3;			/* Empty */
		}
		ret |= (tag << (2 * i));
		twd = twd >> 1;
	}
	return ret;
}

/*
 * Get/set the old 32bit i387 registers (pre-FPX)
 *
 * We provide simple wrappers for mcontext.c, they are only defined locally
 * because mcontext.c is userspace facing and needs to a different definition
 * of the structures.
 */
static int _um_i387_from_fxsr(struct membuf to,
			      const struct user_fxsr_struct *fxsave)
{
	int i;

	membuf_store(&to, (unsigned long)fxsave->cwd | 0xffff0000ul);
	membuf_store(&to, (unsigned long)fxsave->swd | 0xffff0000ul);
	membuf_store(&to, twd_fxsr_to_i387(fxsave));
	membuf_store(&to, fxsave->fip);
	membuf_store(&to, fxsave->fcs | ((unsigned long)fxsave->fop << 16));
	membuf_store(&to, fxsave->foo);
	membuf_store(&to, fxsave->fos);

	for (i = 0; i < 8; i++)
		membuf_write(&to, (void *)fxsave->st_space + i * 16, 10);

	return 0;
}

int um_i387_from_fxsr(struct user_i387_struct *i387,
		      const struct user_fxsr_struct *fxsave);

int um_i387_from_fxsr(struct user_i387_struct *i387,
		      const struct user_fxsr_struct *fxsave)
{
	struct membuf to = {
		.p = i387,
		.left = sizeof(*i387),
	};

	return _um_i387_from_fxsr(to, fxsave);
}

static int fpregs_legacy_get(struct task_struct *target,
			     const struct user_regset *regset,
			     struct membuf to)
{
	struct user_fxsr_struct *fxsave = (void *)target->thread.regs.regs.fp;

	return _um_i387_from_fxsr(to, fxsave);
}

int um_fxsr_from_i387(struct user_fxsr_struct *fxsave,
		      const struct user_i387_struct *from);

int um_fxsr_from_i387(struct user_fxsr_struct *fxsave,
		      const struct user_i387_struct *from)
{
	int i;

	fxsave->cwd = (unsigned short)(from->cwd & 0xffff);
	fxsave->swd = (unsigned short)(from->swd & 0xffff);
	fxsave->twd = twd_i387_to_fxsr((unsigned short)(from->twd & 0xffff));
	fxsave->fip = from->fip;
	fxsave->fop = (unsigned short)((from->fcs & 0xffff0000ul) >> 16);
	fxsave->fcs = (from->fcs & 0xffff);
	fxsave->foo = from->foo;
	fxsave->fos = from->fos;

	for (i = 0; i < 8; i++) {
		memcpy((void *)fxsave->st_space + i * 16,
		       (void *)from->st_space + i * 10, 10);
	}

	return 0;
}

static int fpregs_legacy_set(struct task_struct *target,
			     const struct user_regset *regset,
			     unsigned int pos, unsigned int count,
			     const void *kbuf, const void __user *ubuf)
{
	struct user_fxsr_struct *fxsave = (void *)target->thread.regs.regs.fp;
	const struct user_i387_struct *from;
	struct user_i387_struct buf;

	if (ubuf) {
		if (copy_from_user(&buf, ubuf, sizeof(buf)))
			return -EFAULT;
		from = &buf;
	} else {
		from = kbuf;
	}

	return um_fxsr_from_i387(fxsave, from);
}
#endif

static int genregs_get(struct task_struct *target,
		       const struct user_regset *regset,
		       struct membuf to)
{
	int reg;

	for (reg = 0; to.left; reg++)
		membuf_store(&to, getreg(target, reg * sizeof(unsigned long)));
	return 0;
}

static int genregs_set(struct task_struct *target,
		       const struct user_regset *regset,
		       unsigned int pos, unsigned int count,
		       const void *kbuf, const void __user *ubuf)
{
	int ret = 0;

	if (kbuf) {
		const unsigned long *k = kbuf;

		while (count >= sizeof(*k) && !ret) {
			ret = putreg(target, pos, *k++);
			count -= sizeof(*k);
			pos += sizeof(*k);
		}
	} else {
		const unsigned long  __user *u = ubuf;

		while (count >= sizeof(*u) && !ret) {
			unsigned long word;

			ret = __get_user(word, u++);
			if (ret)
				break;
			ret = putreg(target, pos, word);
			count -= sizeof(*u);
			pos += sizeof(*u);
		}
	}
	return ret;
}

static int generic_fpregs_active(struct task_struct *target, const struct user_regset *regset)
{
	return regset->n;
}

static int generic_fpregs_get(struct task_struct *target,
			      const struct user_regset *regset,
			      struct membuf to)
{
	void *fpregs = task_pt_regs(target)->regs.fp;
	size_t size = regset->size * regset->n;

	if (regset->core_note_type == NT_X86_XSTATE && size >= 512) {
		unsigned long long sw_reserved[6] = { host_xcr0 };

		/* Signal return may leave signal-ABI metadata in this area. */
		membuf_write(&to, fpregs, 464);
		membuf_write(&to, sw_reserved, sizeof(sw_reserved));
		membuf_write(&to, (char *)fpregs + 512, size - 512);
	} else {
		membuf_write(&to, fpregs, size);
	}
	return 0;
}

static int generic_fpregs_set(struct task_struct *target,
			      const struct user_regset *regset,
			      unsigned int pos, unsigned int count,
			      const void *kbuf, const void __user *ubuf)
{
	void *fpregs = task_pt_regs(target)->regs.fp;

#if defined(CONFIG_UML_NOMMU_SAS) && defined(CONFIG_64BIT)
	void *image = kmemdup(fpregs, host_fp_size, GFP_KERNEL);
	int ret;

	if (!image)
		return -ENOMEM;
	ret = user_regset_copyin(&pos, &count, &kbuf, &ubuf,
				image, 0, regset->size * regset->n);
	if (!ret && regset->core_note_type == NT_PRFPREG && host_fp_size > 512)
		((u64 *)((char *)image + 512))[0] |= 3;
	if (!ret)
		ret = arch_validate_guest_fp(image);
	if (!ret)
		memcpy(fpregs, image, host_fp_size);
	kfree(image);
	return ret;
#else
	return user_regset_copyin(&pos, &count, &kbuf, &ubuf,
				  fpregs, 0, regset->size * regset->n);
#endif
}

static struct user_regset uml_regsets[] __ro_after_init = {
	[REGSET_GENERAL] = {
		USER_REGSET_NOTE_TYPE(PRSTATUS),
		.n		= sizeof(struct user_regs_struct) / sizeof(long),
		.size		= sizeof(long),
		.align		= sizeof(long),
		.regset_get	= genregs_get,
		.set		= genregs_set
	},
#ifdef CONFIG_X86_32
	/* Old FP registers, they are needed in signal frames */
	[REGSET_FP_LEGACY] = {
		USER_REGSET_NOTE_TYPE(PRFPREG),
		.n		= sizeof(struct user_i387_ia32_struct) / sizeof(long),
		.size		= sizeof(long),
		.align		= sizeof(long),
		.active		= generic_fpregs_active,
		.regset_get	= fpregs_legacy_get,
		.set		= fpregs_legacy_set,
	},
#endif
	[REGSET_FP] = {
#ifdef CONFIG_X86_32
		USER_REGSET_NOTE_TYPE(PRXFPREG),
		.n		= sizeof(struct user32_fxsr_struct) / sizeof(long),
#else
		USER_REGSET_NOTE_TYPE(PRFPREG),
		.n		= sizeof(struct user_i387_struct) / sizeof(long),
#endif
		.size		= sizeof(long),
		.align		= sizeof(long),
		.active		= generic_fpregs_active,
		.regset_get	= generic_fpregs_get,
		.set		= generic_fpregs_set,
	},
	[REGSET_XSTATE] = {
		USER_REGSET_NOTE_TYPE(X86_XSTATE),
		.size		= sizeof(long),
		.align		= sizeof(long),
		.active		= generic_fpregs_active,
		.regset_get	= generic_fpregs_get,
		.set		= generic_fpregs_set,
	},
	/* TODO: Add TLS regset for 32bit */
};

static const struct user_regset_view user_uml_view = {
#ifdef CONFIG_X86_32
	.name = "i386", .e_machine = EM_386,
#else
	.name = "x86_64", .e_machine = EM_X86_64,
#endif
	.regsets = uml_regsets, .n = ARRAY_SIZE(uml_regsets)
};

const struct user_regset_view *
task_user_regset_view(struct task_struct *tsk)
{
	return &user_uml_view;
}

static int __init init_regset_xstate_info(void)
{
	uml_regsets[REGSET_XSTATE].n =
		host_fp_size / uml_regsets[REGSET_XSTATE].size;

	return 0;
}
arch_initcall(init_regset_xstate_info);
