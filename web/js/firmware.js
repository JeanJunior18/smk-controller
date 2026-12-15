// Compara a firmware do SMK com a publicada em gravar/firmware.json (gerado por tools/release.ps1).
import { C } from '../contract/smk_contract.js';

/** Versão publicada, ou null se não der para ler (sem rede, por exemplo). */
export async function loadPublished() {
  try {
    const r = await fetch('gravar/firmware.json', { cache: 'no-cache' });
    return r.ok ? await r.json() : null;
  } catch { return null; }
}

/** < 0 se a é mais antiga que b, 0 se igual, > 0 se mais nova. */
export function compareVersions(a, b) {
  const x = a.split('.').map(Number), y = b.split('.').map(Number);
  for (let i = 0; i < 3; i++) if ((x[i] || 0) !== (y[i] || 0)) return (x[i] || 0) - (y[i] || 0);
  return 0;
}

/**
 * O que avisar sobre a firmware: null (nada) ou { text, action }.
 * probe: 'ok' (respondeu ao IDENTIFY), 'silent' (conectado, mas não respondeu) ou null (sem SMK ou ainda perguntando).
 */
export function firmwareNotice(probe, info, published) {
  if (probe === 'silent') return {
    text: 'O SMK está conectado, mas não respondeu como a firmware SMK Controller. Ele deve estar com a firmware original ou com outra. ' +
      'Para editar os presets por aqui, grave a nossa. Se ela já está gravada, feche outros programas que usam o MIDI e reconecte.',
    action: 'Gravar a SMK Controller',
  };
  if (probe !== 'ok' || !info || !published || compareVersions(info.fw, published.version) >= 0) return null;
  const text = `Há uma versão nova da firmware: ${published.version}. O seu SMK está com a ${info.fw}.`;
  // A página de gravação publicada é só do Pro
  if (info.model === C.MODEL.ELITE) return { text: `${text} Ainda não há página de gravação para o SMK-37 Elite.`, action: null };
  return { text: `${text} ${published.notes ?? ''} Baixe o backup dos presets antes de atualizar.`.replace(/ {2,}/g, ' '), action: `Atualizar para a ${published.version}` };
}
