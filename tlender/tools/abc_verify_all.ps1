# Opens every .abc written by `tlender_tests abc-export <folder>` in every installed Blender (tools/abc_verify.py)
# and prints one line per file and version. Blender 5.3 beta: pass its blender.exe with -Blender53.
#
#   powershell -File tools/abc_verify_all.ps1 -Folder <folder> [-Blender53 <path>] [-Only anim,autorig]
param(
    [Parameter(Mandatory = $true)][string]$Folder,
    [string]$Blender53 = "$env:USERPROFILE\Downloads\Programas\blender-5.3.0-beta+v53.5d8151335b6b-windows.amd64-release\blender-5.3.0-beta+v53.5d8151335b6b-windows.amd64-release\blender.exe",
    [string]$Only = ""
)
$ErrorActionPreference = "Continue"
$script = Join-Path $PSScriptRoot "abc_verify.py"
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
Get-ChildItem -Path $Folder -Filter "*.abc" | Sort-Object Name | ForEach-Object {
    $tag = $_.BaseName
    if ($filter.Count -gt 0 -and -not ($filter -contains $tag)) { return }
    $json = Join-Path $Folder "$tag.json"
    foreach ($ver in $blenders.Keys) {
        $exe = $blenders[$ver]
        if (-not (Test-Path $exe)) { continue }
        $out = (& $exe -b --factory-startup --python $script -- $_.FullName $json 2>&1 | ForEach-Object { "$_" }) -join "`n"
        $total++
        $lines = $out -split "`n"
        $i = [array]::IndexOf($lines, ($lines | Where-Object { $_ -match "ABC_VERIFY" } | Select-Object -First 1))
        if ($i -lt 0) {
            $failed++
            Write-Output ("{0,-14} Blender {1}: SEM RESULTADO (crash?)" -f $tag, $ver)
            continue
        }
        if ($lines[$i] -notmatch "ABC_VERIFY OK") { $failed++ }
        Write-Output ("{0,-14} Blender {1}: {2}" -f $tag, $ver, $lines[$i].Trim())
        if ($lines[$i] -notmatch "ABC_VERIFY OK") { $lines[($i + 1)..([math]::Min($i + 8, $lines.Count - 1))] | ForEach-Object { Write-Output "    $_" } }
    }
}
Write-Output ("{0} verificações, {1} falha(s)" -f $total, $failed)
