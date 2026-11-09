#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
mount -t proc procfs /proc 2>/dev/null || true
mkdir -p /var/tmp/lmbench /tmp
cp /bin/hello /tmp/hello
: >/var/tmp/lmbench/target
failed=0
run() {
	name=$1
	shift
	if "$@" >> /lmbench-results.log 2>&1; then
		echo "lmbench measurement status: $name PASS" >> /lmbench-results.log
	else
		echo "lmbench measurement status: $name FAIL" >> /lmbench-results.log
		failed=1
	fi
}
echo 'lmbench process method: vfork' > /lmbench-results.log
run vfork-exit env ENOUGH=1000 /bin/lat_proc --vfork fork
run vfork-execve env ENOUGH=1000 /bin/lat_proc --vfork exec
run vfork-shell env ENOUGH=1000 /bin/lat_proc --vfork shell
run select-10 env ENOUGH=10000 /bin/lat_select -n 10 file
run select-100 env ENOUGH=10000 /bin/lat_select -n 100 file
run select-1000 env ENOUGH=10000 /bin/lat_select -n 1000 file
run syscall env ENOUGH=100000 /bin/lat_syscall null
run read env ENOUGH=100000 /bin/lat_syscall read
run write env ENOUGH=100000 /bin/lat_syscall write
run stat env ENOUGH=100000 /bin/lat_syscall stat /var/tmp/lmbench/target
run open-close env ENOUGH=100000 /bin/lat_syscall open /var/tmp/lmbench/target
run bw_pipe_64k env ENOUGH=10000 /bin/bw_pipe -m 64k -M 64k
run bw_mem_512k_rdwr env ENOUGH=10000 /bin/bw_mem 512k rdwr
if [ "$failed" -eq 0 ]; then
	echo LMBENCH_PASS=1
else
	echo LMBENCH_FAIL=1
fi
sync
poweroff -f
