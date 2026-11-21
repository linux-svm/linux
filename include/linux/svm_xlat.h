#ifndef SVM_XLAT_ABI_H
#define SVM_XLAT_ABI_H
#include <uapi/linux/svm_xlat.h>
#define SVM_XLAT_MAGIC 0x32585653u
#define SVM_XLAT_LAYOUT_VERSION 2u
#define SVM_XLAT_WORDS 32u
#define SVM_XLAT_CLASSES 3u
#define SVM_XLAT_LAYOUT ((SVM_XLAT_LAYOUT_VERSION << 16) | (SVM_XLAT_CLASSES << 8) | SVM_XLAT_WORDS)
#define SVM_XLAT_MODEL_VERSION 2u

#define SVM_XLAT_W_MAGIC 0
#define SVM_XLAT_W_LAYOUT 1
#define SVM_XLAT_W_V2P_CALLS 2
#define SVM_XLAT_W_V2P_PASSTHROUGH 3
#define SVM_XLAT_W_V2P_NOL1 4
#define SVM_XLAT_W_V2P_NOMAP 5
#define SVM_XLAT_W_V2P_NOL2 6
/* 7..10: reserved (were P2V_*; the PA->VA translator is gone). */
#define SVM_XLAT_W_PRESTAMP_CALLS 11
/* 12, 13, 15..17, 19..21, 23..27: reserved (were the TE-22 guard
 * HIT/MISS/REUSE/SERVED_AFTER_RESET/SPLIT_WOULDHIT words; D-47
 * abolished the compiled guards, so only *_CALL is produced).
 * Word index = 14 + 4 * SVM_XLAT_XSC_*. */
#define SVM_XLAT_W_S_CALL 14
#define SVM_XLAT_W_A_CALL 18
#define SVM_XLAT_W_O_CALL 22
/* 28..31: reserved in this header (binding-counters overlay; see
 * compiler_plugin/svm_xlat_counters.h SVM_XLAT_W_BIND_*). */
#define SVM_XLAT_XSC_S 0
#define SVM_XLAT_XSC_A 1
#define SVM_XLAT_XSC_O 2
/* .svm_xlat_sites record kind; 0, 1 and 3..9 are retired. */
#define SVM_XLAT_KIND_CALL 2
/* .svm_xlat_sites record flags; bits 1 and 3..7 are retired. */
#define SVM_XLAT_FLAG_EARLY (1u << 0)
#define SVM_XLAT_FLAG_NOT_ELIGIBLE (1u << 2)
#define SVM_XLAT_HEADER_MAGIC 0x48585653u
#define SVM_XLAT_HEADER_VERSION 2
#define SVM_XLAT_HEADER_SIZE 12
#endif
