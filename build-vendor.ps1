# Compila a firmware ORIGINAL da M-VAVE (smk37_open), sem mudanças, para validar o ambiente.
# Uso:  powershell -ExecutionPolicy Bypass -File .\build-vendor.ps1
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$tc   = Join-Path $root 'toolchain\pi32'
if (!(Test-Path (Join-Path $tc 'bin\clang.exe'))) { throw "Toolchain não encontrado em $tc" }
$env:FM1_PI32_TOOLCHAIN = $tc
Set-Location (Join-Path $root 'vendor\smk37_open')
.\sdk\Build.ps1 -Model pro -FirmwareOnly -Toolchain $tc
