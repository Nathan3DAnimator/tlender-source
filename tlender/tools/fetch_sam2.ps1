# Fetches what the rotoscoping's SAM 2 needs (not kept in git) into external/sam2/bin, from the official sources only,
# checking each download's SHA-256 (and Microsoft's signature on the DLLs):
#   - ONNX Runtime with DirectML (Microsoft, MIT): the NuGet package Microsoft.ML.OnnxRuntime.DirectML (the DirectML
#     build is published there, not in the GitHub release zips), onnxruntime.dll + onnxruntime_providers_shared.dll;
#   - DirectML (Microsoft, redistributable in applications: external/sam2/LICENSE-DirectML.txt): Microsoft.AI.DirectML;
#   - the SAM 2.1 checkpoint (Meta, Apache 2.0) from dl.fbaipublicfiles.com, exported to ONNX by tools/sam2_export.py
#     with the official code (github.com/facebookresearch/sam2 at a fixed commit) in a Python venv with PyTorch (CPU).
# Run once per checkout (minutes; the venv takes ~1 GB in the work folder):
#   powershell -ExecutionPolicy Bypass -File tlender/tools/fetch_sam2.ps1 [-Model tiny|small] [-Python <python.exe>]
#                                                                         [-Work <folder>] [-SkipExport]
# Then rebuild: CMake copies the files into `sam2` next to the executables (and make_dist.ps1 into the package).
param(
    [ValidateSet("tiny", "small")] [string]$Model = "tiny",
    [string]$Python = "",
    [string]$Work = "",
    [switch]$SkipExport
)
$ErrorActionPreference = "Stop"
$bin = Join-Path $PSScriptRoot "..\external\sam2\bin"
New-Item -ItemType Directory -Force $bin | Out-Null
if ($Work -eq "") { $Work = Join-Path $env:TEMP "tlender_sam2" }
New-Item -ItemType Directory -Force $Work | Out-Null

function Get-Checked([string]$url, [string]$out, [string]$sha) {
    if ((Test-Path $out) -and ((Get-FileHash $out -Algorithm SHA256).Hash -eq $sha)) { Write-Host "$(Split-Path $out -Leaf): already here"; return }
    Write-Host "Downloading $url"
    Invoke-WebRequest -Uri $url -OutFile "$out.tmp" -UseBasicParsing
    $h = (Get-FileHash "$out.tmp" -Algorithm SHA256).Hash
    if ($h -ne $sha) { Remove-Item "$out.tmp"; throw "$(Split-Path $out -Leaf): SHA-256 $h, expected $sha" }
    Move-Item -Force "$out.tmp" $out
}

function Copy-Signed([string]$src, [string]$dst) {
    $sig = Get-AuthenticodeSignature $src
    if ($sig.Status -ne "Valid" -or $sig.SignerCertificate.Subject -notmatch "O=Microsoft Corporation") {
        throw "$(Split-Path $src -Leaf): not signed by Microsoft ($($sig.Status))"
    }
    Copy-Item -Force $src $dst
}

# 1. ONNX Runtime (DirectML) and DirectML
$ort = Join-Path $Work "microsoft.ml.onnxruntime.directml.1.24.4.nupkg"
Get-Checked "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime.directml/1.24.4/microsoft.ml.onnxruntime.directml.1.24.4.nupkg" $ort "57E9F11B73437BEF7A309496135D4C1F96B1A8E9DDBA60013FA27BFC1D788681"
$dml = Join-Path $Work "microsoft.ai.directml.1.15.4.nupkg"
Get-Checked "https://api.nuget.org/v3-flatcontainer/microsoft.ai.directml/1.15.4/microsoft.ai.directml.1.15.4.nupkg" $dml "4E7CB7DDCE8CF837A7A75DC029209B520CA0101470FCDF275C1F49736A3615B9"
Add-Type -AssemblyName System.IO.Compression.FileSystem
foreach ($p in @(@($ort, "ort"), @($dml, "dml"))) {
    $dir = Join-Path $Work $p[1]
    if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
    [System.IO.Compression.ZipFile]::ExtractToDirectory($p[0], $dir)
}
Copy-Signed (Join-Path $Work "ort\runtimes\win-x64\native\onnxruntime.dll") (Join-Path $bin "onnxruntime.dll")
Copy-Signed (Join-Path $Work "ort\runtimes\win-x64\native\onnxruntime_providers_shared.dll") (Join-Path $bin "onnxruntime_providers_shared.dll")
Copy-Signed (Join-Path $Work "dml\bin\x64-win\DirectML.dll") (Join-Path $bin "DirectML.dll")

# 2. The checkpoint
$ckpts = @{
    tiny  = @("sam2.1_hiera_tiny.pt", "7402E0D864FA82708A20FBD15BC84245C2F26DFF0EB43A4B5B93452DEB34BE69", "configs/sam2.1/sam2.1_hiera_t.yaml");
    small = @("sam2.1_hiera_small.pt", "6D1AA6F30DE5C92224F8172114DE081D104BBD23DD9DC5C58996F0CAD5DC4D38", "configs/sam2.1/sam2.1_hiera_s.yaml")
}
$c = $ckpts[$Model]
$ckpt = Join-Path $Work $c[0]
Get-Checked "https://dl.fbaipublicfiles.com/segment_anything_2/092824/$($c[0])" $ckpt $c[1]
if ($SkipExport) { Write-Host "Skipped the export (-SkipExport): the models in $bin stay as they are."; exit 0 }

# 3. The export: the official code at a fixed commit, PyTorch (CPU) in a venv
$repo = Join-Path $Work "sam2"
if (-not (Test-Path (Join-Path $repo "sam2\build_sam.py"))) {
    if (Test-Path $repo) { Remove-Item -Recurse -Force $repo }
    git clone -q --filter=blob:none --no-checkout https://github.com/facebookresearch/sam2.git $repo
    git -C $repo sparse-checkout set --no-cone "/sam2/" "/LICENSE"
    git -C $repo checkout -q 2b90b9f5ceec907a1c18123530e92e794ad901a4
}
if ($Python -eq "") { # the newest Blender's Python (3.11+) when there is no other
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
    & $vpy -m pip install -q numpy hydra-core iopath pillow tqdm onnx onnxruntime onnxscript
}
$out = Join-Path $Work "onnx_$Model"
& $vpy -I (Join-Path $PSScriptRoot "sam2_export.py") --repo $repo --ckpt $ckpt --cfg $c[2] --out $out --check
if ($LASTEXITCODE -ne 0) { throw "the export failed" }
Get-ChildItem $out | Copy-Item -Force -Destination $bin
Write-Host "SAM 2 ($Model) in $bin (rebuild: CMake copies the files into sam2 next to the executables)"
