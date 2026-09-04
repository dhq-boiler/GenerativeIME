# Downloads the pinned onnxruntime CPU prebuilt into third_party/onnxruntime/.
# .gitignored, so every fresh checkout needs to run this once (or the installer
# in scripts/setup-mecab-dict.ps1's spirit will call it).

param(
    [string]$Version = "1.29.0",
    [string]$Root = (Join-Path $PSScriptRoot "..")
)

$ErrorActionPreference = "Stop"

$zipName = "onnxruntime-win-x64-$Version.zip"
$url = "https://github.com/microsoft/onnxruntime/releases/download/v$Version/$zipName"
$dest = Join-Path $Root "third_party/onnxruntime"
$expected = Join-Path $dest "onnxruntime-win-x64-$Version"

if (Test-Path (Join-Path $expected "lib/onnxruntime.dll")) {
    Write-Host "[install_onnxruntime] already present at $expected"
    exit 0
}

New-Item -ItemType Directory -Force -Path $dest | Out-Null
$tmp = Join-Path ([System.IO.Path]::GetTempPath()) $zipName
Write-Host "[install_onnxruntime] downloading $url"
Invoke-WebRequest -Uri $url -OutFile $tmp -UseBasicParsing

Write-Host "[install_onnxruntime] extracting to $dest"
Expand-Archive -Path $tmp -DestinationPath $dest -Force
Remove-Item $tmp -Force

Write-Host "[install_onnxruntime] done."
Write-Host "  include: $expected\include"
Write-Host "  lib    : $expected\lib"
