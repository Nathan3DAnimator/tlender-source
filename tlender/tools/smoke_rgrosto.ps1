# TLENDER_SMOKE=rgrosto: the face in the Retarget window, clearing the maps (face and body) and the saved profiles, with a
# test APPDATA (the profile goes to its library, nothing of the user's is written).
#   powershell -ExecutionPolicy Bypass -File tlender/tools/smoke_rgrosto.ps1 [-Char <character.fbx>] [-Source <RGB MoCap project>] [-Shots <folder>] [-Fala <n>]
#   -Fala <n>: after the bake, n pictures of the baked face with the whole face in view (rgretarget_fala_NN.png)
param([string]$Char = "", [string]$Source = "", [string]$Shots = "", [string]$Exe = "", [int]$Fala = 0)
$tl = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $tl "build-dev\Release\tlender.exe" }
$appdata = Join-Path $env:TEMP "tlender_smoke_rgrosto_appdata"
New-Item -ItemType Directory -Force $appdata | Out-Null
$env:APPDATA = $appdata
$env:TLENDER_SMOKE = "rgrosto"
if ($Char) { $env:TLENDER_RG_CHAR = $Char }
if ($Source) { $env:TLENDER_RG_SOURCE = $Source }
if ($Fala -gt 0) { $env:TLENDER_RG_FALA = "$Fala" }
if ($Shots) { New-Item -ItemType Directory -Force $Shots | Out-Null; $env:TLENDER_SMOKE_SHOT_DIR = $Shots }
$log = Join-Path $env:TEMP "tlender_smoke_rgrosto.log"
$env:TLENDER_SMOKE_LOG = $log
$p = Start-Process -FilePath $Exe -PassThru -Wait
Get-Content $log -Encoding UTF8
"tlender saiu com $($p.ExitCode)"
