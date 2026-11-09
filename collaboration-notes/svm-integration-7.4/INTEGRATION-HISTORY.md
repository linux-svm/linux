## 2026-11-07 T18 isolated runner smoke test

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Temporary workflow `.github/workflows/codex-actions-smoke.yml`; run `42355276438`; source `924bc66ae288452be63415dd3da784799307744f` | Trigger a one-step self-hosted job on push to `ci/svm`, without checkout, artifact, or report operations; inspect run/workflow IDs and jobs endpoint; remove the temporary workflow afterward | The run failed before job creation, attached to the same synthetic workflow ID `410171872` (`BuildFailed`, empty name, deleted state), with zero jobs. This rules out a `svm-full.yml`-only failure and runner matching/checkout as the cause; failure is before runner scheduling. The temporary workflow was removed in the next commit. This points to repository-level Actions registration/backend state, but the API provides no diagnostic that identifies the exact cause. |

## 2026-11-07 T18 repeated BuildFailed workflow registration

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Push run `42354701074`, source `6651448cb6d48d8dce034ef0eaaa8b1c50f9571f`; remote workflow blob `63b263069cf1aeea06a5b6d24448ab2568937a59` | Read run metadata, jobs endpoint, registered workflow metadata, and workflow file content; compare remote blob to local; lint current workflow | This push run and `42354346862` reference the same synthetic workflow ID `410171872` (`BuildFailed`, empty name, state `deleted`) and both have zero jobs; no job logs are available. GitHub returns the exact expected workflow blob. Local YAML parse and actionlint (with the repository's private runner labels configured) pass. This is evidence of an Actions registry/backend problem, but not enough to prove GitHub-side fault or exclude an unsupported platform condition. The path filter is retained to avoid triggering expensive jobs for documentation-only pushes. No test result is claimed. |

## 2026-11-07 T18 push-trigger validation attempt

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Commit `16d85b9f729cde9a37a26949d3c54140d8e84e3c`; Actions run `42354346862`; local Ruby YAML parse, yamllint and actionlint | Restore a branch/path-limited push trigger, push only to `ci/svm`, resolve the pushed source SHA, then inspect the workflow run and jobs | Local checks passed, but GitHub created a `BuildFailed` pseudo-workflow (`workflow_id` 410171872, state deleted) with zero jobs. No job logs were available. This attempt therefore is not a test result. The workflow was revised to reproduce the earlier known-good branch push trigger and avoid new top-level SHA fallback expressions; push runs explicitly replace the source ref with `$GITHUB_SHA`. Re-run after the correction to determine whether the issue was in the trigger/filter or workflow registration. |

## 2026-11-07 T18 workflow dispatch-path diagnosis

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Local `ci/svm` HEAD `0e540116c6971a406d44a5d25df1da369df9287f`; remote branch verified at the same SHA; repository default branch `fumiagent/svm/main` HEAD `198775b3fa5fb51d9772865bd05b62fbea580b98` | Read the remote symbolic HEAD and shallow-fetch only the default-branch commit/tree; inspect both workflow revisions and run/job APIs; compare with GitHub's documented `workflow_dispatch` requirement | The default branch does not contain `.github/workflows/svm-full.yml`. Run `42352574574` used `workflow_dispatch` and has zero jobs. The workflow at its source commit had no push trigger. Earlier commit `600373967d1e` had a `push` trigger for `ci/svm`; run `42136925947` created eight jobs. `prepare` ran for about five minutes and other jobs started; some optional matrix jobs were skipped. The run was cancelled after about six minutes, so it provides no pass/fail gate evidence. This strongly isolates the present issue to removing the push trigger while the default branch still lacks the workflow, though run-specific startup detail is unavailable. No default-branch change was made; T19 remains pending a separately agreed trigger path. |

## 2026-11-07 T13 official full-suite closeout

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Kernel source `4e24bcbf2e48`; kernel SHA-256 `8fcf698f52721329420580846588391f8a2440e141f388f5bde95fedaefc2c86`; public LTP `thehajime/ltp@svm-ltp-v7.4-rc1-de723938a518` / source `de723938a518ea72fb84e2f85b47bfc8508a097c`; evidence `/nvme/svm/work/codex/ci-parity-evidence/t13-exacthead-4e24-parallel-b64-b32/` | Run both modes concurrently with the same official pinned Kirk + Docker-isolated UML path and workflow-selected batch sizes; compare every selected label and assertion, shutdown and cleanup | PASS. Seccomp batch 64: 1,477/1,477 selected labels; 4,240 pass, 1,217 skip, zero fail/broken/warning/crash. Zpoline batch 32: 1,477/1,477; 4,239 pass, 1,218 skip, zero fail/broken/warning/crash. Both final aggregates have no missing/extra/duplicate labels and normal shutdown/cleanup. The runner retried transiently incomplete batches successfully; final aggregate status is PASS. The 75 legacy-excluded labels were not selected and remain outside this result. The workflow now uses batch 64 for seccomp and 32 for zpoline. No GitHub Actions run or Pages publication was dispatched. |

This closeout supersedes the earlier 2026-11-07 intermittent-failure checkpoint
below. Those failed attempts remain historical diagnostic evidence; no kernel
source fix or change to the 75-label exclusion policy is inferred.

## 2026-11-07 T20 release and consumer closeout

The immutable public LTP Release contains verified x86_64 and ARM payloads,
manifests and checksums, and the Linux consumer validates its pinned x86_64
payload against the integrated UAPI and ELF ABI. The current `ci/svm` source
descends from the published `svm-integration-7.4` branch at `9803c3ae`, and the
exact integrated x86_64 runtime on kernel `4e24bcbf2e48` passes the selected
1,477 labels in both modes (T13 evidence above). This closes T20's agreed
release lifecycle. The 75 legacy exclusions remain explicit; ARM execution on
the integrated kernel remains T18/T24 follow-up. No Actions workflow was run.

## 2026-11-07 T13 colored LTP HTML rendering

The pinned Kirk `json2html.py` renderer was run on the two official T13
`results.json` aggregates. Both local HTML outputs contain exactly 1,477
colored result rows: seccomp has 572 PASS and 905 SKIP; zpoline has 571 PASS
and 906 SKIP. Neither output contains FAIL, BROKEN or WARNING rows. HTML files
are under `/tmp/svm-t13-html-20261107/`. This validates local report rendering;
the Pages asset publication path remains unrun.

## 2026-11-07 T13 local runner capability check (earlier checkpoint)

- The current sandbox cannot access `/var/run/docker.sock`; `sudo -n docker info` is also blocked because `no new privileges` is set and `/etc/sudo.conf` is not root-owned. The effective UID 1010 has no passwd entry.
- A diagnostic host-direct UML replay of the exact seccomp batch 0004 was attempted with a fresh `/tmp` qcow2 overlay and the existing pinned Kirk. UML exited before the guest prompt because host `ptrace` is denied (`ptrace: Operation not permitted`). No LTP labels ran; this is an environment failure, not a test result and not a replacement for the container-isolated run.
- Evidence is under `/tmp/svm-ltp-seccomp-batch4-direct/` and `/tmp/svm-ltp-direct-boot.log`. No source or official evidence was changed and no GitHub workflow was dispatched. At this earlier checkpoint, T13 still required the official runtime environment; the later official closeout above completes that validation.

## 2026-11-07 report role cleanup

- Reworked `STATUS-DASHBOARD.md` into a compact current-state page with the R01–R07 acceptance table and links to the authoritative T-number and dated-history documents.
- Reworked `FULL-CI-MIGRATION.md` into a feature-by-feature migration status: profile matrix, getpid, lmbench, external LTP, colored HTML, TAP/veth workloads, plots, report validation, Pages publishing and remaining legacy breadth.
- Removed duplicated chronological run notes from these status pages. Dated execution evidence remains in this history; T-number state remains in `REMAINING-WORK.md`.
- Validation at local `codex/ci-parity-7.4` HEAD `ec48fcc1`: both pages retain the Mermaid diagram immediately after the title, linked documents exist, `git diff --check` passes, report validator tests pass 41/41 and native veth tests pass 4/4. No workflow or Pages publication was run.

## 2026-11-07 T13 exact-current-HEAD rerun and T14 branch reconciliation

### T24 native nginx/OpenSSL veth matrix

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Native nginx 1.30.4 / OpenSSL 3.5.9, pinned archive SHA-512 from `NGINX-PROVENANCE.json` and `OPENSSL-PROVENANCE.json`; GCC 13.3; ccache `/home/tazaki/.ccache/svm/native-nginx`; binary SHA-256 `ab03bfdc4a5162cc46e1ff4342bb727d75f3762888222569f5da7f7ad60b94c5`; manifest SHA-256 `954e86d6994f3fc68c9b407bd73c2404213076d7724fc53bb8c9311e0cb9e350`; evidence `/tmp/svm-native-nginx-final/summary.json` | Build ordinary host nginx from the same pinned source archives; run HTTP and certificate-verified HTTPS across isolated client/server namespaces joined by veth; execute wrk for workers 1/4/8/16 × connections 1/4/8/16; verify worker process counts, positive throughput/latency, endpoint counters and cleanup; add the matrix to the existing issue report and workflow | PASS locally: all 16 cells pass at the default 3-second duration; worker counts 1/4/8/16 match; both endpoints recorded 346,510,592 aggregate bytes; normal shutdown/cleanup true. Report tests pass 41/41. Build and reporter wiring are committed locally in the current continuation; no GitHub Actions run or Pages publication is claimed. |

### T13 official aggregate follow-up

- The official seccomp and zpoline batched runners on `4e24bcbf2e48` each
  recorded all 1,477 selected labels and completed normal shutdown/cleanup.
  Seccomp is FAIL with 4,231 pass / 1 fail / 1,214 skip / 0 broken / 0
  warnings (`ioctl_loop01`); its isolated rerun passes 9 assertions and skips
  3. Zpoline is FAIL with 4,239 pass / 1 fail / 1,217 skip / 0 broken / 0
  warnings (`mmap21_01`); four isolated reruns skip it. These intermittent
  results superseded the earlier incomplete-run note below at that checkpoint.
  T13 was still Current pending clean official aggregates at that time; the
  later closeout above supersedes this status. Evidence:
  `/nvme/svm/work/codex/t13-current-4e24/`.

- The published `svm-integration-7.4` branch resolves to `9803c3ae1120`,
  whose base is official v7.4-rc1 `6628e7d4c6b2`. The tested `ci/svm` HEAD
  `4e24bcbf2e48` descends from that branch. The modified local checkout at
  `652a54e3` is stale and is not the published source branch. T14 is complete;
  default-branch change remains separate T19.
- On exact `ci/svm` HEAD `4e24bcbf2e48`, kernel KUnit reports 1,063 pass,
  63 skip and zero failures; SVM UML guest 47/47; native syscalls 2/2.
  Current userspace build and fixtures pass; rootfs guest is 6/6; the public
  x86_64 LTP release import verifies all 1,552 labels and 1,617 ELF files;
  the 4 GiB runtime image verifies successfully.
- Exact-source seccomp full LTP passes 1,477/1,477 selected labels, with
  4,240 pass, 1,217 skip and zero fail/broken/warning; normal shutdown and
  cleanup are true. This was the clean seccomp result at that checkpoint; the
  later paired concurrent run is the final closeout. The existing 75 legacy
  exclusions remain explicit.
- Exact-source zpoline one-shot stopped after 612/1,477 labels. A diagnostic
  128-label manual sweep recorded all 1,477 labels, but its final 69-label
  batch had a `waitid01` segmentation fault. `waitid01` alone and the entire
  69-label batch both passed on retry (116 pass assertions / 49 skips for that
  batch). The official runner's first batch also stopped before `dup02`–`dup04`;
  `dup02` then passed alone and in 3/3 additional isolated reruns. This does not
  substitute for a passing official aggregate: the
  checked-in batched runner was started and produced partial batch files, then
  did not reach its final summary and was interrupted. No completion claim is
  made for T13. Repeat with the checked-in runner and resolve any reproducible
  failure or runner hang before closure.
- No kernel/userspace source changed and no Actions workflow was dispatched.
  Evidence is under `/nvme/svm/work/codex/t13-current-4e24/`.

# SVM / SWMMU integration history

This file keeps concise checkpoints after raw per-run Codex-Logs are removed.
A scoped pass does not constitute whole-gate acceptance.

## 2026-11-07 T17 separate SVM project repository audit

- Audited read-only `repos/svm-private-svm-nommulinux` at
  `ef3db2070c8565733bc8b657053960b7e56036b6`. Unlike the old SVM kernel
  branch, this separate project repository has root `AGENTS.md` and
  `compiler_plugin/AGENTS.md`; they document supported boards/builds and
  plugin/embench validation. These are project instructions, not kernel TODOs.
- Its tracked TODO inventory contains `tmp/option-e-todo.md`. That note says
  fork1 first needs its VMA propagation root cause fixed, then Option E's
  ancestor-to-parent delta must be composed with the parent-to-child fork
  delta, with a multigeneration test and review before cherry-pick. Registered
  as deferred T53, separate from T06 borrowed-MM safety and T07 DSO coverage.
- No files in the source project were changed. Corrected the earlier T17
  statement so it applies only to the old SVM kernel refs; the integration
  status table and Mermaid now include T53.

## 2026-11-07 T14 base audit and T20 Linux consumer runtime

- The checked-out `codex/svm-integration-7.4` branch was `652a54e3c957` with
  local user changes preserved. Its merge-base with upstream v7.4-rc1 was
  `c339f4010dea`, and its Makefile reported Linux 7.3.0. This contradicted the
  earlier T14 completion entry; the canonical source branch was not rebased.
- Fetched upstream `v7.4-rc1` from kernel.org; the tag resolves to
  `6628e7d4c6b25c8d18f1345e3a20d21829aae7e4`. Local signature verification
  could not complete because Linus's public key is not installed.
- On isolated NVMe branch `codex/t14-v74rc1-verify`, rebased the 106 commits
  after old base `c339f4010dea` onto v7.4-rc1. Rebase completed without
  conflicts; `git range-diff` matches all 106 old/new commits with no unmatched
  patch. New HEAD is `86f285ad49a2cc3855097a0145ce4065232f5800`; v7.4-rc1 is its
  ancestor and Makefile reports 7.4-rc1. No remote branch was changed.
- Rebuilt and ran the SVM UML gate on that exact HEAD: PASS, KUnit 992 passed /
  63 skipped / 0 failed, guest 30/30, native syscalls 2/2. Its exported
  `linux/version.h` SHA-256 `c6c9502e5dfa44665170bc16a4c1693223c45d25f347af8b7a113653ffa68d0e`
  matches the public LTP release UAPI pin.
- Built current-plugin musl and BusyBox against public `thehajime/aports`
  commit `51647a104a78089a2e92e364d32cfdac67b35061`. Userspace fixtures pass;
  12 signed APKs verify; rootfs guest passes 6/6. Imported public LTP release
  `de723938a518` passes the consumer gate for all 1,552 labels and 1,617 ELF
  files. A 4 GiB ext4 image passes read-back verification.
- Full local Kirk runtime passes both modes with the existing legacy exclusion
  rules: seccomp 1,477/1,477 labels, 4,240 passed assertions / 1,217 skipped;
  zpoline 1,477/1,477, 4,238 passed / 1,218 skipped. Both report zero failed,
  broken or warning assertions, no missing/duplicate labels, normal shutdown
  and cleanup. The 75 release labels excluded by the existing legacy policy
  remain explicitly excluded; no broader all-1,552 runtime claim is made.
- This runtime evidence is bound to the isolated rebased HEAD, not the current
  canonical integration branch. T14/T20 remain Current until source promotion.
  No GitHub Actions workflow or remote push was performed. Evidence is under
  `/nvme/svm/work/codex/t20-current`.


## 2026-11-07 T20 dual-architecture exact-source producer validation

- Public `thehajime/ltp:svm-integration-7.4` now reaches
  `de723938a518ea72fb84e2f85b47bfc8508a097c`.
- The earlier composition treated old `974df24a` as wholly RISC-V-specific.
  ARM compilation showed that its generic NOMMU/uClibc adaptations were also
  required. They were imported as `e1c241d6`; newer `mseal01` required the
  matching NOMMU `madvise` definitions in `a9e03a04`. The source manifest now
  records both decisions.
- Two ARM attempts failed closed before acceptance: one exposed loss of the
  compiler symlink invocation name, and one exposed missing `MADV_*` constants.
  `a0da41af` preserves the validated lexical compiler path while still checking
  its resolved target. No failed attempt was counted as build evidence.
- The exact same source archive, SHA-256
  `e30d7d14df445b9a2aa8dec3091090c9c0398ab84c47f35e31848e7829bb22ee`,
  produced PASS results for x86_64 and ARM. Each manifest has 1,634 entries,
  1,631 regular files, 1,630 executables and 1,617 ELF files. Independent
  inspection found zero wrong-architecture files.
- x86_64 archive SHA-256 is
  `20285a9997a0397fdcd1fde22b137427833b33cb24b754f1655f14e84d9af5aa`.
  ARM archive SHA-256 is
  `61a8fa6fc29770fa9af9ba5be6b24fb5896b0b387bfb8ffdcbda17c7617231a0`.
  The x86_64 `getpid01` uses `/svm-loader.so`; ARM `getpid01` is ARM FDPIC and
  uses `/lib/ld-uClibc.so.0`.
- The integrated selection is exactly 1,552 labels with SHA-256
  `4fea279e0f356321b4dd8e53b1de7b912b7d86397532742ed769624cb215ece3`.
  The public packager now makes this a hard gate and validates every ELF's
  architecture-specific SVM note/interpreter. Tests pass 8/8; runner tests pass
  6/6. Both exact-head producers at `de723938` pass and each manifest records
  1,634 entries, including 1,617 ELF files. Independent archive-plus-manifest
  verification also passes for both without an LTP checkout, compiler or SDK.
- The exact archive SHA-256 values are `20285a9997a0397fdcd1fde22b137427833b33cb24b754f1655f14e84d9af5aa` (x86_64) and `61a8fa6fc29770fa9af9ba5be6b24fb5896b0b387bfb8ffdcbda17c7617231a0` (ARM). Manifest SHA-256 values are `41a7e50100d1941ad3229bd44a787cf5d5eade3cef8dea5e457455a12fbf4954` and `1917bc30a7e16d07f41810842fceb730055a2315c136e4c13bca145a7cde166b`.
  The ARM private input inventory covers 7,064 files and has SHA-256
  `4b5db0c9c175f789affb21a5cd32c155d8e3cb76df6f6707ec6344a976e497bd`.
- At this pre-publication checkpoint, the workflow remained stopped and no
  GitHub Release or Linux-side Release consumer run was claimed. The Linux pin
  had not changed and no new runtime result was claimed. T20 remained Current.

## 2026-11-07 T17 TODO-register completeness audit

- The first integration snapshots did not contain the five
  `Documentation/mm/swmmu*.rst` files. They were assembled from a bounded
  implementation/test path set while the implementation donor was being
  changed from `feature-swmmu-nommu` to `swmmu-nommu-exp`; those documentation
  paths were absent from the selected set. This was an inventory omission, not
  a conflict or a deliberate exclusion.
- Commit `9009996c3934` restores all five donor pages and their MM index entry.
  Comparison with `feature-swmmu-nommu` now shows only integration-status and
  cross-reference additions; the donor document bodies are retained.
- Re-read the authoritative old SWMMU index at exact source
  `ci/uml-nommu@3591790bf7ddb40d6d87d219deed97b464d0bd34:AGENTS.md`;
  its content SHA-256 is `3c8edf4d3565673a76a8969a1abbed8078063c8c2f5cedc5928da9999f01a643`.
- Its 35 unchecked K/T/P/U/C entries are all represented by the existing
  T20–T51 mapping. The old SVM refs through `fumiagent/svm/2026-11@ac798295`
  have no project `AGENTS.md`; their retained source TODOs remain T10 and T52.
- A scan of all integration Markdown finds labels T01–T52 and the authoritative
  `REMAINING-WORK.md` status table registers exactly T01–T52. There are no
  secondary-document-only labels. This is a documentation audit; no TODO was
  completed or reopened and no runtime status changed.

## 2026-11-07 T20 LTP producer branch audit

- Public commit `a19d287c0916` adds a dispatch-only two-entry Release matrix.
  It requires the private runner labels, keeps checkout/output under NVMe, uses
  `/home/tazaki/.ccache/svm`, rejects mutable container tags and invalid or
  escaping SDK paths, and does not upload an Actions artifact. Publication is
  a separate boolean gate after both x86_64 and ARM jobs pass; it creates a
  draft, revalidates both archives and publishes the draft only after all six
  files upload. Packager tests pass 5/5 and runner-contract tests pass 3/3.
- The workflow was not dispatched, preserving the requested CI stop. No ARM
  input contract currently exists under `/nvme/svm/inputs/ltp-release/arm`, so
  no ARM build or Release result is claimed.
- The first local runner attempt correctly failed at compiler configure: the
  tested GCC specs refer to `/work/sysroot`, while the initial contract exposed
  only `/input/sysroot`. Commit `9cd84ff632bd` adds a validated toolchain-root
  mount to the contract and rejects relative, root and runner-reserved mount
  destinations. Contract tests increase from 3/3 to 4/4.
- The fixed x86_64 contract is installed by Btrfs reflink at
  `/nvme/svm/inputs/ltp-release/x86_64`. Its compiler, libc identity, UAPI and
  plugin SHA-256 values are `c4be6f010310`, `f7d1ba0ad288`, `c6c9502e5dfa`
  and `af149fc2f48f`; its container is Alpine 3.22 pinned by digest
  `bfe7ceb9f09e`. It consumes 0 exclusive Btrfs bytes at the recorded check.
- Clean local end-to-end runs at `9cd84ff632bd` and current public head
  `4a9ef502d7c4` both pass. Their 1,634-entry file inventories and archives are
  identical; archive SHA-256 is
  `31177a461e6d9f486748af73da6730626f5ff240679575b3af9ed451b6a6153d`.
  Independent parsing accepts 1,617/1,617 SVM ELF files with zero rejection.
  A separate safe extraction/inventory verification also passes. Commit
  `4a9ef502` selects the established 10 GiB `alpine-userspace` and `arm-sdk`
  caches; the x86 cache reports 91,444 cumulative hits after the run.
- Clean-build checkpoint `fcc14b04` provides the toolchain-specific producer
  that builds and installs the syscall payload,
  uses the fixed SVM compiler/plugin, libc and Linux UAPI identities, and
  invokes the deterministic fail-closed packager. The producer and packager
  are public source; the SDK itself is not published.
- A clean x86_64 build from exact source `fcc14b04` completed successfully.
  The resulting archive contains 1,634 entries and has SHA-256
  `810d5efa6bbc2c1808720ce30045e71f1db09f6deeec9eae3332b19d228a2190`.
  Independent inspection found 1,617 ELF files; all 1,617 carry the required
  SVM ABI note/interpreter and none were rejected. The parent and exact-head
  builds have byte-identical file inventories and archive hashes.
- Two preliminary attempts were rejected rather than accepted as evidence.
  The first used a network-disabled Alpine container and could not install its
  declared dependencies. The second completed compilation but exposed an
  umask-dependent 0775/0755 mode mismatch during safe extraction. Commit
  `fcc14b04` canonicalizes executable files to 0755 and other files to 0644;
  its five round-trip/negative packager tests pass.
- This is an unpublished x86_64 build/seal result. No ARM asset, GitHub
  Release, source-free consumer run or new profile runtime result was produced,
  so T20 remains Current.

- Public `thehajime/ltp` still exposes all five fixed heads recorded by T20.
- `f1fe6fcf` is the shared source base for the validation-kit and Kirk review
  branches; `1bb350a1` adds 12 native/MMU fixes.
- `fix-nommu@659b6f7f` follows a separate historical line. Its seven runtime
  NOMMU changes after `740ad6bc` require selective composition rather than a
  wholesale merge. Composition selects only `86bffdd2` (`madvise11` pointer
  type); four changes are replaced by the later validated runtime series, and
  two RISC-V-only changes are outside the x86_64/ARM payload scope.
- Public branch history through `1cad7021` records the source-composition
  checkpoint. Its
  machine-readable manifest records every source decision. The selected
  `madvise11` change plus the five Linux-consumer compatibility patches are
  resolved in the public source: five become source commits and the musl
  syscall-error set is traced to four commits already present in the validated
  base. Twelve affected syscall directories build successfully on the host;
  existing unrelated compiler warnings remain.
- Commit `35ecde9c` adds an architecture-neutral Release packager. It creates a
  deterministic archive and validates source composition, architecture,
  compiler, libc, UAPI, every file hash/mode and bounded symlink. Five negative
  and round-trip tests pass, including corrupt content/mode/archive/manifest,
  wrong architecture/toolchain contract and escaping links.
- Commit `1cad7021` binds all six integration-patch decisions and their source
  commits into the fail-closed payload contract. Packager tests remain 5/5 and
  checkpatch reports no issue. This removes the need for the future Release
  producer to apply private Linux-side patches after checkout.
- No public Release or new guest runtime result was produced; T20 remains
  Current. The
  Linux consumer still pins `1bb350a1` and must move atomically with the
  published producer manifest.

## 2026-11-07 T24 focused control nginx runtime

- Commits `b3c75041c7634` and `7e7484805dae0` add the fail-closed TAP control
  runner, enable the UML vector network driver in control kernels, validate the
  exact online CPU count and provision the BusyBox and identity files needed by
  ordinary nginx.
- Exact-source `um-mmu-seccomp`, CPU=1, worker=1 passes HTTP and certificate
  verified HTTPS over TAP. Connections 1/4/8/16 pass 10/40/80/160 requests and
  positive `wrk` measurements; the guest reports one online CPU, two nginx
  processes and a normal shutdown. Kernel and summary SHA-256 values are
  `48bdd8753060` and `2aa4d0c0b952`.
- The first `um-nommu-seccomp` attempt correctly failed closed when normal
  nginx master/worker creation called unsupported `fork()`. Inspection of old
  `ci/uml-nommu@3591790bf7dd` then recovered its required design: one
  independent `master_process off` nginx instance per requested worker, with
  `SO_REUSEPORT`, exact observed-process validation and normal shutdown.
- Commits `a6477a2fa4d30` and `6b3cd7196f06c` restore that forkless path and
  bind its evidence to the exact source. MMU CPU=1/worker=1 passes all four
  connection cells with two observed processes. Plain NOMMU CPU=1 passes
  worker=1 and worker=4 with exactly one and four processes. Every accepted
  run passes HTTP/TLS over TAP, positive measurements, exact online CPU count
  and normal shutdown. Summary SHA-256 values are `16978aa9568c`,
  `59c97ce06c82` and `73178bbde7a7`.
- Source `e96a7abdce0e` extends the focused worker=1 gate to CPU 4 and 8 on
  both profiles. All four runs pass the exact online-CPU check and all four
  connection cells. MMU summary SHA-256 values are `f1c08966c5be` and
  `07b5f961f3ca`; plain NOMMU values are `c89485014241` and `5cdc162af794`.
- Source `0aef6f48515a` completes worker=4 over CPU 1/4/8 for both profiles:
  24/24 connection cells pass, MMU observes five master/worker processes and
  forkless NOMMU observes four independent instances. MMU summary SHA-256
  values are `c0450066e1d9`, `42c61f99d23e` and `e7048612426d`; NOMMU values
  are `73178bbde7a7`, `71721565e0ab` and `7847b90f7b81`. Workers 8/16 remain.
- Commit `9236ad0bd08d4` adds a fail-closed per-profile matrix aggregator. Its
  source-clean local runs complete MMU 48/48 and plain NOMMU 48/48 cells across
  CPU 1/4/8, workers 1/4/8/16 and connections 1/4/8/16. All 24 boots pass
  HTTP/TLS over TAP, positive measurements, exact online-CPU and process-count
  checks, and normal shutdown. MMU/NOMMU aggregate summary SHA-256 values are
  `1d07d0213112` and `34edd7004f6b`. This closes the local control nginx
  execution matrix; workflow/report integration and fresh publication remain.
- Commits `426cdc4cabdf` and `a50e9c53dd9b` reuse the existing MMU and plain
  NOMMU kernel builds for that matrix, carry both results through the host-local
  handoff, reject incomplete or source-mismatched inventories, and add a compact
  control table to the issue report. The report suite passes 37/37 locally.
  GitHub Actions remains intentionally unstarted, so fresh workflow and Pages
  evidence is still required.

## 2026-11-07 T24 control nginx payload

- Commit `82ce4c467b32c` adds an explicit plain build mode for the fixed
  nginx/OpenSSL sources and installs one source-identical payload into the MMU
  and NOMMU control rootfs images. The SVM build mode and its plugin/sysroot
  contract remain unchanged.
- Exact-source package generation passes. Package summary SHA-256 is
  `a6a784490521`; MMU/NOMMU rootfs SHA-256 values are `d9b9635fa3e6` and
  `dc46ac2eb250`. The two roots contain identical nginx/OpenSSL payloads with
  SHA-256 `08dbd87de7c8` / `bca0561415e1`; version and ELF-note gates confirm
  that neither control binary carries the SVM ABI note.
- With those rootfs images, the existing CPU=1 MMU ptrace/seccomp gates retain
  selftests and lmbench 16/16, while NOMMU runner ptrace/seccomp retains the
  expected selftests/skips and lmbench 13/13. Summary SHA-256 values are
  `a4b93317b546` and `75ed22a26b00`.
- This checkpoint verifies payload construction and regression safety. It does
  not claim that nginx was started or measured; TAP execution with CPU 1/4/8
  remains the next T24 unit.

## 2026-11-07 T24 control SMP foundation

- Commits `7d12b12b1fe27` and `05942cb231f70` enable SMP only for the old
  `um-mmu` and `um-nommu` control kernels and size them for the complete old
  1/4/8 CPU nginx range. Time-travel, plain SAS and SVM/SWMMU profiles retain
  their single-CPU policy.
- Exact-source control packages pass with MMU/NOMMU rootfs SHA-256
  `9d1f4afd96ce` / `0779b1aa8882`. The fixed aports input contains 106
  hash-verified files and lmbench remains pinned at `2c954d384492`.
- CPU=1 regression passes on both eight-CPU-capable kernels. MMU ptrace and
  seccomp each retain selftests plus lmbench 16/16; NOMMU runner ptrace and
  seccomp each retain the applicable selftests plus lmbench 13/13. Summary
  SHA-256 values are `ba0e06b38b10` and `b49239c49e44`.
- The first SMP candidate exposed `CONFIG_NR_CPUS=2`; it is excluded. The
  accepted kernels have `CONFIG_SMP=y` and `CONFIG_NR_CPUS=8`. Nginx payload
  integration and the CPU 1/4/8 TAP measurements remain unrun.

## 2026-11-07 report entry-point cleanup

- Moved both adoption-matrix architecture diagrams to the start of
  `FEATURE-ADOPTION-MATRIX.md`, keeping the established labels, colors and
  horizontal ARM/UML comparison unchanged.
- Declared `REMAINING-WORK.md` as the only T01–T52 status register in the
  report index. Other reports retain evidence and dependency references only.
- Corrected the dashboard overview to show T13–T17/T23 complete and
  T18/T20/T21/T24 current. No implementation or test status changed.

## 2026-11-07 T21 public aports stage 1

- Created public `thehajime/aports:svm-integration-7.4` from old SWMMU package
  source `62fb67ec8b15` and published `a3d1ce241a4c`.
- Nine paths carry the SVM musl/BusyBox profile byte-identically from fixed
  private source `50d18161d7f9`. Both APKBUILD files and `svm-stage.sh` pass
  shell parsing; all six APKBUILD SHA-512 entries for the added musl sources
  match their files. GitHub verifies the public compare as ahead 1, behind 0,
  nine changed files and merge base `62fb67ec`.
- This checkpoint did not rebuild packages or run guests and did not publish a
  signed APKINDEX or Release. The other SWMMU packages still require deliberate
  SVM ABI validation, so T21 remains current and the parent pin is unchanged.

## 2026-11-07 T21 public aports shared profile and zlib

- Public `thehajime/aports:svm-integration-7.4` advanced normally from
  `a3d1ce241a4c` through shared-profile commit `42766d364d7` to zlib commit
  `c9e18e6b3fd`; no history rewrite or parent `linux-private` push occurred.
- `scripts/svm-profile.sh` fixes the GCC 14.2 plugin, SVM sysroot and compiler
  wrapper contract for later packages. Shell parsing, ShellCheck and its
  negative/positive selftests pass.
- zlib 1.3.2 builds a static library and static-PIE fixture with that profile.
  Its upstream `NO_INIT_GLOBAL_POINTERS` assignments were inside a block that
  normal `STDC` builds omit; the package patch moves those assignments to the
  unconditional initializer path, where the SVM plugin emits `sv_phys2virt`.
  This removes raw static-initializer pointers without changing native builds.
- Fixed v7.4-rc1 SVM UML image SHA-256
  `8be82b239c40a2a9a7e40aee5e14c5d5bc23b13ad43df5219664ae23cee43f6c`
  runs the fixture successfully: 4,096 bytes compress to 2,111 bytes, expand
  with exact content equality, and both fixture and PID-1 runner report TAP
  `ok 1`. Evidence is `/nvme/svm/work/codex/aports-build/zlib-svm`.
- This is source build/runtime evidence, not a release-produced APK. Signed
  APKINDEX/Release publication, remaining packages and the parent pin stay open.

## 2026-11-07 T21 public aports libcap

- Public `thehajime/aports:svm-integration-7.4` advanced normally to
  `36ace060d51` with libcap using the shared SVM package profile.
- libcap 2.78 and a static-PIE fixture build with the fixed GCC 14.2 plugin and
  SVM sysroot. The v7.4-rc1 SVM UML guest passes `cap_from_text()` and
  `cap_to_text()` round-trip; fixture and PID-1 runner both report TAP `ok 1`.
  Evidence is `/nvme/svm/work/codex/aports-build/libcap-svm`.
- This is source build/runtime evidence, not a release-produced APK. Signed
  APKINDEX/Release publication, remaining packages and the parent pin stay open.

## 2026-11-07 T21 public aports GMP

- Public `thehajime/aports:svm-integration-7.4` advanced normally to
  `8a7105a9175` with GMP using the shared SVM package profile while retaining
  the existing SWMMU path.
- GMP 6.3.0 static library and a static-PIE fixture build with the fixed GCC
  14.2 plugin and SVM sysroot. The v7.4-rc1 SVM UML guest computes 2^4096,
  converts it to hexadecimal and validates all 1,025 digits; fixture and PID-1
  runner both report TAP `ok 1`. Evidence is
  `/nvme/svm/work/codex/aports-build/gmp-svm`.
- This is source build/runtime evidence, not a release-produced APK. Signed
  APKINDEX/Release publication, remaining packages and the parent pin stay open.

## 2026-11-07 T21 public aports PCRE

- Public `thehajime/aports:svm-integration-7.4` advanced normally to
  `a3426e91869` with PCRE using the shared SVM package profile. The old SWMMU
  path and JIT-disabled NOMMU policy remain intact.
- PCRE 8.45 static library and a static-PIE fixture build with the fixed GCC
  14.2 plugin and SVM sysroot. The v7.4-rc1 SVM UML guest matches
  `SVM-740` against an anchored expression and validates all three captures;
  fixture and PID-1 runner both report TAP `ok 1`. Evidence is
  `/nvme/svm/work/codex/aports-build/pcre-svm`.
- This is source build/runtime evidence, not a release-produced APK. Signed
  APKINDEX/Release publication, remaining packages and the parent pin stay open.

## 2026-11-07 T21 public aports ncurses

- Public `thehajime/aports:svm-integration-7.4` advanced normally to
  `51647a104a7` with ncurses using the shared SVM package profile while
  retaining the old SWMMU and host-generator paths.
- ncurses 6.6 shared library and a dynamic-PIE fixture build with the fixed GCC
  14.2 plugin and SVM sysroot. The v7.4-rc1 SVM UML guest loads the instrumented
  `libncursesw.so.6` through `svm-loader.so` and validates `curses_version()`;
  fixture and PID-1 runner both report TAP `ok 1`. Evidence is
  `/nvme/svm/work/codex/aports-build/ncurses-svm`.
- This is source build/runtime evidence, not a release-produced APK. Signed
  APKINDEX/Release publication, remaining packages and the parent pin stay open.

## 2026-11-07 T21 zsh boundary and T45 dependency

- A local zsh 5.9 candidate built against the isolated T21 sysroot containing
  the validated libcap, PCRE and ncurses stages. The v7.4-rc1 SVM UML guest
  passes shell startup, arithmetic and arrays (`ZSH_SVM_OK`, TAP `ok 1`).
- The stronger run loads `zsh/pcre` and `zsh/cap`. `zsh/pcre` triggers the GCC
  plugin's emitted warning about an address-bearing static initializer, then
  jumps through the retained raw SVM function pointer and panics the guest at
  `0x1000351000`. This is a reproduced correctness failure, not an accepted
  package result. Evidence is `/nvme/svm/work/codex/aports-build/zsh-svm` in
  `guest-core-pass.log` and `guest-modules-fail.log`.
- The uncommitted zsh APKBUILD change was discarded and the public aports tip
  remains `51647a104a7`. T21 keeps zsh open and records its compiler dependency
  under T45; no release APK or parent pin was advanced.

## 2026-11-07 R07 bounded review compares

- Direct old-SWMMU/old-SVM to v7.4 integration compares contain roughly
  17,000 files because their kernel generations differ. Four review-only
  projection pairs instead cover the union of donor-base and integration-base
  changed paths, split into core and validation/docs to stay below GitHub's
  300-file Compare API limit. Projection entries match their source trees.
- GitHub verifies each projection as one commit with the donor projection as
  merge base: SWMMU 176+154 changed files and SVM 236+143. Integration source
  `9803c3ae` to tested `ci/svm` is linear, 45 commits and 66 files.
- Parent, Buildroot, GCC, unchanged binutils and uClibc compare links are also
  recorded. For aports/musl, review-only projections combine 35 SWMMU-specific
  paths from public source `62fb67ec` and 110 current private paths from
  `50d18161`: 138 union paths, 41 changed files, path-set SHA-256
  `5cf42100e6e082d689ebf5de4f72099a53b7f4372075cf78bc44f10794df70f9`.
  GitHub verifies the bounded comparison as ahead 1, behind 0 with donor
  projection `e29fdabb` as merge base. Every projected blob was matched to its
  source tree. The comparison identifies missing packages; it does not port,
  build or publish them, so T21 remains current and R07 stays open for review.

## 2026-11-07 native C4 TAP-path audit

- The old native C4 job is one serial getpid/lmbench/iperf3/netperf/nginx job.
  Its iperf3 and netperf commands use `127.0.0.1`, conflicting with the current
  requirement that packet-generating tests traverse TAP rather than loopback.
- A temporary pair of isolated Linux network namespaces connected by two TAP
  devices and `socat` was exercised on the self-hosted runner. Ping passed 3/3
  and a one-second iperf3 run completed at a positive rate; cleanup removed both
  namespaces and TAP devices. This proves a loopback-free native route exists.
- The extra userspace frame forwarding is absent from the old native path and
  differs from the single UML TAP path. The result is therefore connectivity
  evidence only. Native performance/report parity remains open in T24 until the
  comparison contract is chosen; no misleading native performance row was
  added.

## 2026-11-07 integrated SVM getpid report rows

- Existing-kernel runtime logs at source `5d6f6c8a19bb9` pass the new strict
  report normalization for `um-nommu-sas-seccomp` and
  `um-nommu-sas-zpoline`: each completes one TAP and 10,000 raw getpid calls.
  Observed averages are 1,753 nsec and 158 nsec respectively. These are
  single-run wiring evidence, not a performance comparison.
- SAS installs the seccomp filter in both modes; zpoline adds its trampoline.
  The first validator incorrectly required seccomp to disappear in zpoline
  mode. The corrected rule matches the established runtime gate and both real
  logs, while still rejecting a missing filter or wrong trampoline mode.
- The reusable kernel workflow now exports these two exact-source rows and the
  issue report requires them before PASS. Unit/report tests pass 34/34 and both
  workflow YAML files parse. A fresh full workflow and Pages publication remain
  open under T24.

## 2026-11-06 shared host ccache follow-up

- Commit `8281170d0153c` points all six KUnit profiles and both shards at the
  existing `/home/tazaki/.ccache/svm/uml-gcc13` cache.  Kernel-core and runtime
  control builds already use this host path; ARM and Alpine userspace retain
  their existing `arm-sdk` and `alpine-userspace` host caches.
- The shared UML/KUnit cache keeps `compiler_check=content`, a 10 GiB limit and
  cumulative statistics.  This removes twelve profile/shard cache silos and
  permits reuse across runners and later runs without changing test selection.
- Workflow diff checks and the 30 reporter tests pass.  A focused local
  aggregate MMU KUnit run at `8281170d0153c` also passes 1/1 configuration:
  905 tests, 875 pass, 30 skip and zero fail/crash/error.  It used the shared
  cache, whose cumulative snapshot was 9,095 hits from 36,155 cacheable calls
  (25.16%) and 3.2/10.0 GiB occupied.  The successful T13 run 42185903001
  predates this cache-layout-only commit and remains the full-CI acceptance
  evidence.  The local run validates cache use and build correctness; it is
  not a controlled before/after timing measurement, so no speedup is claimed.

## 2026-11-06 post-closeout CI parity and NVMe timing audit

- Fixed old CI `3591790bf7dd` still contains report/profile contracts absent
  from current `ci/svm`: lmbench latency/bandwidth gnuplot PNGs, per-row LTP
  HTML, nginx throughput/CPU PNGs, ten LTP rows beyond the two integrated SVM
  modes, and native/LKL/same-runner comparisons. T16 is therefore closed only
  as the scoped private self-hosted foundation; T24 tracks full parity.
- The NFS-era successful run 41301758240 took 1h03m06s; the successful
  NVMe-backed run 42185903001 took 37m28s, an observed 25m38s / 40.6%
  reduction. The runs differ in KUnit scope, source, cache state, batching and
  runner load, so this is not a causal NVMe speedup measurement. No controlled
  same-source/same-scope A/B exists.
- The T20 LTP Release prompt exists but has not been delivered or executed;
  `thehajime/ltp` has no matching Release. The private aports source-bound
  producer and payload Releases do exist, but the requested signed
  `APKINDEX.tar.gz` repository and `apk add` consumer remain T21. A dedicated
  producer prompt now records that remaining contract.

## 2026-11-06 T13 / T16 / T23 full-run closeout

- Initial source `0d68d611dd3abaeee8c882349dd25e4c685e1c85` run
  [42141486014](https://github.com/thehajime/linux-private/actions/runs/42141486014)
  was analyzed before rerunning. All 12 all-config KUnit shards, toolchain,
  checkpatch and ARM current-rootfs passed. The required runtime path failed in
  runner preparation: a persistent checkout could not be cleaned and was
  recreated, the VMA build then lacked `linux/svm_mmap.h`, and independent LTP
  and benchmark consumers rejected their runner-workspace assumptions. These
  are CI checkout/provisioning/handoff failures rather than SVM runtime test
  failures. Subsequent commits isolate repeatable kernel validation, provision
  the required headers and replace cross-runner API assumptions with verified
  local handoffs. Kernel-core run 42181088720 and the full run below establish
  the corrected path; the failed run is not counted as runtime evidence.
- Exact source `291b6db360c13d7ae31cf1eac96413fb20e510b3`; private
  self-hosted run
  [42185903001](https://github.com/thehajime/linux-private/actions/runs/42185903001)
  completed successfully on the NVMe-backed runner workspaces. Prepare,
  toolchain, checkpatch, ARM current-rootfs/storage, all six aggregate KUnit
  profiles, core, five runtime-control profiles, APK production, full LTP and
  all four benchmark families passed. The reusable runtime-control wrapper was
  the single planned skip.
- Full LTP selected and recorded 1,477/1,477 labels in both modes after 75
  explicit exclusions. Seccomp reports 5,132 pass / 1,133 skip; zpoline reports
  5,131 / 1,134. Both report zero failure, broken result or warning, no missing,
  extra or duplicate label, and normal shutdown/cleanup. Summary SHA-256 values
  are `198faffa74359bdc182c689fe8cf11760fe7d63f6e108a674a3fc7a8b2417819`
  and `096989faff173a1dbd610bae6c34ed1dc1b9142507a3b3423e2a7c30cc8cc894`.
- The prior `mkdir09` and `pipe07` guest-ending observations did not reproduce
  in isolated batches. The successful inventory demonstrates the batching
  gate, but does not prove a source fix or rule out order/interference effects.
- Netperf passed 15/15 cases per mode, iperf3 forward/reverse passed, lmbench
  passed 13/13 per mode and nginx passed all 16 cells per mode with HTTP and
  verified HTTPS. The matching
  [issue #4 report](https://github.com/thehajime/linux-private/issues/4#issuecomment-6680964510)
  records source/run/attempt and includes netperf and iperf3 Mermaid plots.
- Decision: T13 expanded coverage, T16 `ci/svm` self-hosted execution and T23
  live/full-run migration validation are complete. The repository default
  branch was not changed; manual dispatch registration remains T19. No reboot
  was performed, so persisted-mount behavior remains an operational limitation.

## 2026-11-06 T23 NVMe Btrfs preparation

- `/dev/nvme0n1` is now writable Btrfs and resolves to the same filesystem
  through the Docker daemon. Compressed git/work/build/ccache/evidence
  subvolumes and runner 1–20 work/build/evidence children were created with
  the existing runner/cache ownership model.
- All 20 runner work paths now use reversible binds to their NVMe children.
  Each runner was moved only after its job ended; containers report Btrfs, UID
  1001 passed create/remove probes, and all listeners reconnected. The old NFS
  directories were not deleted.
- Run 42167682762 became terminal after all 12 all-config KUnit shards passed.
  The shared ccache was then copied without active writers: 272,969 files and
  6,029,813,116 logical bytes; path/size manifests and deterministic sample
  hashes match. It is now bound at the unchanged public path on Btrfs with the
  10 GiB limit. All 20 containers see Btrfs; existing statistics retain
  87,774 cacheable calls and 35,316 hits.
- `/etc/fstab` now fixes `/nvme` by UUID and records all 21 binds. The generated
  units are active and order NVMe before the binds and the binds before Docker.
  No reboot was performed; the underlying NFS directories remain rollback
  points.
- NVMe kernel-core canary
  [42181088720](https://github.com/thehajime/linux-private/actions/runs/42181088720)
  passed exact source `db757c72280140426199ea56c6e72d22d3cbe373` in 3m32s:
  KUnit 1,063 pass / 63 skip / zero fail, guest 47/47, native syscalls 2/2 and
  VMA 34/34. Core summary SHA-256 is
  `b60a34a089d76bd1d66bf9665056c211336707bb4fd6afafaa997415d155377d`;
  VMA log SHA-256 is
  `c9f18c9118b6702867cd170a4b202adbe615582f6a6902dbac2ad4ade94112be`.
  The preceding run 42180850930 is excluded because an incorrectly expanded
  source SHA was rejected during checkout before testing.

## 2026-11-06 T13/T16 self-hosted handoff checkpoint

- Source: `dba5f488c527b3102a8f95cca6d0b546fbc9ff77`; private full run
  [42167682762](https://github.com/thehajime/linux-private/actions/runs/42167682762).
- Result: checkpatch, toolchain, ARM current-rootfs and integrated ARM storage
  passed. The LTP job built and verified the 1,552-label syscall payload
  (3.1 GiB build tree, 1.5 GiB exported payload), but did not start seccomp or
  zpoline runtime because the kernel job's GitHub Jobs API poll failed while
  waiting for the independently successful APK producer. Benchmark and LTP
  consumers then failed at the same missing kernel handoff boundary. This is
  not a T13 runtime result.
- Fix: `a3a1298b11dc8897dcc9e29536b74cde66f2a06a` removes Jobs API polling from
  the local handoff path. A new checksummed Docker-host probe found the actual
  APK handoff under runner 2 and kernel handoff under runner 4 for the failed
  run. Four focused tests, YAML parsing, diff checks and checkpatch passed; the
  commit is pushed to `thehajime/linux-private:ci/svm`.
- Decision: all 12 old all-config shards passed. Use `kunit_scope=aggregate`
  for the corrected run because the accepted fix changes workflow/handoff code
  rather than kernel implementation; retain each scope as separate evidence.
  T20–T23 record external LTP/APK/image and NVMe acceleration work; they do not
  replace this exact-source rerun.

## 2026-11-06 T13 full-runtime checkpoint

- Exact source `a550ecbc53e4682fa7594a98840fd05c85fa1642`; private run
  [42181953399](https://github.com/thehajime/linux-private/actions/runs/42181953399).
  Prepare, checkpatch, toolchain, six aggregate KUnit profiles, ARM current
  rootfs, integrated ARM storage, core kernel/userspace and all five runtime
  controls passed on the NVMe runner workspaces.
- Full LTP reached both real guests. Each mode selected 1,477 labels after 75
  explicit legacy exclusions. Seccomp recorded 664 labels, 2,438 passed
  assertions, 480 skips and one `mkdir09` failure before that test terminated
  the guest. Zpoline recorded 848 labels, 3,029 passed assertions and 593 skips
  before `pipe07` segfaulted and terminated the guest. Both guests shut down
  and cleaned up normally, but 813 and 629 labels respectively remain
  unrecorded. This is failure evidence and does not complete T13.
- The benchmark job found an incomplete kernel handoff directory and exited on
  its first probe instead of waiting. The probe shell now returns a successful
  empty result for incomplete candidates; four focused tests pass.
- The next LTP run uses restartable 128-label UML batches. A guest-ending test
  causes only its missing subset to be split and retried; failures and
  singleton crashes remain failures in the merged summary. This preserves the
  complete inventory without treating `mkdir09` or `pipe07` as passes. The new
  aggregation tests pass 4/4; existing suite tests pass 10/10. End-to-end
  `getpid01` smoke tests pass in both seccomp and zpoline: one selected and one
  recorded label, 100 assertions, zero fail/skip and normal cleanup per mode.
- Run 42181767966 is excluded: its branch-name kernel input does not exist in
  `thehajime/linux-private`, so prepare stopped with HTTP 404 before testing.

## 2026-11-05 H02 / M03 protected ARM production-COW runtime

- Kernel source: `9d8ef497fc1f7`; diagnostic xipImage SHA-256 `61fdf9483ee0e645d0c867418501c61667daaee97f32c48485896703e6eb2cf2`; configuration has `svm.region_cow=on` and KUnit disabled.
- Userspace: exact fixed donor uClibc `2dacda89021f9633f04378dda4ff001b685801bd`; fixture source SHA-256 `a72c6cdc601ff4efd49d4ff2678ccd1d55467c70de839e1974b36a2f67e5e116`; static PIE SHA-256 `74f73dd0923dbb91a2938c14bb1ba7558c6293166e645fb44c49ce4f1b11e4c8`; initramfs SHA-256 `3b6e4a35fbbe0cae0d536a7eb32dd6aa37507473e3c55deb83e5fb0a7cc9d99f`.
- Result: the first fork performs the fixed static donor's validated readiness promotion. A private anonymous 4 KiB VMA created afterward is reported eligible by the production ARM table; the second fork records one shared region and 4096 shared bytes. The child writes `0xcafebabe`, exits successfully, and the parent remains zero (`H02_COW_CHILD_PASS`, `H02_COW_PASS`). Morestack remains GREEN and the guest halts normally. Serial SHA-256 is `1dc37377cc1386cdb083fdc0194d8a5c7ffec0f1713272612df7a54fb1e0ca5a`.
- Diagnostic boundary: temporary eligibility/gauge printk statements supplied the share evidence and were restored before this report commit. The first untouched-page attempt only proved isolation and is excluded because it occurred before runtime readiness and did not share a region. No diagnostic kernel code is adopted.
- Decision: H02 / M03 is complete for initial scope. R03 remains partial until R06/R07 final-source regression and pin gates; T04 and T12 remain deferred.

## 2026-11-05 H01 / M02 initial-scope closeout

- Accepted evidence: UML full `dup_mmap()` later-VMA rollback; ARM helper05 shared-child runtime; ARM deterministic partial-child cleanup `c931c946`; production-table COW 11/11 from `3ad4d3a0` and `75a2a76e`.
- COW boundary: shared backing and owner counts, native write break, last-owner reuse, generation sharing, MPU read-only mapping, history/stage abort, refusal and split-owner cleanup are covered. The current clean QEMU image passes 158/158 KUnit cases in 13 suites and retains `HELPER05_DYNAMIC_PASS`.
- Decision: H01 / M02 is complete for initial scope. Actual protected userspace COW fault execution is assigned to H02 matched runtime. R02 remains partial until final donor regression and final-source gates; no T03 allocation injection or T12 list repair is inferred.

## 2026-11-05 H01 / M02 deterministic partial-child cleanup

- Source commit: `c931c946570d7`; xipImage SHA-256 `7d6d1425cc7aeadf81c7a314fc6b561c7f632ee325c03c8473d9b95baa4872c0`; serial log SHA-256 `df8cf0179206016dcfc7235f69a0f04dc2b491b75a32e0efa683fa6bc5b842fb`.
- Test: duplicate one helper05-shared VMA into a child MM, reject a later VMA through its unsupported `vm_ops` with `-EINVAL`, then release the partial child MM.
- Result: the first child VMA exists, the rejected VMA does not, and teardown restores the shared `vm_region->vm_usage` and `mmap_pages_allocated` values. `arm_svm_partial_child_cleanup_test` passes; `arm_svm_table` is 38/38, all 13 configured suites have no failure, and `HELPER05_DYNAMIC_PASS` remains green.
- Scope: this exercises the same child-MM teardown used after `dup_mmap()` fails without T03 allocation injection. It closes the deterministic partial-child cleanup checkpoint, not the remaining ownership/COW boundary or whole R02 gate.

## 2026-11-05 H01 / M02 helper05 shared-child runtime checkpoint

- Kernel source: `9d30e0b357f630a0ae62ce2f0c9f1f59e4a14a3e`; clean xipImage SHA-256 `613539d1dc003823a7ded7b1fa49f95e8aaf66a4113bc8f19dccae08d0ab5575`.
- Userspace: uClibc helper05 producer `dc7aafe51feea3955e506b58717b20e2d0f22821`; clone5 probe SHA-256 `89bc1bb86b7ba2f4530bc3b3de2d437884ba0899a28ef725d28a7850012a0f88`; preload probe SHA-256 `a06e591dbfd673d1547b66dd1dd3e9e3530fcf1c4e87f944cda39f77ac0f00bf`; initramfs SHA-256 `cfa86b9cdc8829425d5608549d672bcab7c1a66a3dd8ae8c51d8313c2dde3155`; serial log SHA-256 `e18424790d551c8a484c009643a9bb71059cb184af2a67df959dcee9d1abc95d`.
- Result: the child and parent resolve the registered loader word at `0x909e60b8`; child writes 2, parent reads 2, and the fixture prints `HELPER05_DYNAMIC_PASS`. All 13 configured KUnit suites pass before init. No temporary kernel diagnostics are present in the accepted image.
- Scope: the fixture patches the donor libc only to skip the approved T12 NPTL child handler. That patch is diagnostic only and is not committed or accepted as product code. This closes helper05 shared-child backing, not broader H01 ownership/rollback or R02 acceptance.

## Fixed comparison points

| Source | Role |
| --- | --- |
| fafdf1cc | SVM default comparison, 6.1 line |
| cc652baa | SVM carry comparison, 7.3 line |
| b3abfa58 → 2555127d | SWMMU planned merge: `swmmu-nommu-exp` → `feature-swmmu-nommu` (9 commits, 3 files) |
| c339f401 | Linux base used for donor comparisons |

## 2026-11-05 read-only source inventory

The local `repos/svm-private-uclibc-ng` checkout is on
`codex/svm-startup-native-errors` at `51424967bf90a40839988333c9abc8a2c70bb244`;
its worktree has 17 modified and 7 untracked files. Tracked diff: 844 insertions,
188 deletions across FDPIC loader/RELRO, startup/static relocation, and fork
support. A separate local branch `codex/svm-libc-integration` is at
`0ffb5343a` and is not the same checkout state. `git ls-remote origin
refs/heads/svm-integration-7.4` failed with `No user exists for uid 1010`, so
the supplied remote branch contents remain unverified. This inventory changes
no source and runs no tests; neither dirty checkout is accepted as a package
pin.

## 2026-11-05 R02 helper05 ARM implementation

Fixed carry `cc652baa` implements share-on-fork through exact backing-range
registration, fork snapshotting and shared VMA backing classification. On the
integration branch base `0ab30ab67844`, commit `5b018910b447` enables
`share_regions` in ARM page-table ops and adds `arm_svm_share_fork_test()`.
The test verifies successful registration, duplicate registration returns
`-EEXIST` without removing the original row, and the forked child retains the
same backing region and share metadata.

Verification on this integration branch: the ARM `xipImage` builds with
`CONFIG_ARM_SVM_TABLE`, `CONFIG_ARM_SVM_TABLE_KUNIT_TEST`, `CONFIG_SVM`,
`CONFIG_SVM_USER_HELPERS`, `CONFIG_SVM_USER_MAPPINGS`, and `CONFIG_KUNIT`.
The first QEMU run parsed 144/154 passes; its 10 signal-GOT failures also
reproduced in a same-config baseline (143/153). Inspection showed the fixture
incorrectly rejected the empty source-history allocator ARM exec intentionally
installs. Follow-up commit `8e42a6d34370` checks that each newly created mapping
is absent from inherited-source resolution. The rebuilt target branch then
passes all 154/154 KUnit cases, including helper05 and all 10 signal-GOT tests,
and reaches normal initramfs halt. No KUnit skips or failures. Isolated
candidate base `ff804d4c` plus the helper05 change also passes 154/154.

Existing UML minimum-rollback evidence includes
`uml_svm_cow_rollback_stats_test`: an unsupported later VMA makes `dup_mmap()`
fail after an earlier child mapping, leaves the parent intact, and cleanup of
the unpublished child restores the tracked COW stats. The recorded aggregate
R02 KUnit run is 1063 pass / 63 skip / 0 fail. Allocation-failure injection
remains excluded from initial acceptance as T03.

## 2026-11-05 R02 donor COW source-gap audit

- Fixed carry `cc652baa` contains opt-in `sysctl_svm_region_cow`; its default is `SVM_REGION_COW_OFF`. When enabled, common `svm_cow_try_share()` calls the ARM MPU `arm_pmsav8_downgrade_cow()` path during fork, and the ARM fault path recognizes shared windows and requests a break. This establishes a donor feature, though it is off by default.
- Candidate ARM `arch/arm/mm/svm_table.c` sets `private_cow` from the constructor argument. Production `arm_svm_table_create()` passes `false`; only `CONFIG_ARM_SVM_TABLE_KUNIT_TEST` constructors pass `true`. Production ARM therefore cannot exercise the candidate private-COW mapping/fork path.
- Classification: preserve the donor's opt-in behavior in initial scope; do not reclassify it as a T-item. Existing ARM KUnit verifies COW MPU encoding and checked-copy behavior through a detached test table, not through the production constructor or a fork/write runtime. No source was changed and no new tests were run in this audit. R02/R03 remain open; T03 allocation-failure injection remains deferred.

## 2026-11-05 R02 ARM opt-in region COW restoration

- Candidate commit `3ad4d3a074d7` enables private-COW capability in the production ARM table while keeping sharing disabled by default. It restores the carry controls `svm.region_cow=on|off|1|0` and writable `/proc/svm/region_cow`; new fork sharing is gated on the policy, and existing COW-backed regions continue through the private-reback path if the policy is later disabled.
- Region ownership checks now distinguish actual COW-shared backing from a table that merely supports COW. KUnit expectations were updated for COW-capable production tables. The COW suite saves/restores global policy and checks that the same VMA is not shareable with policy off and is shareable with it on. COW parent/child break and MPU tests still use detached COW fixtures; this is not yet a production-table fork/write runtime test.
- Candidate commit `75a2a76edf9d` switches the real fork/write COW KUnit fixture to production `arm_svm_table_create()`; the fork duplication still uses `nommu_svm_test_dup_vma()` and the write is driven by the KUnit fault helper, not a userspace process.
- ARM `xipImage` built with `CONFIG_ARM_SVM_TABLE`, `CONFIG_ARM_SVM_TABLE_KUNIT_TEST`, and `CONFIG_SVM_USER_MAPPINGS`. QEMU MPS3 KUnit completed all 13 suites: 155 passed, 0 failed, 0 skipped, including ARM table 37/37, signal-GOT 10/10, and COW 11/11 through the production table constructor. The guest halted after tests; host QEMU was stopped by the 8-second timeout (exit 124). `git diff --check` and diff-only `checkpatch.pl --strict` passed.
- Scope: production-table KUnit fork/write evidence is complete for this step. R02 remains partial pending actual userspace fork/write and matched libc runtime evidence, broader common-MM ownership/rollback, and donor regression gates. T03 allocation-failure injection remains deferred.

## 2026-11-05 R02 ARM userspace COW comparison — inconclusive

- Reused the available Buildroot/uClibc rootfs artifact `candidate_1-rootfs.cpio` (81,660,416 bytes); it is not source-matched to this kernel or the current uClibc worktree. The same rootfs was run against the candidate ARM kernel with forced `svm.region_cow=on` and `svm.region_cow=off` command lines. Both QEMU serial logs confirm the requested policy in `Kernel command line` and reach the guest test.
- The first on/off attempts used only DTB bootargs and were invalid: this kernel config has `CONFIG_CMDLINE_FORCE=y` and forced `earlycon console=ttyMPS0 rdinit=/init`, so those policy arguments were ignored. The corrected runs rebuilt `xipImage` with each policy in `CONFIG_CMDLINE`.
- Invoking `mount` and `cat` through their BusyBox applet symlinks failed uClibc SVM PA-slot fallback conversion (`rc=0xffffffea`). Calling `/bin/busybox mount` and `/bin/busybox cat` directly succeeded, so the follow-up init script mounted procfs and read the policy/stats. A KUnit-disabled kernel was used so boot-time KUnit fixtures did not pre-populate high-water counters.
- In both modes, `svm_isolation_test` passed virtual-address duplication and parent-write isolation but failed its physical-address-read assertion. `/proc/svm/stats` reported `cow_shared_regions_now=0`, `cow_shared_regions_hw=0`, `cow_shared_bytes_now=0`, and `cow_shared_bytes_hw=0` before and after the test, including with policy on. The test therefore did not exercise a tracked region-COW share. Its loader also logged a RELRO registration refusal (`0xffffffea`).
- A second run used the same KUnit-disabled on/off kernels and rootfs with `/usr/bin/svm_duplication_test`. It passed its global and heap checks in the parent before fork, child after fork, and parent after child exit in both modes (`R02_DUPLICATION_RC=0`); the four COW region/byte counters stayed zero before and after in each mode. This supports the basic fork data-preservation check for this runtime, but does not show COW sharing or validate a source-matched libc/kernel pair. Combined rootfs SHA-256 is `f2683f228a719fc235236aec0b5f1076c63dc964c4ff43e1a1bb0e71dd56b4c5`; on/off serial-log SHA-256 values are `9c63e94a6fdd54fca0a3fb464fd398cba595c470f0bc3fc76c9e86f4c1f50543` and `03bfaa2d593f2cc0440e010812ffa8cc758f77846717e558a84e840784a71167`.
- Result: the app's isolation checks did not regress between policies, but this unmatched rootfs and loader failure mean the run cannot establish candidate-kernel correctness or COW behavior. R02/R05 runtime proof remains open; rebuild userspace from pinned matching sources and use an eligible SVM private region whose share/break appears in the stats. The test is not counted as pass. The base rootfs SHA-256 is `aeded07400c2ac9581743d0c87aed9e32001c18f76be65d831b838b550cb4486`; off/on serial-log SHA-256 values are `cfeedaa2e99994a6f814d78f9904af335b09c652da31f3c68c6b5c367bcfec23` and `b414975670df0e9bc341f71e8c23cf9004402fde6240c733f193b2c34e77c38b`. QEMU was stopped by the 30-second timeout after guest halt (exit 124).

Final patched image SHA-256:
`1395502df23540e99d316b4dd9f515d7b451a265d9a1239314d5c3f980cc3ccd`;
final serial log SHA-256:
`d649f752da6af031b8ed1866dfa220abb735ed7628870b08afdb948f1f0cf121`.
Initial patched-run serial SHA-256:
`4f6b0548f58364f797b3ac4a49172f33e7500626a6e1a20afdb948f1f0cf121`.
The QEMU process was stopped by timeout after the guest had already reached
normal halt.

The wider `4ad423aa` → `2555127d` comparison (315 commits, 128 files) is
generation context only; it is not the planned SWMMU merge range. The SWMMU
allocation-failure KUnit case at `mm/tests/nommu_swmmu_kunit.c:35–41` exists at
the planned merge base and is deferred as T03.

Initial scope preserves donor behavior plus minimum ownership, error cleanup and
lifecycle. SWMMU allocation-failure injection in
mm/tests/nommu_swmmu_kunit.c:35–41 is explicitly deferred as T03.

## 2026-10-29以降のrun要約

削除対象ログから、summary文書に明記されたsource SHA・試験数/結果・status・採否のみをrun単位で移した索引です。raw log、trace、binary、説明全文は含みません。記録されていないSHAや件数は推測せず「未記録」とします。別sourceのテスト結果は同一視しません.

| Run (JST) | 内容 | Source SHA | 試験数 / 結果 | Status | 採否・残件 |
| --- | --- | --- | --- | --- | --- |
| `2026-10-29_082608+0900-svm-integration-decision` | SVM and SWMMU integration decision | kernel_commit=2555127db3f852222e205d5c2544731c8503a7d6 | 未記録 | planning-recorded | 明示なし |
| `2026-10-29_083000+0900-svm-integration-start` | SVM integration: 7.4 merge-window baseline | kernel_commit=c339f4010dea8b0d754f84ace70cd1b089878ef8 | Plain NoMMU runner KUnit: 847 passed; 0 failed; 33 skipped | baseline-complete | 明示なし |
| `2026-10-29_084700+0900-sas-arch-port` | First SVM integration patch: SAS UML architecture base | kernel_commit=1a8b4f48f2d1fbff4402e4b99af06f4253dac9a5 | Plain NoMMU runner KUnit: 847 passed; 0 failed; 33 skipped; 880 total | arch-port-complete | 明示なし |
| `2026-10-29_092200+0900-svm-naming-and-table-contract` | SVM integration: naming and two-level table boundary | kernel_commit=27c2dbdc44a23dc079957c342518e4344e954e36 | 1,026 total; 963 passed; 63 skipped; 0 failed | naming-committed-table-design-pending | 明示なし |
| `2026-10-29_093600+0900-svm-pagetable-core` | Architecture-neutral SVM two-level page table | kernel_commit=7721a4f76abad1678d51e1fe3eab8d0892517570 | 1,030 total, 967 pass, 63 skip, 0 fail | common-table-core-complete | 明示なし |
| `2026-10-29_095400+0900-svm-plugin-kernel-tree` | SVM GCC plugin placed in the kernel tree | kernel_commit=8fb1515ed3b885f551d53488ec7b4eab58dc178a | 1,030 total; 967 passed; 63 skipped; 0 failed | plugin-placement-complete-runtime-pending | 明示なし |
| `2026-10-29_102900+0900-svm-nommu-mremap` | Preserve the NOMMU VMA range during mremap | kernel_commit=38471c8436f68095fbde645ff9987d73ce5105e4 | KUnit infrastructure and full suite, mem=1G: 967 passed; 0 failed; 63 skipped | focused-fix-complete-integration-pending | Current-tree guest kselftest build / Not accepted / — / — / — / Host GCC -static binary was rejected… |
| `2026-10-29_103800+0900-svm-table-uapi` | Share the SVM two-level table format with userspace | kernel_commit=129f26c97d773841a7d48c3f5ba8d5e4cdded361 | Parse of the same boot with kunit.py parse --json / Exit 0; SVM table 4 passed, 0 failed/skipped; JSON. The 64-bit test … | table-format-contract-complete-runtime-pending | 明示なし |
| `2026-10-29_104300+0900-svm-libgcc-hooks` | Separate ARM SVM split-stack hooks from common libgcc code | gcc_commit=f95d8fa83212a47092943cd421a01de6fb3cb1c1 | Continue the kernel UML per-mm table/host-alias path independently. GCC core follows its own branch and must next gain a… | focused-hook-extraction-complete-full-gcc-integration-pending | 明示なし |
| `2026-10-29_105200+0900-uml-svm-table-window` | Reserve a UML host window for user-readable SVM table pages | kernel_commit=fbfe66dc2347b70812fc2fec754a761ada99b3e8 | timeout 90 /tmp/svm-7.4-sas-arch-build/linux mem=1G console=tty kunit.filter_glob=svm_pagetable kunit_shutdown=halt / UM… | reservation-complete-page-publication-pending | 明示なし |
| `2026-10-29_110200+0900-uml-svm-mm-table` | UML per-mm SVM table lifecycle | source_sha=acb92ec950b057098fe2ab82e1a2074a43886f41 | UML boot with mem=1G kunit.filter_glob=*svm*table* kunit_shutdown=halt: exit 0, explicit halt; 5/5 focused tests pass. S… | 明示なし | 明示なし |
| `2026-10-29_110800+0900-uml-svm-table-activation` | UML SVM table host alias activation | source_sha=2a16100a2895d1fca6e867534c47e4794fcccdc6 | Focused UML boot with mem=1G kunit.filter_glob=*svm*table* kunit_shutdown=halt: exit 0, normal explicit halt. 6/6 tests … | 明示なし | 明示なし |
| `2026-10-29_111200+0900-uml-svm-table-fastpath` | UML SVM table alias fast path | 未記録 | Focused KUnit boot with mem=1G kunit.filter_glob=*svm*table* kunit_shutdown=halt: exit 0 and explicit halt, 6/6 tests pa… | 明示なし | 明示なし |
| `2026-10-29_112100+0900-svm-abi-note` | Shared SVM FDPIC ABI note parser | source_sha=c0037415d2288364dfeb3abfd6dafb9dd338b7f2 | Focused *svm* KUnit boot with mem=1G and explicit halt: exit 0, 9/9 tests pass (table 6, note parser 3). Boot log. | 明示なし | 明示なし |
| `2026-10-29_112700+0900-svm-root-helper` | SVM L1 root prctl on SAS UML | 未記録 | Focused *svm* KUnit boot with mem=1G and explicit halt: exit 0, 10/10 tests pass. The helper test covers writable VMA su… | 明示なし | 明示なし |
| `2026-10-29_113000+0900-svm-alpine-plain-smoke` | Alpine plain userspace smoke on the SVM integration kernel | 未記録 | 未記録 | 明示なし | 明示なし |
| `2026-10-29_113400+0900-svm-noted-guest-prctl` | SVM-noted Alpine UML guest root-helper smoke | 未記録 | 未記録 | 明示なし | 明示なし |
| `2026-10-29_113500+0900-svm-table-range` | Bounded SVM page-table range operations | 未記録 | Focused *svm* KUnit with mem=1G and explicit halt: exit 0; 12/12 pass. New cases cover a range crossing a 2 MiB leaf bou… | 明示なし | 明示なし |
| `2026-10-29_114300+0900-svm-mmap-boundary` | SVM VA mapping at the NOMMU syscall boundary | 未記録 | UML SAS/table build: exit 0; focused *svm* KUnit 12/12 pass, including svm_user_mmap() and svm_user_munmap() in the root… | 明示なし | 明示なし |
| `2026-10-29_114700+0900-svm-va-reuse` | Per-mm SVM VA reuse on SAS UML | 未記録 | Focused *svm* KUnit with mem=1G and explicit halt: exit 0, 12/12 pass. The root-helper test also checks one-page VA reus… | 明示なし | 明示なし |
| `2026-10-29_115100+0900-svm-mremap-shrink` | SVM mremap shrink through shared NOMMU VMA code | 未記録 | 未記録 | 明示なし | 明示なし |
| `2026-10-29_122100+0900-svm-plugin-selftest` | SVM GCC plugin translation kselftest | 未記録 | Same static PIE in the Alpine NOMMU SAS UML guest: TAP 2/2 pass (plugin load/store and VA munmap), exit 0 and normal pow… | 明示なし | 明示なし |
| `2026-10-29_122600+0900-svm-table-writer` | Serialize SVM table activation with mmap writers | 未記録 | Focused *svm* KUnit: 13/13 pass, exit 0 and explicit halt, including the mmap-writer blocking test. Boot. | 明示なし | 明示なし |
| `2026-10-29_123500+0900-svm-reverse-lookup` | Size-checked SVM PA-to-VA lookup | 未記録 | Focused SVM KUnit: 14/14 pass, normal explicit halt. Tests cover unique and zero-size queries, short ranges, missing PA,… | 明示なし | 明示なし |
| `2026-10-29_125800+0900-svm-uaccess` | Page-aware SVM syscall usercopy | 未記録 | Full KUnit: 1,041 tests, 978 pass / 63 skip / 0 fail, explicit halt and exit 0. New coverage includes cross-page bulk an… | 明示なし | 明示なし |
| `2026-10-29_130200+0900-musl-bootstrap-design` | Review gate: musl SVM root storage and bootstrap transition | source_sha=55137332572c8ed0ebde255ecd0eeaafc67c1453 | Current completed gates remain: full local KUnit 978 pass / 63 skip / 0 fail; guest SVM plugin/usercopy TAP 5/5; plain N… | 明示なし | 明示なし |
| `2026-10-29_134200+0900-svm-tls-bootstrap` | SVM TLS root bootstrap gate | source_sha=90bee3f377033ea80895497a824d539897b77e96 | 1042 total / 979 pass / 63 skip / 0 fail | 明示なし | 明示なし |
| `2026-10-29_135000+0900-musl-tls-bootstrap` | Musl private root and static/dynamic bootstrap | source_sha=dbc2240bbf2cb42a35d0b1f1858d3dacc3eb1cd2; source_sha=90bee3f377033ea80895497a824d539897b77e96 | 未記録 | 明示なし | 明示なし |
| `2026-10-29_135800+0900-svm-aggregate-zero` | Bounded aggregate zero stores in the SVM plugin | 未記録 | "GitAuthor: Hajime Tazaki" <thehajime@gmail.com> (authored:1/1=100%,added_lines:14/14=100%,authored:4/1=100%,added_lines… | 明示なし | 明示なし |
| `2026-10-29_140900+0900-musl-thread-boundaries` | Musl SVM thread TLS and assembly boundaries | 未記録 | 未記録 | 明示なし | 明示なし |
| `2026-10-29_142100+0900-svm-ci-gate` | Repeatable SAS SVM kernel/plugin integration gate | source_sha=532883f8c9cf38a5b9740be7f79a1e59e84458d3 | Require TAP 9/9 and normal poweroff, and every required SVM KUnit suite to pass without skips. Preserve config, raw logs… | 明示なし | 明示なし |
| `2026-10-29_142700+0900-svm-ci-cloud-success` | Fresh cloud SVM UML gate passed | source_sha=532883f8c9cf38a5b9740be7f79a1e59e84458d3 | 1042 total / 979 pass / 63 skip / 0 failed | 明示なし | 明示なし |
| `2026-10-29_143400+0900-alpine-gcc14-svm` | Alpine GCC 14 SVM compiler/libc gate | 未記録 | 未記録 | 明示なし | 明示なし |
| `2026-10-29_144300+0900-svm-sysroot-compiler` | Usable retained SVM sysroot compiler | 未記録 | 未記録 | 明示なし | 明示なし |
| `2026-10-29_144900+0900-svm-signed-apk` | Signed SVM APK repository/install/runtime gate | 未記録 | 未記録 | 明示なし | 明示なし |
| `2026-10-29_152100+0900-svm-native-usercopy-recovery` | Native usercopy recovery: fresh cloud gate passed | source_sha=1e7922e34d9c79251e16a65140b7cf35791cfc7a | 1042 total / 979 pass / 63 skip / 0 failed | 明示なし | 明示なし |
| `2026-10-29_154100+0900-svm-userspace-ci` | Repeatable signed Alpine userspace CI gate | source_sha=0a5a04a2552e1cff7a6a6d4c6e749f67eab240b2 | Kernel job performs fresh configure/build, full KUnit and plugin guest TAP 10/10, then uploads the exact runnable kernel… | 明示なし | 明示なし |
| `2026-10-29_160600+0900-svm-userspace-cloud-success` | Combined kernel and signed Alpine userspace CI | source_sha=0a5a04a2552e1cff7a6a6d4c6e749f67eab240b2; source_sha=42067ae97fde56935eb4c40f1d54564138fbd737 | Full KUnit: 1042 total, 979 pass, 63 skip, 0 fail/crash/error pass | 明示なし | 明示なし |
| `2026-10-29_161700+0900-private-source-containment` | Optional GitHub owner/support cleanup follow-up — draft only | source_sha=0a5a04a2552e1cff7a6a6d4c6e749f67eab240b2; source_sha=1a8b4f48f2d1fbff4402e4b99af06f4253dac9a5 | 未記録 | 明示なし | 明示なし |
| `2026-10-29_162000+0900-arm32-baseline` | Local ARM32 AN547 boot and shared page table gate | source_sha=31f029fd76ebc5cbfa82102788ada42cc8ef3242; source_sha=6c2ad75dfbfcde23ad819fa79b3f780c0d7c7e0f | 4. With HAVE_ARM_ARCH_TIMER_MEM=y, QEMU 8.2.2 AN547 boots, initializes the 32 MHz counter/clockevent, runs the common SV… | 明示なし | 明示なし |
| `2026-10-29_163000+0900-arm-svm-arena` | ARM SVM contiguous arena backend | source_sha=578801c7c11f3aaeff1f87c291738ba78de2e180 | Local AN547 boot with stock GCC 13.3 kernel compiler and QEMU 8.2.2 passes | 明示なし | 明示なし |
| `2026-10-29_173000+0900-arm-svm-compiler` | Local SVM ARM compiler and kernel-tree plugin gate | source_sha=40b870df56afbf40a90584c9d02b2bbf21949ff9; source_sha=f95d8fa83212a47092943cd421a01de6fb3cb1c1 | Existing ARM SVM DejaGNU fixtures: 26 files, 129 expected passes, no unexpected failures or unresolved tests in final co… | 明示なし | 明示なし |
| `2026-10-29_174600+0900-svm-common-mmap-capability` | Architecture-neutral SVM syscall capability | source_sha=c62b9f2ed4ccf01e27e224938e6f27c7309f79ff | SAS UML: focused SVM KUnit 16/16, no skips/failures; guest kselftest 10/10 and normal powerdown. | 明示なし | 明示なし |
| `2026-10-29_180000+0900-arm-svm-mm-lifetime` | ARM SVM per-mm arena lifetime | source_sha=ea5f858e46fc1336ac0bd729ba7f0527db2f7e41 | AN547 QEMU passes 11/11 with normal halt: existing ARM layout/capacity/ownership (3), new lazy mm lifecycle and copied-c… | 明示なし | 明示なし |
| `2026-10-29_181400+0900-musl-cancel-signal` | Actual musl cancellation and signal runtime gate | source_sha=3938047b5012626d8e3e2bae53d4c6a00901ca9c | Added a retained fixture/source checksum and documentation in main/musl. Against the existing installed SVM musl and ret… | 明示なし | 明示なし |
| `2026-10-29_183600+0900-svm-atomic-synchronization` | SVM atomic builtin operands and musl synchronization | source_sha=2bd60916d793050a07dc2457476d43541e24a76f; source_sha=e9507ee406aa87399b9651ae56fa50be7685442a | Core kselftest, default plugin: 10/10, normal powerdown 1042 total; 979 pass, 63 skip, 0 failed/crashed/errors | 明示なし | 明示なし |
| `2026-10-29_183900+0900-svm-helper-arch-hook` | Common SVM helper dispatch and architecture backend | 未記録 | SVM guest kselftest including atomic regression: 10/10 and normal powerdown 16/16, 0 skips/failures | 明示なし | 明示なし |
| `2026-10-29_185600+0900-arm-buildroot-sdk` | ARM Buildroot SDK and kernel ABI separation | source_sha=d2e171b1f0dc2960ad0ddd634c99cfe25f2faba6; source_sha=f95d8fa83212a47092943cd421a01de6fb3cb1c1 | Integrated AN547 QEMU KUnit: 11/11, no failures/skips, normal System halted compile/link pass | 明示なし | 明示なし |
| `2026-10-29_191000+0900-arm-carry-runtime` | ARM carry runtime control: fork isolation and split-stack arguments | 未記録 | TAP2/2, normal System halted. | 明示なし | 明示なし |
| `2026-10-29_192000+0900-an547-uart-irq` | AN547 UART interrupt ordering | source_sha=c3540c8432849a81c9710c82e56d3513796046a5 | IRQ17 from the preceding runtime log resolves to mps2_uart_rxirq, not the timer. Linux's arm,mps2-uart binding and drive… | 明示なし | 明示なし |
| `2026-10-29_192500+0900-private-ci-preparation` | Private CI preparation draft (not deployed) | 未記録 | ARM currently has separate local SDK/control execution and integrated KUnit11/11; | 明示なし | 明示なし |
| `2026-10-29_201000+0900-docker-self-hosted` | Private Docker runner pool | source_sha=11d5960a326750d5838078e36cf38b85af677262 | KUnit passes16/16 without expanding capabilities. ARM carry comparison passes | 明示なし | 明示なし |
| `2026-10-29_211400+0900-shared-vma-shrink` | Shared MMU/NOMMU VMA shrink transaction | source_sha=137de9e5333b5cca68b98b5b23c32403b55f0b44 | Shared implementation + failure/tail tests: 30/30 pass, ASan/UBSan clean 29/29 pass | 明示なし | 明示なし |
| `2026-10-29_214500+0900-shared-vma-tail-unmap` | Shared VMA transaction for NOMMU tail unmap | source_sha=46fd549a1eeaaf3af1153f8655cc67c56988850a | Before backend refactor: expanded actual syscall guest12/12. | 明示なし | 明示なし |
| `2026-10-29_215000+0900-arm-docker-ci-preparation` | Private Docker runner pool | source_sha=f95d8fa83212a47092943cd421a01de6fb3cb1c1; source_sha=c3540c8432849a81c9710c82e56d3513796046a5 | KUnit passes16/16 without expanding capabilities. ARM carry comparison passes | 明示なし | 明示なし |
| `2026-10-29_225500+0900-full-ci-migration` | — | 未記録 | 未記録 | no summary document | 明示なし |
| `2026-10-30_000100+0900-vma-split-uml-runtime` | 共通VMA split / 旧UML runtime CI移植の工程記録 | source_sha=1a67ef19a72b1fd68c1977dd9cfa68b0e8782ecf; source_sha=a36e304905d4155246f40ba6a3328cfd19095388 | musl public cloneが仮想stackをそのままassemblyに渡すSIGSEGVを旧legacy testで再現。x86_64 native-stack hookをpthread/public cloneで共有。通常musl… | 明示なし | 明示なし |
| `2026-10-30_002000+0900-sas-syscall-prefix` | SAS syscall捕捉範囲の修正 / runtime private CI成功 | source_sha=f1d8fba709aebf7c5bda83e3023587bf00b12c70 | Run40894339609 at c422e328 passed shared VMA33, core KUnit979pass/63skip and mapping14, but its native PID1 runner repor… | 明示なし | 明示なし |
| `2026-10-30_013000+0900-full-inventory` | — | source_sha=c422e328155c84be03e2596017e02c282a5d124b | 未記録 | 明示なし | 明示なし |
| `2026-10-30_014500+0900-installed-rootfs` | — | source_sha=6b80b8c275a7de28256ec91db38b6a6eec334bd7 | 6b80b8c275a7de28256ec91db38b6a6eec334bd7 のbuilder/driverを使い、fresh BusyBox r9 build完了（6分40秒）。全APK12件の署名検証、通常trustでmusl-no… | 明示なし | 明示なし |
| `2026-10-30_014500+0900-optimized-userspace` | — | source_sha=6b80b8c275a7de28256ec91db38b6a6eec334bd7; source_sha=1ddf657430c2ac00dbf362dbb429f8e2b8411021 | 3705ac7e991bでlocal MEM_REFへの直接アクセスと、その内側のADDR_EXPR変換を整合。修正前はchild stack/varargs試験でSIGSEGV、修正後5/5PASS。standalone &localの通… | 明示なし | 明示なし |
| `2026-10-30_022500+0900-aggregate-prefix` | — | source_sha=3f9a3459de12472799c97ee9c2e7db052ef21b99; source_sha=c339f4010dea8b0d754f84ace70cd1b089878ef8 | 未記録 | 明示なし | 明示なし |
| `2026-10-30_030000+0900-ci-success` | Private CI stage completion — 2026-10-30 03:00 JST | 未記録 | 6b80b8c275a7 / 40913526346 / 全ジョブSUCCESS / 24設定×6KUnit構成、checkpatch、GCC26fixtures/129、ARM storage11/current carry rootfs… | 明示なし | 明示なし |
| `2026-10-30_033500+0900-vma-backing` | 共通 VMA と SVM backing の接続（第一段階） | source_sha=c339f4010dea8b0d754f84ace70cd1b089878ef8; source_sha=8f49935ecceeb94821e9be51f89e9f66bd6de8fb | 初回 full KUnit: 979 pass / 1 fail / 63 skip。dma-buf-fence-chain.test_wait_backward が kthread_stop の戻り値 -EINTR で失敗。SVM sui… | 明示なし | 明示なし |
| `2026-10-30_034500+0900-va-copy-ltp` | va_copy / signed Alpine system / focused LTP | source_sha=ecc8ead833fec7f0844b45f1b67628ca6c651288; source_sha=1bb350a1cd55501173e33f1836a674494f2cb48b | Fresh signed musl r12 packages: 6 verified; 42 instrumented programs: 198 pass / 1 NX skip. Eight varargs variants cover… | 明示なし | 明示なし |
| `2026-10-30_034500+0900-va-placement` | VA hint / MAP_FIXED_NOREPLACE / 非SVM build修正 | source_sha=42c0b57e38e8bc2870d6ddfc5cee6bb4eab95b42 | 新guestケース15は保存した変更前kernelでFAILし、PID1非zero終了によるpanicを伴う（意図したnegative proof）。同じfixtureを変更後kernelで実行すると15/15・正常poweroff。 | 明示なし | 明示なし |
| `2026-10-30_035300+0900-ltp-ci-success` | Fresh 42-program / installed system / focused LTP CI SUCCESS | source_sha=ecc8ead833fec7f0844b45f1b67628ca6c651288; source_sha=c339f4010dea8b0d754f84ace70cd1b089878ef8 | Fresh signed BusyBox r9 APK12→通常trustでmatching muslと導入→system6/6・正常poweroff。 | 明示なし | 明示なし |
| `2026-10-30_040600+0900-runtime-controls` | MMU / plain NOMMU control rootfs と8 runtime条件 | source_sha=e13839842e3834b9c5839594d4d45e8421d55229; source_sha=229115b23f570820632fbdafb21a24024710fe19 | MMU / ptrace / seccomp / 各6/6 | 明示なし | 明示なし |
| `2026-10-30_043100+0900-shared-unmap` | MMU / SVM NOMMU の range unmap 共通化 | source_sha=e24de54bcf2a69cca293f67aec762ddaade72bbf; source_sha=160e6ed7e519e648ee84284510f6f70425ec60c0 | 保存した変更前kernel: case16 FAIL、PID1非zero終了によるpanicを含むnegative proof。変更後の再build: 16/16・正常poweroff。 | 明示なし | 明示なし |
| `2026-10-30_050000+0900-controls-ci` | 非SVM runtime controls — fresh private CI 成功 | source_sha=229115b23f570820632fbdafb21a24024710fe19 | 5つの fresh kernel、8 runtime条件×system6 = 48 pass /0 fail。MMU ptrace/seccomp、MMU-TT seccomp、plain runner ptrace/seccomp、run… | 明示なし | 明示なし |
| `2026-10-30_050500+0900-fixed-mapping` | MAP_FIXED replacement / native VA boundary | source_sha=f74a979aaf02d4e631a6a74cf477d852ae9e01fa; source_sha=c339f4010dea8b0d754f84ace70cd1b089878ef8 | 同じcase17でbefore MAP_FIXED middle replacement FAIL → after 17/17 PASS、正常poweroff。元のprefix/suffix、new zero data、unaligned … | 明示なし | 明示なし |
| `2026-10-30_051200+0900-file-vma` | File-backed VMA split / interval tree — 工程完了 | source_sha=6094f871134ade3a3079279837b360885642a732; source_sha=c339f4010dea8b0d754f84ace70cd1b089878ef8 | 最終同一fixture: before f74は18/19/20全FAIL→after 20/20 PASS。PID1失敗によるbefore panicも保持。 | 明示なし | 明示なし |
| `2026-10-30_052000+0900-full-ci-42` | Full configured private CI — 42c0 success | source_sha=42c0b57e38e8bc2870d6ddfc5cee6bb4eab95b42 | Actual SVM runtime: seccomp/zpoline各14、計28 kunit980pass/63skip、guest15/native2 | 明示なし | 明示なし |
| `2026-10-30_052000+0900-new-backing` | In-place anonymous mremap / backing replacement | source_sha=258effc9a47b9a440a323b64ab50526c42fa64bb; source_sha=c339f4010dea8b0d754f84ace70cd1b089878ef8 | 追加guest21: before FAIL→after 21/21 PASS。旧データ保持、新領域zero、隣接collision/out-of-window失敗で旧mapping保持。正常poweroff。 | 明示なし | 明示なし |
| `2026-10-30_053500+0900-vma-move` | Whole anonymous VMA move | source_sha=c33bea0eb470833f9b1cbc92a05aa09d128848a5; source_sha=c339f4010dea8b0d754f84ace70cd1b089878ef8 | before guest22/23 FAIL→after 23/23 PASS。MAYMOVEで旧data・新page zero・隣接data保持、old VA再利用。fixed targetの中央2page置換でprefix/suffix… | 明示なし | 明示なし |
| `2026-10-30_063100+0900-control-selftests` | 再開工程: 非SVMの旧UML selftests | 未記録 | 6 negative result mutations全拒否、strict checkpatch0/0/0。 | 明示なし | 明示なし |
| `2026-10-30_071000+0900-file-vma-move` | ファイルVMAのmremap移動 | source_sha=c339f4010dea8b0d754f84ace70cd1b089878ef8; source_sha=977f714c610207db504e14f0b926ef4fee6872c3 | 同一fixtureでbeforeは1-23成功/24失敗、after24/24成功。追加試験は非zero file offsetのmappingをhead trim後、fd close後に固定移動する。backing identity、pr… | 明示なし | 明示なし |
| `2026-10-30_071400+0900-control-mapping` | 通常NOMMU mmap/mremap試験を対照CIへ追加 | source_sha=c339f4010dea8b0d754f84ace70cd1b089878ef8; source_sha=fef4da041c880a0ac081ff0d427894915110c7b2 | local8条件はselftests301pass/91skip、system48pass。追加mapping2本だけでは107pass/5skip。MMU3条件は各49pass0skip、plain runner ptrace/secco… | 明示なし | 明示なし |
| `2026-10-30_082100+0900-ltp-payload-report` | LTP 成果物分離と private issue #4 レポート経路 | 未記録 | local fresh Docker producer → export（tests3本とmanifestのみ） → buildを拒否するconsumer driver → 実統合kernelで102pass/0fail/0broken/0… | 明示なし | 明示なし |
| `2026-10-30_085200+0900-data-alias-protection` | UML data alias / mprotect 工程 | source_sha=6a217b4d0863df871000ed546b4d596bd0219f22 | local隔離Docker: libc-free guest27/27をseccompとzpolineの両方、native2/2。case25 executable aliasの有効/無効syscall、case26部分protect/ne… | 明示なし | 明示なし |
| `2026-10-30_094500+0900-bootstrap-fork` | UML bootstrap / eager fork 工程記録 | 未記録 | 修正前raw28はfork失敗、private forkだけの段階ではraw29 shared失敗を再現。最終localはseccomp/zpoline各29、native2、KUnit983pass63skip、ARM32 storage… | 明示なし | 明示なし |
| `2026-10-30_100500+0900-protection-growth-ci-boot` | mprotect growth 共通化 / CI probe boot 工程 | 未記録 | local: guest seccomp/zpoline各30、native2、KUnit983pass63skip、VMA ASan/UBSan34pass、ARM storage12、plain NOMMU objects、real M… | 明示なし | 明示なし |
| `2026-10-30_103500+0900-ltp-global-fields-fence` | LTP global array fields / fence waiter 工程記録 | 未記録 | 修正後local MMU aggregate875pass30skip、SVM983pass63skip、raw seccomp/zpoline各30/native2。focused3casesは各backend3回成功。local修正前f… | 明示なし | 明示なし |
| `2026-10-30_113500+0900-full-ltp-producer` | Full LTP producer / Kirk UML 接続の工程記録 | source_sha=1bb350a1cd55501173e33f1836a674494f2cb48b | CI に full producer の build/install を接続。既存3件 runtime102と full runtime は区別する。旧全体CIの完全復元ではない。5個の固定patch/license dataだけ、nest… | 明示なし | 明示なし |
| `2026-10-30_125500+0900-full-ltp-runtime` | 全 LTP 実行接続と異常終了調査 | 未記録 | 595ea454d94c の aggregate40990194710 SUCCESS と issue #4 PASS 実投稿 を確認。これは既存 focused runtime 等のゲート成功で、全 LTP runtime 成功を意味しな… | 明示なし | 明示なし |
| `2026-10-30_130300+0900-spawn-io-uring` | spawn と io_uring の full LTP 障害修正 | 未記録 | 旧SDKでのfull seccompは1477選択中1473記録、4193 assertion pass /9 fail /174 broken /1021 skip /7 warnings。残るio_uring01〜04の前で停止し、mc… | 明示なし | 明示なし |
| `2026-10-30_134300+0900-full-ltp-ci` | Full SVM LTP と filesystem producer の接続 | 未記録 | 修正版 musl の旧 SIGSEGV19ケース＋io_uring01を両mode再試験し、SIGSEGVは全40実行で0。acct02は診断rootfsへのhelper配置後も両mode成功。検証済みfull imageで14 selec… | 明示なし | 明示なし |
| `2026-10-30_153500+0900-netperf-ci` | 2026-10-30 15:35 JST — netperf loopback CI の追加 | source_sha=afc51ff9764741da4ed6702651fba9d9c23f8557; source_sha=d1f907e273e0663b81e2fcd3b630ebcf27f40ae5 | svm_ci_report_test.py: 11 tests PASS。成功・失敗・不足・矛盾したnetperf結果と数値を検査。 | 明示なし | 明示なし |
| `2026-10-30_163800+0900-netperf-matrix` | 2026-10-30 16:38 JST — 15-case netperf matrix / push CI | source_sha=0b11cc089c004625962ab1352d1259151868e5b5; source_sha=5c4d2def85461df3fb1ee5bd04edf00a18812fc5 | Result /tmp/svm-netperf-ci-legacy-r2/summary.json: status PASS, seccomp 15/15 and zpoline 15/15. Single-run values at 10… | 明示なし | 明示なし |
| `2026-10-30_210800+0900-iperf3-lmbench` | iperf3 / lmbench 旧 CI 移植（2026-10-30 21:08 JST） | source_sha=391400d4c3fa2ad6b645cebb8ee35a20b2dee105; source_sha=9667430af204c2fcee388dc5f5d8a162c43e05a2 | iperf3 commit 391400d: pinned iperf3 3.21 を SVM SDK でビルド。union callback 引数の生ポインタ読み出しを instrumented memcpy にする互換 patch を追… | 明示なし | 明示なし |
| `2026-10-31_063500+0900-aports-apk-producer` | private aports / APK producer 工程記録 | source_sha=1ddf657430c2ac00dbf362dbb429f8e2b8411021; source_sha=50d18161d7f9578492f2d9b35b7a6c8acba71265 | 基準 8a711f4 full CI 41070111196 は全必須 SUCCESS、issue #4 PASS。 | 明示なし | 明示なし |
| `2026-10-31_100800+0900-apk-benchmark-parallel` | APK producer と benchmark 分離の実 CI | source_sha=4695d93f5ae60a259b97e3b509636c7cf7700e5d | private Linux source 4695d93f5ae60a259b97e3b509636c7cf7700e5d を full CI 41146767933 で検証し、issue #4 PASS 投稿 を確認した。全必須 gate… | 明示なし | 明示なし |
| `2026-10-31_124100+0900-nginx-fork-runner-handoff` | nginx負荷・fork回帰とrunner間handoff | source_sha=019f34f429d08383eafca30a52a5c1d2bace2c26; source_sha=8e70d6d728ece1a25783293b49cd42cba15b8f66 | 固定点: linux-private 019f34f。fresh full CI 41159502372 は 2026-10-31 11:19:53–12:40:37 JST、1時間20分44秒で全必須SUCCESS。issue #4 PA… | 明示なし | 明示なし |
| `2026-10-31_134300+0900-fixed-remap-oom-ci-variance` | MREMAP_FIXED backing OOM と旧suite追加試験 | source_sha=ca73a647e0f03450bf08cc71cd999cc751cb5784; source_sha=b5a63655eb3f8430bb2a82bcb35a9771e2a7faf2 | ca73a647 は固定移動先を失う backing 割当失敗を修正。修正前の local 1 GiB UML guest は TAP1–37 通過後 TAP38 失敗、修正後は両 mode 38/38、KUnit 992 pass/63 … | 明示なし | 明示なし |
| `2026-10-31_152500+0900-kunit-shards-arm-count` | KUnit shard化とARM storage期待件数 | source_sha=e9a6f2081467f691ca2a4222eb4cb6908985b2f7; source_sha=34a74303e65875c9b123df891f67ed526625a74b | b5 full CI41169669783とissue #4 PASSが直前の確定基準。旧24設定×6構成は最長約79分、full約1時間26分。 | 明示なし | 明示なし |
| `2026-10-31_173700+0900-hint-protection-full-ci` | occupied hint / PROT_NONE の fresh full CI | source_sha=5b89eac66d97f3342bbe3e579a83525a883058ac | full CI 41179484067 / issue #4 PASS | 明示なし | 明示なし |
| `2026-10-31_180100+0900-fixed-mremap-preparation` | 固定 SVM mremap の遅延 allocation 保全 | source_sha=947c73a3921d185bd30b0acfdbbe0e54cb9fdc9e; source_sha=fdb2738f068bd1a02a2d70e5073b49adf6cf6ec4 | 最初の試作はunmap前に予約したiteratorをtree変更後に再利用し、guest TAP23でmas_update_gap panicを再現したため破棄。最終候補はlocal fresh UMLでKUnit994pass/63ski… | 明示なし | 明示なし |
| `2026-10-31_181100+0900-private-aports-reference` | private aports 旧APK producer 参照点 | source_sha=f82c5fd586b067447cc4ef002aba329ef0da2eec; source_sha=62fb67ec8b15c3ac95f79dca35ccbad471948845 | 未記録 | 明示なし | 明示なし |
| `2026-10-31_194000+0900-fixed-mremap-fresh-ci` | Fixed mremap leaf preparation: fresh full CI | source_sha=fdb2738f068bd1a02a2d70e5073b49adf6cf6ec4; source_sha=947c73a3921d185bd30b0acfdbbe0e54cb9fdc9e | 2026-10-31 19:40 JST. Private source fdb2738f068bd1a02a2d70e5073b49adf6cf6ec4 includes 947c73a: fixed mremap prepares th… | 明示なし | 明示なし |
| `2026-10-31_213500+0900-nginx-load-matrix` | nginx in-guest load matrix — fresh private gate | source_sha=632fd0600fe81e5e9362a5eb1761332eaa6b34e6 | Issue #4 PASS report — same source and attempt, 2026-10-31 21:34 JST. | 明示なし | 明示なし |
| `2026-10-31_220000+0900-aports-app-release-policy` | private aports Release と GitHub App policy | source_sha=e9b4d560082d94189f5e68bdc0872fc283a2c84a; source_sha=bcd2ba49218906704ab6c1aa796996da409d3eb1 | 未記録 | 明示なし | 明示なし |
| `2026-11-01_072702+0900-aports-hosted-retry` | Private aports Release producer hosted retry | kernel_commit=91160e8b9d6f525fe11f5558fa02c0971d21b0ab | Kernel build; KUnit infrastructure and SVM tests: Unrun failed | failed-before-runner-start | 明示なし |
| `2026-11-01_074459+0900-arm-mpu-boundary` | ARM PMSAv8 region-count boundary review | kernel_commit=9c412e81bd66105e6817bb40acba988983b71c22 | KUnit infrastructure: 1 passed; 0 failed; 0 skipped | local-regression-pass-boundary-not-exercised | 明示なし |
| `2026-11-01_080943+0900-apk-local-release` | Private APK Release from a local exact-source producer | kernel_commit=dbdd45bbc87765a85be35523d8c6fb7d2104d9c5 | Payload Python unit tests: 3 passed; 0 failed; 0 skipped | local-producer-pass-actions-producer-unrun | 明示なし |
| `2026-11-01_082240+0900-release-preflight` | Release App-secret preflight on the exact Linux source | kernel_commit=dbdd45bbc87765a85be35523d8c6fb7d2104d9c5 | Report and payload unit tests: Passed passed | success-checkpatch-only | 明示なし |
| `2026-11-01_084600+0900-internal-full-dbdd` | Same-source internal APK full CI baseline | kernel_commit=dbdd45bbc87765a85be35523d8c6fb7d2104d9c5 | KUnit 12 configuration shards: 12 passed; 0 failed; 0 skipped | success | 明示なし |
| `2026-11-01_091200+0900-release-contract-repair` | Private APK Release contract failure and corrected packaging | source_sha=dbdd45bbc87765a85be35523d8c6fb7d2104d9c5; kernel_commit=dbdd45bbc87765a85be35523d8c6fb7d2104d9c5 | kunit (svm-sas shard 1): cancelled failure | corrected-release-retest-running | 明示なし |
| `2026-11-01_093507+0900-ci-cache-ltp-split` | Private CI compiler caches and independent LTP job | kernel_commit=e655ce5e0c1a276a7a995f6852c8f687b84a8aab | KUnit ccache design: Six profiles × two shards configured passed; 0 syntax findings failed; Warm/cold comparison unrun s… | review-branch-validated-full-ci-pending | 明示なし |
| `2026-11-01_102035+0900-release-full-pass-cold-start` | Same-source Release full CI and exact-source next APK payload | source_sha=dbdd45bbc87765a85be35523d8c6fb7d2104d9c5; kernel_commit=dbdd45bbc87765a85be35523d8c6fb7d2104d9c5 | core-alpine-and-arm-storage / runtime-controls: skipped skipped | release-full-pass-next-cold-ci-running | 明示なし |
| `2026-11-01_103055+0900-ltp-prompt-refresh` | External LTP build task prompt refresh | kernel_commit=8eed5debe9856c3be6d8fcae6756065d386ed347 | Kernel build, KUnit, guest and LTP tests for this record: Unrun passed | docs-only-complete | 明示なし |
| `2026-11-01_112926+0900-ltp-prebuild-fix-apk-release` | LTP prebuild correction and exact-source private APK Release | kernel_commit=3c4bb95da9f745f21b0d2181db4980a6e2abecfb | LTP compatibility correction / PASS locally / payload unit 9/9; suite payload 12/12; filesystem-tools 6/6 / 0 / 0 / A so… | running | 明示なし |
| `2026-11-01_134250+0900-release-consumer-kunit-runner` | Private Release consumer and CI runner review | kernel_commit=3c4bb95da9f745f21b0d2181db4980a6e2abecfb | KUnit infrastructure and dedicated SVM suites: Pass pass; Six profiles, including SVM SAS. All original shard JSONs and … | completed | 明示なし |
| `2026-11-01_144900+0900-hosted-apk-producer-no-cache-ci` | Hosted private APK producer and uncached full CI | kernel_commit=dca87674bd91e605535d9f380cc9c028975c6539 | Hosted aports producer / Pass / 1/1 job / 0 / 0 / Run 41277615062, 05:36:44–05:46:09 UTC, 9m25s. App token, private Linu… | completed | 明示なし |
| `2026-11-01_170008+0900-report-checkout-isolation` | Isolated report checkout and new-source private APK Release | kernel_commit=a428d3683bf625ea70824d66232847cbadbc76ab | cea KUnit matrix: Pass pass | completed | 明示なし |
| `2026-11-01_201200+0900-app-release-file-growth` | Private APK Release consumer and SVM file-backed growth | kernel_commit=01e54ec6c68149fbd16035490d6a05b713c26b37 | Latest-source full CI and issue #4: Pass pass for core handoff; Source 01e54ec, run 41301758240:1, apk_source=internal. … | pass | 明示なし |
| `2026-11-01_214500+0900-release-arm-boundary` | Latest-source private Release gate and ARM MPU boundary | kernel_commit=01e54ec6c68149fbd16035490d6a05b713c26b37 | Latest-source full Release-mode CI: Pass pass | PASS | 明示なし |
| `2026-11-01_231400+0900-arm-bank-overlap` | ARM kernel MPU bank reload and LTP scheduling | kernel_commit=a909784e72b75c2a854c6177968ccd13158e812a | ARM storage KUnit: 6 passed; 0 failed; 0 skipped | FAIL | 明示なし |
| `2026-11-02_035228+0900-iperf-ready-apk` | iperf3 readiness and exact-source private APK handoff | kernel_commit=30afb21259767806ce180364d79f6f83a9ec249f | Core KUnit: 994 passed; 0 failed; 63 skipped | PASS | 明示なし |
| `2026-11-02_045545+0900-kunit-shm-abort` | KUnit ccache runner capacity correction | kernel_commit=96bc5595a7aa08520eee738363b4514025f078e0 | KUnit ccache wrapper: 1 inspected setup passed; 0 failed | CANCELLED | 明示なし |
| `2026-11-02_050253+0900-kunit-local-cache` | KUnit local compiler cache and exact-source private APK Release | kernel_commit=8cf6a9dca38e7b4eaba6bc6c3b03157008b3adaa | Cacheable calls: 1154 / 1368 (84.36%) | RUNNING | 明示なし |
| `2026-11-02_065500+0900-docker-retry-source` | Docker guest start and Kirk cleanup retry on the private integration branch | kernel_commit=96f178bc731c0c6799e6031c07663229a5f3dae5 | KUnit runner assignment audit: the same 12 profile/shard jobs in 8cf internal and Release-mode runs landed on different … | RUNNING | 明示なし |
| `2026-11-02_091800+0900-svm-private-remote-write` | SVM private remote-write isolation | kernel_commit=14241b46e4228c762f63707899dcf987d094b14f | KUnit infrastructure: 3 passed; 0 failed; 0 skipped | passed-focused-regression | 明示なし |
| `2026-11-02_094400+0900-svm-gup-private-write` | Writable GUP isolation for private SVM backing | kernel_commit=d44ab1f580a31075d671bfd9231bd97a87677780 | First after-fix single case: 1 passed; 0 failed; 0 skipped | passed-focused-regression | 明示なし |
| `2026-11-02_102500+0900-svm-uml-lazy-cow` | Lazy region COW for eligible UML anonymous mappings | kernel_commit=f1028a44b689c98c213a6a7ef4d2329c04c7f4c8 | Valid before-feature case: 0 passed; 1 failed; 0 skipped | passed-focused-regression | 明示なし |
| `2026-11-02_105700+0900-svm-arm-protected-bootstrap` | ARM bounded protected bootstrap: focused result | kernel_commit=8f73dd64563e233d14a3732ca4b808312e41fdd1 | ARM table KUnit: 7 passed; 0 failed; 0 skipped | focused-pass-full-integration-incomplete | 明示なし |
| `2026-11-02_120100+0900-svm-arm-root-tls-usercopy` | ARM common bootstrap, root/TLS and usercopy: focused validation | kernel_commit=3c08cc2124fe8a49177c71708ac607febe925a53 | ARM table KUnit: 8 passed; 0 failed; 0 skipped | focused-pass-full-integration-incomplete | 明示なし |
| `2026-11-02_130300+0900-svm-module-registry` | SVM module registry: owner failure isolated and repaired | kernel_commit=66d6696f098597d569f77baeae84bc04cb4aecdb | ARM table KUnit: 9 passed; 0 failed; 0 skipped | focused-pass-full-integration-incomplete | 明示なし |
| `2026-11-02_131903+0900-svm-physical-pins` | Physical pin tokens and immediate exit cleanup | kernel_commit=8a1fe9f610b7e5e20c6dbff8ab2c3c4774f8e3cd | ARM table KUnit: 11 passed; 0 failed; 0 skipped | focused-pass-full-integration-incomplete | 明示なし |
| `2026-11-02_133732+0900-svm-stack-prefix` | Protected stack-anchor prefix and mapping sequence | kernel_commit=ee950ed1c5692c1b5a9c57a321ec02c3786d6f61 | ARM table KUnit: 11 passed; 0 failed; 0 skipped | focused-pass-full-integration-incomplete | 明示なし |
| `2026-11-02_135334+0900-svm-libc-startup-errors` | Real libc reaches main after native startup pointer repair | kernel_commit=ee950ed1c5692c1b5a9c57a321ec02c3786d6f61; libc_commit=8d16ba63cdf0165b600d7649f6877995e0b3311b | Instrumented constructor/main probe: PASS pass | focused-pass-full-integration-incomplete | 明示なし |
| `2026-11-02_143857+0900-svm-thumb-jmp-root` | Initial Thumb fallback, static root registration and jmp_buf proof | kernel_commit=a88d59530c8bb0f81e3e747eb40cc3c4efa4f41c; libc_commit=51424967bf90a40839988333c9abc8a2c70bb244 | ARM KUnit: 12 passed; 0 failed; 0 skipped | focused-pass-full-integration-incomplete | 明示なし |
| `2026-11-02_145753+0900-svm-thumb-transfers` | Checked Thumb16/32 transfers and actual exception return | kernel_commit=c27c06a98daced155c5c9684bcef6d6337441f55; libc_commit=51424967bf90a40839988333c9abc8a2c70bb244 | Existing helper and protection probes: PASS pass; Helper marker and7 protection probes, invalid ABI note rejected, norma… | focused-pass-full-integration-incomplete | 明示なし |
| `2026-11-02_150501+0900-svm-word-ordering` | Checked word acquire/release fallback | kernel_commit=7a49bb377445815f9215f4094256ac56f9edf484 | Helper,7 protection probes, invalid-note rejection: PASS, required markers and normal halt pass12/10/2/1, no failures/sk… | focused-pass-full-integration-incomplete | 明示なし |
| `2026-11-02_153823+0900-svm-mpu-refill` | Bounded physical MPU refill and mapping revocation | kernel_commit=9f1d4f1ce41f7522eeb2d424172c8e7dc6402d0a; libc_commit=51424967bf90a40839988333c9abc8a2c70bb244 | Real libc canonical mmap/jmp/canaries / PASS5/5, explicit System halted | focused-pass-full-integration-incomplete | 明示なし |
| `2026-11-02_163322+0900-svm-native-exclusive` | Native exclusive retry, real atomics and policy controls | kernel_commit=d532ff4b4efbc44c26b62e9a5bb62cee48b79f54; libc_commit=51424967bf90a40839988333c9abc8a2c70bb244 | With procfs mounted, /proc/svm/lazy_pa_translation accepts off/on/diag and 0/1/2, | focused-pass-full-integration-incomplete | 明示なし |
| `2026-11-02_171000+0900-source-publication-remap` | Provisional source publication and fixed shrinking remap | source_sha=d532ff4b4efbc44c26b62e9a5bb62cee48b79f54; source_sha=22612a3074b3dd326688acc94e545281fa2defd3 | UML zpoline=0 / 42/42 TAP assertions, no failure, normal halt | 明示なし | 明示なし |
| `2026-11-02_174800+0900-r02-r03-fork-prerequisites` | R02/R03 fork prerequisites and R06 native build checkpoint | source_sha=8c08f3d8a6f94ccb05fa03d4f361c7835d9f6ffb; source_sha=977c7a711a86e3521145431cd111d489c22b9f6a | Copied-context KUnit: Before FAIL, after 1/1 PASS, halt 4/4, halt; raw clone bypass reproduced before correction | 明示なし | 明示なし |
| `2026-11-02_184109+0900-r03-r04-fork-staging` | R03/R04 detached fork staging checkpoint | source_sha=cea041a22bfa29c537e5524002695dc9647a6739; source_sha=a46be58b8dc7ebb19d874a8a0301f3572ccc6a34 | UML runtime: 42/42 in each zpoline mode 7/7 pass, normal halt | 明示なし | 明示なし |
| `2026-11-02_190601+0900-r03-allocator-tls-transactions` | R03/R04 allocator, MM history and child TLS checkpoint | source_sha=26d100a8c58a0023e344dd6e801744b6c1baf1f9; source_sha=e1b9ff67466df954b28f6e433b31c545a60df7d3 | UML relocation / 8/8 pass and halt / Includes reservation-only binding preservation | 明示なし | 明示なし |
| `2026-11-02_200105+0900-r03-r04-source-use-frames` | R03/R04 historical source consumers and declared frames | source_sha=b915b2eb483271915c7129b288f53665fb7fdac3; source_sha=ca00c0258030168a1bd551a9bfb572022c936a63 | ARM table / 28/28; includes inherited usercopy, GUP/remote and string boundaries | 明示なし | 明示なし |
| `2026-11-02_210451+0900-r03-r04-futex-entry` | R03/R04 futex and explicit entry declarations | source_sha=efd45aed3a3dd5fd87e6328e917c7909c92019be; source_sha=c84be39666b453aa7bc8c118c4f3c62b64c59689 | ARM futex / 4/4; current-backing atomics, refusal/pins, key modes, sharing and preparation/retry | 明示なし | 明示なし |
| `2026-11-02_212441+0900-r02-shared-cow-split` | R02 shared-COW VMA splitting | source_sha=2bc552162073d4f28312a54ccd47aa70484711fe; source_sha=4f599af1f330efadf96a23e1d93091555e39cf09 | After fix, isolated source / New split case1/1; COW controls4/4; accounting control1/1 | 明示なし | 明示なし |
| `2026-11-02_212959+0900-r03-r04-joint-history` | R03/R04 joint child state and explicit historical conversion | source_sha=19334d3117ae5b819895cf0882d4a5720ab844f2; source_sha=3d16fbc218053fadfb60e3ca0d9ffc0c1f7b6596 | After combined changes, ARM table suite /28/28, including existing standalone TLS/TID controls | 明示なし | 明示なし |
| `2026-11-02_214918+0900-r03-r04-signal-owner` | R03/R04 inherited owner requests and signal-action transport | source_sha=33a253d4e9226568e7afeafc6016431cf98590e8; source_sha=201099d438c2011e6ee0362760329015d84c0893 | Initial combined after run / Signal/frame17/17; registry12/13; new nested-cache assertion exposes fixture ordering error | 明示なし | 明示なし |
| `2026-11-02_220838+0900-r07-uml-build-warnings` | R07 UML warning and section-lifetime cleanup | source_sha=1b8908ab3114e1b2f5a97bf90498cd728784348e; source_sha=ebc070cf16946ff62ac2e8cb8203ee22c519b24a | 未記録 | 明示なし | 明示なし |
| `2026-11-02_223705+0900-r03-r04-altstack-signal-anchor` | R03/R04 altstack, signal lifetime and child anchor checkpoint | source_sha=05a64693d17645039d2428a23af3b2308cb368eb; source_sha=c9a5bc486751eeeb90e4a959c2c002d9b761aeaf | Integrated ARM history /14/14 pass, including both altstack cases | 明示なし | 明示なし |
| `2026-11-02_224703+0900-r03-r04-fork-coordinator` | R03/R04 complete child preparation coordinator | source_sha=43e336fefe418b54fcd62f4183bffa6cb74f0600; source_sha=747e414e6ad2e2fb7ad0650803160e8175f8b73c | ARM frame/coordinator suite /24/24 pass, clean halt, no diagnostics | 明示なし | 明示なし |
| `2026-11-02_225431+0900-r04-libc-child-cache` | R04 local libc child proof-cache lifecycle | source_sha=43e336fefe418b54fcd62f4183bffa6cb74f0600 | Corrected probes: Dynamic6 + static6 =12/12 total pass; DONE and clean halt 4 controls pass,8 expected failures, done an… | 明示なし | 明示なし |
| `2026-11-02_230719+0900-r04-cycles-libgcc-producer` | R04 DWT capability and local libgcc producer checkpoint | source_sha=df46c4680a6eda5a7f36a081dcf3133df1c4c592; source_sha=4e18e77aa6579d89b7c0a9f5d3cd0dd030f5bef8 | build is warning-free and passes4/4 with byte-identical xipImage. The first | 明示なし | 明示なし |
| `2026-11-02_233623+0900-r02-r04-accounting-dependency-lifecycle` | R02/R04 real ownership accounting and local dependency lifecycle | source_sha=f899ce4854689a31c105d61ba7369e7327bedb22; source_sha=20fb73bbd8b7fb8cf6993a7d2e217919b95387b3 | Typed descriptor arenas + mmap producer kind / ARM4/4, clean halt;3 cookies ESTALE before free,2 canonical munmap return… | 明示なし | 明示なし |
| `2026-11-02_235309+0900-r03-r04-current-backing-inverse` | R03/R04 explicit current backing and transactional scalar output | source_sha=731866075de58558579a08359140c2e7748857eb; source_sha=4b9faf967b5d3dbbcabd96602236058798b1c93f | ARM corrected selected PHYS2VIRT /4/4 pass, clean halt | 明示なし | 明示なし |
| `2026-11-03_070000+0900-r02-r04-cow-signal-integration` | R02–R04 ARM COW, signal and ownership checkpoint — 2026-11-03 JST | kernel_commit=3abc964a436083477ce157e2b6b578bd92130b05 | Dedicated ARM KUnit: 132 passed; 0 failed; Other profiles deferred skipped or unrun scope | pass-scoped | Result: PASS, 132/132 KUnit, seven MPU accesses, raw FDPIC accepted, |
| `2026-11-03_072100+0900-r04-libc-source-snapshot` | R04 combined libc source snapshot — 2026-11-03 07:21 JST | kernel_commit=3abc964a436083477ce157e2b6b578bd92130b05; libc_commit=0ffb5343a79e09c906bc18a5ee2c5577676eb655 | Build, boot and KUnit: Unrun pass | pass-source-identity | 明示なし |
| `2026-11-03_073300+0900-r04-final-source-loader-fork-baseline` | R04 paired kernel/libc loader and fork-refusal baseline — 2026-11-03 07:33 JST | kernel_commit=3abc964a436083477ce157e2b6b578bd92130b05; libc_commit=0ffb5343a79e09c906bc18a5ee2c5577676eb655 | New guest probe compile and link: 2 commands passed; 0 failed; Libraries reused from the validated source build skipped … | pass-scoped | the startup DSOs and one dlopen DSO. This is not accepted as full RELRO or |
| `2026-11-03_075200+0900-r03-r04-arm-fork-trial` | R03/R04 real ARM FDPIC fork diagnostic | kernel_commit=748d0017498bb457bdbaaae5b7c7dec641eeff04 | Probe compile and link: 2 passed; 0 failed; 0 skipped | diagnostic-only | 明示なし |
| `2026-11-03_080000+0900-r03-fork-data-isolation-trial` | R03 ARM fork basic private data isolation trial | kernel_commit=748d0017498bb457bdbaaae5b7c7dec641eeff04 | Probe compile/link: 2 passed; 0 failed; 0 skipped | diagnostic-only | 明示なし |
| `2026-11-03_080500+0900-r04-fork-descriptor-canonical-trial` | R04 inherited FDPIC descriptor canonical identity | kernel_commit=748d0017498bb457bdbaaae5b7c7dec641eeff04 | Probe compile/link: 2 passed; 0 failed; 0 skipped | diagnostic-only | 明示なし |
| `2026-11-03_081500+0900-r04-fork-descriptor-identity` | R04 FDPIC fork function-pointer identity defect | kernel_commit=748d0017498bb457bdbaaae5b7c7dec641eeff04 | The guest passes 5 of 6 checks; the failed check is f == child_f, where inherited f and freshly obtained child_f = (func… | diagnostic-failure | 明示なし |
| `2026-11-03_082000+0900-r04-typed-canonical-registry` | R04 typed canonical VA fork registry fix | kernel_commit=736ac11782516dad8f8703ca38da33fc1542f8a7 | UML svm_registry KUnit: 20/20 pass, 0 fail, 0 skip; raw log, config. New case checks mixed canonical and PA slots and fa… | focused-pass-unmerged | 明示なし |
| `2026-11-03_083000+0900-r02-r04-share05-combined` | R02/R04 exact SHARE05 UML policy and typed fork staging | kernel_commit=83e424bb27c178b54fa4b08308283fbe8eec39be | The first real UML suite produced 1 pass, 2 fail. Raw KTAP shows child COW and futex mismatch plus split/lifetime failur… | focused-pass-local-candidate | 明示なし |
| `2026-11-03_090000+0900-r04-libc-descriptor-identity-candidate` | R04 libc descriptor identity candidate and build boundary | libc_commit=d0e52b4d568c082d2e58dc9e99b85cf8c08c82c6 | The debug-free incremental relink, performed before the 5,004-file configured-tree sync, runs on the isolated trial kern… | scoped-pass-exact-build-blocked | 明示なし |
| `2026-11-03_091800+0900-r04-relro-contract-audit` | RELRO04: current fallback and the missing ownership contract | kernel_commit=83e424bb27c178b54fa4b08308283fbe8eec39be; libc_commit=0ffb5343a79e09c906bc18a5ee2c5577676eb655 | 未記録 | blocked-by-loader-and-fork-contract | 明示なし |
| `2026-11-03_092500+0900-r03-guarded-fork-gate` | R03 selective fork metadata gate | kernel_base=83e424bb27c178b54fa4b08308283fbe8eec39be; kernel_commit=6aa4ecf6562571c82da4896abae84af2663ee065 | The focused UML KUnit log, executed with timeout 90s /tmp/svm-fork-guarded-kunit-build/linux 'kunit.filter_glob=svm_*' m… | scoped-pass-production-fork-disabled | 明示なし |
| `2026-11-03_093000+0900-r02-arm-share05-contract-audit` | ARM SHARE05 and loader ownership | kernel_commit=83e424bb27c178b54fa4b08308283fbe8eec39be; libc_commit=0ffb5343a79e09c906bc18a5ee2c5577676eb655 | 未記録 | arm-unsupported-safety-boundary | 明示なし |
| `2026-11-03_093500+0900-r07-history-provenance-audit` | R07 history preservation and AI provenance | source_sha=bffd5dba09706993a85f2b2622d4022024d6cab1; source_sha=6aa4ecf6562571c82da4896abae84af2663ee065 | 未記録 | preserved-history-review-open | 明示なし |
| `2026-11-03_094800+0900-r04-exact-build-timeout` | R04 exact-source libc build and diagnostic runtime boundary — 2026-11-03 09:48 JST | 未記録 | Correction, 10:16 JST: the two 2/6 timeouts were caused by a fixture | 明示なし | 明示なし |
| `2026-11-03_094800+0900-r05-current-kernel-smoke` | R05 current-kernel ARM loader compatibility smoke — 2026-11-03 09:48 JST | source_sha=83e424bb27c178b54fa4b08308283fbe8eec39be; source_sha=0ffb5343a79e09c906bc18a5ee2c5577676eb655 | mps3-an547. The result is 5/5, failed 0, | 明示なし | 明示なし |
| `2026-11-03_095700+0900-r07-dependency-provenance-audit` | R07 libc, GCC and parent commit provenance audit — 2026-11-03 09:57 JST | 未記録 | 未記録 | 明示なし | 明示なし |
| `2026-11-03_095900+0900-r03-fork-activation-boundary` | R03 protected ARM fork activation boundary — 2026-11-03 09:59 JST | source_sha=6aa4ecf6562571c82da4896abae84af2663ee065 | canonical-VA diagnostic. Its child 6/6 and private-data 7/7 are trial-only. | 明示なし | 明示なし |
| `2026-11-03_100200+0900-r04-libc-libdl-matrix` | R04 libc/libdl binary interaction matrix — 2026-11-03 10:02 JST | 未記録 | makes the full/full/full identity and parent-unload probes pass 6/6 and halt. | 明示なし | 明示なし |
| `2026-11-03_101600+0900-r04-full-libc-alias-repair` | R04 libc/libdl identity timeout: bounded binary audit | 未記録 | Eight-case QEMU matrix: only cases containing both exact-full libc and exact-full libdl stop after TAP 2/6 at 30 seconds… | 明示なし | 明示なし |
| `2026-11-03_102300+0900-r04-clean-abi-check` | R04 clean-source fork ABI checker — 2026-11-03 10:23 JST | source_sha=7b1a40f423b55b53a20a2789f16a2a882cf6f0f9 | 未記録 | 明示なし | 明示なし |
| `2026-11-03_102700+0900-r04-fixture-guard-current-libc` | R04 alias guard and R05 clean-kernel full-libc smoke — 2026-11-03 10:27 JST | 未記録 | identity 6/6 and | 明示なし | 明示なし |
| `2026-11-03_103000+0900-actions-half-artifact-deletion` | thehajime/linux old Actions artifacts: half deletion plan | 未記録 | 未記録 | 明示なし | 明示なし |
| `2026-11-03_103900+0900-r05-current-uapi-smoke` | R05 clean83e current-UAPI fixture smoke — 2026-11-03 10:39 JST | source_sha=83e424bb27c178b54fa4b08308283fbe8eec39be; source_sha=7b1a40f423b55b53a20a2789f16a2a882cf6f0f9 | clean83e xipImage ccf948be…9146. QEMU passed 5/5, reached main and | 明示なし | 明示なし |
| `2026-11-03_104400+0900-r03-pa-retirement-kunit` | R03 inherited PA retirement audit | source_sha=aabe4ca8c2e6697495ac1e72c94cf4a3cf68ed85 | The isolated UML allocator suite passes 15/15 with no build warnings. This is metadata coverage only; ARM runtime fork r… | 明示なし | 明示なし |
| `2026-11-03_104700+0900-r07-history-tree-equivalence` | R07 AI trailer cleanup: isolated tree-equivalent trial — 2026-11-03 10:47 JST | source_sha=9915c6e74c408d519a6f2cab1466020d32a2a792; source_sha=42956980496304d6ff67a7cc4e8107a6829176ae | 未記録 | 明示なし | 明示なし |
| `2026-11-03_110400+0900-r04-child-reopen-estale` | R04 child dlclose → dlopen failure: independent read-only diagnosis | source_sha=748d0017498bb457bdbaaae5b7c7dec641eeff04; source_sha=a344c8fe4223fbe81cca5e1265216b704e0b34fe | Original corrected-alias fixture /tmp/svm-r04-full-alias-child-reopen/runtime.log reaches initial dlopen/dlsym, first fo… | 明示なし | 明示なし |
| `2026-11-03_111700+0900-r05-current-header-libc-build` | R05 current-header full libc smoke — 2026-11-03 11:15 JST | source_sha=7b1a40f423b55b53a20a2789f16a2a882cf6f0f9; source_sha=f9dfc9e6324d91e637d4d559f0cb13687e320ac5 | svm_fork_entry.os also passed: TCB 48/12 words, fork/clone5 bytes and | 明示なし | 明示なし |
| `2026-11-03_113200+0900-r04-ramfs-private-copy-trial` | R04 child close/reopen: isolated ramfs-only fix | source_sha=748d0017498bb457bdbaaae5b7c7dec641eeff04; source_sha=146b9550dd2e688b9431dd6ad75a3e8a9d1337a3 | /tmp/svm-r04-child-exact-base / 56eb19285e965c86e1c6a2ca171cf6017aa950bf2cf02b748a67d3e66b3758de / ESTALE (errno 116) / … | 明示なし | 明示なし |
| `2026-11-03_115400+0900-r04-clean-ramfs-merge` | R04 ramfs private-copy fix on clean guarded source | source_sha=146b9550dd2e688b9431dd6ad75a3e8a9d1337a3 | nested-fork probe changed from 5/6 (RO mmap ESTALE, child reopen failed) | 明示なし | 明示なし |
| `2026-11-03_115500+0900-r03-cow-exception-stack-guard` | Local source preservation | source_sha=681227c0923891cf9b87f7f549b05ba19dd40d3e; source_sha=83e424bb27c178b54fa4b08308283fbe8eec39be | Before: /tmp/svm-r03-cow-before.xipImage / 8 pass, 1 fail: expected -EOPNOTSUPP, got 0 at svm_cow_test.c:172 / normal ha… | 明示なし | 明示なし |
| `2026-11-03_121610+0900-r03-r04-cumulative-clean` | R03/R04 clean cumulative integration — 2026-11-03 | source_sha=6aa4ecf6562571c82da4896abae84af2663ee065; source_sha=aabe4ca8c2e6697495ac1e72c94cf4a3cf68ed85 | Fresh ARM XIP from /tmp/svm-r03-cow-kernel.config (SHA256 51bc38c263bb3126bca7b3bcaef60c264e47730d01f38120c0e571f01268d5… | focused-pass-acceptance-open | 明示なし |
| `2026-11-03_122417+0900-r03-active-stack-cow-design` | R03 active stack and private COW: clean-source design audit | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; kernel_commit=1249110833955a72162a7b23e2666c0108e1b2c9 | Existing cumulative evidence /tmp/svm-r03-r04-cumulative-evidence/README.md records a clean ARM COW KUnit boot (9/9) and… | design-audit-only | 明示なし |
| `2026-11-03_123825+0900-r01-final-adoption-audit` | Correction to prior R01 result | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=815199422bdba6802dd33c8418d0ddb84b908670 | P0 / 01–03 / Eleven canonical helpers by era and backend / Adopted entry points, partial contracts: 01/02/03 ARM+UML; 05… | 明示なし | 明示なし |
| `2026-11-03_124403+0900-r05-buildroot-gate` | Compact R05 staged Buildroot evidence | source_sha=83e424bb27c178b54fa4b08308283fbe8eec39be; source_sha=f9dfc9e6324d91e637d4d559f0cb13687e320ac5 | Result: PASS for the scoped rootfs gate. build-retry9.log ended with make exit 0 and produced output/images/rootfs.cpio … | 明示なし | 明示なし |
| `2026-11-03_125535+0900-r04-relro-final-design` | R04 / RELRO04 final-design audit (read-only) | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=815199422bdba6802dd33c8418d0ddb84b908670 | 5/5 by observing real fork()=-1/EINVAL. Guest System halted precedes | 明示なし | **Current classification: donor RELRO04 kernel helper not adopted; loader |
| `2026-11-03_125746+0900-r03-active-stack-cow-experiment` | R03 active-stack COW experiment (guarded, not adopted) | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9 | Baseline ARM XIP/QEMU before-mmref-qemu.log: arm_svm_cow 9 pass, 1 fail, 10 total. The unpinned test sees child stack PA… | 明示なし | # R03 active-stack COW experiment (guarded, not adopted) |
| `2026-11-03_130814+0900-r01-donor-function-map` | R01 donor function map evidence | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=815199422bdba6802dd33c8418d0ddb84b908670 | svm-fixture.c / Donor debug boot gates, revmap/anchor/L1 failure sentinels, TCB-size and revmap selftests, one-shot COW … | 明示なし | P0 / Resolve current-thread active stack transport and CLONE_VM race; either transport every other a… |
| `2026-11-03_131055+0900-r05-prctl-enabled-census` | R05 enabled prctl census evidence | source_sha=83e424bb27c178b54fa4b08308283fbe8eec39be; source_sha=ef3db2070c8565733bc8b657053960b7e56036b6 | Results: 8/8 focused tests, 15/15 traversal controls, and 43/43 existing analyzer selftest controls passed. The independ… | 明示なし | 明示なし |
| `2026-11-03_131955+0900-r01-helper-abi-matrix` | R01 P0 helper ABI matrix (read-only audit, 2026-11-03 JST) | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=f9dfc9e6324d91e637d4d559f0cb13687e320ac5 | 06 0x53764d06 PR_SVM_REGISTER_GOT / ARM only; UML EINVAL / arg2/3 current owned PA [start,end), arg4 MODULE=1 or POOL_CH… | complete | 明示なし |
| `2026-11-03_133134+0900-r03-attach-race-review` | R03 CLONE_VM attach experiment — guarded, unadopted | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; kernel_commit=1249110833955a72162a7b23e2666c0108e1b2c9 | Corrected concurrent baseline (attach-concurrency-before-qemu.log): ARM QEMU KUnit 12 pass / 2 expected fail / 14 total,… | evidence-only | 明示なし |
| `2026-11-03_133134+0900-r05-anchor-current83e` | R05 current83e anchor gate evidence mirror | source_sha=6a225f1ee7ee6ed4b92f8c92f896916fbd257754; kernel_commit=83e424bb27c178b54fa4b08308283fbe8eec39be | The current83e anchor layout gate is GREEN: TCB 48 bytes / 12 words and fork/clone5 object continuations match pinned so… | evidence-only | 明示なし |
| `2026-11-03_134500+0900-r03-review-fixes-live-plan` | R03 kthread_use_mm() borrower audit — 2026-11-03 JST | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9 | The staged R05 Buildroot rootfs is a usable loader and libc baseline, not a live-child validation: runtime/probe-result.… | 明示なし | 明示なし |
| `2026-11-03_134500+0900-r05-census-current83e` | R05 enabled svm-tests: clean83e anchor census boundary | source_sha=83e424bb27c178b54fa4b08308283fbe8eec39be; source_sha=f9dfc9e6324d91e637d4d559f0cb13687e320ac5 | /tmp/svm-r05-prctl-enabled-gate/census-focused-controls.py: 8/8 PASS. Positive is 8+4/no violations. Deleted fork write,… | 明示なし | 明示なし |
| `2026-11-03_141500+0900-r03-live-child-diagnostic` | R03 isolated ARM live-child diagnostic, 2026-11-03 | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9 | COW RED exact row: type=3 (PR_SVM_REG_PA_SLOT), index 29/39, VA c0146138, PA slot 9901d138..9901d13c, stride 4, offset 0… | 明示なし | 明示なし |
| `2026-11-03_141500+0900-r03-parent-cow-rollback` | R03 parent COW rollback experiment — 2026-11-03 JST | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9 | ARM make ARCH=arm LLVM=1 O=/dev/shm/svm-r03-rollback-arm -j8 xipImage succeeded (arm-final-build.log) without compiler w… | 明示なし | 明示なし |
| `2026-11-03_142300+0900-r03-nommu-config-guard` | Clean124911 NOMMU config guard — 2026-11-03 JST | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=5cf168b59dcb5a6dbee62187b5dca2d8d8748e6c | R03 clean NOMMU config guard: the clean 124911 tree failed generic NOMMU mm/nommu.o because the ramfs/SVM branch referen… | 明示なし | 明示なし |
| `2026-11-03_145200+0900-r03-cow-prebreak-controls` | R03 isolated COW typed-slot prebreak diagnostic (2026-11-03) | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9 | Fixed candidate COW RED without prebreak / Prior report above / fork=-1/EOPNOTSUPP at typed row 29/39 due parent PA alia… | 明示なし | 明示なし |
| `2026-11-03_150700+0900-r05-enabled-current83e` | R05 clean83e enabled svm-tests scoped gate | source_sha=83e424bb27c178b54fa4b08308283fbe8eec39be; source_sha=f9dfc9e6324d91e637d4d559f0cb13687e320ac5 | This isolated O= reused the first R05 source-built host GCC/binutils SDK, target dependencies and stamps; it did not reb… | 明示なし | 明示なし |
| `2026-11-03_151900+0900-r03-deferred-parent-cow` | R03 deferred parent COW publication experiment (2026-11-03) | 未記録 | Parent-commit KUnit (kunit-final-commit-pass/): Parent-commit KUnit (kunit-final-commit-pass/) injected late metadata fa… | 明示なし | 明示なし |
| `2026-11-03_152100+0900-r05-124911-paired-smoke` | R05 paired 124911 kernel / clean83e enabled rootfs smoke | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9 | Real loader/DSO/fork-refusal overlay / TAP 5/5, System halted, no panic / f776c5208b15a58ebdbc26ae6ab3c2b0094fc72c72c413… | 明示なし | 明示なし |
| `2026-11-03_152900+0900-r04-raw04-negative` | R04 raw RELRO04 negative QEMU control (2026-11-03) | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9 | 未記録 | 明示なし | 明示なし |
| `2026-11-03_153600+0900-r01-helper-runtime-smoke` | R01 ARM helper runtime smoke on clean 124911 (2026-11-03) | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9 | The loader prints its independent svm-relro local-fallback line before the probe; this is not a 04 syscall or a RELRO pr… | 明示なし | 明示なし |
| `2026-11-03_153600+0900-r04-relro-disposition` | R04 RELRO04 disposition audit — 2026-11-03 JST | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=815199422bdba6802dd33c8418d0ddb84b908670 | Classification: R04 remains open. No kernel/libc/Buildroot/shared-doc/parent source changed or pushed in this audit. Pro… | 明示なし | 明示なし |
| `2026-11-03_154500+0900-r03-nocow-real-preflight` | R03 non-COW ARM fork: real active-stack preflight diagnostic | 未記録 | Real preflight, test-only initial allocator (allocator-live/): Four active-stack records resolve; preflight returns 0 wi… | 明示なし | 明示なし |
| `2026-11-03_154800+0900-r01-helper-matrix-qemu` | R01 direct helper matrix, exact clean 124911 ARM QEMU (2026-11-03) | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9 | The focused PID 1 probe completed 18 checked calls with zero failures on kernel 1249110833955a72162a7b23e2666c0108e1b2c9… | 明示なし | 明示なし |
| `2026-11-03_160300+0900-actions-storage-private-run-audit` | Actions Storage alert audit (read only) | kernel_commit=1249110833955a72162a7b23e2666c0108e1b2c9 | 未記録 | completed | 明示なし |
| `2026-11-03_160300+0900-r05-124911-enabled-buildroot` | R05 clean124911 enabled svm-tests scoped gate | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=f9dfc9e6324d91e637d4d559f0cb13687e320ac5 | The isolated enabled svm-tests package build exited 0, the Buildroot rootfs make exited 0, and QEMU booted that new root… | scoped-pass | 明示なし |
| `2026-11-03_162000+0900-r01-helper-edges` | R01 helper edge probe, clean124911 ARM QEMU (2026-11-03) | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; kernel_commit=1249110833955a72162a7b23e2666c0108e1b2c9 | The isolated PID 1 probe completed 43/43 checks on the exact clean cumulative kernel 1249110833955a72162a7b23e2666c0108e… | scoped-pass | 明示なし |
| `2026-11-03_162900+0900-r03-attach-exclusion` | R03 isolated attachment gate and eager-copy source audit | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; kernel_commit=1249110833955a72162a7b23e2666c0108e1b2c9 | Real FOLL_WRITE/FOLL_LONGTERM stack and ordinary data pins / pins-final/ / 51f39773… / 2edb00162af001ac4fe51f62f933a0d39… | production-red | 明示なし |
| `2026-11-03_162900+0900-r07-history-preflight` | R07 read-only history preflight — 2026-11-03 | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=815199422bdba6802dd33c8418d0ddb84b908670 | 未記録 | scoped-pass | 明示なし |
| `2026-11-03_164200+0900-r04-functional-boundary` | R04 functional RELRO04 boundary audit (2026-11-03 JST) | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=815199422bdba6802dd33c8418d0ddb84b908670 | 未記録 | implementation-blocked | 明示なし |
| `2026-11-03_164500+0900-r05-installed-suite` | R05 clean124911 installed runtime suite and isolated pthread errno fix | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=f9dfc9e6324d91e637d4d559f0cb13687e320ac5 | mem_test 18: 256 KiB mapped read/write phases pass monotonic and realtime pass | mixed-scoped-results | 明示なし |
| `2026-11-03_165900+0900-r03-native-alias-ownership` | R03 native alias ownership diagnostic | kernel_commit=1249110833955a72162a7b23e2666c0108e1b2c9 | 1 / c001e000 / 0xba0 / 9178f000 / uClibc initial TLS/TCB: libpthread/nptl/sysdeps/generic/libc-tls.c:299 calls __svm_tcb… | diagnostic-refusal | 明示なし |
| `2026-11-03_170000+0900-r02-mdwe-nommu` | R02 MDWE / NOMMU mmap parity — isolated candidate, 2026-11-03 JST | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=0a1dee6e122a488a3c48af2b7e01b9d3d4438090 | Baseline clean124911 XIP SHA256 1e4ee4904a77f1ab7fd974d55ec0165ccf7e7d65089f02d3189904c410690cc2 / 8/11, 3 failures / Af… | verified-local-candidate | 明示なし |
| `2026-11-03_170800+0900-r01-pin-capacity-lifetime` | R01 helper 09/0a capacity and lifetime, clean124911 ARM QEMU | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; kernel_commit=1249110833955a72162a7b23e2666c0108e1b2c9 | # R01 helper 09/0a capacity and lifetime, clean124911 ARM QEMU | focused-pass | 明示なし |
| `2026-11-03_171600+0900-r03-internal-pin-contract` | R03 internal runtime pin contract audit | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=f9dfc9e6324d91e637d4d559f0cb13687e320ac5 | Safe runtime/internal pin distinction: Blocked pass | design-blocked | 明示なし |
| `2026-11-03_172200+0900-r05-clone-stack-normalization` | R05 ARM SVM CLONE_VM stack normalization: isolated candidate | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=57e2fde4c4c86f34271cc1639caf9231dd68c156 | final2_pthread / H17 pa rc0/result 0x17 PASS; va rc0/result 0x17 PASS; clocktest rc0 / 69048ccc91a67b5898a2c1a6fe7e6c64d… | verified-local-candidate | 明示なし |
| `2026-11-03_172400+0900-r03-clonevm-tls-contract` | ARM SVM era-2 CLONE_VM / inherited TLS policy audit | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=57e2fde4c4c86f34271cc1639caf9231dd68c156 | 未記録 | conflicting-era2-fixtures | Proposed EINVAL guard / Not adopted / — / — / — / Would reject same-era anchor positive contract |
| `2026-11-03_173300+0900-r01-first-install03-bootstrap` | R01 first PR_SVM_INSTALL_L1_TLS bootstrap, clean124911 ARM QEMU | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=0e66aa401e9ae28ed1a832899645d11e7e1969ac | In f9df-svm_startup.c, __svm_startup_init_l1_root() queries PR_GET_SVM_L1_TABLE, stores that root directly in tcb->__svm… | focused-pass | 明示なし |
| `2026-11-03_173700+0900-r05-stack-config-review` | R05 isolated ARM CLONE_VM stack candidate: alternate configuration review | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=57e2fde4c4c86f34271cc1639caf9231dd68c156 | 未記録 | focused-pass | 明示なし |
| `2026-11-03_173800+0900-r04-loader-boundary-design` | R04 loader boundary design audit (2026-11-03 JST) | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=f9dfc9e6324d91e637d4d559f0cb13687e320ac5 | The raw GNU_RELRO starts are 0x108510 and 0xeecc, both 16 bytes off the 32/64-byte MPU boundary. The preceding bytes in … | design-audit-only | 明示なし |
| `2026-11-03_174800+0900-r01-install03-idempotence` | R01 INSTALL 03 idempotence and concurrent first-install audit | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; kernel_commit=1249110833955a72162a7b23e2666c0108e1b2c9 | R01–R07 accepted remains 0/7. Production .fork=false, .private_cow=false. No source or shared documentation was pushed b… | focused-pass-concurrency-unrun | 明示なし |
| `2026-11-03_180000+0900-r02-r03-r05-integrated-arm` | R03 guard + R02 MDWE + R05 stack: isolated ARM integration | source_sha=1249110833955a72162a7b23e2666c0108e1b2c9; source_sha=05e70407944dfdfb3ea697cf5cec007c1299094f | combined_positive / H17 pa and va each rc=0 result=0x17 PASS; MDWE tests=11 failures=0, including MAP_FIXED EACCES with … | focused-pass | 明示なし |
| `2026-11-03_180300+0900-integrated-config-matrix` | Integrated R02/R03/R05 ARM NOMMU affected-object build matrix | source_sha=05e70407944dfdfb3ea697cf5cec007c1299094f; kernel_commit=05e70407944dfdfb3ea697cf5cec007c1299094f | 未記録 | affected-objects-pass | Result: no matches (rg exit status 1). |
| `2026-11-03_180600+0900-integrated-installed-suite` | Integrated ARM installed test suite: two mounted-proc QEMU batches | source_sha=05e70407944dfdfb3ea697cf5cec007c1299094f; kernel_commit=05e70407944dfdfb3ea697cf5cec007c1299094f | core: mem_test 18: pass pass | mixed-focused-results | 明示なし |
| `2026-11-03_181500+0900-patls-pin-baseline-diagnosis` | Installed patls_pin_test baseline ENOENT diagnosis | source_sha=05e70407944dfdfb3ea697cf5cec007c1299094f; kernel_commit=05e70407944dfdfb3ea697cf5cec007c1299094f | A focused integrated ARM QEMU boot confirms procfs is mounted and /proc/svm/stats is readable, while /proc/svm/self_stat… | reproduced-open | 明示なし |
| `2026-11-03_182600+0900-wx-installed-contract` | Integrated ARM wx_test installed contract audit | source_sha=05e70407944dfdfb3ea697cf5cec007c1299094f; kernel_commit=05e70407944dfdfb3ea697cf5cec007c1299094f | Installed wx_test exits 1 on integrated 05e7040: mmap(RW/X) succeeds, mprotect(RW→RWX) succeeds, both permission lookups… | diagnosed-open | 明示なし |
| `2026-11-03_183700+0900-h17-identity-write-check` | H17 caller-stack identity SIGSEGV: exact integrated baseline | source_sha=05e70407944dfdfb3ea697cf5cec007c1299094f; source_sha=f1e6dd956edf405506c814364e9e15f462b2480a | "GitAuthor: Hajime Tazaki" <thehajime@gmail.com> (authored:3/1=100%,added_lines:22/22=100%) | isolated-focused-pass | 明示なし |
| `2026-11-03_184700+0900-h17-paired-installed-regression` | H17 paired candidate: repeated installed 18-command subset | source_sha=70760bb4b67ae6efb026c67303a3a61d8058eba5; source_sha=a95a176338a63f4ea28e25715761a4311aaed53b | exec/TLS 2 got_registration_test --helper: completed no begin marker; separate focused test had passed | incomplete-red | 明示なし |
| `2026-11-03_185600+0900-h17-order-hang-diagnostic` | H17 installed core ordered-run hang: three bounded controls | source_sha=70760bb4b67ae6efb026c67303a3a61d8058eba5; source_sha=a95a176338a63f4ea28e25715761a4311aaed53b | The PA hang was not reproduced in these three controls, including a byte-identical full 9-command rerun. mem_test, wx_te… | variable-open | 明示なし |
| `2026-11-03_190902+0900-h17-ab-matrix` | H17 installed core 2×2 kernel/libc matrix | source_sha=05e70407944dfdfb3ea697cf5cec007c1299094f; source_sha=70760bb4b67ae6efb026c67303a3a61d8058eba5 | Neither the intermittent PA pre-halt stop nor intermittent tcb_layout_test SIGSEGV appeared in these four runs. Earlier … | bounded-pair-pass-variability-open | 明示なし |
| `2026-11-03_191600+0900-r01-first-install-concurrency-review` | R01 concurrent first INSTALL 03: bounded feasibility review | source_sha=05e70407944dfdfb3ea697cf5cec007c1299094f; source_sha=1249110833955a72162a7b23e2666c0108e1b2c9 | Define whether pre-bootstrap CLONE_VM siblings are supported and whether all their TCB roots must be present before a sh… | contract-open | 明示なし |
| `2026-11-03_192500+0900-h17-tcb-repeat` | H17 paired TCB repetition under a bounded guest boot | source_sha=70760bb4b67ae6efb026c67303a3a61d8058eba5; source_sha=a95a176338a63f4ea28e25715761a4311aaed53b | Production private fork/COW remains disabled. UML 60%, ARM MPU 30%, R01–R07 0/7 accepted. | incomplete-no-guest-halt | 明示なし |
| `2026-11-03_193000+0900-r05-wx-mdwe-fixture` | R05 installed wx_test MDWE contract candidate | source_sha=ef3db2070c8565733bc8b657053960b7e56036b6; kernel_commit=70760bb4b67ae6efb026c67303a3a61d8058eba5 | Production private fork/COW remains disabled. UML 60%, ARM MPU 30%, R01–R07 0/7 accepted. | focused-pass-source-candidate | 明示なし |
| `2026-11-03_193100+0900-r01-got-arg5-owner` | GOT registration arg5 ownership control, 2026-11-03 JST | source_sha=05e70407944dfdfb3ea697cf5cec007c1299094f; kernel_commit=70760bb4b67ae6efb026c67303a3a61d8058eba5 | aggregate arg5 tests: PASS 4/4 pass efault=14 | arg5-pass-overall-red | 明示なし |
| `2026-11-03_195600+0900-r01-got-07-contract` | Focused ELF build (all runs used binary SHA-256 6039318f33a7a20780651730d3cd9b590017af575f7c3f7a2172… | source_sha=70760bb4b67ae6efb026c67303a3a61d8058eba5; kernel_commit=70760bb4b67ae6efb026c67303a3a61d8058eba5 | The test now checks the actual 07 contract in the fresh-exec helper, after dlsym: the descriptor points into a kind-1, 4… | focused-pass-with-alternate-overlay-startup-failure | 明示なし |
| `2026-11-03_200500+0900-h17-early-sigsegv-diagnostic` | H17 GOT early SIGSEGV: bounded differential diagnosis | source_sha=70760bb4b67ae6efb026c67303a3a61d8058eba5; source_sha=a95a176338a63f4ea28e25715761a4311aaed53b | First got_pool_h17_pair / 2a9a324864ce590e0feb36677dc1522ee533843b5ccd5eefffa54de26ac8d571 / 4a6c3286fee4b429ce2f111ed24… | nonreproducing-diagnostic | 明示なし |
| `2026-11-03_201500+0900-r03-fork-safety-current-source-audit` | R03 ARM private fork/COW source safety audit — 2026-11-03 | source_sha=05e70407944dfdfb3ea697cf5cec007c1299094f; source_sha=479190be554a2225d51584914fcd7175c58b087c | The isolated 124911 candidate demonstrated a real child at 17/17 and an injected late metadata failure preserving 31 par… | read-only-safety-gate-open | 明示なし |
| `2026-11-03_202800+0900-r05-source-bound-installed-suite` | Source-bound R05 package and installed 18-command H17 regression | source_sha=2ab7250410ddf0e906b32a1778f5537735fcf8a8; source_sha=70760bb4b67ae6efb026c67303a3a61d8058eba5 | 2026-11-03 JST. This is an isolated Buildroot package/rootfs integration and bounded QEMU regression. The dirty parent k… | installed-regression-red | 明示なし |
| `2026-11-03_203600+0900-r05-mdwe-advisory-policy` | R05 prctl MDWE source advisory, isolated candidate | kernel_commit=70760bb4b67ae6efb026c67303a3a61d8058eba5 | Reduced hook required selftest: Pass pass | isolated-policy-candidate | 明示なし |
| `2026-11-03_204100+0900-uml-share05-source-matched` | UML SHARE05 focused integration evidence (2026-11-03) | source_sha=05e70407944dfdfb3ea697cf5cec007c1299094f; source_sha=479190be554a2225d51584914fcd7175c58b087c | One real user-space case maps a private anonymous page, obtains the UML physical alias, registers the exact region throu… | focused-pass | 明示なし |
| `2026-11-03_204700+0900-r05-mdwe-analyzer-source-commit` | R05 MDWE prctl analyzer: isolated AI-attributed source commit | source_sha=ef3db2070c8565733bc8b657053960b7e56036b6; source_sha=f6e10bd38ed7f65f2d9aadcbf5aff8ded2f74c80 | Reduced hook selftest: Pass pass | isolated-commit-validated | 明示なし |
| `2026-11-03_205800+0900-r05-coherent-apps-source` | Coherent R05 apps source candidate | source_sha=f6e10bd38ed7f65f2d9aadcbf5aff8ded2f74c80; source_sha=ee27afde917f7bab861f9d9d81264c66cc9436d2 | The R05 Buildroot package and installed 18-command guest run previously used the identical 299-file package tree, but th… | isolated-source-candidate | 明示なし |
| `2026-11-03_205900+0900-uml-share05-partial-unmap` | UML SHARE05 partial-unmap user path (2026-11-03) | source_sha=a7686eae05c3ed5b8bb5f5820e8747cca04751ce; source_sha=9ca9da70bb1ea6f59556a65700115e4c930fb8ec | Guest command: timeout 90s /tmp/svm-uml-share-05e-build/linux mem=1G kunit.enable=0 root=/dev/root rootfstype=hostfs roo… | focused-test-pass | 明示なし |
| `2026-11-03_205922+0900-r05-patls-installed-contract-audit` | R05 PATLS installed-contract audit | source_sha=70760bb4b67ae6efb026c67303a3a61d8058eba5; kernel_commit=70760bb4b67ae6efb026c67303a3a61d8058eba5 | Final installed PATLS clone and pin tests remain RC1. The bare CLONE_VM expectation conflicts with the shipped anchor-cl… | read-only-audit | 明示なし |
| `2026-11-03_210700+0900-r05-tcb-sysctl-diagnostic` | R05 installed TCB intermittent SIGSEGV: bounded diagnostic | source_sha=70760bb4b67ae6efb026c67303a3a61d8058eba5; source_sha=a95a176338a63f4ea28e25715761a4311aaed53b | Two bounded original-order nine-command H17 core follow-ups passed 9/9 and halted. The first DT bootarg was ineffective … | inconclusive | 明示なし |
| `2026-11-03_211445+0900-uml-share05-fixed-move-failure` | UML SHARE05 fixed-move failure boundary (2026-11-03) | source_sha=05e70407944dfdfb3ea697cf5cec007c1299094f; source_sha=7fb3ead07f4426d8f75a03e73497dcd4f309d12c | Bounded guest command: timeout 90s /tmp/svm-uml-share-05e-build/linux mem=1G kunit.enable=0 root=/dev/root rootfstype=ho… | focused-test-pass | 明示なし |
| `2026-11-03_212540+0900-r05-patls-bare-clone-observation` | Bare CLONE_VM TP/anchor observation fixture | source_sha=f6e10bd38ed7f65f2d9aadcbf5aff8ded2f74c80; source_sha=5962fdb4bebd123d5698f5f646f170e33e36a10b | 未記録 | inconclusive | 明示なし |
| `2026-11-03_213107+0900-uml-share05-register-fork-race` | UML SHARE05 concurrent register/clear/fork fixture (2026-11-03) | source_sha=05e70407944dfdfb3ea697cf5cec007c1299094f; source_sha=66227f5f424f9f34f58bbb008497ac5bf922813a | The first guest run failed before case 46: the new assembly clone trampoline wrote its frame through the canonical SVM m… | focused-test-pass | 明示なし |
| `2026-11-03_213140+0900-r05-h17-libc-anchor-build-feasibility` | H17 libc anchor-flag rebuild feasibility | source_sha=a95a176338a63f4ea28e25715761a4311aaed53b; source_sha=f1e6dd956edf405506c814364e9e15f462b2480a | Source-matched H17 libc a95a176 build with exact Buildroot flags passes olddefconfig. Two 300-second incremental windows… | partial-build | 明示なし |
| `2026-11-03_214504+0900-r03-mm-attachment-exclusion` | R03 MM attachment and existing-user refusal | kernel_commit=05e70407944dfdfb3ea697cf5cec007c1299094f | Local kernel commits 4d1d3bc and c8be9d0 serialize new CLONE_VM attachment and reject existing mm_users!=1 under parent … | focused-kunit-pass | 明示なし |
| `2026-11-03_214504+0900-r05-h17-anchor-libc-guest` | H17 source-matched anchor libc: bounded two-case guest observation | source_sha=70760bb4b67ae6efb026c67303a3a61d8058eba5; kernel_commit=70760bb4b67ae6efb026c67303a3a61d8058eba5 | With new H17 libc, bare CLONE_VM fixture observes a child inheriting nonzero TP/r9 anchor gen3 and exits RC0 OBSERVED, n… | diagnostic-red | 明示なし |
| `2026-11-03_214504+0900-r05-h17-anchor-libc-link` | Source-matched H17 libc anchor build completion | source_sha=a95a176338a63f4ea28e25715761a4311aaed53b; source_sha=f1e6dd956edf405506c814364e9e15f462b2480a | Source-matched H17 libc a95a176 links after three bounded incremental windows (674.02 s). New ELF SHA-256 8937ac90ef047b… | isolated-build-pass | 明示なし |
| `2026-11-03_214504+0900-uml-share05-old-child-split` | UML SHARE05 retained old-child user path (2026-11-03) | kernel_commit=05e70407944dfdfb3ea697cf5cec007c1299094f | The source-matched UML guest produced 47/47 TAP PASS, including ok 47 SHARE05 old child retains shared pages after paren… | focused-test-pass | 明示なし |
| `2026-11-03_215112+0900-r03-borrower-physical-writer-audit` | R03 borrower and physical-writer boundary — 2026-11-03 JST | source_sha=c8be9d0e5df7b71009314e8199536a99b74843ab; kernel_commit=05e70407944dfdfb3ea697cf5cec007c1299094f | Read-only audit of clean R03 candidate c8be9d0: kthread_use_mm() uses mmgrab without mm_users/mmap locking, and direct D… | read-only-audit | 明示なし |
| `2026-11-03_215917+0900-r05-tcb-startup-signal-review` | R05 intermittent TCB rc139: read-only startup and signal-path review | source_sha=70760bb4b67ae6efb026c67303a3a61d8058eba5; source_sha=a95a176338a63f4ea28e25715761a4311aaed53b | Read-only review of the exact installed static FDPIC TCB ELF identifies bootstrap TCB setup and early [r9,#12] loads, bu… | read-only-audit | 明示なし |
| `2026-11-03_220147+0900-r01-anchor-split-altstack-audit` | H17 anchor split classification and altstack diagnostic | kernel_commit=70760bb4b67ae6efb026c67303a3a61d8058eba5 | Two bounded H17 guest diagnostics keep the installed anchor_class_gate RED. A test-only no_split_stack classifier change… | diagnostic-red | 明示なし |
| `2026-11-03_220227+0900-r04-relro04-source-audit` | R04 RELRO04 source audit (read-only) | source_sha=70760bb4b67ae6efb026c67303a3a61d8058eba5; source_sha=a95a176338a63f4ea28e25715761a4311aaed53b | 2. The exact libc svm-relro.c:1345–1357 compiles the raw call only under #ifdef PR_SVM_REGISTER_RELRO. Because the insta… | read-only-audit | 明示なし |
| `2026-11-03_221215+0900-r04-relro04-raw-negative` | R04 RELRO04 literal clear-all negative control | source_sha=70760bb4b67ae6efb026c67303a3a61d8058eba5; kernel_commit=70760bb4b67ae6efb026c67303a3a61d8058eba5 | Exact H17 SVM-enabled ARM guest called literal raw RELRO04 clear-all and printed rc=-1 errno=22; case rc0, suite end and… | focused-negative-pass | 明示なし |
| `2026-11-03_221215+0900-r05-anchor-classifier-source` | R04/R05 anchor classifier: isolated source candidate | source_sha=f6e10bd38ed7f65f2d9aadcbf5aff8ded2f74c80; source_sha=10dbb3f6e2dd0625317be0f0b066f983ab399b8a | The isolated apps commit 10dbb3f adds no_split_stack only to classify(). Syntax/cross build, checkpatch, reverse patch a… | source-candidate-unrun | 明示なし |
| `2026-11-03_221414+0900-uml-share05-allocation-failure` | UML SHARE05 allocation-failure injection (2026-11-03) | kernel_commit=05e70407944dfdfb3ea697cf5cec007c1299094f | Exact-source guest command: timeout 90s linux mem=1G kunit.filter_glob=uml-svm-share kunit_shutdown=halt root=98:0 conso… | focused-kunit-pass | 明示なし |
| `2026-11-03_221557+0900-r05-anchor-classifier-one-function-guest` | H17 classify-only anchor gate guest | source_sha=10dbb3f6e2dd0625317be0f0b066f983ab399b8a; source_sha=70760bb4b67ae6efb026c67303a3a61d8058eba5 | The isolated 10dbb3f classifier-only ELF, overlaid on exact H17 XIP and anchor-enabled libc, makes the ordinary split se… | diagnostic-red | 明示なし |
| `2026-11-04_041538+0900-r05-altstack-recursion-reproducer` | H17 R05 altstack signal-path marker guest | source_sha=10dbb3f6e2dd0625317be0f0b066f983ab399b8a | 未記録 | recorded | 明示なし |
| `2026-11-04_041538+0900-uml-share-integrated-core-gate` | UML SHARE05 whole-source regression, 2026-11-03 | source_sha=05e70407944dfdfb3ea697cf5cec007c1299094f; source_sha=479190be554a2225d51584914fcd7175c58b087c | Six prior SHARE05 test commits through 04f448e1aa81401908deb5b5eccb00982ee7097f, plus the final forced-order test from s… | recorded | 明示なし |
| `2026-11-04_041657+0900-r05-signal-guard-integration` | H17 R05 nested signal depth fix and combined source integration | source_sha=10dbb3f6e2dd0625317be0f0b066f983ab399b8a; source_sha=e33b90482838a4dc94b39c2d5de5f1d1ce14a2c9 | The optimized GIMPLE has a volatile store of one at line 3048, raise(12) at line 3050, then volatile store of zero. alt_… | partial-pass | 明示なし |
| `2026-11-04_042505+0900-uml-arm-kernel-integration` | Common UML and ARM H17 source integration | source_sha=719382bcd6fe9202e436c4f57fcea15e1205a398; source_sha=2d9b6d0a0b78e59f751395b55204d97c2a530de4 | /tmp/svm-uml-share-final-gate-output-20261103: required KUnit 11/4/17/6, | focused-pass | Result: PASS for conflict review, focused ARM/UML compilation and source preparation. |
| `2026-11-04_043925+0900-era2-bare-clone-contract-restoration` | D278 + P-128 + stack-anchor era candidate | source_sha=394fd96a875485e9596f8d337ed011e922afe47d | PR_SVM_UNPIN_SPAN (73/74) or CONFIG_SVM_STACK_ANCHOR. | scoped-result | 明示なし |
| `2026-11-04_043925+0900-era2-settls-pa-register-fix` | ARM CLONE_SETTLS PA-TLS synchronization: recovered implementation and evidence | source_sha=e7f4065a3f9a0e7ed2f434a4e0fa003ffab4274c; source_sha=3d18bf09508302390ea0c6b548d3d3915dcf616a | Independently corrected PA-aware fixture: both own-TLS PA/r9 checks, unplanted fallback, planted fallback and planted-st… | scoped-result | For era2 FDPIC CLONE_VM/CLONE_SETTLS, the fix resolves the supplied canonical address or current PA … |
| `2026-11-04_043925+0900-r05-clone-pa-fixture-negative` | PA(TLS) clone fixture correction and independent kernel review | source_sha=ce555486d805856d90017432de3f1c11f802f05a; source_sha=c86076e04bbe760a4bc503a1cb7c14816527bb08 | 未記録 | scoped-result | 明示なし |
| `2026-11-04_045001+0900-era2-combined-clone-runtime` | Integrated era2 clone runtime gate | source_sha=4fb74520e996204be31850b1603f358f950ca5ab; source_sha=a46f74a325e00972d7d48bb502f60e6254c9e5f1 | One guest boot executed required KUnit4/4, fail0, skip0 | scoped-result | 明示なし |
| `2026-11-04_050059+0900-r03-eager-fork-current-runtime` | R03 eager-copy private fork: code assessment and implementation record | source_sha=4fb74520e996204be31850b1603f358f950ca5ab; source_sha=1249110833955a72162a7b23e2666c0108e1b2c9 | 2026-11-04. Candidate implemented and locally committed. Current-runtime live probe passed12/12; final ARM KUnit95/95 an… | scoped-result | 明示なし |
| `2026-11-04_050059+0900-r04-existing-ro-primitive` | R04 RELRO: bounded protection path and concrete integration limits | source_sha=4fb74520e996204be31850b1603f358f950ca5ab | Unchanged H17 kernel70760bb4 and anchor-enabled libc8937ac90 run a real PT_GNU_RELRO four-mode probe. The first incorrec… | scoped-result | 明示なし |
| `2026-11-04_051211+0900-r03-full-patls-loader-comparison` | Full PATLS and H17 loader comparison | 未記録 | base-loader: combined loader bf0c6d4ed6901e875bb6ff7935be9b8270e595d3178c0780eacf762f05d7c764, matching prior12/12 and6/… | scoped-result | 明示なし |
| `2026-11-04_051211+0900-r05-era2-anchor-class-gate` | Era-2 anchor class fixture integration | source_sha=c593fe97ad7476d95627acf788b920be1ccd63ff; source_sha=c86076e04bbe760a4bc503a1cb7c14816527bb08 | 2026-11-04 JST. The current era-2 anchor class fixture passes28/28 in a paired before/after guest. This closes the measu… | scoped-result | 明示なし |
| `2026-11-04_060354+0900-r03-geometry-gate-false-positive` | Initial affine geometry gate false positive | 未記録 | Initial unadopted source: /tmp/svm-r03-geometry-source-20261104, based on eager 7f7f16d0. Its focused KUnit split/hole c… | scoped-result | 明示なし |
| `2026-11-04_060354+0900-r03-patls-entry-diagnosis` | PATLS original and registered-entry diagnostic | 未記録 | 未記録 | scoped-result | 明示なし |
| `2026-11-04_060354+0900-r04-auto-relro-dlopen-reback` | R04 RELRO: bounded protection path and concrete integration limits | source_sha=4fb74520e996204be31850b1603f358f950ca5ab | through helper02 and reads current PTEs with the source-pinned 21/9 decoder. | scoped-result | 2026-11-04 JST. Candidate is not accepted for integration. |
| `2026-11-04_060354+0900-r04-elf-kind-admission` | R04: reject unsupported ELF layouts before dynamic DSO mapping | source_sha=a95a176338a63f4ea28e25715761a4311aaed53b; source_sha=299dc249e456c6611ea8621331c8f3603dbb400c | Local source starts at H17 a95a176338a63f4ea28e25715761a4311aaed53b in /tmp/svm-r04-elf-kind-source-20261104 and is clea… | scoped-result | 明示なし |
| `2026-11-04_061602+0900-r03-lineage-eager-common-integration` | Common kernel source integration | source_sha=c0ae0605f03627f94cde5766cd5c2c9299ca783e; source_sha=7f7f16d0c45697a4fa01e3633a70eece5220e26a | ARM KUnit96/96 and the unchanged original H17 live probe12/12 pass in the | scoped-result | 明示なし |
| `2026-11-04_061602+0900-r05-patls-registered-fixtures-common` | R05 PATLS fixture contract integration | source_sha=c593fe97ad7476d95627acf788b920be1ccd63ff; source_sha=6ff782dd5224fc57877901d22b484ef530f30e33 | 未記録 | scoped-result | 明示なし |
| `2026-11-04_064359+0900-r04-split-private-ownership` | R04 split private backing ownership gate | source_sha=7385d5f45926a7c88e056cb47981b3f46504b073; source_sha=a3455c4fc092378d40693d5821dfad84a0337e7b | mutable control RC0; installed dltest_basic RC0. ARM KUnit 97/97 | scoped-result | 明示なし |
| `2026-11-04_070449+0900-r04-merged-relro-elfkind-pair` | R04 merged loader/libc with ownership kernel: paired runtime gate | source_sha=7385d5f45926a7c88e056cb47981b3f46504b073; source_sha=375a852e6a5891b29539d33d7ed1a21a4bc17822 | Merged pair / Native RELRO write RC139; adjacent mutable control RC0; installed dltest_basic RC0; ARM KUnit97/97; suite … | scoped-result | 明示なし |
| `2026-11-04_070449+0900-r05-f11-full-package-a345` | f11 R05 full package build/install and a345 installed runtime gate | source_sha=f11f3f181ca6bb6e52d1955559a85f215085be23; source_sha=a95a176338a63f4ea28e25715761a4311aaed53b | PASS for the scoped package integration. The exact apps/configs from f11f3f181ca6bb6e52d1955559a85f215085be23 built and … | scoped-result | 明示なし |
| `2026-11-04_070711+0900-r03-grouped-private-fork-relro` | Grouped eager fork allocation | source_sha=7385d5f45926a7c88e056cb47981b3f46504b073 | Original loader/libc, initial candidate / 97/97 / 12/12 / Child exit0, wait0, halt, no panic | scoped-result | 明示なし |
| `2026-11-04_074608+0900-r03-a13-final-uml-core` | Final grouped-fork kernel: UML full core regression | source_sha=a13e1af58941e0304f2204ec352089387b99786c; source_sha=77048905523206b73e2dead7a260aae9c5117cff | Whole KUnit: 1,126 total; 1,063 passed, 63 skipped, zero failed/crashed/errors rc0, pass, 63.76 seconds; no timeout | scoped-result | 明示なし |
| `2026-11-04_074608+0900-r04-exact-immutable-helper04` | Minimal ARM helper04 contract (pre-implementation) | source_sha=a13e1af58941e0304f2204ec352089387b99786c | PR_SVM_REGISTER_RELRO = 0x53764d04; arg2/3 current canonical or unambiguous current PA start/end, arg4/5 zero. (0,0) cle… | scoped-result | 明示なし |
| `2026-11-04_075700+0900-r01-be3-helper-01-0b-audit` | R01 helper 01–0b: be3 kernel / merged375 libc audit | source_sha=be3b251b6216dd242c7a4935b86bd645c34b13cf; source_sha=39a5a73a065229e652989222cbc855839b2b6960 | .../2026-11-03_153600+0900-r01-helper-runtime-smoke/: Old12491101success/ARM05EOPNOTSUPP/08success. Not current all-errn… | read-only-partial | R01 remains partial, not accepted. All eleven canonical option numbers exist in the current UAPI; th… |
| `2026-11-04_165700+0900-r01-backend-cross-check` | R01 backend exposure cross-check at be3 candidate | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf | Source-only dispatch/capability inspection: ARM exposes 01/02/03/04/06/07/08/09/0a/0b; UML exposes 01/02/03/05/08. No tests run. | partial-inventory | M01 remains open for exact args/errno, lifecycle, callers, donor provenance, tests and pins. |
| `2026-11-04_170000+0900-r01-argument-error-skeleton` | R01 public helper argument/error skeleton | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf | Source-only review recorded argument layouts and primary errno for 01–0b; nested errno, caller/test map and dependency pins remain open. No tests run. | partial-contract-inventory | M01 remains open; see R01-DEPENDENCY-AUDIT-2026-11-02.md. |
| `2026-11-04_170400+0900-r01-donor-origin-gaps` | R01 fixed donor helper origin and compatibility-gap review | default= fafdf1cccf3ccf09ceb363a3aca1ca0fae93fa51; carry=cc652baa0323b8b84401945d2b4411cea4a74c3a; SWMMU=2555127db3f852222e205d5c2544731c8503a7d6; candidate=be3b251b6216dd242c7a4935b86bd645c34b13cf | All 11 helper operations have SVM donor predecessors; fixed SWMMU has no SVM prctl ABI. Candidate ARM helper05 and stricter helper04 producer compatibility are initial-scope gaps. Read-only; no tests. | partial-provenance | See R01 audit; M02/R02 and M04/R04 remain open. |
| `2026-11-04_171100+0900-r01-helper06-07-consumers` | R01 helper06/07 committed consumer and test-source mapping | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf; libc_HEAD=51424967bf90a40839988333c9abc8a2c70bb244 | Mapped loader/static-relocation callers, legacy GOT and registry KUnit source cases; reported libc SHA 39a5a73a is absent locally. UAPI registry fork statement conflicts with clone implementation/tests. No tests run. | partial-source-audit | Exact matched dependency pin and resolved fork contract remain open. |
| `2026-11-04_171600+0900-r01-helper04-05-08-09-0b-consumers` | R01 helper04/05/08/09/0a/0b consumer and test-source map | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf; libc_HEAD=51424967bf90a40839988333c9abc8a2c70bb244 | Mapped FDPIC RELRO/share calls, TLS pin/unpin, COW checkpoint and cycle-counter test/caller sources. Candidate helper04/05 compatibility and helper09 fork-contract documentation remain open; no tests run. | partial-source-audit | Exact matched pin and runtime outcomes remain open. |
| `2026-11-04_171900+0900-r01-helper01-03-consumers` | R01 helper01–03 caller and test-source map | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf; libc_HEAD=51424967bf90a40839988333c9abc8a2c70bb244 | Mapped bootstrap/root query, PA-to-VA and install-root callers plus ARM/UML KUnit and runtime selftest locations. Source-only; no tests run. | partial-source-audit | All helper caller/test source locations mapped; exact errno coverage, matched libc pin, runtime results and compatibility gaps remain open. |
| `2026-11-04_172400+0900-r01-helper08-0b-errors` | R01 helper08–0b source-complete error-path audit | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf | Mapped UML/ARM checkpoint, ARM pin/unpin and ARM cycle-counter errno paths. UML has no user prctl dispatch for pin/unpin at this SHA. Source-only; no tests re-run. | partial-source-audit | See R01 dependency audit; M01/R01 and runtime verification remain open. |
| `2026-11-04_172600+0900-r01-helper04-05-errors` | R01 helper04/05 detailed validation and mutation-boundary audit | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf | Mapped RELRO and share registration validation errno branches, clear behavior and pre-commit mutation boundary; associated ARM/UML KUnit source suites. Source-only; no tests re-run. | partial-source-audit | Producer compatibility and matched runtime contract remain open; see R01 dependency audit. |
| `2026-11-04_173000+0900-r01-helper06-07-errors` | R01 helper06/07 registration and clone error-path audit | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf | Mapped legacy GOT/pool, module/typed/entry registry and clone paths against ARM wrapper and KUnit source. UAPI fork note conflicts with clone implementation/test cases. Source-only; no tests re-run. | partial-source-audit | Resolve published fork contract and exact supported subset; R01/M01 remains open. |
| `2026-11-04_173300+0900-r01-helper01-03-errors` | R01 helper01–03 ARM/UML return paths | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf | Mapped root output, phys2virt and TLS-root validation/error paths; noted ARM output error collapse versus UML propagated prepare-write errors. Source-only; no tests re-run. | partial-source-audit | Exact matched libc pin and runtime evidence remain open; see R01 dependency audit. |
| `2026-11-04_173600+0900-r03-fork-entry-provenance` | R03 donor fork mechanism vs candidate helper07 entry declaration | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf; libc_HEAD=51424967bf90a40839988333c9abc8a2c70bb244 | Fixed SVM donor uses ABI-locked ARM stub/frame handling and has no helper07 entry ops 6/7. Candidate fork requires registration; producer calls exist only in mutable libc changes. Source audit only; no runtime tests. | compatibility-dependency-open | Pin producer with kernel and verify donor-scope basic fork under R03/R04. |
| `2026-11-04_173700+0900-r01-current-dependency-inventory` | Read-only workspace source-pin recheck | parent_kernel=652a54e3c9570fa6dbb9443d73b1daea884e0a04; svm_sdk_HEAD=ef3db2070c8565733bc8b657053960b7e56036b6; donor_linux_gitlink=cc652baa0323b8b84401945d2b4411cea4a74c3a; donor_uclibc_gitlink=2dacda89021f9633f04378dda4ff001b685801bd; libc_HEAD=51424967bf90a40839988333c9abc8a2c70bb244; gcc_HEAD=f95d8fa83212a47092943cd421a01de6fb3cb1c1; buildroot=d2e171b1f0dc2960ad0ddd634c99cfe25f2faba6; binutils=40b870df56afbf40a90584c9d02b2bbf21949ff9 | The prior label `donor_kernel=ef3db207` was incorrect: `ef3db207` is the SVM SDK superproject HEAD; its `.gitmodules` and tree identify the actual kernel and uClibc pins above. Reported libc/LTP pins remain absent from the corresponding object databases; libc has 24 changed paths, GCC 2 modified files, generic Nabla aports/musl checkouts are not the private SVM sources, and LTP has 32 changed/untracked paths. Read-only; no tests. | dependency-inventory-corrected | R01/R05 need immutable, source-matched tuples before acceptance. |
| `2026-11-04_174400+0900-r01-workspace-scope-correction` | Expanded dependency search outside parent `repos/` | aports=3c733559ada7f6b99dd4044a08b0df94dddcf641; musl=514073f681522ea8d80b4a6b955bc4fbee9f608b; ltp=58f48a477f966e20c39927fc2718415f84307d60 | Found generic Nabla aports/musl and LTP worktrees; private `aports-svm-private` remains absent, reported LTP SHA `1bb350a1` is absent, and generic aports lacks reported private recipe/workflow objects. LTP has32 changes; musl is detached with build output. Read-only; no tests. | inventory-corrected | Generic checkouts are controls only; exact SVM source tuple remains open. |
| `2026-11-04_174000+0900-r03-candidate-fork-gate` | R03 candidate fork activation boundary | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf | `arm_svm_fork_prepare_child()` stages child/frame/signal state but source explicitly keeps backend fork and runtime readiness disabled. Earlier grouped-fork result recorded at `7385d5f4` is a different source and does not close this gate. No test run. | activation-disabled | R03 requires donor-scope fork and rollback evidence on one pinned pair. |
| `2026-11-04_180000+0900-r03-fork-source-correction` | Corrected interpretation of candidate parent/child fork gates | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf; libc_commit=94e3eb2dfc15cb53ece8423c7317e276895cc63b | The prior row misread the child hook's comment as a global backend disable. ARM sets `.fork` and `.fork_with_metadata`; a runtime-ready parent can pass `svm_fork_enabled()`. Candidate child handling requires a cloned entry declaration and leaves child readiness false for libc helper03 to set after fork. Helper07 ops 6/7 remain T11 and no matched donor-scope runtime test was run. | source-correction-runtime-unverified | R03 remains open pending donor-compatible basic fork and minimum rollback evidence on a pinned pair. |
| `2026-11-04_203600+0900-r02-arm-helper05-gap` | R02 ARM helper05 share-on-fork capability and test-source boundary | carry_kernel=cc652baa0323b8b84401945d2b4411cea4a74c3a; candidate_kernel=be3b251b6216dd242c7a4935b86bd645c34b13cf; uclibc=94e3eb2dfc15cb53ece8423c7317e276895cc63b | Source-only: fixed carry keeps the registered backing shared RW across fork; candidate common MM clones and finalizes share metadata, but ARM omits `share_regions`, so helper05 returns `EOPNOTSUPP`. Share-specific KUnit sources are UML-only; no ARM share test source found. No tests run. | initial-scope-gap-confirmed | Do not count a capability-bit change alone; verify ARM registration, parent/child write visibility, clear, fork cleanup and the matched uClibc producer path. R02 remains partial. |
| `2026-11-04_213300+0900-r02-arm-share05-kunit` | R02 ARM candidate storage KUnit after correcting fresh-exec test setup | candidate_base=be3b251b6216dd242c7a4935b86bd645c34b13cf; test_fix=ff804d4c1dc3; fixtures=551f55cb09839d30d8443a2e92af491b25a0072b | ARM storage KUnit: 153/153 pass, including signal-GOT 10/10. Full `svm_arm_ci.py` gate fails at raw MPU probe: helper/exclusive/Thumb markers appear, then `SVM_ARM_MPU_FAILURE` before clone-gate pass. The ARM backend does not advertise `share_regions`. | local-candidate-kunit-pass / full-arm-gate-failed | The test fix corrects an invalid assertion that fresh exec has no allocator object; the required invariant is no inherited-source alias. It does not validate helper05 or close R02/R03. Helper05 stays unsupported; matched ARM parent/child/clear/fork-cleanup proof remains required. |
| `2026-11-04_215800+0900-r03-raw-fork-refusal-errno` | R03 raw ARM fork refusal diagnostic | candidate=ff804d4c1dc30d737b98714857a5a06360bcb5c1; fixture=tools/testing/selftests/nommu/svm_arm_raw_exec.S; diagnostic-output=/tmp/svm-r02-arm-share05-trace2-output/serial.log | Serial markers show helper, exclusive and Thumb checks, followed by `SVM_ARM_MPU_FAILURE`. Temporary kernel tracing confirms child-PC resolution succeeds; `svm_registry_fork_entry()` returns `-ENOENT` for continuation `c0000358` because the raw fixture registers no fork entry. The diagnostic raw-svc call is the first `fork()`; the fixture expects `-EINVAL` and stops before seven transfer probes or later `clone()` / `clone3()` cases. The SVM note is ABI 2 / TCB 48, helper03 is invoked, and candidate `arm_svm_fork_pre_mm()` permits original-stack ABI-2 fork. Fixed-carry source has a stub-less raw-svc path, but full donor runtime remains unverified. The fixture is a transition-time refusal gate, not donor regression evidence. All temporary tracing was restored; candidate worktree is clean. | fork-entry-lookup-enoent-confirmed / donor-runtime-unverified | Keep R02/R03 open. Port the donor-compatible basic fork path without T11, then replace the transition-time refusal gate with a donor-matched test. Do not count refusal errno as acceptance or infer MPU transfer behavior from the generic failure marker. |
| `2026-11-04_230710+0900-r03-fixed-carry-fixture-mismatch` | R03 fixed-carry raw fixture probe | donor=cc652baa0323b8b84401945d2b4411cea4a74c3a; fixture_source=a111d745bdfba3d78ed456c4fccc6179f1750c5e; build=system ARM GCC 13.3, GCC plugins disabled, SVM_STACK_ANCHOR=y | Donor kernel build passed and QEMU halted normally. The ABI-noted fixture printed `SVM_ARM_RAW_EXEC_REACHED`, then `SVM_ARM_MPU_FAILURE`; it did not print `SVM_ARM_HELPERS_PASS`, and source order shows failure inside `mpu_helpers()` before `mpu_clone_gate()`. Temporary `copy_mm`/`copy_thread` diagnostics emitted no marker because fork was not reached, and were removed. This fixture cannot establish fixed-carry fork behavior; no fork return or child status was observed. | donor-fixture-mismatch / fork-unverified | Obtain a userspace fixture matched to fixed carry before claiming donor runtime acceptance; keep R03 open. |
| `2026-11-04_231700+0900-r03-carry-basic-fork-baseline` | R03 recoverable fixed-carry donor baseline evidence (run dated 2026-10-29) | kernel=cc652baa0323b8b84401945d2b4411cea4a74c3a; Buildroot=d2e171b1f0dc2960ad0ddd634c99cfe25f2faba6; GCC=f95d8fa83212a47092943cd421a01de6fb3cb1c1; uClibc=2dacda89021f9633f04378dda4ff001b685801bd; serial_sha256=459c1405a180d5f6af524f766dbcda1fed0ad50ca88d2c84152cb595df6017fe | Existing carry-control QEMU serial shows the child ran, changed its private fork buffer, and the parent retained its original value; `SVM_SMOKE_PASS`, TAP case 1/2 passed. The same run passed split-stack argument migration (2/2 total). This is donor baseline evidence only, not candidate compatibility evidence; the log also records IRQ17 unhandled diagnostics. | donor-basic-fork-baseline-confirmed / candidate-pair-open | Reuse this pinned smoke fixture against the candidate without helper07 ops 6/7; then verify child readiness and minimum rollback. |
| `2026-11-04_075700+0900-r05-a13-merged-final-package` | Final a13 / merged RELRO-admission / f11 package integration | source_sha=a13e1af58941e0304f2204ec352089387b99786c; source_sha=0c226c15ad1f84981db4fc0af703a814bbf9b163 | COMPLETE: see REPORT.md, manifest.json and SHA256SUMS. Full package RC0, P274365, one-note5/5, required installed guest4… | scoped-pass | 明示なし |
| `2026-11-04_075700+0900-r06-zpoline-redzone-and-inventory` | Explicit zpoline RED and bounded R06 inventory | 未記録 | The original unchanged 47-case core ELF under zpoline=1 fails 45/47 on both be3 and a13; TAP46 SHARE05 register/clear/fo… | red-runtime-and-scoped-validator-pass | 明示なし |
| `2026-11-04_083933+0900-r05-be3-helper04-package` | Source-matched be3 package: installed runtime and helper04 refusal | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf | New kernel build/KUnit: NOT RUN pass | scoped-pass-loader04-refused | 明示なし |
| `2026-11-04_084424+0900-r04-helper04-producer-contract` | helper04 producer contract: refusal causes and next proof | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf | Mirrored current panels and this summary are a separate documentation commit in envzhu/svm-private-linux:svm-integration… | audit-only-implementation-open | 明示なし |
| `2026-11-04_085449+0900-r06-be3-six-aggregate-profiles` | be3 six aggregate KUnit profiles: source/frozen identity gate | kernel_commit=be3b251b6216dd242c7a4935b86bd645c34b13cf | svm-sas / 953 / 34 / 0/0/0 / RC0/0/0 / Normal halt | scoped-pass-r06-open | The first sandbox guest failed before boot with ptrace EPERM/no KTAP. A subsequent mistaken wrapper … |
| `2026-11-04_092300+0900-r03-bounded-lifetime` | R03 bounded ARM fork/lifetime regression | source_sha=be3b251b6216dd242c7a4935b86bd645c34b13cf; source_sha=ed9776a92a4a1504200a60909401b2617eeacfe2 | Status: scoped PASS, 24/24 sequential iterations. R03 remains open. | 明示なし | 明示なし |
| `2026-11-04_093300+0900-r04-helper04-dedicated-dso` | R04 helper04 dedicated-DSO compatibility proof | source_sha=be3b251b6216dd242c7a4935b86bd645c34b13cf; source_sha=ed9776a92a4a1504200a60909401b2617eeacfe2 | Progress remains UML 60%, ARM MPU 30%, R01-R07 accepted 0/7. | 明示なし | 明示なし |
| `2026-11-04_095400+0900-r06-zpoline-safe-thunk-rejected` | R06 restricted zpoline safe-thunk audit: rejected | source_sha=be3b251b6216dd242c7a4935b86bd645c34b13cf; source_sha=39a5a73a065229e652989222cbc855839b2b6960 | Original unchanged fixture with zpoline=1: 47/47 PASS through fallback, | 明示なし | 明示なし |
| `2026-11-04_104600+0900-r06-zpoline-v1-v2-policy-reconciliation` | R06 zpoline v1/v2 policy reconciliation | 未記録 | but the original be3 and a13 guests both remain 45/47 RED in explicit | 明示なし | 明示なし |
| `2026-11-04_114300+0900-resume-checkpoint` | SVM/SWMMU integration resume checkpoint | source_sha=652a54e3c9570fa6dbb9443d73b1daea884e0a04; source_sha=be3b251b6216dd242c7a4935b86bd645c34b13cf | suites, and the rebuilt concurrent runtime pass. The runtime completes 8/8 | 明示なし | The extended loader lane is not accepted. Its first preserved run proves that |
| `2026-11-04_120600+0900-publishable-base-r03-integration` | Publishable source base and R03 usercopy integration | source_sha=a5bef16ad58471544ea36a82d43b6e55191dd6e8; source_sha=be3b251b6216dd242c7a4935b86bd645c34b13cf | all six selected ARM SVM KUnit suites pass, including 37/37 table cases; | 明示なし | 明示なし |
| `2026-11-04_124000+0900-r04-loader-capacity-retry` | R04 loader capacity and retry sub-gate | source_sha=94e3eb2dfc15cb53ece8423c7317e276895cc63b; source_sha=be3b251b6216dd242c7a4935b86bd645c34b13cf | acceptance stays 0/7. | 明示なし | 明示なし |
| `2026-11-04_125300+0900-r04-init-harness-diagnostic` | R04 init harness diagnostic | 未記録 | stays 30%, and R01-R07 acceptance stays 0/7. | 明示なし | 明示なし |
| `2026-11-04_125700+0900-r04-uclibc-publication` | R04 uClibc source publication | source_sha=94e3eb2dfc15cb53ece8423c7317e276895cc63b; source_sha=829a01e326f569d13adab86a5c54333d6af9b996 | ARM MPU stays 30%, and R01-R07 acceptance stays 0/7. | 明示なし | 明示なし |
| `2026-11-04_131000+0900-r04-general-producer-audit` | R04 general producer compatibility audit | 未記録 | P3 focused ARM runtime: Two non-fixture-style DSOs; both RO ranges reject writes; candidate PA remains shared across for… | 明示なし | 明示なし |
| `2026-11-05_000000+0900-r03-candidate-carry-runtime-gate` | R03 donor-matched fixed-carry runtime on candidate ARM kernel | candidate_base=ff804d4c1dc30d737b98714857a5a06360bcb5c1; donor_uclibc=2dacda89021f9633f04378dda4ff001b685801bd; fixture_control=706e9f49323c17af40d33b0b7f07940bce81c609e46a944319b877e310b5f6f8; fixture_smoke=0a71409d7e2a3195e9a21fa91978e9ab55da494d8346de4fcc42d19368938c7d; build_image_sha256=3ecca0658d2396536b0a4964468f30b28d88dcd7c4c4b0c4d784055a8e686af4; serial_sha256=bbd582cd04212012caac6a15a137c8f02251ab4a84deb7c4ab1dbe1629b6fc85; install_diag_image_sha256=6af9849cabcada9ab0a1f84089c57089b70eb5e3063f186046b26332e5ba3ffc; install_diag_serial_sha256=09199920859c03a0b359c2bfcfb34a315e7d1689464776a4c6603f4318fda3a2 | Donor fixture TAP: 0/2. The exact static uClibc source gets the SVM root and writes it directly to TCB; `PR_SVM_INSTALL_L1_TLS` startup is under `#ifdef SHARED`, and its NPTL fork path uses GET/direct-store. The runtime log contains install calls only in pre-init KUnit, none after `/init`. QEMU diagnostics show `copy_mm()` → `dup_mmap()` returns `-EINVAL` with `svm_runtime_ready=0`, bootstrap mapping enabled, and page-table fork support enabled. `copy_thread()` and child-frame/legacy-entry preparation are not reached. Temporary diagnostics were removed. The candidate user-bank builder adds the table arena as `VM_READ` (PL0RO/XN), and KUnit checks those attributes; no QEMU user-mode write rejection has been recorded. | candidate-donor-runtime-failed / static-readiness-and-live-mpu-proof-open | Prove the table write fault under QEMU, integrate the static startup/readiness contract, then retry donor fork and test child isolation/minimum rollback. This result does not evaluate the legacy fork-entry fallback. |
| `2026-11-05_010000+0900-submodule-layout-recheck` | Read-only distinction between integration kernel parent and SVM SDK umbrella submodules | integration_parent=652a54e3c9570fa6dbb9443d73b1daea884e0a04; sdk_superproject=ef3db2070c8565733bc8b657053960b7e56036b6; sdk_linux_gitlink=cc652baa0323b8b84401945d2b4411cea4a74c3a; sdk_buildroot_gitlink=d2e171b1f0dc2960ad0ddd634c99cfe25f2faba6; sdk_uclibc_gitlink=2dacda89021f9633f04378dda4ff001b685801bd | Integration kernel parent has no `.gitmodules` or gitlinks. Separate untracked SDK checkout `repos/svm-private-svm-nommulinux` has `linux`, `buildroot`, and `uclibc-ng` gitlinks, but no `aports`. It was not modified. No tests run. | names-confirmed-gitlinks-deferred | Keep `linux` and `aports` as agreed names in the intended integration superproject; add/update gitlinks only after source SHAs are validated. |
| `2026-11-05_020000+0900-r03-mpu-probe-config-failure` | QEMU MPU write-rejection probe setup diagnostic | candidate_base=ff804d4c1dc30d737b98714857a5a06360bcb5c1; probe_binary_sha256=91b2ee533583f64c36a1de147f9fef38515f0395ab3da0c544c8d8d8acf0f192; image_sha256=01bd666d5c5344fbac85d7ce7f9fbd0376ab0c858548aa0275ad5b402d6f08a5; serial_sha256=c72ab1254dd6a62a872ea7af19eb6bd909ff1672501c693e788008655da930e6 | The generated config lacked `SVM_USER_HELPERS` and `SVM_USER_MAPPINGS`; QEMU reached `/control` then failed with `SVM_PHYS2VIRT_FATAL`/`EINVAL` before the custom probe. The image ran only table (5/5) and common page-table (9/9) KUnit. Later source-path inspection showed this build used parent kernel `652a54e3`, whose `ARM_SVM_TABLE` Kconfig does not select those options; candidate `ff804d4c` does. Invalid wrong-source attempt; no target result or acceptance credit. | wrong-source-parent-build | Rerun against candidate source with the selected config; see the corrected candidate probe below. |
| `2026-11-05_030000+0900-r03-candidate-mpu-write-and-post-install-smoke` | Candidate ARM MPU table protection plus basic fork smoke on QEMU `mps3-an547` | candidate_base=ff804d4c1dc30d737b98714857a5a06360bcb5c1; arm_patch_sha256=32d1a41ed602f613088d62fe343b84cf79df3107c2b463a93803708a1d63fa65; config=ARM_SVM_TABLE/SVM/SVM_USER_HELPERS/SVM_USER_MAPPINGS=y; image_sha256=d424877ce505ea207f9add8875750d914bdbeb9c41f72b9ab18d1175d195b6a1; probe_binary_sha256=e7941ce133fbec9de1daf045175fde4f9a0de2c190f6b33a0deb034570e6126e; serial_sha256=fab0db2bcf8ea9d8ed3101880d4a4a8c37e8ea282c59f6f501e11d259b93fbca | Correct candidate source built with all four config options enabled. ARM storage/lifecycle KUnit total: 153 pass, 0 fail, 0 skip. Custom user probe explicitly calls `PR_SVM_INSTALL_L1_TLS`, then verifies a child table-root write terminates with exactly `SIGSEGV` (`SVM_MPU_TABLE_WRITE_SIGSEGV`); it continues into a real fork and parent/child data isolation (`SVM_SMOKE_PASS`). Existing morestack-argument smoke prints GREEN and the system halts normally. This proves the live MPU write boundary and post-INSTALL basic fork path; it does not prove automatic pinned-static-libc readiness or donor-matched fork, which remain open. | candidate-live-mpu-and-post-install-smoke-pass / static-readiness-and-donor-pair-open | Integrate/test static startup readiness with the selected libc, then rerun donor basic fork and minimum rollback on the matched candidate pair. |
| `2026-11-05_034500+0900-r03-static-startup-no-install-fork` | Candidate ARM static-startup readiness, MPU boundary and donor-scope fork smoke on QEMU `mps3-an547` | candidate_base=ff804d4c1dc30d737b98714857a5a06360bcb5c1; arm_patch_sha256=32d1a41ed602f613088d62fe343b84cf79df3107c2b463a93803708a1d63fa65; uclibc_source=51424967 (startup/runtime/__uClibc_main/common-fork/NPTL-fork/ARM-fork-entry content matched); libc_archive_sha256=1b2ce4d2efcc0caa1b381559d8e5520bd2c6aa096359e27fa4e1aa0087c5fbb2; test_source_sha256=200bd6ef4f4b68d3c9c41bce58e7150a44ee5479e3f0a83135d80a31198c81ee; test_binary_sha256=788065509e39ffd94b0438457110ed18c07f1e65212746b180cb0b2bf35e681c; config=ARM_SVM_TABLE/SVM/SVM_USER_HELPERS/SVM_USER_MAPPINGS=y; image_sha256=28d673179d930e77cb9c4baf10b1f5e0e57bf83503e5363bb8ce09ffa3a9a72c; serial_sha256=5769321d771999aa48b91e05e0d3e98b3cc067801e6a2692610043073b8803a1 | Static test source contains no INSTALL call; startup's committed source and `__uClibc_main` call path were confirmed in the linked static libc. QEMU observed `SVM_SMOKE_BEGIN`, root present at main, child table-root write `SIGSEGV`, and regular fork parent/child isolation (`SVM_SMOKE_PASS`). ARM KUnit: 153 pass, 0 fail, 0 skip; morestack-argument test GREEN; system reached normal halt. Relevant libc sources match `51424967`, but Buildroot stage lacks Git metadata, so full package pin remains unverified. | static-startup-and-basic-fork-pass-for-relevant-source-set / full-package-pin-and-lifecycle-open | Preserve this source-hash evidence; complete the Buildroot/uClibc dependency pin and minimum rollback, exec-cleanup and installed-runtime gates. |
| `2026-11-05_040000+0900-r03-legacy-fork-fallback-coordinator-kunit` | Full child-preparation fallback for fixed era-2 fork stub with no registry declaration | candidate_base=ff804d4c1dc30d737b98714857a5a06360bcb5c1; arm_patch_sha256=c9e22db8bb7c26b6a55154b3350c9dcb4229c4c695579d2374b97fbedd22c768; test_file_sha256=39ca7a70644c05908ef8cffac1d3c5bc47c12ec2525502dc3d8e647fdc073d02; config=ARM_SVM_TABLE/SVM_USER_HELPERS/SVM_USER_MAPPINGS=y; image_sha256=1ddacf8148c3445f72e89b3d8ec12d54f5daf10f67196e086780f567be6679bb; serial_sha256=00656f682ad26d585a47eb7f4d582401cc65a5cf5c9ec7569d49bd6b73b98612 | Coordinator KUnit confirms `svm_registry_fork_entry()` returns `-ENOENT`, then `arm_svm_fork_prepare_child()` accepts the canonical legacy fork stub and stages child frame/anchor state while leaving runtime readiness/fork enabled false. The negative test rejects a noncanonical SVC; direct helper tests cover canonical fork and clone5 stubs. All ARM storage/lifecycle KUnit: 153 pass, 0 fail, 0 skip; static-startup QEMU smoke also passes table-root SIGSEGV, parent/child isolation, morestack GREEN and normal halt. The tested uClibc `51424967` source includes helper07 registration attempts, but the QEMU run does not establish their success or prove fallback use at runtime. Exact fixed uClibc `2dacda89` runtime remains before child preparation because static INSTALL/readiness is absent; complete package pin remains open. | fallback-coordinator-kunit-pass / exact-old-donor-runtime-and-package-pin-open | Keep R03 partial until the selected static startup is integrated and the exact old-donor source tuple passes candidate QEMU fork and minimum rollback checks. |
| `2026-11-05_113100+0900-r03-integration-branch-fixed-fork-fallback` | Port fixed donor-era fork/clone5 stub continuation into current integration source without T11 registration ops 6/7 | integration_base=6129b096c691e45059cbb5ad6d14b5ed5498401a; parent=2a6510021c50df2ebce1c8ced2fc406956e524bb; code_patch_sha256=0c101ff3307169d3cd878a0952fcef8781e64e63aaea9a1dee7c984b25c5bc2c; config=ARM_SVM_TABLE/SVM_USER_HELPERS/SVM_USER_MAPPINGS=y; xipImage_sha256=054b07887877e46dbb431e3b6878f62a209f884887e37131608a40b7cfe9db90; KUnit=156/156 pass, 0 fail/skip (JSON `8cfba0b3fd1ff56e6423002ae3d1648d4b0f64dd819af7f81d19a183501c5977`); fresh_static_smoke_sha256=d6c87a5a34d57780b7e006b971063dc1ffe379edddeca7d65311e27f12080e76; runtime_serial_sha256=10820d8e9fbe4af3f0872c4822269aade80b6c0473c71c800b8372806849b22c | Target branch ARM build completes. No-entry coordinator tests prove registry `-ENOENT` fallback for canonical fork and clone5 stubs and reject unsupported syscalls. Freshly linked static smoke passes child write isolation and morestack argument migration, then reaches normal halt. An older Oct 29 prebuilt smoke failed; it is excluded from acceptance and the freshly linked binary is the passing artifact. Userspace is content-matched to uClibc snapshot `51424967`, which contains helper07 registration attempts, so runtime selection of fallback is unproven. `fork.c`, ARM `svm_fork_entry.S`, and NPTL `fork.c` match fixed donor `2dacda89`, but full startup/runtime and package pin do not. Exact donor startup, helper03 readiness and exec cleanup remain open. QEMU evidence: `/tmp/svm-m03-integrated-output/serial-fresh-smoke-20261105.log`; standalone KUnit serial: `/tmp/svm-m03-integrated-output/serial-kunit-20261105.log`. | integration-branch-basic-fork-and-coordinator-fallback-pass / exact-donor-runtime-and-exec-open | Keep M03/R03 active; close exact donor startup/runtime and lifecycle gates before returning to M02 helper05. |
| `2026-11-05_122300+0900-r03-fixed-donor-bootstrap-runtime` | Admit exact fixed static donor only after proving its era-2 TLS root before copy_mm | integration_parent=01647c1b66bf3de764ab4aa616f74fb68aee252d; source_commit=7813cc232d6b4; donor_uclibc=2dacda89021f9633f04378dda4ff001b685801bd; code_patch_sha256=2a3221fced1a0e3a267e7dd1c6d36199baefe341ec58e15bb680be620ecca016; libc_archive_sha256=54e636361baea0d41f934834df5f1b0273c88e08e6b61db6caed8b9b487fe3e94; smoke_sha256=0f25b02c7327d0025eaab91f9e709973add804f5b828bc6b15c8f9618fe5eec9; xipImage_sha256=b5e2c8c293343a6ef4355e26f9ea6efdcd2982af2221724b2b5fbef7a950992b; serial_sha256=7257d241d456e67ec02ff857c635f40f5e1a9bdf4c61db6caed8b9b487fe3e94; KUnit=157/157 pass, 0 fail/skip; KUnit_JSON_sha256=556529ffac3cdaabdddef28cea1a13638eca68c1500e8c55a0a5a008e6c3cd82 | Exact 2dac static NPTL startup publishes the correct root in TLS without INSTALL_L1_TLS. The pre-MM hook now validates that writable slot against the authoritative page-table root before marking the parent ready; child staging uses the policy-only check and stays disabled until its transactional repair commits. QEMU reports `SVM_SMOKE_PASS`, child-only modification with unchanged parent data, morestack GREEN and normal halt. checkpatch reports 0 errors/warnings. This closes exact-donor startup/readiness/basic-fork compatibility, not minimum failure rollback or exec cleanup. | exact-fixed-donor-basic-fork-pass / rollback-and-exec-open | Keep M03/R03 active; verify minimum failure rollback and exec cleanup before returning to M02 helper05. |
| `2026-11-05_130000+0900-r03-initial-lifecycle-close` | Close initial-scope minimum rollback and single-exec cleanup from the exact-donor kernel run | source_commit=7813cc232d6b4; donor_uclibc=2dacda89021f9633f04378dda4ff001b685801bd; KUnit=157/157 pass, 0 fail/skip; KUnit_JSON_sha256=556529ffac3cdaabdddef28cea1a13638eca68c1500e8c55a0a5a008e6c3cd82; serial_sha256=7257d241d456e67ec02ff857c635f40f5e1a9bdf4c61db6caed8b9b487fe3e94 | Individual PASS results: fixed donor pre-MM, child late failure, child restage failure, coordinator final-action failure, page-table range rollback, page-table allocation rollback and exec table preparation. Source tracing verifies `begin_new_exec()` replaces and destroys the old MM, `flush_thread()` clears the task sigframe ledger, and the FDPIC loader initializes the new MM as not ready before allocating its SVM table. This is the donor-required minimum safety boundary; no repeated-exec stress is inferred. | M03-initial-scope-complete | Resume M02/R02 helper05. Keep repeated exec as T04 and final-source/package pin gates in R06/R07. |
| `2026-11-05_135500+0900-r02-helper05-exact-donor-runtime-gap` | Run exact donor dynamic helper05/fork path on the integrated ARM kernel | source_commit=152519dd6f382aabdccdf713800d0a90480adb3a; donor_uclibc=2dacda89021f9633f04378dda4ff001b685801bd; dynamic_probe_sha256=cbbffa97aaa095e8a7b17a02649a59f1d42e42ab5d7fb5799379d6157ff79b3a; clean_runtime_serial_sha256=a6de5c48911a288d79e981cde961f01e4928e8ee4bc30aeb9800fb274d32500d; diagnostic_serial_sha256=091b25f98f80f5fb0175ae231615d3ca321f234bfd2fe5cee56e529c5e643c58 | QEMU MPS3 KUnit passes all configured suites before init. The exact donor dynamic loader calls helper05 for `0x9048c000–0x9071a000`; diagnostic trace records `-ENOTUNIQ`. Fork tracing shows pre-MM, copy-MM and copy-thread all return 0 and the parent reaches its post-fork marker, but the child never reaches its first marker within 60 seconds. VMA diagnostics show the requested min–max span crosses multiple independent regions and unrelated allocations; it is not a set of aliases for one exact backing region. Fixed carry also requires one exact whole-region match, and its constdisp mapper matches current source. Broad kernel acceptance is rejected as unsafe. Diagnostic and experimental kernel edits were restored. | helper05-runtime-fail / cross-stage-dependency | Keep M02 active and stop before implementation choice: decide whether to repair the old producer under R04 or extend M03 dynamic-child fallback without weakening helper05. |
| `2026-11-05_143000+0900-r04-helper05-exact-writable-region` | Correct the old uClibc helper05 producer and return to the matched dynamic M02 gate | kernel_source=ca002771d8cef576c55c73d4b9b6d58ddd4cb72a; uclibc_source=dc7aafe51; donor_base=2dacda89021f9633f04378dda4ff001b685801bd; loader_sha256=ba2504e80d8e23853c1ea5a0fcf62c2b35bc161a9eefb2f95175c9be10f1bf2d; donor_libc_sha256=e250e7a1e663f3160a49da63f642c9b19212f67677df1f25419c7f98a2e6d30b; dynamic_probe_sha256=cbbffa97aaa095e8a7b17a02649a59f1d42e42ab5d7fb5799379d6157ff79b3a; cpio_sha256=62f9f419cd8ece92a750324273c079adc461ac5ee3ee9c0cfe4d194aca51b3ab | The producer now selects the last writable FDPIC PT_LOAD instead of the min–max span over all PT_LOADs. QEMU MPS3 reports helper05 `0x91058000–0x9105b000`, `ret=0`; all 13 configured KUnit suites pass and the parent returns from fork. The child still does not reach its first post-fork marker within 60 seconds, proving the remaining M02 failure is beyond helper05 admission. The donor-base loader builds and runs. After rebasing onto uClibc `94e3eb2`, loader-only build reaches an existing unresolved `memset` generated by later zero initialization; the old-donor full build gate also rejects the current kernel TCB selector. | M04-helper05-producer-complete / M02-dynamic-child-open | Keep the strict kernel whole-region contract, resume M02 child-return diagnosis, and retain final rebased loader/package build as an R04/R05 gate. |
| `2026-11-05_150000+0900-r02-dynamic-child-continuation-diagnostic` | Locate the post-helper05 dynamic child stall without adopting diagnostic code | kernel_source=fac713f5c2a5d81defe00b699d8ba8f35aee0bae; uclibc_source=dc7aafe51feea3955e506b58717b20e2d0f22821; fault_log_sha256=cea2d1e1b7b9faa1c537070790936b88f0c6e7cd2fed55f2f378e892b418696d; address_log_sha256=5249cb466b0ad85dee36d71d548f10a063dbcdcf20be4f39e6559ddeb505bf7e | Temporary MPU tracing shows child pid 338 emits roughly 7,500 data faults per second at runtime PCs mapping to NPTL `fork()` pre-syscall instructions, against canonical addresses `0xc0121470`, `0xc0121478`, and `0xc0121618`. The expected child branch starts at `fork+0x22c`; it is never reached. This rules out helper05 admission and the probe's first write as the immediate failure. Diagnostic source was restored. | M02-dependency-isolated / M03-dynamic-continuation-reopened | Stop before changing stage order. Confirm returning to M03/R03 child frame/continuation repair, then rerun the same matched M02 probe. |
| `2026-11-05_161500+0900-r03-dynamic-nptl-list-diagnostic` | Correct the dynamic child control-flow diagnosis and locate the repeating fault loop | kernel_source=7b29e2ca2778528fff92b6f6f0f1b9be2f69c431; uclibc_runtime_base=2dacda89021f9633f04378dda4ff001b685801bd; helper05_producer=dc7aafe51feea3955e506b58717b20e2d0f22821; qemu=mps3-an547; KUnit=13 suites green before runtime | Temporary tracing records expected clone5 continuation PC, `r0=0`, saved LR to `fork+0x160`, execution of `fork+0x22c`, and `__svm_anchor_fork_child`. Repetition begins in `__reclaim_stacks()` when inherited circular-list links retain parent `0xc012...` coordinates and cannot equal the child-coordinate head. This supersedes the 15:00 control-flow interpretation. Diagnostics were removed; no kernel implementation change was retained. | continuation-proven / dynamic-NPTL-list-repair-scope-open | No fixed-donor repair contract or old acceptance proof was located. Propose T12 and a clone5 ABI fixture for M02 helper05 sharing; obtain agreement before changing the acceptance fixture. |



Additional cutoff artifact: `2026-11-03_101100+0900-actions-storage-retention14.patch` is a patch file rather than a run summary. It is excluded from integration evidence; no source SHA or test result is asserted for it. GitHub Actions storage remains outside this task.

## Integration checkpoints

| Stage and source | Tests/results | Decision and open boundary |
| --- | --- | --- |
| R01, integrated audit snapshot 636c88a4 | Mapped 11 helper operations and backend differences; later audit counted nine identical default/carry mm/svm blobs once. | Partial; final helper contracts, userspace callers and source pins remain. |
| R02 UML/common MM, 1dd4402b plus scoped candidates | Core gate: KUnit suites 11/4/17/6, user 47/47, native 2/2; full KUnit 1063 pass / 63 skip / 0 fail. Shared-COW split 5/5 and bounded SHARE05 3/3 in separate sources. | Scoped evidence only; protected ARM COW/fork remains disabled. |
| R03 ARM fork/lifetime, a13e1af and be3b251b | Grouped private fork ARM KUnit 97/97 and live fork 12/12. Unchanged be3 runtime passes 24 sequential fork/lifetime cycles. | Partial; stress, thread, borrowed-MM, fault injection, complex DSO and full installed runtime not established. |
| R04 helper04/uClibc, be3b251b + uClibc 94e3eb2 (tree 829a01e3) | Build/install ABI check passed; policy tests and 16 producer geometries passed; raw-first/DSO-first QEMU overlays pass capacity, ENOSPC, reclaim, EEXIST, retry, fork PA and EACCES. | Published uClibc is accepted only for narrow capacity/retry behavior. General dual-range producer is T08. |
| R05 package, Buildroot 4ff33150, apps/config f11f3f1 | Full svm-tests build/install and selected installed probes passed; P274 365 ELFs / 0 rejections. | Partial; selected runtime does not equal full installed-runtime acceptance. |
| R06 be3 aggregate profiles | Six profiles: svm-sas 953/34, nommu-runner 853/34, nommu-sas 853/34, mmu 875/30, nommu-runner-tt 853/34, mmu-tt 875/30 (pass/skip). Explicit zpoline 45/47 RED from red-zone overwrite; -mno-red-zone 47/47 diagnostic only. | Aggregate profiles do not replace 144 per-configuration or legacy gates. |
| R07 source history review | An isolated 264-commit trailer cleanup preserved tree/parent mapping; eight existing GPG signatures could not be retained. | Human disposition remains open. This is separate from Codex-Logs removal. |
| R01/M01 dependency pin recheck — 2026-11-04 | Read-only search of 106 top-level `/tmp/svm-*` Git repositories found no commit matching libc prefix `39a5a73a`; candidate kernel commit `be3b251b` is present. | No replacement libc pin or matched pair established; no build/test run. R01/M01 remains partial. |
| uClibc related-repository inventory — 2026-11-04 | Read-only fetch/inspection: `envzhu/svm-private-uclibc-ng:svm-integration-7.4` at `94e3eb2dfc15cb53ece8423c7317e276895cc63b`, tree `829a01e326f569d13adab86a5c54333d6af9b996`; 12 commits after local stage `0ffb5343`. | Source and checker/test files are present; no task dashboard/logs. Reported libc SHA `39a5a73a` is absent from the fetched branch history. R04 bounded evidence remains scoped; R01/M01 and matched pair remain open. No build/test run. |
| R03 helper07 producer provenance correction — 2026-11-04 | Kernel candidate `be3b251b`; published uClibc `94e3eb2`. | Immutable libc source contains calls for candidate registry entry ops 6/7. These ops are absent from fixed SVM donors, so they are T11; initial donor-scope fork must not require them. No tests run. |
| R01 published uClibc helper caller map — 2026-11-04 | uClibc `94e3eb2dfc15cb53ece8423c7317e276895cc63b`; candidate kernel `be3b251b`. | Source callers mapped for helpers 01–07 and 09/0a; no uClibc callers found for stats08/cycles0b, and no direct unregister producer found in searched loader/libc paths. ABI shape checker sources are inventoried. Source-only; no tests. R01/M01 remains partial. |
| R01 helper07 cleanup path audit — 2026-11-04 | uClibc `94e3eb2`; kernel `be3b251b`. | Final uClibc dlclose unmaps PT_LOADs; kernel NoMMU unmap invalidates registry rows/cookies, and mm teardown destroys the registry. KUnit source covers registry lifecycle/invalidation. No end-to-end dlclose/exec runtime was run; R01/R03 remain partial. |
| R03 fixed-carry fork ABI comparison — 2026-11-04 | SVM SDK `ef3db207`; fixed kernel gitlink `cc652baa`; fixed uClibc gitlink `2dacda89`; candidate kernel `be3b251b`; published uClibc `94e3eb2`. | Fixed carry calls `svm_fork_precheck()` before `copy_mm()` and repairs child fork state using its ABI-fixed ARM fork stub/frame layout. Its registry UAPI ends at ops 1–5. Candidate child preparation needs entry ops 6/7 (T11). Published libc records registration failure without blocking fork; this can serve the fixed kernel path, but fixed libc with candidate kernel lacks the required row. Source comparison establishes an initial-scope compatibility gap; no pair runtime was run. | initial-fork-compatibility-gap | Port donor-compatible fork continuation without T11, then verify minimum rollback and child readiness on a matched pair. |

## Log-history cleanup preflight — 2026-11-04

- Obsidian `main`: 304 run directories dated 2026-10-29 onward and 3,285 currently tracked paths in the agreed removal scope; 3,287 dated paths were found in the available historical path scan. The scan is incomplete because commit `c5934a972ca4d43ec05c9ea05ccaf0c82dd50e7e` is unavailable locally and the server did not provide it. No history rewrite was attempted. The 304 run-level summary rows remain based on present source evidence. Fields absent from source summaries are explicitly marked `未記録` / `明示なし` (45 rows lack a source SHA field, 35 lack recorded test counts/results, 290 lack an explicit disposition label). These are not inferred as passes or adoption decisions.
- Kernel documentation branch `svm-integration-7.4`: remove the full `collaboration-notes/svm-integration-7.4/Codex-Logs` path from history.
- Reference audit: 203 kernel documentation links and 313 Obsidian links to the removal scope now point to this history entry point; four Obsidian links to pre-2026-10-29 logs remain on their original targets.
- The 2026-11-02 08:00 handoff was removed from both current trees. Local bundles containing the target Codex-Logs and the pre-rewrite recovery bundle were removed. The subsequent local kernel-history rewrite, failed whole-range push, and aborted split-push experiment are recorded below.

### Initial attempts and preflight status — 2026-11-04 (superseded below)

- Kernel isolated clone: filter-repo removed the full agreed path at local filtered tip `cf05a49e7a181a9106236816af2f3644146f2590`; the path is absent and the tree outside it matched original `2a3c6f9371d65861d0231a561b295d32840ef9f7`. Later local commits only update agreed reports; current local tree still has zero paths under the removed directory.
- Kernel remote baseline: `envzhu/svm-private-linux:svm-integration-7.4` is restored to original `2a3c6f9371d65861d0231a561b295d32840ef9f7` (verified by `ls-remote`). The preceding single push failed at GitHub's 2.00 GiB pack limit after enumerating 11,967,781 objects.
- Recheck from the continuation session: `git ls-remote svm-share refs/heads/svm-integration-7.4` could not authenticate (`No user exists for uid 1010`) and returned no ref data. This does not contradict the earlier successful verification, but the remote SHA has not been revalidated in this session; do not treat the latest failed check as evidence of current remote state.
- Why the attempted rewrite was too broad: destination branch `fumiagent/svm/2026-10-v7.3` is at `cc652baa0323b8b84401945d2b4411cea4a74c3a`; its merge base with the original target is Linux 7.3-rc6 `a90ee4305c4a5df72c11b31dacfdc76e00fcf78a`. The filtered graph maps that commit to `40434c2533f3c96645895eda90a7a942feddefaf`, and its second parent changed from `7704c4c5bb127673b4f0ead839919db573559e38` to `151e6c42e2127383282554ecb628fcf3dfa35707`. The filtered branch consequently shares only `a101ad945113be3d7f283a181810d76897f0a0d6` with the original. A verified mechanism is old Git tree-mode normalization in the `git fast-export` pipeline: original commit `5dfa9c1b4f5d399a2800d8486ca188988900db87` stores `include/asm-mips/vr41xx/pci.h` as raw mode `100664`, while its mapped commit `a104eb110133c70ecf503dcd751f6e89fe86d0d7` stores it as `100644`; `git fast-export` emits `100644` for the original. This unrelated 2005-era tree change rehashes descendants and the altered second-parent chain reaches Linux 7.3-rc6, which explains why the pack enumerated 11,967,781 objects. The precise count of commits affected by mode normalization is not measured.
- A split-push experiment moved only the target branch through `a101ad9`, then six first-parent boundaries (`8f3ab941`, `620c2329`, `a05484ae`, `511e022b`, `01e0d3c5`, `36c7daae`). Those temporary updates completed, then the branch was returned to the original `2a3c6f9` under a lease and verified. No other refs were changed. Stop further push attempts until the history rewrite can preserve the 7.3-rc6 ancestry or a narrower correct boundary is proven.
- SWMMU planned merge provenance: `swmmu-nommu-exp` `b3abfa58` → `feature-swmmu-nommu` `2555127d`, 9 commits and 3 files. The earlier `4ad423aa` → `2555127d` range remains generation context only.
- Obsidian: no history rewrite was performed because the full source history could not be enumerated; the missing commit makes the historical path list insufficient for a safe rewrite.

### Final kernel cleanup publication — 2026-11-04

- The verified bounded rewrite started at the first Codex-Logs addition `ad457508f3060cd0947d1eff312ff5ae80932032`; exactly 221 ancestry-path commits were rewritten. Its parent `fc00f30a873fddd57ba038eb873c570ea43f43d3` and Linux 7.3-rc6 `a90ee4305c4a5df72c11b31dacfdc76e00fcf78a` kept their original object IDs.
- The published kernel report commit was `664665d15772ecf2052e66e8eab4f070f312f371`. A full-history path query and tip-tree listing both returned zero entries under `collaboration-notes/svm-integration-7.4/Codex-Logs`; the bounded rewrite's tree diff outside that directory was empty before report-only updates.
- Remote `codex/svm-share-docs` at `396dc09ac3e237fa5931fa3f7e5400e607f718a1` was confirmed as an ancestor of the old `svm-integration-7.4` tip `2a3c6f9371d65861d0231a561b295d32840ef9f7`, with no branch-only commits. The branch was deleted; its current report content remains under `collaboration-notes/svm-integration-7.4/`.
- Final remote verification before this follow-up found `svm-integration-7.4` at `2868a838e1ca9be19b1a94c52b6d27ca71b580cc` and no `codex/svm-share-docs` ref. The follow-up report commit will advance that branch normally.
- Verification scope was Git object/ref/history inspection and `git diff --check`; no kernel source was changed and no build or runtime test was run in this documentation stage.
- Obsidian `main` remains unchanged. Historical enumeration still lacks commit `c5934a972ca4d43ec05c9ea05ccaf0c82dd50e7e`, so the agreed dated-path scope cannot yet be proven complete.

## Published kernel source checkpoints

These are the historical source publications carried over from the former
`SOURCE-PUBLICATION.md`. Focused passes apply only to their recorded inputs;
none closes a full R gate.

| Kernel commit | Tree | Recorded focused result | Decision / remaining boundary |
| --- | --- | --- | --- |
| `731866075de58558579a08359140c2e7748857eb` | `4b9faf967b5d3dbbcabd96602236058798b1c93f` | ARM 4, UML 1; unchanged ARM repeat | Published; dependencies and full CI remained open |
| `f899ce4854689a31c105d61ba7369e7327bedb22` | `20fb73bbd8b7fb8cf6993a7d2e217919b95387b3` | 7 UML COW cases; isolated ARM/native compilation | Published; combined dependency validation pending |
| `df46c4680a6eda5a7f36a081dcf3133df1c4c592` | `4e18e77aa6579d89b7c0a9f5d3cd0dd030f5bef8` | 4 targeted ARM cases; unchanged-image incremental confirmation | Published; full CI/history work pending |
| `43e336fefe418b54fcd62f4183bffa6cb74f0600` | `747e414e6ad2e2fb7ad0650803160e8175f8b73c` | 24 focused ARM cases; ARM/UML object checks | Published; no libc/GCC publication |
| `05a64693d17645039d2428a23af3b2308cb368eb` | `c9a5bc486751eeeb90e4a959c2c002d9b761aeaf` | 43 focused ARM cases; SVM-off NOMMU/MMU signal/process objects | Published; no full CI |
| `1b8908ab3114e1b2f5a97bf90498cd728784348e` | `ebc070cf16946ff62ac2e8cb8203ee22c519b24a` | Focused UML NOMMU/MMU checks; both runtime modes | Published; R03/R04 remained open |
| `33a253d4e9226568e7afeafc6016431cf98590e8` | `201099d438c2011e6ee0362760329015d84c0893` | ARM 30 | Published; ARM fork/readiness and full integration remained open |
| `19334d3117ae5b819895cf0882d4a5720ab844f2` | `3d16fbc218053fadfb60e3ca0d9ffc0c1f7b6596` | ARM 52 | Published; signal/stack/module identity remained open; ARM fork disabled |
| `2bc552162073d4f28312a54ccd47aa70484711fe` | `4f599af1f330efadf96a23e1d93091555e39cf09` | 5 distinct shared-COW split cases | Published; broader R02/R03 work remained open |
| `efd45aed3a3dd5fd87e6328e917c7909c92019be` | `c84be39666b453aa7bc8c118c4f3c62b64c59689` | Futex/entry slice and real fork/COW WAKE_OP regression | Published; ARM fork remained disabled |
| `15409d52597de677f5cf43102377eabfc5fa96c8` | Not recorded | Targeted-test commit delivery confirmed | Published; test result is not recorded in this checkpoint |

The publication merge at `d532ff4b4efbc44c26b62e9a5bb62cee48b79f54` used tree
`549c150e016a3ad0be566f0f1937b1be081ab5c8` and retained the earlier shared
branch `22612a3074b3dd326688acc94e545281fa2defd3` as an ancestor. Publication
with `[skip ci]` was not a CI pass. Full R01–R07 acceptance, final source
review/DCO and parent pins remained open.

## Published report checkpoints

| Destination | Commit | Scope |
| --- | --- | --- |
| envzhu/svm-private-linux:svm-integration-7.4 | dfd3948a, then 15da2d5a | R04 producer boundary, uClibc publication, donor/scope table |
| thehajime/obsidian:main | 544de040, then 85e03e3d | Mirrored R04 evidence and donor/scope table |
| envzhu/svm-private-linux:svm-integration-7.4 | 829372b9 | Consolidated run/source history, redirected log references, compacted duplicate chronology |
| thehajime/obsidian:main | 4dafd53 | Mirrored history consolidation, reference audit, and progress update |

### Local report-branch reference audit — 2026-11-05

- Read-only `git ls-remote` checks against both configured remotes found no `codex/svm-share-docs` ref; `envzhu/svm-private-linux:svm-integration-7.4` was at `002090da76ca4d82832d23143be9ffa8eb821b18`.
- `/tmp/svm-share-docs` had a clean local `codex/svm-share-docs` branch at `a5bef16ad58471544ea36a82d43b6e55191dd6e8`. It was not the earlier remote ref: it diverged from target `002090da` at `d532ff4b` with 421 local-only commits. The target tree contained `STATUS-DASHBOARD.md`, `FEATURE-ADOPTION-MATRIX.md`, `REMAINING-WORK.md`, and `INTEGRATION-HISTORY.md`, and no `Codex-Logs` path.
- The temporary worktree was detached at target `002090da` and its local branch name was deleted. No remote ref was deleted or changed. No build or runtime test was run. The local object store was not pruned; this checkpoint makes no claim about physical reclamation of unreachable Git objects.

### H03 / M04 rebased uClibc ABI build — 2026-11-05

| Source pins | Checks | Result and boundary |
| --- | --- | --- |
| kernel `03565be54a2ce`; uClibc `f3c4a8cf6` | Full incremental uClibc build with `SVM_KERNEL_ABI_HEADER=include/linux/svm_abi.h`; strict TCB/fork/clone5 checker; one positive and four mutation-negative cases | PASS. The loader avoids bootstrap `memset`, old helper04 flag headers remain buildable, and T11 ops 6/7 are compiled only when provided by UAPI. This closes the H03 source-build/ABI sub-gate only; matched Buildroot/rootfs runtime is not claimed. |

### H03 / M04 fixed-source Buildroot package gate — 2026-11-05

| Source pins | Checks | Result and boundary |
| --- | --- | --- |
| kernel `0870544bc932`; Buildroot `4ff33150f07a`; GCC `8eeecb776dae`; binutils `40b870df56af`; uClibc `f3c4a8cf62c4` | Rebuild/install `host-gcc-final`; rebuild GCC 13.3 plugin; relink/install uClibc; strict fork ABI and 19-object omit-anchor gate; rebuild eight `shuplit-stack-tests` | PASS. Plugin SHA-256 `b07f2402e5df8f503ea1547d85fca3f5d15b43d26a7c556e1abf178150acca28`; final libgcc.a `80686d14d4bb394221ae655bfef00f17cb30e5b3043b66be696b497ae1901828`; libc `ac66b68409eed0b6cd26f08c789222c20c4d8fe7ed7eb2f2c64d15e6c156a434`; loader `79660f8a5187c459b3e447e9921a4956e35d202412e587f71abe5afe478bcd02`. Staging/target hashes match; all package stamps complete. Existing split/non-split link and plugin classification warnings remain. No QEMU runtime pass is claimed. |

### H03 / M04 matched Buildroot runtime attempt — 2026-11-05

| Source/artifact pins | Checks | Result and boundary |
| --- | --- | --- |
| same fixed package tuple; rootfs SHA-256 `2740379936a1327e6cb1b782bdfddc3711516e94d90445be389fdfb87ba8a552`; xipImage `0a08f34125959c30362863fcb150af2a3806ac9580b2c7aabb911eb9cfef27ef`; DTB `11c467f4d997eceb27273caf081342832771d361177309894c51bbf9c0571a97`; serial `1e507ba9d5b5d455b951df0ed09ca4e4bef495f8f2a4d5bf29d7f4e815c95612` | QEMU 8.2.2 MPS3 AN547 boot; 13 kernel KUnit suites; sequential execution of eight installed `shuplit-stack-tests`; 180-second limit | RED. Kernel KUnit suites 1–13 pass. Primary fixture reports `split-stack segments: 0` and exits 1; fixtures 1 and 2 exit 0; fixture 3 exits 134; no later result or aggregate PASS is emitted before timeout. The first archive lacked console devices; the retained result uses fakeroot-created console/null nodes. Buildroot's normal `rootfs-cpio` target separately fails because the retained BusyBox source tree has no `oldconfig` rule, so a reproducible standard rootfs remains open. |

### H03 / M04 standard Buildroot rootfs and primary runtime — 2026-11-05

| Source/artifact pins | Checks | Result and boundary |
| --- | --- | --- |
| fixed package tuple above; package `a75e0fc0bb5ea7b46cc246b54a0f47578890a7e3`; rootfs `da2dfd0154cb97b5f86ada3a639677b311687f8c2327c26a9ade97104276ac85`; xipImage `755911088de3a7e75ef5371d4de5e521c3feaf01407decd4fead0c1830617fa3`; DTB `11c467f4d997eceb27273caf081342832771d361177309894c51bbf9c0571a97`; primary binary `3b57488a2277327101a342b830815a4c031836b5a4663da1f1a3b46e45c3a650`; serial `3d572f7faa7a0a9c2387a819d6c1184694f3210f46bdcb9cde4eb8f4ecbf364a` | Reconstruct BusyBox 1.37.0 through Buildroot, run standard `rootfs-cpio`, two fakeroot FDPIC/census validations, rebuild integrated kernel with that archive, boot QEMU MPS3 AN547, run 13 KUnit suites and installed primary fixture | PASS for the H03 package/runtime sub-gate. FDPIC validation scans 375 ELFs with zero rejection; census selftest is GREEN. KUnit suites 1–13 pass with no `not ok`; no kernel panic is present. The primary fixture measures the active recursive frame before unwind and reports 13 segments / 29624 bytes, `split-stack test OK`, RC 0 and `H03_STANDARD_ROOTFS_PASS`. The earlier zero-segment result measured after correct segment release and is superseded. The seven additional imported fixtures all build/install, but no old all-eight runtime acceptance was found, so their stress execution is not an initial gate. Narrow donor helper04 remains; dual-range helper04 is T08. |

### M05 / R05 private aports source-pin recovery — 2026-11-05

| Source pins | Checks | Result and boundary |
| --- | --- | --- |
| private aports local/remote `main` `3392df3489eb5a48ad9ff40e7862c4306a46c721`; private recipe ancestor `50d18161d7f9578492f2d9b35b7a6c8acba71265`; older snapshot `192b613d` | Clean worktree; local `main` equals `origin/main`; `git ls-remote` confirms the same remote SHA; `git fsck --no-dangling --no-progress`; ancestry shows current `main` is 22 commits ahead of the older snapshot | PASS for source-pin recovery only. Existing CI and Release records use older Linux source pins and are not counted as evidence for integrated kernel `0870544bc932`. No package build or runtime test was run at this checkpoint; current-source UML aports/musl remains open. |

### UML progress-scope correction — 2026-11-05

The old UML checkpoint combined minimum rollback with concurrency and broad
failure testing. The agreed initial scope requires the former, which H01 proves
through full `dup_mmap()` later-VMA unwind and page-table range rollback. The
latter is T01–T03 follow-up work. The current UML count is therefore corrected
from 6/10 to 7/10; historical 60% entries retain their original timestamped
meaning.

### M05 source-matched private APK and UML runtime — 2026-11-05

| Source/artifact pins | Checks | Result and boundary |
| --- | --- | --- |
| Linux `256e1ee5481ee`; aports recipe `50d18161d7f9578492f2d9b35b7a6c8acba71265`; aports current `main` `3392df3489eb`; UML kernel `3015650362ea`; config `8d029d0cfd0d`; payload `89922da8795e`; system root tar `a087dc35abc3`; BusyBox `9cab91f3d063`; loader `1d81f4c64e87` | Six musl and twelve BusyBox APK build/sign/verify/install; payload pack/unpack of 1,430 files; current-source KUnit; installed static/dynamic userspace across O0/O2/Os/Oz; inherited UML and process/fork fixtures; installed BusyBox rootfs | Initial KUnit run: RED, 6 failures caused by missing `svm.region_cow=on` after private COW became opt-in. Commit `256e1ee5481ee` keeps the production default off and selects it in SVM CI boots. Corrected KUnit: 1,063 pass, 63 skip, 0 fail; required suites 11/11, 4/4, 17/17 and 6/6. Installed userspace: 256 pass, one documented signal skip, 0 fail. Rootfs: 6/6. M05 complete for initial scope; no M06 full regression or M07 publication is claimed. Host ccache remained below 1 GB of its 10 GB limit. |

### M06 installed SAS seccomp/zpoline sub-gate — 2026-11-05

| Source/artifact pins | Checks | Result and boundary |
| --- | --- | --- |
| Linux source `256e1ee5481ee`; UML kernel `3015650362ea`; installed M05 rootfs; result `c9116817a1aa`; seccomp log `ef7d13e29ee5`; zpoline log `0f532ad3dc96` | In each mode: installed system, native syscall-rewrite probe and low-memory static SVM probe; mode-specific trampoline check; completion and shutdown | PASS. Seccomp: system 6/6, native 3/3, SVM 7/7, no trampoline. Zpoline v1: system 6/6, native 3/3, SVM 7/7, trampoline present. The initial sandbox attempt failed before boot because Docker access was denied and is not a product failure. This bounded gate does not supersede the unchanged 47-case v1 core result of 45/47 from red-zone overwrite. That constraint remains accepted for v1; v2 is T09. Other M06 gates remain open. |

### M06 svm-sas matrix boot-policy correction — 2026-11-05

| Source/result | Checks | Result and boundary |
| --- | --- | --- |
| Matrix driver on Linux `f8b2be78ebbd3`; focused summary `d20e72aaa1e4` | Initial first two all-configs entries; focused 1/24 shard for `drivers/base/test/.kunitconfig` | Initial entries each had the same five COW plus one SHARE fallback failure seen when private COW is not selected. The matrix driver now passes `svm.region_cow=on` only for `svm-sas`. Focused result changed from 72/78 with six failures to 78/78 PASS. The interrupted third entry and initial RED are diagnostic only. Full 24-config rerun remains required. |

### M06 svm-sas all-configs profile — 2026-11-05

| Source/result | Checks | Result and boundary |
| --- | --- | --- |
| Linux `98f7db5c361af8b28ac7b4a5a55fee11cfce8537`; summary `e7dabfd096ea85844238fe2a9e3d65758ef00515342d441527c09a8157ed0b28`; inventory `603d103422a2600c37caed407210d58ae785c9d98a7f4fd7361f5e4e3e5bcd55` | All 24 selected `.kunitconfig` files under the `svm-sas` profile; 22 legacy-excluded paths recorded in inventory; shared ccache enabled | PASS: 24/24 configurations; 2,419 tests, 2,377 pass, 42 skip, zero fail/crash/error. This closes one of six all-configs profiles, not M06 as a whole. |

### M06 nommu-sas all-configs profile — 2026-11-05

| Source/result | Checks | Result and boundary |
| --- | --- | --- |
| Linux `7b8eb397dd7846cf718bf3c6ee923b96b41690b3`; summary `bb8dea9b2073e0175ab411cb30269272c8aa386a0fd190ccc2cd62eec4947fc3`; inventory `7989079daf94403da68d3f0e6083950e77af75f48a747168e9db3c9b02550ad0` | All 24 selected `.kunitconfig` files under the SVM-disabled `nommu-sas` profile; 22 excluded paths recorded; shared ccache enabled | PASS: 24/24 configurations; 787 tests, 745 pass, 42 skip, zero fail/crash/error. Two of six profiles are complete; four remain. |

### M06 nommu-runner all-configs profile — 2026-11-05

| Source/result | Checks | Result and boundary |
| --- | --- | --- |
| Linux `cc673ecaec68515847c14447d7e898e32ab10992`; summary `712fa61a0671a78846121fc46d081aa6954147986b82ebaa2e94e0e47be096af`; inventory `19f36abfbff6d266311471ca567c0cd871822f820b0adc86039844df39ba6013` | All 24 selected `.kunitconfig` files under the SVM-disabled ordinary NOMMU runner profile; 22 excluded paths recorded; shared ccache enabled | PASS: 24/24 configurations; 787 tests, 745 pass, 42 skip, zero fail/crash/error. Three of six profiles are complete; three remain. |

### M06 nommu-runner-tt all-configs profile — 2026-11-05

| Source/result | Checks | Result and boundary |
| --- | --- | --- |
| Linux `52a9334188ebe68e7e73bae7bb1b3883ffb49dfd`; summary `d709ab404ddbbf1b1f79db5fb632702db5816e031312f2f338a9ab1a0323beb9`; inventory `68185e7532d6cdcf1154a3674a985ff23375f642261b5c34661fbd35ec90b36f` | All 24 selected `.kunitconfig` files under the SVM-disabled NOMMU runner time-travel profile; time-travel support and 100,000 userspace-iteration limit recorded; 22 excluded paths; shared ccache | PASS: 24/24 configurations; 787 tests, 745 pass, 42 skip, zero fail/crash/error. Four of six profiles are complete; two remain. |

### M06 MMU all-configs profile — 2026-11-05

| Source/result | Checks | Result and boundary |
| --- | --- | --- |
| Linux `287d9b7980be1d550605c7035beee7207b74bd08`; summary `3615675da11506d5aa68784d7e8123bb3465f63d0e5139a70425ad3dc9ca9909`; inventory `faaa8088b01a4e97ee65100a31541b17de2a840a9aee24731cc1355d70b135ab` | All 24 selected `.kunitconfig` files under the ordinary MMU control; 22 excluded paths recorded; shared ccache enabled | PASS: 24/24 configurations; 787 tests, 745 pass, 42 skip, zero fail/crash/error. Five of six profiles are complete; MMU time-travel remains. |

### M06 MMU time-travel and complete all-configs matrix — 2026-11-06

| Source/result | Checks | Result and boundary |
| --- | --- | --- |
| Linux `467f38a77a1705c79f6d2a7cd178cc358364c101`; MMU-TT summary `21b01d1737d0a5be7304105af416bf1c6ae71155e549efc45307156733ee5ff6`; inventory `70af47d388a1863b9f1bf9aa1a97187caa0215698ba1afc457185e7a7b9fc050` | Final 24 MMU time-travel configurations plus independent aggregation of all six profiles; time-travel support and 100,000 iteration limit; source-diff check from `98f7db5c361af` through `467f38a77a170` excluding reports | MMU-TT PASS: 24/24, 745 pass, 42 skip, zero fail/crash/error. Whole matrix PASS: 144/144 configurations, 6,354 tests, 6,102 pass, 252 skip, zero fail/crash/error. Non-report source diff across the six recorded commits is empty. This closes the matrix boundary, not the remaining LTP/application portion of M06. |

### M06 donor-pinned legacy focused LTP — 2026-11-06

| Source/artifact pins | Checks | Result and boundary |
| --- | --- | --- |
| Linux runtime image SHA-256 `3015650362ead28ff9e293e6b801044ef16f5bb990563936af2648c3ed98e87c`; LTP `1bb350a1cd55501173e33f1836a674494f2cb48b`; private input `10f58bcd5e13b2c9848fa0119222b4c987a11470`; source archive `6e0ee1a622d514f0e10757098cf5b540830d76d895d314c899a0a874553078f0`; payload manifest `313bed8f8deb05415c295352f304d1b7b4873184f5b3e49f02675e5dc7cc89c5`; result `caa7ebed29868b7e46d795764153a44a7c653fd10a607f55442fe330aa67c326` | Fresh three-program payload built against the matched M05 musl/plugin/sysroot; `getpid01`, `getppid01`, `getuid01`; exact inventory/order, per-case exit and LTP summary; panic/segfault absence and normal powerdown | PASS: 3/3 cases; 102 passed assertions; zero failed, broken, skipped or warnings; all exits zero and normal shutdown. An older payload was rejected by its compatibility hash before execution and was not used. This closes the donor legacy-focused sub-gate; donor application gates remain open and expanded full LTP is classified below as T13. |

### M06 donor netperf and full-LTP scope classification — 2026-11-06

| Source/artifact pins | Checks | Result and boundary |
| --- | --- | --- |
| Linux image `3015650362ead28ff9e293e6b801044ef16f5bb990563936af2648c3ed98e87c`; netperf `afc51ff9764741da4ed6702651fba9d9c23f8557`; summary `1eb69123b394b614e0dec58b78e71a8aea35ba0a4f281d2080b9dde57960f8eb`; binaries `b457f5e577e80cc580f21ef1eeff754a380ad48d90a3f9ca86756d8ef0094f72` / `5e4a83365c421152f062ade391024848e9dba644d50cac5f8f89cfc1cc69934e` | Fresh matched-plugin build; TCP_STREAM/TCP_MAERTS at seven sizes plus TCP_RR in seccomp and zpoline; marker uniqueness, positive metrics, trampoline mode, normal shutdown | PASS: 15/15 per mode, 30/30 total, normal shutdown in both modes. Existing static-initializer pointer warnings remain recorded. Throughput is evidence only; performance acceptance remains T10. Full LTP was added on 2026-10-30 and its contemporaneous record says it is not a complete restoration of old full-suite CI, so it is classified as T13 outside initial acceptance. |

### M06 donor iperf3 loopback — 2026-11-06

| Source/artifact pins | Checks | Result and boundary |
| --- | --- | --- |
| Linux image `3015650362ead28ff9e293e6b801044ef16f5bb990563936af2648c3ed98e87c`; iperf3 3.21 archive `656e4405ebd620121de7ceca3eaf43a88f79ea1b857d041a6a0b1314801acdd8`; binary `620ddac84024b38b37a05d34c08000384e45ce79c75e4b3a5de9c25bb2bdc9e7`; summary `e65c1882a285fd044aedf746cf97e7868a712bff228c540f63d8a3f03046a25d` | Fixed-archive matched-plugin build; forward and reverse loopback in seccomp and zpoline; unique markers, positive finite metrics, trampoline mode and normal shutdown | PASS: 2/2 directions per mode, 4/4 total, normal shutdown in both modes. Build warnings remain recorded. Throughput is evidence only and is not an initial performance threshold (T10). |

### M06 donor legacy lmbench — 2026-11-06

| Source/artifact pins | Checks | Result and boundary |
| --- | --- | --- |
| Linux image `3015650362ead28ff9e293e6b801044ef16f5bb990563936af2648c3ed98e87c`; lmbench `2c954d38449228393ddfef163a2b07505f6f167f`; summary `a40d49d90d7c0cf8412b620b4cbd88572de9f9a224adeb953b26916f868d28e6` | Fresh matched-plugin build; legacy vfork, select, syscall, read/write/stat/open-close, pipe and memory cases in seccomp and zpoline; exact ordered case inventory, trampoline mode and normal shutdown | PASS: 13/13 per mode, 26/26 total, no failed cases and normal shutdown in both modes. Measurements are retained as evidence only; performance acceptance remains T10. |

### M06 donor nginx/OpenSSL matrix — 2026-11-06

| Source/artifact pins | Checks | Result and boundary |
| --- | --- | --- |
| Linux image `3015650362ead28ff9e293e6b801044ef16f5bb990563936af2648c3ed98e87c`; nginx 1.30.4 and OpenSSL 3.5.9 archives verified against pinned SHA-512; nginx `d759f3f4d359df7fe77158f77a4dceefb5730b868f5603bb1b991b6cbe78d377`; OpenSSL `8d0a926d3981e4073fa6083f270119c7048d74a8806c25919af1063c59cccd93`; summary `90762b6828521b758b24804fd0e88fc55494f01835d9f0e56b8940051360afc7` | Fresh matched-plugin build; HTTP and certificate-verified HTTPS; master/worker process count; 40-request load; workers 1/4/8/16 by connections 1/4/8/16 in seccomp and zpoline; normal shutdown | PASS: HTTP/HTTPS and 40/40 load per mode; 16/16 matrix cells per mode, 32/32 total; normal shutdown in both modes. This closes the classified donor application sub-gates. M06 remains active until final source coverage is audited; performance improvement remains T10. |

### M06 final source-coverage audit — 2026-11-06

| Source boundary | Checks | Result and decision |
| --- | --- | --- |
| ARM H03 runtime source `0870544bc932fdfda84d5758195a320ed027ba24`; M05 runtime source `256e1ee5481ee2233eeba0aab5c47cd062a6a297`; matrix-driver source `98f7db5c361af8b28ac7b4a5a55fee11cfce8537`; audit tip `d59cae1d784e46050f9a011e4c64469708dcc565` | Name-status diff from H03 to tip under `arch/`, `kernel/`, `mm/`, `fs/`, `include/` and `scripts/gcc-plugins/`; non-report diff from M05 to tip; map each later driver change to M05/M06 execution | Empty ARM/kernel/UAPI/plugin implementation diff. H03 therefore tests the final ARM implementation. From M05 to tip, the only non-report change is `svm_matrix_ci.py`, covered by 144/144 configurations; the M05 userspace/rootfs driver changes are covered by its matched package/runtime gate. Together with the focused LTP and application passes above, M06 is complete for initial scope. UML and ARM MPU become 9/10; M07/R07 publication and pins remain. |

### M07 final diff and source-pin review — 2026-11-06

| Review boundary | Checks | Result and disposition |
| --- | --- | --- |
| Sequential base `6129b096c691e45059cbb5ad6d14b5ed5498401a` through M06 close `3b92e350ac68`; last non-report commit `98f7db5c361af` / tree `e02ed5dca5106c9443346d0642c6eef43856032c` | Six non-report commits; 12 files, 228 insertions, 28 deletions; `git diff --check`; conflict-marker scan; checkpatch per commit; tested dependency SHA and remote-ref audit | Source whitespace and conflict-marker checks PASS. Checkpatch reports missing developer `Signed-off-by` on all six commits; five lack commit descriptions and `7813cc23` has an overlong description line. Exact tested Buildroot/GCC/uClibc integration refs and aports/Linux delivery refs are reachable; binutils remains on its tested existing branch. On 2026-11-06 the developer accepted the findings as known private-integration limitations and selected no history rewrite. The assistant did not create DCO certification. M07 review is complete. H06/M13 was the next stage at this checkpoint and is completed in the entry below. |

### H06/M13 parent preflight — 2026-11-06

| Parent target | Checks | Result and boundary |
| --- | --- | --- |
| `envzhu/svm-private-svm-nommulinux:svm-integration-7.4` at `a75e0fc0bb5ea7b46cc246b54a0f47578890a7e3` | Read-only branch, merge-base, `.gitmodules` and gitlink inventory; project `AGENTS.md` | Target branch descends from donor `ef3db207`. Existing pins are Linux `cc652baa`, Buildroot `d2e171b1`, GCC `98d987eb`, binutils `40b870df` and uClibc `2dacda89`; `aports` is absent. No parent file/ref was changed. M07 disposition is now resolved without history rewrite, so H06/M13 may proceed. |

### H06/M13 parent publication — 2026-11-06

| Parent target | Checks | Result and boundary |
| --- | --- | --- |
| `envzhu/svm-private-svm-nommulinux:svm-integration-7.4` commit `5c9cb09de16c61cce9888b0d69a340bd367dc713` | Correct private submodule URLs; add `aports`; pin Linux `03956d04980d`, aports `50d18161d7f9`, Buildroot `4ff33150f07a`, GCC `8eeecb776dae`, binutils `40b870df56af`, and uClibc-ng `f3c4a8cf62c4`; clone parent without hardlinks; set its real GitHub origin; initialize the six modules from their published URLs; compare gitlinks, checked-out HEADs and clean state | PASS. All six remote URLs resolve, including the non-tip tested aports commit. Every checked-out HEAD matches its parent gitlink and the fresh parent plus all six modules are clean. Parent push is an ordinary fast-forward from `a75e0fc0`; no force push or `linux-private` push occurred. This closes H06/M13, UML and ARM checkpoint 10, and the agreed R01–R07 private initial integration. T01–T13 remain follow-up work. |

### T14 SVM donor refresh and Linus v7.4-rc1 rebase — 2026-11-06

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Old remote tip `c75046160c1bf`; old Linus base `c339f4010dea`; new signed base `v7.4-rc1@6628e7d4c6b2`; fixed donor `fumiagent/svm/2026-11@ac798295f439`; audited source `39480bf619f8` | Full `--rebase-merges` replay; verify new base as exact merge-base; range-diff and implementation-tree audit; inspect the donor's one additional sigframe-ledger commit | PASS. The complete integration history is based on v7.4-rc1. The donor patch was not copied because the integrated sigframe implementation already supplies sticky overflow, fork refusal and exec/exit reset while retaining stricter exact-return removal and avoiding SP-based pruning. Six range-diff changes omit erroneous historical `MAINTAINERS` additions; the recreated netperf implementation tree matches the old tip. No integrated implementation loss was found. |
| UML build `/tmp/svm-t14-uml-build`; kernel SHA-256 `efc0e030502313e8f1a6d3f3ec74b4b05c594cf24c8df0a2fea5e5ea434af75e`; config SHA-256 `b397d9efe99aaad394054f80dab9ece72b26ca5a7cc351fea2e1ac2fdcf8b327`; runtime log SHA-256 `b20d9e71a5afcbd11692835d8a2feffc31395b71c7d53fe77fcaa681a8335` | Full UML build; boot with production `svm.region_cow=on`; KUnit parse and normal halt | PASS: 9 suites / 90 cases, zero fail/skip, normal halt. The preliminary boot without the production COW option produced the expected six disabled-path failures and is not acceptance evidence. |
| ARM build `/tmp/svm-t14-arm-build`; `xipImage` SHA-256 `4f20fda32601b934f8ab85e35034b94c0360b643b34ad03c8410e7e31bd06424`; config SHA-256 `ea90193daff153164572f2dd779d5b128b7d6b17fd06a5090065ead395f6c701`; runtime log SHA-256 `8bc64ee786d382fc3f6f895cb62ca54c8cb7a3b1eafe756c0c0b93865caa2aca` | ARM `xipImage` build with shared `/home/tazaki/.ccache/svm`; QEMU AN547 KUnit and existing H03 standard rootfs runtime | PASS: 13 suites / 158 cases, zero fail/skip; sigframe 8/8; rootfs reports 13 split-stack segments / 29624 bytes and `H03_STANDARD_ROOTFS_PASS`, followed by normal halt. QEMU's outer timeout after halt is expected. Full Actions CI and performance measurement were not run or counted as pass. |

T14 is complete at this evidence boundary.

### T15 SWMMU donor refresh — 2026-11-06

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Selected `audit-linux/swmmu-nommu-exp@b3abfa58b430`; former donor `2555127db3f8` | Resolve both refs and merge-base; enumerate `b3abfa58..2555127d`; inspect every commit and changed file | PASS: `b3abfa58` is the exact merge-base and selected branch tip. The former donor adds exactly 9 commits / 3 files / 123 insertions / 5 deletions: eight commits document old SWMMU instrumentation, Docker networking and temporary APK distribution; one changes NOMMU backing release for performance. None is part of the selected donor. |
| Fixed-donor and integrated `free_page_series()`; SHA-256 `2c2d61aad78c4e0d11932b4b87922d80be549c6649f576bb4388ec0759d20fa6` for each extracted function | Byte comparison; confirm `5f2c53479b049` is not an ancestor; inspect v7.4 `__free_contig_range()` contract | PASS: current source retains the fixed donor's per-page `put_page()` semantics and does not silently carry the excluded performance change. Performance improvement remains T10. |
| T14 tested implementation `39480bf619f8` through T15 pre-report source `46b1133f7860`; T14 UML kernel/log evidence recorded above | Diff `arch`, `mm`, `include`, `kernel`, `fs`, `scripts` and `tools`; reuse only exact-source applicable runtime evidence | PASS: implementation diff is empty. T14's rebuilt UML run remains exact-source evidence: 9 suites / 90 cases, zero fail/skip, including table, COW, rollback, share and allocator coverage. Tests were not rerun because T15 changes provenance/reporting only. The fixed donor's broader allocation-failure injection remains T03 and is not claimed. |

T15 is complete without a kernel implementation change. T16 scoped CI migration
is the next active stage. Historical records that cite `2555127d` as the old
test/CI source remain unchanged and are not current donor pins.

### T16 scoped CI migration checkpoint — 2026-11-06

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Source `ci/uml-nommu@3591790bf7dd`; current `.github/workflows/{svm-full,svm-uml,svm-controls}.yml` and `svm_ci_report.py`; implementation commit `c469118b86d76` | Inspect the source commit and compare its two workflow files with the evolved integration workflows; enumerate branch guards, source-review bases and artifact/storage operations | This checkpoint verified only the branch guards, six KUnit profiles, retained UML/Alpine lane and ARM control. Its earlier statement that the current workflows extended the old manual matrix was too broad: it did not inventory the old support scripts, report assets or all workload rows. The post-closeout audit above supersedes that parity claim and assigns the missing scope to T24. T16 itself changed no artifact upload/download, retention or Actions storage setting. |
| Workflow SHA-256: full `7860c775f17d3bb0590b93c6d421dffd521593abcc676c3fddcd2edbd03af5d6`; UML `5e1e466f654640f7411007f23527d7d8ebc1a913185d05e8a7adadead743354e`; controls `6ea447791ba4d5f9307eb234bb71a2f320cd5faadd589e5ab2b28e9219933a5a`; reporter `c39efa4a64130f5bcf0733dbd8d16594f42ed6e37d6ad0370df82c923884adf0` | `git diff --check`; YAML parse; reporter unit tests; verify v7.4-rc1 and rebased start are ancestors | PASS locally: all three workflows parse, 29/29 reporter tests pass, and both comparison points are ancestors. |
| Remote `envzhu/svm-private-linux:svm-integration-7.4@c469118b86d76`; default branch `fumiagent/svm/2026-10` | Push implementation; dispatch `svm-full.yml` with `checkpatch_only=true`; inspect registered workflow list and default-branch contents | Implementation push PASS. Live dispatch NOT RUN: GitHub returns HTTP 404 because the default branch has no `svm-full.yml`; the repository's registered workflow list is empty. Registering or changing the default branch is outside the authorized same-branch push scope. This is not a CI pass, and T13 has not started. |

T16 remains open only for live dispatch validation. The current safe checkpoint
does not modify the default branch or Actions storage/artifact policy.

### T17/T18 follow-up classification — 2026-11-06

| Items | Decision and boundary |
| --- | --- |
| T17 `feature-swmmu-nommu` TODO inventory; T18 upstream NOMMU kselftest CI adoption | Added as follow-up work outside the current T14→T15→T16→T13 cycle. T17 follows T15 so the old feature branch can be compared with the refreshed SWMMU donor; T18 follows T16 so upstream gates can be mapped onto the migrated private CI. Neither item changes current-cycle acceptance or authorizes Actions storage/artifact policy changes. |

The agreed private initial integration is complete: UML 100%, ARM MPU 100%,
and R01–R07 acceptance 7/7. T01–T18 and the separately constrained Obsidian
history cleanup remain recorded follow-up work. Dashboard and adoption matrix
show current status; this file contains history only.

### T24 report summary/detail parity — 2026-11-07

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| `svm_ci_report.py` issue body and reporter tests | Compare `ci/uml-nommu@3591790bf7dd` report organization with the current integration reporter; keep the primary gate result visible; group getpid, process, LTP, netperf, iperf3, lmbench and nginx detail tables; run the complete reporter unit suite | PASS: the long runtime/profile and workload section is collapsed behind one summary, while LTP status colors and immutable HTML/PNG links remain intact. Reporter tests pass 33/33 and `git diff --check` passes. No workload, gate or acceptance condition changed; fresh Pages publication and the remaining T24 profile rows stay open. |

### T24 native getpid report row — 2026-11-07

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Tested-tree `tools/testing/selftests/um/uml_getpid_test.c`; local evidence `/nvme/svm/work/codex/ci-parity-evidence/t24-native-getpid`; binary SHA-256 `b7d75904538ae358bb8c2ae2dbd4ba9241166b06044c33289a09fd252ef9a282` | Compile the same portable raw-syscall TAP used by the old native C4 lane; require exact TAP plan, pass line, totals, 10,000 iterations, monotonic elapsed/average consistency and exact source SHA; add native as the ninth runtime-control row | PASS locally: 1/1 TAP, zero fail/error/skip; 10,000 calls, 1,734,486 nsec elapsed, 173 nsec average. Native normalizer tests pass 3/3 and reporter tests pass 34/34. This adds getpid only; native lmbench/network/nginx and a fresh workflow/Pages publication remain open. |

### T24 native lmbench report row — 2026-11-07

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| `thehajime/lmbench-NoMMU@2c954d384492`; tree `091b69cfef7f`; evidence `/nvme/svm/work/codex/ci-parity-evidence/t24-native-lmbench-3`; summary SHA-256 `adcee949efc047b2cf654572e929dd71f4a91c647a7dc98866eb172bf1c4d123` | Build with the old native C4 flags and tirpc compatibility; run select 10/100/1000, syscall/read/write/stat/open, fork and vfork exit/exec/shell, pipe and memory bandwidth with per-case timeout/status; preserve both process methods in the normalized report; render current gnuplot latency/bandwidth assets | PASS: 16/16, no failed cases. Reporter tests pass 34/34; lmbench parser tests pass 3/3; YAML, checkpatch and diff checks pass. Native-only snapshot produces valid 1200×720 latency and bandwidth PNGs. At this checkpoint the old shell-tool test was absent; the next entry restores its applicable coverage. Native network/nginx and fresh workflow/Pages publication remain open. |

### T24 shell command-driver regression tests — 2026-11-07

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Restored `.github/workflows/test-ci-shell-tools.py`; current `lmbench_run.sh` and `render-benchmark-plots.sh` | Execute all 16 native lmbench statuses with fake deterministic tools; inject a read failure and require nonzero driver exit; replace gnuplot with a recorder and require shell to invoke all four finite plots and propagate renderer failure | PASS: 2/2 tests. The report job now runs this suite. Tests unrelated to the current integration branch (old RISC-V image rewriting and setns instrumentation) were not copied. This closes the shell-tool test gap recorded by the native lmbench checkpoint; workload/profile and fresh-publication gaps remain T24. |

### T24 ordinary UML control lmbench — 2026-11-07

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Initial tested source `9e4975a966bb`, remaining profiles and exact handoff source `9896115712da`; pinned `thehajime/lmbench-NoMMU@2c954d384492`; aports snapshot `1ddf657430c2`; final package evidence `/nvme/svm/work/codex/ci-parity-evidence/t24-control-lmbench-packages-r3`; package summary SHA-256 `66bb8a7611dd`; MMU/NOMMU rootfs SHA-256 `026677e6d4e3` / `963fa3252ca4` | Build pinned ordinary musl PIE lmbench binaries inside the signed MMU/plain-NOMMU rootfs producer using the shared 10 GB ccache; preserve exact source provenance and handoff hashes; build all five control kernels; run all eight report modes; require ordered status inventory, positive finite measurements, prior selftests and normal poweroff | PASS locally. MMU ptrace/seccomp each pass 16/16 including fork and vfork; NOMMU-runner ptrace/seccomp each pass the applicable 13/13 vfork inventory. Exact-source follow-up summaries: MMU-TT `77a72d5e9fd2` passes 16/16; NOMMU-TT `3b7e1ee1f029` passes 13/13; plain NOMMU SAS `40478205b3af` passes 13/13 in seccomp and zpoline. Existing allowed NOMMU selftest skips remain unchanged. TT rows are explicitly non-comparable. The first NOMMU validator attempt rejected a successful log because it reused the SVM-only case order; the validator now follows the common driver order and the rerun passes. No fresh workflow or Pages publication is claimed. |

### T24 previous-report deltas and snapshot baseline — 2026-11-07

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| `svm_ci_report.py`, `publish-chart-assets.sh`, `svm-full.yml`; old C9 source `ci/uml-nommu@3591790bf7dd`; local bare Git publisher fixture | Save structured schema-3 snapshots under immutable `runs/<id>-<attempt>` paths and a monotonic `latest`; load the previous snapshot before rendering; group comparable getpid/lmbench/iperf3/netperf/nginx changes; show gate and LTP transitions; exclude TT virtual-clock values; mark new, missing and unrun samples non-comparable; prevent an older run from replacing the latest baseline | PASS locally: reporter tests 36/36 and shell command-driver/publisher tests 3/3; YAML, shell syntax and diff checks pass. The fixture publishes run 10 then run 9, retains run 10 as `latest`, and preserves run 9 immutably. This restores the applicable C9 report contract for data present in the integration snapshot. Per-case KUnit/kselftest deltas are not claimed because the current snapshot does not yet carry those old detailed inventories. A fresh private workflow/Pages publication remains required. |

### T20 Linux consumer for external LTP release — 2026-11-07

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| `svm_ltp_release_payload.py`; public producer source `de723938a518ea72fb84e2f85b47bfc8508a097c`; x86_64 archive SHA-256 `20285a9997a0397fdcd1fde22b137427833b33cb24b754f1655f14e84d9af5aa`; manifest SHA-256 `41a7e50100d1941ad3229bd44a787cf5d5eade3cef8dea5e457455a12fbf4954`; exact integrated userspace/UAPI; imported payload `/nvme/svm/work/codex/ltp-release-de723/linux-consumer` | Pin repository/tag/source/manifest; validate archive and checksum; compare integrated UAPI and 1,552 syscall labels; safely extract the manifest inventory; verify every installed file/link and all SVM ELF notes/interpreters; retain existing compatibility and runtime inventory gates; wire workflow download without dispatching Actions | PASS locally: external importer 1,617 ELF files and 1,552 labels; release importer tests 4/4, payload tests 12/12, runtime-report tests 10/10, batching tests 4/4 and filesystem-tool tests 6/6. Workflow YAML parses and `git diff --check` passes. Existing exact userspace compatibility passed. The public Release was subsequently published as `svm-ltp-v7.4-rc1-de723938a518`; GitHub archive digests and downloaded public manifest/checksum files match the local values and Linux pins. No workflow was run and no guest runtime result is claimed. T20 remains Current. |

### T24 pinned native network tool build — 2026-11-07

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| `svm_native_network_tools.py`; netperf `afc51ff9764741da4ed6702651fba9d9c23f8557`; iperf 3.21 archive SHA-256 `656e4405ebd620121de7ceca3eaf43a88f79ea1b857d041a6a0b1314801acdd8`; GCC 13.3; cache `/home/tazaki/.ccache/svm/native-network`; evidence `/nvme/svm/work/codex/ci-parity-evidence/t24-native-network-tools/manifest.json` | Build ordinary native netperf/netserver/iperf3 binaries; verify host ELF interpreter, absence of SVM notes, exact versions and input provenance; retain build manifest in benchmark job summary | PASS: netperf 2.7.1 and iperf3 3.21 build and version probes pass. Binary SHA-256: netperf `24b113785af8880c5558aaaf651e5e90b3d5e2b27cead204d949715d183076fc`, netserver `7d2a464886f2f8d81c761c1d070bc06d1720a82019d32786ff951ed675e5737d`, iperf3 `e8d52f3da531792d2fb9bf53e370a98cd89c56c51985dd23232cdb6a7bc06e7c`. The build manifest records compiler and source identities; four existing netperf compiler warnings are retained. The `svm-uml.yml` benchmark job now performs this build after the SVM iperf archive is available. No network workload was run in this step; native TAP runtime and native nginx remain open. |

### T24 native network build provenance in Pages report — 2026-11-07

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| `svm-uml.yml` reusable outputs and benchmark recorder; `svm_ci_report.py`; `svm_ci_report_test.py` | Carry the three ordinary ELF versions/hashes and pinned netperf/iperf source identities into the existing Pages report and immutable result snapshot; label the result build-only; preserve older schema-3 comparison baselines | PASS locally: report snapshot advances to schema 4, retains schema-3 previous snapshots, and does not count tool compilation as network runtime. Reporter tests pass 39/39; both workflow YAML files parse and `git diff --check` passes. No Actions run or Pages publication was performed. Native TAP workload measurements remain unrun. |

### T24 native network runtime over veth — 2026-11-07

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| `svm_native_network_veth_ci.py`; native tool manifest SHA-256 `67be82d44609c63d43ac39dd43699f88a3c9502c254cd8d4cb3ee2a370113b37`; output `/nvme/svm/work/codex/ci-parity-evidence/t24-native-network-veth-ci-10s/summary.json` | Run in isolated client/server network namespaces connected by a veth pair; require ping, all 15 netperf combinations (seven payload sizes for stream and reverse stream plus request/response), both iperf3 directions, observed traffic on each endpoint and complete namespace/process cleanup; wire into UML benchmark job and existing report | PASS locally at the default 10-second duration: netperf 15/15, iperf3 forward/reverse, both endpoint counters increased, normal cleanup true. Native runner tests 4/4; report tests 39/39; Python compile, both workflow YAML parses and `git diff --check` pass. No Actions run or Pages publication was performed. This validates namespace/veth runtime; remaining native nginx and profile/report parity remain open. |

### T20 public LTP Release publication — 2026-11-07

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Public `thehajime/ltp` Release `svm-ltp-v7.4-rc1-de723938a518`; target `de723938a518ea72fb84e2f85b47bfc8508a097c`; local verified x86_64/ARM payloads | Publish both architecture archives, manifests and checksum files; confirm public release state, target commit, asset inventory and digests; download public manifests/checksums and compare them with the Linux consumer pins | PASS: release is published, non-draft and targets the exact source commit. All six assets are uploaded. GitHub archive digests are `20285a9997a0397fdcd1fde22b137427833b33cb24b754f1655f14e84d9af5aa` (x86_64) and `61a8fa6fc29770fa9af9ba5be6b24fb5896b0b387bfb8ffdcbda17c7617231a0` (ARM); downloaded manifest hashes match `41a7e50100d1941ad3229bd44a787cf5d5eade3cef8dea5e457455a12fbf4954` and `1917bc30a7e16d07f41810842fceb730055a2315c136e4c13bca145a7cde166b`. No Actions workflow was dispatched; Linux consumer runtime remains open. |

### T18 ARM NOMMU selftest lane investigation — 2026-11-07

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Kernel source `3aa742a2d082`; v7.4-rc1 selftest sources are byte-identical to upstream `6628e7d4c6b2`; cross-built `nommu_mmap_test` and `nommu_mremap_test` SHA-256 `9b08a3014e16b1e0d1deeaeb6686d0f8824ec4a0dcb3301fcd2777d8cea638b6` / `f6306d1ad45d40295f497f968bd57e5bfcbd7273540076f96515aeafc1a39773`; build `xipImage` SHA-256 `398acdbcc50df38d1d03e7267f929f199eaeb43e47a89c4f228d01a09eed8d7b`; diagnostic QEMU log `/tmp/svm-t18-arm-diagnostic-20261107/serial-current-uclibc.log` | Build current ARM XIP kernel and the two upstream NOMMU binaries; boot with the available R03/R05-era rootfs as a diagnostic; require procfs mount, complete TAP output and clean halt | Kernel and binaries build; QEMU boots and reaches init. **Not a test pass:** the available legacy rootfs fails SVM PA-slot fallback during dynamic `mount`/`cat`, the tests return kselftest skip status because `/proc/meminfo` is unavailable, and no TAP results are emitted. Replacing its uClibc shared objects with the pinned LTP toolchain copies does not fix the mismatch. The guest halts without panic; QEMU remains alive until its outer timeout. This rootfs has no current integrated ARM manifest and is not valid integrated-runtime evidence. T18 remains Current pending a source-matched integrated ARM rootfs/loader lane, followed by getpid and the NOMMU selftests. |

### T18 ARM plugin-instrumented selftest diagnostic — 2026-11-07

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Kernel source `3aa742a2d082`; exact upstream v7.4-rc1 selftest source; LTP compiler plugin SHA-256 `92602133cc7218862800892c67d9dfcab34cb35b336c4cdef843f5741222ee77`; plugin-built binaries SHA-256 `ab1185c3dbcac6e63096f7906f9e3be541417e17820a6870839f641833317a56` / `5217020f36e89e2e6d6f831b01de646de405721362cdcf7613a30d1c5cdd6010`; ARM `xipImage` SHA-256 `398acdbcc50df38d1d03e7267f929f199eaeb43e47a89c4f228d01a09eed8d7b`; temporary rootfs SHA-256 `0950ce307230e0b31d9c0e970da22685afb2a09b6ce408f0a0177e132e2942fd`; serial log `/tmp/svm-t18-arm-plugin-runtime/serial.log` | Rebuild both upstream tests and the procfs/halt helper with the pinned SVM plugin; run on the current ARM kernel; require both TAP plans, no unclassified deviations and normal guest halt | PASS as a bounded diagnostic: procfs mounted; 14 TAP rows completed, 12 pass and exactly two expected SVM extensions differ from plain NOMMU expectations (`MAP_FIXED` succeeds; writable private-file growth via `mremap` succeeds). All other cases pass; no warning, panic or BUG; the guest halts normally. The deviation behavior matches the existing `svm-sas` classification. The rootfs reuses an older R03/R05 base and has no current integrated source manifest, and the run is not wired into Actions. Do not mark T18 complete from this result; produce/use a source-matched ARM rootfs and add the exact-deviation parser to the ARM CI lane. |

### T18 integrated ARM NOMMU gate and workflow wiring — 2026-11-07

| Boundary | Checks | Result and limitation |
| --- | --- | --- |
| Integrated kernel `3aa742a2d082529d3008174c42dd0839de0b80da`; exact upstream v7.4-rc1 `nommu_mmap_test.c` and `nommu_mremap_test.c`; GCC 13.3 plugin SHA-256 `9454e2f9e8cb44b7634d06771c368ac78fa3878a0ba5b625ea97bfaf01307ab2`; plugin-built test SHA-256 `900f9cccc52b1af187db98ca7e7204165edd92127ba8b199133501a0937d1042` / `7ebf8de985be58b21a6cdbee4fb7e045982b9d39183a3ed5e3fee5758e904237`; integrated ARM `xipImage` SHA-256 `7a12750d4879fe92c11593a29079c2c368ac44ea7741cb6b7210e975ab0fa3bf`; base rootfs SHA-256 `0950ce307230e0b31d9c0e970da22685afb2a09b6ce408f0a0177e132e2942fd`; output `/tmp/svm-t18-arm-ci-output-20261107/` | Cross-build both tests with the current SVM plugin, embed a hash-verified carry rootfs as the userspace harness plus `/dev/console`, boot the integrated kernel, require complete plans 6 and 8, only the two classified SVM-over-NOMMU deviations, procfs mount and normal halt. The same lane and parser are wired into `.github/workflows/svm-full.yml`. | Local QEMU PASS: all 14 TAP rows completed, 12 `ok`, and only `not ok 1 MAP_FIXED behavior` plus `not ok 8 private file growth (rw-)`; procfs mounted and guest halted normally. The base rootfs manifest points to a different carry kernel, and CI metadata labels it harness-only; it is hash-checked but does not establish a current integrated userspace build. The mremap test compile emits `SVM-SITES-GAP:STACK_NONADDRESSABLE` warnings at its local `params[]` accesses; retained under T45 and not suppressed. Parser tests pass 3/3, Python compilation, workflow YAML parse and `git diff --check` pass. One GitHub dispatch, [42352574574](https://github.com/envzhu/svm-private-linux/actions/runs/42352574574), ended as `startup_failure` with zero jobs; local YAML parse passes, so it supplies no execution evidence and requires workflow startup diagnosis. T18 remains Current. |
