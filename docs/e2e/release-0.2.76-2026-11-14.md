# 誤変換改善版0.2.76のインストーラー作成とアップロード

2026-11-14、先生の依頼に従い、誤変換改善と残件対応を含むインストーラーをビルドし、GitHub下書きReleaseへアップロードした。

| 項目 | 結果 |
|---|---|
| 版番号 | 0.2.76.0 |
| インストーラー | installer/build/GenerativeImeInstaller.exe |
| サイズ | 297,184,533 bytes |
| EXE SHA256 | D5C79AACB0BB33888458528A26A2834BE4556349AACBC4A1C30B4A10BF663214 |
| TSF DLL SHA256 | F8FC38CB863545678C23818272695417CEEE150BC69988ECAB5BA9B1F87395CB |
| 梱包検証 | payload58ファイル、ZIP、埋込resource、最終EXE bundle一致 |
| ソース照合 | 辞書11個・活用規則・両モデルとメタデータの計22ファイル一致 |
| Release | ID444435179、tag=v0.2.76、draft=true |
| Asset | GenerativeImeInstaller.exe、uploaded、サイズとGitHub digest一致 |

[GitHub下書きRelease](https://github.com/dhq-boiler/GenerativeIME/releases/tag/untagged-d29b9560450c7ce00c3f)

最新公開版0.2.75とv0.2.76タグ未使用を確認し、新規draftを作成した。検証済みのTSF Release DLLを再ビルドせず使用し、Loader・DictManager・インストーラーを再作成した。梱包時のソース鮮度ガードも成功。インストーラービルドと梱包検証はいずれもexit 0。

機能検証は[数字と試行補助動詞の改善](misconversion-2026-11-14.md)と[残件対応](misconversion-remainder-2026-11-14.md)を参照。コア247件・実モデル58件・実変換/非同期180件すべて失敗0、コーパス1807/2078=87.0%。VS2026 Community Releaseビルド、辞書同期、専用ホストの活用6例と文脈10例のUIA確認が根拠。外部アプリの実TSF E2Eとインストール動作は今回未実施。

短い文脈だけで「ペーパー口座」や人名の漢字を保証するものではない。検証した前文の条件、未知語の候補選択、共有学習の影響をリリースノートに記載した。

ビルド時にNuGetの脆弱性データ取得がNU1900となり、その照会は未完了。ビルドと梱包の検証は成功した。

ベースコミットは`0b30ef88952e853c64d41f8cf229471b423e4825`。未コミット変更を含むローカルビルドであり、タグのソースアーカイブにはEXEの全変更が含まれないことをリリースノートへ明記した。

既存リリースを保持し、一般公開・Latest変更・端末インストールは行っていない。

証跡: `tests/build_release_076_installer.ps1`、`verify_release_076.ps1`、`release-076-installer.log`、`release-076-verification.log`、`release-076-artifact.json`、`release-076-payload-check.json`、`release-076-resource-check.json`、`release-076-bundle-check.json`、`release-076-source-check.json`、`release-076-github-draft.json`、`release-076-github-api.json`、`release-076-upload-check.json`、`release-076-notes.md`。
