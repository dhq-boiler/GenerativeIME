# 語頭を助詞と誤認して自動確定する不具合

## 原因と修正

報告: `とどきました` が `と退きました` になり、先頭の「と」が候補操作前に確定する。
端末のイベントログも、変換開始時点の読みがすでに `どきました` に短縮されていることを示していた。

`CTextService::TrySplitLeadingParticle` が、先頭1文字が助詞と同じで、残りの読みが辞書に存在するという条件だけで、先頭を `EndCommit` していた。さらにローマ字バッファから先頭2文字を削除していたため、以後の変換・取消・Fキー操作では元の先頭へ戻れなかった。

辞書の末尾ヒットは確定の根拠にはならない。先頭形態素が動詞などの語彙として解析できる場合は、この助詞分割を行わないようにした。MeCabは `とどきました` を `とどき（動詞・届く）＋まし＋た` と解析できるため、通常の読み全体の変換で `届きました` を提示する。

助詞＋語句を分ける場合も自動確定はせず、両方を未確定の文節として保持する。ローマ字バッファを切除せず、利用者が明示的に確定するまで先頭を含む全文を変更できる。単語ごとの例外や辞書追加、利用者の学習データの書き換えは行っていない。

## 検証マトリクス

| 観点 | 対象・保証 | 結果 |
|---|---|---|
| EQ/ER | とどきました→届きました。先頭を含むバッファ・読みを保持し、確定履歴に追記しない | PASS |
| EQ | とどきます・はたらきました・もどりました・のりました・でかけました | 全体の読みと未確定状態を保持 |
| REG | は＋ロサンゼルス、に＋アイスクリームの読み | 助詞を含む入力を切除・自動確定しない |
| ST | 上記8例を変換後、F6で全文かな表示へ戻す | 先頭を含む全文に適用、composition終了なし |
| 回帰・修正前 | 新規8例を含む変換経路 | 120 run, 6 failed |
| 回帰・修正後 | 読み保持8例＋F6遷移8例と既存キー・非同期・予測 | **128 run, 0 failed** |
| コア | `tests/build_tests.ps1` exit 0 | **237 run, 0 failed** |
| コーパス | 85%以上のガードを維持 | **1807/2078 = 87.0%** |
| 辞書同期 | 11辞書と活用TSVのソース／Debug／Release SHA256 | 12ファイル全一致 |
| Native | VS 2026 Community v18、TSF Releaseビルド | 成功 |
| UI | vs-mcpで確認用ホストをdebug attach・ボタン操作・要素探索・画面取得 | `届きました`、`先頭確定=0` を確認 |
| 梱包拒否 | DLLをソースより古い時刻にした負例。確認後に時刻を復元 | ビルド更新を要求して梱包を拒否 |
| インストーラー | 0.2.71作成、55ファイルのZIP内容一致、最新DLL一致 | exit 0 |
| 最終EXE | EXE内の管理アセンブリとビルド出力が一致し、その埋込ZIPも一致 | PASS |

読みの保持は、複数文節では各文節の読みを結合して確認する。`m_lastReading` 単独はフォーカス中の文節の読みであり、読み全体とは区別した。
UI確認は実際のCTextService変換処理と候補窓を使う確認用ホストで行った。インストール済みIMEを使う外部アプリのTSF E2Eとは区別する。

## 証跡と適用範囲

- `tests/leading-particle-before.log`
- `tests/leading-particle-after.log`
- `tests/leading-particle-after-final.log`
- `tests/leading-particle-core.log`
- `tests/leading-particle-dictionary-sync.json`

梱包確認で別の不備も発見した。VSはリポジトリ直下 `build/x64/Release` へ出力し、インストーラーは `src/GenerativeIME.Tsf/build/x64/Release` を参照していた。そのため公開済み0.2.70は旧DLLを含み、文脈予測への用途変更も未反映だった。0.2.70の配布ファイルは保持し、GitHubのリリースノートへ訂正を掲載した。

プロジェクトのOutDir・IntDirを `MSBuildThisFileDirectory` 基準に統一し、VSからも単独プロジェクトビルドからも同じ出力先を使うようにした。梱包時には最新のネイティブ入力ファイルより古いDLLを拒否する。元ソース・実ビルド先・梱包元を同一として再ビルドした。

入れ替え用の0.2.71を `installer/build/GenerativeImeInstaller.exe` に作成済み。先頭自動確定修正に加え、0.2.70で未反映だった文脈予測への用途変更も含む。後続の先生の明示依頼で、2026-11-01 19:54:03 JSTに[GitHubへ一般公開しLatestに設定した](release-0.2.71-2026-11-01.md)。端末へのインストールは実施していない。

- ProductVersion: `0.2.71+0b30ef88952e853c64d41f8cf229471b423e4825`
- EXE: 190,245,141 bytes
- EXE SHA256: `F69ED23A800D584B2C62CFC5D999D8A51CF13D6CA35D5062A0B2C0A33EB10313`
- TSF DLL SHA256: `53F42EFD1A5C073C5C14B65B53B6943C4D1D4BA8FCD7055C81E0587BFE76E834`
- `tests/release-071-installer.log`、`release-071-artifact.json`、`release-071-payload-check.json`、`release-071-resource-check.json`、`release-071-bundle-check.json`、`leading-particle-stale-guard.log`

最終EXEのbundle検査は、[.NETのManifest実装](https://github.com/dotnet/runtime/blob/main/src/installer/managed/Microsoft.NET.HostModel/Bundle/Manifest.cs)と[FileEntry実装](https://github.com/dotnet/runtime/blob/main/src/installer/managed/Microsoft.NET.HostModel/Bundle/FileEntry.cs)の形式に沿って、実際に含まれる管理アセンブリを照合する。
