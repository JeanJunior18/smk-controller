"""
Contrato SMK-37 Controller — FONTE ÚNICA.

Tudo que firmware (C) e site (JS) precisam concordar mora aqui:
enums, layout binário do preset/slot, protocolo SysEx e tokens de template.
`gen.py` gera os artefatos; `reference.py` é a implementação de referência
usada para produzir os vetores de teste.

Mudou o layout? Suba SCHEMA_VERSION.
"""

SCHEMA_VERSION = 2

# ---------- Protocolo SysEx ----------
SYSEX_ID = [0x7D, 0x53, 0x4B]          # 7D = non-commercial, 'S' 'K'
PRESET_SLOTS = 8
CHUNK_SIZE = 96                        # bytes crus por bloco (antes do 8->7)
MAX_FRAME = 1024                       # limite do SDK para RECEBER um frame SysEx
MAX_TX = 128                           # limite do SDK para ENVIAR uma mensagem (fm1_midi_send_port)

CMD = {
    "IDENTIFY": 0x01,  # host->dev: vazio | dev->host: fw(3) schema nslots active model
    "READ":     0x10,  # host->dev: slot chunk | dev->host: slot chunk nchunks data crc
    "WRITE":    0x11,  # host->dev: slot chunk nchunks data crc  (vai para RAM de staging)
    "STORE":    0x12,  # host->dev: slot  (valida CRC do preset inteiro e grava na flash)
    "SELECT":   0x13,  # host->dev: slot  (preset ativo)
    "LIVE":     0x14,  # host->dev: slot  (aplica o staging sem gravar — preview)
    "LEARN":    0x15,  # host->dev: 0/1   (liga/desliga o envio de EVENT)
    "GLOBALS":  0x16,  # host->dev: vazio = ler | gravar(0/1) dados crc (0 = só aplica) | dev->host: 0 dados crc
    "EVENT":    0x20,  # dev->host: index value. index < N_SLOTS = slot; EVENT_BUTTON_BASE+id = botão físico
    "ACK":      0x7F,  # dev->host: cmd_ecoado erro
}

ERR = {
    "OK": 0, "BAD_CRC": 1, "BAD_SLOT": 2, "BAD_SCHEMA": 3, "BUSY": 4,
    "BAD_LEN": 5, "FLASH": 6, "BAD_CMD": 7, "INCOMPLETE": 8,
}

MODEL = {"PRO": 0, "ELITE": 1}

# ---------- Enums de slot ----------
KIND = {
    "OFF": 0,
    "CC": 1,             # Bn param val
    "NOTE": 2,           # 9n param vel / 8n
    "PROGRAM": 3,        # [CC0 msb] [CC32 lsb] Cn param
    "PITCHBEND": 4,      # En lsb msb (7 bits do valor expandidos para 14)
    "CHAN_PRESSURE": 5,  # Dn val
    "TEMPLATE": 6,       # bytes do template com tokens
}

MODE = {
    "ABS": 0,        # knob/fader: valor contínuo min..max
    "MOMENTARY": 1,  # pad: max ao apertar, min ao soltar
    "TOGGLE": 2,     # pad: alterna max/min a cada toque
    "CYCLE": 3,      # pad: percorre steps[0..nsteps-1] a cada toque
    "TRIGGER": 4,    # pad: envia uma vez ao apertar (valor = max)
}

FLAG = {"INVERT": 0x01, "PICKUP": 0x02, "SUS_XPS": 0x04}   # SUS_XPS: só no PEDAL, leva o sustain (CC64) do XPS ao canal das teclas, com qualquer modo do pedal
# Flags do preset. CH_FOLLOW: pads, knobs (banco 1) e botões já foram ligados ao canal das teclas. Sem ela (presets até a 0.9.2),
# firmware e site trocam por CH_KEY, ao carregar, os que estão no canal das teclas ou no antigo padrão (CH_LEGACY).
PRESET_FLAG = {"BOOT": 0x01, "CH_FOLLOW": 0x04}   # 0x02: usada só na 0.9.3 de teste, sem os botões
CH_LEGACY = 6        # canal 7, fixo no preset padrão até a 0.9.2

EVENT_BUTTON_BASE = 0x48   # EVENT de botão físico: 0x48 + id (0..17) = 72..89. Acima dos slots (0..66) e abaixo de EVENT_KEY
EVENT_KEY = 0x60           # EVENT de tecla: index 0x60, value = id da tecla (0..36)
CH_KEY = 0x10        # canal "segue o canal das teclas"
NO_BANK = 0x80       # bank_msb/lsb ausente

# ---------- Pedal (slot PEDAL) ----------
# Função de transporte, com kind = CC:
#   SUS: mode MOMENTARY (ou ABS) e param 64 -> CC64 0/127, com histerese.
#   EXP: mode ABS e param fora de PEDAL_EXP_BAD -> contínuo; min/max = calibração da entrada (depois do INVERT), saída 0..127.
# Canais: nsteps = MASK_NSTEPS e steps[0..1] = máscara (LE, bit n = canal n+1); senão, ch. Máscara 0 = ch.
# Qualquer outra combinação de kind/mode/param é um botão comum, como nos outros slots.
MASK_NSTEPS = 2
PEDAL_ALL = 0x027F           # canais 1-7 e 10
PEDAL_EXP_CC = 11
PEDAL_EXP_BAD = [0, 32, 64]  # Bank Select e sustain não servem para o EXP
PEDAL_CAL_MIN = 20           # menor curso aceito na calibração

VEL_CURVE = {"LINEAR": 0, "SOFT": 1, "HARD": 2, "FIXED": 3}

# ---------- Tokens de template ----------
# Bytes 0x00-0x7F, F0, F7 são literais. 0x80-0xEF são tokens.
TOKEN = {
    "VAL":        0x80,  # valor 7 bits
    "VAL_HI4":    0x81,  # (v >> 4) & 0x0F
    "VAL_LO4":    0x82,  # v & 0x0F
    "STATUS_CH":  0x83,  # próximo byte | canal  (ex.: 83 B0 -> Bn)
    "CHK_BEGIN":  0x84,  # marca início da soma do checksum Roland (não emite)
    "CHK_ROLAND": 0x85,  # emite (128 - soma%128) % 128 desde CHK_BEGIN
    "RAW":        0x86,  # próximo byte literal (status com canal fixo, etc.)
}

# ---------- Controles físicos -> índice de slot ----------
# (nome, quantidade) em ordem; bancos já multiplicados.
CONTROLS = [
    ("KNOB", 16),          # banco*8 + i
    ("FADER", 8),          # banco*4 + i
    ("PAD", 32),           # banco*16 + i
    ("PITCH", 1),
    ("MOD", 1),
    ("PEDAL", 1),
    ("PAD_PRESSURE", 1),
    ("BUTTON", 7),         # botões livres, na ordem de BUTTON_IDS
]
# Botões físicos que viram slots configuráveis (GLOBAL=10 fica reservado para o menu de configurações).
# O BT (11) é fixo: liga e desliga o Bluetooth. O slot que era dele continua no layout, sem botão
# (BUTTON_NONE), para os presets já gravados seguirem válidos no schema 2.
BUTTON_NONE = 0xFF
BUTTON_IDS = [6, 7, 8, 9, BUTTON_NONE, 13, 14]   # ARP, NOTE REPEAT, SCALE, CHORD, (reservado), PARAM, FX
BUTTON_NAMES = ["ARP", "NOTE REPEAT", "SCALE", "CHORD", "RESERVADO", "PARAM", "FX"]

# ---------- Layout do slot (64 bytes) ----------
STEPS_MAX = 8
TMPL_MAX = 32
SLOT_FIELDS = [   # (nome, offset, tamanho)
    ("kind", 0, 1), ("mode", 1, 1), ("ch", 2, 1), ("param", 3, 1),
    ("min", 4, 1), ("max", 5, 1), ("flags", 6, 1),
    ("bank_msb", 7, 1), ("bank_lsb", 8, 1),
    ("r", 9, 1), ("g", 10, 1), ("b", 11, 1),
    ("nsteps", 12, 1), ("tmpl_len", 13, 1),
    # 14..15 reservado
    ("steps", 16, STEPS_MAX),
    ("tmpl", 24, TMPL_MAX),   # TEMPLATE: bytes do template; PROGRAM: nome do tone (ASCII, só para a tela)
]
SLOT_SIZE = 56

# ---------- Layout do preset ----------
MAGIC = b"SMKC"
NAME_MAX = 16
PRESET_FIELDS = [  # (nome, offset, tamanho, signed)
    ("magic", 0, 4, False), ("schema", 4, 1, False), ("flags", 5, 1, False),
    ("name", 6, NAME_MAX, False),
    ("key_ch", 22, 1, False), ("vel_curve", 23, 1, False), ("vel_fixed", 24, 1, False),
    ("octave", 25, 1, True), ("transpose", 26, 1, True),
    # Arpejador. 0 = padrão em todos, então presets antigos (bytes zerados) já têm um arp útil:
    # arp_mode  0 UP, 1 DOWN, 2 UP&DOWN, 3 RANDOM, 4 ORDEM (ordem em que as teclas foram apertadas)
    # arp_div   índice em ARP_DIVS deslocado: valor = (raw + 3) % 6, ou seja raw 0 = 1/16
    # arp_oct   oitavas - 1 (0..3)
    # arp_gate  % da duração do passo (10..100); 0 = 75
    ("arp_mode", 27, 1, False), ("arp_div", 28, 1, False), ("arp_oct", 29, 1, False), ("arp_gate", 30, 1, False),
    # Dual: as teclas tocam também num segundo canal. É do preset (fica fora das configurações do aparelho).
    # bit 7 = ligado; bit 6 = canal escolhido; bits 0-3 = canal (0-15). Byte 0 (presets antigos) = desligado, canal padrão.
    ("dual", 31, 1, False),
]
DUAL_ON = 0x80
DUAL_SET = 0x40
DUAL_DEFAULT_CH = 4      # parte 5, quando o canal ainda não foi escolhido
CH_ALLOWED = [0, 1, 2, 3, 4, 5, 6, 9]   # canais que o menu e o site oferecem (1-7 e 10, as partes do XPS)
ARP_MODES = ["UP", "DOWN", "UP&DOWN", "RANDOM", "ORDEM"]
ARP_DIVS = [("1/4", 24), ("1/8", 12), ("1/8T", 8), ("1/16", 6), ("1/16T", 4), ("1/32", 3)]   # (nome, pulsos de clock)
SLOTS_OFFSET = 32
N_SLOTS = sum(n for _, n in CONTROLS)
CRC_OFFSET = SLOTS_OFFSET + N_SLOTS * SLOT_SIZE
PRESET_SIZE = CRC_OFFSET + 2          # CRC16-CCITT LE do preset [0, CRC_OFFSET)
N_CHUNKS = -(-PRESET_SIZE // CHUNK_SIZE)

# ---------- Configurações do aparelho (menu GLOBAL) ----------
# Valem para todos os presets: o cabeçalho de key_ch a arp_gate e o slot PEDAL. Ficam num registro próprio na flash e
# são aplicadas por cima do preset aberto; o que o preset traz nesses bytes só serve para criar o registro na 1ª vez.
GLOBALS_HDR = 22
GLOBALS_HDR_LEN = 9
GLOBALS_SIZE = GLOBALS_HDR_LEN + SLOT_SIZE


def control_index(name, i=0):
    base = 0
    for n, count in CONTROLS:
        if n == name:
            assert 0 <= i < count, (name, i)
            return base + i
        base += count
    raise KeyError(name)


def _check():
    assert N_SLOTS <= EVENT_BUTTON_BASE and EVENT_BUTTON_BASE + 18 <= EVENT_KEY, "índices de EVENT se sobrepõem"
    last = 0
    for name, off, size in SLOT_FIELDS:
        assert off >= last, name
        last = off + size
    assert last <= SLOT_SIZE
    assert SLOTS_OFFSET + N_SLOTS * SLOT_SIZE + 2 <= 4096, "preset precisa caber num setor de flash"
    last = 0
    for name, off, size, _ in PRESET_FIELDS:
        assert off >= last, name
        last = off + size
    assert last <= SLOTS_OFFSET
    packed = -(-CHUNK_SIZE // 7) * 8
    assert 5 + 3 + packed + 3 + 1 <= MAX_TX
    assert set(TOKEN.values()).isdisjoint({0xF0, 0xF7})


_check()
