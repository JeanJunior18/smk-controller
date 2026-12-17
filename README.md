# SMK-37 Controller

Firmware de controlador para o M-VAVE SMK-37 Pro/Elite (base: `m-vave/smk37_open`), com um site de configuração. O foco inicial é o Roland XPS-10X e o XPS-60 (mesma MIDI; o XPS-60 tem o banco de tones A a mais), mas a firmware é genérica.

```
contract/   FONTE ÚNICA do contrato (Python) + gerador + referência + preset XPS v3
firmware/   C — contract/ (gerado + smk_proto.c), depois app/ (etapa 2)
web/        site — contract/ (gerado + smk_contract.js), depois UI (etapa 3)
tests/      vetores gerados + testes C e JS
vendor/     submódulo: firmware original da M-VAVE (m-vave/smk37_open)
```

`./run_tests.sh` regenera o contrato e valida C e JS contra os mesmos vetores.
**Nunca edite os arquivos `*.gen.js`, `smk_contract.h`, `smk_default_preset.inc` e `vectors.*` na mão**: eles são gerados. Mudou o layout? Altere `contract/contract.py` e suba o `SCHEMA_VERSION`.

## Clonar

```sh
git clone --recurse-submodules https://github.com/JeanJunior18/smk-controller.git
```

Em um clone já feito: `git submodule update --init`. O compilador da firmware não está no repositório: o `build.ps1` espera encontrá-lo em `toolchain/pi32`.

## Site

No ar em [asherlabs.com.br/smk-controller](https://asherlabs.com.br/smk-controller/). Para rodar local: `npx serve web`.

Quem publica é o repositório `asherlabs-homepage`, que serve uma cópia de `web/` em `smk-controller/`. O passo a passo está no README de lá.

## Publicar uma versão da firmware

1. Suba a versão em `firmware/ctl/ctl.h` e faça commit.
2. Rode `powershell -ExecutionPolicy Bypass -File .\tools\release.ps1 -Notes "O que mudou."`. Ele compila e preenche `web/gravar/` com a página de gravação, o código-fonte exato da versão, as licenças e o `firmware.json`.
3. Grave no aparelho a partir de `web/gravar/` e teste.
4. Faça commit de `web/gravar/` e atualize a homepage.

O site compara a versão do SMK com a do `firmware.json`. Se for mais antiga, ou se o SMK não responder como a nossa firmware, ele mostra um aviso com o link para `gravar/`.

A página de gravação é montada por `tools/flasher.py` a partir do workbench da M-VAVE: edite os textos em `tools/flasher/page.html` e `tools/flasher/pt.json`, nunca em `web/gravar/index.html`.

## Licença

A firmware é GPLv3, derivada do `smk37_open`. A exceção de ligação com o SDK e os termos dos componentes de terceiros estão em `vendor/smk37_open/LICENSE.md` e `vendor/smk37_open/THIRD_PARTY.md`.

## Ideia

A firmware não conhece nenhum teclado de destino. Cada controle físico tem um **slot** que diz *o que mandar*. O site sabe *o que significa* cada mensagem, através de perfis como o do XPS.

## Slot (64 bytes)
| Campo | Uso |
|---|---|
| kind | OFF, CC, NOTE, PROGRAM, PITCHBEND, CHAN_PRESSURE, TEMPLATE |
| mode | ABS (knob/fader), MOMENTARY, TOGGLE, CYCLE (steps), TRIGGER |
| ch | 0–15, ou `0x10` = segue o canal das teclas (padrão nos pads, nos botões e no banco 1 dos knobs) |
| param, min, max | CC/nota/programa e faixa de valor |
| flags | INVERT, PICKUP |
| bank_msb/lsb | para PROGRAM (`0x80` = não envia) |
| r g b | cor do pad |
| steps[8], nsteps | valores do modo CYCLE |
| tmpl[40], tmpl_len | template (kind TEMPLATE) |

## Pedal
O slot PEDAL, com `kind` CC, faz parte das configurações do SMK (abaixo): vale para todos os presets. Ele só transporta o pedal; quem decide o efeito é o XPS. Configura-se no GLOBAL (PEDAL …) ou no site.

| Campo | Uso |
|---|---|
| mode + param | MOMENTARY + 64 = SUS (liga em 70, desliga em 57); ABS + CC (menos 0, 32 e 64) = EXP |
| nsteps, steps | `nsteps` = 2: `steps[0..1]` é a máscara de canais (bit n = canal n+1; ALL = `0x027F`); senão vale o `ch` |
| min, max | calibração do EXP, depois da polaridade |
| flags | INVERT = polaridade; SUS_XPS (`0x04`) = leva o CC64 que vem do XPS ao canal das teclas |

SUS DO XPS é um liga/desliga à parte: vale só para o canal das teclas, com qualquer modo e canal do pedal do SMK (até desligado).

Em cada canal, o CC64 que sai é o OU do pedal, do XPS e dos botões que travam o sustain.

## Configurações do SMK
Canal das teclas, velocity, oitava, transpose, arpejador e pedal valem para todos os presets. Ficam num registro no fim do setor do slot 0, aplicado por cima do preset aberto. No GLOBAL, elas são salvas ao sair do menu; no site, com "Salvar configurações". Vindo da 0.9.6, o primeiro boot copia as do preset que abre ao ligar.

O comando `16 GLOBALS` lê (payload vazio) ou grava: `gravar(0/1) dados(8→7) crc16(3×7 bits)`, com os 9 bytes de `key_ch` a `arp_gate` e os 56 do slot PEDAL. Com 0, só aplica.

## Template
Os bytes `00–7F`, `F0` e `F7` são literais. Os bytes `80–86` são tokens:

| Token | Efeito |
|---|---|
| `80` VAL | valor 0–127 |
| `81` / `82` VAL_HI4 / VAL_LO4 | nibble alto / baixo do valor |
| `83 xx` STATUS_CH | `xx` com o canal do slot (ex.: `83 B0` vira `Bn`) |
| `84` CHK_BEGIN | começa a soma do checksum Roland |
| `85` CHK_ROLAND | emite o checksum desde o `84` |
| `86 xx` RAW | `xx` literal (ex.: status com canal fixo) |

Exemplo, delay geral do XPS num knob: `F0 41 10 01 06 09 12 84 00 00 02 02 80 85 F7`.
Um template pode ter várias mensagens em sequência (lista, NRPN etc.).

## Protocolo (SysEx `F0 7D 53 4B <cmd> … F7`)
| cmd | Direção | Payload |
|---|---|---|
| 01 IDENTIFY | ⇄ | resposta: fw(3) schema nslots ativo modelo |
| 10 READ | ⇄ | pedido: slot bloco · resposta: igual ao WRITE |
| 11 WRITE | → | slot bloco nblocos dados(8→7) crc16(3×7 bits) |
| 12 STORE | → | slot (valida o CRC do preset e grava na flash) |
| 13 SELECT | → | slot |
| 14 LIVE | → | slot (aplica o staging sem gravar) |
| 20 EVENT | ← | índice_controle valor (Learn) |
| 7F ACK | ← | cmd erro |

Os blocos têm 256 bytes crus. O preset tem 3874 bytes, em 16 blocos, e um frame tem no máximo 305 bytes (o limite do SDK é 1024). CRC16-CCITT (0x1021, init 0xFFFF).
