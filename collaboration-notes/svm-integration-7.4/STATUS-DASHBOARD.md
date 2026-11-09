# SVM / SWMMU integration dashboard

```mermaid
flowchart LR
  R01["R01 Donor / dependency map<br/>Initial scope complete"]
  R02["R02 Common MM<br/>Initial scope complete"]
  R03["R03 ARM runtime<br/>Initial scope complete"]
  R04["R04 ABI / toolchain<br/>Initial scope complete"]
  R05["R05 Userspace<br/>Initial scope complete"]
  R06["R06 regression gates<br/>Initial scope complete"]
  R07["R07 review / final pins<br/>User review pending"]
  UML["UML integration checkpoints<br/>100%"]
  ARM["ARM MPU integration checkpoints<br/>100%"]
  T13["T13 full LTP<br/>Complete"]
  T18["T18 NOMMU selftests<br/>Current"]
  T20["T20 LTP release lifecycle<br/>Complete"]
  T21["T21 aports/APK repository<br/>Current"]
  T24["T24 CI/report parity<br/>Current"]
  T56["T56 ARM local shell<br/>Current"]
  T57["T57 Issue #4 report path<br/>Not yet"]
  R01 --> R02 --> R03 --> R04 --> R05 --> R06 --> R07
  R02 --> UML
  R03 --> ARM
  T13 --> T20
  T18 --> T24
  T20 --> T24
  T21 --> T24
  T56 --> T18
  T24 --> T57
  classDef complete fill:#dcfce7,stroke:#15803d,color:#14532d
  classDef active fill:#dbeafe,stroke:#1d4ed8,color:#1e3a8a,stroke-width:3px
  classDef partial fill:#fef3c7,stroke:#b45309,color:#78350f
  classDef pending fill:#f3e8ff,stroke:#7e22ce,color:#581c87
  class R01,R02,R03,R04,R05,R06,UML,ARM complete
  class T13 complete
  class T20 complete
  class T18,T21,T24,T56 active
  class T57 pending
  class R07 partial
```

**Current checkpoint — 2026-11-09.** The percentage figures count architecture
integration checkpoints; they do not mean every follow-up, workload, or CI
profile is complete. R01–R06 initial acceptance is recorded as 6/7. R07 remains
open for visual review and final pin decisions.

The active work is T18, T21, T24 and T56; T57 tracks the cross-repository
Issue #4 publishing path. Their authoritative
status and evidence are in [REMAINING-WORK.md](REMAINING-WORK.md). The feature
implementation map is [FEATURE-ADOPTION-MATRIX.md](FEATURE-ADOPTION-MATRIX.md).
Detailed dated results belong in [INTEGRATION-HISTORY.md](INTEGRATION-HISTORY.md).

## Integration acceptance

| Gate | State | Current evidence / remaining acceptance |
| --- | --- | --- |
| R01 | Complete for initial scope | Donor provenance, helper 01–0b mapping and tested dependency pins are recorded. |
| R02 | Complete for initial scope | Common-MM ownership, rollback, helper05 and production COW evidence are recorded. T03 and T12 remain deferred. |
| R03 | Complete for initial scope | Donor fork, readiness, rollback and minimum single-exec lifecycle evidence are recorded. T04 and T12 remain deferred. |
| R04 | Complete for initial scope | Fixed compiler/libc/Buildroot dependencies and primary runtime gates are recorded. T08 and T11 remain deferred. |
| R05 | Complete for initial scope | ARM Buildroot/uClibc and UML aports/musl selected installed-runtime evidence is recorded. |
| R06 | Complete for initial scope | Initial donor regression gates pass. Expanded selected full LTP is complete as T13; its 75 legacy exclusions remain explicit. zpoline v1 retains its documented red-zone limit and T09 tracks v2. |
| R07 | User review pending | Bounded comparisons cover the old SWMMU and old SVM kernel/core plus validation and documentation. Component repository links are in [KERNEL-REVIEW-COMPARES.md](KERNEL-REVIEW-COMPARES.md). User review and final public pins remain open. |

## Active follow-up

| ID | State | Current checkpoint |
| --- | --- | --- |
| T18 | Current | Six UML profiles pass. Integrated ARM QEMU locally completes all 14 upstream TAP rows (12 pass plus the two documented SVM extensions). Earlier push attempts [42354346862](https://github.com/envzhu/svm-private-linux/actions/runs/42354346862), [42354701074](https://github.com/envzhu/svm-private-linux/actions/runs/42354701074), and smoke [42355276438](https://github.com/envzhu/svm-private-linux/actions/runs/42355276438) ended before job creation; no gate result is counted. The workflow is now in `svm-integration-7.4`; a run of the rewritten branch is not yet confirmed. Manual dispatch remains unavailable under T19 because the default branch has no workflow. Earlier push run [42136925947](https://github.com/envzhu/svm-private-linux/actions/runs/42136925947) started eight jobs but was cancelled after about six minutes. `nommu_mremap_test` also has a plugin `STACK_NONADDRESSABLE` warning tracked under T45. |
| T21 | Current | Public `thehajime/aports` SVM profile and several package builds are validated. Broader package coverage, signed APK repository publication and the tested parent submodule pin remain open. |
| T24 | Current | Report validation and local benchmark paths are implemented; 41 report tests pass. Native network and nginx pass over veth; fresh GitHub Actions/Pages publication and remaining old-profile parity are unverified. |
| T56 | Current | UML starts directly at BusyBox `/bin/sh`. ARM runner now supports `--interactive-shell` after the upstream tests; the end-to-end shell session on the integrated kernel is not yet verified. |
| T57 | Not yet | Issue #4's last published integration report (run 42185903001) passed on 2026-11-06. Later Actions attempts failed before jobs, not during comment authentication. Cross-repository publication from `svm-private-linux` still needs an authorized parent-repo workflow or GitHub App token; see `REMAINING-WORK.md`. |

T13 closed on 2026-11-07 using kernel `4e24bcbf2e48` and the pinned public LTP
release. Concurrent workflow-equivalent official Docker/Kirk runs passed all
1,477 selected labels in each mode: seccomp (4,240 pass / 1,217 skip) and
zpoline (4,239 pass / 1,218 skip), with zero fail/broken/warning/crash and
normal cleanup. Batch sizes are 64 and 32 respectively. The 75 legacy
exclusions remain outside the executed selection. Full evidence is in
`/nvme/svm/work/codex/ci-parity-evidence/t13-exacthead-4e24-parallel-b64-b32/`.
T20 is also complete for the immutable LTP Release lifecycle: x86_64 and ARM
producer payloads are published and digest-verified, and the Linux consumer
plus selected x86_64 runtime are verified. ARM integrated-kernel execution
remains under T18/T24.

The 8-commit `svm-integration-7.4` history has been pushed. No new Actions run
or Pages publish from that rewritten branch is confirmed yet.

## Reporting rules

- Keep this dashboard focused on current status; put dated results in `INTEGRATION-HISTORY.md`.
- Keep the complete T-number register in `REMAINING-WORK.md`.
- UML and ARM percentages are integration checkpoint counts, separate from R01–R07 acceptance.
- Green means complete only within the explicitly stated scope. A color does not imply that all follow-up work passed.
- GitHub Actions storage/artifact work is outside this integration task.
- Do not push the parent `linux-private` repository.
