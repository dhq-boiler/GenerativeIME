# JMdict由来のことわざ・慣用句辞書

## 法律用語辞書

`SKK-JISYO.legal.utf8` も James William BREEN / EDRDG のJMdict加工物で、CC BY-SA 4.0で配布する。原典・利用条件・著作権表示は下記と同じ。EDRDGによる製品の推奨・承認を示すものではない。

- 取得日: 2026-11-17
- 取得元: https://www.edrdg.org/pub/Nihongo/JMdict_e.gz
- 元gzip SHA256: `42bd8fbc917bc039a1d4f4da0e75a1f5e03ba342b51b51ddc89a95f713ca6cec`
- 加工: `field=law` の語義を選び、読み・語義の表記制限を適用。不規則・旧仮名・検索専用形を除き、読みをひらがなに正規化して重複除去。解説・例文は含めない。
- 再生成: `python scripts/build_legal_dictionary.py --source <local-JMdict_e.gz>`
- 生成統計と出力SHA256: `tests/legal-dictionary-summary.json`

補充データ `legal-supplement.tsv` は、裁判所の手続案内・書式名等を参照して読みを編集した57組を含む。参照先と編集方針は `docs/e2e/legal-dictionary-2026-11-17.md`。この補充データもCC BY-SA 4.0で配布し、生成時にJMdict抽出分へ併合する。

法律分類の付いた語を収録するもので、法律用語や現行法令名の網羅性・現行性を保証しない。

このパッケージの `SKK-JISYO.phrases.utf8` はJMdictのデータを利用する。
著作権者はJames William BREENおよびElectronic Dictionary Research and Development Group（EDRDG）。EDRDGによる製品の推奨・承認を示すものではない。

データおよびその加工物のライセンスは [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/)。元データの権利表示を維持し、この抽出辞書を同ライセンスで配布する。プログラム自体のライセンスとは別である。

- 原典と説明: https://www.edrdg.org/jmdict/j_jmdict.html （同梱 `documentation.html`）
- EDRDG利用条件: https://www.edrdg.org/edrdg/licence.html （同梱 `licence.html`）
- CC BY-SA 4.0全文: https://creativecommons.org/licenses/by-sa/4.0/legalcode
- 取得元: http://ftp.edrdg.org/pub/Nihongo/JMdict_e.gz
- 今回の元gzipのSHA256: `89777236dbf06f4d7b01c6dbff5e1f707978ddd067061b66bcb782d1f24e6ed3`

加工内容: proverb/idiomatic expressionと分類された語義を選択し、語義と読みの表記制限を適用。不規則・旧仮名・検索専用形を除外。読みをひらがなへ正規化し、入力を分断する読点・空白を読みから除去。表記を重複除去してSKK形式へ変換。意味解説・例文は抽出していない。

更新手順: 公式配布先から最新版 `JMdict_e.gz` を取得し、リポジトリの `python scripts/build_phrase_dictionary.py --source <local-JMdict_e.gz>` を実行。テスト・辞書同期を実施してから新しい辞書とこの出典表示を同梱して配布する。辞書更新時に元ファイルのSHA256も更新する。

## KANJIDIC2・JMdict候補補充と活用形

`SKK-JISYO.coverage.utf8` と `coverage-paradigms.tsv` は James William BREEN / EDRDG の KANJIDIC2・JMdict の加工物で、CC BY-SA 4.0で配布する。取得日2026-10-11。
- KANJIDIC2: https://www.edrdg.org/kanjidic/kanjidic2.xml.gz
- KANJIDIC2説明: https://www.edrdg.org/kanjidic/kanjidic2_dtdh.html
- JMdict: https://www.edrdg.org/pub/Nihongo/JMdict_e.gz
- KANJIDIC2 SHA256: `91a70dff7bb2e4617027574e889c10bf96b907233d682baa4d9cf07e4c626157`
- JMdict SHA256: `4855280c53bfd52c41194af2da37b7190a7b8c170f379d643555820dc9f5d10e`

加工内容: JIS X0208と常用漢字の日本語音訓（不足2字は名乗り・部首名）を抽出。JMdictの語義・読み・表記制限と品詞を適用し、ひらがな読みと表記の組を抽出。現代語・文語の活用形を規則生成し語幹と語尾へ分解。検索専用形、区切り記号を含む読み・表記、不明な活用分類は除外。意味・例文・SKIP等の第三者検索コードは利用しない。

再生成: `python scripts/build_coverage_dictionary.py --kanjidic <kanjidic2.xml.gz> --jmdict <JMdict_e.gz>`。対象一覧は `corpus/coverage/characters.tsv`、未対応の語形は `corpus/coverage/unsupported.tsv`、生成統計・出典ハッシュは `tests/kanken-generation-summary.json`。生成後は独立例・全対象候補照合・コーパス回帰を実施して同梱辞書を更新する。

## 候補表示用の漢字画数・難易度表

`src/GenerativeIME.Tsf/kanjistrokes.inc` は James William BREEN / EDRDG の KANJIDIC2 から、各漢字の Unicode 符号位置と最初の `misc/stroke_count` を抽出し、符号位置順に整列した加工物。画数表を [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) で配布する。

- 原典は [KANJIDIC2](https://www.edrdg.org/kanjidic/kanjidic2.xml.gz)。使用した gzip の SHA256 は `91a70dff7bb2e4617027574e889c10bf96b907233d682baa4d9cf07e4c626157`。
- 難易度は [mimneko/kanji-data](https://github.com/mimneko/kanji-data/tree/0be3577f7939ec85d2b4e373a7a94262e7449e13)（CC0-1.0）の「漢検漢字辞典漢字.csv」の「漢字テキスト」と「漢検級」を照合。10級から1級までの順に数値化し、1/準1級は準1級と1級の間、配当外と未収録は最後に置いた。
- 再生成コマンドは `python scripts/build_kanji_strokes.py --source <kanjidic2.xml.gz> --kanken <漢検漢字辞典漢字.csv>`。
