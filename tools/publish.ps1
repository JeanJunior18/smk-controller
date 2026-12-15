# Publica o site do SMK Controller em asherlabs.com.br/smk-controller/.
# Copia web\ para asherlabs-homepage\smk-controller\ (espelho: o que sumiu de web\ some do site),
# commita só essa pasta e dá push; a Vercel publica sozinha a partir do GitHub.
#
#   .\tools\publish.ps1                              # mensagem padrão
#   .\tools\publish.ps1 "fix: lista de tones"        # mensagem própria
#   .\tools\publish.ps1 -DryRun                      # mostra o que mudaria, sem commit nem push
param(
    [string]$Message = 'chore: atualiza SMK Controller',
    [string]$Site = (Join-Path $PSScriptRoot '..\..\asherlabs-homepage'),
    [switch]$DryRun
)
$ErrorActionPreference = 'Stop'
$web = (Resolve-Path (Join-Path $PSScriptRoot '..\web')).Path
$site = (Resolve-Path $Site).Path
$dest = Join-Path $site 'smk-controller'
# (o nome não pode ser 'Git': no PowerShell ele esconderia o git.exe e a função chamaria a si mesma)
function SiteGit { & git.exe -C $site @args; if ($LASTEXITCODE) { throw "git $($args -join ' ') falhou" } }

if (!(Test-Path (Join-Path $site '.git'))) { throw "Não achei o repositório do site em $site" }
if (!(Test-Path (Join-Path $web 'index.html'))) { throw "Não achei o site em $web" }

# Mudanças fora de smk-controller/ não são deste comando: não mistura no commit.
$outside = SiteGit status --porcelain | Where-Object { $_ -notmatch '^\s*\S+\s+"?smk-controller/' }
if ($outside) {
    Write-Host 'O repositório do site tem mudanças fora de smk-controller/ (ficam de fora deste commit):' -ForegroundColor Yellow
    $outside | ForEach-Object { Write-Host "  $_" }
}

Write-Host "Copiando $web -> $dest"
robocopy $web $dest /MIR /NJH /NJS /NDL /NP /XF '*.tmp' | Out-Host
if ($LASTEXITCODE -ge 8) { throw "robocopy falhou ($LASTEXITCODE)" }
$global:LASTEXITCODE = 0

SiteGit add -A -- smk-controller
$changed = SiteGit diff --cached --name-status -- smk-controller
if (!$changed) { Write-Host 'Nada mudou no site. Nada para publicar.' -ForegroundColor Green; exit 0 }
Write-Host 'Vai publicar:'; $changed | ForEach-Object { Write-Host "  $_" }

if ($DryRun) {
    SiteGit reset -q -- smk-controller
    Write-Host 'DryRun: nada foi commitado. Os arquivos copiados continuam na pasta do site.' -ForegroundColor Yellow
    exit 0
}

SiteGit commit -q -m $Message -- smk-controller
SiteGit pull --rebase --autostash -q
SiteGit push -q
Write-Host 'Publicado. A Vercel leva cerca de 1 minuto: https://www.asherlabs.com.br/smk-controller/' -ForegroundColor Green
