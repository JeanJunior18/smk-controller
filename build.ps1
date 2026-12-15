# Monta e compila a firmware SMK-37 Controller.
#   powershell -ExecutionPolicy Bypass -File .\build.ps1                 (só compila e checa)
#   powershell -ExecutionPolicy Bypass -File .\build.ps1 -Package        (gera também a página de gravação)
# O vendor (vendor\smk37_open) nunca é alterado: tudo acontece em build\src.
param([switch]$Package, [ValidateSet('pro','elite')][string]$Model = 'pro')
$ErrorActionPreference = 'Stop'
$root   = Split-Path -Parent $MyInvocation.MyCommand.Path
$vendor = Join-Path $root 'vendor\smk37_open'
$src    = Join-Path $root 'build\src'
$tc     = Join-Path $root 'toolchain\pi32'
if (!(Test-Path (Join-Path $tc 'bin\clang.exe'))) { throw "Toolchain não encontrado em $tc" }

# Compilador web (WASI SDK, 518 MB) baixado pelo -Package: guarda fora de build\src para reaproveitar
$wasi = Join-Path $root 'toolchain\wasi-sdk-27.0-x86_64-windows'
$wasiBuilt = Join-Path $src 'build\tools\wasi-sdk-27.0-x86_64-windows'
if (!(Test-Path $wasi) -and (Test-Path (Join-Path $wasiBuilt 'bin\clang.exe'))) { Move-Item $wasiBuilt $wasi }
if (Test-Path (Join-Path $wasi 'bin\clang.exe')) { $env:FM1_WASI_SDK = $wasi }

# 1. Árvore limpa
if (Test-Path $src) { Remove-Item -Recurse -Force $src }
New-Item -ItemType Directory -Force (Split-Path $src) | Out-Null
Copy-Item -Recurse $vendor $src
$ctl = Join-Path $src 'app\ctl'
New-Item -ItemType Directory -Force $ctl | Out-Null
Copy-Item (Join-Path $root 'firmware\ctl\*.c'), (Join-Path $root 'firmware\ctl\*.h'), (Join-Path $root 'firmware\ctl\*.inc') $ctl
foreach ($f in 'smk_proto.c','smk_proto.h','smk_contract.h','smk_default_packed.inc') {
    Copy-Item (Join-Path $root "firmware\contract\$f") $ctl
}
# Banco DX7 de fábrica reduzido a 1 voz (libera ~9,8 KB de flash para o controlador)
Copy-Item -Force (Join-Path $root 'firmware\patches\fm_factory.c') (Join-Path $src 'app\fm_factory.c')

# 2. Patches: cada regex precisa casar exatamente uma vez.
function Patch([string]$file, [string]$pattern, [string]$replacement) {
    $path = Join-Path $src $file
    $text = [IO.File]::ReadAllText($path)
    $count = ([regex]::Matches($text, $pattern)).Count
    if ($count -ne 1) { throw "Patch em $file casou $count vezes: $pattern" }
    $text = [regex]::Replace($text, $pattern, $replacement)
    [IO.File]::WriteAllText($path, $text, (New-Object Text.UTF8Encoding $false))
}
function Include([string]$file, [string]$header) {
    $path = Join-Path $src $file
    $text = [IO.File]::ReadAllText($path)
    [IO.File]::WriteAllText($path, '#include "' + $header + '"' + "`n" + $text, (New-Object Text.UTF8Encoding $false))
}

# Eventos físicos: o modo controlador consome antes do groovebox
Include 'app\smk37_controls.c' 'ctl/ctl.h'
Patch 'app\smk37_controls.c' '(void smk37_control_event\(unsigned kind,unsigned id,int value\)\r?\n\{)' '$1if(ctl_control_event(kind,id,(int)value))return;'
Patch 'app\smk37_controls.c' '(uint32_t smk37_pad_color\(unsigned pad,unsigned lit\)\r?\n\{)' '$1if(ctl_active())return ctl_pad_color(pad);'

# Tela própria: só XPS. O controle e o desenho do groovebox são desviados para ctl_screen.inc,
# incluído no fim do screen.c (usa os helpers estáticos de desenho da M-VAVE).
Include 'app\screen.c' 'ctl/ctl.h'
Patch 'app\screen.c' '(void groove_screen_control\(void\)\r?\n\{)' '$1    ctl_screen_run(); return;'
Patch 'app\screen.c' '(void draw_page_body\(const struct fm1_ble_status \*ble\)\r?\n\{)' '$1    (void)ble; ctl_screen_page(); return;'
Add-Content -Path (Join-Path $src 'app\screen.c') -Value "`n#include ""ctl/ctl_screen.inc""`n"

# LEDs dos pads (WS2812 em série, pad 1 = primeiro LED). A troca do SPI1 entre LCD e LEDs pode soltar um
# pulso no início do DMA; com só 36 bytes (~45 us) de nível baixo antes dos dados, o LED não reseta e lê
# o pulso como bit: os dados deslocam e o pad 1 fica verde/pisca. 320 bytes (~400 us) garantem o reset
# (WS2812B pede > 280 us) e o pulso é descartado. Sem reenvio periódico: ele repetia o erro (pad 1 piscando).
Patch 'app\board\panel.c' 'static uint8_t rgb_buffer\[420\]' 'static uint8_t rgb_buffer[704]'
Patch 'app\board\panel.c' 'rgb_buffer\+36\+24\*rgb_map' 'rgb_buffer+320+24*rgb_map'

# SysEx do site, init e poll
Include 'app\transfer.c' 'ctl/ctl.h'
Patch 'app\transfer.c' '(void fm1_app_sysex\(const uint8_t \*m, size_t n\)\r?\n\{)' '$1    if (m && ctl_sysex(m, n)) return;'
Patch 'app\transfer.c' '(void groove_transfer_init\(void\)\r?\n\{)' '$1    ctl_init();'
Patch 'app\transfer.c' '(void groove_transfer_poll\(void\)\r?\n\{)' '$1    ctl_poll();'

# LEDs dos botões: no modo controlador quem manda é ctl_led_mask(); o groovebox não mexe
# Rodas: no modo controlador a leitura crua (0..639) vai direto para o ctl, que calibra (menu GLOBAL > CALIB RODAS).
# O código da M-VAVE só subtraía a 1ª leitura e cortava em 0..127: mod invertida ou com repouso alto ficava em 0.
Include 'app\board\scan.c' 'ctl/ctl.h'
Patch 'app\board\scan.c' '(\r?\n)(\s*)(if\(kind==SMK37_FADER && id>=4\) \{)' '$1$2if(kind==SMK37_FADER && id>=4 && ctl_active()){smk37_control_event(kind,id,(int)value);continue;}$1$2$3'
Include 'app\board\panel.c' 'ctl/ctl.h'
Patch 'app\board\panel.c' '(\r?\n)(    if\(changed&1\)smk37_led\(1,bank\);\r?\n    if\(changed&2\)smk37_led\(7,pad\);)' '$1    {static uint32_t shown=~0U;if(ctl_active()){uint32_t m=ctl_led_mask();if(m!=shown){for(unsigned i=0;i<18;++i)smk37_led(i,(m>>i)&1U);shown=m;}}else{if(shown!=~0U)changed=3;shown=~0U;
$2
    }}'

# LEDs de botão: no modo controlador o groovebox não acende nenhum
Patch 'app\board\panel.c' '(void fm1_led_set\(unsigned key,int on\)\r?\n\{)' '$1if(ctl_active())return;'

# Entrada: só o ctl observa; o sintetizador interno não recebe nada.
# Saída MIDI do groovebox (sequenciador, ARP, clock, thru) bloqueada no modo controlador
Include 'app\midi_router.c' 'ctl/ctl.h'
Patch 'app\midi_router.c' '(void fm1_app_midi_received\(unsigned source, const uint8_t \*m, size_t n\)\r?\n\{)' '$1    ctl_midi_in(source, m, n); if (ctl_active()) return;'
Patch 'app\midi_router.c' '(static void deliver\(unsigned port, unsigned owner, const uint8_t \*m\)\r?\n\{)' '$1    if (ctl_active()) return;'

# Bluetooth: no modo controlador quem decide é o botão BT (ctl), sempre no papel DEVICE; slots de projeto 7..14 reservados
Include 'app\project.c' 'ctl/ctl.h'
Patch 'app\project.c' 'unsigned features = flags & GROOVE_RADIO_ON \? flags >> 1 : 0;' 'unsigned features = ctl_active() ? ctl_bt_features() : (flags & GROOVE_RADIO_ON ? flags >> 1 : 0);'
Patch 'app\project.c' 'fm1_ble_set_role\(settings\.role\)' 'fm1_ble_set_role(ctl_active() ? FM1_BLE_PERIPHERAL : settings.role)'
foreach ($fn in 'int groove_project_info\(unsigned slot, char name\[13\]\)', 'int groove_project_save_slot\(unsigned slot\)', 'int groove_project_load_slot\(unsigned slot\)') {
    Patch 'app\project.c' ('(' + $fn + '\r?\n\{)') '$1    if (ctl_slot_reserved(slot)) return GROOVE_PROJECT_INVALID;'
}
Write-Host 'Patches aplicados.'

# 3. Build da M-VAVE na árvore montada
$env:FM1_PI32_TOOLCHAIN = $tc
Push-Location $src
try {
    if ($Package) {
        if (!$env:FM1_SOURCE_URL) { $env:FM1_SOURCE_URL = 'https://github.com/m-vave/smk37_open' }
        .\sdk\Build.ps1 -Model $Model -Package -Toolchain $tc
    } else {
        .\sdk\Build.ps1 -Model $Model -FirmwareOnly -Toolchain $tc
    }
} finally { Pop-Location }
