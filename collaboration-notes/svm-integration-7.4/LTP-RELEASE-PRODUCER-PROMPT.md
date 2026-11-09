# T20 LTP release producer contract (producer stage complete)

Status (2026-11-07): public branch `svm-integration-7.4` and Release
`svm-ltp-v7.4-rc1-de723938a518` are published at
`de723938a518ea72fb84e2f85b47bfc8508a097c`. All six x86_64/ARM archive,
manifest and checksum assets are present; GitHub archive digests and downloaded
manifest hashes match the pinned local values below. Exact local Linux x86_64
consumer import passes. No Actions workflow was dispatched. The remaining T20
work is Linux-side guest runtime acceptance, not producer handoff or Release
publication.

Composition status: public branch `svm-integration-7.4` now reaches
`de723938`. It includes the generic NOMMU/uClibc syscall adaptations from old
`974df24a` as `e1c241d6` and the newer `mseal01` follow-up `a9e03a04`; this
corrects an earlier classification that treated the old change as wholly
RISC-V-specific. The deterministic packager now requires the integrated
1,552-label selection and checks
the SVM ABI note/interpreter on each target ELF; its tests pass 8/8 and runner
tests pass 6/6. Exact-source local producers pass for x86_64 and ARM. Each
archive contains 1,634 entries and 1,617 ELF files; all ELF files pass ABI
inspection. Archive SHA-256 values are
`20285a9997a0397fdcd1fde22b137427833b33cb24b754f1655f14e84d9af5aa`
(x86_64) and
`61a8fa6fc29770fa9af9ba5be6b24fb5896b0b387bfb8ffdcbda17c7617231a0`
(ARM). Exact manifest SHA-256 values are
`41a7e50100d1941ad3229bd44a787cf5d5eade3cef8dea5e457455a12fbf4954`
(x86_64) and
`1917bc30a7e16d07f41810842fceb730055a2315c136e4c13bca145a7cde166b` (ARM).
Standalone archive-plus-manifest verification passes for both. The quoted
handoff prompt below is retained as the producer's original source-composition
contract; it is historical after the published Release and must not be treated
as an outstanding instruction. Linux-side ARM import/runtime and full guest
runtime acceptance remain open.

The branch relationship was also audited. `hajime/nommu-runtime-upstream` at
`f1fe6fcf` is the common base for the validation-kit and Kirk review branches.
`hajime/ltp-mmu-native-fixes` adds 12 native/MMU fixes. The current
`fix-nommu` head is on a different historical line; do not merge it wholesale.
Its seven post-`740ad6bc` runtime-NOMMU commits must be reviewed and selected
individually: `42c36a58`, `e1834cdc`, `86bffdd2`, `3d5412ed`, `da288628`,
`62148593`, and `659b6f7f`. The validation-kit and Kirk branches each add two
CI/runtime commits. This inventory describes source composition only; runtime
results remain the acceptance evidence.

Original handoff prompt for the `ltp upstream (Set up obsidian)` task:

> In public `thehajime/ltp`, create an independent Release producer for the LTP
> binaries consumed by `thehajime/linux-private:ci/svm`. Produce immutable,
> architecture-specific x86_64/UML and ARM assets. Do not limit the input to the
> upstream submission branch: audit and combine the applicable fixes from these
> fixed heads, recording the selected commits and conflict decisions:
>
> - `fix-nommu@659b6f7fff038c409c2c544bcbf5b3b5522680e2`
> - `hajime/ltp-mmu-native-fixes@1bb350a1cd55501173e33f1836a674494f2cb48b`
> - `hajime/nommu-uml-validation-kit@b6a0614840cdf238e9785401394b7b925a74a466`
> - `hajime/kirk-runtime-fixes-review@d6bdaaca533cd41feb2aea219efb85d0d36ce0d1`
> - `hajime/nommu-runtime-upstream@f1fe6fcf68e08eda248186107d77095f550669f5`
>
> Compose on a new producer branch rooted at the validated common source. Do
> not merge `fix-nommu` wholesale: it is not a descendant of
> `hajime/ltp-mmu-native-fixes`. Audit and selectively apply its seven
> post-`740ad6bc` commits listed above. Record each selected, replaced,
> duplicate and rejected commit in the release manifest.
>
> Use the historical all-green reference in linux-private issue #4 comment
> 6375108650 as the behavioral target. Its 11 enabled profiles completed with
> zero Failed, zero Broken and zero Warnings; every selected syscall result was
> PASS or a justified SKIP/CONF. The profiles were native, um-mmu plain/seccomp,
> um-mmu-tt seccomp, um-nommu plain/seccomp, um-nommu-tt seccomp,
> um-nommu-sas seccomp/zpoline and um-nommu-sas-swmmu seccomp/zpoline.
> qemu-riscv-nommu was explicitly disabled. Do not hide a new failure by adding
> an exclusion: every skip must retain its reason and source reference.
>
> Use public source commit `de723938a518ea72fb84e2f85b47bfc8508a097c`; its
> machine-readable manifest already reconciles the Linux consumer's six
> compatibility patches, including Linux 7.4 compatibility. Do not reapply
> those patches in the producer. Record the exact test inventory, compiler,
> libc/loader, UAPI digest, build scripts, file modes, symlinks, license and all
> file hashes in a machine-readable manifest.
>
> Publish signed/checksummed assets atomically under an immutable tag. Add
> negative tests for altered content, mode, symlink, manifest, architecture,
> compiler/libc and UAPI. A consumer must fail closed on a missing, partial,
> corrupt, stale or incompatible asset and must not silently compile a fallback.
>
> Run a clean producer validation and a source-free consumer validation. Then
> run enough profile validation to prove the produced binaries reproduce the
> PASS/SKIP-only contract with zero Failed/Broken/Warnings. Linux integration CI
> will still execute the complete runtime matrix; the producer must not claim
> T13/T20 complete by build success alone. Do not change Actions artifact or
> storage settings.
>
> Report the Release URL/tag, asset SHA-256 values, composed source branch and
> commit list, patch decisions, per-profile counts, excluded tests with reasons,
> elapsed build time, and remaining Linux consumer work.

Before publication, confirm that every included source and generated binary is
redistributable. Do not include private Linux source, credentials or a private
SDK in the public Release.
