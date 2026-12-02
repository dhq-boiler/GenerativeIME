# 非入力領域のショートカットと未確定入力の持ち越し

2026-10-12、修正版 0.2.69 を配置し、新規 Chrome と YouTube 本体で検証。

## 問題と修正

報告された症状は、動画の早送り・巻き戻しキーを押すと反応せず、そのキーが検索欄へ移った後の composition に残ること。
`OnTestKeyDown` は入力先 context を無視して `ShouldEat` を呼び、`OnKeyDown` も編集可否を確認せず内部ローマ字バッファを更新していた。

`CanAcceptInput` で context の有無、`GetStatus` の成功、`TS_SD_READONLY`、context/thread の `GUID_COMPARTMENT_KEYBOARD_DISABLED` と `GUID_COMPARTMENT_EMPTYCONTEXT` を確認する。
押下判定・押下処理・解放判定・解放処理で共通判定を使い、非入力領域ではキーをアプリへ渡す。
入力不能またはキーボードフォーカス喪失時には、文書に結び付いていない未確定ローマ字と遅延復旧状態を破棄する。ホストが保持する既存 composition を強制書き換えしない。
未設定 compartment (`VT_EMPTY`) は無効フラグと解釈せず、通常入力を維持する。

参考: [Microsoft の SampleIME](https://github.com/microsoft/Windows-classic-samples/blob/main/Samples/IME/cpp/SampleIME/KeyEventSink.cpp)、[Chromium の context compartment 実装](https://chromium.googlesource.com/chromium/src/+/e723fd7cc353b569dbcf371b3d361eb4199a122e/ui/base/ime/win/tsf_bridge.cc)、[ITfCompartment::GetValue](https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itfcompartment-getvalue)。

## 自動回帰

- `tests/build_tests.ps1`: exit 0、`Total: 235 run, 0 failed`。
- corpus: `1807/2078 passed (87.0%)`、85% ガード通過。
- `tests/build_fkey_conversion_tests.ps1`: exit 0、`Total: 104 run, 0 failed`。
- 既存59ケースに、入力先なし・disabled・empty・両フラグ・read-only・状態取得失敗の6状態×7キー、動画→検索欄の2状態、フォーカス喪失の1ケースを追加。
- 既存キー回帰は編集可能な `InputContext` を渡すよう更新。期待値は変更せず、通常変換と暗黙確定を維持。
- 辞書同期 Copy-Item 全成功。11個のSKK辞書と `coverage-paradigms.tsv` の Debug 側SHA256一致を追加確認。
- 今回の変更ファイルの `git diff --check`: exit 0。

証拠: `tests/noneditable-shortcuts-core.log`、`tests/noneditable-shortcuts-key.log`、`tests/noneditable-shortcuts-dictionary-sync.json`。

## ビルド・配置

- VS 2026 Community 18.0、vs-mcp の `build_project` 成功。ソリューション構成 Release/Any CPU のTSFプロジェクトは x64 出力。
- VS の出力先は `build/x64/Release/GenerativeIME.Tsf.dll`。インストーラーの参照先 `src/GenerativeIME.Tsf/build/x64/Release` にDLLを同期してから `build_installer.ps1 -SkipRebuild -Version 0.2.69` を実行。
- サンドボックス内の installer publish は中間DLLの書き込み拒否。排他的ReadWrite open成功によりロックを除外し、通常ビルド環境で成功。
- 初回の配置要求は自動承認レビューで拒否されたため停止。先生が「修正版0.2.69をインストールする」と明示承認した後にUAC付きSafe更新を実行。
- 配置: 2026-10-12 14:05:39 JST、exit 0。55 payloadファイルの配置先SHA256がすべて一致。
- TSF DLL SHA256: `9FF5A9210593C0A13A06F9797596E895A8DEEA608D843687D06F1473CFEBA8B8`。
- インストーラー SHA256: `4786237C84EF0006FFB119B1B8C56129C8859361BBE5F9E0158BAA746E825765`。
- 新規Chrome PID46608のロード済みDLL/配置先DLLのPE時刻はともに1791781027。
- 既存の利用中Chromeは終了せず保持。すでに旧DLLを読み込んだアプリへの反映には再起動が必要。

証拠: `tests/noneditable-shortcuts-release.json`、`tests/noneditable-shortcuts-installer.log`、`tests/noneditable-shortcuts-install-result.json`、`tests/noneditable-shortcuts-payload.json`、`tests/noneditable-shortcuts-loaded.json`。

## 実画面 E2E マトリクス

| 対象・操作 | 期待 | 実測 |
|---|---|---|
| Chrome非入力領域にJ/K/L/←/→/0 | ページがキーを受信、compositionなし | 全6キー受信、composition 0件 |
| 上記の後に検索欄へフォーカス | 未確定文字が現れない | 値は空 |
| 続けてka、Enter | 新規入力だけ確定 | 「か」 |
| 読み取り専用欄にJ/K/L | 値を変更せずキー受信、compositionなし | 「変更しない」を保持、3キー受信、composition 0件 |
| YouTubeのL | 10秒早送り | 30秒→40秒 |
| YouTubeのJ | 10秒巻き戻し | 40秒→30秒 |
| YouTubeの→/← | 5秒ずつ移動 | 30秒→35秒→30秒 |
| YouTubeのKを2回 | 再生、停止 | paused=false→true |
| YouTubeの0 | 先頭へ移動 | currentTime=0 |
| YouTube操作後に検索欄へフォーカス | 未確定文字が現れない | 値は空、composition 0件 |
| YouTube検索欄で新規ka | 新規入力だけcomposition | 「か」 |

YouTube対象: [YouTube Creatorsのチャンネル作成・カスタマイズ解説](https://www.youtube.com/watch?v=aKydtOXW8mI)。専用プロファイルでログインせず、音声をミュートし、再生位置を30秒に準備した上で物理キーを送信。検索は送信せず、検証用Chromeは最後に終了、デバッガーもdetach。

`noneditable-shortcuts-e2e-summary.json` の9判定はすべてtrue。対象マトリクスの新規失敗0。
操作・要素探索・画面取得とDOM観測はvs-mcpを使用。チャットの既定接続が別VSへ固定されていたため、`invoke_noneditable_vs_mcp.ps1` から公式stdio proxyの `--sln` で対象を指定した。
`ui_send_keys` はキーが届かず、ローカルvs-mcpのINPUT構造体がx64の必要サイズ40バイトを満たさない実装であることを確認。物理キーだけ `send_noneditable_keys.ps1` で補完し、送信戻り値と前景PIDを検査。疑似DOM KeyboardEventではIMEを検証していない。
旧版での実画面比較はこの入力配送問題により未評価。`before` を含む試行記録は修正前の再現成功の証拠とは扱わない。

証拠: `tests/noneditable-shortcuts-after.json`、`tests/noneditable-shortcuts-after-transition.json`、`tests/noneditable-shortcuts-readonly.json`、`tests/noneditable-shortcuts-youtube.json`、`tests/noneditable-shortcuts-youtube-focus.json`、`tests/noneditable-shortcuts-youtube-search.json`、`tests/noneditable-shortcuts-youtube.png`。
