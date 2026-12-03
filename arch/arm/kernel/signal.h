#include <asm/ucontext.h>

struct sigframe {
	struct ucontext uc;
	unsigned long retcode[4];
	/*
	 * spec_fdpic-pa-tls §2.4 (design Q3, adopted in §9): under the
	 * FDPIC=PA(TLS) ABI r9 names the thread's TCB and the CURRENT GOT
	 * lives in the TCB word `__got_pa` (TCB + 0xc).  Signal delivery
	 * therefore has to save the interrupted GOT somewhere per frame --
	 * r9 no longer carries it -- and sigreturn republishes it.
	 *
	 * The field exists in EVERY build because the ABI era is a per-mm
	 * runtime property (mm->svm_abi_era, read from .note.svm at exec),
	 * not a build-time one; it is written and read ONLY for an era-2 FDPIC
	 * mm, so a legacy mm sees the identical sequence of frame stores it
	 * saw before (only the frame is 8 bytes larger).  @svm_pad keeps the
	 * frame a multiple of 8, which get_sigframe()'s `& ~7` and the ATPCS
	 * B01 alignment rule both depend on.
	 *
	 * rt_sigframe embeds struct sigframe, so both frame kinds carry the
	 * field at the same offset from @uc, and it sits immediately after
	 * retcode[] so setup_return() can address it as rc[4] without knowing
	 * which frame kind it was handed.
	 */
	unsigned long svm_saved_got_pa;
	unsigned long svm_pad;
};

struct rt_sigframe {
	struct siginfo info;
	struct sigframe sig;
};

extern struct page *get_signal_page(void);
