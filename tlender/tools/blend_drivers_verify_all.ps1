# The exported drivers scenes of `tlender_tests blend-drivers <folder>` in the Blender of each version
# (tools/blend_drivers_verify.py): tlender_drivers_<NNN>_to_<NNN>.blend against drivers_<NNN>.txt. One line per file.
#
#   powershell -File tools/blend_drivers_verify_all.ps1 -Folder <folder> [-Blender53 <path>] [-All]
#
# -All: every source version into every target (the 4.0 target cannot run cbrt, Python 3.11, of the 4.2+ sources).
param(
    [Parameter(Mandatory = $true)][string]$Folder,
    [string]$Blender53 = "$env:USERPROFILE\Downloads\Programas\blender-5.3.0-beta+v53.5d8151335b6b-windows.amd64-release\blender-5.3.0-beta+v53.5d8151335b6b-windows.amd64-release\blender.exe",
    [switch]$All
)
$ErrorActionPreference = "Continue"
$script = Join-Path $PSScriptRoot "blend_drivers_verify.py"
$data = Join-Path $PSScriptRoot "..\tests\data\blend_drivers"
$blenders = @{
    "400" = "C:\Program Files\Blender Foundation\Blender 4.0\blender.exe"
    "402" = "C:\Program Files\Blender Foundation\Blender 4.2\blender.exe"
    "405" = "C:\Program Files\Blender Foundation\Blender 4.5\blender.exe"
    "500" = "C:\Program Files\Blender Foundation\Blender 5.0\blender.exe"
    "501" = "C:\Program Files\Blender Foundation\Blender 5.1\blender.exe"
    "503" = $Blender53
}
$failed = 0
$total = 0
Get-ChildItem -Path $Folder -Filter "tlender_drivers_*_to_*.blend" | Sort-Object Name | ForEach-Object {
    if ($_.BaseName -notmatch "^tlender_drivers_(\d{3})_to_(\d{3})$") { return }
    $src = $Matches[1]
    $ver = $Matches[2]
    if (-not $All -and $src -ne $ver) { return }
    $ref = Join-Path $data "drivers_$src.txt"
    $exe = $blenders[$ver]
    if (-not (Test-Path $exe)) { Write-Output ("{0,-34} Blender {1} não encontrado" -f $_.Name, $ver); return }
    $out = (& $exe -b -y --factory-startup $_.FullName --python $script -- $ref 2>&1 | ForEach-Object { "$_" }) -join "`n"
    $total++
    $line = ($out -split "`n" | Where-Object { $_ -cmatch "^DRIVERS_VERIFY" } | Select-Object -First 1)
    if (-not $line) {
        $failed++
        Write-Output ("{0,-34} SEM RESULTADO (crash?)" -f $_.Name)
        Write-Output (($out -split "`n" | Select-Object -Last 15) -join "`n")
        return
    }
    if ($line -cmatch "FAIL") { $failed++ }
    Write-Output ("{0,-34} {1}" -f $_.Name, $line.Trim())
    if ($line -cmatch "FAIL") { $out -split "`n" | Where-Object { $_ -match "^\s+- " } | Select-Object -First 20 | ForEach-Object { Write-Output $_ } }
}
Write-Output "Arquivos: $total, com falhas: $failed"
