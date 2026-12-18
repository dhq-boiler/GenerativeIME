# 文節調整後の候補選択と確定

「かいぎ」で「会議」から「懐疑」に仮選択を移し、次の各操作後に Enter で確定する。候補ウィンドウの選択語と残りの文節を連結した文字列が、確定前後の本文と確定履歴に一致し、確定が一度だけ行われることを確認した。

| 開始状態と操作 | 修正前 | 修正後 |
| --- | --- | --- |
| 読み全体の候補から Shift＋←、Space | キーの事前判定で失敗 | PASS |
| 1文節から Shift＋←、Shift＋→、Space | PASS | PASS |
| Shift＋←、Backspace、Space で再変換して選び直す | 古い文節が残った | PASS |
| Shift＋←、候補を非表示、Space で開き直して選び直す | 再表示に失敗 | PASS |

再表示の初回テストではメッセージウィンドウを初期化していなかったため、実ホストでの再現は未確認。最終テストでは初期化してから再表示し、調整後の読み「かい」と選択の維持も確認した。

テストは `tests/fkey_conversion_test.cpp` の `TestResizeCommit` で実際の候補ウィンドウと `OnTestKeyDown`、`OnKeyDown` を通す。TSF の文書と編集範囲はテスト用の代替実装を使用した。外部アプリでの確認は行っていない。

- `tests/build_fkey_conversion_tests.ps1` は修正前に `Total: 216 run, 3 failed`、最終確認で `Total: 216 run, 0 failed`。
- `tests/build_tests.ps1` は `Total: 261 run, 0 failed`。コーパスは `1807/2078 passed (87.0%)`。
- SKK 辞書・活用規則13件、MeCab 辞書19件は Debug 出力と同期元の SHA-256 が一致した。
