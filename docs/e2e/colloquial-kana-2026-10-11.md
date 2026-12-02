# 口語を標準形へ書き換えない（2026-10-11）

## 調査根拠

先生の「のみてぇなぁ」が「のみたいなぁ」になる報告を、実ユーザーの
`conversion-events.jsonl` で確認した。2026-10-11 06:06:38 UTC の変換では
「の／みてぇ／なぁ」へ分割し、みてぇの候補が「みたい／みてぇ」だった。
DeBERTa のスコアも標準形を優先した。06:07:12 UTC の通常確定が
全体読み「のみてぇなぁ → のみたいなぁ」の共有学習として保存されていた。

## 修正

MeCab の語彙素がかなだけで、入力表層のかなと異なる場合、その語彙素を
変換候補として生成しない。ひらがな／カタカナの違いは同じ読みとして扱う。
通常の分割、文節範囲の再生成、活用形の全体候補生成に適用した。
漢字候補による同音語変換は維持する。

現在の利用環境には `LearningStore` の同期・共有 API を使い、以下を適用した。
学習ファイルの既存行の直接編集や削除は行っていない。

- `のみてぇなぁ → のみたいなぁ` を候補除外。
- `みてぇ → みたい` を候補除外。
- `のみてぇなぁ → のみてぇなぁ` を最新の共有学習として追記。

適用前の学習・候補除外ファイルは `tests/build/colloquial-learning/` に保存した。
適用には `tests/correct_colloquial_learning.cpp` を用い、先に隔離ディレクトリで
動作確認した。別の `LearningStore` インスタンスから、変更の再照会を確認した。

## 検証マトリクス

| 観点 | 条件 | 結果 |
|---|---|---|
| ER: 報告の再現 | のみてぇなぁの初期選択が入力と一致 | PASS |
| EQ: 口語 | みてぇ、のみてぇ、のみてぇなぁ、のみてえなぁから「みたい」を生成しない | PASS |
| ST: 文節再生成 | 文節範囲を再生成しても標準形を候補へ追加しない | PASS |
| ST: 全体候補 | 活用形の全体候補にも標準形を追加しない | PASS |
| REG: 通常表現 | のみたいなぁの「たいなぁ」を維持 | PASS |
| REG: 同音語 | あめの通常の漢字変換を維持 | PASS |
| 共有学習 | 別インスタンスの照会で入力表現を優先、誤候補を除外 | PASS |
| コア | tests/build_tests.ps1 exit 0、SKIPなし | 231 run / 0 failed |
| コーパス | 85%ガードを維持 | 1807/2078 = 87.0% |
| 辞書同期 | 8辞書のソース／Debug SHA256一致 | PASS |
| キー・非同期ワーカー | tests/build_fkey_conversion_tests.ps1 | 59 run / 0 failed |
| 実ホスト: 報告の入力 | nomitexenaxa→Space→Enter | のみてぇなぁを保持 |
| 実ホスト: 未学習の口語 | mitexenaxa→Space | みてぇなぁを保持、みてぇの候補は原文のみ |
| 実ホスト: 標準形 | nomitainaxa→Space→Enter | 飲みたいなぁ |
| 実ホスト: 通常変換 | kaigi→Space→Enter | 会議 |
| 実ホスト: 範囲拡張 | みてぇなぁの先頭文節でShift+Right | みてぇな／ぁへ分割、表現を保持 |
| 配置照合 | 配布48ファイルのSHA256一致 | PASS |
| 新版読込み | Zed PID49520のメモリ内DLLと配置DLLのPE時刻 | 1791699891で一致 |

修正前は231 run / 7 failedで、今回追加した回帰テストのみ失敗した。
修正後は231 run / 0 failed。証跡は `tests/colloquial-kana-before.log`、
`tests/colloquial-kana-after.log`、`tests/colloquial-kana-dictionary-sync.json`、
`tests/colloquial-learning-apply.log`。

## 配置と実画面確認

2026-10-11 15:26 JST、0.2.63をSafe更新で配置。インストーラーexit 0。
起動済みアプリを終了しない更新であり、旧版を保持するアプリは次回起動から新版になる。
インストーラーSHA256は`935BF40BDCE941BA335AF540B8E30774BB174E4200C91831B0A72C287BA3A35A`。
配置TSF DLLのSHA256は`C5064ED34B50B1AECDBD0634B1843AE71A53083BD2BE9681E44C098BF77A0579`。

VS2026 Communityの接続を復旧し、既存.slnxの構成マッピングに依存しない検証用.slnで
TSFをRelease x64ビルドした。vs-mcp build_solutionは成功、失敗プロジェクト0。
そのDLLを含む0.2.63インストーラーを既存の配布依存物から作成した。
ソースの変更を含まない他プロジェクトの再ビルドは省略している。

15:31 JSTに起動したZed PID49520へVSからアタッチし、vs-mcpの画面取得で確認した。
物理キー入力にはcomputer-useのskyを使用した。vs-mcpのui_send_keysでは
このセッションの入力が反映されなかったため、成功した入力だけを検証として採用した。
保存ダイアログはvs-mcpのui_find_elements・ui_set_value・ui_clickで操作した。
既定フォルダーへ保存された検証ファイルは、今回作成したものだけを
`tests/colloquial-kana-ui-input.txt`へ移動した。既存のユーザー文書は編集していない。

証跡は`tests/colloquial-kana-ui.png`、`tests/colloquial-kana-ui-events.jsonl`、
`tests/colloquial-kana-ui-debug.log`、`tests/colloquial-kana-loaded.json`、
`tests/colloquial-kana-installed-payload.json`、`tests/colloquial-kana-install-result.json`。
Kudaki接続後はWBSをMCPの承認済みpropose経由で更新した。

## 別途確認が必要な観測

- 範囲拡張後のShift+Leftでは、Zedがコンポジションを終了し文字選択へ移行した。
  原文は保持したが範囲縮小の成功とは扱わない。06:34:28 UTCの
  `abandoned: host_terminated`とDebug出力で確認。今回のかな語彙素修正との
  因果・旧版との違いは未調査で、別の操作経路としてWBSへ残す。
- 未学習の`のみてえなぁ`では「てえ」を保持し標準形への書換えは発生しなかったが、
  モデルが「のみ」を固有名詞の「能美」へ昇格した。通常形の「飲みたいなぁ」と
  同じ分割ではない。誤結果は確定せず取消した。口語の動詞境界・同音語順位は
  今回の標準形生成抑止より広い問題であり、改善済みとは報告しない。
