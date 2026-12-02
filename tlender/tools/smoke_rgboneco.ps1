# TLENDER_SMOKE=rgboneco: the Mocap tab's "Boneco 3D" on a result the engine made (and two people, and an FBX).
#   powershell -ExecutionPolicy Bypass -File tlender/tools/smoke_rgboneco.ps1 -Project <model project> [-People "<take>;<take>"]
#       [-Fbx <an FBX RGB MoCap exported from the project>] [-Shots <folder>] [-Home <engine folder of this run>]
param([Parameter(Mandatory = $true)][string]$Project,
      [string]$Kind = "corrected_initial",
      [string]$People = "",
      [string]$Fbx = "",
      [string]$Shots = "",
      [string]$Source = "",
      [string]$EngineHome = "",
      [string]$Exe = "")
$tl = Split-Path -Parent $PSScriptRoot
if (-not $Source) { $Source = & (Join-Path $PSScriptRoot "find_rgbmocap.ps1") } # the RGB MoCap installation
if (-not $Exe) { $Exe = Join-Path $tl "build-dev\Release\tlender.exe" }
$env:TLENDER_SMOKE = "rgboneco"
$env:TLENDER_MOCAP_BODY_PROJECT = $Project
$env:TLENDER_MOCAP_BODY_KIND = $Kind
$env:TLENDER_MOCAP_BODY_PEOPLE = $People
$env:TLENDER_MOCAP_BODY_FBX = $Fbx
$env:TLENDER_MOCAP_SOURCE = $Source
if ($EngineHome) { $env:TLENDER_MOCAP_HOME = $EngineHome }
$env:TLENDER_SMOKE_HOLD_S = "1.5"
if ($Shots) { New-Item -ItemType Directory -Force $Shots | Out-Null; $env:TLENDER_SMOKE_SHOT_DIR = $Shots }
$log = Join-Path $env:TEMP "tlender_smoke_rgboneco.log"
$env:TLENDER_SMOKE_LOG = $log
$p = Start-Process -FilePath $Exe -PassThru -Wait
Get-Content $log -Encoding UTF8
"tlender saiu com $($p.ExitCode)"
