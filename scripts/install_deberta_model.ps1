# Sets up third_party/models/deberta-v2-tiny-ja/ by (a) making sure the
# project's onnx venv exists and (b) running convert_deberta_to_onnx.py.
# Idempotent — re-running is a no-op if model.onnx is already present.
#
# Model files are gitignored (see p2-model-files decision: HF DL script).
# Every fresh checkout that needs the ranker to work must run this once.

param(
    [string]$Root = (Join-Path $PSScriptRoot ".."),
    [string]$ModelId = "ku-nlp/deberta-v2-tiny-japanese",
    [string]$OutDir = "third_party/models/deberta-v2-tiny-ja",
    [switch]$Force
)

$ErrorActionPreference = "Stop"

$absOut = Join-Path $Root $OutDir
$onnxPath = Join-Path $absOut "model.onnx"

if ((Test-Path $onnxPath) -and (-not $Force)) {
    $sizeMib = [math]::Round((Get-Item $onnxPath).Length / 1MB, 2)
    Write-Host "[install_deberta_model] already present: $onnxPath ($sizeMib MiB)"
    Write-Host "  (pass -Force to re-convert)"
    exit 0
}

$venvDir = Join-Path $Root ".venv-onnx"
$venvPy = Join-Path $venvDir "Scripts/python.exe"
$req = Join-Path $Root "scripts/requirements-onnx.txt"

if (-not (Test-Path $venvPy)) {
    Write-Host "[install_deberta_model] creating venv at $venvDir"
    & python -m venv $venvDir
    if ($LASTEXITCODE -ne 0) { throw "python -m venv failed (exit $LASTEXITCODE)" }
}

Write-Host "[install_deberta_model] installing requirements"
& $venvPy -m pip install --disable-pip-version-check -q -r $req
if ($LASTEXITCODE -ne 0) { throw "pip install failed (exit $LASTEXITCODE)" }

$convert = Join-Path $Root "scripts/convert_deberta_to_onnx.py"
Write-Host "[install_deberta_model] converting $ModelId -> $absOut"
& $venvPy $convert --model $ModelId --out $absOut
if ($LASTEXITCODE -ne 0) { throw "conversion failed (exit $LASTEXITCODE)" }

Write-Host "[install_deberta_model] done."
