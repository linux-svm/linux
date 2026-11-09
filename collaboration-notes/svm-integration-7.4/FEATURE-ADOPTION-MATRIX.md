# SVM / SWMMU feature adoption matrix

```mermaid
flowchart LR
  subgraph DONORS["Fixed comparison inputs"]
    SW["SWMMU b3abfa58<br/>swmmu-nommu-exp fixed donor"]
    SD["SVM default fafdf1cc<br/>6.1 comparison"]
    SC["SVM carry cc652baa<br/>ARM comparison"]
  end
  subgraph FINAL["Planned integrated runtime"]
    APP["Applications and tests<br/>R05–R06"]
    LIB["uClibc or musl<br/>loader and stdlib"]
    TOOL["GCC, binutils, SVM plugin<br/>producer ABI"]
    KERN["One Linux kernel repository<br/>common MM, UML and ARM MPU"]
    HW["Separate UML host-MMU and ARM-MPU backends"]
    APP --> LIB --> TOOL
    APP --> KERN
    TOOL --> KERN
    KERN --> HW
  end
  SW -->|"selectively adapt"| KERN
  SD -->|"compare and map"| KERN
  SC -->|"selectively adapt"| KERN
  R01["R01 donor and ABI inventory"] --> TOOL
  R01 --> LIB
  R01 --> KERN
  R02["R02 common MM"] --> KERN
  R03["R03 ARM runtime"] --> KERN
  R04["R04 toolchain and loader ABI"] --> LIB
  R05["R05 installed userspace"] --> APP
  R06["R06 donor regression tests"] --> APP
  R07["R07 review and pins<br/>user review pending"]
  classDef complete fill:#dcfce7,stroke:#15803d,color:#14532d
  classDef active fill:#dbeafe,stroke:#1d4ed8,color:#1e3a8a,stroke-width:3px
  classDef partial fill:#fef3c7,stroke:#b45309,color:#78350f
  classDef unstarted fill:#f3e8ff,stroke:#7e22ce,color:#581c87
  classDef unchanged fill:#e2e8f0,stroke:#64748b,color:#0f172a
  class SW,SD,SC unchanged
  class APP,LIB,TOOL,KERN,HW,R01,R02,R03,R04,R05,R06 complete
  class R07 partial
```

Donor arrows indicate selective adoption and comparison, not wholesale branch
merges. The final plan has one Linux kernel repository and two distinct runtime
backends. ARM and UML are shown as separate stacks below.

```mermaid
flowchart LR
  subgraph ARM["ARM runtime"]
    A1["ARM-P1 Buildroot and rootfs"]
    A2["ARM-P2 GCC, binutils and plugin"]
    A3["ARM-P3 uClibc loader and libc"]
    A4["ARM-P4 applications"]
    A5["ARM backend: common MM, protected MPU runtime and fork state"]
    A1 --> A3 --> A4
    A2 --> A4
    A4 --> A5
  end
  subgraph UML["UML runtime"]
    U1["UML-P1 aports and APK rootfs"]
    U2["UML-P2 host GCC and plugin"]
    U3["UML-P3 musl loader and libc"]
    U4["UML-P4 applications"]
    U5["UML backend: common MM and host mappings"]
    U1 --> U3 --> U4
    U2 --> U4
    U4 --> U5
  end
  CORE["One Linux kernel source<br/>common MM, UAPI, plugin source"]
  A5 --> CORE
  U5 --> CORE
  classDef complete fill:#dcfce7,stroke:#15803d,color:#14532d
  classDef active fill:#dbeafe,stroke:#1d4ed8,color:#1e3a8a,stroke-width:3px
  classDef partial fill:#fef3c7,stroke:#b45309,color:#78350f
  classDef unstarted fill:#f3e8ff,stroke:#7e22ce,color:#581c87
  classDef unchanged fill:#e2e8f0,stroke:#64748b,color:#0f172a
  class A1,A2,A3,A4,A5,U1,U2,U3,U4,U5,CORE complete
```

ARM-P1–P4 and UML-P1–P4 use the same role labels in both diagrams.
Colors: green completed within stated scope; blue current work; yellow partial;
purple not started; gray unchanged donor/base/input. Color does not close a
whole R gate.


## 2026-11-06 — private initial integration complete

T18 follow-up evidence now runs the byte-identical v7.4-rc1 NOMMU mmap and
mremap selftests in all six UML profiles. Five controls pass their normal
profile expectations. The protected SVM profile records only the two intended
SVM extensions over strict NOMMU as expected deviations and rejects any other
failure. ARM MPU has no libc/rootfs lane for these programs yet, so T18 remains
Current in `REMAINING-WORK.md`.

T24 follow-up evidence measures all 32 SVM nginx worker/connection cells with
`wrk` over TAP and renders the four worker-count PNGs via gnuplot. The ordinary
MMU and forkless plain NOMMU control profiles also each pass all 48 TAP cells
across CPU 1/4/8, workers 1/4/8/16 and connections 1/4/8/16. Their workflow
and compact report table reject incomplete or source-mismatched inventories.
This closes nginx CPU scaling for those two legacy profiles. Native nginx
1.30.4/OpenSSL 3.5.9 now passes the 16-cell worker/connection matrix over an
isolated veth pair locally; its workflow/report wiring is present but has not
run in GitHub Actions. Time-travel and SAS/SWMMU control scaling, ARM MPU
application execution and a fresh Pages publication remain incomplete.

The old-report profile mapping now receives source-bound getpid/selftest data
from all five UML control builds, producing eight stable rows. Time-travel
measurements are retained for correctness evidence and marked non-comparable;
they are not presented as host-time performance results. The integrated `svm-sas` seccomp and zpoline rows are now source-bound too.
Both pass one TAP and 10,000 raw getpid calls; the validator requires the shared
seccomp filter and distinguishes zpoline by its trampoline. The native getpid
row is complete. ARM MPU remains incomplete under T24 and depends on the ARM
libc/rootfs application lane tracked by T18 and its immutable payload work in
T20.

Installed SAS, the 144-configuration matrix, donor-focused LTP and the four
donor application families all pass on the matched final implementation. The
ARM H03 source `0870544bc9` and current source have no implementation diff
under `arch/`, `kernel/`, `mm/`, `fs/`, `include/` or `scripts/gcc-plugins/`.
Later non-report changes are limited to the userspace/rootfs drivers exercised
by M05 and the matrix driver exercised by M06. UML and ARM MPU therefore each
reach 10/10 after H06/M13 published parent commit `5c9cb09de16c` and a fresh
clone resolved all six tested gitlinks. T13 later completed as expanded
coverage in exact-source full run 42185903001; the other T-items retain their
individual status below.

## 2026-11-06 — M06 all-configs matrix passed

All six profiles pass all 24 selected configurations: 144/144 configurations,
6,102 of 6,354 tests pass, 252 skip, and zero fail, crash or error. The final
MMU time-travel summary is `21b01d1737d0` and inventory is `70af47d388a1`.
Changes between the six recorded source commits are limited to these reports;
the kernel and CI code are identical. This closes the all-configs matrix
boundary. Expanded full LTP coverage is T13.

## 2026-11-05 — M06 MMU all-configs profile passed

At commit `287d9b7980be1`, the ordinary MMU control passes all 24 selected
configurations: 745 of 787 tests pass, 42 skip, and zero fail, crash or error.
Summary `3615675da115` and inventory `faaa8088b01a` bind the result. Five of
six profiles were complete at this checkpoint; the completed matrix is
recorded above.

## 2026-11-05 — M06 nommu-runner-tt all-configs profile passed

At commit `52a9334188ebe`, the NOMMU runner time-travel control passes all 24
selected configurations: 745 of 787 tests pass, 42 skip, and zero fail, crash
or error. Inventory `68185e7532d6` records time-travel support and the 100,000
userspace-iteration limit; summary is `d709ab404ddb`. Four of six profiles are
complete; two remain open.

## 2026-11-05 — M06 nommu-runner all-configs profile passed

At commit `cc673ecaec685`, the ordinary NOMMU runner control passes all 24
selected KUnit configurations: 745 of 787 tests pass, 42 skip, and zero fail,
crash or error. Summary `712fa61a0671` and inventory `19f36abfbff6` bind the
result. Three of six profiles are complete; three remain open.

## 2026-11-05 — M06 nommu-sas all-configs profile passed

At commit `7b8eb397dd784`, the SVM-disabled SAS control passes all 24 selected
KUnit configurations: 745 of 787 tests pass, 42 skip, and zero fail, crash or
error. Summary `bb8dea9b2073` and inventory `7989079daf94` bind the result to
the source and configuration inventory. Together with `svm-sas`, two of six
profiles are complete; four remain open.

## 2026-11-05 — M06 svm-sas all-configs profile passed

At commit `98f7db5c361af`, the corrected profile passes all 24 selected KUnit
configurations: 2,377 of 2,419 tests pass, 42 skip, and zero fail, crash or
error. Summary `e7dabfd096ea` and inventory `603d103422a2` bind the result to
the source, selected configurations, exclusions and ccache mode. The other
five profiles and remaining donor gates remain open.

## 2026-11-05 — M06 svm-sas matrix boot-policy correction

The initial all-configs attempt reproduced five COW and one SHARE fallback
failures in its first two configurations because this CI driver omitted the
opt-in `svm.region_cow=on` policy. The driver now selects that policy only for
the `svm-sas` profile. A focused rerun of the first configuration changes from
72/78 with six failures to 78/78 PASS. The formal profile PASS is recorded
above; this checkpoint remains the diagnostic and correction history.

## 2026-11-05 — M06 installed SAS runtime sub-gate passed

The M05 source-matched kernel and installed rootfs pass the bounded SAS gate
under both seccomp and zpoline v1. Each mode passes system 6/6, native rewrite
3/3 and low-memory SVM 7/7 checks; trampoline setup occurs only for zpoline.
This does not change the older unchanged 47-case core ELF result of 45/47 under
zpoline v1. The red-zone overwrite remains a known v1 constraint and zpoline
v2 remains T09. Other M06 donor-supported final-source gates remain open.

## 2026-11-05 — M05 source-matched UML userspace passed

Current Linux `256e1ee5481ee` and fixed private aports recipe `50d18161d7f9`
produce six verified musl APKs, twelve verified BusyBox APKs and a 1,430-file
source-bound payload (`89922da8795e`). The initial current-source KUnit run was
RED with six COW/SHARE failures because the CI did not select the new opt-in
private COW policy. Commit `256e1ee5481ee` adds `svm.region_cow=on` to SVM test
boots without changing the production default. The corrected run passes 1,063
tests, skips 63 and fails zero; required suites pass 11/11, 4/4, 17/17 and 6/6.
Installed UML userspace passes 256 checks, with one documented skip and no
failure, and the installed BusyBox rootfs passes 6/6. At this M05 checkpoint,
M06 final same-source regression and M07 pins remained; both later completed.

## 2026-11-05 — M05 / R05 private aports pin recovered

The clean private aports checkout and remote `main` agree at
`3392df3489eb5a48ad9ff40e7862c4306a46c721`; private recipe ancestor
`50d18161d7f9578492f2d9b35b7a6c8acba71265` is present. The repository's
recorded successful CI uses older Linux source pins and is not credited as a
test of integrated kernel `0870544bc932`. This is a source-inventory
checkpoint only; it was later superseded by the source-matched M05 PASS
checkpoint above.

## 2026-11-05 — H03 / M04 standard-rootfs primary runtime passed

Package `a75e0fc0bb5e` measures segments while recursion is still active and
aligns the census with the integrated narrow helper04 donor ABI. Buildroot's
standard `rootfs-cpio` path completes, including a 375-ELF FDPIC boundary PASS
and GREEN census selftest. Rootfs `da2dfd0154cb` boots with xipImage
`755911088de3`; all 13 configured KUnit suites pass and the installed primary
fixture reports 13 segments / 29624 bytes, `split-stack test OK`, RC 0 and the
explicit standard-rootfs PASS marker. This supersedes the RED checkpoint below
for the primary donor-scope fixture. The seven additional imported fixtures
remain build-verified; without old acceptance evidence, their complete runtime
stress set is not promoted into the initial gate. R04 stays Partial for final
regression/review, and T08/T11 remain deferred.

## 2026-11-05 — H03 / M04 matched runtime is RED

The fixed ARM package tuple boots in QEMU and all 13 configured KUnit suites
pass. Userspace does not: the primary split-stack fixture discovers 0 segments
and exits 1, fixtures 1 and 2 exit 0, fixture 3 exits 134, and the 180-second
run expires before the remaining fixtures complete. No
`H03_MATCHED_RUNTIME_PASS` marker is emitted. Package-build evidence remains
valid, but R04 runtime acceptance is still open.

## 2026-11-05 — H03 / M04 fixed-source package build passed

Kernel `0870544bc9`, Buildroot `4ff33150f0`, GCC `8eeecb776d`, binutils
`40b870df56`, and uClibc `f3c4a8cf6` form the current ARM package tuple.
`host-gcc-final` completes its plugin and uClibc relink hooks. The uClibc
omit-anchor gate scans 19 objects with zero findings, staging/target hashes
match, and all eight `shuplit-stack-tests` build and install. QEMU runtime is
still unverified, so R04 remains partial.

## 2026-11-05 — H03 / M04 rebased libc ABI build passed

Published uClibc `f3c4a8cf6` builds against integrated kernel `03565be54a2c`
without depending on deferred T11 entry-registration ops. The loader links
without an external bootstrap `memset`; the strict ABI checker accepts the
48-byte TCB and exact fork/clone5 object bytes and continuations. Its positive
case and all four source/object mutation rejection cases pass. This is the H03
source-build/ABI sub-gate; packaged runtime is still unverified.

## 2026-11-05 — H02 / M03 protected ARM matched runtime passed

Using exact fixed donor uClibc `2dacda89`, a static donor first completes its
validated readiness promotion. A new 4 KiB private anonymous mapping created
after that boundary is eligible for production ARM COW with
`svm.region_cow=on`: fork records one shared 4096-byte region, the child write
succeeds, and the parent still reads zero. The same run passes morestack and
halts normally. This closes H02 for initial scope; R03 remains partial for the
later final-source regression and pin gates.

## 2026-11-05 — H01 / M02 initial scope complete

The production ARM COW suite already on the integration branch covers shared
backing, native write break, last-owner reuse, MPU read-only enforcement,
history/stage rollback, refusal and split ownership. Combined with UML's full
`dup_mmap()` later-VMA failure, the ARM deterministic cleanup test, and the
helper05 shared-child runtime fixture, this satisfies H01 / M02 initial scope.
The current ARM KUnit run is 158/158 across 13 suites. Protected userspace COW
execution now passes under H02 using the exact fixed donor runtime. R02 stays
partial until final donor regression and final-source gates.

## 2026-11-05 — H01 / M02 deterministic partial-child cleanup passed

Commit `c931c946570d7` publishes a shared VMA into a child MM, rejects a later
VMA through the existing non-allocation `-EINVAL` path, and destroys the
partial child. The shared region usage and allocated-page count return to their
parent-only values. `arm_svm_table` passes 38/38; all 13 configured suites have
no failures, and the helper05 fixture remains green. This closes the
deterministic partial-child cleanup checkpoint without using deferred T03
allocation fault injection. H01 / M02 / R02 remains active for the remaining
ownership/COW boundary.

## 2026-11-05 — H01 / M02 helper05 shared-child checkpoint passed

The user approved the dynamic NPTL inherited-list repair as T12. A clone5 ABI
fixture bypassed only that deferred child handler and placed its observation
word in the loader region registered by helper05. On clean kernel `9d30e0b3`,
child and parent used the same address (`0x909e60b8`), the child wrote 2, and the
parent read 2 (`HELPER05_DYNAMIC_PASS`). All 13 configured KUnit suites passed.
This closes helper05 shared-child backing inside H01 / M02 / R02; broader
ownership, rollback and cleanup remain before R02 acceptance. The patched libc
used to bypass T12 is a fixture only and is not an integration change.

## 2026-11-05 — M04 helper05 producer corrected; M02 / R02 resumed

M01 / R01 helper inventory is complete. The common-MM portion of M02 / R02
reached its independent checkpoint. M03 / R03 donor-scope ARM fork, child
state, minimum rollback and single-exec cleanup is complete for the initial
scope. M04 / R04 uClibc commit `dc7aafe51` now presents helper05 with the exact
writable FDPIC PT_LOAD and the kernel accepts it. H01 / M02 subsequently
completed its initial scope, followed by the H02 / M03 protected runtime
checkpoint above. M02 / R02 overall remains partial for final-source
regression. The
checked-out integration parent is `652a54e3c9570fa6dbb9443d73b1daea884e0a04`.
Its UAPI declares helpers 01–03; UML defines their prctl path and
`uml_svm_root_prctl_test` contains source assertions for them. This tree has no
ARM `arch_svm_prctl` definition and no helper 04–0b declarations. The isolated
candidate `be3b251b` and test-only `ff804d4c` are in a separate local
integration worktree. `ff804d4c` is not an ancestor of that worktree's current
HEAD `a3301a6d`; its test result is not attributed to `652a54e3`.

## 2026-11-05 — M02 parent UML KUnit checkpoint

Parent kernel `652a54e3c9570fa6dbb9443d73b1daea884e0a04` built as UML with
`UML_NOMMU_SAS`, `UML_SVM_TABLE`, and both SVM table KUnit configs enabled.
The SVM-filtered boot reported `uml_svm_table` 8/8 and `svm_pagetable` 8/8,
including `svm_pagetable_range_rollback_test`; no failures or skips. Raw output
is `/tmp/svm-m02-kunit/svm-kunit.log`. After emitting both KTAP summaries, UML
panicked because this direct boot had no root filesystem; this does not change
the completed KUnit results. These suites cover table ownership, usercopy,
mapping and page-table range rollback. They do not test fork rollback, shared
child backing, ARM helper05, or userspace fork/write; M02 remains open.

The current error path is split across two levels: `mm/nommu.c::svm_dup_vma()`
releases an unpublished private region, VMA iterator reservation and VMA object
when child page-table mapping fails; if a later VMA fails after earlier child
VMAs were published, `kernel/fork.c::dup_mm()` tears down the partial child mm
through `mmput()`. The 8/8 KUnit result verifies page-table range rollback but
does not execute that full child-mm teardown. A deterministic, non-allocation-
fault test of that path remains required for M02.

For shared VMAs, the same source path retains `vma->vm_region` and increments
`vm_usage` only after the child's page-table map succeeds (`mm/nommu.c`,
`svm_dup_vma()`); region release decrements that reference in
`__put_nommu_region()`. The new userspace case exercises this observable
parent/child sharing when run on the SVM runtime, but its host runs do not prove
the kernel path.

The partial-child rollback source path was traced through teardown: a later
`svm_dup_vma()` error returns through `dup_mm()`'s `mmput()`, then
`exit_mmap()` unmaps each published child VMA and `delete_vma()` releases its
region reference with `put_nommu_region()`. `svm_vma_unmap()` documents that
unmapping an existing VMA range cannot allocate or fail. This closes the
source-review portion of common-MM rollback, but no executed test yet forces a
later non-allocation fork failure after an earlier child VMA was published.

The parent userspace fixture now adds a `MAP_SHARED|MAP_ANONYMOUS` fork case
to `nommu_svm_process_test.c`. Host GCC `-Wall -Wextra -Werror` built and ran
the complete fixture successfully (5/5). Separate host static-pie and
dynamic-pie builds matching the integration script also passed 5/5 each,
including private isolation, shared backing, exec and `posix_spawn`. These
validate test logic only; the SVM NOMMU kernel/libc runtime has not run this
binary.

## 2026-11-04 21:33 JST — ARM candidate storage gate checkpoint

On isolated candidate `be3b251b` plus test-only commit `ff804d4c`, the ARM
storage KUnit suites pass 153/153, including signal-GOT 10/10. The correction
checks that fresh-exec mappings have no inherited-source aliases; ARM creates
an empty allocator object by design. The full raw MPU gate remains failed at
the clone refusal sequence before its pass marker. This does not validate ARM
helper05: the ARM backend does not advertise `share_regions`, and parent/child shared-write,
clear and fork-cleanup behavior still need a matched ARM producer/runtime test.


| Gate / component | Purpose and dependency | Architecture and userspace | Evidence and remaining boundary |
| --- | --- | --- | --- |
| R01 donor / ABI | Map SVM default, SVM carry, SWMMU, helper 01–0b, and fixed dependencies | UML and ARM; GCC/plugin, libc, Buildroot, musl, aports, LTP | **Complete for initial scope.** Backend/error/caller mapping covers the fixed donors; candidate ops 6/7 are absent and remain T11. H02 proves donor-scope runtime without T11. H06 publishes Linux `03956d04`, Buildroot `4ff33150`, GCC `8eeecb77`, binutils `40b870df`, uClibc `f3c4a8cf` and aports `50d18161` (musl 1.2.6-r12) in parent `5c9cb09d`; fresh-clone resolution passes. |
| R02 common MM | Carry donor MM behavior with minimum ownership, cleanup, lifecycle | Common kernel; UML and ARM | **Complete for initial scope.** H01/M02 ownership, cleanup, helper05, rollback and production COW evidence passes; M06 confirms the final source and H06 publishes it. T03 and T12 are deferred. |
| R03 ARM runtime | Preserve donor-supported fork, child state, MPU, PA/TLS/frame and exec cleanup; depends on R02 | ARM kernel plus uClibc/Buildroot | **Complete for initial scope.** H02/M03 readiness/fork, KUnit, isolation, morestack, production COW, minimum rollback and single-exec cleanup pass; M06 confirms the final source and H06 publishes it. T04 and T12 remain deferred. |
| R04 ABI/toolchain | Connect existing SVM helpers, compiler and loader; depends on R01/R03 | ARM GCC/binutils/plugin/uClibc; UML host GCC/plugin/musl | **Complete for initial scope.** The fixed package tuple completes final-GCC install, plugin rebuild and uClibc relink. The strict build gate reports 19 objects, zero findings, and all eight fixtures build/install. A standard Buildroot rootfs boots; 13 KUnit suites and the installed primary split-stack fixture pass with 13 active segments / 29624 bytes. The other seven imported fixtures are build evidence, not an initial all-runtime gate. Existing linker/plugin warnings remain limitations. Legacy helper04 stays narrow; T08 and T11 are deferred. |
| R05 userspace | Build and run matched kernel, libc/loader, package and applications; depends on R03/R04 | ARM Buildroot/uClibc; UML aports/musl | **Complete for initial scope.** ARM package/rootfs and selected installed runtime pass. Linux with recipe `50d18161d7f9` passes verified APK generation, payload round-trip, KUnit, 256 installed userspace checks plus one documented skip, and rootfs 6/6. M06 preserves the evidence and H06 publishes the tested pins. |
| R06 donor regression | Run donor-supported tests against final sources; depends on R02–R05 | UML, ARM, LTP and application tests | **M06 initial scope complete.** Installed SAS passes both modes, the all-configs matrix passes 144/144, focused LTP passes 3/3 with 102 assertions, and applications pass netperf 30/30, iperf3 4/4, lmbench 26/26 and nginx 32/32 across both modes. Final source coverage is proven by an empty ARM/kernel/UAPI/plugin implementation diff from H03. Expanded selected full LTP is complete as T13: 1,477/1,477 labels pass in each mode; the 75 legacy exclusions remain explicit. Unchanged zpoline v1 core remains known-limited at 45/47; v2 is T09. |
| R07 review/pins | Review changes, source mapping and reproducible pins; depends on R01–R06 | All repositories | **Open.** Exact tested pins, remote refs and automated diff checks are recorded. The user will visually review the integration and then decide how to clean the commit history. Existing H06/M13 pin and fresh-clone evidence remains valid, but R07 is not complete until that review and directed cleanup are resolved. |
The planned architecture and current feature state above refer to TODOs by
number. Their status, dependency, and completion evidence are maintained only
in [REMAINING-WORK.md](REMAINING-WORK.md#authoritative-todo-register).

## Donor origin

- SWMMU: the completed initial cycle compared `feature-swmmu-nommu` with
  `swmmu-nommu-exp`. T15 fixes the current donor at
  `swmmu-nommu-exp@b3abfa58b430`; this is the common-MM/UML software-MM path.
  The nine later commits through `2555127db3f8` are audited historical input,
  not part of the fixed donor. The cited
  allocation-failure injection in mm/tests/nommu_swmmu_kunit.c lines 35–41 is
  assigned to T03 because it is excluded from initial integration.
- SVM: ARM MPU, SVM prctl helpers, ARM runtime/fork state, FDPIC userspace path.
  T14 fixes the comparison donor at
  `fumiagent/svm/2026-11@ac798295f439`. Its additional sigframe ledger patch
  was not copied because the integrated implementation already contains the
  intended overflow/fork/cleanup behavior and stricter exact-return removal.
- SVM default exposes helper commands65–75; SVM carry retains the eleven operations
  under namespaced helper01–0b. Fixed SWMMU has no SVM prctl helper ABI; its
  software-MM behavior and tests are mapped separately. See the R01 dependency audit.
- Both families contain fork/COW-related behavior, but their contracts and test
  scope are not interchangeable.
- Neither fixed kernel donor contains the new dual-range helper04 ABI (T08).
