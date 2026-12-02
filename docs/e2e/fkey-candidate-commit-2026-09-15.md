# F6〜F10後の旧候補確定の回帰検証

## 原因と変更

F6〜F10の処理は候補ウィンドウを隠すだけで、`m_bunsetsuList`を保持していた。
Enterと自動確定は文節変換の分岐を先に評価するため、文字種変換結果ではなく古い文節候補を確定していた。
文字種変換時に文節変換を終了し、全読み・文節の非同期再順位付けの世代も進める。

## 観点と結果

仕様に基づく回帰テスト。`tests/fkey_conversion_test.cpp`で実際の`CTextService`のキー・確定処理を呼ぶ。
候補状態を直接準備し、TSF compositionは最小のスタブ、文書コンテキストはnullとする。
学習ストアは接続せず、実ユーザーの学習を変更しない。

| ID | 条件 | 操作 | 期待 | 結果 |
|---|---|---|---|---|
| EQ-1 | 未変換入力 | F6〜F10 × Enter/自動確定 | 選んだ文字種で確定 | 10/10 PASS |
| EQ-2 | 全読みの候補あり | F6〜F10 × Enter/自動確定 | 旧候補を確定しない | 10/10 PASS |
| ST-1 | 複数文節・後方文節にフォーカス・先頭以外の選択あり | F6〜F10 × Enter/自動確定 | 文節状態を解消し、全読みの文字種変換結果を確定 | 10/10 PASS |
| ER-1 | 文字種変更前に発行された再順位付け結果 | 文字種変更後に全読み・文節の結果ハンドラーを呼ぶ | 古い候補状態を復元しない | 上記30ケース内でPASS |

`kaigi`の期待値: F6=`かいぎ`、F7=`カイギ`、F8=`ｶｲｷﾞ`、F9=`ｋａｉｇｉ`、F10=`kaigi`。

修正前: `tests/fkey-before.log` — `Total: 30 run, 10 failed`（複数文節の10ケース）。
修正後: `tests/fkey-after.log` — `Total: 30 run, 0 failed`（遅延応答の検証も追加）。

既存回帰: `tests/build_tests.ps1`、`tests/fkey-core.log` — `Total: 209 run, 0 failed`。
辞書同期成功、corpus `1807/2078 passed (87.0%)`。

VS2026 Community Debug x64 DLLビルド成功（exit 0、警告0・エラー0）。
ログ: `tests/fkey-native-fixed.log`、成果物: `build/x64/Debug/GenerativeIME.Tsf.dll`。
実行環境に存在した`Path`/`PATH`重複は、MSBuild子プロセスに渡す環境のキー正規化で解消した。

実行: `powershell -NoProfile -ExecutionPolicy Bypass -File tests/build_fkey_conversion_tests.ps1`。
VS2026 C++環境と、Debug出力先に既存の依存DLLが必要。

## 検証範囲

上記はネイティブの状態遷移検証であり、実アプリへのTSF文書書き込み・候補ウィンドウの描画確認ではない。
インストール済みIMEの更新、実ホストで候補表示→Fキー→確定する確認は未実施。
