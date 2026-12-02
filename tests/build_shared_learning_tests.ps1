$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $root 'scripts/buildenv.ps1')
$out = Join-Path $PSScriptRoot 'build/shared-learning'
New-Item -ItemType Directory -Force $out | Out-Null
$compile = "`"$($BuildEnv.VcVars64)`" >nul && cl /nologo /EHsc /std:c++20 /utf-8 /MDd /D _DEBUG /D GENERATIVEIME_TEST_STORE /Fo:`"$out/`" /Fe:`"$out/shared_learning_test.exe`" `"$PSScriptRoot/shared_learning_test.cpp`" `"$root/src/GenerativeIME.Tsf/learningstore.cpp`" /link shell32.lib ole32.lib user32.lib"
cmd /c $compile
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& "$out/shared_learning_test.exe"
exit $LASTEXITCODE
