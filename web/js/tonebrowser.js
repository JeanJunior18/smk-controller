// Navegador de tones do XPS: sugestões em destaque + busca na lista oficial (Sound List da Roland).
import { MODELS } from './xps.js';

const norm = s => s.normalize('NFD').replace(/[̀-ͯ]/g, '').toLowerCase();
const MAX = 120;

let files = null;
/**
 * Lista oficial do modelo ('xps10x' ou 'xps60') e as sugestões. O XPS-60 tem tudo do XPS-10X mais o banco A.
 * byId conhece os tones dos dois: um preset feito para o XPS-60 mostra os nomes mesmo com o XPS-10X escolhido.
 */
export async function loadTones(model = 'xps10x') {
  const get = async url => { try { return await (await fetch(url)).json(); } catch { return null; } };
  files ??= Promise.all([get('profiles/xps10x_soundlist.json'), get('profiles/xps10x_tones.json'), get('profiles/xps60_soundlist.json')]);
  const [common, fav, only60] = await files;
  const suggestions = fav?.tones ?? [];
  const favById = new Map(suggestions.map(t => [t.id, t]));
  const known = [...(only60?.tones ?? []).map(t => ({ ...t, only60: true })), ...(common?.tones ?? suggestions)].map(t => {
    const f = favById.get(t.id);
    return { ...t, fav: !!f, color: f?.color, key: norm(`${t.id} ${t.name} ${t.cat ?? ''}`) };
  });
  const byId = new Map(known.map(t => [t.id, t]));
  // sugestão que não esteja na lista oficial continua aparecendo
  for (const s of suggestions) if (!byId.has(s.id)) { const t = { ...s, fav: true, key: norm(`${s.id} ${s.name}`) }; known.push(t); byId.set(s.id, t); }
  const tones = known.filter(t => !t.only60 || model === 'xps60');
  const cats = [...new Set(tones.map(t => t.cat).filter(Boolean))];
  return { model, tones, suggestions: suggestions.map(s => byId.get(s.id)), byId, cats };
}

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

/**
 * Monta o navegador dentro de 'root'. onPick(tone) ao escolher; current() devolve o id escolhido agora
 * (para marcar). compact = versão menor para o editor.
 */
export function toneBrowser(root, data, { onPick, current = () => null, compact = false, actionLabel = 'Usar', state = {} } = {}) {
  // 'state' guarda busca, categoria e rolagem por fora: sobrevive quando quem chama redesenha o navegador
  state.query ??= ''; state.cat ??= ''; state.scroll ??= 0;
  let query = state.query, cat = state.cat;
  const input = h('input', { type: 'search', placeholder: 'Buscar por nome, código ou categoria', 'aria-label': 'Buscar tone', autocomplete: 'off', value: query });
  const select = h('select', { 'aria-label': 'Categoria' }, h('option', { value: '' }, 'Todas as categorias'),
    data.cats.map(c => h('option', { value: c }, `${c} (${data.tones.filter(t => t.cat === c).length})`)));
  const count = h('p', { class: 'tb-count', 'aria-live': 'polite' });
  const favs = h('ul', { class: 'tb-favs' });
  const list = h('ul', { class: 'tb-list' });
  list.addEventListener('scroll', () => { state.scroll = list.scrollTop; });

  const item = t => {
    const on = current() === t.id;
    return h('li', {}, h('button', {
      type: 'button', class: `tb-tone${t.fav ? ' fav' : ''}${on ? ' on' : ''}`, 'aria-pressed': String(on),
      title: `${actionLabel}: ${t.name} (${t.id}, MSB ${t.msb} LSB ${t.lsb} PC ${t.pc + 1})`,
      onclick: () => { state.scroll = list.scrollTop; onPick(t); if (root.isConnected) render(); },
    },
    h('i', { style: t.color ? `background:rgb(${t.color.join(',')})` : '' }),
    h('span', { class: 'tb-name' }, t.name),
    h('small', {}, t.id),
    compact ? null : h('em', {}, t.cat ?? '')));
  };

  function render() {
    const words = norm(query).split(/\s+/).filter(Boolean);
    const hits = data.tones.filter(t => (!cat || t.cat === cat) && words.every(w => t.key.includes(w)));
    // sugestões primeiro, depois na ordem do manual
    hits.sort((a, b) => (b.fav - a.fav));
    favs.replaceChildren(...data.suggestions.filter(Boolean).map(item));
    favs.hidden = !!(query || cat);
    favLabel.hidden = favs.hidden;
    list.replaceChildren(...hits.slice(0, MAX).map(item));
    count.textContent = query || cat
      ? (hits.length ? `${hits.length} ${hits.length === 1 ? 'tone' : 'tones'}${hits.length > MAX ? `, mostrando os ${MAX} primeiros` : ''}` : 'Nenhum tone com esse nome ou código.')
      : `${data.tones.length} tones na lista oficial do ${MODELS[data.model]}. Busque por nome, código (C0784) ou categoria.`;
    list.hidden = !(query || cat);
    const y = state.scroll;
    requestAnimationFrame(() => { list.scrollTop = y; });
  }
  const favLabel = h('h3', { class: 'tb-title' }, 'Suas sugestões');
  input.addEventListener('input', () => { query = state.query = input.value; state.scroll = 0; render(); });
  select.addEventListener('change', () => { cat = state.cat = select.value; state.scroll = 0; render(); });
  select.value = cat;
  root.classList.add('tb'); if (compact) root.classList.add('compact');
  root.replaceChildren(h('div', { class: 'tb-bar' }, input, select), favLabel, favs, count, list);
  render();
  return { render, focus: () => input.focus() };
}
