# build_installer.ps1 - Build the single-file WPF installer.
#
# Produces installer/build/GenerativeImeInstaller.exe with the entire
# payload (TSF DLL, DictManager, MeCab + UniDic-Lite dict, SKK dicts,
# GenerativeImeSetup.exe, SeedHkcu.ps1) embedded as a zip resource.
# End users get one exe — double-click, UAC, done.
#
# Framework-dependent single-file publish: needs .NET 10 Desktop Runtime
# on the target machine, keeps the exe under ~150 MB. Same trade-off as
# the DictManager csproj.
#
# Usage:
#   .\installer\build_installer.ps1                   # full build
#   .\installer\build_installer.ps1 -SkipRebuild      # reuse binaries
#   .\installer\build_installer.ps1 -Version 0.2.30   # CI-driven version

[CmdletBinding()]
param(
    [switch]$SkipRebuild,
    [string]$Version = ''
)

$ErrorActionPreference = 'Stop'

$root       = Split-Path -Parent $PSScriptRoot
$installer  = $PSScriptRoot
$buildDir   = Join-Path $installer 'build'
$payloadDir = Join-Path $buildDir 'payload'
$exeOut     = Join-Path $buildDir 'GenerativeImeInstaller.exe'
$tsfProj    = Join-Path $root 'src\GenerativeIME.Tsf\GenerativeIME.Tsf.vcxproj'
$tsfDll     = Join-Path $root 'src\GenerativeIME.Tsf\build\x64\Release\GenerativeIME.Tsf.dll'
$skkSrc     = Join-Path $root 'third_party\skk\SKK-JISYO.L.utf8'
$skkEmoji   = Join-Path $root 'third_party\skk\SKK-JISYO.emoji.utf8'
$skkLoan    = Join-Path $root 'third_party\skk\SKK-JISYO.loanwords.utf8'
$skkGodan   = Join-Path $root 'third_party\skk\SKK-JISYO.godan.utf8'
$skkConj    = Join-Path $root 'third_party\skk\SKK-JISYO.conjugations.utf8'
$skkPropn   = Join-Path $root 'third_party\skk\SKK-JISYO.propernouns.utf8'
$skkGeo     = Join-Path $root 'third_party\skk\SKK-JISYO.geography.utf8'
$skkPhrases = Join-Path $root 'third_party\skk\SKK-JISYO.phrases.utf8'
$skkLegal   = Join-Path $root 'third_party\skk\SKK-JISYO.legal.utf8'
$unidicSrc  = Join-Path $root 'third_party\mecab\unidic-lite'
# DeBERTa v2 tiny (MLM rerank) — onnxruntime + model + spm tokenizer.
# Bundled with the installer so the ranker singleton at first-use finds
# model.onnx / spm.model next to the TSF DLL (see debertaranker.cpp
# ResolveModelDir → <dll_dir>\models\deberta-v2-tiny-ja).
$ortDll     = Join-Path $root 'third_party\onnxruntime\onnxruntime-win-x64-1.29.0\lib\onnxruntime.dll'
$debertaDir = Join-Path $root 'third_party\models\deberta-v2-tiny-ja'
$dmProj     = Join-Path $root 'src\GenerativeIME.DictManager\GenerativeIME.DictManager.csproj'
$dmPublish  = Join-Path $buildDir 'dictmgr'
$installerProj = Join-Path $root 'src\GenerativeIME.Installer\GenerativeIME.Installer.csproj'
$embeddedDir   = Join-Path $root 'src\GenerativeIME.Installer\Embedded'
$embeddedZip   = Join-Path $embeddedDir 'payload.zip'
$publishDir    = Join-Path $buildDir 'installer-publish'

. (Join-Path $root 'scripts\buildenv.ps1')
$msbuild = $BuildEnv.MSBuild
$vcpkgBin = Join-Path $BuildEnv.VcpkgRoot 'installed\x64-windows\bin'
$env:PATH = "$($BuildEnv.VswhereDir);" + $env:PATH

# Fresh build dir every full run.
if (-not $SkipRebuild) {
    if (Test-Path $buildDir) { Remove-Item -Recurse -Force $buildDir }
    if (Test-Path $embeddedZip) { Remove-Item -Force $embeddedZip }
}
New-Item -ItemType Directory -Force -Path $payloadDir  | Out-Null
New-Item -ItemType Directory -Force -Path $embeddedDir | Out-Null

# --- Build TSF DLL (Release x64) ---
# SolutionDir varies by build entry point, so the project anchors OutDir
# on MSBuildThisFileDirectory to prevent packaging a different build tree.
if (-not $SkipRebuild) {
    Write-Host '[build] TSF DLL' -ForegroundColor Cyan
    & $msbuild $tsfProj /p:Configuration=Release /p:Platform=x64 /nologo /v:minimal /m 2>&1 | Select-Object -Last 3
    if ($LASTEXITCODE -ne 0) { throw 'TSF build failed' }
}
if (-not (Test-Path $tsfDll)) { throw "TSF DLL missing: $tsfDll" }
$nativeInput = Get-ChildItem (Split-Path $tsfProj) -File |
    Where-Object { $_.Extension -in '.cpp', '.h', '.vcxproj' } |
    Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
if ((Get-Item -LiteralPath $tsfDll).LastWriteTimeUtc -lt $nativeInput.LastWriteTimeUtc) {
    throw "TSF DLL predates native source: $($nativeInput.FullName). Build Release x64 before packaging."
}
Write-Host ("  TSF: {0} SHA256 {1}" -f $tsfDll, (Get-FileHash -LiteralPath $tsfDll -Algorithm SHA256).Hash)

$loaderDll = Join-Path (Split-Path $tsfDll) 'GenerativeIME.Loader.dll'
if (-not $SkipRebuild) {
    & (Join-Path $root 'scripts/build_loader.ps1') -OutputDirectory (Split-Path $tsfDll)
    if ($LASTEXITCODE -ne 0) { throw 'Loader build failed' }
}
if (-not (Test-Path $loaderDll)) { throw "Loader DLL missing: $loaderDll" }

# --- Build DictManager (net10 WPF publish, framework-dependent) ---
if (-not $SkipRebuild) {
    Write-Host '[build] DictManager' -ForegroundColor Cyan
    & dotnet publish $dmProj -c Release --self-contained false -o $dmPublish --nologo -v m 2>&1 | Select-Object -Last 3
    if ($LASTEXITCODE -ne 0) { throw 'DictManager publish failed' }
}

# --- Stage payload ---
Write-Host '[stage] payload' -ForegroundColor Cyan
Copy-Item $tsfDll     (Join-Path $payloadDir 'GenerativeIME.Tsf.dll') -Force
Copy-Item $loaderDll  $payloadDir -Force
Copy-Item $skkSrc     $payloadDir -Force
Copy-Item $skkEmoji   $payloadDir -Force
Copy-Item $skkLoan    $payloadDir -Force
Copy-Item $skkGodan   $payloadDir -Force
Copy-Item $skkConj    $payloadDir -Force
Copy-Item $skkPropn   $payloadDir -Force
Copy-Item $skkGeo     $payloadDir -Force
Copy-Item $skkPhrases $payloadDir -Force
Copy-Item $skkLegal   $payloadDir -Force
Copy-Item (Join-Path $root 'third_party/skk/SKK-JISYO.coverage.utf8') $payloadDir -Force
Copy-Item (Join-Path $root 'third_party/skk/SKK-JISYO.mined.utf8') $payloadDir -Force
Copy-Item (Join-Path $root 'third_party/skk/SKK-JISYO.public.utf8') $payloadDir -Force
Copy-Item (Join-Path $root 'third_party/skk/coverage-paradigms.tsv') $payloadDir -Force
$phraseLicenses = Join-Path $payloadDir 'licenses/JMdict'
New-Item -ItemType Directory -Force $phraseLicenses | Out-Null
Copy-Item (Join-Path $root 'third_party/skk/licenses/JMdict/*') $phraseLicenses -Force
$skkLicenses = Join-Path $payloadDir 'licenses/SKK'
New-Item -ItemType Directory -Force $skkLicenses | Out-Null
Copy-Item (Join-Path $root 'third_party/skk/licenses/SKK/*') $skkLicenses -Force
Copy-Item (Join-Path $installer 'payload\SeedHkcu.ps1') $payloadDir -Force
Copy-Item (Join-Path $vcpkgBin 'mecab.dll')          $payloadDir -Force
Copy-Item (Join-Path $vcpkgBin 'msvcp140.dll')       $payloadDir -Force -ErrorAction SilentlyContinue
Copy-Item (Join-Path $vcpkgBin 'vcruntime140.dll')   $payloadDir -Force -ErrorAction SilentlyContinue
Copy-Item (Join-Path $vcpkgBin 'vcruntime140_1.dll') $payloadDir -Force -ErrorAction SilentlyContinue
# DeBERTa runtime deps. onnxruntime.dll ships with the prebuilt bundle;
# abseil_dll.dll + libprotobuf.dll come from vcpkg (sentencepiece pulled
# them in) — the release variants live next to mecab.dll in $vcpkgBin.
if (-not (Test-Path $ortDll)) {
    throw "onnxruntime.dll missing: $ortDll (run scripts/install_onnxruntime.ps1)"
}
Copy-Item $ortDll                                    $payloadDir -Force
Copy-Item (Join-Path $vcpkgBin 'abseil_dll.dll')     $payloadDir -Force
Copy-Item (Join-Path $vcpkgBin 'libprotobuf.dll')    $payloadDir -Force
Get-ChildItem $dmPublish -File |
    Where-Object { $_.Extension -in '.exe', '.dll', '.json' } |
    ForEach-Object { Copy-Item $_.FullName $payloadDir -Force }
$unidicDst = Join-Path $payloadDir 'unidic-lite'
New-Item -ItemType Directory -Force -Path $unidicDst | Out-Null
Copy-Item -Recurse -Force (Join-Path $unidicSrc '*') $unidicDst
# DeBERTa v2 tiny model + spm tokenizer. Layout matches ResolveModelDir()
# in debertaranker.cpp: <dll_dir>\models\deberta-v2-tiny-ja\{model.onnx,spm.model}.
# The trailing metadata JSONs (config.json, tokenizer_config.json, etc.)
# are HF/Python provenance artifacts the C++ ranker doesn't read — we
# still ship them (small, ~4MB total) so a curious operator can inspect
# what got installed without pulling the source repo.
if (-not (Test-Path (Join-Path $debertaDir 'model.onnx'))) {
    throw "DeBERTa model.onnx missing under $debertaDir (run scripts/install_deberta_model.ps1)"
}
if (-not (Test-Path (Join-Path $debertaDir 'spm.model'))) {
    throw "DeBERTa spm.model missing under $debertaDir (run scripts/install_deberta_model.ps1)"
}
$debertaDst = Join-Path $payloadDir 'models\deberta-v2-tiny-ja'
New-Item -ItemType Directory -Force -Path $debertaDst | Out-Null
# Explicit allow-list — no int8 variant (not adopted yet, see p3 notes),
# no ONNX external-data shards (this build fits in a single model.onnx).
$debertaFiles = @(
    'model.onnx', 'spm.model',
    'config.json', 'special_tokens_map.json',
    'tokenizer.json', 'tokenizer_config.json', 'conversion_meta.json'
)
foreach ($f in $debertaFiles) {
    $src = Join-Path $debertaDir $f
    if (Test-Path $src) { Copy-Item $src $debertaDst -Force }
}

$continuationDir = Join-Path $root 'third_party/models/continuation-ja'
$continuationDst = Join-Path $payloadDir 'models/continuation-ja'
New-Item -ItemType Directory -Force -Path $continuationDst | Out-Null
foreach ($file in @('model.onnx', 'spm.model', 'conversion_meta.json')) {
    Copy-Item (Join-Path $continuationDir $file) $continuationDst -Force -ErrorAction Stop
}

$payloadSize = (Get-ChildItem $payloadDir -Recurse -File | Measure-Object Length -Sum).Sum
Write-Host ('  payload total: {0:N0} bytes ({1:N0} MB)' -f $payloadSize, ($payloadSize / 1MB))

# --- Zip payload into embedded resource ---
# The zip lands INSIDE the installer project so csproj's EmbeddedResource
# picks it up on next build. Use fastest compression (Optimal + Deflate
# is default) — brotli would compress better but System.IO.Compression's
# ZipArchive on the extract side reads deflate only.
Write-Host '[zip] payload → embedded resource' -ForegroundColor Cyan
if (Test-Path $embeddedZip) { Remove-Item -Force $embeddedZip }
Add-Type -AssemblyName 'System.IO.Compression.FileSystem'
[System.IO.Compression.ZipFile]::CreateFromDirectory(
    $payloadDir, $embeddedZip,
    [System.IO.Compression.CompressionLevel]::Optimal,
    $false)  # don't include the top folder as a container
$zipSize = (Get-Item $embeddedZip).Length
Write-Host ('  {0}  ({1:N0} bytes / {2:N0} MB)' -f $embeddedZip, $zipSize, ($zipSize / 1MB))

# --- Build + publish installer as single-file exe ---
Write-Host '[publish] installer (single-file, framework-dependent)' -ForegroundColor Cyan
$publishArgs = @(
    'publish', $installerProj,
    '-c', 'Release',
    '-r', 'win-x64',
    # Self-contained: bundles the .NET 10 Desktop Runtime so the installer
    # runs on a machine that doesn't have it. Without this, we couldn't
    # combine PublishSingleFile with EnableCompressionInSingleFile (SDK
    # 10.0.301+ errors NETSDK1176), and the framework-dependent uncompressed
    # exe was ~207 MB — larger than the compressed self-contained one at
    # ~130 MB. IME users installing on a fresh Windows box also don't have
    # to hunt for a Desktop Runtime download first.
    '--self-contained', 'true',
    '-p:PublishSingleFile=true',
    '-p:IncludeNativeLibrariesForSelfExtract=true',
    '-p:EnableCompressionInSingleFile=true',
    '-o', $publishDir,
    '--nologo', '-v', 'm'
)
if ($Version) {
    $publishArgs += "-p:InstallerVersion=$Version"
    Write-Host "  InstallerVersion: $Version"
}
& dotnet @publishArgs 2>&1 | Select-Object -Last 5
if ($LASTEXITCODE -ne 0) { throw 'installer publish failed' }

$srcExe = Join-Path $publishDir 'GenerativeImeInstaller.exe'
if (-not (Test-Path $srcExe)) { throw "publish did not produce exe: $srcExe" }
Copy-Item $srcExe $exeOut -Force

$exeSize = (Get-Item $exeOut).Length
Write-Host ''
Write-Host ('[done] {0}  ({1:N0} bytes / {2:N0} MB)' -f $exeOut, $exeSize, ($exeSize / 1MB)) -ForegroundColor Green
Write-Host ('       SHA256 {0}' -f (Get-FileHash $exeOut -Algorithm SHA256).Hash)
