# Fetches the key's matting models (not kept in git) into external/matte/downloads for tlender_tests key, from the
# official source only, checking each file's SHA-256 (the same URLs and hashes as the app's catalog, src/mocap_models.c):
#   - ViTMatte-S / -B (hustvl, the Hugging Face model card says apache-2.0; code MIT), the ONNX conversion of the same
#     weights by Xenova (Hugging Face, transformers.js), pinned by commit. The app itself downloads them in
#     Preferences > AI > Key Models; this script is for the tests (they install from this folder, never the user's).
#   - -Ref: a Python venv with PyTorch (CPU) and transformers runs tools/matte_ref.py, the reference of the test
#     (hustvl's weights through the official VitMatteImageProcessor) on tests/data/matte, and checks the ONNX against it.
#   powershell -ExecutionPolicy Bypass -File tlender/tools/fetch_matte_models.ps1 [-Base] [-Ref] [-Python <python.exe>]
#                                                                                 [-Work <folder>]
param(
    [switch]$Base,
    [switch]$Ref,
    [string]$Python = "",
    [string]$Work = ""
)
$ErrorActionPreference = "Stop"
$tl = Split-Path -Parent $PSScriptRoot
$dl = Join-Path $tl "external\matte\downloads"
New-Item -ItemType Directory -Force $dl | Out-Null
if ($Work -eq "") { $Work = Join-Path $env:TEMP "tlender_matte" }
New-Item -ItemType Directory -Force $Work | Out-Null

function Get-Checked([string]$url, [string]$out, [string]$sha) {
    if ((Test-Path $out) -and ((Get-FileHash $out -Algorithm SHA256).Hash -eq $sha)) { Write-Host "$(Split-Path $out -Leaf): already here"; return }
    Write-Host "Downloading $url"
    Invoke-WebRequest -Uri $url -OutFile "$out.tmp" -UseBasicParsing
    $h = (Get-FileHash "$out.tmp" -Algorithm SHA256).Hash
    if ($h -ne $sha) { Remove-Item "$out.tmp"; throw "$(Split-Path $out -Leaf): SHA-256 $h, expected $sha" }
    Move-Item -Force "$out.tmp" $out
}

# the files are named as the app installs them (both downloads are called model.onnx)
Get-Checked "https://huggingface.co/Xenova/vitmatte-small-composition-1k/resolve/6bc1297f6140f055a227b6d2cfe8c093281f35d2/onnx/model.onnx" `
    (Join-Path $dl "vitmatte_s.onnx") "BF28D2E0BE2C073286E88D60AD649D7123DA2749A2D99133FD1098D5887E0225"
if ($Base) {
    Get-Checked "https://huggingface.co/Xenova/vitmatte-base-composition-1k/resolve/1290b014b994e95ca1b9dd9c5f72c3b6d5b7236a/onnx/model.onnx" `
        (Join-Path $dl "vitmatte_b.onnx") "F6978437F5068849BCBF49B1F4E37B90AACA5155744E9FDE4E6C689F70C2B9EE"
}
if (-not $Ref) { exit 0 }

# The reference: PyTorch (CPU) + transformers in a venv (~1 GB in the work folder)
if ($Python -eq "") {
    $py = Get-ChildItem "C:\Program Files\Blender Foundation\*\*\python\bin\python.exe" -ErrorAction SilentlyContinue | Sort-Object FullName | Select-Object -Last 1
    if (-not $py) { throw "No Python: pass -Python <python.exe> (3.10+)" }
    $Python = $py.FullName
}
$venv = Join-Path $Work "venv"
$vpy = Join-Path $venv "Scripts\python.exe"
if (-not (Test-Path $vpy)) {
    & $Python -m venv $venv
    & $vpy -m pip install -q --upgrade pip
    & $vpy -m pip install -q torch --index-url https://download.pytorch.org/whl/cpu
    & $vpy -m pip install -q "transformers<5" numpy pillow onnxruntime safetensors
}
$env:HF_HOME = Join-Path $Work "hf"
$data = Join-Path $tl "tests\data\matte"
& $vpy (Join-Path $PSScriptRoot "matte_ref.py") $data --onnx (Join-Path $dl "vitmatte_s.onnx")
if ($LASTEXITCODE -ne 0) { throw "matte_ref.py failed" }
