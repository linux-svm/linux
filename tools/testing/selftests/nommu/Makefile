# SPDX-License-Identifier: GPL-2.0
# Makefile for nommu selftests

TEST_GEN_PROGS += nommu_mmap_test
TEST_GEN_PROGS += nommu_mremap_test

# Opt in with the plugin built by this kernel tree and a matching GCC.
ifneq ($(strip $(SVM_PLUGIN)),)
TEST_GEN_PROGS += nommu_svm_test
endif

SVM_SELFTEST_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
SVM_SRCTREE := $(abspath $(SVM_SELFTEST_DIR)/../../../..)
SVM_CFLAGS := -O2 -Wall -Wextra -fPIE -ffreestanding -fno-builtin -fno-stack-protector \
	-fno-asynchronous-unwind-tables -I$(SVM_SRCTREE)/include/uapi
EXTRA_CLEAN += $(OUTPUT)/nommu_svm_access.o $(OUTPUT)/nommu_svm_runtime.o \
	$(OUTPUT)/nommu_svm_start.o $(OUTPUT)/nommu_svm_runner.o \
	$(OUTPUT)/nommu_svm_runner_start.o $(OUTPUT)/nommu_svm_runner \
	$(OUTPUT)/nommu_sas_syscall_test.o $(OUTPUT)/nommu_sas_syscall_test

include ../lib.mk

$(OUTPUT)/nommu_svm_access.o: nommu_svm_access.c nommu_svm_user.h $(SVM_PLUGIN)
	$(CC) $(SVM_CFLAGS) -fplugin=$(SVM_PLUGIN) -c $< -o $@

$(OUTPUT)/nommu_svm_runtime.o: nommu_svm_runtime.c nommu_tap_time.h nommu_svm_user.h
	$(CC) $(SVM_CFLAGS) $(if $(filter 1,$(SVM_SELFTEST_COMMON_MM)),-DSVM_TEST_COMMON_MM=1) -c $< -o $@

$(OUTPUT)/nommu_svm_start.o: nommu_svm_start.S
	$(CC) -fPIE $(if $(filter 1,$(SVM_SELFTEST_INIT)),-DSVM_TEST_INIT) -c $< -o $@

$(OUTPUT)/nommu_svm_test: $(OUTPUT)/nommu_svm_access.o \
	$(OUTPUT)/nommu_svm_runtime.o $(OUTPUT)/nommu_svm_start.o
	$(CC) -nostdlib -static-pie -Wl,--no-dynamic-linker $^ -o $@

# Explicit PID-1 runner target; normal selftest discovery does not execute it.
$(OUTPUT)/nommu_svm_runner.o: nommu_svm_runner.c nommu_svm_runner.h
	$(CC) $(SVM_CFLAGS) -c $< -o $@

$(OUTPUT)/nommu_svm_runner_start.o: nommu_svm_runner_start.S
	$(CC) -fPIE -c $< -o $@

$(OUTPUT)/nommu_svm_runner: $(OUTPUT)/nommu_svm_runner.o \
	$(OUTPUT)/nommu_svm_runner_start.o
	$(CC) -nostdlib -static-pie -Wl,--no-dynamic-linker $^ -o $@

# PID-1 regression probe: native addresses must trap before SVM activation.
$(OUTPUT)/nommu_sas_syscall_test.o: nommu_sas_syscall_test.c nommu_tap_time.h nommu_svm_runner.h
	$(CC) $(SVM_CFLAGS) -c $< -o $@

$(OUTPUT)/nommu_sas_syscall_test: $(OUTPUT)/nommu_sas_syscall_test.o \
	$(OUTPUT)/nommu_svm_runner_start.o
	$(CC) -nostdlib -static-pie -Wl,--no-dynamic-linker $^ -o $@

# Explicit single-case target; compile against installed kernel UAPI headers.
SVM_FUTEX_UAPI ?= $(SVM_SRCTREE)/usr/include
EXTRA_CLEAN += $(OUTPUT)/nommu_svm_futex_test.o $(OUTPUT)/nommu_svm_futex_test

$(OUTPUT)/nommu_svm_futex_test.o: nommu_svm_futex_test.c nommu_tap_time.h nommu_svm_user.h
	$(CC) -I$(SVM_FUTEX_UAPI) $(SVM_CFLAGS) -c $< -o $@

$(OUTPUT)/nommu_svm_futex_test: $(OUTPUT)/nommu_svm_access.o \
	$(OUTPUT)/nommu_svm_futex_test.o $(OUTPUT)/nommu_svm_start.o
	$(CC) -nostdlib -static-pie -Wl,--no-dynamic-linker $^ -o $@
