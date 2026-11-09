/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef NOMMU_SVM_BITFIELD_H
#define NOMMU_SVM_BITFIELD_H

struct svm_bitfield_context {
	void *head, *tail, *pipe, *command, *pending;
	struct {
		char *pointer;
		unsigned long length, maximum;
	} word, as_string;
	signed char assignment, reserved_word;
	int old_flag;
	struct svm_bitfield_context *stack;
};

void svm_bitfield_fill(struct svm_bitfield_context *context, int word, int flag);
int svm_bitfield_local(int word, int flag);
int svm_bitfield_indirect(struct svm_bitfield_context *context);
int svm_bitfield_varargs(int count, ...);
int svm_bitfield_global(unsigned int index);
int svm_bitfield_nested(unsigned int row, unsigned int column);

#endif /* NOMMU_SVM_BITFIELD_H */
