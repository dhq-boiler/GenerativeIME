<div align="center">
  <img src="docs/assets/icon.png" alt="GenerativeIME" width="128" height="128">

  <h1>GenerativeIME</h1>
</div>

> **The idea was by 99% dhq-boiler, but implementation was 100% AI.**
>
> アイデアの 99% は dhq-boiler のもの。実装の 100% は AI (Claude Code) によるもの。

Windows 用の日本語 IME (TSF テキストサービス) です。SKK 辞書 + MeCab 形態素解析という古典的な変換エンジンを土台に、生成 AI ベースの日本語 MLM (DeBERTa v2 tiny Japanese, ONNX Runtime CPU) を非同期リランカーとして組み合わせた「生成 AI 支援」の日本語入力を実験しています。

## 特徴

- **辞書ベースの即時変換** — SKK-JISYO.L (約 30 万エントリ) による読み→語変換。送り仮名エントリからの活用形復元、現代語優先の候補順補正付き
- **文節変換 (Phase B)** — MeCab + UniDic-Lite で長いひらがな列を文節分割し、文節ごとに候補選択・伸縮できる UI
- **DeBERTa v2 tiny 非同期リランカー** — ku-nlp/deberta-v2-tiny-japanese を ONNX Runtime CPU で常駐ロードし、SKK / MeCab が出した候補群を PLL(pseudo-log-likelihood) スコアで再順位。~10ms/5候補で message-pump 非ブロッキング、モデル不在時は graceful degrade で SKK / MeCab の順序のまま動作
- **投機的変換** — 読みの途中から補完候補をポップアップ (こんに → 今日は)
- **ドキュメント文脈バイアス** — カーソル周辺のテキストを解析し、その文書に出てくる語を候補上位へ
- **学習** — アプリ別コンテキストつきの候補学習と、Shift+Delete によるオプトアウト (ブラックリスト)
- **候補の先頭選択と漢検順表示** — 初回もローカルモデルによる再表示も、学習や文脈を反映したおすすめを1ページ目の先頭に置き、選択して開きます。2行目以降は、単漢字と漢字だけの熟語を漢検の易しい順に表示します。熟語は最も難しい字の級で比べ、同じ級なら合計画数の少ない順、さらに同じなら元の順位を保ちます。級が不明な漢字は級のある漢字の後に並び、送り仮名付きや画数が不明な候補は元の位置に残ります。
- **絵文字変換** — かな読み→絵文字 (えがお → 😀、はーと → ❤️)。CLDR 由来の 2,496 エントリ、候補ウィンドウは Direct2D/DirectWrite でカラー絵文字を表示
- **記号・単位辞書** — へいほうめーとる → ㎡、やじるし → → などの即時変換
- **F4 リピート貼り付け** — 直前の変換結果を F4 で連続挿入（‼️ や絵文字の連打用。IME ON かつ未確定文字なしのときに動作）
- **ユーザー辞書 + マネージャー GUI** — `%APPDATA%\GenerativeIME\dict\*.utf8` に置いた個人辞書を head 最優先で読み込み、一発変換に対応（例: 風呂った〜）。タスクトレイのアイコン右クリック →「ユーザー辞書…」から、辞書の有効化トグル・エントリの追加/編集/削除・インポート/エクスポート・名前変更ができるモダンな WPF アプリ (.NET 10) を同梱
- **5 つの入力モード** — ひらがな / 全角カナ / 半角カナ / 全角英数 / 半角英数。モードごとにトレイアイコンが切り替わります

<div align="center">
  <img src="docs/assets/mode-hiragana.png" alt="ひらがな" width="56" height="56">
  <img src="docs/assets/mode-zenkata.png" alt="全角カナ" width="56" height="56">
  <img src="docs/assets/mode-hankata.png" alt="半角カナ" width="56" height="56">
  <img src="docs/assets/mode-zeneisu.png" alt="全角英数" width="56" height="56">
  <img src="docs/assets/mode-haneisu.png" alt="半角英数" width="56" height="56">
  <br>
  <sub>ひらがな &nbsp;/&nbsp; 全角カナ &nbsp;/&nbsp; 半角カナ &nbsp;/&nbsp; 全角英数 &nbsp;/&nbsp; 半角英数</sub>
</div>

## 変換パイプライン

```
ローマ字入力 → かな (romajitokana)
  → 学習 fav 高速パス (learningstore)
  → 記号・単位辞書 (symboldictionary)
  → ユーザー辞書 (head 最優先) + SKK 辞書 + 現代語順補正 + 絵文字 (skkdictionary / modernranking)
  → MeCab 文節分割・活用形再構成 (bunsetsu / mecabanalyzer)
  → DeBERTa v2 tiny MLM 非同期リランク (debertaranker, ONNX Runtime CPU)
```

## 動作環境

- Windows 10/11 x64
- ONNX Runtime CPU 1.29 (installer に同梱、追加インストール不要)

## インストール

`installer/build_installer.ps1` が単一ファイル EXE インストーラを生成します。TSF テキストサービスの登録と、辞書・MeCab ランタイム・DeBERTa モデル (model.onnx + spm.model) + ONNX Runtime DLL 一式の配置を行います。

## ビルド・開発

Visual Studio 2026 (v18) + vcpkg (mecab) + UniDic-Lite が必要です。手順の詳細は [docs/SETUP-NEW-MACHINE.md](docs/SETUP-NEW-MACHINE.md) を参照してください。

```powershell
# コアロジックの unit test (TSF 統合なしで実行可能)
.\tests\build_tests.ps1
```

## ライセンス

[GPL-2.0](LICENSE)。同梱する SKK-JISYO.L (GPL-2.0) と整合するライセンスを採用しています。

## サードパーティ

| コンポーネント | 用途 | ライセンス |
|---|---|---|
| [SKK-JISYO.L](https://github.com/skk-dev/dict) | かな漢字変換辞書 | GPL-2.0 |
| [SKK-JISYO.emoji](https://github.com/skk-dev/dict) (加工済) | 絵文字辞書 | Unicode License |
| [JMdict](http://www.edrdg.org/jmdict/j_jmdict.html) (加工済) | カタカナ語→原語辞書 | CC BY-SA 4.0 |
| [MeCab](https://taku910.github.io/mecab/) (vcpkg) | 形態素解析 | GPL / LGPL / BSD |
| [UniDic-Lite](https://github.com/polm/unidic-lite) | 解析用辞書 | BSD |
| [ku-nlp/deberta-v2-tiny-japanese](https://huggingface.co/ku-nlp/deberta-v2-tiny-japanese) | MLM リランカー | CC BY-SA 4.0 |
| [ONNX Runtime](https://onnxruntime.ai/) | 推論ランタイム (CPU) | MIT |
| [SentencePiece](https://github.com/google/sentencepiece) (vcpkg) | DeBERTa 用トークナイザ | Apache-2.0 |

## 開発について

このプロジェクトは、dhq-boiler が出したアイデアと方針判断を、Claude Code (Anthropic) がほぼ全てのコード実装・テスト・デバッグ・E2E 検証まで担って作られています。コミット履歴がそのままペアプログラミング (人間がナビゲーター、AI がドライバー) の記録になっています。
