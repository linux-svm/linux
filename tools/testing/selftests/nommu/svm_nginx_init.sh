#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
mount -t proc procfs /proc 2>/dev/null || true
. /etc/svm-tap.env
ifconfig vec0 "$SVM_GUEST_IP" netmask 255.255.255.0 up || {
	echo NGINX_TAP_FAIL=1
	poweroff -f
	exit 1
}
workers=$(cat /etc/nginx/workers)
nginx_pids=
if [ "${SVM_NGINX_FORKLESS:-0}" = 1 ]; then
	i=1
	while [ "$i" -le "$workers" ]; do
		conf="/run/nginx-$i.conf"
		sed -e 's/^worker_processes [0-9][0-9]*;$/worker_processes 1;/' \
			-e "s#^pid .*;#pid /run/nginx-$i.pid;#" \
			-e 's/listen 0.0.0.0:8080;/listen 0.0.0.0:8080 reuseport;/' \
			-e 's/listen 0.0.0.0:8443 ssl;/listen 0.0.0.0:8443 ssl reuseport;/' \
			/etc/nginx/nginx.conf > "$conf"
		/usr/sbin/nginx -c "$conf" -g 'daemon off; master_process off;' \
			>> /tmp/nginx-stdout.log 2>&1 &
		nginx_pids="$nginx_pids $!"
		i=$((i + 1))
	done
else
	/usr/sbin/nginx -c /etc/nginx/nginx.conf -g 'daemon off;' \
		> /tmp/nginx-stdout.log 2>&1 &
	nginx_pids=$!
fi
ready=0
attempt=0
while [ "$attempt" -lt 60 ]; do
	processes=$(pidof nginx | wc -w)
	expected_processes=$((workers + 1))
	[ "${SVM_NGINX_FORKLESS:-0}" = 1 ] && expected_processes=$workers
	if [ "$processes" -eq "$expected_processes" ]; then
		ready=1
		break
	fi
	attempt=$((attempt + 1))
	sleep 1
done
if [ "$ready" -ne 1 ]; then
	echo NGINX_TAP_READY_FAIL=1
	kill $nginx_pids 2>/dev/null || true
	poweroff -f
	exit 1
fi
echo NGINX_TAP_READY=1
online_cpus=$(grep -c '^processor[[:space:]]*:' /proc/cpuinfo)
echo "NGINX_ONLINE_CPUS=$online_cpus"

attempt=0
while [ "$attempt" -lt 240 ] && [ ! -s /tap-results.env ]; do
	attempt=$((attempt + 1))
	sleep 1
done
if [ ! -s /tap-results.env ]; then
	echo NGINX_TAP_CLIENT_TIMEOUT=1
	kill $nginx_pids 2>/dev/null || true
	poweroff -f
	exit 1
fi
. /tap-results.env
matrix_ok=1
for clients in 1 4 8 16; do
	eval load_observed=\$CELL_$clients
	load_expected=$((clients * 10))
	load_done=0
	[ "$load_observed" -eq "$load_expected" ] && load_done=1
	echo "NGINX_MATRIX_CELL workers=$workers connections=$clients" \
		"observed=$load_observed expected=$load_expected done=$load_done"
	if [ "$load_done" -ne 1 ] || [ "$load_observed" -ne "$load_expected" ]; then
		matrix_ok=0
	fi
	if [ "$workers" -eq 4 ] && [ "$clients" -eq 4 ]; then
		echo "NGINX_LOAD_OBSERVED=$load_observed"
		if [ "$load_done" -eq 1 ] && [ "$load_observed" -eq 40 ]; then
			echo NGINX_LOAD_40_PASS=1
		else
			echo NGINX_LOAD_40_FAIL=1
		fi
	fi
done
echo "NGINX_MATRIX_STATUS=$matrix_ok"
processes=$(pidof nginx | wc -w)
echo "NGINX_PROCESSES=$processes"
[ "$HTTP_OK" -eq 1 ] && echo NGINX_WORKERS_HTTP_PASS=1 ||
	echo NGINX_WORKERS_HTTP_FAIL=1
[ "$TLS_OK" -eq 1 ] && echo NGINX_WORKERS_TLS_PASS=1 ||
	echo NGINX_WORKERS_TLS_FAIL=1
accesses=$(wc -l < /tmp/nginx-access.log)
echo "NGINX_TAP_ACCESSES=$accesses"
if [ "$HTTP_OK" -ne 1 ] || [ "$TLS_OK" -ne 1 ] ||
	[ "$processes" -ne "$expected_processes" ] || [ "$matrix_ok" -ne 1 ]; then
	cat /tmp/nginx-stdout.log /tmp/nginx-error.log 2>/dev/null
fi
kill $nginx_pids 2>/dev/null || true
for nginx_pid in $nginx_pids; do wait "$nginx_pid" 2>/dev/null || true; done
sync
poweroff -f
