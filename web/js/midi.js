// Web MIDI: portas do SMK e do XPS, ponte entre os dois e cliente do protocolo SMK.
import { C, frame, parseReply, writePresetFrames, crc16, globalsFrame } from '../contract/smk_contract.js';

const SMK_HINTS = ['usb-midi', 'smk'];
const XPS_HINTS = ['xps', 'juno'];   // o XPS-10X aparece na USB como "JUNO-D"
const OUR_ID = C.SYSEX_ID;   // 7D 53 4B

const isOurs = d => d.length > 4 && d[0] === 0xF0 && d[1] === OUR_ID[0] && d[2] === OUR_ID[1] && d[3] === OUR_ID[2];

export const ERR_TEXT = {
  [C.ERR.OK]: 'ok', [C.ERR.BAD_CRC]: 'dados corrompidos no caminho', [C.ERR.BAD_SLOT]: 'slot inválido',
  [C.ERR.BAD_SCHEMA]: 'preset de outra versão', [C.ERR.BUSY]: 'SMK ocupado', [C.ERR.BAD_LEN]: 'mensagem incompleta',
  [C.ERR.FLASH]: 'falha na memória do SMK', [C.ERR.BAD_CMD]: 'comando desconhecido pela firmware',
  [C.ERR.INCOMPLETE]: 'faltaram blocos do preset',
};

/** Emissor simples de eventos. */
class Emitter {
  constructor() { this.h = {}; }
  on(name, fn) { (this.h[name] ??= []).push(fn); return () => { this.h[name] = this.h[name].filter(f => f !== fn); }; }
  emit(name, ...a) { for (const fn of this.h[name] ?? []) fn(...a); }
}

export class Rig extends Emitter {
  constructor() {
    super();
    this.access = null;
    this.smkIn = this.smkOut = this.xpsIn = this.xpsOut = null;
    this.bridge = true;          // repassa SMK -> XPS e XPS -> SMK
    this.queue = Promise.resolve();
    this.waiter = null;          // { cmd, resolve, timer }
    this.info = null;            // IDENTIFY do SMK
    this.probe = null;           // 'ok' = respondeu ao IDENTIFY, 'silent' = conectado sem responder, null = não se sabe
  }

  get supported() { return 'requestMIDIAccess' in navigator; }

  async connect() {
    this.access = await navigator.requestMIDIAccess({ sysex: true });
    this.access.onstatechange = () => { this.autoPick(); this.emit('ports'); };
    this.autoPick();
    this.emit('ports');
  }

  ports(kind) {
    if (!this.access) return [];
    return [...(kind === 'in' ? this.access.inputs : this.access.outputs).values()].filter(p => p.state === 'connected');
  }

  find(kind, hints, avoid) {
    return this.ports(kind).find(p => hints.some(h => p.name.toLowerCase().includes(h)) && !(avoid && p.name === avoid?.name)) ?? null;
  }

  autoPick() {
    const keep = (p, kind) => (p && this.ports(kind).some(q => q.id === p.id) ? p : null);
    this.setPorts({
      smkIn: keep(this.smkIn, 'in') ?? this.find('in', SMK_HINTS),
      smkOut: keep(this.smkOut, 'out') ?? this.find('out', SMK_HINTS),
      xpsIn: keep(this.xpsIn, 'in') ?? this.find('in', XPS_HINTS),
      xpsOut: keep(this.xpsOut, 'out') ?? this.find('out', XPS_HINTS),
    });
  }

  setPorts(p) {
    for (const [k, port] of Object.entries(p)) {
      const old = this[k];
      if (old === port) continue;
      if (old && k.endsWith('In')) old.onmidimessage = null;
      this[k] = port;
    }
    if (this.smkIn) this.smkIn.onmidimessage = e => this.fromSmk(e.data);
    if (this.xpsIn) this.xpsIn.onmidimessage = e => this.fromXps(e.data);
    const smkReady = !!(this.smkIn && this.smkOut);
    if (smkReady && !this.info) this.hello();
    if (!smkReady) { this.info = null; this.probe = null; }
    this.emit('state');
  }

  async hello() {
    const { smkIn, smkOut } = this;
    let info = null;
    for (let t = 0; t < 2 && !info; t++) try { info = await this.identify(); } catch { /* tenta de novo */ }
    if (smkIn !== this.smkIn || smkOut !== this.smkOut) return;   // a porta mudou enquanto esperava
    this.info = info;
    this.probe = info ? 'ok' : 'silent';
    // EVENTs alimentam o monitor e o learn do editor. Sem eles, a firmware ainda é a nossa.
    if (info) try { await this.learn(true); } catch { /* versão antiga */ }
    this.emit('state');
  }

  // ---------- tráfego ----------
  fromSmk(d) {
    if (isOurs(d)) {
      const r = parseReply(Array.from(d));
      if (!r) return;
      if (r.type === 'event') { this.emit('event', r.index, r.value); return; }
      const w = this.waiter;
      const want = w && (r.type === 'ack' ? r.cmd === w.cmd : (r.type === 'identify' && w.cmd === C.CMD.IDENTIFY) ||
                                                              (r.type === 'chunk' && w.cmd === C.CMD.READ) ||
                                                              (r.type === 'globals' && w.cmd === C.CMD.GLOBALS));
      if (want) { clearTimeout(w.timer); this.waiter = null; w.resolve(r); }
      return;
    }
    if (d[0] === 0xFE) return;
    this.emit('smk', d);
    if (this.bridge && this.xpsOut) { this.xpsOut.send(d); this.emit('xps-in', d, 'smk'); }
  }

  fromXps(d) {
    if (d[0] === 0xFE) return;
    if (d[0] !== 0xF8) this.emit('xps', d);
    else this.emit('clock');
    // o SMK precisa das respostas Roland (learn), do clock (arp) e das trocas de tone (learn sem resposta)
    if (this.bridge && this.smkOut) this.smkOut.send(d);
  }

  sendXps(bytes, origin = 'site') {
    if (!this.xpsOut) throw Error('XPS não conectado');
    this.xpsOut.send(bytes);
    this.emit('xps-in', Uint8Array.from(bytes), origin);
  }

  // ---------- protocolo SMK (uma requisição por vez) ----------
  request(f, cmd, timeout = 1500) {
    const run = () => new Promise((resolve, reject) => {
      if (!this.smkOut) { reject(Error('SMK não conectado')); return; }
      const timer = setTimeout(() => { this.waiter = null; reject(Error('o SMK não respondeu')); }, timeout);
      this.waiter = { cmd, resolve, timer };
      this.smkOut.send(f);
    });
    const p = this.queue.then(run, run);
    this.queue = p.catch(() => {});
    return p;
  }

  async ack(f, cmd, timeout) {
    const r = await this.request(f, cmd, timeout);
    if (r.type !== 'ack') throw Error('resposta inesperada');
    if (r.err !== C.ERR.OK) throw Error(ERR_TEXT[r.err] ?? 'erro ' + r.err);
  }

  async identify() {
    const r = await this.request(frame(C.CMD.IDENTIFY), C.CMD.IDENTIFY);
    if (r.type !== 'identify') throw Error('resposta inesperada');
    return r;
  }

  learn(on) { return this.ack(frame(C.CMD.LEARN, [on ? 1 : 0]), C.CMD.LEARN); }
  select(slot) { return this.ack(frame(C.CMD.SELECT, [slot]), C.CMD.SELECT); }

  /** Configurações do aparelho, que valem para todos os presets (firmware 0.10.0 em diante). */
  async readGlobals() {
    const r = await this.request(frame(C.CMD.GLOBALS), C.CMD.GLOBALS);
    if (r.type !== 'globals') throw Error(ERR_TEXT[r.err] ?? 'resposta inesperada');
    return r.globals;
  }
  writeGlobals(g, { live = false } = {}) { return this.ack(globalsFrame(g, !live), C.CMD.GLOBALS, 5000); }

  /** Bytes do preset no slot (0x7F = o que está ativo na RAM), ou null se estiver vazio. */
  async read(slot, progress) {
    const b = new Uint8Array(C.PRESET_SIZE);
    for (let c = 0; c < C.N_CHUNKS; c++) {
      let r = null;
      for (let t = 0; t < 3 && !r; t++) {
        try {
          const x = await this.request(frame(C.CMD.READ, [slot, c]), C.CMD.READ);
          if (x.type === 'chunk') r = x;
          else if (x.type === 'ack') throw Error(ERR_TEXT[x.err]);
        } catch (e) { if (t === 2) throw e; }
      }
      b.set(r.raw.slice(0, Math.min(r.raw.length, C.PRESET_SIZE - c * C.CHUNK_SIZE)), c * C.CHUNK_SIZE);
      progress?.((c + 1) / C.N_CHUNKS);
    }
    const ok = String.fromCharCode(...b.slice(0, 4)) === 'SMKC' && b[4] === C.SCHEMA_VERSION &&
      crc16(b.slice(0, C.CRC_OFFSET)) === (b[C.CRC_OFFSET] | (b[C.CRC_OFFSET + 1] << 8));
    return ok ? b : null;
  }

  /** Grava (store) ou só aplica na hora sem gravar (live). */
  async write(slot, bytes, { live = false, progress } = {}) {
    const frames = writePresetFrames(slot, bytes, false);
    for (let i = 0; i < frames.length; i++) {
      for (let t = 0; t < 3; t++) {
        try { await this.ack(frames[i], C.CMD.WRITE); break; } catch (e) { if (t === 2) throw e; }
      }
      progress?.((i + 1) / (frames.length + 1));
    }
    await this.ack(frame(live ? C.CMD.LIVE : C.CMD.STORE, [slot]), live ? C.CMD.LIVE : C.CMD.STORE, 5000);
    progress?.(1);
  }
}

// ---------- XPS-10X (Roland DT1/RQ1) ----------
export const XPS_ID = [0x41, 0x10, 0x01, 0x06, 0x09];
export const rolandSum = bytes => (128 - (bytes.reduce((a, b) => a + b, 0) % 128)) % 128;
export const dt1 = (addr, data) => [0xF0, ...XPS_ID, 0x12, ...addr, ...data, rolandSum([...addr, ...data]), 0xF7];
export const rq1 = (addr, size) => [0xF0, ...XPS_ID, 0x11, ...addr, ...size, rolandSum([...addr, ...size]), 0xF7];
export const XPS_ADDR = {
  delay: [0x00, 0x00, 0x02, 0x02],
  reverb: [0x00, 0x00, 0x03, 0x02],
  part: p => [0x01, 0x00, p, 0x00],         // Scene Part (1..8)
};
