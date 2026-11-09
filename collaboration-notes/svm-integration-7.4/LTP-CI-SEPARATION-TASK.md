# 別タスク用プロンプト: LTP のビルドを通常 Linux CI から外す

The current architecture-specific Release producer prompt is
[LTP-RELEASE-PRODUCER-PROMPT.md](LTP-RELEASE-PRODUCER-PROMPT.md). It supersedes
the producer destination and current source assumptions below; the older text
is retained as historical design context.

Current copy/paste task prompt: [LTP-CI-SEPARATION-TASK-2026-11-01.md](LTP-CI-SEPARATION-TASK-2026-11-01.md). It reflects the independent `ltp-full` job added at Linux `8eed5de` and the source-matched Release full CI result. The text below is retained as the earlier 91160e8 checkpoint.

`thehajime/linux-private:codex/svm-integration-7.4` の通常 full CI から LTP の source checkout、コンパイル、filesystem tools とテスト image のビルドを外してください。**同じ full CI run の別 job にビルドを移すだけでは完了にしないでください。** private の独立した事前ビルド工程を作り、通常 full CI は検証済み prebuilt 成果物を取得して runtime を実行するだけにしてください。Linux kernel 機能の変更、旧 CI の他 profile 移植、親 repo の submodule 追加はこのタスクの範囲外です。

作業開始時に remote HEAD、現在の workflow、直近 full CI と issue #4 を再確認してください。`AGENTS.md` と `Documentation/process/coding-assistants.rst` および参照される開発・提出文書を読み、AI の Signed-off-by を付けないでください。直近確定は[91160e8/full CI 41240330112](https://github.com/thehajime/linux-private/actions/runs/41240330112)と[issue #4 PASS](https://github.com/thehajime/linux-private/issues/4#issuecomment-6549607827)で、source/run/attempt一致、両 mode 各1,477 labels、seccomp 5,132 PASS/0 FAIL/0 BROK/1,133 SKIP/0 WARN、zpoline 5,131/0/0/1,134/0、正常停止と cleanup。full runは67分16秒、kernel-and-alpine jobは65分33秒。同runのstep時刻では focused LTP 2分41秒、full payload 12分18秒、filesystem tools 1分17秒、image 4分48秒で、通常CI内のLTP関連4 stepは合計21分04秒。並列 runtimeは21分44秒だった。producerを事前実行し、取得・検証が短ければ、このビルド区間がcritical path短縮の候補になる。ただし同一run内でfocused stepには実行時間も含まれ、全21分04秒を純ビルド短縮量としないでください。source/runner負荷を揃えた実測で判断してください。LTP buildは通常full CI内に残るため、本タスクの外部事前ビルドは未完了です。

現在の `svm-uml.yml:kernel-and-alpine` は `thehajime/ltp@1bb350a1cd55501173e33f1836a674494f2cb48b`、private `ci/inputs/ltp@10f58bcd5e13b2c9848fa0119222b4c987a11470`、Kirk `e65b84ba00de6e5b6bdb63d5259490d7f9d460b8` を使います。`svm_ltp_ci.py` が focused 3-program、`svm_ltp_suite_payload.py` が full syscall payload、`svm_ltp_fs_tools.py` が filesystem tools、`svm_ltp_suite_image.py` が test image を build します。`svm_ltp_suite_ci.py` は検証済み image を COW で読み、seccomp/zpoline の結果、1,477 labels、assertion、正常停止、container cleanup を厳格に集計します。既存の `suite-manifest.json` verifier と source-free handoff の仕組みを確認し、再利用できる部分は再利用してください。

実装・完了条件:

1. 通常 full CI **外**の private producer を用意し、focused/full LTP payload、filesystem tools、必要な image を事前生成する。生成工程の source、LTP patch、署名済み APK userspace/rootfs、musl SDK/loader、GCC plugin、kernel UAPI、build scripts、recipe と toolchain の入力を固定し、再現コマンドと更新手順を記録する。現行の payload は kernel source SHA に結び付くため、新 commit ごとに必要な再生成を明示する。複数 Linux commit 間で再利用したいなら、全入力を網羅した compatibility digest を設計・レビューし、不一致を fail-closed にするまで SHA guard を緩めない。
2. 通常 Linux full CI から LTP source checkout と上記のビルド step を除き、private prebuilt の取得、全ファイル hash・権限・manifest・ELF/ABI・SDK/plugin/loader/UAPI/patch/recipe/source の照合を行う。欠落、期限切れ、別 source、部分 upload、破損、ABI 不一致は CI と issue #4 の双方で失敗にする。取得失敗時に通常 CI 内で暗黙に再ビルドしない。鍵、ビルド source、ライセンス上公開できない素材を public artifact へ出さず、安全に展開する。
3. focused gate、image 検証、両 mode 各1,477-label の full runtime、正常 shutdown/cleanup、issue #4 の厳密レポートを維持する。選択数・記録数、pass/fail/broken/warn/skip、未実行、片 mode の失敗を区別し、`--run-pattern` の部分結果を全件 PASS と報告しない。c199の並列 runtime が fresh PASS なら維持し、速度改善が出なければ別 runner への mode 分離を比較する。並列化の前後で同じ source/input の比較を優先し、runner 競合も記録する。
4. prebuilt producer、private storage、consumer の権限と保管・失効条件を明記する。GitHub Actions artifact の容量上限に依存した旧試行は失敗しているため、容量・転送量を確認して private Release、既存 private Docker-host handoff 等の適切な方式を選ぶ。ただし同一 full run の producer は移行・比較用に限り、最終完了とはしない。新しい App/secret/Actions policy を要する場合は、既存の明示承認と現在の許可設定を確認し、未承認の設定変更を行わない。
5. 破損、互換性違反、欠落、古い成果物の negative tests と、source-free consumer の local 実行を確認する。private fresh producer→consumer full CI、両mode1,477 labels、issue #4 の同一 source/run/attempt の実投稿まで検証する。通常 full CI の LTP build 時間がゼロになったことを workflow と実 run で確認し、producer の事前所要時間、consumer の取得・検証待ち、runtime、全runの critical path を分けて測る。短縮しなければその結果を正直に記録する。
6. 最終 source SHA、producer/consumer run URL、検証結果、実測時間、残件を private Obsidian の `STATUS-DASHBOARD.md`、`FULL-CI-MIGRATION.md`、`REMAINING-WORK.md` に記録する。問題があれば最後に成功した通常経路へ戻し、未達を明示する。

旧 `test_ltp` matrix は12 profile（うちRISC-Vは手動条件付き）で、現行 full LTP は SVM の2 modeです。他10 profile、native/LKL、旧46-case donor suite、ARM統合runtime はこのタスクでは完了扱いにしないでください。[旧CI台帳](CI-JOB-INVENTORY.md)と[全体残件](REMAINING-WORK.md)を参照してください。
