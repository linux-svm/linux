# R02/R04: five absent helper contracts and next implementation order

## 2026-11-02 23:53 JST — PR02 explicit current provenance

PR02 CURRENT=1 selects known-current backing, while arg5=0 retains architecture-specific default. Scalar output failure is atomic on ARM after a real before/after test. ARM4/UML1 pass. No fallback from unsupported CURRENT to default is permitted in paired producers. Global04/05/06 remain absent. [Evidence](INTEGRATION-HISTORY.md).


Current follow-up (2026-11-02 23:36 JST): `f899ce4854689a31c105d61ba7369e7327bedb22` adds real unique-region accounting/checkpoint08 after7 UML cases. ARM dispatches eight canonical operations; UML dispatches01/02/03/08. The still-absent global helpers are04/05/06. Complete donor statistics, ARM COW and ABI acceptance remain open. [Evidence](INTEGRATION-HISTORY.md). Earlier audit/follow-ups retain their own frozen source.


Current follow-up (2026-11-02 23:07 JST): kernel `df46c4680a6eda5a7f36a081dcf3133df1c4c592` ports optional0b DWT/no-device capability with4 targeted ARM cases. ARM now dispatches seven canonical family operations; UML retains01/02/03. The still-absent global helper contracts are04/05/06/08. Real hardware timing and full ABI acceptance remain open. [Evidence](INTEGRATION-HISTORY.md). The audit below retains its original frozen source and five-absent historical inventory.


Read-only source audit, 2026-11-02. No active-tree edits, builds, test runs,
commits, pushes, CI runs or collaborator messages were performed. Source
inventory is frozen to integrated Linux636c88a4d09b31309371fae4aa0201d4002d08ed
(tree4f3f7dc8309a112fa3d554e6d94b5587aed69d40), carry
cc652baa0323b8b84401945d2b4411cea4a74c3a and parent
46379aecbca8133b283a5aa5e19871d65a8d57bf. Libc is local committed51424967
plus uncommitted entry declarations; it remains unpushed. Its helper callers
below predate the new declaration work. This audit is not a new reproduced
runtime-bug claim: private-mm ARM fork is still disabled.

## Concrete result

The absent helpers are not five equivalent runtime prerequisites.

- **GOT06 has live loader and application consumers.** Module GOT registration
  primarily uses registry07, but its legacy fallback and dynamic function-
  descriptor pool pages still call06. The pool call ignores errors. A complete
  fork must either repair those explicit PA holders, prove checked actual-use
  history repair for their precise instruction forms and lifetime, preserve
  their backing by explicit sharing, or refuse the unsupported fork. Current
  registry clone tests alone establish none of those alternatives for a real
  dynamic descriptor pool.
- **SHARE05 deliberately changes fork write visibility.** It is the donor's
  compatibility path for keeping whole image/data backing at the same PA,
  including saved r9 values. It is not ordinary private COW and cannot be
  implemented by setting a COW flag or returning successful registration only.
- **RELRO04 is a combined protection and sharing promise.** The loader tolerates
  missing support, but success promises real read-only enforcement before
  publication and preserves that property in the child. A table-only helper
  would claim more than it implements. Ordinary mprotect fallback does not
  establish the helper's cross-fork contract.
- **COW checkpoint08 is diagnostic.** It resets global unique-region high-water
  gauges, not memory ownership. There is no actual checkpoint call in the
  audited parent apps/scripts apart from its option census. Add real gauges
  and their lifecycle first if retaining the diagnostic ABI; a success no-op
  produces misleading measurement rather than fixing fork.
- **Cycles0b is measurement ABI.** Several existing ARM benchmark/probe callers
  accept ENODEV as the truthful no-counter case; they generally reject EINVAL.
  Thus it is optional for memory correctness but required for those existing
  callers' intended capability detection. Do not relabel monotonic nanoseconds
  as DWT CPU cycles.

## Actual caller map

| Helper | Real callers | Caller behavior / completion implication |
| --- | --- | --- |
| RELRO04 | uClibc `ldso/ldso/svm-relro.c:1344` raw call, registration pass around1420–1585 | Missing EINVAL is latched as unsupported; ENOENT is expected constdisp fallback; startup remains nonfatal. Success sets REGISTERED. This optimization/protection feature must not accidentally share writable bytes outside the exact protected region. |
| SHARE05 | `svm-relro.c:1628–1711` whole-image registration; parent `proc_mem_remote_test.c`, `share_reg_lifetime_test.c`, `split_vma_shared_test.c`, `patls_pin_test.c` | Loader selects all PT_LOAD bounds of each writable DSO, page-aligns the full hull and calls05; failures are nonfatal/debug-only. Dedicated apps require successful explicit sharing, stable backing and invalidation on teardown. |
| GOT06 MODULE | `svm-relro.c:2160–2235`; parent `got_registration_test.c`, `got_registration_cap_test.c`, `got_slot_cookie_test.c`, `cxx-gate/src/p349_fill.cc` | Loader first tries registry07 with a nonzero cookie. Non-plain-function-pointer builds fall back to06; plain-function-pointer builds require the cookie and reject admission on failure. Existing legacy registration tests and the C++ capacity-refusal fixture require real06 semantics. |
| GOT06 POOL_CHUNK | `ldso/ldso/fdpic/dl-inlines.h:305–332`, called at pool growth/allocation around366/383 | One page per chunk, raw syscall, result intentionally ignored. Pool pages are process-lifetime storage, including descriptor values, hash arrays and metadata; they are not an array containing only PA values. |
| COW checkpoint08 | Parent option-census list; no runtime call in audited apps/scripts | Diagnostic ABI completeness, not a direct current loader prerequisite. Separate donor `/proc/svm/stats` consumers still require accounting fields. |
| Cycles0b | `anchor_steady_gate.c`, `era3_proto_cost_bench.c` and era3_s4_eval variant, `svm_cycles_probe2.c`, `xlat_cost_bench.c` | First three/probe2 distinguish ENODEV from EINVAL/EOVERFLOW. Anchor can fall back to CLOCK_MONOTONIC with non-citable output; era3 reports unavailable cycles; probe2 cleanly accepts ENODEV. xlat_cost permits clock fallback more broadly. |

Parent paths are under `apps/package/svm-tests/src` unless stated otherwise.
Parent holder manifest `scripts/patls/g20-holder-manifest.tsv`, rows G20-C05–C07,
distinguishes registered descriptor words,06 pool chunks and reactive hash
metadata. That manifest describes donor guarantees, not current integrated
proof. Preserve that distinction in the final holder inventory.

## Donor behavior, resolved against implementation

### RELRO04

Carry `mm/svm/svm-registry.c:397` validates nonempty bounds, exact complete
`vm_region` coverage and a file-backed VMA. It rejects duplicates/overlaps,
caps16 ranges, and programs the ARM read-only downgrade **before** publishing
the sorted registration under its seqcount. The implementation is stricter
than the broad containment wording in the donor UAPI comment. Constdisp DSOs
pack all PT_LOAD segments into anonymous backing, so their RELRO subrange
normally does not satisfy this predicate; the loader explicitly handles that.

`svm_vma_share_mode()` in donor svm-fork.c requires full-region equality, honors
WIPEONFORK first, and shares that exact region with a refcount increment. Child
MPU downgrade failure aborts fork. Clear-all removes registration metadata and
does not restore write permission; exec replaces the old mm. A port must
document this clear behavior rather than accidentally turning clear into a
writable-permission grant for surviving mappings.

### SHARE05

Carry registry.c:580 requires exact `region->vm_start..vm_top` bounds, sorted
nonoverlapping entries, limit checks and mmap write serialization. Despite an
older nearby comment mentioning image-only anonymous mappings, the actual
loop accepts **any exact owned region**, including ordinary anonymous pages;
the existing tests rely on that. Read the code, not that stale comment.
The fork classifier uses the same exact bounds and never shares WIPEONFORK.
Writes remain visible between parent and child. Exec clears metadata and
region teardown removes registrations, including PA reuse protection.

The integrated tree separates canonical VMA addresses from backing PAs; direct
donor comparisons against vma->vm_start cannot be transplanted. At registration
prove a single current mapping owns the entire requested physical span, that
its canonical interval and backing coordinates agree, and that split/sub-VMA
views cannot promote uncovered siblings. Store stable canonical ownership plus
identity/lifetime data, not a bare PA that can later name another allocation.

### GOT06

Carry registry.c:699 supports MODULE and POOL_CHUNK, u32 alignment, exact one-
page/page-aligned pool chunks, one live owned VMA plus backing containment,
optional checked MAIN executable dev/ino identity, identical idempotency,
nonidentical overlap rejection and bounded union-byte/row accounting. Typed
PA_SLOT overlays have distinct overlap/accounting rules. Removal of part of a
mapping invalidates only affected registrations; module-cookie generation
retirement goes through the existing release path.

Donor `svm_got_rewrite_child_slots()` scans every u32 in privately copied legacy
ranges and conditionally rebases values that match known moved parent spans.
It skips typed overlays and storage not privately copied. This legacy behavior
is deliberately value-matched; it is not the integrated typed API contract.

Integrated `mm/svm/registry.c` clones module identities but rewrites only
explicit PA_SLOT rows. It validates all repairs before committing child writes
and rejects mutation of parent-visible/shared backing. A MODULE row alone
does not imply a scan of its contents. Local libc already registers selected
static/dynamic PA runs under07; loadaddr/loadmap metadata has its own typed
registration. The descriptor-pool registration remains06-only.

Do **not** adapt a whole POOL_CHUNK to stride4 PA_SLOT. Its `used` counter,
alignment gaps and other scalar words are not addresses; integrated typed
rewriting requires every nonzero declared value to resolve as an owned source.
Such an adapter either fails legitimate forks or changes ordinary data. A
typed pool implementation must enumerate descriptor entry/GOT words, actual
hash pointer entries and pointer-bearing headers by structure, preserving
   scalar fields. Register each newly published pointer holder before it can
survive fork; bind it to a live owner cookie and handle owner unload versus
process-lifetime pool storage explicitly.

### COW checkpoint08

Donor svm-cow.c:2298 sets global high-water shared bytes/regions to their
current gauge values. Gauges count unique backing regions across all mms:
increment once on first1→2 sharing transition, decrement once at the final
shared→exclusive transition, including fork rollback, COW break and teardown.
They are not a sum of VMA lengths or per-mm counts. A three-generation fork
adds references without adding another unique region. Same-mm split VMAs must
not create phantom shared regions. The current common-MM `vm_usage` includes
both same-mm split references and cross-mm references, so `vm_usage>1` alone is
not a correct global COW gauge definition.

### Cycles0b

Donor `arch/arm/kernel/svm_cycles.c` is gated by CPU_V7M, the CPU DT boolean
`svm,dwt-cyccnt`, and the DWT NOCYCCNT bit. It uses a raw spinlock/IRQ guard,
periodic sampling, u32 wrap extension, sticky uncertainty after a>3s sample
gap, READ/REBASE actions and debug-only gap injection. Missing hardware returns
ENODEV; uncertainty returns EOVERFLOW until REBASE. The prctl writes a full
u64 only after success. An integrated port needs an owned writable eight-byte
destination checked/copied through its current common-MM/ARM usercopy path,
with no copy or sleeping while holding the counter spinlock.

## Common-MM invariants for a safe port

1. Acquire mmap write lock for registration and fork snapshots; follow existing
   mmap-before-region lock order. Allocate detached metadata before the region
   publication/atomic window; do not allocate or sleep while a futex bucket,
   raw spinlock or IRQ-disabled publication window is held.
2. Normalize an original source once, then validate the resulting canonical
   interval directly. Prove complete VMA/backing/table ownership and permitted
   access; prevent a numeric canonical/source collision from being interpreted
   twice. PA-only metadata must die on unmap/replacement and cannot silently
   bind a reused PA or another owner's module cookie.
3. Reference the real `vm_region`, not every view's range: one increment for
   each installed owning VMA/reference and one matching decrement on removal.
   Registering a policy row is not itself a hidden allocation reference unless
   its pin/lifetime semantics explicitly require one. Splits retain backing
   ownership; fork rollback releases only newly acquired references.
4. SHARE policy and ordinary private-COW policy differ in every writer path:
   direct user stores, GUP/remote writes, futex preparation and mprotect must
   honor the selected shared-RW visibility. Integrated prepare_write currently
   bypasses copying only for VM_SHARED; a new separate policy marker must be
   checked consistently, or the registration promises sharing but later
   silently breaks it. Conversely do not set VM_SHARED indiscriminately and
   alter unrelated VMA/file API behavior.
5. RELRO success requires effective protection on every alias and checked raw
   PA path before metadata publication. MPU refill/return must not recreate a
   writable window. Do not register a subrange and share its unprotected tail.
   Prepare failures leave prior mappings/permissions/registrations intact.
6. Never patch shared or parent-reachable bytes while repairing a child GOT.
   Allocate/copy the required private storage or decline the transaction.
   Validate all typed repairs before the first store; commit bytes and registry
   identity together before publishing a runnable child.
7. Clear/exec/exit/unmap/mremap/COW replacement must have explicit metadata and
   refcount effects. Distinguish physical backing relocation, canonical VA
   movement, permission changes and module-cookie retirement. Cached user
   PA holders and history reservations cannot outlive the retention proof.

## Implementation order and focused acceptance

| Order | Slice | Small relevant verification |
| --- | --- | --- |
| 1 | Keep private-mm ARM fork refused while holder contracts are incomplete. Finish current R02 split and R04 joint child-state work. | Existing focused ownership/rollback and frame/TLS tests; no full CI. |
| 2 | Choose and implement one complete descriptor-pool policy: explicit typed holders, documented legacy06 scan, or exact checked actual-use history repair. A typed policy preserves scalar bytes; a legacy policy explicitly retains value-match semantics rather than claiming typed behavior. Preserve module lifecycle in either case. | Materialize real descriptor via dlsym/dlopen before fork; child calls it using retained parent PA, parent/data canaries stay independent; include nested fork, late allocation and parent module/unmap lifetime. Test failed admission and no partially registered callable descriptor. |
| 3 | If preserving donor05 compatibility, implement exact-region policy plus fork inheritance and **all** writer paths/invalidation as one slice. | One-page parent/child write visibility, separate private canary, WIPEONFORK priority, nested fork/refcounts, partial split/unmap and PA reuse, clear semantics, failed registration/fork rollback. |
| 4 | Implement real RELRO04 protection and fork preservation only after shared-region and MPU invariants are available. | Exact file-backed region succeeds read-only; constdisp subrange refuses; no writable tail/alias, child protection persists, injected downgrade failure leaves policy unchanged. |
| 5 | Add global unique-region accounting, then08 checkpoint and proc exports. | Two/three-generation fork counts once; split views do not inflate; rollback/COW break/exit converge; checkpoint high-water equals current at a serialized point. |
| 6 | Restore0b truthful counter capability and benchmark caller compatibility. | No-DWT ENODEV, malformed args, owned fullu64 output, deterministic wrap/gap/rebase unit cases, one real DWT smoke where hardware exists; no fabricated cycle results. |

These are source/runtime contracts, not instructions to run old full profiles
now. R06 remains low priority and final long runs remain deferred.

## Draft decision

No implementation patch is proposed in this read-only slice. None of the three
correctness helpers is a complete small dispatcher addition: they require the
writer/refcount/MPU/descriptor policies above. Implementing only optional08/0b
would not advance the current fork critical path. `checklist.json` provides a
bounded handoff and exact caller/source references; `FOCUSED-TEST-SPEC.md`
turns the next descriptor-pool slice into concrete acceptance without claiming
untested code is ready. The parent can assign that independent slice once its
selected policy is concrete.

Prepared with assistance from OpenAI Codex.
