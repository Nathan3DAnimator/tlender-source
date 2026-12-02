# TLENDER_SMOKE=rgrig: "Configurar rig" in the Retarget window (per limb FK / IK, saved in the profile), with a
# test APPDATA (the profile goes to its library, nothing of the user's is written).
#   powershell -ExecutionPolicy Bypass -File tlender/tools/smoke_rgrig.ps1 [-Shots <folder>]
param([string]$Shots = "", [string]$Exe = "")
$tl = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $tl "build-dev\Release\tlender.exe" }
$appdata = Join-Path $env:TEMP "tlender_smoke_rgrig_appdata"
New-Item -ItemType Directory -Force $appdata | Out-Null
$env:APPDATA = $appdata
$env:TLENDER_SMOKE = "rgrig"
if ($Shots) { New-Item -ItemType Directory -Force $Shots | Out-Null; $env:TLENDER_SMOKE_SHOT_DIR = $Shots }
$log = Join-Path $env:TEMP "tlender_smoke_rgrig.log"
$env:TLENDER_SMOKE_LOG = $log
$p = Start-Process -FilePath $Exe -WorkingDirectory $tl -PassThru -Wait # tests/data is found from tlender/
Get-Content $log -Encoding UTF8
"tlender saiu com $($p.ExitCode)"
