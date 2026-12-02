# カタカナ表記を英字候補より先にする（2026-10-02）

「こんぴゅーたー」で辞書先頭の「コンピューター」がDeBERTa再順位付け後に「Computer」より下がることを変換イベントで確認した。先生の追加指示により他のカタカナ語にも共通適用する。

カタカナ表記と英字表記の候補スロットだけを安定して並べ替え、カタカナ表記を先にする。全角・半角カタカナ、長音・中点、英字の大小文字・全角英字・空白入り表記を扱う。英字候補は削除しない。漢字・ひらがな・記号の位置、各表記種別内のモデル順位、学習記録そのものは保持する。初期候補、学習後、単独候補と文節のモデル再順位付け、モデルの無効スコア・候補数制限時にも適用する。

## 検証マトリクス

| 観点 | 結果 |
|---|---|
| コンピューター／ソフトウェア／インターネット／アイスクリーム | 英字を学習済みでもカタカナが先 |
| 全角英字・半角カタカナ・長音・中点・空白入り英字 | コアテストPASS |
| 候補保持・他種別の位置・同種別内の安定性・再適用 | コアテストPASS |
| 空候補・カタカナなし・長音のみ・数値のみ | コアテストPASS |
| モデル未採点・1件採点・カタカナが未採点末尾 | コアテストPASS |
| 単語単独・日本語文脈・英語文脈の実モデル | 4語×3文脈PASS、全32 run / 0 failed |
| 実単独ワーカー・実文節ワーカー・学習なし初期文節 | PASS、F6〜F10等の回帰込み35 run / 0 failed |
| コア・コーパス・辞書同期 | 221 run / 0 failed、1807/2078 = 87.0%、同期成功 |
| VS 2026 Community Release x64 | exit 0 |
| 実ホスト画面 | vs-mcp接続先取得不可のため未検証 |

Releaseビルドは環境変数PATH／Path重複で2回停止し、規約どおりfixerへ引き継いだ。子プロセス環境辞書の再構築で成功。コード・期待値の変更による回避なし。実文節ワーカーテストの最初のfixtureは1文節で、仕様上ワーカーが起動しないため失敗した。2文節fixtureへ修正し、表記順位のアサーションを維持した。

証拠: `tests/katakana-latin-core.log`、`tests/katakana-latin-model.log`、`tests/katakana-latin-workers.log`、`tests/katakana-latin-release-fixer.log`。

## 配置

更新用インストーラー0.2.56作成済み。NuGetへの接続でpublishが停止したため、既存のローカルパッケージを指定して復元・publish成功。`installer/build/GenerativeImeInstaller.exe` と `tests/katakana-latin-installer-offline.log` 参照。

先生から実インストールと管理者昇格の明示承認を受け、0.2.56をSafe更新で配置した。2026-10-02 00:55 JSTにインストールexit 0。配布48ファイルすべての配置SHA256一致を確認。配置Loader経由で拡張COM生成 `0x00000000`、旧インターフェースとCOM同一性PASS。実行中のアプリを終了せず更新した。稼働中の旧版プロセスは次回起動で新版へ移行する。

証拠: `tests/katakana-latin-install-result.json`、`tests/katakana-latin-install-stdout.log`、`tests/katakana-latin-installed-payload-check.json`、`tests/katakana-latin-installed-com.log`。通常起動は管理者権限不足で開始できず、承認前のUAC昇格は自動承認レビューに拒否されたが、先生の承認後は成功した。配置後もvs-mcpに接続先がなく、実ホスト画面の入力確認は未検証。
