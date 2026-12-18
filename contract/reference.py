"""Implementação de referência do contrato (Python). Gera os vetores de teste."""
from contract import *


# ---------- Utilitários ----------
def crc16(data, crc=0xFFFF):
    """CRC16-CCITT (poly 0x1021, init 0xFFFF, sem reflexão, sem xor final)."""
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return crc


def pack7(data):
    """8->7: a cada 7 bytes, 1 byte com os MSBs (bit i = MSB do byte i) + 7 bytes baixos."""
    out = []
    for i in range(0, len(data), 7):
        grp = data[i:i + 7]
        msb = 0
        for j, b in enumerate(grp):
            msb |= ((b >> 7) & 1) << j
        out.append(msb)
        out.extend(b & 0x7F for b in grp)
    return out


def unpack7(data):
    out = []
    for i in range(0, len(data), 8):
        msb = data[i]
        for j, b in enumerate(data[i + 1:i + 8]):
            out.append(b | (((msb >> j) & 1) << 7))
    return out


def crc_to7(c):
    return [(c >> 14) & 0x03, (c >> 7) & 0x7F, c & 0x7F]


def crc_from7(b):
    return (b[0] << 14) | (b[1] << 7) | b[2]


# ---------- Template ----------
def render_template(tmpl, value, ch):
    out, i, chk = [], 0, None
    while i < len(tmpl):
        t = tmpl[i]
        i += 1
        if t < 0x80 or t in (0xF0, 0xF7):
            out.append(t)
            if chk is not None and t < 0x80:
                chk += t
        elif t == TOKEN["VAL"]:
            out.append(value & 0x7F)
            if chk is not None: chk += value & 0x7F
        elif t == TOKEN["VAL_HI4"]:
            v = (value >> 4) & 0x0F; out.append(v)
            if chk is not None: chk += v
        elif t == TOKEN["VAL_LO4"]:
            v = value & 0x0F; out.append(v)
            if chk is not None: chk += v
        elif t == TOKEN["STATUS_CH"]:
            if i >= len(tmpl): raise ValueError("STATUS_CH sem byte")
            out.append((tmpl[i] & 0xF0) | (ch & 0x0F)); i += 1
        elif t == TOKEN["CHK_BEGIN"]:
            chk = 0
        elif t == TOKEN["CHK_ROLAND"]:
            if chk is None: raise ValueError("CHK_ROLAND sem CHK_BEGIN")
            out.append((128 - chk % 128) % 128); chk = None
        elif t == TOKEN["RAW"]:
            if i >= len(tmpl): raise ValueError("RAW sem byte")
            out.append(tmpl[i]); i += 1
        else:
            raise ValueError("token inválido %02X" % t)
    return out


# ---------- Canais do pedal ----------
def slot_mask(slot, key_ch):
    """Máscara de canais (bit n = canal n+1)."""
    if slot["nsteps"] == MASK_NSTEPS:
        m = slot["steps"][0] | slot["steps"][1] << 8
        if m: return m
    return 1 << (key_ch & 0x0F if slot["ch"] == CH_KEY else slot["ch"] & 0x0F)


def pedal_exp(slot, raw):
    """Posição crua 0..127 -> valor do EXP: polaridade, depois calibração com clamp."""
    v = 127 - raw if slot["flags"] & FLAG["INVERT"] else raw
    lo, hi = (slot["min"], slot["max"]) if slot["min"] < slot["max"] else (0, 127)
    v = max(lo, min(hi, v)) - lo
    return (v * 127 + (hi - lo) // 2) // (hi - lo)


# ---------- Mensagem de um slot ----------
def render_slot(slot, value, key_ch):
    """value já é o valor final 0..127 (o mapper resolve modo/invert/steps)."""
    ch = key_ch if slot["ch"] == CH_KEY else slot["ch"] & 0x0F
    k = slot["kind"]
    if k == KIND["OFF"]:
        return []
    if k == KIND["CC"]:
        return [0xB0 | ch, slot["param"], value]
    if k == KIND["NOTE"]:
        return [0x90 | ch, slot["param"], value] if value else [0x80 | ch, slot["param"], 0]
    if k == KIND["PROGRAM"]:
        out = []
        if slot["bank_msb"] != NO_BANK: out += [0xB0 | ch, 0x00, slot["bank_msb"]]
        if slot["bank_lsb"] != NO_BANK: out += [0xB0 | ch, 0x20, slot["bank_lsb"]]
        return out + [0xC0 | ch, slot["param"]]
    if k == KIND["PITCHBEND"]:
        v14 = value << 7 if value <= 64 else 8192 + ((value - 64) * 8191) // 63
        return [0xE0 | ch, v14 & 0x7F, (v14 >> 7) & 0x7F]
    if k == KIND["CHAN_PRESSURE"]:
        return [0xD0 | ch, value]
    if k == KIND["TEMPLATE"]:
        return render_template(slot["tmpl"][:slot["tmpl_len"]], value, ch)
    raise ValueError("kind")


# ---------- Preset ----------
def empty_slot():
    return dict(kind=0, mode=0, ch=CH_KEY, param=0, min=0, max=127, flags=0,
                bank_msb=NO_BANK, bank_lsb=NO_BANK, r=0, g=0, b=0,
                nsteps=0, tmpl_len=0, steps=[0] * STEPS_MAX, tmpl=[0] * TMPL_MAX)


def encode_slot(s):
    b = bytearray(SLOT_SIZE)
    for name, off, size in SLOT_FIELDS:
        v = s[name]
        if size == 1:
            b[off] = v & 0xFF
        else:
            v = list(v) + [0] * (size - len(v))
            b[off:off + size] = bytes(v[:size])
    return b


def decode_slot(b):
    s = {}
    for name, off, size in SLOT_FIELDS:
        s[name] = b[off] if size == 1 else list(b[off:off + size])
    return s


def encode_preset(p):
    b = bytearray(PRESET_SIZE)
    b[0:4] = MAGIC
    b[4] = SCHEMA_VERSION
    b[5] = p.get("flags", 0)
    name = p["name"].encode("ascii")[:NAME_MAX]
    b[6:6 + len(name)] = name
    b[22] = p["key_ch"]; b[23] = p["vel_curve"]; b[24] = p["vel_fixed"]
    b[25] = p["octave"] & 0xFF; b[26] = p["transpose"] & 0xFF
    b[27] = p.get("arp_mode", 0); b[28] = p.get("arp_div", 0); b[29] = p.get("arp_oct", 0); b[30] = p.get("arp_gate", 0)
    b[31] = p.get("dual", 0)
    for i, s in enumerate(p["slots"]):
        o = SLOTS_OFFSET + i * SLOT_SIZE
        b[o:o + SLOT_SIZE] = encode_slot(s)
    c = crc16(b[:CRC_OFFSET])
    b[CRC_OFFSET] = c & 0xFF; b[CRC_OFFSET + 1] = c >> 8
    return bytes(b)


def decode_preset(b):
    assert b[0:4] == MAGIC and b[4] == SCHEMA_VERSION
    assert crc16(b[:CRC_OFFSET]) == b[CRC_OFFSET] | (b[CRC_OFFSET + 1] << 8)
    s8 = lambda v: v - 256 if v > 127 else v
    return dict(flags=b[5], name=b[6:22].rstrip(b"\0").decode("ascii"),
                key_ch=b[22], vel_curve=b[23], vel_fixed=b[24],
                octave=s8(b[25]), transpose=s8(b[26]),
                arp_mode=b[27], arp_div=b[28], arp_oct=b[29], arp_gate=b[30], dual=b[31],
                slots=[decode_slot(b[SLOTS_OFFSET + i * SLOT_SIZE:SLOTS_OFFSET + (i + 1) * SLOT_SIZE])
                       for i in range(N_SLOTS)])


# ---------- Configurações do aparelho ----------
def globals_of(preset_bytes):
    o = SLOTS_OFFSET + control_index("PEDAL") * SLOT_SIZE
    return list(preset_bytes[GLOBALS_HDR:GLOBALS_HDR + GLOBALS_HDR_LEN]) + list(preset_bytes[o:o + SLOT_SIZE])


def globals_frame(store, raw):
    return frame(CMD["GLOBALS"], [store, *pack7(raw), *crc_to7(crc16(raw))])


def parse_globals(payload):
    raw = unpack7(payload[1:-3])
    if len(raw) != GLOBALS_SIZE or crc_to7(crc16(raw)) != list(payload[-3:]):
        raise ValueError("BAD_CRC")
    return raw


# ---------- Frames SysEx ----------
def frame(cmd, payload):
    return [0xF0, *SYSEX_ID, cmd, *payload, 0xF7]


def chunk_frame(cmd, slot, chunk, preset_bytes):
    raw = list(preset_bytes[chunk * CHUNK_SIZE:(chunk + 1) * CHUNK_SIZE])
    return frame(cmd, [slot, chunk, N_CHUNKS, *pack7(raw), *crc_to7(crc16(raw))])


def parse_frame(f):
    """Retorna (cmd, payload) ou levanta ValueError."""
    if len(f) < 6 or f[0] != 0xF0 or f[-1] != 0xF7 or f[1:4] != SYSEX_ID:
        raise ValueError("não é frame SMK")
    if any(b > 0x7F for b in f[1:-1]):
        raise ValueError("byte >7F no payload")
    return f[4], f[5:-1]


def parse_chunk(payload):
    slot, chunk, n = payload[0:3]
    data, crc = payload[3:-3], crc_from7(payload[-3:])
    raw = unpack7(data)
    if crc16(raw) != crc:
        raise ValueError("BAD_CRC")
    return slot, chunk, n, raw
