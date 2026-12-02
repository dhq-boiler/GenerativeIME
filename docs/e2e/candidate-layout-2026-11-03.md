# 通常変換と入力中予測の候補ウィンドウ統一

入力中予測のレイアウトを基準に、通常変換にも同じ見出し行を設けた。
候補行の開始位置、行高、番号、余白、区切り線、選択表示は共通の描画処理を使う。
通常変換は「変換候補 · Space / ↓ で選択」、予測は従来の案内を表示する。
候補数に応じてウィンドウの高さが変わる仕様は維持する。

## 検証マトリクス

| 観点 | 結果 |
|---|---|
| 文脈予測9件の見出し・番号・選択行 | PASS。精度向上／精度評価／精度改善を表示 |
| 予測から通常変換への切替 | PASS。事例／辞令と通常変換の案内を表示 |
| 両表示の配置 | PASS。同じ位置・幅184px、見出しと候補行の開始位置・余白・選択背景が一致 |
| 実際のTryConvertAsyncによる1件表示 | PASS。届きました、通常変換の案内、先頭確定0 |
| 通常変換から予測へ戻す | PASS。文脈予測の見出しに復帰 |
| 明示選択 | PASS。選択ボタン操作後、入力表示が精度向上になる |
| コア | tests/build_tests.ps1 exit 0、Total: 242 run, 0 failed |
| コーパス | 1807/2078 passed (87.0%) |
| キー・コントローラー回帰 | tests/build_fkey_conversion_tests.ps1 exit 0、Total: 136 run, 0 failed |
| Releaseビルド | VS2026 Community v18、GenerativeIME.Tsf、成功 |
| 辞書同期 | 11辞書＋活用規則のDebug/Release計24件、SHA256一致 |

## 画面確認方法と証跡

確認用ホスト `fkey_conversion_test.exe --prediction-preview` をVSへattachし、
vs-mcpのui_find_elements・ui_clickで表示と切替を操作した。
既存MCP接続が別ソリューションに固定されていたため、公式StdioProxyの
`--sln` で先生承認のGenerativeIME別ウィンドウを指定した。
vs-mcpの候補窓キャプチャが黒くなるため、computer-useのget_window_stateで描画を比較した。
インストール済みIMEを同ホストへ読み込むとRelease/Debugのprotobufが衝突したため、
プレビュー起動時のみImmDisableIMEで無効化した。製品側のIME動作には適用しない。
非表示指定で起動された場合も確認画面を表示するようにした。
確認用ウィンドウは閉じる操作で終了し、デバッガーDesign状態を確認済み。

- tests/candidate-layout-core.log
- tests/candidate-layout-controller.log
- tests/candidate-layout-release.log
- tests/candidate-layout-dictionary-sync.json
- tests/candidate-layout-prediction-uia.json
- tests/candidate-layout-conversion-uia.json
- tests/candidate-layout-real-conversion-uia.json

確認用ホストで実際の候補描画・変換処理を検証した結果であり、外部アプリのTSF接続検証とは区別する。
作業ツリーとRelease DLLまで反映済み。稼働IMEへの配置、インストーラー作成、公開は未実施。
