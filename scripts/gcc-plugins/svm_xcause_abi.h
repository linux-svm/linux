/* SPDX-License-Identifier: GPL-3.0-or-later */
/* P-407(b) encoding, version 1. Frame layout is design section 2. */
#ifndef SVM_XCAUSE_ABI_H
#define SVM_XCAUSE_ABI_H
#define SVM_XC_MAGIC 0x43585653u
#define SVM_XC_LAYOUT 0x10010u
#define SVM_XC_WORDS 16u
#define SVM_XC_N_MASK 31u
#define SVM_XC_OVERFLOW 32u
#define SVM_XC_VALID_SHIFT 6u
#define SVM_XC_T_SHIFT 8u
#define SVM_XC_T_MASK (31u << SVM_XC_T_SHIFT)
/* meta: guarded[0], slot[1], XSC[2:3], C[4:5], K[6:10],
 * access size[11:23]. Remaining bits are zero. Unguarded size/slot=0. */
#define SVM_XC_META(g,slot,xsc,c,k,size) ((g) | ((slot)<<1) | ((xsc)<<2) | ((c)<<4) | ((k)<<6) | ((size)<<11))
#define SVM_XC_META_G(m) ((m)&1u)
#define SVM_XC_META_SLOT(m) (((m)>>1)&1u)
#define SVM_XC_META_XSC(m) (((m)>>2)&3u)
#define SVM_XC_META_C(m) (((m)>>4)&3u)
#define SVM_XC_META_K(m) (((m)>>6)&31u)
#define SVM_XC_META_SIZE(m) (((m)>>11)&8191u)
#define SVM_XC_FRAME_WORDS(c,k) (3u + 2u*(c) + (k))
#endif
