"""Preset padrão: setup Roland XPS (14 timbres da lista; funções nos botões) (ver claude/setup-smk37-xps10x.md)."""
from contract import *
from reference import empty_slot
import json, os

TONES = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'profiles', 'xps10x_tones.json'), encoding='utf-8'))['tones']

CH5, CH6, CH7, CH10, CH16 = 4, 5, 6, 9, 15
XPS_DT1 = [0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x12]   # Roland DT1, Device ID 17


def cc(ch, num, mode=MODE["ABS"], lo=0, hi=127, color=(0, 0, 0)):
    s = empty_slot()
    s.update(kind=KIND["CC"], mode=mode, ch=ch, param=num, min=lo, max=hi,
             r=color[0], g=color[1], b=color[2])
    return s


def program(ch, msb, lsb, pc, color, name=""):
    """PROGRAM guarda o nome do tone no campo tmpl (só para exibição na tela)."""
    s = empty_slot()
    n = list(name.encode("ascii")[:16])
    s.update(kind=KIND["PROGRAM"], mode=MODE["TRIGGER"], ch=ch, param=pc,
             bank_msb=msb, bank_lsb=lsb, r=color[0], g=color[1], b=color[2],
             tmpl_len=len(n), tmpl=n + [0] * (TMPL_MAX - len(n)))
    return s


def xps_param(addr4, value, color, mode=MODE["TRIGGER"]):
    """SysEx DT1 de 1 byte de dado em addr4, valor vindo do slot (token VAL)."""
    t = XPS_DT1 + [TOKEN["CHK_BEGIN"], *addr4, TOKEN["VAL"], TOKEN["CHK_ROLAND"], 0xF7]
    s = empty_slot()
    s.update(kind=KIND["TEMPLATE"], mode=mode, ch=CH_KEY, min=0, max=value,
             tmpl_len=len(t), tmpl=t + [0] * (TMPL_MAX - len(t)),
             r=color[0], g=color[1], b=color[2])
    return s


SYS_DELAY_LEVEL = [0x00, 0x00, 0x02, 0x02]
SYS_REVERB_LEVEL = [0x00, 0x00, 0x03, 0x02]

BLUE, CYAN, ORANGE, PINK, RED = (0, 0, 255), (0, 255, 255), (255, 128, 0), (255, 0, 160), (255, 0, 0)
WHITE, LIME, GREEN, YELLOW, ORANGE_HI = (255, 255, 255), (160, 255, 0), (0, 255, 0), (255, 255, 0), (255, 64, 0)
PURPLE, LILAC = (128, 0, 255), (200, 120, 255)


def build():
    slots = [empty_slot() for _ in range(N_SLOTS)]
    put = lambda name, i, s: slots.__setitem__(control_index(name, i), s)

    # Knobs banco 1 — a parte que as teclas tocam
    for i, n in enumerate([74, 71, 73, 72, 91, 93, 5, 10]):
        put("KNOB", i, cc(CH_KEY, n))
    # Knobs banco 2 — delay (K1-4) e reverb (K5-8) por camada
    for i, ch in enumerate([CH5, CH6, CH7, CH10]):
        put("KNOB", 8 + i, cc(ch, 93))
        put("KNOB", 12 + i, cc(ch, 91))
    # Faders: banco 1 volume; banco 2 expression (camadas 5 e 6) + delay e reverb gerais
    for i, ch in enumerate([CH5, CH6, CH7, CH10]):
        put("FADER", i, cc(ch, 7))
    put("FADER", 4, cc(CH5, 11))
    put("FADER", 5, cc(CH6, 11))
    put("FADER", 6, xps_param(SYS_DELAY_LEVEL, 127, (0, 0, 0), MODE["ABS"]))   # delay geral
    put("FADER", 7, xps_param(SYS_REVERB_LEVEL, 127, (0, 0, 0), MODE["ABS"]))  # reverb geral

    # Pads: só tones, da lista de timbres (contract/profiles/xps10x_tones.json).
    # O resto fica vazio/apagado até gravar pelo learn (SEQ REC + pad).
    for t in TONES:
        for bank, pad in t["pads"]:      # o mesmo timbre pode estar em mais de um pad; lista vazia = só sugestão
            put("PAD", (bank - 1) * 16 + pad - 1, program(CH_KEY, t["msb"], t["lsb"], t["pc"], tuple(t["color"]), t["name"]))

    # Botões livres. ARP fica vazio (= arpejador); o BT é fixo (Bluetooth).
    panic = [TOKEN["STATUS_CH"], 0xB0, 64, 0, TOKEN["STATUS_CH"], 0xB0, 123, 0]
    b = empty_slot()
    b.update(kind=KIND["TEMPLATE"], mode=MODE["TRIGGER"], ch=CH_KEY, max=127,
             tmpl_len=len(panic), tmpl=panic + [0] * (TMPL_MAX - len(panic)))
    put("BUTTON", BUTTON_NAMES.index("CHORD"), b)                               # pânico
    put("BUTTON", BUTTON_NAMES.index("PARAM"), cc(CH_KEY, 64, MODE["TOGGLE"]))     # sustain travado
    put("BUTTON", BUTTON_NAMES.index("FX"), cc(CH_KEY, 65, MODE["TOGGLE"]))        # portamento

    pb = empty_slot(); pb.update(kind=KIND["PITCHBEND"], ch=CH_KEY)
    put("PITCH", 0, pb)
    put("MOD", 0, cc(CH_KEY, 1))
    put("PEDAL", 0, cc(CH_KEY, 64, MODE["MOMENTARY"]))

    return dict(name="Roland XPS", flags=PRESET_FLAG["BOOT"] | PRESET_FLAG["CH_FOLLOW"], key_ch=CH7, vel_curve=VEL_CURVE["LINEAR"],
                vel_fixed=100, octave=0, transpose=0, slots=slots)
