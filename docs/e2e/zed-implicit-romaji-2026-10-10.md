# Zedでの暗黙確定後の子音復旧（2026-10-10）

## 状態

0.2.62を19:03:33 JSTにSafe更新し、新版を読み込んだZedで修正を確認した。暗黙確定後のka/sha/no、継続入力、取消・削除・移動、Enterによる明示確定の8観測がすべて成功。コア230件・キー59件失敗ゼロ、コーパス87%、辞書同期、Releaseとinstaller、配布48ファイル一致、COM生成PASS。以下に0.2.61までの失敗と最終方式を記録する。

## 再現と原因

- 対象はChatGPTではなくZed PID39660、起動16:13:30 JST。
- メモリから読み取ったTSF DLLのPEビルド時刻1791616083は配置済み0.2.59と一致。旧版保持だけでは説明できない。
- VS 2026 Communityからvs-mcpでZedへアタッチ。`ui_snapshot`、`ui_capture_window`、`ui_click`で状態を観測。`ui_send_keys`では実文字入力が届かないため、computer-useの`sky.press_key`で物理入力を補完し、VSのDebug出力で通知を観測した。
- 空のタブで `kaigi` → Space → `k` → `a`。Enterによる確定を挟まず、「会議kか」になった。
- `OnCompositionTerminated buffer=[k] converted=0`と`Salvaged raw partial romaji from aborted composition`が出た。ローマ字バッファは残っているが、終了通知内のSetTextではホストの確定結果から生のkを消せていない。
- 最初の案0.2.60で旧コンポジション範囲を保持して次回に置換したが、終了後の範囲をそのまま使用できず、実ホストで母音入力が反映されなかった。採用せず、0.2.61では次回書込編集時にカーソル直前の一致範囲を取り直す。

## 最終実装

以下は0.2.61の試行であり、実ホスト失敗を解消できていない。

- 未確定ローマ字のみの終了では通知内で文書を書き換えず、ローマ字とコンテキストを保持。
- 次の書込編集で空の選択から子音数だけ戻り、文字が保持したローマ字と完全一致する場合に限り、合成済み表示へ置換してコンポジションを開始。
- 選択範囲、異なる文字、不足した範囲は書き換えない。書込失敗を成功扱いしない。
- 別コンテキストへの入力、Enter、Escape、Backspace、カーソル移動、Ctrl操作では復旧待ちを破棄する。
- `k`→`か`、`sh`→`しゃ`、`n`→`の`、閉じ括弧維持、範囲崩壊後の復旧、変更済み文書、書込失敗とキー操作をテスト。

## 検証証拠

```text
tests/build_tests.ps1: exit 0
corpus stats: 1807/2078 passed (87.0%)
Total: 230 run, 0 failed
tests/build_fkey_conversion_tests.ps1: exit 0
Total: 53 run, 0 failed
Release x64: exit 0
installer 0.2.61: exit 0
SHA256 4EBA6D4BA6DAE12526231C8FBEA98909F50435DF1D5C2151B7335D57627D5903
```

コアビルドの辞書同期成功。ログは`tests/zed-romaji-core-final.log`、`tests/zed-romaji-key-final.log`、`tests/zed-romaji-release-final.log`、`tests/zed-romaji-installer-final.log`。

0.2.60はSafe更新16:30:53 JST、exit0、配置48ファイルSHA256一致と配置LoaderのCOM生成・同一性PASS。ただし実ホスト確認で修正不足だったため、最終版の証拠とは扱わない。

独立したZedは公式の`ZED_STATELESS=1`と`--user-data-dir`を使用してPID31740で起動した。通常起動は既存Zedへ転送されるため分離できない。既存の未保存ユーザー文書は保存・終了していない。独立起動の仕組みは[Zedのmain.rs](https://github.com/zed-industries/zed/blob/main/crates/zed/src/main.rs)のsingle instanceチェックを参照。

0.2.61の更新呼出し結果：`この操作はユーザーによって取り消されました。`。Windows側で承認されるまで再実行しない。検証専用Zed PID31740と、この作業で起動したVS PID47448は実行パス・起動時刻を照合して終了した。ユーザーのZed PID39660は維持している。

## 承認後の0.2.61実ホスト確認

- 更新再実行exit0。manifest Version=0.2.61、InstalledAtUtc=2026-10-10T08:03:19.0021462Z。
- 検証専用Zed PID57508、起動17:03:55 JST。メモリ内DLLのPE時刻1791617837は配置済みDLLと一致。
- VS2026 PID3704からアタッチし、vs-mcpで画面とDebug出力、skyで実キーを検証。
- `kaigi` → Spaceで「会議」、Enter無しで`k`を続けると「会議k」。続く`a`で「会議k」のまま。新規失敗あり。
- `Deferred raw partial romaji recovery from aborted composition`と`RequestEditSession fell back to async hr=0x00000000 session=0x00000000`を記録。
- 証拠: tests/zed-romaji-final-install-result.json、zed-romaji-final-payload.json、zed-romaji-final-com.log、zed-romaji-final-loaded.json、zed-romaji-061-ui-debug.log。
- 同一の実ホスト失敗が2回連続したため主実装ループを止め、fixerへクリーンコンテキストの診断・修正を依頼した。

## fixerでの次の修正（未配置）

暗黙確定直後のかなモードで未完成子音のみの場合、新規コンポジションを開始せず内部に保持し、母音でかなが生成されてから開始する。通常の新規入力とLatinモードは従来経路。別コンテキストや移動・取消では保留状態を破棄する。Capture/Replace/StartCompositionと同期編集の診断ログも追加。

コアは`tests/zed-romaji-core-fixer.log`で`Total: 230 run, 0 failed`、キー回帰は`tests/zed-romaji-key-fixer-final.log`で`Total: 59 run, 0 failed`。Releaseは`tests/zed-romaji-062-release.log`のLNK1201で停止した。VSがロードしたRelease PDBのロックが疑われるため、AGENTS.mdに従い自動再試行せず先生へ検証用VS PID3704の終了を依頼。0.2.62のパッケージ、配置、Zed実ホスト確認は未完了。

## 0.2.62の最終結果

先生の許可で残存検証用VS PID3704を終了し、Release再実行exit0。0.2.62 installer作成exit0、SHA256 `1C047ACD84E21E812F6DCB54E423211557C9DC403B8423D4C95A4F1CB8306DC1`。Safe更新exit0、InstalledAtUtc `2026-10-10T10:03:33.7081987Z`。配布48ファイルSHA256一致、配置Loaderの拡張COM生成`0x00000000`と旧インターフェース同一性PASS。

検証専用Zed PID40332（19:03:44 JST起動）のメモリ内DLL PE時刻`1791626548`は配置DLLと一致。VS2026 PID58024からvs-mcpでアタッチし画面を確認。物理キーはskyで入力した。最終方式では暗黙確定直後の未完成子音を画面へ出さず、母音が揃った時点でかなを表示する。

| 実キー手順（会議はkaigi→Space） | 観測結果 | 判定 |
|---|---|---|
| 会議→k→a（Enterなし） | 会議か | PASS |
| 上記からi→g→i | 会議かいぎ | PASS |
| 会議→s→h→a（Enterなし） | 会議しゃ | PASS |
| 会議→n→o（Enterなし） | 会議の | PASS |
| 会議→k→Escape→a | 会議あ | PASS |
| 会議→k→Backspace→a | 会議あ | PASS |
| 会議→Enter→k→a | 会議か | PASS |
| 会議→k→Left→a | 会あ議 | PASS |

保存した実入力結果は`tests/zed-romaji-input.txt`。DLLロード証拠は`tests/zed-romaji-062-loaded.json`、配置照合は`zed-romaji-062-payload.json`、Debug通知は`zed-romaji-062-ui-debug.log`、配置結果は`zed-romaji-062-install-result.json`、COM確認は`zed-romaji-062-com.log`。最終Release・installerログは`zed-romaji-062-release.log`と`zed-romaji-062-installer.log`。新規失敗ゼロ、git diff --check成功。ユーザー文書は変更していない。
