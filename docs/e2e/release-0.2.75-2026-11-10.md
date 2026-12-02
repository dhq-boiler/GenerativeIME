# 文脈順位付け版0.2.75のインストーラー作成とアップロード

2026-11-10、先生の依頼に従い、端末内文脈順位付けを含むインストーラーをビルドし、GitHub下書きReleaseへアップロードした。

| 項目 | 結果 |
|---|---|
| 版番号 | 0.2.75.0 |
| インストーラー | installer/build/GenerativeImeInstaller.exe |
| サイズ | 297,180,437 bytes |
| EXE SHA256 | EAABFBC71DF0BA3A42FD7D03301E1FF275F8E0FDC83BF0DD56D998A3283021AA |
| TSF DLL SHA256 | 12EDB271954C75E253706E9BDB4234A75A2FBD17A54430A216116D03AB0DAF62 |
| 梱包検証 | payload58ファイル、ZIP、埋込resource、最終EXE bundle一致 |
| ソース照合 | 辞書11個・活用規則・文脈モデル2個と出典メタデータの計15ファイル一致 |
| Release | ID439451771、tag=v0.2.75、draft=true |
| Asset | ID728390945、uploaded、サイズとGitHub digest一致 |

[GitHub下書きRelease](https://github.com/dhq-boiler/GenerativeIME/releases/tag/untagged-9de64a801ef7fd6dd376)

検証済みのTSF Release DLLを使用し、Loader・DictManager・インストーラーを再作成した。追加した`models/continuation-ja/`のモデル・SentencePiece・出典情報も梱包した。インストーラービルドと梱包検証はexit 0。

機能検証は[文脈順位付けの記録](committed-context-ranking-2026-11-10.md)を参照。コア244件・モデル48件・変換/非同期159件すべて失敗0、corpus1807/2078=87.0%。指定例と逆文脈は実辞書・変換経路、確認用ホストのvs-mcp UIAでも検証済み。外部アプリの実TSF E2Eは未実施。

ビルド中にNuGet脆弱性データの取得がNU1900で失敗し、その照会だけは未完了。ビルド自体は成功した。

ベースコミットは`0b30ef88952e853c64d41f8cf229471b423e4825`。未コミット変更を含むローカルビルドであり、タグのソースアーカイブにはEXEの全変更が含まれないことをリリースノートへ明記した。

既存リリースは保持。一般公開・Latest変更・端末インストールは行っていない。

証跡: `tests/release-075-installer.log`、`release-075-artifact.json`、`release-075-payload-check.json`、`release-075-resource-check.json`、`release-075-bundle-check.json`、`release-075-source-check.json`、`release-075-github-draft.json`、`release-075-github-api.json`、`release-075-upload-check.json`。
