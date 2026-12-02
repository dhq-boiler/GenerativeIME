# 0.2.67 GitHub Release公開記録

2026-10-11 18:48:08 JSTに[GenerativeIME v0.2.67](https://github.com/dhq-boiler/GenerativeIME/releases/tag/v0.2.67)を公開し、Latest設定をAPIで確認した。先生の依頼により、直前に検証・配置したインストーラーを再ビルドせず配布した。

- アセット: GenerativeImeInstaller.exe、190,244,629 bytes
- ProductVersion: 0.2.67+0b30ef88952e853c64d41f8cf229471b423e4825
- SHA256: 6FF67FD6D1FA88CADEE2991A8AB04EA9D235AF4BE667EE5CF6FD672102CCBC5F
- GitHub asset ID: 630365878
- GitHub公開後のdigest・サイズ一致、state=uploaded、isDraft=false、isPrerelease=false
- ダウンロード: https://github.com/dhq-boiler/GenerativeIME/releases/download/v0.2.67/GenerativeImeInstaller.exe

公開前にdraftへアップロードしてGitHub側のSHA256とサイズを確認し、その後公開した。旧リリースは保持した。

ベースコミットは0b30ef88952e853c64d41f8cf229471b423e4825。ローカル未コミット変更を含むEXEであり、タグのソースアーカイブには全変更が含まれないことをリリースノートに明記した。新たなコミットは作成していない。

検証済みのコア234件/実モデル35件失敗0、corpus87%、公開監査20/20+実用5/5、実画面9件選択確定成功、配置55ファイルと12辞書同期の証跡を確認した。詳しくは[kanken-public-audit-2026-10-11.md](kanken-public-audit-2026-10-11.md)。漢検の全出題語彙保証は未成立と公開ノートにも明記した。

証拠: tests/release-067-notes.md、release-067-github-draft.json、release-067-github-published.json、release-067-github-latest.json。
