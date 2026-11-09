#!/bin/busybox sh
# SPDX-License-Identifier: GPL-2.0-only
set -u
profile=$1
mode=$2
case "$profile" in mmu|mmu-tt|nommu-runner|nommu-runner-tt|nommu-sas) ;; *) exit 1 ;; esac
case "$mode" in ptrace|seccomp|zpoline) ;; *) exit 1 ;; esac
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
directory=/tests-results/$mode
mkdir -p "$directory" || exit 1
status=0
for test in uml_getpid_test uml_signal_test uml_legacy_focus_test \
	nommu_mmap_test nommu_mremap_test uml_gdb_test.sh; do
	echo "SVM_CONTROL_KSELFTEST_START profile=$profile mode=$mode test=$test"
	if test "$test" = uml_gdb_test.sh; then
		case "$profile" in
		mmu*) UML_GDB_SKIP_REASON= ;;
		*) UML_GDB_SKIP_REASON='plain NOMMU has no private fork support' ;;
		esac
		export UML_GDB_SKIP_REASON
		/bin/sh /tests/uml_gdb_test.sh /tests/uml_gdb_target \
			/tests/uml_gdb_step_cases > "$directory/$test.tap" 2>&1
	elif test "$test" = uml_signal_test && test "$mode" = zpoline; then
		"/tests/$test" 1 > "$directory/$test.tap" 2>&1
	else
		"/tests/$test" > "$directory/$test.tap" 2>&1
	fi
	result=$?
	printf '%s\n' "$result" > "$directory/$test.exit"
	case "$result" in 0|4) ;; *) status=1 ;; esac
	echo "SVM_CONTROL_KSELFTEST_END test=$test status=$result"
done
echo "SVM_CONTROL_LMBENCH_START profile=$profile mode=$mode"
LMBENCH_BIN_DIR=/tests/lmbench/bin \
	LMBENCH_TMPDIR=/tmp/lmbench \
	/bin/sh /tests/lmbench/lmbench_run.sh \
	> "$directory/lmbench.log" 2>&1
result=$?
printf '%s\n' "$result" > "$directory/lmbench.exit"
case "$result" in 0) ;; *) status=1 ;; esac
echo "SVM_CONTROL_LMBENCH_END status=$result"
echo "SVM_CONTROL_KSELFTEST_COMPLETE=$status"
exit "$status"
