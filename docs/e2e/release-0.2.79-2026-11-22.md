# 誤変換改善版0.2.79の公開

2026-11-22 00:16:52 JST、先生の明示依頼に従い、改善版インストーラーをGitHub Releaseへアップロードして公開し、Latestへ設定した。

[Release](https://github.com/dhq-boiler/GenerativeIME/releases/tag/v0.2.79) / [インストーラー](https://github.com/dhq-boiler/GenerativeIME/releases/download/v0.2.79/GenerativeImeInstaller.exe)

| 項目 | 結果 |
|---|---|
| 版番号 | 0.2.79.0 |
| EXE | installer/build/GenerativeImeInstaller.exe |
| サイズ | 297,201,429 bytes |
| EXE SHA256 | 4A752F06E39F53871279B6C2D8B9D1DAEDDD18E1E6C1A86DDCEE37BEEAD396B0 |
| TSF DLL SHA256 | 21536F9CA916CFBCDF27F169E17509B15CF97EA6F1A2761A6517F5692DD2F3E3 |
| Release ID | 453777420 |
| Asset ID | 775962931 |
| 公開後API | draft=false、prerelease=false、Latest一致、asset uploaded・サイズ・digest一致 |
| 梱包検証 | payload59ファイル・ZIP・埋込resource・最終EXE bundle一致 |
| 元ファイル検証 | 辞書・活用規則・出典表示・モデル・メタデータ24件一致 |
| 辞書同期 | Debug/Release計26ファイルのSHA256一致 |

## 内容と検証

[2026-11-21の改善](misconversion-2026-11-21.md)を含む。「書いて置いて欲しい→書いておいてほしい」「置いて起きます→置いておきます」「所謂→いわゆる」を改善し、語彙用法と漢字別候補を保持する。v0.2.78の法律辞書を引き続き梱包する。

直前の検証はコア253件・実変換195件・実モデル58件が失敗0、corpus1807/2078=87.0%。同じネイティブソースをVS2026 Community v18のvcvars64環境とPreferredToolArchitecture=x64でReleaseビルドしexit0。LoaderとDictManagerをビルドした後、検証済みRelease DLLのSHA256を保護してインストーラーへ梱包。インストーラービルド・梱包検証はいずれもexit0。

GitHubにはdraftとしてアップロードし、assetのサイズとGitHub digestを照合してからstable/Latestとして公開。公開後もlatestとタグの両APIで一致を確認した。draftはタグAPIでは404だったため、Release一覧でIDとtag_nameを特定して照合した。既存Releaseは変更していない。

## 制約と証跡

ベースコミットは `0b30ef88952e853c64d41f8cf229471b423e4825`。未コミットの作業ツリーからのビルドで、タグのソースアーカイブにEXEの全変更が含まれないことを公開ノートに明記した。実TSF/UI・端末へのインストール確認は未実施。稼働IMEへの配置とコミットは行っていない。

NuGet脆弱性データ照会は通信エラーNU1900で未完了。ビルドと梱包検証は成功し、この制約も公開ノートへ記載した。

初回WBS提案はtimeoutだったが、その結果確認前にReleaseビルドへ進んだ手順違反があった。作業を止めて先生へ報告し、再提案の承認を得た。Kudakiの再提案approvedを確認してから梱包・アップロード・公開を進めた。

証跡: `tests/release-079-native.log`、`-native-artifact.json`、`-installer.log`、`-verification.log`、`-dictionary-sync.json`、`-artifact.json`、`-payload-check.json`、`-resource-check.json`、`-bundle-check.json`、`-source-check.json`、`-notes.md`、`-github-draft.json`、`-upload-check.json`、`-github-published.json`、`-public.json`、`-latest.json`、`-publish-check.json`。再実行用スクリプトは `tests/build_release_079_installer.ps1` と `tests/verify_release_079.ps1`。
