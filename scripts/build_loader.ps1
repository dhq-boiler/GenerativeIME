param([string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'buildenv.ps1')
if (!$OutputDirectory) { $OutputDirectory = Join-Path $root 'src/GenerativeIME.Tsf/build/x64/Release' }
New-Item -ItemType Directory -Force $OutputDirectory | Out-Null
$source = Join-Path $root 'src/GenerativeIME.Loader'
$compile = "`"$($BuildEnv.VcVars64)`" >nul && cl /nologo /LD /MT /O2 /EHsc /utf-8 /Fo:`"$OutputDirectory/loader.obj`" /Fe:`"$OutputDirectory/GenerativeIME.Loader.dll`" `"$source/loader.cpp`" /link /DEF:`"$source/loader.def`""
cmd /c $compile
exit $LASTEXITCODE
