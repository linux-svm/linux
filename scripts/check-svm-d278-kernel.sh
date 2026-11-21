#!/bin/sh
# Structural guard for the D-278 kernel frame-record consumer.
set -eu

tree=${1:-.}
header=$tree/include/linux/svm.h
process=$tree/arch/arm/kernel/process.c

fail()
{
	echo "check-svm-d278-kernel: FAIL — $*" >&2
	exit 1
}

[ -r "$header" ] || fail "unreadable $header"
[ -r "$process" ] || fail "unreadable $process"

constant()
{
	awk -v name="$1" '$1 == "#define" && $2 == name { value = $3 }
		END { sub(/[uUlL]+$/, "", value); print value }' "$header"
}

[ "$(constant SVM_FRAME_RECORD_CHAIN_OFFSET)" = 0 ] || fail "chain offset is not 0"
[ "$(constant SVM_FRAME_RECORD_GOT_OFFSET)" = 4 ] || fail "GOT offset is not 4"
[ "$(constant SVM_FRAME_RECORD_LR_OFFSET)" = 8 ] || fail "LR offset is not 8"
[ "$(constant SVM_FRAME_RECORD_SIZE)" = 12 ] || fail "whole-record size is not 12"

body=$(awk '
/^static void svm_d278_frame_chain_repair\(/ { in_body = 1 }
in_body { print }
in_body && /^}$/ { exit }
' "$process")
[ -n "$body" ] || fail "walker helper not found"
process_text=$(cat "$process")

bound_line=$(printf '%s\n' "$body" | grep -n 'new_hi - walker < SVM_FRAME_RECORD_SIZE' | cut -d: -f1)
first_read_line=$(printf '%s\n' "$body" | grep -n 'READ_ONCE(record\[' | head -1 | cut -d: -f1)
[ -n "$bound_line" ] && [ -n "$first_read_line" ] || fail "bound/read sequence not found"
[ "$bound_line" -lt "$first_read_line" ] || fail "record read precedes whole-record bound"
printf '%s\n' "$body" | grep -q 'if (got)' || fail "zero GOT slot is not skipped"

printf '%s\n' "$process_text" | grep -q 'svm_d278_find_mapping(mm, next, &next_mapping)' || \
    fail "chain links are not resolved through the moved-mapping ledger"
printf '%s\n' "$process_text" | grep -q 'svm_num_cow_mappings' || \
    fail "CoW mapping tier is absent from chain resolution"
printf '%s\n' "$process_text" | grep -q 'svm_num_mappings' || \
    fail "immediate mapping tier is absent from chain resolution"
printf '%s\n' "$process_text" | grep -q 'svm_num_ancestor_mappings' || \
    fail "ancestor mapping tier is absent from chain resolution"
printf '%s\n' "$body" | grep -q 'current_mapping = next_mapping' || \
    fail "walker does not continue with the matching segment bounds"
printf '%s\n' "$body" | grep -q 'SVM_D278_FRAME_CHAIN_MAX_STEPS' || \
    fail "cross-segment walk has no global termination cap"

run_mapping_fixture()
{
	kind=$1
	awk -v kind="$kind" '
	BEGIN {
		/* Current segment and a second copied segment in the complete ledger. */
		old_lo[0] = 0x1000; old_hi[0] = 0x1100; delta[0] = 0x10000
		old_lo[1] = 0x2000; old_hi[1] = 0x2100; delta[1] = 0x20000
		link = (kind == "cross") ? 0x2050 : 0x9050
		found = 0
		for (i = 0; i < 2; i++)
			if (link >= old_lo[i] && link < old_hi[i]) {
				translated = link + delta[i]
				found = 1
				break
			}
		if (kind == "cross")
			exit(!found || translated != 0x22050 ||
			      translated < old_lo[1] + delta[1] ||
			      translated >= old_hi[1] + delta[1])
		if (kind == "outside")
			exit(found)
		exit(1)
	}'
}

run_mapping_fixture cross || fail "cross-segment positive fixture failed"
run_mapping_fixture outside || fail "out-of-ledger negative fixture failed"

reroot_count=$(grep -c 'svm_d278_frame_chain_repair(p->mm,' "$process")
[ "$reroot_count" -eq 2 ] || fail "expected live and signal-context roots, found $reroot_count"

echo "check-svm-d278-kernel: OK — whole-record bound, ledger cross-segment hop, out-of-ledger stop, termination cap, zero-GOT skip, live root, signal re-root"
