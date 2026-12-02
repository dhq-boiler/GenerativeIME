# 漢字・活用候補の追加全量マイニング

2026-10-11、先生の「長時間マイニングれっつごー」により件数制限なしで実施。実行器は `scripts/mine/mine_full_coverage.ps1`。各実行のバイナリ・辞書・出力を `tests/build/mining/<RunName>/` に分離し、既存の採掘成果を上書きしない。

## 発見・独立評価

初回はSKK送り仮名あり15,663項目から2,474語を検証し、生成49,326形のうち43,752形がUniDic-Liteの読み・語彙素検証を通過。41,217読みを調査し、Lookupに存在しない1,927組を発見した。これは辞書候補の不足であり、文節変換を含む実画面の誤変換件数ではない。

生成側とは別のread-only評価で、次の45組を除外した。

|対象|件数|除外理由|
|---|---:|---|
|問う・請う・恋う|9|問った・請った・恋った等の誤促音便。ウ音便を使う|
|通る|9|とうられた等。原典の仮名遣い注釈が「とお」を指定|
|気付く|18|きずいた等。原典の仮名遣い注釈が「きづ」を指定|
|心行く・過ぎ行く・立ち行く|9|行いた等の誤イ音便。促音便を使う|

青白む→青白んだは正当なマ行撥音便として採用。採掘器は仮名遣い注釈を除外し、不規則音便を修正した。ウ音便の特例は表記と読みの組で判定し、たゆたう／たゆとう、たまう／たもうを区別する。

修正後1,882組・1,873読みを `corpus/coverage/mined.tsv` に固定。独立評価で、初回との差45組が上記除外集合と完全一致し、余計な追加・削除・既知誤候補の残存がないことを確認した。AUTO/REVIEWの順位診断結果は先頭候補の上書きに使用していない。

## 実装・配布

`scripts/mine/build_mined_dictionary.py` で `SKK-JISYO.mined.utf8` を再生成。Lookupの既存候補へ末尾補充し、直接エントリ・予測・最長接頭辞・文節境界の根拠にしない。MeCab単独の形態素判定で補充候補を捨てない既存経路を利用する。

原典SKKの著作権・GPL第2版以降のヘッダーを全文保持。原典と採用表のSHA256を記載し、GPL本文と加工表示を `licenses/SKK/` として同梱。JMdict由来のCC BY-SA辞書とはファイルと権利表示を分離する。採用表から再生成した辞書はSHA256一致。

0.2.66をVS2026 Community Release|x64でビルドし、17:36 JSTにSafe配置exit0。54配置ファイルのSHA256がpayloadと一致。11辞書・規則ファイルのDebug/Release同期も全件一致。インストーラーSHA256: `9E3D59F3F538369DE29225F2D5408AC1038CBFC4DAB399ADB513FEDC90D1ED74`。

## 検証

- `tests/build_tests.ps1`: exit0、234 run, 0 failed。
- コーパス: 1807/2078=87.0%、85%以上の基準を維持。
- 実モデル: 35 run, 0 failed。共有出力先のテストは順次実行。
- 実装Lookup監査: 追加1,882組、欠落0、exit0。
- 補充後の再採掘: 2,468語、生成48,387形、読み・語彙素検証43,625形、41,114読み。Lookup候補の不足0。モデルや学習を用いない順位診断ではOK36,704、RANK511、AUTO1,383、REVIEW2,516。順位差は変換誤りと同一視しない。
- `git diff --check`: exit0。

新規メモ帳PID38200が新版DLLを保持。メモリ内PE時刻1791707571が配置DLLと一致。vs-mcpでデバッグ接続、UI検索・クリック・画面取得を実施し、computer-useのsky物理キー入力で検証した。確認後はdetachし、検証タブと既存文書を保持した。

|入力|選択・確定|結果|
|---|---|---|
|あたためなおさない|温め直さない|PASS|
|かいおいた|買い置いた|PASS|
|あおじろんだ|青白んだ|PASS|
|のみてぇなぁ|のみてぇなぁ|PASS|
|のみ|飲み（候補6）|PASS|

全5件のcommitで `edit_session_succeeded=true`。高速のEnter連続操作直後に次の入力が「かいおい」と「た」に分かれた観測が1回あり、取消後、個別タブで読み全体を確認して検証した。候補補充との因果・旧版比較は未確認で、別の入力状態調査として追跡する。画面確認全般が無欠陥とは宣言しない。

## 保証の範囲と残課題

この採掘器はSKKの送り仮名・UniDicで検証できる有限の活用形を対象とする。漢検の全出題語彙や無制限の助動詞連鎖の完全保証ではない。従来のJMdict未対応8語形は基本形候補を保持し、今回の採掘結果と混同しない。これらは口語の非標準語尾、品詞未指定、終止形と品詞ラベルの不一致、語幹型の古サ変などを含み、根拠のない規則で0件にしない。

証拠: `tests/kanken-mining-full.log`、`kanken-mining-final.log`、`kanken-mining-reading-rules.log`、各採掘manifest/result、`kanken-mined-core.log`、`kanken-mined-ranker.log`、`kanken-mined-audit.log`、`kanken-mined-release.log`、`kanken-mined-installer-final.log`、`kanken-mined-install-result.json`、`kanken-mined-payload.json`、`kanken-mined-dictionary-sync.json`、`kanken-mined-loaded.json`、`kanken-mined-ui-events.jsonl`、`kanken-mined-ui-input.txt`、`kanken-mined-ui.png`。
