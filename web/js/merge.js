// Junta o que mudou no SMK (learn, menu GLOBAL) com o que mudou no editor, a partir da versão que os dois tinham em comum.
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);

/** Um valor: quem mudou vence; se os dois mudaram para coisas diferentes, fica o do editor e avisa em clash. */
function pick(base, mine, device, clash) {
  if (same(mine, device) || same(device, base)) return mine;
  if (same(mine, base)) return structuredClone(device);
  clash();
  return mine;
}

/** Preset: nome, flags e cada controle. skip = slots que não são do preset (PEDAL). conflicts = controles mudados nos dois lados. */
export function mergePreset(base, mine, device, skip = []) {
  const conflicts = [];
  const slots = mine.slots.map((s, i) => (skip.includes(i) ? s : pick(base.slots[i], s, device.slots[i], () => conflicts.push(i))));
  const nop = () => {};
  return { preset: { ...mine, name: pick(base.name, mine.name, device.name, nop), flags: pick(base.flags, mine.flags, device.flags, nop), slots }, conflicts };
}

/** Configurações do aparelho: campo a campo (o pedal conta como um só). Mudou nos dois: vale a do editor. */
export const mergeSettings = (base, mine, device) =>
  Object.fromEntries(Object.keys(mine).map(k => [k, pick(base[k], mine[k], device[k], () => {})]));
