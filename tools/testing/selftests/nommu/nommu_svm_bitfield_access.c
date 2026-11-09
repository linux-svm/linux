// SPDX-License-Identifier: GPL-2.0-only
/* Keep fill external so optimized local field loads cannot be folded away. */
#include <stdarg.h>
#include "nommu_svm_bitfield.h"

struct svm_bitfield_pair {
	void *prefix[7];
	int first, second;
	int after[2];
};

static const struct svm_bitfield_pair global_pairs[] = {
	{ .first = 0, .second = 0 }, { .first = 1 }, { .second = 1 },
	{ .first = 2 }, { .second = -1 }, { .first = 0, .second = 0 },
};

static const struct svm_bitfield_pair nested_pairs[2][3] = {
	{ { .first = 0 }, { .first = 1 }, { .second = 1 } },
	{ { .first = 2 }, { .second = -1 }, { .first = 0 } },
};

/* Optimized comparisons become BIT_FIELD_REF over MEM_REF <&array, 0>. */
int svm_bitfield_global(unsigned int index)
{
	const struct svm_bitfield_pair *pair = &global_pairs[index];

	return pair->second || pair->first;
}

int svm_bitfield_nested(unsigned int row, unsigned int column)
{
	const struct svm_bitfield_pair *pair = &nested_pairs[row][column];

	return pair->second || pair->first;
}

int svm_bitfield_local(int word, int flag)
{
	struct svm_bitfield_context context = {0};

	svm_bitfield_fill(&context, word, flag);
	return context.reserved_word == 0 && context.old_flag == 0;
}

int svm_bitfield_indirect(struct svm_bitfield_context *context)
{
	return context->reserved_word == 0 && context->old_flag == 0;
}

int svm_bitfield_varargs(int count, ...)
{
	va_list arguments;
	int total = 0;

	va_start(arguments, count);
	for (int i = 0; i < count; i++)
		total += va_arg(arguments, int);
	va_end(arguments);
	return total;
}
