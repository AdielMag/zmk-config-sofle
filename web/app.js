import * as P from './proto.js';
import { LABELS, LAYER_NAMES } from './labels.js';
import { POS2LED, LED_X, LED_Y, NO_LED, MIRROR } from './layout.js';

const $ = (id) => document.getElementById(id);
const params = new URLSearchParams(location.search);

const MODE_HELP = [
  'TRANS: fall through to the layer below.',
  'OFF: LED black.',
  'SOLID: fixed color.',
  'EFFECT: keep the running effect color.',
  'NO_REACT: color if value > 0 (else effect), no keypress effects on this key.',
];

const S = {
  dev: null, info: null, cfg: null, layer: 0, sel: null,
  mask: 1, top: 0, dirty: false, pollFails: 0,
  pendKeys: new Map(), pendGlobal: null, timers: {},
};

// ---------- messages ----------
function msg(text, kind = 'err', retry) {
  const m = $('msg'); m.hidden = false; m.className = 'msg ' + kind; $('msgText').textContent = text;
  const r = $('msgRetry'); r.hidden = !retry; r.onclick = () => { hideMsg(); retry?.(); };
}
const hideMsg = () => { $('msg').hidden = true; };
$('msgClose').onclick = hideMsg;
function progress(f) { const p = $('progress'); p.hidden = f == null || f >= 1; p.firstElementChild.style.width = (f ?? 0) * 100 + '%'; }
function setDirty(v) { S.dirty = v; $('dirty').hidden = !v; }

// ---------- serialized task queue (keeps multi-step ops atomic) ----------
let tasks = Promise.resolve(); let taskCount = 0;
function enqueue(fn) {
  taskCount++;
  const run = async () => { try { return await fn(); } finally { taskCount--; } };
  const p = tasks.then(run, run);
  tasks = p.catch(() => {});
  return p;
}
async function guarded(fn, retry) {
  try { return await fn(); } catch (e) {
    msg(e.message || String(e), 'err', retry); progress(null);
    if (e.code === 'send') onDisconnected();
    return undefined;
  }
}

// ---------- connection ----------
async function useDevice(hid) {
  if (S.dev) await S.dev.close();
  const dev = new P.Device(hid);
  await dev.open();
  S.dev = dev;
  $('conn').textContent = 'Connected: ' + (hid.productName || 'keyboard'); $('conn').className = 'pill on';
  $('btnConnect').textContent = 'Reconnect';
  await loadAll();
}
async function loadAll() {
  hideMsg();
  const info = await S.dev.info();
  if (info.proto !== 1 || info.cfgVersion !== P.CFG_VERSION || info.cfgSize !== P.CFG_SIZE || info.layers !== 4 || info.positions !== 60)
    throw new P.ProtoError(`Firmware protocol mismatch (proto ${info.proto}, cfg v${info.cfgVersion}, ${info.cfgSize} B). This page supports proto 1 / cfg v2 / ${P.CFG_SIZE} B.`, 'version');
  S.info = info;
  $('fw').textContent = `proto v${info.proto} · cfg v${info.cfgVersion} (${info.cfgSize} B) · ${info.layers} layers · ${info.positions} keys · ${info.leds} LEDs · max brightness ${info.brtMax}`;
  $('gVal').max = info.brtMax;
  const img = await S.dev.readConfig(progress, info); progress(null);
  S.cfg = P.unpackConfig(img);
  setDirty(false);
  $('main').classList.remove('disabled');
  renderAll(); startPoll();
}
async function connect() {
  if (!P.hidSupported()) return;
  try {
    const [hid] = await navigator.hid.requestDevice({ filters: [{ usagePage: P.USAGE_PAGE, usage: P.USAGE }] });
    if (!hid) return;
    await guarded(() => useDevice(hid), connect);
  } catch (e) {
    if (e.name === 'NotFoundError' || /No device selected/i.test(e.message)) return;
    msg('Could not select a device: ' + e.message, 'err');
  }
}
function onDisconnected() {
  stopPoll();
  S.dev = null;
  $('conn').textContent = 'Disconnected'; $('conn').className = 'pill off';
  $('btnConnect').textContent = 'Connect'; $('main').classList.add('disabled');
}
async function autoReconnect() {
  try {
    const list = (await navigator.hid.getDevices()).filter(P.isRgbpkDevice);
    if (list.length && !S.dev) await guarded(() => useDevice(list[0]), connect);
  } catch { /* ignore */ }
}

// ---------- polling ----------
function startPoll() { stopPoll(); S.pollTimer = setInterval(poll, 250); }
function stopPoll() { clearInterval(S.pollTimer); S.pollTimer = null; }
async function poll() {
  if (!S.dev || taskCount > 0 || S.dev.busy > 0 || S.polling) return;
  S.polling = true;
  try {
    const st = await S.dev.state(); S.pollFails = 0;
    if (st.mask !== S.mask || st.top !== S.top) { S.mask = st.mask; S.top = st.top; renderTabs(); }
  } catch (e) {
    if (++S.pollFails === 4) msg('Lost contact with the keyboard (' + e.message + ')', 'err', () => loadAll().catch((x) => msg(x.message)));
  } finally { S.polling = false; }
}

// ---------- live sending ----------
function throttle(name, ms, fn) { clearTimeout(S.timers[name]); S.timers[name] = setTimeout(fn, ms); }
function queueKey(l, p) {
  S.pendKeys.set(l * 100 + p, [l, p]); setDirty(true);
  throttle('key', 50, flushKeys);
}
function flushKeys() {
  if (!S.dev || !S.pendKeys.size) return Promise.resolve();
  const items = [...S.pendKeys.values()]; S.pendKeys.clear();
  return enqueue(() => guarded(async () => {
    for (const [l, p] of items) await S.dev.request(P.CMD.SET_KEY, P.encodeSetKey(l, p, S.cfg.keys[l][p]));
  }));
}
function queueGlobal(fields) {
  S.pendGlobal = Object.assign(S.pendGlobal || {}, fields); setDirty(true);
  throttle('glob', 60, flushGlobal);
}
function flushGlobal() {
  if (!S.dev || !S.pendGlobal) return Promise.resolve();
  const f = S.pendGlobal; S.pendGlobal = null;
  return enqueue(() => guarded(async () => {
    const r = P.parseGlobalReply((await S.dev.request(P.CMD.SET_GLOBAL, P.encodeSetGlobal(f))).payload);
    if (f.val !== undefined && r.val !== S.cfg.g.val) { S.cfg.g.val = r.val; renderGlobal(); }
  }));
}
function queueLayer() {
  setDirty(true);
  throttle('layer', 250, () => {
    if (!S.dev) return;
    enqueue(() => guarded(async () => {
      const img = P.packConfig(S.cfg);
      await S.dev.writeRange(img, P.OFF_LAYERS, 32);
      await S.dev.request(P.CMD.PREVIEW, [P.F_FIX_CRC]);
    }));
  });
}
async function flushAll() { clearTimeout(S.timers.key); clearTimeout(S.timers.glob); await flushKeys(); await flushGlobal(); }

// ---------- rendering ----------
const hsvCss = (h, s, v) => `rgb(${P.hsvToRgb(h, s, v).join(',')})`;
function keyFill(k) {
  if (k.mode === 1) return '#0b0c10';
  if (k.mode === 3) return 'url(#fx)';
  if (k.mode === 0) return '#1e222b';
  return hsvCss(k.hue, k.sat, Math.max(k.val, 0));
}
function textColor(k) {
  if (k.mode === 2 || k.mode === 4) { const [r, g, b] = P.hsvToRgb(k.hue, k.sat, k.val); return r * .3 + g * .6 + b * .1 > 130 ? '#000' : '#fff'; }
  return '#cfd4de';
}

const SC = 1.4, KS = 42, PAD = 8, HALF_W = Math.round(255 * SC) + KS;
const TOTAL_W = HALF_W * 2 + 2 * PAD + 40;
function keyXY(pos) {
  if (pos in MIRROR) { const src = MIRROR[pos], led = POS2LED[src]; return [TOTAL_W - PAD - KS - Math.round(LED_X[led] * SC), PAD + Math.round(LED_Y[led] * SC)]; }
  const led = POS2LED[pos]; return led === NO_LED ? null : [PAD + Math.round(LED_X[led] * SC), PAD + Math.round(LED_Y[led] * SC)];
}
const NS = 'http://www.w3.org/2000/svg';
function el(tag, attrs, parent, text) {
  const e = document.createElementNS(NS, tag); for (const k in attrs) e.setAttribute(k, attrs[k]);
  if (text != null) e.textContent = text; parent?.appendChild(e); return e;
}

function renderBoard() {
  const svg = $('board'); svg.textContent = '';
  svg.setAttribute('viewBox', `0 0 ${TOTAL_W} ${Math.round(203 * SC) + KS + 2 * PAD}`);
  const defs = el('defs', {}, svg);
  const g = el('linearGradient', { id: 'fx', x1: 0, y1: 0, x2: 1, y2: 1 }, defs);
  ['#ff5f6d', '#ffd166', '#06d6a0', '#4cc9f0', '#b185ff'].forEach((c, i, a) => el('stop', { offset: i / (a.length - 1), 'stop-color': c, 'stop-opacity': .55 }, g));
  const labels = LABELS[S.layer];
  for (let pos = 0; pos < P.NUM_POS; pos++) {
    const xy = keyXY(pos); if (!xy) continue;
    const label = labels[pos] ?? '';
    if (pos in MIRROR) {
      const gr = el('g', { class: 'ghost', transform: `translate(${xy[0]},${xy[1]})` }, svg);
      el('rect', { width: KS, height: KS, rx: 7 }, gr); el('text', { x: KS / 2, y: KS / 2 }, gr, label);
      continue;
    }
    const k = S.cfg.keys[S.layer][pos];
    const gr = el('g', { class: 'key' + (k.mode === 0 ? ' trans' : '') + (S.sel === pos ? ' sel' : ''), transform: `translate(${xy[0]},${xy[1]})`, tabindex: 0, role: 'button', 'data-pos': pos,
      'aria-label': `Position ${pos} ${label || 'none'}, ${P.KEY_MODES[k.mode]}` }, svg);
    el('rect', { width: KS, height: KS, rx: 7, fill: keyFill(k) }, gr);
    el('text', { x: KS / 2, y: KS / 2, fill: textColor(k) }, gr, label);
    gr.addEventListener('click', () => selectKey(pos));
    gr.addEventListener('keydown', (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); selectKey(pos); } });
  }
}
function refreshKeyCell(pos) {
  const gr = $('board').querySelector(`.key[data-pos="${pos}"]`); if (!gr) return;
  const k = S.cfg.keys[S.layer][pos];
  gr.firstChild.setAttribute('fill', keyFill(k)); gr.lastChild.setAttribute('fill', textColor(k));
  gr.classList.toggle('trans', k.mode === 0);
}

function renderTabs() {
  const t = $('tabs');
  if (!t.children.length) {
    LAYER_NAMES.forEach((n, i) => {
      const b = document.createElement('button'); b.className = 'tab'; b.setAttribute('role', 'tab');
      b.innerHTML = `<span></span><i class="dot"></i>`; b.firstChild.textContent = n;
      b.onclick = () => { S.layer = i; renderAll(); }; t.appendChild(b);
    });
  }
  [...t.children].forEach((b, i) => {
    b.setAttribute('aria-selected', i === S.layer);
    b.classList.toggle('live', !!(S.mask & (1 << i)));
    b.classList.toggle('top', i === S.top);
    b.title = i === S.top ? 'Active layer on the keyboard' : (S.mask & (1 << i)) ? 'Active (lower)' : '';
  });
}

function selectKey(pos) { S.sel = pos; renderBoard(); renderKey(); }

function renderKey() {
  const pos = S.sel;
  $('keyPanel').style.opacity = pos == null ? .5 : 1;
  ['kHue', 'kSat', 'kVal'].forEach((id) => $(id).disabled = pos == null);
  $('modes').querySelectorAll('button').forEach((b) => b.disabled = pos == null);
  if (pos == null) { $('keyName').textContent = '(click a key)'; $('modeHelp').textContent = ''; return; }
  const k = S.cfg.keys[S.layer][pos];
  $('keyName').textContent = `#${pos} ${LABELS[S.layer][pos] || ''}`;
  $('modes').querySelectorAll('button').forEach((b, i) => b.setAttribute('aria-pressed', i === k.mode));
  $('modeHelp').textContent = MODE_HELP[k.mode];
  $('colorBox').style.opacity = k.mode === 2 || k.mode === 4 ? 1 : .5;
  setSlider('kHue', k.hue, k.hue); setSlider('kSat', k.sat, k.sat); setSlider('kVal', k.val, k.val);
  paintHsv('k', k.hue, k.sat, k.val);
  $('kValNote').textContent = S.info ? `rendered value is clamped to ${S.info.brtMax}/100` : '';
}
function renderLayer() {
  const l = S.cfg.layers[S.layer];
  $('layerName').textContent = LAYER_NAMES[S.layer];
  $('lReact').value = String(l.react === P.LAYER_REACT_INHERIT ? 255 : l.react);
  setSlider('lHue', l.hue); setSlider('lSat', l.sat); setSlider('lVal', l.val);
  paintHsv('l', l.hue, l.sat, l.val);
}
function renderGlobal() {
  const g = S.cfg.g;
  $('gOn').checked = !!g.on; $('gEffect').value = g.effect; $('gReact').value = g.react;
  setSlider('gSpeed', g.speed); setSlider('gHue', g.hue); setSlider('gSat', g.sat); setSlider('gVal', g.val);
  paintHsv('g', g.hue, g.sat, g.val);
}
function renderAll() { renderTabs(); renderBoard(); renderKey(); renderLayer(); renderGlobal(); }

function setSlider(id, v) { $(id).value = v; $(id + 'O').textContent = v; }
function paintHsv(p, h, s, v) {
  $(p + 'Sw').style.background = hsvCss(h, s, v);
  $(p + 'Hue').style.background = 'linear-gradient(90deg,' + [0, 60, 120, 180, 240, 300, 359].map((x) => hsvCss(x, 100, 100)).join(',') + ')';
  $(p + 'Sat').style.background = `linear-gradient(90deg,${hsvCss(h, 0, 100)},${hsvCss(h, 100, 100)})`;
  $(p + 'Val').style.background = `linear-gradient(90deg,#000,${hsvCss(h, s, 100)})`;
}

// ---------- editing handlers ----------
function bindSlider(id, onChange) {
  $(id).addEventListener('input', () => { const v = Number($(id).value); $(id + 'O').textContent = v; onChange(v); });
}
function initUi() {
  P.KEY_MODES.forEach((n, i) => {
    const b = document.createElement('button'); b.textContent = n; b.setAttribute('aria-pressed', 'false');
    b.onclick = () => editKey({ mode: i }); $('modes').appendChild(b);
  });
  P.EFFECTS.forEach((n, i) => $('gEffect').add(new Option(n, i)));
  P.REACTS.forEach((n, i) => { $('gReact').add(new Option(n, i)); $('lReact').add(new Option(n, i)); });
  $('lReact').add(new Option('Inherit global', 255), 0);

  bindSlider('kHue', (v) => editKey({ hue: v })); bindSlider('kSat', (v) => editKey({ sat: v })); bindSlider('kVal', (v) => editKey({ val: v }));
  const editL = (f) => { Object.assign(S.cfg.layers[S.layer], f); const l = S.cfg.layers[S.layer]; paintHsv('l', l.hue, l.sat, l.val); queueLayer(); };
  bindSlider('lHue', (v) => editL({ hue: v })); bindSlider('lSat', (v) => editL({ sat: v })); bindSlider('lVal', (v) => editL({ val: v }));
  $('lReact').onchange = () => editL({ react: Number($('lReact').value) });

  const editG = (f) => { Object.assign(S.cfg.g, f); const g = S.cfg.g; paintHsv('g', g.hue, g.sat, g.val); queueGlobal(f); };
  $('gOn').onchange = () => editG({ on: $('gOn').checked ? 1 : 0 });
  $('gEffect').onchange = () => editG({ effect: Number($('gEffect').value) });
  $('gReact').onchange = () => editG({ react: Number($('gReact').value) });
  bindSlider('gSpeed', (v) => editG({ speed: v })); bindSlider('gHue', (v) => editG({ hue: v }));
  bindSlider('gSat', (v) => editG({ sat: v })); bindSlider('gVal', (v) => editG({ val: v }));

  $('btnConnect').onclick = connect;
  $('btnSave').onclick = () => guarded(async () => {
    await flushAll(); clearTimeout(S.timers.layer);
    await enqueue(() => S.dev.request(P.CMD.SAVE, [0]));
    setDirty(false); msg('Saved to keyboard.', 'ok');
  });
  $('btnReload').onclick = () => guarded(async () => { await flushAll(); await enqueue(() => loadAll()); });
  $('btnWalk').onclick = () => guarded(() => enqueue(() => S.dev.request(P.CMD.WALK)));
  $('btnDefaults').onclick = () => {
    if (!confirm('Restore factory colors and effects? This overwrites the saved config on the keyboard.')) return;
    guarded(async () => {
      await flushAll(); clearTimeout(S.timers.layer);
      await enqueue(async () => { await S.dev.request(P.CMD.DEFAULTS); });
      await enqueue(() => loadAll());
      msg('Defaults restored.', 'ok');
    });
  };
  $('btnExport').onclick = () => {
    const blob = new Blob([JSON.stringify(P.configToJson(S.cfg), null, 1)], { type: 'application/json' });
    const a = document.createElement('a'); a.href = URL.createObjectURL(blob); a.download = 'sofle-rgb.json'; a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 1000);
  };
  $('btnImport').onclick = () => $('file').click();
  $('file').onchange = async () => {
    const f = $('file').files[0]; $('file').value = ''; if (!f) return;
    let cfg;
    try { cfg = P.configFromJson(JSON.parse(await f.text())); } catch (e) { msg('Import failed: ' + e.message); return; }
    guarded(async () => {
      await flushAll();
      await enqueue(async () => {
        const img = P.packConfig(cfg);
        await S.dev.writeRange(img, 0, img.length, progress); progress(null);
        await S.dev.request(P.CMD.PREVIEW, [P.F_FIX_CRC]);
      });
      S.cfg = cfg; setDirty(true); renderAll(); msg('Imported and previewing. Press Save to keep it.', 'info');
    });
  };
}
function editKey(f) {
  if (S.sel == null) return;
  const k = S.cfg.keys[S.layer][S.sel];
  if (f.mode !== undefined && f.mode !== k.mode && (f.mode === 2 || f.mode === 4) && k.val === 0) f.val = 100;
  Object.assign(k, f);
  if (f.mode !== undefined) renderKey(); else { paintHsv('k', k.hue, k.sat, k.val); }
  refreshKeyCell(S.sel);
  queueKey(S.layer, S.sel);
}

// ---------- boot ----------
async function boot() {
  if (params.has('selftest')) {
    document.querySelector('header').hidden = true; $('main').hidden = true;
    const box = $('selftest'); box.hidden = false; box.textContent = 'Running self tests...';
    const { runAll } = await import('./selftest.js');
    const res = await runAll(); box.textContent = '';
    for (const r of res) { const d = document.createElement('div'); d.className = r.ok ? 'ok' : 'fail'; d.textContent = (r.ok ? 'PASS ' : 'FAIL ') + r.name + (r.ok ? '' : ' -> ' + r.error); box.appendChild(d); }
    const h = document.createElement('h3'); const fails = res.filter((r) => !r.ok).length;
    h.textContent = fails ? `${fails} FAILED` : `All ${res.length} passed`; box.appendChild(h);
    return;
  }
  if (!P.hidSupported()) {
    $('unsupported').hidden = false; $('btnConnect').disabled = true; $('main').hidden = true; return;
  }
  S.cfg = P.defaultConfig();
  initUi();
  renderAll();
  navigator.hid.addEventListener('disconnect', (e) => { if (S.dev && e.device === S.dev.hid) { onDisconnected(); msg('Keyboard disconnected.', 'err', connect); } });
  navigator.hid.addEventListener('connect', (e) => { if (!S.dev && P.isRgbpkDevice(e.device)) autoReconnect(); });
  window.addEventListener('beforeunload', (e) => { if (S.dirty) { e.preventDefault(); e.returnValue = ''; } });
  autoReconnect();
}
boot();
