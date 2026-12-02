# 精度改善の配置と安全更新（2026-10-01）

## 配置結果

`C:\Program Files\GenerativeIME` を 0.2.51 から **0.2.53** に更新した。今回の辞書補充、候補先頭部分の採点、辞書複合語による候補順位改善を含む Release DLL を配置した。

インストール記録は `InstalledAtUtc=2026-10-01T13:54:55.3998484Z`。TSF、Loader、ONNX Runtime、モデル2件、辞書7件の計12ファイルについて、インストーラーのペイロード・ビルド元・配置先のSHA256一致を確認した。根拠は `tests/accuracy-deploy-installed-verification.json` と `tests/accuracy-deploy-payload-hashes.json`。

TSF SHA256: `4deef39d87c54a9161565128ef870678a50fb4edb4e3990a29647dfbc4061145`

インストーラー SHA256: `edd03be07f5729aeb3f5a89f8305a12971a271f101ee37d13a7fb1e3f2dc9f72`

登録済みCLSID `{D256C881-4B4F-4B8E-BBD6-E490BEDC85D9}` の InprocServer32 は配置先の Loader DLL。新規プロセスで配置先Loaderを読み込むCOM検証は、ITfTextInputProcessorEx生成成功、旧インターフェースとCOM同一性PASS、exit 0。

起動ラッパーはWinExe本体の完了を待てず、`accuracy-deploy-install-result.json` のexitCodeはnullとなった。ラッパーの終了コードをインストーラー成功の根拠にはしていない。更新後のmanifest・全ペイロード一致・COM生成を根拠とする。

## 更新処理の修正

Safeモードでロックを検出した際の事前拒否を廃止し、既存の退避処理でマップ中の旧ファイルを保持して新ファイルを配置する。Safeでは旧DLL登録解除、ユーザーアプリ終了、ctfmon強制再起動を行わない。Aggressiveの終了処理は維持し、画面説明を実際の影響に合わせた。

既存COMオブジェクトや非同期ワーカーが参照するDLLを強制アンロードする処理は追加していない。既存プロセスは旧版を使用し続け、新規プロセスは新版を使用する。確認時点では、事前に記録した旧DLL保持23プロセスすべてが存続した。先生から対象アプリの終了許可は受領済みだが、今回はSafe更新で終了を避けられた。

## 自動検証

- `tests/build_tests.ps1`: `Total: 217 run, 0 failed`、corpus `1807/2078=87.0%`。辞書同期成功。
- 実モデル文脈回帰: `20 run, 0 failed`。実ワーカー・キー回帰: `32 run, 0 failed`。詳細は `context-dictionary-compounds-2026-10-01.md`。
- `tests/build_installer_update_tests.ps1`: looseファイルと埋め込みZIPの各4ケース、合計8ケース失敗0。マップ中の旧DLLを保持しつつ差し替え、新規子プロセスが新版のエクスポート値を取得することを検証。同サイズの辞書差し替え、Safeの終了操作なし、Aggressiveの操作、登録失敗も検証。
- Release TSF、Loader、DictManager、0.2.53インストーラーのビルド成功。

ログ: `tests/accuracy-deploy-core.log`、`tests/installer-safe-update-tests-final.log`、`tests/accuracy-deploy-release.log`、`tests/accuracy-deploy-loader.log`、`tests/accuracy-deploy-dictmgr.log`、`tests/accuracy-deploy-installer-safe.log`。

## 未検証事項

実ホスト画面での入力・候補表示・確定は未検証。vs-mcpはVS接続先を取得できず、computer-useの代替経路でも新しく起動したメモ帳の対象ウィンドウを取得できなかった。ユーザーに手動テストは依頼していない。配置確認とCOM生成を、画面での変換確認の代わりとして扱わない。

起動中のアプリへ新版が即時適用されたとは主張しない。これらはアプリの次回起動後に新版へ切り替わる。広範な文脈での変換精度向上も、この配置検証からは判断できない。
