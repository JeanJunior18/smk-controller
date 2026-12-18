"""Gera os artefatos do contrato. Rodar: python contract/gen.py"""
import json, os, random, sys
sys.path.insert(0, os.path.dirname(__file__))
from contract import *
import reference as R
import xps_v3

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HDR = "/* GERADO por contract/gen.py — não editar. Schema %d */\n" % SCHEMA_VERSION


def w(path, text):
    path = os.path.join(ROOT, path)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, "w", encoding="utf-8", newline="\n").write(text)
    print("escrito", os.path.relpath(path, ROOT))


def c_bytes(data, per=16):
    return ",\n".join("    " + ", ".join("0x%02X" % b for b in data[i:i + per])
                      for i in range(0, len(data), per))


# ---------- C header ----------
def gen_c():
    L = [HDR, "#ifndef SMK_CONTRACT_H", "#define SMK_CONTRACT_H", ""]
    d = lambda n, v: L.append("#define %-28s %s" % (n, v))
    d("SMK_SCHEMA_VERSION", SCHEMA_VERSION)
    d("SMK_SYSEX_ID0", "0x%02X" % SYSEX_ID[0]); d("SMK_SYSEX_ID1", "0x%02X" % SYSEX_ID[1]); d("SMK_SYSEX_ID2", "0x%02X" % SYSEX_ID[2])
    for n, v in [("PRESET_SLOTS", PRESET_SLOTS), ("CHUNK_SIZE", CHUNK_SIZE), ("MAX_FRAME", MAX_FRAME), ("MAX_TX", MAX_TX),
                 ("N_SLOTS", N_SLOTS), ("SLOT_SIZE", SLOT_SIZE), ("SLOTS_OFFSET", SLOTS_OFFSET),
                 ("CRC_OFFSET", CRC_OFFSET), ("PRESET_SIZE", PRESET_SIZE), ("N_CHUNKS", N_CHUNKS),
                 ("STEPS_MAX", STEPS_MAX), ("TMPL_MAX", TMPL_MAX), ("NAME_MAX", NAME_MAX),
                 ("CH_KEY", "0x%02X" % CH_KEY), ("CH_LEGACY", CH_LEGACY), ("NO_BANK", "0x%02X" % NO_BANK), ("BUTTON_NONE", "0x%02X" % BUTTON_NONE),
                 ("DUAL_ON", "0x%02X" % DUAL_ON), ("DUAL_SET", "0x%02X" % DUAL_SET), ("DUAL_DEFAULT_CH", DUAL_DEFAULT_CH),
                 ("MASK_NSTEPS", MASK_NSTEPS), ("PEDAL_ALL", "0x%04X" % PEDAL_ALL), ("PEDAL_EXP_CC", PEDAL_EXP_CC), ("PEDAL_CAL_MIN", PEDAL_CAL_MIN),
                 ("GLOBALS_HDR", GLOBALS_HDR), ("GLOBALS_HDR_LEN", GLOBALS_HDR_LEN), ("GLOBALS_SIZE", GLOBALS_SIZE),
                 ("EVENT_BUTTON_BASE", "0x%02X" % EVENT_BUTTON_BASE), ("EVENT_KEY", "0x%02X" % EVENT_KEY)]:
        d("SMK_" + n, v)
    L.append("")
    for group, table in [("CMD", CMD), ("ERR", ERR), ("KIND", KIND), ("MODE", MODE), ("FLAG", FLAG), ("PFLAG", PRESET_FLAG),
                         ("VEL", VEL_CURVE), ("TOK", TOKEN), ("MODEL", MODEL)]:
        L.append("enum {")
        L += ["    SMK_%s_%s = 0x%02X," % (group, k, v) for k, v in table.items()]
        L.append("};\n")
    L.append("/* Índice do primeiro slot de cada controle */")
    base = 0
    for name, count in CONTROLS:
        d("SMK_IDX_" + name, base); d("SMK_COUNT_" + name, count); base += count
    L.append("/* Canais oferecidos no menu (0-based) */")
    L.append("#define SMK_CH_ALLOWED { %s }" % ", ".join(str(c) for c in CH_ALLOWED))
    d("SMK_CH_ALLOWED_N", len(CH_ALLOWED))
    L.append("/* Botões físicos que são slots BUTTON (na ordem dos slots) */")
    L.append("#define SMK_BUTTON_IDS { %s }" % ", ".join(str(i) for i in BUTTON_IDS))
    L.append("\n/* Offsets dentro do slot */")
    for name, off, size in SLOT_FIELDS:
        d("SMK_S_" + name.upper(), off)
    L.append("\n/* Offsets dentro do preset */")
    for name, off, size, _ in PRESET_FIELDS:
        d("SMK_P_" + name.upper(), off)
    L += ["", "#endif", ""]
    w("firmware/contract/smk_contract.h", "\n".join(L))


def gen_default(preset_bytes):
    w("firmware/contract/smk_default_preset.inc",
      HDR + "/* Preset padrão (inteiro, para os testes): XPS-10X */\nstatic const unsigned char smk_default_preset[%d] = {\n%s\n};\n"
      % (len(preset_bytes), c_bytes(preset_bytes)))
    packed = pack_default(preset_bytes)
    w("firmware/contract/smk_default_packed.inc",
      HDR + "/* Preset padrão embutido na firmware: trechos [pular, n, n bytes] sobre um preset de slots vazios, sem o CRC.\n"
      " * Quem abre é default_preset() em ctl.c. */\nstatic const uint8_t smk_default_packed[%d] = {\n%s\n};\n"
      % (len(packed), c_bytes(packed)))


def pack_default(pb):
    """Só o que difere de um preset zerado com slots vazios."""
    base = bytearray(SLOTS_OFFSET) + R.encode_slot(R.empty_slot()) * N_SLOTS
    diff = [i for i in range(CRC_OFFSET) if pb[i] != base[i]]
    runs = []
    for i in diff:      # junta trechos separados por até 2 bytes iguais: custa menos que um cabeçalho novo
        if runs and i - runs[-1][1] <= 3 and i - runs[-1][0] < 255: runs[-1][1] = i
        else: runs.append([i, i])
    out, pos = [], 0
    for a, b in runs:
        while a - pos > 255: out += [255, 0]; pos += 255
        out += [a - pos, b - a + 1, *pb[a:b + 1]]; pos = b + 1
    return out


# ---------- JS ----------
def gen_js(preset_bytes):
    obj = dict(SCHEMA_VERSION=SCHEMA_VERSION, SYSEX_ID=SYSEX_ID, PRESET_SLOTS=PRESET_SLOTS,
               CHUNK_SIZE=CHUNK_SIZE, MAX_FRAME=MAX_FRAME, MAX_TX=MAX_TX, N_SLOTS=N_SLOTS, SLOT_SIZE=SLOT_SIZE,
               SLOTS_OFFSET=SLOTS_OFFSET, CRC_OFFSET=CRC_OFFSET, PRESET_SIZE=PRESET_SIZE,
               N_CHUNKS=N_CHUNKS, STEPS_MAX=STEPS_MAX, TMPL_MAX=TMPL_MAX, NAME_MAX=NAME_MAX,
               CH_KEY=CH_KEY, CH_LEGACY=CH_LEGACY, NO_BANK=NO_BANK, EVENT_BUTTON_BASE=EVENT_BUTTON_BASE, EVENT_KEY=EVENT_KEY, MAGIC=list(MAGIC),
               DUAL_ON=DUAL_ON, DUAL_SET=DUAL_SET, DUAL_DEFAULT_CH=DUAL_DEFAULT_CH, CH_ALLOWED=CH_ALLOWED,
               MASK_NSTEPS=MASK_NSTEPS, PEDAL_ALL=PEDAL_ALL, PEDAL_EXP_CC=PEDAL_EXP_CC, PEDAL_EXP_BAD=PEDAL_EXP_BAD, PEDAL_CAL_MIN=PEDAL_CAL_MIN,
               GLOBALS_HDR=GLOBALS_HDR, GLOBALS_HDR_LEN=GLOBALS_HDR_LEN, GLOBALS_SIZE=GLOBALS_SIZE,
               CMD=CMD, ERR=ERR, KIND=KIND, MODE=MODE, FLAG=FLAG, PRESET_FLAG=PRESET_FLAG, VEL_CURVE=VEL_CURVE,
               TOKEN=TOKEN, MODEL=MODEL, CONTROLS=CONTROLS, BUTTON_IDS=BUTTON_IDS, BUTTON_NAMES=BUTTON_NAMES,
               SLOT_FIELDS=SLOT_FIELDS, PRESET_FIELDS=PRESET_FIELDS,
               DEFAULT_PRESET=list(preset_bytes))
    w("web/contract/smk_contract.gen.js",
      HDR.replace("/*", "//").replace(" */", "") + "export const C = " + json.dumps(obj) + ";\n")


# ---------- Vetores de teste ----------
def gen_vectors(preset, preset_bytes):
    rnd = random.Random(37)
    packs = [[], [0x80], list(range(7)), [rnd.randrange(256) for _ in range(256)],
             [0xFF] * 15, [rnd.randrange(256) for _ in range(38)]]
    tmpls = [
        # Delay geral leve (bate com o pad 10 do setup v3: ...3C 40 F7)
        ([0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x12, 0x84, 0, 0, 2, 2, 0x80, 0x85, 0xF7], 60, 0),
        ([0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x12, 0x84, 0, 0, 3, 2, 0x80, 0x85, 0xF7], 100, 0),
        ([0x83, 0xB0, 74, 0x80], 99, 6),
        ([0x86, 0xC5, 0x80, 0x84, 0x81, 0x82, 0x85], 0xAB & 0x7F, 3),
        ([0x83, 0xB0, 0x63, 0x01, 0x83, 0xB0, 0x62, 0x20, 0x83, 0xB0, 0x06, 0x80], 77, 15),  # NRPN
    ]
    tv = [dict(tmpl=t, value=v, ch=c, out=R.render_template(t, v, c)) for t, v, c in tmpls]
    sv = []
    for i, s in enumerate(preset["slots"]):
        if s["kind"] == 0: continue
        for v in (0, 1, 63, 64, 65, 127):
            sv.append(dict(index=i, value=v, out=R.render_slot(s, v, preset["key_ch"])))
    for v in (0, 64, 127):  # NOTE
        s = R.empty_slot(); s.update(kind=KIND["NOTE"], ch=9, param=36)
        sv.append(dict(slot=list(R.encode_slot(s)), value=v, out=R.render_slot(s, v, 6)))
    frames = [R.chunk_frame(CMD["WRITE"], 2, c, preset_bytes) for c in range(N_CHUNKS)]
    for f in frames:
        assert len(f) <= MAX_TX
        cmd, pl = R.parse_frame(f)
        assert R.parse_chunk(pl)[3] == list(preset_bytes[pl[1] * CHUNK_SIZE:(pl[1] + 1) * CHUNK_SIZE])
    pv = []      # pedal: canais e valor do EXP
    for ch, ns, st in ((CH_KEY, 0, 0), (4, 0, 0), (CH_KEY, 2, PEDAL_ALL), (CH_KEY, 2, 0x8070), (9, 2, 0), (CH_KEY, 3, PEDAL_ALL)):
        for flags, lo, hi in ((0, 0, 127), (FLAG["INVERT"] | FLAG["SUS_XPS"], 10, 100), (0, 30, 50), (0, 90, 20)):
            s = R.empty_slot()
            s.update(kind=KIND["CC"], param=PEDAL_EXP_CC, ch=ch, nsteps=ns, flags=flags, min=lo, max=hi,
                     steps=[st & 255, st >> 8] + [0] * (STEPS_MAX - 2))
            pv.append(dict(slot=list(R.encode_slot(s)), mask=R.slot_mask(s, 6), exp=[R.pedal_exp(s, r) for r in range(128)]))
    gf = R.globals_frame(1, R.globals_of(preset_bytes))
    assert len(gf) <= MAX_TX and R.parse_globals(R.parse_frame(gf)[1]) == R.globals_of(preset_bytes)
    vec = dict(globals_frame=gf, pedal=pv, crc_check=dict(data=list(b"123456789"), crc=R.crc16(b"123456789")),
               pack=[dict(raw=p, packed=R.pack7(p)) for p in packs],
               templates=tv, slots=sv, preset=list(preset_bytes), frames=frames)
    w("tests/vectors.json", json.dumps(vec))

    # Versão C dos vetores
    L = [HDR, "#include <stdint.h>", "#include <stddef.h>"]
    def arr(name, data):
        L.append("static const uint8_t %s[%d] = {%s};" % (name, max(1, len(data)), ", ".join(str(b) for b in data) or "0"))
    L.append("#define V_CRC_EXPECT 0x%04X" % vec["crc_check"]["crc"])
    for i, p in enumerate(vec["pack"]):
        arr("pk_raw%d" % i, p["raw"]); arr("pk_packed%d" % i, p["packed"])
    L.append("static const struct { const uint8_t *raw; size_t nraw; const uint8_t *packed; size_t npacked; } V_PACK[] = {")
    L += ["  {pk_raw%d, %d, pk_packed%d, %d}," % (i, len(p["raw"]), i, len(p["packed"])) for i, p in enumerate(vec["pack"])]
    L.append("};")
    for i, t in enumerate(tv):
        arr("tm_in%d" % i, t["tmpl"]); arr("tm_out%d" % i, t["out"])
    L.append("static const struct { const uint8_t *t; size_t nt; uint8_t v, ch; const uint8_t *out; size_t nout; } V_TMPL[] = {")
    L += ["  {tm_in%d, %d, %d, %d, tm_out%d, %d}," % (i, len(t["tmpl"]), t["value"], t["ch"], i, len(t["out"])) for i, t in enumerate(tv)]
    L.append("};")
    for i, s in enumerate(sv):
        arr("sv_out%d" % i, s["out"])
        if "slot" in s: arr("sv_slot%d" % i, s["slot"])
    L.append("static const struct { int index; const uint8_t *slot; uint8_t v; const uint8_t *out; size_t nout; } V_SLOT[] = {")
    L += ["  {%d, %s, %d, sv_out%d, %d}," % (s.get("index", -1), ("sv_slot%d" % i) if "slot" in s else "0",
                                           s["value"], i, len(s["out"])) for i, s in enumerate(sv)]
    L.append("};")
    for i, p in enumerate(pv):
        arr("pd_slot%d" % i, p["slot"]); arr("pd_exp%d" % i, p["exp"])
    L.append("static const struct { const uint8_t *slot; uint16_t mask; const uint8_t *exp; } V_PEDAL[] = {")
    L += ["  {pd_slot%d, 0x%04X, pd_exp%d}," % (i, p["mask"], i) for i, p in enumerate(pv)]
    L.append("};")
    arr("V_GLOBALS", gf)
    arr("V_PRESET", preset_bytes)
    for i, f in enumerate(frames):
        arr("fr%d" % i, f)
    L.append("static const struct { const uint8_t *f; size_t n; } V_FRAMES[] = {")
    L += ["  {fr%d, %d}," % (i, len(f)) for i, f in enumerate(frames)]
    L.append("};\n")
    w("tests/vectors.h", "\n".join(L))


if __name__ == "__main__":
    preset = xps_v3.build()
    pb = R.encode_preset(preset)
    assert R.decode_preset(pb)["name"].startswith("Roland XPS")
    gen_c(); gen_default(pb); gen_js(pb); gen_vectors(preset, pb)
    w("web/profiles/xps10x_tones.json", open(os.path.join(ROOT, "contract/profiles/xps10x_tones.json"), encoding="utf-8").read())
    print("preset: %d bytes, %d chunks, %d slots" % (PRESET_SIZE, N_CHUNKS, N_SLOTS))
