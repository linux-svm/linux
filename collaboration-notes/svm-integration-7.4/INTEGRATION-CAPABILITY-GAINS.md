# Capabilities gained through SVM / SWMMU integration

Provisional checkpoint: 2026-11-02 17:12 JST. Published source: [`15409d52597d`](https://github.com/envzhu/svm-private-linux/tree/15409d52597de677f5cf43102377eabfc5fa96c8),
tree `278f4854f0a9a47936f4a9f9b43e489214538963`. **Full integration is incomplete.** This is an evidence-backed
list of newly usable operations or deployment combinations, not a claim that
every donor feature has been adopted. [Remaining work](REMAINING-WORK.md) and
[feature adoption](FEATURE-ADOPTION-MATRIX.md) describe the larger scope.

## Fixed comparison points and method

- SVM default: `fafdf1cccf3ccf09ceb363a3aca1ca0fae93fa51`.
- SVM carry: `cc652baa0323b8b84401945d2b4411cea4a74c3a`.
- SWMMU planned merge: `swmmu-nommu-exp` `b3abfa58b4304a0cdb24e133020568c9d9ebeb73`
  → `feature-swmmu-nommu` `2555127db3f852222e205d5c2544731c8503a7d6` (9
  commits, 3 files). The broader `4ad423aa` baseline is context, not the merge
  base.
- Imported compiler snapshot: `8fb1515ed3b885f551d53488ec7b4eab58dc178a`.

Old limitations below were audited from these source snapshots; donor kernels
were not rebuilt to manufacture before/after timing or execution claims.
Current results are actual targeted execution at the source points stated.
A capability new relative to one donor is labelled separately from an
operation unsupported by both donor kernels. See the [source diff index](INTEGRATION-SOURCE-DIFF-INDEX-2026-11-02.md)
for normalized donor comparisons; kernel-generation changes are not counted
as integration features.

## Verified gains

| Now possible | Old SVM boundary | Old SWMMU boundary | Current evidence and scope |
| --- | --- | --- | --- |
| Move an anonymous mapping to a different fixed address while shrinking it, replacing an occupied destination prefix | Default `mm/nommu.c:do_mremap` and carry `mm/svm/nommu.c:do_mremap` reject changed fixed addresses; carry demand remap also rejects them | Active `mm/nommu_swmmu.c:swmmu_check_remap` explicitly rejects fixed shrinking with EOPNOTSUPP | **New relative to both snapshots.** Extended runtime case23 moves 8 KiB to 4 KiB, checks copied data, neighbour survival and old-page revocation. Current test source passes 42/42 in each UML mode and halts. [Proof](INTEGRATION-HISTORY.md) |
| Use the SVM canonical table/helper ABI and instrumented C sources on UML as well as ARM | CONFIG_SVM is ARM-local in both snapshots; no UML_SVM_TABLE backend | Has the UML software-MM runtime, but no PR_GET_SVM_L1_TABLE /0x53764d SVM helper ABI | **New combination across donors.** Integrated `arch/um/kernel/svm_table.c` and ARM counterpart share common mapping/table contracts. UML runtime42/42 in both modes; ARM canonical mmap/jmp5/5 and real-libc atomic/policy9/9. This is source/API portability, not one executable for both ISAs or a complete ARM rootfs. [ARM evidence](INTEGRATION-HISTORY.md) |
| Run the integrated SVM ABI on an ordinary-SLUB UML kernel with LOCKDEP/debug checking | Carry CONFIG_SVM explicitly requires SLUB_TINY; default does not impose that dependency, but has no UML SVM backend | Ordinary allocator support already existed; the SVM ABI did not | **New SVM deployment combination, not a new SWMMU allocator capability.** Current 42-case runtime proof uses SLUB_TINY disabled; earlier selected common-MM LOCKDEP tests are recorded separately. ARM ordinary-SLUB support is unproven. [Runtime proof](INTEGRATION-HISTORY.md) |
| Use SVM fixed relocation and whole-mapping growth through canonical VMA/backing transactions, including tested private regular-file tails | Ordinary donor remap rejects a different fixed address and growth beyond initialized backing. Carry demand reservations can grow in place; do not generalize that all growth was absent | Generic move/growth support already existed through the active SWMMU mapping operations | **New to the SVM API path; inherited MM capability from SWMMU.** Current runtime cases21–24 cover anonymous growth, relocation and private-file growth; current42-case rerun passes both modes. Fine-grained error/concurrency and ARM COW remain open. [Adoption details](FEATURE-ADOPTION-MATRIX.md) |
| Translate GCC atomic builtin memory operands before RTL expansion, including the compare-exchange expected-value output | Imported plugin snapshot lacks `instrument_atomic_call`; native ARM fault repair can already make some atomic programs work, so atomics as a whole are not new | Does not supply this SVM compiler/helper ABI | **New lowering in the integrated plugin, not the invention of atomic support.** Commit 2bd60916 translates sized __atomic/__sync operands. Recorded UML static/dynamic musl synchronization probes pass 4/4; current ARM C11 byte/half, word CAS and legacy CAS pass inside the 9-case real-libc probe. Both CAS memory operands are translated in GIMPLE and repair counters stay unchanged during builtins. [ARM evidence](INTEGRATION-HISTORY.md) |

## Existing capabilities and unfinished work

Do not count COW, process_vm/remote access, MPU refill, native exclusive repair,
split stacks, signal handling or fork in general as newly invented here:
source exists for these in one or both donor families. Porting and ownership
corrections can improve the integrated implementation without establishing a
new capability relative to both donors. Old SWMMU uses `nommu_swmmu.c` plus
shared `mremap.c`; reading only its fallback NOMMU remap would give a false
new-feature claim.

Integrated ARM fork is still disabled. Long-lived PA/register/TLS/frame repair,
full stack/signal integration, ARM COW and current-header native/shared
Buildroot are unfinished. The publication does not include the separate local
libc51424967 source. Private APK Release consumption was already present in the
old SWMMU workflow family; the current exact-source contract and CI speedup
need their own evidence, and offloading alone is not counted as a new runtime
capability. Full regression and human review/DCO remain pending.

Update this file when a real previously unsupported operation or combination
is demonstrated. Retain exact donor/current SHAs, the limitation's source
location, the test and any profile restrictions.
