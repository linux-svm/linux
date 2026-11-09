#!/bin/busybox hush
# SPDX-License-Identifier: GPL-2.0-only
/bin/busybox mount -t proc none /proc || exit 1
/bin/busybox --install -s /bin || exit 1
export PATH=/bin
printf 'TAP version 13\n1..6\n'
failed=0
if test "$$" = 1; then
	echo 'ok 1 instrumented hush runs as PID1'
else
	echo 'not ok 1 instrumented hush PID'; failed=1
fi
cd /tmp
cd /
if cd - >/dev/null && test "$PWD" = /tmp && test "$OLDPWD" = /; then
	echo 'ok 2 hush cd and OLDPWD'
else
	echo 'not ok 2 hush cd and OLDPWD'; failed=1
fi
if printf 'svm-rootfs\n' > /tmp/input && test "$(cat /tmp/input)" = svm-rootfs; then
	echo 'ok 3 file IO and command substitution'
else
	echo 'not ok 3 file IO'; failed=1
fi
if test "$(printf 'abc\n' | tr a-z A-Z)" = ABC; then
	echo 'ok 4 pipe and reexec applets'
else
	echo 'not ok 4 pipeline'; failed=1
fi
if /bin/busybox hush -c 'test "$1" = child' child-script child; then
	echo 'ok 5 nested shell exec and arguments'
else
	echo 'not ok 5 nested shell'; failed=1
fi
sleep 0.01 &
child=$!
if wait "$child"; then
	echo 'ok 6 background spawn and wait'
else
	echo 'not ok 6 background wait'; failed=1
fi
echo "SVM_ROOTFS_COMPLETE=$failed"
sync
poweroff -f
