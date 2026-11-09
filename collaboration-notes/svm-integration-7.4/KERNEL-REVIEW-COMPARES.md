# Kernel integration review compares

2026-11-02 追加: [統合元ごとの固定差分一覧](INTEGRATION-SOURCE-DIFF-INDEX-2026-11-02.md)に、SWMMU/default/carry/旧CIと現行Linuxの祖先→固定点比較を集約。後の履歴整理用に `96f178bc` の原SHAを保持する。

2026-10-29. All links point inside the PRIVATE thehajime/linux-private repository.

## Before remaining-work implementation (immutable)

- Upstream base: `c339f4010dea8b0d754f84ace70cd1b089878ef8`.
- Before-work snapshot: `4e41b5ab461a520d68c8bb75a8dd57624c701a83`.
- [Upstream → before remaining work](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...4e41b5ab461a520d68c8bb75a8dd57624c701a83).
- GitHub compare API verified merge base equals the upstream base:40 commits,127 files. Local diff:11,857 insertions,141 deletions. Includes kernel, documentation, tests and CI; use file filtering to focus mm/ or arch/.
- This snapshot remains fixed while implementation continues.

## After implementation

Pending. At each completed implementation stage, record the exact tested HEAD and provide both:
1. upstream base → tested HEAD (the entire integration delta);
2. before-work snapshot → tested HEAD (changes from this request).

The final pair must use immutable full SHAs. Do not call an intermediate CI-only stage completion of all remaining integration work.

## Scope accepted with this request

Proceed with the recorded remaining work and port the old SWMMU full CI. For ARM SVM, implement first the tests that can run with the current ARM rootfs. Keep unsupported or not-yet-integrated tests explicitly pending/skipped with reasons; a carry-kernel runtime control is separate from execution on the integrated kernel. Keep all derived sources, binaries and CI private. Legacy publishing workflows remain disabled.

## Intermediate stage: common VMA split and regression expansion

- Source: `c422e328155c84be03e2596017e02c282a5d124b` (2026-10-29 23:45 JST).
- [Upstream → this stage](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...c422e328155c84be03e2596017e02c282a5d124b). API confirms merge base is the upstream base:50 commits/130 files.
- [Before remaining work → this stage](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...c422e328155c84be03e2596017e02c282a5d124b). API confirms the original snapshot as merge base:10 commits/14 files.
- Functional commit `1dbd079e4a20`: shared MMU/NOMMU VMA split transaction; arch code remains outside mm/svm. Contract tests precede it at `44453bbc63c9`.
- Local verified:33 ASan/UBSan VMA tests; MMU,plain NOMMU,ARM32 SVM object builds; UML SVM979pass/63skip +14 mapping checks;9 musl programs/22TAP checks. Private full-config regression [40894339609](https://github.com/thehajime/linux-private/actions/runs/40894339609) is running. This stage does not certify the whole remaining-work list or old application/LTP/network/performance CI.
- Parent dependency changes are separate: [ef3db2070c8565733bc8b657053960b7e56036b6 → 46379aecbca8133b283a5aa5e19871d65a8d57bf](https://github.com/envzhu/svm-private-svm-nommulinux/compare/ef3db2070c8565733bc8b657053960b7e56036b6...46379aecbca8133b283a5aa5e19871d65a8d57bf). Nine private submodule URLs fixed; GCC pinned to tested f95d8fa83212a47092943cd421a01de6fb3cb1c1. Linux gitlink remains the carry donor pending integrated ARM runtime.

## Intermediate stage: inherited UML runtime tests

2026-10-30 00:01 JST, `1a67ef19a72b1fd68c1977dd9cfa68b0e8782ecf`.

- [Upstream → stage](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...1a67ef19a72b1fd68c1977dd9cfa68b0e8782ecf) (API merge base verified,52commits/139files).
- [Before remaining work → stage](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...1a67ef19a72b1fd68c1977dd9cfa68b0e8782ecf).
- Local12programs40pass/1skip; private focused CI40897175309 running. All remaining work is not complete. [Stage record](INTEGRATION-HISTORY.md).

## Intermediate stage: SAS native syscall prefix fix

2026-10-30 00:20 JST, `f1d8fba709aebf7c5bda83e3023587bf00b12c70`.

- [Upstream → stage](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...f1d8fba709aebf7c5bda83e3023587bf00b12c70).
- [Before remaining work → stage](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...f1d8fba709aebf7c5bda83e3023587bf00b12c70).
- Native 32MiB reproducer fails before/passes after, including512 executable pages. Local979/63+mapping14+native2+userspace40/1 pass. New private matrix40899938515 running; older12program CI40897175309 succeeded. [Evidence and scope](INTEGRATION-HISTORY.md).

2026-10-30 00:40 JST追記: 上記 f1d8fba709ae の [private matrix40899938515](https://github.com/thehajime/linux-private/actions/runs/40899938515) が全ジョブSUCCESS。工程の固定compareは同じSHAを維持。全config/アプリ等の後続は継続中。

## Intermediate stage: optimized userspace and installed-rootfs CI

- Source: `6b80b8c275a7de28256ec91db38b6a6eec334bd7`.
- [Upstream → this stage](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...6b80b8c275a7de28256ec91db38b6a6eec334bd7). GitHub API verifies upstream merge base:59 commits/152 files.
- [Before remaining work → this stage](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...6b80b8c275a7de28256ec91db38b6a6eec334bd7).
- Local: fresh musl signed APK6;26 variants/118pass/1skip, including before/after child-stack regression. [Private full CI40913526346](https://github.com/thehajime/linux-private/actions/runs/40913526346) is running. BusyBox guest gate is under validation; this is not the final after-all-remaining-work compare.

## Intermediate stage: aggregate copy and physical-backing coherence

- Source `3f9a3459de12472799c97ee9c2e7db052ef21b99`.
- [Upstream → this stage](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...3f9a3459de12472799c97ee9c2e7db052ef21b99), verified upstream merge-base,62 commits/156 files.
- [Before remaining work → this stage](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...3f9a3459de12472799c97ee9c2e7db052ef21b99).
- [Evidence and limitations](INTEGRATION-HISTORY.md). Local34variant158pass/1skip,installed system6,syscall modes28,core979/63+14+2;latest focused CI40920461187 running. All remaining-work completion still pending.

## CI confirmation of the 3f9 snapshot

[40920461187](https://github.com/thehajime/linux-private/actions/runs/40920461187) SUCCESS validates the existing immutable3f9 pair with fresh kernel/core,34variants158pass1skip,installed signed rootfs and actual seccomp/zpoline opcode gates28. Separate6b80 run40913526346 completed every24×6KUnit configuration plus GCC/ARM/core/Alpine. [Evidence](INTEGRATION-HISTORY.md). Later va_copy/LTP work remains under validation; final after-all-remaining-work compare is still pending.


## 2026-10-30 03:35 JST — VA VMA / backing stage

Source `8f49935ecceeb94821e9be51f89e9f66bd6de8fb`; API verified upstream merge base,65 commits/165 files. [Upstream → this stage](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...8f49935ecceeb94821e9be51f89e9f66bd6de8fb), [before remaining work → this stage](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...8f49935ecceeb94821e9be51f89e9f66bd6de8fb). Local gate and first DMA-fence failure retained in [stage record](INTEGRATION-HISTORY.md). Fresh all-configs CI40931819299 running. Final compare after all remaining work is still pending.


## 2026-10-30 03:53 JST — fresh focused CI validated

[ecc8 upstream compare](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...ecc8ead833fec7f0844b45f1b67628ca6c651288) is validated by successful40930006757 (42program198/1, signed installed system, actual mode28, fresh LTP102). [Current42c0 compare](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...42c0b57e38e8bc2870d6ddfc5cee6bb4eab95b42) has verified merge base,67 commits/165 files; its full CI40933666585 is running. It includes the non-SVM stub build fix after40931819299 failed. Final all-remaining-work compare is pending.


## 2026-10-30 04:06 JST — non-SVM runtime controls

Source229115b23f570820632fbdafb21a24024710fe19 adds private control CI and its dispatch gateway; kernel functionality is unchanged from42c0. [Upstream compare](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...229115b23f570820632fbdafb21a24024710fe19), [before-work to current](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...229115b23f570820632fbdafb21a24024710fe19). Five fresh kernels/eight minimal-system control modes pass locally; fresh controls CI40936952357 running. Superseded40931819299 was cancelled after retaining known failure/partial evidence; current42c0 full40933666585 continues. Final all-remaining-work compare remains pending.


## 2026-10-30 04:31 JST — shared MMU/SVM range unmap

Source e24de54bcf2a69cca293f67aec762ddaade72bbf. [Upstream to this stage](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...e24de54bcf2a69cca293f67aec762ddaade72bbf), [before remaining work to this stage](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...e24de54bcf2a69cca293f67aec762ddaade72bbf). Most mm/vma.c deletion and mm/vma_range.c addition is code relocation; original debug assertions are preserved. Local before/after case16, MMU33/system12 and ARM compile pass; fresh full CI40940475216 running. Final compare after all remaining work is pending.


## Intermediate stage: fixed replacement and native VA bounds — 2026-10-30 05:05 JST

- Source `f74a979aaf02d4e631a6a74cf477d852ae9e01fa`.
- [Upstream → this stage](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...f74a979aaf02d4e631a6a74cf477d852ae9e01fa). API verified same upstream merge base,73commits/171files.
- [Before remaining work → this stage](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...f74a979aaf02d4e631a6a74cf477d852ae9e01fa).
- Local core980pass/63skip,guest17/native2,ARM32 storage11,MMU VMA33. [Evidence and limits](INTEGRATION-HISTORY.md). Fresh focused40945449559 pending. Final remaining-work comparison remains pending.


## Intermediate stage: file-backed VMA split — 2026-10-30 05:12 JST

- Source `6094f871134ade3a3079279837b360885642a732`.
- [Upstream → this stage](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...6094f871134ade3a3079279837b360885642a732). API verified same upstream merge-base,74commits/171files.
- [Before remaining work → this stage](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...6094f871134ade3a3079279837b360885642a732).
- Local980pass/63skip,guest20/native2,VMA33,ARM/plain object build. [Evidence/limits](INTEGRATION-HISTORY.md). Fresh kernel-core40946744170 pending. Final all-work compare still pending.


## Intermediate stage: anonymous backing growth — 2026-10-30 05:24 JST

- Source `258effc9a47b9a440a323b64ab50526c42fa64bb`.
- [Upstream → this stage](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...258effc9a47b9a440a323b64ab50526c42fa64bb). Same upstream merge-base verified,75commits/171files.
- [Before remaining work → this stage](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...258effc9a47b9a440a323b64ab50526c42fa64bb).
- [Evidence/limits](INTEGRATION-HISTORY.md): local981/63,guest21/native2,ARM32 storage11,plain build. Fresh core40948398736 pending. Full all-configs40933666585 succeeded at earlier42c0; not evidence for this latest source. Final pair remains pending.


## Intermediate stage: anonymous VMA move — 2026-10-30 05:35 JST

- Source `c33bea0eb470833f9b1cbc92a05aa09d128848a5`.
- [Upstream → this stage](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...c33bea0eb470833f9b1cbc92a05aa09d128848a5). Same upstream merge-base,76commits/171files.
- [Before remaining work → this stage](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...c33bea0eb470833f9b1cbc92a05aa09d128848a5).
- [Evidence/limits](INTEGRATION-HISTORY.md): local981/63,guest23/native2,ARM/plain objects; latest full40950017428 pending. Not final remaining-work comparison.


## Resumed stages: UML controls and private file VMA move — 2026-10-30

- Source `7edea1e1af458515f47b0377aa2f606eb2f167ac`: [upstream → control stage](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...7edea1e1af458515f47b0377aa2f606eb2f167ac), [before remaining work → control stage](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...7edea1e1af458515f47b0377aa2f606eb2f167ac). Local8conditions194pass/86skip+system48; fresh40961646440 running; style40961733821 success.
- Source `977f714c610207db504e14f0b926ef4fee6872c3`: [upstream → file move](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...977f714c610207db504e14f0b926ef4fee6872c3), [before remaining work → file move](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...977f714c610207db504e14f0b926ef4fee6872c3). API confirmed upstream mergebase,79commits/173files. Local guest24/native2/KUnit981pass63skip; plain/ARM32 object builds. [Evidence/limits](INTEGRATION-HISTORY.md). Fresh core40963203029 running; style40963208547 success. These remain intermediate comparisons; final all-remaining-work pair is pending.


## Ordinary NOMMU mapping controls — 2026-10-30

Source `fef4da041c880a0ac081ff0d427894915110c7b2`. [Upstream → this stage](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...fef4da041c880a0ac081ff0d427894915110c7b2), [before remaining work → this stage](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...fef4da041c880a0ac081ff0d427894915110c7b2). API confirms upstream mergebase,80commits/173files. [Evidence and limits](INTEGRATION-HISTORY.md): retained-kernel local8conditions301pass/91skip+system48; fresh40964254279 pending. Not final all-work comparison.


## 2026-10-30 07:43 JST — 再開後3工程のCI確認

fef4da041c88のfresh controls40964254279は全対象jobSUCCESS（5kernel/8条件、selftests301pass91skip+system48）。style40964259577もSUCCESS。先行7ede controls40961646440のUML194/86+48、977f core40963203029のVMA33/KUnit981/63・guest24/native2/ARMstorage11も成功。977f→fef4のkernel code差分は空で、増えた部分は通常mapping試験のcontrol接続。[最新証跡](INTEGRATION-HISTORY.md) / [MMレビュー案内](KERNEL-MM-REVIEW-GUIDE.md)。R02/R06の一部工程の完了であり、保護/fork/COW/UML aliases、統合ARM user runtime、旧46case suite/SVM GDB/fullLTP/apps/network/perf等の全体完了ではない。


## 2026-10-30 08:52 JST — UML data aliases / protection

`2b6b77f2509e`の共通backing/user-target分離と`6a217b4d0863`のUML per-mm data aliases、VMA protection/usercopy、SVM mprotect/private-file write upgradeを保存。local guest seccomp/zpoline各27/native2、KUnit983pass63skip、MMU VMA33、ARMstorage12、既存42variants198pass1skip、system/mode28、prebuilt LTP102成功。[工程/証跡](INTEGRATION-HISTORY.md)。fresh all-scope40975642487/style40975645859は進行中。先行bc2d full40971628648は別sourceでissue4投稿まで継続確認。

R02はbootstrap/ELF alias化・fork/COW/exec・mprotect grow/merge等、R03 ARM runtime、旧fullLTP/apps/network/benchmark等を継続。共有文書一覧と親repo UML/aports/LTP submodule追加は全体完了後。旧全体workflow棚卸しは10workflow/27job定義（主ci.ymlだけなら16、matrix展開48枠。ただしreusable呼出・条件付き/手動jobを含み同時実行数とは別）、現状3workflow/13定義。

[前段→data alias/protection](https://github.com/thehajime/linux-private/compare/bc2d7e0826ab337297c5ba6f7f4773a92f63eccc...6a217b4d0863df871000ed546b4d596bd0219f22) / [upstream→現保存点](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...6a217b4d0863df871000ed546b4d596bd0219f22)。全体最終afterではない。mm全体は12files +2016/-558（vma移動を含む）。


## 2026-10-30 09:45 JST — bootstrap / eager fork 固定点

- [直前31a→bootstrap6b1a](https://github.com/thehajime/linux-private/compare/31a705d3beab...6b1adb93769963b3e3fe1586e64e7738d89b4583): ELF/stack/preTLS aliasとnative pointer ABI。
- [bootstrap→eager fork695c](https://github.com/thehajime/linux-private/compare/6b1adb93769963b3e3fe1586e64e7738d89b4583...695c6a6a5306f7b12b35379f56acd219b0d5e290): 共通VMA/Maple/PTE複製、private copy/shared backing、libc fork/exec CI。
- [upstream→695c全体](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...695c6a6a5306f7b12b35379f56acd219b0d5e290) のmm限定は12files +2177/-566。local983/63、guest両mode29/native2、ARM12、44variants202/1とprocess4条件各2pass。fresh full aggregate40981580908は継続。[工程](INTEGRATION-HISTORY.md)。lazy COWと全体統合完了の証明ではない。


## 2026-10-30 10:35 JST — 新しい固定compare

- [695c→mprotect growth58eb](https://github.com/thehajime/linux-private/compare/695c6a6a5306f7b12b35379f56acd219b0d5e290...58ebc61c9651): MMU/SVM共通first-VMA range、localVMA34/ARM12/MMU2mode各6。
- [dc349→plugin2ab](https://github.com/thehajime/linux-private/compare/dc349e4140ade2dd9b37508fc6d1d48dfb4b5129...2ab211c93155): global/nested-array BIT_FIELD_REF、fresh44variants214/1。
- [2ab→fence f0f](https://github.com/thehajime/linux-private/compare/2ab211c93155...f0f544c7a4bbe355b90e0c714f3904c9f75c1004): test worker startup completion、MMU875/30・SVM983/63。
- [upstream→f0f](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...f0f544c7a4bbe355b90e0c714f3904c9f75c1004) mm限定は13files +2220/-583。source別fresh結果と制限は[工程記録](INTEGRATION-HISTORY.md)。全体統合は継続中。

## 2026-10-30 23:15 JST — GCC aggregate call store と nginx HTTPS

- [netperf timeout fix 4e66 → plugin fix f855](https://github.com/thehajime/linux-private/compare/4e66b93d5f40788516a9627256a545b4d44003af...f8556fd13a2d26f987c89c0170f7c0f80fd15a59): GIMPLE_CALL の 64-byte 以下 aggregate memory LHS を SVM store path で変換。旧 plugin の無改変 OpenSSL 3.5.9 fault からの修正。checkpatch 0 警告・plugin 再ビルド成功。
- [plugin fix f855 → TLS CI 8a711](https://github.com/thehajime/linux-private/compare/f8556fd13a2d26f987c89c0170f7c0f80fd15a59...8a711f44be2be787ae51f5dec1cadad0314900c7): 固定 nginx/OpenSSL tarball、両 SVM mode の HTTP/HTTPS、issue #4 厳密 gate。local derived SDK の通し試験 PASS、fresh [run 41070111196](https://github.com/thehajime/linux-private/actions/runs/41070111196) は進行中。
- [upstream base → 8a711](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...8a711f44be2be787ae51f5dec1cadad0314900c7) / [着手前 → 8a711](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...8a711f44be2be787ae51f5dec1cadad0314900c7)。現時点の固定比較点であり、R01/R02/R03/R07 と旧 CI 全移植の完了点ではない。
- [先行 iperf3 source 391400d の full CI](https://github.com/thehajime/linux-private/actions/runs/41047432675) と [issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6524955988) は別 SHA の成功証跡。最新 8a711 の fresh 結果へ流用しない。

## 2026-11-01 04:55 JST — ARM不正noteとbulk memoryのfresh固定比較

Source `3c8a1a942caa107e6f3228beabbc64a8f36553d5`。[upstream base→3c8](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...3c8a1a942caa107e6f3228beabbc64a8f36553d5)のlocal merge baseは元upstream `c339f4010dea8b0d754f84ace70cd1b089878ef8`、156 commits/236 files、+26,081/-699。[着手前→3c8](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...3c8a1a942caa107e6f3228beabbc64a8f36553d5)のlocal merge baseは着手前 `4e41b5ab461a520d68c8bb75a8dd57624c701a83`、116 commits/152 files、+14,672/-1,006。両比較はlocal gitの到達可能性・diff集計で確認し、GitHub compare APIの件数とは別に記録した。[fresh full CI41230673892](https://github.com/thehajime/linux-private/actions/runs/41230673892)と[issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6548257889)は同source/run/attempt。ARM raw exec/不正note拒否、bulk 64/64等の現ゲートは通過したが、R01–R07、旧CI全profile、private APK Releaseを含む全体完了の比較ではない。

## 2026-11-01 06:00 JST — App helper・TAP42後の比較固定点

Source [`91160e8b9d6f`](https://github.com/thehajime/linux-private/commit/91160e8b9d6f525fe11f5558fa02c0971d21b0ab)。[upstream base→911](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...91160e8b9d6f525fe11f5558fa02c0971d21b0ab)はlocal merge base `c339f4010dea8b0d754f84ace70cd1b089878ef8`、167 commits/238 files、+26,493/-699。[着手前→911](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...91160e8b9d6f525fe11f5558fa02c0971d21b0ab)はmerge base `4e41b5ab461a520d68c8bb75a8dd57624c701a83`、127 commits/154 files、+15,085/-1,007。件数はlocal gitの到達可能性とdiff集計。[fresh full CI41240330112](https://github.com/thehajime/linux-private/actions/runs/41240330112)のARM jobはSUCCESS、全job・issue #4は進行中。全体統合の完了点ではなく、envzhu共有一覧は完了後に提示する。


## R07 history readability update — 2026-11-08

The integration branch was based on Linux v7.4-rc1 (`6628e7d4c6b25c8d18f1345e3a20d21829aae7e4`) and had 783 commits after that base (489 first-parent commits and 11 merge commits). For review, the history was regrouped into seven thematic commits. The implementation tip preserves the exact previous tree: both old `9803c3ae1120e3d6473db0e9df699867f23604d0` and rewritten `121a0010e5eafa8a2fef766cc29effb50dfae984` have tree `1bae17113447aa4021152122542a7eacd35826e6`. No source-tree content changed in the regrouping.

- [Linux v7.4-rc1 → rewritten integration tip](https://github.com/envzhu/svm-private-linux/compare/6628e7d4c6b25c8d18f1345e3a20d21829aae7e4...121a0010e5eafa8a2fef766cc29effb50dfae984)
- [`9803c3a` → rewritten implementation tip](https://github.com/envzhu/svm-private-linux/compare/9803c3ae1120e3d6473db0e9df699867f23604d0...121a0010e5eafa8a2fef766cc29effb50dfae984)

| Order | Commit | Feature group | Paths |
| ---: | --- | --- | ---: |
| 1 | `1a31d8bb9cfab5b5fca2d1e2458fbb37e1f0b3f1` | Shared SVM memory and ABI foundations | 81 |
| 2 | `c1657c5832d151b860508f09c8c077e213226bbd` | GCC plugin address translation | 6 |
| 3 | `4a6724e58970ead38f1044f5282362e0fa0f0c17` | UML NOMMU runtime | 39 |
| 4 | `4d293d1d3a2cfd2d41e5fd8234fc7991738fc489` | ARM MPU NOMMU runtime | 43 |
| 5 | `99f45891db97960ea16a7a9fdc4cc106a7bdc3f1` | Kernel and userspace tests | 127 |
| 6 | `c6f4c04dcb5261c31143de8f1ec5066eebc11c6f` | CI workflows | 3 |
| 7 | `121a0010e5eafa8a2fef766cc29effb50dfae984` | Integration reports and documentation | 28 |

The grouping and changelog were prepared with OpenAI Codex from the existing integration history. The regrouping introduced no source changes. Existing build and test results apply to the preserved implementation tree; this history rewrite did not rerun them.


## R07 first review responses — 2026-11-09

R07 remains open. The answers below correspond to the comments on the seven
commits in the compare above.

### Commit `1a31d8bb9cfab5b5fca2d1e2458fbb37e1f0b3f1`

- `arch/x86/um/asm/elf.h`: `UML_SVM_TCB_SIZE_TEST_RUNTIME` (48 bytes) is a
  test-only synthetic thread-control-block layout declared in
  `tools/testing/selftests/nommu/nommu_svm_runtime.c`: five reserved 8-byte
  words followed by one pointer to the test page-table root. It is built by
  the libc-free SVM selftest and is not a production libc layout.
  `UML_SVM_TCB_SIZE_MUSL_126` (208 bytes) is musl 1.2.6's production TCB with
  its private SVM root word. The TCB is the per-thread data structure reached
  through `ARCH_SET_FS`; UML checks the recorded size before accepting it.
- `arch/x86/um/vdso/um_vdso.c`: the helper macros only factored repeated
  assembly and provided no new behavior. The change also removed `volatile`
  and the `cc` clobber from `time()`. The refactor has been reverted to its
  parent implementation.
- `include/linux/svm_mmap.h`: this is a new integration SVM internal API for
  VMA mapping, fork/COW ownership and address translation. It is not old
  SWMMU code. The fixed SVM donor has headers such as `svm_mm.h` and
  `svm_pin.h`; SWMMU uses `nommu_swmmu.h` and `nommu_swmmu.c`.
- `io_uring/memmap.c`: this integration-time fix was found while running the
  expanded SVM LTP `io_uring01` close test. NOMMU's user VMA address can differ
  from its physical backing address, so release resolves and frees the backing
  pages. It was not copied from either donor.
- `kernel/futex/Makefile`: the first grouped commit (`1a31d8b`) adds the
  conditional object entry but does **not** contain
  `kernel/futex/svm_key_test.c`. That test source is added later by grouped
  commit 5 (`99f4589`). The earlier answer incorrectly described the file as
  present in commit 1. The full seven-commit series contains both; commit 1
  viewed alone has an incomplete conditional test-object reference.

### Commit `c1657c5832d151b860508f09c8c077e213226bbd`

The SVM plugin is `scripts/gcc-plugins/svm_plugin.c`; its ABI headers are
`svm_xlat_abi.h` and `svm_xcause_abi.h`. The source identifies the SVM carry
`ef3db2070c8565733bc8b657053960b7e56036b6`. Old SWMMU's plugin and tests are
separate files, including `scripts/gcc-plugins/swmmu_plugin.c`. No SWMMU
implementation file is embedded in this commit; the shared Makefile/Kconfig
changes are generic GCC plugin registration.

### SWMMU GCC plugin versus SVM plugin in UML

For the UML SAS+SVMTABLE execution path, no SWMMU-only compiler processing
is required or missing from `svm_plugin.c`. The plugins implement different
runtime contracts. `swmmu_plugin.c` classifies SWMMU/native/dynamic pointers
and lowers accesses to `nommu_swmmu_*` helper calls (including guarded loads
and stores, memory operations, bitfields, and compare-exchange). Those helpers
belong to the SWMMU software translation backend. `svm_plugin.c` instead
instruments SVM accesses using the SVM translation ABI and emits version-2,
24-byte `SVMS` site records; UML's SVM runtime consumes that contract. Thus
SWMMU helper lowering is not a prerequisite for UML SVM operation. This does
not claim feature-by-feature equivalence between the two plugins; SWMMU-only
lowering remains relevant only to a SWMMU backend, not this UML SVM path.

### Commit `99f45891db97960ea16a7a9fdc4cc106a7bdc3f1`

Only the kernel selftest sources and their Makefile/documentation remain under
`tools/testing/selftests/nommu/`. CI-only orchestration scripts, Python helper
tests, build/init scripts, toolchain Dockerfile, config fragment, provenance
manifests, and external patches now live under `.github/workflows/svm/` (with
LTP-suite inputs in its `ltp-suite/` subdirectory). Workflow commands and
helper paths were updated to these locations.

### Old SWMMU provenance in SVM paths

The fixed SWMMU implementation is in `include/linux/nommu_swmmu.h`,
`include/uapi/linux/nommu_swmmu.h`, `mm/nommu_swmmu.c`,
`mm/tests/nommu_swmmu_kunit.c`, `scripts/gcc-plugins/swmmu_plugin.c`, and UML
SWMMU plumbing under `arch/um/include/shared/nommu-swmmu.h`. Files under
`include/linux/svm_*` and `mm/svm/` are SVM-specific or integration-created
shared SVM code; there is no old SWMMU implementation nested in those paths.
Some shared generic NOMMU call sites support both backends, but that does not
make the SVM-owned files SWMMU code.

### CI output and report authority

Previously, Python CI drivers wrote subprocess output only to evidence files,
so successful web runs mainly displayed summaries/JSON; workflow steps with
redirection had the same effect. The drivers and workflow redirections now
stream output to both console and evidence logs. This does not reduce compute
time or artifact usage; it increases successful-run console detail and can
increase log volume.

Use `envzhu/svm-private-linux:svm-integration-7.4` for the integration
dashboard, adoption matrix, remaining-work index and history. `ci/svm` is a
workflow-development/test branch, not a second progress-report authority.
Its report copies are not authoritative.

### Manual UML SAS + SVMTABLE check on `ikb-h07-29`

The existing runner-3 evidence is under
`/nvme/svm/work/runner-3/linux-private/svm-evidence/42181953399-1`. The kernel
SHA256 is `db1f3a713458694c88051f031269af4efcb4af9ea64273db1661cd67d93d35db`.
Rootfs evidence passes (12 verified APKs and six guest checks); prior SAS
runtime evidence passes both modes (seccomp and zpoline). After SSH login, from
that kernel checkout, run:

```sh
cd /nvme/svm/work/runner-3/linux-private/linux-private
e=/nvme/svm/work/runner-3/linux-private/svm-evidence/42181953399-1
test "$(sha256sum "$e/benchmark-handoff/linux" | cut -d ' ' -f1)" = "$(cat "$e/benchmark-handoff/linux.sha256")"
image=sha256:d80d01361d43ad5fc03c00362c23b06a7ec866d2c6b0bf39d357e4f8dfecc7e6
docker run --rm --init --pull=never --network none --cpus 2 \
  --memory 3g --memory-swap 3g --ulimit core=0 \
  --entrypoint /linux \
  -v "$e/benchmark-handoff/linux:/linux:ro" \
  -v "$e/rootfs/system-root:/rootfs" \
  "$image" mem=1G svm.region_cow=on kunit.enable=0 root=/dev/root \
  rootfstype=hostfs rootflags=/rootfs rw init=/init console=tty zpoline=0

docker run --rm --init --pull=never --network none --cpus 2 \
  --memory 3g --memory-swap 3g --ulimit core=0 --cap-add SYS_RAWIO \
  --entrypoint /linux \
  -v "$e/benchmark-handoff/linux:/linux:ro" \
  -v "$e/rootfs/system-root:/rootfs" \
  "$image" mem=1G svm.region_cow=on kunit.enable=0 root=/dev/root \
  rootfstype=hostfs rootflags=/rootfs rw init=/init console=tty zpoline=1
```

The host needs Docker and the exact preloaded image digest shown above. These
commands directly start the UML kernel executable (named `linux`, not
`vmlinux`) with the verified rootfs `/init`; they run the six system-rootfs
checks once in seccomp mode and once in zpoline mode. They avoid the Python
wrapper and its output-directory permissions. They do not run the wrapper's
separate native-rewrite and low-memory SVM probes, or rebuild the kernel/rootfs.
