# 公開過去問の独立監査と保証範囲

2026-10-11。先生の「全出題語彙の網羅保証」「公開資料から調査」の依頼に対応。公開資料調査、独立照合で発見した不足6組の補充、0.2.67の配置・実画面確認を実施した。漢検の全出題語彙の保証は未成立。

## 公開資料で確認できた範囲

[公式審査基準](https://www.kanken.or.jp/kanken/grades/overview/)の1級は約6000の**漢字**を対象とし、JIS第一・第二水準は目安。熟字訓、当て字、地名・国名、異体表記、故事・諺、古典的文章などを含み、主な出題内容の掲載分野は一例と明記されている。約6000を全語彙数とみなすことはできない。

[漢検要覧の公式案内](https://store.kanken.or.jp/products/978-4-89096-214-3)は音訓と字体の基準資料を示している。電子版も[2025年4月3日の公式告知](https://www.kanken.or.jp/kanken/topics/2025/post_275.html)で確認できる。今回はその本文を取得していないため、要覧の内容を全件照合したとはいえない。また案内だけから全語彙の閉じた一覧が掲載されていると推定しない。

[公式問題例](https://www.kanken.or.jp/kanken/grades/sample/)にある2026年度第1回（2026年6月21日実施）の1級問題と標準解答を取得した。検索した公開一次資料では、将来の未公開問題を含む全出題語彙の閉じた一覧は確認できなかった。「その一覧が絶対に存在しない」と断定する調査ではない。

## 固定した照合対象

問題PDFの2ページと解答PDFの1ページを画像として確認し、設問（二）の書き取り20組を辞書とは独立に転記。評価担当が原典画像と照合した。8番は対象カタカナと対象外の送り仮名を混同していたため、最初の転記を修正した。正しい試験対象は「ばちさば→撥捌」、IME完成形は別枠の「ばちさばき→撥捌き」。測定対象を実測に合わせて弱めた変更ではなく、原典と独立レビューに基づく訂正である。

公開試験の一部分なので、同じ回の全設問や他の級・他年度の収録率ではない。20組は主要標準解答との完全一致を判定し、別解すべての収録は測定していない。

|固定集合|補充前|補充後|判定|
|---|---:|---:|---|
|設問（二）の20読み・主要表記組|15/20|20/20|実装Lookup内の完全一致候補|
|送り仮名等を含む実用5組|4/5|5/5|同上、試験対象と別集計|
|追加6組の実画面|未検証|6/6|候補選択・確定成功|
|既存の飲み・口語・一般語|—|3/3|実画面回帰、確定成功|

実用5組は撥捌き、撓垂れる、賺す、閊える、骨粗鬆症。試験の対象部分を完成した語や活用形と混同しない。根拠のない「撥捌く」等の語彙素・活用規則は生成していない。

### 再現情報

取得日2026-10-11。PDFはアウトライン化されており文字抽出は空だった。PDFiumで150dpiに描画し、3ページすべてを視認確認した。原典全体は補充辞書に収録せず、問題文も転載していない。

|資料|URL|SHA256|
|---|---|---|
|問題|https://www.kanken.or.jp/kanken/grades/sample/data/outline_degree_example_1m_3.pdf|2839469b4f07ad9b427dc14b95096c0419d4432bf2a064fbf8aa7e74e458b3c3|
|標準解答|https://www.kanken.or.jp/kanken/grades/sample/data/outline_degree_example_1k_3.pdf|a2a224e6c4642a85762bf2181d701312a1fcd49df280977e7c712ca775ecbef5|
|修正済み試験照合TSV|tests/build/kanken-public-2026/writing-pairs.tsv|fef5d89d9b096ff527616e5287e5333ece791337fe31d2c24ca57937812df243|
|実用照合TSV|tests/build/kanken-public-2026/practical-pairs.tsv|0cda42f02fdbc4aeec0c1a2e6badcfe8fd769387d4013e43d93a87f5da395a44|

PDFと転記TSVはローカル監査作業用のtests/build以下に保持。辞書から作った対象集合を原典との独立性の証拠に使っていない。監査コマンドは次のとおり。

```powershell
& src/GenerativeIME.Tsf/build/x64/Debug/test_runner.exe --coverage-audit tests/build/kanken-public-2026/writing-pairs.tsv
& src/GenerativeIME.Tsf/build/x64/Debug/test_runner.exe --coverage-audit tests/build/kanken-public-2026/practical-pairs.tsv
```

補充前のログは各exit1、不足一覧を保持。補充後は各exit0、`Coverage runtime audit: 20 pairs, 0 missing` と `Coverage runtime audit: 5 pairs, 0 missing`。単字・JMdict・活用・以前の採掘集合の全件到達は、それぞれ別の測定であり、この25組と足し合わせて全出題語彙数にしない。

## 変更と配置

`SKK-JISYO.public.utf8`に不足6組を収録。読み・表記の事実だけを原典と独立確認し、出典・原典ハッシュを記録した。既存の上流辞書やCC BY-SA/GPL由来の補充辞書に混ぜて出典を偽らない。

ParseFileの補充専用経路（false, true）を使い、既存辞書のLookup順の後へ追加する。直接エントリ、文節境界、最長接頭辞、予測の基礎集合には含めない。後段モデルの再順位付けは維持するため、最終候補順位が一切変化しないという保証はしない。

VS2026 Community v18でRelease x64ビルド成功。0.2.67を2026-10-11 18:00 JSTにSafe配置、exit0。配置55ファイルのSHA256一致、12辞書・規則ファイルのDebug/Release同期一致。インストーラーSHA256は6ff67fd6d1fa88cadee2991a8ab04ea9d235af4be667ee5cf6fd672102ccbc5f。

コア234 run, 0 failed、corpus1807/2078=87.0%、実モデル35 run, 0 failed。共有出力先のテストは順次実行。`git diff --check` exit0。期待値・閾値・テストを弱めていない。

新規メモ帳PID9344の読込DLL時刻1791709125が配置DLLと一致。vs-mcpのデバッグ接続、UI検索・クリック・画面取得とcomputer-useの物理キーで検証し、以下9件すべてのcommitでedit_session_succeeded=trueを記録した。検証後はdetachし、タブを保持した。

|読み|確定表記|
|---|---|
|ほうさい|報賽|
|にわたずみ|行潦|
|ばちさば|撥捌|
|ばちさばき|撥捌き|
|とうかいへき|韜晦癖|
|こつそしょう|骨粗鬆|
|のみ|飲み|
|のみてぇなぁ|のみてぇなぁ|
|かいぎ|会議|

のみは再順位付け後に能美が先頭となり、飲みは候補6から選択。語尾の標準形への書換えは発生しなかった。未確定の操作用誤入力は取消し、正しい読みのbeginとcommitで成功を確認した。一般的な高速入力の状態遷移の既存課題は別タスクのままである。

## 全出題語彙を保証するための未成立条件

1. 権威ある母集団を確定する。資料名・版・級・年度・設問・異体表記・別解・活用接続の範囲とハッシュを固定し、全出題語彙を含むという根拠を取得する。現状はこの根拠がない。
2. 母集団を全件、辞書から独立して転記・レビューする。要覧の本文、公開過去問の残りの設問・他級・他年度は未照合。
3. 全読みと表記を実装Lookupで監査し、不足0を確認する。有限の活用規則の全件照合と、根拠がない8語形の未対応も別管理する。
4. 文節生成・範囲操作・モデル順位・共有学習・アプリでの選択確定を別途検証する。Lookupの収録率だけで実画面到達や先頭正解を保証しない。

現時点で保証できるのは「固定した20試験組と5実用組に対し、0.2.67の実装Lookupが完全一致候補を含むこと」と「実画面の9ケースで選択確定に成功したこと」。未公表・将来の全出題語彙や、無制限の助動詞連鎖の保証ではない。WBSの全範囲保証は未完了として残す。

証跡: tests/kanken-public-{core,ranker,release,installer}.log、writing-audit-corrected.log、writing-audit-final.log、practical-audit.log、practical-audit-final.log、install-result.json、payload.json、dictionary-sync.json、loaded.json、ui-events.jsonl、ui-results.json、ui-input.txt、ui.png。
