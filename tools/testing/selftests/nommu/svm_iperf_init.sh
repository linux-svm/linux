#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only

mount -t proc procfs /proc 2>/dev/null || true
. /etc/svm-tap.env
ifconfig vec0 "$SVM_GUEST_IP" netmask 255.255.255.0 up || {
	echo IPERF3_TAP_FAIL=1
	poweroff -f
	exit 1
}

mkdir -p /tmp/iperf3-tmp
if mount -t tmpfs -o size=16m tmpfs /tmp/iperf3-tmp; then
	export TMPDIR=/tmp/iperf3-tmp
fi

if /bin/iperf3 -4 -c "$SVM_HOST_IP" -t 10 --json > /iperf3-forward.json 2>&1; then
	echo IPERF3_FORWARD_PASS=1
else
	cat /iperf3-forward.json
	echo IPERF3_FORWARD_FAIL=1
	poweroff -f
	exit 1
fi

if /bin/iperf3 -4 -c "$SVM_HOST_IP" -R -t 10 --json > /iperf3-reverse.json 2>&1; then
	echo IPERF3_REVERSE_PASS=1
else
	cat /iperf3-reverse.json
	echo IPERF3_REVERSE_FAIL=1
	poweroff -f
	exit 1
fi

sync
poweroff -f
