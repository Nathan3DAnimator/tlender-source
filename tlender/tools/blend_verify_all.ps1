# Opens every .blend exported by `tlender_tests blend-export <folder>` in the Blender of its version
# (tools/blend_verify.py) and prints one line per file. Blender 5.3 beta: pass its blender.exe with -Blender53.
#
#   powershell -File tools/blend_verify_all.ps1 -Folder <folder> [-Blender53 <path>] [-Only anim,rig]
param(
    [Parameter(Mandatory = $true)][string]$Folder,
    [string]$Blender53 = "$env:USERPROFILE\Downloads\Programas\blender-5.3.0-beta+v53.5d8151335b6b-windows.amd64-release\blender-5.3.0-beta+v53.5d8151335b6b-windows.amd64-release\blender.exe",
    [string]$Only = "",
    [switch]$Info
)
$ErrorActionPreference = "Continue"
$script = Join-Path $PSScriptRoot "blend_verify.py"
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
Get-ChildItem -Path $Folder -Filter "*_???.blend" | Sort-Object Name | ForEach-Object {
    if ($_.BaseName -notmatch "^(.+)_(\d{3})$") { return }
    $tag = $Matches[1]
    $ver = $Matches[2]
    if ($filter.Count -gt 0 -and -not ($filter -contains $tag)) { return }
    $json = Join-Path $Folder "$tag.json"
    $exe = $blenders[$ver]
    if (-not (Test-Path $exe)) { Write-Output ("{0,-22} Blender {1} não encontrado" -f $_.Name, $ver); return }
    $resave = Join-Path $Folder ("resaved_" + $_.Name)
    $out = (& $exe -b --factory-startup --python $script -- $_.FullName $json $resave 2>&1 | ForEach-Object { "$_" }) -join "`n"
    $total++
    $line = ($out -split "`n" | Where-Object { $_ -match "BLEND_VERIFY" } | Select-Object -First 1)
    if (-not $line) {
        $failed++
        Write-Output ("{0,-22} SEM RESULTADO (crash?)" -f $_.Name)
        Write-Output (($out -split "`n" | Select-Object -Last 15) -join "`n")
        return
    }
    if ($line -match "FAIL") { $failed++ }
    Write-Output ("{0,-22} {1}" -f $_.Name, $line.Trim())
    if ($Info -or ($line -match "FAIL")) {
        $out -split "`n" | Where-Object { $_ -match "^\s+[-i] " } | Select-Object -First 25 | ForEach-Object { Write-Output $_.TrimEnd() }
    }
    Remove-Item -ErrorAction SilentlyContinue $resave
}
Write-Output "Arquivos: $total, com falhas: $failed"
