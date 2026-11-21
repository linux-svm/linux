Occupied-target MREMAP_FIXED
----------------------------

.. note::

   This page records the legacy UML SWMMU donor interface and its tested
   userspace workflow.  The SVM/SWMMU integration keeps it as donor reference;
   commands, package pins, images, and limitations are not evidence for the
   current integrated SVM profiles.  See
   ``tools/testing/selftests/nommu/README.svm`` and the integration reports
   in the svm-private/svm-nommulinux superproject under
   ``collaboration-notes/svm-integration-7.4`` for current gates.


MREMAP_FIXED with an occupied destination is currently unsupported for the
SWMMU path.

The current remap flow removes the destination mapping before preparing and
executing the source move. If source move preparation, pagetable allocation,
page copying, or destination insertion fails, restoring the original
destination mapping is not transactional.

This limitation is not inherently SWMMU-specific. The MMU implementation also
does not currently provide the shared transactional behavior required for this
case. Implementing occupied-target MREMAP_FIXED should therefore be handled in
a separate MMU/SWMMU patchset.

Until then, MREMAP_FIXED with an occupied destination remains unsupported and
its test is skipped. Empty-target MREMAP_FIXED remains supported.

Fault and error behavior
------------------------

SWMMU checked accesses support sizes of 1, 2, 4, and 8 bytes. The complete
access is validated before data is copied.

A successful load returns zero and writes the loaded value to the result
argument unless ``NOMMU_SWMMU_ACCESS_RETURN_VALUE`` is set. A successful
store returns zero.

The access syscall supports these flags:

``NOMMU_SWMMU_ACCESS_CHECKED``
   Return an error to the caller without delivering a signal.

``NOMMU_SWMMU_ACCESS_SIGNAL``
   Convert SWMMU address and permission faults into synchronous ``SIGSEGV``
   delivery.

``NOMMU_SWMMU_ACCESS_DYNAMIC``
   Allow the access to target either an ordinary NOMMU mapping or an SWMMU
   mapping. This mode validates VMA coverage and permissions for both.

``NOMMU_SWMMU_ACCESS_RETURN_VALUE``
   For loads, return the loaded 64-bit value directly from the syscall instead
   of copying it to the result pointer. This flag requires
   ``NOMMU_SWMMU_ACCESS_SIGNAL`` and a NULL result pointer. Access errors are
   delivered as ``SIGSEGV`` so a successful load can return any 64-bit value,
   including values in the syscall error range. Userspace must issue the
   syscall directly and must not pass its raw result through libc's
   ``syscall()`` errno conversion. The caller must pass a valid access size and
   flags because malformed arguments still return an errno value. This ABI is
   available only when ``long`` is 64 bits. Stores and compare-exchange reject
   this flag.

The checked-access error contract is:

``-EINVAL``
   The access size, flags, or another argument is invalid.

``-EFAULT``
   The address is unmapped, outside a SWMMU VMA, or exceeds the mapped range.

``-EACCES``
   The access violates the mapping protection.

``-EOPNOTSUPP``
   SWMMU mode is disabled for the current process.

For signal-mode accesses, the kernel maps SWMMU faults as follows:

``-EFAULT``
   ``SIGSEGV`` with ``si_code`` set to ``SEGV_MAPERR``.

``-EACCES``
   ``SIGSEGV`` with ``si_code`` set to ``SEGV_ACCERR``.

The faulting address is reported through ``siginfo_t.si_addr``. Invalid
arguments and disabled SWMMU mode remain ordinary syscall errors and do not
generate ``SIGSEGV``.

When a signal handler returns, the faulting access is retried. The default
``SIGSEGV`` disposition terminates the process.

Kernel mapping inconsistencies are internal errors and are not user-visible
SWMMU access faults.

UML configuration scope
-----------------------

The current SWMMU host-alias implementation targets the SAS UML
configuration:

.. code-block:: text

   CONFIG_MMU=n
   CONFIG_UML_NOMMU_SAS=y
   CONFIG_NOMMU_SWMMU=y

SWMMU itself is only available when ``CONFIG_MMU=n``. The combination of
``CONFIG_MMU=y`` and ``CONFIG_NOMMU_SWMMU=y`` is therefore not supported by
Kconfig and is not a target configuration.

The non-SAS NOMMU UML configuration is deferred:

.. code-block:: text

   CONFIG_MMU=n
   CONFIG_UML_NOMMU_SAS=n
   CONFIG_NOMMU_SWMMU=y

In non-SAS mode, userspace executes in a separate UML runner process. Host
aliases for SWMMU ranges must therefore be synchronized into that runner
through the existing ``current_mm_sync()`` and userspace-runner mapping path.
The current Option-A implementation maps aliases in the SAS host address
space only.

For SAS mode, host aliases are active mappings for the currently running
``mm_struct``. They are not permanent mappings for every SWMMU address space.
When the current task changes, the active host aliases must be replaced with
the aliases belonging to the new ``mm_struct``.

Per-VMA host-alias eligibility
------------------------------

An SWMMU VMA is eligible for a kernel direct alias copy only when its alias is
currently mapped for the active ``mm_struct``, the alias starts at the VMA's
virtual start, the range metadata covers the whole VMA, and the range
permissions allow the requested read or write. The kernel holds the SWMMU
space read lock while using that alias so an address-space switch cannot
replace it during the copy. If any condition fails, the user-copy path uses
the SWMMU pagetable translation path.

In UML SAS mode, the host alias must not overlap UML's own host virtual memory
range from ``uml_physmem`` through ``end_vm``, or reach the first host mapping
recorded by the seccomp setup. The first range includes the UML executable
image below ``start_vm`` and the physical-memory mapping above it. A SWMMU VMA
that intersects a reserved range remains valid, but its host alias is left
unmapped and accesses must use the SWMMU helper path. This prevents a
fixed-address guest mapping from replacing UML kernel text, physical memory,
or another host mapping in the UML process.

This fallback is insufficient for a VMA converted from native memory during
fork when userspace still executes ordinary instructions against it. The VMA
keeps its virtual address, but compiler-generated stack frames, returns, and
assembly can access the old native mapping without a helper. In a default-off
mixed-VMA run, the alias guard refused the executable and stack VMAs. A forced
shadow-stack-copy experiment also failed because its
relocated stack had no VMA for SWMMU helper access. The current investigation
narrowed the nested-fork failure: with
``uml_physmem=0x60000000`` and ``end_vm=0x68800000``, the executable VMA
``0x61420000-0x6143d000`` and stack VMA ``0x61740000-0x61780000`` both fell in
the reserved alias interval. The native-fork path previously continued after
the alias callback refused these ranges and published SWMMU metadata anyway.
That left the original native host mappings in place and could expose shared
stack contents across a later fork. The path now rejects the fork with
``-EOPNOTSUPP`` before publishing any replacement VMA when a required native
alias is refused; earlier prepared ranges are rolled back. This is a
fail-closed correctness measure, not support for fork in this layout.
Supporting mixed native/SWMMU fork here requires a coherent directly
accessible stack and native view across fork, or a different address-space
layout that keeps user mappings outside the reserved host interval.

This is an internal kernel user-copy path. It does not remove
compiler-generated load/store helper calls from userspace. A userspace runtime
fast path would also need a way to discover per-VMA eligible ranges and keep
that information current across ``mmap()``, ``mprotect()``, ``munmap()``,
``mremap()``, and address-space switches; the current kernel exposes no such
ABI. KUnit coverage checks the eligibility predicate and its boundaries.

Reserved direct alias window (experimental)
-------------------------------------------

On single-CPU x86_64 UML SAS, ``swmmu_direct=1`` requests an exclusively
guest-owned host virtual-address reservation starting at the SWMMU VA base.
It is capped at 1 TiB and at the first existing host mapping, and is refused
if it would overlap UML's physical or virtual memory range. Reservation uses
``MAP_FIXED_NOREPLACE`` and ``PROT_NONE``; failure leaves the optimization
disabled. It reserves address space, without committing 1 TiB of memory.

Every page in the reserved window is either a current guest host alias or an
inaccessible guard. Removing an alias restores ``PROT_NONE`` with a fixed
anonymous reservation instead of leaving a hole that an unrelated host mmap
could reuse. Failure to restore this invariant is fatal. Address-space
activation replaces aliases with the active mm's backing before userspace
runs. Mapping permissions remain enforced by the host. Current private fork
clones copy backing eagerly; any future lazy COW implementation must protect
shared host pages before permitting direct stores. Native physical addresses
outside the window retain their existing helper path. Alias teardown uses the
optional host ``unmap_range`` callback to restore guards once per range;
backends without it retain page-by-page teardown. A partial activation failure
clears the complete affected range before retrying.

Alias activation can use the optional host ``map_pages`` callback for a run
of consecutive physical pages within one VMA and protection range. UML also
checks the backing descriptor and file offsets, splitting a physical run at
any backing-file boundary. This reduces host mmap calls without changing
page ownership, guest addresses, permissions or private clone semantics.
Backends without the callback retain individual page mapping. Missing pages
or any failed batch use the existing complete-range rollback.

The ``nommu_swmmu_load`` syscall accepts the standalone query flag
``NOMMU_SWMMU_QUERY_DIRECT_WINDOW`` with a null address, a size of 16, and an
output pointer to two ``u64`` values. It returns the immutable inclusive start
and exclusive end, or ``-EOPNOTSUPP`` when the backend or boot configuration
does not provide the reservation. Other combinations with this flag are
invalid. This geometry remains valid across mapping changes and fork; the
actual host mapping at an address supplies its current backing and permission.
It is not a cache of mutable VMA permissions. Code must not infer eligibility
for addresses outside the returned interval.

The matching runtime can initialize zero bounds on its first fallback access
and publish start followed by a release-store of end for its internal span
checks. Its inline scalar guards can use a one-time published key describing
an aligned power-of-two subset of that reservation; see ``swmmu-gcc-plugin.rst``
for the encoding and initial sentinel value. The reference compiler header
limits direct scalar accesses to one 4 KiB page and sizes 1, 2, 4 or 8;
other operations keep their runtime fallback path. This optional
backend optimization is separate from the unresolved default-off migration of
native stacks without aliases.

``tools/testing/selftests/nommu/nommu_swmmu_direct_test`` exercises the query,
direct/helper backing agreement, repeated parent/child isolation, protection
fault codes, inaccessible holes, fixed replacement, and mapping growth. Build
it with the documented musl toolchain and run in a default-on guest with
``swmmu_direct=1``. It intentionally executes direct instructions to test the
backend contract, independently of compiler instrumentation. An unavailable
query causes a skip.

Explicit native-pointer compiler contract
-----------------------------------------

The SWMMU GCC plugin accepts the type attribute ``swmmu_native_ptr`` as an
explicit assertion that a pointer always refers to memory directly accessible
by ordinary userspace loads and stores. Under all-access instrumentation, a
dereference through this pointer type is emitted as a native instruction;
ordinary pointers and SWMMU pointers continue to use SWMMU helpers. Pointer
aliases and pointer arithmetic preserve the assertion, while a control-flow
merge with a pointer of a different state falls back to a helper. Loading a
native pointer value from a SWMMU structure still reads that field through a
helper and can use the native contract for the pointee; global pointer loads
currently remain conservatively dynamic.

For example, a userspace build can declare a trusted pointer type as:

.. code-block:: c

   typedef void * __attribute__((swmmu_native_ptr)) native_ptr;

The attribute is a caller-supplied promise, not a check of the address or its
VMA. Applying it to a pointer whose target can be an SWMMU mapping can bypass
SWMMU translation and fault or corrupt memory. A valid contract must cover the
target mapping's full lifetime, including allocator reuse, remapping, process
fork behavior, and calls across library boundaries. The kernel currently has
no userspace ABI to establish or maintain that native-VMA guarantee. A live
Kirk map snapshot showed that all VMAs in the tested default-off profile were
below the SWMMU range, but the default-on profile uses SWMMU mappings. This
snapshot is evidence for a profile-specific experiment, not a general CPython
or musl pointer contract.

Experimental allocator-result provenance
-----------------------------------------

The all-access plugin has opt-in allocator provenance controls for a build
whose runtime guarantees that selected allocator results always refer to
ordinary native mappings:

``-fplugin-arg-swmmu_plugin-native-allocator-results=1``
   Treat results from ``malloc``, ``calloc``, ``realloc`` (only when its input
   is already native), and declarations carrying ``swmmu_allocator_result`` as
   native.

``-fplugin-arg-swmmu_plugin-native-allocator-function=NAME``
   Treat a call returning a pointer from the named function as native. Pass the
   option once for each allocator function. This is intended for application
   allocators such as CPython's ``PyObject_Malloc`` when the selected runtime
   profile proves their returned arenas are native.

``-fplugin-arg-swmmu_plugin-native-reallocator-function=NAME``
   Treat a call to the named realloc function as native only when its input
   pointer already has native provenance. This keeps unknown or SWMMU inputs
   on the helper path.

The plugin propagates this state through pointer aliases. A merge with an
ordinary, SWMMU, or otherwise dynamic pointer keeps conservative helper
lowering. These options are assertions made by the build profile; the compiler
does not inspect mappings or check the allocator implementation. They are
unsafe when an allocator can return an SWMMU mapping, including a default-on
SWMMU heap, or when an allocator can be replaced with an implementation that
returns a different mapping class. Validate the complete allocator family,
including reallocations, custom hooks, mapping changes and fork behavior, for
each runtime profile before use.

The focused compiler check is:

.. code-block:: sh

   make -C scripts/gcc-plugins/tests \
           PLUGIN="$PWD/build-kselftest/swmmu_plugin.so" \
           OUTPUT="$PWD/build-kselftest/plugin-tests" \
           all-access-native-allocator-results

This only checks generated code and conservative fallback paths. Guest tests
must verify the allocator's actual mapping class and process behavior.

Experimental native automatic-storage lowering
----------------------------------------------

The plugin option ``-fplugin-arg-swmmu_plugin-native-stack=1`` treats direct
accesses to automatic local variables, and pointers derived from their
addresses, as native while retaining all-access helper lowering for other
pointers. This reflects the current UML SAS execution stack and removes helper
calls for compiler-visible local scalar, array, and aggregate storage. GIMPLE
lifetime ``CLOBBER`` markers are metadata and are left unchanged rather than
lowered to an aggregate helper call.

This option is experimental and must be measured on the target application.
It does not prove that allocator results, Python objects, globals, TLS, escaped
unknown pointers, or a VMA selected only from its address are native. Those
accesses continue to use helpers. It also does not cover stack accesses added
after GIMPLE lowering, including target stack-clash probes. Guest runtime tests
must cover process creation and stack switching before enabling it as a general
userspace profile.

The focused compiler check is:

.. code-block:: sh

   make -C scripts/gcc-plugins/tests \
           PLUGIN="$PWD/build-kselftest/swmmu_plugin.so" \
           OUTPUT="$PWD/build-kselftest/plugin-tests" \
           all-access-native-stack

Testing
-------

SWMMU UML testing uses the NOMMU selftests in
``tools/testing/selftests/nommu``. Build the kernel with the SAS and SWMMU
options enabled, then build the GCC plugin and install the tests into a
separate output directory. The host compiler must have GCC plugin headers
installed for its GCC version.

For example, configure the kernel output directory with:

.. code-block:: sh

   make ARCH=um O=build defconfig
   scripts/config --file build/.config --disable MMU \
           --enable NOMMU_SWMMU \
           --enable GCC_PLUGINS \
           --enable GCC_PLUGIN_SWMMU \
           --enable NOMMU_SWMMU_KUNIT_TEST \
           --enable NOMMU_SWMMU_DEFAULT_ON \
           --enable UML_NOMMU_SAS \
           --enable BINFMT_ELF_FDPIC
   make ARCH=um O=build -j32

Build the selftest plugin with:

.. code-block:: sh

   make -C tools/testing/selftests/nommu \
           SWMMU_BUILD_PLUGIN=1 SWMMU_HOSTCXX=g++ \
           SWMMU_PLUGIN="$PWD/build-kselftest/swmmu_plugin.so" \
           swmmu-plugin

To compile all-access scalar loads to the direct-return helper, also pass
``SWMMU_RETURN_VALUE_LOAD=1`` when building ``nommu_swmmu_test``. The plugin
option is ``-fplugin-arg-swmmu_plugin-return-value-load=1``. The userspace
runtime must provide ``nommu_swmmu_load_return_value`` and use a raw syscall
instruction so data values in the errno range are preserved. This option
changes scalar loads only; stores and bulk memory helpers retain their existing
interfaces.

The Codex Cloud setup, cross-build, rootfs staging, guest run, KUnit, kselftest,
LTP, and GDB commands are documented together in
``Documentation/mm/swmmu-kselftest-build.rst``.

For the full compiler plugin option and attribute reference, including
``all-access`` and experimental native-access options, see
``Documentation/mm/swmmu-gcc-plugin.rst``.

Run the resulting UML kernel with a root filesystem containing the installed
tests. For example, when the root filesystem is at ``rootfs``:

.. code-block:: sh

   ./build/vmlinux root=/dev/root rootflags="$PWD/rootfs" \
           rootfstype=hostfs rw mem=2g loglevel=8 zpoline=1 init=/sbin/init

The root filesystem's init script is responsible for invoking the installed
kselftests. The configuration above enables the SWMMU KUnit test as well;
KUnit results are reported during kernel boot. Tests that rely on unsupported
occupied-target ``MREMAP_FIXED`` behavior are currently skipped as described
above.

Guest ptrace and SAS single-step
-------------------------------

There are two distinct ptrace relationships in UML.  A debugger running in
the guest uses the guest ``ptrace(2)`` ABI to control another guest task.  In
the normal SKAS execution model, UML also uses host ptrace internally to run
guest userspace in a separate host process.  A guest debugger using ptrace does
not imply that every UML execution model can use host ptrace for the requested
operation.

SAS executes the UML kernel and guest userspace in one host process and one
host address space.  There is no separate host tracee on which UML can issue
``PTRACE_SYSEMU_SINGLESTEP``.  The current x86-64 implementation therefore
accepts the guest ``PTRACE_SINGLESTEP`` request but emulates it in the UML
kernel: it decodes the instruction at the saved guest IP, computes its
successor, replaces the first byte there with ``INT3``, resumes the task, and
restores that byte when the host reports ``SIGTRAP``.  The resulting guest stop
is reported as ``TRAP_TRACE``.  The decoder handles sequential instructions,
conditional branches, direct and near indirect calls and jumps, returns, and
the instruction following a syscall.  SWMMU remote memory access is required
so breakpoint insertion modifies the selected tracee's backing rather than the
tracer's currently active aliases.

SAS userspace return must also restore the saved condition flags.  Skipping
RFLAGS allowed kernel work between the breakpoint and resume to change a
branch decision even though GDB displayed the original flags.  The return path
uses ``popfq`` before switching back to the guest stack; the remaining
``pop``/``jmp`` sequence does not alter condition flags.

This temporary-breakpoint implementation is still not a general x86
single-step implementation.  Far transfers, ``loop``/``jrcxz``, nonlocal
control transfer, concurrent execution of the same code, or a mapping change
while the breakpoint is armed needs additional handling.  Cleanup must also
restore the original byte on detach, exit, and error paths.

The preferred replacement is a real CPU trap-flag step.  SAS currently returns
to guest code with an ordinary indirect jump instead of an atomic
``iret``/``sigreturn``-style restoration of RIP, RSP, and RFLAGS.  Setting TF
before that jump steps the return sequence itself, rather than the selected
guest instruction.  A trap-flag implementation therefore needs an atomic host
context restore, for example through a private host signal frame, while
preserving all guest registers, floating-point state, FS base, signal mask,
and the stack red zone.  A secondary option is instruction-aware software
stepping that arms every possible successor, but indirect control flow and
multithreaded text modification make that approach substantially more complex.

In-guest GDB support is currently scoped to SWMMU SAS, where private fork and
tracee-specific backing exist.  Plain NOMMU configurations have no private
fork and are not a supported in-guest GDB target.  Merely making
``arch_has_single_step()`` return true would advertise an ABI whose task,
runner, and register ownership rules have not been validated.

Zpoline text rewriting
---------------------

With ``zpoline=1``, the SAS SIGSYS handler records the syscall return PC in
the current task. Rewriting is deferred until execution reaches that task's
kernel stack. For private executable SWMMU mappings, the kernel compares the
original ``syscall`` instruction and writes ``call *%rax`` through the writable
backing page, while keeping the guest's RX protection unchanged. The current
uniprocessor backend excludes guest execution during replacement and serializes
x86 instruction fetch before returning to userspace. Fork copies the private
backing, so a child's later rewrite does not modify its parent's text.

With SWMMU disabled, plain SAS can rewrite an executable ``VM_MAPPED_COPY``
region owned by exactly one VMA. Under the mm and global NOMMU region locks,
the kernel creates a temporary writable, non-executable host alias of the
physical-memory backing file. It compares and replaces the instruction through
that alias with guest preemption disabled, then removes the alias. The original
file is not modified. Direct filesystem/device mappings and regions referenced
by more than one VMA retain the fallback. This does not add memory protection
or private fork support to plain NOMMU.

Native mappings in the SWMMU profile, shared mappings, native-fork guard
backing, instructions crossing a page boundary, and invalid syscall numbers
retain the SIGSYS fallback. The
optimization never writes directly to an RX user address or enables a RWX user
mapping. ``nommu_zpoline_test 1`` checks the rewritten path in the default-on
SWMMU profile; pass ``0`` to check the same cases with ``zpoline=0``. The test
includes an intentional child SIGSEGV to verify that RX user writes still fail.
The separate ``nommu_zpoline_native_test`` exercises the plain SAS path without
fork; it checks ELF and anonymous code, private-copy file integrity and shared
ramfs fallback, then prints three one-million-call getpid samples.

SAS floating-point context
--------------------------

The x86-64 SAS syscall entry saves guest floating-point state before any alias
activation or host operation that can schedule. Return restores it after pending
work, alias activation and host FS changes, immediately before guest execution.
A per-task, 64-byte-aligned XSAVE image preserves enabled user components whose
standard-layout offsets fit the host's saved context size. Hosts without usable
XSAVE retain the legacy FXSAVE path. This does not enable supervisor state or
extended components absent from the host context layout.

Signal return validates MXCSR, the enabled component mask and the standard
XSTATE header before installing the user image. An invalid image takes the guest
SIGSEGV path without replacing the task's last valid floating-point image.
``nommu_zpoline_test`` checks separate parent/child register patterns across
scheduling and timer signals, including AVX and AVX-512 when CPUID and XGETBV
permit them. Its malformed-frame cases check that rejection does not panic the
kernel. This test must run in both zpoline modes; preserving SSE alone does not
establish preservation of upper vector registers.

An SAS exec starts with architectural initial FP state, rather than the host
register template used to seed a task. The software-reserved legacy bytes used
by ptrace remain intact. ``nommu_fp_exec_target`` checks this at its assembly
entry point, before a C runtime can legitimately use vector registers.

When CPUID advertises XGETBV with ECX=1, syscall entry can use FXSAVE if all
enabled extended components are in their architectural initial state. The
saved XSTATE header records their absence. Return uses FXRSTOR only if both
the saved guest image and the live host registers have no extended components
in use; otherwise XRSTOR restores or clears those components. Active AVX and
AVX-512 state retains the full XSAVE/XRSTOR path. This optimization does not
weaken text ownership checks or permit writes through an RX guest mapping.

Signal frames mark the legacy FP/SSE components present so that handlers can
edit their slots without knowing the XSAVE header. Legacy ptrace register
writes likewise mark those components present. Ptrace validates a temporary
image before installation, so an invalid MXCSR cannot corrupt the last valid
state. Regression cases cover these edits, rejection rollback, transitions
between initial and active vector state, and actual timer delivery during
repeated syscalls. The UML GDB test also writes XMM15 and checks the value in
the resumed program. Stage ``nommu_fp_exec_target`` beside
``nommu_zpoline_test`` when copying these selftests into a root filesystem.

``nommu_shared_file_test`` covers an anonymous shared region followed by two
shared file mappings. NOMMU's file-sharing search must ignore fileless anonymous
regions. Set ``TMPDIR`` to tmpfs or another filesystem supporting shared file
mmap; an unsupported hostfs mapping is not a substitute for this regression.
