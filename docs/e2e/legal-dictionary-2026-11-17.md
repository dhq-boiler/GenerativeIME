# 法律用語の候補補充（2026-11-17）

目的は、法律分野の読みを一括入力し、専門的な複合語・手続名を選べるようにすること。候補の先頭固定や現行法令の網羅性は保証しない。

## 収録と出典

`third_party/skk/SKK-JISYO.legal.utf8` を既存の主辞書・人名・地名・慣用句の後に読み込み、共有する読みでは既存候補の末尾へ併合する。法律分類語940項目から抽出した1,003組は既存辞書にも存在したため、これを新規語彙追加としては数えない。手編集の複合語57組を併合した結果、辞書全体は1,015読み・1,059組、他の同梱辞書にない読みと表記は55組となった。

- JMdict公式: https://www.edrdg.org/jmdict/j_jmdict.html
- データ取得元: https://www.edrdg.org/pub/Nihongo/JMdict_e.gz
- 取得日: 2026-11-17
- gzip SHA256: `42bd8fbc917bc039a1d4f4da0e75a1f5e03ba342b51b51ddc89a95f713ca6cec`
- 出力SHA256: `5a2012e2860f0dbfb448b4c6d0399daa738452477440b320a4d2ac53bf0e33c9`

JMdictは語義の `field=law` を選択し、語義・読みの表記制限を適用。旧仮名・不規則・検索専用形を除外。読みをひらがなへ正規化し、重複を除く。意味・例文は収録しない。

補充は `third_party/skk/legal-supplement.tsv` に読み順でなく追記単位で保持し、生成時に読み順へ整列する。以下の一次資料で手続名・書式名等の表記を確認し、読みは通常の構成語の読みを組み合わせて編集した。資料から振り仮名を抽出したものではない。編集データもCC BY-SA 4.0で配布する。

- 民事訴訟の書式・請求関連: https://www.courts.go.jp/saiban/syosiki/syosiki_minzi_sosyou/index.html
- 執行の手続・書式名: https://www.courts.go.jp/tokyo/saiban/minzi_section21/syosiki_itiran/index.html
- 債権執行・必要書類: https://www.courts.go.jp/saiban/syurui/syurui_minzi/minzi_25_08/index.html
- 支払督促関連: https://www.courts.go.jp/saiban/syurui/syurui_minzi/minzi_25_22/index.html
- 追完・代金減額等: https://www.mlit.go.jp/common/001248349.pdf
- 契約不適合・履行追完: https://www.mlit.go.jp/policy/shingikai/content/001320540.pdf
- 遺産分割: https://www.courts.go.jp/saiban/syurui/syurui_kazi/kazi_07_12/index.html

出典・ライセンスは `third_party/skk/licenses/JMdict/NOTICE.md` に追記し、既存の梱包対象へ含める。再生成は `python scripts/build_legal_dictionary.py --source <local-JMdict_e.gz>`。原データは `third_party/skk/sources/` に置きGit管理から除外する。

## 検証マトリクス

| 観点 | 結果 | 証拠 |
|---|---|---|
| 全収録候補のUTF-8読込み・直接読み登録・候補保持 | 全1,059組成功 | `skk_legal_companion_all_pairs_survive_native_loader` |
| 代表語の実候補生成 | 既判力・瑕疵・債権譲渡・信義則・債務名義・刑事訴訟法・行政事件訴訟法・過失相殺・債権差押命令申立書・仮執行宣言付支払督促・契約不適合責任・遺産分割調停の12例成功 | `skk_legal_terms_are_selectable_without_losing_homophones` / `MakeBunsetsuFromReading` |
| 一般の同音語保持 | かし→菓子・歌詞を保持 | 同上 |
| 抽出制限・他分野除外・旧表記除外の回帰 | Python 14 tests OK | `tests/legal-dictionary-extraction.log` |
| コア全体 | `Total: 252 run, 0 failed`、exit 0 | `tests/legal-dictionary-core.log` |
| corpus | 1807/2078、87.0%、従来と同数 | 同上 |
| 辞書と活用規則のDebug同期 | 13ファイルすべてバイト一致、Copy-Item成功 | `tests/legal-dictionary-sync.json` |
| 既存同梱辞書との差 | 新規55組 | `tests/legal-dictionary-new-pairs.json` |
| 再生成 | 同一入力から出力バイト一致 | `sources/legal-regenerated.utf8` と照合 |
| 差分空白検査 | 対象ファイルで `git diff --check` exit 0 | 実行結果 |

追加語を含めたコア実行は2回目で成功。1回目も失敗ゼロ。期待値緩和・スキップ・上流SKK辞書変更は行っていない。

## 適用範囲

変更したのは作業ツリーとテスト用Debugデータ。Debug/Releaseのプロジェクトコピー定義、テスト同期、インストーラーの梱包定義へ接続済み。Visual Studio 2026は別ソリューション `HouritsuViewer` のデバッグ中だったため変更せず、Release DLLの再ビルド、実アプリのTSF/UI確認、インストーラー再作成、稼働IMEへの配置、コミット・公開は未実施。通常変換の自動分節や全語の先頭候補を保証するテストではなく、全読み候補の保持と代表例の文節候補生成を確認した。
