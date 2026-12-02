# Fetches the NVIDIA DLSS SDK (NGX) into external/dlss from NVIDIA's official repository (github.com/NVIDIA/DLSS) at a
# fixed tag: the headers, the import library and the license (each checked by SHA-256), and the model DLLs (checked by
# NVIDIA's signature). The SDK is NVIDIA's (LICENSE.txt, the NVIDIA RTX SDKs license): it is not part of the Tlender's
# source and is not kept in the public repository. Without it the Tlender builds and runs, with DLSS reported as
# unavailable. Run once per checkout, then rebuild (CMake finds external/dlss and copies the DLLs next to the exe):
#   powershell -ExecutionPolicy Bypass -File tlender/tools/fetch_dlss.ps1
$ErrorActionPreference = "Stop"
$tag = "v310.9.16"
$base = "https://raw.githubusercontent.com/NVIDIA/DLSS/$tag"
$dlss = Join-Path $PSScriptRoot "..\external\dlss"

# --- SDK: headers, import library, license (same bytes as the tag; the hash guards against a moved tag) -----------------
$sdk = [ordered]@{
    "LICENSE.txt" = @("LICENSE.txt", "d4216e39ebef5f9b50a6712ebb37beeb5379862a67733a9999c651f21592aaf0")
    "lib/Windows_x86_64/x64/nvsdk_ngx_d.lib" = @("lib\x64\nvsdk_ngx_d.lib", "bc43df9ec032004fde681d3e3afd01cde239e03a0125b822e88674c84287f99c")
}
$headers = @{
    "nvsdk_ngx.h" = "dc38e7467cf415379c9d12ae1b6e4a494c453ed92720fb53e92aecb523e7b848"
    "nvsdk_ngx_defs.h" = "ea23f33497cd274860d1c25a97644fce807dcb0037c594547203343103fad03e"
    "nvsdk_ngx_defs_dlssd.h" = "2e97fe1595b1334f71b51724f2cb67496e8c296a7a2eec5606da53055882e716"
    "nvsdk_ngx_defs_dlssg.h" = "c29765ab9e0125f9d724ae9811cc2abe03738d17486ec8eee80d78a1504549e1"
    "nvsdk_ngx_defs_vk.h" = "0a24d0861ace7d6b9362a67b7f08bea1b33ea123c5ce730b19133de8a891d031"
    "nvsdk_ngx_helpers.h" = "5bcbadfe7478b802cf6d3aca4dc5ddd7d0889b99726e69c63f9e9bd555f44471"
    "nvsdk_ngx_helpers_cuda.h" = "f2851a76107bdf4fbcb7b261f3c35573c312d8ecb4bc18fb02d9e2cec7705042"
    "nvsdk_ngx_helpers_d3d.h" = "ec75224f36ed6580baaf250fa83620405ad81a1d98c2c436654a0c9cf6a6b8ba"
    "nvsdk_ngx_helpers_dlssd.h" = "a25fdda925b479dfe869593aeba311ef08793da54e0391f2fe2fe756cbef5532"
    "nvsdk_ngx_helpers_dlssd_cuda.h" = "7e35cde214d905346a487b9a28c05d35e1c55b480e237fe3de69580a7e332730"
    "nvsdk_ngx_helpers_dlssd_d3d.h" = "6df9d02c6f47feee3afc8d12340a9f554a7ddce4ddacb1b6a13a42b26c2c6293"
    "nvsdk_ngx_helpers_dlssd_vk.h" = "11df8fbda532a97fe867c8ef2b40058b49b7898183710f3468e55b1eedb8f40b"
    "nvsdk_ngx_helpers_dlssg.h" = "6881d21419c40c78ec948b326902ece09fc112b0223144d51c4905f3fced7a1f"
    "nvsdk_ngx_helpers_dlssg_d3d.h" = "6335ebcb95de39a361e87fe0257d6ce0723e5d8deaa15db3b35afacf2b3f4220"
    "nvsdk_ngx_helpers_dlssg_vk.h" = "b371d90b9f4372b9a415e68a0afbdc2f31b7b552e219a9637d848749bc965316"
    "nvsdk_ngx_helpers_vk.h" = "c192bff72138f12f770db48e12c1d8f712dfc81ea0e8e055ebb27d8dd1b31623"
    "nvsdk_ngx_loader.h" = "abdf5f66a692620538357d29fdf78e3e2a677ee8140b7a638962ecb766585e75"
    "nvsdk_ngx_params.h" = "943bc8cc5cdae03b6303016fbad3183636f2335ae27a2d18776798c3b4efabbc"
    "nvsdk_ngx_params_dlssd.h" = "d41e3ba8f1d72583b55273092c99bf426dc4a0d46de827229e25d5b1325a370e"
    "nvsdk_ngx_params_dlssg.h" = "c24fa5aa68ffa2808c828b75cfa32843f1606f80a145f84055ac450d7e6c74ad"
    "nvsdk_ngx_standalone_common.h" = "38413c3338b0aea0202c07da95d426bfee7080a42913823fa2d9dd585b087b53"
    "nvsdk_ngx_standalone_cuda.h" = "b23436ed5040051ac8e81554c9af080f2463c941435bbc3b82222e5431a09499"
    "nvsdk_ngx_vk.h" = "2d364ce7132881eb669e9498fd570d74cba563b1fbebc82c235f8e1ad2dd8b6d"
}
foreach ($h in $headers.Keys) { $sdk["include/$h"] = @("include\$h", $headers[$h]) }

foreach ($src in $sdk.Keys) {
    $out = Join-Path $dlss $sdk[$src][0]
    $want = $sdk[$src][1]
    if ((Test-Path $out) -and (Get-FileHash $out -Algorithm SHA256).Hash.ToLower() -eq $want) { continue }
    New-Item -ItemType Directory -Force (Split-Path -Parent $out) | Out-Null
    Write-Host "Downloading $base/$src"
    Invoke-WebRequest -Uri "$base/$src" -OutFile "$out.tmp" -UseBasicParsing
    $got = (Get-FileHash "$out.tmp" -Algorithm SHA256).Hash.ToLower()
    if ($got -ne $want) { Remove-Item "$out.tmp"; throw "${src}: SHA-256 $got, expected $want" }
    Move-Item -Force "$out.tmp" $out
}

# --- Model DLLs (signed by NVIDIA) ---------------------------------------------------------------------------------------
$bin = Join-Path $dlss "bin"
New-Item -ItemType Directory -Force $bin | Out-Null
foreach ($name in "nvngx_dlss.dll", "nvngx_dlssd.dll") {
    $out = Join-Path $bin $name
    if (Test-Path $out) { Write-Host "${name}: already here"; continue }
    $url = "$base/lib/Windows_x86_64/rel/$name"
    Write-Host "Downloading $url"
    Invoke-WebRequest -Uri $url -OutFile "$out.tmp" -UseBasicParsing
    $sig = Get-AuthenticodeSignature "$out.tmp"
    if ($sig.Status -ne "Valid" -or $sig.SignerCertificate.Subject -notmatch "NVIDIA Corporation") {
        Remove-Item "$out.tmp"
        throw "${name}: signature not NVIDIA's ($($sig.Status))"
    }
    Move-Item "$out.tmp" $out
}
Write-Host "DLSS SDK in $dlss (rebuild: CMake picks it up and copies the DLLs next to the executables)"
