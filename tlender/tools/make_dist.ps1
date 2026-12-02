# Packages a build of Tlender: adds 0.01 to tlender/VERSION (the last packaged build), builds Release in build-release
# with that version and writes dist/Tlender-<version>-win64/ + .zip at the repository root (exe, OIDN DLLs, the Visual
# C++ runtime, LEIA-ME.txt; the tlender.pdb of the crash reports' stacks goes to dist/simbolos/<version>/, not in the
# package). Nothing in the package names a folder of this machine. Commit the new VERSION afterwards.
#   powershell -ExecutionPolicy Bypass -File tlender/tools/make_dist.ps1 [-NoBump] [-Beta] [-SignKey <key>] [-Publish]
# -Beta: the next version with "_b" (0.16 -> 0.17_b), built in build-beta with TLENDER_VERSION_LABEL; VERSION stays the
# last release, so the release after it is the same number without "_b". Betas go out as GitHub pre-releases: only
# the apps with "Use Tlender Beta Version" ticked get them (updater.h), and releases/latest never shows them.
# -Publish (needs -SignKey): creates the GitHub release v<version> in tlender-releases with the zip, .sig and .sha256;
# the text is data/release_notes/<version>/pt.md (a beta: its version's notes, or a short text). Only with the
# user's ok.
param([switch]$NoBump, # -NoBump: package the current VERSION again (a failed run)
      [switch]$Beta,
      [string]$SignKey, # -SignKey <private key file>: signs the zip (tlender_updater --sign: <zip>.sig, <zip>.sha256)
      [switch]$Publish,
      [string]$ReleasesRepo = "NathanLourencoPeixoto/tlender-releases")
if ($Publish -and -not $SignKey) { throw "-Publish precisa de -SignKey (o atualizador só instala pacotes assinados)" }

$ErrorActionPreference = "Stop"
$tl = Split-Path -Parent $PSScriptRoot           # tlender/
$root = Split-Path -Parent $tl                    # the repository
$inv = [Globalization.CultureInfo]::InvariantCulture

# 1. The version: last build + 0.01, two decimals (0.01, 0.02 ... 0.99, 1.00)
$verFile = Join-Path $tl "VERSION"
$last = [decimal]::Parse((Get-Content $verFile -TotalCount 1).Trim(), $inv)
$ver = if ($NoBump -and -not $Beta) { $last } else { $last + 0.01 }
$verText = $ver.ToString("0.00", $inv)
if ($Beta) { $verText += "_b" }
else { [IO.File]::WriteAllText($verFile, "$verText`n", (New-Object Text.UTF8Encoding $false)) }
Write-Host "Tlender $verText"

# 2. Release build (VERSION is a configure dependency: CMake runs again by itself). A beta builds in its own folder, so
# build-release keeps the plain version and is not rebuilt whole when the label changes.
$cmake = "C:\Program Files\Microsoft Visual Studio\2022\Professional\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$build = Join-Path $tl $(if ($Beta) { "build-beta" } else { "build-release" })
$label = if ($Beta) { $verText } else { "" }
# TL_DIST_CLEAN_PATHS: no path of this machine in the binaries (CMakeLists.txt); the linker's temporary files go to a
# folder of the build (else their C:\Users\...\Temp path lands in the .pdb)
& $cmake -S $tl -B $build -G "Visual Studio 17 2022" -A x64 "-DTLENDER_VERSION_LABEL=$label" "-DTL_DIST_CLEAN_PATHS=ON"
if ($LASTEXITCODE -ne 0) { throw "cmake configure falhou" }
$env:CL = "/MP"
$linkTmp = Join-Path $build "tmp"
New-Item -ItemType Directory -Force $linkTmp | Out-Null
$oldTmp = $env:TMP; $oldTemp = $env:TEMP
$env:TMP = $linkTmp; $env:TEMP = $linkTmp
try {
    & $cmake --build $build --config Release --target tlender tlender_updater tlender_mcp -- /m /v:m
} finally {
    $env:TMP = $oldTmp; $env:TEMP = $oldTemp
}
if ($LASTEXITCODE -ne 0) {
    if ($Beta) { throw "a build falhou" }
    throw "a build falhou (o VERSION já foi para ${verText}: rode de novo com -NoBump)"
}
$rel = Join-Path $build "Release"

# 3. The package folder
$name = "Tlender-$verText-win64"
$dist = Join-Path $root "dist"
$dir = Join-Path $dist $name
if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
New-Item -ItemType Directory -Force $dir | Out-Null
Copy-Item (Join-Path $rel "tlender.exe") $dir
# The full tlender.pdb (function, file and line; it holds this machine's paths) stays out of the package and out of
# git, in dist/simbolos/<version>/ with its exe: the crash reports' "[tlender.exe+0x...]" frames are named with it here.
# (a worktree keeps them in the main checkout's dist/, so every version's symbols are in one place)
$mainRoot = $root
$common = (& git -C $root rev-parse --path-format=absolute --git-common-dir 2>$null)
if ($LASTEXITCODE -eq 0 -and $common) { $mainRoot = Split-Path -Parent ([IO.Path]::GetFullPath($common.Trim())) }
$sym = Join-Path (Join-Path (Join-Path $mainRoot "dist") "simbolos") $verText
if (Test-Path $sym) { Remove-Item -Recurse -Force $sym }
New-Item -ItemType Directory -Force $sym | Out-Null
Copy-Item (Join-Path $rel "tlender.pdb"), (Join-Path $rel "tlender.exe") $sym
Copy-Item (Join-Path $rel "tlender_updater.exe") $dir # installs the updates after the program closes (updater.h)
Copy-Item (Join-Path $rel "tlender_mcp.exe") $dir # the stdio bridge of the AI clients to the MCP server (mcp.h, Preferences > AI)
Copy-Item -Recurse (Join-Path $rel "data") (Join-Path $dir "data") # the release notes (data/release_notes)
# RG1: the RGB MoCap code (MIT). Its ~2600 files go in one mocap_engine/engine.zip (the updater uploads each new file
# as a release asset, at most 1000 per release); _tlender/ stays loose (tlender_home.py reads the zip when it mounts).
$me = Join-Path $dir "mocap_engine"
Copy-Item -Recurse (Join-Path $rel "mocap_engine") $me
Add-Type -AssemblyName System.IO.Compression.FileSystem
$engineZip = Join-Path $me "engine.zip"
$za = [IO.Compression.ZipFile]::Open($engineZip, "Create")
Get-ChildItem $me -Recurse -File | Where-Object { $_.FullName -notlike "$me\_tlender\*" -and $_.FullName -ne $engineZip -and
        $_.FullName -notlike "*\__pycache__\*" } | ForEach-Object {
    $entry = $_.FullName.Substring($me.Length + 1).Replace("\", "/")
    [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($za, $_.FullName, $entry, [IO.Compression.CompressionLevel]::Optimal)
}
$za.Dispose()
Get-ChildItem $me | Where-Object { $_.Name -ne "_tlender" -and $_.Name -ne "engine.zip" } | Remove-Item -Recurse -Force
Get-ChildItem $rel -Filter "*.dll" | Copy-Item -Destination $dir # OpenImageDenoise*, tbb12, nvngx_dlss*.dll (DLSS)
# DLSS (built with the official SDK in external/dlss): its license goes with its DLLs
$ngxLicense = Join-Path $PSScriptRoot "..\external\dlss\LICENSE.txt"
if ((Test-Path (Join-Path $dir "nvngx_dlss.dll")) -and (Test-Path $ngxLicense)) {
    Copy-Item $ngxLicense (Join-Path $dir "NVIDIA-DLSS-LICENSE.txt")
}
# The ONNX Runtime with DirectML (nn/: the rotoscoping and the mocap) and SAM 2 (sam2/: the models), from
# tools/fetch_sam2.ps1, with their licenses, when built with them. The mocap models are never in the package.
$nnDir = Join-Path $rel "nn"
if (Test-Path (Join-Path $nnDir "onnxruntime.dll")) {
    Copy-Item -Recurse $nnDir (Join-Path $dir "nn")
    Get-ChildItem (Join-Path $PSScriptRoot "..\external\sam2") -Filter "*.txt" | Where-Object { $_.Name -match "ONNXRuntime|DirectML" } |
        Copy-Item -Destination (Join-Path $dir "nn")
}
$samDir = Join-Path $rel "sam2"
if (Test-Path (Join-Path $samDir "sam2_encoder.onnx")) {
    New-Item -ItemType Directory -Force (Join-Path $dir "sam2") | Out-Null
    Get-ChildItem $samDir | Where-Object { $_.Extension -ne ".dll" } | Copy-Item -Destination (Join-Path $dir "sam2")
    Copy-Item (Join-Path $PSScriptRoot "..\external\sam2\LICENSE-SAM2.txt") (Join-Path $dir "sam2")
}
# the licenses of the libraries built into the program or shipped next to it (MIT, zlib, BSD, Apache 2.0 ask for their
# text to go with the copies)
$lic = Join-Path $dir "licenses"
New-Item -ItemType Directory -Force $lic | Out-Null
$ext = Join-Path $PSScriptRoot "..\external"
$licFiles = [ordered]@{
    "imgui-LICENSE.txt"  = "$ext\cimgui\imgui\LICENSE.txt"
    "cimgui-LICENSE.txt" = "$ext\cimgui\LICENSE"
    "glfw-LICENSE.txt"   = "$ext\glfw\LICENSE.md"
    "zstd-LICENSE.txt"   = "$PSScriptRoot\..\licenses\zstd-LICENSE.txt"
}
if (Get-ChildItem $dir -Filter "OpenImageDenoise*.dll") {
    $licFiles["OpenImageDenoise-LICENSE.txt"] = "$ext\oidn\doc\LICENSE.txt"
    $licFiles["OpenImageDenoise-third-party-programs.txt"] = "$ext\oidn\doc\third-party-programs.txt"
    $licFiles["oneTBB-third-party-programs.txt"] = "$ext\oidn\doc\third-party-programs-oneTBB.txt"
}
foreach ($k in $licFiles.Keys) {
    if (-not (Test-Path $licFiles[$k])) { throw "licenca nao encontrada: $($licFiles[$k])" }
    Copy-Item $licFiles[$k] (Join-Path $lic $k)
}
$crt = Get-ChildItem "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Redist\MSVC\*\x64\Microsoft.VC143.CRT" -Directory |
    Sort-Object FullName | Select-Object -Last 1
foreach ($d in "vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll") { Copy-Item (Join-Path $crt.FullName $d) $dir }

# No path of this machine in the package: the folders of the repository and of the user, in ASCII and UTF-16, both
# slashes. No .pdb goes: even /PDBSTRIPPED's public one lists every .obj and .lib with its full path.
$needles = @($root, $mainRoot, $env:USERPROFILE, $env:TEMP) | Where-Object { $_ } | ForEach-Object {
    $p = [IO.Path]::GetFullPath($_).TrimEnd('\'); $p; $p.Replace('\', '/')
} | Select-Object -Unique
function Find-MachinePath([string]$file) {
    $bytes = [IO.File]::ReadAllBytes($file)
    $texts = @([Text.Encoding]::GetEncoding(28591).GetString($bytes), [Text.Encoding]::Unicode.GetString($bytes))
    if ($bytes.Length -gt 1) { $texts += [Text.Encoding]::Unicode.GetString($bytes, 1, $bytes.Length - 1) }
    foreach ($t in $texts) {
        foreach ($n in $needles) {
            if ($t.IndexOf($n, [StringComparison]::OrdinalIgnoreCase) -ge 0) { return $n }
        }
    }
    return $null
}
foreach ($f in Get-ChildItem $dir -File | Where-Object { $_.Name -like "tlender*" }) {
    $hit = Find-MachinePath $f.FullName
    if ($hit) { throw "$($f.Name) tem caminho da máquina ($hit)" }
}

# LEIA-ME: UTF-8 with BOM and CRLF; the first line says the version and the commit
$commit = (& git -C $root rev-parse --short HEAD).Trim()
$date = Get-Date -Format "yyyy-MM-dd"
$body = [IO.File]::ReadAllText((Join-Path $PSScriptRoot "dist_leiame.txt")) -replace "`r", ""
$text = "Tlender $verText (Windows x64), build de main $commit ($date)`n`n$body"
[IO.File]::WriteAllText((Join-Path $dir "LEIA-ME.txt"), ($text -replace "`n", "`r`n"), (New-Object Text.UTF8Encoding $true))

# 4. The zip
$zip = Join-Path $dist "$name.zip"
Compress-Archive -Path $dir -DestinationPath $zip -Force
$mb = [math]::Round((Get-Item $zip).Length / 1MB, 1)
Write-Host "Pacote: $zip ($mb MB)"

# 5. The signature of the package (the updater installs only signed packages: updater.h). Upload the zip and the .sig
# to the GitHub release; keep the private key out of the repository.
if ($SignKey) {
    & (Join-Path $rel "tlender_updater.exe") --sign $SignKey $zip
    if ($LASTEXITCODE -ne 0) { throw "a assinatura falhou" }
    Write-Host "Assinado: $zip.sig, $zip.sha256"
}

# 6. The GitHub release (-Publish): a release is the latest one; a beta is a pre-release (the beta channel only).
# With it the file list for the delta update (updater.h, update_download_and_stage_ex): <name>.files.txt, signed, one
# line per file ("<sha256>`t<size>`t<compressed size>`t<url>`t<path>"); each file goes compressed (raw deflate) as the
# asset f-<sha256>.z, uploaded only when no release has it yet (the unchanged files point to the older asset).
if ($Publish) {
    $known = @{} # asset name -> url and size, from every release
    $page = 1
    while ($true) {
        $json = & gh api "repos/$ReleasesRepo/releases?per_page=100&page=$page"
        if ($LASTEXITCODE -ne 0) { throw "gh api releases falhou" }
        $rels = $json | ConvertFrom-Json
        if (-not $rels -or $rels.Count -eq 0) { break }
        foreach ($r in $rels) {
            foreach ($a in $r.assets) {
                if ($a.name -like "f-*.z" -and -not $known.ContainsKey($a.name)) {
                    $known[$a.name] = @{ url = $a.browser_download_url; size = [int64]$a.size }
                }
            }
        }
        if ($rels.Count -lt 100) { break }
        $page++
    }
    $filesDir = Join-Path $dist "$name-files"
    if (Test-Path $filesDir) { Remove-Item -Recurse -Force $filesDir }
    New-Item -ItemType Directory -Force $filesDir | Out-Null
    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add("tlender-files 1")
    $upload = New-Object System.Collections.Generic.List[string]
    $newBytes = 0
    foreach ($f in Get-ChildItem $dir -Recurse -File) {
        $relPath = $f.FullName.Substring($dir.Length + 1).Replace('\', '/')
        $sha = (Get-FileHash $f.FullName -Algorithm SHA256).Hash.ToLower()
        $an = "f-$sha.z"
        if ($known.ContainsKey($an)) {
            $url = $known[$an].url
            $zs = $known[$an].size
        } else {
            $zp = Join-Path $filesDir $an
            $src = [IO.File]::OpenRead($f.FullName)
            $dst = [IO.File]::Create($zp)
            $ds = New-Object IO.Compression.DeflateStream($dst, [IO.Compression.CompressionLevel]::Optimal)
            $src.CopyTo($ds)
            $ds.Close(); $src.Close(); $dst.Close()
            $zs = (Get-Item $zp).Length
            $url = "https://github.com/$ReleasesRepo/releases/download/v$verText/$an"
            $known[$an] = @{ url = $url; size = $zs }
            $upload.Add($zp)
            $newBytes += $zs
        }
        $lines.Add("$sha`t$($f.Length)`t$zs`t$url`t$relPath")
    }
    $list = Join-Path $dist "$name.files.txt"
    [IO.File]::WriteAllText($list, ($lines -join "`n") + "`n", (New-Object Text.UTF8Encoding $false))
    & (Join-Path $rel "tlender_updater.exe") --sign $SignKey $list
    if ($LASTEXITCODE -ne 0) { throw "a assinatura da lista falhou" }
    Write-Host ("Lista: {0} arquivos, {1} novos ({2:N1} MB comprimidos)" -f ($lines.Count - 1), $upload.Count, ($newBytes / 1MB))

    $base = $verText -replace "_b$", ""
    $notes = Join-Path $tl "data\release_notes\$base\pt.md"
    $tmpNotes = $null
    if (-not (Test-Path $notes) -or $Beta) {
        $tmpNotes = Join-Path $env:TEMP "tlender-notes-$verText.md"
        $head = "# Tlender $verText (Beta)`n`nVersão Beta: recursos novos, ainda em teste. Chega só a quem marcou " +
                "**Usar a versão Beta do Tlender** em Preferências > Interface.`n`n"
        $text = if (Test-Path $notes) { $head + [IO.File]::ReadAllText($notes) } else { $head }
        [IO.File]::WriteAllText($tmpNotes, $text, (New-Object Text.UTF8Encoding $false))
        $notes = $tmpNotes
    }
    $title = if ($Beta) { "Tlender $verText (Beta)" } else { "Tlender $verText" }
    $kind = if ($Beta) { "--prerelease" } else { "--latest" }
    $assets = @($zip, "$zip.sig", "$zip.sha256", $list, "$list.sig") + $upload.ToArray()
    & gh release create "v$verText" -R $ReleasesRepo --title $title --notes-file $notes $kind @assets
    if ($LASTEXITCODE -ne 0) { throw "gh release create falhou" }
    if ($tmpNotes) { Remove-Item $tmpNotes }
    Write-Host "Publicado: https://github.com/$ReleasesRepo/releases/tag/v$verText"
}
