.. SPDX-License-Identifier: GPL-2.0

SVM root filesystems
====================

The superproject builds or downloads the root filesystems used by CI and pins
their inputs.  UML profiles use an Alpine-based filesystem with the packages
needed by the selected ABI.  ARM Cortex-M profiles use Buildroot and the
matching ARM toolchain.  Kernel, plugin, C library, loader and packages must
be built for the same SVM ABI and architecture.

A NOMMU plain filesystem and an SVM filesystem are distinct build outputs.
A package from one cannot be assumed to work in the other.  Use the
superproject's current release manifest and CI artifacts when reproducing a
test; package names and release URLs are deliberately not fixed in this
kernel document.
