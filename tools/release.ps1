# Gera os arquivos publicados em web\gravar: gravador (Pro), codigo-fonte da versao, licencas e firmware.json.
#   powershell -ExecutionPolicy Bypass -File .\tools\release.ps1 -Notes "O que mudou."
param([Parameter(Mandatory)][string]$Notes)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$out  = Join-Path $root 'web\gravar'
$tar  = Join-Path $env:SystemRoot 'System32\tar.exe'
$utf8 = New-Object Text.UTF8Encoding $false

# O codigo-fonte publicado sai do commit atual: a firmware nao pode ter mudanca sem commit.
$dirty = git -C $root status --porcelain -- firmware contract vendor build.ps1 tools
if ($LASTEXITCODE) { throw 'git status falhou.' }
if ($dirty) { throw "Faca commit da firmware antes do release:`n$($dirty -join "`n")" }

$ctl = [IO.File]::ReadAllText((Join-Path $root 'firmware\ctl\ctl.h'))
$version = ('MAJOR','MINOR','PATCH' | ForEach-Object { [regex]::Match($ctl, "#define CTL_FW_$_ (\d+)").Groups[1].Value }) -join '.'
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw "Versao invalida em ctl.h: $version" }
$zip  = "smk-controller-$version-fonte.zip"

$env:FM1_SOURCE_URL = "https://asherlabs.com.br/smk-controller/gravar/$zip"
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'build.ps1') -Package
if ($LASTEXITCODE) { throw 'O build falhou.' }

# Fonte completo: este repo (sem os arquivos gerados do release) + a firmware da M-VAVE no commit do submodulo
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("smk-release-" + [guid]::NewGuid().ToString('N'))
$dir = Join-Path $tmp "smk-controller-$version"
$ven = Join-Path $dir 'vendor\smk37_open'
New-Item -ItemType Directory -Force $ven | Out-Null
try {
    git -C $root archive --format=tar -o "$tmp\a.tar" HEAD -- . ':(exclude)web/gravar/*.html' ':(exclude)web/gravar/*.zip' ':(exclude)vendor'
    if ($LASTEXITCODE) { throw 'git archive falhou.' }
    git -C (Join-Path $root 'vendor\smk37_open') archive --format=tar -o "$tmp\b.tar" HEAD
    if ($LASTEXITCODE) { throw 'git archive do submodulo falhou.' }
    & $tar -xf "$tmp\a.tar" -C $dir; if ($LASTEXITCODE) { throw 'tar falhou.' }
    & $tar -xf "$tmp\b.tar" -C $ven; if ($LASTEXITCODE) { throw 'tar falhou.' }
    Get-ChildItem $out -File | Where-Object Name -like 'smk-controller-*-fonte.zip' | Remove-Item
    & $tar -a -cf (Join-Path $out $zip) -C $tmp "smk-controller-$version"; if ($LASTEXITCODE) { throw 'zip falhou.' }
} finally { Remove-Item -Recurse -Force $tmp }

python (Join-Path $root 'tools\flasher.py') (Join-Path $root 'build\src\build\official-web\pro\SMK37-Open-Source.html') $version $Notes $zip
if ($LASTEXITCODE) { throw 'flasher.py falhou.' }
foreach ($f in 'LICENSE.md','THIRD_PARTY.md') { Copy-Item (Join-Path $root "vendor\smk37_open\$f") $out }
$json = [ordered]@{
    version = $version; model = 'pro'; notes = $Notes; source = $zip
    commit = (git -C $root rev-parse HEAD)
} | ConvertTo-Json
[IO.File]::WriteAllText((Join-Path $out 'firmware.json'), $json + "`n", $utf8)
Write-Host "Release $version em $out"
