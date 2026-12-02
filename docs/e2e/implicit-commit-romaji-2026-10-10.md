# 暗黙確定後の子音・母音結合（2026-10-10）

## 原因と修正

Enterなしで変換を確定して次の子音を入力した後、旧コンポジションの終了通知が届くと、`OnCompositionTerminated` が新しいローマ字バッファも無条件に消去していた。
「会議」を暗黙確定して `k` を入力し、旧終了通知の後に `a` を入力するテストで、`ka → か` にならないことを再現した。

現在のコンポジション以外からの終了通知は状態を変更しない。
IME自身の確定・取消および新規開始時の残存コンポジション終了では、旧オブジェクトをAddRefで保持してからサービスの現在コンポジションを切り離す。
ホストが範囲の変更やEndComposition中に終了通知を再入させても、次の入力を消去しない。操作後に保持参照を解放する。
現在のコンポジションに対するホスト終了通知のリセットと、既存の未解決ローマ字救済処理は維持する。

## 自動検証

| 観点 | 保証 | 結果 |
|---|---|---|
| EQ/ST: 単語・複数文節 | `K` で会議を暗黙確定した後、旧終了通知を受けても `A` と結合して「か」になる | 各PASS |
| ST: 開始前・開始後 | 次のコンポジション開始前でも開始後でも子音を保持。開始済みの新コンポジションも保持 | 各PASS |
| REG: 現在の終了 | 現在のコンポジション終了時はバッファ・変換状態をクリア | PASS |
| ER: 再入通知 | 実CEditSessionのEndCommit・EndCancel中に終了通知を同期再入しても `k+a` が結合 | 各PASS |
| キー・ワーカー | 既存F6〜F10、文脈順位付け、上記7ケース | 46 run / 0 failed |
| コア・コーパス | `tests/build_tests.ps1` exit 0、SKIPなし、辞書同期成功 | 225 run / 0 failed、1807/2078 = 87.0% |
| Release | VS 2026 Community、Release x64 | exit 0 |
| インストーラー | 0.2.59 | exit 0 |
| 配置 | 2026-10-10 16:09 JSTのSafe更新、48ファイルSHA256一致、LoaderのCOM生成と同一性 | exit 0 / PASS |
| 実ホスト画面 | vs-mcp未接続 | 未検証 |

修正前の終了通知テストは44 run / 4 failed。修正後は再入通知2ケースも加えて46 run / 0 failed。
画面操作を伴う実ホストUI E2Eとは区別し、実ハンドラーと編集セッションによる状態遷移を検証した。
インストーラーpublishにはネットワーク制限によるNuGet監査情報取得警告NU1900があるが、ビルドは成功している。

## 証跡

`tests/implicit-romaji-before.log`、`implicit-romaji-final.log`、`implicit-romaji-core.log`、`implicit-romaji-release.log`、`implicit-romaji-installer.log`。
配置結果は `implicit-romaji-install-result.json`、`implicit-romaji-installed-payload.json`、`implicit-romaji-installed-com.log`。
旧版を読み込んでいるアプリへの修正適用は次回起動時となる。
