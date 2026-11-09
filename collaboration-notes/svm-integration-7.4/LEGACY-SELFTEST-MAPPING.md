# 旧nommu donor suite 46ケースの対応台帳

更新: 2026-10-31。固定donor `2555127db3f8` の `testcases[]` から抽出し、46要素・全関数定義を照合。関数定義の総数とは別に配列を数える。現実装照合点は `5b89eac66d97f3342bbe3e579a83525a883058ac`（[full CI41179484067](https://github.com/thehajime/linux-private/actions/runs/41179484067) / [issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6541229116)）。

**この46ケースを統合版でそのまま実行した結果ではない。** 「一部代替」は同じ分野の検証があるという意味で、原典の全assertion/sequenceを移植済みとは判定しない。今回のUML4本35項目（getpid1/signal7/process11/GDB16）とも別の一覧。

SVM helper/ELF era/TCB/bootstrap契約の採用により、旧SWMMU mode切替を同名に置き換えて移植することはできない。mremapも統合版のMAYMOVE対応で期待値が変わる。原典動作の採否と後続試験を明記する。

| # | donor関数（定義位置） | 状態 | 現検証/残る条件 |
| --- | --- | --- | --- |
| 1 | [test_default_mode_off](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L2172) | ABI置換 | root未installのbootstrapをcore1-2で検証。旧PR_SET/GETのmode OFF契約は採用しない |
| 2 | [test_dynamic_access](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L3754) | 一部代替 | core5,7-8とlibc helper。旧dynamic-access APIそのものは未移植 |
| 3 | [test_native_mprotect_access](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L2185) | 一部代替・fresh確認済み | TAP3に元のPROT_NONE→mprotect(RW)→dynamic load/store順を追加。ローカル両mode41/41に加え51c full CIの同source core guest41/41で確認。旧native mapping全契約・原典全assertionは未照合 |
| 4 | [test_enable_swmmu](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L2231) | ABI置換 | PR_SVM_INSTALL_L1_TLS、core2-3。旧mode ON操作の同名移植ではない |
| 5 | [test_enable_and_mapping](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L2245) | 一部代替 | core3,5,10でinstall後mmap/access/unmap。旧ケースそのものは未移植 |
| 6 | [test_disable_and_reenable](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L2329) | ABI置換 | ELF era/TCB/root準備のSVM契約を採用。実行中のmode OFF/ON切替は互換対象外 |
| 7 | [test_checked_access_swmmu_disabled](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L2295) | ABI置換 | root準備前のnative bootstrapはcore1-2。旧checked-access helperとの互換は別 |
| 8 | [test_allocator_domains](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L3878) | 一部代替 | 現ABIのTAP3はroot install前のnative aliasへinstall後もplugin経由でread/writeし、signed musl bootstrapは131072-byte malloc/write/read/freeをstatic/dynamicで実行。旧PR_SWMMU_OFF/ON切替とdomain間の同一試験ではない |
| 9 | [test_fork_mode_inheritance](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L2437) | 一部代替 | core28でfork前後のTCB値とheap/global/stackを両processで確認。旧mode切替契約の移植ではない |
| 10 | [test_fork_mapping_isolation](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L2490) | 一部代替 | core28でprivate anonymousとELF global/stackの親子独立書込みを確認。原典の全mapping系列は未移植 |
| 11 | [test_fork_native_private_migration](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L2671) | 一部代替・fresh確認済み | TAP28でroot install前の2-page native aliasとinstall後のSVM private mappingを同時にforkし、直接/plugin accessの親子独立と2回目forkの非漏出をローカル両mode41/41・51c full CIの同source core guest41/41で確認。旧mode切替・nativeからSWMMUへの移行・原典全assertionは未移植 |
| 12 | [test_scalar_access](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L278) | 一部代替 | core5のscalar/atomic、bitfield/aggregate最適化variants。原典ケース自体は未移植 |
| 13 | [test_eager_copy_fork](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L379) | 一部代替 | core28は親子のprivate write隔離を確認。eager copy/COWの全順序・失敗時会計は未検証 |
| 14 | [test_repeated_fork](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L460) | 一部代替 | TAP31で8世代のfork/子map-unmap/exitと親private値の保持を両modeで確認。原典の全連続操作・会計は未移植 |
| 15 | [test_mremap](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L547) | 一部代替 | core11,21-24で縮小/拡張/移動/失敗時保持。sub-VMA等は未完了 |
| 16 | [test_standard_mmap](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L654) | 一部代替 | core3,5,10とVA/VMA/backing KUnit。原典ケース自体は未移植 |
| 17 | [test_standard_mmap_shrink](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L757) | 一部代替 | core11/12、total_vm KUnit。原典ケース自体は未移植 |
| 18 | [test_standard_mmap_fork](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L805) | 一部代替 | TAP28/29のprivate/shared anonymous、TAP33のprivate-file隔離、TAP35のramfs MAP_SHARED fileで子writeが親mappingとfileへ伝播することを両mode localで確認。原典全sequenceは未移植 |
| 19 | [test_standard_mmap_fork_child_remap](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L873) | 一部代替 | TAP32で子mremap移動/拡張後の親private mapping/隣接mapping保持を確認。原典全sequenceは未移植 |
| 20 | [test_standard_mmap_fork_unmap](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L957) | 一部代替 | TAP34でprivate 3-page VMAの子中央munmap/同VA再利用と親中央/両端保持を両mode localで確認。原典の16-page全unmapや会計は未検証 |
| 21 | [test_repeated_standard_mmap_fork](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L1130) | 一部代替 | TAP31で8世代のfork/子map-unmap/exitを確認。原典の反復mapping lifetime全sequence・会計は未検証 |
| 22 | [test_multiple_standard_mmap_children](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L1198) | 一部代替 | TAP37で8子を同時保持し各private値と親値を両mode localで確認。原典の全操作・会計は未移植 |
| 23 | [test_standard_mmap_fork_child_isolation](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L1284) | 一部代替 | core28で子のprivate anonymous writeと親の元値維持を確認。原典の全sequenceは未移植 |
| 24 | [test_standard_mmap_permission](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L1512) | 一部代替・fresh確認 | TAP26/27のmprotect/uaccessに加え、5b89eacのTAP41で読み取り専用SVM mappingへの子直接writeとPROT_NONE mappingからの子直接readが共にSIGSEGV、親data保持を両mode local・5b fresh CIで確認。原典全PROT/fault sequenceは未移植 |
| 25 | [test_standard_mmap_nonzero_hint](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L1609) | 一部代替 | core15の非zero mmap hint/整列 |
| 26 | [test_standard_mmap_occupied_hint](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L1639) | 一部代替 | 5b89eacでTAP15へ占有中hintを非FIXEDで渡し、別VA採用と元mapping/data保持を追加。両mode local・5b fresh CI成功。原典の残るsequenceは別途照合 |
| 27 | [test_standard_mmap_fixed_noreplace](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L1675) | 一部代替 | core15/17のNOREPLACE EEXISTと既存data保持 |
| 28 | [test_standard_mmap_access](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L1710) | 一部代替 | core5,7-8のtranslated accessとuaccess |
| 29 | [test_standard_munmap_tail](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L1760) | 一部代替 | core12のtail munmap/translation revocation |
| 30 | [test_standard_munmap_middle](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L1805) | 一部代替 | core14/16の中央split・複数VMA/hole横断 |
| 31 | [test_standard_mmap_expand](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L1844) | 一部代替 | core21の新backing拡張とzero/data保持 |
| 32 | [test_standard_mmap_expand_tail_munmap](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L1941) | 一部代替 | core11-12/21に加えTAP40で拡張直後の2-page tail munmap、prefix保持、翻訳解除を両mode localで確認。原典全sequenceは未完了 |
| 33 | [test_standard_mmap_overlap_expand](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L2004) | 一部代替 | core21衝突失敗保持、core22 MAYMOVE。原典sequenceは未移植 |
| 34 | [test_standard_mmap_expand_rejects_maymove](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L2092) | 期待値要更新 | 統合側はcore22-23でMAYMOVE/FIXEDを実装済み。旧MAYMOVE拒否の期待値は直接移植しない |
| 35 | [test_standard_mmap_rejects_nonexact_old_range](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L2916) | 一部代替 | TAP39で2-page VMAに1-page old rangeを渡すmremapが-EINVALを返し、両pageを保持することを両mode localで確認。原典ケースの一部代替 |
| 36 | [test_fork_mapping_isolation_after_head_trim](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L2974) | 一部代替 | TAP36でhead-trim後の非zero-offset private VMAをforkし、子write/末尾unmapが親と残存ページを変えないことを両mode localで確認。原典API全条件は未照合 |
| 37 | [test_signal_access_faults](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L3164) | 一部代替 | 旧UML signal7項目を各profileで実行。ただしSVM VAの保護faultは別残件 |
| 38 | [test_signal_restart](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L3303) | 一部代替・fresh確認済み | process TAP6で解放済みSVM VAのSIGSEGV handlerが戻ると再faultし、SA_RESETHANDで子がSIGSEGV終了することをstatic/dynamic各6/6・34e full CIで確認。原典のSWMMU専用load syscall restartはABI不採用で同一試験ではない |
| 39 | [test_siglongjmp_paths](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L3462) | 一部代替・fresh確認済み | process TAP5でSA_SIGINFOのSIGUSR1と解放済みSVM VAのSIGSEGVからsiglongjmpをstatic/dynamic各6/6・34e full CIで確認。旧SWMMU専用load syscallはSVMのmapping faultで置換し、原典全sequenceではない |
| 40 | [test_standard_mmap_memcpy](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L3507) | 一部代替・fresh確認済み | signed muslのbulk-memory 8 variants。[Linux 3c8a1a9](https://github.com/thehajime/linux-private/commit/3c8a1a942caa107e6f3228beabbc64a8f36553d5)で3ページ跨ぎのcopy/end-VAを各8/8、計64/64 fresh CI PASS。原典ケース全sequenceは未移植 |
| 41 | [test_standard_mmap_memmove](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L3592) | 一部代替・fresh確認済み | 3c8で3ページ跨ぎの重複memmoveを前後両方向で各8/8 fresh CI PASS。原典ケース全sequenceは未移植 |
| 42 | [test_standard_mmap_memset](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L3698) | 一部代替・fresh確認済み | core9/optimized aggregate-zero/bulk libc。3c8で3ページ跨ぎのzero/戻りVAと0x1234→0x34の下位byteを各8/8 fresh CI PASS。原典ケース全sequenceは未移植 |
| 43 | [test_allocator_basic](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L4085) | 一部代替 | signed malloc smokes/BusyBox/LTPは実行済み。旧allocator coverage全体ではない |
| 44 | [test_struct_copy](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L4135) | 一部代替 | raw/translated aggregate copyと8variants。原典ケース自体は未移植 |
| 45 | [test_standard_mmap_exit_cleanup_churn](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L1413) | 一部代替・fresh確認済み | [Linux 91160e8](https://github.com/thehajime/linux-private/commit/91160e8b9d6f525fe11f5558fa02c0971d21b0ab)のTAP42で原典と同じ32 fork周期×子16 mapping、偶数mappingのgrow/shrink、子のmunmapなし終了と親waitを実走。local通常/zpoline各42/42に加え[full CI41240330112](https://github.com/thehajime/linux-private/actions/runs/41240330112)のguest42/42と[issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6549607827)を確認。原典のpage/region/root会計は未検証 |
| 46 | [test_standard_mmap_exit_cleanup](https://github.com/thehajime/linux-private/blob/2555127db3f8/tools/testing/selftests/nommu/nommu_swmmu_test.c#L1031) | 一部代替・fresh確認済み | TAP31–37に加え91160e8のTAP42で子の継承mapping変更・未解放exit後も親値を保持。[full CI41240330112](https://github.com/thehajime/linux-private/actions/runs/41240330112)のguest42/42と同sourceのissue #4 PASSを確認。原典の全cleanup/会計は未検証 |

## 次の依存関係

2026-11-01 02:53 JST: ローカル限定のLinux候補 `5bf2397dcfcc` はbulk fixtureの対象を2ページから3ページへ拡張し、memmoveの重複を前後両方向で照合した。既存の署名済みmusl sysrootとGCC pluginを使い、`-O0/-O2/-Os/-Oz` × static/dynamicの8バイナリを再ビルド。UML上で各7/7、計56/56 TAP・正常停止、strict checkpatch0診断を確認した。02:59 JSTに原典 #42 の非ゼロ memset `0x1234→0x34` を `05a2970c1787` で追加し、8バリアントを再ビルドして各8/8、計64/64 TAP・正常停止、strict checkpatch0診断を確認。両候補は未pushで、[51c full CI](https://github.com/thehajime/linux-private/actions/runs/41224340939)に含まれない。旧donor #40–42の原典全assertion/sequenceを実行した意味ではない。

2026-11-01 03:43 JST: 上記2 commitをARM異常系とともに3c8a1a9へ統合してpush。[51c full CI](https://github.com/thehajime/linux-private/actions/runs/41224340939)と[issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6547575448)はsource一致で成功したが、bulk 8-TAP版は含まない。[3c8 fresh full CI](https://github.com/thehajime/linux-private/actions/runs/41230673892)とissue #4は未確定。

同じdonor再照合で#8の試験手順は旧mode OFFで普通のmmap、mode ON後にそのpointerをdynamic read/writeし、同時にmallocしたpointerもdynamic read/writeするものと確認。現ABIに旧mode切替を再導入する根拠はなく、TAP3とsigned musl mallocを「一部代替」として追跡する。異なる二つのdomainを同時に使う旧試験そのものは完了扱いしない。

[51c full CI41224340939:1](https://github.com/thehajime/linux-private/actions/runs/41224340939)の中核jobはsource `51c75292c6bb`でguest41/41、native2/2、KUnit994pass/63skipを記録し、[issue #4](https://github.com/thehajime/linux-private/issues/4#issuecomment-6547575448)も同source/run/attemptでPASS。上表#3と#11のTAP3/28を含むfresh実行根拠を確定した。ただし旧ABIでの全assertion/sequenceと同一意味ではない。

基本forkの親子独立writeとshared anonymous伝播はcore28/29で通るが、原典46ケースの連続操作、file-backed fork、保護fault、繰返しfork/exit時の会計は未検証。現SVM tableはtranslated native backingを返すため、UMLのper-mm data alias/保護、arch側alias/例外処理とARM user runtimeは別ゲートとして残す。

この一覧にない旧nommu direct/expand/native-zpoline/shared-file等の別バイナリ、UML GDBのSVMレーン、全LTP/apps/network/performanceも全体CIの残件。機能台帳と本表が揃っても全体CI完了とはしない。

参照: [全体CI移植表](FULL-CI-MIGRATION.md)、[残件](REMAINING-WORK.md)、[最新file-move工程](INTEGRATION-HISTORY.md)。core番号は保存点の `nommu_svm_runtime.c` TAP番号。

## 2026-10-31 12:41 JST — fork系列の focused 追加

[019f34f/full CI41159502372](https://github.com/thehajime/linux-private/actions/runs/41159502372) と [issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6538533878) を固定点に、TAP31–33のlocal seccomp/zpoline各33/33・fresh kernel gate成功を確認。上表の6行を部分代替へ更新した。旧testcases[]46要素をそのまま全件実行したという意味ではない。full原典の条件・会計・異常系は残る。[工程記録](INTEGRATION-HISTORY.md)。

## 2026-10-31 13:20 JST — TAP34–38 の local 検証と CI 待機

[ca73a647](https://github.com/thehajime/linux-private/commit/ca73a647e0f03450bf08cc71cd999cc751cb5784) の TAP34–37 は子の中央munmap/再利用、共有ramfs file fork、head-trim fork、原典と同数の8子同時保持を追加。TAP38 は `MREMAP_FIXED` の 256MiB backing OOM で既存移動先が失われる不具合を修正前に再現し、確保順変更後に両mode local38/38とKUnit992pass/63skip/0failを確認。strict checkpatch0件。[full CI41168130644](https://github.com/thehajime/linux-private/actions/runs/41168130644) と issue #4 の最終結果は未確定。旧46ケースをそのまま全件実行した意味ではなく、Maple/PTE準備失敗のrollback、原典全sequence・会計、ARM実ユーザ runtime は残る。

## 2026-10-31 13:43 JST — TAP38 fixture修正と39–40追加

[ca73/full CI41168130644](https://github.com/thehajime/linux-private/actions/runs/41168130644) は guest TAP38で失敗。256MiB連続backing OOMを期待するTAP38がCIで失敗し、割当成否の個別値は未記録。失敗確定後に残りジョブを取消した。[b5a6365](https://github.com/thehajime/linux-private/commit/b5a63655eb3f8430bb2a82bcb35a9771e2a7faf2) は1GiB guestの容量を超える768MiB要求に変更し、TAP39–40も追加。local seccomp/zpoline各40/40、KUnit992pass/63skip、strict checkpatch0新規警告。[fresh CI41169669783](https://github.com/thehajime/linux-private/actions/runs/41169669783)とissue #4は未確定。[工程記録](INTEGRATION-HISTORY.md)。旧46ケース原典全assertionの達成を意味しない。

## 2026-10-31 15:10 JST — fresh full CI 確定

[full CI41169669783](https://github.com/thehajime/linux-private/actions/runs/41169669783) と [issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6539910207) でTAP40/40、KUnit6×24、full LTP両mode各1477/1477を確認。上表のTAP39–40を含む「一部代替」の実行根拠がfresh runに更新されたが、旧donor 46ケース原典の全assertion・sequence・会計を移植実行した判定ではない。

## 2026-10-31 15:25 JST — direct protection fault

[34a74303](https://github.com/thehajime/linux-private/commit/34a74303e65875c9b123df891f67ed526625a74b)のTAP41は seccomp/zpoline local各41/41、KUnit993/63を通過。[fresh CI41176402838](https://github.com/thehajime/linux-private/actions/runs/41176402838)は未確定。旧#24の一部代替を追加したが、原典全assertionではない。KUnit shard分割の先行e9 runはARM validator旧件数でFAIL・取消、[issue #4 FAIL](https://github.com/thehajime/linux-private/issues/4#issuecomment-6540046577)を確認。

## 2026-10-31 16:10 JST — 旧hintと保護faultの追加

[5b89eac](https://github.com/thehajime/linux-private/commit/5b89eac66d97f3342bbe3e579a83525a883058ac) はTAP15の占有中非FIXED hintを別VAへ退避し元dataを守る試験、TAP41のPROT_NONE直接readによる子SIGSEGVと親data保持を追加。ローカル seccomp/zpoline各41/41・KUnit993pass/63skip・native2/2、checkpatch0新規診断。[fresh full CI41179484067](https://github.com/thehajime/linux-private/actions/runs/41179484067) はキュー中。旧46ケース原典を全件実行した判定ではない。

## 2026-10-31 17:37 JST — TAP15/41 の fresh gate

[5b/full CI 41179484067](https://github.com/thehajime/linux-private/actions/runs/41179484067)と[issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6541229116)は5b source/attempt1一致でSUCCESS。guest41/41にoccupied non-fixed hintの退避・元mapping保持（TAP15）とPROT_NONE直接readの子SIGSEGV・親data保持（TAP41）を含む。KUnit993pass/63skip、LTP両mode1477/1477も通過。旧donor46ケースの原典全assertion/sequence移植完了ではない。

## 2026-10-31 23:31 JST — donor signal 系の部分代替（fresh CI待ち）

[Linux b9045dd](https://github.com/thehajime/linux-private/commit/b9045ddee0f5)で process fixture にSIGUSR1/SVM VA faultのsiglongjmpと、handler return後の再faultを追加。更新済みmusl/rootfsと新しめのローカルUML kernelを組み合わせ、static/dynamic各6/6、正常halt、validator各6 PASS、checkpatch0診断。旧#38/39のシグナル経路を部分補完するが、旧SWMMU専用load syscallの同一再実行ではない。[fresh full CI41210455950](https://github.com/thehajime/linux-private/actions/runs/41210455950) と issue #4の最終結果は未確定。先行[1409338 run41209653775](https://github.com/thehajime/linux-private/actions/runs/41209653775)は後続sourceに置き換えられ、取消要求済み。

## 2026-10-31 23:45 JST — issue #4 の process 実測出力を追加

[Linux 34e81be](https://github.com/thehajime/linux-private/commit/34e81be1cb0e)でsigned userspaceのprocess-static/dynamic各6 TAPをreusable workflow outputからissue #4へ渡し、欠落・skip・fail・件数不一致をPASSにしない。report unit25件、actionlint、checkpatch0診断がローカル成功。[fresh full CI41211618908](https://github.com/thehajime/linux-private/actions/runs/41211618908)が新たな判定対象。先行[b904 run41210455950](https://github.com/thehajime/linux-private/actions/runs/41210455950)はこの後続sourceで置き換えられ、取消要求・force-cancel済み。34eのfull結果とissue #4実投稿は未確定であり、旧46case全assertionや全体統合の完了とはしない。

## 2026-11-01 00:44 JST — donor #3 の元の権限変更順序を検証

旧 #3 は PROT_NONE で native mmap → mprotect(RW) → dynamic load/store の手順。最初に逆の RW→PROT_NONE を試し、aliasがSIGSEGVとなることから `mm/svm/protection.c` の判定順を変えるローカル候補 `4246bd06664c` を作ったが、これはSVM VMAの保護がaliasに反映される正常動作を妨げるため**採用しない**。その変更はremoteへpushしていない。元のPROT_NONE→RW手順を、既存 kernel `34e81be` のコードで作ったbootstrap native aliasに適用すると、seccomp/zpoline各41/41 TAPで成功し、TAP3のplugin dynamic load/storeも通った。元の順序を追加する**selftest-only**ローカル候補 `1c959383d5b4` はstrict checkpatch0診断。既存 kernelでKUnit994pass/63skip/0failとnative control2/2も確認済み。旧donorのnative mapping全契約や原典全assertionを移植済みとはしない。候補は未push・fresh private CI/issue #4未検証のため、現行remote head `34e81be` のfull CI完走後に反映する。

## 2026-11-01 01:00 JST — process report確定とdonor #3のfresh確認待ち

[34e/full CI 41211618908:1](https://github.com/thehajime/linux-private/actions/runs/41211618908) は27成功/1計画skipでSUCCESS。[issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6545686991) はsource/run/attempt一致、process-static/dynamic各6/6を含む。donor #3の元の順序を追加したselftest-only変更は[Linux 30e15c2](https://github.com/thehajime/linux-private/commit/30e15c2adb375a82e21fd31d2c706bd368b6b9b9)としてpush済み。[fresh full CI 41217210893](https://github.com/thehajime/linux-private/actions/runs/41217210893)とそのissue #4投稿はまだ未確定。上の00:44記録の「未push」はその時点の状態を示す。

## 2026-11-01 01:15 JST — native alias fork部分代替を追加

[Linux a103103](https://github.com/thehajime/linux-private/commit/a103103d16375f900ee04ae418cf749795b93914) はroot install前に確保したnative aliasを2ページ保持し、TAP28でinstall後のSVM private mappingと同時にfork。子・親の直接アクセスとplugin経由アクセス、書込み隔離を確認する。既存kernel/UAPIでローカルseccomp/zpoline各41/41、strict checkpatch0診断。旧donor #11のmode切替後のnative→SWMMU移行、2回目fork、原典全assertionは未移植。[fresh full CI 41218675431](https://github.com/thehajime/linux-private/actions/runs/41218675431)が次の判定対象。[30e run41217210893](https://github.com/thehajime/linux-private/actions/runs/41217210893)は後続sourceに置き換えるため取消要求済みで、30e単独PASSとは扱わない。

## 2026-11-01 01:20 JST — donor #11の2回目forkを追加

[Linux 0996103](https://github.com/thehajime/linux-private/commit/099610398010cd7cd0c8e465fe5949ae659b69a6)はTAP28で最初の親子隔離後、同じnative aliasとSVM mappingを再びforkし、2人目の子の書込みが親に漏れないことを追加検証。local seccomp/zpoline各41/41、strict checkpatch0診断。[fresh full CI 41219106843](https://github.com/thehajime/linux-private/actions/runs/41219106843)が最新判定対象。[a103 run41218675431](https://github.com/thehajime/linux-private/actions/runs/41218675431)は後続sourceへ置換して取消・force-cancel要求済み。旧mode切替とnative→SWMMU移行の同一ABI再現にはならない。

## 2026-11-01 01:46 JST — ARM共通MM接続の後続gateへ集約

[Linux 7c2f4fc](https://github.com/thehajime/linux-private/commit/7c2f4fc5cb62650e48052860444925b6410bbdfb)は上記のnative selftest変更を含んだままARM tableを共通MMへ接続。[fresh full CI 41221218440](https://github.com/thehajime/linux-private/actions/runs/41221218440)が#3/#11部分代替の最新source-bound判定対象。[099 run41219106843](https://github.com/thehajime/linux-private/actions/runs/41219106843)は後続sourceへ置換して取消・force-cancel要求済み。現時点ではfresh PASSとはしない。
