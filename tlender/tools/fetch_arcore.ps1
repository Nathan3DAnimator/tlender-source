# Fetches Google's ARCore SDK for Android (the virtual camera's position, ui_vcam.c / vcam_arcore.c; not kept in git) into
# external/arcore/bin, from Google's Maven repository only, checking the download against the SHA-1 Google publishes
# next to it and the SHA-256 pinned here:
#   - com.google.ar:core (the AAR): classes.jar (the Java side the C API calls into) and jni/arm64-v8a/*.so
#     (libarcore_sdk_c.so, the C API; the tracking itself runs in the phone's "Google Play Services for AR" app).
# Run once per checkout (seconds):
#   powershell -ExecutionPolicy Bypass -File tlender/tools/fetch_arcore.ps1
# Then build the APK (android/build_apk.ps1 packs them when external/arcore/bin is there; without it the phone has no
# position, only the rotation).
$ErrorActionPreference = "Stop"
$ver = "1.57.0"
$sha256 = "DF53BB8EA8E3A9F32E256B91909959D60B2E4C60D8FCC56B905B4C3E926F5C72" # 1.57.0, checked against Google's SHA-1 on 22/11/2026
$root = Join-Path $PSScriptRoot "..\external\arcore"
$bin = Join-Path $root "bin"
New-Item -ItemType Directory -Force $bin | Out-Null
$aar = Join-Path $root "core-$ver.aar"
$base = "https://dl.google.com/android/maven2/com/google/ar/core/$ver/core-$ver.aar"
if (-not (Test-Path $aar)) {
    Write-Host "Downloading $base"
    Invoke-WebRequest -Uri $base -OutFile "$aar.tmp" -UseBasicParsing
    Move-Item -Force "$aar.tmp" $aar
}
$c = (Invoke-WebRequest -Uri "$base.sha1" -UseBasicParsing).Content
if ($c -is [byte[]]) { $c = [Text.Encoding]::ASCII.GetString($c) }
$sha1 = $c.Trim().Split(" ")[0]
$got1 = (Get-FileHash $aar -Algorithm SHA1).Hash
if ($got1 -ne $sha1.ToUpper()) { Remove-Item $aar; throw "core-$ver.aar: SHA-1 $got1, Google publishes $sha1" }
$got256 = (Get-FileHash $aar -Algorithm SHA256).Hash
if ($sha256 -ne "" -and $got256 -ne $sha256) { Remove-Item $aar; throw "core-$ver.aar: SHA-256 $got256, expected $sha256" }
Write-Host "core-$ver.aar: SHA-1 confere com o do Google ($got1), SHA-256 $got256"
Add-Type -AssemblyName System.IO.Compression.FileSystem
$tmp = Join-Path $root "aar"
if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
[System.IO.Compression.ZipFile]::ExtractToDirectory($aar, $tmp)
Copy-Item -Force (Join-Path $tmp "classes.jar") (Join-Path $bin "arcore-classes.jar")
$so = Join-Path $tmp "jni\arm64-v8a"
if (Test-Path $so) { Get-ChildItem $so -Filter *.so | ForEach-Object { Copy-Item -Force $_.FullName (Join-Path $bin $_.Name) } }
Copy-Item -Force (Join-Path $tmp "AndroidManifest.xml") (Join-Path $bin "arcore-AndroidManifest.xml")
Get-ChildItem $bin | ForEach-Object { "{0,-34} {1,10:N0} bytes" -f $_.Name, $_.Length }
