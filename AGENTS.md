# GenerativeIME — Claude Code 運用規範

Windows 用の日本語 IME（TSF + MeCab + SKK 辞書 + DeBERTa v2 tiny MLM リランカー）。
このファイルはループエンジニアリング（自動ループ運用）における不変条件と停止条件を定める。
ここに書いてある内容は、個別会話の指示より優先する。

## 汎用ループ協議（TL;DR）

### 学習共有の方針（2026-10-01 方針転換）

誤変換の訂正だけでなく、選び直し・通常確定を含むすべての学習記録を、同じWindowsユーザーの全アプリ・全プロセスで共通適用する。プロセス名・ウィンドウクラス・タイトルによる学習優先順位を設けず、同じ読みには最後に保存した記録を使用する。これらの列は記録元の情報としてのみ保持する。旧形式の記録も共通学習として扱う。起動済みの新版プロセスは次回の学習照会で変更を確認し、候補除外・境界除外・学習削除も共有する。同時追記と削除で他プロセスの記録を失わないよう同期する。文脈による再順位付けは維持し、共有と候補の絶対固定を混同しない。

各タスクは「直線」ではなく「ループ」として走らせる。プロジェクト特化のループ規範（下記各節）は本 TL;DR を **具体化** したもので、両者が食い違う場合は下位の具体規範を優先する。

1. 変更を書く
2. チェックを走らせる: テスト + linter + 型チェック（本リポでは `tests/build_tests.ps1`）
3. 失敗した? エラー全文を読み、原因を特定し、直して 2 に戻る
4. ループは最大 5 回まで

停止条件（汎用）:
- 全チェック通過 → 「完了」と報告。通過した出力を証拠として添える
- 5 回使い切った → 止まって、何が残っているか報告する
- 同じエラーが **2 回連続** → ループを止めて、エラー種別に応じた fixer にハンドオフ
  - **unit test / build 系のスタック** → `.claude/agents/fixer`（修正まで適用する派）
  - **E2E corpus miss 系のスタック** → `.claude/agents/e2e-fixer`（診断のみ、修正案を返す派）

禁止（汎用）:
- チェック出力なしで「完了」と報告すること
- アサーション削除やテスト弱体化で通すこと。**直すのはコードで、スコアボードではない**

以下の各節はこのループを GenerativeIME の実情（`build_tests.ps1` / corpus 85% / 辞書 sync / DeBERTa MLM リランカー）にひも付けたもの。

## 完了条件（Success Criteria）

コード変更を「完了」と宣言してよいのは、次のすべてが満たされた時のみ:

1. `tests/build_tests.ps1` が exit 0 で終わる（`Total: N run, 0 failed`）。
2. `TEST(corpus_top_100plus_pass_rate)` の pass rate が **85% 以上**（`test_runner.cpp:2203` のガード）。
3. 直近の変更が対象にした E2E マトリクス（`docs/e2e/*.md`）で新規失敗ゼロ。
4. 辞書ファイル同期済み（`build_tests.ps1` 内の `Copy-Item` が全成功）。

上記のうち 1 つでも欠けた状態で PR を出したり「完了」と報告してはならない。
テスト側の期待値を変更して通す "ズルパス" は禁止（下の禁則を参照）。

## 停止条件（Stop Conditions）

以下に該当したら、追加の実装ループを回さず作業を止めること。

- 同一失敗が **2 回連続**した → クリーンコンテキストで診断に切り替える。失敗種別で振り分ける:
  - **E2E corpus miss**（`reading=X expected=Y got=Z`）→ `.claude/agents/e2e-fixer`。診断のみ、修正案を返す（main が適用要否を判断）。
  - **unit-test FAIL / ビルドエラー / linter エラー**（`build_tests.ps1` の `Total: N run, K failed` で K>0 が続く場合など）→ `.claude/agents/fixer`。原因を特定して修正まで適用し、修正前後の出力を報告する。
- 総イテレーションが **5 回**を超えた → ユーザーに現状（失敗の要約と試した仮説）を報告して指示を仰ぐ。
- ビルドが file lock で失敗した → ユーザーに `AskUserQuestion` で対象アプリのクローズを依頼（`~/.claude/CLAUDE.md` の既存ルール）。**リトライは自動でしない**。
- DeBERTa ranker が `IsReady()=false`（model.onnx / spm.model が見つからない、ORT session 初期化失敗）を返す → ranker 由来の failure と特定できたら、模型未配置ケースとして handoff 前に `install-manifest` / `models/` ディレクトリを確認。graceful degrade はしてるので機能は落ちない（Ollama 撤去前と違い、判定用の外部プロセス呼び出しはもう無いので connection refused 系のリトライロジックは削除済み）。

## 禁則（Forbidden Actions）

- **テストの削除・スキップ化**（`TEST(...)` を消す、条件で return する等）。
- **アサーションの緩和**（`EXPECT_EQ_W` の期待値を実測値に合わせる、`EXPECT_TRUE(pass * 100 >= total * 85)` の 85 を下げる等）。
- **`--no-verify` / `--no-gpg-sign` などフックのバイパス**（ユーザーの明示指示なしで）。
- **辞書 sync のスキップ**（`build_tests.ps1` 冒頭の `Copy-Item` を消して速くしようとするなど）。過去に stale SKK-JISYO で偽の regression を踏んだ経緯あり。
- **`SKK-JISYO.L.utf8` などの上流辞書ファイルへの直接書き込み**。追加語は `third_party/skk/SKK-JISYO.godan.utf8` などのコンパニオン辞書、または head-priority overrides（`test_runner.cpp:2837` 近辺のコメント参照）で対応する。

## E2E 回帰ループ（Loop Structure）

`scripts/loop/run_e2e_loop.ps1` がループの器。1 サイクルは次のとおり:

1. **Discovery**: `test_runner.exe` の出力から `[ RUN ]` / `FAIL` / `miss: reading=...` 行を抽出。
2. **Handoff**: 失敗が corpus miss なら `.claude/agents/e2e-judge` に判定させる（REAL_MISS / AMBIGUOUS / UNSURE）。unit-test FAIL は判定不要（それは常に修正すべきバグ）。
3. **Verification**: judge の verdict と過去ラン (`.claude/state/last_e2e_run.json`) を比較。同一失敗が続いていれば連続失敗カウンタ +1。
4. **Persistence**: 今回のラン結果を `.claude/state/last_e2e_run.json` に保存（失敗、連続カウンタ、iter 数）。
5. **Scheduling**: 連続失敗 ≥ 2 → fixer に handoff。iter ≥ 5 → 人間にエスカレーション。

**このループは Claude が自分で回すのではなく**、上記スクリプトが 1 回だけ実行され、結果を JSON に落とし、Claude はそれを読んで次の一手を決める。「終わりまで一気に回す」動きはしない（コスト暴走防止）。

## サブエージェント役割分担

| Agent | 役割 | 権限 |
|-------|------|------|
| main（この Claude） | 実装・辞書追加・head-priority override 追加 | 全ツール |
| `e2e-judge` | corpus miss の妥当性判定（Phase 4 で Ollama 判定路を撤去。現在は miss 行の構造化 + main / 人間判断への回付が役割） | Read/Bash（read-only） |
| `e2e-fixer` | E2E 連続失敗時の根本原因調査 | Read/Grep/Glob/Bash（read-only）。修正案は返すが適用しない |
| `fixer` | unit test / build 連続失敗時の打破。原因特定 → 修正まで適用 | Read/Edit/Grep/Glob/Bash |

生成役（main）と評価役（judge）を分離するのがループ品質の要。main が自分の変更を自分で採点しない。
`fixer` と `e2e-fixer` は **失敗の種類による使い分け**：前者は「動くべきコードが動いてない」問題（コンパイル・単体テストの green を取り戻す）、後者は「モデル・辞書・ランキングの選び方」問題（corpus 上位 100 件の変換品質）。前者は修正まで適用してよいが、後者は診断のみ返す（辞書変更は副作用が広く、main が把握したうえで適用すべきなので）。

## ビルド／テスト権限

`~/.claude/CLAUDE.md` に既に「build/rebuild/clean/test は毎回聞かず自動で実施」の許可あり。
このリポでは上記に加え、`scripts/loop/run_e2e_loop.ps1` の実行も許可済みとみなしてよい。
ただし、**辞書マイニング系スクリプト**（`scripts/mine/*.ps1`）は数十分〜数時間かかるものがあるので、
実行前に `AskUserQuestion` で確認する。

## 参考

- ループエンジニアリングの元記事: https://qiita.com/Syoitu/items/97ed37e7ba9c38dc75d8
- DeBERTa 統合の設計・運用メモ: `docs/DEBERTA-INTEGRATION.md`
- 旧 Ollama judge スクリプト (アーカイブ): `scripts/archive/judge_review_ollama.ps1`
- E2E テストレポートの書式: `docs/e2e-conversion-test-report-2026-07-02.md`
- 記憶ファイル索引: `~/.claude/projects/C--Git-GenerativeIME/memory/MEMORY.md`


<!-- Imported from C:\Git\GenerativeIME\CLAUDE.md -->

# GenerativeIME 窶・Claude Code 驕狗畑隕冗ｯ・

Windows 逕ｨ縺ｮ譌･譛ｬ隱・IME・・SF + MeCab + SKK 霎樊嶌 + DeBERTa v2 tiny MLM 繝ｪ繝ｩ繝ｳ繧ｫ繝ｼ・峨・
縺薙・繝輔ぃ繧､繝ｫ縺ｯ繝ｫ繝ｼ繝励お繝ｳ繧ｸ繝九い繝ｪ繝ｳ繧ｰ・郁・蜍輔Ν繝ｼ繝鈴°逕ｨ・峨↓縺翫￠繧倶ｸ榊､画擅莉ｶ縺ｨ蛛懈ｭ｢譚｡莉ｶ繧貞ｮ壹ａ繧九・
縺薙％縺ｫ譖ｸ縺・※縺ゅｋ蜀・ｮｹ縺ｯ縲∝句挨莨夊ｩｱ縺ｮ謖・､ｺ繧医ｊ蜆ｪ蜈医☆繧九・

## 豎守畑繝ｫ繝ｼ繝怜鵠隴ｰ・・L;DR・・

蜷・ち繧ｹ繧ｯ縺ｯ縲檎峩邱壹阪〒縺ｯ縺ｪ縺上後Ν繝ｼ繝励阪→縺励※襍ｰ繧峨○繧九ゅ・繝ｭ繧ｸ繧ｧ繧ｯ繝育音蛹悶・繝ｫ繝ｼ繝苓ｦ冗ｯ・ｼ井ｸ玖ｨ伜推遽・峨・譛ｬ TL;DR 繧・**蜈ｷ菴灘喧** 縺励◆繧ゅ・縺ｧ縲∽ｸ｡閠・′鬟溘＞驕輔≧蝣ｴ蜷医・荳倶ｽ阪・蜈ｷ菴楢ｦ冗ｯ・ｒ蜆ｪ蜈医☆繧九・

1. 螟画峩繧呈嶌縺・
2. 繝√ぉ繝・け繧定ｵｰ繧峨○繧・ 繝・せ繝・+ linter + 蝙九メ繧ｧ繝・け・域悽繝ｪ繝昴〒縺ｯ `tests/build_tests.ps1`・・
3. 螟ｱ謨励＠縺・ 繧ｨ繝ｩ繝ｼ蜈ｨ譁・ｒ隱ｭ縺ｿ縲∝次蝗繧堤音螳壹＠縲∫峩縺励※ 2 縺ｫ謌ｻ繧・
4. 繝ｫ繝ｼ繝励・譛螟ｧ 5 蝗槭∪縺ｧ

蛛懈ｭ｢譚｡莉ｶ・域ｱ守畑・・
- 蜈ｨ繝√ぉ繝・け騾夐℃ 竊・縲悟ｮ御ｺ・阪→蝣ｱ蜻翫る夐℃縺励◆蜃ｺ蜉帙ｒ險ｼ諡縺ｨ縺励※豺ｻ縺医ｋ
- 5 蝗樔ｽｿ縺・・縺｣縺・竊・豁｢縺ｾ縺｣縺ｦ縲∽ｽ輔′谿九▲縺ｦ縺・ｋ縺句ｱ蜻翫☆繧・
- 蜷後§繧ｨ繝ｩ繝ｼ縺・**2 蝗樣｣邯・* 竊・繝ｫ繝ｼ繝励ｒ豁｢繧√※縲√お繝ｩ繝ｼ遞ｮ蛻･縺ｫ蠢懊§縺・fixer 縺ｫ繝上Φ繝峨が繝・
  - **unit test / build 邉ｻ縺ｮ繧ｹ繧ｿ繝・け** 竊・`.claude/agents/fixer`・井ｿｮ豁｣縺ｾ縺ｧ驕ｩ逕ｨ縺吶ｋ豢ｾ・・
  - **E2E corpus miss 邉ｻ縺ｮ繧ｹ繧ｿ繝・け** 竊・`.claude/agents/e2e-fixer`・郁ｨｺ譁ｭ縺ｮ縺ｿ縲∽ｿｮ豁｣譯医ｒ霑斐☆豢ｾ・・

遖∵ｭ｢・域ｱ守畑・・
- 繝√ぉ繝・け蜃ｺ蜉帙↑縺励〒縲悟ｮ御ｺ・阪→蝣ｱ蜻翫☆繧九％縺ｨ
- 繧｢繧ｵ繝ｼ繧ｷ繝ｧ繝ｳ蜑企勁繧・ユ繧ｹ繝亥ｼｱ菴灘喧縺ｧ騾壹☆縺薙→縲・*逶ｴ縺吶・縺ｯ繧ｳ繝ｼ繝峨〒縲√せ繧ｳ繧｢繝懊・繝峨〒縺ｯ縺ｪ縺・*

莉･荳九・蜷・ｯ縺ｯ縺薙・繝ｫ繝ｼ繝励ｒ GenerativeIME 縺ｮ螳滓ュ・・build_tests.ps1` / corpus 85% / 霎樊嶌 sync / DeBERTa MLM 繝ｪ繝ｩ繝ｳ繧ｫ繝ｼ・峨↓縺ｲ繧ゆｻ倥￠縺溘ｂ縺ｮ縲・

## 螳御ｺ・擅莉ｶ・・uccess Criteria・・

繧ｳ繝ｼ繝牙､画峩繧偵悟ｮ御ｺ・阪→螳｣險縺励※繧医＞縺ｮ縺ｯ縲∵ｬ｡縺ｮ縺吶∋縺ｦ縺梧ｺ縺溘＆繧後◆譎ゅ・縺ｿ:

1. `tests/build_tests.ps1` 縺・exit 0 縺ｧ邨ゅｏ繧具ｼ・Total: N run, 0 failed`・峨・
2. `TEST(corpus_top_100plus_pass_rate)` 縺ｮ pass rate 縺・**85% 莉･荳・*・・test_runner.cpp:2203` 縺ｮ繧ｬ繝ｼ繝会ｼ峨・
3. 逶ｴ霑代・螟画峩縺悟ｯｾ雎｡縺ｫ縺励◆ E2E 繝槭ヨ繝ｪ繧ｯ繧ｹ・・docs/e2e/*.md`・峨〒譁ｰ隕丞､ｱ謨励ぞ繝ｭ縲・
4. 霎樊嶌繝輔ぃ繧､繝ｫ蜷梧悄貂医∩・・build_tests.ps1` 蜀・・ `Copy-Item` 縺悟・謌仙粥・峨・

荳願ｨ倥・縺・■ 1 縺､縺ｧ繧よｬ縺代◆迥ｶ諷九〒 PR 繧貞・縺励◆繧翫悟ｮ御ｺ・阪→蝣ｱ蜻翫＠縺ｦ縺ｯ縺ｪ繧峨↑縺・・
繝・せ繝亥・縺ｮ譛溷ｾ・､繧貞､画峩縺励※騾壹☆ "繧ｺ繝ｫ繝代せ" 縺ｯ遖∵ｭ｢・井ｸ九・遖∝援繧貞盾辣ｧ・峨・

## 蛛懈ｭ｢譚｡莉ｶ・・top Conditions・・

莉･荳九↓隧ｲ蠖薙＠縺溘ｉ縲∬ｿｽ蜉縺ｮ螳溯｣・Ν繝ｼ繝励ｒ蝗槭＆縺壻ｽ懈･ｭ繧呈ｭ｢繧√ｋ縺薙→縲・

- 蜷御ｸ螟ｱ謨励′ **2 蝗樣｣邯・*縺励◆ 竊・繧ｯ繝ｪ繝ｼ繝ｳ繧ｳ繝ｳ繝・く繧ｹ繝医〒險ｺ譁ｭ縺ｫ蛻・ｊ譖ｿ縺医ｋ縲ょ､ｱ謨礼ｨｮ蛻･縺ｧ謖ｯ繧雁・縺代ｋ:
  - **E2E corpus miss**・・reading=X expected=Y got=Z`・俄・ `.claude/agents/e2e-fixer`縲りｨｺ譁ｭ縺ｮ縺ｿ縲∽ｿｮ豁｣譯医ｒ霑斐☆・・ain 縺碁←逕ｨ隕∝凄繧貞愛譁ｭ・峨・
  - **unit-test FAIL / 繝薙Ν繝峨お繝ｩ繝ｼ / linter 繧ｨ繝ｩ繝ｼ**・・build_tests.ps1` 縺ｮ `Total: N run, K failed` 縺ｧ K>0 縺檎ｶ壹￥蝣ｴ蜷医↑縺ｩ・俄・ `.claude/agents/fixer`縲ょ次蝗繧堤音螳壹＠縺ｦ菫ｮ豁｣縺ｾ縺ｧ驕ｩ逕ｨ縺励∽ｿｮ豁｣蜑榊ｾ後・蜃ｺ蜉帙ｒ蝣ｱ蜻翫☆繧九・
- 邱上う繝・Ξ繝ｼ繧ｷ繝ｧ繝ｳ縺・**5 蝗・*繧定ｶ・∴縺・竊・繝ｦ繝ｼ繧ｶ繝ｼ縺ｫ迴ｾ迥ｶ・亥､ｱ謨励・隕∫ｴ・→隧ｦ縺励◆莉ｮ隱ｬ・峨ｒ蝣ｱ蜻翫＠縺ｦ謖・､ｺ繧剃ｻｰ縺舌・
- 繝薙Ν繝峨′ file lock 縺ｧ螟ｱ謨励＠縺・竊・繝ｦ繝ｼ繧ｶ繝ｼ縺ｫ `AskUserQuestion` 縺ｧ蟇ｾ雎｡繧｢繝励Μ縺ｮ繧ｯ繝ｭ繝ｼ繧ｺ繧剃ｾ晞ｼ・・~/.claude/CLAUDE.md` 縺ｮ譌｢蟄倥Ν繝ｼ繝ｫ・峨・*繝ｪ繝医Λ繧､縺ｯ閾ｪ蜍輔〒縺励↑縺・*縲・
- DeBERTa ranker 縺・`IsReady()=false`・・odel.onnx / spm.model 縺瑚ｦ九▽縺九ｉ縺ｪ縺・＾RT session 蛻晄悄蛹門､ｱ謨暦ｼ峨ｒ霑斐☆ 竊・ranker 逕ｱ譚･縺ｮ failure 縺ｨ迚ｹ螳壹〒縺阪◆繧峨∵ｨ｡蝙区悴驟咲ｽｮ繧ｱ繝ｼ繧ｹ縺ｨ縺励※ handoff 蜑阪↓ `install-manifest` / `models/` 繝・ぅ繝ｬ繧ｯ繝医Μ繧堤｢ｺ隱阪Ｈraceful degrade 縺ｯ縺励※繧九・縺ｧ讖溯・縺ｯ關ｽ縺｡縺ｪ縺・ｼ・llama 謦､蜴ｻ蜑阪→驕輔＞縲∝愛螳夂畑縺ｮ螟夜Κ繝励Ο繧ｻ繧ｹ蜻ｼ縺ｳ蜃ｺ縺励・繧ゅ≧辟｡縺・・縺ｧ connection refused 邉ｻ縺ｮ繝ｪ繝医Λ繧､繝ｭ繧ｸ繝・け縺ｯ蜑企勁貂医∩・峨・

## 遖∝援・・orbidden Actions・・

- **繝・せ繝医・蜑企勁繝ｻ繧ｹ繧ｭ繝・・蛹・*・・TEST(...)` 繧呈ｶ医☆縲∵擅莉ｶ縺ｧ return 縺吶ｋ遲会ｼ峨・
- **繧｢繧ｵ繝ｼ繧ｷ繝ｧ繝ｳ縺ｮ邱ｩ蜥・*・・EXPECT_EQ_W` 縺ｮ譛溷ｾ・､繧貞ｮ滓ｸｬ蛟､縺ｫ蜷医ｏ縺帙ｋ縲～EXPECT_TRUE(pass * 100 >= total * 85)` 縺ｮ 85 繧剃ｸ九￡繧狗ｭ会ｼ峨・
- **`--no-verify` / `--no-gpg-sign` 縺ｪ縺ｩ繝輔ャ繧ｯ縺ｮ繝舌う繝代せ**・医Θ繝ｼ繧ｶ繝ｼ縺ｮ譏守､ｺ謖・､ｺ縺ｪ縺励〒・峨・
- **霎樊嶌 sync 縺ｮ繧ｹ繧ｭ繝・・**・・build_tests.ps1` 蜀帝ｭ縺ｮ `Copy-Item` 繧呈ｶ医＠縺ｦ騾溘￥縺励ｈ縺・→縺吶ｋ縺ｪ縺ｩ・峨る℃蜴ｻ縺ｫ stale SKK-JISYO 縺ｧ蛛ｽ縺ｮ regression 繧定ｸ上ｓ縺邨檎ｷｯ縺ゅｊ縲・
- **`SKK-JISYO.L.utf8` 縺ｪ縺ｩ縺ｮ荳頑ｵ∬ｾ樊嶌繝輔ぃ繧､繝ｫ縺ｸ縺ｮ逶ｴ謗･譖ｸ縺崎ｾｼ縺ｿ**縲りｿｽ蜉隱槭・ `third_party/skk/SKK-JISYO.godan.utf8` 縺ｪ縺ｩ縺ｮ繧ｳ繝ｳ繝代ル繧ｪ繝ｳ霎樊嶌縲√∪縺溘・ head-priority overrides・・test_runner.cpp:2837` 霑題ｾｺ縺ｮ繧ｳ繝｡繝ｳ繝亥盾辣ｧ・峨〒蟇ｾ蠢懊☆繧九・

## E2E 蝗槫ｸｰ繝ｫ繝ｼ繝暦ｼ・oop Structure・・

`scripts/loop/run_e2e_loop.ps1` 縺後Ν繝ｼ繝励・蝎ｨ縲・ 繧ｵ繧､繧ｯ繝ｫ縺ｯ谺｡縺ｮ縺ｨ縺翫ｊ:

1. **Discovery**: `test_runner.exe` 縺ｮ蜃ｺ蜉帙°繧・`[ RUN ]` / `FAIL` / `miss: reading=...` 陦後ｒ謚ｽ蜃ｺ縲・
2. **Handoff**: 螟ｱ謨励′ corpus miss 縺ｪ繧・`.claude/agents/e2e-judge` 縺ｫ蛻､螳壹＆縺帙ｋ・・EAL_MISS / AMBIGUOUS / UNSURE・峨Ｖnit-test FAIL 縺ｯ蛻､螳壻ｸ崎ｦ・ｼ医◎繧後・蟶ｸ縺ｫ菫ｮ豁｣縺吶∋縺阪ヰ繧ｰ・峨・
3. **Verification**: judge 縺ｮ verdict 縺ｨ驕主悉繝ｩ繝ｳ (`.claude/state/last_e2e_run.json`) 繧呈ｯ碑ｼ・ょ酔荳螟ｱ謨励′邯壹＞縺ｦ縺・ｌ縺ｰ騾｣邯壼､ｱ謨励き繧ｦ繝ｳ繧ｿ +1縲・
4. **Persistence**: 莉雁屓縺ｮ繝ｩ繝ｳ邨先棡繧・`.claude/state/last_e2e_run.json` 縺ｫ菫晏ｭ假ｼ亥､ｱ謨励・｣邯壹き繧ｦ繝ｳ繧ｿ縲（ter 謨ｰ・峨・
5. **Scheduling**: 騾｣邯壼､ｱ謨・竕･ 2 竊・fixer 縺ｫ handoff縲Ｊter 竕･ 5 竊・莠ｺ髢薙↓繧ｨ繧ｹ繧ｫ繝ｬ繝ｼ繧ｷ繝ｧ繝ｳ縲・

**縺薙・繝ｫ繝ｼ繝励・ Claude 縺瑚・蛻・〒蝗槭☆縺ｮ縺ｧ縺ｯ縺ｪ縺・*縲∽ｸ願ｨ倥せ繧ｯ繝ｪ繝励ヨ縺・1 蝗槭□縺大ｮ溯｡後＆繧後∫ｵ先棡繧・JSON 縺ｫ關ｽ縺ｨ縺励，laude 縺ｯ縺昴ｌ繧定ｪｭ繧薙〒谺｡縺ｮ荳謇九ｒ豎ｺ繧√ｋ縲ゅ檎ｵゅｏ繧翫∪縺ｧ荳豌励↓蝗槭☆縲榊虚縺阪・縺励↑縺・ｼ医さ繧ｹ繝域垓襍ｰ髦ｲ豁｢・峨・

## 繧ｵ繝悶お繝ｼ繧ｸ繧ｧ繝ｳ繝亥ｽｹ蜑ｲ蛻・球

| Agent | 蠖ｹ蜑ｲ | 讓ｩ髯・|
|-------|------|------|
| main・医％縺ｮ Claude・・| 螳溯｣・・霎樊嶌霑ｽ蜉繝ｻhead-priority override 霑ｽ蜉 | 蜈ｨ繝・・繝ｫ |
| `e2e-judge` | corpus miss 縺ｮ螯･蠖捺ｧ蛻､螳夲ｼ・hase 4 縺ｧ Ollama 蛻､螳夊ｷｯ繧呈彫蜴ｻ縲ら樟蝨ｨ縺ｯ miss 陦後・讒矩蛹・+ main / 莠ｺ髢灘愛譁ｭ縺ｸ縺ｮ蝗樔ｻ倥′蠖ｹ蜑ｲ・・| Read/Bash・・ead-only・・|
| `e2e-fixer` | E2E 騾｣邯壼､ｱ謨玲凾縺ｮ譬ｹ譛ｬ蜴溷屏隱ｿ譟ｻ | Read/Grep/Glob/Bash・・ead-only・峨ゆｿｮ豁｣譯医・霑斐☆縺碁←逕ｨ縺励↑縺・|
| `fixer` | unit test / build 騾｣邯壼､ｱ謨玲凾縺ｮ謇鍋ｴ縲ょ次蝗迚ｹ螳・竊・菫ｮ豁｣縺ｾ縺ｧ驕ｩ逕ｨ | Read/Edit/Grep/Glob/Bash |

逕滓・蠖ｹ・・ain・峨→隧穂ｾ｡蠖ｹ・・udge・峨ｒ蛻・屬縺吶ｋ縺ｮ縺後Ν繝ｼ繝怜刀雉ｪ縺ｮ隕√Ｎain 縺瑚・蛻・・螟画峩繧定・蛻・〒謗｡轤ｹ縺励↑縺・・
`fixer` 縺ｨ `e2e-fixer` 縺ｯ **螟ｱ謨励・遞ｮ鬘槭↓繧医ｋ菴ｿ縺・・縺・*・壼燕閠・・縲悟虚縺上∋縺阪さ繝ｼ繝峨′蜍輔＞縺ｦ縺ｪ縺・榊撫鬘鯉ｼ医さ繝ｳ繝代う繝ｫ繝ｻ蜊倅ｽ薙ユ繧ｹ繝医・ green 繧貞叙繧頑綾縺呻ｼ峨∝ｾ瑚・・縲後Δ繝・Ν繝ｻ霎樊嶌繝ｻ繝ｩ繝ｳ繧ｭ繝ｳ繧ｰ縺ｮ驕ｸ縺ｳ譁ｹ縲榊撫鬘鯉ｼ・orpus 荳贋ｽ・100 莉ｶ縺ｮ螟画鋤蜩∬ｳｪ・峨ょ燕閠・・菫ｮ豁｣縺ｾ縺ｧ驕ｩ逕ｨ縺励※繧医＞縺後∝ｾ瑚・・險ｺ譁ｭ縺ｮ縺ｿ霑斐☆・郁ｾ樊嶌螟画峩縺ｯ蜑ｯ菴懃畑縺悟ｺ・￥縲［ain 縺梧滑謠｡縺励◆縺・∴縺ｧ驕ｩ逕ｨ縺吶∋縺阪↑縺ｮ縺ｧ・峨・

## 繝薙Ν繝会ｼ上ユ繧ｹ繝域ｨｩ髯・

`~/.claude/CLAUDE.md` 縺ｫ譌｢縺ｫ縲恵uild/rebuild/clean/test 縺ｯ豈主屓閨槭°縺夊・蜍輔〒螳滓命縲阪・險ｱ蜿ｯ縺ゅｊ縲・
縺薙・繝ｪ繝昴〒縺ｯ荳願ｨ倥↓蜉縺医～scripts/loop/run_e2e_loop.ps1` 縺ｮ螳溯｡後ｂ險ｱ蜿ｯ貂医∩縺ｨ縺ｿ縺ｪ縺励※繧医＞縲・
縺溘□縺励・*霎樊嶌繝槭う繝九Φ繧ｰ邉ｻ繧ｹ繧ｯ繝ｪ繝励ヨ**・・scripts/mine/*.ps1`・峨・謨ｰ蜊∝・縲懈焚譎る俣縺九°繧九ｂ縺ｮ縺後≠繧九・縺ｧ縲・
螳溯｡悟燕縺ｫ `AskUserQuestion` 縺ｧ遒ｺ隱阪☆繧九・

## 蜿り・

- 繝ｫ繝ｼ繝励お繝ｳ繧ｸ繝九い繝ｪ繝ｳ繧ｰ縺ｮ蜈・ｨ倅ｺ・ https://qiita.com/Syoitu/items/97ed37e7ba9c38dc75d8
- DeBERTa 邨ｱ蜷医・險ｭ險医・驕狗畑繝｡繝｢: `docs/DEBERTA-INTEGRATION.md`
- 譌ｧ Ollama judge 繧ｹ繧ｯ繝ｪ繝励ヨ (繧｢繝ｼ繧ｫ繧､繝・: `scripts/archive/judge_review_ollama.ps1`
- E2E 繝・せ繝医Ξ繝昴・繝医・譖ｸ蠑・ `docs/e2e-conversion-test-report-2026-07-02.md`
- 險俶・繝輔ぃ繧､繝ｫ邏｢蠑・ `~/.claude/projects/C--Git-GenerativeIME/memory/MEMORY.md`

