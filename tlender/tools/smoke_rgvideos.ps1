# TLENDER_SMOKE=rgvideos: several videos on the Mocap tab (the list, one video as another angle of the other, fused; then
# as two people side by side; then a manual delay). The window has to be in front for the pictures.
#   powershell -ExecutionPolicy Bypass -File tlender/tools/smoke_rgvideos.ps1 -VideoA <video> -VideoB <video> [-EngineHome <engine folder>] [-Shots <folder>]
param([Parameter(Mandatory = $true)][string]$VideoA,
      [Parameter(Mandatory = $true)][string]$VideoB,
      [string]$EngineHome = "",
      [string]$Shots = "",
      [string]$Source = "",
      [string]$Exe = "",
      [switch]$Rosto)  # B is "Só rosto": the face from B, the body from A
$tl = Split-Path -Parent $PSScriptRoot
if (-not $Source) { $Source = & (Join-Path $PSScriptRoot "find_rgbmocap.ps1") } # the RGB MoCap installation
if (-not $Exe) { $Exe = Join-Path $tl "build-dev\Release\tlender.exe" }
$env:TLENDER_SMOKE = "rgvideos"
$env:TLENDER_MOCAP_VIDEOS = "$VideoA;$VideoB"
$env:TLENDER_MOCAP_SOURCE = $Source
if ($EngineHome) { $env:TLENDER_MOCAP_HOME = $EngineHome }
$env:TLENDER_SMOKE_HOLD_S = "2"
if ($Rosto) { $env:TLENDER_RGV_ROSTO = "1" } else { Remove-Item Env:TLENDER_RGV_ROSTO -ErrorAction SilentlyContinue }
if ($Shots) { New-Item -ItemType Directory -Force $Shots | Out-Null; $env:TLENDER_SMOKE_SHOT_DIR = $Shots }
$log = Join-Path $env:TEMP "tlender_smoke_rgvideos.log"
$env:TLENDER_SMOKE_LOG = $log
$p = Start-Process -FilePath $Exe -PassThru -Wait
Get-Content $log -Encoding UTF8
"tlender saiu com $($p.ExitCode)"
