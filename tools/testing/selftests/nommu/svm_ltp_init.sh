#!/bin/busybox hush
# SPDX-License-Identifier: GPL-2.0-only
/bin/busybox mount -t proc none /proc || exit 1
/bin/busybox --install -s /bin || exit 1
export PATH=/bin LTPROOT=/opt/ltp TMPDIR=/tmp LTP_COLORIZE_OUTPUT=0
cd /tmp
failed=0
for case in getpid01 getppid01 getuid01; do
	echo "SVM_LTP_BEGIN=$case"
	/opt/ltp/testcases/bin/"$case"
	result=$?
	echo "SVM_LTP_END=$case:$result"
	if test "$result" != 0; then
		failed=1
	fi
done
echo "SVM_LTP_COMPLETE=$failed"
sync
poweroff -f
