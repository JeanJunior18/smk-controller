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
})();
