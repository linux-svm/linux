// SPDX-License-Identifier: GPL-2.0-only
/*
 * Boot-time self-tests of the Thumb decoders (CONFIG_SVM_FAULT_SELFTEST).
 *
 * Not a translation unit of its own: svm_fault.c #includes this file, so it
 * can use that file's static functions.
 */

/*
 * Opcode-level self-test for the Thumb-2 Load/store-single decode helper.
 *
 * Each vector is a faulting instruction encoding (hw1, hw2) together with
 * the fields the emulator MUST extract from it, taken directly from ARMv8-M
 * ARM DDI0553B.z C2.3.7.  The test exercises:
 *
 *   1) every unsigned sub-encoding (register, imm12, imm8 post-indexed,
 *      imm8 negative, imm8 pre-indexed) across byte/half/word and
 *      load/store;
 *   2) every signed sub-encoding across byte/half and load only;
 *   3) hint encodings (PLD/PLDW/PLI register, imm12, imm8);
 *   4) rejection of literal-pool (Rn=1111), unprivileged (LDRT/STRT etc.),
 *      reserved (size=11, sign+word, LDR-to-PC), and non-load-single
 *      neighbours (LDRD/STRD, LDM/STM, LDREX, VLDR).
 *
 * Extend me when new encodings are added to svm_decode_thumb32_ldst()
 * or svm_decode_thumb32_ldst_dual().
 * TODOs (tracked in SVM v1 backlog -- emulator does NOT yet handle these,
 * encoding masks taken from ARMv8-M ARM DDI0553B; these all live in the
 * Thumb-2 "Load/store multiple, dual, exclusive" sibling class):
 *   - LDRD/STRD  immediate:   (hw1 & 0xFE40) == 0xE840   (T#11, done)
 *   - LDM/STM   (T1/T2):      (hw1 & 0xFE40) == 0xE800   (T#12, done)
 *   - LDREX/STREX/LDAEX/STREL/TBB/TBH/CLREX
 *                  (bit6=1 in dual family):              (T#13)
 *   - VLDR/VSTR (FP):         (hw1 & 0xFE10) == 0xED00   (not planned)
 */

/* Encoding helpers, mechanical expansion of the DDI0553B bit diagrams. */
#define T32_HW1(S, U, SS, L, Rn)	\
	(u16)(0xF800u | (((S) & 1u) << 8) | (((U) & 1u) << 7) | \
	      (((SS) & 3u) << 5) | (((L) & 1u) << 4) | ((Rn) & 0xfu))
#define T32_HW2_IMM12(Rt, imm12)	\
	(u16)((((Rt) & 0xfu) << 12) | ((imm12) & 0xfffu))
#define T32_HW2_REG(Rt, imm2, Rm)	\
	(u16)((((Rt) & 0xfu) << 12) | (((imm2) & 3u) << 4) | ((Rm) & 0xfu))
/* P U W mode: 4-bit op3 hi nibble, rest is imm8. */
#define T32_HW2_IMM8(Rt, PUW, imm8)	\
	(u16)((((Rt) & 0xfu) << 12) | 0x0800u | (((PUW) & 7u) << 8) | \
	      ((imm8) & 0xffu))
/* PUW occupies hw2[10:8] as P:U:W.  Values below spell out each case. */
#define PUW_POST_UP	0x3	/* P=0 U=1 W=1 */
#define PUW_POST_DN	0x1	/* P=0 U=0 W=1 */
#define PUW_PRE_UP	0x7	/* P=1 U=1 W=1 */
#define PUW_PRE_DN	0x5	/* P=1 U=0 W=1 */
#define PUW_NEG		0x4	/* P=1 U=0 W=0 */
#define PUW_UNPRIV	0x6	/* P=1 U=1 W=0 */

struct svm_t32_selftest_vector {
	u16 hw1;
	u16 hw2;
	int expect_ret;		/* 0 or -EOPNOTSUPP */
	bool expect_hint;
	unsigned int expect_size;
	bool expect_store;
	bool expect_sign;
	unsigned int expect_rt;
	unsigned int expect_rn;
	const char *name;
	bool expect_pc_load;	/* LDR.W PC,[Rn] indirect branch */
};

static const struct svm_t32_selftest_vector svm_t32_vectors[] __initconst = {
	/* ===== C2.3.7.1 Load/store unsigned (register offset) ===== */
	/* hw1 = 1111 100 0 0 SS L 0011, hw2 = Rt 0000 00 imm2 Rm.
	 * SS=10 L=1 => LDR (reg) T2.  Rt=2, Rn=3, Rm=4, shift=#2.
	 */
	{ T32_HW1(0,0,2,1,3), T32_HW2_REG(2,2,4),
	  0, false, 4, false, false, 2, 3, "LDR (reg) T2" },
	{ T32_HW1(0,0,1,1,3), T32_HW2_REG(2,0,4),
	  0, false, 2, false, false, 2, 3, "LDRH (reg) T2" },
	{ T32_HW1(0,0,0,1,3), T32_HW2_REG(2,0,4),
	  0, false, 1, false, false, 2, 3, "LDRB (reg) T2" },
	{ T32_HW1(0,0,2,1,3), T32_HW2_REG(13,2,4),
	  -EOPNOTSUPP, false, 0, false, false, 0, 0,
	  "LDR.W Rt=SP (reject)" },
	{ T32_HW1(0,0,2,0,3), T32_HW2_REG(2,2,4),
	  0, false, 4, true,  false, 2, 3, "STR (reg) T2" },
	{ T32_HW1(0,0,1,0,3), T32_HW2_REG(2,0,4),
	  0, false, 2, true,  false, 2, 3, "STRH (reg) T2" },
	{ T32_HW1(0,0,0,0,3), T32_HW2_REG(2,0,4),
	  0, false, 1, true,  false, 2, 3, "STRB (reg) T2" },
	/* Hint: PLD (reg) T1 -- L=1 Rt=1111 size=00. */
	{ T32_HW1(0,0,0,1,3), T32_HW2_REG(15,0,4),
	  0, true, 0, false, false, 0, 0, "PLD (reg) T1" },
	/* Hint: PLDW (reg) T1 -- same shape as PLD, size=00/01; we accept. */
	{ T32_HW1(0,0,1,1,3), T32_HW2_REG(15,0,4),
	  0, true, 0, false, false, 0, 0, "PLDW (reg) T1" },

	/* ===== C2.3.7.2/3/5 unsigned imm8 (post / neg / pre) ===== */
	/* post-indexed, P=0 W=1 */
	{ T32_HW1(0,0,2,1,3), T32_HW2_IMM8(2, PUW_POST_UP, 8),
	  0, false, 4, false, false, 2, 3, "LDR  imm8 post+" },
	/* Load with writeback and Rt==Rn is UNPREDICTABLE. */
	{ T32_HW1(0,0,2,1,3), T32_HW2_IMM8(3, PUW_POST_UP, 8),
	  -EOPNOTSUPP, false, 0, false, false, 0, 0,
	  "LDR imm8 Rt==Rn writeback (reject)" },
	{ T32_HW1(0,0,1,0,3), T32_HW2_IMM8(2, PUW_POST_DN, 8),
	  0, false, 2, true,  false, 2, 3, "STRH imm8 post-" },
	/* pre-indexed, P=1 W=1 */
	{ T32_HW1(0,0,0,1,3), T32_HW2_IMM8(2, PUW_PRE_UP, 8),
	  0, false, 1, false, false, 2, 3, "LDRB imm8 pre+" },
	{ T32_HW1(0,0,2,0,3), T32_HW2_IMM8(2, PUW_PRE_DN, 8),
	  0, false, 4, true,  false, 2, 3, "STR  imm8 pre-" },
	/* negative immediate, P=1 U=0 W=0 */
	{ T32_HW1(0,0,0,1,3), T32_HW2_IMM8(2, PUW_NEG, 8),
	  0, false, 1, false, false, 2, 3, "LDRB imm8 neg" },
	{ T32_HW1(0,0,2,0,3), T32_HW2_IMM8(2, PUW_NEG, 8),
	  0, false, 4, true,  false, 2, 3, "STR  imm8 neg" },
	/* Hint: PLD (imm) T2 (negative), L=1 Rt=1111 size=00 */
	{ T32_HW1(0,0,0,1,3), T32_HW2_IMM8(15, PUW_NEG, 8),
	  0, true, 0, false, false, 0, 0, "PLD (imm neg) T2" },
	/* Unprivileged => reject */
	{ T32_HW1(0,0,2,1,3), T32_HW2_IMM8(2, PUW_UNPRIV, 8),
	  -EOPNOTSUPP, false, 0, false, false, 0, 0, "LDRT (unpriv)" },
	{ T32_HW1(0,0,0,0,3), T32_HW2_IMM8(2, PUW_UNPRIV, 8),
	  -EOPNOTSUPP, false, 0, false, false, 0, 0, "STRBT (unpriv)" },

	/* ===== C2.3.7.6 unsigned imm12 positive (T2/T3) ===== */
	{ T32_HW1(0,1,2,1,3), T32_HW2_IMM12(2, 4),
	  0, false, 4, false, false, 2, 3, "LDR  (imm12) T3" },
	{ T32_HW1(0,1,1,1,3), T32_HW2_IMM12(2, 4),
	  0, false, 2, false, false, 2, 3, "LDRH (imm12) T2" },
	{ T32_HW1(0,1,0,1,3), T32_HW2_IMM12(2, 4),
	  0, false, 1, false, false, 2, 3, "LDRB (imm12) T2" },
	{ T32_HW1(0,1,2,0,3), T32_HW2_IMM12(2, 4),
	  0, false, 4, true,  false, 2, 3, "STR  (imm12) T3" },
	{ T32_HW1(0,1,1,0,3), T32_HW2_IMM12(2, 4),
	  0, false, 2, true,  false, 2, 3, "STRH (imm12) T2" },
	{ T32_HW1(0,1,0,0,3), T32_HW2_IMM12(2, 4),
	  0, false, 1, true,  false, 2, 3, "STRB (imm12) T2" },
	/* Hint: PLD (imm) T1 -- size=00, L=1, Rt=1111 */
	{ T32_HW1(0,1,0,1,3), T32_HW2_IMM12(15, 4),
	  0, true, 0, false, false, 0, 0, "PLD (imm12) T1" },

	/* ===== C2.3.7.7 unsigned literal -- Rn=1111 => reject ===== */
	{ T32_HW1(0,1,2,1,0xf), T32_HW2_IMM12(2, 4),
	  -EOPNOTSUPP, false, 0, false, false, 0, 0, "LDR (literal) T2" },

	/* ===== C2.3.7.8 signed (register offset) ===== */
	{ T32_HW1(1,0,0,1,3), T32_HW2_REG(2,0,4),
	  0, false, 1, false, true, 2, 3, "LDRSB (reg) T2" },
	{ T32_HW1(1,0,1,1,3), T32_HW2_REG(2,0,4),
	  0, false, 2, false, true, 2, 3, "LDRSH (reg) T2" },
	/* Hint: PLI (reg) T1 -- S=1 Rt=1111 size=00 */
	{ T32_HW1(1,0,0,1,3), T32_HW2_REG(15,0,4),
	  0, true, 0, false, false, 0, 0, "PLI (reg) T1" },

	/* ===== C2.3.7.9/10/12 signed imm8 post / neg / pre ===== */
	{ T32_HW1(1,0,0,1,3), T32_HW2_IMM8(2, PUW_POST_UP, 8),
	  0, false, 1, false, true, 2, 3, "LDRSB imm8 post+" },
	{ T32_HW1(1,0,1,1,3), T32_HW2_IMM8(2, PUW_PRE_DN, 8),
	  0, false, 2, false, true, 2, 3, "LDRSH imm8 pre-" },
	{ T32_HW1(1,0,0,1,3), T32_HW2_IMM8(2, PUW_NEG, 8),
	  0, false, 1, false, true, 2, 3, "LDRSB imm8 neg" },
	/* Hint: PLI (imm) T2 (negative), S=1 Rt=1111 size=00 */
	{ T32_HW1(1,0,0,1,3), T32_HW2_IMM8(15, PUW_NEG, 8),
	  0, true, 0, false, false, 0, 0, "PLI (imm neg) T2" },
	/* Unprivileged LDRSBT/LDRSHT => reject */
	{ T32_HW1(1,0,0,1,3), T32_HW2_IMM8(2, PUW_UNPRIV, 8),
	  -EOPNOTSUPP, false, 0, false, false, 0, 0, "LDRSBT (unpriv)" },

	/* ===== C2.3.7.13 signed imm12 positive ===== */
	{ T32_HW1(1,1,0,1,3), T32_HW2_IMM12(2, 4),
	  0, false, 1, false, true, 2, 3, "LDRSB (imm12) T1" },
	{ T32_HW1(1,1,1,1,3), T32_HW2_IMM12(2, 4),
	  0, false, 2, false, true, 2, 3, "LDRSH (imm12) T1" },
	/* Hint: PLI (imm) T1 -- S=1 U=1 size=00 Rt=1111 */
	{ T32_HW1(1,1,0,1,3), T32_HW2_IMM12(15, 4),
	  0, true, 0, false, false, 0, 0, "PLI (imm12) T1" },
	/* "Reserved hint, behaves as NOP" at signed imm12, size=01, Rt=1111 */
	{ T32_HW1(1,1,1,1,3), T32_HW2_IMM12(15, 4),
	  0, true, 0, false, false, 0, 0, "Reserved hint (size=01) NOP" },

	/* ===== C2.3.7.14 signed literal => reject ===== */
	{ T32_HW1(1,1,0,1,0xf), T32_HW2_IMM12(2, 4),
	  -EOPNOTSUPP, false, 0, false, false, 0, 0, "LDRSB (literal) T1" },

	/* ===== Reserved: size=11 ===== */
	{ T32_HW1(0,1,3,1,3), T32_HW2_IMM12(2, 4),
	  -EOPNOTSUPP, false, 0, false, false, 0, 0, "reserved size=11" },
	/* Reserved: signed + word (S=1 SS=10) */
	{ T32_HW1(1,1,2,1,3), T32_HW2_IMM12(2, 4),
	  -EOPNOTSUPP, false, 0, false, false, 0, 0, "reserved sign+word" },
	/* Reserved: signed + store (L=0) */
	{ T32_HW1(1,0,0,0,3), T32_HW2_REG(2,0,4),
	  -EOPNOTSUPP, false, 0, false, false, 0, 0, "reserved sign+store" },
	/* LDR (unsigned, imm12) Rt=15 size=10 => LDR.W PC,[Rn,#imm12].
	 * This is the FDPIC PLT tail (`ldr.w pc, [ip]`, encoding f8dc fxxx).
	 * Emulator must translate VA and patch the exception frame PC.
	 */
	{ T32_HW1(0,1,2,1,3), T32_HW2_IMM12(15, 4),
	  0, false, 4, false, false, 15, 3, "LDR.W PC,[Rn,#imm12] T3", true },
	/* Exact real-world encoding observed in uClibc PLT at +f4fc: `ldr.w
	 * pc, [ip]` => hw1=0xF8DC hw2=0xF000.  Rn=r12, Rt=PC, imm12=0. */
	{ 0xF8DC, 0xF000,
	  0, false, 4, false, false, 15, 12, "LDR.W PC,[r12] (FDPIC PLT)", true },
	/* LDR (unsigned, imm8 pre-indexed) Rt=PC word: also load-to-PC. */
	{ T32_HW1(0,0,2,1,3), T32_HW2_IMM8(15, PUW_PRE_UP, 8),
	  0, false, 4, false, false, 15, 3, "LDR.W PC,[Rn,#imm8]!", true },
	/* LDR (unsigned, reg) Rt=PC word: also load-to-PC. */
	{ T32_HW1(0,0,2,1,3), T32_HW2_REG(15,0,4),
	  0, false, 4, false, false, 15, 3, "LDR.W PC,[Rn,Rm]", true },
	/* STR to PC Rt=15, reject */
	{ T32_HW1(0,1,2,0,3), T32_HW2_IMM12(15, 4),
	  -EOPNOTSUPP, false, 0, false, false, 0, 0, "STR with Rt=PC" },

	/* ===== Not "Load/store single" at all: must be rejected =====
	 * Neighbour classes the single-class decoder does NOT own.  LDRD
	 * (imm) is emulated by svm_decode_thumb32_ldst_dual(), so it must
	 * still be -EOPNOTSUPP here (the single decoder does not know
	 * about it).
	 */
	/* LDRD (imm):  (hw1 & 0xFE40) == 0xE840 (bit patterns from DDI0553B
	 * C2.3.5 "Load/store dual"). */
	{ 0xE9D3, 0x2304, -EOPNOTSUPP, false, 0, 0, 0, 0, 0, "LDRD (imm) [single-class reject]" },
	/* LDMIA (T2):  (hw1 & 0xFFD0) == 0xE890 */
	{ 0xE893, 0x0003, -EOPNOTSUPP, false, 0, 0, 0, 0, 0, "LDMIA (T2) [not us]" },
	/* LDREX:       (hw1 & 0xFFF0) == 0xE850 */
	{ 0xE853, 0x2F00, -EOPNOTSUPP, false, 0, 0, 0, 0, 0, "LDREX [not us]" },
	/* VLDR (FP):   (hw1 & 0xFE10) == 0xED10 */
	{ 0xED93, 0x0A00, -EOPNOTSUPP, false, 0, 0, 0, 0, 0, "VLDR [not us]" },
};

/*
 * Dedicated self-test vectors for the LDRD/STRD (T1) decoder
 * (svm_decode_thumb32_ldst_dual).  Covers:
 *
 *   - every legal (P, U, W) addressing mode with L=1 (LDRD) and L=0 (STRD);
 *   - Rt==Rt2 (UNPREDICTABLE) reject path on LDRD and an OK-shape on STRD
 *     (STRD with Rt==Rt2 is well-defined, just writes the same value twice);
 *   - Rt=15 / Rt2=15 reject;
 *   - LDRD literal (Rn=15) reject;
 *   - LDRD with writeback where Rn aliases Rt/Rt2 reject;
 *   - LDREX sibling (bit 6 = 0) must miss the dual class and return
 *     -EOPNOTSUPP;
 *   - P=0 W=0 (undefined slot) reject.
 *
 * Encoding helpers for LDRD/STRD T1:
 *   hw1 = 1110 100 P U 1 W L Rn    (bit 6 = 1 for dual)
 *   hw2 = Rt(4) Rt2(4) imm8(8)
 */
#define T32_HW1_DUAL(P, U, W, L, Rn)	\
	(u16)(0xE840u | (((P) & 1u) << 8) | (((U) & 1u) << 7) | \
	      (((W) & 1u) << 5) | (((L) & 1u) << 4) | ((Rn) & 0xfu))
#define T32_HW2_DUAL(Rt, Rt2, imm8)	\
	(u16)((((Rt) & 0xfu) << 12) | (((Rt2) & 0xfu) << 8) | ((imm8) & 0xffu))

struct svm_t32_dual_selftest_vector {
	u16 hw1;
	u16 hw2;
	int  expect_ret;		/* 0 or -EOPNOTSUPP */
	bool expect_store;
	bool expect_post;
	bool expect_wb;
	bool expect_u;
	unsigned int expect_rt;
	unsigned int expect_rt2;
	unsigned int expect_rn;
	unsigned int expect_imm8;
	const char *name;
};

static const struct svm_t32_dual_selftest_vector svm_t32_dual_vectors[] __initconst = {
	/* ===== LDRD (imm) T1 -- legal addressing modes ===== */
	/* offset-only (P=1 U=1 W=0 L=1), Rt=r2, Rt2=r3, Rn=r4, imm8=1 */
	{ T32_HW1_DUAL(1,1,0,1,4), T32_HW2_DUAL(2,3,1),
	  0, false, false, false, true,  2, 3, 4, 1, "LDRD imm offset+" },
	/* offset-only negative (P=1 U=0 W=0 L=1) */
	{ T32_HW1_DUAL(1,0,0,1,4), T32_HW2_DUAL(2,3,1),
	  0, false, false, false, false, 2, 3, 4, 1, "LDRD imm offset-" },
	/* pre-indexed +  (P=1 U=1 W=1 L=1) */
	{ T32_HW1_DUAL(1,1,1,1,4), T32_HW2_DUAL(2,3,2),
	  0, false, false, true,  true,  2, 3, 4, 2, "LDRD imm pre+" },
	/* pre-indexed -  (P=1 U=0 W=1 L=1) */
	{ T32_HW1_DUAL(1,0,1,1,4), T32_HW2_DUAL(2,3,2),
	  0, false, false, true,  false, 2, 3, 4, 2, "LDRD imm pre-" },
	/* post-indexed + (P=0 U=1 W=1 L=1) */
	{ T32_HW1_DUAL(0,1,1,1,4), T32_HW2_DUAL(2,3,3),
	  0, false, true,  true,  true,  2, 3, 4, 3, "LDRD imm post+" },
	/* post-indexed - (P=0 U=0 W=1 L=1) */
	{ T32_HW1_DUAL(0,0,1,1,4), T32_HW2_DUAL(2,3,3),
	  0, false, true,  true,  false, 2, 3, 4, 3, "LDRD imm post-" },

	/* ===== STRD (imm) T1 -- legal addressing modes ===== */
	{ T32_HW1_DUAL(1,1,0,0,4), T32_HW2_DUAL(2,3,1),
	  0, true,  false, false, true,  2, 3, 4, 1, "STRD imm offset+" },
	{ T32_HW1_DUAL(1,0,0,0,4), T32_HW2_DUAL(2,3,1),
	  0, true,  false, false, false, 2, 3, 4, 1, "STRD imm offset-" },
	{ T32_HW1_DUAL(1,1,1,0,4), T32_HW2_DUAL(2,3,2),
	  0, true,  false, true,  true,  2, 3, 4, 2, "STRD imm pre+" },
	{ T32_HW1_DUAL(0,1,1,0,4), T32_HW2_DUAL(2,3,3),
	  0, true,  true,  true,  true,  2, 3, 4, 3, "STRD imm post+" },

	/* ===== Reject paths ===== */
	/* P=0 W=0 undefined slot */
	{ T32_HW1_DUAL(0,1,0,1,4), T32_HW2_DUAL(2,3,1),
	  -EOPNOTSUPP, false, false, false, false, 0, 0, 0, 0, "LDRD P=0 W=0 (undef)" },
	/* LDRD literal Rn=15 */
	{ T32_HW1_DUAL(1,1,0,1,0xf), T32_HW2_DUAL(2,3,1),
	  -EOPNOTSUPP, false, false, false, false, 0, 0, 0, 0, "LDRD literal Rn=15" },
	/* STRD literal Rn=15 (not a defined encoding but reject all the same) */
	{ T32_HW1_DUAL(1,1,0,0,0xf), T32_HW2_DUAL(2,3,1),
	  -EOPNOTSUPP, false, false, false, false, 0, 0, 0, 0, "STRD Rn=15 (reject)" },
	/* Rt=PC on LDRD */
	{ T32_HW1_DUAL(1,1,0,1,4), T32_HW2_DUAL(15,3,1),
	  -EOPNOTSUPP, false, false, false, false, 0, 0, 0, 0, "LDRD Rt=PC" },
	/* Rt=SP cannot be published by exception return. */
	{ T32_HW1_DUAL(1,1,0,1,4), T32_HW2_DUAL(13,3,1),
	  -EOPNOTSUPP, false, false, false, false, 0, 0, 0, 0, "LDRD Rt=SP" },
	/* Rt2=PC on LDRD */
	{ T32_HW1_DUAL(1,1,0,1,4), T32_HW2_DUAL(2,15,1),
	  -EOPNOTSUPP, false, false, false, false, 0, 0, 0, 0, "LDRD Rt2=PC" },
	/* Rt=PC on STRD */
	{ T32_HW1_DUAL(1,1,0,0,4), T32_HW2_DUAL(15,3,1),
	  -EOPNOTSUPP, false, false, false, false, 0, 0, 0, 0, "STRD Rt=PC" },
	/* Rt==Rt2 on LDRD => UNPREDICTABLE */
	{ T32_HW1_DUAL(1,1,0,1,4), T32_HW2_DUAL(2,2,1),
	  -EOPNOTSUPP, false, false, false, false, 0, 0, 0, 0, "LDRD Rt==Rt2" },
	/* LDRD writeback aliasing Rn==Rt */
	{ T32_HW1_DUAL(1,1,1,1,4), T32_HW2_DUAL(4,3,2),
	  -EOPNOTSUPP, false, false, false, false, 0, 0, 0, 0, "LDRD wb Rn==Rt" },
	/* LDRD writeback aliasing Rn==Rt2 */
	{ T32_HW1_DUAL(1,1,1,1,4), T32_HW2_DUAL(2,4,2),
	  -EOPNOTSUPP, false, false, false, false, 0, 0, 0, 0, "LDRD wb Rn==Rt2" },
	/* LDREX sibling (bit 6 = 0) in C2.3.5 => must not match dual class */
	{ 0xE853, 0x2F00,
	  -EOPNOTSUPP, false, false, false, false, 0, 0, 0, 0, "LDREX (bit6=0)" },

	/* ===== STRD with Rt==Rt2 is architecturally well-defined ===== */
	{ T32_HW1_DUAL(1,1,0,0,4), T32_HW2_DUAL(2,2,1),
	  0, true, false, false, true, 2, 2, 4, 1, "STRD Rt==Rt2 (ok)" },
};

/*
 * Dedicated self-test vectors for the LDM/STM (T1/T2) decoder
 * (svm_decode_thumb32_ldst_block).  Covers:
 *
 *   - LDMIA/STMIA T2 with and without writeback, varying register counts;
 *   - LDMDB/STMDB T1 with and without writeback;
 *   - POP (LDMIA SP!, {...}) and PUSH (STMDB SP!, {...}) shapes;
 *   - reject: reg_list == 0, SP in list (bit 13), LDM with Rn in list +
 *     writeback, STM with PC in list, LDM with PC+LR both, LDM with PC
 *     (interwork), Rn=15.
 *
 * Encoding: hw1 = 1110 100 P U 0 W L Rn, hw2 = P M 0 register_list(13).
 * bit 6 of hw1 is 0 (= multi-register), distinguishing from dual.
 */
#define T32_HW1_BLK(P, U, W, L, Rn)	\
	(u16)(0xE800u | (((P) & 1u) << 8) | (((U) & 1u) << 7) | \
	      (((W) & 1u) << 5) | (((L) & 1u) << 4) | ((Rn) & 0xfu))

struct svm_t32_block_selftest_vector {
	u16 hw1;
	u16 hw2;
	int  expect_ret;		/* 0 or -EOPNOTSUPP */
	bool expect_store;
	bool expect_decrement;
	bool expect_wb;
	unsigned int expect_rn;
	u16 expect_reg_list;
	unsigned int expect_reg_count;
	const char *name;
};

static const struct svm_t32_block_selftest_vector svm_t32_block_vectors[] __initconst = {
	/* ===== LDMIA (T2) L=1 P=0 U=1 ===== */
	/* LDMIA r4, {r0,r1}  -- no writeback, 2 regs */
	{ T32_HW1_BLK(0,1,0,1,4), 0x0003,
	  0, false, false, false, 4, 0x0003, 2, "LDMIA r4, {r0,r1}" },
	/* LDMIA r9!, {r0-r7}  -- writeback, 8 regs (Rn outside list) */
	{ T32_HW1_BLK(0,1,1,1,9), 0x00FF,
	  0, false, false, true,  9, 0x00FF, 8, "LDMIA r9!, {r0-r7}" },
	/* LDMIA r9, {r0-r7,lr}  -- no writeback, 9 regs incl LR */
	{ T32_HW1_BLK(0,1,0,1,9), 0x40FF,
	  0, false, false, false, 9, 0x40FF, 9, "LDMIA r9, {r0-r7,lr}" },
	/* POP equivalent: LDMIA SP!, {r4-r7} */
	{ T32_HW1_BLK(0,1,1,1,13), 0x00F0,
	  0, false, false, true,  13, 0x00F0, 4, "POP {r4-r7} (LDMIA sp!)" },

	/* ===== STMIA (T2) L=0 P=0 U=1 ===== */
	/* STMIA r4, {r0,r1}  -- no writeback */
	{ T32_HW1_BLK(0,1,0,0,4), 0x0003,
	  0, true, false, false, 4, 0x0003, 2, "STMIA r4, {r0,r1}" },
	/* STMIA r4!, {r0-r3}  -- writeback */
	{ T32_HW1_BLK(0,1,1,0,4), 0x000F,
	  0, true, false, true,  4, 0x000F, 4, "STMIA r4!, {r0-r3}" },

	/* ===== LDMDB (T1) L=1 P=1 U=0 ===== */
	/* LDMDB r4, {r0,r1}  -- no writeback */
	{ T32_HW1_BLK(1,0,0,1,4), 0x0003,
	  0, false, true, false, 4, 0x0003, 2, "LDMDB r4, {r0,r1}" },
	/* LDMDB r4!, {r0-r3}  -- writeback */
	{ T32_HW1_BLK(1,0,1,1,4), 0x000F,
	  0, false, true, true,  4, 0x000F, 4, "LDMDB r4!, {r0-r3}" },

	/* ===== STMDB (T1) L=0 P=1 U=0 ===== */
	/* STMDB r4, {r0,r1}  -- no writeback */
	{ T32_HW1_BLK(1,0,0,0,4), 0x0003,
	  0, true, true, false, 4, 0x0003, 2, "STMDB r4, {r0,r1}" },
	/* PUSH equivalent: STMDB SP!, {r4-r7,lr} */
	{ T32_HW1_BLK(1,0,1,0,13), 0x40F0,
	  0, true, true, true,  13, 0x40F0, 5, "PUSH {r4-r7,lr} (STMDB sp!)" },
	/* STMDB r4!, {r0-r3,lr}  -- writeback, 5 regs */
	{ T32_HW1_BLK(1,0,1,0,4), 0x400F,
	  0, true, true, true,  4, 0x400F, 5, "STMDB r4!, {r0-r3,lr}" },

	/* ===== Reject: reg_list == 0 (UNPREDICTABLE) ===== */
	{ T32_HW1_BLK(0,1,0,1,4), 0x0000,
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "LDMIA reg_list=0" },
	{ T32_HW1_BLK(1,0,1,0,4), 0x0000,
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "STMDB reg_list=0" },

	/* ===== Reject: SP (bit 13) in register list ===== */
	{ T32_HW1_BLK(0,1,1,1,4), 0x2007,
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "LDMIA SP-in-list" },
	{ T32_HW1_BLK(1,0,1,0,4), 0x2003,
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "STMDB SP-in-list" },

	/* ===== Reject: LDM writeback with Rn in register list ===== */
	{ T32_HW1_BLK(0,1,1,1,4), 0x0013,   /* Rn=r4 in list of r0,r1,r4 */
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "LDMIA wb Rn-in-list" },

	/* ===== Reject: STM writeback with Rn in register list ===== */
	{ T32_HW1_BLK(0,1,1,0,4), 0x0013,
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "STMIA wb Rn-in-list" },

	/* ===== Reject: STM with PC in list ===== */
	{ T32_HW1_BLK(0,1,0,0,4), 0x8003,
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "STMIA PC-in-list" },
	{ T32_HW1_BLK(1,0,1,0,13), 0x8003,
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "STMDB PC-in-list" },

	/* ===== Reject: LDM with PC + LR (interwork branch ambiguity) ===== */
	{ T32_HW1_BLK(0,1,1,1,13), 0xC000,
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "LDMIA PC+LR" },

	/* ===== Reject: LDM with PC (POP {..,pc}) ===== */
	{ T32_HW1_BLK(0,1,1,1,13), 0x80F0,
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "POP {r4-r7,pc}" },

	/* ===== Reject: Rn == 15 (UNPREDICTABLE for LDM/STM) ===== */
	{ T32_HW1_BLK(0,1,0,1,15), 0x0003,
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "LDMIA Rn=PC" },

	/* ===== Reject: P==U (reserved / RFE / SRS slots) ===== */
	{ T32_HW1_BLK(0,0,0,1,4), 0x0003,
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "P=0 U=0 reserved" },
	{ T32_HW1_BLK(1,1,0,1,4), 0x0003,
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "P=1 U=1 reserved" },

	/* ===== Sibling-class reject: LDRD (bit 6 = 1) must NOT match ===== */
	{ 0xE9D4, 0x2301,
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "LDRD (bit6=1)" },
	/* LDREX (bit 6 = 1) must NOT match block class */
	{ 0xE853, 0x2F00,
	  -EOPNOTSUPP, false, false, false, 0, 0, 0, "LDREX (bit6=1)" },
};

/*
 * Dedicated self-test vectors for the exclusive / ordered decoder
 * (svm_decode_thumb32_excl).  Covers:
 *
 *   - LDREX / STREX T1 decode including imm8 propagation and
 *     Rd != Rn, Rd != Rt UNPREDICTABLE rejects;
 *   - LDREXB / LDREXH / STREXB / STREXH T1 decode (P-341), with the
 *     store-exclusive Rd taken from hw2[3:0] and its rejects;
 *   - LDAEX{B,H} / STLEX{B,H} / STLEX T1 decode including Rd field rejects;
 *   - LDA / STL T1 decode;
 *   - hw2 op rejects for the forms this decoder does not handle
 *     (LDAB / LDAH, the doubleword forms, TBB / TBH);
 *   - sibling-class rejects (LDRD, 0xE860 prefix) must miss the
 *     0xFFE0 prefix.
 *
 * Encoding helpers (every encoding cross-checked against GNU as
 * -march=armv8.1-m.main disassembly):
 *   LDREX/STREX:  hw1 = 1110 1000 010 L Rn, hw2 = Rt (Rd|1111) imm8
 *   0xE8C0 family: hw1 = 1110 1000 110 L Rn, hw2 = Rt 1111 op (Rd|1111)
 *     op 0100 B / 0101 H exclusive, 1100 B / 1101 H / 1110 word
 *     acquire-release exclusive, 1010 LDA/STL.
 */
#define T32_HW1_LDREX(L, Rn)	\
	(u16)(0xE840u | (((L) & 1u) << 4) | ((Rn) & 0xfu))
#define T32_HW1_LDAEX(L, Rn)	\
	(u16)(0xE8C0u | (((L) & 1u) << 4) | ((Rn) & 0xfu))
#define T32_HW2_LDREX(Rt, imm8)	\
	(u16)((((Rt) & 0xfu) << 12) | 0xF00u | ((imm8) & 0xffu))
#define T32_HW2_STREX(Rt, Rd, imm8)	\
	(u16)((((Rt) & 0xfu) << 12) | (((Rd) & 0xfu) << 8) | ((imm8) & 0xffu))
#define T32_HW2_E8C0(Rt, op, low)	\
	(u16)((((Rt) & 0xfu) << 12) | 0x0F00u | (((op) & 0xfu) << 4) | \
	      ((low) & 0xfu))
#define T32_HW2_LDAEX(Rt)		T32_HW2_E8C0(Rt, 0xE, 0xF)
#define T32_HW2_STLEX(Rt, Rd)		T32_HW2_E8C0(Rt, 0xE, Rd)
#define T32_HW2_LDASTL(Rt)		T32_HW2_E8C0(Rt, 0xA, 0xF)

struct svm_t32_excl_selftest_vector {
	u16 hw1;
	u16 hw2;
	int  expect_ret;			/* 0 or -EOPNOTSUPP */
	enum svm_t32_excl_kind expect_kind;
	unsigned int expect_rn;
	unsigned int expect_rt;
	unsigned int expect_rd;
	unsigned int expect_imm8;
	const char *name;
	unsigned int expect_size;		/* bytes, success rows only */
};

static const struct svm_t32_excl_selftest_vector svm_t32_excl_vectors[] __initconst = {
	/* ===== LDREX / STREX T1 ===== */
	/* LDREX r3, [r0, #0]  -- the exact svm_init_static die vector */
	{ T32_HW1_LDREX(1, 0), T32_HW2_LDREX(3, 0),
	  0, SVM_EXCL_LDREX, 0, 3, 0, 0, "LDREX r3,[r0]", 4 },
	/* LDREX r2, [r5, #16] */
	{ T32_HW1_LDREX(1, 5), T32_HW2_LDREX(2, 4),
	  0, SVM_EXCL_LDREX, 5, 2, 0, 4, "LDREX r2,[r5,#16]", 4 },
	/* STREX r1, r2, [r3, #0] */
	{ T32_HW1_LDREX(0, 3), T32_HW2_STREX(2, 1, 0),
	  0, SVM_EXCL_STREX, 3, 2, 1, 0, "STREX r1,r2,[r3]", 4 },
	/* STREX r4, r5, [r6, #8] */
	{ T32_HW1_LDREX(0, 6), T32_HW2_STREX(5, 4, 2),
	  0, SVM_EXCL_STREX, 6, 5, 4, 2, "STREX r4,r5,[r6,#8]", 4 },
	/* STREX Rd==Rn UNPREDICTABLE -- reject */
	{ T32_HW1_LDREX(0, 3), T32_HW2_STREX(2, 3, 0),
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "STREX Rd==Rn" },
	/* STREX Rd==Rt UNPREDICTABLE -- reject */
	{ T32_HW1_LDREX(0, 3), T32_HW2_STREX(2, 2, 0),
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "STREX Rd==Rt" },
	/* LDREX Rt=PC => reject */
	{ T32_HW1_LDREX(1, 3), T32_HW2_LDREX(15, 0),
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "LDREX Rt=PC" },
	/* LDREX Rn=PC => reject */
	{ T32_HW1_LDREX(1, 15), T32_HW2_LDREX(2, 0),
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "LDREX Rn=PC" },

	/* ===== LDREXB / LDREXH / STREXB / STREXH T1 (P-341) ===== */
	/* LDREXB sl, [r6] = e8d6 af4f -- the P-331 std::atomic<bool> fault */
	{ 0xE8D6, 0xAF4F,
	  0, SVM_EXCL_LDREX, 6, 10, 0, 0, "LDREXB sl,[r6]", 1 },
	/* LDREXH r3, [r0] = e8d0 3f5f */
	{ 0xE8D0, 0x3F5F,
	  0, SVM_EXCL_LDREX, 0, 3, 0, 0, "LDREXH r3,[r0]", 2 },
	/* STREXB r1, r2, [r3] = e8c3 2f41 */
	{ 0xE8C3, 0x2F41,
	  0, SVM_EXCL_STREX, 3, 2, 1, 0, "STREXB r1,r2,[r3]", 1 },
	/* STREXH r4, r5, [r6] = e8c6 5f54 */
	{ 0xE8C6, 0x5F54,
	  0, SVM_EXCL_STREX, 6, 5, 4, 0, "STREXH r4,r5,[r6]", 2 },
	/* STREXB Rd==Rn / Rd==Rt UNPREDICTABLE -- reject */
	{ 0xE8C3, 0x2F43,
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "STREXB Rd==Rn" },
	{ 0xE8C3, 0x2F42,
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "STREXB Rd==Rt" },
	/* STREXB Rd=PC / Rd=SP -- reject */
	{ 0xE8C3, 0x2F4F,
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "STREXB Rd=PC" },
	{ 0xE8C3, 0x2F4D,
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "STREXB Rd=SP" },
	/* LDREXB Rt=SP / Rt=PC -- reject */
	{ 0xE8D0, 0xDF4F,
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "LDREXB Rt=SP" },
	{ 0xE8D0, 0xFF5F,
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "LDREXH Rt=PC" },
	/* LDREXB with hw2[3:0] != 1111 -- reject */
	{ 0xE8D0, 0x3F40,
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "LDREXB hw2[3:0]!=1111" },
	/* STREXB with hw2[11:8] != 1111 -- reject */
	{ 0xE8C3, 0x2041,
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "STREXB hw2[11:8]!=1111" },
	/* LDREXB Rn=PC -- reject */
	{ 0xE8DF, 0x3F4F,
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "LDREXB Rn=PC" },

	/* ===== LDAEX{,B,H} / STLEX{,B,H} T1 ===== */
	/* LDAEX r3, [r0] = e8d0 3fef */
	{ T32_HW1_LDAEX(1, 0), T32_HW2_LDAEX(3),
	  0, SVM_EXCL_LDAEX, 0, 3, 0, 0, "LDAEX r3,[r0]", 4 },
	/* STLEX r1, r2, [r3] = e8c3 2fe1 (Rd in hw2[3:0]) */
	{ T32_HW1_LDAEX(0, 3), T32_HW2_STLEX(2, 1),
	  0, SVM_EXCL_STLEX, 3, 2, 1, 0, "STLEX r1,r2,[r3]", 4 },
	/* STLEX Rd==Rn reject */
	{ T32_HW1_LDAEX(0, 3), T32_HW2_STLEX(2, 3),
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "STLEX Rd==Rn" },
	/* The pre-P-341 STLEX layout (Rd in hw2[11:8]) is not STLEX */
	{ T32_HW1_LDAEX(0, 3), 0x21EF,
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "STLEX Rd@[11:8] (reject)" },
	/* LDAEXB r3, [r0] = e8d0 3fcf */
	{ T32_HW1_LDAEX(1, 0), T32_HW2_E8C0(3, 0xC, 0xF),
	  0, SVM_EXCL_LDAEX, 0, 3, 0, 0, "LDAEXB r3,[r0]", 1 },
	/* LDAEXH r3, [r0] = e8d0 3fdf */
	{ T32_HW1_LDAEX(1, 0), T32_HW2_E8C0(3, 0xD, 0xF),
	  0, SVM_EXCL_LDAEX, 0, 3, 0, 0, "LDAEXH r3,[r0]", 2 },
	/* STLEXB r1, r2, [r3] = e8c3 2fc1 */
	{ T32_HW1_LDAEX(0, 3), T32_HW2_E8C0(2, 0xC, 1),
	  0, SVM_EXCL_STLEX, 3, 2, 1, 0, "STLEXB r1,r2,[r3]", 1 },
	/* STLEXH r1, r2, [r3] = e8c3 2fd1 */
	{ T32_HW1_LDAEX(0, 3), T32_HW2_E8C0(2, 0xD, 1),
	  0, SVM_EXCL_STLEX, 3, 2, 1, 0, "STLEXH r1,r2,[r3]", 2 },

	/* ===== LDA / STL T1 ===== */
	/* LDA r3, [r0] */
	{ T32_HW1_LDAEX(1, 0), T32_HW2_LDASTL(3),
	  0, SVM_ORD_LDA, 0, 3, 0, 0, "LDA r3,[r0]", 4 },
	{ T32_HW1_LDAEX(1, 0), T32_HW2_LDASTL(13),
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "LDA SP,[r0] (reject)" },
	/* STL r5, [r7] */
	{ T32_HW1_LDAEX(0, 7), T32_HW2_LDASTL(5),
	  0, SVM_ORD_STL, 7, 5, 0, 0, "STL r5,[r7]", 4 },

	/* ===== Forms this decoder does not handle => reject ===== */
	/* LDAEXD-shaped (op 1111; no doubleword exclusive on M-profile) */
	{ T32_HW1_LDAEX(1, 0), T32_HW2_E8C0(3, 0xF, 0xF),
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "LDAEXD-shaped (reject)" },
	/* LDREXD-shaped (op 0111; not supported in v7-M/v8-M) */
	{ T32_HW1_LDAEX(1, 0), (u16)(0x3000u | 0x047Fu),
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "LDREXD-shaped (reject)" },
	{ T32_HW1_LDAEX(1, 0), T32_HW2_E8C0(3, 0x7, 0xF),
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "LDREXD op=0111 (reject)" },
	/* STREXD-shaped (op 0111) */
	{ T32_HW1_LDAEX(0, 3), T32_HW2_E8C0(2, 0x7, 1),
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "STREXD op=0111 (reject)" },
	/* LDAB r3, [r0] -- hw2 low byte 0x8F */
	{ T32_HW1_LDAEX(1, 0), (u16)(0x3000u | 0x0F8Fu),
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "LDAB (reject)" },
	/* LDAH r3, [r0] -- hw2 low byte 0x9F */
	{ T32_HW1_LDAEX(1, 0), (u16)(0x3000u | 0x0F9Fu),
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "LDAH (reject)" },
	/* STLB r3, [r0] = e8c0 3f8f */
	{ T32_HW1_LDAEX(0, 0), (u16)(0x3000u | 0x0F8Fu),
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "STLB (reject)" },
	/* 0xE860 prefix (hw1 bit5=1) lies outside the exclusive masks */
	{ (u16)(0xE860u | 0x10u | 0x0u), T32_HW2_LDREX(3, 0),
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "0xE870 prefix (reject)" },
	{ (u16)(0xE860u | 0x0u | 0x3u), 0x2140,
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "0xE863 prefix (reject)" },

	/* ===== Sibling-class must miss: LDRD (bit 6 = 1 with W bit set) ===== */
	{ 0xE9D3, 0x2304,
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "LDRD (should miss excl)" },
	/* TBB: hw1 = 1110 1000 1101 Rn, hw2 = 1111 0000 0000 Rm.
	 * TBB has hw2[11:8] = 0000 and op 0000 => reject.
	 */
	{ 0xE8D3, 0xF004,
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "TBB (reject)" },
	/* TBH: hw2 = 1111 0000 0001 Rm -- same principle */
	{ 0xE8D3, 0xF014,
	  -EOPNOTSUPP, 0, 0, 0, 0, 0, "TBH (reject)" },
};
/*
 * --------------------------------------------------------------------
 * Thumb-16 load/store decode self-test vectors
 * --------------------------------------------------------------------
 *
 * Covers every encoding handled by svm_decode_thumb16_ldst(): register
 * offset (C2.2.4), imm5 word/byte (C2.2.5), imm5 halfword (C2.2.6),
 * SP-relative imm8 word (C2.2.7), LDM/STM T1 (C2.2.10), PUSH/POP T1
 * (C2.2.9.5), plus reject paths (LDR literal, POP-with-PC, empty list,
 * STM with Rn in list but not the lowest).
 *
 * Encoding helpers build hw1 mechanically from the DDI0553B bit
 * diagrams.  All operands fit in R0..R7 except where noted.
 */
#define T16_REG(BHL, Rm, Rn, Rt)	\
	(u16)(0x5000u | (((BHL) & 0x7u) << 9) | (((Rm) & 0x7u) << 6) | \
	      (((Rn) & 0x7u) << 3) | ((Rt) & 0x7u))
#define T16_IMM5_WB(B, L, imm5, Rn, Rt)	\
	(u16)(0x6000u | (((B) & 1u) << 12) | (((L) & 1u) << 11) | \
	      (((imm5) & 0x1fu) << 6) | (((Rn) & 0x7u) << 3) | ((Rt) & 0x7u))
#define T16_IMM5_HW(L, imm5, Rn, Rt)	\
	(u16)(0x8000u | (((L) & 1u) << 11) | \
	      (((imm5) & 0x1fu) << 6) | (((Rn) & 0x7u) << 3) | ((Rt) & 0x7u))
#define T16_SP_REL(L, Rt, imm8)	\
	(u16)(0x9000u | (((L) & 1u) << 11) | (((Rt) & 0x7u) << 8) | \
	      ((imm8) & 0xffu))
#define T16_LDM(Rn, list)	\
	(u16)(0xC800u | (((Rn) & 0x7u) << 8) | ((list) & 0xffu))
#define T16_STM(Rn, list)	\
	(u16)(0xC000u | (((Rn) & 0x7u) << 8) | ((list) & 0xffu))
#define T16_PUSH(M, list)	\
	(u16)(0xB400u | (((M) & 1u) << 8) | ((list) & 0xffu))
#define T16_POP(P, list)	\
	(u16)(0xBC00u | (((P) & 1u) << 8) | ((list) & 0xffu))
#define T16_LDR_LITERAL(Rt, imm8)	\
	(u16)(0x4800u | (((Rt) & 0x7u) << 8) | ((imm8) & 0xffu))

struct svm_t16_selftest_vector {
	u16 insn;
	int expect_ret;			/* 0 or -EOPNOTSUPP */
	enum svm_t16_ldst_kind expect_kind;
	bool expect_block;
	bool expect_store;
	bool expect_sign;
	bool expect_decrement;
	bool expect_wb;
	unsigned int expect_size;
	unsigned int expect_rt;
	unsigned int expect_rn;
	u16 expect_reg_list;
	unsigned int expect_reg_count;
	const char *name;
};

#define T16_OK_SINGLE(_insn, _kind, _store, _sign, _size, _rt, _rn, _name) \
	{ (_insn), 0, (_kind), false, (_store), (_sign), false, false, \
	  (_size), (_rt), (_rn), 0, 0, (_name) }

#define T16_OK_BLOCK(_insn, _kind, _store, _dec, _wb, _rn, _list, _count, _name) \
	{ (_insn), 0, (_kind), true, (_store), false, (_dec), (_wb), \
	  4, 0, (_rn), (_list), (_count), (_name) }

#define T16_REJECT(_insn, _name) \
	{ (_insn), -EOPNOTSUPP, 0, false, false, false, false, false, \
	  0, 0, 0, 0, 0, (_name) }

static const struct svm_t16_selftest_vector svm_t16_vectors[] __initconst = {
	/* ===== C2.2.4 Load/store (register offset) ===== */
	T16_OK_SINGLE(T16_REG(0, 2, 3, 1), SVM_T16_REG,
		      true,  false, 4, 1, 3, "STR   (reg) T1"),
	T16_OK_SINGLE(T16_REG(1, 2, 3, 1), SVM_T16_REG,
		      true,  false, 2, 1, 3, "STRH  (reg) T1"),
	T16_OK_SINGLE(T16_REG(2, 2, 3, 1), SVM_T16_REG,
		      true,  false, 1, 1, 3, "STRB  (reg) T1"),
	T16_OK_SINGLE(T16_REG(3, 2, 3, 1), SVM_T16_REG,
		      false, true,  1, 1, 3, "LDRSB (reg) T1"),
	T16_OK_SINGLE(T16_REG(4, 2, 3, 1), SVM_T16_REG,
		      false, false, 4, 1, 3, "LDR   (reg) T1"),
	T16_OK_SINGLE(T16_REG(5, 2, 3, 1), SVM_T16_REG,
		      false, false, 2, 1, 3, "LDRH  (reg) T1"),
	T16_OK_SINGLE(T16_REG(6, 2, 3, 1), SVM_T16_REG,
		      false, false, 1, 1, 3, "LDRB  (reg) T1"),
	T16_OK_SINGLE(T16_REG(7, 2, 3, 1), SVM_T16_REG,
		      false, true,  2, 1, 3, "LDRSH (reg) T1"),

	/* ===== C2.2.5 Load/store word/byte imm5 ===== */
	T16_OK_SINGLE(T16_IMM5_WB(0, 0, 4, 3, 1), SVM_T16_IMM5_WB,
		      true,  false, 4, 1, 3, "STR   imm5 T1"),
	T16_OK_SINGLE(T16_IMM5_WB(0, 1, 4, 3, 1), SVM_T16_IMM5_WB,
		      false, false, 4, 1, 3, "LDR   imm5 T1"),
	T16_OK_SINGLE(T16_IMM5_WB(1, 0, 4, 3, 1), SVM_T16_IMM5_WB,
		      true,  false, 1, 1, 3, "STRB  imm5 T1"),
	T16_OK_SINGLE(T16_IMM5_WB(1, 1, 4, 3, 1), SVM_T16_IMM5_WB,
		      false, false, 1, 1, 3, "LDRB  imm5 T1"),

	/* ===== C2.2.6 Load/store halfword imm5 ===== */
	T16_OK_SINGLE(T16_IMM5_HW(0, 4, 3, 1), SVM_T16_IMM5_HW,
		      true,  false, 2, 1, 3, "STRH  imm5 T1"),
	T16_OK_SINGLE(T16_IMM5_HW(1, 4, 3, 1), SVM_T16_IMM5_HW,
		      false, false, 2, 1, 3, "LDRH  imm5 T1"),

	/* ===== C2.2.7 Load/store SP-relative ===== */
	T16_OK_SINGLE(T16_SP_REL(0, 2, 4), SVM_T16_SP_REL,
		      true,  false, 4, 2, 13, "STR  SP-rel T2"),
	T16_OK_SINGLE(T16_SP_REL(1, 2, 4), SVM_T16_SP_REL,
		      false, false, 4, 2, 13, "LDR  SP-rel T2"),

	/* ===== LDR (literal) T1 -- reject ===== */
	T16_REJECT(T16_LDR_LITERAL(2, 4), "LDR literal T1 (reject)"),

	/* ===== C2.2.10 LDM/STM T1 ===== */
	/* LDM r3, {r0,r1}  -- 2 regs, Rn not in list, writeback */
	T16_OK_BLOCK(T16_LDM(3, 0x03), SVM_T16_LDM,
		     false, false, true, 3, 0x03, 2, "LDM r3!, {r0,r1}"),
	/* LDM r3, {r2,r3}  -- Rn in list => wb suppressed  (actual faulting
	 * svm_init vector: hw1=cb0c -- Rn=3, list=0x0c = {r2,r3}) */
	T16_OK_BLOCK(T16_LDM(3, 0x0C), SVM_T16_LDM,
		     false, false, false, 3, 0x0C, 2, "LDM r3, {r2,r3} (cb0c)"),
	/* LDM r0, {r0-r7}  -- all regs, Rn in list => no wb */
	T16_OK_BLOCK(T16_LDM(0, 0xFF), SVM_T16_LDM,
		     false, false, false, 0, 0xFF, 8, "LDM r0, {r0-r7}"),
	/* STM r4!, {r0-r2}  -- Rn not in list, wb */
	T16_OK_BLOCK(T16_STM(4, 0x07), SVM_T16_STM,
		     true,  false, true, 4, 0x07, 3, "STM r4!, {r0-r2}"),
	/* STM r0!, {r0,r1}  -- Rn is lowest in list, allowed */
	T16_OK_BLOCK(T16_STM(0, 0x03), SVM_T16_STM,
		     true,  false, true, 0, 0x03, 2, "STM r0!, {r0,r1} (lowest)"),
	/* STM r1!, {r0,r1}  -- Rn is NOT lowest (r0 is) => reject */
	T16_REJECT(T16_STM(1, 0x03), "STM Rn not lowest in list (reject)"),
	/* LDM with empty list => reject */
	T16_REJECT(T16_LDM(3, 0x00), "LDM empty list (reject)"),
	/* STM with empty list => reject */
	T16_REJECT(T16_STM(3, 0x00), "STM empty list (reject)"),

	/* ===== C2.2.9.5 PUSH/POP T1 ===== */
	/* PUSH {r0,r1,r4}  -- M=0, no LR */
	T16_OK_BLOCK(T16_PUSH(0, 0x13), SVM_T16_PUSH,
		     true, true, true, 13, 0x13, 3, "PUSH {r0,r1,r4}"),
	/* PUSH {r4-r7, lr}  -- M=1, LR in list */
	T16_OK_BLOCK(T16_PUSH(1, 0xF0), SVM_T16_PUSH,
		     true, true, true, 13, (0xF0u | (1u << 14)), 5,
		     "PUSH {r4-r7,lr}"),
	/* POP {r0,r1}  -- P=0, no PC */
	T16_OK_BLOCK(T16_POP(0, 0x03), SVM_T16_POP,
		     false, false, true, 13, 0x03, 2, "POP {r0,r1}"),
	/* POP {r4-r7}  -- P=0 */
	T16_OK_BLOCK(T16_POP(0, 0xF0), SVM_T16_POP,
		     false, false, true, 13, 0xF0, 4, "POP {r4-r7}"),
	/* POP {..., pc}  -- P=1 interwork branch => reject */
	T16_REJECT(T16_POP(1, 0x00), "POP {pc} (reject interwork)"),
	T16_REJECT(T16_POP(1, 0xF0), "POP {r4-r7,pc} (reject)"),
	/* PUSH with empty list + no LR => reject */
	T16_REJECT(T16_PUSH(0, 0x00), "PUSH empty (reject)"),
	/* POP with empty list + no PC => reject */
	T16_REJECT(T16_POP(0, 0x00), "POP empty (reject)"),

	/* ===== Out-of-scope encodings must be rejected ===== */
	/* ADD (immediate) T2: 00110 rd imm8 -- not load/store */
	T16_REJECT((u16)0x3001, "ADD imm T2 (not us)"),
	/* B T1: 1101 cond imm8 */
	T16_REJECT((u16)0xD000, "B T1 (not us)"),
	/* Miscellaneous 16-bit (CBZ): 1011 0001 ... -- neighbour of PUSH.
	 * mask 0xFE00 match 0xB400 for PUSH; 0xB100 should miss. */
	T16_REJECT((u16)0xB100, "CBZ T1 (not us)"),
};

struct svm_base_decode_selftest_vector {
	u16 hw1;
	u16 hw2;
	unsigned int expect_rn;
	unsigned int expect_len;
	int expect_write;
	unsigned int expect_span;
	const char *name;
	int expect_ret;
};

/*
 * Exercise the exported metadata surface, not only the class-local decoders.
 * The class-local Thumb-16 net above separately covers PUSH (write) and POP
 * (read); the exported Option-E helper deliberately keeps rejecting those
 * implicit-SP block forms so this plumbing change cannot alter dispatch.
 */
static const struct svm_base_decode_selftest_vector
svm_base_decode_vectors[] __initconst = {
	{ T32_HW1(0,1,2,1,3), T32_HW2_IMM12(2, 4),
	  3, 4, false, 4, "LDR imm" },
	/* P-445: ldr.w r3, [lr] (f8de 3000); Lazy PA repairs lr. */
	{ T32_HW1(0,1,2,1,14), T32_HW2_IMM12(3, 0),
	  14, 4, false, 4, "LDR imm r3,[lr]" },
	{ T32_HW1(0,1,2,0,3), T32_HW2_IMM12(2, 4),
	  3, 4, true, 4, "STR imm" },
	{ T32_HW1(0,0,2,1,3), T32_HW2_REG(2, 2, 4),
	  3, 4, false, 4, "LDR reg" },
	{ T32_HW1(0,0,2,0,3), T32_HW2_REG(2, 2, 4),
	  3, 4, true, 4, "STR reg" },
	{ T32_HW1_DUAL(1,1,0,1,4), T32_HW2_DUAL(2,3,1),
	  4, 4, false, 8, "LDRD" },
	{ T32_HW1_DUAL(1,1,0,0,4), T32_HW2_DUAL(2,3,1),
	  4, 4, true, 8, "STRD" },
	{ T32_HW1_BLK(0,1,0,1,4), 0x0003,
	  4, 4, false, 8, "LDM" },
	{ T32_HW1_BLK(0,1,0,0,4), 0x0003,
	  4, 4, true, 8, "STM" },
	{ T32_HW1_LDREX(1, 2), T32_HW2_LDREX(3, 0),
	  2, 4, false, 4, "LDREX r3,[r2]" },
	{ T32_HW1_LDREX(1, 4), T32_HW2_LDREX(3, 5),
	  4, 4, false, 4, "LDREX r3,[r4,#20]" },
	{ T32_HW1_LDREX(0, 4), T32_HW2_STREX(2, 1, 0),
	  4, 4, true, 4, "STREX r1,r2,[r4]" },
	{ T32_HW1_LDAEX(1, 2), T32_HW2_LDAEX(3),
	  2, 4, false, 4, "LDAEX r3,[r2]" },
	{ T32_HW1_LDAEX(0, 4), T32_HW2_STLEX(2, 1),
	  4, 4, true, 4, "STLEX r1,r2,[r4]" },
	{ T32_HW1_LDAEX(1, 2), T32_HW2_LDASTL(3),
	  2, 4, false, 4, "LDA r3,[r2]" },
	{ T32_HW1_LDAEX(0, 4), T32_HW2_LDASTL(2),
	  4, 4, true, 4, "STL r2,[r4]" },
	/* P-341: byte/halfword exclusives carry their own span. */
	{ 0xE8D2, 0x3F4F,
	  2, 4, false, 1, "LDREXB r3,[r2]" },
	{ 0xE8D2, 0x3F5F,
	  2, 4, false, 2, "LDREXH r3,[r2]" },
	{ 0xE8C4, 0x2F41,
	  4, 4, true, 1, "STREXB r1,r2,[r4]" },
	{ 0xE8C4, 0x2F51,
	  4, 4, true, 2, "STREXH r1,r2,[r4]" },
	{ T32_HW1_LDAEX(1, 2), T32_HW2_E8C0(3, 0xC, 0xF),
	  2, 4, false, 1, "LDAEXB r3,[r2]" },
	{ T32_HW1_LDAEX(1, 2), T32_HW2_E8C0(3, 0xD, 0xF),
	  2, 4, false, 2, "LDAEXH r3,[r2]" },
	{ T32_HW1_LDAEX(0, 4), T32_HW2_E8C0(2, 0xC, 1),
	  4, 4, true, 1, "STLEXB r1,r2,[r4]" },
	{ T32_HW1_LDAEX(1, 2), T32_HW2_E8C0(3, 0xF, 0xF),
	  0, 0, false, 0, "LDAEXD-shaped (reject)", -EOPNOTSUPP },
	{ T32_HW1_LDAEX(1, 2), (u16)(0x3000u | 0x04FFu),
	  0, 0, false, 0, "LDAEXD (reject)", -EOPNOTSUPP },
	{ T32_HW1_LDAEX(0, 4), (u16)(0x2000u | 0x01CFu),
	  0, 0, false, 0, "STLEXB Rd@[11:8] (reject)", -EOPNOTSUPP },
	{ 0xE8D3, 0xF004,
	  0, 0, false, 0, "TBB (reject)", -EOPNOTSUPP },
	{ T16_IMM5_WB(0, 1, 4, 3, 1), 0,
	  3, 2, false, 4, "T16 LDR imm" },
	{ T16_IMM5_WB(0, 0, 4, 3, 1), 0,
	  3, 2, true, 4, "T16 STR imm" },
	{ T16_LDM(4, 0x0f), 0,
	  4, 2, false, 4 * sizeof(u32), "T16 explicit-base LDM" },
	{ T16_STM(6, 0x0f), 0,
	  6, 2, true, 4 * sizeof(u32), "T16 explicit-base STM" },
	{ T16_PUSH(1, 0xf0), 0,
	  0, 0, false, 0, "T16 implicit-SP PUSH (reject)",
	  -EOPNOTSUPP },
	{ T16_POP(0, 0xf0), 0,
	  0, 0, false, 0, "T16 implicit-SP POP (reject)",
	  -EOPNOTSUPP },
};

static int __init svm_decoder_selftest(void)
{
	unsigned int i, fails = 0;

	for (i = 0; i < ARRAY_SIZE(svm_t32_vectors); i++) {
		const struct svm_t32_selftest_vector *v = &svm_t32_vectors[i];
		struct svm_t32_ldst_decode d = { 0 };
		int ret = svm_decode_thumb32_ldst(v->hw1, v->hw2, &d);
		bool ok;

		if (ret != v->expect_ret) {
			pr_err("selftest[%u] %s: decode ret=%d, expected %d (insn=%04x%04x)\n",
			       i, v->name, ret, v->expect_ret, v->hw1, v->hw2);
			fails++;
			continue;
		}
		if (ret != 0)
			continue;
		if (d.is_hint != v->expect_hint) {
			pr_err("selftest[%u] %s: is_hint=%d expected %d (insn=%04x%04x)\n",
			       i, v->name, d.is_hint, v->expect_hint,
			       v->hw1, v->hw2);
			fails++;
			continue;
		}
		if (d.is_hint) {
			/* For hints, ignore the size/rt/rn fields. */
			continue;
		}
		if (d.is_pc_load != v->expect_pc_load) {
			pr_err("selftest[%u] %s: is_pc_load=%d expected %d (insn=%04x%04x)\n",
			       i, v->name, d.is_pc_load, v->expect_pc_load,
			       v->hw1, v->hw2);
			fails++;
			continue;
		}
		ok = (d.size == v->expect_size) &&
		     (d.is_store == v->expect_store) &&
		     (d.sign_extend == v->expect_sign) &&
		     (d.rt == v->expect_rt) &&
		     (d.rn == v->expect_rn);
		if (!ok) {
			pr_err("selftest[%u] %s: insn=%04x%04x -> size=%u store=%d sign=%d rt=%u rn=%u (expected size=%u store=%d sign=%d rt=%u rn=%u)\n",
			       i, v->name, v->hw1, v->hw2,
			       d.size, d.is_store, d.sign_extend, d.rt, d.rn,
			       v->expect_size, v->expect_store, v->expect_sign,
			       v->expect_rt, v->expect_rn);
			fails++;
		}
	}

	if (fails) {
		WARN(1, "svm: %u/%zu Thumb-2 ldst decode self-test failures\n",
		     fails, ARRAY_SIZE(svm_t32_vectors));
		return -EINVAL;
	}
	pr_info("Thumb-2 ldst decode self-test: %zu/%zu vectors OK\n",
		ARRAY_SIZE(svm_t32_vectors), ARRAY_SIZE(svm_t32_vectors));

	/* ===== LDRD/STRD (dual) decode self-test ===== */
	for (i = 0; i < ARRAY_SIZE(svm_t32_dual_vectors); i++) {
		const struct svm_t32_dual_selftest_vector *v =
			&svm_t32_dual_vectors[i];
		struct svm_t32_ldst_dual_decode d = { 0 };
		int ret = svm_decode_thumb32_ldst_dual(v->hw1, v->hw2, &d);
		bool ok;

		if (ret != v->expect_ret) {
			pr_err("dual selftest[%u] %s: decode ret=%d, expected %d (insn=%04x%04x)\n",
			       i, v->name, ret, v->expect_ret, v->hw1, v->hw2);
			fails++;
			continue;
		}
		if (ret != 0)
			continue;
		ok = (d.is_store  == v->expect_store) &&
		     (d.is_post   == v->expect_post)  &&
		     (d.writeback == v->expect_wb)    &&
		     (d.u_add     == v->expect_u)     &&
		     (d.rt        == v->expect_rt)    &&
		     (d.rt2       == v->expect_rt2)   &&
		     (d.rn        == v->expect_rn)    &&
		     (d.imm8      == v->expect_imm8);
		if (!ok) {
			pr_err("dual selftest[%u] %s: insn=%04x%04x -> store=%d post=%d wb=%d u=%d rt=%u rt2=%u rn=%u imm8=%u (expected store=%d post=%d wb=%d u=%d rt=%u rt2=%u rn=%u imm8=%u)\n",
			       i, v->name, v->hw1, v->hw2,
			       d.is_store, d.is_post, d.writeback, d.u_add,
			       d.rt, d.rt2, d.rn, d.imm8,
			       v->expect_store, v->expect_post, v->expect_wb,
			       v->expect_u, v->expect_rt, v->expect_rt2,
			       v->expect_rn, v->expect_imm8);
			fails++;
		}
	}

	if (fails) {
		WARN(1, "svm: %u Thumb-2 LDRD/STRD decode self-test failures\n",
		     fails);
		return -EINVAL;
	}
	pr_info("Thumb-2 LDRD/STRD decode self-test: %zu/%zu vectors OK\n",
		ARRAY_SIZE(svm_t32_dual_vectors),
		ARRAY_SIZE(svm_t32_dual_vectors));

	/* ===== LDM/STM (block) decode self-test ===== */
	for (i = 0; i < ARRAY_SIZE(svm_t32_block_vectors); i++) {
		const struct svm_t32_block_selftest_vector *v =
			&svm_t32_block_vectors[i];
		struct svm_t32_ldst_block_decode d = { 0 };
		int ret = svm_decode_thumb32_ldst_block(v->hw1, v->hw2, &d);
		bool ok;

		if (ret != v->expect_ret) {
			pr_err("block selftest[%u] %s: decode ret=%d, expected %d (insn=%04x%04x)\n",
			       i, v->name, ret, v->expect_ret, v->hw1, v->hw2);
			fails++;
			continue;
		}
		if (ret != 0)
			continue;
		ok = (d.is_store     == v->expect_store)     &&
		     (d.is_decrement == v->expect_decrement) &&
		     (d.writeback    == v->expect_wb)        &&
		     (d.rn           == v->expect_rn)        &&
		     (d.reg_list     == v->expect_reg_list)  &&
		     (d.reg_count    == v->expect_reg_count);
		if (!ok) {
			pr_err("block selftest[%u] %s: insn=%04x%04x -> store=%d db=%d wb=%d rn=%u list=%04x count=%u (expected store=%d db=%d wb=%d rn=%u list=%04x count=%u)\n",
			       i, v->name, v->hw1, v->hw2,
			       d.is_store, d.is_decrement, d.writeback,
			       d.rn, (unsigned int)d.reg_list, d.reg_count,
			       v->expect_store, v->expect_decrement,
			       v->expect_wb, v->expect_rn,
			       (unsigned int)v->expect_reg_list,
			       v->expect_reg_count);
			fails++;
		}
	}

	if (fails) {
		WARN(1, "svm: %u Thumb-2 LDM/STM decode self-test failures\n",
		     fails);
		return -EINVAL;
	}
	pr_info("Thumb-2 LDM/STM decode self-test: %zu/%zu vectors OK\n",
		ARRAY_SIZE(svm_t32_block_vectors),
		ARRAY_SIZE(svm_t32_block_vectors));

	/* ===== Exclusive / ordered decode self-test ===== */
	for (i = 0; i < ARRAY_SIZE(svm_t32_excl_vectors); i++) {
		const struct svm_t32_excl_selftest_vector *v =
			&svm_t32_excl_vectors[i];
		struct svm_t32_excl_decode d = { 0 };
		int ret = svm_decode_thumb32_excl(v->hw1, v->hw2, &d);
		bool ok;
		u16 insn[2] = { v->hw1, v->hw2 };
		struct pt_regs regs = { .ARM_pc = (unsigned long)insn };
		unsigned int rn;
		bool write;
		int base_ret = svm_decode_exclusive_base_reg(&regs, &rn, &write);

		if (base_ret != ret || (!ret &&
		    (rn != d.rn || write != (d.kind != SVM_ORD_LDA)))) {
			pr_err("exclusive base selftest[%u] %s failed\n", i, v->name);
			fails++;
		}

		if (ret != v->expect_ret) {
			pr_err("excl selftest[%u] %s: decode ret=%d, expected %d (insn=%04x%04x)\n",
			       i, v->name, ret, v->expect_ret, v->hw1, v->hw2);
			fails++;
			continue;
		}
		if (ret != 0)
			continue;
		ok = (d.kind == v->expect_kind) &&
		     (d.rn   == v->expect_rn)   &&
		     (d.rt   == v->expect_rt)   &&
		     (d.rd   == v->expect_rd)   &&
		     (d.imm8 == v->expect_imm8) &&
		     (d.size == v->expect_size);
		if (!ok) {
			pr_err("excl selftest[%u] %s: insn=%04x%04x -> kind=%d rn=%u rt=%u rd=%u imm8=%u size=%u (expected kind=%d rn=%u rt=%u rd=%u imm8=%u size=%u)\n",
			       i, v->name, v->hw1, v->hw2,
			       (int)d.kind, d.rn, d.rt, d.rd, d.imm8, d.size,
			       (int)v->expect_kind, v->expect_rn, v->expect_rt,
			       v->expect_rd, v->expect_imm8, v->expect_size);
			fails++;
		}
	}

	if (fails) {
		WARN(1, "svm: %u Thumb-2 exclusive/ordered decode self-test failures\n",
		     fails);
		return -EINVAL;
	}
	pr_info("Thumb-2 exclusive/ordered decode self-test: %zu/%zu vectors OK\n",
		ARRAY_SIZE(svm_t32_excl_vectors),
		ARRAY_SIZE(svm_t32_excl_vectors));

	/* ===== Thumb-16 load/store decode self-test ===== */
	for (i = 0; i < ARRAY_SIZE(svm_t16_vectors); i++) {
		const struct svm_t16_selftest_vector *v = &svm_t16_vectors[i];
		struct svm_t16_ldst_decode d = { 0 };
		int ret = svm_decode_thumb16_ldst(v->insn, &d);
		bool ok;

		if (ret != v->expect_ret) {
			pr_err("t16 selftest[%u] %s: decode ret=%d, expected %d (insn=%04x)\n",
			       i, v->name, ret, v->expect_ret, v->insn);
			fails++;
			continue;
		}
		if (ret != 0)
			continue;
		if (d.is_block != v->expect_block) {
			pr_err("t16 selftest[%u] %s: is_block=%d expected %d (insn=%04x)\n",
			       i, v->name, d.is_block, v->expect_block, v->insn);
			fails++;
			continue;
		}
		if (v->expect_block) {
			ok = (d.kind         == v->expect_kind) &&
			     (d.is_store     == v->expect_store) &&
			     (d.is_decrement == v->expect_decrement) &&
			     (d.wb           == v->expect_wb) &&
			     (d.rn           == v->expect_rn) &&
			     (d.reg_list     == v->expect_reg_list) &&
			     (d.reg_count    == v->expect_reg_count);
		} else {
			ok = (d.kind        == v->expect_kind) &&
			     (d.is_store    == v->expect_store) &&
			     (d.sign_extend == v->expect_sign) &&
			     (d.size        == v->expect_size) &&
			     (d.rt          == v->expect_rt) &&
			     (d.rn          == v->expect_rn);
		}
		if (!ok) {
			pr_err("t16 selftest[%u] %s: insn=%04x -> kind=%d block=%d store=%d sign=%d size=%u rt=%u rn=%u list=%04x count=%u dec=%d wb=%d (expected kind=%d block=%d store=%d sign=%d size=%u rt=%u rn=%u list=%04x count=%u dec=%d wb=%d)\n",
			       i, v->name, v->insn,
			       (int)d.kind, d.is_block, d.is_store, d.sign_extend,
			       d.size, d.rt, d.rn, (unsigned int)d.reg_list,
			       d.reg_count, d.is_decrement, d.wb,
			       (int)v->expect_kind, v->expect_block,
			       v->expect_store, v->expect_sign,
			       v->expect_size, v->expect_rt, v->expect_rn,
			       (unsigned int)v->expect_reg_list,
			       v->expect_reg_count,
			       v->expect_decrement, v->expect_wb);
			fails++;
		}
	}

	if (fails) {
		WARN(1, "svm: %u Thumb-16 load/store decode self-test failures\n",
		     fails);
		return -EINVAL;
	}
	pr_info("Thumb-16 load/store decode self-test: %zu/%zu vectors OK\n",
		ARRAY_SIZE(svm_t16_vectors),
		ARRAY_SIZE(svm_t16_vectors));

	/* Stale GOT index, immediate forms and shifted indexes stay distinct. */
	{
		static const struct {
			u16 insn[2];
			int rm;
		} cases[] = {
			{ { 0x5900, 0 }, 4 },
			{ { 0x6800, 0 }, -1 },
			{ { 0xf850, 0x0004 }, 4 },
			{ { 0xf850, 0x0014 }, -1 },
			{ { 0xf8d0, 0x0004 }, -1 },
		};

		for (i = 0; i < ARRAY_SIZE(cases); i++) {
			struct pt_regs regs = { .ARM_pc = (unsigned long)cases[i].insn };
			unsigned int rm = ~0U;
			int ret = svm_decode_ldst_index_reg(&regs, &rm);

			if ((cases[i].rm < 0 && ret != -EOPNOTSUPP) ||
			    (cases[i].rm >= 0 && (ret || rm != cases[i].rm)))
				fails++;
		}
	}
	if (WARN_ON(fails))
		return -EINVAL;

	/* VA emulation preserves register offsets and pre/post writeback. */
	{
		static const struct {
			u16 h1, h2;
			unsigned long address, writeback;
			unsigned int size, count;
			bool load, wb;
		} cases[] = {
			{ 0x5900, 0, 0x1020, 0, 4, 1, true, false },
			{ 0x8081, 0, 0x1004, 0, 2, 1, false, false },
			{ 0xf850, 0x1f04, 0x1004, 0x1004, 4, 1, true, true },
			{ 0xf850, 0x1b04, 0x1000, 0x1004, 4, 1, true, true },
			{ 0xe9d0, 0x1202, 0x1008, 0, 4, 2, true, false },
			{ 0xe8b0, 0x0006, 0x1000, 0x1008, 4, 2, true, true },
		};

		for (i = 0; i < ARRAY_SIZE(cases); i++) {
			struct pt_regs regs = { .ARM_r0 = 0x1000, .ARM_r4 = 0x20 };
			struct svm_user_transfer x;
			int ret = svm_decode_user_transfer(&regs, cases[i].h1,
							  cases[i].h2, &x);

			if (ret || x.start != cases[i].address ||
			    x.size != cases[i].size || x.count != cases[i].count ||
			    x.load != cases[i].load || x.wb != cases[i].wb ||
			    (x.wb && x.writeback != cases[i].writeback)) {
				pr_err("VA transfer selftest[%u] failed\n", i);
				fails++;
			}
		}
	}
	if (WARN_ON(fails))
		return -EINVAL;

	/* ===== Exported base/intent/span metadata self-test ===== */
	fails = 0;
	for (i = 0; i < ARRAY_SIZE(svm_base_decode_vectors); i++) {
		const struct svm_base_decode_selftest_vector *v =
			&svm_base_decode_vectors[i];
		struct pt_regs regs = { 0 };
		u16 insn[2] = { v->hw1, v->hw2 };
		unsigned int rn = ~0U, len = 0, span = 0;
		int is_write = -1;
		int ret;

		regs.ARM_pc = (unsigned long)&insn[0];
		ret = svm_decode_ldst_base_reg(&regs, &rn, &len,
						&is_write, &span);
		if (ret != v->expect_ret) {
			pr_err("base metadata selftest[%u] %s: ret=%d expected=%d\n",
			       i, v->name, ret, v->expect_ret);
			fails++;
			continue;
		}
		if (ret)
			continue;
		if (rn != v->expect_rn || len != v->expect_len ||
		    is_write != v->expect_write || span != v->expect_span) {
			pr_err("base metadata selftest[%u] %s: ret=%d rn=%u len=%u write=%d span=%u expected 0/%u/%u/%d/%u\n",
			       i, v->name, ret, rn, len, is_write, span,
			       v->expect_rn, v->expect_len, v->expect_write,
			       v->expect_span);
			fails++;
		}
	}
	WRITE_ONCE(svm_base_decoder_selftest_result, fails);
	if (fails) {
		WARN(1, "svm: %u/%zu base decoder metadata self-test failures\n",
		     fails, ARRAY_SIZE(svm_base_decode_vectors));
		return -EINVAL;
	}
	pr_info("SVM base decoder metadata self-test: %zu/%zu vectors OK\n",
		ARRAY_SIZE(svm_base_decode_vectors),
		ARRAY_SIZE(svm_base_decode_vectors));
	return 0;
}
#if IS_BUILTIN(CONFIG_KUNIT)
#include <kunit/test.h>

static int svm_decoder_test_result = -EINPROGRESS;

static int __init svm_decoder_test_init(void)
{
	svm_decoder_test_result = svm_decoder_selftest();
	return svm_decoder_test_result;
}
late_initcall(svm_decoder_test_init);

static void svm_decoder_kunit_result(struct kunit *test)
{
	KUNIT_EXPECT_EQ(test, svm_decoder_test_result, 0);
}

static struct kunit_case svm_decoder_cases[] = {
	KUNIT_CASE(svm_decoder_kunit_result),
	{}
};

static struct kunit_suite svm_decoder_suite = {
	.name = "arm_svm_fault_decoder",
	.test_cases = svm_decoder_cases,
};

kunit_test_suite(svm_decoder_suite);
#else
late_initcall(svm_decoder_selftest);
#endif
