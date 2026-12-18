// Contrato SMK-37 Controller — lado do site. Mesmo comportamento de contract/reference.py.
import { C } from './smk_contract.gen.js';
export { C };

export function crc16(data, crc = 0xFFFF) {
  for (const b of data) {
    crc ^= b << 8;
    for (let i = 0; i < 8; i++) crc = (crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1) & 0xFFFF;
  }
  return crc;
}

export function pack7(raw) {
  const out = [];
  for (let i = 0; i < raw.length; i += 7) {
    const g = raw.slice(i, i + 7);
    out.push(g.reduce((m, b, j) => m | (((b >> 7) & 1) << j), 0), ...g.map(b => b & 0x7F));
  }
  return out;
}

export function unpack7(p) {
  const out = [];
  for (let i = 0; i < p.length; i += 8) {
    const msb = p[i];
    p.slice(i + 1, i + 8).forEach((b, j) => out.push(b | (((msb >> j) & 1) << 7)));
  }
  return out;
}

const T = C.TOKEN;

export function renderTemplate(t, value, ch) {
  const out = [];
  let chk = null;
  value &= 0x7F;
  const data = v => { out.push(v); if (chk !== null) chk += v; };
  for (let i = 0; i < t.length; i++) {
    const b = t[i];
    if (b < 0x80) data(b);
    else if (b === 0xF0 || b === 0xF7) out.push(b);
    else if (b === T.VAL) data(value);
    else if (b === T.VAL_HI4) data((value >> 4) & 0x0F);
    else if (b === T.VAL_LO4) data(value & 0x0F);
    else if (b === T.STATUS_CH) { if (++i >= t.length) throw Error('STATUS_CH sem byte'); out.push((t[i] & 0xF0) | (ch & 0x0F)); }
    else if (b === T.CHK_BEGIN) chk = 0;
    else if (b === T.CHK_ROLAND) { if (chk === null) throw Error('CHK_ROLAND sem CHK_BEGIN'); out.push((128 - (chk % 128)) % 128); chk = null; }
    else if (b === T.RAW) { if (++i >= t.length) throw Error('RAW sem byte'); out.push(t[i]); }
    else throw Error('token inválido ' + b.toString(16));
  }
  return out;
}

const K = C.KIND;

export function renderSlot(s, value, keyCh) {
  const ch = s.ch === C.CH_KEY ? keyCh & 0x0F : s.ch & 0x0F;
  value &= 0x7F;
  switch (s.kind) {
    case K.OFF: return [];
    case K.CC: return [0xB0 | ch, s.param, value];
    case K.NOTE: return value ? [0x90 | ch, s.param, value] : [0x80 | ch, s.param, 0];
    case K.PROGRAM: {
      const o = [];
      if (s.bank_msb !== C.NO_BANK) o.push(0xB0 | ch, 0, s.bank_msb);
      if (s.bank_lsb !== C.NO_BANK) o.push(0xB0 | ch, 0x20, s.bank_lsb);
      return [...o, 0xC0 | ch, s.param];
    }
    case K.PITCHBEND: {
      const v = value <= 64 ? value << 7 : 8192 + Math.floor(((value - 64) * 8191) / 63);
      return [0xE0 | ch, v & 0x7F, (v >> 7) & 0x7F];
    }
    case K.CHAN_PRESSURE: return [0xD0 | ch, value];
    case K.TEMPLATE: return renderTemplate(s.tmpl.slice(0, s.tmpl_len), value, ch);
  }
  throw Error('kind inválido');
}

// ---------- Pedal (mesmas regras de smk_proto.c) ----------
/** Canais do slot: bit n = canal n+1. */
export function slotMask(s, keyCh) {
  const m = s.nsteps === C.MASK_NSTEPS ? s.steps[0] | s.steps[1] << 8 : 0;
  return m || 1 << ((s.ch === C.CH_KEY ? keyCh : s.ch) & 0x0F);
}
/** Valor do EXP para a posição crua 0..127. */
export function pedalExp(s, raw) {
  const [lo, hi] = s.min < s.max ? [s.min, s.max] : [0, 127];
  const v = Math.max(lo, Math.min(hi, s.flags & C.FLAG.INVERT ? 127 - raw : raw)) - lo;
  return Math.floor((v * 127 + ((hi - lo) >> 1)) / (hi - lo));
}

/** Função do pedal: 'sus', 'exp' ou 'other' (desligado ou outra função). Igual a ctl_map_pedal_mode(). */
export function pedalMode(s) {
  if (s.kind !== K.CC || (s.mode !== C.MODE.ABS && s.mode !== C.MODE.MOMENTARY)) return 'other';
  if (s.param === 64) return 'sus';
  return s.mode === C.MODE.ABS && !C.PEDAL_EXP_BAD.includes(s.param) ? 'exp' : 'other';
}
/** Grava os canais no slot: null = o das teclas; um canal só vai em ch, vários na máscara. */
export function setPedalMask(s, mask) {
  const one = mask && !(mask & (mask - 1));
  s.ch = one ? Math.log2(mask) : C.CH_KEY;
  s.nsteps = mask && !one ? C.MASK_NSTEPS : 0;
  s.steps = [...(mask && !one ? [mask & 0xFF, mask >> 8] : [0, 0]), ...Array(C.STEPS_MAX - 2).fill(0)];
}
/** Segue o canal das teclas? */
export const pedalFollows = s => slotMask(s, 0) !== slotMask(s, 1);

// ---------- Preset <-> objeto ----------
export function emptySlot() {
  return { kind: 0, mode: 0, ch: C.CH_KEY, param: 0, min: 0, max: 127, flags: 0,
    bank_msb: C.NO_BANK, bank_lsb: C.NO_BANK, r: 0, g: 0, b: 0, nsteps: 0, tmpl_len: 0,
    steps: Array(C.STEPS_MAX).fill(0), tmpl: Array(C.TMPL_MAX).fill(0) };
}

export function decodeSlot(b) {
  const s = {};
  for (const [name, off, size] of C.SLOT_FIELDS) s[name] = size === 1 ? b[off] : Array.from(b.slice(off, off + size));
  return s;
}

export function encodeSlot(s) {
  const b = new Uint8Array(C.SLOT_SIZE);
  for (const [name, off, size] of C.SLOT_FIELDS) {
    if (size === 1) b[off] = s[name] & 0xFF;
    else b.set(s[name].slice(0, size), off);
  }
  return b;
}

const s8 = v => (v > 127 ? v - 256 : v);

export function decodePreset(bytes) {
  const b = Uint8Array.from(bytes);
  if (String.fromCharCode(...b.slice(0, 4)) !== 'SMKC') throw Error('magic');
  if (b[4] !== C.SCHEMA_VERSION) throw Error('schema ' + b[4]);
  if (crc16(b.slice(0, C.CRC_OFFSET)) !== (b[C.CRC_OFFSET] | (b[C.CRC_OFFSET + 1] << 8))) throw Error('crc');
  const name = String.fromCharCode(...b.slice(6, 6 + C.NAME_MAX)).replace(/\0+$/, '');
  const slots = [];
  for (let i = 0; i < C.N_SLOTS; i++) {
    const o = C.SLOTS_OFFSET + i * C.SLOT_SIZE;
    slots.push(decodeSlot(b.slice(o, o + C.SLOT_SIZE)));
  }
  return { flags: b[5], name, key_ch: b[22], vel_curve: b[23], vel_fixed: b[24],
    octave: s8(b[25]), transpose: s8(b[26]),
    arp_mode: b[27], arp_div: b[28], arp_oct: b[29], arp_gate: b[30], dual: b[31], slots };
}

/** Igual a follow_keys() da firmware: em presets até a 0.9.2, pads, knobs (banco 1) e botões passam a seguir as teclas. */
export function followKeys(p) {
  if (p.flags & C.PRESET_FLAG.CH_FOLLOW) return p;
  const key = p.key_ch & 0x0F, pad = controlIndex('PAD', 0), knob = controlIndex('KNOB', 0), button = controlIndex('BUTTON', 0);
  p.slots.forEach((s, i) => {
    const follows = (i >= pad && i < pad + 32) || (i >= knob && i < knob + 8) || (i >= button && i < button + C.BUTTON_IDS.length);
    if (follows && (s.ch === key || s.ch === C.CH_LEGACY)) s.ch = C.CH_KEY;
  });
  p.flags |= C.PRESET_FLAG.CH_FOLLOW;
  return p;
}

export function encodePreset(p) {
  const b = new Uint8Array(C.PRESET_SIZE);
  b.set(C.MAGIC, 0);
  b[4] = C.SCHEMA_VERSION; b[5] = p.flags ?? 0;
  [...p.name].slice(0, C.NAME_MAX).forEach((ch, i) => { b[6 + i] = ch.charCodeAt(0) & 0x7F; });
  b[22] = p.key_ch; b[23] = p.vel_curve; b[24] = p.vel_fixed;
  b[25] = p.octave & 0xFF; b[26] = p.transpose & 0xFF;
  b[27] = p.arp_mode ?? 0; b[28] = p.arp_div ?? 0; b[29] = p.arp_oct ?? 0; b[30] = p.arp_gate ?? 0;
  b[31] = p.dual ?? 0;
  p.slots.forEach((s, i) => b.set(encodeSlot(s), C.SLOTS_OFFSET + i * C.SLOT_SIZE));
  const c = crc16(b.slice(0, C.CRC_OFFSET));
  b[C.CRC_OFFSET] = c & 0xFF; b[C.CRC_OFFSET + 1] = c >> 8;
  return b;
}

export function controlIndex(name, i = 0) {
  let base = 0;
  for (const [n, count] of C.CONTROLS) {
    if (n === name) { if (i < 0 || i >= count) throw Error(name + ' ' + i); return base + i; }
    base += count;
  }
  throw Error(name);
}

// ---------- Frames ----------
export const frame = (cmd, payload = []) => [0xF0, ...C.SYSEX_ID, cmd, ...payload, 0xF7];

const crcTo7 = c => [(c >> 14) & 3, (c >> 7) & 0x7F, c & 0x7F];

export function chunkFrame(cmd, slot, chunk, presetBytes) {
  const raw = Array.from(presetBytes.slice(chunk * C.CHUNK_SIZE, (chunk + 1) * C.CHUNK_SIZE));
  return frame(cmd, [slot, chunk, C.N_CHUNKS, ...pack7(raw), ...crcTo7(crc16(raw))]);
}

/** Todos os frames para gravar um preset (WRITE ×N, depois STORE). */
export function writePresetFrames(slot, presetBytes, store = true) {
  const f = [];
  for (let c = 0; c < C.N_CHUNKS; c++) f.push(chunkFrame(C.CMD.WRITE, slot, c, presetBytes));
  if (store) f.push(frame(C.CMD.STORE, [slot]));
  return f;
}

export function parseFrame(f) {
  if (f.length < 6 || f[0] !== 0xF0 || f[f.length - 1] !== 0xF7) return null;
  if (f[1] !== C.SYSEX_ID[0] || f[2] !== C.SYSEX_ID[1] || f[3] !== C.SYSEX_ID[2]) return null;
  for (let i = 1; i < f.length - 1; i++) if (f[i] & 0x80) return null;
  return { cmd: f[4], payload: Array.from(f.slice(5, -1)) };
}

export function parseChunk(pl) {
  const [slot, chunk, n] = pl;
  const raw = unpack7(pl.slice(3, -3));
  const crc = (pl.at(-3) << 14) | (pl.at(-2) << 7) | pl.at(-1);
  if (crc16(raw) !== crc) throw Error('BAD_CRC');
  return { slot, chunk, n, raw };
}

// ---------- Configurações do aparelho (valem para todos os presets) ----------
const GLOBAL_KEYS = ['key_ch', 'vel_curve', 'vel_fixed', 'octave', 'transpose', 'arp_mode', 'arp_div', 'arp_oct', 'arp_gate'];
/** Tira as configurações de um preset decodificado. */
export const globalsOf = p => ({ ...Object.fromEntries(GLOBAL_KEYS.map(k => [k, p[k] ?? 0])), pedal: structuredClone(p.slots[controlIndex('PEDAL')]) });
export const encodeGlobals = g => [...GLOBAL_KEYS.map(k => g[k] & 0xFF), ...encodeSlot(g.pedal)];
export function decodeGlobals(raw) {
  const g = Object.fromEntries(GLOBAL_KEYS.map((k, i) => [k, k === 'octave' || k === 'transpose' ? s8(raw[i]) : raw[i]]));
  return { ...g, pedal: decodeSlot(Uint8Array.from(raw.slice(C.GLOBALS_HDR_LEN))) };
}
export function globalsFrame(g, store) {
  const raw = encodeGlobals(g);
  return frame(C.CMD.GLOBALS, [store ? 1 : 0, ...pack7(raw), ...crcTo7(crc16(raw))]);
}
function parseGlobals(pl) {
  const raw = unpack7(pl.slice(1, -3));
  if (raw.length !== C.GLOBALS_SIZE || crc16(raw) !== ((pl.at(-3) << 14) | (pl.at(-2) << 7) | pl.at(-1))) throw Error('BAD_CRC');
  return decodeGlobals(raw);
}

/** Respostas do dispositivo em formato legível. */
export function parseReply(f) {
  const p = parseFrame(f);
  if (!p) return null;
  const { cmd, payload: d } = p;
  if (cmd === C.CMD.ACK) return { type: 'ack', cmd: d[0], err: d[1] };
  if (cmd === C.CMD.IDENTIFY) return { type: 'identify', fw: d.slice(0, 3).join('.'), schema: d[3], slots: d[4], active: d[5], model: d[6] };
  if (cmd === C.CMD.EVENT) return { type: 'event', index: d[0], value: d[1] };
  if (cmd === C.CMD.GLOBALS) return { type: 'globals', globals: parseGlobals(d) };
  if (cmd === C.CMD.READ) return { type: 'chunk', ...parseChunk(d) };
  return { type: 'unknown', cmd, payload: d };
}
