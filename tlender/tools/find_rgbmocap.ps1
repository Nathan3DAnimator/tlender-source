# The RGB MoCap installation for the smoke scripts (tools/smoke_rg*.ps1), as Preferences > AI finds it by itself
# (mocap_manager_find_source): TLENDER_MOCAP_SOURCE, else <drive>:\toyxyz_RGBMocap, <drive>:\Mocap\toyxyz_RGBMocap,
# <drive>:\RGBMocap, <drive>:\Mocap\RGBMocap of every fixed drive from C: (the first that is an installation, as
# mocap_engine_is_install: worker_boot.py, mocap\worker.py, runtime\python.exe). Prints the folder, or "" when none.
if ($env:TLENDER_MOCAP_SOURCE) { return $env:TLENDER_MOCAP_SOURCE }
foreach ($d in [IO.DriveInfo]::GetDrives() | Where-Object { $_.DriveType -eq "Fixed" } | Sort-Object Name) {
    foreach ($rel in "toyxyz_RGBMocap", "Mocap\toyxyz_RGBMocap", "RGBMocap", "Mocap\RGBMocap") {
        $dir = Join-Path $d.RootDirectory.FullName $rel
        $ok = $true
        foreach ($f in "worker_boot.py", "mocap\worker.py", "runtime\python.exe") { if (-not (Test-Path (Join-Path $dir $f))) { $ok = $false } }
        if ($ok) { return $dir }
    }
}
return ""
