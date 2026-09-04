# New Machine Setup

GenerativeIME を別マシンで開発再開するための手順。

## 1. 前提ツール

- **Windows 10/11 64bit**
- **Visual Studio 2026 v18** (C++ workload + Windows SDK 10.0.28000 以降)
  - エディション/インストール先は任意 — ビルドスクリプトは `vswhere` で自動解決する (`scripts/buildenv.ps1`)
  - vcxproj の `<PlatformToolset>` は **v145** (cl 14.50.x)。v143 (VS 2022) や v180 ではビルド不可。
- **Git for Windows** (もしくは PowerShell 経由で `git`)
- **GitHub CLI (`gh`)** — `gh auth login` 済み (private repo を pull するため)
- **Python 3.10+** + `pip` (UniDic-Lite 辞書 + DeBERTa モデル取得用、PATH に通っていること)
- **Claude Code CLI** (`claude` コマンド) — セッション復元に使う

> **注**: 旧仕様は Ollama (`gemma4:12b`) を必須依存としていたが、Phase 4 (Ollama撤去) で DeBERTa v2 tiny (ONNX Runtime CPU) に完全移行済み。Ollama のインストールは不要。DeBERTa モデルは手順 4b で pull する（installer 経由なら自動配置）。

## 2. リポジトリの clone

```powershell
cd C:\Git
gh repo clone dhq-boiler/GenerativeIME  # or git clone <SSH URL>
cd GenerativeIME
```

clone 直後の構成:
- `src/` — C++ + C# のソース
- `third_party/skk/SKK-JISYO.L.utf8` — SKK 辞書 (6 MB、commit 済)
- `third_party/skk/SKK-JISYO.emoji.utf8` — 絵文字辞書 (commit 済。再生成は `scripts/mine/fetch_emoji_dict.ps1`)
- `third_party/mecab/unidic-lite/` — **存在しない** (gitignore、次の手順で取得)

## 3. vcpkg + MeCab + SentencePiece セットアップ

```powershell
# vcpkg を C:\vcpkg に置く前提 (vcxproj の VcpkgRoot プロパティのデフォルト)
git clone https://github.com/microsoft/vcpkg.git C:\vcpkg
& 'C:\vcpkg\bootstrap-vcpkg.bat' -disableMetrics
& 'C:\vcpkg\vcpkg.exe' install mecab:x64-windows sentencepiece:x64-windows
```

`sentencepiece` は依存で `abseil` (dll) と `protobuf` も引く。合計 ~5 分。

完了すると:
- `C:\vcpkg\installed\x64-windows\include\mecab\mecab.h`
- `C:\vcpkg\installed\x64-windows\bin\mecab.dll` (Release)
- `C:\vcpkg\installed\x64-windows\debug\bin\mecab.dll` (Debug、TSF Debug ビルドで使う)
- `C:\vcpkg\installed\x64-windows\lib\mecab.lib` / `debug\lib\mecab.lib`

別パスに置く場合は `vcxproj` の `<VcpkgRoot>` を直接編集するか、環境変数 `VcpkgRoot` をセット。

## 4. UniDic-Lite 辞書取得

```powershell
python -m pip install unidic-lite ipadic mecab-python3
.\scripts\setup-mecab-dict.ps1
```

スクリプトが `unidic_lite.DICDIR` を見つけて `third_party/mecab/unidic-lite/` にコピーしてくれる (約 248 MB)。

### Python が入っていないマシン向けの代替手順

```powershell
$url = (Invoke-RestMethod -Uri 'https://pypi.org/pypi/unidic-lite/json').urls |
        Where-Object { $_.packagetype -eq 'sdist' } | Select-Object -First 1 -ExpandProperty url
$tgz = 'C:\Git\GenerativeIME\third_party\mecab\unidic-lite.tar.gz'
Invoke-WebRequest -Uri $url -OutFile $tgz -UseBasicParsing
$tmp = "$env:TEMP\unidic-extract-$(Get-Random)"
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
tar -xzf $tgz -C $tmp
$src = Get-ChildItem $tmp -Recurse -Directory -Filter dicdir | Select-Object -First 1
Move-Item -Path $src.FullName -Destination 'C:\Git\GenerativeIME\third_party\mecab\unidic-lite' -Force
Remove-Item -Recurse -Force $tmp; Remove-Item -Force $tgz
```

PyPI から sdist (tarball) を直接落として `unidic_lite/dicdir/` を `third_party/mecab/unidic-lite/` に移動する。Python / pip 不要。

## 4b. ONNX Runtime + DeBERTa モデル

```powershell
# 1) ONNX Runtime prebuilt (Windows x64 CPU 1.29.0) を third_party/ に展開
.\scripts\install_onnxruntime.ps1

# 2) DeBERTa v2 tiny Japanese を HuggingFace から取得 → ONNX 変換
.\scripts\install_deberta_model.ps1
```

`install_deberta_model.ps1` は project-local `.venv-onnx/` (Python 3.11) を自動 setup し、`ku-nlp/deberta-v2-tiny-japanese` を pull → optimum で ONNX 変換 → `third_party/models/deberta-v2-tiny-ja/{model.onnx,spm.model,config.json}` に保存する（~56 MB）。冪等 (model.onnx 存在時はスキップ)。

## 5. Ollama warmup

（Phase 4 で撤去済み — この節は不要）

## 6. ビルド

```powershell
& 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\amd64\MSBuild.exe' `
  'C:\Git\GenerativeIME\src\GenerativeIME.Tsf\GenerativeIME.Tsf.vcxproj' `
  /p:Configuration=Debug /p:Platform=x64
```

成功すると `src\GenerativeIME.Tsf\build\x64\Debug\` に:
- `GenerativeIME.Tsf.dll`
- `SKK-JISYO.L.utf8`
- `SKK-JISYO.emoji.utf8`
- `mecab.dll` (Debug 版)
- `abseil_dll.dll` / `libprotobufd.dll` (SentencePiece 経由の依存)
- `onnxruntime.dll` (DeBERTa 推論ランタイム)
- `unidic-lite\` 配下に辞書一式

post-build event が自動でステージしている。**DeBERTa モデル (`models\deberta-v2-tiny-ja\`) は post-build ではコピーされない** — 実 IME で動かすには手動で installer 経由 or 手動コピーが必要（Phase 6 で installer に取り込み済み）。

## 7. IME 登録

```powershell
regsvr32 'C:\Git\GenerativeIME\src\GenerativeIME.Tsf\build\x64\Debug\GenerativeIME.Tsf.dll'
```

その後 **再ログイン** で TSF カテゴリ反映 → 言語バーに切替可能。

## 8. Claude Code でセッション復元

```powershell
cd C:\Git\GenerativeIME
claude   # Claude Code CLI 起動
```

中で:

```
/load-session
```

`~/.claude/saved-sessions/` に保存済みセッションがあれば復元される。新しいマシンには無いので、`git log` と `docs/` 配下の設計メモを読ませて作業状況を再構築する形になる。

## 9. 開発時の小ネタ

- **DLL ロックエラー**:
  ```powershell
  $dll = 'C:\Git\GenerativeIME\src\GenerativeIME.Tsf\build\x64\Debug\GenerativeIME.Tsf.dll'
  Move-Item -Path $dll -Destination "$dll.locked.$(Get-Random)" -Force
  ```
- **DebugView** (Sysinternals) で `[GenerativeIME]` で grep して動作確認

## 10. アンインストール

```powershell
regsvr32 /u 'C:\Git\GenerativeIME\src\GenerativeIME.Tsf\build\x64\Debug\GenerativeIME.Tsf.dll'
```
