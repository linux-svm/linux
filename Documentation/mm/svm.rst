.. SPDX-License-Identifier: GPL-2.0

Software Virtual Memory (SVM)
=============================

SVM translates user virtual addresses in software.  The ARM Cortex-M
configuration uses generic MM page tables without a hardware page-table
walker; the MPU can protect the translated mappings.  NOMMU UML uses its
single-address-space mappings and a software page table.  Both select the
common implementation under ``mm/svm/`` through ``CONFIG_SVM``.

The architecture selects ``ARCH_SUPPORTS_SVM`` only when it provides the
required page-table format and user-fault entry.  See ``mm/Kconfig`` and the
architecture Kconfig for the supported combinations.  SVM user programs
require the matching compiler instrumentation and userspace runtime; an
ordinary binary is not a substitute for a program built for this ABI.

The current integration test and package build procedures live in the
``svm-private/svm-nommulinux`` superproject.  Kernel selftest sources remain
under ``tools/testing/selftests/nommu``.  See :doc:`svm-quick-start` for a
minimal test path and :doc:`svm-rootfs` for the root filesystem boundary.

The earlier experimental access syscall and per-process mode-switch ABI are
not interfaces of this integrated kernel.  Commands and test results for that
retired implementation are available in Git history, not in these current
instructions.
