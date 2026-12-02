# GenerativeIME 0.2.72 インストーラー作成・アップロード

先生の依頼により、2026-11-02の誤変換改善を含むWindows x64向けインストーラーを作成し、GitHub Releaseへアップロードした。その後の一般公開依頼により、2026-11-02 21:23:33 JSTに公開した。

- Release: https://github.com/dhq-boiler/GenerativeIME/releases/tag/v0.2.72
- タグ指定: `v0.2.72`
- Release ID: `431420189`
- 状態: `draft=false`、`prerelease=false`
- Asset ID: `701638458`、`GenerativeImeInstaller.exe`、`uploaded`
- サイズ: `190246677` bytes
- SHA256: `D71DAD9453B8A99694DCE4C9CF7943ECDB900F1C524ADB7BDDBFB753C709A4D1`

公開後のGitHub APIでasset digest・サイズがローカルEXEと一致することを再確認済み。Latestは変更せず、APIでv0.2.71の維持を確認した。端末インストールは行っていない。

## ビルド・検証

`tests/build_release_072_installer.ps1` exit 0。検証済みRelease DLLを再利用し、0.2.72の単体インストーラーへ梱包した。最新ネイティブソースより古いDLLを拒否する既存ガードを通過している。

- TSF DLL SHA256: `438387ECBF8EC7FA4B453A161FA8554AE1FAE72E9DA9BE56C706437BA925DC8B`
- 梱包55ファイルと埋め込みZIPのSHA256が全件一致
- 管理アセンブリ内resource ZIPと梱包ZIPが一致
- 最終EXE内の管理アセンブリとビルド出力が一致
- FileVersion `0.2.72.0`、ProductVersion `0.2.72+0b30ef88952e853c64d41f8cf229471b423e4825`
- コア242 run/0 failed、実変換・キー等136 run/0 failed、corpus1807/2078=87%、辞書・規則12ファイル同期一致の直前の検証結果を確認

インストーラービルドは成功したが、ネットワーク制限によりNuGetの脆弱性データ取得にNU1900警告が出た。インストーラーの再実行や端末への配置による検証は行っていない。

ベースコミット `0b30ef88952e853c64d41f8cf229471b423e4825`。未コミットの変更を含むEXEであり、タグのソースアーカイブとEXEの内容に差があることをリリースノートへ明記した。既存リリースは保持した。

証拠: `tests/release-072-build-result.json`、`release-072-installer.log`、`release-072-artifact.json`、`release-072-payload-check.json`、`release-072-resource-check.json`、`release-072-bundle-check.json`、`release-072-github-draft.json`。検証手順は `tests/verify_release_072.ps1`。
