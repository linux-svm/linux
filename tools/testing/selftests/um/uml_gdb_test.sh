#!/bin/sh
# SPDX-License-Identifier: GPL-2.0

KSFT_SKIP=4
plan=16
number=0
passed=0
failed=0
self_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
target=${1:-$self_dir/uml_gdb_target}
step_target=${2:-$self_dir/uml_gdb_step_cases}
tmp_dir=${TMPDIR:-/tmp}/uml-gdb-selftest-$$
timeout_bin=$(command -v timeout || true)

# Use a native watchdog so the timer is not instrumented through SWMMU.
if [ -x /opt/uml-host-tools/bin/timeout ]; then
	timeout_bin=/opt/uml-host-tools/bin/timeout
fi

result()
{
	result_status=$1
	name=$2
	number=$((number + 1))
	if [ "$result_status" -eq 0 ]; then
		echo "ok $number - $name"
		passed=$((passed + 1))
	else
		echo "not ok $number - $name"
		failed=$((failed + 1))
	fi
}

show_log()
{
	sed 's/^/# /' "$1"
}

set_case_name()
{
	case "$1" in
		1) case_name='GDB executable starts' ;;
		2) case_name='symbol lookup and breakpoint insertion' ;;
		3) case_name='launch, registers, backtrace, and continue' ;;
		4) case_name='single-step linear' ;;
		5) case_name='single-step taken' ;;
		6) case_name='single-step clear_zf' ;;
		7) case_name='single-step not_taken' ;;
		8) case_name='single-step jump' ;;
		9) case_name='single-step call' ;;
		10) case_name='single-step return' ;;
		11) case_name='single-step near_taken' ;;
		12) case_name='single-step backward' ;;
		13) case_name='single-step indirect_jump' ;;
		14) case_name='single-step indirect_call' ;;
		15) case_name='single-step syscall' ;;
		16) case_name='single-step signal' ;;
	esac
}

skip_all()
{
	reason=$1
	while [ "$number" -lt "$plan" ]; do
		number=$((number + 1))
		set_case_name "$number"
		echo "ok $number - $case_name # SKIP $reason"
	done
	echo "# Totals: pass:0 fail:0 xfail:0 xpass:0 skip:$plan error:0"
	exit "$KSFT_SKIP"
}

trap 'rm -rf "$tmp_dir"' EXIT HUP INT TERM
mkdir -p "$tmp_dir"

echo 'TAP version 13'
echo "1..$plan"

[ -z "${UML_GDB_SKIP_REASON:-}" ] || skip_all "$UML_GDB_SKIP_REASON"
[ "$(uname -m)" = x86_64 ] || skip_all 'x86-64 UML only'
command -v gdb >/dev/null 2>&1 || skip_all 'GDB is not installed'
[ -n "$timeout_bin" ] || skip_all 'timeout utility is not installed'
[ -x "$target" ] || skip_all 'symbolized inferior is missing'
[ -x "$step_target" ] || skip_all 'single-step inferior is missing'

cat >"$tmp_dir/gdb.cmd" <<EOF_GDB
set pagination off
set confirm off
set style enabled off
set debuginfod enabled off
handle SIGUSR1 nostop noprint pass
python
import gdb
import time
case_start = time.monotonic_ns()
def finish_case(case_id):
    global case_start
    now = time.monotonic_ns()
    gdb.write("GDB_DURATION_%d=%d\\n" % (case_id, now - case_start))
    case_start = now
def gdb_step_check(case_id, expected_name):
    pc = int(gdb.parse_and_eval("\$pc"))
    expected = int(gdb.parse_and_eval("&" + expected_name))
    if pc == expected:
        gdb.write("GDB_RESULT_%d=PASS\\n" % case_id)
    else:
        gdb.write("GDB_RESULT_%d=FAIL pc=%#x expected=%#x\\n" %
                  (case_id, pc, expected))
    finish_case(case_id)
end
show version
echo GDB_RESULT_1=PASS\\n
python finish_case(1)
file $target
info address main
break main
echo GDB_RESULT_2=PASS\\n
python finish_case(2)
commands 1
silent
set \$xmm15.v2_int64[0] = 0x0123456789abcdef
info registers
bt
echo GDB_RESULT_3=PASS\\n
continue
end
run
python finish_case(3)
delete breakpoints
file $step_target
EOF_GDB

cat >>"$tmp_dir/gdb.cmd" <<'EOF_GDB'
break gdb_step_linear_insn
run
stepi
python gdb_step_check(4, "gdb_step_linear_next")
delete breakpoints
break gdb_step_taken_insn
continue
stepi
python gdb_step_check(5, "gdb_step_taken_target")
continue
set $eflags = $eflags & ~0x40
stepi
python gdb_step_check(6, "gdb_step_taken_next")
EOF_GDB

for spec in \
	'7 gdb_step_not_taken_insn gdb_step_not_taken_next' \
	'8 gdb_step_jump_insn gdb_step_jump_target' \
	'9 gdb_step_call_insn gdb_step_callee' \
	'11 gdb_step_near_taken_insn gdb_step_near_taken_target' \
	'12 gdb_step_backward_insn gdb_step_backward_target' \
	'13 gdb_step_indirect_jump_insn gdb_step_indirect_jump_target' \
	'14 gdb_step_indirect_call_insn gdb_step_indirect_callee' \
	'15 gdb_step_syscall_insn gdb_step_syscall_next' \
	'16 gdb_step_signal_insn gdb_step_signal_next'; do
	set -- $spec
	cat >>"$tmp_dir/gdb.cmd" <<EOF_GDB
delete breakpoints
break $2
continue
stepi
python gdb_step_check($1, "$3")
EOF_GDB
	if [ "$1" -eq 9 ]; then
		cat >>"$tmp_dir/gdb.cmd" <<'EOF_GDB'
stepi
python gdb_step_check(10, "gdb_step_call_return")
EOF_GDB
	fi
done
cat >>"$tmp_dir/gdb.cmd" <<'EOF_GDB'
delete breakpoints
continue
EOF_GDB

status=0
"$timeout_bin" -s KILL 900 gdb -nx -q -batch -x "$tmp_dir/gdb.cmd" \
	>"$tmp_dir/gdb.log" 2>&1 || status=1
show_log "$tmp_dir/gdb.log"

for case_id in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16; do
	set_case_name "$case_id"
	case_status=0
	grep -q "GDB_RESULT_${case_id}=PASS" "$tmp_dir/gdb.log" || case_status=1
	case "$case_id" in
		1) grep -q '^GNU gdb ' "$tmp_dir/gdb.log" || case_status=1 ;;
		2)
			grep -q 'Symbol "main" is a function' "$tmp_dir/gdb.log" || case_status=1
			grep -qi 'Breakpoint 1 at' "$tmp_dir/gdb.log" || case_status=1
			;;
		3)
			grep -Eq '^rip[[:space:]]+' "$tmp_dir/gdb.log" || case_status=1
			grep -Eq '^#0 .*main' "$tmp_dir/gdb.log" || case_status=1
			grep -q '\[Inferior 1 (process .* exited normally\]' \
				"$tmp_dir/gdb.log" || case_status=1
			;;
		16) [ "$status" -eq 0 ] || case_status=1 ;;
	esac
	result "$case_status" "$case_name"
	sed -n "s/^GDB_DURATION_${case_id}=\([0-9][0-9]*\)$/# duration_ns ${case_id} \1/p" "$tmp_dir/gdb.log"
done

echo "# Totals: pass:$passed fail:$failed xfail:0 xpass:0 skip:0 error:0"
[ "$status" -eq 0 ] && [ "$failed" -eq 0 ]
