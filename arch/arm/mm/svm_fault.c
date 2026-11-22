// SPDX-License-Identifier: GPL-2.0-only
/*
 *  linux/arch/arm/mm/svm_fault.c
 *
 *  Thumb/Thumb-2 load/store decoder for the MPU fault handler.
 *
 *  svm_decode_ldst_base_reg() names the base register, width, direction and
 *  span of the load/store at the faulting PC; svm_set_user_reg() rewrites a
 *  user register so that the value survives the exception return.  The MPU
 *  fault handler (pmsa-v8-fault.c) uses them to rebase a stale stack address
 *  a fork child inherited.
 */

#define pr_fmt(fmt) "svm: " fmt

#include <linux/bitops.h>
#include <linux/kernel.h>
#include <linux/printk.h>
#include <linux/sched.h>
#include <linux/mm.h>
#include <linux/svm.h>
#include <linux/errno.h>
#include <linux/overflow.h>
#include <linux/uaccess.h>
#include <asm/opcodes.h>
#include <linux/init.h>

#include <asm/ptrace.h>

static int svm_base_decoder_selftest_result = -1;

int svm_base_decoder_selftest_status(void)
{
	return READ_ONCE(svm_base_decoder_selftest_result);
}
EXPORT_SYMBOL_GPL(svm_base_decoder_selftest_status);

/*
 * On ARMv7-M/ARMv8-M hardware saves r0..r3, r12, lr, pc and xPSR in an
 * auto-stacked PSP frame.  __mpu_fault_entry also copies those values into
 * pt_regs, but its fast return restores the caller-saved registers, PC and
 * xPSR from the hardware frame, so a register write must reach both.
 */
#ifdef CONFIG_CPU_V7M
/* Hardware frame slot (u32 index from PSP) of register @n, or -1. */
static int svm_hw_frame_slot(unsigned int n)
{
	switch (n) {
	case 0: return 0;
	case 1: return 1;
	case 2: return 2;
	case 3: return 3;
	case 12: return 4;
	case 14: return 5;
	case 15: return 6;
	case 16: return 7;
	default: return -1;
	}
}

static void svm_patch_hw_frame(unsigned int n, unsigned long val)
{
	int slot = svm_hw_frame_slot(n);
	unsigned long psp;

	if (slot < 0)
		return;
	asm volatile("mrs %0, psp" : "=r"(psp));
	((unsigned long *)psp)[slot] = val;
	asm volatile("dsb" ::: "memory");
}
#else
static void svm_patch_hw_frame(unsigned int n, unsigned long val) {}
#endif

/*
 * --------------------------------------------------------------------
 * Thumb-16 "Load/store" (single + multiple + PUSH/POP) decode + emul
 * --------------------------------------------------------------------
 *
 * Reference: ARMv8-M ARM DDI0553B.z C2.2.4 .. C2.2.10.  Every encoding
 * below has hw1 (single halfword) only; is_wide_instruction(hw1) must be
 * false before we are dispatched here.  Encodings covered:
 *
 *   C2.2.4  Load/store (register offset)
 *     hw1 = 0101 L B H  Rm Rn Rt         (B:H selects width, L = load)
 *       BHL  mnemonic
 *       000  STR   (register) T1    size=4 store
 *       010  STRH  (register) T1    size=2 store
 *       100  STRB  (register) T1    size=1 store
 *       110  LDRSB (register) T1    size=1 load sign-extend
 *       001  LDR   (register) T1    size=4 load
 *       011  LDRH  (register) T1    size=2 load
 *       101  LDRB  (register) T1    size=1 load
 *       111  LDRSH (register) T1    size=2 load sign-extend
 *
 *   C2.2.5  Load/store word/byte (immediate offset)
 *     hw1 = 0 1 1 B L imm5 Rn Rt
 *       BL  mnemonic             width
 *       00  STR  (imm) T1        4
 *       01  LDR  (imm) T1        4
 *       10  STRB (imm) T1        1
 *       11  LDRB (imm) T1        1
 *
 *   C2.2.6  Load/store halfword (immediate offset)
 *     hw1 = 1 0 0 0 L imm5 Rn Rt
 *       L=0 STRH (imm) T1  size=2 store
 *       L=1 LDRH (imm) T1  size=2 load
 *
 *   C2.2.7  Load/store (SP-relative)
 *     hw1 = 1 0 0 1 L Rt imm8
 *       L=0 STR (imm) T2  (SP+imm8<<2)  size=4 store
 *       L=1 LDR (imm) T2  (SP+imm8<<2)  size=4 load
 *
 *   LDR (literal) T1
 *     hw1 = 0 1 0 0 1 Rt imm8   (PC + imm8<<2)
 *     Reject unconditionally: literal pool lives in the identity-mapped
 *     code region and never faults as an SVM VA.
 *
 *   C2.2.10 Load/store multiple (LDM/STM T1)
 *     hw1 = 1 1 0 0 L Rn[2:0] register_list[7:0]  (R0..R7 only)
 *     L=1 LDM / LDMIA / LDMFD T1
 *     L=0 STM / STMIA / STMEA T1
 *     Writeback behaviour per architecture:
 *       LDM T1: if Rn is in register_list, wbtype == "NoWriteBack",
 *               else Rn is written back with Rn + 4*count.
 *       STM T1: Rn is always written back with Rn + 4*count.  If Rn is
 *               in the list at a position that is not the lowest, the
 *               stored value is UNKNOWN -- we reject that case.
 *
 *   C2.2.9.5 Push and Pop
 *     hw1 = 1 0 1 1 L 1 0 P register_list[7:0]
 *     L=0 PUSH T1 -- STMDB SP!, {register_list, optionally LR}
 *                    (P=1 means LR is in list)
 *     L=1 POP  T1 -- LDMIA SP!, {register_list, optionally PC}
 *                    (P=1 means PC is in list; reject -- interwork branch
 *                    cannot be emulated via pt_regs PC patch alone)
 *
 * Reject rules (UNPREDICTABLE or outside this task's scope):
 *   - LDR (literal) T1: never a valid SVM VA target.
 *   - LDM / STM T1 with empty register_list (count == 0): UNPREDICTABLE.
 *   - POP T1 with PC in list: interwork branch; reject (matches T#12).
 *   - LDM T1 with Rn in list AND writeback-required semantics: covered
 *     by the "Rn in list -> suppress wb" architectural rule; no reject.
 *   - STM T1 with Rn in list where Rn is NOT the lowest-numbered register
 *     in the list: value stored is UNKNOWN per DDI0553B; reject.
 *
 * Explicitly OUT OF SCOPE (not load/store): everything else in the
 * 16-bit T32 encoding space.  Fall through to -EOPNOTSUPP so the caller
 * surfaces the diagnostic and the plugin can be fixed.
 */

enum svm_t16_ldst_kind {
	SVM_T16_REG,		/* C2.2.4   register offset, size depends on BH  */
	SVM_T16_IMM5_WB,	/* C2.2.5   imm5 word/byte                        */
	SVM_T16_IMM5_HW,	/* C2.2.6   imm5 halfword                          */
	SVM_T16_SP_REL,		/* C2.2.7   SP-relative imm8 word                  */
	SVM_T16_LITERAL,	/* LDR (literal) T1  -- reject                      */
	SVM_T16_LDM,		/* C2.2.10 LDM T1                                    */
	SVM_T16_STM,		/* C2.2.10 STM T1                                    */
	SVM_T16_PUSH,		/* C2.2.9.5 PUSH T1                                  */
	SVM_T16_POP,		/* C2.2.9.5 POP T1                                   */
};

struct svm_t16_ldst_class {
	u16 mask;
	u16 match;
	enum svm_t16_ldst_kind kind;
	const char *name;
};

/*
 * First match wins.  Entries are ordered most-specific -> least-specific
 * within each class so LDR (literal) is matched before generic 01001
 * data-processing encodings would be (though data-processing is not in
 * our scope anyway), and PUSH/POP are matched before the generic 1011
 * miscellaneous class (which is also not in our scope).
 */
static const struct svm_t16_ldst_class svm_t16_ldst_classes[] = {
	/* LDR (literal) T1:   01001 xxx xxxxxxxx  */
	{ 0xF800, 0x4800, SVM_T16_LITERAL, "LDR (literal) T1 (reject)" },
	/* Load/store (register offset):  0101 xxx xxx xxx xxx  */
	{ 0xF000, 0x5000, SVM_T16_REG,     "ldst reg T1"             },
	/* Load/store word/byte imm5:     0110 x xxxxx xxx xxx  */
	/*                                0111 x xxxxx xxx xxx  */
	{ 0xE000, 0x6000, SVM_T16_IMM5_WB, "ldst imm5 w/b T1"        },
	/* Load/store halfword imm5:      1000 x xxxxx xxx xxx  */
	{ 0xF000, 0x8000, SVM_T16_IMM5_HW, "ldst imm5 h T1"          },
	/* Load/store SP-relative:        1001 x xxx xxxxxxxx  */
	{ 0xF000, 0x9000, SVM_T16_SP_REL,  "ldst SP-rel T1"          },
	/* PUSH T1:   1011 0 10 P xxxxxxxx */
	{ 0xFE00, 0xB400, SVM_T16_PUSH,    "PUSH T1"                 },
	/* POP  T1:   1011 1 10 P xxxxxxxx */
	{ 0xFE00, 0xBC00, SVM_T16_POP,     "POP T1"                  },
	/* STM T1:    11000 Rn xxxxxxxx */
	{ 0xF800, 0xC000, SVM_T16_STM,     "STM T1"                  },
	/* LDM T1:    11001 Rn xxxxxxxx */
	{ 0xF800, 0xC800, SVM_T16_LDM,     "LDM T1"                  },
};

struct svm_t16_ldst_decode {
	enum svm_t16_ldst_kind kind;
	unsigned int size;		/* 1, 2 or 4 for single-access; 4 for block */
	unsigned int rt;		/* single-access destination/source */
	unsigned int rn;		/* single-access and LDM/STM base */
	bool is_store;
	bool sign_extend;
	/* block-access fields (LDM/STM/PUSH/POP) */
	u16  reg_list;			/* bits 15..0 (PC=15, LR=14, R0..R7=0..7) */
	bool has_pc;			/* POP with PC in list (also used for decode) */
	bool has_lr;			/* PUSH with LR in list */
	unsigned int reg_count;		/* popcount of reg_list */
	bool is_block;			/* true for LDM/STM/PUSH/POP */
	bool wb;			/* block: Rn is written back */
	bool is_decrement;		/* block: PUSH is STMDB (true); others false */
	const char *name;
};

/*
 * Pure decoder: inspect @insn and fill @out.  Returns 0 on success,
 * -EOPNOTSUPP if the encoding is outside the set this function emulates,
 * or -EOPNOTSUPP for explicitly-rejected encodings (the caller does not
 * distinguish between "not ours" and "ours but rejected" today).
 */
static int svm_decode_thumb16_ldst(u16 insn, struct svm_t16_ldst_decode *out)
{
	const struct svm_t16_ldst_class *cls = NULL;
	unsigned int i;

	memset(out, 0, sizeof(*out));

	for (i = 0; i < ARRAY_SIZE(svm_t16_ldst_classes); i++) {
		const struct svm_t16_ldst_class *c = &svm_t16_ldst_classes[i];

		if ((insn & c->mask) == c->match) {
			cls = c;
			break;
		}
	}
	if (!cls)
		return -EOPNOTSUPP;

	out->kind = cls->kind;
	out->name = cls->name;

	switch (cls->kind) {
	case SVM_T16_LITERAL:
		/* LDR (literal) T1 -- PC-relative, never an SVM VA. */
		return -EOPNOTSUPP;

	case SVM_T16_REG: {
		/* 0101 L B H Rm Rn Rt */
		unsigned int bhl = (insn >> 9) & 0x7;

		out->rt = insn & 0x7;
		out->rn = (insn >> 3) & 0x7;
		/* Rm = (insn >> 6) & 0x7; not needed post-decode (VA supplies the
		 * effective address). */
		switch (bhl) {
		case 0: out->is_store = true;  out->size = 4;                         break; /* STR   */
		case 1: out->is_store = true;  out->size = 2;                         break; /* STRH  */
		case 2: out->is_store = true;  out->size = 1;                         break; /* STRB  */
		case 3: out->is_store = false; out->size = 1; out->sign_extend = true; break; /* LDRSB */
		case 4: out->is_store = false; out->size = 4;                         break; /* LDR   */
		case 5: out->is_store = false; out->size = 2;                         break; /* LDRH  */
		case 6: out->is_store = false; out->size = 1;                         break; /* LDRB  */
		case 7: out->is_store = false; out->size = 2; out->sign_extend = true; break; /* LDRSH */
		}
		return 0;
	}

	case SVM_T16_IMM5_WB: {
		/* 0 1 1 B L imm5 Rn Rt */
		unsigned int b = (insn >> 12) & 0x1;
		unsigned int l = (insn >> 11) & 0x1;

		out->rt = insn & 0x7;
		out->rn = (insn >> 3) & 0x7;
		out->is_store = !l;
		out->size = b ? 1 : 4;
		return 0;
	}

	case SVM_T16_IMM5_HW: {
		/* 1 0 0 0 L imm5 Rn Rt */
		unsigned int l = (insn >> 11) & 0x1;

		out->rt = insn & 0x7;
		out->rn = (insn >> 3) & 0x7;
		out->is_store = !l;
		out->size = 2;
		return 0;
	}

	case SVM_T16_SP_REL: {
		/* 1 0 0 1 L Rt imm8 */
		unsigned int l = (insn >> 11) & 0x1;

		out->rt = (insn >> 8) & 0x7;
		out->rn = 13;	/* SP */
		out->is_store = !l;
		out->size = 4;
		return 0;
	}

	case SVM_T16_LDM:
	case SVM_T16_STM: {
		/* 11001 Rn list  /  11000 Rn list */
		u16 list = insn & 0xff;
		unsigned int rn = (insn >> 8) & 0x7;
		unsigned int count = hweight16(list);

		if (count == 0)
			return -EOPNOTSUPP;

		out->is_block  = true;
		out->is_store  = (cls->kind == SVM_T16_STM);
		out->rn        = rn;
		out->reg_list  = list;
		out->reg_count = count;
		out->size      = 4;
		out->is_decrement = false;

		if (cls->kind == SVM_T16_LDM) {
			/*
			 * Writeback is suppressed if Rn is in the list
			 * (architectural "wbtype == NoWriteBack" path).
			 */
			out->wb = !(list & (1u << rn));
		} else {
			/*
			 * STM T1 always writes back.  If Rn is in the list
			 * at a position that is not the lowest numbered
			 * register, the stored value for Rn is UNKNOWN per
			 * DDI0553B.  Reject: easier than recreating arch
			 * UNKNOWN semantics.  The common case (Rn is the
			 * lowest) stores the original Rn value -- handle it
			 * by capturing Rn before any updates.
			 */
			if (list & (1u << rn)) {
				unsigned int lowest;

				lowest = __ffs((unsigned long)list);
				if (lowest != rn)
					return -EOPNOTSUPP;
			}
			out->wb = true;
		}
		return 0;
	}

	case SVM_T16_PUSH: {
		/* 1011 0 10 P register_list[7:0] -- PUSH T1 = STMDB SP!, {list, LR?} */
		u16 rlist = insn & 0xff;
		bool has_lr = !!(insn & 0x0100);
		unsigned int count;
		u16 full;

		full = rlist | (has_lr ? (1u << 14) : 0);
		count = hweight16(full);
		if (count == 0)
			return -EOPNOTSUPP;

		out->is_block     = true;
		out->is_store     = true;
		out->is_decrement = true;	/* PUSH == STMDB */
		out->rn           = 13;
		out->reg_list     = full;
		out->reg_count    = count;
		out->has_lr       = has_lr;
		out->size         = 4;
		out->wb           = true;
		return 0;
	}

	case SVM_T16_POP: {
		/* 1011 1 10 P register_list[7:0] -- POP T1 = LDMIA SP!, {list, PC?} */
		u16 rlist = insn & 0xff;
		bool has_pc = !!(insn & 0x0100);
		unsigned int count;
		u16 full;

		/* Interwork branch via PC load is out of scope (matches T#12). */
		if (has_pc)
			return -EOPNOTSUPP;

		full = rlist;
		count = hweight16(full);
		if (count == 0)
			return -EOPNOTSUPP;

		out->is_block     = true;
		out->is_store     = false;
		out->is_decrement = false;	/* POP == LDMIA */
		out->rn           = 13;
		out->reg_list     = full;
		out->reg_count    = count;
		out->has_pc       = has_pc;
		out->size         = 4;
		out->wb           = true;
		return 0;
	}
	}

	return -EOPNOTSUPP;
}

/*
 * Thumb-2 load/store-single decoder (DDI0553B C2.3.7).  The 0xF800
 * family splits by S/U and hw2's P/U/W nibble into register, imm8 and
 * imm12 forms.  Literal Rn=PC, unprivileged *T forms, reserved widths,
 * stores from PC and load/writeback Rt==Rn are rejected.  Rt=PC names a
 * preload hint except for word LDR, which is the FDPIC PLT branch form.
 * Output fields are valid only on success; hints intentionally leave the
 * operand fields unset and commit only PC/ITSTATE.
 */
struct svm_t32_ldst_decode {
	unsigned int size;		/* 1, 2 or 4; 0 for hints */
	unsigned int rt;
	unsigned int rn;
	bool wb;			/* W bit: write back the base register */
	bool index;			/* P bit: pre-indexed (false = post-indexed) */
	bool add;			/* U bit: add the immediate (false = subtract) */
	u32 imm8;			/* raw imm8 for the indexed forms */
	bool is_store;
	bool sign_extend;
	bool is_hint;			/* PLD/PLDW/PLI or "reserved NOP hint" */
	bool is_pc_load;		/* LDR.W Rt=PC, size=word: indirect branch */
	bool imm8_form;			/* addressing fields below are meaningful */
	const char *name;		/* static string, for debug/selftest */
};

/* First match wins: literal/unprivileged rows precede generic forms. */
enum svm_t32_ldst_kind {
	SVM_T32_UNS_REG,	/* C2.3.7.1:  LDR/STR (reg) T2, incl. PLD/PLDW (reg) T1 */
	SVM_T32_UNS_IMM8,	/* C2.3.7.2/3/5: imm8 post/neg/pre, incl. PLD/PLDW (imm) T2 */
	SVM_T32_UNS_UNPRIV,	/* C2.3.7.4:  LDRBT/LDRHT/LDRT/STRBT/STRHT/STRT */
	SVM_T32_UNS_IMM12,	/* C2.3.7.6:  LDR/STR (imm12) T3, incl. PLD/PLDW (imm) T1 */
	SVM_T32_UNS_LIT,	/* C2.3.7.7:  LDRB/LDRH/LDR (literal), incl. PLD (literal) T1 */
	SVM_T32_SGN_REG,	/* C2.3.7.8:  LDRSB/LDRSH (reg) T2, incl. PLI (reg) T1 */
	SVM_T32_SGN_IMM8,	/* C2.3.7.9/10/12: LDRSB/LDRSH imm8 post/neg/pre, incl. PLI (imm) T2 */
	SVM_T32_SGN_UNPRIV,	/* C2.3.7.11: LDRSBT/LDRSHT */
	SVM_T32_SGN_IMM12,	/* C2.3.7.13: LDRSB/LDRSH (imm12) T1, incl. PLI (imm) T1 */
	SVM_T32_SGN_LIT,	/* C2.3.7.14: LDRSB/LDRSH (literal) T1, incl. PLI (literal) T3 */
};

struct svm_t32_ldst_class {
	u16 hw1_mask;
	u16 hw1_match;
	u16 hw2_mask;
	u16 hw2_match;
	enum svm_t32_ldst_kind kind;
	const char *name;
};

/* Size and L remain decoder fields so each row covers byte/half/word. */
static const struct svm_t32_ldst_class svm_t32_ldst_classes[] = {
	/* hw1 mask covers bits [15:7] (prefix+S+U) and optionally [3:0] (Rn).
	 * Using 0xFF8F so that both S (bit 8) and U (bit 7) participate in
	 * the match along with the Rn=1111 literal discriminator; 0xFF80
	 * for the non-literal rows.
	 */

	/* --- Unsigned literal (Rn=1111): reject before generic imm12 -- */
	{ 0xFF8F, 0xF88F, 0x0000, 0x0000, SVM_T32_UNS_LIT,    "uns-literal" },
	/* S=0, U=1 => imm12 positive (C2.3.7.6) */
	{ 0xFF80, 0xF880, 0x0000, 0x0000, SVM_T32_UNS_IMM12,  "uns-imm12"   },
	/* S=0, U=0: look at hw2 to separate reg/imm8 forms.
	 * Order: unprivileged (hw2[11:8]=1110) -> negative (1100) ->
	 *        pre/post-indexed (hw2[11]=1 & hw2[8]=1) -> register
	 *        (hw2[11:6]=000000).
	 */
	{ 0xFF80, 0xF800, 0x0F00, 0x0E00, SVM_T32_UNS_UNPRIV, "uns-unpriv"  },
	{ 0xFF80, 0xF800, 0x0F00, 0x0C00, SVM_T32_UNS_IMM8,   "uns-imm8-neg"},
	{ 0xFF80, 0xF800, 0x0900, 0x0900, SVM_T32_UNS_IMM8,   "uns-imm8-pp" },
	{ 0xFF80, 0xF800, 0x0FC0, 0x0000, SVM_T32_UNS_REG,    "uns-reg"     },
	/* --- Signed literal (Rn=1111) -- */
	{ 0xFF8F, 0xF98F, 0x0000, 0x0000, SVM_T32_SGN_LIT,    "sgn-literal" },
	/* S=1, U=1 => signed imm12 positive (C2.3.7.13) */
	{ 0xFF80, 0xF980, 0x0000, 0x0000, SVM_T32_SGN_IMM12,  "sgn-imm12"   },
	/* S=1, U=0: same op3 split as unsigned side */
	{ 0xFF80, 0xF900, 0x0F00, 0x0E00, SVM_T32_SGN_UNPRIV, "sgn-unpriv"  },
	{ 0xFF80, 0xF900, 0x0F00, 0x0C00, SVM_T32_SGN_IMM8,   "sgn-imm8-neg"},
	{ 0xFF80, 0xF900, 0x0900, 0x0900, SVM_T32_SGN_IMM8,   "sgn-imm8-pp" },
	{ 0xFF80, 0xF900, 0x0FC0, 0x0000, SVM_T32_SGN_REG,    "sgn-reg"     },
};

/*
 * Pure decode helper, pulled out so opcode-level self-tests can call it
 * without touching pt_regs or memory.  Returns 0 on success, -EOPNOTSUPP
 * if the encoding is outside the "Load/store single data item" class we
 * care about.  All output fields are only valid on success.
 */
static int svm_decode_thumb32_ldst(u16 hw1, u16 hw2,
				   struct svm_t32_ldst_decode *out)
{
	const struct svm_t32_ldst_class *cls = NULL;
	unsigned int size_enc, rt, rn, i;
	bool l_bit, imm8_form, wb = false, index = false, add = false;
	u32 imm8 = 0;

	memset(out, 0, sizeof(*out));

	/* Prefix shared by every Load/store-single encoding. */
	if ((hw1 & 0xFE00) != 0xF800)
		return -EOPNOTSUPP;

	for (i = 0; i < ARRAY_SIZE(svm_t32_ldst_classes); i++) {
		const struct svm_t32_ldst_class *c = &svm_t32_ldst_classes[i];

		if ((hw1 & c->hw1_mask) != c->hw1_match)
			continue;
		if ((hw2 & c->hw2_mask) != c->hw2_match)
			continue;
		cls = c;
		break;
	}
	if (!cls)
		return -EOPNOTSUPP;

	size_enc = (hw1 >> 5) & 0x3;		/* SS, arch bits 22:21 */
	if (size_enc == 3)
		return -EOPNOTSUPP;

	l_bit = (hw1 >> 4) & 0x1;		/* L bit, arch bit 20 */
	rt = (hw2 >> 12) & 0xf;
	rn = hw1 & 0xf;
	imm8_form = cls->kind == SVM_T32_UNS_IMM8 ||
		    cls->kind == SVM_T32_SGN_IMM8;
	if (imm8_form) {
		wb = !!(hw2 & BIT(8));
		index = !!(hw2 & BIT(10));
		add = !!(hw2 & BIT(9));
		imm8 = hw2 & 0xff;
	}

	out->name = cls->name;

	switch (cls->kind) {
	case SVM_T32_UNS_LIT:
	case SVM_T32_SGN_LIT:
		/*
		 * Literal pool loads: Rn=15 is the PC.  Cannot reach us as a
		 * VA fault because the code region is identity-mapped.  PLD
		 * (literal) / PLI (literal) with Rt=1111 are also rejected
		 * here rather than emulated as hints, because the compiler
		 * plugin should never emit a literal-pool access against an
		 * SVM VA.
		 */
		return -EOPNOTSUPP;

	case SVM_T32_UNS_UNPRIV:
	case SVM_T32_SGN_UNPRIV:
		/*
		 * Unprivileged variants (LDR*T/STR*T).  These are legal
		 * instructions but should not appear in compiler-generated
		 * access code.  Reject so the caller triggers the diagnostic.
		 */
		return -EOPNOTSUPP;

	case SVM_T32_UNS_REG:
	case SVM_T32_UNS_IMM8:
	case SVM_T32_UNS_IMM12:
		if (rn == 15)	/* defense-in-depth: Rn=15 handled by *_LIT */
			return -EOPNOTSUPP;
		if (rt == 15) {
			/*
			 * Rt=15 on an unsigned load opcode.  size=00/01 with
			 * L=1 are PLD/PLDW preload hints (C2.3.7.1/3/6).
			 * size=10 (word) with L=1 is LDR.W {PC}, i.e. an
			 * indirect branch: while DDI0553B marks load-to-PC as
			 * UNPREDICTABLE on some Cortex-M cores, real-world
			 * FDPIC PLT stubs emitted by gcc (`ldr.w pc, [ip]`)
			 * rely on this encoding and it is in fact implemented
			 * by the CPUs we target (M33/M55/M85).  Accept it as
			 * a real word load whose destination happens to be
			 * the PC; the emulator patches the return PC in the
			 * exception frame instead of writing Rt.
			 */
			if (!l_bit)
				return -EOPNOTSUPP;	/* store to PC: reject */
			if (size_enc == 2) {
				out->size = 4;
				out->is_store = false;
				out->sign_extend = false;
				out->rt = rt;
				out->rn = rn;
				out->is_pc_load = true;
				goto unsigned_address;
			}
			out->is_hint = true;
			out->size = 0;
			return 0;
		}
		out->size = 1u << size_enc;
		out->is_store = !l_bit;
		out->sign_extend = false;
		out->rt = rt;
		out->rn = rn;
		/* Loads to SP cannot be committed; byte/half stores from SP are
		 * UNPREDICTABLE.  Word STR from SP remains a valid source use. */
		if (rt == 13 && (!out->is_store || out->size != 4))
			return -EOPNOTSUPP;
		if (!out->is_store && wb && rt == rn)
			return -EOPNOTSUPP;
unsigned_address:
		out->imm8_form = imm8_form;
		if (imm8_form) {
			out->wb = wb;
			out->index = index;
			out->add = add;
			out->imm8 = imm8;
		}
		return 0;

	case SVM_T32_SGN_REG:
	case SVM_T32_SGN_IMM8:
	case SVM_T32_SGN_IMM12:
		if (rn == 15)
			return -EOPNOTSUPP;
		/*
		 * Signed side: L bit at hw1[4] is architecturally always 1
		 * for this sub-tree (only loads exist).  Reject stores as
		 * reserved.
		 */
		if (!l_bit)
			return -EOPNOTSUPP;
		/* Sign-extending a word is reserved. */
		if (size_enc == 2)
			return -EOPNOTSUPP;
		if (rt == 15) {
			/*
			 * Rt=15 on signed side with size=00 is PLI (register
			 * / immediate).  size=01 with Rt=15 is "Reserved
			 * hint, behaves as NOP" per DDI0553B.
			 */
			out->is_hint = true;
			out->size = 0;
			return 0;
		}
		out->size = 1u << size_enc;
		out->is_store = false;
		out->sign_extend = true;
		out->rt = rt;
		out->rn = rn;
		if (rt == 13)
			return -EOPNOTSUPP;
		if (wb && rt == rn)
			return -EOPNOTSUPP;
		out->imm8_form = imm8_form;
		if (imm8_form) {
			out->wb = wb;
			out->index = index;
			out->add = add;
			out->imm8 = imm8;
		}
		return 0;
	}

	return -EOPNOTSUPP;
}

/*
 * Thumb-2 LDRD/STRD T1 (DDI0553B C2.3.2):
 *   hw1 = 1110 100 P U 1 W L Rn, hw2 = Rt Rt2 imm8
 * Offset is imm8<<2.  P selects pre versus post indexing, U the sign and
 * W writeback; P=0/W=0 belongs to the exclusive sibling and is rejected.
 * PC operands, duplicate LDRD targets and LDRD writeback aliases are
 * UNPREDICTABLE.  Address and writeback are both derived from pre-fault Rn;
 * MMFAR may corroborate either word, which is translated independently.
 */
struct svm_t32_ldst_dual_decode {
	bool is_store;		/* L==0 */
	bool is_post;		/* P==0 */
	bool writeback;		/* W==1 */
	bool u_add;		/* U==1 => add offset, U==0 => subtract */
	unsigned int rt;
	unsigned int rt2;
	unsigned int rn;
	unsigned int imm8;	/* raw imm8 (offset is imm8 << 2) */
};

static int svm_decode_thumb32_ldst_dual(u16 hw1, u16 hw2,
					struct svm_t32_ldst_dual_decode *out)
{
	unsigned int rn, rt, rt2;
	bool p_bit, u_bit, w_bit, l_bit;

	memset(out, 0, sizeof(*out));

	/* Class prefix: hw1[15:9] = 1110100, hw1[6] = 1 */
	if ((hw1 & 0xFE40) != 0xE840)
		return -EOPNOTSUPP;

	p_bit = (hw1 >> 8) & 0x1;
	u_bit = (hw1 >> 7) & 0x1;
	w_bit = (hw1 >> 5) & 0x1;
	l_bit = (hw1 >> 4) & 0x1;
	rn    = hw1 & 0xf;
	rt    = (hw2 >> 12) & 0xf;
	rt2   = (hw2 >> 8)  & 0xf;

	/*
	 * (P=0, W=0) maps to the "Load/store exclusive / load-acquire /
	 * store-release" subgroup (LDREX/STREX/LDAEX/STLEX/LDA/STL/
	 * TBB/TBH/CLREX).  That family is T#13 territory -- reject it
	 * here so the compiler-plugin diagnostic fires.
	 */
	if (!p_bit && !w_bit)
		return -EOPNOTSUPP;

	/* Literal-pool LDRD (Rn=15) never appears on an SVM VA fault. */
	if (rn == 15)
		return -EOPNOTSUPP;

	/* Rt = PC or Rt2 = PC are UNPREDICTABLE on both LDRD and STRD. */
	if (rt == 15 || rt2 == 15)
		return -EOPNOTSUPP;

	if (l_bit) {
		/* An LDRD destination SP cannot survive exception return. */
		if (rt == 13 || rt2 == 13)
			return -EOPNOTSUPP;
		/* LDRD: Rt == Rt2 collides on the destination. */
		if (rt == rt2)
			return -EOPNOTSUPP;
		/* LDRD with writeback, Rn aliasing Rt or Rt2 is UNPREDICTABLE. */
		if (w_bit && (rn == rt || rn == rt2))
			return -EOPNOTSUPP;
	}

	out->is_store  = !l_bit;
	out->is_post   = !p_bit;
	out->writeback = w_bit;
	out->u_add     = u_bit;
	out->rt        = rt;
	out->rt2       = rt2;
	out->rn        = rn;
	out->imm8      = hw2 & 0xff;
	return 0;
}

/*
 * Thumb-2 LDM/STM (DDI0553B C2.3.3), prefix 0xE800/0xFE40.  P/U select
 * IA or DB; the other combinations are RFE/SRS/reserved.  Empty lists,
 * SP in the list, PC transfers and load/writeback base aliases are
 * rejected.  Words are accessed in architectural ascending order, so a
 * partial store remains visible, while load registers wait for the common
 * commit.  Rn=SP writeback is refused before the first access.
 */
struct svm_t32_ldst_block_decode {
	bool is_store;		/* L==0 */
	bool is_decrement;	/* true => LDMDB/STMDB; false => LDMIA/STMIA */
	bool writeback;		/* W==1 */
	unsigned int rn;
	u16  reg_list;		/* bits 14:0 (bit 15 masked off; see note) */
	bool has_pc;		/* bit 15 of hw2 (PC in list) */
	bool has_lr;		/* bit 14 of hw2 (LR in list) */
	unsigned int reg_count;	/* popcount of registers actually transferred */
};

static int svm_decode_thumb32_ldst_block(u16 hw1, u16 hw2,
					 struct svm_t32_ldst_block_decode *out)
{
	unsigned int rn;
	bool p_bit, u_bit, w_bit, l_bit;
	u16 reg_list;
	bool has_pc, has_lr;
	unsigned int count;

	memset(out, 0, sizeof(*out));

	/* Class prefix: hw1[15:9] = 1110100, hw1[6] = 0 */
	if ((hw1 & 0xFE40) != 0xE800)
		return -EOPNOTSUPP;

	p_bit = (hw1 >> 8) & 0x1;
	u_bit = (hw1 >> 7) & 0x1;
	w_bit = (hw1 >> 5) & 0x1;
	l_bit = (hw1 >> 4) & 0x1;
	rn    = hw1 & 0xf;

	/*
	 * Only the two legal (P,U) combinations are LDM/STM.  The other
	 * two are RFE / SRS / reserved slots which this emulator does
	 * not implement.
	 */
	if (p_bit == u_bit)
		return -EOPNOTSUPP;

	/* Rn = 15 (PC) is UNPREDICTABLE for LDM/STM. */
	if (rn == 15)
		return -EOPNOTSUPP;

	/* bit 13 of hw2 must be zero (SP in register list is UNPREDICTABLE). */
	if (hw2 & 0x2000)
		return -EOPNOTSUPP;

	has_pc = !!(hw2 & 0x8000);
	has_lr = !!(hw2 & 0x4000);
	/*
	 * For counting and register-iteration purposes keep all 16 bits
	 * (PC / LR / R12..R0) in reg_list; later logic consults has_pc /
	 * has_lr for the PC/LR-specific reject rules.  We already rejected
	 * bit 13 above so the popcount is unambiguous.
	 */
	reg_list = hw2;

	count = hweight16(reg_list);
	if (count == 0)
		return -EOPNOTSUPP;

	if (l_bit) {
		/* LDM */
		/*
		 * PC + LR both in list would make exception return
		 * semantics ambiguous (interworking branch with LR
		 * target).  Reject before touching memory.
		 */
		if (has_pc && has_lr)
			return -EOPNOTSUPP;
		/*
		 * PC in list = interwork branch (POP {..,pc} and
		 * friends).  The SVM emulator return path cannot patch
		 * an arbitrary PC pulled from user memory through the
		 * hardware exception frame without extra care, so we
		 * reject and let the higher-level fall back fire.
		 */
		if (has_pc)
			return -EOPNOTSUPP;
		/*
		 * LDM writeback with Rn in register_list is
		 * UNPREDICTABLE per DDI0553B.  Architectural behaviour
		 * depends on whether Rn is the lowest-numbered reg in
		 * the list; just reject.
		 */
		if (w_bit && (reg_list & (1u << rn)))
			return -EOPNOTSUPP;
	} else {
		/* STM */
		/* STM with PC in list has no meaningful userspace use. */
		if (has_pc)
			return -EOPNOTSUPP;
		/*
		 * STM with Rn in list and writeback: architecturally
		 * the stored value depends on whether Rn is the
		 * lowest-numbered register (stores original Rn) or
		 * not (UNPREDICTABLE).  The common Thumb-2 assembler
		 * cases (PUSH) never hit this because SP cannot appear
		 * in the register list (already rejected via bit 13).
		 * We still reject for safety.
		 */
		if (w_bit && (reg_list & (1u << rn)))
			return -EOPNOTSUPP;
	}

	out->is_store     = !l_bit;
	out->is_decrement = p_bit && !u_bit;
	out->writeback    = w_bit;
	out->rn           = rn;
	out->reg_list     = reg_list;
	out->has_pc       = has_pc;
	out->has_lr       = has_lr;
	out->reg_count    = count;
	return 0;
}

/*
 * Thumb-2 exclusive/ordered sibling decoder (DDI0553B C2.3.2.2 and its
 * C2.3.2.2.2 "Load/store exclusive byte/half/dual"; DDI0403E A5.3.6).
 *
 *   0xE840 | L<<4 | Rn   LDREX/STREX word, hw2 = Rt Rd|1111 imm8
 *   0xE8C0 | L<<4 | Rn   hw2 = Rt 1111 op Rd|1111, op = hw2[7:4]:
 *       0100 LDREXB/STREXB    0101 LDREXH/STREXH
 *       1100 LDAEXB/STLEXB    1101 LDAEXH/STLEXH    1110 LDAEX/STLEX
 *       1010 LDA/STL
 *       everything else rejected: 0000/0001 TBB/TBH, 1000/1001
 *       LDAB/LDAH/STLB/STLH, and 0111/1111 (LDREXD/STREXD, LDAEXD/
 *       STLEXD) which do not exist on M-profile and are UNDEFINED.
 *
 * The store-exclusive status register Rd is hw2[3:0] in the 0xE8C0
 * family and hw2[11:8] in the word 0xE840 form.  @size is the access
 * width in bytes.
 */

enum svm_t32_excl_kind {
	SVM_EXCL_LDREX,		/* LDREX{B,H} Rt, [Rn{, #imm8*4}]       */
	SVM_EXCL_STREX,		/* STREX{B,H} Rd, Rt, [Rn{, #imm8*4}]   */
	SVM_EXCL_LDAEX,		/* LDAEX{B,H} Rt, [Rn]                  */
	SVM_EXCL_STLEX,		/* STLEX{B,H} Rd, Rt, [Rn]              */
	SVM_ORD_LDA,		/* LDA   Rt, [Rn]                       */
	SVM_ORD_STL,		/* STL   Rt, [Rn]                       */
};

struct svm_t32_excl_decode {
	enum svm_t32_excl_kind kind;
	unsigned int rn;
	unsigned int rt;
	unsigned int rd;	/* STREX/STLEX success-flag destination */
	unsigned int imm8;	/* word LDREX/STREX only, else 0       */
	unsigned int size;	/* access width: 1, 2 or 4 bytes        */
	const char *name;
};

static int svm_decode_thumb32_excl(u16 hw1, u16 hw2,
				   struct svm_t32_excl_decode *out)
{
	unsigned int rn, rt, rd;
	unsigned int hw2_lo;

	memset(out, 0, sizeof(*out));

	rn = hw1 & 0xf;
	rt = (hw2 >> 12) & 0xf;
	rd = (hw2 >> 8)  & 0xf;
	hw2_lo = hw2 & 0xff;

	/* Rn = PC is UNPREDICTABLE for all encodings below. */
	if (rn == 15)
		return -EOPNOTSUPP;

	/* ----- LDREX / STREX T1 (word exclusive) ----- */
	if ((hw1 & 0xFFE0) == 0xE840) {
		bool l_bit = (hw1 >> 4) & 0x1;

		/* LDREX: Rt=PC is UNPREDICTABLE; hw2[11:8] must be 1111. */
		if (l_bit) {
			if (rt == 15 || (l_bit && rt == 13))
				return -EOPNOTSUPP;
			if (rd != 0xf)		/* hw2[11:8] != 1111 */
				return -EOPNOTSUPP;
			out->kind = SVM_EXCL_LDREX;
			out->rn = rn;
			out->rt = rt;
			out->imm8 = hw2_lo;
			out->size = 4;
			out->name = "ldrex";
			return 0;
		}
		/* STREX: Rt, Rd != PC; hw2 layout Rt Rd imm8. */
		if (rt == 15 || rd == 15)
			return -EOPNOTSUPP;
		if (rd == rn || rd == rt)
			/* DDI0553B: Rd same as Rn or Rt is UNPREDICTABLE */
			return -EOPNOTSUPP;
		out->kind = SVM_EXCL_STREX;
		out->rn = rn;
		out->rt = rt;
		out->rd = rd;
		out->imm8 = hw2_lo;
		out->size = 4;
		out->name = "strex";
		return 0;
	}

	/* ----- LDREX{B,H} / STREX{B,H} / LDAEX* / STLEX* / LDA / STL ----- */
	if ((hw1 & 0xFFE0) == 0xE8C0) {
		static const char * const names[2][3] = {
			{ "strexb", "strexh", NULL },
			{ "ldrexb", "ldrexh", NULL },
		};
		static const char * const acq_names[2][3] = {
			{ "stlexb", "stlexh", "stlex" },
			{ "ldaexb", "ldaexh", "ldaex" },
		};
		bool l_bit = (hw1 >> 4) & 0x1;
		unsigned int op = (hw2 >> 4) & 0xf;
		unsigned int low = hw2 & 0xf;	/* store-exclusive Rd */
		bool acquire;
		unsigned int width;

		/* hw2[11:8] is (1)(1)(1)(1) in every form accepted here. */
		if (rd != 0xf)
			return -EOPNOTSUPP;

		if (hw2_lo == 0xAF) {
			/* LDA / STL word. */
			if (rt == 15 || (l_bit && rt == 13))
				return -EOPNOTSUPP;
			if (l_bit) {
				out->kind = SVM_ORD_LDA;
				out->name = "lda";
			} else {
				out->kind = SVM_ORD_STL;
				out->name = "stl";
			}
			out->rn = rn;
			out->rt = rt;
			out->size = 4;
			return 0;
		}

		switch (op) {
		case 0x4: acquire = false; width = 0; break;	/* B */
		case 0x5: acquire = false; width = 1; break;	/* H */
		case 0xC: acquire = true;  width = 0; break;	/* B */
		case 0xD: acquire = true;  width = 1; break;	/* H */
		case 0xE: acquire = true;  width = 2; break;	/* word */
		default:
			/* TBB/TBH, LDAB/LDAH/STLB/STLH, doubleword forms. */
			return -EOPNOTSUPP;
		}

		if (l_bit) {
			/* Load-exclusive: hw2[3:0] is (1)(1)(1)(1). */
			if (low != 0xf || rt == 15)
				return -EOPNOTSUPP;
			/* v7-M LDREX{B,H}: Rt = SP is UNPREDICTABLE too. */
			if (width != 2 && rt == 13)
				return -EOPNOTSUPP;
			out->kind = acquire ? SVM_EXCL_LDAEX : SVM_EXCL_LDREX;
			out->name = acquire ? acq_names[1][width] :
					      names[1][width];
		} else {
			/* Store-exclusive: Rd = hw2[3:0]. */
			if (rt == 15 || low == 15)
				return -EOPNOTSUPP;
			if (width != 2 && (rt == 13 || low == 13))
				return -EOPNOTSUPP;
			if (low == rn || low == rt)
				/* Rd same as Rn or Rt is UNPREDICTABLE. */
				return -EOPNOTSUPP;
			out->kind = acquire ? SVM_EXCL_STLEX : SVM_EXCL_STREX;
			out->rd = low;
			out->name = acquire ? acq_names[0][width] :
					      names[0][width];
		}
		out->rn = rn;
		out->rt = rt;
		out->size = 1U << width;
		return 0;
	}

	return -EOPNOTSUPP;
}

/*
 * T#62 Option E base-register decoder.
 *
 * The MPU fault handler calls this after a DACCVIOL whose MMFAR points
 * at a PA that matches an ancestor PA range (an ldr/str/ldrd/strd/ldm/stm,
 * a word/halfword/byte exclusive or a word ordered access whose base
 * register holds a stale ancestor-side PA).  We return
 * the faulting instruction's base register index so the handler can
 * translate the value in that register to the child-side PA via the
 * ancestor lookup table.
 *
 * Returns 0 on success and fills *rn_out (0..14), *len_out (2 or 4),
 * *is_write_out, and *span_out (bytes touched by the memory operation).
 * Returns -EOPNOTSUPP for encodings outside the load/store families we
 * handle (including doubleword-shaped exclusives, TBB/TBH, and anything
 * that does not read a memory operand through Rn).  The caller treats any
 * negative return as "translation not applicable, fall through to
 * fail-loud".
 *
 * Callable from the MPU fault handler; does not touch memory, registers
 * or the mm lock.  User PC must be mapped (it is -- the MPU region for
 * text is always resident or the fault would have been IACCVIOL).
 */
int svm_decode_ldst_base_reg(struct pt_regs *regs, unsigned int *rn_out,
			     unsigned int *len_out, int *is_write_out,
			     unsigned int *span_out)
{
	u16 hw1, hw2;
	unsigned long pc;
	int err;

	if (!rn_out || !len_out || !is_write_out || !span_out)
		return -EINVAL;
	*is_write_out = 0;
	*span_out = 0;
	pc = (unsigned long)regs->ARM_pc;

	/* DACCVIOL taken before insn retired: PC = faulting insn. */
	hw1 = *(volatile u16 *)pc;

	/* Thumb-32 insn: hw1[15:11] = 11101, 11110, or 11111 */
	if ((hw1 & 0xF800) == 0xE800 || (hw1 & 0xF800) == 0xF000 ||
	    (hw1 & 0xF800) == 0xF800) {
		struct svm_t32_ldst_decode d32;
		struct svm_t32_ldst_dual_decode dd;
		struct svm_t32_ldst_block_decode db;
		struct svm_t32_excl_decode de;

		hw2 = *(volatile u16 *)(pc + 2);

		err = svm_decode_thumb32_ldst(hw1, hw2, &d32);
		if (!err && !d32.is_hint) {
			*rn_out = d32.rn;
			*len_out = 4;
			*is_write_out = d32.is_store;
			*span_out = d32.size;
			return 0;
		}

		err = svm_decode_thumb32_ldst_dual(hw1, hw2, &dd);
		if (!err) {
			*rn_out = dd.rn;
			*len_out = 4;
			*is_write_out = dd.is_store;
			*span_out = 8;
			return 0;
		}

		err = svm_decode_thumb32_ldst_block(hw1, hw2, &db);
		if (!err) {
			*rn_out = db.rn;
			*len_out = 4;
			*is_write_out = db.is_store;
			*span_out = db.reg_count * sizeof(u32);
			return 0;
		}

		/*
		 * Option E does not emulate exclusives: the faulted instruction
		 * has not executed yet, so repair Rn and let the word, halfword
		 * or byte access retry natively with the hardware monitor/order
		 * semantics intact.  The class decoder keeps doubleword forms,
		 * TBB/TBH and UNPREDICTABLE operand combinations out of this path.
		 */
		err = svm_decode_thumb32_excl(hw1, hw2, &de);
		if (!err) {
			*rn_out = de.rn;
			*len_out = 4;
			*is_write_out = de.kind == SVM_EXCL_STREX ||
					de.kind == SVM_EXCL_STLEX ||
					de.kind == SVM_ORD_STL;
			*span_out = de.size;
			return 0;
		}

		return -EOPNOTSUPP;
	} else {
		struct svm_t16_ldst_decode d16;

		err = svm_decode_thumb16_ldst(hw1, &d16);
		if (err)
			return -EOPNOTSUPP;
		/* PUSH/POP have SP as implicit base; writeback semantics
		 * make fixup risky and PUSH/POP does not take Rn from the
		 * faulting instruction the same way LDR/STR does.  Reject
		 * only those implicit-SP forms: explicit-base LDM/STM T1
		 * carries Rn in the encoding exactly like LDR/STR (P-37).
		 */
		if (d16.is_block && d16.rn == 13)
			return -EOPNOTSUPP;
		*rn_out = d16.rn;
		*len_out = 2;
		*is_write_out = d16.is_store;
		*span_out = d16.is_block ? d16.reg_count * sizeof(u32)
					 : d16.size;
		return 0;
	}
}
EXPORT_SYMBOL_GPL(svm_decode_ldst_base_reg);

/* An unshifted register offset can carry a stale FDPIC GOT address. */
int svm_decode_ldst_index_reg(struct pt_regs *regs, unsigned int *rm)
{
	u16 hw1 = READ_ONCE(*(u16 *)regs->ARM_pc);

	if ((hw1 & 0xf000) == 0x5000) {
		*rm = (hw1 >> 6) & 7;
		return 0;
	}
	if ((hw1 & 0xfe00) == 0xf800) {
		struct svm_t32_ldst_decode d;
		u16 hw2 = READ_ONCE(*(u16 *)(regs->ARM_pc + 2));

		if (!svm_decode_thumb32_ldst(hw1, hw2, &d) &&
		    !d.is_hint && !(hw1 & 0x80) && !(hw2 & 0x0ff0)) {
			*rm = hw2 & 15;
			if (*rm < 13 || *rm == 14)
				return 0;
		}
	}
	return -EOPNOTSUPP;
}

/* RMW builtins keep a VA until their first exclusive access faults. */
int svm_decode_exclusive_base_reg(struct pt_regs *regs, unsigned int *rn,
				bool *write)
{
	struct svm_t32_excl_decode d;
	u16 *pc = (u16 *)regs->ARM_pc;
	int ret = svm_decode_thumb32_excl(pc[0], pc[1], &d);

	if (ret)
		return ret;
	*rn = d.rn;
	*write = d.kind != SVM_ORD_LDA;
	return 0;
}

struct svm_user_transfer {
	unsigned long start, writeback;
	u16 list;
	u8 registers[16];
	unsigned int rn, size, count, length;
	bool load, wb, sign;
};

static int svm_decode_user_transfer(struct pt_regs *regs, u16 h1, u16 h2,
				    struct svm_user_transfer *x)
{
	unsigned long base, offset;
	unsigned int n;

	memset(x, 0, sizeof(*x));
	if ((h1 & 0xf800) < 0xe800) {
		struct svm_t16_ldst_decode d;

		if (svm_decode_thumb16_ldst(h1, &d) || d.rn == 13)
			return -EOPNOTSUPP;
		x->length = 2;
		x->rn = d.rn;
		x->size = d.size;
		x->load = !d.is_store;
		x->sign = d.sign_extend;
		base = regs->uregs[d.rn];
		if (d.is_block) {
			x->list = d.reg_list;
			x->wb = d.wb;
			offset = d.reg_count * sizeof(u32);
			x->start = d.is_decrement ? base - offset : base;
			x->writeback = d.is_decrement ? base - offset : base + offset;
		} else {
			x->registers[0] = d.rt;
			x->count = 1;
			if (d.kind == SVM_T16_REG)
				offset = regs->uregs[(h1 >> 6) & 7];
			else
				offset = ((h1 >> 6) & 31) * d.size;
			x->start = base + offset;
		}
	} else {
		struct svm_t32_ldst_decode d;
		struct svm_t32_ldst_dual_decode dd;
		struct svm_t32_ldst_block_decode db;

		x->length = 4;
		if (!svm_decode_thumb32_ldst(h1, h2, &d) && !d.is_hint) {
			x->rn = d.rn;
			x->size = d.size;
			x->load = !d.is_store;
			x->sign = d.sign_extend;
			x->registers[0] = d.rt;
			x->count = 1;
			base = regs->uregs[d.rn];
			if (d.imm8_form) {
				x->writeback = d.add ? base + d.imm8 : base - d.imm8;
				x->start = d.index ? x->writeback : base;
				x->wb = d.wb;
			} else {
				offset = h1 & 0x80 ? h2 & 0xfff :
					 regs->uregs[h2 & 15] << ((h2 >> 4) & 3);
				x->start = base + offset;
			}
		} else if (!svm_decode_thumb32_ldst_dual(h1, h2, &dd)) {
			x->rn = dd.rn;
			x->size = sizeof(u32);
			x->load = !dd.is_store;
			x->registers[0] = dd.rt;
			x->registers[1] = dd.rt2;
			x->count = 2;
			base = regs->uregs[dd.rn];
			offset = dd.imm8 * sizeof(u32);
			x->writeback = dd.u_add ? base + offset : base - offset;
			x->start = dd.is_post ? base : x->writeback;
			x->wb = dd.writeback;
		} else if (!svm_decode_thumb32_ldst_block(h1, h2, &db)) {
			x->rn = db.rn;
			x->size = sizeof(u32);
			x->load = !db.is_store;
			x->list = db.reg_list;
			x->wb = db.writeback;
			base = regs->uregs[db.rn];
			offset = db.reg_count * sizeof(u32);
			x->start = db.is_decrement ? base - offset : base;
			x->writeback = db.is_decrement ? base - offset : base + offset;
		} else {
			return -EOPNOTSUPP;
		}
	}
	for (n = 0; n < 16; n++)
		if (x->list & BIT(n))
			x->registers[x->count++] = n;
	return x->rn == 13 ? -EOPNOTSUPP : 0;
}

/* Execute a raw VA access without changing the pointer's C-visible value. */
int svm_emulate_user_ldst(struct pt_regs *regs, unsigned long fault)
{
	struct svm_user_transfer x;
	struct vm_area_struct *vma;
	struct pt_regs next = *regs;
	unsigned long end, address, value;
	u16 h1, h2 = 0;
	unsigned int n;
	bool mapped;

	mmap_read_lock(current->mm);
	vma = vma_lookup(current->mm, fault);
	mapped = vma != NULL;
	mmap_read_unlock(current->mm);
	if (!mapped)
		return -EOPNOTSUPP;
	if (copy_from_user(&h1, (void __user *)regs->ARM_pc, sizeof(h1)))
		return -EFAULT;
	if ((h1 & 0xf800) >= 0xe800 &&
	    copy_from_user(&h2, (void __user *)(regs->ARM_pc + 2), sizeof(h2)))
		return -EFAULT;
	if (svm_decode_user_transfer(regs, h1, h2, &x))
		return -EOPNOTSUPP;
	if (!x.count || check_add_overflow(x.start, x.count * x.size, &end) ||
	    fault < x.start || fault >= end ||
	    check_add_overflow(regs->ARM_pc, x.length, &next.ARM_pc))
		return -EFAULT;
	if (regs->ARM_cpsr & PSR_IT_MASK) {
		u32 condition = (regs->ARM_cpsr & 0xf000) << 16;

		next.ARM_cpsr = it_advance(regs->ARM_cpsr);
		if (arm_check_condition(condition, regs->ARM_cpsr) !=
		    ARM_OPCODE_CONDTEST_PASS)
			goto commit;
	}
	address = x.start;
	for (n = 0; n < x.count; n++, address += x.size) {
		unsigned int reg = x.registers[n];
		u8 *bytes = (u8 *)&value;

		if (reg == 13)
			return -EOPNOTSUPP;
		value = x.load ? 0 : regs->uregs[reg];
		if (IS_ENABLED(CONFIG_CPU_BIG_ENDIAN))
			bytes += sizeof(value) - x.size;
		if (x.load) {
			if (copy_from_user(bytes, (void __user *)address, x.size))
				return -EFAULT;
			if (x.sign)
				value = x.size == 1 ? (long)(s8)value : (long)(s16)value;
			if (reg == 15) {
				if (!(value & 1) || (next.ARM_cpsr & PSR_IT_MASK))
					return -EFAULT;
				value &= ~1UL;
				mmap_read_lock(current->mm);
				vma = vma_lookup(current->mm, value);
				mapped = vma && (vma->vm_flags & VM_EXEC);
				mmap_read_unlock(current->mm);
				if (!mapped)
					return -EFAULT;
			}
			next.uregs[reg] = value;
		} else if (copy_to_user((void __user *)address, bytes, x.size)) {
			return -EFAULT;
		}
	}
	if (x.wb)
		next.uregs[x.rn] = x.writeback;
commit:
	for (n = 0; n < 15; n++)
		if (n != 13 && regs->uregs[n] != next.uregs[n])
			svm_set_user_reg(regs, n, next.uregs[n]);
	regs->ARM_pc = next.ARM_pc;
	regs->ARM_cpsr = next.ARM_cpsr;
	svm_patch_hw_frame(15, next.ARM_pc);
	svm_patch_hw_frame(16, next.ARM_cpsr);
	return 0;
}

/*
 * T#62 Option E: commit a translated user register value.
 *
 * On ARMv7-M / ARMv8-M the auto-stacked exception frame on PSP holds
 * r0..r3, r12, lr on user-mode entry.  The kernel's fast exit path
 * restores those registers from the HW frame (NOT from pt_regs).
 * r4..r11 are kernel-stacked into pt_regs on entry and restored from
 * there.  Writing pt_regs alone is therefore insufficient for r0..r3,
 * r12, lr.  This wrapper writes both places so the translated value
 * survives exception return.
 */
void svm_set_user_reg(struct pt_regs *regs, unsigned int n, unsigned long val)
{
	/* SP and PC are not general registers here. */
	if (!regs || !user_mode(regs) || n == 13 || n >= 15)
		return;
	regs->uregs[n] = val;
	svm_patch_hw_frame(n, val);
}
EXPORT_SYMBOL_GPL(svm_set_user_reg);

#ifdef CONFIG_SVM_FAULT_SELFTEST
#include "svm_fault_selftest.c"
#endif /* CONFIG_SVM_FAULT_SELFTEST */
