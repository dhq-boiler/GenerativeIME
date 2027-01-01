param([Parameter(Mandatory)][ValidateSet("Before","After")] [string]$Version)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $root 'scripts/buildenv.ps1')
$env:PATH = "$($BuildEnv.VswhereDir);$env:PATH"
$out = Join-Path $root 'src/GenerativeIME.Tsf/build/x64/Live'
$obj = Join-Path $out "obj-$Version"
New-Item -ItemType Directory -Force $obj | Out-Null
$debug = Join-Path $root 'src/GenerativeIME.Tsf/build/x64/Debug'
Get-ChildItem $debug -File | Where-Object { $_.Name -match '^(SKK-JISYO|coverage-paradigms|onnxruntime)' } | Copy-Item -Destination $out -Force
foreach ($folder in 'unidic-lite','models') {
    New-Item -ItemType Directory -Force "$out/$folder" | Out-Null
    Copy-Item "$debug/$folder/*" -Destination "$out/$folder" -Recurse -Force
}
$inc = Join-Path $BuildEnv.VcpkgRoot 'installed/x64-windows/include'
$lib = Join-Path $BuildEnv.VcpkgRoot 'installed/x64-windows/lib'
$ort = Join-Path $root 'third_party/onnxruntime/onnxruntime-win-x64-1.29.0'
[xml]$proj = Get-Content "$root/src/GenerativeIME.Tsf/GenerativeIME.Tsf.vcxproj"
$sources = foreach($node in $proj.SelectNodes("//*[local-name()='ClCompile'][@Include]")){
    $name = [IO.Path]::GetFileNameWithoutExtension($node.GetAttribute('Include'))
    if($name -notin @('dllmain','classfactory','register','textservice','conversionevents')) {
        (Get-Item -LiteralPath "$root/src/GenerativeIME.Tsf/$name.cpp").FullName
    }
}
$libs = 'user32.lib gdi32.lib ole32.lib oleaut32.lib advapi32.lib uuid.lib shlwapi.lib imm32.lib mecab.lib sentencepiece.lib abseil_dll.lib absl_flags_internal.lib absl_flags_reflection.lib absl_flags_marshalling.lib absl_flags_commandlineflag.lib absl_flags_commandlineflag_internal.lib absl_flags_config.lib absl_flags_program_name.lib absl_flags_private_handle_accessor.lib libprotobuf.lib'
foreach ($file in 'mecab.dll','abseil_dll.dll','libprotobuf.dll') {
    Copy-Item "$lib/../bin/$file" -Destination $out -Force
}
$compile = "`"$($BuildEnv.VcVars64)`" >nul && cl /nologo /LD /EHsc /std:c++20 /utf-8 /MD /O2 /D NDEBUG /D UNICODE /D _UNICODE /D GENERATIVEIME_TEST_STORE /I `"$inc`" /I `"$ort/include`" /Fe:`"$out/Live$Version.dll`" `"$PSScriptRoot/live_input.cpp`" `"$root/src/GenerativeIME.Tsf/conversionevents.cpp`" `"$($sources -join '" "')`" /link /LIBPATH:`"$lib`" $libs"
Push-Location $obj
try { cmd /c $compile; exit $LASTEXITCODE } finally { Pop-Location }
