# TLENDER_SMOKE=rgprevia: the Mocap tab's video in real time (playing and dragging; before and after the 720p preview copy), in the running program, with pictures.
#   powershell -ExecutionPolicy Bypass -File tlender/tools/smoke_rgprevia.ps1 -Video <video (a 4K phone one shows it best)>
#     [-End <s>] [-EngineHome <engine folder>] [-Shots <folder>]
param([Parameter(Mandatory = $true)][string]$Video,
      [string]$End = "4",
      [string]$EngineHome = "",
      [string]$Shots = "",
      [string]$Source = "",
      [string]$Exe = "")
$tl = Split-Path -Parent $PSScriptRoot
if (-not $Source) { $Source = & (Join-Path $PSScriptRoot "find_rgbmocap.ps1") } # the RGB MoCap installation
if (-not $Exe) { $Exe = Join-Path $tl "build-dev\Release\tlender.exe" }
$env:TLENDER_SMOKE = "rgprevia"
$env:TLENDER_MOCAP_VIDEOS = $Video
$env:TLENDER_MOCAP_END = $End
$env:TLENDER_MOCAP_SOURCE = $Source
if ($EngineHome) { $env:TLENDER_MOCAP_HOME = $EngineHome }
$env:TLENDER_SMOKE_HOLD_S = "1.5"
if ($Shots) { New-Item -ItemType Directory -Force $Shots | Out-Null; $env:TLENDER_SMOKE_SHOT_DIR = $Shots }
$log = Join-Path $env:TEMP "tlender_smoke_rgprevia.log"
$env:TLENDER_SMOKE_LOG = $log
$p = Start-Process -FilePath $Exe -PassThru -Wait
Get-Content $log -Encoding UTF8
"tlender saiu com $($p.ExitCode)"
