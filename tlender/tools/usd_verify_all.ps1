# Checks every USD file written by `tlender_tests usd-export <folder>` with each installed Blender (tools/usd_ref.py
# verify: pxr's Usd.Stage.Open, Flatten and value reads, then Blender's importer against what Tlender expected) and
# prints one line per file and Blender. Blender 5.3 beta: pass its blender.exe with -Blender53.
#
#   powershell -File tools/usd_verify_all.ps1 -Folder <folder> [-Versions 400,501] [-Only anim,rig]
param(
    [Parameter(Mandatory = $true)][string]$Folder,
    [string]$Blender53 = "$env:USERPROFILE\Downloads\Programas\blender-5.3.0-beta+v53.5d8151335b6b-windows.amd64-release\blender-5.3.0-beta+v53.5d8151335b6b-windows.amd64-release\blender.exe",
    [string]$Versions = "400,402,405,500,501,503",
    [string]$Only = ""
)
$ErrorActionPreference = "Continue"
$script = Join-Path $PSScriptRoot "usd_ref.py"
$blenders = @{
    "400" = "C:\Program Files\Blender Foundation\Blender 4.0\blender.exe"
    "402" = "C:\Program Files\Blender Foundation\Blender 4.2\blender.exe"
    "405" = "C:\Program Files\Blender Foundation\Blender 4.5\blender.exe"
    "500" = "C:\Program Files\Blender Foundation\Blender 5.0\blender.exe"
    "501" = "C:\Program Files\Blender Foundation\Blender 5.1\blender.exe"
    "503" = $Blender53
}
$filter = @()
if ($Only) { $filter = $Only.Split(",") }
$failed = 0
$total = 0
foreach ($ver in $Versions.Split(",")) {
    $exe = $blenders[$ver]
    if (-not $exe -or -not (Test-Path $exe)) { Write-Output "Blender $ver não encontrado"; continue }
    Get-ChildItem -Path $Folder -Include "*.usda", "*.usdc", "*.usdz" -File -Recurse | Sort-Object Name | ForEach-Object {
        if ($filter.Count -gt 0 -and -not ($filter -contains $_.BaseName)) { return }
        $json = $_.FullName + ".json"
        if (-not (Test-Path $json)) { return }
        $out = (& $exe -b --factory-startup --python $script -- verify $_.FullName $json 2>&1 | ForEach-Object { "$_" }) -join "`n"
        $total++
        $line = ($out -split "`n" | Where-Object { $_ -match "^(OK|FAIL) " } | Select-Object -First 1)
        if (-not $line) {
            $failed++
            Write-Output ("{0} {1,-14} SEM RESULTADO (crash?)" -f $ver, $_.Name)
            Write-Output (($out -split "`n" | Select-Object -Last 12) -join "`n")
            return
        }
        if ($line -match "^FAIL") {
            $failed++
            Write-Output ("{0} {1}" -f $ver, $line.Trim())
            $out -split "`n" | Where-Object { $_ -match "^    " } | Select-Object -First 12 | ForEach-Object { Write-Output $_.TrimEnd() }
        } else {
            Write-Output ("{0} {1}" -f $ver, $line.Trim())
        }
    }
}
Write-Output "Verificações: $total, com falhas: $failed"
