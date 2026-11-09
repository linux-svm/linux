# R04 libgcc context producer and inherited-consumer boundary

## 2026-11-02 23:53 JST — Follow-up to frozen producer-only evidence

The report below retains its original producer-only source and schema. Subsequent local release10/no-anchor8 actual ARM proofs are applied: release uses retained canonical mapping/full guard extent; no-anchor selectors now expose existing bounds macros. Earlier no-anchor warnings/release failure below describe that older baseline. GCC now has one local file (+27/-13), no commit/push. Kernel `731866075de58558579a08359140c2e7748857eb` adds CURRENT=1; a separate paired draft stores context2/3 canonically with typed materialization, but is not yet active or target-verified. Do not infer live-context/signal/fork completion. [Evidence](INTEGRATION-HISTORY.md).


GCC source f95d8fa83212a47092943cd421a01de6fb3cb1c1 now has the reviewed local
make/reset correction (+15/-9 in generic-morestack.c); no commit/push or complete
compiler rebuild. Public context remains ten opaque words. Make/reset return
current physical usable extents; internal segment/initial tokens stay canonical.

The actual full-TU ARM producer fixture passes8/8 after3 expected before failures.
Native/initial controls and both growth directions pass actual-function host
checks; anchor/native full ARM objects compile0 diagnostics. Known no-anchor
helper warnings remain separate. Tests do not activate saved contexts or fork.

| Word | Producer / storage meaning | Consumer boundary |
| --- | --- | --- |
|0,1 segment tokens | Canonical segment identities | Normalize canonical token directly once |
|2 CURRENT_STACK | getcontext's current physical local marker; make/reset NULL | find_context treats it as live SP; inherited source versus fresh current PA has no capture epoch |
|3 STACK_GUARD | Actual current physical guard, including corrected make/reset | setcontext installs it; copied inherited guard requires known-source staging, not blanket reinterpretation |
|4 INITIAL_SP | Canonical initial-stack token or NULL | Existing reset/find path materializes token directly |
|5,6 and reserved | Length, flags, unused words | Not pointer candidates |

Explicit PR02 is history-first for declared inherited source PA. Current native
PA or canonical tokens must not be fed back through that interpretation. A
blanket scan of all context words or every at-use guard can misidentify a fresh
PA that numerically collides with historical backing. A complete producer/
consumer canonical-storage adaptation or authoritative inheritance staging needs
its own compatibility proof; this producer correction adds no new protocol.

The producer target's initial releasecontext attempt separately reproduced
physical munmap EINVAL/abort. Producer-only tests retain known canonical cleanup;
release repair is underway. Machine ucontext/jmp/signal schemas, abandoned-frame
lifetime and public iterators are separate from these ten words. No full saved-
context, native-kernel runtime, private-mm fork or readiness claim.

Local evidence: /tmp/r04-libgcc-context-next and /tmp/r04-libgcc-context-target.
The exact frozen patch is27eb7b7883fc75faed691d4256ab0f7cde8a7dae95281b3f146821a61ff20275.
Raw logs/maps/configs/objects/patches stay local. Human review/DCO remain required.
Prepared with assistance from OpenAI Codex.
