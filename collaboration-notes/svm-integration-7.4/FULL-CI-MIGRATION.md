# 旧 SWMMU 全体 CI の移植状況

```mermaid
flowchart LR
  A["1. Profiles<br/>UML controls + SVM + ARM MPU"] --> B["2. Workloads<br/>getpid lmbench LTP nommu selftests"]
  B --> C["3. Network<br/>guest TAP + native veth"]
  C --> D["4. Report<br/>tables colors HTML PNG"]
  D --> E["5. Publish<br/>immutable Pages run path"]
  E --> F["R07 review links"]
  classDef verified fill:#dcfce7,stroke:#15803d,color:#14532d
  classDef partial fill:#fef3c7,stroke:#b45309,color:#78350f
  classDef current fill:#dbeafe,stroke:#1d4ed8,color:#1e3a8a,stroke-width:3px
  class A,C,D verified
  class B,E,F partial
```

This document tracks the current migration state. Dated implementation and test
records are kept in [INTEGRATION-HISTORY.md](INTEGRATION-HISTORY.md); T-number
status and acceptance criteria are kept only in
[REMAINING-WORK.md](REMAINING-WORK.md).

## Current status

| Area | State | Evidence and remaining work |
| --- | --- | --- |
| Profile matrix | Partial | Five UML control profiles and the SVM runtime modes have local evidence. The report schema includes `arm-mpu`, but ARM application workloads remain `NOT_RUN` until a libc/rootfs execution lane exists. T18 and T24 track the remaining ARM work. |
| getpid | Partial | Eight legacy UML control rows have source-bound results. Native and integrated SVM rows are wired; ARM MPU getpid is still open. |
| lmbench | Partial | Fixed-source native fork/vfork inventory and local latency/bandwidth PNG rendering are verified. UML control and SVM measurements are recorded for the implemented sets. Missing profile/CPU combinations remain open. |
| LTP selection and external payload | Complete for selected x86_64 runtime scope | Public x86_64 and ARM release payloads are digest-verified and contain the integrated 1,552-label inventory. The runtime's 75 legacy exclusions yield 1,477 selected labels. On exact kernel `4e24bcbf2e48`, workflow-equivalent concurrent official Docker/Kirk runs pass 1,477/1,477 in both modes: seccomp batch 64 (4,240 pass / 1,217 skip), zpoline batch 32 (4,239 pass / 1,218 skip), zero fail/broken/warning/crash and normal cleanup. The 75 exclusions remain outside the executed scope. ARM runtime application lane and fresh Pages publication remain open. Evidence: `/nvme/svm/work/codex/ci-parity-evidence/t13-exacthead-4e24-parallel-b64-b32/`. |
| LTP HTML | Locally rendered | The pinned Kirk renderer produces HTML from each exact T13 aggregate: 1,477 colored result rows per mode (seccomp 572 pass / 905 skip; zpoline 571 pass / 906 skip), with zero fail/broken/warning rows. A fresh Pages-publishing workflow run remains unverified. |
| Guest network | Locally verified | SVM iperf3, netperf and nginx use UML TAP. Recent SVM runs pass 4/4 iperf directions, 30/30 netperf cases and 32/32 nginx cells across seccomp/zpoline. |
| Native network | Locally verified | Native netperf and iperf3 run over an isolated two-namespace veth pair; native nginx runs HTTP and verified HTTPS over veth. This avoids requiring host TAP privileges for native C4. Workflows are wired but have not run in GitHub Actions. |
| Report tables and detail sections | Implemented locally | The reporter uses Markdown tables, collapsed `<details><summary>` sections, explicit unavailable values and failure-closed validation. Report tests pass 41/41. |
| Charts | Implemented locally | Existing gnuplot generation covers lmbench latency/bandwidth, iperf3, TCP stream and four nginx worker plots. Local rendering is verified; fresh Pages publication is not. |
| Immutable Pages publication | Wired, unverified | Workflow code publishes run snapshots and report assets to the `uml-ci-report-assets` branch without Actions artifacts. No fresh end-to-end GitHub Actions/Pages run has verified this path. |
| Old CI workflow breadth | Partial | The migration inventory records a broader legacy workflow/job set than the current three workflow files. Check [CI-JOB-INVENTORY.md](CI-JOB-INVENTORY.md) for per-job mapping; unmigrated rows remain explicit follow-up work. |
| R07 review | Partial | Kernel and component-repository compare links are collected in [KERNEL-REVIEW-COMPARES.md](KERNEL-REVIEW-COMPARES.md). User review and final pin decisions remain open. |

## Local checks at this checkpoint

At local `codex/ci-parity-7.4` base HEAD `e01e0f24` before this report update:

- `svm_ci_report_test.py -v`: 41/41 pass.
- `svm_native_network_veth_ci_test.py -v`: 4/4 pass.
- `git diff --check`: pass.
- Native nginx veth run: 16/16 worker/connection cells pass with HTTP and
  certificate-verified HTTPS; see the dated evidence in
  [INTEGRATION-HISTORY.md](INTEGRATION-HISTORY.md).
- The full GitHub Actions and Pages publication path has not been run from this
  checkpoint. A local test or generated report is not treated as publication
  evidence.

## Completion boundary

T24 is not complete while the ARM MPU workload lane, remaining legacy profile
and CPU combinations, and a fresh Pages-publishing run remain unverified.
T18 and T21 are separate active dependencies recorded in the
[authoritative TODO register](REMAINING-WORK.md). The older dated experiment
narrative previously stored in this report is maintained in
[INTEGRATION-HISTORY.md](INTEGRATION-HISTORY.md).
