// SMK > XPS-10X/60: conexão, palco ao vivo, monitor, editor de preset, slots e teste do XPS.
import { C, decodePreset, encodePreset, emptySlot, followKeys, slotMask, pedalMode, pedalFollows, setPedalMask, globalsOf, encodeGlobals, decodeGlobals } from '../contract/smk_contract.js';
import { Rig, dt1, rq1, XPS_ADDR } from './midi.js';
import { SmkDrawing, XpsDrawing, SMK_BUTTONS } from './instruments.js';
import { loadPublished, firmwareNotice, compareVersions } from './firmware.js';
import { mergePreset, mergeSettings } from './merge.js';
import { loadTones, toneBrowser } from './tonebrowser.js';
import { MODELS, toneCode, parseToneCode, ccName, CC_NAMES, PARTS, noteName, describe, hex } from './xps.js';

const $ = s => document.querySelector(s);
const h = (tag, attrs = {}, ...kids) => {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (k === 'class') e.className = v;
    else if (k.startsWith('on')) e.addEventListener(k.slice(2), v);
    else if (v === true) e.setAttribute(k, '');
    else if (v !== false && v != null) e.setAttribute(k, v);
  }
  for (const k of kids.flat()) if (k != null) e.append(k);
  return e;
};

const rig = new Rig();
const smk = new SmkDrawing($('#smk'));
const xps = new XpsDrawing($('#xps'));
const K = C.KIND, M = C.MODE;
const IDX = { KNOB: 0, FADER: 16, PAD: 24, PITCH: 56, MOD: 57, PEDAL: 58, PRESSURE: 59, BUTTON: 60 };
const ARP_MODES = ['UP', 'DOWN', 'UP&DOWN', 'RANDOM', 'Ordem tocada'];
const ARP_DIVS = ['1/4', '1/8', '1/8T', '1/16', '1/16T', '1/32'];
const CURVES = ['Normal', 'Leve', 'Pesado', 'Fixa'];   // leve: toque leve soa mais; pesado: pede mais força
const CODE_HELP = 'Código no formato B0001 a D0256. No XPS-60, também A0001 a A0026.';
let tdata = { model: 'xps10x', tones: [], suggestions: [], byId: new Map(), cats: [] };   // lista oficial + sugestões

// ---------- avisos ----------
let toastTimer;
function toast(text, bad = false) {
  const t = $('#toast');
  t.textContent = text; t.classList.toggle('bad', bad); t.classList.add('show');
  clearTimeout(toastTimer); toastTimer = setTimeout(() => t.classList.remove('show'), bad ? 5000 : 2600);
}
const fail = e => toast(e.message ?? String(e), true);
async function busy(btn, fn) {
  const label = btn?.textContent;
  if (btn) { btn.disabled = true; }
  try { return await fn(); } catch (e) { fail(e); } finally { if (btn) { btn.disabled = false; btn.textContent = label; } }
}

// ---------- presets em memória ----------
const decodeBytes = b => followKeys(decodePreset(Array.from(b)));
function minimalPreset() {
  const slots = Array.from({ length: C.N_SLOTS }, emptySlot);
  slots[IDX.PITCH].kind = K.PITCHBEND;
  Object.assign(slots[IDX.MOD], { kind: K.CC, param: 1 });
  Object.assign(slots[IDX.PEDAL], { kind: K.CC, param: 64, mode: M.MOMENTARY });
  return { flags: C.PRESET_FLAG.CH_FOLLOW, name: 'MINIMO', key_ch: 0, vel_curve: 0, vel_fixed: 100, octave: 0, transpose: 0,
    arp_mode: 0, arp_div: 0, arp_oct: 0, arp_gate: 0, dual: 0, slots };
}
const factoryPreset = () => decodeBytes(C.DEFAULT_PRESET);
/** Canais que o SMK oferece (1-7 e 10, as partes do XPS). Um canal antigo fora da lista continua aparecendo até ser trocado. */
const channelList = cur => (C.CH_ALLOWED.includes(cur) ? C.CH_ALLOWED : [...C.CH_ALLOWED, cur].sort((a, b) => a - b));
const clone = o => structuredClone(o);
/** Lê o slot da memória do SMK agora. A cópia do site pode ser de antes de um learn. */
async function freshSlot(i, progress) {
  const b = await rig.read(i, progress);
  return (slotCache[i] = b ? decodeBytes(b) : null);
}

// ---------- configurações do SMK (iguais para todos os presets) ----------
const settings = {
  data: globalsOf(factoryPreset()), base: null, dirty: false,     // base = o que o SMK tinha na última leitura
  get supported() { return !!rig.info && compareVersions(rig.info.fw, '0.10.0') >= 0; },
  /** Traz do SMK, sem perder o que foi mudado aqui e ainda não foi salvo. */
  async pull() {
    if (!this.supported) return;
    const now = await rig.readGlobals();
    this.data = this.dirty && this.base ? mergeSettings(this.base, this.data, now) : clone(now);
    this.base = now;
    editor.renderSettings();
    if (editor.sel?.kind === 'pedal') editor.renderControl();
  },
  async store() {
    if (!this.supported) throw Error('Atualize a firmware do SMK para a 0.10.0 para salvar as configurações por aqui.');
    await this.pull();
    await rig.writeGlobals(this.data);
    this.base = clone(this.data); this.dirty = false;
  },
};

// ---------- estado ao vivo (palco) ----------
const live = { preset: null, banks: { knob: 0, fader: 0, pad: 0 }, pad: -1, bankSel: {}, ccBank: {}, lastPhysical: null, clocks: [] };

function paintPads() {
  for (let i = 0; i < 16; i++) {
    const s = live.preset?.slots[IDX.PAD + live.banks.pad * 16 + i];
    smk.setPad(i, s && s.kind !== K.OFF ? [s.r, s.g, s.b] : null, i === live.pad);
  }
  smk.setButton(0, live.banks.knob); smk.setButton(1, live.banks.fader); smk.setButton(15, live.banks.pad);
}

async function loadLivePreset() {
  if (!rig.info) return;
  try { const b = await rig.read(0x7F); live.preset = b ? decodeBytes(b) : null; } catch { live.preset = null; }
  paintPads();
  smk.setScreen(live.preset?.name ?? 'SMK', `FW ${rig.info?.fw ?? ''}`);
}

function onEvent(idx, value) {
  const now = performance.now();
  if (idx === C.EVENT_KEY) { smk.hitKey(48 + value); return log('smk', `Tecla ${value + 1}`, ''); }
  if (idx >= C.EVENT_BUTTON_BASE && idx < C.EVENT_BUTTON_BASE + 18) {
    const id = idx - C.EVENT_BUTTON_BASE;
    if (value) { smk.pressButton(id); live.lastPhysical = { id, t: now }; }
    if (editor.learning && value) editor.pick('button', id);
    return;
  }
  if (idx < IDX.FADER) {
    live.banks.knob = idx >> 3; smk.setKnob(idx & 7, value);
    if (editor.learning) editor.pick('knob', idx & 7, idx >> 3);
  } else if (idx < IDX.PAD) {
    const f = idx - IDX.FADER; live.banks.fader = f >> 2; smk.setFader(f & 3, value);
    if (editor.learning) editor.pick('fader', f & 3, f >> 2);
  } else if (idx < IDX.PITCH) {
    const p = idx - IDX.PAD; live.banks.pad = p >> 4; smk.hitPad(p & 15);
    if (live.preset?.slots[idx]?.kind === K.PROGRAM) live.pad = p & 15;
    paintPads();
    if (editor.learning) editor.pick('pad', p & 15, p >> 4);
  } else if (idx === IDX.PITCH || idx === IDX.MOD) {
    smk.setWheel(idx - IDX.PITCH, value);
    if (editor.learning) editor.pick(idx === IDX.PITCH ? 'pitch' : 'mod', 0);
  } else if (idx === IDX.PEDAL) {
    if (editor.learning) editor.pick('pedal', 0);
  }
  paintPads();
}

// ---------- palco: o que chega ao XPS ----------
function spark(dir) {
  const s = document.querySelector(`.spark.${dir}`);
  s.classList.remove('go'); void s.offsetWidth; s.classList.add('go');
}

function onXpsIn(d) {
  const st = d[0] & 0xF0, ch = d[0] & 0x0F;
  if (st === 0x90 && d[2]) xps.note(d[1], true);
  else if (st === 0x80 || st === 0x90) xps.note(d[1], false);
  else if (st === 0xB0 && (d[1] === 0 || d[1] === 32)) (live.ccBank[ch] ??= {})[d[1] ? 'lsb' : 'msb'] = d[2];
  else if (st === 0xB0 && (d[1] === 123 || d[1] === 120)) xps.allOff();
  else if (st === 0xB0 && d[1] === 7) { const i = PARTS.indexOf(ch + 1); if (i >= 0) xps.setSlider(i, d[2]); }
  if (st === 0xC0) {
    const b = live.ccBank[ch] ?? {}, code = toneCode(b.msb, b.lsb, d[1]);
    const t = tdata.byId.get(code);
    xps.setDisplay(t?.name ?? code ?? `PC ${d[1]}`, `Parte ${ch + 1}${code ? '  ' + code : ''}`);
    xps.flashTone(d[1]);
    return;
  }
  const x = describe(d);
  if (x.kind !== 'note' && x.kind !== 'off' && x.kind !== 'bank') xps.setDisplay(x.text, x.part ? `Parte ${x.part}` : '');
}

// ---------- monitor ----------
const logEl = $('#log');
function log(who, text, raw) {
  logEl.querySelector('.empty')?.remove();
  const t = new Date();
  const li = h('li', {},
    h('span', { class: 't' }, t.toLocaleTimeString('pt-BR', { hour12: false }).slice(0, 8)),
    h('span', { class: `who ${who}` }, who === 'smk' ? 'SMK' : who === 'xps' ? 'XPS' : 'Site'),
    h('span', {}, text), h('span', { class: 'raw' }, raw));
  logEl.prepend(li);
  while (logEl.children.length > 200) logEl.lastChild.remove();
}
function logEmpty() { logEl.replaceChildren(h('li', { class: 'empty' }, 'Mexa em qualquer controle do SMK ou toque no XPS: as mensagens aparecem aqui.')); }
logEmpty();
$('#log-clear').onclick = logEmpty;

function describeLine(d) {
  const x = describe(d);
  return x.part ? `${x.text}, parte ${x.part}` : x.text;
}

// ---------- conexão e portas ----------
function renderPorts() {
  const fill = (sel, kind, cur) => {
    sel.replaceChildren(h('option', { value: '' }, '(nenhuma)'), ...rig.ports(kind).map(p => h('option', { value: p.id, selected: cur?.id === p.id }, p.name)));
  };
  fill($('#p-smk-in'), 'in', rig.smkIn); fill($('#p-smk-out'), 'out', rig.smkOut);
  fill($('#p-xps-in'), 'in', rig.xpsIn); fill($('#p-xps-out'), 'out', rig.xpsOut);
}
for (const [sel, key, kind] of [['#p-smk-in', 'smkIn', 'in'], ['#p-smk-out', 'smkOut', 'out'], ['#p-xps-in', 'xpsIn', 'in'], ['#p-xps-out', 'xpsOut', 'out']])
  $(sel).onchange = e => rig.setPorts({ [key]: rig.ports(kind).find(p => p.id === e.target.value) ?? null });
$('#bridge').onchange = e => { rig.bridge = e.target.checked; renderFacts(); };

function renderFacts() {
  const bpm = live.clocks.length > 12 ? Math.round(60000 / (24 * (live.clocks.at(-1) - live.clocks[0]) / (live.clocks.length - 1))) : null;
  const facts = [
    ['Firmware', rig.info ? `${rig.info.fw} (schema ${rig.info.schema})` : '—'],
    ['Preset ativo', rig.info ? (rig.info.active < C.PRESET_SLOTS ? `${rig.info.active + 1}${live.preset ? ' · ' + live.preset.name : ''}` : 'padrão da firmware') : '—'],
    ['Clock do XPS', bpm ? `${bpm} BPM` : 'sem clock'],
    ['Ponte', rig.bridge ? 'ligada' : 'desligada'],
  ];
  $('#facts').replaceChildren(...facts.flatMap(([k, v]) => [h('dt', {}, k), h('dd', {}, v)]));
}
let factsTimer = null;

// ---------- aviso de firmware ----------
let published = null;   // gravar/firmware.json
function renderFirmwareNotice() {
  if (!rig.supported) return;   // o aviso de navegador sem Web MIDI tem prioridade
  const n = $('#notice'), x = firmwareNotice(rig.probe, rig.info, published);
  n.hidden = !x;
  n.classList.toggle('update', rig.probe === 'ok');
  if (!x) { n.replaceChildren(); return; }
  n.replaceChildren(h('p', {}, x.text), ...(x.action ? [h('div', { class: 'notice-actions' },
    rig.info ? h('button', { onclick: () => showTab($('#t-slots')) }, 'Ir para o backup') : null,
    h('a', { class: 'button primary', href: 'gravar/', 'data-track': 'ir-para-gravar', 'data-track-label': 'aviso' }, x.action))] : []));
}

function renderState() {
  const smkOn = !!rig.info, xpsOn = !!(rig.xpsIn && rig.xpsOut);
  $('#link-smk').classList.toggle('on', smkOn);
  $('#link-xps').classList.toggle('on', xpsOn);
  $('#smk-caption').textContent = smkOn ? `firmware ${rig.info.fw}` : rig.smkIn ? 'sem resposta da firmware SMK Controller' : 'desconectado';
  $('#xps-caption').textContent = xpsOn ? 'conectado' : 'desconectado';
  $('#connect').textContent = rig.access ? 'Reconectar' : 'Conectar';
  document.querySelectorAll('[data-needs="smk"]').forEach(b => { b.disabled = !smkOn; });
  document.querySelectorAll('[data-needs="xps"]').forEach(b => { b.disabled = !xpsOn; });
  renderFacts();
  renderFirmwareNotice();
}

rig.on('ports', renderPorts);
let pulledOnce = false;
rig.on('state', () => {
  renderState();
  if (!rig.info) return;
  editor.sources();
  if (!pulledOnce && !editor.dirty) { pulledOnce = true; editor.pull(null).then(renderFacts); }
  else loadLivePreset().then(renderFacts);
});
rig.on('event', onEvent);
rig.on('smk', d => { spark('to-xps'); log('smk', describeLine(d), hex(d)); });
rig.on('xps', d => {
  spark('to-smk'); log('xps', describeLine(d), hex(d));
  xpsPanel.reply(d);
});
rig.on('xps-in', (d, origin) => { onXpsIn(d); if (origin === 'site') log('site', describeLine(d), hex(d)); });
rig.on('clock', () => {
  live.clocks.push(performance.now()); if (live.clocks.length > 49) live.clocks.shift();
  if (!factsTimer) factsTimer = setTimeout(() => { factsTimer = null; renderFacts(); }, 1000);
});

$('#connect').onclick = () => busy($('#connect'), async () => {
  if (!rig.supported) throw Error('Este navegador não tem Web MIDI. Use o Chrome ou o Edge no computador.');
  try { await rig.connect(); } catch (e) {
    throw Error(e.name === 'SecurityError' || e.name === 'NotAllowedError'
      ? 'O navegador bloqueou o acesso MIDI. Clique no cadeado da barra de endereço e permita "Dispositivos MIDI".' : e.message);
  }
  if (!rig.smkIn) toast('Conectado. Não achei o SMK: escolha a porta dele na aba Monitor.');
  else toast('Conectado');
});

// ---------- abas ----------
const tabs = [...document.querySelectorAll('[role="tab"]')];
function showTab(btn) {
  tabs.forEach(b => { const on = b === btn; b.setAttribute('aria-selected', on); $('#' + b.getAttribute('aria-controls')).hidden = !on; });
}
tabs.forEach((b, i) => {
  b.onclick = () => showTab(b);
  b.onkeydown = e => {
    const d = e.key === 'ArrowRight' ? 1 : e.key === 'ArrowLeft' ? -1 : 0;
    if (d) { const n = tabs[(i + d + tabs.length) % tabs.length]; n.focus(); showTab(n); }
  };
});

// ---------- editor ----------
const FIXED = {
  0: 'Toque troca o banco dos knobs. Segurado, vira SHIFT (com pad 1 a 8 troca o preset; com ARP liga o hold).',
  1: 'Troca o banco dos faders.', 2: 'Preset anterior.', 3: 'Próximo preset.', 4: 'Oitava abaixo.', 5: 'Oitava acima.',
  10: 'Abre o menu de configurações do SMK (canal, velocity, arpejador, Bluetooth ao ligar, calibração das rodas).',
  11: 'Liga e desliga o Bluetooth MIDI. Com KNOB BANK segurado, apaga os pareamentos MIDI.', 12: 'Sem função nesta versão.', 15: 'Troca o banco dos pads.', 16: 'Play/Stop do XPS.',
  17: 'Learn de tone: aperte, depois toque um pad, e o tone atual da parte das teclas é gravado nele.',
};

const editor = {
  preset: factoryPreset(), slot: null, base: null, sel: null, learning: false, toneSearch: {}, banks: { knob: 0, fader: 0, pad: 0 },

  sources() {
    const sel = $('#ed-source'), cur = sel.value;
    const opts = [h('option', { value: 'factory' }, 'Novo a partir do preset padrão'), h('option', { value: 'minimal' }, 'Novo, só teclas e rodas')];
    if (rig.info) {
      opts.unshift(h('option', { value: 'active' }, 'O que está ativo no SMK'));
      for (let i = 0; i < C.PRESET_SLOTS; i++) opts.push(h('option', { value: String(i) }, `Slot ${i + 1}${slotCache[i] ? ' · ' + slotCache[i].name : ''}`));
    }
    sel.replaceChildren(...opts);
    if ([...sel.options].some(o => o.value === cur)) sel.value = cur;
  },

  /** Traz para o editor o preset que está tocando no SMK agora (inclui mudanças ainda não salvas). */
  async pull(btn) {
    await busy(btn, async () => {
      rig.info = await rig.identify();
      const b = await rig.read(0x7F, p => { if (btn) btn.textContent = `Lendo ${Math.round(p * 100)}%`; });
      if (!b) throw Error('O SMK está sem preset ativo válido.');
      this.preset = decodeBytes(b);
      this.slot = rig.info.active < C.PRESET_SLOTS ? rig.info.active : null;
      this.base = this.slot == null ? null : clone(await freshSlot(this.slot));     // o que está gravado, para comparar ao salvar
      this.dirty = false;
      await settings.pull();
      live.preset = clone(this.preset); paintPads();
      smk.setScreen(this.preset.name, `FW ${rig.info.fw}`);
      if ([...$('#ed-source').options].some(o => o.value === 'active')) $('#ed-source').value = 'active';
      this.renderHeader(); this.renderControl(); renderState();
      toast(`Do SMK: ${this.preset.name}${this.slot != null ? ` (slot ${this.slot + 1})` : ''}`);
    });
  },

  open(slot, p) { this.preset = clone(p); this.base = clone(p); this.slot = slot; this.dirty = false; },

  /** Junta ao editor o que foi gravado no SMK depois que o preset foi aberto aqui (learn). Devolve os controles mudados nos dois lados. */
  async catchUp(slot) {
    if (slot !== this.slot || !this.base) return [];
    const device = await freshSlot(slot);
    if (!device) return [];
    const { preset, conflicts } = mergePreset(this.base, this.preset, device, [IDX.PEDAL]);
    const changed = JSON.stringify(preset) !== JSON.stringify(this.preset);
    Object.assign(this.preset, preset);        // o mesmo objeto: os campos na tela escrevem nele
    if (changed) { this.renderHeader(); this.renderControl(); }
    return conflicts.map(i => ({ i, device: device.slots[i] }));
  },

  /** Grava no slot. No slot que está aberto, primeiro junta o que o SMK mudou; controle mudado nos dois lados: o usuário escolhe. */
  async store(slot, progress) {
    for (const { i, device } of await this.catchUp(slot)) {
      if (confirm(`${slotName(i)} mudou no SMK e aqui no editor. Ficar com o do SMK?\n\nOK = o do SMK. Cancelar = o do editor.`)) this.preset.slots[i] = clone(device);
    }
    await rig.write(slot, encodePreset(this.preset), { progress });
    slotCache[slot] = clone(this.preset);
    Object.assign(this, { slot, base: clone(this.preset), dirty: false });
    this.renderControl();
  },

  async load(btn) {
    const v = $('#ed-source').value;
    if (v === 'active') return this.pull(btn);
    await busy(btn, async () => {
      if (v === 'factory') { this.preset = factoryPreset(); this.slot = this.base = null; }
      else if (v === 'minimal') { this.preset = minimalPreset(); this.slot = this.base = null; }
      else {
        const p = await freshSlot(Number(v), x => { btn.textContent = `Lendo ${Math.round(x * 100)}%`; });
        if (!p) throw Error('Esse slot está vazio.');
        this.open(Number(v), p);
      }
      this.dirty = false;
      this.renderHeader(); this.renderControl();
      toast(`Aberto: ${this.preset.name}`);
    });
  },

  index(sel = this.sel) {
    if (!sel) return -1;
    const b = sel.bank ?? 0;
    switch (sel.kind) {
      case 'knob': return IDX.KNOB + b * 8 + sel.id;
      case 'fader': return IDX.FADER + b * 4 + sel.id;
      case 'pad': return IDX.PAD + b * 16 + sel.id;
      case 'pitch': return IDX.PITCH;
      case 'mod': return IDX.MOD;
      case 'pedal': return IDX.PEDAL;
      case 'pressure': return IDX.PRESSURE;
      case 'button': { const n = C.BUTTON_IDS.indexOf(sel.id); return n < 0 ? -1 : IDX.BUTTON + n; }
    }
    return -1;
  },

  pick(kind, id, bank) {
    if (bank != null && kind in this.banks) this.banks[kind] = bank;
    this.sel = { kind, id, bank: this.banks[kind] ?? 0 };
    this.learning = false; $('#ed-learn').setAttribute('aria-pressed', 'false');
    smk.select(kind === 'pressure' || kind === 'pedal' ? '' : kind, id);
    if ($('#tab-editor').hidden) showTab($('#t-editor'));
    this.renderControl();
  },

  title() {
    const s = this.sel;
    const names = { knob: 'Knob', fader: 'Fader', pad: 'Pad', pitch: 'Pitch bend', mod: 'Modulação', pedal: 'Pedal', pressure: 'Pressão dos pads' };
    if (!s) return 'Escolha um controle';
    if (s.kind === 'button') return `Botão ${SMK_BUTTONS[s.id]}`;
    return `${names[s.kind]}${['knob', 'fader', 'pad'].includes(s.kind) ? ` ${s.id + 1}` : ''}`;
  },

  renderHeader() {
    const p = this.preset;
    const f = $('#ed-header');
    f.replaceChildren(
      h('label', { class: 'wide' }, 'Nome',
        h('input', { value: p.name, maxlength: C.NAME_MAX, onchange: e => { p.name = e.target.value.toUpperCase().replace(/[^\x20-\x7E]/g, '').slice(0, C.NAME_MAX); e.target.value = p.name; } })),
      h('label', { class: 'check wide' }, h('input', { type: 'checkbox', checked: !!(p.flags & 1), onchange: e => { p.flags = e.target.checked ? p.flags | 1 : p.flags & ~1; } }), 'Abrir este preset ao ligar o SMK'),
      ...this.dualFields(p),
    );
    this.renderSettings();
  },

  /** Dual do preset: as teclas tocam também em outra parte (byte dual: bit 7 ligado, bit 6 canal escolhido, bits 0-3 canal). */
  dualFields(p) {
    const ch = (p.dual ?? 0) & C.DUAL_SET ? p.dual & 15 : C.DUAL_DEFAULT_CH, on = !!((p.dual ?? 0) & C.DUAL_ON);
    const set = (o, c) => { p.dual = (o ? C.DUAL_ON : 0) | C.DUAL_SET | c; this.renderHeader(); };
    const key = settings.data ? settings.data.key_ch & 15 : -1;
    const list = channelList(ch);
    return [
      h('label', { class: 'check' }, h('input', { type: 'checkbox', checked: on, onchange: e => set(e.target.checked, ch) }), 'Dual: as teclas tocam também em outra parte'),
      h('label', {}, 'Parte do dual',
        h('select', { disabled: !on, onchange: e => set(on, list[Number(e.target.value)]) },
          list.map((c, i) => h('option', { value: i, selected: c === ch }, `Parte ${c + 1}${c === key ? ' (= teclas: desliga o dual)' : ''}`)))),
      on ? h('p', { class: 'wide' }, 'Teclas, pitch, modulação, sustain e arpejo vão para as duas partes. Pads, knobs e o learn ficam na parte das teclas. Precisa da firmware 0.11.0.') : null,
    ].filter(Boolean);
  },

  /** Configurações do SMK: as mesmas em todos os presets. */
  renderSettings() {
    const p = settings.data;
    const f = $('#ed-settings');
    const num = (label, key, min, max, opts = {}) => h('label', {}, label,
      h('input', { type: 'number', min, max, value: opts.get ? opts.get() : p[key], onchange: e => { const v = Math.max(min, Math.min(max, Number(e.target.value) || 0)); opts.set ? opts.set(v) : (p[key] = v); } }));
    const choose = (label, list, get, set) => h('label', {}, label,
      h('select', { onchange: e => set(Number(e.target.value)) }, list.map((t, i) => h('option', { value: i, selected: get() === i }, t))));
    const pedal = { sus: 'SUS', exp: 'EXP', other: p.pedal.kind === K.OFF ? 'desligado' : 'outra função' }[pedalMode(p.pedal)];
    f.replaceChildren(...[
      rig.info && !settings.supported ? h('p', { class: 'wide' }, 'Para mudar por aqui, atualize o SMK para a 0.10.0. Na firmware atual, use o menu GLOBAL.') : null,
      (list => choose('Canal das teclas', list.map(c => `Canal ${c + 1} (parte ${c + 1})`), () => list.indexOf(p.key_ch & 15),
        v => { p.key_ch = list[v]; }))(channelList(p.key_ch & 15)),
      choose('Velocity', CURVES, () => Math.min(p.vel_curve, 3), v => { p.vel_curve = v; this.renderSettings(); }),
      p.vel_curve === 3 ? num('Velocity fixa', 'vel_fixed', 1, 127) : null,
      num('Oitava', 'octave', -3, 3), num('Transpose', 'transpose', -12, 12),
      h('fieldset', {}, h('legend', {}, 'Pedal'),
        h('button', { type: 'button', class: 'wide', onclick: () => this.pick('pedal', 0) }, `Configurar o pedal (${pedal})`),
        h('label', { class: 'check wide' }, h('input', { type: 'checkbox', checked: !!(p.pedal.flags & C.FLAG.SUS_XPS), onchange: e => {
          p.pedal.flags = e.target.checked ? p.pedal.flags | C.FLAG.SUS_XPS : p.pedal.flags & ~C.FLAG.SUS_XPS;
        } }), 'Sus XPS: o pedal ligado no XPS sustenta as teclas do SMK')),
      h('fieldset', {}, h('legend', {}, 'Arpejador'),
        choose('Modo', ARP_MODES, () => (p.arp_mode < 5 ? p.arp_mode : 0), v => { p.arp_mode = v; }),
        choose('Nota', ARP_DIVS, () => (p.arp_div < 6 ? (p.arp_div + 3) % 6 : 3), v => { p.arp_div = (v + 3) % 6; }),
        choose('Oitavas', ['1', '2', '3', '4'], () => (p.arp_oct < 4 ? p.arp_oct : 0), v => { p.arp_oct = v; }),
        num('Gate %', 'arp_gate', 10, 100, { get: () => p.arp_gate || 75, set: v => { p.arp_gate = v; } }),
        h('p', { class: 'wide' }, 'O arpejo segue o clock do XPS. No SMK: ARP liga, KNOB BANK + ARP liga o hold.')),
    ].filter(Boolean));
  },

  /** Os 16 pads do banco em edição: mostra a organização do preset e escolhe o pad com um clique. */
  renderPads() {
    const s = this.sel, el = $('#ed-pads');
    if (!s || s.kind !== 'pad') { el.replaceChildren(); return; }
    el.replaceChildren(...Array.from({ length: 16 }, (_, i) => {
      const slot = this.preset.slots[IDX.PAD + s.bank * 16 + i];
      const on = i === s.id, lit = slot.kind !== K.OFF && (slot.r | slot.g | slot.b);
      let label = 'vazio';
      if (slot.kind === K.PROGRAM) {
        label = String.fromCharCode(...slot.tmpl.slice(0, Math.min(slot.tmpl_len, 16))) || toneCode(slot.bank_msb, slot.bank_lsb, slot.param) || `PC ${slot.param}`;
      } else if (slot.kind !== K.OFF) label = fxOf(slot) ? (fxOf(slot) === 'delay' ? 'Delay geral' : 'Reverb geral') : slot.kind === K.CC ? ccName(slot.param) : slot.kind === K.NOTE ? noteName(slot.param) : 'SysEx';
      return h('li', {}, h('button', {
        type: 'button', class: `padcell${on ? ' on' : ''}${slot.kind === K.OFF ? ' off' : ''}`, 'aria-pressed': String(on),
        style: lit ? `--pad: rgb(${slot.r},${slot.g},${slot.b})` : '',
        onclick: () => this.pick('pad', i, s.bank),
      }, h('b', {}, i + 1), h('span', {}, label)));
    }));
  },

  renderBanks() {
    this.renderPads();
    const s = this.sel, el = $('#ed-banks');
    if (!s || !['knob', 'fader', 'pad'].includes(s.kind)) { el.replaceChildren(); return; }
    el.replaceChildren(...[0, 1].map(b => h('button', {
      'aria-pressed': String(s.bank === b),
      onclick: () => { this.banks[s.kind] = b; s.bank = b; this.renderControl(); },
    }, `Banco ${b + 1}`)));
  },

  renderControl() {
    $('#ctl-title').textContent = this.title();
    this.renderBanks();
    const f = $('#ed-control');
    const s = this.sel;
    if (!s) {
      f.replaceChildren(h('p', { class: 'wide' }, 'Clique num knob, fader, pad, roda ou botão do desenho do SMK, ou use “Tocar no SMK para escolher” e mexa no controle de verdade.'),
        h('div', { class: 'row wide' },
          h('button', { type: 'button', onclick: () => this.pick('pedal', 0) }, 'Pedal'),
          h('button', { type: 'button', onclick: () => this.pick('pressure', 0) }, 'Pressão dos pads')));
      return;
    }
    const idx = this.index();
    if (idx < 0) {
      const extra = s.id === 6 ? '' : '';
      f.replaceChildren(h('p', { class: 'wide' }, `Função fixa da firmware: ${FIXED[s.id] ?? 'sem função.'}${extra}`));
      return;
    }
    const slot = s.kind === 'pedal' ? settings.data.pedal : this.preset.slots[idx];
    if (s.kind === 'pedal' && pedalMode(slot) !== 'other') { f.replaceChildren(...this.pedalFields(slot)); return; }
    const set = (k, v, redraw = false) => { slot[k] = v; if (redraw) this.renderControl(); };
    const isPad = s.kind === 'pad', isBtn = s.kind === 'button' || s.kind === 'pedal' || isPad;
    const kinds = [
      [K.OFF, 'Desligado'], [K.CC, 'Controle (CC)'], [K.NOTE, 'Nota'], [K.PROGRAM, 'Tone do XPS'],
      [K.PITCHBEND, 'Pitch bend'], [K.CHAN_PRESSURE, 'Pressão (aftertouch)'], ['fx', 'Efeito geral do XPS'], [K.TEMPLATE, 'SysEx livre'],
    ];
    const fx = fxOf(slot);
    const kindValue = slot.kind === K.TEMPLATE && fx ? 'fx' : String(slot.kind);
    const fields = [];
    if (s.kind === 'pedal') fields.push(this.pedalModeField(slot));
    fields.push(h('label', {}, 'Função', h('select', {
      onchange: e => {
        const v = e.target.value;
        if (v === 'fx') { setFx(slot, 'delay'); slot.mode = isBtn ? M.TRIGGER : M.ABS; }
        else {
          const k = Number(v);
          Object.assign(slot, { kind: k, tmpl_len: k === K.TEMPLATE ? slot.tmpl_len : 0 });
          if (k === K.PROGRAM) Object.assign(slot, { mode: M.TRIGGER, bank_msb: 71, bank_lsb: 73, param: 15, ch: C.CH_KEY });
          if (k !== K.PROGRAM) { slot.bank_msb = C.NO_BANK; slot.bank_lsb = C.NO_BANK; }
          if (k === K.PROGRAM || k === K.TEMPLATE) slot.tmpl = Array(C.TMPL_MAX).fill(0);
        }
        this.renderControl();
      },
    }, kinds.map(([v, t]) => h('option', { value: v, selected: String(v) === kindValue }, t)))));

    if (slot.kind !== K.OFF) {
      if (!fx) fields.push(h('label', {}, 'Canal', h('select', { onchange: e => set('ch', Number(e.target.value)) },
        h('option', { value: C.CH_KEY, selected: slot.ch === C.CH_KEY }, 'O das teclas'),
        Array.from({ length: 16 }, (_, i) => h('option', { value: i, selected: slot.ch === i }, `Parte ${i + 1}`)))));
      if (slot.kind === K.CC) {
        fields.push(h('label', {}, 'Número do CC', h('select', { onchange: e => set('param', Number(e.target.value)) },
          Array.from({ length: 128 }, (_, n) => h('option', { value: n, selected: slot.param === n }, CC_NAMES[n] ? `${n} · ${CC_NAMES[n]}` : String(n))))));
      }
      if (slot.kind === K.NOTE) fields.push(h('label', {}, 'Nota', h('select', { onchange: e => set('param', Number(e.target.value)) },
        Array.from({ length: 128 }, (_, n) => h('option', { value: n, selected: slot.param === n }, `${n} · ${noteName(n)}`)))));
      if (slot.kind === K.PROGRAM) fields.push(...this.toneFields(slot));
      if (fx) fields.push(h('label', {}, 'Efeito', h('select', { onchange: e => { setFx(slot, e.target.value); this.renderControl(); } },
        h('option', { value: 'delay', selected: fx === 'delay' }, 'Delay geral'), h('option', { value: 'reverb', selected: fx === 'reverb' }, 'Reverb geral'))));
      if (slot.kind === K.TEMPLATE && !fx) fields.push(h('label', { class: 'wide' }, 'Bytes (hex; 80 = valor, 84…85 = checksum Roland, 83 xx = status com o canal)',
        h('input', { value: hex(slot.tmpl.slice(0, slot.tmpl_len)), spellcheck: 'false', onchange: e => {
          const b = e.target.value.trim().split(/[\s,]+/).filter(Boolean).map(x => parseInt(x, 16));
          if (b.some(x => !(x >= 0 && x <= 255)) || b.length > C.TMPL_MAX) { fail(Error(`Até ${C.TMPL_MAX} bytes em hex.`)); return; }
          slot.tmpl = [...b, ...Array(C.TMPL_MAX - b.length).fill(0)]; slot.tmpl_len = b.length;
        } })));
      if (isBtn && slot.kind !== K.PROGRAM && slot.kind !== K.PITCHBEND) {
        const modes = [[M.TRIGGER, 'Dispara ao apertar'], [M.MOMENTARY, 'Liga enquanto segura'], [M.TOGGLE, 'Liga e desliga a cada toque']];
        fields.push(h('label', {}, 'Comportamento', h('select', { onchange: e => set('mode', Number(e.target.value)) },
          modes.map(([v, t]) => h('option', { value: v, selected: slot.mode === v }, t)))));
      }
      if ([K.CC, K.CHAN_PRESSURE, K.TEMPLATE].includes(slot.kind) || fx) {
        fields.push(h('label', {}, isBtn ? 'Valor desligado' : 'Mínimo', h('input', { type: 'number', min: 0, max: 127, value: slot.min, onchange: e => set('min', clamp7(e.target.value)) })));
        fields.push(h('label', {}, isBtn ? 'Valor ligado' : 'Máximo', h('input', { type: 'number', min: 0, max: 127, value: slot.max, onchange: e => set('max', clamp7(e.target.value)) })));
      }
      if (s.kind === 'fader') fields.push(h('label', { class: 'check' }, h('input', { type: 'checkbox', checked: !!(slot.flags & C.FLAG.PICKUP), onchange: e => set('flags', e.target.checked ? slot.flags | C.FLAG.PICKUP : slot.flags & ~C.FLAG.PICKUP) }), 'Só assume ao passar pelo valor atual'));
      if (!isBtn) fields.push(h('label', { class: 'check' }, h('input', { type: 'checkbox', checked: !!(slot.flags & C.FLAG.INVERT), onchange: e => set('flags', e.target.checked ? slot.flags | C.FLAG.INVERT : slot.flags & ~C.FLAG.INVERT) }), 'Inverter'));
      if (isPad) fields.push(h('label', {}, 'Cor do pad', h('input', { type: 'color', value: rgbHex(slot), oninput: e => { const v = e.target.value; Object.assign(slot, { r: parseInt(v.slice(1, 3), 16), g: parseInt(v.slice(3, 5), 16), b: parseInt(v.slice(5, 7), 16) }); } })));
    }
    if (slot.kind !== K.OFF) {
      const what = isPad ? 'Remover do pad' : s.kind === 'button' ? 'Remover do botão' : 'Desligar este controle';
      fields.push(h('div', { class: 'wide' }, h('button', { type: 'button', class: 'danger', onclick: () => {
        Object.assign(slot, emptySlot(), { flags: s.kind === 'pedal' ? slot.flags & C.FLAG.SUS_XPS : 0 });   // desligado, sem cor: o pad fica apagado
        this.renderControl(); s.kind === 'pedal' ? settingsChanged() : editorChanged();
        toast(isPad ? `Pad ${s.id + 1} vazio` : 'Controle desligado');
      } }, what)));
    }
    if (isPad && slot.kind === K.OFF) {   // pad vazio: já oferece os tones
      fields.push(h('p', { class: 'wide' }, 'Pad vazio. Escolha um tone para ele, ou outra função acima.'));
      fields.push(this.toneFields(slot)[0]);
    }
    if (s.kind === 'button' && s.id === 6 && slot.kind === K.OFF) fields.push(h('p', { class: 'wide' }, 'Desligado, o ARP funciona como arpejador. Dê outra função para usar o botão para outra coisa.'));
    f.replaceChildren(...fields);
  },

  pedalModeField(slot) {
    const mode = pedalMode(slot);
    return h('label', { class: 'wide' }, 'Pedal', h('select', { onchange: e => {
      const v = e.target.value;
      if (v === 'other') { slot.mode = M.TOGGLE; slot.nsteps = 0; slot.flags &= C.FLAG.SUS_XPS; }
      else {
        if (mode === 'other') Object.assign(slot, emptySlot(), { flags: slot.flags & C.FLAG.SUS_XPS });
        if (slot.min > slot.max) slot.flags ^= C.FLAG.INVERT;      // invertido do jeito antigo
        if (slot.min >= slot.max) Object.assign(slot, { min: 0, max: 127 });
        Object.assign(slot, { kind: K.CC }, v === 'exp' ? { mode: M.ABS, param: C.PEDAL_EXP_CC } : { mode: M.MOMENTARY, param: 64 });
      }
      this.renderControl(); this.renderSettings();
    } }, [['sus', 'SUS: sustain, liga e desliga (CC64)'], ['exp', 'EXP: expressão, contínuo'], ['other', 'Outra função ou desligado']]
      .map(([v, t]) => h('option', { value: v, selected: v === mode }, t))));
  },

  /** Mesmas opções da parte PEDAL do menu GLOBAL, mais a combinação livre de canais. */
  pedalFields(slot) {
    const exp = pedalMode(slot) === 'exp', follows = pedalFollows(slot), key = settings.data.key_ch & 15;
    const mask = slotMask(slot, key), inverted = !!(slot.flags & C.FLAG.INVERT) !== (!exp && slot.min > slot.max);
    const redraw = () => this.renderControl();
    const fields = [h('p', { class: 'wide' }, 'O pedal vale para todos os presets. Grave com “Salvar configurações”.'), this.pedalModeField(slot)];
    fields.push(h('label', {}, 'Canal', h('select', { onchange: e => {
      setPedalMask(slot, { key: null, all: C.PEDAL_ALL, pick: 1 << key }[e.target.value]); redraw();
    } }, [['key', 'O das teclas', follows], ['all', 'ALL (1 a 7 e 10)', !follows && mask === C.PEDAL_ALL], ['pick', 'Só os marcados', !follows && mask !== C.PEDAL_ALL]]
      .map(([v, t, selected]) => h('option', { value: v, selected }, t)))));
    if (!follows) {
      const channels = Array.from({ length: 16 }, (_, i) => i).filter(i => (C.PEDAL_ALL | mask) >> i & 1);
      fields.push(h('fieldset', { class: 'channels' }, h('legend', {}, 'Canais que recebem o pedal'),
        channels.map(i => h('label', { class: 'check' }, h('input', { type: 'checkbox', checked: !!(mask >> i & 1), onchange: e => {
          const m = e.target.checked ? mask | 1 << i : mask & ~(1 << i);
          if (!m) fail(Error('Deixe pelo menos um canal marcado.')); else setPedalMask(slot, m);
          redraw();
        } }), String(i + 1)))));
    }
    if (exp) {
      const ccs = Array.from({ length: 95 }, (_, i) => i + 1).filter(n => !C.PEDAL_EXP_BAD.includes(n));
      if (!ccs.includes(slot.param)) ccs.push(slot.param);
      fields.push(h('label', {}, 'CC do EXP', h('select', { onchange: e => { slot.param = Number(e.target.value); } },
        ccs.map(n => h('option', { value: n, selected: slot.param === n }, CC_NAMES[n] ? `${n} · ${CC_NAMES[n]}` : String(n))))));
      const limit = (label, k) => h('label', {}, label, h('input', { type: 'number', min: 0, max: 127, value: slot[k], onchange: e => {
        const next = { min: slot.min, max: slot.max, [k]: clamp7(e.target.value) };
        if (next.max - next.min < C.PEDAL_CAL_MIN) fail(Error(`O máximo precisa ficar pelo menos ${C.PEDAL_CAL_MIN} acima do mínimo.`));
        else Object.assign(slot, next);
        redraw();
      } }));
      fields.push(limit('Calibração: mínimo', 'min'), limit('Calibração: máximo', 'max'));
    }
    fields.push(h('label', {}, 'Polaridade', h('select', { onchange: () => {
      Object.assign(slot, { flags: slot.flags ^ C.FLAG.INVERT, min: 127 - slot.max, max: 127 - slot.min }); redraw();   // a calibração espelha junto
    } }, [['Normal', false], ['Invertida', true]].map(([t, v]) => h('option', { selected: inverted === v }, t)))));
    if (exp) fields.push(h('p', { class: 'wide' }, 'Para calibrar pisando no pedal, use GLOBAL > PEDAL CALIB no SMK.'));
    return fields;
  },

  toneFields(slot) {
    const code = toneCode(slot.bank_msb, slot.bank_lsb, slot.param) ?? '';
    const name = String.fromCharCode(...slot.tmpl.slice(0, Math.min(slot.tmpl_len, 16)));
    const setName = n => { const b = [...n.slice(0, 16)].map(c => c.charCodeAt(0) & 0x7F); slot.tmpl = [...b, ...Array(C.TMPL_MAX - b.length).fill(0)]; slot.tmpl_len = b.length; };
    const box = h('div', { class: 'wide' });
    toneBrowser(box, tdata, {
      compact: true, state: this.toneSearch, actionLabel: 'Pôr no pad', current: () => toneCode(slot.bank_msb, slot.bank_lsb, slot.param),
      onPick: t => {
        if (slot.kind !== K.PROGRAM) Object.assign(slot, { kind: K.PROGRAM, mode: M.TRIGGER, ch: C.CH_KEY, flags: 0 });
        Object.assign(slot, { bank_msb: t.msb, bank_lsb: t.lsb, param: t.pc });
        if (t.color) Object.assign(slot, { r: t.color[0], g: t.color[1], b: t.color[2] });
        else if (!(slot.r | slot.g | slot.b)) Object.assign(slot, { r: 0, g: 120, b: 255 });
        setName(t.name);
        if (rig.xpsOut) {     // troca também no XPS para ouvir
          const ch = slot.ch === C.CH_KEY ? settings.data.key_ch & 15 : slot.ch & 15;
          try { rig.sendXps([0xB0 | ch, 0, t.msb]); rig.sendXps([0xB0 | ch, 32, t.lsb]); rig.sendXps([0xC0 | ch, t.pc]); } catch {}
        }
        this.renderControl();
      },
    });
    return [
      box,
      h('p', { class: 'wide' }, rig.xpsOut ? 'Escolher um tone também troca no XPS, para você ouvir antes de salvar.' : 'Com o XPS conectado, escolher um tone também troca no XPS para você ouvir.'),
      h('label', {}, 'Código', h('input', { value: code, placeholder: 'C0784', size: 6, onchange: e => {
        const c = parseToneCode(e.target.value);
        if (!c) { fail(Error(CODE_HELP)); return; }
        Object.assign(slot, { bank_msb: c.msb, bank_lsb: c.lsb, param: c.pc }); this.renderControl();
      } })),
      h('label', {}, 'Nome na tela', h('input', { value: name, maxlength: 16, onchange: e => setName(e.target.value) })),
      h('label', { class: 'wide' }, 'MSB / LSB / PC', h('span', { class: 'row', style: 'margin:0' },
        ...['bank_msb', 'bank_lsb', 'param'].map(k => h('input', { type: 'number', min: 0, max: 127, value: slot[k], style: 'width:70px', onchange: e => { slot[k] = clamp7(e.target.value); this.renderControl(); } })))),
    ];
  },
};

const slotName = i => (i < IDX.FADER ? `Knob ${(i & 7) + 1} (banco ${(i >> 3) + 1})` : i < IDX.PAD ? `Fader ${((i - IDX.FADER) & 3) + 1} (banco ${((i - IDX.FADER) >> 2) + 1})` :
  i < IDX.PITCH ? `Pad ${((i - IDX.PAD) & 15) + 1} (banco ${((i - IDX.PAD) >> 4) + 1})` : i >= IDX.BUTTON ? `Botão ${C.BUTTON_NAMES[i - IDX.BUTTON]}` :
  ['Pitch bend', 'Modulação', 'Pedal', 'Pressão dos pads'][i - IDX.PITCH]);
const clamp7 = v => Math.max(0, Math.min(127, Number(v) || 0));
const rgbHex = s => '#' + [s.r, s.g, s.b].map(v => v.toString(16).padStart(2, '0')).join('');
// Delay/reverb geral do XPS: F0 41 10 01 06 09 12 [início checksum] 00 00 0x 02 [valor] [checksum] F7
const FX_TMPL = n => [0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x12, C.TOKEN.CHK_BEGIN, 0, 0, n, 2, C.TOKEN.VAL, C.TOKEN.CHK_ROLAND, 0xF7];
function fxOf(s) {
  if (s.kind !== K.TEMPLATE || s.tmpl_len !== 15) return null;
  const t = s.tmpl.slice(0, 15).join(',');
  return t === FX_TMPL(2).join(',') ? 'delay' : t === FX_TMPL(3).join(',') ? 'reverb' : null;
}
function setFx(s, which) {
  const t = FX_TMPL(which === 'reverb' ? 3 : 2);
  Object.assign(s, { kind: K.TEMPLATE, tmpl: [...t, ...Array(C.TMPL_MAX - t.length).fill(0)], tmpl_len: t.length, bank_msb: C.NO_BANK, bank_lsb: C.NO_BANK });
}

smk.onPick((kind, id) => editor.pick(kind, id, ['knob', 'fader', 'pad'].includes(kind) ? live.banks[kind] : undefined));
$('#ed-learn').onclick = e => {
  editor.learning = !editor.learning;
  e.currentTarget.setAttribute('aria-pressed', String(editor.learning));
  if (editor.learning && !rig.info) toast('Conecte o SMK para escolher pelo controle de verdade.', true);
};
$('#ed-load').onclick = e => editor.load(e.currentTarget);
$('#ed-pull').onclick = e => {
  if (editor.dirty && !confirm('Trocar o que está no editor pelo preset do SMK? As mudanças não salvas aqui se perdem.')) return;
  editor.pull(e.currentTarget);
};

function targetSlot() {
  const fallback = editor.slot ?? (rig.info && rig.info.active < C.PRESET_SLOTS ? rig.info.active : 0);
  const v = prompt(`Salvar em qual slot? (1 a ${C.PRESET_SLOTS})`, String(fallback + 1));
  if (v == null) return null;
  const n = Number(v) - 1;
  if (!(n >= 0 && n < C.PRESET_SLOTS)) { fail(Error('Slot de 1 a 8.')); return null; }
  return n;
}
$('#ed-store').onclick = e => {
  const slot = targetSlot();
  if (slot == null) return;
  const btn = e.currentTarget;
  busy(btn, async () => {
    if ((editor.preset.flags & 1) && editor.slot != null && slot !== editor.slot) {
      editor.preset.flags &= ~1; editor.renderHeader();
      toast('A cópia não abre ao ligar: o original continua sendo o de abertura.');
    }
    await editor.store(slot, p => { btn.textContent = `Gravando ${Math.round(p * 100)}%`; });
    rig.info = await rig.identify(); await loadLivePreset(); renderState(); renderSlots(); editor.sources();
    toast(`Salvo no slot ${slot + 1}`);
  });
};
// "Mandar ao SMK a cada mudança": aplica sem gravar, juntando mudanças rápidas
let autoTimer = null, autoBusy = false, autoAgain = false;
async function autoSend() {
  if (!$('#ed-auto').checked || !rig.info) return;
  if (autoBusy) { autoAgain = true; return; }
  autoBusy = true;
  try {
    const slot = rig.info.active < C.PRESET_SLOTS ? rig.info.active : 0;
    await editor.catchUp(slot);       // sem isto, um tone do learn gravado agora há pouco sumiria do preset ativo
    await rig.write(slot, encodePreset(editor.preset), { live: true });
    live.preset = clone(editor.preset); paintPads();
  } catch (e) { fail(e); } finally {
    autoBusy = false;
    if (autoAgain) { autoAgain = false; autoSend(); }
  }
}
function editorChanged() { editor.dirty = true; clearTimeout(autoTimer); autoTimer = setTimeout(autoSend, 400); }
let settingsTimer = null;
function settingsChanged() {
  settings.dirty = true;
  clearTimeout(settingsTimer);
  if ($('#ed-auto').checked && settings.supported) settingsTimer = setTimeout(() => rig.writeGlobals(settings.data, { live: true }).catch(fail), 400);
}
// captura: roda antes de o campo se redesenhar, com o elemento ainda no lugar
$('#tab-editor').addEventListener('change', e => {
  if (e.target.closest('.editor-bar')) return;
  if (e.target.closest('#ed-settings') || (e.target.closest('#ed-control') && editor.sel?.kind === 'pedal')) settingsChanged(); else editorChanged();
}, true);
$('#set-store').onclick = e => busy(e.currentTarget, async () => {
  clearTimeout(settingsTimer);
  await settings.store();
  editor.renderSettings();
  toast('Configurações salvas. Valem para todos os presets.');
});
$('#t-editor').addEventListener('click', () => { settings.pull().catch(() => {}); });    // o menu GLOBAL pode ter mudado algo
$('#tab-editor').addEventListener('click', e => { if (e.target.closest('.tb-tone')) editorChanged(); });
$('#ed-auto').addEventListener('change', e => {
  if (e.target.checked && !rig.info) { e.target.checked = false; fail(Error('Conecte o SMK para mandar as mudanças na hora.')); return; }
  if (e.target.checked) { toast('Cada mudança vai para o SMK na hora, sem gravar. Use “Salvar no SMK” para guardar.'); editorChanged(); }
});

$('#ed-live').onclick = e => {
  const btn = e.currentTarget;
  busy(btn, async () => {
    const slot = rig.info.active < C.PRESET_SLOTS ? rig.info.active : 0;
    await editor.catchUp(slot);
    await rig.write(slot, encodePreset(editor.preset), { live: true, progress: p => { btn.textContent = `Enviando ${Math.round(p * 100)}%`; } });
    live.preset = clone(editor.preset); paintPads();
    toast('No SMK agora, sem gravar. Desligar ou trocar de preset volta ao que estava salvo.');
  });
};
$('#ed-file-save').onclick = () => download(`${editor.preset.name || 'preset'}.smkp.json`,
  { type: 'smk-preset', schema: C.SCHEMA_VERSION, name: editor.preset.name, hex: toHex(encodePreset(editor.preset)) });
$('#ed-file-open').onclick = () => $('#ed-file').click();
$('#ed-file').onchange = async e => {
  const file = e.target.files[0]; e.target.value = '';
  if (!file) return;
  try {
    const j = JSON.parse(await file.text());
    const hexs = j.hex ?? Object.values(j.slots ?? {})[0]?.hex;
    if (!hexs) throw Error('Arquivo sem preset.');
    editor.preset = decodeBytes(fromHex(hexs)); editor.slot = editor.base = null;
    editor.renderHeader(); editor.renderControl(); toast(`Aberto: ${editor.preset.name}`);
  } catch (err) { fail(Error(`Não consegui abrir: ${err.message}`)); }
};

// ---------- slots ----------
const slotCache = Array(C.PRESET_SLOTS).fill(undefined);   // undefined = não lido, null = vazio
const toHex = b => [...b].map(x => x.toString(16).padStart(2, '0')).join('');
const fromHex = s => Uint8Array.from(s.match(/../g).map(x => parseInt(x, 16)));
function download(name, obj) {
  const a = h('a', { href: URL.createObjectURL(new Blob([JSON.stringify(obj, null, 1)], { type: 'application/json' })), download: name });
  a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 1000);
}

function renderSlots() {
  const list = $('#slots');
  list.replaceChildren(...slotCache.map((p, i) => {
    const active = rig.info?.active === i;
    if (p === undefined) return h('li', { class: 'slot empty' }, h('header', {}, h('h3', {}, 'Não lido'), h('span', { class: 'num' }, `Slot ${i + 1}`)),
      h('p', { class: 'meta' }, 'Use “Ler os 8 slots”.'));
    if (p === null) return h('li', { class: `slot empty${active ? ' active' : ''}` },
      h('header', {}, h('h3', {}, 'Vazio'), h('span', { class: 'num' }, `Slot ${i + 1}`)),
      h('div', { class: 'actions' }, h('button', { onclick: () => slotAction('paste', i) }, 'Colar do editor')));
    const pads = Array.from({ length: 16 }, (_, k) => { const s = p.slots[IDX.PAD + k]; return h('i', { style: s.kind ? `background:rgb(${s.r},${s.g},${s.b})` : '' }); });
    const nTones = p.slots.slice(IDX.PAD, IDX.PAD + 32).filter(s => s.kind === K.PROGRAM).length;
    return h('li', { class: `slot${active ? ' active' : ''}` },
      h('header', {}, h('h3', {}, p.name || '(sem nome)'), h('span', { class: 'num' }, `Slot ${i + 1}`)),
      h('p', { class: 'meta' }, h('span', {}, `${nTones} tones nos pads`),
        p.flags & 1 ? h('span', { class: 'tag' }, 'abre ao ligar') : null, active ? h('span', { class: 'tag' }, 'ativo') : null),
      h('div', { class: 'pads', 'aria-hidden': 'true' }, pads),
      h('div', { class: 'actions' },
        h('button', { onclick: () => slotAction('open', i) }, 'Editar'),
        h('button', { onclick: () => slotAction('select', i) }, 'Ativar'),
        h('button', { onclick: () => slotAction('copy', i) }, 'Copiar para…'),
        h('button', { onclick: () => slotAction('swap', i) }, 'Trocar com…'),
        h('button', { onclick: () => slotAction('rename', i) }, 'Renomear'),
        p.flags & 1 ? null : h('button', { onclick: () => slotAction('boot', i) }, 'Abrir ao ligar'),
        h('button', { onclick: () => slotAction('clear', i) }, 'Esvaziar')));
  }));
}

async function readSlots(btn) {
  await busy(btn, async () => {
    for (let i = 0; i < C.PRESET_SLOTS; i++) {
      btn.textContent = `Lendo slot ${i + 1}…`;
      await freshSlot(i);
      renderSlots();
    }
    editor.sources();
  });
}

async function putSlot(i, p) { await rig.write(i, encodePreset(p)); slotCache[i] = clone(p); }
/** Troca o conteúdo todo do slot: se ele está aberto no editor, salvar de lá passa a gravar por cima, sem juntar. */
async function replaceSlot(i, p) { await putSlot(i, p); if (editor.slot === i) editor.base = null; }
function askSlot(text, not) {
  const v = prompt(text);
  if (v == null) return null;
  const n = Number(v) - 1;
  if (!(n >= 0 && n < C.PRESET_SLOTS) || n === not) { fail(Error('Escolha outro slot, de 1 a 8.')); return null; }
  return n;
}

async function slotAction(what, i) {
  await busy(null, async () => {
    // relê antes de copiar ou regravar: o slot pode ter mudado no SMK (learn)
    const p = ['select', 'paste', 'clear'].includes(what) ? slotCache[i] : await freshSlot(i);
    if (!p && !['select', 'paste', 'clear'].includes(what)) { renderSlots(); throw Error('Esse slot está vazio.'); }
    if (what === 'open') { editor.open(i, p); editor.renderHeader(); editor.renderControl(); showTab($('#t-editor')); return; }
    if (what === 'select') { await rig.select(i); toast(`Slot ${i + 1} ativo`); }
    if (what === 'paste') { await editor.store(i); toast(`Editor salvo no slot ${i + 1}`); }
    if (what === 'copy') {
      const d = askSlot(`Copiar “${p.name}” para qual slot?`, i); if (d == null) return;
      const c = clone(p); c.flags &= ~1; await replaceSlot(d, c); toast(`Copiado para o slot ${d + 1}`);
    }
    if (what === 'swap') {
      const d = askSlot(`Trocar o slot ${i + 1} com qual?`, i); if (d == null) return;
      const other = await freshSlot(d);
      await replaceSlot(d, p); await replaceSlot(i, other ?? minimalPreset()); toast(`Slots ${i + 1} e ${d + 1} trocados`);
    }
    if (what === 'rename') {
      const n = prompt('Novo nome (até 16 letras):', p.name); if (n == null) return;
      const c = clone(p); c.name = n.toUpperCase().replace(/[^\x20-\x7E]/g, '').slice(0, 16); await putSlot(i, c); toast('Renomeado');
    }
    if (what === 'boot') {
      for (let k = 0; k < C.PRESET_SLOTS; k++) {
        const q = k === i ? p : await freshSlot(k);
        if (!q) continue;
        const want = k === i ? 1 : 0;
        if ((q.flags & 1) !== want) { const c = clone(q); c.flags = (c.flags & ~1) | want; await putSlot(k, c); }
      }
      toast(`O slot ${i + 1} abre ao ligar`);
    }
    if (what === 'clear') {
      if (!confirm(`Esvaziar o slot ${i + 1} (“${p.name}”)? Ele fica só com teclas e rodas.`)) return;
      await replaceSlot(i, minimalPreset()); toast(`Slot ${i + 1} esvaziado`);
    }
    rig.info = await rig.identify(); await loadLivePreset(); renderState(); renderSlots(); editor.sources();
  });
}

$('#sl-refresh').onclick = e => readSlots(e.currentTarget);
$('#sl-backup').onclick = e => busy(e.currentTarget, async () => {
  const btn = e.currentTarget ?? $('#sl-backup');
  for (let i = 0; i < C.PRESET_SLOTS; i++) { btn.textContent = `Lendo slot ${i + 1}…`; await freshSlot(i); }
  renderSlots(); editor.sources();
  const slots = {};
  slotCache.forEach((p, i) => { if (p) slots[i] = { name: p.name, hex: toHex(encodePreset(p)) }; });
  const d = new Date().toISOString().slice(0, 10);
  download(`smk-backup-${d}.json`, { firmware: rig.info?.fw, schema: C.SCHEMA_VERSION, globals: settings.supported ? toHex(encodeGlobals(await rig.readGlobals())) : undefined, slots });
  toast(`${Object.keys(slots).length} presets no backup`);
});
$('#sl-restore').onclick = () => $('#sl-file').click();
$('#sl-file').onchange = async e => {
  const file = e.target.files[0]; e.target.value = '';
  if (!file) return;
  await busy($('#sl-restore'), async () => {
    const j = JSON.parse(await file.text());
    const entries = Object.entries(j.slots ?? {});
    if (!entries.length) throw Error('Backup sem presets.');
    if (!confirm(`Gravar ${entries.length} presets do backup por cima dos slots atuais${j.globals ? ', e as configurações do SMK' : ''}?`)) return;
    for (const [k, v] of entries) {
      $('#sl-restore').textContent = `Gravando slot ${Number(k) + 1}…`;
      await replaceSlot(Number(k), decodeBytes(fromHex(v.hex)));
      renderSlots();
    }
    if (j.globals && settings.supported) { await rig.writeGlobals(decodeGlobals([...fromHex(j.globals)])); settings.dirty = false; await settings.pull(); }
    rig.info = await rig.identify(); await loadLivePreset(); renderState(); editor.sources();
    toast('Backup restaurado');
  });
};

// ---------- painel do XPS ----------
const xpsPanel = {
  pending: null, last: {}, browser: null,
  init() {
    $('#x-part').replaceChildren(...Array.from({ length: 16 }, (_, i) => h('option', { value: i, selected: i === 6 }, `Parte ${i + 1}`)));
    this.tones();
    $('#x-part').onchange = () => this.browser.render();
    const sliders = [
      ['Delay geral', v => rig.sendXps(dt1(XPS_ADDR.delay, [v]))],
      ['Reverb geral', v => rig.sendXps(dt1(XPS_ADDR.reverb, [v]))],
      ...PARTS.map(p => [`Volume parte ${p}`, v => rig.sendXps([0xB0 | (p - 1), 7, v])]),
    ];
    $('#x-sliders').replaceChildren(...sliders.map(([label, send]) => {
      const out = h('output', {}, '—');
      return h('label', {}, label, out, h('input', { type: 'range', min: 0, max: 127, value: 100, 'data-needs': 'xps', oninput: e => {
        out.textContent = e.target.value;
        try { send(Number(e.target.value)); } catch (err) { fail(err); }
      } }));
    }));
    $('#x-send').onclick = () => { const c = parseToneCode($('#x-code').value); if (!c) return fail(Error(CODE_HELP)); this.tone({ ...c, id: $('#x-code').value.toUpperCase() }); };
    $('#x-read').onclick = () => {
      const p = Number($('#x-part').value) + 1;
      try { rig.sendXps(rq1(XPS_ADDR.part(p), [0, 0, 0, 0x50])); this.pending = p; setTimeout(() => { if (this.pending === p) { this.pending = null; fail(Error('O XPS não respondeu. Confira a porta de entrada do XPS.')); } }, 1200); } catch (e) { fail(e); }
    };
    $('#x-note').onclick = () => {
      const ch = Number($('#x-part').value);
      try {
        [60, 64, 67].forEach(n => rig.sendXps([0x90 | ch, n, 96]));
        setTimeout(() => [60, 64, 67].forEach(n => rig.sendXps([0x80 | ch, n, 0])), 700);
      } catch (e) { fail(e); }
    };
    $('#x-panic').onclick = () => {
      try { for (let ch = 0; ch < 16; ch++) { rig.sendXps([0xB0 | ch, 64, 0]); rig.sendXps([0xB0 | ch, 123, 0]); } xps.allOff(); toast('Todas as notas soltas'); } catch (e) { fail(e); }
    };
    ['#x-send', '#x-read', '#x-note', '#x-panic'].forEach(s => $(s).setAttribute('data-needs', 'xps'));
  },
  tones() {
    this.browser = toneBrowser($('#x-tones'), tdata, { actionLabel: 'Trocar no XPS', current: () => this.last[$('#x-part').value], onPick: t => this.tone(t) });
  },
  tone(t) {
    const ch = Number($('#x-part').value);
    try {
      rig.sendXps([0xB0 | ch, 0, t.msb]); rig.sendXps([0xB0 | ch, 32, t.lsb]); rig.sendXps([0xC0 | ch, t.pc]);
      this.last[ch] = t.id; this.browser?.render();
    } catch (e) { fail(e); }
  },
  reply(d) {
    if (this.pending == null || d[0] !== 0xF0 || d[1] !== 0x41 || d[6] !== 0x12 || d[7] !== 1 || d[9] !== this.pending) return;
    const msb = d[13], lsb = d[14], pc = d[15], code = toneCode(msb, lsb, pc), t = tdata.byId.get(code);
    $('#x-code').value = code ?? '';
    if (code) { this.last[this.pending - 1] = code; this.browser?.render(); }
    toast(`Parte ${this.pending}: ${t?.name ?? code ?? 'tone fora dos grupos A/B/C/D'} (${msb}/${lsb}/${pc})`);
    this.pending = null;
  },
};

// ---------- modelo do XPS (escolha do usuário, guardada neste navegador) ----------
const MODEL_KEY = 'smk-xps-model';
const savedModel = () => { try { const m = localStorage.getItem(MODEL_KEY); return Object.hasOwn(MODELS, m) ? m : 'xps10x'; } catch { return 'xps10x'; } };
$('#xps-model').replaceChildren(...Object.entries(MODELS).map(([id, name]) => h('option', { value: id }, name)));
$('#xps-model').value = savedModel();
xps.setModel(MODELS[savedModel()]);
$('#xps-model').onchange = async e => {
  const model = e.target.value;
  try { localStorage.setItem(MODEL_KEY, model); } catch {}
  xps.setModel(MODELS[model]);
  tdata = await loadTones(model);
  xpsPanel.tones(); editor.renderControl();
};

// ---------- início ----------
(async () => {
  [tdata, published] = await Promise.all([loadTones($('#xps-model').value), loadPublished()]);
  xpsPanel.init();
  editor.sources(); editor.renderHeader(); editor.renderControl();
  renderSlots(); renderPorts(); renderState(); paintPads();
  smk.setScreen('XPS-10X/60', 'aguardando');
  ['#ed-pull', '#ed-live', '#ed-store', '#set-store', '#sl-refresh', '#sl-backup'].forEach(s => $(s).setAttribute('data-needs', 'smk'));
  renderState();
  if (!rig.supported) {
    const n = $('#notice'); n.hidden = false;
    n.textContent = 'Este navegador não tem Web MIDI. Abra o site no Chrome ou no Edge, no computador onde o SMK e o XPS estão ligados.';
  }
})();
