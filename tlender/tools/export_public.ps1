# Builds the public, open-source copy of the Tlender (GPL v3 or later) from a commit of this private repository:
#   powershell -ExecutionPolicy Bypass -File tlender/tools/export_public.ps1 [-Ref HEAD] [-Out <folder>] [-NoCommit]
# Out (default: <repository>\tlender-public, ignored by this repository) is its own git repository with its own
# history: each export replaces the files and makes one commit ("Tlender <VERSION>"). Pushing it is a separate step.
# What it leaves out: the files the tests write next to the sources, the internal notes, the NVIDIA DLSS SDK (its
# license forbids open source; tools/fetch_dlss.ps1 downloads it), and the relay of the reports (endpoints.ini with
# no relay and no app key, so builds from the public source send nothing). It adds LICENSE (GPL v3),
# LICENSE-EXCEPTION.md, THIRD_PARTY.md, the READMEs and .gitignore from tools/public. It stops if a personal path, the
# app key, a token, a private key or the DLSS SDK is still in the copy.
param([string]$Ref = "HEAD",
      [string]$Out = "",
      [switch]$NoCommit)
$ErrorActionPreference = "Continue" # native tools write warnings on stderr; each step checks $LASTEXITCODE
$tl = Split-Path -Parent $PSScriptRoot
$repo = (git -C $tl rev-parse --show-toplevel).Trim()
if (-not $Out) { $Out = Join-Path $repo "tlender-public" }
$pub = Join-Path $PSScriptRoot "public"
$version = (git -C $repo show "${Ref}:tlender/VERSION").Trim()
$commit = (git -C $repo rev-parse --short $Ref).Trim()

# --- A clean tree (the .git of an earlier export stays) -----------------------------------------------------------------
New-Item -ItemType Directory -Force $Out | Out-Null
Get-ChildItem -Force $Out | Where-Object { $_.Name -ne ".git" } | Remove-Item -Recurse -Force -ErrorAction Stop
$tar = Join-Path $env:TEMP "tlender-public-$commit.tar"
git -C $repo archive --format=tar -o $tar $Ref tlender
if ($LASTEXITCODE -ne 0) { throw "git archive falhou" }
tar -xf $tar -C $Out
if ($LASTEXITCODE -ne 0) { throw "tar falhou" }
Remove-Item $tar
$t = Join-Path $Out "tlender"

# --- What stays out ---------------------------------------------------------------------------------------------------
$keepDirs = "src", "shaders", "tests", "data", "tools", "external", "android", "mocap_engine", "docs", "github-readme", "licenses"
$keepFiles = "CMakeLists.txt", "CHANGELOG.md", "VERSION"
Get-ChildItem -Force $t | Where-Object {
    if ($_.PSIsContainer) { $keepDirs -notcontains $_.Name } else { $keepFiles -notcontains $_.Name }
} | Remove-Item -Recurse -Force
Remove-Item -Recurse -Force (Join-Path $t "tools\public")
$dlss = Join-Path $t "external\dlss"
Get-ChildItem -Force $dlss | Remove-Item -Recurse -Force
$utf8 = New-Object System.Text.UTF8Encoding($false)
[IO.File]::WriteAllText((Join-Path $dlss "README.txt"),
    "NVIDIA DLSS SDK (NGX), github.com/NVIDIA/DLSS: not part of the Tlender's source (NVIDIA RTX SDKs license).`r`n" +
    "Run tools/fetch_dlss.ps1 to download it here (include/, lib/x64/, bin/, LICENSE.txt), then build again.`r`n" +
    "Without it the Tlender builds and runs, with DLSS reported as unavailable.`r`n", $utf8)

# endpoints.ini: no relay of reports, usage or releases (the update check still reads the public releases repository)
foreach ($ini in (Join-Path $t "data\branding\endpoints.ini"), (Join-Path $t "android\endpoints.ini")) {
    $text = [IO.File]::ReadAllText($ini)
    $text = [regex]::Replace($text, "(?m)^(releases_relay|report_url|app_key)[ \t]*=.*$", '$1 =')
    $text = $text.Replace("[reports]", "[reports]`r`n; Public source: no relay (nothing is sent). Your own build: your own relay (tools/report_relay) and key.")
    [IO.File]::WriteAllText($ini, $text, $utf8)
}

# --- Added files ------------------------------------------------------------------------------------------------------
Copy-Item (Join-Path $pub "LICENSE") (Join-Path $Out "LICENSE")
Copy-Item (Join-Path $pub "LICENSE-EXCEPTION.md") (Join-Path $Out "LICENSE-EXCEPTION.md")
Copy-Item (Join-Path $pub "THIRD_PARTY.md") (Join-Path $Out "THIRD_PARTY.md")
Copy-Item (Join-Path $pub "README.md") (Join-Path $Out "README.md")
Copy-Item (Join-Path $pub "README.pt.md") (Join-Path $Out "README.pt.md")
Copy-Item (Join-Path $pub "gitignore") (Join-Path $Out ".gitignore")

# --- Git: stage, check, commit ----------------------------------------------------------------------------------------
if (-not (Test-Path (Join-Path $Out ".git"))) {
    git -C $Out init -q -b main
    if ($LASTEXITCODE -ne 0) { throw "git init falhou" }
}
# The public commits carry the GitHub no-reply address, never the author's own e-mail
if (-not (git -C $Out config --local user.email)) {
    $ghid = gh api user --jq .id
    $ghlogin = gh api user --jq .login
    if ($LASTEXITCODE -ne 0 -or -not $ghid -or -not $ghlogin) { throw "gh api user falhou (o e-mail sem resposta do GitHub para os commits públicos)" }
    git -C $Out config --local user.email ("{0}+{1}@users.noreply.github.com" -f "$ghid".Trim(), "$ghlogin".Trim())
}
if (-not (git -C $Out config --local user.name)) {
    $name = git -C $repo config user.name
    git -C $Out config --local user.name $(if ($name) { "$name".Trim() } else { "Tlender" })
}
git -C $Out add -A
if ($LASTEXITCODE -ne 0) { throw "git add falhou" }

# The author's own data comes from this machine (git e-mail, Windows user), not written here: this file is public too.
$myMail = git -C $repo config user.email
$bad = @(
    ('[A-Za-z]:[\\/]+Users[\\/]+' + [regex]::Escape($env:USERNAME) + '([\\/]|$)'),
    'E:[\\/]+(Mocap|IAs|Assets3D)[\\/]',
    'ghp_[A-Za-z0-9]{30}',
    'github_pat_[A-Za-z0-9]{20}',
    '-----BEGIN [A-Z ]*PRIVATE KEY-----',
    'Meu Drive'
)
if ($myMail) { $bad += [regex]::Escape("$myMail".Trim()) }
# The GitHub login as an e-mail name (login@...), from the no-reply address above
$noreply = git -C $Out config --local user.email
if ("$noreply" -match '\+([^@]+)@users\.noreply\.github\.com') { $bad += ([regex]::Escape($Matches[1]) + '@') }
# The app key of the reports, read from the private endpoints.ini of the Ref (the copy has it blank)
foreach ($iniPath in "tlender/data/branding/endpoints.ini", "tlender/android/endpoints.ini") {
    $k = git -C $repo show "${Ref}:$iniPath" 2>$null | Select-String -Pattern '^app_key[ \t]*=[ \t]*(\S+)' | Select-Object -First 1
    if ($k) { $bad += [regex]::Escape($k.Matches[0].Groups[1].Value) }
}
# More private patterns (one regex per line), kept outside the repository
$extra = Join-Path $env:USERPROFILE ".tlender-release\public_patterns.txt"
if (Test-Path $extra) { Get-Content $extra | Where-Object { $_.Trim() } | ForEach-Object { $bad += $_.Trim() } }
$found = @()
foreach ($p in $bad) {
    $hits = git -C $Out grep --cached -nI -E -e $p -- . ':!tlender/mocap_engine/tools/package_unreal_plugin.py' ':!tlender/tools/export_public.ps1' 2>$null
    if ($hits) { $found += $hits }
}
$files = git -C $Out ls-files
$ngx = $files | Where-Object { $_ -match '(^|/)nvsdk_ngx[^/]*\.(h|lib)$|nvngx_dlss[^/]*\.dll$' }
if ($ngx) { $found += $ngx }
if ($found.Count -gt 0) {
    $found | Select-Object -First 40 | ForEach-Object { Write-Host "  $_" }
    throw "a cópia pública ainda tem dado pessoal, chave ou o SDK do DLSS (acima); nada foi commitado"
}
Write-Host ("Cópia pública: {0} arquivos em {1} (Tlender {2}, commit {3})" -f $files.Count, $Out, $version, $commit)

if ($NoCommit) { return }
git -C $Out diff --cached --quiet
if ($LASTEXITCODE -eq 0) { Write-Host "Nada mudou desde a última exportação."; return }
git -C $Out commit -q -m "Tlender $version" -m "Source of Tlender $version (GPL-3.0-or-later)."
if ($LASTEXITCODE -ne 0) { throw "git commit falhou" }
Write-Host "Commit feito em $Out. Publicar: git -C `"$Out`" push (com o ok do autor)."
