# Publishes packages ALREADY made in dist/ (make_dist.ps1 -SignKey, android/build_apk.ps1) without building or packing
# again: the published file is byte for byte the one that was checked. Same GitHub release as make_dist.ps1 -Publish
# (PC: zip, .sig, .sha256, the signed <name>.files.txt of the delta update and its new f-<sha256>.z) and as
# build_apk.ps1 -Publish (Mobile: apk, .sha256, .sig). A beta (the default) goes out as a pre-release.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tlender/tools/publish_existing.ps1 [-Target PC|Mobile|Both]
#       [-Release] [-SignKey <private key file>] [-DryRun]
# Before anything, for each package: its SHA-256 matches its .sha256, its .sig passes "tlender_updater --verify" with
# the endpoints.ini public key, its version is VERSION + 0.01 (+ "_b" unless -Release) and no release or tag with that
# version exists yet (gh api, read only). The PC file list is made from the zip's own entries (not the dist folder) and
# signed with -SignKey (only passed to tlender_updater --sign); it lands in dist/<name>.files.txt(.sig) and its new
# assets in dist/<name>-files/. -DryRun: all the checks and the local list, then prints the gh commands with every asset
# and its size; nothing is written on GitHub. ASCII only on purpose (Windows PowerShell reads a file without BOM as ANSI).
param([ValidateSet("PC", "Mobile", "Both")][string]$Target = "Both",
      [switch]$Release,  # the packages are a release (no "_b"): published as --latest / without --prerelease
      [string]$SignKey,  # private key file for the PC file list (never read here, only handed to tlender_updater)
      [switch]$DryRun,
      [string]$DistDir,  # default: <repository>/dist
      [string]$Updater,  # default: tlender_updater.exe of build-release or build-beta (this checkout, then the main one)
      [string]$ReleasesRepo = "NathanLourencoPeixoto/tlender-releases",              # the same as make_dist.ps1
      [string]$MobileReleasesRepo = "NathanLourencoPeixoto/tlender-mobile-releases")  # the same as build_apk.ps1
$ErrorActionPreference = "Stop"
$tl = Split-Path -Parent $PSScriptRoot           # tlender/
$root = Split-Path -Parent $tl                    # the repository
$inv = [Globalization.CultureInfo]::InvariantCulture
if (-not $DistDir) { $DistDir = Join-Path $root "dist" }
$doPC = ($Target -eq "PC" -or $Target -eq "Both")
$doMobile = ($Target -eq "Mobile" -or $Target -eq "Both")
if ($doPC -and -not $DryRun -and -not $SignKey) { throw "publicar o PC precisa de -SignKey (assina a lista do delta)" }
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$mode = if ($DryRun) { "DRY-RUN (nada e escrito no GitHub)" } else { "PUBLICAR" }
Write-Host "publish_existing: $mode, alvo $Target, dist $DistDir"

# --- helpers --------------------------------------------------------------------------------------------------------
function Get-MainRoot {
    $common = (& git -C $root rev-parse --path-format=absolute --git-common-dir 2>$null)
    if ($LASTEXITCODE -eq 0 -and $common) { return Split-Path -Parent ([IO.Path]::GetFullPath($common.Trim())) }
    return $root
}
if (-not $Updater) {
    $mainTl = Join-Path (Get-MainRoot) "tlender"
    foreach ($c in @((Join-Path $tl "build-release\Release\tlender_updater.exe"), (Join-Path $tl "build-beta\Release\tlender_updater.exe"),
                     (Join-Path $mainTl "build-release\Release\tlender_updater.exe"), (Join-Path $mainTl "build-beta\Release\tlender_updater.exe"))) {
        if (Test-Path $c) { $Updater = $c; break }
    }
}
if (-not $Updater -or -not (Test-Path $Updater)) { throw "tlender_updater.exe nao encontrado (use -Updater)" }
Write-Host "Atualizador: $Updater"

# gh, read only: "gh api <GET path>"; returns the exit code and the text (stderr included, without throwing)
function Invoke-GhRead([string]$path) {
    if ($path -match "\s") { throw "caminho da API invalido: $path" }
    $old = $ErrorActionPreference; $ErrorActionPreference = "Continue"
    try { $out = & gh api -X GET $path 2>&1 | ForEach-Object { "$_" } } finally { $ErrorActionPreference = $old }
    return @{ code = $LASTEXITCODE; text = ($out -join "`n") }
}
function Get-Pubkey([string]$ini) {
    $sec = ""
    foreach ($l in Get-Content $ini) {
        if ($l -match '^\s*\[(.+)\]') { $sec = $Matches[1].Trim() }
        elseif ($sec -eq "update" -and $l -match '^\s*pubkey\s*=\s*([0-9a-fA-F]+)\s*$') { return $Matches[1] }
    }
    throw "pubkey nao encontrada em $ini"
}
function Get-NextLabel([string]$verFile) {
    $last = [decimal]::Parse((Get-Content $verFile -TotalCount 1).Trim(), $inv)
    $t = ($last + 0.01).ToString("0.00", $inv)
    if (-not $Release) { $t += "_b" }
    return $t
}
function Test-Package([string]$file, [string]$pub) {
    foreach ($f in @($file, "$file.sha256", "$file.sig")) { if (-not (Test-Path $f)) { throw "falta $f" } }
    $want = ((Get-Content "$file.sha256" -TotalCount 1).Trim() -split '\s+')
    $have = (Get-FileHash $file -Algorithm SHA256).Hash.ToLower()
    if ($want[0].ToLower() -ne $have) { throw "SHA-256 de $file ($have) nao bate com o .sha256 ($($want[0]))" }
    if ($want.Count -gt 1 -and $want[1].TrimStart('*') -ne (Split-Path -Leaf $file)) { throw ".sha256 de $file fala de $($want[1])" }
    & $Updater --verify $pub $file
    if ($LASTEXITCODE -ne 0) { throw "a assinatura de $file nao confere (tlender_updater --verify)" }
    Write-Host ("  OK sha256 {0} e assinatura ({1:N1} MB)" -f $have, ((Get-Item $file).Length / 1MB))
}
# every release of the repository (drafts included when gh can see them)
function Get-AllReleases([string]$repo) {
    $all = @(); $page = 1
    while ($true) {
        $r = Invoke-GhRead "repos/$repo/releases?per_page=100&page=$page"
        if ($r.code -ne 0) { throw "gh api releases de $repo falhou: $($r.text)" }
        $rels = @($r.text | ConvertFrom-Json)
        if ($rels.Count -eq 0) { break }
        $all += $rels
        if ($rels.Count -lt 100) { break }
        $page++
    }
    return $all
}
function Assert-NoRelease([string]$repo, [string]$tag, $rels) {
    $info = Invoke-GhRead "repos/$repo"
    if ($info.code -ne 0) { throw "gh api repos/$repo falhou: $($info.text)" }
    $full = ($info.text | ConvertFrom-Json).full_name
    Write-Host "  Repositorio: $repo (GitHub responde como $full)"
    foreach ($r in $rels) { if ($r.tag_name -eq $tag) { throw "ja existe release $tag em $repo ($($r.html_url))" } }
    $t = Invoke-GhRead "repos/$repo/git/ref/tags/$tag"
    if ($t.code -eq 0) { throw "ja existe a tag $tag em $repo" }
    if ($t.text -notmatch "404|Not Found") { throw "gh api da tag $tag falhou: $($t.text)" }
    Write-Host "  OK nenhuma release nem tag $tag em $repo ($($rels.Count) releases lidas)"
}
function Format-Args([string[]]$a) {
    ($a | ForEach-Object { if ($_ -match '[\s"]') { '"' + $_.Replace('"', '\"') + '"' } else { $_ } }) -join " "
}
function Show-Assets([string[]]$files) {
    $tot = 0
    foreach ($f in $files) {
        $len = (Get-Item $f).Length; $tot += $len
        Write-Host ("    {0,14:N0} B  {1}" -f $len, (Split-Path -Leaf $f))
    }
    Write-Host ("    {0,14:N0} B  total ({1} assets)" -f $tot, $files.Count)
}

# --- PC -------------------------------------------------------------------------------------------------------------
$pcCmd = $null; $mobCmd = $null; $tmpNotes = $null
if ($doPC) {
    $label = Get-NextLabel (Join-Path $tl "VERSION")
    $name = "Tlender-$label-win64"
    $zip = Join-Path $DistDir "$name.zip"
    $tag = "v$label"
    Write-Host "PC: $name ($tag)"
    if (-not (Test-Path $zip)) { throw "falta $zip (a versao esperada pelo VERSION e $label)" }
    Test-Package $zip (Get-Pubkey (Join-Path $tl "data\branding\endpoints.ini"))

    $rels = Get-AllReleases $ReleasesRepo
    Assert-NoRelease $ReleasesRepo $tag $rels
    $known = @{} # asset name -> url and size, from every release (as make_dist.ps1)
    foreach ($r in $rels) {
        foreach ($a in $r.assets) {
            if ($a.name -like "f-*.z" -and -not $known.ContainsKey($a.name)) {
                $known[$a.name] = @{ url = $a.browser_download_url; size = [int64]$a.size }
            }
        }
    }

    # the file list for the delta update, from the zip's entries (Compress-Archive puts them under "<name>/")
    $filesDir = Join-Path $DistDir "$name-files"
    if (Test-Path $filesDir) { Remove-Item -Recurse -Force $filesDir }
    New-Item -ItemType Directory -Force $filesDir | Out-Null
    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add("tlender-files 1")
    $upload = New-Object System.Collections.Generic.List[string]
    $newBytes = 0
    $leiame = $null
    $za = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        foreach ($e in $za.Entries) {
            $full = $e.FullName.Replace('\', '/')
            if ($full.EndsWith("/")) { continue } # a folder
            if (-not $full.StartsWith("$name/")) { throw "entrada fora de $name/ no zip: $full" }
            $relPath = $full.Substring($name.Length + 1)
            $ms = New-Object IO.MemoryStream
            $es = $e.Open(); $es.CopyTo($ms); $es.Close()
            $bytes = $ms.ToArray(); $ms.Dispose()
            if ($bytes.Length -ne $e.Length) { throw "tamanho errado ao ler $full" }
            $sha = ([BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($bytes)) -replace "-", "").ToLower()
            if ($relPath -eq "LEIA-ME.txt") { $leiame = $bytes }
            $an = "f-$sha.z"
            if ($known.ContainsKey($an)) {
                $url = $known[$an].url
                $zs = $known[$an].size
            } else {
                $zp = Join-Path $filesDir $an
                $dst = [IO.File]::Create($zp)
                $ds = New-Object IO.Compression.DeflateStream($dst, [IO.Compression.CompressionLevel]::Optimal)
                $ds.Write($bytes, 0, $bytes.Length)
                $ds.Close(); $dst.Close()
                $zs = (Get-Item $zp).Length
                $url = "https://github.com/$ReleasesRepo/releases/download/$tag/$an"
                $known[$an] = @{ url = $url; size = $zs }
                $upload.Add($zp)
                $newBytes += $zs
            }
            $lines.Add("$sha`t$($bytes.Length)`t$zs`t$url`t$relPath")
        }
    } finally { $za.Dispose() }
    # the package's own LEIA-ME names the version (make_dist.ps1: "Tlender <version> (Windows x64), build de main ...")
    if (-not $leiame) { throw "o zip nao tem LEIA-ME.txt" }
    $first = ([Text.Encoding]::UTF8.GetString($leiame).TrimStart([char]0xFEFF) -split "`r?`n")[0]
    if (-not $first.StartsWith("Tlender $label ")) { throw "o LEIA-ME do zip diz '$first', nao $label" }
    Write-Host "  OK LEIA-ME: $first"

    $list = Join-Path $DistDir "$name.files.txt"
    [IO.File]::WriteAllText($list, ($lines -join "`n") + "`n", (New-Object Text.UTF8Encoding $false))
    Write-Host ("  Lista: {0} ({1} arquivos, {2} novos, {3:N1} MB comprimidos)" -f $list, ($lines.Count - 1), $upload.Count, ($newBytes / 1MB))
    if ($SignKey) {
        & $Updater --sign $SignKey $list
        if ($LASTEXITCODE -ne 0) { throw "a assinatura da lista falhou" }
        & $Updater --verify (Get-Pubkey (Join-Path $tl "data\branding\endpoints.ini")) $list
        if ($LASTEXITCODE -ne 0) { throw "a assinatura da lista nao confere" }
        Write-Host "  OK lista assinada e conferida: $list.sig"
    } else { Write-Host "  (sem -SignKey: a lista nao foi assinada; publicar exige)" }

    # the notes: the same text as make_dist.ps1 (a beta gets its header; UTF-8 without BOM)
    $base = $label -replace "_b$", ""
    $notes = Join-Path $tl "data\release_notes\$base\pt.md"
    if (-not (Test-Path $notes) -or -not $Release) {
        $tmpNotes = Join-Path $env:TEMP "tlender-notes-$label.md"
        $head = "# Tlender $label (Beta)`n`nVers" + [char]0xE3 + "o Beta: recursos novos, ainda em teste. Chega s" + [char]0xF3 +
                " a quem marcou **Usar a vers" + [char]0xE3 + "o Beta do Tlender** em Prefer" + [char]0xEA + "ncias > Interface.`n`n"
        $text = if (Test-Path $notes) { $head + [IO.File]::ReadAllText($notes) } else { $head }
        [IO.File]::WriteAllText($tmpNotes, $text, (New-Object Text.UTF8Encoding $false))
        Write-Host ("  Notas: {0} + cabecalho Beta -> {1} ({2:N0} B)" -f $notes, $tmpNotes, (Get-Item $tmpNotes).Length)
        $notes = $tmpNotes
    } else { Write-Host "  Notas: $notes" }
    $title = if ($Release) { "Tlender $label" } else { "Tlender $label (Beta)" }
    $kind = if ($Release) { "--latest" } else { "--prerelease" }
    $assets = @($zip, "$zip.sig", "$zip.sha256", $list, "$list.sig") + $upload.ToArray()
    $pcCmd = @("release", "create", $tag, "-R", $ReleasesRepo, "--title", $title, "--notes-file", $notes, $kind) + $assets
    if ($assets.Count -gt 200) { Write-Host "  AVISO: $($assets.Count) assets numa linha de comando (limite do Windows)" }
    Write-Host "  Assets:"
    $show = @($zip, "$zip.sig", "$zip.sha256", $list) + $(if (Test-Path "$list.sig") { @("$list.sig") } else { @() }) + $upload.ToArray()
    Show-Assets $show
}

# --- Mobile ---------------------------------------------------------------------------------------------------------
if ($doMobile) {
    $here = Join-Path $tl "android"
    $mlabel = Get-NextLabel (Join-Path $here "VERSION")
    $number = $mlabel -replace "_b$", ""
    $apk = Join-Path $DistDir "Tlender-Mobile-$mlabel-arm64.apk"
    $mtag = "v$mlabel"
    Write-Host "Mobile: $(Split-Path -Leaf $apk) ($mtag)"
    if (-not (Test-Path $apk)) { throw "falta $apk (a versao esperada pelo android/VERSION e $mlabel)" }
    Test-Package $apk (Get-Pubkey (Join-Path $here "endpoints.ini"))
    Assert-NoRelease $MobileReleasesRepo $mtag (Get-AllReleases $MobileReleasesRepo)
    # the same arguments as build_apk.ps1 -Publish
    $mnotes = Join-Path $here "release_notes\$number\pt.md"
    $mobCmd = @("release", "create", $mtag, $apk, "$apk.sha256", "$apk.sig", "-R", $MobileReleasesRepo, "-t", "Tlender Mobile $mlabel")
    if (Test-Path $mnotes) { $mobCmd += @("-F", $mnotes) } else { $mobCmd += @("-n", "Tlender Mobile $mlabel") }
    if (-not $Release) { $mobCmd += "--prerelease" }
    Write-Host "  Notas: $(if (Test-Path $mnotes) { $mnotes } else { '(sem notas: texto curto)' })"
    Write-Host "  Assets:"
    Show-Assets @($apk, "$apk.sha256", "$apk.sig")
}

# --- publish (or only show) -------------------------------------------------------------------------------------------
foreach ($c in @($pcCmd, $mobCmd)) {
    if (-not $c) { continue }
    if ($DryRun) {
        Write-Host "FARIA: gh $(Format-Args $c)"
    } else {
        & gh @c
        if ($LASTEXITCODE -ne 0) { throw "gh release create falhou ($($c[2]))" }
        $repo = $c[[array]::IndexOf($c, "-R") + 1]
        Write-Host "Publicado: https://github.com/$repo/releases/tag/$($c[2])"
    }
}
if ($tmpNotes -and (Test-Path $tmpNotes)) { Remove-Item $tmpNotes }
if ($DryRun) { Write-Host "DRY-RUN terminado: nada foi publicado. O README publico (publish_readme.ps1) e separado." }
