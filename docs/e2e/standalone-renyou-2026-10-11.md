# 単独の連用形候補 — 2026-10-11

先生の「のみ→飲み」と同様語への対応依頼。SKKの送り仮名コードを保持し、五段のイ段連用形と一段の語幹を候補へ補う。終止形がMeCabで動詞として解析され、活用型と生成候補の読みが一致する場合のみ採用する。名詞・助詞に解析された入力にも適用し、複数文節へ分割された単独連用形は全体候補として選択可能にする。既存同音語と原文候補は保持する。上流辞書と期待値の変更なし。

## 回帰確認

- コア: `tests/standalone-renyou-core.log`、`Total: 232 run, 0 failed`、corpus `1807/2078 passed (87.0%)`。
- キー・ワーカー: `tests/standalone-renyou-workers.log`、`Total: 59 run, 0 failed`。
- のみ/よみ/かき/およぎ/はなし/まち/あそび/かい/とり/たべ/みの11例を通常分割と範囲再生成で確認。同音語保持、助詞・助動詞の先頭保持、形容詞からの誤合成防止、前回の口語保持テストも成功。
- 8辞書のDebug配置SHA256一致: `tests/standalone-renyou-dictionary-sync.json`。

## ビルド・配置

VS 2026 Communityのvs-mcpでRelease|x64ビルド成功。一時的なネイティブ専用solutionを使用し、検証後に削除して元のGenerativeIME.slnxへ戻した。installer0.2.64はSkipRebuildで変更済みTSFと既存の他コンポーネントを梱包。15:49 JSTにSafe配置exit0、48ファイルSHA256一致。

証拠: `tests/standalone-renyou-release.log`、`standalone-renyou-installer.log`、`standalone-renyou-install-result.json`、`standalone-renyou-payload.json`。配布EXE SHA256: `3D927EDD0B5AE14739CDD2806370AB72B357B44F2A23A5294B11CF5A445C3DF5`。

## 実画面マトリクス

新規メモ帳PID5776。メモリ内DLLと配置DLLのPE時刻1791701289が一致。vs-mcpでデバッグ接続しUI画面を取得、computer-useのskyでローマ字を物理キー入力した。既存文書とは別の検証用タブを使用。確認後はデバッグをdetachし、アプリは維持。

|入力|観測|結果|
|---|---|---|
|のみ + Space|飲みが候補3、Down2回とEnterで飲みを確定|PASS|
|たべ + Space|食べが候補2、DownとEnterで食べを確定|PASS|
|あそび + Space|遊びが候補1、Enterで確定|PASS|
|みてぇなぁ + Space|みてぇ/なぁ、標準形へ変更されず確定|PASS|
|かいぎ + Space|会議が候補1、Enterで確定|PASS|

この範囲で新規失敗0。最終画面 `tests/standalone-renyou-ui.png`、イベント `tests/standalone-renyou-ui-events.jsonl`、読込確認 `tests/standalone-renyou-loaded.json`。

候補の絶対固定は行わない。モデルはのみで能美、たべで田部を先頭へ順位付けする場合があるが、連用形候補を選択・確定できる。同音語順位とZedの範囲縮小時の終了は既存の別タスクで追跡する。起動中の旧版ホストは次回起動から新版を使用する。
