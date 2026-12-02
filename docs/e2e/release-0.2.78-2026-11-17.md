# 法律用語追加版0.2.78の作成と公開

2026-11-17 23:46:30 JST、先生のインストーラー作成・GitHub Releaseデプロイ依頼に従い、法律用語辞書を含む0.2.78を公開してLatestに設定した。

[公開Release](https://github.com/dhq-boiler/GenerativeIME/releases/tag/v0.2.78)

| 項目 | 結果 |
|---|---|
| 版番号 | 0.2.78.0 |
| EXE | `installer/build/GenerativeImeInstaller.exe` |
| サイズ | 297,200,917 bytes |
| EXE SHA256 | `BA896F11060221ED625E60274A0C912873F22578D4F27CFA5D94E6817CABE47B` |
| TSF DLL SHA256 | `4EE3FC149776F053CBAAA603F674CD6E9916B39DD9911188D56BA9263906BDFD` |
| 法律辞書SHA256 | `5A2012E2860F0DBFB448B4C6D0399DAA738452477440B320A4D2AC53BF0E33C9` |
| 梱包検証 | payload59ファイル・ZIP・埋込resource・最終EXE bundle一致 |
| 元ファイル照合 | 辞書・活用規則・出典表示・両モデルとメタデータ24ファイル一致 |
| Release | ID448767703、v0.2.78、draft=false、prerelease=false、Latest=true |
| Asset | ID759433860、GenerativeImeInstaller.exe、uploaded、サイズ・GitHub digest一致 |

## 変更と検証

[法律辞書の追加](legal-dictionary-2026-11-17.md)を含む。法律辞書は1,015読み・1,059組で、既存の同梱辞書にない55組を補充。JMdict由来の1,003組は従来辞書にも含まれていたため、新規追加数として数えない。法律辞書と出典表示をインストーラーへ梱包し、読込み対応DLLも更新した。

コア252件・実モデル58件・実変換/非同期184件のすべてで失敗0。corpus1807/2078=87.0%。法律辞書全1,059組のnative読込み、代表12例の候補生成、かし→菓子/歌詞保持、Python抽出14件成功。Debug/Releaseの辞書12個と活用規則、計26ファイルは元ファイルとバイト一致。インストーラーと検証スクリプトはいずれもexit 0。

VS2026 Community v18.10.3のx64開発環境を使用。既存のVisual StudioはHouritsuViewerをデバッグ中だったため、先生に進め方を確認し、既存デバッグを変更せずコマンドラインビルドを行った。初回の直接MSBuild呼出しはリンクのLNK1101（MSPDB140.DLLバージョン不一致）で失敗。vcvars64を明示し、PreferredToolArchitecture=x64でクリーンビルドした2回目は成功した。続いてLoader・DictManager・インストーラーを作成。

GitHubには一度draftでアップロードし、assetのサイズとdigestがローカルEXEと一致することを確認。その後公開し、公開後APIでもstable・Latest・asset digestを照合した。既存Releaseは変更していない。

## 制約と証跡

EXEはベースコミット `0b30ef88952e853c64d41f8cf229471b423e4825` に未コミット変更を含めたローカルビルド。タグのソースアーカイブには全変更が含まれないことを公開ノートに明記。外部アプリの実TSF/UI確認と今回の端末インストール確認は未実施。稼働IMEの更新は行っていない。

インストーラーpublish時にNuGet脆弱性データ取得でNU1900が発生し、照会は未完了。ビルドと梱包照合は成功。この制約も公開ノートに記載済み。

証跡は `tests/build_release_078_installer.ps1`、`tests/verify_release_078.ps1`、`tests/release-078-native.log`、`tests/release-078-native-rebuild.log`、`tests/release-078-native-artifact.json`、`tests/release-078-installer.log`、`tests/release-078-verification.log`、`tests/release-078-model.log`、`tests/release-078-controller.log`、`tests/release-078-dictionary-sync.json`、`tests/release-078-artifact.json`、`tests/release-078-payload-check.json`、`tests/release-078-resource-check.json`、`tests/release-078-bundle-check.json`、`tests/release-078-source-check.json`、`tests/release-078-notes.md`、`tests/release-078-upload-check.json`、`tests/release-078-github-published.json`、`tests/release-078-publish-check.json`。コア・抽出検証は `tests/legal-dictionary-core.log` と `tests/legal-dictionary-extraction.log` を参照。
