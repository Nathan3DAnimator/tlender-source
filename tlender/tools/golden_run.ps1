# M6e: golden files Blender <-> Tlender. Runs `tlender_tests golden <out>` (each golden file opened in Tlender and saved
# as .blend in <out>, and the round trips through the interchange formats), then renders the original and Tlender's
# .blend in Blender 5.3 with Cycles (tools/golden_blend_render.py) and compares the two pictures.
#
#   powershell -ExecutionPolicy Bypass -File tools/golden_run.ps1 [-Blender <blender.exe>] [-Out <folder>]
#           [-Samples 64] [-Width 320] [-Limit 0.02]
#
# Prints one line per file "GOLDEN <name> mean=... max=... p99=... OK|ACIMA" and ends with the count over the limit
# (the mean absolute difference of the RGB, 0..1). Exit code 1 when any file is over it or a step fails.
param(
    [string]$Blender = "",
    [string]$Out = "$env:TEMP\tlender_golden",
    [int]$Samples = 64,
    [int]$Width = 320,
    [double]$Limit = 0.02
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot  # tlender/
if (-not $Blender) {
    $cand = Get-ChildItem "$env:USERPROFILE\Downloads\Programas" -Recurse -Depth 3 -Filter blender.exe -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -match "5\.3" } | Select-Object -First 1
    if ($cand) { $Blender = $cand.FullName }
}
if (-not $Blender -or -not (Test-Path $Blender)) {
    Write-Output "Blender 5.3 não encontrado (-Blender <blender.exe>): só a parte Tlender -> Tlender"
}
New-Item -ItemType Directory -Force $Out | Out-Null
$tests = Join-Path $root "build-release\Release\tlender_tests.exe"
Push-Location (Split-Path $tests)
& $tests golden $Out | Select-String "FALHOU|verificações"
$testsOk = $LASTEXITCODE -eq 0
Pop-Location
if (-not $Blender -or -not (Test-Path $Blender)) { if ($testsOk) { exit 0 } else { exit 1 } }

# the golden files and the name Tlender's copy has in <out> (test_f4_arquivos.c: GOLDEN)
$pairs = @(
    @("tests\data\blend\cube_default.blend", "cube_default"),
    @("tests\data\blend\primitives.blend", "primitives"),
    @("tests\data\blend\animation.blend", "animation"),
    @("tests\data\blend\v503\scene.blend", "v503_scene"),
    @("tests\data\blend\v503\rig.blend", "v503_rig"),
    @("tests\data\blend_materials\v503\materials.blend", "materials")
)
$script = Join-Path $PSScriptRoot "golden_blend_render.py"
$over = 0
foreach ($p in $pairs) {
    $orig = Join-Path $root $p[0]
    $copy = Join-Path $Out ($p[1] + ".blend")
    $a = Join-Path $Out ($p[1] + "_blender.png")
    $b = Join-Path $Out ($p[1] + "_tlender.png")
    & $Blender -b --factory-startup --python $script -- render $orig $a $Samples $Width *> $null
    & $Blender -b --factory-startup --python $script -- render $copy $b $Samples $Width *> $null
    $line = (& $Blender -b --factory-startup --python $script -- compare $a $b 2>&1 | Select-String "GOLDEN_DIFF").Line
    if (-not $line) { Write-Output "GOLDEN $($p[1]) sem resultado (render falhou)"; $over++; continue }
    $mean = [double]::Parse(([regex]::Match($line, "mean=([0-9.]+)")).Groups[1].Value, [Globalization.CultureInfo]::InvariantCulture)
    $ok = $mean -le $Limit
    if (-not $ok) { $over++ }
    Write-Output ("GOLDEN {0} {1} {2}" -f $p[1], $line.Replace("GOLDEN_DIFF ", ""), $(if ($ok) { "OK" } else { "ACIMA" }))
}
Write-Output "$over arquivo(s) acima do limite $Limit"
if ($over -or -not $testsOk) { exit 1 }
exit 0
