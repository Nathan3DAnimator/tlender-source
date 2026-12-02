# Publishes tlender/github-readme (README.md in English, README.pt.md, README.es.md + img/) as the front page of the public releases repository.
# Run at every release (after the GitHub release exists), with the user's ok: the page tells downloaders what the zip is
# and what changed. Update the README's "Versão atual" and "Novidades da <versão>" first.
#   powershell -ExecutionPolicy Bypass -File tlender/tools/publish_readme.ps1 [-Repo owner/name] [-DryRun]
param([string]$Repo = "NathanLourencoPeixoto/tlender-releases",
      [switch]$DryRun)
$ErrorActionPreference = "Stop"
$src = Join-Path (Split-Path -Parent $PSScriptRoot) "github-readme"
$work = Join-Path ([IO.Path]::GetTempPath()) ("tlender-readme-" + [guid]::NewGuid().ToString("N"))
& gh repo clone $Repo $work -- --depth 1 --quiet
if ($LASTEXITCODE -ne 0) { throw "gh repo clone falhou" }
try {
    Copy-Item (Join-Path $src "README*.md") $work -Force
    $img = Join-Path $work "img"
    New-Item -ItemType Directory -Force $img | Out-Null
    Remove-Item -Force (Join-Path $work "img\*") -ErrorAction SilentlyContinue # charts renamed or dropped go too
    Copy-Item (Join-Path $src "img\*") $img -Force
    & git -C $work add -A README*.md img
    & git -C $work diff --cached --quiet
    if ($LASTEXITCODE -eq 0) { Write-Host "README já está atualizado em $Repo"; return }
    & git -C $work diff --cached --stat
    if ($DryRun) { Write-Host "(-DryRun: nada enviado)"; return }
    $ver = ([IO.File]::ReadAllText((Join-Path (Split-Path -Parent $PSScriptRoot) "VERSION"))).Trim()
    $root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot) # the author's identity from the main repository
    & git -C $work config user.name (& git -C $root config user.name)
    & git -C $work config user.email (& git -C $root config user.email)
    & git -C $work commit -q -m "README: Tlender $ver"
    if ($LASTEXITCODE -ne 0) { throw "git commit falhou" }
    & git -C $work push -q
    if ($LASTEXITCODE -ne 0) { throw "git push falhou" }
    Write-Host "README publicado em https://github.com/$Repo"
} finally {
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
