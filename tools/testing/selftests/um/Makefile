# SPDX-License-Identifier: GPL-2.0
# Makefile for User Mode Linux selftests

TEST_PROGS := uml_gdb_test.sh
TEST_GEN_PROGS := uml_getpid_test
LOCAL_HDRS += uml_test_helpers.h

ifeq ($(shell uname -m),x86_64)
TEST_GEN_PROGS += uml_signal_test uml_legacy_focus_test uml_exec_fault_test
TEST_GEN_PROGS_EXTENDED := uml_gdb_target uml_gdb_step_cases
endif

$(OUTPUT)/uml_gdb_step_cases: uml_gdb_step_cases.S
	$(CC) $(CFLAGS) $(USERCFLAGS) -g -nostdlib \
		$(LDFLAGS) $(USERLDFLAGS) -o $@ $<

include ../lib.mk
