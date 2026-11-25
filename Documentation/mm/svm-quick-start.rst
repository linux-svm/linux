.. SPDX-License-Identifier: GPL-2.0

SVM quick start
===============

Use a kernel, compiler plugin, C library and root filesystem produced from
matching source revisions.  The superproject pins these revisions and runs
its smoke and full CI profiles.  UML SVM uses ``CONFIG_UML_NOMMU_SAS=y`` and
``CONFIG_SVM=y``; ARM SVM uses the Cortex-M MPU configuration and
``CONFIG_SVM=y``.  Refer to the active defconfig and the superproject CI
rather than combining individual build outputs from unrelated revisions.

For a focused UML syscall and fork check, build the SVM selftest with the
plugin built by the same compiler version::

  mkdir -p /tmp/svm-selftests
  make -C tools/testing/selftests/nommu OUTPUT=/tmp/svm-selftests \
    SVM_PLUGIN=/path/to/build/scripts/gcc-plugins/svm_plugin.so \
    /tmp/svm-selftests/nommu_svm_test

Run the result inside the matching UML guest.  The test emits TAP and reports
a skip on kernels without the SVM root helper.  Its remaining assumptions
and coverage are documented in ``tools/testing/selftests/nommu/README.svm``.
