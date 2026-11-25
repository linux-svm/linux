.. SPDX-License-Identifier: GPL-2.0

SVM kernel tests
================

The superproject CI builds SVM kernels and runs KUnit and kselftest for its
supported UML and ARM profiles.  KUnit checks the in-kernel tables, mapping,
relocation and architecture-specific code enabled by the selected Kconfig.
The NOMMU kselftests exercise the userspace ABI in a running guest.  They are
different test layers and should report separately.

For a focused userspace build, follow :doc:`svm-quick-start` and
``tools/testing/selftests/nommu/README.svm``.  The selftest build needs the
plugin and the same compiler version used for that plugin.  Test binaries
must run against a kernel and userspace runtime from compatible revisions.
The superproject CI is the source of the current profile matrix, root
filesystem assembly and results; this kernel tree contains the test source.
