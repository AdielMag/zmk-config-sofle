// Keymap tab: edit key bindings over ZMK Studio RPC (Web Serial). Replaces the ZMK Studio web app.
import { h, toast, confirmDialog } from './ui.js';
import { Studio, StudioError, openSerial } from './studio/client.js';
import { createMock } from './studio/mock.js';
import { cacheLive } from './labels.js';
import { hidLabel, hidGroups, MODS, split, withMods, usage } from './studio/keycodes.js';

const S = { dev: null, t: null, info: null, beh: new Map(), km: null, layout: null, layer: 0, sel: null, locked: true, unsaved: false, busy: false, filter: '', tab: 'Basic', typeMode: false, renaming: false, poll: null };
let chain = Promise.resolve();
let root;
let U = 0.56; // px per 1/100 key unit (fitted to the window in board())

const ABBR = { 'Momentary Layer': 'MO', 'Toggle Layer': 'TG', 'To Layer': 'TO', 'Layer-Tap': 'LT', 'Mod-Tap': 'MT', 'Sticky Key': 'SK', 'Sticky Layer': 'SL', 'Bluetooth': 'BT', 'Transparent': '▽', 'None': '', 'Key Toggle': 'KT', 'Caps Word': 'CapsW', 'Key Repeat': 'Rep', 'Studio Unlock': 'Studio', 'Reset': 'Reset', 'Bootloader': 'Boot', 'Output Selection': 'OUT', 'External Power': 'EXT' };
const isKp = (b) => S.beh.get(b?.id)?.name === 'Key Press';

// ---- binding <-> text ----
function matchSet(beh, b) {
  const ok = (list, v) => !list.length || list.some((d) => d.kind === 'nil' ? v === 0 : d.kind === 'const' ? d.value === v : d.kind === 'range' ? v >= d.min && v <= d.max : true);
  return Math.max(0, beh.sets.findIndex((s) => ok(s.p1, b.p1) && ok(s.p2, b.p2)));
}
function paramText(list, v) {
  const d = list.find((x) => x.kind === 'const' ? x.value === v : x.kind !== 'nil') || list[0];
  if (!d || d.kind === 'nil') return '';
  if (d.kind === 'const') return d.name;
  if (d.kind === 'hid') return hidLabel(v);
  if (d.kind === 'layer') return S.km.layers.find((l) => l.id === v)?.name.slice(0, 5) ?? '#' + v;
  return String(v);
}
function labelOf(b) {
  const beh = S.beh.get(b.id);
  if (!beh) return '?';
  const set = beh.sets[matchSet(beh, b)] || { p1: [], p2: [] };
  const a = paramText(set.p1, b.p1), c = paramText(set.p2, b.p2);
  if (beh.name === 'Key Press') return a;
  const nm = ABBR[beh.name] ?? beh.name.split(' ')[0].slice(0, 6);
  return [nm, a, c].filter(Boolean).join(' ');
}

// ---- connect / data ----
async function connect(known) {
  if (S.connecting) return;
  S.connecting = true;
  try {
    if (new URLSearchParams(location.search).has('demo')) { const q = new URLSearchParams(location.search), m = createMock(Number(q.get('lock') || 0)); S.t = m.t; S.dev = m.dev; await load(); return; }
    const t = await openSerial(known); S.t = t;
    S.dev = new Studio(t);
    S.dev.onClose = () => { stopPoll(); S.km = null; S.dev = null; S.t = null; toast('Keyboard serial port closed.', { kind: 'err' }); render(); };
    S.dev.onNotify = (n) => { if (n.type === 'lock') { S.locked = n.locked; if (!n.locked && !S.km) { stopPoll(); loadData(); } else render(); } if (n.type === 'unsaved') { S.unsaved = n.unsaved; render(); } };
    await load();
  } catch (e) {
    if (e?.name === 'NotFoundError') return; // user closed the chooser
    if (known) { try { await S.t?.close(); } catch {} S.dev = null; S.t = null; render(); return; } // silent auto-connect failed (port busy / not Studio)
    toast('Could not connect: ' + (e.message || e) + '. Is the keyboard on USB with Studio firmware?', { kind: 'err' });
    try { await S.t?.close(); } catch {}
    S.dev = null; S.t = null; render();
  } finally { S.connecting = false; }
}
// Reconnect without a prompt to a port the user already granted (and when the keyboard is re-plugged).
async function autoConnect() {
  if (!navigator.serial || S.dev || S.connecting || new URLSearchParams(location.search).has('demo')) return;
  try { const ports = await navigator.serial.getPorts(); if (ports.length === 1) await connect(ports[0]); } catch {}
}
function stopPoll() { if (S.poll) { clearInterval(S.poll); S.poll = null; } }
function startPoll() {
  if (S.poll) return;
  S.poll = setInterval(async () => {
    if (!S.dev) return stopPoll();
    try { const locked = await S.dev.isLocked(); if (!locked) { stopPoll(); S.locked = false; await loadData(); } } catch {}
  }, 1000);
}
async function load() {
  S.busy = true; S.km = null; render();
  try {
    S.info = await S.dev.deviceInfo();
    S.locked = await S.dev.isLocked();
    S.busy = false;
    if (S.locked) { render(); startPoll(); return; }
    await loadData();
  } catch (e) { S.busy = false; toast('Read failed: ' + e.message, { kind: 'err' }); render(); }
}
async function loadData() {
  S.busy = true; render();
  try {
    S.beh = await S.dev.behaviors();
    S.layout = await S.dev.physicalLayout();
    S.km = await S.dev.keymap();
    S.unsaved = await S.dev.unsaved();
    S.tab = new URLSearchParams(location.search).get('ktab') || S.tab;
    S.layer = Math.min(Number(new URLSearchParams(location.search).get('klayer') ?? S.layer), S.km.layers.length - 1);
    S.sel = Number(new URLSearchParams(location.search).get('ksel') ?? NaN); if (Number.isNaN(S.sel)) S.sel = null;
  } catch (e) {
    if (e instanceof StudioError && e.code === 1) { S.locked = true; startPoll(); } else toast('Read failed: ' + e.message, { kind: 'err' });
  }
  S.busy = false; render();
}
const lay = () => S.km.layers[S.layer];

function run(fn, okMsg) {
  const p = chain.then(async () => {
    try { await fn(); if (okMsg) toast(okMsg); }
    catch (e) { toast(e.message || String(e), { kind: 'err' }); if (e instanceof StudioError && e.code === 1) { S.locked = true; startPoll(); } }
    render();
  });
  chain = p.catch(() => {});
  return p;
}
async function setBinding(b, pos = S.sel) {
  const l = lay();
  await run(async () => {
    await S.dev.setBinding(l.id, pos, b);
    l.bindings[pos] = { ...b }; S.unsaved = true; S.locked = false;
  });
}

// ---- rendering ----
function bounds() {
  let x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
  for (const k of S.layout.keys) {
    const a = (k.r / 100) * Math.PI / 180, c = Math.cos(a), s = Math.sin(a);
    for (const [px, py] of [[k.x, k.y], [k.x + k.w, k.y], [k.x, k.y + k.h], [k.x + k.w, k.y + k.h]]) {
      const dx = px - k.rx, dy = py - k.ry, X = k.rx + dx * c - dy * s, Y = k.ry + dx * s + dy * c;
      x0 = Math.min(x0, X); x1 = Math.max(x1, X); y0 = Math.min(y0, Y); y1 = Math.max(y1, Y);
    }
  }
  U = Math.max(0.4, Math.min(0.62, ((root?.clientWidth || 1200) - 56) / (x1 - x0)));
  return { x0, y0, w: (x1 - x0) * U, h: (y1 - y0) * U };
}
function kcls(b) {
  const n = S.beh.get(b.id)?.name || '';
  if (/Layer/.test(n)) return ' k-layer';
  if (n === 'Key Press') { const { page, id } = split(b.p1); return page === 7 && id >= 224 ? ' k-mod' : page === 12 ? ' k-media' : ''; }
  return n === 'Mod-Tap' || n === 'Sticky Key' ? ' k-mod' : n === 'None' ? ' trans' : ' k-spec';
}
function board() {
  const bd = bounds(), l = lay();
  const wrap = h('div', { class: 'kb-board', style: `width:${bd.w}px;height:${bd.h}px` });
  S.layout.keys.forEach((k, i) => {
    const b = l.bindings[i]; if (!b) return;
    const txt = labelOf(b);
    const el = h('button', {
      type: 'button', class: 'kb-key' + (S.sel === i ? ' sel' : '') + (b.id === -1 || txt === '▽' ? ' trans' : '') + kcls(b), title: `#${i}`,
      style: `left:${(k.x - bd.x0) * U}px;top:${(k.y - bd.y0) * U}px;width:${k.w * U - 3}px;height:${k.h * U - 3}px;` + (k.r ? `transform-origin:${(k.rx - k.x) * U}px ${(k.ry - k.y) * U}px;transform:rotate(${k.r / 100}deg)` : ''),
      onclick: () => { S.sel = i; render(); },
      ondragover: (e) => { if (dragB) { e.preventDefault(); el.classList.add('drop'); } }, ondragleave: () => el.classList.remove('drop'),
      ondrop: (e) => { e.preventDefault(); el.classList.remove('drop'); if (dragB) assign(dragB, i); dragB = null; },
    }, h('span', null, txt));
    wrap.append(el);
  });
  return h('div', { class: 'kb-scroll' }, wrap);
}

function layerBar() {
  const l = lay(), n = S.km.layers.length, busy = !S.dev;
  const tabs = h('div', { class: 'seg', role: 'tablist' }, S.km.layers.map((x, i) =>
    h('button', { type: 'button', class: 'tab kb-ltab', role: 'tab', draggable: 'true', title: `Layer ${i} (id ${x.id}). Drag to reorder.`, 'aria-selected': String(i === S.layer),
      onclick: () => { S.layer = i; S.renaming = false; render(); },
      ondragstart: (e) => { dragLayer = i; dragB = null; e.dataTransfer.setData('text/plain', 'layer'); e.dataTransfer.effectAllowed = 'move'; },
      ondragover: (e) => { if (dragLayer != null) e.preventDefault(); },
      ondrop: (e) => { e.preventDefault(); const from = dragLayer; dragLayer = null; if (from == null || from === i) return; run(async () => { S.km = await S.dev.moveLayer(from, i); S.layer = i; S.unsaved = true; }); },
    }, h('span', { class: 'kb-lidx' }, String(i)), x.name || `Layer ${i}`)));
  const btn = (txt, fn, dis, title) => h('button', { type: 'button', class: 'btn sm', disabled: dis || busy, title, onclick: fn }, txt);
  return h('div', { class: 'kb-layerbar' }, tabs,
    h('div', { class: 'kb-tools' },
      S.renaming ? renameBox(l) : btn('Rename', () => { S.renaming = true; render(); document.querySelector('.kb-rename')?.focus(); }),
      btn('◀ Move', () => run(async () => { S.km = await S.dev.moveLayer(S.layer, S.layer - 1); S.layer--; S.unsaved = true; }), S.layer === 0, 'Move layer left'),
      btn('Move ▶', () => run(async () => { S.km = await S.dev.moveLayer(S.layer, S.layer + 1); S.layer++; S.unsaved = true; }), S.layer >= n - 1, 'Move layer right'),
      btn('+ Layer', () => run(async () => { const r = await S.dev.addLayer(); S.km = await S.dev.keymap(); S.layer = r.index; S.unsaved = true; }), S.km.available < 1, S.km.available < 1 ? 'No free layer slots' : 'Add layer'),
      btn('Remove', async () => {
        if (!(await confirmDialog({ title: `Remove layer ${l.name}?`, body: 'Its key bindings are dropped. Discard changes to undo before saving.', confirm: 'Remove', danger: true }))) return;
        run(async () => { await S.dev.removeLayer(S.layer); S.km = await S.dev.keymap(); S.layer = Math.min(S.layer, S.km.layers.length - 1); S.sel = null; S.unsaved = true; });
      }, n <= 1)));
}

function renameBox(l) {
  const max = S.km.maxName || 20;
  const inp = h('input', { class: 'kb-rename', maxlength: max, value: l.name, 'aria-label': 'Layer name' });
  const done = (ok) => {
    S.renaming = false; const name = inp.value.trim();
    if (!ok || !name || name === l.name) return render();
    run(async () => { await S.dev.renameLayer(l.id, name); l.name = name; S.unsaved = true; });
  };
  inp.addEventListener('keydown', (e) => { if (e.key === 'Enter') done(true); if (e.key === 'Escape') done(false); });
  setTimeout(() => { inp.focus(); inp.select(); }, 0);
  return h('span', { class: 'kb-renamebox' }, inp, h('button', { type: 'button', class: 'btn sm primary', onclick: () => done(true) }, 'OK'), h('button', { type: 'button', class: 'btn sm', onclick: () => done(false) }, 'Cancel'));
}

// ---- QMK-style palette: pick a key on the board, click a keycode (or drag it onto a key) ----
const TABS = ['Basic', 'Mods', 'Media', 'Layers', 'Tap/Hold', 'Special'];
const byName = (n) => [...S.beh.values()].find((x) => x.name === n);
const same = (a, c) => !!a && !!c && a.id === c.id && a.p1 === c.p1 && a.p2 === c.p2;
const curB = () => (S.sel == null ? null : lay().bindings[S.sel]);
const kpB = (v) => ({ id: byName('Key Press')?.id ?? 0, p1: v, p2: 0 });
let dragB = null, dragLayer = null;
const CODE = { Enter: 40, Escape: 41, Backspace: 42, Tab: 43, Space: 44, Minus: 45, Equal: 46, BracketLeft: 47, BracketRight: 48, Backslash: 49, Semicolon: 51, Quote: 52, Backquote: 53, Comma: 54, Period: 55, Slash: 56, CapsLock: 57,
  PrintScreen: 70, ScrollLock: 71, Pause: 72, Insert: 73, Home: 74, PageUp: 75, Delete: 76, End: 77, PageDown: 78, ArrowRight: 79, ArrowLeft: 80, ArrowDown: 81, ArrowUp: 82, ContextMenu: 101,
  ControlLeft: 224, ShiftLeft: 225, AltLeft: 226, MetaLeft: 227, ControlRight: 228, ShiftRight: 229, AltRight: 230, MetaRight: 231 };
function codeToId(c) {
  if (/^Key[A-Z]$/.test(c)) return 4 + c.charCodeAt(3) - 65;
  if (/^Digit[0-9]$/.test(c)) return c === 'Digit0' ? 39 : 30 + Number(c[5]) - 1;
  if (/^F([1-9]|1[0-2])$/.test(c)) return 57 + Number(c.slice(1));
  return CODE[c] ?? null;
}

function assign(b, pos = S.sel) {
  if (pos == null) { toast('Click a key on the board first.'); return; }
  S.sel = pos;
  return setBinding(b, pos);
}
function dragProps(label, b) {
  return { draggable: 'true', title: 'Click to assign, or drag onto a key', onclick: () => assign(b), ondragstart: (e) => { dragB = b; e.dataTransfer.setData('text/plain', label); e.dataTransfer.effectAllowed = 'copy'; } };
}
function chip(label, b) {
  return h('button', { type: 'button', class: 'kb-opt' + (same(curB(), b) ? ' on' : ''), ...dragProps(label, b) }, label);
}
function keyGrid(titles, pick, curVal, searchAll) {
  const q = S.filter.trim().toLowerCase(), wrap = h('div', { class: 'kb-keys' });
  for (const [title, items] of hidGroups()) {
    if (!(titles.includes(title) || (q && searchAll))) continue;
    const f = items.filter(([lbl]) => !q || lbl.toLowerCase().includes(q) || title.toLowerCase().includes(q));
    if (!f.length) continue;
    wrap.append(h('div', { class: 'kb-gt' }, title), h('div', { class: 'kb-gl' }, f.map(([lbl, v]) => {
      const b = pick(v);
      const on = curVal !== undefined ? (curVal & 0xffffff) === v : same(curB(), b);
      return h('button', { type: 'button', class: 'kb-opt' + (on ? ' on' : ''), ...dragProps(lbl, b) }, lbl);
    })));
  }
  if (!wrap.children.length) wrap.append(h('p', { class: 'muted small' }, 'No match.'));
  return wrap;
}
function expand(beh) {
  const nm = ABBR[beh.name] ?? beh.name;
  const opts = (ds) => {
    if (!ds.length) return [{ v: 0, n: '' }];
    const r = [];
    for (const d of ds) {
      if (d.kind === 'nil') r.push({ v: 0, n: '' });
      else if (d.kind === 'const') r.push({ v: d.value, n: d.name });
      else if (d.kind === 'layer') S.km.layers.forEach((l) => r.push({ v: l.id, n: (l.name || '#' + l.id).slice(0, 8) }));
      else if (d.kind === 'range') { const hi = Math.min(d.max, Math.max(0, d.min) + 11); for (let v = Math.max(0, d.min); v <= hi; v++) r.push({ v, n: String(v) }); }
      else if (d.kind === 'hid') r.push({ v: usage(7, 4), n: 'A' });
    }
    return r;
  };
  const out = [];
  for (const s of beh.sets) for (const a of opts(s.p1)) for (const c of opts(s.p2)) out.push([[nm, a.n, c.n].filter(Boolean).join(' '), { id: beh.id, p1: a.v, p2: c.v }]);
  return out.slice(0, 96);
}
const isLayerBeh = (beh) => !!beh.sets[0]?.p1.some((d) => d.kind === 'layer') && !beh.sets[0].p2.some((d) => d.kind === 'hid');
const SPECIAL_SKIP = ['Key Press', 'Layer-Tap', 'Mod-Tap', 'Sticky Key'];
function behGroups(layers) {
  const w = h('div', { class: 'kb-keys' });
  const list = [...S.beh.values()].filter((x) => !SPECIAL_SKIP.includes(x.name) && isLayerBeh(x) === layers).sort((a, c) => a.name.localeCompare(c.name));
  for (const beh of list) {
    const items = expand(beh); if (!items.length) continue;
    w.append(h('div', { class: 'kb-gt' }, beh.name), h('div', { class: 'kb-gl' }, items.map(([lbl, b]) => chip(lbl || beh.name, b))));
  }
  if (!list.length) w.append(h('p', { class: 'muted small' }, 'Nothing here.'));
  return w;
}
function tapHold() {
  const b = curB() || {}, w = h('div', { class: 'kb-keys' });
  const LT = byName('Layer-Tap'), MT = byName('Mod-Tap'), SK = byName('Sticky Key');
  const mods = hidGroups().find(([t]) => t === 'Modifiers')?.[1] ?? [];
  const A = usage(7, 4);
  if (LT) w.append(h('div', { class: 'kb-gt' }, 'Layer-Tap: tap = key, hold = layer'), h('div', { class: 'kb-gl' }, S.km.layers.map((l) => chip('LT ' + (l.name || l.id).slice(0, 8), { id: LT.id, p1: l.id, p2: b.id === LT.id ? b.p2 : A }))));
  if (MT) w.append(h('div', { class: 'kb-gt' }, 'Mod-Tap: tap = key, hold = modifier'), h('div', { class: 'kb-gl' }, mods.map(([lbl, v]) => chip('MT ' + lbl, { id: MT.id, p1: v, p2: b.id === MT.id ? b.p2 : A }))));
  if (SK) w.append(h('div', { class: 'kb-gt' }, 'Sticky (one-shot) modifier'), h('div', { class: 'kb-gl' }, mods.map(([lbl, v]) => chip('SK ' + lbl, { id: SK.id, p1: v, p2: 0 }))));
  if (b.id === LT?.id || b.id === MT?.id) {
    w.append(h('div', { class: 'kb-gt kb-gt-hl' }, 'Now click the tap key for this key:'),
      keyGrid(['Letters', 'Numbers', 'Editing', 'Symbols', 'Arrows', 'Function'], (v) => ({ ...b, p2: v }), b.p2));
  } else w.append(h('p', { class: 'muted small' }, 'Pick a Layer-Tap or Mod-Tap above, then choose its tap key here.'));
  return w;
}
function palette() {
  const card = h('section', { class: 'card kb-pal' });
  const q = S.filter.trim();
  const tabs = h('div', { class: 'seg', role: 'tablist' }, TABS.map((t) => h('button', { type: 'button', class: 'tab', role: 'tab', 'aria-selected': String(S.tab === t && !q), onclick: () => { S.tab = t; S.filter = ''; render(); } }, t)));
  const search = h('input', { type: 'search', class: 'kb-search', placeholder: 'Search all keys…', value: S.filter, 'aria-label': 'Search keys', oninput: () => {
    S.filter = search.value; render();
    const s = root.querySelector('.kb-search'); if (s) { s.focus(); s.setSelectionRange(s.value.length, s.value.length); }
  } });
  card.append(h('div', { class: 'kb-paltop' }, tabs, search));
  let body;
  if (q) body = keyGrid([], kpB, undefined, true);
  else if (S.tab === 'Basic') body = keyGrid(['Letters', 'Numbers', 'Symbols', 'Editing', 'Arrows', 'Function', 'Other'], kpB);
  else if (S.tab === 'Mods') body = keyGrid(['Modifiers'], kpB);
  else if (S.tab === 'Media') body = keyGrid(['Media'], kpB);
  else if (S.tab === 'Layers') body = behGroups(true);
  else if (S.tab === 'Tap/Hold') body = tapHold();
  else body = behGroups(false);
  card.append(body);
  return card;
}
function strip() {
  const bar = h('div', { class: 'kb-strip' });
  const b = curB();
  bar.append(h('span', { class: 'kb-sel' }, b ? h('span', null, 'Selected ', h('b', null, `#${S.sel}`), ' · ', h('b', null, labelOf(b) || 'none')) : 'Click a key, then click a keycode below (or drag one onto a key).'));
  if (b) {
    const none = byName('None'), tr = byName('Transparent');
    if (isKp(b)) {
      const { mods } = split(b.p1);
      MODS.forEach(([n, bit]) => bar.append(h('button', { type: 'button', class: 'kb-opt' + (mods & bit ? ' on' : ''), title: `Hold ${n} together with this key`, onclick: () => setBinding({ ...b, p1: withMods(b.p1, mods ^ bit) }) }, n)));
    }
    if (tr) bar.append(h('button', { type: 'button', class: 'kb-opt', onclick: () => assign({ id: tr.id, p1: 0, p2: 0 }) }, '▽ Trans'));
    if (none) bar.append(h('button', { type: 'button', class: 'kb-opt', onclick: () => assign({ id: none.id, p1: 0, p2: 0 }) }, '✕ None'));
  }
  bar.append(h('span', { class: 'spacer' }), h('button', { type: 'button', class: 'kb-opt' + (S.typeMode ? ' on' : ''), 'aria-pressed': String(S.typeMode), title: 'Press a physical key to assign it to the selected key, then jump to the next one', onclick: () => { S.typeMode = !S.typeMode; render(); } }, '⌨ Type to assign'));
  return bar;
}

function head() {
  const lock = S.locked;
  const stat = h('span', { class: 'status', 'data-state': 'on' }, h('i', { class: 'dot' }), S.info?.name || 'Keyboard');
  const lk = h('span', { class: 'pill-lock' + (lock ? ' locked' : '') }, lock ? '🔒 Locked' : '🔓 Unlocked');
  const bar = h('div', { class: 'kb-bar' }, stat, lk,
    S.unsaved ? h('span', { class: 'pill-warn' }, 'Unsaved changes') : null, h('span', { class: 'spacer' }),
    h('button', { type: 'button', class: 'btn', disabled: !S.unsaved, onclick: async () => {
      if (!(await confirmDialog({ title: 'Discard keymap changes?', body: 'Reverts to the last saved keymap on the keyboard.', confirm: 'Discard' }))) return;
      run(async () => { await S.dev.discard(); S.km = await S.dev.keymap(); S.unsaved = false; }, 'Reverted.');
    } }, 'Discard'),
    h('button', { type: 'button', class: 'btn primary', disabled: !S.unsaved, onclick: () => run(async () => { await S.dev.save(); S.unsaved = false; }, 'Keymap saved to the keyboard.') }, 'Save keymap'),
    h('button', { type: 'button', class: 'btn', onclick: disconnect }, 'Disconnect'));
  return bar;
}
async function disconnect() { const t = S.t; S.dev = null; S.t = null; try { await t?.close(); } catch {} render(); }

// Short key caps for the Lighting tab, read from the real keymap.
function shortLabel(b) {
  const beh = S.beh.get(b.id); if (!beh) return '?';
  if (beh.name === 'Transparent') return '▽';
  if (beh.name === 'None') return '';
  const set = beh.sets[matchSet(beh, b)] || { p1: [], p2: [] };
  const li = (set.p1.some((d) => d.kind === 'layer') ? S.km.layers.findIndex((l) => l.id === b.p1) : -1);
  if (li >= 0 && beh.name !== 'Layer-Tap') return (ABBR[beh.name] ?? beh.name.slice(0, 2)) + li;
  if (beh.name === 'Layer-Tap') return 'LT' + li + '/' + hidLabel(b.p2);
  return labelOf(b).slice(0, 7);
}
let lastPub = '', lastLive = null;
export const connectKeymap = () => connect();
function announce() {
  const live = !!(S.dev && S.km); if (live === lastLive) return; lastLive = live;
  window.dispatchEvent(new CustomEvent('sofle-keymap-status', { detail: { live, locked: S.locked } }));
}
function publish() {
  if (!S.km || !S.beh.size) return;
  const ids = S.km.layers.map((l) => l.id), names = S.km.layers.map((l) => l.name), labels = S.km.layers.map((l) => l.bindings.map((b) => (b ? shortLabel(b) : '')));
  if (labels.some((l) => l.length !== 60)) return; // Lighting tab is built for 60 positions
  const j = JSON.stringify([ids, names, labels]); if (j === lastPub) return; lastPub = j;
  cacheLive(names, labels, ids);
  window.dispatchEvent(new CustomEvent('sofle-keymap', { detail: { names, labels, ids } }));
}
export function render() {
  if (!root) return;
  publish(); announce();
  try { draw(); } catch (e) {
    console.error(e); root.textContent = '';
    root.append(h('div', { class: 'notice lockbanner' }, 'Could not draw the keymap: ' + (e.message || e), h('button', { type: 'button', class: 'btn sm', onclick: () => { S.sel = null; render(); } }, 'Reset view')));
  }
}
function unlockPanel() {
  return h('div', { class: 'empty-card unlock' },
    h('div', { class: 'unlock-ic', 'aria-hidden': 'true' }, '🔒'),
    h('h2', null, 'Unlock the keyboard'),
    h('p', null, 'The keyboard is connected but locked, so it will not show or accept key changes yet.'),
    h('ol', { class: 'unlock-steps' },
      h('li', null, 'Hold the ', h('kbd', null, 'MO L'), ' key on your left thumb cluster (LOWER layer).'),
      h('li', null, 'While holding, press the key labelled ', h('kbd', null, 'Studio'), '.'),
      h('li', null, 'Release. This page notices and loads your keymap by itself.')),
    h('p', { class: 'muted small unlock-wait' }, h('i', { class: 'spin' }), 'Waiting for unlock…'),
    h('div', { class: 'empty-actions' }, h('button', { type: 'button', class: 'btn', onclick: disconnect }, 'Disconnect')));
}
function draw() {
  root.textContent = '';
  if (!navigator.serial && !new URLSearchParams(location.search).has('demo')) {
    root.append(h('div', { class: 'empty-card' }, h('h2', null, 'Keymap editing needs Web Serial'), h('p', null, 'Use Chrome or Edge on desktop (https or http://localhost).')));
    return;
  }
  if (!S.dev) {
    root.append(h('div', { class: 'empty-card' },
      h('h2', null, 'Edit your keymap'),
      h('p', null, 'Change what every key does, rename and reorder layers, no ZMK Studio needed. Connect the serial port of the keyboard (shown as a COM port, “Sofle”).'),
      h('p', { class: 'muted small' }, 'Tip: close any other ZMK Studio tab first. The port can only be used by one page.'),
      h('div', { class: 'empty-actions' }, h('button', { type: 'button', class: 'btn primary lg', onclick: () => connect() }, 'Connect serial port'))));
    return;
  }
  if (S.busy && !S.km) { root.append(h('p', { class: 'muted', style: 'padding:24px' }, 'Reading keymap…')); return; }
  if (!S.km) { root.append(unlockPanel()); return; }
  const kids = [head()];
  if (S.locked) kids.push(h('div', { class: 'notice lockbanner' }, 'Locked again: hold MO L and press the Studio key to keep editing.',
    h('button', { type: 'button', class: 'btn sm', onclick: () => run(async () => { S.locked = await S.dev.isLocked(); }) }, 'Check again')));
  kids.push(h('div', { class: 'kb-main' }, h('section', { class: 'card' }, layerBar(), board(), strip()), palette()));
  root.append(...kids);
}

export function initKeymap(el) {
  root = el; render();
  autoConnect();
  try { navigator.serial?.addEventListener('connect', () => autoConnect()); } catch {}
  document.addEventListener('keydown', (e) => {
    if (S.typeMode && S.sel != null && S.km && !e.target.closest?.('input,select,textarea') && !e.ctrlKey && !e.metaKey) {
      const id = codeToId(e.code);
      if (id != null) { e.preventDefault(); const pos = S.sel; assign(kpB(usage(7, id)), pos); S.sel = Math.min(pos + 1, S.layout.keys.length - 1); return; }
    } if (e.key === 'Escape' && S.sel != null && !e.target.closest?.('input,select,textarea')) { S.sel = null; render(); } });
}
