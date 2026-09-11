param([string]$Dll = 'C:\Program Files\GenerativeIME\GenerativeIME.Loader.dll')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $root 'scripts/buildenv.ps1')
$out = Join-Path $root 'tests/tsf_interface_test.exe'
$compile = "`"$($BuildEnv.VcVars64)`" >nul && cl /nologo /EHsc /std:c++20 /utf-8 /Fe:`"$out`" `"$PSScriptRoot/tsf_interface_test.cpp`" /link ole32.lib uuid.lib"
cmd /c $compile
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $out $Dll
exit $LASTEXITCODE
