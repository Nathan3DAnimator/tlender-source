# TLENDER_SMOKE=rgmodular: the modular face of the Retarget window on a studio character whose shape keys are moved by a
# face panel's sliders (drivers), with a test APPDATA (nothing of the user's is written). The character is required (the
# studio's files are private: pass the path, it is read only).
#   powershell -ExecutionPolicy Bypass -File tlender/tools/smoke_rgmodular.ps1 -Char <character.blend> [-Source <RGB MoCap project>] [-Shots <folder>]
param([string]$Char = "", [string]$Source = "", [string]$Shots = "", [string]$Exe = "")
$tl = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $tl "build-dev\Release\tlender.exe" }
if (-not $Char) { "Falta -Char (o personagem de estudio com o painel do rosto)"; exit 1 }
$appdata = Join-Path $env:TEMP "tlender_smoke_rgmodular_appdata"
New-Item -ItemType Directory -Force $appdata | Out-Null
$env:APPDATA = $appdata
$env:TLENDER_SMOKE = "rgmodular"
$env:TLENDER_RG_CHAR = $Char
if ($Source) { $env:TLENDER_RG_SOURCE = $Source }
if ($Shots) { New-Item -ItemType Directory -Force $Shots | Out-Null; $env:TLENDER_SMOKE_SHOT_DIR = $Shots }
$log = Join-Path $env:TEMP "tlender_smoke_rgmodular.log"
$env:TLENDER_SMOKE_LOG = $log
$p = Start-Process -FilePath $Exe -PassThru -Wait
Get-Content $log -Encoding UTF8
"tlender saiu com $($p.ExitCode)"
