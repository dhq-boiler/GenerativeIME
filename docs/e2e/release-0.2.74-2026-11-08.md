# 誤変換改善版0.2.74のインストーラー作成とアップロード

2026-11-08、指示語と短動詞の誤変換を改善したRelease DLLを梱包し、GitHubの下書きReleaseへアップロードした。

| 項目 | 結果 |
|---|---|
| 版番号 | 0.2.74.0 |
| TSF DLL SHA256 | 97ABBC22359B890C52100226D13221EABF4E91D16D1D2A2223FB7C441E2091E1 |
| インストーラー | installer/build/GenerativeImeInstaller.exe |
| サイズ | 190,247,189 bytes |
| EXE SHA256 | 3AF2A51A08A7EF6F195FEB634AE7860FAE2DF337DA50E74DA5928D84566DBF27 |
| 梱包検証 | payload55ファイルとZIP、埋込resource、最終EXE bundleが一致。辞書11個と活用規則も元ファイルと一致 |
| Release | ID437747782、tag=v0.2.74、draft=true |
| Asset | ID721498914、state=uploaded、サイズとGitHub側digestがローカル一致 |

[GitHub下書きRelease](https://github.com/dhq-boiler/GenerativeIME/releases/tag/untagged-9e7b2804051538b7b651)

検証済みのTSF DLLを再ビルドせず梱包した。Loader・DictManagerを再作成し、インストーラー作成と梱包検証はexit 0。NuGetの脆弱性データ取得には通信エラーNU1900があり、その照会は未完了。

改善内容と機能検証は [誤変換改善記録](misconversion-2026-11-08.md) を参照。コア244件・実変換142件が失敗0、corpus1807/2078＝87.0%、辞書と活用規則のDebug/Release計24件が同期一致。追加6例はvs-mcpの確認ホストでもPASSを取得している。

ベースコミットは `0b30ef88952e853c64d41f8cf229471b423e4825`。未コミットのローカル変更を含むビルドであり、タグのソースアーカイブにはEXEの全変更が含まれないことをリリースノートへ明記した。

既存リリースは保持。一般公開・Latest変更・端末インストールは行っていない。

証跡: `tests/release-074-installer.log`、`release-074-artifact.json`、`release-074-payload-check.json`、`release-074-resource-check.json`、`release-074-bundle-check.json`、`release-074-dictionary-check.json`、`release-074-github-draft.json`、`release-074-upload-check.json`。
