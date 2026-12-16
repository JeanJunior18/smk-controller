// Conhecimento do XPS-10X e do XPS-60 (mesma MIDI) usado pelo site: códigos de tone, CCs com nome, partes.

/** Modelos que o site conhece. A MIDI não diz qual é: quem escolhe é o usuário. */
export const MODELS = { xps10x: 'XPS-10X', xps60: 'XPS-60' };

/** Grupos de tone com Bank MSB 71: código (letra + número) <-> LSB/PC. O A só existe no XPS-60. */
const GROUPS = [['A', 64, 64], ['B', 65, 66], ['C', 67, 76], ['D', 77, 78]];

export function toneCode(msb, lsb, pc) {
  if (msb !== 71) return null;
  for (const [g, lo, hi] of GROUPS)
    if (lsb >= lo && lsb <= hi) return g + String((lsb - lo) * 128 + pc + 1).padStart(4, '0');
  return null;
}

export function parseToneCode(code) {
  const m = /^\s*([A-D])\s*0*(\d{1,4})\s*$/i.exec(code ?? '');
  if (!m) return null;
  const [g, lo, hi] = GROUPS.find(x => x[0] === m[1].toUpperCase());
  const n = Number(m[2]) - 1;
  const lsb = lo + Math.floor(n / 128);
  if (n < 0 || lsb > hi) return null;
  return { msb: 71, lsb, pc: n % 128 };
}

export const CC_NAMES = {
  1: 'Modulação', 5: 'Portamento time', 7: 'Volume', 10: 'Pan', 11: 'Expressão', 64: 'Sustain', 65: 'Portamento',
  71: 'Resonance', 72: 'Release', 73: 'Attack', 74: 'Cutoff', 91: 'Reverb', 93: 'Delay', 123: 'Pânico (all notes off)',
};
export const ccName = n => CC_NAMES[n] ?? `CC ${n}`;

/** Partes do XPS que o setup usa (canal MIDI = parte). */
export const PARTS = [5, 6, 7, 10];

export const NOTE_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
export const noteName = n => NOTE_NAMES[n % 12] + (Math.floor(n / 12) - 1);

/** Descreve uma mensagem MIDI curta para o visor do XPS e o monitor. */
export function describe(d) {
  const st = d[0] & 0xF0, part = (d[0] & 0x0F) + 1;
  if (d[0] === 0xF0) {
    if (d[1] === 0x41 && d[6] === 0x12 && d[7] === 0 && d[8] === 0 && d[10] === 2)
      return { text: `${d[9] === 2 ? 'Delay' : d[9] === 3 ? 'Reverb' : 'Efeito'} geral ${d[11]}`, kind: 'fx' };
    if (d[1] === 0x41 && d[6] === 0x11) return { text: `Pergunta parte ${d[9]}`, kind: 'sysex' };
    if (d[1] === 0x41 && d[6] === 0x12) return { text: 'Resposta do XPS', kind: 'sysex' };
    return { text: `SysEx ${d.length} bytes`, kind: 'sysex' };
  }
  if (st === 0x90 && d[2]) return { text: `${noteName(d[1])} vel ${d[2]}`, part, kind: 'note' };
  if (st === 0x80 || st === 0x90) return { text: `${noteName(d[1])} solta`, part, kind: 'off' };
  if (st === 0xB0) {
    if (d[1] === 0 || d[1] === 32) return { text: `Banco ${d[1] ? 'LSB' : 'MSB'} ${d[2]}`, part, kind: 'bank' };
    return { text: `${ccName(d[1])} ${d[2]}`, part, kind: 'cc', cc: d[1], value: d[2] };
  }
  if (st === 0xC0) return { text: `Tone PC ${d[1]}`, part, kind: 'pc' };
  if (st === 0xE0) return { text: `Pitch ${((d[2] << 7) | d[1]) - 8192}`, part, kind: 'pitch' };
  if (st === 0xD0) return { text: `Pressão ${d[1]}`, part, kind: 'cc' };
  if (d[0] === 0xFA) return { text: 'Play', kind: 'rt' };
  if (d[0] === 0xFC) return { text: 'Stop', kind: 'rt' };
  return { text: [...d].map(b => b.toString(16).padStart(2, '0')).join(' '), kind: 'other' };
}

export const hex = d => [...d].map(b => b.toString(16).toUpperCase().padStart(2, '0')).join(' ');
