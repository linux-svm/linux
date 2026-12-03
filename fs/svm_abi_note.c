// SPDX-License-Identifier: GPL-2.0-only
/* Validate SVM FDPIC ABI notes before committing a new executable. */

#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/svm_abi.h>

#define SVM_NOTE_MAX_SIZE	4096

int svm_abi_parse_notes(const void *buffer, size_t size,
			unsigned int module_id, struct svm_abi_note_desc *found)
{
	const u8 *data = buffer;
	size_t offset = 0;

	if (!buffer || !found)
		return -EINVAL;
	while (offset < size) {
		struct svm_abi_note_desc desc = {};
		struct elf_note note;
		size_t payload, remaining, name_size, desc_size;

		if (size - offset < sizeof(note))
			return -ELIBBAD;
		memcpy(&note, data + offset, sizeof(note));
		payload = offset + sizeof(note);
		remaining = size - payload;
		if (!note.n_namesz || note.n_namesz > remaining ||
		    note.n_descsz > remaining - note.n_namesz)
			return -ELIBBAD;
		name_size = ALIGN((size_t)note.n_namesz, 4);
		desc_size = ALIGN((size_t)note.n_descsz, 4);
		if (name_size > remaining ||
		    desc_size > remaining - name_size)
			return -ELIBBAD;

		if (note.n_namesz >= 3 &&
		    !memcmp(data + payload, "SVM", 3)) {
			if (note.n_type != NT_SVM_ABI || note.n_namesz != 4 ||
			    memcmp(data + payload, "SVM\0", 4) ||
			    (note.n_descsz != 8 && note.n_descsz != sizeof(desc)))
				return -ELIBBAD;
			memcpy(&desc, data + payload + name_size,
			       note.n_descsz);
			if ((desc.abi == 2 && note.n_descsz != 8) ||
			    (desc.abi == 3 && note.n_descsz != sizeof(desc)) ||
			    (desc.abi != 2 && desc.abi != 3) ||
			    !desc.tcb_size ||
			    (desc.abi == 3 &&
			     (desc.mt_n != 32 || desc.module_id != module_id)) ||
		    (found->abi && memcmp(found, &desc, sizeof(desc))))
				return -ELIBBAD;
			*found = desc;
		}
		offset = payload + name_size + desc_size;
	}
	return 0;
}

int svm_abi_read_file(struct file *file, const struct elf_phdr *phdrs,
		      unsigned int phnum, unsigned int module_id,
		      struct svm_abi_note_desc *found)
{
	unsigned int i;

	*found = (struct svm_abi_note_desc) {};

	for (i = 0; i < phnum; i++) {
		const struct elf_phdr *phdr = &phdrs[i];
		loff_t pos = phdr->p_offset;
		void *buffer;
		ssize_t read;
		int ret;

		if (phdr->p_type != PT_NOTE || !phdr->p_filesz)
			continue;
		if (phdr->p_filesz > SVM_NOTE_MAX_SIZE)
			return -ELIBBAD;
		buffer = kmalloc(phdr->p_filesz, GFP_KERNEL);
		if (!buffer)
			return -ENOMEM;
		read = kernel_read(file, buffer, phdr->p_filesz, &pos);
		if (read != phdr->p_filesz)
			ret = read < 0 ? read : -ELIBBAD;
		else
			ret = svm_abi_parse_notes(buffer, phdr->p_filesz,
						  module_id, found);
		kfree(buffer);
		if (ret)
			return ret;
	}
	if (found->abi && !arch_svm_valid_tcb_size(found->tcb_size))
		return -ELIBBAD;
	return 0;
}
