# 0.2.70 GitHub Release作成記録

**2026-11-01 訂正:** 後続の先頭文字自動確定修正で、VSのビルド出力先がリポジトリ直下 `build/x64/Release`、梱包元が `src/GenerativeIME.Tsf/build/x64/Release` と異なることが判明した。本リリースは梱包元の旧DLLを含んでおり、文脈予測への用途変更はEXEへ反映されていない。以下のhash検証は梱包ファイル間の一致確認であり、最新ソースのDLLであることの証明になっていなかった。修正版0.2.71では出力先をプロジェクト基準へ統一し、ソースより古いDLLの梱包を拒否する。

先生の2026-11-01の依頼により、文脈予測への用途変更を含むインストーラーを作成し、GitHubの下書きリリースへアップロードした。先生の一般公開・Latest指定への明示承認後、2026-11-01 08:49:14 JSTに[GenerativeIME v0.2.70](https://github.com/dhq-boiler/GenerativeIME/releases/tag/v0.2.70)を一般公開し、LatestをAPIで確認した。

- Release ID: `430205292`、タグ名: `v0.2.70`
- ファイル: `GenerativeImeInstaller.exe`、190,245,141 bytes
- ProductVersion: `0.2.70+0b30ef88952e853c64d41f8cf229471b423e4825`
- SHA256: `08BFDA03698EC8D63B7CEA5F49D2859AB1F5D9DA3CA64D924A795090AD63CA9C`
- Asset ID: `696562875`、state: `uploaded`
- GitHub側のasset digestとローカルのSHA256、ファイルサイズは一致
- 梱包55ファイルと埋め込みZIPが一致。Release DLL・Loader・11辞書・活用規則ファイルが元ファイルと一致
- 管理アセンブリに実際に埋め込まれたZIPのSHA256も元ZIPと一致
- VS 2026 Community v18でTSF Releaseビルド成功。LoaderとDictManagerを作り直して梱包し、Installer publish exit 0

コア237件、モデル35件、キー・非同期112件失敗0、corpus87.0%、関連UI検証の証跡は[文脈予測の検証記録](context-prediction-2026-11-01.md)を参照。

ベースコミットは `0b30ef88952e853c64d41f8cf229471b423e4825`。未コミットの変更を含むEXEであり、タグのソースアーカイブにはEXEの全変更が含まれない点をリリースノートに明記した。既存リリースは保持し、端末へのインストールは行っていない。

公開後はdraft=false、prerelease=false、LatestのRelease ID一致、assetのstate=uploaded・サイズ・SHA256一致を確認した。

ダウンロード: https://github.com/dhq-boiler/GenerativeIME/releases/download/v0.2.70/GenerativeImeInstaller.exe

証跡: `tests/release-070-installer.log`、`release-070-build-result.json`、`release-070-artifact.json`、`release-070-payload-check.json`、`release-070-resource-check.json`、`release-070-github-draft.json`、`release-070-github-published.json`、`release-070-github-latest.json`、`release-070-notes.md`。
