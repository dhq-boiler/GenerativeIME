$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $root 'scripts/buildenv.ps1')
$env:PATH = "$($BuildEnv.VswhereDir);$env:PATH"
$src = Join-Path $root 'src/GenerativeIME.Tsf'
$out = Join-Path $src 'build/x64/Debug'
$obj = Join-Path $out 'fkey-test-obj'
New-Item -ItemType Directory -Force $obj | Out-Null
$inc = Join-Path $BuildEnv.VcpkgRoot 'installed/x64-windows/include'
$lib = Join-Path $BuildEnv.VcpkgRoot 'installed/x64-windows/debug/lib'
$ort = Join-Path $root 'third_party/onnxruntime/onnxruntime-win-x64-1.29.0'
[xml]$project = Get-Content (Join-Path $src 'GenerativeIME.Tsf.vcxproj')
$sources = $project.SelectNodes("//*[local-name()='ClCompile'][@Include]") | ForEach-Object { $_.GetAttribute('Include') } | Where-Object { $_ -notin @('dllmain.cpp', 'classfactory.cpp', 'register.cpp', 'textservice.cpp') }
$sourceArgs = ($sources | ForEach-Object { '"' + (Join-Path $src $_) + '"' }) -join ' '
$libs = 'user32.lib gdi32.lib ole32.lib oleaut32.lib advapi32.lib uuid.lib shlwapi.lib imm32.lib mecab.lib sentencepiece.lib abseil_dll.lib absl_flags_internal.lib absl_flags_reflection.lib absl_flags_marshalling.lib absl_flags_commandlineflag.lib absl_flags_commandlineflag_internal.lib absl_flags_config.lib absl_flags_program_name.lib absl_flags_private_handle_accessor.lib libprotobufd.lib'
$compile = "`"$($BuildEnv.VcVars64)`" >nul && cl /nologo /EHsc /std:c++20 /utf-8 /MDd /D _DEBUG /D UNICODE /D _UNICODE /D GENERATIVEIME_TEST_STORE /I `"$inc`" /I `"$ort/include`" /Fe:`"$out/fkey_conversion_test.exe`" `"$PSScriptRoot/fkey_conversion_test.cpp`" $sourceArgs /link /LIBPATH:`"$lib`" $libs"
Push-Location $obj
try {
    cmd /c $compile
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} finally { Pop-Location }
$modelOut = Join-Path $out 'models/deberta-v2-tiny-ja'
New-Item -ItemType Directory -Force $modelOut | Out-Null
Copy-Item (Join-Path $root 'third_party/models/deberta-v2-tiny-ja/model.onnx') $modelOut -Force
Copy-Item (Join-Path $root 'third_party/models/deberta-v2-tiny-ja/spm.model') $modelOut -Force
$continuationOut = Join-Path $out 'models/continuation-ja'
New-Item -ItemType Directory -Force $continuationOut | Out-Null
Copy-Item (Join-Path $root 'third_party/models/continuation-ja/model.onnx') $continuationOut -Force
Copy-Item (Join-Path $root 'third_party/models/continuation-ja/spm.model') $continuationOut -Force
Copy-Item "$ort/lib/onnxruntime.dll" $out -Force
foreach ($dll in 'abseil_dll.dll','libprotobufd.dll','mecab.dll') {
    Copy-Item "$lib/../bin/$dll" $out -Force
}
Get-ChildItem (Join-Path $root 'third_party/skk/SKK-JISYO.*.utf8') | Copy-Item -Destination $out -Force
Copy-Item (Join-Path $root 'third_party/skk/coverage-paradigms.tsv') $out -Force
New-Item -ItemType Directory -Force "$out/unidic-lite" | Out-Null
Copy-Item (Join-Path $root 'third_party/mecab/unidic-lite/*') "$out/unidic-lite" -Recurse -Force
& "$out/fkey_conversion_test.exe"
exit $LASTEXITCODE
