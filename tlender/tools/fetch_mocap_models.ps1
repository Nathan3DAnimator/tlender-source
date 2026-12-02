# Fetches what the mocap tests need (not kept in git) into external/mocap, from the official sources only, each file
# checked by its SHA-256 (the same list as src/mocap_models.c; the app downloads the same files on the first use):
#   downloads/  the models: YOLOX-m / YOLOX-tiny HumanArt and RTMW-x / RTMW-m (OpenMMLab, Apache 2.0, MMDeploy's
#               ONNX zips from download.openmmlab.com), MediaPipe's face_landmarker.task and hand_landmarker.task (Google,
#               Apache 2.0, from storage.googleapis.com/mediapipe-models); -Android adds the ONNX Runtime 1.24.3 AAR
#               (Microsoft, MIT, from Maven Central) for the phone
#   images/     the official test images: MMPose's tests/data/coco (4 COCO images) at a fixed commit and MediaPipe's
#               portrait / portrait_rotated / pose from storage.googleapis.com/mediapipe-assets
#   images_hands/ MediaPipe's official hand images (thumb_up, pointing_up, pointing_up_rotated, victory, fist; MC8)
#   ref/        the Python references (tools/mocap_nn_ref.py: the official pre/post-processing with onnxruntime,
#               MediaPipe's FaceLandmarker, LiteRT for the TFLite models; tools/mocap_hands_ref.py: the HandLandmarker) in a
#               venv with numpy, OpenCV, onnxruntime, mediapipe and ai-edge-litert
# Run once per checkout (~470 MB of downloads, the venv ~600 MB in the work folder):
#   powershell -ExecutionPolicy Bypass -File tlender/tools/fetch_mocap_models.ps1 [-Python <python.exe 3.10-3.12>]
#                                                                               [-Work <folder>] [-Android] [-SkipRef]
# Then: tlender_tests mocap-nn (installs the models from downloads/ into external/mocap/models through
# src/mocap_models.c, then compares), tlender_tests bench-mocap-nn (ms per 1080p frame) and tlender_tests mocap-hands.
param(
    [string]$Python = "",
    [string]$Work = "",
    [switch]$Android,
    [switch]$SkipRef
)
$ErrorActionPreference = "Stop"
$root = Join-Path $PSScriptRoot "..\external\mocap"
$dl = Join-Path $root "downloads"
$img = Join-Path $root "images"
New-Item -ItemType Directory -Force $dl, $img | Out-Null
if ($Work -eq "") { $Work = Join-Path $env:TEMP "tlender_mocap" }
New-Item -ItemType Directory -Force $Work | Out-Null

function Get-Checked([string]$url, [string]$out, [string]$sha) {
    if ((Test-Path $out) -and ((Get-FileHash $out -Algorithm SHA256).Hash -eq $sha)) { Write-Host "$(Split-Path $out -Leaf): já está aqui"; return }
    Write-Host "Baixando $url"
    Invoke-WebRequest -Uri $url -OutFile "$out.tmp" -UseBasicParsing
    $h = (Get-FileHash "$out.tmp" -Algorithm SHA256).Hash
    if ($h -ne $sha) { Remove-Item "$out.tmp"; throw "$(Split-Path $out -Leaf): SHA-256 $h, esperado $sha" }
    Move-Item -Force "$out.tmp" $out
}

$ProgressPreference = "SilentlyContinue" # Invoke-WebRequest is many times slower with the progress bar
$mm = "https://download.openmmlab.com/mmpose/v1/projects"
$models = @(
    @("$mm/rtmposev1/onnx_sdk/yolox_m_8xb8-300e_humanart-c2c7a14a.zip", "A000224FD8BA283202BC62D4A5FCDFE353ADB9F468777DBAC1EA2ADA2093ADDE"),
    @("$mm/rtmposev1/onnx_sdk/yolox_tiny_8xb8-300e_humanart-6f3252f9.zip", "36E09CA555916253FA1B5D51BEC01E48E98E1F0AF966C51CE3E844D8C8FC4CFC"),
    @("$mm/rtmw/onnx_sdk/rtmw-dw-x-l_simcc-cocktail14_270e-384x288_20231122.zip", "A87E1AF41A0A067776DBA7D46E1C21C8F6E9F18E247E0E606718DD1F31E96FFD"),
    @("$mm/rtmw/onnx_sdk/rtmw-dw-l-m_simcc-cocktail14_270e-256x192_20231122.zip", "A6D08A575C9D8B8DA7CE6C13E1C7341047FCA35594A6D35DE04B739EBA51139C"),
    @("https://storage.googleapis.com/mediapipe-models/face_landmarker/face_landmarker/float16/1/face_landmarker.task", "64184E229B263107BC2B804C6625DB1341FF2BB731874B0BCC2FE6544E0BC9FF"),
    @("https://storage.googleapis.com/mediapipe-models/hand_landmarker/hand_landmarker/float16/1/hand_landmarker.task", "FBC2A30080C3C557093B5DDFC334698132EB341044CCEE322CCF8BCF3607CDE1"),
    # MC6: MediaPipe's Pose Landmarker (BlazePose GHUM 3D, Apache 2.0): the 3D of the body from one camera
    @("https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_full/float16/1/pose_landmarker_full.task", "5134A3AAD27A58B93DA0088D431F366DA362B44E3CCFBE3462B3827A839011B1"),
    @("https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_heavy/float16/1/pose_landmarker_heavy.task", "64437AF838A65D18E5BA7A0D39B465540069BC8AAE8308DE3E318AAD31FCBC7B"),
    # 20/11: RTMW3D-L (MMPose's rtmpose3d, Apache 2.0; the ONNX export by PocketPose): the 133 points with a depth each
    @("https://huggingface.co/pocketpose/onnx-models/resolve/main/rtmw3d/ccwb3d_td-cc_rtmw3d-l_coco-wholebody_384x288.onnx", "2248034A393622C17A20C63AE04A8DBDF81F1CBAB1FE036BBB38A6C89125D41C")
)
if ($Android) {
    $models += , @("https://repo1.maven.org/maven2/com/microsoft/onnxruntime/onnxruntime-android/1.24.3/onnxruntime-android-1.24.3.aar", "67397E4A970E75617F765D2015CEAF911917E1D822276CFB5792744E8085CBCE")
}
foreach ($m in $models) { Get-Checked $m[0] (Join-Path $dl ($m[0] -split "/")[-1]) $m[1] }

$mmpose = "https://raw.githubusercontent.com/open-mmlab/mmpose/759b39c13fea6ba094afc1fa932f51dc1b11cbf9/tests/data/coco"
$assets = "https://storage.googleapis.com/mediapipe-assets"
$images = @(
    @("$mmpose/000000000785.jpg", "83981537A7BAEAFBEB9C8CB67B3484DC26433F574B3685D021FA537E277E4726"),
    @("$mmpose/000000040083.jpg", "89B9C3771C9428E0E25134CDE9BC0A962318A477D267EF47F8E1872526207DA7"),
    @("$mmpose/000000196141.jpg", "8E66C7DD60FE81FB0EAE99314EB5E6C191E53F739760FA36AE7BA56F10115814"),
    @("$mmpose/000000197388.jpg", "DEC0FBB931CB609BF481E56B89CD2FBBAB79839F22832C3BBE69A8FAE2769CDD"),
    @("$assets/portrait.jpg", "A6F11EFAA834706DB23F275B6115058FA87FC7F14362681E6ABE14E82749DE3E"),
    @("$assets/portrait_rotated.jpg", "F91CA0E4F827B06E9AC037CF58D95F1F3FFBE34238119B7D47EDA35456007F33"),
    @("$assets/pose.jpg", "C8A830ED683C0276D713DD5AEDA28F415F10CD6291972084A40D0D8B934ED62B")
)
foreach ($m in $images) { Get-Checked $m[0] (Join-Path $img ($m[0] -split "/")[-1]) $m[1] }
# MC8: the hands' images in their own folder (mocap_nn_ref.py takes every image of images/)
$imgh = Join-Path $root "images_hands"
New-Item -ItemType Directory -Force $imgh | Out-Null
$hands = @(
    @("$assets/thumb_up.jpg", "5D673C081AB13B8A1812269FF57047066F9C33C07DB5F4178089E8CB3FDC0291"),
    @("$assets/pointing_up.jpg", "ECF8CA2611D08FA25948A4FC10710AF9120E88243A54DA6356BACEA17FF3E36E"),
    @("$assets/pointing_up_rotated.jpg", "50FF66F50281207072A038E5BB6648C43F4AACBFB8204A4D2591868756AAEFF1"),
    @("$assets/victory.jpg", "84CB8853E3DF614E0CB5C93A25E3E2F38EA5E4F92FD428EE7D867ED3479D5764"),
    @("$assets/fist.jpg", "43FA1CABF3F90D574ACCC9A56986E2EE48638CE59FC65AF1846487F73BB2EF24")
)
foreach ($m in $hands) { Get-Checked $m[0] (Join-Path $imgh ($m[0] -split "/")[-1]) $m[1] }
if ($SkipRef) { return }

# The Python references in a venv
if ($Python -eq "") {
    $py = Get-Command python -ErrorAction SilentlyContinue
    if ($py) { $Python = $py.Source }
    else { throw "Sem Python: passe -Python <python.exe> (3.10 a 3.12, o mediapipe ainda não sai para os mais novos)" }
}
$venv = Join-Path $Work "venv"
$vpy = Join-Path $venv "Scripts\python.exe"
if (-not (Test-Path $vpy)) {
    & $Python -m venv $venv
    & $vpy -m pip install -q --upgrade pip
}
& $vpy -m pip install -q numpy opencv-python-headless onnxruntime mediapipe ai-edge-litert
if ($LASTEXITCODE -ne 0) { throw "pip falhou" }
& $vpy -I (Join-Path $PSScriptRoot "mocap_nn_ref.py") (Resolve-Path $root)
if ($LASTEXITCODE -ne 0) { throw "mocap_nn_ref.py falhou" }
& $vpy -I (Join-Path $PSScriptRoot "mocap_hands_ref.py") (Resolve-Path $root)
if ($LASTEXITCODE -ne 0) { throw "mocap_hands_ref.py falhou" }
& $vpy -m pip freeze | Select-String "^(numpy|opencv|onnxruntime|mediapipe|ai-edge-litert)" | Out-File -Encoding utf8 (Join-Path $root "ref\versions.txt")
Write-Host "Pronto: $root"
