# The .blend one to one check (tools/blend_resto.py): for each Blender version, the test file (or -File, any .blend,
# with the Blender of -Version) is imported and exported by Tlender (`tlender_tests blend-resto-rt`), both are dumped
# by that Blender and compared. Prints the differences and one line per file.
#
#   powershell -File tools/blend_resto_all.ps1 [-Tests <tlender_tests.exe>] [-Work <pasta>] [-Gen]
#   powershell -File tools/blend_resto_all.ps1 -File <arquivo.blend> -Version 501 [-Max 200]
param(
    [string]$Tests = "",
    [string]$Work = "",
    [string]$File = "",
    [string]$Version = "",
    [int]$Max = 60,
    [switch]$Gen,
    [string]$Blender53 = "$env:USERPROFILE\Downloads\Programas\blender-5.3.0-beta+v53.5d8151335b6b-windows.amd64-release\blender-5.3.0-beta+v53.5d8151335b6b-windows.amd64-release\blender.exe"
)
$ErrorActionPreference = "Continue"
$root = Split-Path $PSScriptRoot -Parent
if (-not $Tests) { $Tests = Join-Path $root "build-release\Release\tlender_tests.exe" }
if (-not $Work) { $Work = Join-Path $env:TEMP "tlender_blend_resto" }
New-Item -ItemType Directory -Force $Work | Out-Null
$py = Join-Path $PSScriptRoot "blend_resto.py"
$blenders = [ordered]@{
    "400" = "C:\Program Files\Blender Foundation\Blender 4.0\blender.exe"
    "402" = "C:\Program Files\Blender Foundation\Blender 4.2\blender.exe"
    "405" = "C:\Program Files\Blender Foundation\Blender 4.5\blender.exe"
    "500" = "C:\Program Files\Blender Foundation\Blender 5.0\blender.exe"
    "501" = "C:\Program Files\Blender Foundation\Blender 5.1\blender.exe"
    "503" = $Blender53
}
function Run-One([string]$exe, [string]$blend, [string]$tag) {
    $a = Join-Path $Work "$tag.a.json"
    $b = Join-Path $Work "$tag.b.json"
    $out = Join-Path $Work "$tag.tl.blend"
    & $exe -b --factory-startup $blend --python $py -- --dump $a 2>&1 | Out-Null
    $rt = (& $Tests blend-resto-rt $blend $out 2>&1 | ForEach-Object { "$_" }) -join "`n"
    if (-not (Test-Path $out)) { Write-Host ("{0,-10} exportação falhou: {1}" -f $tag, $rt); return 1 }
    & $exe -b --factory-startup $out --python $py -- --dump $b 2>&1 | Out-Null
    $cmp = (& python $py --compare $a $b --max $Max 2>&1 | ForEach-Object { "$_" })
    $last = $cmp | Where-Object { $_ -match "BLEND_RESTO_COMPARE" } | Select-Object -Last 1
    Write-Host ("{0,-10} {1}" -f $tag, $last)
    if ($last -match "FAIL") { $cmp | Where-Object { $_ -notmatch "BLEND_RESTO_COMPARE" } | ForEach-Object { Write-Host "    $_" }; return 1 }
    return 0
}
$failed = 0
if ($File) {
    $exe = $blenders[$Version]
    if (-not $exe) { Write-Output "Versão desconhecida: $Version"; exit 2 }
    $failed += Run-One $exe $File ([IO.Path]::GetFileNameWithoutExtension($File))
} else {
    foreach ($v in $blenders.Keys) {
        $exe = $blenders[$v]
        if (-not (Test-Path $exe)) { Write-Output "v$v       Blender não encontrado"; continue }
        $dir = Join-Path $root "tests\data\blend_resto\v$v"
        if ($Gen) {
            New-Item -ItemType Directory -Force $dir | Out-Null
            & $exe -b --factory-startup --python $py -- --gen (Join-Path $dir "resto.blend") 2>&1 | Out-Null
            & $exe -b --factory-startup (Join-Path $dir "resto.blend") --python $py -- --dump (Join-Path $dir "resto.json") 2>&1 | Out-Null
        }
        $failed += Run-One $exe (Join-Path $dir "resto.blend") "v$v"
    }
}
Write-Output "Arquivos com diferenças: $failed"
