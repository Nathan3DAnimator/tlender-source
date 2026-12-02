# Opens every glTF written by `tlender_tests gltf-export <folder>` in each installed Blender (tools/gltf_verify.py)
# and prints one line per file and version. Blender 5.3 beta: pass its blender.exe with -Blender53.
#
#   powershell -File tools/gltf_verify_all.ps1 -Folder <folder> [-Blender53 <path>] [-Only anim,rig]
param(
    [Parameter(Mandatory = $true)][string]$Folder,
    [string]$Blender53 = "$env:USERPROFILE\Downloads\Programas\blender-5.3.0-beta+v53.5d8151335b6b-windows.amd64-release\blender-5.3.0-beta+v53.5d8151335b6b-windows.amd64-release\blender.exe",
    [string]$Only = ""
)
$ErrorActionPreference = "Continue"
$script = Join-Path $PSScriptRoot "gltf_verify.py"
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
$files = Get-ChildItem -Path $Folder | Where-Object { $_.Extension -eq ".glb" -or $_.Extension -eq ".gltf" } | Sort-Object Name
foreach ($ver in $blenders.Keys) {
    $exe = $blenders[$ver]
    if (-not (Test-Path $exe)) { Write-Output ("Blender {0} não encontrado" -f $ver); continue }
    foreach ($f in $files) {
        if ($filter.Count -gt 0 -and -not ($filter -contains $f.BaseName)) { continue }
        $json = Join-Path $Folder ($f.BaseName + ".json")
        $out = (& $exe -b --factory-startup --python $script -- $f.FullName $json 2>&1 | ForEach-Object { "$_" }) -join "`n"
        $total++
        $lines = $out -split "`n"
        $i = [array]::FindIndex($lines, [Predicate[string]] { param($l) $l -match "GLTF_VERIFY" })
        if ($i -lt 0) {
            $failed++
            Write-Output ("{0} {1,-18} SEM RESULTADO" -f $ver, $f.Name)
            Write-Output (($lines | Select-Object -Last 12) -join "`n")
            continue
        }
        $line = $lines[$i] -replace "^GLTF_VERIFY\s+\S+\s+", ""
        Write-Output ("{0} {1,-18} {2}" -f $ver, $f.Name, $line)
        if ($line -notmatch "^OK") {
            $failed++
            for ($k = $i + 1; $k -lt [Math]::Min($lines.Count, $i + 16); $k++) {
                if ($lines[$k] -match "^\s{2,}") { Write-Output $lines[$k] } else { break }
            }
        }
    }
}
Write-Output ("{0} verificações, {1} falha(s)" -f $total, $failed)
