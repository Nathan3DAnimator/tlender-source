# Imports every FBX written by `tlender_tests fbx-export <folder>` in each installed Blender (tools/fbx_verify.py) and
# prints one line per file and version. Blender 5.3 beta: pass its blender.exe with -Blender53.
#
#   powershell -File tools/fbx_verify_all.ps1 -Folder <folder> [-Blender53 <path>] [-Only anim,rig] [-Info]
param(
    [Parameter(Mandatory = $true)][string]$Folder,
    [string]$Blender53 = "$env:USERPROFILE\Downloads\Programas\blender-5.3.0-beta+v53.5d8151335b6b-windows.amd64-release\blender-5.3.0-beta+v53.5d8151335b6b-windows.amd64-release\blender.exe",
    [string]$Only = "",
    [switch]$Info
)
$ErrorActionPreference = "Continue"
$script = Join-Path $PSScriptRoot "fbx_verify.py"
$blenders = [ordered]@{
    "4.0" = "C:\Program Files\Blender Foundation\Blender 4.0\blender.exe"
    "4.2" = "C:\Program Files\Blender Foundation\Blender 4.2\blender.exe"
    "4.5" = "C:\Program Files\Blender Foundation\Blender 4.5\blender.exe"
    "5.0" = "C:\Program Files\Blender Foundation\Blender 5.0\blender.exe"
    "5.1" = "C:\Program Files\Blender Foundation\Blender 5.1\blender.exe"
    "5.3" = $Blender53
}
$filter = @()
if ($Only) { $filter = $Only.Split(",") }
$failed = 0
$total = 0
Get-ChildItem -Path $Folder -Filter "*.fbx" | Sort-Object Name | ForEach-Object {
    $tag = $_.BaseName
    if ($filter.Count -gt 0 -and -not ($filter -contains $tag)) { return }
    $json = Join-Path $Folder "$tag.json"
    foreach ($ver in $blenders.Keys) {
        $exe = $blenders[$ver]
        if (-not (Test-Path $exe)) { Write-Output ("{0,-14} {1}  Blender não encontrado" -f $_.Name, $ver); continue }
        $out = (& $exe -b --factory-startup --python $script -- $_.FullName $json 2>&1 | ForEach-Object { "$_" }) -join "`n"
        $total++
        $line = ($out -split "`n" | Where-Object { $_ -match "FBX_VERIFY" } | Select-Object -First 1)
        if (-not $line) {
            $failed++
            Write-Output ("{0,-14} {1}  SEM RESULTADO" -f $_.Name, $ver)
            Write-Output (($out -split "`n" | Select-Object -Last 12) -join "`n")
            continue
        }
        if ($line -match "FAIL") { $failed++ }
        Write-Output ("{0,-14} {1}  {2}" -f $_.Name, $ver, $line.Trim())
        if ($Info -or ($line -match "FAIL")) {
            $out -split "`n" | Where-Object { $_ -match "^\s+- " } | Select-Object -First 25 | ForEach-Object { Write-Output $_.TrimEnd() }
        }
    }
}
Write-Output "Verificações: $total, com falhas: $failed"
