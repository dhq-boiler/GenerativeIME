# 0.2.68 GitHub Release公開記録

2026-10-12 00:07:02 JSTに[GenerativeIME v0.2.68](https://github.com/dhq-boiler/GenerativeIME/releases/tag/v0.2.68)を公開し、Latest設定をAPIで確認した。先生の依頼により、検証・配置済みのインストーラーを再ビルドせずアップロードした。

- GenerativeImeInstaller.exe、190,244,629 bytes
- ProductVersion: 0.2.68+0b30ef88952e853c64d41f8cf229471b423e4825
- SHA256: 7FF94E8B915241F16E8206854B835503DEED76D07D4F6F5FDE7AE6353D295349
- GitHub asset ID: 631038882
- 公開後のdigest・サイズ一致、state=uploaded、isDraft=false、isPrerelease=false
- ダウンロード: https://github.com/dhq-boiler/GenerativeIME/releases/download/v0.2.68/GenerativeImeInstaller.exe

draftへアップロードしてサイズ・SHA256を照合後、公開した。旧リリースは保持した。

タグの対象はベースコミット0b30ef88952e853c64d41f8cf229471b423e4825。EXEの未コミット変更がタグのソースアーカイブに含まれないこと、旧版を保持するアプリへの反映には再起動が必要なことを公開ノートに明記した。コミットは作成していない。

コア235件、実モデル35件失敗0、corpus87%、実画面6件成功、55配置ファイル・12辞書同期一致の既存証拠を確認。[修正・検証報告](inflected-reading-2026-10-11.md)参照。

証拠: tests/release-068-notes.md、release-068-github-draft.json、release-068-github-published.json、release-068-github-latest.json。
