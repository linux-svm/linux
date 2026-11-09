#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only

mount -t proc procfs /proc 2>/dev/null || true
. /etc/svm-tap.env
ifconfig vec0 "$SVM_GUEST_IP" netmask 255.255.255.0 up || {
	echo NETPERF_TAP_FAIL=1
	poweroff -f
	exit 1
}

run_throughput()
{
	test_name=$1
	marker_name=$2
	size=$3
	label=${test_name}_${size}
	output=/tmp/netperf-${label}.log
	if /bin/netperf -H "$SVM_HOST_IP,4" -l 10 -t "$test_name" \
		-- -o THROUGHPUT,THROUGHPUT_UNITS,LOCAL_SEND_SIZE,COMMAND_LINE \
		-m "$size,$size" > "$output" 2>&1; then
		cat "$output"
		echo "NETPERF_${marker_name}_${size}_PASS=1"
	else
		cat "$output"
		echo "NETPERF_${marker_name}_${size}_FAIL=1"
		return 1
	fi
}

for size in 64 128 256 512 1024 1500 65507; do
	run_throughput TCP_STREAM TCP_STREAM "$size" || exit 1
	run_throughput TCP_MAERTS TCP_MAERTS "$size" || exit 1
done

if /bin/netperf -H "$SVM_HOST_IP,4" -l 10 -t TCP_RR > /tmp/netperf-TCP_RR.log 2>&1; then
	cat /tmp/netperf-TCP_RR.log
	echo NETPERF_TCP_RR_PASS=1
else
	cat /tmp/netperf-TCP_RR.log
	echo NETPERF_TCP_RR_FAIL=1
	exit 1
fi

sync
poweroff -f
