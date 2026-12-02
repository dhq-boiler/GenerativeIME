param([string]$RunName = (Get-Date -Format 'yyyyMMdd-HHmmss'))
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if ($RunName -notmatch '^[a-zA-Z0-9_-]+$') { throw 'RunName must contain only letters, digits, underscores or hyphens.' }
$run = Join-Path $root "tests/build/mining/$RunName"
if (Test-Path -LiteralPath $run) { throw "Run directory already exists: $run" }
$bin = Join-Path $run 'bin'
$out = Join-Path $run 'out'
$obj = Join-Path $run 'obj'
New-Item -ItemType Directory -Path $bin,$out,$obj | Out-Null
. (Join-Path $root 'scripts/buildenv.ps1')
$src = Join-Path $root 'src/GenerativeIME.Tsf'
$inc = Join-Path $BuildEnv.VcpkgRoot 'installed/x64-windows/include'
$lib = Join-Path $BuildEnv.VcpkgRoot 'installed/x64-windows/debug/lib'
$sources = @('skkdictionary.cpp','mecabanalyzer.cpp','bunsetsu.cpp','modernranking.cpp','learningstore.cpp')
$sourceArgs = ($sources | ForEach-Object { '"' + (Join-Path $src $_) + '"' }) -join ' '
$exe = Join-Path $bin 'conjgap_miner.exe'
$compile = "`"$($BuildEnv.VcVars64)`" >nul && cl /nologo /EHsc /std:c++20 /utf-8 /O2 /MDd /D _DEBUG /D GENERATIVEIME_TEST_STORE /I `"$inc`" /I `"$src`" /Fe:`"$exe`" `"$PSScriptRoot/conjgap_miner.cpp`" $sourceArgs /link /LIBPATH:`"$lib`" mecab.lib shlwapi.lib shell32.lib ole32.lib user32.lib"
Push-Location $obj
try {
    cmd /c $compile
    if ($LASTEXITCODE -ne 0) { throw "Miner compilation failed: $LASTEXITCODE" }
} finally { Pop-Location }
Get-ChildItem (Join-Path $root 'third_party/skk/SKK-JISYO.*.utf8') | Copy-Item -Destination $bin
Copy-Item (Join-Path $root 'third_party/skk/coverage-paradigms.tsv') $bin
Copy-Item (Join-Path $lib '../bin/mecab.dll') $bin
Copy-Item (Join-Path $root 'third_party/mecab/unidic-lite') $bin -Recurse
$hashes = Get-ChildItem $bin -File | ForEach-Object {
    @{name=$_.Name; sha256=(Get-FileHash -LiteralPath $_.FullName).Hash}
}
@{startedAtUtc=(Get-Date).ToUniversalTime().ToString('o'); maxVerbs=0; hashes=$hashes} |
    ConvertTo-Json -Depth 5 | Set-Content (Join-Path $run 'manifest.json')
Write-Host "Run directory: $run"
& $exe (Join-Path $root 'third_party/skk/SKK-JISYO.L.utf8') $out 0 (Join-Path $root 'corpus/goldens/wikipedia-top-combined.tsv')
$taskExit = $LASTEXITCODE
@{finishedAtUtc=(Get-Date).ToUniversalTime().ToString('o'); exitCode=$taskExit} |
    ConvertTo-Json | Set-Content (Join-Path $run 'result.json')
exit $taskExit
