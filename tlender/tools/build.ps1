# The fast build for day-to-day work and the subchats: Ninja + a shared compiler cache (sccache), in build-dev.
#   powershell -ExecutionPolicy Bypass -File tlender/tools/build.ps1 [-Targets tlender,tlender_tests] [-Jobs N] [-Clean]
# Output: tlender/build-dev/Release/tlender.exe and tlender_tests.exe (run the tests from that folder).
# - Ninja (it comes with Visual Studio) splits the work better than MSBuild and checks what changed faster.
# - sccache keeps every compiled file in %LOCALAPPDATA%\Mozilla\sccache, reused within the same checkout (a -Clean, a
#   branch switch). Not across checkouts: with SCCACHE_BASEDIRS a cached object kept the other checkout's paths (the
#   TLENDER_SOURCE_DIR baked in, and the /showIncludes lines Ninja keeps as dependencies), so a changed header in this
#   checkout rebuilt nothing. The heavy shaders are shared across checkouts by tools/spirv_cached.cmake (by content).
# - It uses the cores that are free now, so builds running side by side do not fight (-Jobs overrides).
# The release package (make_dist.ps1) keeps its own MSBuild folders (build-release, build-beta).
param([string[]]$Targets = @("tlender", "tlender_tests"),
      [int]$Jobs = 0,
      [switch]$Clean,
      [switch]$NoCache,
      [string]$Dir = "build-dev")
$ErrorActionPreference = "Continue" # native tools write warnings on stderr; each step checks $LASTEXITCODE
$tl = Split-Path -Parent $PSScriptRoot
$build = Join-Path $tl $Dir

# --- Visual Studio: the compiler's environment (Ninja calls cl.exe directly, so it needs INCLUDE, LIB and PATH) ---
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
$vs = (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath).Trim()
if (-not $vs) { throw "Visual Studio com C++ não encontrado" }
if (-not $env:VSCMD_VER -or $env:VSCMD_ARG_TGT_ARCH -ne "x64") {
    $vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
    cmd /c "`"$vcvars`" >nul 2>&1 && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], "Process") }
    }
}
$cmakeDir = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake"
$cmake = Join-Path $cmakeDir "CMake\bin\cmake.exe"
$ninja = Join-Path $cmakeDir "Ninja\ninja.exe"

# --- sccache ---------------------------------------------------------------------------------------------------------
$sccache = if ($env:TLENDER_SCCACHE) { $env:TLENDER_SCCACHE } else { Join-Path $env:USERPROFILE "tools\sccache\sccache.exe" }
if (-not (Test-Path $sccache)) { $cmd = Get-Command sccache -ErrorAction SilentlyContinue; if ($cmd) { $sccache = $cmd.Source } }
$useCache = -not $NoCache -and (Test-Path $sccache)
if ($useCache) {
    if (-not $env:SCCACHE_CACHE_SIZE) { $env:SCCACHE_CACHE_SIZE = "30G" }
    # the old cross-checkout setup: its server ran with SCCACHE_BASEDIRS; start a plain one (only when no build uses it)
    Remove-Item Env:SCCACHE_BASEDIRS -ErrorAction SilentlyContinue
    $stamp = Join-Path $env:LOCALAPPDATA "Mozilla\sccache-basedirs.txt"
    if ((Test-Path $stamp) -and @(Get-Process ninja -ErrorAction SilentlyContinue).Count -eq 0) {
        cmd /c "`"$sccache`" --stop-server >nul 2>&1"
        Remove-Item $stamp -Force
    }
    cmd /c "`"$sccache`" --start-server >nul 2>&1" # (its messages on stderr would stop a 5.1 script)
}

# --- Configure once (or again with -Clean) -------------------------------------------------------------------------
if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }
if (-not (Test-Path (Join-Path $build "CMakeCache.txt"))) {
    $cfg = @("-S", $tl, "-B", $build, "-G", "Ninja Multi-Config", "-DCMAKE_MAKE_PROGRAM=$ninja",
             "-DCMAKE_CONFIGURATION_TYPES=Release")
    if ($useCache) { $cfg += @("-DCMAKE_C_COMPILER_LAUNCHER=$sccache", "-DCMAKE_CXX_COMPILER_LAUNCHER=$sccache") }
    # Under the UTF-8 code page like the build below: CMake writes the Ninja files in the console's code page, and in
    # the ANSI one the prefix of /showIncludes (with its U+FFFD, CMakeLists.txt) became '?': Ninja then saw no header
    # (#deps 0) and a changed .h rebuilt nothing (seen in a worktree configured from a console-less shell).
    $quoted = ($cfg | ForEach-Object { "`"$_`"" }) -join ' '
    cmd /c "chcp 65001 >nul & `"$cmake`" $quoted"
    if ($LASTEXITCODE -ne 0) { throw "cmake configure falhou" }
}

# --- Build: the free cores (other builds running take theirs; idle MSBuild nodes do not count) -------------------
if ($Jobs -le 0) {
    $cores = [Environment]::ProcessorCount
    $busy = 0.0
    try { $busy = (Get-CimInstance Win32_Processor | Measure-Object -Property LoadPercentage -Average).Average / 100.0 } catch {}
    $Jobs = [Math]::Max(4, [int][Math]::Round($cores * (1.0 - $busy)) + 2)
}
$t = [Diagnostics.Stopwatch]::StartNew()
# in a UTF-8 console: Ninja finds each file's headers by the "Observação: incluindo arquivo:" lines of cl's
# /showIncludes, and CMake wrote that prefix in UTF-8; in the default code page (850) cl writes it in other bytes, Ninja
# misses every line and a changed .h would not rebuild the files that include it (this Visual Studio has only the
# Portuguese compiler messages, so VSLANG=1033 does not help)
cmd /c "chcp 65001 >nul & `"$cmake`" --build `"$build`" --config Release --target $($Targets -join ' ') -j $Jobs"
$ok = $LASTEXITCODE -eq 0
$t.Stop()
Write-Host ("Build {0} em {1:N0} s ({2} jobs)" -f $(if ($ok) { "pronta" } else { "FALHOU" }), $t.Elapsed.TotalSeconds, $Jobs)
if ($useCache) { cmd /c "`"$sccache`" --show-stats 2>nul" | Select-String "Cache hits rate|Compile requests executed" | ForEach-Object { Write-Host "  $_" } }
if (-not $ok) { exit 1 }
