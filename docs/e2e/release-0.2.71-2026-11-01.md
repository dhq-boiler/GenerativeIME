# 0.2.71 GitHub Release公開記録

先生のアップロード・一般公開・Latest指定の明示依頼により、検証済みインストーラーを再ビルドせず配布した。2026-11-01 19:54:03 JSTに[GenerativeIME v0.2.71](https://github.com/dhq-boiler/GenerativeIME/releases/tag/v0.2.71)を公開し、Latest APIで同じRelease IDを確認した。

- Release ID: `430519602`、draft=false、prerelease=false
- Asset ID: `698063046`、state=uploaded
- `GenerativeImeInstaller.exe`、190,245,141 bytes
- SHA256: `F69ED23A800D584B2C62CFC5D999D8A51CF13D6CA35D5062A0B2C0A33EB10313`
- 下書きへのアップロード後と公開後に、ローカルEXEとasset digest・サイズの一致を確認
- [ダウンロード](https://github.com/dhq-boiler/GenerativeIME/releases/download/v0.2.71/GenerativeImeInstaller.exe)

先頭文字の自動確定修正、0.2.70の梱包不備修正、文脈予測への用途変更を含む。コア237件・キー/変換128件失敗0、corpus87.0%、梱包55ファイル・管理resource・最終EXE bundleの一致など、[修正検証記録](leading-particle-autocommit-2026-11-01.md)を参照。

未コミット変更を含むビルドであり、ベースコミット `0b30ef88952e853c64d41f8cf229471b423e4825` を指すタグのソースアーカイブにはEXEの全変更が含まれない点を公開ノートへ明記した。既存リリースは保持し、端末へのインストールは実施していない。

証跡: `tests/release-071-notes.md`、`release-071-github-draft.json`、`release-071-github-published.json`、`release-071-github-latest.json`。
