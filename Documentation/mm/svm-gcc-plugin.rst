.. SPDX-License-Identifier: GPL-2.0

SVM GCC plugin
==============

SVM user code uses compiler instrumentation to translate memory accesses.
The plugin source is in ``scripts/gcc-plugins/svm_plugin.c``.  Build and load
the plugin with the same GCC version; a plugin built for another GCC version
is not a supported toolchain combination.

The active userspace build selects SVM instrumentation in the superproject's
pinned toolchain and package definitions.  Kernel selftests can pass the
resulting ``svm_plugin.so`` through the ``SVM_PLUGIN`` make variable; see
:doc:`svm-quick-start`.  The kernel's SVM ABI and the plugin must match the
userspace C library.  A successful plugin load alone does not establish that
all generated memory operations are translated; the focused regressions in
``tools/testing/selftests/nommu`` exercise those paths.
