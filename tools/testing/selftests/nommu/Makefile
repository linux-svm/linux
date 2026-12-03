# SPDX-License-Identifier: GPL-2.0
# Makefile for nommu selftests

TEST_GEN_PROGS += nommu_mmap_test
TEST_GEN_PROGS += nommu_mremap_test

TEST_GEN_PROGS_EXTENDED += nommu_svm_mapping_test

include ../lib.mk

# Explicit target: use an ARM era-2 SDK with its matching SVM_PLUGIN.
EXTRA_CLEAN += $(OUTPUT)/arm_svm_user_walk_test

$(OUTPUT)/arm_svm_user_walk_test: arm_svm_user_walk_test.c $(SVM_PLUGIN)
	$(CC) $(CFLAGS) -O2 -Wall -Wextra -fPIE -fplugin=$(SVM_PLUGIN) $< $(LDFLAGS) -o $@
