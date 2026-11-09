/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef NOMMU_SVM_BITFIELD_REBASE_H
#define NOMMU_SVM_BITFIELD_REBASE_H

struct svm_rebase_pair {
	int padding[24];
	unsigned int direction;
	int limit;
};

union svm_rebase_packet {
	unsigned long alignment;
	struct {
		int head[2];
		int words[64];
	} content;
};

extern union svm_rebase_packet svm_rebase_packet;

int svm_rebase_packet_read(void);
int svm_rebase_packet_read_zero(void);
int svm_rebase_packet_compare(void);

#endif
