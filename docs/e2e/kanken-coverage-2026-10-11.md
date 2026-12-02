# 漢字・語彙・活用範囲の拡充（2026-10-11）

## 対象と保証の区別

漢検1級のJIS第一・第二水準を目安に、JIS X0208の6,355字と常用漢字を合わせた6,359字を対象とする。KANJIDIC2の対象音訓18,571組を実装のLookupへ照合し、全件候補内に存在した。日本語音訓がない碵・鬥は出典の名乗り・部首名7組を利用し、音訓とは区別して記録した。

JMdictの読み・表記・語義制約に合う283,396語彙組を抽出。単字と合わせた基礎候補は295,262組、204,895読み。現代・文語58分類から3,914,590件の活用レコードを生成し、51,588語幹と71規則へ圧縮した（重複生成レコードを含む）。基礎辞書8,475,076 bytes、活用表1,657,021 bytes（再生成時に変わり得る）。

公式漢検の全出題語彙の閉じた一覧は確認できていない。有限の接続範囲を生成しており、あらゆる助動詞連鎖や歴史的な音変化の完全対応を保証しない。未対応8組は `corpus/coverage/unsupported.tsv` に公開する。基本形候補は保持し、根拠のない活用を推測しない。

## 実装

上流SKKは変更せず、`SKK-JISYO.coverage.utf8` と `coverage-paradigms.tsv` を追加。Lookupで既存候補の後ろへ補充する。補充候補を通常の文節結合・予測の根拠にしない。textserviceでは出典と活用規則で読みを保証した候補をMeCabの単一語判定で削除しない。ユーザー辞書・学習・文脈順位は継続する。

生成器は `scripts/build_coverage_dictionary.py`。出典のURL・SHA256・CC BY-SA 4.0・加工内容は同梱 `third_party/skk/licenses/JMdict/NOTICE.md`。KANJIDIC2説明も同梱する。

## 検証状況

- Python独立例：4テスト、失敗0。特殊五段・サ変・カ変・形容詞・文語・読み表記制約を含む。
- 対象字のLookup：6,359字・18,571組、欠落0。
- 代表15読みのLookupと候補根拠照会：296us（Debug、最終回帰1回の観測）。
- 初回の補充辞書による回帰2件は、美しくない／楽しくないの文節結合を基礎辞書へ限定して解消。232 run, 0 failed、corpus1807/2078=87%。
- 追加テスト後の234件の最初の実行は成功。その後モデルテストと同じ出力先を並行使用したため辞書が競合し4失敗。モデルテストもmecab.dllのコピー時にロック失敗。先生の「再実行してみて」「順番に再実行する」を受け、順次実行で解消。最終コア234 run, 0 failed（exit0）、corpus1807/2078=87%、モデル35 run, 0 failed、キー/ワーカー59 run, 0 failed。テスト期待は変更していない。
- 10辞書・規則ファイルのDebug/Release SHA256一致：`tests/kanken-dictionary-sync.json`。
- VS2026 Release|x64ビルド成功：`tests/kanken-release.log`。
- 0.2.65インストーラー作成済み：`tests/kanken-installer.log`。2026-10-11 17:08 JST Safe配置exit0、51配置ファイルのSHA256一致。インストーラーSHA256: `E4B3F1A84D27A0B500927F2491610E31217D3F272268E1BE5D63956D58B913D0`。

全活用の実装Lookup照合は `test_runner.exe --coverage-audit tests/build/kanken-sources/generated-forms.tsv` で実行。3,914,590レコード、欠落0、exit0。`tests/kanken-runtime-audit.log` に保存。生成規則の文法検証とは区別し、独立した期待例とレビューも実施した。

拡充した固定対象集合の回帰・配置・実画面確認を実施済み。上記「対象と保証の区別」の制約は残る。

## 実画面確認

新規メモ帳PID50752のメモリ内DLL時刻1791703612が配置DLLと一致。vs-mcpでデバッグ接続し、UI検索・クリック・画面取得を実施。ローマ字はcomputer-useのskyで物理キー入力し、既存文書とは別の検証タブを使用した。旧メモ帳はvs-mcpのCloseボタンのInvokePatternで通常終了、再起動時に既存タブを復元。確認後はデバッグをdetachしアプリを保持。

|入力|選択・確定結果|判定|
|---|---|---|
|のみ|飲み（順位変更後の候補6を選択）|PASS|
|そご|齟齬（順位変更後の候補5を選択）|PASS|
|ひんしゅく|顰蹙（候補2）|PASS|
|むさぼった|貪った|PASS|
|よさそう|良さそう（候補2）|PASS|
|たずぬる|尋ぬる|PASS|
|のみてぇなぁ|のみてぇなぁ（標準形への変更なし）|PASS|
|とうがまえ|鬥（部首名、候補2）|PASS|
|きません|来ません|PASS|
|かいぎ|会議|PASS|

10ケース、新規失敗0。候補の絶対固定はせず、同音語・文脈による順位変更は維持している。希少語が常に先頭になる保証ではない。未対応語形8組と文語音変化・無制限の助動詞連鎖は別の制約として保持。

メモ帳の検証終了時WorkingSet359,473,152 bytes、PrivateMemory334,864,384 bytes（モデル・辞書・アプリ全体、辞書追加分だけの測定ではない）。

証拠: `tests/kanken-ui.png`、`kanken-ui-events.jsonl`、`kanken-ui-input.txt`、`kanken-loaded.json`、`kanken-install-result.json`、`kanken-payload.json`、`kanken-core-final.log`、`kanken-ranker.log`、`kanken-workers.log`。基礎辞書と活用表の同期先はいずれも配置payloadを含むSHA256検証済み。

追加全量マイニングと0.2.66の配置・実画面結果は [追加調査報告](kanken-mining-2026-10-11.md) を参照。
