$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $root 'scripts/buildenv.ps1')
$source = Join-Path $PSScriptRoot 'InstallerUpdateTests'
$fixtures = Join-Path $source 'build'
New-Item -ItemType Directory -Force $fixtures | Out-Null
foreach ($pair in @(@('old', 1), @('new', 2))) {
    $name = $pair[0]; $version = $pair[1]
    $compile = "`"$($BuildEnv.VcVars64)`" >nul && cl /nologo /LD /MT /O2 /D FIXTURE_VERSION=$version /Fo:`"$fixtures/$name.obj`" /Fe:`"$fixtures/$name.dll`" `"$source/fixture.cpp`" /link /INCREMENTAL:NO"
    cmd /c $compile
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
$payload = Join-Path $fixtures 'payload'
New-Item -ItemType Directory -Force $payload | Out-Null
Copy-Item (Join-Path $fixtures 'new.dll') (Join-Path $payload 'GenerativeIME.Tsf.dll') -Force
[IO.File]::WriteAllText((Join-Path $payload 'SKK-JISYO.godan.utf8'), 'NEW')
[IO.File]::WriteAllText((Join-Path $payload 'SKK-JISYO.L.utf8'), 'UNCHANGED')
[IO.File]::WriteAllText((Join-Path $payload 'SKK-JISYO.phrases.utf8'), 'PHRASES')
New-Item -ItemType Directory -Force (Join-Path $payload 'unidic-lite') | Out-Null
[IO.File]::WriteAllText((Join-Path $payload 'unidic-lite/fixture.bin'), 'NEW')
New-Item -ItemType Directory -Force (Join-Path $payload 'models/deberta-v2-tiny-ja') | Out-Null
[IO.File]::WriteAllText((Join-Path $payload 'models/deberta-v2-tiny-ja/model.onnx'), 'UNCHANGED MODEL')
[IO.File]::WriteAllText((Join-Path $payload 'models/deberta-v2-tiny-ja/spm.model'), 'NEW')
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = Join-Path $fixtures 'fixture.zip'
if (Test-Path $zip) { Remove-Item -LiteralPath $zip -Force }
[IO.Compression.ZipFile]::CreateFromDirectory($payload, $zip)
foreach ($embedded in @('false', 'true')) {
    $out = Join-Path $source "build/test-$embedded"
    dotnet build (Join-Path $source 'InstallerUpdateTests.csproj') -c Release -o $out -p:EmbedTestPayload=$embedded -p:NuGetAudit=false --source (Join-Path $root 'installer/build/offline-packages') --nologo -v minimal
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & (Join-Path $out 'InstallerUpdateTests.exe') $fixtures
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
exit 0
