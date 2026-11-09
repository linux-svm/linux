#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
/usr/bin/t18-helper mount
echo T18_ARM_NOMMU_BEGIN
/usr/bin/nommu_mmap_test
mmap_rc=$?
/usr/bin/nommu_mremap_test
mremap_rc=$?
echo T18_ARM_MMAP_RC=$mmap_rc
echo T18_ARM_MREMAP_RC=$mremap_rc
echo T18_ARM_NOMMU_COMPLETE
if grep -qw 'svm.shell=1' /proc/cmdline; then
    echo T18_ARM_SHELL_READY
    /bin/sh -i
    echo T18_ARM_SHELL_EXITED
fi
/usr/bin/t18-helper halt
