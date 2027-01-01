# 変換精度の再レビュー用検証記録（2027-01-02）

対象は v0.2.92 からの修正。公開済みインストーラーには含まれない。

## #23　文脈による順位付け

文書語彙の候補も通常の非同期評価へ渡す。文節をまとめるときは自立語の読みの長さを残し、辞書で複合語を判定するときに助詞を分ける。確定済みの後方文脈を採点した場合と「を…する」の保護対象では、前方だけを使う後続処理を止める。変換中の末尾にある未確定の文字は、後方の確定文と区別する。

単独・複数文節の処理中は DLL を保持する。TSF コンテキストの参照は入力スレッド側に置く。通知先を閉じるときに投稿と排他し、キューに残った要求を解放する。テストでは実際の完了通知を処理した後の候補、文節結合、終了後の通知抑止を確認した。以前の Debug 版のアサートとアクセス違反の原因は断定できない。

## #24　学習と除外

文書語彙、助詞付きの文節、伸縮で作り直した文節に共有学習を適用する。除外済みの区切りを検出した場合、隣接文節の結合、別の分割位置、読みの順に代替を探す。共有ストアを使った再入力は各長さ区分で100件中100件が一致した。

補助語彙126語を追跡対象に追加し、下記の手順で一時フォルダーに語彙表と連接表を再生成した。文書は更新されているので、実行時の表は差し替えていない。コア・入力テストに必要な DLL と辞書を各ビルドで配置する。別の空のディレクトリに実行ファイル、依存ファイル、既存の正解表だけを配置して実行し、スキップなしで通過した。

### #24 再差し戻し後の検証

一文節には内部の区切りがない。境界ファイルの第2列が空だと読み込み時に無視されるため、一文節の新規除外は `-` として保存する。複数文節の数値列は従来どおり。過去に空欄で記録された除外は自動復元しない。

隔離したテスト用ストアと TSF の入力ハンドラーで次の操作を確認した。

- 「にもどすと」の先頭助詞の境界を除外し、一文節の表記が「に戻すと」になることを確認する。続いて Shift+Delete を送り、新しいストアで両方の除外を読み戻し、再入力で読みを保ったまま別の位置で分割する。
- 文書内の予測候補を移動前に Shift+Delete で除外する。予測の全文読みに保存され、次の予測と通常変換で復活しないことを確認する。単一の動詞も、除外前に表示された候補が除外後に消えることを確認する。
- 「せいど」に「精度」の学習と「制度」の除外を設定し、伸長後の「精度を」と縮小後の「精度と」で両方の記録が有効なことを確認する。

単体267件、入力454件、実モデル58件で失敗0。既存コーパス1,807/2,078、辞書32ファイル一致。共有再入力は各区分100/100。文節境界は28/30、F1は0.9600。固定集合8,561/9,000（95.12%）、追加集合942/1,000（94.2%）。Markdown の計測手順は [Phase 4 の再現手順](phase4-domain-learning-2027-01-02.md) を参照。日常アプリへのインストールと実機確認は行っていない。

## #25　Windows の入力試験

WPF の初期化中に先頭の入力を送らないよう、TSF 接続後にディスパッチャーを動かしフォーカスと空欄を確認する。入力順に変換 ID をたどり、読み・初回表示・候補送り・取消後の空欄・再入力の関連・確定全文を照合する。画面の文字列はハッシュで比較する。先頭文字が欠ける場合や、確定内容だけが変わる場合も検出するテストを追加した。

専用 WPF を毎回起動し直し、Phase 5 着手前の保存済み Release 検証 DLL と今回再ビルドした DLL で各92件を2回ずつ計測した。両回で同じ結果になり、先頭の例を含めてイベント照合に失敗したケースはなかった。

| 92件の内訳 | 変更前 | 修正後 |
|---|---:|---:|
| 初回一致 | 85 | 90 |
| 選び直しで一致 | 2 | 1 |
| 再入力 | 5 | 1 |
| 再入力後も未一致 | 5 | 1 |
| 候補を送った回数 | 18 | 4 |
| 確定操作成功 | 92 | 92 |

再入力後の未一致は再入力の内数。画面とログが一致しても、原文と異なる結果は正解に含めない。これは専用ホストでの計測であり、日常利用中のアプリでの動作は未確認。

## 回帰検証

| 項目 | 結果 |
|---|---|
| コア、入力、実モデル | 267、447、58件、失敗なし |
| 既存コーパス | 1,807 / 2,078（87.0%） |
| 辞書同期 | SKK 等13件と UniDic 19件のハッシュ一致 |
| 実モデル・辞書順15例 | Top 1 は13件、Top 3 は14件、Top 10 は14件 |
| 文節境界 | 完全一致28 / 30、F1 0.9600 |
| 初回完全一致 | 固定8,561 / 9,000（95.12%）、追加942 / 1,000（94.2%） |

同じ出力先の DLL を使うビルドと計測は順番に実行する。

## 再現手順

固定サンプルと追加検証のマニフェスト、評価元の Markdown、変更前の検証用 LiveBefore.dll を用意する。Before は Phase 5 着手前の変換処理を保持したものを使用する。現在のソースから Before を生成すると同じ版の比較になる。

```powershell
$fixed = "$env:LOCALAPPDATA/GenerativeIME/benchmarks/phase1-16c834f0.sha256"
$md = 'C:/Git/demiglace/artifacts'
pwsh -NoProfile -File tests/build_tests.ps1
pwsh -NoProfile -File tests/build_fkey_conversion_tests.ps1
pwsh -NoProfile -File tests/build_context_ranker_tests.ps1
python -B tests/test_summarize_conversion_events.py
python -B -X utf8 tests/profile_learning.py $md $fixed
python -B -X utf8 tests/profile_bunsetsu.py $md $fixed
python -B -X utf8 tests/profile_corrections.py $md $fixed
pwsh -NoProfile -File tests/build_live_input.ps1 After
python -B -X utf8 tests/profile_corrections.py $md $fixed --live Before
python -B -X utf8 tests/profile_corrections.py $md $fixed --live After
$tmp = New-Item -ItemType Directory -Path (Join-Path $env:TEMP ([guid]::NewGuid().ToString()))
python -B -X utf8 tests/profile_learning.py $md $fixed --export-exclusions "$tmp/exclude"
python -B -X utf8 tests/build_technical_lexicon.py C:/Git/demiglace/docs "$tmp/exclude" "$tmp/words.inc" --domain $md --connections "$tmp/pairs.inc"
```
