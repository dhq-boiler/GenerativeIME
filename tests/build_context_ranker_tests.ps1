$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $root 'scripts/buildenv.ps1')
$out = Join-Path $root 'src/GenerativeIME.Tsf/build/x64/Debug'
$inc = Join-Path $BuildEnv.VcpkgRoot 'installed/x64-windows/include'
$lib = Join-Path $BuildEnv.VcpkgRoot 'installed/x64-windows/debug/lib'
$ort = Join-Path $root 'third_party/onnxruntime/onnxruntime-win-x64-1.29.0'
New-Item -ItemType Directory -Force $out | Out-Null
$libs = 'sentencepiece.lib abseil_dll.lib absl_flags_internal.lib absl_flags_reflection.lib absl_flags_marshalling.lib absl_flags_commandlineflag.lib absl_flags_commandlineflag_internal.lib absl_flags_config.lib absl_flags_program_name.lib absl_flags_private_handle_accessor.lib libprotobufd.lib shlwapi.lib ole32.lib'
$compile = "`"$($BuildEnv.VcVars64)`" >nul && cl /nologo /EHsc /std:c++20 /utf-8 /MDd /D _DEBUG /I `"$inc`" /I `"$ort/include`" /Fe:`"$out/context_ranker_test.exe`" `"$PSScriptRoot/context_ranker_test.cpp`" `"$root/src/GenerativeIME.Tsf/debertaranker.cpp`" /link /LIBPATH:`"$lib`" $libs"
cmd /c $compile
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$modelOut = Join-Path $out 'models/deberta-v2-tiny-ja'
New-Item -ItemType Directory -Force $modelOut | Out-Null
Copy-Item (Join-Path $root 'third_party/models/deberta-v2-tiny-ja/model.onnx') $modelOut -Force
Copy-Item (Join-Path $root 'third_party/models/deberta-v2-tiny-ja/spm.model') $modelOut -Force
Copy-Item "$ort/lib/onnxruntime.dll" $out -Force
Copy-Item "$lib/../bin/abseil_dll.dll" $out -Force
Copy-Item "$lib/../bin/libprotobufd.dll" $out -Force
& "$out/context_ranker_test.exe"
exit $LASTEXITCODE
