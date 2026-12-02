# 末尾w誤変換修正版0.2.77の作成とアップロード

2026-11-14、先生の依頼に従い、[末尾wがワシントンになる問題の修正](latin-tail-washington-2026-11-14.md)を含むインストーラーを作成し、GitHub下書きReleaseへアップロードした。

| 項目 | 結果 |
|---|---|
| 版番号 | 0.2.77.0 |
| インストーラー | installer/build/GenerativeImeInstaller.exe |
| サイズ | 297,185,045 bytes |
| EXE SHA256 | A1D19B59E0D0C57C28CD23E94EE0FC0E75DE23D97ECCC914A0DDCF5511132DC8 |
| TSF DLL SHA256 | 621C2ACCA4283AD282AF1C5E71F2B6ED1F625A17B4EDBCD6E8863A5A815A080C |
| 梱包検証 | payload58ファイル、ZIP、埋込resource、最終EXE bundle一致 |
| 元ファイル照合 | 辞書11個・活用規則・両モデルとメタデータ計22ファイル一致 |
| Release | ID444653614、v0.2.77、draft=true |
| Asset | GenerativeImeInstaller.exe、uploaded、サイズとGitHub digest一致 |

[GitHub下書きRelease](https://github.com/dhq-boiler/GenerativeIME/releases/tag/untagged-76fda5b129086e6267e6)

最新公開版0.2.76とv0.2.77タグ未使用を確認して新規draftを作成した。検証済みのTSF Release DLLを維持し、Loader・DictManager・インストーラーを再作成。ビルドと梱包検証はいずれもexit 0。ソース鮮度ガード、ZIPの全58ファイル、管理assemblyの埋込resource、最終EXE bundleを照合した。

機能検証はコア250件・実モデル58件・実変換/非同期184件すべて失敗0、corpus1807/2078=87.0%。VS2026 Community Releaseビルド、辞書同期、専用ホストの末尾w/ww・未完子音k・前文付き変換の4例をvs-mcpで確認済み。外部アプリの実TSF E2Eと今回のインストール確認は未実施。

ビルド時にNuGetの脆弱性データ取得がNU1900となり、その照会は未完了。ビルドと梱包検証は成功し、リリースノートにも記載した。

ベースコミットは`0b30ef88952e853c64d41f8cf229471b423e4825`。未コミット変更を含むローカルビルドのため、タグのソースアーカイブにEXEの全変更が含まれないことをリリースノートへ明記した。

既存リリースは保持。一般公開・Latest変更・端末インストールは行っていない。

証跡: `tests/build_release_077_installer.ps1`、`verify_release_077.ps1`、`release-077-installer.log`、`release-077-verification.log`、`release-077-artifact.json`、`release-077-payload-check.json`、`release-077-resource-check.json`、`release-077-bundle-check.json`、`release-077-source-check.json`、`release-077-github-draft.json`、`release-077-github-api.json`、`release-077-upload-check.json`、`release-077-notes.md`。
