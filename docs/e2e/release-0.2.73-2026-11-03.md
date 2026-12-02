# 候補ウィンドウ統一版0.2.73のインストーラー作成・アップロード

先生の依頼により2026-11-03、検証済みRelease DLLを梱包してGitHubの下書きリリースへアップロードした。

| 項目 | 結果 |
|---|---|
| 版番号 | 0.2.73.0 |
| TSF DLL SHA256 | D6DF72A177EB0770899A2914ECDF8E13A3A6E48ECE8CED4F4096DCB3326779CF |
| インストーラー | installer/build/GenerativeImeInstaller.exe |
| サイズ | 190,246,677 bytes |
| EXE SHA256 | BDFF0D7C7C61D67DC74A8E82BE0F68EBF984B968B746B183DFC7E75197FFFF18 |
| 梱包検証 | 55payload/ZIP全一致、11辞書ソース一致、DLL一致、埋込resourceと最終EXE bundle一致 |
| Release ID | 432365908、tag=v0.2.73、draft=true |
| Asset ID | 704649690、state=uploaded、サイズ・digestがローカル一致 |

[GitHub下書きリリース](https://github.com/dhq-boiler/GenerativeIME/releases/tag/untagged-954af30e3b46ee97b761)

既存検証はcore242 run/0 failed、controller136 run/0 failed、corpus87%、辞書・活用規則のDebug/Release計24件SHA一致。
候補窓の画面比較はcandidate-layout-2026-11-03.mdを参照。
インストーラー作成はexit0。NuGet脆弱性データの通信エラーNU1900が出ており、その照会の完了は保証しない。

ベースコミット0b30ef88952e853c64d41f8cf229471b423e4825。未コミットビルド由来とタグのソース差を公開用ノートへ明記した。
既存リリースは保持。端末へのインストールは未実施。

先生の一般公開依頼により2026-11-03 16:04:47 JSTにv0.2.73を一般公開した。
公開後APIでRelease432365908のdraft=false・prerelease=false、asset704649690の
uploaded状態・サイズ190246677bytes・SHA256一致を確認した。
[公開リリース](https://github.com/dhq-boiler/GenerativeIME/releases/tag/v0.2.73)。
Latestは変更せず、APIでv0.2.71の維持を確認。証跡はtests/release-073-github-published.json。

証跡はtests/release-073-installer.log、release-073-artifact.json、release-073-payload-check.json、
release-073-resource-check.json、release-073-bundle-check.json、release-073-dictionary-check.json、
release-073-github-draft.json、release-073-upload-check.json。
