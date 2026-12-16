// Traz o painel de gravação do workbench para a página. O resto do workbench fica escondido.
(() => {
  const $ = id => document.getElementById(id);
  const slot = $('flasher');
  slot.replaceChildren($('tab-update'));
  const help = document.createElement('p');
  help.className = 'hint';
  help.innerHTML = 'Parou de avançar? <a href="#travou">Veja o que fazer</a>.';
  slot.append(help);
  FM1I18n.setLanguage('en');              // os textos "en" foram trocados por português
  document.documentElement.lang = 'pt-BR';
  $('mode-update').click();               // carrega a firmware embutida
  const broken = () => { slot.textContent = 'O gravador não carregou inteiro. Recarregue a página antes de gravar.'; };
  if (SMK37Boot.blocked) broken(); else document.addEventListener('smk37-script-error', broken);
  if (!navigator.requestMIDIAccess) $('error').textContent = 'Este navegador não tem Web MIDI. Use o Chrome ou o Edge no computador.';

  // Estatística anônima (/track.js do site): quem conectou, começou a gravar e como terminou. Só observa o gravador.
  const track = (target, label) => document.dispatchEvent(new CustomEvent('track', { detail: { target, label } }));
  $('connect').dataset.track = 'conectar';
  let clicked = false, job = null;
  document.addEventListener('click', e => { clicked = !!e.target.closest?.('#install'); }, true);
  $('install').addEventListener('click', () => { clicked = false; });   // roda depois do gravador: se não começou, foi cancelado
  document.addEventListener('fm1-device-state', ({ detail }) => {
    if (clicked && !job && detail.busy) {
      const stock = !$('open-firmware').hidden;   // este botão só aparece ao restaurar a original
      job = { target: stock ? 'restaurar-original' : 'gravar-firmware',
        label: stock ? 'V16' : slot.dataset.version + ($('force-update').checked ? ' (forçada)' : '') };
      track(job.target, job.label);
    } else if (job && !detail.busy) {
      const ok = $('progress').value > 0;         // o gravador zera a barra quando a gravação falha
      track(job.target + (ok ? '-ok' : '-erro'), ok ? job.label : `${job.label}: ${$('error').textContent}`);
      job = null;
    }
  });
})();
