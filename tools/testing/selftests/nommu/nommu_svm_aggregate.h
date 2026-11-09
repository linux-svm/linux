/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef NOMMU_SVM_AGGREGATE_H
#define NOMMU_SVM_AGGREGATE_H

struct svm_aggregate {
	unsigned long words[12];
};

void svm_aggregate_copy(struct svm_aggregate *destination,
			const struct svm_aggregate *source);

#endif /* NOMMU_SVM_AGGREGATE_H */
