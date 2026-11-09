// SPDX-License-Identifier: GPL-2.0-only
/* Exercise GCC's folded MEM_REF displacement in reinterpreted field reads. */
#include "nommu_svm_bitfield_rebase.h"

int svm_rebase_packet_read(void)
{
	const struct svm_rebase_pair *pair =
		(const void *)svm_rebase_packet.content.words;

	return !((pair->direction & 2) && !(pair->direction & 4)) &&
		pair->limit > 0;
}

int svm_rebase_packet_read_zero(void)
{
	const struct svm_rebase_pair *pair = (const void *)&svm_rebase_packet;

	return !((pair->direction & 2) && !(pair->direction & 4)) &&
		pair->limit > 0;
}

int svm_rebase_packet_compare(void)
{
	const struct svm_rebase_pair *pair =
		(const void *)svm_rebase_packet.content.words;

	return ((pair->direction & 2) && (pair->direction & 4)) ||
		!(pair->direction & 6);
}
