// Desenho do SMK-37 e do XPS em SVG, com controles que reagem ao que chega pela MIDI.
const NS = 'http://www.w3.org/2000/svg';
const el = (tag, attrs = {}, parent) => {
  const e = document.createElementNS(NS, tag);
  for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
  parent?.appendChild(e);
  return e;
};
const BLACK = new Set([1, 3, 6, 8, 10]);

/** Teclado de 'count' teclas a partir de 'first' (nota MIDI). Devolve {key(n) -> elemento}. */
function keyboard(g, x, y, w, h, first, count) {
  const notes = Array.from({ length: count }, (_, i) => first + i);
  const whites = notes.filter(n => !BLACK.has(n % 12));
  const ww = w / whites.length, keys = {};
  whites.forEach((n, i) => {
    keys[n] = el('rect', { x: x + i * ww + 0.5, y, width: ww - 1, height: h, rx: 2, class: 'key white', 'data-note': n }, g);
  });
  notes.filter(n => BLACK.has(n % 12)).forEach(n => {
    const i = whites.filter(m => m < n).length;
    keys[n] = el('rect', { x: x + i * ww - ww * 0.3, y, width: ww * 0.6, height: h * 0.62, rx: 1.5, class: 'key black', 'data-note': n }, g);
  });
  return keys;
}

// rótulos curtos para caber no desenho (o nome completo fica no aria-label e no editor)
const SMK_SHORT = ['KNOB', 'FADER', '<', '>', 'OCT−', 'OCT+', 'ARP', 'N.REP', 'SCALE', 'CHORD', 'GLOBAL', 'BT',
  'PATCH', 'PARAM', 'FX', 'SEQ', 'PLAY', 'REC'];
export const SMK_BUTTONS = ['KNOB BANK', 'FADER BANK', '<', '>', 'OCT −', 'OCT +', 'ARP', 'NOTE REP', 'SCALE',
  'CHORD', 'GLOBAL', 'BT', 'PATCH', 'PARAM', 'FX', 'SEQ', 'PLAY', 'REC'];

export class SmkDrawing {
  constructor(svg) {
    this.svg = svg;
    svg.setAttribute('viewBox', '0 0 760 300');
    svg.innerHTML = '';
    const g = el('g', {}, svg);
    el('rect', { x: 1, y: 1, width: 758, height: 298, rx: 16, class: 'body' }, g);
    // tela
    el('rect', { x: 20, y: 18, width: 108, height: 62, rx: 4, class: 'screen' }, g);
    this.screenTop = el('text', { x: 28, y: 40, class: 'screen-text strong' }, g);
    this.screenBottom = el('text', { x: 28, y: 64, class: 'screen-text' }, g);
    // botões como no painel: 0–5 em 2 colunas × 3 linhas à esquerda; 6–17 em 6 colunas × 2 linhas à direita
    const W = 20, STEP = 23, ROW = 21, Y0 = 90;
    const place = id => id < 6 ? [20 + (id % 2) * STEP, Y0 + Math.floor(id / 2) * ROW]
                               : [76 + ((id - 6) % 6) * STEP, Y0 + Math.floor((id - 6) / 6) * ROW];
    this.buttons = SMK_BUTTONS.map((name, id) => {
      const [x, y] = place(id);
      const b = el('g', { class: 'btn', 'data-kind': 'button', 'data-id': id, tabindex: 0, role: 'button', 'aria-label': name }, g);
      el('rect', { x, y, width: W, height: 15, rx: 3 }, b);
      el('text', { x: x + W / 2, y: y + 10, class: 'btn-label' }, b).textContent = SMK_SHORT[id];
      return b;
    });
    // knobs 4x2
    this.knobs = Array.from({ length: 8 }, (_, i) => {
      const cx = 238 + (i % 4) * 46, cy = 40 + Math.floor(i / 4) * 52;
      const k = el('g', { class: 'knob', 'data-kind': 'knob', 'data-id': i, tabindex: 0, role: 'button', 'aria-label': `Knob ${i + 1}` }, g);
      el('circle', { cx, cy, r: 17, class: 'knob-ring' }, k);
      const arc = el('path', { class: 'knob-arc' }, k);
      el('circle', { cx, cy, r: 11, class: 'knob-cap' }, k);
      const tick = el('line', { x1: cx, y1: cy, x2: cx, y2: cy - 10, class: 'knob-tick' }, k);
      return { g: k, cx, cy, arc, tick };
    });
    // faders
    this.faders = Array.from({ length: 4 }, (_, i) => {
      const x = 432 + i * 26;
      const f = el('g', { class: 'fader', 'data-kind': 'fader', 'data-id': i, tabindex: 0, role: 'button', 'aria-label': `Fader ${i + 1}` }, g);
      el('rect', { x: x - 2, y: 20, width: 4, height: 110, rx: 2, class: 'fader-slot' }, f);
      const fill = el('rect', { x: x - 2, y: 130, width: 4, height: 0, rx: 2, class: 'fader-fill' }, f);
      const cap = el('rect', { x: x - 9, y: 122, width: 18, height: 10, rx: 2, class: 'fader-cap' }, f);
      return { g: f, x, fill, cap };
    });
    // pads 8x2
    this.pads = Array.from({ length: 16 }, (_, i) => {
      const x = 548 + (i % 8) * 25.5, y = 22 + Math.floor(i / 8) * 58;
      const p = el('g', { class: 'pad', 'data-kind': 'pad', 'data-id': i, tabindex: 0, role: 'button', 'aria-label': `Pad ${i + 1}` }, g);
      const r = el('rect', { x, y, width: 21, height: 50, rx: 3 }, p);
      el('text', { x: x + 10.5, y: y + 45, class: 'pad-num' }, p).textContent = i + 1;
      return { g: p, r };
    });
    // rodas
    this.wheels = ['pitch', 'mod'].map((name, i) => {
      const x = 22 + i * 30;
      const w = el('g', { class: 'wheel', 'data-kind': name, 'data-id': 0, tabindex: 0, role: 'button', 'aria-label': name === 'pitch' ? 'Pitch' : 'Modulação' }, g);
      el('rect', { x, y: 166, width: 20, height: 112, rx: 8, class: 'wheel-body' }, w);
      const mark = el('rect', { x: x + 2, y: 220, width: 16, height: 4, rx: 2, class: 'wheel-mark' }, w);
      return { g: w, mark };
    });
    this.keys = keyboard(el('g', { class: 'keys' }, g), 86, 160, 656, 126, 48, 37);
    this.knobValues = Array(8).fill(64);
    this.knobValues.forEach((v, i) => this.setKnob(i, v));
    this.wheels.forEach((_, i) => this.setWheel(i, i ? 0 : 64));
  }

  setScreen(top, bottom) { this.screenTop.textContent = top ?? ''; this.screenBottom.textContent = bottom ?? ''; }

  setKnob(i, v) {
    const k = this.knobs[i];
    if (!k) return;
    const a0 = -135, a = a0 + (v / 127) * 270, rad = d => (d - 90) * Math.PI / 180, R = 17;
    const p = d => `${k.cx + R * Math.cos(rad(d))} ${k.cy + R * Math.sin(rad(d))}`;
    k.arc.setAttribute('d', v > 0 ? `M ${p(a0)} A ${R} ${R} 0 ${a - a0 > 180 ? 1 : 0} 1 ${p(a)}` : '');
    k.tick.setAttribute('transform', `rotate(${a} ${k.cx} ${k.cy})`);
    this.pulse(k.g);
  }

  setFader(i, v) {
    const f = this.faders[i];
    if (!f) return;
    const y = 130 - (v / 127) * 110;
    f.fill.setAttribute('y', y); f.fill.setAttribute('height', 130 - y);
    f.cap.setAttribute('y', y - 5);
    this.pulse(f.g);
  }

  setWheel(i, v) {
    const w = this.wheels[i];
    if (!w) return;
    w.mark.setAttribute('y', 270 - (v / 127) * 100);
    this.pulse(w.g);
  }

  /** color = [r,g,b] (0-255) do preset; lit = tone ativo. */
  setPad(i, color, lit) {
    const p = this.pads[i];
    if (!p) return;
    const [r, g, b] = color ?? [0, 0, 0];
    const empty = !(r | g | b);
    p.r.style.fill = empty ? '' : `rgb(${r},${g},${b})`;
    p.r.style.fillOpacity = empty ? '' : lit ? 0.95 : 0.32;
    p.g.classList.toggle('empty', empty);
    p.g.classList.toggle('lit', !!lit);
  }

  hitPad(i) { this.pulse(this.pads[i]?.g); }
  setButton(id, lit) { this.buttons[id]?.classList.toggle('lit', !!lit); }
  pressButton(id) { this.pulse(this.buttons[id]); }

  hitKey(note) {
    const k = this.keys[note];
    if (!k) return;
    k.classList.add('down');
    clearTimeout(k._t);
    k._t = setTimeout(() => k.classList.remove('down'), 180);
  }

  pulse(node) {
    if (!node) return;
    node.classList.remove('hit');
    void node.getBBox?.();
    node.classList.add('hit');
    clearTimeout(node._t);
    node._t = setTimeout(() => node.classList.remove('hit'), 260);
  }

  select(kind, id) {
    this.svg.querySelectorAll('.selected').forEach(n => n.classList.remove('selected'));
    const n = this.svg.querySelector(`[data-kind="${kind}"][data-id="${id}"]`);
    n?.classList.add('selected');
  }

  onPick(fn) {
    const go = e => {
      const n = e.target.closest('[data-kind]');
      if (!n || (e.type === 'keydown' && e.key !== 'Enter' && e.key !== ' ')) return;
      e.preventDefault();
      fn(n.dataset.kind, Number(n.dataset.id));
    };
    this.svg.addEventListener('click', go);
    this.svg.addEventListener('keydown', go);
  }
}

export class XpsDrawing {
  constructor(svg) {
    svg.setAttribute('viewBox', '0 0 760 300');
    svg.innerHTML = '';
    const g = el('g', {}, svg);
    el('rect', { x: 1, y: 56, width: 758, height: 243, rx: 12, class: 'body xps' }, g);
    el('rect', { x: 1, y: 56, width: 758, height: 4, class: 'xps-line' }, g);
    this.svg = svg;
    this.brand = el('text', { x: 742, y: 84, class: 'xps-brand' }, g);
    el('text', { x: 742, y: 98, class: 'xps-sub' }, g).textContent = 'Roland';
    // sliders (SOUND MODIFY)
    this.sliders = Array.from({ length: 4 }, (_, i) => {
      const x = 150 + i * 22;
      el('rect', { x: x - 1.5, y: 72, width: 3, height: 60, rx: 1.5, class: 'fader-slot' }, g);
      return el('rect', { x: x - 7, y: 124, width: 14, height: 8, rx: 2, class: 'xps-cap' }, g);
    });
    // visor
    el('rect', { x: 270, y: 70, width: 190, height: 64, rx: 4, class: 'xps-screen' }, g);
    this.line1 = el('text', { x: 282, y: 95, class: 'xps-screen-text strong' }, g);
    this.line2 = el('text', { x: 282, y: 120, class: 'xps-screen-text' }, g);
    el('circle', { cx: 492, cy: 102, r: 18, class: 'knob-ring' }, g);
    // botões de tone (8)
    this.toneBtns = Array.from({ length: 8 }, (_, i) =>
      el('rect', { x: 540 + (i % 4) * 30, y: 72 + Math.floor(i / 4) * 30, width: 24, height: 22, rx: 3, class: 'xps-btn' }, g));
    this.keys = keyboard(el('g', { class: 'keys' }, g), 20, 150, 720, 140, 36, 61);
    this.setModel('XPS-10X');
  }

  setModel(name) {
    this.brand.textContent = name;
    this.svg.setAttribute('aria-label', `Roland ${name}`);
    this.setDisplay(name, 'aguardando');
  }

  setDisplay(a, b) { this.line1.textContent = a ?? ''; this.line2.textContent = b ?? ''; }
  setSlider(i, v) { this.sliders[i]?.setAttribute('y', 124 - (v / 127) * 52); }

  note(n, on) {
    const k = this.keys[n];
    if (!k) return;
    k.classList.toggle('sounding', on);
  }

  allOff() { Object.values(this.keys).forEach(k => k.classList.remove('sounding')); }
  flashTone(i) {
    const b = this.toneBtns[i % 8];
    b.classList.add('lit'); clearTimeout(b._t); b._t = setTimeout(() => b.classList.remove('lit'), 400);
  }
}
