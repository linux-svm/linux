/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SVM_ABI_H
#define _LINUX_SVM_ABI_H

#include <linux/elf.h>
#include <linux/types.h>
#include <asm/elf.h>

struct file;
struct mm_struct;

/* SVM's existing FDPIC .note.svm format; era 2 has the first two words. */
#define NT_SVM_ABI	1
#define SVM_ABI_TCB_SIZE	48

struct svm_abi_note_desc {
	u32 abi;
	u32 tcb_size;
	u32 mt_n;
	u32 module_id;
};

int svm_abi_parse_notes(const void *buffer, size_t size,
			unsigned int module_id, struct svm_abi_note_desc *found);
#ifndef arch_svm_valid_tcb_size
static inline bool arch_svm_valid_tcb_size(unsigned int size)
{
	return size == SVM_ABI_TCB_SIZE;
}
#endif

int svm_abi_read_file(struct file *file, const struct elf_phdr *phdrs,
		      unsigned int phnum, unsigned int module_id,
		      struct svm_abi_note_desc *found);

#ifndef arch_svm_prepare_exec
static inline int arch_svm_prepare_exec(struct mm_struct *mm)
{
	return 0;
}
#endif

#endif /* _LINUX_SVM_ABI_H */
