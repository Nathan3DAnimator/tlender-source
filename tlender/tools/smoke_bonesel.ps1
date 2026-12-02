# TLENDER_SMOKE=bonesel: a user's scene in the running program, photographed when the log says "foto: <name>" (only
# Tlender's own window, by PrintWindow: it works under other windows and never takes the screen; no input is sent): the
# selected bones in Pose Mode, then frames of the timeline (wires with physics, fur). Nothing is saved; the photos go
# to -Out.
#   powershell -ExecutionPolicy Bypass -File tlender/tools/smoke_bonesel.ps1 -File <cena.tlend> [-Bones "A,B"] [-Out <pasta>]
param([string]$File, [string]$Bones = "", [string]$Out = $env:TEMP, [string]$Exe = "")
$tl = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $tl "build-dev\Release\tlender.exe" }
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class TlWin {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
}
"@
$env:TLENDER_SMOKE = "bonesel"
$env:TLENDER_SMOKE_FILE = $File
$env:TLENDER_SMOKE_BONES = $Bones
$log = Join-Path $env:TEMP "tlender_smoke_bonesel.log"
if (Test-Path $log) { Remove-Item $log }
$env:TLENDER_SMOKE_LOG = $log
function Read-SmokeLog([string]$path) { # the program keeps it open: read with sharing
    try {
        $fs = New-Object IO.FileStream($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
        $sr = New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)
        $t = $sr.ReadToEnd(); $sr.Close()
        return $t -split "`r?`n"
    } catch { return @() }
}
$p = Start-Process -FilePath $Exe -PassThru
$done = @{}
while (-not $p.HasExited) {
    Start-Sleep -Milliseconds 300
    if (-not (Test-Path $log)) { continue }
    foreach ($line in (Read-SmokeLog $log)) {
        if ($line -notmatch "foto: (\S+)") { continue }
        $name = $Matches[1]
        if ($done.ContainsKey($name)) { continue }
        $done[$name] = $true
        Start-Sleep -Milliseconds 700
        $p.Refresh()
        $h = $p.MainWindowHandle
        if ($h -eq [IntPtr]::Zero) { "foto $name pulada: sem janela"; continue }
        $r = New-Object TlWin+RECT
        [void][TlWin]::GetWindowRect($h, [ref]$r)
        $w = $r.R - $r.L; $hh = $r.B - $r.T
        $bmp = New-Object System.Drawing.Bitmap $w, $hh
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $hdc = $g.GetHdc()
        [void][TlWin]::PrintWindow($h, $hdc, 2) # PW_RENDERFULLCONTENT: the window's own content (Vulkan too)
        $g.ReleaseHdc($hdc)
        $png = Join-Path $Out "bonesel_$name.png"
        $bmp.Save($png, [System.Drawing.Imaging.ImageFormat]::Png)
        $g.Dispose(); $bmp.Dispose()
        "foto: $png"
    }
}
Read-SmokeLog $log | Where-Object { $_ -notmatch "^foto:" }
"tlender saiu com $($p.ExitCode)"
