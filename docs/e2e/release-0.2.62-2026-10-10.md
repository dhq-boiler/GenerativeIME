# 0.2.62 GitHub Release公開記録

2026-10-10 19:13:51 JSTに[GenerativeIME v0.2.62](https://github.com/dhq-boiler/GenerativeIME/releases/tag/v0.2.62)を公開しLatestへ設定。既存0.2.57は保持。

VS2026 Communityで現在作業ツリーからフルビルドexit0。初回はWindows PowerShellの署名実行ポリシーで子プロセスが起動しなかったため、実行中と同じPowerShellランタイムへ統一し、環境キー重複を除去して実行した。実行ポリシー設定の変更なし。

- EXE: `GenerativeImeInstaller.exe`、187,338,005 bytes、ProductVersion `0.2.62+0b30ef88952e853c64d41f8cf229471b423e4825`
- SHA256: `062F498DF712920330DC897946BFCF8E4F9C9EE8DD105B6BA340EA34D0EC179A`
- GitHub asset ID: `627635464`。公開後のdigest・サイズ一致、state=uploaded、isDraft=false
- 同梱ZIP48ファイル照合成功。Loader拡張COM生成`0x00000000`と旧インターフェース同一性PASS
- 配布TSF DLLのSHA256 `00FDB4E756E39C0CD09B59B517AE9AD6F001107B7A0EB9F0D907A32D606C4BE9` は0.2.62 Zed実機検証済みの配置DLLと一致
- コア230件・キー59件失敗ゼロ、corpus1807/2078=87%、辞書同期成功、Zed実入力8観測PASSの既存証拠を確認。ソース変更なしでの配布作成のため検証を不要に再実行していない

タグ対象はベースコミット`0b30ef88952e853c64d41f8cf229471b423e4825`。EXEが未コミットのローカル変更を含み、タグのソースアーカイブは全変更を含まないことを公開ノートに明記。

証拠: `tests/release-062-installer.log`、`release-062-build-result.json`、`release-062-zip-check.json`、`release-062-com.log`、`release-062-notes.md`、`release-062-github-draft.json`、`release-062-github-published.json`。実ホスト詳細は`docs/e2e/zed-implicit-romaji-2026-10-10.md`。
