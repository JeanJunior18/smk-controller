// node tests/test_js.mjs
import { readFileSync } from 'node:fs';
import * as S from '../web/contract/smk_contract.js';
import { toneCode, parseToneCode } from '../web/js/xps.js';
import { compareVersions, firmwareNotice } from '../web/js/firmware.js';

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
check(preset.name.startsWith('Roland XPS'), 'nome');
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

// presets até a 0.9.2: pads e knobs do banco 1 passam a seguir as teclas
const old = S.decodePreset(V.preset);
old.flags = 1; old.key_ch = 4; old.slots[0].ch = 6; old.slots[24].ch = 6; old.slots[25].ch = 4; old.slots[26].ch = 9; old.slots[65].ch = 6;
S.followKeys(old);
check(old.flags === 5 && [0, 24, 25, 65].every(i => old.slots[i].ch === C.CH_KEY) && old.slots[26].ch === 9 && old.slots[10].ch === 6, 'followKeys');
old.slots[0].ch = 6; S.followKeys(old);
check(old.slots[0].ch === 6, 'canal fixo escolhido depois é respeitado');

// tones: toda a lista dos dois modelos vai e volta pelo código; o XPS-60 só acrescenta o banco A
const tonesOf = f => JSON.parse(readFileSync(new URL(`../web/profiles/${f}_soundlist.json`, import.meta.url))).tones;
const common = tonesOf('xps10x'), only60 = tonesOf('xps60');
check(common.length === 1618 && only60.length === 26 && only60.every(t => t.id[0] === 'A') && common.every(t => t.id[0] !== 'A'), 'listas');
check([...common, ...only60].every(t => { const p = parseToneCode(t.id); return toneCode(t.msb, t.lsb, t.pc) === t.id && p.lsb === t.lsb && p.pc === t.pc; }), 'código dos tones');

// aviso de firmware
const pub = { version: '0.7.1' }, fw = (v, model = C.MODEL.PRO) => ({ fw: v, model });
check(compareVersions('0.7.9', '0.7.10') < 0 && compareVersions('1.0.0', '0.9.9') > 0 && compareVersions('0.7.1', '0.7.1') === 0, 'versões');
check(firmwareNotice('ok', fw('0.7.0'), pub)?.action === 'Atualizar para a 0.7.1', 'versão antiga avisa');
check(firmwareNotice('ok', fw('0.7.1'), pub) === null && firmwareNotice('ok', fw('0.8.0'), pub) === null, 'atual ou mais nova não avisa');
check(firmwareNotice('silent', null, null)?.action, 'firmware desconhecida avisa');
check(firmwareNotice(null, null, pub) === null && firmwareNotice('ok', fw('0.7.0'), null) === null, 'sem SMK ou sem versão publicada não avisa');
check(firmwareNotice('ok', fw('0.7.0', C.MODEL.ELITE), pub)?.action === null, 'Elite avisa sem mandar gravar a do Pro');

console.log(fails ? `JS: ${fails} falha(s)` : 'JS: tudo ok');
process.exit(fails ? 1 : 0);
