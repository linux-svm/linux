
.. note::

   This page records the legacy UML SWMMU donor interface and its tested
   userspace workflow.  The SVM/SWMMU integration keeps it as donor reference;
   commands, package pins, images, and limitations are not evidence for the
   current integrated SVM profiles.  See
   ``tools/testing/selftests/nommu/README.svm`` and the integration reports
   in the svm-private/svm-nommulinux superproject under
   ``collaboration-notes/svm-integration-7.4`` for current gates.

======================
UML SWMMU quick start
======================

Boot the prebuilt x86-64 SAS/default-on SWMMU kernel and Alpine rootfs on a
Linux host. Docker is optional. The image contains a matching kernel, modules,
SWMMU userspace (including Python), and a network-optional console init.

Host prerequisites
==================

Install ``crane`` from https://github.com/google/go-containerregistry/releases
(or use the Docker export alternative below), plus ``tar``. Run UML as your
normal user. The host needs an executable tmpfs for UML's shared memory;
check ``/dev/shm`` if UML reports a ``PROT_EXEC`` error.

``zpoline=1`` needs a host mapping at address zero. Record the current value
and, if your host policy permits, configure it yourself::

   sysctl vm.mmap_min_addr
   sudo sysctl -w vm.mmap_min_addr=0

This changes a host-wide protection; restore the previous value when finished.
An outer sandbox or host security policy may impose additional restrictions.
Use ``zpoline=0`` for seccomp interception without the address-zero trampoline.

Download and extract
====================

The public ``latest`` tag points to the latest successfully published and
boot-verified bundle, not every development commit::

   crane export ghcr.io/thehajime/uml-swmmu:latest swmmu.tar
   mkdir swmmu-root
   tar --same-permissions -xf swmmu.tar -C swmmu-root

Use a new directory and keep the files owned by your normal user; root or
``chroot`` is not required. The image provides a local development shell
without authentication. Networking is not configured automatically.

To freeze a version, record ``crane digest ghcr.io/thehajime/uml-swmmu:latest``
and replace ``:latest`` with ``@sha256:<that digest>`` in future exports.
Immutable version tags are also listed on
https://github.com/thehajime/linux-private/pkgs/container/uml-swmmu.

If you prefer Docker, replace only the export command with::

   cid=$(docker create ghcr.io/thehajime/uml-swmmu:latest)
   docker export "$cid" -o swmmu.tar
   docker rm "$cid"

Then extract the tar as above. Docker is not needed to run the exported kernel.

Boot
====

From the directory where you extracted the bundle::

   ./swmmu-root/root/vmlinux \
       root=/dev/root rootfstype=hostfs rootflags="$PWD/swmmu-root" rw \
       mem=2g con0=fd:0,fd:1 console=tty0 \
       zpoline=1 swmmu_direct=1 init=/sbin/init

Press Enter if prompted. Inside the guest, try ``uname -a``, ``id``, and
``python3 -c 'import ast, asyncio, ssl'``. Shut down with ``poweroff -f``;
normal completion prints ``reboot: Power down`` and returns host exit0.
``swmmu_direct=1`` enables the direct-access optimization used by the tested
single-CPU SWMMU profile.

Docker networking
=================

An image published with the Docker networking bootstrap can transfer the
container's Docker-assigned IPv4 address and MAC address to UML's ``vec0``::

   docker run --rm -it \
       --cap-add NET_ADMIN \
       --security-opt seccomp=unconfined \
       -e UML_ZPOLINE=0 \
       ghcr.io/thehajime/uml-swmmu:latest

DNS is configured automatically: an explicit ``-e UML_DNS=ADDRESS`` takes
priority, otherwise an existing non-loopback IPv4 resolver is retained. If
none is configured (including Docker's embedded ``127.0.0.11``), the guest uses
``1.1.1.1`` and ``8.8.8.8``. Public DNS requires network access to those servers;
set ``UML_DNS`` to your network's resolver when public DNS is unavailable.
Docker container-name resolution through its embedded DNS is not provided.

The startup helper reads the address, default gateway and MAC from the selected
veth (``eth0`` by default; ``UML_HOST_IFACE`` overrides it), removes the host
side address, and passes those settings to the guest. Docker's veth and bridge
remain in use. This mode requires exactly one IPv4 address and a default
IPv4 gateway on that interface, along with ``CAP_NET_ADMIN`` and
``CAP_NET_RAW``. Use an isolated Docker bridge network; do not use Docker's
``--network=host`` or invoke the helper inside a container whose network is
shared with unrelated processes. IPv6, multiple IPv4 addresses and Docker's
embedded DNS service are not configured by the helper.

``UML_ZPOLINE=0`` selects seccomp interception. To use zpoline, configure the
host's ``vm.mmap_min_addr`` as described above, set ``UML_ZPOLINE=1`` and add
``--cap-add SYS_RAWIO``. Networking defaults to ``UML_DOCKER_NETWORK=auto``:
when NET_ADMIN and NET_RAW are present it configures the veth automatically;
otherwise it prints the missing-capability guidance and boots without networking.
Set ``UML_DOCKER_NETWORK=0`` to disable it, or ``1`` to require it and fail
when capabilities are missing. NET_RAW is included in Docker's usual defaults;
add it explicitly only if the container capability set has been reduced.
The seccomp-mode local boot/network check does not require SYS_PTRACE.
NET_ADMIN cannot be granted by a Dockerfile: transferring the address needs
permission from the container launcher. A future userspace NAT transport could
avoid this requirement, with different performance and inbound-port semantics. These Docker instructions apply after an
image including the bootstrap is published; older image tags do not contain it.

Provenance and customization
===========================

The bundle records the kernel/aports/source-CI/publisher revisions and kernel
hash in ``swmmu-root/usr/share/uml-swmmu/manifest.json``. Its resolved kernel
configuration is alongside it as ``kernel.config``, and ``packages.installed``
contains the APK package inventory. Use that kernel/modules/userspace pair
unless you have checked compatibility with your replacement build. For extra
programs, use SWMMU-profile packages; ordinary Alpine binaries are not
automatically instrumented by installing them in this rootfs.

For package-level rootfs customization, see ``swmmu-rootfs.rst``. For optional
networking, testing and GDB, see ``swmmu-kselftest-build.rst``.

Temporary SWMMU APK repository
==============================

The signed packages used for the current public image are also available at
``https://thehajime.github.io/linux-private/swmmu/``. This temporary repository
is tied to the kernel and aports revisions in its ``manifest.txt``; check
those revisions against the image's ``manifest.json`` before mixing versions.
The image includes the signing key and, once rebuilt with ``apk-tools-nommu``,
the repository URLs in ``/etc/apk/repositories``. Inside a networked guest::

   apk update
   apk add coreutils-nommu

After the rebuilt image is published, ``apk add`` can install further
SWMMU-profile packages directly, for example ``apk add nginx-nommu``. On an
older image, the ordinary Alpine ``apk`` may not run under SWMMU; use a newly
published image with ``apk-tools-nommu`` included. The two repository lines
are::

   https://thehajime.github.io/linux-private/swmmu/main
   https://thehajime.github.io/linux-private/swmmu/community

``apk`` appends ``/x86_64`` when fetching each signed ``APKINDEX.tar.gz``.
For a separate rootfs, copy the public key from the repository's ``keys/``
directory into ``/etc/apk/keys`` before running ``apk update``.

Optional: build your own kernel
==============================

Install GCC, G++, make, flex, bison, binutils, pkg-config, static libc
development files, and matching GCC plugin development headers. Install
libelf, OpenSSL, GMP, MPFR, and MPC development files as required. Check out a
kernel revision compatible with the bundle's manifest; do not assume an
arbitrary newer kernel is compatible.

Configure and build
===================

From the kernel source directory::

   make ARCH=um O=build-swmmu x86_64_defconfig
   scripts/config --file build-swmmu/.config \
       --disable MMU --disable SMP --disable UML_NET_VECTOR \
       --enable NOMMU_SWMMU --enable NOMMU_SWMMU_DEFAULT_ON \
       --enable UML_NOMMU_SAS --enable STATIC_LINK \
       --enable GCC_PLUGINS --enable GCC_PLUGIN_SWMMU \
       --enable BINFMT_ELF_FDPIC --enable HOSTFS \
       --enable PROC_FS --enable SYSFS --enable TMPFS \
       --enable DEVTMPFS --enable DEVTMPFS_MOUNT
   make ARCH=um O=build-swmmu olddefconfig
   make ARCH=um O=build-swmmu -j"$(nproc)"

Check the resolved ``build-swmmu/.config``: MMU and SMP must be disabled;
``NOMMU_SWMMU``, ``NOMMU_SWMMU_DEFAULT_ON``, ``UML_NOMMU_SAS``,
``STATIC_LINK``, ``GCC_PLUGINS``, ``GCC_PLUGIN_SWMMU``, ``BINFMT_ELF_FDPIC``,
and ``HOSTFS`` must be enabled. Missing dependencies can discard requested
options. This minimal configuration omits vector networking and CI-only tests.

Use ``./build-swmmu/vmlinux`` instead of the bundled kernel in the boot command
above. If you need modules, install those from the exact same build into the
rootfs first; do not mix module versions.

Which mode is this?
===================

This guide uses ``NOMMU_SWMMU=y`` and ``NOMMU_SWMMU_DEFAULT_ON=y``. Both SAS
interception choices, ``zpoline=0`` and ``zpoline=1``, use that same SWMMU mode.
The userspace plugin's ``all-access`` policy and dynamic helpers are separate
from the kernel's default-on setting; optimized direct accesses can coexist
with helper fallback.

``NOMMU_SWMMU=y`` with ``NOMMU_SWMMU_DEFAULT_ON=n`` still exists as an
experimental configuration. It is not the current SWMMU CI profile, and
general native-to-SWMMU fork migration remains unfinished. Plain NOMMU uses
``NOMMU_SWMMU=n`` and is a different configuration.

For package construction, KUnit/kselftest/LTP, diagnostics, and GDB commands,
see ``swmmu-kselftest-build.rst``. The current CI recipe lives on the
``ci/uml-nommu`` branch; it has additional networking and test requirements.
