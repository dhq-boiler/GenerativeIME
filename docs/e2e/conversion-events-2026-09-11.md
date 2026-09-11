# 変換イベントログ（2026-09-11）

## 保存先と形式

`%APPDATA%/GenerativeIME/conversion-events.jsonl`。UTF-8、1行1イベント。
既存 `learning.txt` の形式と読み書きは維持する。
8MiB以上で次の書き込み時に `.jsonl.1` へ退避し、バックアップは1世代保持。
文字列は最大4096 UTF-16単位、候補文字列は256単位、候補と文節は各64件まで。
全件数と選択文字列は別フィールドに残す。ログの欠落・ローテーションでIDの履歴が不完全になる場合がある。

## 記録

- `begin`: GUIDのconversion_id、UTC日時、プロセスID、読み、前後文脈。
- `proposal` / `display`: 生成経路、候補列、選択位置、文節ごとの読みと境界を再構成できる情報。
- `ranking`: DeBERTaの候補別スコア、学習候補、加点係数、実際の採点文脈。computedは計算結果であり表示適用を保証しない。
- `reranked_proposal`: ガードを通過して実際に候補リストへ反映した提案。
- `action`: 候補選択、境界変更、かな等への表記変更、候補拒否、非同期結果の破棄など。
- `commit_requested` / `cancel_requested`: 確定・取消の編集要求。初回提案、モデル適用後の提案、最終文字列、明示操作の有無。
- `commit` / `cancel`: 編集セッション実行時のHRESULT。実行されず破棄された要求はE_ABORT、対象compositionが存在しなかった場合はE_UNEXPECTED。
- `abandoned`: 入力の書き直し、ホストによるcomposition終了、Deactivate、別の変換による置き換え。正解表記は不明。

`proposal_method` / `generation_pipeline` は候補集合の生成経路（例：learning_skk_mecab）。混合リスト中の候補1件ごとの辞書由来は追跡しておらず、`candidate_source_detail=pipeline_only` と明記する。

`learning_evidence` はpassive_acceptance（選び直し操作なし）、explicit_edit（候補選択・境界変更などあり）、unknown（取消・中断）。明示操作後に元の候補へ戻った場合もexplicit_editなので、必ずfinal_textと提案を比較する。
今回の変更は診断と学習材料の記録。これらの種別で永続的なランキング重みを変える処理はまだ追加していない。

## 修正の対応付け

同じ変換中の候補選び直し・境界変更は同じID。
取消・中断直後の次の変換には `previous_cancelled_id` を残すが、`correction_relation=unknown` とする。
直前の中断IDは同じIMEインスタンス内の参照であり、時間や内容による修正認定はしない。
確定した文章をホスト側で削除・書き直した操作は自動的な正解ペアとして結合しない。

## 検証

- `tests/build_tests.ps1`: Total: 198 run, 0 failed、corpus 1807/2078 (87.0%)、辞書同期成功。
- 新規3テスト：JSONエスケープ、通常確定・選び直し・取消・遅延完了のID分離、書き込み不能時の継続。
- 合成ログ18イベントをPython jsonで読み、通常確定と選び直しの区別、元提案の保持、取消と次IDの不明関係を検証。
- Debug DLLビルド成功。Releaseとインストーラーは別ログ `tests/conversion-events-installer.log`。

実ホストでの入力操作は未検証。edit_session_succeededは編集セッションの戻り値であり、ホストが後から本文を書き換えていないことまで保証しない。

Release DLL・インストーラーpublish成功。187198229 bytes、SHA256 `9DA8DBFE9013AB4A4431E654E2EBA0B642B21518C1EDBA7685DA684F03AE6CF3`。同梱DLLとReleaseビルドのSHA256一致を確認。インストール自体は未実行。
