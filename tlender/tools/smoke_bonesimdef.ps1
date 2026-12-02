# TLENDER_SMOKE=bonesimdef: the bone physics on the mesh while playing (a deform bone copying a simulated one), Pose
# Mode showing the animation, the bake into the timeline's action and Undo Bake. A new scene; nothing saved.
#   powershell -ExecutionPolicy Bypass -File tlender/tools/smoke_bonesimdef.ps1 [-Exe <tlender.exe>]
param([string]$Exe = "")
$tl = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $tl "build-dev\Release\tlender.exe" }
$env:TLENDER_SMOKE = "bonesimdef"
$log = Join-Path $env:TEMP "tlender_smoke_bonesimdef.log"
$env:TLENDER_SMOKE_LOG = $log
$p = Start-Process -FilePath $Exe -PassThru -Wait
Get-Content $log -Encoding UTF8
"tlender saiu com $($p.ExitCode)"
