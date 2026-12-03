/* SPDX-License-Identifier: GPL-2.0 */
/*
 * SVM identity mappings (mm/svm/svm-identity.c).
 *
 * Read-only user memory (text, rodata) is used through its physical address:
 * the CPU fetches instructions by PA and compiled code addresses read-only
 * data by PA.  Such a segment is mapped at VA == PA, backed by one physically
 * contiguous copy of the file bytes that every process mapping the same
 * segment shares.  It is never written, never copied on write and never
 * moved: fork shares it, ptrace cannot write it, mprotect cannot make it
 * writable, and it is unmapped whole.
 */
#ifndef _LINUX_SVM_IDENTITY_H
#define _LINUX_SVM_IDENTITY_H

#include <linux/types.h>

struct file;
struct mm_struct;

/*
 * Map @len bytes read-only (and executable if @exec) into current->mm at
 * VA == PA: @filesz bytes of @file from @pos, then zeroes.  Returns the
 * address or a negative errno.  SVM with MMU only.
 */
unsigned long svm_identity_map(struct file *file, loff_t pos, size_t filesz,
			       size_t len, bool exec);

/* Does this mm own an identity mapping covering @pa? */
bool svm_identity_contains(struct mm_struct *mm, unsigned long pa);

#endif /* _LINUX_SVM_IDENTITY_H */
