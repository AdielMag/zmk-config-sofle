// Key labels per layer (generated from config/sofle.keymap; keymap order = position index)
export const LAYER_NAMES = ["BASE", "LOWER", "RAISE", "ADJUST"];
export const LABELS = [["`","1","2","3","4","5","6","7","8","9","0","","Esc","Q","W","E","R","T","Y","U","I","O","P","Bksp","TAB","A","S","D","F","G","H","J","K","L",";","'","Shft","Z","X","C","V","B","Mute","","N","M",",",".","/","Shft","Gui","Alt","Ctl","MO L","Ent","Spc","MO R","Ctl","Alt","Gui"],["Pwr","F1","F2","F3","F4","F5","F6","F7","F8","F9","F10","F11","`","1","2","3","4","5","6","7","8","9","0","F12","TOG","!","@","#","$","%","^","&","*","(",")","|","EFF","=","-","+","{","}","▽","▽","[","]",";",":","\\","▽","Studio","REACT","WALK","BRT-","BRT+","▽","▽","▽","▽","▽"],["BTclr","BT0","BT1","BT2","BT3","BT4","▽","▽","▽","▽","▽","▽","▽","Ins","PrtSc","Menu","▽","▽","PgUp","▽","↑","▽","0","▽","▽","Alt","Ctl","Shft","▽","Caps","PgDn","←","↓","→","Del","Bksp","▽","Undo","Cut","Copy","Paste","▽","▽","▽","▽","▽","▽","▽","▽","▽","▽","▽","▽","▽","▽","▽","▽","▽","▽","▽"],["BTclr","BT0","BT1","BT2","BT3","BT4","","","","","","Studio","","HUD","HUI","SAD","SAI","EFF","WALK","REACT","","","","","","BRD","BRI","","","","","","","","","","","","","","","","TOG","","","","","","","","","","","","","","","","",""]];

// The tables above are only the fallback. The Keymap tab reads the real keymap from the keyboard
// (Studio) and calls applyLive(); the last read is cached so the next start already matches.
// The firmware stores lighting per layer ID (slot), so LAYER_NAMES/LABELS are indexed by layer id and
// LIVE.slots lists the ids the keyboard really has, in keymap order.
const CACHE = 'sofle.keymap.labels';
export const LIVE = { slots: null };
export function applyLive(names, labels, ids) {
  const slots = [];
  names.forEach((n, j) => {
    const id = ids?.[j] ?? j;
    if (id < 0 || id >= LAYER_NAMES.length || !Array.isArray(labels[j]) || labels[j].length !== LABELS[id].length) return;
    LAYER_NAMES[id] = String(n); LABELS[id] = labels[j].slice(); slots.push(id);
  });
  LIVE.slots = slots.length ? slots : null;
}
try { const c = JSON.parse(localStorage.getItem(CACHE) || 'null'); if (c) applyLive(c.names, c.labels, c.ids); } catch {}
export function cacheLive(names, labels, ids) { try { localStorage.setItem(CACHE, JSON.stringify({ names, labels, ids })); } catch {} }
