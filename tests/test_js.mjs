// node tests/test_js.mjs
import { readFileSync } from 'node:fs';
import * as S from '../web/contract/smk_contract.js';

const V = JSON.parse(readFileSync(new URL('./vectors.json', import.meta.url)));
const { C } = S;
let fails = 0;
const eq = (a, b) => JSON.stringify(Array.from(a)) === JSON.stringify(Array.from(b));
const check = (ok, msg) => { if (!ok) { fails++; console.log('FALHA', msg); } };

check(S.crc16(V.crc_check.data) === V.crc_check.crc, 'crc');
V.pack.forEach((p, i) => {
  check(eq(S.pack7(p.raw), p.packed), 'pack ' + i);
  check(eq(S.unpack7(p.packed), p.raw), 'unpack ' + i);
});
V.templates.forEach((t, i) => check(eq(S.renderTemplate(t.tmpl, t.value, t.ch), t.out), 'template ' + i));

const preset = S.decodePreset(V.preset);
check(preset.name.startsWith('XPS-10X'), 'nome');
check(eq(S.encodePreset(preset), V.preset), 'roundtrip do preset');
check(eq(C.DEFAULT_PRESET, V.preset), 'preset padrão');

V.slots.forEach((s, i) => {
  const slot = s.slot ? S.decodeSlot(Uint8Array.from(s.slot)) : preset.slots[s.index];
  const key = s.slot ? 6 : preset.key_ch;
  check(eq(S.renderSlot(slot, s.value, key), s.out), `slot vetor ${i}`);
});

const frames = S.writePresetFrames(2, Uint8Array.from(V.preset), false);
frames.forEach((f, i) => check(eq(f, V.frames[i]), 'frame ' + i));
const rebuilt = [];
for (const f of frames) {
  const p = S.parseFrame(f);
  const c = S.parseChunk(p.payload);
  rebuilt.push(...c.raw);
}
check(eq(rebuilt, V.preset), 'rebuild');
check(S.controlIndex('PAD', 0) === 24 && S.controlIndex('PAD_PRESSURE') === 59, 'índices');

console.log(fails ? `JS: ${fails} falha(s)` : 'JS: tudo ok');
process.exit(fails ? 1 : 0);
