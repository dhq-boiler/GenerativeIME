# Probe existing review rows without regenerating or replacing dictionaries.
param(
    [string]$Review,
    [string]$Report,
    [switch]$SkipBuild
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Review) { $Review = Join-Path $PSScriptRoot 'out/conj_review.tsv' }
if (-not $Report) { $Report = Join-Path $PSScriptRoot 'out/conj_revalidated.tsv' }
. (Join-Path $root 'scripts/buildenv.ps1')
$src = Join-Path $root 'src/GenerativeIME.Tsf'
$exe = Join-Path $src 'build/x64/Debug/revalidate_conjugation_candidates.exe'
if (-not $SkipBuild) {
    $inc = Join-Path $BuildEnv.VcpkgRoot 'installed/x64-windows/include'
    $lib = Join-Path $BuildEnv.VcpkgRoot 'installed/x64-windows/debug/lib'
    $sources = @('skkdictionary.cpp','mecabanalyzer.cpp','bunsetsu.cpp','modernranking.cpp','learningstore.cpp')
    $sourceArgs = ($sources | ForEach-Object { '"' + (Join-Path $src $_) + '"' }) -join ' '
    $compile = "`"$($BuildEnv.VcVars64)`" >nul && cl /nologo /EHsc /std:c++20 /utf-8 /MDd /D _DEBUG /D GENERATIVEIME_TEST_STORE /I `"$inc`" /I `"$src`" /Fe:`"$exe`" `"$PSScriptRoot/revalidate_conjugation_candidates.cpp`" $sourceArgs /link /LIBPATH:`"$lib`" mecab.lib shlwapi.lib shell32.lib ole32.lib user32.lib"
    cmd /c $compile
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
& $exe $Review $Report
exit $LASTEXITCODE
