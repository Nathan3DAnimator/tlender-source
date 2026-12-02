# Instala o RGB MoCap a partir do código que vem dentro do Tlender (plano RG3: "Instalar motor").
#
# É a porta do `install.cmd` dele: copia o código (`<exe>/mocap_engine`, sem a pasta _tlender) para a pasta escolhida,
# que vira a instalação de origem do motor, e roda lá o instalador dele sem mudanças (`tools/git_bootstrap.ps1`: o uv
# conferido pelo SHA-256, o CPython 3.10 privado e `tools/git_managed_install.py`: runtimes com hash das travas em
# `installer/*.json`, FFmpeg, Blender 4.5, a correção de contatos; ~32 GiB livres). Os modelos não vêm aqui: o gestor de
# modelos do Tlender baixa cada um.
#
# Rodar de novo na mesma pasta continua/repara (o instalador dele reaproveita o que já foi conferido). Nunca apaga nada:
# a cópia só acrescenta e atualiza arquivos do código.
#     powershell -NoProfile -ExecutionPolicy Bypass -File tlender_install.ps1 -Code <mocap_engine> -Dest <pasta>
# Saída: linhas comuns e as do instalador dele (`@@SETUP@@{json}`, "Downloading X: a/b MiB"); código de saída dele.
param(
    [Parameter(Mandatory = $true)][string]$Code,
    [Parameter(Mandatory = $true)][string]$Dest,
    [switch]$CopyOnly  # só a cópia do código (os testes)
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'  # a barra do Invoke-WebRequest deixa o download do PowerShell 5 lento
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)  # o Tlender lê UTF-8
$OutputEncoding = [Console]::OutputEncoding
function Say([string]$message, [string]$phase) {
    $o = [ordered]@{ type = 'progress'; message = $message; phase = $phase; current = 0; total = 0 }
    Write-Output ('@@SETUP@@' + ($o | ConvertTo-Json -Compress))
}
try {
    $Code = (Resolve-Path -LiteralPath $Code).Path.TrimEnd('\', '/')
    $Dest = [System.IO.Path]::GetFullPath($Dest).TrimEnd('\', '/')
    if (!(Test-Path -LiteralPath (Join-Path $Code 'tools/git_bootstrap.ps1'))) { throw "Código do RGB MoCap não encontrado em $Code" }
    if ($Dest.StartsWith($Code + '\', [StringComparison]::OrdinalIgnoreCase) -or $Dest -ieq $Code) {
        throw 'A pasta de instalação não pode ficar dentro do código do Tlender.'
    }
    New-Item -ItemType Directory -Force -Path $Dest | Out-Null
    Say ('Copiando o código do RGB MoCap para ' + $Dest) 'copy'
    # /E subpastas, /XD pastas fora, /XO não volta arquivo mais novo, sem /PURGE: nada é apagado
    & robocopy.exe $Code $Dest /E /XD _tlender __pycache__ .git /XF *.pyc /NFL /NDL /NJH /NJS /NP /R:2 /W:1 | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "A cópia do código falhou (robocopy $LASTEXITCODE)." }
    $marker = [ordered]@{ tlender_install = 1; code = $Code; started = (Get-Date).ToString('s') }
    [System.IO.File]::WriteAllText((Join-Path $Dest '.tlender_install.json'), ($marker | ConvertTo-Json), [System.Text.UTF8Encoding]::new($false))
    Say 'Código copiado.' 'copy'
    if ($CopyOnly) { exit 0 }
    Say 'Rodando o instalador do RGB MoCap (uv, Python, runtimes, FFmpeg, Blender).' 'bootstrap'
    & (Join-Path $Dest 'tools/git_bootstrap.ps1')
    exit $LASTEXITCODE
}
catch {
    $o = [ordered]@{ type = 'error'; message = $_.Exception.Message }
    Write-Output ('@@SETUP@@' + ($o | ConvertTo-Json -Compress))
    exit 1
}
