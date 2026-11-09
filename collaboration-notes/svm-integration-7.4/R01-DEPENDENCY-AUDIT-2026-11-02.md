# R01 feature and dependency readiness audit

## 2026-11-04 16:57 JST — Backend capability cross-check at candidate `be3b251b`

This read-only follow-up checks both the UAPI and the architecture dispatch
plus `svm_pagetable_ops`; a defined option or dispatcher alone is not counted
as supported. Source is candidate kernel
`be3b251b6216dd242c7a4935b86bd645c34b13cf` (a candidate source checkpoint,
not a claim that this SHA is the final tested pin). The parent worktree
at `652a54e3` is a different, earlier checkpoint and its committed UAPI only
contains option values 01–03; do not conflate that checkout with this candidate.

| Helper | ARM candidate `be3b251b` | UML candidate `be3b251b` | Current R01 disposition |
| --- | --- | --- | --- |
| 01 table root | Dispatched | Dispatched | Implemented on both; complete argument/errno matrix still open |
| 02 physical-to-virtual | Dispatched; CURRENT and WRITE flags | Dispatched; CURRENT only | Backend contracts differ; paired producer compatibility not accepted |
| 03 install TLS root | Dispatched | Dispatched | Implemented on both; complete argument/errno matrix still open |
| 04 register RELRO | Capability enabled; narrow exact immutable-owner contract | No dispatch | ARM-only partial adoption; T08 dual-range producer remains deferred |
| 05 share region | Dispatcher reaches common request, but backend capability is disabled and returns `EOPNOTSUPP` | Capability enabled and dispatched | UML-only; ARM must refuse safely |
| 06 register legacy GOT | Dispatched | No dispatch | ARM only; loader pool holders and full fork lifecycle remain open |
| 07 module registry | Dispatched | No dispatch | ARM only; caller/lifecycle and full contract matrix remain open |
| 08 COW stats checkpoint | Dispatched | Dispatched | Implemented on both; gauge lifecycle/ABI acceptance remains open |
| 09 pin span | Dispatched | No dispatch | ARM only; lifecycle/fork behavior remains scoped and partial |
| 0a unpin span | Dispatched | No dispatch | ARM only; lifecycle/fork behavior remains scoped and partial |
| 0b cycle counter | Dispatched | No dispatch | ARM only; truthful hardware/error behavior is not full acceptance |

The option definitions and effective backend exposure were checked in
`include/uapi/linux/svm_prctl.h`, `arch/arm/mm/svm_prctl.c`,
`arch/arm/mm/svm_table.c`, `arch/um/kernel/svm_table.c`, and
`mm/svm/pagetable.c` at that exact candidate. UML advertises
`share_regions=true`; ARM does not. The previous 2026-11-02 snapshot saying UML
only dispatched 01/02/03/08 predates the 05 implementation and is historical,
not the latest capability map.

This closes only the backend-presence inventory. It does not close R01/M01:
the exact per-helper input validation, return errno, ownership/lifetime,
userspace caller, donor-era, test source/result and dependency SHA still need a
single reviewed matrix. The 2026-11-04 read-only 01–0b audit remains partial;
its recorded smoke evidence is not a current all-errno contract suite. No test
or build was run for this source cross-check.

### Public argument and primary error skeleton

The following is a source-derived review aid, not an exhaustive errno promise.
Nested common helpers can return additional errors. Their source-derived paths,
caller references and focused test-source names are mapped below; test-source
presence is not a test result. M01's inventory acceptance is complete, while
runtime/test-result pin acceptance remains open under R01/R06.

| Helper | Public arguments at `be3b251b` | Primary checks and errors found in source |
| --- | --- | --- |
| 01 table root | arg2 writable output word; arg3/4/5 zero | Malformed reserved args: `EINVAL`; inaccessible output: `EFAULT` |
| 02 phys2virt | arg2 source; arg3 span (0 means 1); arg4 writable VA output; arg5 flags | Unknown flags or WRITE without CURRENT: `EINVAL`; unresolved source: `ENOENT`; uncovered span: `ERANGE`; WRITE to non-writable VMA: `EACCES`; bad output: `EFAULT`. UML does not accept WRITE. |
| 03 install TLS | arg2 aligned TP-relative root slot; arg3/4/5 zero | Invalid size/offset/alignment: `EINVAL`; invalid TP or user store: `EFAULT` |
| 04 RELRO | arg2/3 exact current owner bounds; arg4/5 zero; (0,0) clears registrations | Invalid range: `EINVAL`; backend/era mismatch: `EOPNOTSUPP`; non-owner range: `ENOENT`; overlap: `EEXIST`; capacity: `ENOSPC`; allocation: `ENOMEM`; test-only commit fault: `EIO` |
| 05 share-on-fork | arg2/3 exact region bounds; arg4/5 zero; (0,0) clears future policy | Invalid args: `EINVAL`; ARM backend: `EOPNOTSUPP`; invalid owner: `ENOENT`; stale mapping: `ESTALE`; overlap: `EEXIST`; capacity: `ENOSPC`; allocation: `ENOMEM` |
| 06 legacy GOT | arg2/3 owned PA bounds; arg4 MODULE or POOL_CHUNK; arg5 optional MODULE identity pointer, but zero for POOL_CHUNK | Invalid type/combination: `EINVAL`; bad identity pointer: `EFAULT`; nested ownership/overlap/capacity paths include `ENOENT`, `EACCES`, `EEXIST`, `ENOSPC`, `ENOMEM` |
| 07 module registry | arg2 request pointer; arg3 exact 96-byte struct size; arg4/5 zero | Wrong size/reserved fields: `EINVAL`; bad input/output object: `EFAULT`; ownership/cookie errors include `ENOENT`, `ESTALE`, `EKEYREJECTED`, `EACCES`; mapping/value paths propagate validator errors including `ERANGE`, `EOPNOTSUPP`, `EFAULT`, `EPROTO`; overlap: `EEXIST`; union budget: `E2BIG`; row/entry capacity: `ENOSPC`; allocation: `ENOMEM`. Detailed operation-specific paths are below. |
| 08 COW checkpoint | arg2–5 all zero | Any nonzero arg: `EINVAL`; otherwise resets high-water gauges and returns 0 |
| 09 pin span | arg2 writable SVM VA; arg3 positive length; arg4 writable `svm_pin_out`; arg5 zero | Zero/overflow length: `EINVAL`; invalid range/output: `EFAULT`; unsupported backend: `EOPNOTSUPP`; allocation/capacity: `ENOMEM`; token exhaustion: `EOVERFLOW`; GUP/pin errors may propagate |
| 0a unpin span | arg2 token; arg3–5 zero | Extra args, zero/unknown token: `EINVAL` |
| 0b cycles | arg2 writable u64 output; arg3 READ/REBASE; arg4/5 zero | Bad action/reserved args: `EINVAL`; invalid output: `EFAULT`; no permitted DWT: `ENODEV`; missed-wrap uncertainty: `EOVERFLOW` |

The error list is deliberately marked primary/partial. In particular helper06
and 07 have deeper ownership and cookie branches, while helper09 propagates
GUP failures; collapsing those into one errno would lose observable behavior.

#### Source-complete error paths for 08–0b at `be3b251b`

| Helper | Error behavior through ARM prctl wrapper and common implementation |
| --- | --- |
| 08 checkpoint | Any nonzero arg2–arg5 returns `EINVAL`; all-zero args take the global region write lock, copy current unique-region/byte gauges to high-water gauges, and return 0. No allocation or secondary errno path is present. UML dispatches the same common helper. |
| 09 pin (ARM dispatch) | Common ABI/era gate or nonzero arg5: `EINVAL`; bad output object: `EFAULT`; an ARM-dispatched pagetable without pin capability: `EOPNOTSUPP`; zero length or VA+length overflow: `EINVAL`; non-SVM/out-of-limit VA, missing/non-writable/unsupported VMA, partial GUP, or noncontiguous/mismatched mapping: `EFAULT`; metadata/page-array allocation or all 64 slots occupied: `ENOMEM`; token counter at `U32_MAX`: `EOVERFLOW`; backing PA range above 32 bits: `ERANGE`; negative `pin_user_pages_remote()` error propagates. If output copy fails after pinning, wrapper returns `EFAULT` and unpins the just-created token. UML has no user prctl dispatch for 09/0a at this source SHA, so these are not UML-visible errno guarantees. |
| 0a unpin (ARM dispatch) | Common ABI/era gate, nonzero arg5, or nonzero arg3/arg4: `EINVAL`; token zero, absent pin table or unknown/released token: `EINVAL`; matching token releases pages and returns 0. UML has no user prctl dispatch for 09/0a at this source SHA. |
| 0b cycles | Common ABI/era gate or nonzero arg5, nonzero reserved arg4, or invalid/unsupported action: `EINVAL`; invalid/non-writable eight-byte output: `EFAULT`; no DT-authorized DWT (or non-CPU_V7M build): `ENODEV`; READ after an uncertain wrap interval: `EOVERFLOW`; valid READ/REBASE succeeds. Request copies the result only on success, so output bytes remain unchanged for `EINVAL`, `EFAULT`, `ENODEV` and `EOVERFLOW`. `SELFTEST_GAP` is accepted only in debug-selftest builds. |

Source checks: `mm/svm/cow_stats.c:152–160`, `mm/svm/pin.c:58–136,315–330`,
`arch/arm/mm/svm_prctl.c:135–201`, `arch/arm/kernel/svm_cycles.c:31–80,101–151`.
KUnit expectations include `arm_svm_pin_test`, `arm_svm_pin_capacity_test`,
`svm_pins_clone_test`, `svm_history_cycles_output_test`, the wrap/gap/rebase
cycle tests and UML presplit/rollback/checkpoint stats tests. These results
were not re-executed during this source audit.

#### Source-derived validation paths for 04–05 at `be3b251b`

| Helper | Validation/error branches and mutation boundary |
| --- | --- |
| 04 RELRO (ARM only) | Bad arg4/arg5, half-empty pair, reversed/unaligned range: `EINVAL`; disabled backend or ABI era != 2: `EOPNOTSUPP`; initial row allocation: `ENOMEM`; PA source resolution propagates `EINVAL`, reverse-lookup errors, `ENOENT`, `ERANGE`, `ESTALE` or other lookup errors; absent/non-file/non-exact VMA and non-exact owner: `ENOENT`; unsupported mapping/lifecycle flags, multiple owners, COW mapping: `EOPNOTSUPP`; stale page-table mapping: `ESTALE`; reserved or multiply referenced backing page, or overlap with typed registry: `EBUSY`; LSM `security_file_mprotect()` error propagates; overlap with prior RELRO registration: `EEXIST`; 16-row capacity: `ENOSPC`; debug injected pre-commit error: `EIO`. Clear `(0,0)` clears registration rows but does not restore write permission or unseal the VMA. Seal mutation happens after all fallible validation and commit injection checks. |
| 05 share-on-fork (ARM and UML) | Bad arg4/arg5, half-empty pair, reversed/unaligned range: `EINVAL`; disabled backend: `EOPNOTSUPP` (ARM dispatches but ARM capability is disabled); first table allocation: `ENOMEM`; PA resolution propagates its errors; missing/non-exact VMA or owner: `ENOENT`; stale mapping: `ESTALE`; COW mapping or unsupported existing mapping/owner lifecycle: `EOPNOTSUPP`; overlap with a registered range: `EEXIST`; 16-row capacity: `ENOSPC`. Clear `(0,0)` removes rows but preserves the VMA's write-share marker. Registration allocates a draft before validation if no table exists, but publishes the row and marker only after validation/capacity checks. UML's wrapper first normalizes its reserved alias; its ordering precheck rejects nonzero start with end <= start as `EINVAL`. |

Relevant existing source tests: `arm_svm_relro_seal_test` and
`arm_svm_relro_fork_test` in `arch/arm/mm/svm_table_test.c`; UML share
visibility, clear/wipe, split/lifetime, draft/clone OOM and lock-order cases
in `arch/um/kernel/svm_share_test.c`. These are source references only; they
were not re-run for this audit. This helper inventory remains source-derived,
not a matched runtime contract suite.

#### Source-derived contracts for 06–07 at `be3b251b`

| Helper | Validation/errors and state boundary |
| --- | --- |
| 06 legacy GOT / pool registration (ARM only) | Wrapper rejects unsupported type or pool identity argument with `EINVAL`; bad optional 24-byte identity pointer returns `EFAULT`. Core rejects missing mm/table, malformed or unaligned span, unsupported flags, and pool spans other than one page with `EINVAL`; reverse lookup errors propagate. Missing/ineligible owner or stale PTE/backing returns `ENOENT`; sealed owner returns `EACCES`; MAIN executable identity mismatch or missing executable returns `ESTALE`; overlaps with a live module, other legacy row, pool row, or non-PA typed row return `EEXIST`; the 256 KiB union budget returns `E2BIG`; 256-row cap returns `ENOSPC`; allocation returns `ENOMEM`. Identical legacy type/span is idempotent after owner/identity validation. Exact legacy MODULE can be promoted by helper07. The registry shell can be allocated and attached before later overlap/budget/capacity rejection; no row is added on that failure. |
| 07 module/typed/entry registry (ARM only) | Wrapper requires exactly 96 bytes and zero arg4/arg5 (`EINVAL`), copies in the request (`EFAULT`), validates the full writable SVM object before mutation (`EFAULT`), then copies the successful result back. Invalid version/size/flags/reserved fields/operation shape: `EINVAL`. Module registration validates an owned aligned span; lookup failures propagate, invalid owner is `ENOENT`, sealed owner `EACCES`, MAIN identity mismatch `ESTALE`, overlapping non-identical module `EEXIST`, 256 KiB union budget `E2BIG`, 256 rows `ENOSPC`, growth allocation `ENOMEM`; identical identity is idempotent and returns its existing cookie. Unregister/owner-cookie mismatch is `ESTALE`; stale module-start identity is `EKEYREJECTED`, with the explicit historical-source resolution path able to return its lookup/staleness errors. Typed PA-slot/save-stack malformed metadata is `EINVAL`; unsupported/stale owner is `ESTALE`/`EKEYREJECTED`; invalid owner subrange is `EINVAL`; ownership or mapping errors propagate; overlap `EEXIST`; budget `E2BIG`; row cap `ENOSPC`; allocation `ENOMEM`; identical typed registration is idempotent. Entry registration propagates owner/source/mapping errors, rejects invalid bytes/range with `EINVAL`/`EFAULT`/`EACCES`/`ESTALE`, propagates fork-entry validator errors and uses `EPROTO` for continuation mismatch; conflicting entry `EEXIST`, 32-entry cap `ENOSPC`. Unregister absent typed/entry row is `ENOENT`; invalid/stale cookie remains `ESTALE`. |

Clone path: `svm_registry_clone()` rejects invalid parent/child/output with
`EINVAL`, allocation failure with `ENOMEM`, and non-PA typed clone cases with
`EOPNOTSUPP`; remaining range/value/entry errors propagate from the validators
and may include `ESTALE`, `ERANGE`, `EOPNOTSUPP`, `EFAULT`, `EACCES` or
`EPROTO`. Planned child writes are buffered until all registry records have
validated; the output remains null and source/copy metadata is discarded on
failure. Existing source tests in `mm/svm/registry.c` cover legacy registration
and limits, live/canonical clone, historical owner, entry lifecycle/rejection/
bound/clone, snapshot and clone failure. They were not run in this audit.

Compatibility boundary: UAPI comments for helper07 say “Fork with live
registrations is currently unsupported” (`include/uapi/linux/svm_prctl.h`),
while `svm_registry_clone()` and the listed tests implement several live
registration clone paths. Record this as an open R03 lifecycle question; do not
claim donor-compatible fork inheritance based on source tests alone. It does
not block the M01 inventory, which maps the contract and its unverified boundary.

Related but distinct provenance finding: fixed SVM carry helper07 defines
operations 1–5 only; candidate operations `REGISTER_ENTRY`/`UNREGISTER_ENTRY`
(6/7) and `svm_registry_fork_entry()` are absent from both fixed donor UAPIs.
The donor ARM fork path instead uses ABI-locked uClibc stub/frame offsets in
`arch/arm/kernel/process.c` and its accompanying frame-chain handling. The
candidate `arm_svm_fork_prepare_child()` now requires a matching cloned entry
declaration and discards the child plan when lookup returns `ENOENT`. The
committed libc HEAD `51424967` had no such producer call, while its then-mutable
worktree had uncommitted loader/static calls and assembly address export. The
later published uClibc HEAD `94e3eb2` contains those producer calls. Those calls
do not make ops 6/7 donor ABI: fixed SVM donors use the ABI-locked ARM stub/frame
mechanism and do not define these operations. Track candidate ops 6/7 and their
producer path as T11; initial donor-scope fork must not depend on T11. R03
remains open until a pinned kernel/libc pair demonstrates donor-supported basic
fork and minimum failure cleanup.

#### Source-complete user-visible paths for 01–03 at `be3b251b`

| Helper | ARM | UML |
| --- | --- | --- |
| 01 table root | Missing current mm/ABI/table or nonzero arg3/4/5: `EINVAL`; bad writable output word: `EFAULT`; success writes the current root. | Missing mm/ABI/table or nonzero arg3/4/5: `EINVAL`; output VMA/backing/PTE not writable or invalid: `EFAULT`; `nommu_svm_prepare_write()` errors propagate; success writes root. |
| 02 phys2virt | Unknown arg5 flags, WRITE without CURRENT, or source+size overflow: `EINVAL`; resolver/reverse-lookup errors propagate; missing/ineligible mapping: `ENOENT`; span crossing VMA: `ERANGE`; WRITE request on non-writable VMA: `EACCES`; output conversion/validation/write failure: `EFAULT`. arg3=0 means one byte. | Unknown arg5 flags (including WRITE): `EINVAL`; CURRENT resolution and alias/reverse-lookup errors propagate; missing VMA or native-alias-only VMA: `ENOENT`; span crossing VMA: `ERANGE`; invalid output word/write permission: `EFAULT`, with `nommu_svm_prepare_write()` errors propagated. arg3=0 means one byte. |
| 03 install TLS root | Invalid reserved args, TCB bounds or offset alignment: `EINVAL`; absent/overflowing/misaligned TP-derived slot: `EFAULT`; output write failure: `EFAULT`; success writes root then marks runtime ready. | Invalid reserved args, TCB bounds or offset alignment: `EINVAL`; absent/overflowing/misaligned FS-derived slot: `EFAULT`; invalid output word: `EFAULT`, and `nommu_svm_prepare_write()` errors propagate; success writes root then marks runtime ready. |

The ARM error labels for output writes collapse lower-level ownership/copy
failures to `EFAULT`; UML can expose the `nommu_svm_prepare_write()` errno.
Existing source tests are `arm_svm_usercopy_prctl_test` and
`uml_svm_root_prctl_test`; this audit did not re-run them. These paths establish
implemented dispatch, not a matched libc ABI/runtime pass.

### Fixed donor origin and compatibility gaps

The fixed SVM default commit `fafdf1cccf3ccf09ceb363a3aca1ca0fae93fa51`
defines helper commands 65–75 in `include/uapi/linux/prctl.h`; its
`kernel/svm_prctl.c` dispatches all eleven. SVM carry
`cc652baa0323b8b84401945d2b4411cea4a74c3a` retains those operation contracts
and dispatch cases, moves the declarations to `include/uapi/linux/svm_prctl.h`
and places them in the namespaced 01–0b range. The kernel dispatch diff adds
the SVM exec-era guard; it does not remove a helper. Thus the currently named
01–0b family is donor-backed by SVM, though the numeric command values and
some later contracts differ between generations and must be built from the
matching UAPI.

| Current helper | SVM default | SVM carry | Fixed SWMMU `2555127d` | Initial integration interpretation |
| --- | --- | --- | --- | --- |
| 01–03 | Present as 65–67 | Present as 01–03 | No SVM prctl UAPI/dispatch | SVM behavior required; carry the SWMMU MM backend separately |
| 04–06 | Present as 68–70 | Present as 04–06 | No SVM prctl UAPI/dispatch | SVM behavior required; preserve legacy caller semantics |
| 07–08 | Present as 71–72 | Present as 07–08 | No SVM prctl UAPI/dispatch | SVM behavior required; expanded new contracts need separate compatibility proof |
| 09–0b | Present as 73–75 | Present as 09–0b | No SVM prctl UAPI/dispatch | SVM pin/cycle behavior required where supported by the selected runtime |

The fixed SWMMU source is the software-MM/UML path, not a second producer of
the SVM helper ABI. Its allocation-failure case in
`mm/tests/nommu_swmmu_kunit.c:35–41` is the explicitly deferred T03 test, not
evidence that the SVM helper contracts came from SWMMU.

Two candidate differences are now explicit initial-scope compatibility gaps,
not T-items:

- Old SVM helper05 (old command 69) supports writable region sharing on ARM.
  Candidate `be3b251b` reaches the common request but ARM does not advertise
  `share_regions`, so calls return `EOPNOTSUPP`; UML is the only enabled
  backend. M02/R02 must restore and verify the donor-supported ARM behavior or
  show a reviewed equivalent before initial acceptance.
- Old SVM helper04 (old command 68) accepts a range contained in a managed
  region and promises read-only MPU enforcement plus fork sharing. Candidate
  helper04 currently admits only an exact whole immutable owner. This stricter
  producer/backend contract needs a matched legacy-loader compatibility check;
  it must not be confused with T08, which is the separate new dual-range
  producer ABI. M03/R03 and M04/R04 acceptance remain open until compatibility
  is evidenced.

The exact owner/cookie registry semantics and pin/fork lifecycle also changed
across generations; the source inventory above establishes donor presence,
not semantic equivalence. They remain in the per-helper delta review rather
than being declared complete based on matching option names.

### Helper06/07 call-site and test-source map

The committed uClibc snapshot available locally is
`51424967bf90a40839988333c9abc8a2c70bb244`. The separately reported matching
libc SHA `39a5a73a065229e652989222cbc855839b2b6960` is not present in the local
object database, so this is a caller inventory, not proof of the final matched
kernel/libc pair. The uClibc worktree has 24 tracked/untracked changes; paths
below were read from `git show HEAD:<path>`, not from that mutable worktree.

| Helper | Committed libc callers at `51424967` | Candidate kernel test source at `be3b251b` | Evidence limit |
| --- | --- | --- | --- |
| 06 legacy GOT | `ldso/ldso/svm-relro.c:2219` registry-failure fallback registers MODULE; `ldso/ldso/fdpic/dl-inlines.h:309–313` registers POOL_CHUNK and ignores the syscall result | `arm_svm_legacy_got_test` in `arch/arm/mm/svm_table_test.c`, registered in its KUnit suite; `svm_registry_legacy_registration_test` and `svm_registry_legacy_pool_test` in the common registry suite | Source covers args, identity, idempotency, overlap, pool shape and invalidation. It does not by itself establish that a real FDPIC descriptor pool's mixed pointer/scalar contents are safely rewritten through fork. |
| 07 module registry | `ldso/ldso/svm-relro.c:2190–2193` MODULE cookie; `:2304–2306` and `:2497–2499` typed PA_SLOT; `libc/misc/svm/svm_static_reloc.c:515–518,665–706` static main cookie and typed runs | `arm_svm_registry_test` in the ARM suite; common registry suite has `svm_registry_live_clone_test`, `svm_registry_canonical_typed_clone_test`, `svm_registry_fork_snapshot_test` and `svm_registry_clone_failure_test` | Source covers cookies, typed rows, invalidation and clone paths, but these tests were not run in this audit and do not substitute for a matched loader/runtime test. |

The candidate source has a narrower implementation than its UAPI comment
suggests. In `arch/arm/mm/svm_table.c`, ARM sets `.fork = true` and
`.fork_with_metadata = true`; `svm_fork_enabled()` additionally requires the
parent mm to be runtime-ready. `mm/nommu.c::dup_mmap()` rejects an active SVM
fork if that gate fails, then prepares the child and clones pins, registry,
SHARE and RELRO metadata. `svm_registry_clone()` supports legacy/module rows,
typed PA_SLOT rows and fork-entry declarations, but returns `-EOPNOTSUPP` for
other typed rows. The ARM child hook consumes a cloned entry declaration and
stages frame/signal state; it deliberately does not mark the child runtime
ready. Candidate uClibc helper03 installs the child's L1 TLS/root and marks it
ready after fork. The UAPI comment that live-registration fork is unsupported
therefore conflicts with this source path and the carry UAPI promise. This is
source-level behavior only: no matched donor-scope runtime test was run here,
and helper07 entry ops 6/7 required by the candidate path are T11 because they
are absent from fixed donors. Keep R01/R03 open until the UAPI contract is
reconciled and basic fork is verified without T11.

This advances caller/test-source mapping for 06/07, but M01 stays partial:
the reported libc pin is unavailable here, the working libc changes are not a
reproducible pin, and no test ran during this audit.

### Helper04/05/08/09/0b consumers and evidence map

Consumer paths below are from the same committed uClibc HEAD
`51424967bf90a40839988333c9abc8a2c70bb244` (not the missing reported
`39a5a73a` tested pin). Candidate test names are source inventory only.

| Helper | Consumer evidence | Candidate test-source evidence | Remaining compatibility question |
| --- | --- | --- | --- |
| 04 RELRO | `ldso/ldso/svm-relro.c:1344–1350` sends a PA `[start,end)`; its pass-2 contract is a RELRO subrange (`:1599–1601`) | ARM `arm_svm_relro_seal_test`, `arm_svm_relro_fork_test` | Candidate accepts only an exact whole owner; determine whether the matched producer is expected to succeed for the subrange or take its documented fallback, and compare that with old SVM's contained-range behavior. |
| 05 share-on-fork | `svm-relro.c:1695–1698` registers the full DSO range; failures are explicitly nonfatal and fall back to the old live-r9-only fixup (`:1611–1616`) | UML visibility/clear/split/clone tests in `arch/um/kernel/svm_share_test.c`; no ARM-specific share test source was found | At candidate `be3b251b`, common MM contains `svm_share_clone()` and `svm_share_finish_clone()`, but ARM does not set `share_regions`; helper05 therefore returns `EOPNOTSUPP`. ARM fallback does not repair spilled r9 values, so this narrows fixed-carry donor behavior and remains an initial-scope R02 gap. Enabling the capability bit alone is not accepted without ARM-specific verification of registration, fork visibility, clear and failure cleanup. |
| 08 COW checkpoint | No direct call was found in the audited uClibc HEAD; old runtime consumers are stats readers/checkpoint tests, not a loader prerequisite | UML `uml_svm_cow_checkpoint_stats_test`, plus presplit/rollback gauge tests | Keep global unique-region/high-water semantics; no-op success would not preserve the old measurement interface. |
| 09/0a pin/unpin | `ldso/ldso/dl-tls.c:1024–1027` pins TLS backing; `libpthread/nptl/svm_tcb_pin_bootstrap.c:30–37` records it and `svm_tcb_pin.c:37–39` releases the token | ARM `arm_svm_pin_test`, `arm_svm_pin_capacity_test`; common `svm_pins_clone_test` and `svm_pins_clone_failure_test` | Fixed SVM default implements `svm_pin_dup_mmap()` and calls it from fork. Candidate parent fork is enabled after runtime readiness and source clones pins, but this audit did not run those tests or a matched runtime; UAPI contract and donor-compatible basic-fork path remain open. |
| 0b cycles | uClibc HEAD has no direct cycle helper caller. Existing donor benchmark callers are recorded in HELPER-CONTRACT-CLOSEOUT: `anchor_steady_gate`, `era3_proto_cost_bench`, `svm_cycles_probe2`, `xlat_cost_bench` | ARM `arm_svm_cycles_wrap_test`, `arm_svm_cycles_gap_test`, `arm_svm_cycles_rebase_test`, and `svm_history_cycles_output_test` | Caller compatibility depends on truthful `ENODEV`/`EOVERFLOW`; these KUnit sources were not run in this audit and no hardware timing is asserted. |

This maps producer/test source locations, not pass results. In particular, the
04 fallback and 05 fallback are not equivalent to donor behavior for every
FDPIC fork; 09/0a clone support is source-present but still needs the selected
R03 gate against the final matched libc/kernel pair.

### Helper01–03 consumers and test sources

The same committed uClibc HEAD `51424967` uses helper01 to obtain the L1 root
during ARM bootstrap (`ldso/ldso/arm/dl-startup.h:96–97`,
`libc/sysdeps/linux/arm/crt1.S:213–222`, and `libc/misc/svm/svm_startup.c:43–72,
163–169`). Helper02 is the checked PA-to-VA oracle used throughout
`libc/misc/svm/svm_runtime.c` (for example `:559–562`, `:667–670`,
`:1134–1137`, `:1404–1407`), by FDPIC descriptor lookup
(`ldso/ldso/fdpic/dl-inlines.h:286–288`), and for TLS pin-span address
conversion (`ldso/ldso/dl-tls.c:1016–1022`). The users call with arg5=0, which
preserves the donor default conversion. Helper03 installs the TP-relative
table-root slot both during startup (`svm_startup.c:91–95`) and before fork
(`libc/sysdeps/linux/common/fork.c:41–43`).

Candidate test-source map at `be3b251b`:

- ARM `arm_svm_usercopy_prctl_test` is registered in the table KUnit suite and
  covers valid/malformed root query, invalid output, PA-to-VA full-span and
  output faults, TLS offset/alignment/reserved args, bad TP, successful root
  install and the `svm_runtime_ready` transition.
- UML `uml_svm_root_prctl_test` covers root query, read-only output refusal,
  TLS bounds/reserved args/bad TP/success, PA-to-VA current/legacy conversion,
  invalid flags, short spans, read-only output refusal and no-ABI refusal.
- `tools/testing/selftests/nommu/nommu_svm_runtime.c` contains live startup
  root-query/install and PA-to-VA probes near lines 1902–1997.

This closes source-location mapping for all eleven helper operations at the
candidate/current committed libc checkpoints. It does not close R01/M01:
`39a5a73a` is still unavailable locally, errno lists for nested paths remain
partial, the noted UAPI/clone contradictions are unresolved, and no selected
helper suite or source-matched end-to-end run was executed in these audits.

## 2026-11-02 23:53 JST — Current inverse paired dependency boundary

Kernel `731866075de58558579a08359140c2e7748857eb` publishes explicit PR02 CURRENT; paired context draft is outside active dependency source and actual signal target is pending. Combined17-file libc plus serialization draft links; dependency commits/pins remain unchanged. [Evidence](INTEGRATION-HISTORY.md).


Current follow-up (2026-11-02 23:36 JST): `f899ce4854689a31c105d61ba7369e7327bedb22` adds real unique-region accounting/checkpoint08 after7 UML cases. ARM dispatches eight canonical operations; UML dispatches01/02/03/08. The still-absent global helpers are04/05/06. Complete donor statistics, ARM COW and ABI acceptance remain open. [Evidence](INTEGRATION-HISTORY.md). Earlier audit/follow-ups retain their own frozen source.


Current follow-up (2026-11-02 23:07 JST): kernel `df46c4680a6eda5a7f36a081dcf3133df1c4c592` ports optional0b DWT/no-device capability with4 targeted ARM cases. ARM now dispatches seven canonical family operations; UML retains01/02/03. The still-absent global helper contracts are04/05/06/08. Real hardware timing and full ABI acceptance remain open. [Evidence](INTEGRATION-HISTORY.md). The audit below retains its original frozen source and five-absent historical inventory.


Recorded 2026-11-02. Full integration remains incomplete. This is a source
inventory and documentation audit; it adds no runtime, CI or parent-submodule
acceptance. No builds, tests, CI runs, source changes or parent gitlink changes
were performed by this audit.

The inventory is frozen at published Linux
[`636c88a4d09b31309371fae4aa0201d4002d08ed`](https://github.com/envzhu/svm-private-linux/tree/636c88a4d09b31309371fae4aa0201d4002d08ed),
tree `4f3f7dc8309a112fa3d554e6d94b5587aed69d40`. Later R02/R03/R04 changes
need their own scoped evidence. The most recent implementation slice at this
point is [futex and explicit entry declarations](INTEGRATION-HISTORY.md).

The fixed comparison inputs are SVM default
`fafdf1cccf3ccf09ceb363a3aca1ca0fae93fa51`, carry
`cc652baa0323b8b84401945d2b4411cea4a74c3a`, SWMMU
`2555127db3f852222e205d5c2544731c8503a7d6`, and Linus base
`c339f4010dea8b0d754f84ace70cd1b089878ef8`. Use the normalized donor comparisons
in the [source diff index](INTEGRATION-SOURCE-DIFF-INDEX-2026-11-02.md); raw
cross-generation file counts are not adoption percentages.

## Findings that affect completion

The older long-lived [feature table](FEATURE-ADOPTION-MATRIX.md) says registry,
pin and MPU runtime are unported. That is stale: common registry/pin ownership
and inheritance prerequisites, ARM syscall dispatch, protected ARM bootstrap,
refill and checked transfer paths now exist with scoped tests. A current table
must distinguish these partial adoptions from complete ARM fork/runtime
acceptance. Dated historical observations keep their original meaning.

The eleven canonical donor helpers have different backend availability:

| Operation suffix | ARM source dispatch | UML source dispatch |
| --- | --- | --- |
| Root01, reverse lookup02, TLS installation03 | Present | Present |
| Module registry07, pin09, unpin0a | Present | Absent |
| RELRO04, SHARE05, GOT06, COW checkpoint08, cycles0b | Absent | Absent |

This inventory reads `include/uapi/linux/svm_prctl.h`,
`arch/arm/mm/svm_prctl.c`, `arch/um/kernel/svm_table.c` and the carry donor's
header/dispatcher. Source dispatch does not prove a complete helper contract.
The five absent operations and backend differences need explicit implementation
or an agreed scope disposition. Unsupported success stubs do not satisfy them.
Do not reuse historical helper numbers65–75 in the current upstream namespace.

Carry has18 files under `mm/svm`:16 C translation units, one internal header
and a Makefile. All need an explicit adoption/disposition mapping, although they
are not18 separate features. The six pagetable/revmap/registry/mpu-regions/
lazy-pa/anchor files are byte-identical between fixed default and carry and
must be counted once. Carry still changes nommu/core/COW/demand/fork/sigframe/
stats/pin. In particular, demand-reservation semantics are distinct from
physical MPU refill, and retained signal/SAVE_STACK contracts are distinct from
the internal declared-entry frame preparer.

COW, remote access, fork, MPU refill and signal handling existed in one or both
donor families. Porting them does not establish a capability new relative to
both donors. The [capability-gains record](INTEGRATION-CAPABILITY-GAINS.md)
keeps that separate question explicit.

## Dependency and parent readiness

The fixed parent is
[`46379aecbca8133b283a5aa5e19871d65a8d57bf`](https://github.com/envzhu/svm-private-svm-nommulinux/tree/46379aecbca8133b283a5aa5e19871d65a8d57bf).
It has13 gitlinks: Linux, GCC, binutils, uClibc, Buildroot, ARM bootwrapper,
libffi, OpenBLAS, embench, ABI-AA, FDPIC-doc, CMSIS and FSP. Include all13 in
the final reproducibility manifest, with documentation and board inputs clearly
identified by role. No current ACL or fresh recursive-clone proof is claimed.

The parent Linux gitlink is still carrycc652baa. The provisional integrated
source is now published in private `envzhu/svm-private-linux` on
`svm-integration-7.4`, so the old `thehajime/linux-private` proposal for
`linux-uml` is obsolete. [The parent plan](PARENT-SUBMODULE-PLAN.md) must use
the published repository while leaving final path/SHA choices open.

The parent uClibc pin remains donor
`2dacda89021f9633f04378dda4ff001b685801bd`. Local committed startup fixes
`51424967bf90a40839988333c9abc8a2c70bb244` and a further uncommitted three-file
entry-declaration patch are unpushed. Local static and dynamic declaration
probes each pass9/9 within the [recorded limits](INTEGRATION-HISTORY.md):
the dynamic test uses a test-only export shim, and legacy diagnostics and
baseline SVM-off ldso errors remain. These tests do not create a reachable final
dependency pin or establish full native/shared/current-header Buildroot support.
Final publication authorization and source review remain prerequisites.

The existing SDK manifest records carry kernelcc652baa and donor libc2dacda89;
the minimal configuration names kernel7.3. Preserve it as a comparison-control
manifest. Create a distinct final integrated manifest identifying the kernel,
installed UAPI digest, matching plugin, compiler/libgcc/binutils/libc source,
configurations and target runtime outputs.

### Current workspace dependency inventory — initial 17:37, extended 17:44 JST

This is a read-only snapshot of the parent workspace, not a proposed final pin.
It clarifies which source trees can currently reproduce the reported tests.

| Component | Current source state | Reproducibility status |
| --- | --- | --- |
| Parent `linux-private` | `652a54e3c9570fa6dbb9443d73b1daea884e0a04`; dirty and 3 commits ahead of its tracking ref | Not the final integrated kernel; `git cat-file` in this repository cannot resolve candidate `be3b251b6216dd242c7a4935b86bd645c34b13cf`. |
| SVM kernel checkout | `ef3db2070c8565733bc8b657053960b7e56036b6` on `fumiagent/svm/2026-10-v7.3`, clean | Donor/control checkout, not the candidate or tested final kernel. |
| uClibc | committed HEAD `51424967bf90a40839988333c9abc8a2c70bb244`, 24 tracked/untracked changes | Mutable worktree; producer/runtime results cannot be assigned to a commit. Reported test SHA `39a5a73a065229e652989222cbc855839b2b6960` still fails `git cat-file -e` in this clone. |
| GCC/libgcc | HEAD `f95d8fa83212a47092943cd421a01de6fb3cb1c1`, 2 modified tracked files | Mutable producer/toolchain source; no final tested pin. |
| Buildroot | HEAD `d2e171b1f0dc2960ad0ddd634c99cfe25f2faba6`, clean | Source is available, but this alone does not identify the kernel/libc/toolchain image tuple used by each reported runtime. |
| binutils | HEAD `40b870df56afbf40a90584c9d02b2bbf21949ff9`, clean | Source is available; no final integrated tuple is recorded. |
| SVM aports overlay | No clone of `thehajime/aports-svm-private` in the workspace. The general `/home/tazaki/work/nabla-linux/aports` checkout is `3c733559ada7f6b99dd4044a08b0df94dddcf641` on `master`, with two untracked Docker files; reported private recipe/workflow objects are absent there. | General Alpine `aports` is not the source-matched SVM package overlay or Release. Do not use it as the final module pin. |
| musl | `/home/tazaki/work/nabla-linux/musl-libc` is `514073f681522ea8d80b4a6b955bc4fbee9f608b` from `nabla-containers/musl-libc`, detached with an untracked build directory. | Separate Nabla musl control, not a source-matched SVM musl pin. |
| LTP | `/home/tazaki/work/ltp` is `58f48a477f966e20c39927fc2718415f84307d60` on `fix-nommu`, with 32 changed/untracked paths. Reported LTP SHA `1bb350a1cd55501173e33f1836a674494f2cb48b` is absent from its object database. | A relevant checkout exists, but this dirty tree is not the reported immutable integration pin. |
| Generic Buildroot control | `/home/tazaki/work/buildroot` is `aba62b43fb940a71a94fb6e33da6ee5a543b0f5a` on `master`, with 8 changed/untracked paths. | Separate mutable control from the clean SVM Buildroot checkout at `d2e171b1`; neither alone proves the final tested tuple. |

Therefore M01/R01 and R05 remain open: relevant generic checkouts exist, but
no complete immutable kernel/uClibc/GCC/binutils/Buildroot or UML
aports/musl/LTP tuple proves the reported test results. Preserve all dirty
worktrees; prepare clean pinned source copies only as part of their ordered
implementation gates.

Private aports has distinct recipe and workflow identities: recipe action
`50d18161d7f9578492f2d9b35b7a6c8acba71265`, and locally observed workflow HEAD
`3392df3489eb5a48ad9ff40e7862c4306a46c721`. The historical/control recipe snapshot
`1ddf657430c2ac00dbf362dbb429f8e2b8411021` retains its separate role. None is
automatically the final parent pin. Final producer evidence must bind source,
recipe, plugin/toolchain, UAPI, signed payload and consumer. LTP source
`1bb350a1cd55501173e33f1836a674494f2cb48b` remains distinct from private licensed
inputs `10f58bcd5e13b2c9848fa0119222b4c987a11470`; the separate LTP build-separation
task remains the preparation path.

### 2026-11-04 source-pin reachability recheck

A read-only search checked the reported libc commit prefix
`39a5a73a` against all 106 top-level `/tmp/svm-*` Git repositories available
to this task. None contains a commit matching that prefix. The candidate kernel
commit `be3b251b6216dd242c7a4935b86bd645c34b13cf` is present in the shared
kernel object database, but it remains a candidate rather than the final tested
pin. This does not identify a replacement libc revision or prove a matched
kernel/libc pair. R01/M01 therefore remains partial; no source was changed and
no build or test was run in this reachability check.

### 2026-11-04 uClibc publication branch inventory

Read-only Git inspection of `envzhu/svm-private-uclibc-ng` found
`svm-integration-7.4` at `94e3eb2dfc15cb53ece8423c7317e276895cc63b`
(tree `829a01e326f569d13adab86a5c54333d6af9b996`). It is a committed uClibc
source tree containing the SVM loader/RELRO implementation, FDPIC function
descriptor arena and loader-lock sources, runtime and fork-synchronization
sources, ARM fork entry ABI checker, and checker tests. It has no integration
dashboard, collaboration log, or handoff files. The branch descends from the
local `0ffb5343` libc stage and adds 12 commits after that stage; the published
HEAD is a usable immutable source pin for the already-scoped R04 capacity/retry
evidence. The separately reported `39a5a73a065229e652989222cbc855839b2b6960`
is not present in the fetched branch history, so this does not identify the
source used by the earlier report or establish a matched kernel/libc test pair.
The existing local uClibc candidate worktree remains dirty and was not changed
by this inspection. R01/M01 stays partial; no build or test was run.

#### Direct helper producers at published uClibc `94e3eb2`

This supplements the earlier caller map frozen at `51424967`; it is a source
inventory of the immutable published tree, not a runtime result. The SVM
command definitions are consumed from the selected kernel headers rather than
defined as a separate uClibc UAPI copy.

| Helper | Direct producer/call sites at `94e3eb2` | Coverage boundary |
| --- | --- | --- |
| 01 table root | `ldso/ldso/arm/dl-startup.h:96–97`; `ldso/ldso/fdpic/dl-inlines.h:389`; `libc/misc/svm/svm_startup.c:49,181`; `libc/sysdeps/linux/common/fork.c:162` | Startup and fork paths query the root; source presence does not prove the selected kernel header/runtime pair. |
| 02 phys2virt | `ldso/include/dl-temp-map.h:30`; `ldso/ldso/dl-elf.c:137`; `ldso/ldso/dl-tls.c:1017`; `ldso/ldso/fdpic/dl-inlines.h:248,439`; `ldso/ldso/svm-relro.c:310`; `libc/misc/svm/svm_runtime.c`; `libpthread/nptl/allocatestack.c:178,190`; `libpthread/nptl/pthread_create.c:241`; `libpthread/nptl/svm_tcb_pin_bootstrap.c:23` | Used for loader mappings, TLS/stack validation and runtime translation; caller-specific flags and backend errno compatibility remain to be paired. |
| 03 install TLS root | `libc/misc/svm/svm_startup.c:98`; `libc/sysdeps/linux/common/fork.c:45`; `libc/misc/svm/svm_fork_sync.c:212` | Startup/child lifecycle callers exist; no matched runtime gate is inferred here. |
| 04 register RELRO | `ldso/ldso/svm-relro.c:1341–1343,1509` | Published producer uses a single start/end request; old donor range compatibility remains open and T08 is a separate new ABI. |
| 05 share region | `ldso/ldso/svm-relro.c:1709` | Loader has a share-on-fork producer; candidate ARM backend still refuses this donor-supported operation. |
| 06 register legacy GOT | `ldso/ldso/svm-relro.c:2232–2234` | Legacy fallback producer exists alongside helper07 registrations. |
| 07 module registry | `ldso/ldso/fdpic/dl-inlines.h:472`; `ldso/ldso/svm-relro.c:2204,2329,2403,2609`; `libc/misc/svm/svm_static_reloc.c:522,671,701,733` | Module, typed PA-slot and entry registration producers exist. No direct unregister syscall is needed for final DSO close in the candidate path: final `dlclose` unmaps PT_LOADs and kernel unmap invalidation retires overlapping rows/cookies. Entry ops 6/7 remain T11. Source path is mapped; end-to-end dlclose/exec runtime is not verified. |
| 08 COW checkpoint | No direct call found in the searched loader/libc paths | This is a stats/checkpoint helper; absence of a uClibc caller is not evidence of an ABI regression. |
| 09 pin span | `ldso/ldso/dl-tls.c:1025`; `ldso/ldso/fdpic/svm-loader-lock.c:70`; `libpthread/nptl/svm_tcb_pin_bootstrap.c:31` | TLS and loader-lock backing pins are produced; exact kernel pin ownership and fork/exec lifecycle remain open. |
| 0a unpin span | `libpthread/nptl/svm_tcb_pin.c:38` | TCB pin release caller exists; no loader-lock unpin call was found in this source search. |
| 0b cycles | No direct call found in the searched loader/libc paths | Existing benchmark/probe callers are outside uClibc; no direct libc caller is required by this inventory. |

The published branch includes focused ARM fork ABI checker tests at
`libc/sysdeps/linux/arm/tests/svm_fork_abi_check_current_test.py` and
`svm_fork_abi_check_test.sh`, plus entry-frame checker scripts. These validate
source/assembly ABI shape, not the helper contracts above. Previously recorded
R04 capacity/retry tests remain narrowly scoped. No tests were run in this
caller inventory.

#### Helper07 DSO-close and mm-lifetime cleanup path

The lack of an explicit libc unregister call is covered in source by the
unmapping lifecycle. At uClibc `94e3eb2`, final `do_dlclose()` calls
`DL_LIB_UNMAP()` after the module usage count reaches zero
(`ldso/libdl/libdl.c:1000–1007,1121–1132`). The FDPIC/SVM macro reaches
`__dl_loadaddr_unmap_unlocked()`, which releases its function-descriptor holders
and issues `munmap` for the canonical PT_LOAD spans
(`ldso/ldso/fdpic/dl-sysdep.h:113–119`,
`ldso/ldso/fdpic/dl-inlines.h:183–284`). In kernel candidate `be3b251b`, the
NoMMU unmap path calls `svm_vma_unmap()` (`mm/nommu.c:1347,1602,1640,1722,1767`);
`mm/svm/mapping.c:802–815` calls `svm_pagetable_unmap_range()`, and each page
unmap invalidates registry rows (`mm/svm/pagetable.c:379–402`). The invalidation
releases overlapping module cookies and removes associated typed and entry rows
(`mm/svm/registry.c:977–1024`). For whole-mm teardown,
`kernel/fork.c:728–746` calls ARM `destroy_context()`; that destroys the SVM
page table and its registry (`arch/arm/include/asm/mmu_context.h:167–175`,
`arch/arm/mm/svm_table.c:165–171`, `mm/svm/pagetable.c:126–145`).

Kernel source tests include `svm_registry_legacy_registration_test`
(`mm/svm/registry.c:1955–2019`), which checks module-cookie invalidation via
`svm_pagetable_unmap()`, and `svm_registry_entry_lifecycle_test`
(`mm/svm/registry.c:2728–2774`), which exercises explicit entry unregister and
registry invalidation. These source cases were not run here and do not prove a
real uClibc `dlclose` or repeated `exec` runtime. Therefore the source lifecycle
path is present, while runtime
cleanup verification remains open under R03/R06. This does not change T11:
candidate entry operations 6/7 are still absent from fixed donors.

## Fixed SVM carry fork ABI comparison — 2026-11-04

The donor provenance is the SVM SDK superproject
`ef3db2070c8565733bc8b657053960b7e56036b6`, not a kernel commit. Its
`.gitmodules` plus tree pin the fixed ARM carry kernel at
`linux=cc652baa0323b8b84401945d2b4411cea4a74c3a` and uClibc at
`uclibc-ng=2dacda89021f9633f04378dda4ff001b685801bd`.

The fixed carry pair's basic fork path does not use candidate helper07 entry
operations 6/7:

- The fixed kernel calls `svm_fork_precheck()` before `copy_mm()` in
  `kernel/fork.c:2395–2402`. ARM `process.c:848–895` repairs the child using
  the known uClibc fork stub and ABI-defined stack slots; frame and signal
  state handling is in `arch/arm/kernel/svm-fork-arm.c`.
- Fixed uClibc provides the ABI-locked stub in
  `libc/sysdeps/linux/arm/svm_fork_entry.S:1–40`, checks its frame layout at
  build time, and calls the existing TLS-root helper in
  `libc/sysdeps/linux/common/fork.c:30–50`. Its pinned kernel UAPI defines
  registry ops 1–5 only; the fixed libc source contains no
  `REGISTER_ENTRY`/`UNREGISTER_ENTRY` producer.
- Candidate kernel `be3b251b` instead calls `svm_registry_fork_entry()` from
  `arm_svm_fork_prepare_child()` and fails child preparation when no cloned
  entry declaration exists. Candidate UAPI adds ops 6/7, and published libc
  `94e3eb2` produces them. Those candidate-only operations are T11 by the
  agreed policy.
- In published libc `94e3eb2`, static and dynamic registration failures are
  recorded in `__svm_fork_entry_status` by
  `libc/misc/svm/svm_static_reloc.c:824–831,862–889`; loader failures are
  described as nonfatal in `ldso/ldso/svm-relro.c:2288–2290`. The fork caller
  does not read that status before issuing the syscall. Registration failure
  itself therefore does not block the published libc fork call. Its fixed
  stub may still be handled by the old kernel's ABI path, but that pair was not
  run. With the fixed libc and candidate kernel, `svm_registry_fork_entry()`
  returns `-ENOENT`; `copy_thread()` propagates that error and `kernel/fork.c`
  aborts the child. This direction is source-derived; neither matched runtime
  pair was run.

This establishes a source-level initial-scope compatibility gap: candidate
fork must retain the fixed donor's basic fork contract without requiring T11.
It is not only missing runtime evidence. The report does not claim that the
candidate behavior has passed or that the fixed frame-walk implementation can
be transplanted unchanged into the new common-MM design. No build or test was
run in this source comparison. R03 remains open until a donor-compatible path,
minimum failure rollback and child readiness are verified on a matched pair.

## Bounded R01 completion checklist

| Work ID | Concrete completion evidence |
| --- | --- |
| R01.01 Current table | Every feature has an authoritative adopted/partial/deferred/out-of-scope row, source locations and owner gate; historical checkpoints remain scoped. |
| R01.02 Runtime inventory | Every carry runtime file maps to common MM, architecture implementation or an explicit disposition; demand, anchor/signal, sharing/GOT and statistics are not silently omitted. |
| R01.03 Helper contracts | Eleven-helper era/backend/ownership/errno matrix and focused test references; resolve the five absent operations and registry/pin backend differences. |
| R01.04 Libc dependency | Reviewed immutable reachable libc commit matching the final loader/static/shared tests and eventual parent pin. |
| R01.05 Integrated SDK | Distinct final-source UAPI/plugin/toolchain/libc/config manifest and accepted target matrix; preserve carry controls. |
| R01.06 Producer provenance | Distinct source/recipe/workflow/payload identities and final producer-to-consumer evidence. |
| R01.07 Parent readiness | All13 existing gitlinks and proposed additions inventoried; final fixed pins, repository access and fresh recursive clone checked in the ordered closeout. |
| R01.08 Review/references | Preserve donor/base/final references, final dependency diffs and code/document tree equivalence before any authorized history rewrite. |

Inventory and documentation can advance alongside R02/R03/R04 without full CI.
Long KUnit/LTP/benchmark runs remain deferred under R06 priority. All seven
integration acceptance gates remain open. The user-requested order is complete
integration and issue #4, then the final document-link list, then parent
UML/aports/LTP submodules. This audit changes none of those gates or ordering.

Prepared with assistance from OpenAI Codex.

## 2026-11-05 07:31 JST — fixed donor libc pin lookup and helper 01–03

Read-only M01 follow-up against the fixed SVM carry inputs. The SVM SDK
superproject `ef3db2070c8565733bc8b657053960b7e56036b6` points to carry kernel
`cc652baa0323b8b84401945d2b4411cea4a74c3a` and donor uClibc
`2dacda89021f9633f04378dda4ff001b685801bd`. The donor uClibc commit is present
in the related local repository and its committed sources were read directly.

The reported tested uClibc SHA
`39a5a73a065229e652989222cbc855839b2b6960` was queried read-only in
`envzhu/svm-private-uclibc-ng`; GitHub returned HTTP 422, “No commit found for
SHA”. This confirms that the exact reported pin is not resolvable through that
repository API. It does not make the fixed donor SHA a substitute for the
reported tested libc pair.

Fixed donor caller anchors include helper 01 at
`ldso/ldso/arm/dl-startup.h:96–97` and
`libc/misc/svm/svm_startup.c:43–72,163–169`; helper 02 at
`ldso/ldso/dl-tls.c:1017` and multiple checked conversions in
`libc/misc/svm/svm_runtime.c`; helper 03 at
`libc/misc/svm/svm_startup.c:91–95` and
`libc/sysdeps/linux/common/fork.c:41–43`. Carry UAPI values 01–0b and legacy
compatibility values 65–75 are defined in
`include/uapi/linux/svm_prctl.h` at `cc652baa`.

This is source and repository-availability evidence only: no build or runtime
test was run for this follow-up. It narrows the M01 caller map to a fixed donor
source, but does not close the all-helper errno matrix or establish a
source-matched final kernel/libc/toolchain tuple. R01/M01 remains partial.

## 2026-11-05 — checked-out integration parent source inventory

The active kernel worktree is at `652a54e3c9570fa6dbb9443d73b1daea884e0a04`
(`codex/svm-integration-7.4`). A source-only scan of this exact tree found:

- `include/uapi/linux/svm_prctl.h` declares helpers 01–03 only.
- `kernel/sys.c:2551–2552` routes SVM prctl requests to
  `arch_svm_prctl()`. The only definition found in this tree is UML's
  `arch/um/kernel/svm_table.c:230–290`, which handles helpers 01–03.
- `arch/um/kernel/svm_table_test.c:127–241` contains
  `uml_svm_root_prctl_test`, with assertions for helpers 01–03, invalid
  arguments and writable-output failures. This is test-source evidence only.
- No ARM `arch_svm_prctl()` definition, helper 04–0b UAPI declarations, or
  matching handler/test source was found in this checked-out tree.
- Candidate commit `be3b251b`, used by earlier candidate-specific source and
  test notes, is not present in this parent repository's object database. It
  was subsequently located in a separate local integration worktree. Test-only
  commit `ff804d4c` is its direct child, but is not an ancestor of that
  worktree's current `a3301a6d` HEAD. Therefore the reported 153/153 result for
  `be3b251b` plus `ff804d4c` is not evidence for parent HEAD `652a54e3` or the
  current separate worktree HEAD.
- A read-only scan of fixed carry `cc652baa` found no direct `PR_SVM_*`
  references in `tools/testing` or kernel test/KUnit sources. The donor
  source therefore does not supply helper-specific test results to bind;
  integration verification of these existing operations remains required
  under R06. Current `652a54e3` source has UML KUnit assertions for 01–03
  only, and no result was run or inferred from those assertions.

No build or test was run for this inventory. This records a difference between
the active parent worktree and the separately described candidate; it does not
change the agreed order. M01/R01 remains partial until each adopted helper's
caller, errno contract, test source/result and immutable source pins are
matched.

## 2026-11-05 — candidate evidence boundary correction

To avoid repeating broad source searches, use the existing integration
worktree's candidate evidence only at its exact commit boundary: kernel
`be3b251b6216dd242c7a4935b86bd645c34b13cf`, plus test-only child
`ff804d4c1dc30d737b98714857a5a06360bcb5c1`. The test commit is not in the
current worktree HEAD `a3301a6d017bbeca492864bfc416c4fe942a2e4b`; its reported
153/153 KUnit result remains historical evidence for that exact source pair.
The fixed donor dependency pin for M01 is uClibc `2dacda89021f9633f04378dda4ff001b685801bd`
with kernel `cc652baa0323b8b84401945d2b4411cea4a74c3a`. The separately reported
`39a5a73a` test pin is not needed to describe donor ABI and will not block
starting a fresh source-matched integration build. Final runtime pins remain
an M04/M05 acceptance item. No build or test was run in this documentation
update.
