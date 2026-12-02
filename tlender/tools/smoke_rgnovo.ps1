# TLENDER_SMOKE=rgnovo: File > New brings back the interface saved in the preferences (a tab added is not kept) and
# starts the Mocap tab empty; a video removed by the list's button leaves the tab; the list goes with the saved .tlend.
#   powershell -ExecutionPolicy Bypass -File tlender/tools/smoke_rgnovo.ps1 -Video <video> [-EngineHome <engine folder>]
param([Parameter(Mandatory = $true)][string]$Video,
      [string]$EngineHome = "",
      [string]$Source = "",
      [string]$Exe = "")
$tl = Split-Path -Parent $PSScriptRoot
if (-not $Source) { $Source = & (Join-Path $PSScriptRoot "find_rgbmocap.ps1") } # the RGB MoCap installation
if (-not $Exe) { $Exe = Join-Path $tl "build-dev\Release\tlender.exe" }
$env:TLENDER_SMOKE = "rgnovo"
$env:TLENDER_MOCAP_VIDEOS = $Video
$env:TLENDER_MOCAP_SOURCE = $Source
if ($EngineHome) { $env:TLENDER_MOCAP_HOME = $EngineHome }
$log = Join-Path $env:TEMP "tlender_smoke_rgnovo.log"
$env:TLENDER_SMOKE_LOG = $log
$p = Start-Process -FilePath $Exe -PassThru -Wait
Get-Content $log -Encoding UTF8
"tlender saiu com $($p.ExitCode)"
