# TLENDER_SMOKE=rgfit (RG4): "Ajustar à imagem" and the camera preview of the Mocap tab on a project the engine made.
#   powershell -ExecutionPolicy Bypass -File tlender/tools/smoke_rgfit.ps1 -Project <model project> -Video <video> [-Shots <folder>]
param([Parameter(Mandatory = $true)][string]$Project,
      [Parameter(Mandatory = $true)][string]$Video,
      [string]$Shots = "",
      [string]$Source = "",
      [string]$Exe = "")
$tl = Split-Path -Parent $PSScriptRoot
if (-not $Source) { $Source = & (Join-Path $PSScriptRoot "find_rgbmocap.ps1") } # the RGB MoCap installation
if (-not $Exe) { $Exe = Join-Path $tl "build-dev\Release\tlender.exe" }
$env:TLENDER_SMOKE = "rgfit"
$env:TLENDER_MOCAP_FIT_PROJECT = $Project
$env:TLENDER_MOCAP_VIDEOS = $Video
$env:TLENDER_MOCAP_SOURCE = $Source
$env:TLENDER_SMOKE_HOLD_S = "1.5"
if ($Shots) { New-Item -ItemType Directory -Force $Shots | Out-Null; $env:TLENDER_SMOKE_SHOT_DIR = $Shots }
$log = Join-Path $env:TEMP "tlender_smoke_rgfit.log"
$env:TLENDER_SMOKE_LOG = $log
$p = Start-Process -FilePath $Exe -PassThru -Wait
Get-Content $log -Encoding UTF8
"tlender saiu com $($p.ExitCode)"
