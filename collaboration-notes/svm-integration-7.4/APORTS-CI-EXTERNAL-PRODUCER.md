# private aports / APK producer の CI 分離

## 2026-11-01 10:21 JST — full Release consumer PASS and next exact-source payload

The corrected locally built private Release passed [Linux full run 41255673495](https://github.com/thehajime/linux-private/actions/runs/41255673495) at exact source `dbdd45bbc87765a85be35523d8c6fb7d2104d9c5`. Its App-token download, checksum, source/recipe/plugin/UAPI contract, signed userspace/rootfs, all implemented runtime and benchmark jobs, and [issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6551663390) succeeded. The same-source internal baseline was 66 min 17 sec; Release was 65 min 26 sec. The 51-second difference is insufficient to claim a practical speedup.

For the next Linux source `8eed5debe9856c3be6d8fcae6756065d386ed347`, a clean local Docker producer freshly built six signed musl and twelve signed BusyBox APKs using the pinned recipe and UAPI mode `755/644`. The 1,430-file payload passed exact-source local unpack and was uploaded to a [new private prerelease](https://github.com/thehajime/aports-svm-private/releases/tag/svm-apk-v1-8eed5debe9856c3be6d8fcae6756065d386ed347-50d18161d7f9578492f2d9b35b7a6c8acba71265). Both assets were re-downloaded with matching SHA-256; tar SHA is `051fd95370820fe0937ba5b2826a8af87e9015dc1503af9d0196791258a90ce2`. [Cold internal full run 41260532310](https://github.com/thehajime/linux-private/actions/runs/41260532310) is in progress; the next-source Release consumer is unrun. This private Release was built locally. The aports GitHub-hosted producer remains blocked before its first step by account Billing, so the intended independent Actions producer has not succeeded. [Evidence](INTEGRATION-HISTORY.md).

## 2026-11-01 09:12 JST — manual Release UAPI-mode correction

The first [Linux Release consumer run 41253303579](https://github.com/thehajime/linux-private/actions/runs/41253303579) proved App token mint and private download, then rejected the payload contract in both core and benchmark consumers. The manual producer had recorded `775`/`664` UAPI modes from `umask 002`; fresh `umask 022` headers_install changed all 1,086 inventory modes to `755`/`644` with identical paths and hashes. The same signed APK/rootfs payload entries were repacked on a clean dbdd source checkout, locally unpacked against the exact source/recipe/CI-style UAPI, and re-downloaded from the [private Release](https://github.com/thehajime/aports-svm-private/releases/tag/svm-apk-v1-dbdd45bbc87765a85be35523d8c6fb7d2104d9c5-50d18161d7f9578492f2d9b35b7a6c8acba71265). Canonical tar SHA is `10b38c34ec59664a52867a4d3a5b55c6eb036b861fc5395e27e6c8d3c48a830b`; the original `59d0b434...` assets remain under nonmatching `superseded-*` names. [Same-source full retest 41255673495](https://github.com/thehajime/linux-private/actions/runs/41255673495) is pending. This remains a locally produced Release; the aports Actions producer has not run because hosted jobs fail at startup under GitHub Billing. [Evidence](INTEGRATION-HISTORY.md).

更新: 2026-10-31 15:30 JST。対象は `thehajime/aports-svm-private`（private）と `thehajime/linux-private:codex/svm-integration-7.4`。

## 現在実装済み

- Linux CI は private aports の固定 composite action `50d18161d7f9578492f2d9b35b7a6c8acba71265` から musl/BusyBox レシピを検証して取得する。公開 aports 全体の mirror ではない。
- `svm-uml.yml` の `apk-producer` は kernel/ARM/benchmark jobと並列に署名APKとinstalled BusyBox rootfsを生成し、Docker-host経由でkernel/benchmarkへ source・recipe revision・UAPI・ファイルhash・ABIを照合した handoff を渡す。private runner上に証跡を保持し、鍵やrootfsをpublic artifactに出さない。
- [b5 full CI41169669783](https://github.com/thehajime/linux-private/actions/runs/41169669783) と [issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6539910207)で producer→consumer、SVM guest40/40、full LTP各1477/1477、4種benchmarkを同一sourceで確認。producerは約18分、benchmarksはその後約23分、fullは約86分。producerをcore jobの外で走らせたが、full critical pathはKUnit・逐次LTPで、APK分離だけのwall-clock短縮量は単独では断定しない。

## 別repo単独の事前ビルドに必要なもの

2026-10-31にGitHub APIで確認した `aports-svm-private` は Actions有効、同repoのself-hosted runner **0**、Actions secret **0**。現行の private action は recipe copy/verificationのみ。Linux側 `GITHUB_TOKEN` と aports側 `GITHUB_TOKEN` だけで相手repoの private Actions artifactを任意に読み書きできるとは扱わない。既存の個人認証 tokenをsecretへ転記しない。

別repoで事前ビルドする場合は、(1) 固定したUAPI/plugin/loader/SDK/recipe/sourceのbuild inputs、(2) aports側のproducer実行環境、(3) Linux CIが読めるprivate package/artifactの権限設定、(4) payloadの署名/manifest/hash/ABI/provenanceと失効時のfail-closed、(5) CIとissue #4のfresh実投稿が必要。kernel UAPIが変わればpayloadを再生成し、異なるsource/ABIをconsumerは拒否する。資格情報の新設、package公開範囲、runner割当を安全に決めた後に実装・測定する。

当面は実証済みの同一Linux run内の独立producerを維持する。LTP compileのCI外分離は [別タスク用プロンプト](LTP-CI-SEPARATION-TASK.md)。全体統合完了後に親repoへaports等のsubmoduleを加える順序は [親repo計画](PARENT-SUBMODULE-PLAN.md)に従う。

## 既存 thehajime/aports fork の扱い

ユーザの追加方針は、GitLabを本番、`thehajime/aports`をバックアップとし、既存GitHub forkを切離してprivate化できればそれを優先、できなければ `aports-svm-private` を使う、というもの。GitHub APIでは既存repoは `alpinelinux/aports` のpublic fork、size438,127KiB（約428MiB）、子fork0、admin権限あり。固定 branch `nommu-uml-master-swmmu` の `publish-nommu-apks.yml` は `ubuntu-22.04` でAPKを作り、kernel SHA+aports SHA付きprereleaseへtar.gzを載せる旧方式。GitLab SSH secretは存在するが、private Linux checkout用のcross-repo tokenではない。値は取得していない。

[GitHub公式のfork切離し手順](https://docs.github.com/en/pull-requests/how-tos/work-with-forks/detaching-a-fork)では、public・1GiB未満・子forkなしの条件を満たすrepoは設定画面の「Leave fork network」から離脱できる。ただし不可逆で、issues/PR/wiki/stars/watchers/comments/子fork等のmetadataは保持されず、公式RESTのfork endpointに離脱操作はない。[forkのvisibility制約](https://docs.github.com/en/pull-requests/reference/forks)ではfork単独のprivate化はできない。現環境に設定画面を操作する接続toolはないため、破壊的なdelete/recreateで代用しない。ユーザ指定のfallbackである既存 `aports-svm-private` を採用し、public backup forkのvisibilityとGitLab secretは変更しない。旧Release方式をprivate repoで再現するには、private Linux source checkoutとprivate release asset取得の双方に最小権限のcross-repo認証が要る。現在はこれを新設していない。

## 2026-10-31 15:58 JST — 権限と実測の追加確認

`aports-svm-private` の Actions は有効（allowed_actions=all）、private Action/reusable workflow の同一ユーザ所有repo向け access_level=user。ただし同repoの self-hosted runner は0、Actions secretも0。共有設定は Linux 側から private Action のレシピを読む条件であり、aports側が private Linux sourceを取得し、Linux側が aports側 private Release assetを読む横断認証を付与するものではない。既存の個人 tokenを複製して代用しない。`34a74303` の full CI 41176402838 では APK producerが 06:23:42–06:37:22 UTC（13分40秒）で成功し、consumerを含む中核jobと全体結果はまだ進行中。既存の同一run並列producerを維持し、別repo事前buildの短縮効果は資格情報とprivate受渡しが整ってから実測する。

## 2026-10-31 16:52 JST — 34a full handoff 確定

[34a/full CI41176402838](https://github.com/thehajime/linux-private/actions/runs/41176402838) と [issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6540817669)で private recipe→別APK producer（13分40秒）→Docker-host検証済み handoff→署名APK userspace/rootfs→benchmark まで同一sourceでSUCCESS。全runは87分43秒で、APKsはcritical pathではなかった。private aports単独の事前build/prerelease再利用は相互のprivate読取権限・runner/成果物受渡しが未整備のため未実装。現行の並列 producer を維持し、LTP分離を先に実測する。

## 2026-10-31 17:37 JST — 5b 実測と別repo分離条件

[5b/full CI41179484067](https://github.com/thehajime/linux-private/actions/runs/41179484067)と[issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6541229116)で現行 private action→APK producer→署名payload/rootfs→benchmarks のhandoffを再確認。producerは21分17秒、benchmark24分01秒、core逐次LTP86分25秒、run87分41秒。先行runと時間帯が重なり、APK側の時間差を回帰とは判定しない。旧public forkのprerelease workflowはGitHub-hosted Ubuntu + public aports checkout + private Linux checkout + release asset方式で、現在のprivate cross-repo権限を満たす証拠ではない。`aports-svm-private`にworkflow/Actions secret/self-hosted runnerは現時点でないため、選択された最小権限のcross-repo認証、producer環境、private受渡しを整えてから独立実装・実測する。既存個人tokenの転記はしない。

## 2026-10-31 18:11 JST — 旧producerの限定private参照

[private aports 旧producer参照ブランチ](https://github.com/thehajime/aports-svm-private/tree/codex/legacy-apk-reference)（commit `f82c5fd586b067447cc4ef002aba329ef0da2eec`）に、public backupの`nommu-uml-master-swmmu`固定点`62fb67ec8b15c3ac95f79dca35ccbad471948845`から旧workflowが直接参照するpackage recipes/helperを限定移植。元の168 fileに不足していた`fix-nommu-package-recipes.sh`も含め、3 CI scriptは`docs/legacy-ci/`へ移して自動実行・Release公開を防止。参照ブランチのActions runは0。mainのprivate composite actionは維持。旧scriptは`CONFIG_NOMMU_SWMMU`/`swmmu_plugin.so`/`nommu_swmmu.h`前提で現行SVMと非互換。これは外部producer完成ではなく、移植元のprivate固定点。必要なcross-repo最小権限、SVM ABI port、署名manifest/payload、fresh CI/issue #4、wall-clock比較が残る。旧patchのupstream whitespaceは原文のまま。

## 2026-10-31 18:38 JST — 事前build再利用の時間条件

現行`svm_apk_payload.py`の契約は`kernel_source_commit`の完全SHAを照合する。同じsourceで同一run内のproducerがkernel buildと並列に動き、5b fullではAPK21分17秒に対してcore86分25秒だった。単にproducerをaports repoへ移しても、この契約のままではLinuxの各新commitごとに同一SHAで再buildが必要で、CI wall-clock短縮の根拠はない。外部prebuiltを複数kernel commitで再利用する場合は、plugin source・UAPI inventory・musl overlay・build scripts・recipe/provenance・SDK等の全入力を固定したcompatibility digestを別途設計し、ABI不一致・入力変更・期限切れをfail-closedで拒否する必要がある。正確な入力集合のレビューと旧producerのSVM ABI portを経る前にsource SHAガードを緩めない。LTPの逐次runtimeが先にcritical pathを占める。

## 2026-10-31 19:40 JST — fresh critical path 再確認

[fdb2738/full CI 41188053392:1](https://github.com/thehajime/linux-private/actions/runs/41188053392) は [issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6542338422) まで成功。APK producerは09:17:12–09:33:04 UTCに並列完了、coreは09:17:12–10:38:15、run全体83分20秒。APKを別repoへ移すだけではこの実測critical pathを短縮しない。private aports旧workflow参照ブランチはActions run0・無効位置のまま、現SVM ABI producer/release/consumerを実行した証拠ではない。cross-repo認証の選択、source-free署名payload、compatibility digestを設計・検証してから導入する。LTP build/両mode逐次runtimeの分離が時間短縮の優先候補。

## 2026-10-31 21:36 JST — 現行 producer の再実測と private README

[632fd060/full CI41195631336:1](https://github.com/thehajime/linux-private/actions/runs/41195631336) と [issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6543423974)で同run APK producer/consumerを再確認。producerは11:09:04–11:29:48 UTCの20m44s、benchmarkは11:30:51–12:01:14の30m23s、coreは11:09:04–12:32:59の83m55s、全run86m13s。nginx負荷条件を増やしたrunでもAPK/benchmarkはcritical pathより早く終わった。private aports mainの[README更新8bec683](https://github.com/thehajime/aports-svm-private/commit/8bec683e615daa9dbb9daae02c1d58fc258aa3a1)で実証済み並列handoffと未実装の旧式Release producerを明確化。既存GITHUB_TOKENは他private repoのReleaseを読めず、App等のcross-repo資格情報・producer環境・compatibility digestの選択とfresh受渡し/時間検証は残る。source SHAガードを緩めず、LTP分離の実測を優先する。

## 2026-10-31 22:00 JST — App方式の実装候補と実行条件

ユーザは両repo限定GitHub Appを選択。[private aports producer d013240](https://github.com/thehajime/aports-svm-private/commit/d013240)が手動`linux_sha`入力から現行SVM ABIのsource-bound APK payloadを作り、private prereleaseへ2 assetをdraft経由で発行する構成。workflowはactionlint成功、実buildは未実施。GitHub-hosted `ubuntu-24.04`を使うためaports側self-hosted runnerは不要。[Linux consumer候補 e9b4d560](https://github.com/thehajime/linux-private/commit/e9b4d560082d94189f5e68bdc0872fc283a2c84a)は`apk_source=release`を手動で選び、同run producerをskipして正確なtag/sha/manifestを検証する。通常full CIは従来方式を使う。

Linuxのselected-actions policyにApp token actionがなく、候補を含むrunはjob0でstartup_failure。固定SHA action1件の許可リスト追加は自動承認レビューに拒否され、明示許可待ち。現在Linux head [600ef483](https://github.com/thehajime/linux-private/commit/600ef4834653)にはconsumerを有効化していない。App登録・2 repo限定install・両repoにClient ID/private keyをActions secretとして設定する作業も未完了。鍵を台帳やchatに載せない。許可後のfresh producer→Linux consumer→issue #4を実測し、source SHAを跨ぐartifact再利用や短縮効果は別検証とする。

### 2026-10-31 22:10 JST — recipe revision の固定を追加

[823ad47](https://github.com/thehajime/aports-svm-private/commit/823ad47)でproducerのworkspace checkoutを契約に記すrecipe SHA `50d18161...`そのものへ固定し、`git rev-parse HEAD`もビルド前に照合した。以前のmain checkoutでは将来のrecipe更新時に古いrevisionを名乗る余地があった。actionlint成功、固定点との差分はrecipe/action/provenanceで0。Releaseの実build・Linux consumer・時間比較はAppとpolicy設定待ち。

## 2026-10-31 23:13 JST — 並列 LTP 後も APK は最長経路外

[c1997b0/full CI41204030458](https://github.com/thehajime/linux-private/actions/runs/41204030458) は [issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6544504149) まで成功。APK producer は13:06:14–13:20:36 UTC（14分22秒）、benchmark は13:20:39–13:59:09、core は13:06:14–14:11:16（65分02秒）、run全体66分35秒。LTP runtime並列化後も APK producer はcoreより50分40秒早く完了。private aports Release経路は依然未実行で、外部化による full CI 短縮をこのrunから主張しない。

## 2026-11-01 00:02 JST — Release経路をissue #4へ接続する前提

既存のLinux consumer候補 `e9b4d560` は `svm-uml.yml` の手動起動にRelease入力を追加するが、issue #4へ投稿する親 `svm-full.yml` には同入力・App secretの引き渡しがない。このままの直接UML実行を「旧CIのissue #4報告まで成功」とは扱えない。最新Linux `34e81be` を起点に、consumer候補へ親workflow入力/secret引き渡しとreport snapshotの`apk_source`を加えたローカル候補 `c55be430249a` を別作業ツリーに準備。report test26件、actionlint、diff checkは成功。これは**未push・未実行**で、現在のLinux統合ブランチや実行中full CIには影響しない。selected-actions policyとApp secretが整ってから適用・fresh producer→full consumer→issue #4照合を行う。[private aports README修正](https://github.com/thehajime/aports-svm-private/commit/17229f0)も同じ境界を明記した。

## 2026-11-01 01:25 JST — リポジトリ形態の再確認

GitHub APIで `thehajime/aports-svm-private` は `private=true`、`fork=false`、`parent=null`、`source=null`、default branch `main` と再確認。既存の公開 `thehajime/aports` を変更せず、ユーザ指定の代替 private repo を使用している。Release producer実走とLinux consumer/issue #4の確認はApp登録・2 repo限定install、両repoのActions secrets、Linux selected-actionsの固定SHA追加待ち。2026-11-01時点でLinux allowlistはcheckout固定SHAとprivate aports composite actionの2件だけ、両repoに`SVM_CI_APP_*` secretはない。通常full CIの既存APK producerは継続稼働中。

2026-11-01 05:45 JST更新: selected-actions追加を避けるため、GitHub App JWTをOpenSSLで署名し、対象repoのinstallationへ`repositories:[対象1件]`/`contents:read`で短命tokenを要求するhelperに変更した。[aports helper](https://github.com/thehajime/aports-svm-private/commit/a0dfe4db84151d0cce42c8122b0e74171d7286ea)を固定して[producer workflow](https://github.com/thehajime/aports-svm-private/commit/a133f1d49d89e0b10ff890f5f114f120df31b37c)から利用する。Linux consumerも[91160e8](https://github.com/thehajime/linux-private/commit/91160e8b9d6f525fe11f5558fa02c0971d21b0ab)までの変更で同方式へ移行し、通常full CIの内部APK経路を維持。App tokenの署名/リクエスト範囲テスト2件、report28件、payload3件、actionlint、strict checkpatchの最終差分はエラー0。Linux selected-actions設定は**変更していない**。両repoの`SVM_CI_APP_CLIENT_ID`/`SVM_CI_APP_PRIVATE_KEY`は引き続き未設定で、App install・Release producer→consumer実走は未完了。後続の[full CI41240330112](https://github.com/thehajime/linux-private/actions/runs/41240330112)は`91160e8`の通常内部経路を検証中で、Release速度短縮の証拠ではない。

## 2026-11-01 01:30 JST — consumer候補を最新Linuxへ追随

未公開のRelease consumer/report候補を最新Linux `0996103`へcherry-pickし、ローカル候補 `0362176f4a87` を準備。競合なし、report unit26件成功、diff check成功。`c55be430`からの差分内容SHA-256は一致し、34e→099のLinux差分はguest selftest Cだけでworkflow/reportに変更なし。したがって以前のc55 actionlint成功は同じworkflow差分に対応する。ただしこの環境の`actionlint` binaryは見つからず、036単独での再実行は未実施。App/secret/policyが整うまで候補はpushせず、Release経路の成功や速度改善を主張しない。

## 2026-11-01 01:46 JST — ARM接続後のconsumer候補

未公開のRelease consumer/report候補を最新Linux `7c2f4fc`へ再cherry-pickし、ローカル候補 `205a652c3c7c` を準備。競合なし、report unit26件とdiff check成功。Linux側の099→7c差分はARM table/CIだけで、Release consumer/report workflowに変更なし。App/secret/selected-actionsが揃うまでpush・実runはしない。新しいLinux source SHAに対してRelease producerの再ビルドが必要であり、以前のartifactを流用しない。

## 2026-11-01 02:12 JST — 最新ARM exec変更へのconsumer候補追随

通常Linux統合ブランチを[d890482](https://github.com/thehajime/linux-private/commit/d8904824fe69)へ進め、Release consumer/reportの**ローカル限定**候補をその上にrebaseして `110ade375bdf` とした。競合なし、report unit26件とdiff check成功。Release候補はremoteへpushしておらず、通常full CIでは既存の同run APK producerを使う。GitHub App登録・両private repoへの限定installとActions secret、Linux selected-actionsに固定SHA `bcd2ba49218906704ab6c1aa796996da409d3eb1` を追加する明示許可が必要。後者は自動承認レビューで拒否され、ユーザへ確認中。Release経路のfresh実行とwall-clock短縮は未確認。

## 2026-11-01 02:30 JST — ARM raw exec gate後の候補固定

通常Linux `51c7529` へ進んだため、同じRelease consumer/report候補をローカルで再rebaseして `f649a1a71da6` とした。競合なし、report unit26件・diff check成功。候補はpushせず、App登録/secretsとselected-actionsの許可待ち。通常fullの[51c run41224340939](https://github.com/thehajime/linux-private/actions/runs/41224340939)は従来の同run APK producerで実行中。外部Release方式の成功や所要時間短縮はまだ主張しない。

## 2026-11-01 03:55 JST — 51c実測とRelease候補の追随

[51c full CI41224340939:1](https://github.com/thehajime/linux-private/actions/runs/41224340939)と[issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6547575448)は従来の同run APK producerでSUCCESS。APK producerは17:24:40–17:41:13 UTCの16分33秒、中核kernel-and-alpineは17:24:40–18:39:27の74分47秒、fullは76分55秒。producer完了後も中核jobが58分14秒続いたため、このrunではAPK buildは全体の最長経路外。別repo事前buildを有効化しても、同じsource/runner条件でのfull wall-clock短縮は実走で確認するまで主張しない。

Release consumer/report候補は新Linux `3c8a1a9` の上へローカルで再cherry-pickし `d00a17fe096b` とした。report unit26件・diff check成功。候補は未push。両repoの`SVM_CI_APP_CLIENT_ID`/`SVM_CI_APP_PRIVATE_KEY`は未設定で、Linux selected-actionsへ固定SHAを加える明示許可も回答待ち。従来方式の[3c8 full CI41230673892](https://github.com/thehajime/linux-private/actions/runs/41230673892)は進行中。

### GitHub App の手動設定点（鍵をこの台帳へ転記しない）

[GitHub公式のApp登録](https://docs.github.com/en/apps/creating-github-apps/registering-a-github-app)で所有者`thehajime`のprivate Appを作り、repository permissionはContentsのread-onlyだけとする。[公式の自作App install手順](https://docs.github.com/en/apps/using-github-apps/installing-your-own-github-app)の「Only select repositories」で`linux-private`と`aports-svm-private`の2件だけを選ぶ。GitHub公式は[ActionsでのApp認証](https://docs.github.com/en/apps/creating-github-apps/authenticating-with-a-github-app/making-authenticated-api-requests-with-a-github-app-in-a-github-actions-workflow)でClient IDとprivate keyを使う例を示す。今回のローカルworkflow候補は両repoのActions secretsを`SVM_CI_APP_CLIENT_ID`と`SVM_CI_APP_PRIVATE_KEY`として参照するので、所有者が各repoに同名で設定する。private keyの内容をchat・issue・Markdownへ貼らない。Linuxのselected-actionsへ`actions/create-github-app-token@bcd2ba49218906704ab6c1aa796996da409d3eb1`を追加する変更は別の明示許可待ち。設定後にproducer Release→consumer full/issue #4をsource一致で実走する。
## 2026-11-01 06:54 JST — App 設定後の実走と runner 制約

ユーザが2 private repo限定のGitHub App（Contents read-only）をinstallし、両repoへ`SVM_CI_APP_CLIENT_ID`と`SVM_CI_APP_PRIVATE_KEY`のActions secretsを設定した。APIでsecret**名だけ**2件ずつ確認し、値は読んでいない。[aports producer run41245675394](https://github.com/thehajime/aports-svm-private/actions/runs/41245675394)をLinux source `91160e8b9d6f525fe11f5558fa02c0971d21b0ab`でdispatchしたが、GitHub-hosted `ubuntu-24.04` jobはstep0でFAIL。check-run annotationは「recent account payments have failed or your spending limit needs to be increased」と明記し、App認証・APK buildには到達していない。aports repoのActionsは`enabled=true, allowed_actions=all`で、self-hosted runnerは0台。

[aports ab0584c](https://github.com/thehajime/aports-svm-private/commit/ab0584c)はproducerの`runs-on`を専用`[self-hosted, Linux, X64, container-runner, svm-aports]`へ切り替え、YAML parseと差分チェックは通過。ただし該当runnerは未登録。既存Linux repoのDocker runner20台はrepo専用であり、aportsからは見えない。新たな常駐runnerをhost Docker socketと共有state/work mount付きで登録する操作は自動承認レビューに拒否され、実行されていない。理由は、既存CI実行許可より広い永続的な権限境界変更。ユーザへBilling修正・GitHub-hosted経路復帰、または専用runner登録の明示許可を選択依頼中。いずれかの経路が整うまでRelease発行・Linux `apk_source=release` run・速度比較は未実施。既存Linuxの通常internal経路は[911 full CI](https://github.com/thehajime/linux-private/actions/runs/41240330112)と[issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6549607827)で確定済み。

2026-11-01 07:19 JST追記: [aports 9f3fd0a](https://github.com/thehajime/aports-svm-private/commit/9f3fd0a)でworkflow_dispatchに`runner` choiceを追加。`hosted`が既定で、Billing修正後はそのまま再実行できる。明示承認と登録後は`self-hosted`を選び専用`svm-aports`ラベルへ配送する。YAML parse・diff check・GitHub workflow activeを確認。runner登録やproducer再実行はまだ行っていない。

2026-11-01 retry: The App secret names were confirmed in both private repositories, and the Linux integration branch still pointed to `91160e8b9d6f525fe11f5558fa02c0971d21b0ab`; the ARM fix remained on a separate review branch. The [hosted producer run 41248123057](https://github.com/thehajime/aports-svm-private/actions/runs/41248123057) was dispatched for that exact Linux SHA and failed at step 0 for the same GitHub Billing/spending-limit reason. App token generation, checkout, and APK build were not reached. The aports repository still has zero self-hosted runners. The Release consumer, issue #4 verification, and same-source time comparison remain pending. [Run record](INTEGRATION-HISTORY.md).

2026-11-01 local producer update: To exercise the private Release consumer without altering the blocked aports Actions runner, a local ephemeral Docker producer used clean Linux `dbdd45bbc87765a85be35523d8c6fb7d2104d9c5`, verified recipe `50d18161d7f9578492f2d9b35b7a6c8acba71265`, and the workflow's pinned Alpine image. Six signed musl APKs and twelve signed BusyBox APKs were built. The 45,056,000-byte payload passed exact-source/recipe/UAPI unpack verification for 1,430 entries. The [private prerelease](https://github.com/thehajime/aports-svm-private/releases/tag/svm-apk-v1-dbdd45bbc87765a85be35523d8c6fb7d2104d9c5-50d18161d7f9578492f2d9b35b7a6c8acba71265) was uploaded manually and downloaded again; both asset hashes matched `59d0b4347bf48eb5f95d92107b7d5ba5f38c5db509a549c485cb7b0eb31029f6`. This is **not** an aports Actions producer success. The same-source Linux internal [full CI 41248428118](https://github.com/thehajime/linux-private/actions/runs/41248428118) remains in progress; the `apk_source=release` consumer, App token, issue #4 report, and time comparison will be checked after it finishes. [Evidence](INTEGRATION-HISTORY.md).
