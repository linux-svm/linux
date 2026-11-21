
.. note::

   This page records the legacy UML SWMMU donor interface and its tested
   userspace workflow.  The SVM/SWMMU integration keeps it as donor reference;
   commands, package pins, images, and limitations are not evidence for the
   current integrated SVM profiles.  See
   ``tools/testing/selftests/nommu/README.svm`` and the integration reports
   in the svm-private/svm-nommulinux superproject under
   ``collaboration-notes/svm-integration-7.4`` for current gates.

=========================================
Codex Cloud UML NOMMU SWMMU test workflow
=========================================

For a short user-facing build and boot guide without Docker or CI setup, see
``swmmu-quick-start.rst``.

This is the single setup and run guide for UML NOMMU SWMMU work in a Codex
Cloud environment. It covers the cloud host, Docker, kernel configuration,
Alpine userspace, KUnit, kselftest, LTP, and GDB. Record exact revisions,
configs, package hashes, commands, and full logs. A boot banner alone does not
prove that a guest test ran.

Workspace and preflight checks
==============================

The usual paths are::

   /workspace/linux-private       kernel checkout
   /workspace/aports              Alpine package checkout, when present
   /workspace/obsidian            experiment records
   /workspace/cloud-setup         disposable builds and root filesystems

Inspect branch, full HEAD, worktree state, remotes, free space, and existing
artifacts before changing anything. Check each backing filesystem explicitly:
``df -h /workspace /tmp`` and ``df -i /workspace /tmp``. A full task temporary
filesystem can prevent sandbox command startup even while the workspace has
free capacity. Keep final kernels/configs and logs, then remove regenerable
object directories after verifying saved kernel hashes.
Preserve uncommitted work and local-only
commits. Keep source, kernel output, rootfs staging, and logs in separate paths.

Codex Cloud provides a managed Docker daemon. Test the intended local daemon
without changing Docker credentials or proxy state::

   env -u DOCKER_HOST -u DOCKER_CONTEXT -u DOCKER_TLS \
       -u DOCKER_TLS_VERIFY -u DOCKER_CERT_PATH \
       docker --host=unix:///var/run/docker.sock info

Kernel configuration requires ``flex`` and ``bison``. The compiler plugin also
requires matching GCC plugin headers, and guest selftests require a musl cross
compiler. Install these in the persistent environment setup and verify them::

   flex --version
   bison --version
   x86_64-linux-musl-gcc --version
   gcc --version

Some workspaces stage flex and bison below
``/workspace/cloud-setup/tool-root``. Select both executable and bison data
paths when using it::

   export PATH=/workspace/cloud-setup/tool-root/usr/bin:$PATH
   export BISON_PKGDATADIR=/workspace/cloud-setup/tool-root/usr/share/bison
   export M4=/workspace/cloud-setup/tool-root/usr/bin/m4

Docker and UML host permissions
===============================

Hostfs and overlay runs need mount privileges, so use a disposable
``--privileged`` container. ``zpoline=1`` installs a low-address trampoline;
the UML host process needs ``CAP_SYS_RAWIO`` to map below the normal host
``mmap_min_addr`` restriction. ``--privileged`` includes it, or add it with
``--cap-add SYS_RAWIO``. GDB diagnostics also need ``--cap-add SYS_PTRACE``.

Use ``--security-opt seccomp=unconfined`` for the *outer Docker container*.
This removes Docker's default host syscall filter so UML can use its own
seccomp/SIGSYS mechanism. It does not select the guest SWMMU mode and does not
disable the UML kernel's own seccomp path. The diagnostic shape is::

   docker run --rm --privileged \
       --cap-add SYS_PTRACE --cap-add SYS_RAWIO \
       --security-opt seccomp=unconfined ...

For noninteractive execution, keep a pseudo-terminal open around UML.
A closed CI stdin pipe can hang up ``tty0`` and discard completion/poweroff
messages while guest tests still run and UML exits zero. The common host
runner uses GNU ``script --quiet --return --flush`` from util-linux, with
Bash-quoted arguments; ``--return`` preserves the kernel exit status.
Reproduce the closed-input condition with ``printf '' | docker run --interactive``
instead of testing only Docker's default ``/dev/null`` stdin. Continue to
require successful TAP, per-test exits, the guest completion marker and normal
poweroff; allocating a PTY does not relax these gates.

Keep the managed Docker proxy and CA settings for image builds.

If Docker buildx tries to write to a read-only home directory, give only its
build metadata a writable task directory with ``BUILDX_CONFIG=/tmp/<run>/buildx``.
Preserve the managed Docker credential configuration. For Alpine package
downloads, mount the current session CA as a BuildKit secret and explicitly
select it for that command, for example::

   RUN --mount=type=secret,id=proxy_ca,required=true \
       SSL_CERT_FILE=/run/secrets/proxy_ca apk add --no-cache flex bison

Pass the existing session CA file with ``docker build --secret id=proxy_ca,src=...``.
Do not bake session certificates into an image or disable certificate checks.

Native benchmark containers need a configured non-loopback address, even
when netperf targets ``127.0.0.1``. In a loopback-only ``--network none``
namespace, glibc address-family detection can reject that numeric address
with ``EAI_NONAME`` (``-2``); an ``AI_ADDRCONFIG`` probe reproduces it. Use
an ordinary Docker bridge for this native verification, keeping benchmark
traffic on loopback and the managed external proxy settings intact. UML
correctness guests that do not use native netperf can remain network-isolated.

Containers may create result files owned by root or a mapped ``nobody`` UID. Keep those under the unique
run directory, then use a disposable container to restore ownership of that
run's outputs before archiving them. Do not change ownership of the whole
workspace. Preserve failed attempts separately before rerunning. Local timing
collected while kernel builds are active is correctness evidence, not a fair
performance comparison. Native nginx workers also need directory traversal
permission to reach the staged document root. A mode-0700 bind-mount root can
cause HTTP 404 responses backed by permission-denied errors. Grant traversal
only on the dedicated test directory or stage public fixtures elsewhere;
never broaden the whole workspace. Abort load generation when HTTP/TLS smoke
checks fail, rather than filling the temporary filesystem with error logs.

Kernel configuration and build
==============================

Start from ``arch/um/configs/x86_64_defconfig`` and use an external output
directory. The SAS profile requires at least::

   CONFIG_MMU=n
   CONFIG_NOMMU_SWMMU=y
   CONFIG_UML_NOMMU_SAS=y
   CONFIG_STATIC_LINK=y

Set or clear ``CONFIG_NOMMU_SWMMU_DEFAULT_ON`` explicitly. CI also enables
``CONFIG_UML_NET_VECTOR=y`` and builds with
``CFLAGS+="-DCONFIG_UML_NET_VECTOR"``. Use the same source revision and GCC
major version for the plugin and instrumented userspace.

CI appends ``tools/buildroot/ltp-add.config`` from the ``thehajime/ltp``
``fix-nommu`` branch. At the time of writing it requests::

   CONFIG_BLK_DEV_LOOP=y
   CONFIG_IKCONFIG=y
   CONFIG_IKCONFIG_PROC=y
   CONFIG_EXT3_FS=y
   CONFIG_EXT4_FS=y
   CONFIG_KEYS=y
   CONFIG_FANOTIFY=y
   CONFIG_FANOTIFY_ACCESS_PERMISSIONS=y
   CONFIG_XFS_FS=y
   CONFIG_BTRFS_FS=y
   CONFIG_VFAT_FS=y
   CONFIG_NLS_CODEPAGE_437=y
   CONFIG_NLS_ISO8859_1=y
   CONFIG_PID_NS=y
   CONFIG_USER_NS=y
   CONFIG_OVERLAY_FS=y

Inspect the current file before each CI comparison. Run ``olddefconfig`` and
save the resolved ``.config`` because dependencies may discard requests.
Loop setup adds boot and test time. A completion diagnostic may use the other
CI options with ``CONFIG_BLK_DEV_LOOP=n`` and leave loop-dependent cases
skipped or broken. Label that result. Restore ``CONFIG_BLK_DEV_LOOP=y`` for a
CI-matched run.

When modules are enabled, install them from the exact matching build::

   make -j8 ARCH=um O=build modules_install \
       INSTALL_MOD_PATH="$PWD/module-stage"

Do not reuse modules based only on ``uname -r``. If needed, install ``kmod`` in
the build container and run ``depmod -b module-stage <kernel-release>``.

Alpine NOMMU SWMMU root filesystem
==================================

Use ``.github/workflows/Dockerfile`` and its ``nommu-swmmu`` profile as the
reference. Packages come from matching ``thehajime/aports`` build artifacts:
``busybox-nommu``, ``musl-nommu``, ``libcrypto3``, ``libssl3``, and
``python3-nommu``. Copy the matching signing keys to ``/etc/apk/keys`` and
install the APKs while constructing the image. Record the aports ref, package
versions, and SHA-256 hashes.

Install packages in the Alpine build container or a disposable rootfs overlay.
Do not depend on the target guest's ``apk`` until that program has itself been
built and validated with the SWMMU profile. Use ``coreutils-nommu`` from the
same profile and allow it to replace BusyBox links::

   apk add --no-cache --no-scripts --force-overwrite \
       /path/to/coreutils-nommu-<version>.apk

Check ``/usr/bin/id --version`` and ``/usr/bin/id`` inside UML before Kirk;
Kirk calls ``id`` during scheduler setup. Keep a base rootfs read-only and put
each run's changes in a fresh overlay. Bind the init, tests, results, and
matching modules into that overlay.

Guest boot and init
===================

Hostfs boots use this argument shape::

   vmlinux root=/dev/root rootflags=/rootfs rootfstype=hostfs rw \
       mem=4g console=tty loglevel=8 zpoline=1 init=/tests/init

The outer container must mount the rootfs at ``rootflags``. The init must exist
and be executable. A minimal init mounts::

   mount -t proc proc /proc
   mkdir -p /dev/shm /dev/pts
   mount -t tmpfs -o rw,nosuid,nodev,exec tmpfs /dev/shm
   mount -t devpts devpts /dev/pts
   mount -t tmpfs tmpfs /tmp

Emit workload start, exit, elapsed-time, and completion markers. End with
``poweroff -f`` and save the UML host exit. With ``CONFIG_PANIC_TIMEOUT=0``, a
panic spins forever and can use a full host CPU. Stop it after preserving the
panic and active test; that is a panic rather than slow recovery.

Building SWMMU NOMMU kselftests
===============================

Build from ``tools/testing/selftests/nommu``. Export matching UAPI headers and
build the GCC plugin with the matching host compiler::

   mkdir -p build-kselftest
   make ARCH=um O=build headers_install \
       INSTALL_HDR_PATH=build-kselftest/uapi
   make -C tools/testing/selftests/nommu \
       SWMMU_BUILD_PLUGIN=1 SWMMU_HOSTCXX=g++ \
       SWMMU_PLUGIN="$PWD/build-kselftest/swmmu_plugin.so" swmmu-plugin

Build a musl static PIE with all-access instrumentation::

   mkdir -p build-kselftest/nommu
   make -B -C tools/testing/selftests/nommu \
       OUTPUT="$PWD/build-kselftest/nommu" \
       CC=x86_64-linux-musl-gcc \
       KHDR_INCLUDES="-I$PWD/build-kselftest/uapi/include" \
       'USERCFLAGS=-include sys/prctl.h' USERLDFLAGS=-static-pie \
       SWMMU_PLUGIN="$PWD/build-kselftest/swmmu_plugin.so" \
       SWMMU_ALL_ACCESS=1 SWMMU_RETURN_VALUE_LOAD=1 all

``SWMMU_RETURN_VALUE_LOAD`` is experimental. Its helper must issue a raw load
syscall so 64-bit data in the syscall errno range is preserved. The kernel
must implement ``NOMMU_SWMMU_ACCESS_RETURN_VALUE``.

For focused VMA expansion iteration, explicitly name the output target; its
short name can bypass output-specific plugin rules::

   make -B -C tools/testing/selftests/nommu \
       OUTPUT="$PWD/build-kselftest/nommu" \
       CC=x86_64-linux-musl-gcc \
       KHDR_INCLUDES="-I$PWD/build-kselftest/uapi/include" \
       'USERCFLAGS=-include sys/prctl.h' USERLDFLAGS=-static-pie \
       SWMMU_BUILD_PLUGIN=1 SWMMU_HOSTCXX=g++-14 \
       SWMMU_PLUGIN="$PWD/build-kselftest/swmmu_plugin.so" \
       SWMMU_ALL_ACCESS=1 SWMMU_RETURN_VALUE_LOAD=1 \
       "$PWD/build-kselftest/nommu/nommu_swmmu_expand_test"

Verify lowering without a guest::

   make -C scripts/gcc-plugins/tests \
       PLUGIN="$PWD/build-kselftest/swmmu_plugin.so" \
       OUTPUT="$PWD/build-kselftest/plugin-tests" all-access-return-value

Building the UML kselftests
===========================

The canonical guest GDB checks live in ``tools/testing/selftests/um``. They
replace the former CI-only smoke and single-step scripts. Build the symbolized
inferior and x86-64 control-flow fixture with debug information::

   make -C tools/testing/selftests/um \
       OUTPUT="$PWD/build-kselftest/um" \
       CC=x86_64-linux-musl-gcc \
       'USERCFLAGS=-O0 -g -fPIE' \
       'USERLDFLAGS=-static-pie -Wl,--no-relax' all

Stage ``uml_gdb_target``, ``uml_gdb_step_cases``, ``uml_gdb_test.sh``,
``uml_getpid_test``, ``uml_signal_test``, and ``uml_legacy_focus_test`` in the guest. Run the tests
after mounting procfs. The GDB
shell test emits TAP version 13
with 16 cases covering GDB startup, symbols, breakpoint insertion, registers,
backtrace, continue, straight-line stepping, conditional branches, direct and
indirect control flow, return, syscall, and signal-handler stepping. Missing
GDB or non-x86-64 hosts produce ``KSFT_SKIP`` rather than a false pass.
``uml_signal_test`` replaces the useful part of the former CI-only ``nullptr``
program with seven explicit TAP assertions: raised-signal default and SA_SIGINFO
delivery, address-zero read and write metadata, and integer divide-by-zero
delivery. It also checks NX instruction-fetch rejection on MMU (an explicit
configuration skip on NOMMU), and valid, stable ``NT_X86_XSTATE`` metadata
before and after signal return. The ptrace probe uses fork on MMU and
spawn/exec on NOMMU. OSXSAVE absence is an explicit configuration skip.
It uses fixed x86 instructions so compiler optimization cannot remove the fault.
``uml_legacy_focus_test`` turns the remaining non-duplicated image smoke
behavior into named TAP cases: UTS namespace isolation through ``clone``
(reported as SKIP if namespace creation is denied), ``ctest``'s repeated
self-exec, nested-vfork chain and file round-trip, concurrent pthread state and
asynchronous cancellation,
procfs process status, the exact legacy stackp output, ``strerror`` under the C
locale, both ``.init_array`` and ``.fini_array`` execution, repeated
``RNDADDENTROPY`` ioctl attempts, and pipe transfer between parent and child.
The portable ``uml_getpid_test`` separately verifies 10,000 raw getpid calls
and prints the elapsed and average syscall time. It also runs on native Linux. Futex behavior is exercised through
the pthread create/join runtime path; the legacy test did not issue a futex
syscall directly.

The common signal and legacy tests use ``is_nommu()`` to select process
creation: MMU keeps the original ``fork()`` path; NOMMU uses
``posix_spawn()`` plus exec for the equivalent child operation. The helper
reads ``/proc/meminfo``: ``MmapCopy:`` is emitted only with ``CONFIG_MMU=n``.
Mount procfs first; inability to inspect it is a test failure. This does not
replace fork in SWMMU's dedicated private/COW regression tests.

The CI expansion runs common TAP on every UML runtime profile, including TT,
and records the profile explicitly alongside each TAP and exit file.
Plain NOMMU GDB remains unsupported and emits a whole-suite ``KSFT_SKIP``;
MMU and SWMMU require the debugger cases to execute. SWMMU-only mapping/FP
checks remain restricted to their applicable guests. Native runs the same
portable raw-getpid TAP in its native benchmark job. Treat TT elapsed times
as virtual time, not as host performance measurements. Preserve each guest's
TAP, matching exit status, kernel configuration and normal poweroff marker.

Signal-frame and ptrace FP metadata
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The software-reserved FXSAVE bytes at offsets 464..511 have two different
ABIs. Host signal frames store ``FP_XSTATE_MAGIC1``, sizes and feature flags;
``NT_X86_XSTATE`` exports its enabled-feature mask at offset 464. Raw copying
between those representations can make GDB reject the target description or
abort in ``i387_supply_xsave``. Seccomp stub transfers preserve each
representation's metadata, and the XSTATE regset getter exports canonical
host-derived metadata even after guest signal return. Diagnose both syscall
interception paths and repeat the metadata read after delivering a signal;
GDB startup alone does not cover that return path.


KUnit and kselftest runs
========================

Disable ``CONFIG_KUNIT_UML_PCI`` for NOMMU KUnit as CI does. Keep KUnit and
guest kselftest boots separate because ``kunit_shutdown=halt`` can stop before
guest init. Save the resolved config, complete log, JSON or KTAP, plan,
pass/fail/skip totals, and host exit. ``KSFT_SKIP`` is not a pass. Confirm that
logs are fresh before copying them from an output directory.

LTP with Kirk
=============

Use the LTP tree from the matching ``thehajime/ltp`` revision. Mount it
read-only and preserve ``result.json`` and console output outside the rootfs.

The host container's ``/dev/shm`` backs large Hostfs activity. A 1 GiB host
tmpfs produced a bus error in ``fallocate06``. The current full-run baseline
is::

   --tmpfs /dev/shm:rw,exec,nosuid,nodev,size=8g
   --tmpfs /tmp:rw,exec,size=8g

This is separate from guest ``/dev/shm``. Use ``mem=4g`` for the recorded full
suite and monitor disk and tmpfs capacity.

For a loop run, use built-in loop support or exact matching modules, create
``/dev/loop0`` when needed, and validate ``modprobe loop`` before interpreting
filesystem tests. In a loop-free completion run, report affected tests.

Do not impose an outer timeout while measuring full-suite completion. Monitor
the process and log. Stop a confirmed panic or hang only after recording the
last test and elapsed time. A diagnostic may skip separately reproduced panic
tests, but preserve that skip file and do not call its totals an unmodified CI
run.

Kirk help and suite startup measure different paths. A result from
``python3 -S /opt/ltp/kirk --help`` omits Python ``site`` initialization and
only imports enough modules to print help. Time from ``kirk -f syscalls`` to
the first test includes normal Python startup, SUT probes, suite parsing, skip
filtering, scheduler setup, and kernel-log bookkeeping. Compare them only with
identical kernel, rootfs, Python command, pycache, Kirk tree, and boundaries.

GDB for dynamic musl/FDPIC faults
=================================

Run UML in the foreground under GDB and allow its expected SIGSYS relay::

   handle SIGSYS nostop noprint pass

Break immediately before ``start_thread`` in ``load_elf_fdpic_binary``. Save
``bprm->filename``, interpreter name, both ELF headers, entries, and FDPIC load
maps. Load the exact executable and interpreter with ``add-symbol-file`` at
addresses calculated from their load maps and section virtual addresses.
Verify Build IDs before using separate debug symbols. At the first fault save
``$_siginfo``, registers, fault address, instruction pointer, backtrace, and
surrounding instructions. For syscall diagnosis, record arguments and raw
kernel and libc return values.

For a fault after ``exec``, keep the exact guest executable and loader from the
rootfs and record their hashes and Build IDs before symbolizing. Capture the
guest ``/proc/<pid>/maps`` while the process is alive; host-side ``/proc`` shows
the UML process, not the UML guest mappings. For ``ET_DYN`` files, calculate
the load bias from a maps entry and the matching ``PT_LOAD`` segment's
``p_offset``/``p_vaddr`` (account for page alignment). Then add the runtime
address of the ELF ``.text`` section, not the load bias by itself. For
FDPIC, use the interpreter and executable load maps captured from
``load_elf_fdpic_binary``; their independently loaded segments do not share a
single conventional load bias.

Inspect the exact section and segment addresses before starting GDB::

   readelf -hW guest-program
   readelf -lW guest-program
   readelf -SW guest-program
   readelf -nW guest-program | rg 'Build ID'
   sha256sum guest-program guest-loader

For a conventional ``ET_DYN`` object, ``add-symbol-file`` takes the runtime
address of ``.text``. Pass runtime section addresses for other relocated
sections when needed::

   gdb -q ./vmlinux
   (gdb) set pagination off
   (gdb) add-symbol-file /exact/rootfs/path/libpython3.so.1.0 0xTEXT_RUNTIME \
         -s .data 0xDATA_RUNTIME -s .bss 0xBSS_RUNTIME
   (gdb) info files
   (gdb) info symbol 0xFAULT_IP
   (gdb) x/12i 0xFAULT_IP-16
   (gdb) bt

Use section addresses from the exact ELF and runtime mappings; do not copy
addresses from a different boot, rootfs, or ASLR layout. For the FDPIC
``start_thread`` breakpoint, save the load maps and calculate each image's
``.text`` runtime address from its own executable segment before issuing
``add-symbol-file`` for the interpreter and then the program. A stripped
binary can still be disassembled with its symbols loaded, but useful function
names require a separate debug file with a matching Build ID. Keep the GDB
command file and complete GDB/UML output with the run record.

Keep the normal FSGSBASE preload/setup used by a working UML launch. A fault
from a run that omitted it is a separate experiment.

Result records
==============

For libc and Python startup comparisons, install the candidate dynamic loader
and libraries into a disposable rootfs *before* booting UML. Replacing libc
after boot does not change the library already mapped by init. An observer
that repeatedly runs guest commands or scans ``/proc`` can add helper calls,
forks and alias switches. Prefer host-side observation of guest log files;
record any diagnostic audit hook or import profiling overhead in both cases.
Keep kernel, rootfs, Python, extension modules, allocator environment, pycache
policy and observation method fixed across a comparison. Source compilation
is part of cold-pycache startup; do not substitute a warm-cache measurement.

For a bounded diagnostic, use ``timeout -k 5s <limit>`` and explicitly stop
the owned Docker container if needed. A UML panic can handle or ignore the
initial termination signal, leaving a plain ``timeout`` waiting indefinitely.
Wait for cleanup before reusing a container name. Stopping after the first
test launch measures startup only and is not a completed LTP suite.

Record kernel branch and full SHA, config, tool versions, image hash, rootfs
and APK provenance, Docker options, UML arguments, init and skip files,
measurement boundaries, full output, structured results, guest and host exits,
and fault evidence. State whether a run is CI-matched, loop-free, focused, or
diagnostic. Commit useful commands, configs, init files, and raw logs so links
do not point only to a disposable workspace.

Static PIE and matching CRT objects
----------------------------------

When changing the common SWMMU guard header, rebuild the complete musl SDK,
including ``libc.a``, ``libc.so`` and CRT objects. Replacing only the loader is
not a validation of a newly linked static PIE. Ordinary ``crt1.o``/``Scrt1.o``
must resolve public runtime symbols through the executable's GOT; ``rcrt1.o``
needs hidden RIP-relative bootstrap references before self-relocation. The
experimental direct-window musl patch defines ``SWMMU_STATIC_PIE_CRT`` only
for ``rcrt1.o``. The common guest specs select it for ``-static-pie`` and omit
the dynamic interpreter for that link mode. Check ``readelf -h -l``: static
PIE is ET_DYN without PT_INTERP. Check ``readelf -r`` for unintended COPY
relocations and ``nm -u`` for unresolved compiler-only key intrinsics. Run
both dynamic and static PIE probes in the guest; a successful link alone does
not establish bootstrap correctness.

For the existing selftest that embeds its own runtime declarations, a fresh
static-PIE build against the instrumented musl SDK can use the libc's runtime
implementation instead of also linking ``nommu_swmmu_user.c`` (which would
create duplicate symbols). Suppress the forced declaration header with
``-DSWMMU_PLUGIN_RUNTIME_H`` and supply ``-include sys/prctl.h`` for this
selftest's current declaration compatibility. This is a test-harness build
choice; ordinary application builds keep the common profile unchanged.
Record the exact command and which runtime implementation was linked.

Before network LTP cases, initialize loopback explicitly in a custom init::

   /bin/busybox ip addr add 127.0.0.1/8 dev lo
   /bin/busybox ip link set lo up
   /bin/busybox ip addr show dev lo

A preexisting address may report EEXIST; verify the resulting state instead of
silencing other failures. Absolute applet paths avoid an init PATH that omits
``/sbin``. Otherwise ``accept4_01`` can stop with ENETUNREACH before reaching
its actual test path; such a result cannot validate a previous fault fix.

Nginx replay and host/guest control
==================================

The CI branch provides a single-row replay using immutable artifacts from a
previous full run, without rebuilding its kernel or rootfs::

   gh workflow run nginx-benchmark.yml --repo thehajime/linux-private \
       --ref ci/uml-nommu -f source_run_id=RUN_ID \
       -f profile=um-nommu-sas-zpoline -f workers=4 -f ncpus=1 \
       -f connections=64 -f capture_diagnostics=true \
       -f control_channel=serial

Record the source run, helper commit, kernel hash, package manifest, nginx
configuration and client version. Diagnostic packet captures and GDB attaches
can perturb timing; distinguish a replay from a matched uninstrumented
measurement. Successful smoke requests do not prove that the subsequent wrk
run served requests. Check the measured request count, socket errors and guest
shutdown separately.

A FIFO inode on hostfs has separate pipe state in the host and guest kernels.
Writing it on the host does not deliver commands to a guest FIFO reader. The
SWMMU nginx helper instead uses a native host PTY relay, with UML
``ssl0=tty:/dev/pts/N`` and the guest reading ``/dev/ttyS0``. Keep both host PTY
ends open before boot to avoid an initial hangup. Keep host command FIFOs in a
private temporary directory outside artifact uploads. The relay blocks in
``select()`` and does not periodically wake the guest during measurements.
A serial write alone is not an acknowledgement: require guest completion and
normal poweroff with UML exit status zero.

Relocated Autotools and native LTP controls
==========================================

Building the SWMMU GCC plugin also requires the development headers for GMP,
MPFR and MPC, in addition to the plugin headers matching the selected GCC.
When these packages are staged under a workspace prefix, pass their include
directories through the kernel build's ``HOSTCXXFLAGS`` (including the
multiarch include directory containing ``gmp.h``). Merely exposing GCC's
``plugin/include`` directory can leave the build failing on ``mpc.h``.
Preserve the existing optimization flags when adding these include paths.

After changing an LTP source revision, regenerate its Autotools files and
rebuild libltp as well as the selected test programs. Reusing an old libltp
archive with newer headers can cause a structure-layout mismatch. A stale
configure script can also omit newly introduced feature probes.

A local installation without system write access can stage the Debian
``autoconf``, ``automake`` and ``autotools-dev`` packages in a workspace prefix.
Relocate ``autom4te.cfg`` and select that prefix's executables and data using
``PERL5LIB``, ``autom4te_perllibdir``, ``AC_MACRODIR``, ``AUTOM4TE``,
``ACLOCAL_AUTOMAKE_DIR``, ``trailer_m4``, ``M4``, ``AUTOM4TE_CFG`` and
``AUTOMAKE_LIBDIR`` as appropriate for those packaged scripts. Save package
versions, hashes and the exact environment script with the run. Merely adding
the executable directory to PATH does not relocate their embedded data paths.

Run native MMU controls in a stock, noninstrumented rootfs. Even a native
static test inside an instrumented container can invoke its instrumented
``/bin/sh`` through libc ``system()`` or ``popen()``. Replacing PATH does not
change that hardcoded shell. Give an LTP control a real parent process:
running the testcase as container PID 1 can trigger its orphan-process check.

When Docker uses the ``vfs`` storage driver and disk space is limited, loading
a saved layered image can require much more space than its compressed archive.
Extract only the required kernel from the saved image layers or tested image
context, recording its artifact provenance and hash. Preserve source, configs,
logs and exact package identities before deleting regenerable build objects.
Large packet captures and decoded packet text can be compressed losslessly;
record hashes of their original bytes.

Plain SAS zpoline rewrite regression
-----------------------------------

Build ``nommu_zpoline_native_test.c`` using the musl static-PIE procedure above,
without SWMMU instrumentation. Use a plain SAS kernel with ``CONFIG_MMU=n``,
``CONFIG_NOMMU_SWMMU=n`` and ``CONFIG_UML_NOMMU_SAS=y``. For a container lacking
the host glibc loader, build UML with ``CONFIG_STATIC_LINK=y`` as well.

The test takes the expected zpoline mode, a writable filename on hostfs and a
filename on ramfs. The hostfs path must support private copied mappings; the
ramfs path checks that genuinely shared text is not rewritten. For example,
inside a hostfs-rooted guest::

    mount -t proc proc /proc
    mount -t ramfs ramfs /mnt
    /tests/nommu_zpoline_native_test 1 /tests/private-code.tmp /mnt/shared-code.tmp
    echo NATIVE_SELFTEST_EXIT=$?
    poweroff -f

Run separate boots with ``zpoline=0`` and ``zpoline=1``, passing the matching
argument to the test. Require all nine assertions, the guest exit status and
normal poweroff. The test also prints three getpid timing samples using a
dedicated ELF syscall site and verifies every returned guest PID. Compare the
same test binary, kernel configuration, rootfs and host allocation; do not
substitute these samples for lmbench numbers from separate CI jobs.

Full LTP installation and container prerequisites
-------------------------------------------------

Preserve archive permissions when extracting an LTP install tree. A runner
umask of 0077 can turn installed directories and executable helpers into 0700
when tar does not restore the archived modes. Root can start Kirk and most
cases, but a testcase which drops privileges then fails to execute its helper
with EACCES. Use ``tar --same-permissions`` when supported, and verify the
parent directories and helper modes against the archive before running tests.
Do not repair this by marking every file executable: preserve each member's
actual mode, including non-executable fixtures.

Use ``docker run --init`` for native test containers so orphaned test children
are reaped. Keep a shell or runner as the testcase's parent, rather than making
an individual LTP test PID 1. For native memory-pressure tests, configure an
explicit container memory budget within the runner's available allocation.
A test can inspect visible cgroup-v2 ancestors, but a private cgroup namespace
cannot expose a hidden parent's remaining budget. Record ``memory.max``,
``memory.current`` and ``memory.events`` when diagnosing OOM termination.

The native loop-device tests require partition hotplug handling, not just
manually created ``/dev/loopN`` nodes. In a dedicated test container, a restricted
mdev configuration can create and remove loop-partition nodes. Use a free loop
device for the scratch filesystem, retain its exact identity, and detach only
that device during cleanup. A writable ext4 scratch filesystem and truthful
``LTP_SINGLE_FS_TYPE=ext4`` avoid confusing hostfs limitations with kernel
regressions. UML guests should additionally use ``LTP_VIRT_OVERRIDE=uml``;
native controls should not claim to be UML.

Some native tests temporarily change host-visible namespace limits. In
particular, bind06 saves ``max_user_namespaces``, sets it to 1024, and restores
it on cleanup. In the cloud workspace this temporarily prevented sandbox shell
creation with ENOSPC even though disk space remained available. Preserve the
running test and its saved setting, verify cleanup/restoration, and distinguish
this from storage exhaustion. Do not guess a replacement global limit or reset
the development environment. Official approved execution can inspect the
existing test while ordinary shell creation is unavailable.

A Kirk exit status of zero alone does not establish acceptance. Check the
JSON assertion totals, FAIL/BROK/WARN counters, exact selected testcase names,
and normal guest termination. Preserve interrupted or partial JSON separately;
do not combine it with a focused rerun to claim a complete zero-error suite.

Copying files into a running container tmpfs
-------------------------------------------

In the managed Docker environment, ``docker cp`` to a path under a running
container's tmpfs mount can populate the archive/rootfs view without making the
file visible to ``docker exec``. A local kernel copy to ``/tmp`` exhibited this:
``docker cp CONTAINER:/tmp/mmu-vmlinux -`` found it, while the running container
reported ENOENT. Verify the file in the execution namespace before booting.
For this case, stream through a process in that namespace instead::

   set -o pipefail
   cat /path/to/vmlinux | docker exec -i CONTAINER /bin/sh -c \
       'cat > /tmp/mmu-vmlinux; chmod 755 /tmp/mmu-vmlinux'
   docker exec CONTAINER sha256sum /tmp/mmu-vmlinux

The shell and utilities in this example must be host-executable. Instrumented
SAS rootfs containers require the already staged native BusyBox helper instead.
Preserve the original failure log; this is a copy/mount visibility issue, not a
kernel boot failure. Removing only the task-owned finished container reclaims
a hidden rootfs copy after the evidence has been saved.
