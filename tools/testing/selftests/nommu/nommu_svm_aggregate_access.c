// SPDX-License-Identifier: GPL-2.0-only
/* Preserve a memory-to-memory aggregate assignment in a separate unit. */
#include "nommu_svm_aggregate.h"

void svm_aggregate_copy(struct svm_aggregate *destination,
			const struct svm_aggregate *source)
{
	*destination = *source;
}
