# The key's PBR models (key_pbr.h), from the official sources only, checking each download's SHA-256:
#   - MoGe-2 ViT-S (and -Base: ViT-B) normal, Microsoft, code and weights MIT: the official ONNX of Hugging Face
#     (Ruicheng/moge-2-*-normal-onnx) pinned by commit, into external/pbr/downloads (the same files and hashes as the
#     app's catalog, src/mocap_models.c; the app downloads them itself in Preferences > AI);
#   - Marigold IID-appearance v1-1 (ETH Zurich PRS; code Apache 2.0, weights CreativeML Open RAIL++-M, whose use
#     restrictions apply to whoever uses them): there is no official ONNX, so a Python venv with PyTorch (CPU) and
#     diffusers downloads the official fp16 weights (pinned commit, SHA-256 checked) and tools/marigold_export.py
#     exports the three ONNX files the app runs (VAE encoder, UNet in fp16, VAE decoder; ~2 GB) into -Out
#     (external/pbr/marigold by default). Install that folder in Preferences > AI > Key Models (PC only).
#   - -Ref: after tlender_tests key-pbr-ref <folder>, diffusers' own pipeline on the same image and noise, compared
#     with the app's output (tools/marigold_export.py --ref).
# Run once (tens of minutes: ~4 GB of downloads and the export; the venv takes ~1.5 GB in the work folder):
#   powershell -ExecutionPolicy Bypass -File tlender/tools/fetch_marigold.ps1 [-Base] [-SkipMarigold] [-Out <folder>]
#                                                                             [-Python <python.exe>] [-Work <folder>]
#                                                                             [-Ref <folder>]
param(
    [switch]$Base,
    [switch]$SkipMarigold,
    [string]$Out = "",
    [string]$Python = "",
    [string]$Work = "",
    [string]$Ref = ""
)
$ErrorActionPreference = "Stop"
$tl = Split-Path -Parent $PSScriptRoot
$dl = Join-Path $tl "external\pbr\downloads"
New-Item -ItemType Directory -Force $dl | Out-Null
if ($Out -eq "") { $Out = Join-Path $tl "external\pbr\marigold" }
if ($Work -eq "") { $Work = Join-Path $env:TEMP "tlender_pbr" }
New-Item -ItemType Directory -Force $Work | Out-Null

function Get-Checked([string]$url, [string]$out, [string]$sha) {
    if ((Test-Path $out) -and ((Get-FileHash $out -Algorithm SHA256).Hash -eq $sha)) { Write-Host "$(Split-Path $out -Leaf): already here"; return }
    Write-Host "Downloading $url"
    Invoke-WebRequest -Uri $url -OutFile "$out.tmp" -UseBasicParsing
    $h = (Get-FileHash "$out.tmp" -Algorithm SHA256).Hash
    if ($h -ne $sha) { Remove-Item "$out.tmp"; throw "$(Split-Path $out -Leaf): SHA-256 $h, expected $sha" }
    Move-Item -Force "$out.tmp" $out
}

# MoGe-2 (the files are named as the app installs them: both downloads are called model.onnx)
Get-Checked "https://huggingface.co/Ruicheng/moge-2-vits-normal-onnx/resolve/e50ffda41565591092adea54c6ac83d6212e1e23/model.onnx" `
    (Join-Path $dl "moge2_vits_normal.onnx") "24EACB5DC7A2C54C7BC98F7DE085FFBED79AD006EA5B664C2C2CDC02FF3A52F0"
if ($Base) {
    Get-Checked "https://huggingface.co/Ruicheng/moge-2-vitb-normal-onnx/resolve/2d247a122ada42ce700fe59273cd62e076da1f32/model.onnx" `
        (Join-Path $dl "moge2_vitb_normal.onnx") "BBF14E07A30F11E69D36AB861590123F5598ABABCBC8946A063EB4A966F35A21"
}
if ($SkipMarigold -and $Ref -eq "") { exit 0 }

# Marigold: PyTorch (CPU) + diffusers in a venv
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
    & $vpy -m pip install -q "diffusers>=0.33,<0.36" "transformers<5" "huggingface-hub>=0.34,<1.0" accelerate safetensors onnx onnxruntime numpy pillow
}
$env:HF_HOME = Join-Path $Work "hf"
$env:HF_HUB_DISABLE_TELEMETRY = "1"
$script = Join-Path $PSScriptRoot "marigold_export.py"
if ($Ref -ne "") {
    & $vpy $script --ref $Ref --models $Out
    if ($LASTEXITCODE -ne 0) { throw "marigold_export.py --ref failed" }
    exit 0
}
& $vpy $script $Out
if ($LASTEXITCODE -ne 0) { throw "marigold_export.py failed" }
Write-Host "Marigold: $Out (install this folder in Preferences > AI > Key Models)"
