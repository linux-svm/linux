.. SPDX-License-Identifier: GPL-2.0

SVM GCC plugin
==============

SVM user code uses compiler instrumentation to translate memory accesses.
The plugin source is in ``scripts/gcc-plugins/svm_plugin.c``.  Build and load
the plugin with the same GCC version; a plugin built for another GCC version
is not a supported toolchain combination.

The compiler plugin, userspace C library and kernel must implement the same SVM ABI.
