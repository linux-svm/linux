# SVM integration: remaining work and completion criteria


```mermaid
flowchart LR
  DONE["Complete<br/>T13-T17 T20 T23"]
  CURRENT["Current<br/>T18 T21 T24 T56"]
  WAIT["Not yet / deferred<br/>T01-T12 T19 T22 T25-T55 T57"]
  T17["T17 donor TODO inventory"] --> T24
  T20 --> T24
  T20 --> T18
  T21["T21 public aports/APK repo"] --> T24
  T20["T20 LTP Release lifecycle"]
  T24 --> R07["R07 review evidence"]
  classDef complete fill:#dcfce7,stroke:#15803d,color:#14532d
  classDef active fill:#dbeafe,stroke:#1d4ed8,color:#1e3a8a,stroke-width:3px
  classDef pending fill:#f3e8ff,stroke:#7e22ce,color:#581c87
  class DONE,T20 complete
  class CURRENT,T18,T21,T24 active
  class WAIT,R07 pending
```

## Authoritative TODO register

This is the only authoritative T-number status list. Other reports link here
and may mention a T-number only as evidence or a dependency. Status values mean:
**Complete** has recorded evidence, **Current** is in the active ordered cycle,
and **Not yet** is deferred or waiting for its dependency.

The GitHub Issue #4 report's collapsed “Coverage limits” section maps to this
register: the 75 legacy LTP exclusions are explicit under T13; non-SVM legacy
LTP profiles and remaining workload/profile parity are T24; ARM storage/carry
controls do not establish integrated ARM userspace runtime (T18), and local
interactive ARM shell access is T56. A green report covers only its listed
gates.

Issue #4's latest published integration report is run 42185903001, dated
2026-11-06, and it passed. Later source-branch Actions attempts recorded in
T18 failed before job creation, so they do not show an issue-comment
authentication failure. The integrated workflows now live in
`envzhu/svm-private-linux`, while the report publisher targets
`thehajime/linux-private` and currently uses the workflow's `GITHUB_TOKEN`.
That token is scoped to the repository running the workflow, so cross-repo
Issue #4 publication from the child repository is not established. T57 tracks
the missing cross-repository report path; report rendering/unit tests passing
does not prove that remote comment publication works.

| ID | Status | Work | Dependency / completion evidence |
| --- | --- | --- | --- |
| T01 | Not yet | High-load concurrent children | Follow-up stress; outside initial donor acceptance. |
| T02 | Not yet | Long-duration stress | Follow-up stress; outside initial donor acceptance. |
| T03 | Not yet | Expanded allocation-failure injection | Includes old SWMMU KUnit fault injection; explicitly deferred. |
| T04 | Not yet | Repeated/multiple exec stress | Minimum single-exec lifecycle is already in initial scope. |
| T05 | Not yet | Protected SVM thread and `CLONE_VM` semantics | No complete donor contract. |
| T06 | Not yet | Borrowed-MM users | Integration-discovered safety follow-up. |
| T07 | Not yet | Complex DSO graphs | No old completion gate identified. |
| T08 | Not yet | Dual-range helper04 producer ABI | New ABI absent from fixed donors. |
| T09 | Not yet | zpoline v2 | v1 retains its recorded red-zone constraint. |
| T10 | Not yet | Performance measurement and improvement | High-priority follow-up; not an initial correctness gate. |
| T11 | Not yet | Candidate helper07 fork-entry ABI and producers | Ops 6/7 absent from fixed donors. |
| T12 | Not yet | Dynamic NPTL inherited-list repair | Follow-up; no fixed-donor repair contract found. |
| T13 | Complete | Full SVM LTP syscall inventory | Exact kernel `4e24bcbf2e48` and public LTP release `de723938a518`; official pinned Kirk + Docker UML runs launched concurrently as the workflow does. Seccomp batch size 64: 1,477/1,477 selected labels, 4,240 pass, 1,217 skip, zero fail/broken/warning/crash; zpoline batch size 32: 1,477/1,477, 4,239 pass, 1,218 skip, zero fail/broken/warning/crash. Both shut down and cleaned up normally. Transient failed batches were retried successfully by the runner. The 75-label legacy exclusion list remains explicit; this closes the agreed selected inventory, not those exclusions. Evidence: `/nvme/svm/work/codex/ci-parity-evidence/t13-exacthead-4e24-parallel-b64-b32/`. |
| T14 | Complete | SVM donor refresh and Linus v7.4-rc1 rebase | The published `svm-integration-7.4` head `9803c3ae1120` is based on official v7.4-rc1 `6628e7d4c6b2`; current `ci/svm` validation head `4e24bcbf2e48` descends from it. The isolated 106-commit rebase/range-diff and kernel-gate evidence remain recorded in history. Default-branch change remains separate T19; no Actions workflow was dispatched. |
| T15 | Complete | SWMMU implementation donor refresh to `swmmu-nommu-exp` | Implementation donor fixed at `b3abfa58b430`; the previously omitted donor documentation is restored under T17. |
| T16 | Complete | Scoped self-hosted `ci/svm` foundation | Exact-source run 42185903001; full old-CI parity remains T24. |
| T17 | Complete | Inventory old SWMMU/SVM TODOs and documentation | Five `Documentation/mm/swmmu*.rst` pages are restored. The authoritative old SWMMU index is `ci/uml-nommu:AGENTS.md`; its open items and the old SVM source TODOs are mapped below. |
| T18 | Current | Run v7.4-rc1 NOMMU kselftests in every supported profile | Fresh local evidence passes all six UML profiles. The five control profiles retain their normal MMU/NOMMU expectations. `svm-sas` runs byte-identical v7.4-rc1 sources and records two exact expected deviations where SVM deliberately extends NOMMU (`MAP_FIXED` and writable private-file growth); every other result is enforced. `svm-full.yml` wires the same two upstream ARM tests to a kernel built from the integrated source. Local QEMU on source `3aa742a2d082` completed all 14 TAP rows: 12 pass and exactly the two classified SVM extensions differ; the rootfs is hash-verified but is only a carry userspace harness. Dispatch `42352574574` ended `startup_failure` before any job was created. The actual default branch `fumiagent/svm/main` at `198775b3fa5fb51d9772865bd05b62fbea580b98` lacks `.github/workflows/svm-full.yml`; manual dispatch therefore remains unavailable there. Earlier push run `42136925947` on commit `600373967d1e` created eight jobs before cancellation after about six minutes; no result is counted as a pass. Push runs `42354346862` and `42354701074` attached to synthetic GitHub workflow ID `410171872` (`BuildFailed`, empty name, deleted state), each with zero jobs and no logs. A temporary 17-line self-hosted smoke workflow on run `42355276438` also attached to the same synthetic ID and produced zero jobs. This shows the failure occurs before runner scheduling and is not specific to `svm-full.yml`; it points to repository Actions workflow registration/backend state, although GitHub has provided no root-cause diagnostic. The pushed `svm-full.yml` blob matches local SHA `63b263069cf1aeea06a5b6d24448ab2568937a59` and passes actionlint with the private runner labels configured. Push triggering is limited to kernel, workflow, aports and NOMMU selftest changes and tests `$GITHUB_SHA`; the temporary smoke workflow has been removed. `nommu_mremap_test` compilation emits `SVM-SITES-GAP:STACK_NONADDRESSABLE` warnings for its local `params[]` accesses; track them under T45. T18 remains Current pending a real Actions run and resolution of the repository-level startup failure. Evidence: UML `/nvme/svm/work/codex/ci-parity-evidence/t18-controls`; ARM `/tmp/svm-t18-arm-ci-output-20261107/`; [dispatch run 42352574574](https://github.com/envzhu/svm-private-linux/actions/runs/42352574574), [push runs 42354346862](https://github.com/envzhu/svm-private-linux/actions/runs/42354346862), [42354701074](https://github.com/envzhu/svm-private-linux/actions/runs/42354701074), [smoke run 42355276438](https://github.com/envzhu/svm-private-linux/actions/runs/42355276438), [earlier successful job creation before cancellation 42136925947](https://github.com/envzhu/svm-private-linux/actions/runs/42136925947). |
| T19 | Not yet | Register manual dispatch/default-branch workflow | The actual default branch `fumiagent/svm/main` at `198775b3fa5f` lacks `.github/workflows/svm-full.yml`; manual dispatch from that branch remains unavailable. Current T18 validation uses the restored path-filtered push trigger on `ci/svm`; default branch remains unchanged. |
| T20 | Complete | Publish and consume immutable LTP Release payloads | Public [`thehajime/ltp:svm-integration-7.4`](https://github.com/thehajime/ltp/compare/hajime/ltp-mmu-native-fixes...de723938a518ea72fb84e2f85b47bfc8508a097c) reaches `de723938`. Source composition includes generic NOMMU/uClibc adaptations from old `974df24a` (`e1c241d6`) and the `mseal01` follow-up (`a9e03a04`). The public verifier enforces 1,552 labels and architecture-specific SVM ELF note/interpreter. Exact-source x86_64 and ARM producers pass; each archive has 1,634 entries and 1,617 verified ELF files. Both immutable release payloads are published with matching archive, manifest and checksum digests. The Linux consumer verifies the release, UAPI, labels and ELF payload; exact integrated x86_64 runtime on kernel `4e24bcbf2e48` passes 1,477/1,477 selected labels in seccomp and zpoline. The 75 legacy exclusions remain explicit. ARM integrated-kernel runtime is separate follow-up T18/T24; GitHub Actions/Pages dispatch was not performed. |
| T21 | Current | Publish signed APK repository from public `thehajime/aports` | [Public branch](https://github.com/thehajime/aports/compare/nommu-uml-master-swmmu...svm-integration-7.4) now reaches `51647a104a7`: stage 1 carries the source-matched SVM musl/BusyBox profile, and stage 2 adds a shared SVM package profile plus zlib, libcap, GMP, PCRE and ncurses. The zlib, libcap, GMP, PCRE and ncurses static libraries and fixtures build with the fixed GCC 14.2 plugin/sysroot; the v7.4-rc1 SVM UML guest passes zlib compression, expansion and 4,096-byte content equality; libcap passes capability-text round-trip; GMP passes 4,096-bit arithmetic and hexadecimal round-trip; PCRE passes a three-capture regular-expression match; ncurses passes an instrumented shared-library load and version query. Evidence: `/nvme/svm/work/codex/aports-build/{zlib,libcap,gmp,pcre,ncurses}-svm`. A bounded [41-file inventory](https://github.com/thehajime/aports-svm-private/compare/review/r07-swmmu-packages-donor...review/r07-svm-integration-packages) identifies the broader set. Port/validate `apk-tools`, `coreutils`, `emacs`, `nginx`, `openssl`, `python3` and `zsh`; build the zlib, libcap, GMP, PCRE and ncurses APKs through the release producer, publish signed Release/APKINDEX, resolve zsh module pointer identity through T45; then update the parent `aports` submodule to the tested public pin. |
| T22 | Not yet | Restore immutable UML image publisher | Initial package is `ghcr.io/thehajime/uml-svm`; digest/provenance gates required. |
| T23 | Complete | Move runner workspaces and cache to local NVMe Btrfs | Canary and full run passed; reboot persistence remains an operational check. |
| T24 | Current | Restore old CI profile and report parity | Local TAP runtime is verified: iperf 4/4 directions, netperf 30/30 cases and nginx 32/32 cells pass across seccomp/zpoline. Eight legacy UML control rows, native and two integrated `svm-sas` rows have source-bound normalized getpid output; TT virtual-clock values are retained but excluded from performance comparison. Native getpid passes 10,000 raw calls at 173 nsec average. The fixed lmbench source `2c954d3` passes the complete old native fork+vfork inventory (16/16) and feeds both latency and bandwidth PNGs; SVM retains 13/13 per mode. Fresh signed control rootfs builds now include ordinary lmbench: all five control kernels and eight report rows pass locally. MMU rows pass 16/16 including fork and vfork; plain NOMMU rows pass the applicable vfork inventory 13/13. The two TT rows are retained but excluded from performance comparison. The SVM evidence enforces its shared seccomp plus zpoline-trampoline contract. Nginx records `wrk` throughput/latency and locally renders all four worker PNGs, bringing the implemented gnuplot set to eight. The report keeps the primary gate result visible and collapses the long runtime/profile, LTP and workload tables under one summary. Old C9 previous-report deltas are restored for comparable getpid/lmbench/network/nginx measurements, gates and LTP counts. Each run stores an immutable snapshot and advances `latest` monotonically; absent/unrun samples are explicitly non-comparable. The restored shell-tool tests verify the complete native lmbench driver, failure propagation, shell-owned gnuplot execution and snapshot publication. Exact-source MMU and NOMMU-runner controls build with SMP and `NR_CPUS=8`; their existing CPU=1 selftests and complete 16/16 or 13/13 lmbench inventories pass in both ptrace and seccomp modes. Their rootfs images contain source-pinned ordinary nginx/OpenSSL payloads; version, hash and ELF-note gates prove they are plain control binaries, and the existing CPU=1 regression remains green with those images. The normal MMU and forkless `SO_REUSEPORT` plain NOMMU control nginx matrices each pass 48/48 local TAP cells across CPU 1/4/8, workers 1/4/8/16 and connections 1/4/8/16, with exact process/CPU counts and normal shutdown. Pinned ordinary native netperf 2.7.1 and iperf3 3.21 now build and pass ELF/version provenance checks. The workflow passes pinned source and binary hashes into the Pages report as a separate build-only row; runtime is explicitly not claimed. The report snapshot is schema 4 and accepts schema-3 previous snapshots. Native tools now run over an isolated two-namespace veth pair: the exact 10-second driver passes all 15 netperf cases and iperf3 in both directions, with traffic verified on both veth interfaces and normal cleanup. CI wiring is implemented locally; GitHub Actions and Pages publication remain unrun. Native nginx now builds the pinned host x86_64 binary and passes HTTP plus certificate-verified HTTPS over isolated veth; its default 3-second 1/4/8/16 worker × 1/4/8/16 connection matrix passes 16/16 with 346,510,592 observed veth bytes and normal cleanup. Workflow/report wiring is implemented locally but has not run in GitHub Actions. ARM getpid and remaining per-profile workloads stay open. TT and SAS/SWMMU profiles remain CPU=1. Old C4 network measurements used loopback; the new veth test validates real namespace traffic, but full comparable native workload/report history is still pending. |
| T25 | Not yet | SWMMU default-off fork and transactional migration | Imported from SWMMU K1; separate user VA from backing without partial-MM failure states. |
| T26 | Not yet | SWMMU final mode ABI, non-SAS and SMP rules | Imported from SWMMU K2/K8; includes concurrent interception, signals and mapping changes. |
| T27 | Not yet | Remaining SWMMU correctness gaps | Imported from SWMMU K3; user-copy, mappings, signals, nonlocal control flow and generated accesses. |
| T28 | Not yet | Abrupt UML child/device cleanup | Imported from SWMMU K4; avoid sleeping in the `last_ditch_exit()` signal path. |
| T29 | Not yet | Intermittent bind04 usermodehelper fault | Imported from SWMMU K5; retain until reproduced or ruled out. |
| T30 | Not yet | Replace the GOTPCRELX `--no-relax` workaround | Imported from SWMMU K6; requires a validated upstream binutils fix. |
| T31 | Not yet | LKL virtio and matched network comparison | Imported from SWMMU K7 and old test T5; corrected RX and comparable UML/LKL data required. |
| T32 | Not yet | UML upstream submission preparation | Imported from SWMMU K11; public patch exports, selftest style and MAINTAINERS review. |
| T33 | Not yet | Upstream NOMMU contiguous-free fix | Imported from SWMMU K12; rebase and retain reproducer/results. |
| T34 | Not yet | General file-backed/shared/device mappings | Imported from SWMMU K13; includes partial `mprotect()` and executable permissions. |
| T35 | Not yet | Transactional remap extensions | Imported from SWMMU K14; occupied-target `MREMAP_FIXED` and separate `MREMAP_DONTUNMAP` assessment. Expanded fault injection remains T03. |
| T36 | Not yet | Historical NOMMU teardown panic | Imported from SWMMU K15; reproduce the complete 20-iteration workload and assess the Maple correction. |
| T37 | Not yet | UML `.lbss` upstream preparation | Imported from SWMMU K16; validate static/dynamic builds against current `uml/next`. |
| T38 | Not yet | Historical nginx worker fault | Imported from SWMMU K17; reproduce or rule out the SAS/SWMMU `ngx_pcalloc` fault. |
| T39 | Not yet | Kirk runtime fixes upstream series | Imported from old SWMMU test T3; separate submission task. |
| T40 | Not yet | LKL threaded-client teardown | Imported from old SWMMU test T13; iperf3 host-thread teardown follow-up. |
| T41 | Not yet | Share NOMMU detection helpers | Imported from old SWMMU test T9. |
| T42 | Not yet | Network offload, RX correctness and userspace provenance | Imported from old SWMMU test T15. |
| T43 | Not yet | IPv6 BIG TCP validation | Imported from old SWMMU test T16; deferred until required host/guest source changes exist. |
| T44 | Not yet | Netperf enlarged-buffer delay diagnosis | Imported from old SWMMU test T20; collect CPU, syscall, socket and vector evidence first. |
| T45 | Not yet | Compiler coverage for generated and retained addresses | Imported from SWMMU P1 and aports TODO; stack probes, late RTL, spills, atomics, vectors, inline assembly and address-bearing static initializers. The ARM upstream `nommu_mremap_test` build also reports `SVM-SITES-GAP:STACK_NONADDRESSABLE` for accesses to its local `params[]`; this is recorded as an unresolved compiler diagnostic, while the selftest runtime still completes. The T21 zsh core passes, but loading `zsh/pcre` retains a raw static function pointer and panics the SVM UML guest; package publication waits for this fix. |
| T46 | Not yet | Production compiler access policy | Imported from SWMMU P2; define correctness fallback versus proven native-access optimization. |
| T47 | Not yet | Emacs GUI and native JIT | Imported from SWMMU U7; terminal/batch acceptance remains historical evidence. |
| T48 | Not yet | User installation and package compatibility models | Imported from SWMMU U9; host `apk --root`, disposable Alpine and direct container paths. |
| T49 | Not yet | Shared plain/SWMMU userspace package set | Imported from SWMMU U10; prove loader, TLS, signal, mapping and forkless compatibility. |
| T50 | Not yet | UML kernel APK publication | Imported from SWMMU U11; matching modules/config/provenance and host launch selection. |
| T51 | Not yet | Paged SWMMU `brk()` policy | Imported from SWMMU U12; implement or document an allocator configuration that does not need it. |
| T52 | Not yet | ARM SVM exclusive/table-branch instruction emulation | Imported from old SVM `arch/arm/mm/svm_fault.c`; LDREX/STREX/LDAEX/STREL/TBB/TBH/CLREX remain unsupported. VLDR/VSTR is explicitly not planned. |
| T53 | Not yet | Option E multigeneration fork address translation | Old SVM project `ef3db2070c85:tmp/option-e-todo.md`; first fix fork1 VMA propagation, then compose ancestor→parent and parent→child deltas, add multigeneration tests and pass review before cherry-pick. Distinct from T06 borrowed-MM safety and T07 DSO graph coverage. |
| T54 | Not yet | Convert legacy ARM SVM fixtures into KUnit/kselftest | Port and review `arch/arm/mm/svm_fault.c`, `mm/svm/svm-fixture.c`, `drivers/misc/svm-fork-vma-fixture.c`, and relevant `arch/arm/Kconfig` test definitions from `fumiagent/svm/2026-10`; follow-up work. |
| T55 | Not yet | Reduce changes to generic `mm/` code | Move SVM-specific behavior behind SVM-owned hooks/callbacks where practical, including `mm/nommu.c` touchpoints; preserve behavior and add focused tests. |
| T56 | Current | Provide repeatable interactive local ARM SVM shell | Document and verify ARM QEMU shell access using the SVM-tagged rootfs; complete after shell entry/exit and tests pass on integrated source. UML run mode is documented. |
| T57 | Not yet | Publish integration reports from the single source branch to Issue #4 | Choose a parent-hosted workflow or an explicitly scoped GitHub App token with `issues: write` on `thehajime/linux-private`; bind the Actions run lookup to its actual repository and verify an end-to-end comment. Depends on the cross-repository credential/workflow decision. |

### T17 donor TODO mapping and exclusions

The old SWMMU authoritative index is
`ci/uml-nommu@3591790bf7dd:AGENTS.md`, not the
`feature-swmmu-nommu` branch tip. Completed entries in that file remain
historical evidence and are not reopened. The open entries map as follows:

The index was re-read from exact commit
`3591790bf7ddb40d6d87d219deed97b464d0bd34` on 2026-11-07. Its content
SHA-256 is `3c8edf4d3565673a76a8969a1abbed8078063c8c2f5cedc5928da9999f01a643`.
All 35 unchecked IDs are covered by the table below. A repository-wide
documentation scan also confirms that every integration label from T01 through
T53 is registered in the status table above; no referenced Txx label exists
only in a secondary document.

| Donor IDs | Integration TODO |
| --- | --- |
| K1 | T25 |
| K2, K8 | T26; zpoline rewrite also remains T09 |
| K3 | T27; specific mapping and compiler parts are T34, T45 and T46 |
| K4-K7 | T28-T31 |
| K11-K17 | T32-T38 |
| old test T1 | T20 external LTP payload and its upstream-ready branch set |
| old test T3, T5, T9, T13, T15, T16, T20 | T39, T31, T41, T40, T42, T43, T44 |
| P1, P2 | T45, T46 |
| U2 | T21; public aports integration and later upstream preparation |
| U7, U9-U12 | T47-T51 |
| C2 | This register's maintenance rule |
| C7 | T32 documentation/upstream preparation |
| C9, C10 | T24 report deltas and T22/T24 image/report pipeline boundaries |

The old SVM kernel refs through `fumiagent/svm/2026-11@ac798295f439` contain no
project `AGENTS.md`; generic upstream TODO files are not SVM integration work.
The separate old SVM project repository at
`fumiagent/svm/2026-10-v7.3@ef3db2070c85` does contain root and plugin
`AGENTS.md` files. They provide project/build/board and compiler-plugin test
instructions, not kernel integration TODO lists. Its tracked
`tmp/option-e-todo.md` records the fork1 VMA-propagation prerequisite and an
ancestor-delta composition bug for multigeneration forks; these are registered
as T53 and remain deferred. The source repository was read-only during this
audit.
The aports donor TODOs map to T21 (package/upstream work), T45 (generated
stack probes), T26 (UML SMP), and T47 (terminal package follow-ups). The old
SVM kernel refs contain no donor-specific `AGENTS.md`. Their source comments map the
VA free-list best-fit/churn work in `mm/svm/svm-pagetable.c` to performance
follow-up T10, and the remaining instruction-emulator work in
`arch/arm/mm/svm_fault.c` to T52. Completed LDRD/STRD and LDM/STM entries are
not reopened; VLDR/VSTR is recorded as not planned rather than as an active
TODO.

## Current status — 2026-11-09

UML **100%**, ARM MPU **100%**, and R01–R06 acceptance **6/7**. R07 remains
open for user visual review and the subsequent history-cleanup direction. Percentages count
integration checkpoints, not time or individual test count.

M06 final regression closes checkpoint 9 in both lanes. H06/M13 parent commit
`5c9cb09de16c` and its fresh-clone verification close checkpoint 10. Both lanes
are 10/10 for initial scope. High-load concurrency,
long stress and broad allocation-failure injection remain T01–T03 and do not
count as incomplete initial-scope checkpoints.

The status table above is authoritative. As of this checkpoint, T13–T17, T20
and T23 are complete; T18, T21, T24 and T56 are current; T19 and T22 await
their separate prerequisites; T01–T12, T25–T55 and T57 remain deferred
follow-up work. T56 is current for interactive ARM shell access; Issue #4
cross-repository publication is T57 and remains unverified.
The completed T14 rebase uses Linus v7.4-rc1, T15 fixes the refreshed SWMMU
donor, and T16 provides the scoped private CI foundation. T13's final
workflow-concurrent seccomp/zpoline batches each pass 1,477 selected labels
with zero fail/broken/warning/crash and normal cleanup. The 75 legacy LTP
exclusions remain explicit. The immutable x86_64 and ARM LTP Release lifecycle
is complete under T20; ARM integrated-kernel execution remains open under
T18/T24. T23 validates the NVMe-backed runner workspaces. No default-branch
change or Actions storage/artifact policy change is included.

Earlier run IDs, transient guest exits, and the separate all-config versus
aggregate KUnit scopes remain in the dated history below; they are not current
status summaries.

History cleanup is split by repository: kernel Codex-Logs removal is published
and verified; the Obsidian removal remains pending because one historical
commit needed for a complete path audit is unavailable.

Initial integration carries forward donor-supported behavior plus minimum
ownership, failure cleanup and lifecycle needed on the common kernel.
Additional stress, broad fault injection and new ABI work are T-items. See the
[adoption matrix](FEATURE-ADOPTION-MATRIX.md) and
[integration history](INTEGRATION-HISTORY.md).

## Donor provenance and initial scope

| Item | SVM provenance | SWMMU provenance | Initial integration / TODO |
| --- | --- | --- | --- |
| Basic fork/child | SVM carry has ARM fork/runtime paths. This does not prove all current protected-ARM contracts existed. | SWMMU provides its UML software-MM path. | Preserve donor-supported behavior on each backend. |
| Multiple children | Fork/child exists; high concurrency target not established. | Fork/child exists; high concurrency target not established. | Donor-supported bounded scope. |
| High-load concurrent children | No matching donor acceptance target identified. | No matching donor acceptance target identified. | T01. |
| Long-duration stress | No matching donor acceptance target identified. | No matching donor acceptance target identified. | T02. |
| Allocation-failure injection | Not identified as an SVM donor contract. | Present in nommu_swmmu_kunit.c lines 35–41. | T03 by explicit scope decision; excluded from initial acceptance. |
| Minimum fork-failure rollback | Donor cleanup exists; exhaustive common-MM transaction rollback is not established. | Donor cleanup exists; exhaustive equivalence is not established. | Required minimum safety: no parent corruption, partial child publication, or leaked child resources. |
| Registration/state cleanup on exec | SVM registry/runtime state. | Mapping teardown is separate; no equivalent SVM registry ABI. | Release adopted SVM state; preserve normal SWMMU teardown. |
| Repeated exec stress | No matching donor acceptance target identified. | No matching donor acceptance target identified. | T04. |
| Threads / CLONE_VM | Related ABI exists; protected ARM semantics not established as complete. | Generic shared-MM behavior exists; not equivalent to protected ARM SVM. | T05: explicitly unsupported and safely rejected initially. |
| Borrowed-MM users | No donor acceptance contract identified. | No donor acceptance contract identified. | T06. |
| Complex DSO graph | FDPIC DSO path exists; complex graph gate not established. | No equivalent SVM loader contract. | T07. |
| Dual-range helper04 ABI | Absent from fixed SVM donors. | Absent from SWMMU donor. | T08, follow-up only. |
| Helper07 fork-entry registration ABI (ops 6/7) | Absent from fixed SVM donors. | No SVM prctl ABI in SWMMU donor. | T11, follow-up only; initial donor-scope fork must not depend on it. |
| Dynamic NPTL inherited-list repair | No fixed-donor repair contract or old acceptance result located. | No equivalent protected ARM NPTL contract. | T12, approved follow-up; excluded from initial acceptance. |
| Full LTP syscall inventory | Added during this integration; no older complete full-suite acceptance contract identified. The history explicitly distinguishes it from the donor three-case focused runtime. | No equivalent ARM donor gate identified. | T13 expanded coverage; excluded from initial acceptance. |

The SWMMU allocation-failure reference is
[the cited KUnit source](https://github.com/thehajime/linux-private/blob/swmmu-nommu-exp/mm/tests/nommu_swmmu_kunit.c#L35-L41).
“Regression test” means a test that checks an existing function still works.

## Remaining gates

| Gate | Current evidence | Initial-scope completion condition |
| --- | --- | --- |
| R01 | Donor/helper source audits exist. The fixed carry SDK remains `ef3db207` with kernel `cc652baa` and uClibc `2dacda89`. The current package tuple is fixed at kernel `0870544bc9`, Buildroot `4ff33150f0`, GCC `8eeecb776d`, binutils `40b870df56`, and uClibc `f3c4a8cf6`; package build and selected standard-rootfs runtime now pass. | Map every adopted donor feature/helper and bind callers/tests to immutable kernel, libc and toolchain source SHAs. |
| R02 | **Complete for initial scope.** H01/M02 ownership, rollback, helper05 and production COW evidence passes; M06 confirms final-source coverage and H06 publishes it. | T03 and T12 remain excluded follow-up items. |
| R03 | **Complete for initial scope.** H02/M03 readiness/fork, KUnit, isolation, morestack, production COW, minimum rollback and single-exec cleanup pass; M06 confirms final-source coverage and H06 publishes it. | T04 and T12 remain deferred. |
| R04 | **Complete for initial scope.** The immutable ARM package tuple completes final-GCC install, plugin rebuild, strict uClibc checks, fixture builds, standard-rootfs boot, 13 KUnit suites and the installed primary fixture. M06 confirms final-source coverage and H06 publishes the tuple. | Preserve the seven additional fixtures as build evidence because no old all-runtime acceptance was found. T08 and T11 remain deferred. |
| R05 | **Complete for initial scope.** ARM Buildroot/uClibc package/rootfs and selected runtime pass. The private aports recipe `50d18161d7f9` passes signed musl/BusyBox APK build/install, payload round-trip, corrected opt-in COW KUnit, 256 installed userspace checks plus one documented skip, and BusyBox rootfs 6/6. M06 preserves the evidence and H06 publishes the tested pins. | No remaining initial-scope gate. |
| R06 | **M06 initial scope complete.** All six matrix profiles pass 144/144 configurations: 6,102 pass, 252 skip, zero fail/crash/error. Focused LTP passes 3/3 and 102 assertions. Applications pass netperf 30/30, iperf3 4/4, lmbench 26/26 and nginx 32/32 across both modes. The final source audit finds no ARM/kernel/UAPI/plugin implementation drift after H03. The unchanged 47-case zpoline v1 core remains 45/47 RED. Expanded selected full LTP is complete as T13; its 75 legacy exclusions remain recorded. Preserve the evidence and boundaries through R07, including the v1 constraint and T09. |
| R07 | **Open.** Bounded GitHub compares cover old SWMMU and old SVM core plus validation/docs without kernel-generation noise; integration→`ci/svm` and every component repository, including the bounded aports/musl projection, are recorded in `KERNEL-REVIEW-COMPARES.md`. H06/M13 fresh-clone pin evidence remains valid. | T21 implementation and its final tested public pin remain open even though the review link exists. User visual review and explicit later history direction remain open; do not rewrite history or mark R07 complete beforehand. |

## Effort and dependencies

### Light

| ID | Work | Dependency | Acceptance |
| --- | --- | --- | --- |
| L01 | Dashboard shows current status only | None | Status, percentages, blocker and next stage are current. |
| L02 | Matrix shows planned components and actual state | L06 | Donor mapping and horizontal ARM/UML runtime stacks use matching labels. |
| L03 | Separate compact history | Existing reports/evidence | Record date, source SHA, test result, decision, limitation. |
| L04 | Remove temporary handoffs | L03 | Needed decisions transferred; no broken references. |
| L06 | Freeze donor provenance | None | Explicit SVM default/carry and SWMMU origin; uncertainties named. |
| L07 | Freeze submodule paths and roles | R01 inventory | One kernel path linux, no linux-uml; name package repo aports. |

### Medium

| ID | Work | Dependency | Acceptance |
| --- | --- | --- | --- |
| M01 / R01 | Helper 01–0b and dependency matrix | L06 | **Complete for initial scope.** Fixed SVM donor origin, old SWMMU boundary, helper arguments/errno, userspace callers, source tests, known contract differences and published pins are recorded. |
| M02 / R02 | Donor MM behavior and minimum rollback | M01 | **Complete for initial scope.** Helper05 visibility, UML full-loop rollback, ARM partial-child cleanup and production COW ownership/write-break invariants pass; M06 final regression preserves them. |
| M03 / R03 | Donor-scope ARM fork, child state and exec cleanup | M02 common-MM checkpoint | **Complete for initial scope, including H02 production COW runtime.** Final-source regression remains R06; T04/T12 are deferred. |
| M04 / R04 | Existing compiler/libc ABI | M01, M03 | **Complete for initial scope.** The source, package, standard-rootfs primary runtime and 13 KUnit suites pass; M06 final-source review and H06 publication preserve the tested tuple. T08/T11 are deferred. |
| M05 / R05 | Buildroot and aports/musl userspace | M03, M04 | **Complete for initial scope.** ARM and UML matched package/rootfs selected runtimes pass. M06 preserves the evidence and H06 publishes the tested pins. |
| M06 / R06 | Donor-supported regression suite | M02–M05 | **Complete for initial scope.** All classified old gates pass or retain their agreed known constraint; expanded selected full LTP is complete as T13, with 75 legacy exclusions documented. |
| M07 / R07 | Review and source-pin manifest | M01–M06 | **Open.** Diff and source manifest are recorded; user visual review and an explicit history-cleanup decision remain required. |

**Dependency checkpoint (2026-11-05):** The user confirmed this order:
complete the independent M02 common-MM checkpoint, proceed to M03/R03 ARM fork
foundation, then return to M02/R02 for full ARM helper05 fork-sharing
verification. M02/R02 remains partial until that final gate and matched runtime
evidence pass. No allocation-failure injection is added; T03 remains deferred.

### High

| ID | Work | Dependency | Acceptance |
| --- | --- | --- | --- |
| H01 | Common-MM ownership/COW for donor-supported fork | M02 | **Complete for initial scope.** Parent/child backing, helper05 visibility, COW share/write-break/rollback and partial-child cleanup invariants pass. |
| H02 | Protected ARM MPU fork/runtime, including carry's opt-in private COW | H01, M03 | **Complete for initial scope.** Exact donor `2dacda89` promotes static readiness, then a production post-readiness 4 KiB VMA is COW-shared; child write and parent isolation pass. |
| H03 | Kernel/libc/compiler integration | M03, M04 | **Complete for initial scope.** Existing donor ABI works end to end for the selected primary fixture; M06 final review passes. T08 is not assumed. |
| H04 | Source-matched Buildroot runtime | H02, H03, M05 | Recorded rootfs boots and selected installed runtime passes. |
| H05 | Final same-source regression and review | H01–H04, M06, M07 | Initial scope passes; T-items remain deferred. |
| H06 | Parent gitlinks and recursive clone | H05, M07 | **Complete.** Parent `5c9cb09de16c` is published; a fresh clone resolves and checks out all six tested gitlinks cleanly. |
| H07 / L05 | Complete the agreed history cleanup | L03, L04 and complete path audit | Kernel branch cleanup is complete. Before an Obsidian rewrite, enumerate the complete history and remove only dated paths at/after 2026-10-29 while preserving unrelated refs; do not rewrite while the source history is incomplete. |

## Submodule plan

Use one Linux submodule at parent path linux. Do not add linux-uml. Use the
name aports for the package repository. Keep or add uClibc, Buildroot, GCC,
binutils, musl and LTP according to R01; add kirk only if the final LTP
reconstruction needs it. Freeze paths/roles now; set gitlinks only after
component SHAs pass their gates. Do not push the parent linux-private repo.

## Report and cleanup progress

| Item | State | Evidence / next condition |
| --- | --- | --- |
| L01 status dashboard | Complete | Current R01–R07 state and next cleanup stage are at the top of STATUS-DASHBOARD.md. |
| L02 adoption matrix | Complete | Planned component/runtime map and current gate evidence remain in FEATURE-ADOPTION-MATRIX.md. |
| L03 compact history | Complete for removal scope | 304 run directories are summarized; missing fields are marked unrecorded; 203 kernel and 313 in-scope Obsidian links now point here. |
| L04 temporary handoffs | Complete | HANDOFF-2026-11-02.md removed from both report repositories. |
| L05 agreed log deletion | Partial: kernel complete; Obsidian pending | `svm-integration-7.4` was rewritten at the bounded 221-commit path and published in commit `664665d1`; the full Codex-Logs path is absent from the tip and reachable history, and Linux 7.3-rc6 remains `a90ee430`. A later local-only `codex/svm-share-docs` ref was found in `/tmp/svm-share-docs` at `a5bef16`; it was not present on either configured remote and diverged from target `002090da` (merge base `d532ff4b`, 421 local-only commits). The four current report files exist on target and Codex-Logs does not; the clean temporary worktree was detached at `002090da` and the local branch name was deleted. No remote ref was deleted in this follow-up. Obsidian remains unchanged because commit `c5934a972ca4d43ec05c9ea05ccaf0c82dd50e7e` is unavailable and the dated-path history audit is incomplete. |
| L06 donor provenance | Complete | SVM default/carry and SWMMU scope table recorded above. |
| L07 submodule paths | Complete; gitlinks deferred | Names/roles are fixed as one kernel path `linux` and package path `aports`; no `linux-uml`. Read-only preflight of parent `thehajime/linux-private` at `652a54e3` found no `.gitmodules`, gitlinks or named `linux`/`aports` worktrees. Existing `repos/svm-private-*` directories are untracked workspace clones; `svm-private-svm-nommulinux` is donor SHA `ef3db207` on `fumiagent/svm/2026-10-v7.3`, not the final tested integrated kernel. Add gitlinks only after H05. |

## Report roles

- STATUS-DASHBOARD.md: current status, gate state, blocker, next stage.
- FEATURE-ADOPTION-MATRIX.md: desired component map, actual state, donor
  mappings, dependencies, tests and TODOs.
- INTEGRATION-HISTORY.md: compact source/test/decision checkpoints.
- Raw logs and temporary handoffs: remove after summaries and reference audit.

## History cleanup scope

The full `collaboration-notes/svm-integration-7.4/Codex-Logs` path has been
removed from `svm-private-linux` branch `svm-integration-7.4` history. In
Obsidian, the remaining authorized scope is `Codex-Logs` dated 2026-10-29 or
later in `main`; do not rewrite until the complete history and exact path set
can be verified. No local bundle or recovery copy is to be retained. Do not
change other branches or tags. Remote garbage collection timing is outside our
control.

## Out of scope

GitHub Actions storage/artifact changes are excluded. Performance and zpoline
v2 are T-items. The parent linux-private repository is not a push target.
Parallel implementation is not planned.

## Stage order

### Next integration cycle

1. **T14 complete:** fixed comparison donor
   `fumiagent/svm/2026-11@ac798295f439`; rebased the complete integration
   series from `c339f4010dea` onto Linus `v7.4-rc1@6628e7d4c6b2`. Fresh UML
   and ARM builds pass; UML reports 9 suites / 90 cases and ARM reports 13
   suites / 158 cases plus the H03 standard rootfs runtime.
2. **T15 complete:** fixed the SWMMU donor at
   `swmmu-nommu-exp@b3abfa58b430`. The nine commits through former donor
   `2555127db3f8` are excluded after auditing eight old distribution/runtime
   documentation changes and one performance-oriented contiguous-free change.
   The current implementation remains at the donor's reference-preserving
   release behavior and retains the T14-tested common-MM/UML source.
3. **T16 complete for `ci/svm` self-hosted execution:** port the required CI functions from
   `ci/uml-nommu@3591790bf7dd` into
   the current workflows without a wholesale branch merge or Actions
   storage/artifact changes. The retained workflows supersede that scoped
   source; branch guards, reporter branch and rebased comparison points are
   updated in `c469118b86d76`. Local YAML/reporter tests and exact-source full
   run 42185903001 pass. Its issue #4 report matches source/run/attempt and
   includes benchmark plots. Default-branch/manual-dispatch registration is
   deliberately separate at T19.
4. **T13 complete as expanded coverage:** restartable batching recorded
   1,477/1,477 labels in both modes in run 42185903001. Seccomp reports
   5,132 pass / 1,133 skip and zpoline 5,131 / 1,134, with zero failure,
   broken result or warning and normal cleanup. The two prior guest-ending
   observations remain historical non-reproduced evidence, not confirmed
   source fixes or new exclusions.
5. **T24 open — complete old-CI parity:** T16 proved the scoped private
   self-hosted foundation, but did not migrate the whole `3591790bf7dd`
   inventory. Native, SVM and all eight ordinary UML control lmbench rows are
   locally verified. Restore LTP HTML for each
   applicable profile, nginx throughput/CPU plots, the ten non-integrated-SVM
   LTP rows, and applicable native/LKL/same-runner comparisons. Validate each
   row and report asset independently; current issue #4 Mermaid plots do not
   satisfy these old output contracts.

### Newly recorded follow-up work outside the current cycle

- T17: after T15, inspect `feature-swmmu-nommu` for TODO markers, incomplete
  implementations and unverified behavior. Consolidate the findings into the
  integration branch as UML TODOs with source path/commit, dependency, existing
  T-number mapping and disposition. Do not implement these items as part of the
  current cycle.
- T18: after T16, identify and adopt applicable upstream NOMMU kselftest CI.
  Record the upstream ref and test inventory, explicit exclusions and execution
  evidence. Preserve the existing prohibition on Actions storage/artifact
  policy changes. Do not implement this item as part of the current cycle.
- T19: after T13, change the repository default branch in a separately
  scheduled operation and verify manual `workflow_dispatch` registration for
  `ci/svm`. The interim T13 run uses a branch-limited `push` trigger and fixes
  the tested kernel to `svm-integration-7.4` through the existing default input.
- T20: the immutable x86_64 and ARM Release is published in `thehajime/ltp`;
  the Linux branch pins its tag and manifests and locally verifies x86_64
  source-free import. The remaining gate is complete Linux guest runtime
  acceptance with PASS/SKIP-only results and zero fail/broken/warning. The
  [producer contract](LTP-RELEASE-PRODUCER-PROMPT.md) is retained as history.
- T21: publish signed APKs plus `APKINDEX.tar.gz` from `aports-svm-private`.
  Private Releases can be authenticated, downloaded and exposed to `apk add`
  as a local repository; public visibility is not required for that design.
- T22: port the old image publisher contract to the current SVM ABI and use
  digest-pinned `ghcr.io/thehajime/uml-svm` until an organization package is
  available. Do not reuse an old SWMMU image as current-source proof.
- T23 **complete for live/full-run validation:** migrate runner I/O from NFS to local NVMe using
  [the recorded layout](NVME-CI-WORKSPACE-PLAN.md). Btrfs is now visible and
  writable in the host and Docker namespaces. Subvolumes are prepared; all 20
  runner work paths and the verified shared ccache now use reversible NVMe
  binds with healthy listeners. The old NFS directories remain available for
  rollback. Kernel-core canary 42181088720 passed KUnit 1,063/63/0, guest
  47/47, native 2/2 and VMA 34/34 in 3m32s; full run 42185903001 then passed
  all implemented gates. Reboot persistence remains untested.
- Post-closeout ccache follow-up `8281170d0153c` removes the twelve KUnit
  profile/shard cache silos and reuses the existing 10 GiB
  `/home/tazaki/.ccache/svm/uml-gcc13` host cache.  A focused local aggregate
  MMU validation passes 905 tests (875 pass, 30 skip, zero failures) and
  records 9,095/36,155 cumulative cache hits (25.16%) with 3.2/10.0 GiB used.
  A controlled before/after timing comparison remains necessary before
  claiming a speedup.

### Completed initial integration order

1. Complete report/history restructuring and verify deletion scopes.
2. Kernel log-history rewrite is complete. Finish the Obsidian path-history
   audit; rewrite only its authorized `main` branch if the complete scope can
   be verified, then confirm reachability.
3. Finish R01 donor/helper/dependency audit.
4. Integrate and verify R02, then R03, then R04 one stage at a time.
5. Build/verify R05 userspace.
6. Run R06 donor-supported initial regression gates.
7. Complete R07 review and source manifest.
8. Update parent gitlinks after all prior gates pass.

For each stage record source, focused verification, result and rollback scope
before continuing.
