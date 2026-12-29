// The bank maker page: its state, screens and recording. The speech itself is
// the module's C++ (cvspeak_web.cpp, through lib.js).

import { highPass, LIMITS, loadCore, normalize, parsePhrases, parseWav, parseWords, readUf2, readZip, tokens, WordListener, writeWav, writeZip } from './lib.js';

const $ = (id) => document.getElementById(id);
const newId = () => Math.random().toString(36).slice(2, 10);

// h('button', {id, onclick}, 'text', child…)
function h(tag, props = {}, ...children) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(props)) {
    if (k.startsWith('aria-') || k === 'for') e.setAttribute(k, v);
    else e[k] = v;
  }
  e.append(...children.filter((c) => c !== null && c !== undefined));
  return e;
}

let toastTimer;
function toast(text) {
  $('toast').textContent = text;
  $('toast').hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { $('toast').hidden = true; }, Math.max(4000, text.length * 70));
}

// ---- state ------------------------------------------------------------------------
// A word: {id, name, hint, audio, start, end, enc}. audio is {id, samples, rate, peak}
// and never changes once made, so undo can keep old copies cheaply. start and end are
// the trim, in samples. enc is the encoded speech, null until there is a usable recording.

let core;
// name, words and phrases are the bank being edited. shelf holds the other banks made
// here, {name, words, phrases}, and slot is this bank's place among them. extras are
// finished banks from files: {name, words, phrases (counts), bytes, file}.
const blank = (name = 'MY WORDS') => ({ name, words: [], phrases: [] });
let state = { ...blank(), shelf: [], slot: 0, extras: [] };
let selected = null;               // word id with its editor open
let target = { kind: 'none' };     // what Speak plays: {kind: 'word', id} or {kind: 'phrase', index}
const undoStack = [];
let previewStale = true;

const copy = (s) => ({ ...s, words: s.words.map((w) => ({ ...w })), phrases: [...s.phrases], shelf: [...s.shelf], extras: [...s.extras] });
const current = () => ({ name: state.name, words: state.words, phrases: state.phrases });
const allBanks = () => state.shelf.toSpliced(state.slot, 0, current());
// Makes bank k of `list` the one being edited.
function choose(list, k) {
  state = { ...state, ...list[k], shelf: list.toSpliced(k, 1), slot: k };
  selected = null;
  target = { kind: 'none' };
}
function freeName(name) {
  const used = new Set([...allBanks(), ...state.extras].map((b) => b.name));
  let out = name;
  for (let n = 2; used.has(out); ++n) out = `${name.slice(0, LIMITS.bankName - 1 - String(n).length)} ${n}`;
  return out;
}
const byName = () => new Map(state.words.map((w) => [w.name, w]));
const spoken = () => state.words.filter((w) => w.enc);

function commit(change) {
  undoStack.push(copy(state));
  if (undoStack.length > 40) undoStack.shift();
  change();
  changed();
}
function changed() {
  previewStale = true;
  save();
  refresh();
}
function undo() {
  if (!undoStack.length) return;
  state = undoStack.pop();
  $('toast').hidden = true;
  if (!state.words.some((w) => w.id === selected)) selected = null;
  changed();
}

function encode(w) {
  w.enc = w.audio ? core.encode(w.audio.samples.subarray(w.start, w.end), w.audio.rate) : null;
}
// Brings a quiet recording up to a normal level; loud ones are left alone. Browsers can
// deliver the microphone 40 dB down (Firefox and Safari on a Mac), whatever System Settings shows.
const LEVEL = 0.7;
function loudEnough(samples) {
  let peak = 0;
  for (const v of samples) peak = Math.max(peak, Math.abs(v));
  return peak > 0 && peak < LEVEL ? samples.map((v) => (v * LEVEL) / peak) : samples;
}
function setAudio(w, samples, rate, start = 0, end = samples.length) {
  let peak = 0;
  for (const v of samples) peak = Math.max(peak, Math.abs(v));
  w.audio = { id: newId(), samples, rate, peak };
  w.start = start;
  w.end = end;
  encode(w);
}

// Adds a word unless it's there already; returns it, or null if the name can't be used.
function addWord(name, hint = '') {
  if (!name || name.length > LIMITS.name) return null;
  let w = state.words.find((x) => x.name === name);
  if (!w) {
    w = { id: newId(), name, hint, audio: null, start: 0, end: 0, enc: null };
    state.words.push(w);
  }
  return w;
}

// The bank's words are those with a recording; its phrases, those whose words all are.
function bankParts(b = state) {
  const words = b.words.filter((w) => w.enc), index = new Map(words.map((w, i) => [w.name, i]));
  const phrases = [], phraseIndex = new Map();
  b.phrases.forEach((text, i) => {
    const ids = tokens(text).map((t) => index.get(t));
    if (!ids.length || ids.includes(undefined)) return;
    phraseIndex.set(i, phrases.length);
    phrases.push({ text, words: ids });
  });
  return { words, index, phrases, phraseIndex };
}
function bankImage(b) {
  const { words, phrases } = bankParts(b);
  return words.length ? core.bank(b.name, words, phrases) : null;
}
let preview = null;
function getPreview() {
  if (previewStale) {
    const parts = bankParts();
    const image = parts.words.length ? core.bank(state.name, parts.words, parts.phrases) : null;
    if (image) core.open(image);
    preview = image && { ...parts, size: image.length };
    previewStale = false;
  }
  return preview;
}

// ---- saving in the browser ------------------------------------------------------------

let db = null, saveTimer, mayStore = true, asked = false;
const storedAudio = new Set();
const done = (r) => new Promise((ok, no) => { r.onsuccess = () => ok(r.result); r.onerror = () => no(r.error); });

async function openDb() {
  const r = indexedDB.open('cvspeak-bank-maker', 1);
  r.onupgradeneeded = () => { r.result.createObjectStore('project'); r.result.createObjectStore('audio'); };
  db = await done(r);
}
// Only one tab saves, so two can't overwrite each other.
function claimTab() {
  if (!navigator.locks) return Promise.resolve(true);
  return new Promise((ok) => {
    navigator.locks.request('cvspeak-bank-maker', { ifAvailable: true }, (lock) => {
      ok(!!lock);
      return lock ? new Promise(() => {}) : undefined;
    });
  });
}
function save() {
  if (!db || !mayStore) return;
  $('saved').textContent = 'Saving…';
  clearTimeout(saveTimer);
  saveTimer = setTimeout(saveNow, 300);
}
async function saveNow() {
  clearTimeout(saveTimer);
  saveTimer = null;
  try {
    const tx = db.transaction(['project', 'audio'], 'readwrite');
    const finished = new Promise((ok, no) => { tx.oncomplete = ok; tx.onerror = tx.onabort = () => no(tx.error); });
    const fresh = [];
    for (const { audio } of allBanks().flatMap((b) => b.words)) {
      if (audio && !storedAudio.has(audio.id)) { tx.objectStore('audio').put(audio.samples, audio.id); fresh.push(audio.id); }
    }
    const light = (b) => ({ ...b, words: b.words.map(({ audio, ...w }) => ({ ...w, audio: audio && { id: audio.id, rate: audio.rate, peak: audio.peak } })) });
    tx.objectStore('project').put({ ...light(state), shelf: state.shelf.map(light) }, 'current');
    await finished;
    fresh.forEach((id) => storedAudio.add(id));
    $('saved').textContent = 'Saved in this browser';
    if (fresh.length && !asked) { asked = true; navigator.storage?.persist?.(); }
  } catch (e) {
    $('saved').textContent = 'Not saved: this browser is out of space. Save the recordings below.';
  }
}
async function restore() {
  const p = await done(db.transaction('project').objectStore('project').get('current'));
  const audio = db.transaction('audio').objectStore('audio');
  const [keys, values] = await Promise.all([done(audio.getAllKeys()), done(audio.getAll())]);
  const samples = new Map(keys.map((k, i) => [k, values[i]]));
  if (p) {
    const whole = (b) => ({ ...b, words: b.words.map((w) => {
      const s = w.audio && samples.get(w.audio.id);
      return s ? { ...w, audio: { ...w.audio, samples: s } } : { ...w, audio: null, enc: null };
    }) });
    state = { ...state, ...whole(p), shelf: (p.shelf || []).map(whole) };
    // Saved before 2026-12-27: an extra was a whole file.
    state.extras = state.extras.flatMap((x) => (x.banks ? core.split(x.bytes).map((b) => ({ ...b, file: x.file })) : [x]));
  }
  const used = new Set(allBanks().flatMap((b) => b.words).map((w) => w.audio?.id));
  const spare = keys.filter((k) => !used.has(k));
  if (spare.length && mayStore) {
    const store = db.transaction('audio', 'readwrite').objectStore('audio');
    spare.forEach((k) => store.delete(k));
  }
  used.forEach((id) => id && storedAudio.add(id));
}

// ---- sound out -------------------------------------------------------------------------

let ctx = null, source = null, playing = null;
const audioCtx = () => {
  ctx ??= new AudioContext();
  if (ctx.state !== 'running') ctx.resume();
  return ctx;
};
function stop() {
  if (source) { source.onended = null; source.stop(); source = null; }
  playing = null;
  drawScreen();
}
function play(samples, rate, info = null) {
  const c = audioCtx();
  stop();
  if (!samples.length) return;
  const buffer = c.createBuffer(1, samples.length, rate);
  buffer.copyToChannel(samples, 0);
  source = c.createBufferSource();
  source.buffer = buffer;
  source.connect(c.destination);
  source.onended = stop;
  source.start();
  playing = info && { ...info, from: c.currentTime, rate };
  drawScreen();
  if (playing) requestAnimationFrame(follow);
}
function follow() {
  if (!playing) return;
  drawScreen();
  requestAnimationFrame(follow);
}

const KNOBS = [
  { id: 'pitch', label: 'Pitch', min: -24, max: 24, step: 1, value: -12, show: (v) => 'C C# D D# E F F# G G# A A# B'.split(' ')[(v + 120) % 12] + Math.floor(4 + v / 12) },
  { id: 'speed', label: 'Speed', min: -2, max: 2, step: 0.05, value: 0, show: (v) => (2 ** v).toFixed(2) + '×' },
  { id: 'formant', label: 'Formant', min: -1, max: 1, step: 0.05, value: 0, show: (v) => (v > 0 ? '+' : '') + v.toFixed(2) + ' oct' },
  { id: 'bend', label: 'Bend', min: 0, max: 1, step: 0.01, value: 0, show: (v) => Math.round(v * 100) + '%' },
  { id: 'intone', label: 'Intonation', min: 0, max: 1, step: 0.01, value: 1, show: (v) => Math.round(v * 100) + '%' },
  { id: 'chirp', label: 'Chirp', min: 0, max: 1, step: 0.05, value: 0.5, show: (v) => Math.round(v * 100) + '%' },
];
const voice = Object.fromEntries(KNOBS.map((k) => [k.id, k.value]));

function speak(t = target) {
  const p = getPreview();
  if (!p) return;
  let mode = 0, index;
  if (t.kind === 'phrase') {
    mode = 1;
    index = p.phraseIndex.get(t.index);
  } else {
    index = p.index.get(state.words.find((w) => w.id === t.id)?.name);
  }
  if (index === undefined) return;
  target = t;
  const rate = audioCtx().sampleRate;
  const { audio, starts } = core.speak(mode, index, rate, { ...voice, pitch: voice.pitch / 12 });
  play(audio, rate, { mode, index, starts });
  updateSpeak();
}

// ---- the module's screen ------------------------------------------------------------------

function paint(bits) {
  const g = $('screen').getContext('2d'), img = g.createImageData(128, 64);
  for (let y = 0; y < 64; ++y) {
    for (let x = 0; x < 128; ++x) {
      const on = (bits[(y >> 3) * 128 + x] >> (y & 7)) & 1;
      img.data.set(on ? [232, 244, 255, 255] : [5, 5, 5, 255], (y * 128 + x) * 4);
    }
  }
  g.putImageData(img, 0, 0);
}
function drawScreen() {
  const p = getPreview();
  if (playing && p) {
    const at = (ctx.currentTime - playing.from) * playing.rate;
    let position = 0;
    while (position + 1 < playing.starts.length && playing.starts[position + 1] <= at) ++position;
    return paint(core.screen(playing.mode, playing.index, position));
  }
  if (target.kind === 'phrase' && p?.phraseIndex.has(target.index)) return paint(core.screen(1, p.phraseIndex.get(target.index), -1));
  const w = state.words.find((x) => x.id === target.id);
  if (w && p?.index.has(w.name)) return paint(core.screen(0, p.index.get(w.name), -1));
  if (w) return paint(core.message('WORD', w.name, 'NOT RECORDED YET'));
  if (p) return paint(core.screen(0, 0, -1));
  paint(core.message('CVSPEAK', state.name, state.words.length ? 'RECORD YOUR WORDS' : 'NO WORDS YET'));
}
function updateSpeak() {
  const p = getPreview();
  $('speak').disabled = !p || (target.kind === 'phrase' ? !p.phraseIndex.has(target.index)
    : !state.words.find((w) => w.id === target.id)?.enc);
}

// ---- drawing the page -------------------------------------------------------------------------

// Leaving an edited field redraws the page. If a press on a button is what ended
// the edit, wait for its click: redrawing first would replace the button and lose it.
let refreshTimer, pressing = false, redraw = false;
function refresh() {
  redraw = true;
  clearTimeout(refreshTimer);
  if (!pressing) refreshTimer = setTimeout(render, 0);
}
addEventListener('pointerdown', () => { pressing = true; }, true);
for (const type of ['pointerup', 'pointercancel']) {
  addEventListener(type, () => { pressing = false; if (redraw) refresh(); }, true);
}

function render() {
  redraw = false;
  const focus = document.activeElement?.id;
  if ($('bankName') !== document.activeElement) $('bankName').value = state.name;
  $('undo').disabled = !undoStack.length;
  if (target.kind === 'none' && spoken().length) target = { kind: 'word', id: spoken()[0].id };
  renderBanks();
  renderWords();
  renderPhrases();
  renderDownload();
  updateSpeak();
  if (!playing) drawScreen();
  if (focus && document.activeElement?.id !== focus) $(focus)?.focus({ preventScroll: true });
}

function renderBanks() {
  const list = allBanks();
  $('banks').replaceChildren(...list.map((b, i) => h('button', { id: 'bank-' + i, 'aria-current': i === state.slot, onclick: () => {
    if (i === state.slot) return;
    stop();
    choose(list, i);
    changed();
  } }, b.name)), h('button', { id: 'newBank', className: 'new', onclick: () => {
    commit(() => choose([...allBanks(), blank(freeName('MY WORDS'))], list.length));
    toast('Started a new bank. Your other banks are kept, and go in the same download.');
    $('addWords').focus();
  } }, '+ New bank'));
  $('deleteBank').disabled = list.length === 1 && !state.words.length && !state.phrases.length;
}

function peaks(audio, from, to, n) {
  const out = new Float32Array(n), step = (to - from) / n;
  for (let i = 0; i < n; ++i) {
    let m = 0;
    for (let k = Math.floor(from + i * step), e = from + (i + 1) * step; k < e; ++k) m = Math.max(m, Math.abs(audio.samples[k] || 0));
    out[i] = m;
  }
  return out;
}
function drawWave(canvas, audio, from, to, color) {
  const dpr = Math.min(2, devicePixelRatio || 1);
  const width = canvas.clientWidth, height = canvas.clientHeight;
  if (!width) return;
  canvas.width = width * dpr;
  canvas.height = height * dpr;
  const g = canvas.getContext('2d'), n = Math.floor(width / 3), p = peaks(audio, from, to, n);
  const top = Math.max(0.02, audio.peak);
  g.scale(dpr, dpr);
  g.fillStyle = color;
  p.forEach((v, i) => { const a = Math.max(1, (v / top) * height * 0.92); g.fillRect(i * 3, (height - a) / 2, 2, a); });
}
// Rows draw their waveform when they first come into view.
const waves = new IntersectionObserver((seen) => {
  for (const s of seen) {
    if (!s.isIntersecting) continue;
    waves.unobserve(s.target);
    const w = state.words.find((x) => x.id === s.target.dataset.word);
    if (w?.audio) drawWave(s.target, w.audio, w.start, w.end, getComputedStyle(s.target).color);
  }
}, { rootMargin: '200px' });

function problem(w) {
  if (!w.audio) return '';
  if (!w.enc) return 'Silent: nothing to hear between the trim marks';
  if (w.audio.peak >= 0.999) return 'Clipped: record it a little quieter';
  if (w.audio.peak < 0.004) return 'Very quiet: move closer to the mic';
  if (w.enc.frames > 160) return 'Long, over 4 seconds: is it one word?';
  return '';
}

function renderWords() {
  const { words } = state;
  $('empty').hidden = words.length > 0;
  const missing = words.filter((w) => !w.audio).length;
  $('wordCount').textContent = words.length
    ? `${spoken().length} of ${words.length} recorded` : '';
  $('recordMissing').disabled = !words.length;
  $('recordMissing').textContent = missing && missing < words.length ? `Record the ${missing} missing` : missing || !words.length ? 'Record words' : 'Record them all again';
  $('recordMissing').className = missing || !words.length ? 'primary' : '';
  waves.disconnect();
  const rows = [];
  words.forEach((w, i) => {
    if (i % 12 === 0 && words.length > 12) {
      const v = i / 12;
      rows.push(h('li', { className: 'octave' }, v === 0 ? 'SEL CV from 0 V, one word per semitone' : `SEL CV from ${v} V`));
    }
    rows.push(wordRow(w, i));
  });
  $('words').replaceChildren(...rows);
  $('words').querySelectorAll('canvas.wave').forEach((c) => waves.observe(c));
  const w = words.find((x) => x.id === selected);
  if (w?.audio) drawEditor(w);
}

function wordRow(w, i) {
  const open = w.id === selected, bad = problem(w);
  const num = h('span', { className: 'num', title: 'Drag to move' }, String(i + 1));
  num.onpointerdown = (e) => dragWord(e, w);
  const mid = w.audio && w.enc
    ? h('canvas', { className: 'wave mid' }) : h('span', { className: 'mid state' + (bad ? ' warn' : '') }, bad || 'Not recorded');
  if (w.audio && w.enc) mid.dataset.word = w.id;
  const li = h('li', { className: 'word' + (open ? ' sel' : '') },
    h('div', { className: 'line' }, num,
      h('button', { id: 'w-' + w.id, className: 'name' + (bad ? ' warn' : ''), 'aria-expanded': open, title: bad || 'Edit', onclick: () => {
        selected = open ? null : w.id;
        target = { kind: 'word', id: w.id };
        stop();
        render();
      } }, w.name),
      mid,
      h('span', { className: 'btns' },
        w.enc ? h('button', { id: 'p-' + w.id, 'aria-label': `Speak ${w.name}`, onclick: () => speak({ kind: 'word', id: w.id }) }, 'Speak') : null,
        h('button', { id: 'r-' + w.id, 'aria-label': `Record ${w.name}`, onclick: () => openRecorder([w.id]) }, 'Record'),
        h('button', { id: 'd-' + w.id, className: 'x', title: 'Delete', 'aria-label': `Delete ${w.name}`, onclick: () => deleteWord(w) }, '✕'))));
  li.dataset.id = w.id;
  if (open) li.append(editor(w, i, bad));
  return li;
}

function editor(w, i, bad) {
  const field = (id, label, value, onchange, props = {}) =>
    h('label', { className: props.short ? 'short' : '' }, label, h('input', { id, value, autocomplete: 'off', autocorrect: 'off', autocapitalize: 'off', spellcheck: false, onchange, ...props }));
  const trimField = (id, label, key) => field(id, label, (w[key] / w.audio.rate).toFixed(2), (e) => {
    const v = Math.round(Number(e.target.value) * w.audio.rate);
    setTrim(w, key === 'start' ? v : w.start, key === 'end' ? v : w.end);
  }, { type: 'number', step: 0.01, min: 0, short: true });
  const move = (to) => commit(() => {
    if (!removeWord(w)) return;
    state.words.splice(Math.max(0, Math.min(state.words.length, to)), 0, w);
  });
  const box = h('div', { className: 'editor' });
  if (w.audio) {
    const canvas = h('canvas', { id: 'bigWave' });
    const big = h('div', { className: 'big' }, canvas);
    big.onpointerdown = (e) => dragTrim(e, w, canvas);
    box.append(big);
  }
  box.append(h('div', { className: 'fields' },
    field('edName', 'Word', w.name, (e) => rename(w, e.target.value), { maxLength: LIMITS.name }),
    field('edHint', 'How to say it (a note for recording)', w.hint, (e) => commit(() => { w.hint = e.target.value.trim(); })),
    field('edPos', 'Position', i + 1, (e) => move(Math.round(Number(e.target.value)) - 1), { type: 'number', min: 1, max: state.words.length, short: true }),
    w.audio ? trimField('edStart', 'Start (s)', 'start') : null,
    w.audio ? trimField('edEnd', 'End (s)', 'end') : null));
  if (w.audio) {
    box.append(h('p', { className: 'note' + (bad ? ' warn' : '') }, bad ? bad + '.' :
      `${((w.end - w.start) / w.audio.rate).toFixed(2)} s, ${w.enc.data.length} bytes in the bank. Drag the ends of the waveform to trim it.`));
  }
  box.append(h('div', { className: 'row wrap' },
    w.audio ? h('button', { id: 'edRaw', onclick: () => play(w.audio.samples.slice(w.start, w.end).map((v) => v * Math.min(100, 0.8 / (w.audio.peak || 1))), w.audio.rate) }, 'Play the recording') : null,
    w.audio ? h('button', { id: 'edWhole', disabled: w.start === 0 && w.end === w.audio.samples.length, onclick: () => setTrim(w, 0, w.audio.samples.length) }, 'Undo the trim') : null,
    h('button', { id: 'edUp', disabled: i === 0, onclick: () => move(i - 1) }, 'Move up'),
    h('button', { id: 'edDown', disabled: i === state.words.length - 1, onclick: () => move(i + 1) }, 'Move down'),
    h('button', { id: 'edDelete', onclick: () => deleteWord(w) }, 'Delete')));
  return box;
}

function removeWord(w) {
  const i = state.words.findIndex((x) => x.id === w.id);
  if (i >= 0) state.words.splice(i, 1);
  return i >= 0;
}
function deleteWord(w) {
  commit(() => { removeWord(w); if (selected === w.id) selected = null; if (target.id === w.id) target = { kind: 'none' }; });
  toast(`${w.name} deleted. Undo brings it back.`);
}

function rename(w, text) {
  const name = normalize(text);
  if (name === w.name) return refresh();
  if (!name || byName().has(name)) {
    toast(name ? `${name} is already in the bank, so ${w.name} keeps its name. Press ✕ to delete it.` : 'A word needs letters or digits.');
    return refresh();
  }
  commit(() => {
    const old = w.name;
    w.name = name;
    state.phrases = state.phrases.map((p) => tokens(p).map((t) => (t === old ? name : t)).join(' '));
  });
}

function setTrim(w, start, end) {
  const min = Math.round(w.audio.rate * 0.05), n = w.audio.samples.length;
  if (!Number.isFinite(start) || !Number.isFinite(end)) return refresh();
  start = Math.max(0, Math.min(start, n - min));
  end = Math.min(n, Math.max(end, start + min));
  if (start === w.start && end === w.end) return refresh();
  commit(() => { w.start = start; w.end = Math.max(end, start + 1); encode(w); });
}
function drawEditor(w, start = w.start, end = w.end) {
  const canvas = $('bigWave');
  if (!canvas?.clientWidth) return;
  drawWave(canvas, w.audio, 0, w.audio.samples.length, '#ffffff');
  const g = canvas.getContext('2d'), W = canvas.clientWidth, H = canvas.clientHeight;
  const x = (s) => (s / w.audio.samples.length) * W;
  g.fillStyle = 'rgb(5 5 5 / .72)';
  g.fillRect(0, 0, x(start), H);
  g.fillRect(x(end), 0, W, H);
  g.fillStyle = '#ff6b5e';
  g.fillRect(Math.min(W - 3, x(start)), 0, 3, H);
  g.fillRect(Math.max(0, x(end) - 3), 0, 3, H);
}
function dragTrim(e, w, canvas) {
  e.preventDefault();
  const box = canvas.getBoundingClientRect(), n = w.audio.samples.length;
  const at = (ev) => Math.round(Math.max(0, Math.min(1, (ev.clientX - box.left) / box.width)) * n);
  let start = w.start, end = w.end;
  const left = Math.abs(at(e) - start) < Math.abs(at(e) - end);
  const min = Math.min(n, Math.round(w.audio.rate * 0.05));
  const move = (ev) => {
    if (left) start = Math.max(0, Math.min(at(ev), end - min));
    else end = Math.min(n, Math.max(at(ev), start + min));
    drawEditor(w, start, end);
  };
  canvas.setPointerCapture(e.pointerId);
  canvas.onpointermove = move;
  canvas.onpointerup = () => {
    canvas.onpointermove = canvas.onpointerup = canvas.onpointercancel = null;
    setTrim(w, start, end);
    if (w.enc) speak({ kind: 'word', id: w.id });
  };
  canvas.onpointercancel = () => { canvas.onpointermove = canvas.onpointerup = canvas.onpointercancel = null; drawEditor(w); };
  move(e);
}
function dragWord(e, w) {
  e.preventDefault();
  const handle = e.currentTarget;
  let over = null;
  handle.setPointerCapture(e.pointerId);
  handle.onpointermove = (ev) => {
    if (ev.clientY < 60) scrollBy(0, -14);
    if (ev.clientY > innerHeight - 60) scrollBy(0, 14);
    const row = document.elementFromPoint(ev.clientX, ev.clientY)?.closest('.word');
    if (row === over) return;
    over?.classList.remove('over');
    over = row;
    over?.classList.add('over');
  };
  const end = (drop) => {
    handle.onpointermove = handle.onpointerup = handle.onpointercancel = null;
    over?.classList.remove('over');
    const to = over && state.words.findIndex((x) => x.id === over.dataset.id);
    if (!drop || to === null || state.words[to] === w) return;
    commit(() => {
      const from = state.words.indexOf(w);
      if (from < 0) return;
      state.words.splice(from, 1);
      state.words.splice(to, 0, w);
    });
  };
  handle.onpointerup = () => end(true);
  handle.onpointercancel = () => end(false);
}

let palettePhrase = null;  // index of the phrase that tapped words go to; null = the new one
function renderPhrases() {
  const known = byName();
  $('phrases').replaceChildren(...state.phrases.map((text, i) => {
    const absent = [...new Set(tokens(text).filter((t) => !known.has(t)))];
    const silent = [...new Set(tokens(text).filter((t) => known.has(t) && !known.get(t).enc))];
    let gone = false;  // emptied, but still on the page until the redraw
    const input = h('input', { id: 'phrase-' + i, value: text, autocomplete: 'off', autocorrect: 'off', spellcheck: false, 'aria-label': `Phrase ${i + 1}`,
      onfocus: () => { palettePhrase = i; },
      onchange: (e) => commit(() => {
        const t = tokens(e.target.value).join(' ');
        if (t) state.phrases[i] = t;
        else { state.phrases.splice(i, 1); gone = true; }
      }) });
    const move = (to) => !gone && commit(() => { const [p] = state.phrases.splice(i, 1); state.phrases.splice(to, 0, p); });
    return h('li', { className: 'phrase' },
      h('div', { className: 'row' }, input,
        h('button', { id: 'pp-' + i, disabled: !!(absent.length || silent.length), onclick: () => speak({ kind: 'phrase', index: i }) }, 'Speak'),
        h('button', { id: 'pu-' + i, disabled: i === 0, 'aria-label': 'Move the phrase up', onclick: () => move(i - 1) }, '↑'),
        h('button', { id: 'pd-' + i, disabled: i === state.phrases.length - 1, 'aria-label': 'Move the phrase down', onclick: () => move(i + 1) }, '↓'),
        h('button', { id: 'px-' + i, 'aria-label': `Delete phrase ${i + 1}`, onclick: () => {
          if (gone) return;
          commit(() => { state.phrases.splice(i, 1); if (target.kind === 'phrase') target = { kind: 'none' }; });
          toast('Phrase deleted. Undo brings it back.');
        } }, 'Delete')),
      absent.length ? h('p', { className: 'warn' }, `Not in the bank: ${absent.join(', ')}`,
        h('button', { id: 'pa-' + i, onclick: () => commit(() => absent.forEach((n) => addWord(n))) }, absent.length === 1 ? 'Add it' : 'Add them')) : null,
      silent.length ? h('p', { className: 'warn' }, `Not recorded yet: ${silent.join(', ')}`,
        h('button', { id: 'ps-' + i, onclick: () => openRecorder(silent.map((n) => known.get(n).id)) }, silent.length === 1 ? 'Record it' : 'Record them')) : null);
  }));
  $('paletteBox').hidden = !state.words.length;
  $('palette').replaceChildren(...state.words.map((w) => h('button', { type: 'button', onclick: () => {
    if (palettePhrase !== null && state.phrases[palettePhrase] !== undefined) {
      const i = palettePhrase;
      return commit(() => { state.phrases[i] += ' ' + w.name; });
    }
    $('newPhrase').value = ($('newPhrase').value.trim() + ' ' + w.name).trim();
  } }, w.name)));
}

const kb = (n) => (n < 1024 ? `${n} bytes` : n < 1048576 ? `${(n / 1024).toFixed(1)} KB` : `${(n / 1048576).toFixed(2)} MB`);
const plural = (n, one, many = one + 's') => `${n} ${n === 1 ? one : many}`;
const sizes = new WeakMap();  // word list -> bank size, for the banks not being edited
function renderDownload() {
  const p = getPreview(), extras = state.extras;
  const mine = allBanks().map((b, i) => {
    if (i === state.slot) return { ...b, count: p?.words.length || 0, lines: p?.phrases.length || 0, size: p?.size || 0 };
    if (!sizes.has(b.words)) {
      const parts = bankParts(b);
      sizes.set(b.words, { count: parts.words.length, lines: parts.phrases.length, size: bankImage(b)?.length || 0 });
    }
    return { ...b, ...sizes.get(b.words) };
  });
  const ready = mine.filter((b) => b.count), banks = ready.length + extras.length;
  const size = [...ready.map((b) => b.size), ...extras.map((x) => x.bytes.length)].reduce((a, n) => a + n, 0);
  $('total').textContent = banks ? `${plural(banks, 'bank')}, ${kb(size)} of the module's 3 MB` : 'Record a word first';
  const notes = [];
  for (const b of ready) {
    const words = b.words.length - b.count, phrases = b.phrases.length - b.lines;
    if (words) notes.push(`${b.name}: ${plural(words, 'word has', 'words have')} no usable recording and will be left out.`);
    if (phrases) notes.push(`${b.name}: ${plural(phrases, 'phrase uses', 'phrases use')} missing words and will be left out.`);
  }
  if (banks > LIMITS.banks) notes.push(`That's ${banks} banks: a file can hold ${LIMITS.banks}. Remove some below.`);
  if (size > LIMITS.flash) notes.push('This is more than the module can hold. It will still load in VCV Rack.');
  $('problems').replaceChildren(...notes.map((n) => h('p', { className: 'warn' }, n)));
  $('extras').replaceChildren(
    ...mine.map((b) => h('li', {}, h('span', {}, h('b', {}, b.name), b.count ? ` ${plural(b.count, 'word')}, ${plural(b.lines, 'phrase')}` : ' nothing recorded yet: not included'),
      h('span', { className: 'state' }, 'Made here'))),
    ...extras.map((x, i) => h('li', {},
      h('span', {}, h('b', {}, x.name), ` ${plural(x.words, 'word')}, ${plural(x.phrases, 'phrase')}, from ${x.file}`),
      h('button', { id: 'x-' + i, 'aria-label': `Remove ${x.name}`, onclick: () => commit(() => state.extras.splice(i, 1)) }, 'Remove'))),
    h('li', {}, h('span', {}, h('b', {}, 'BUILT-IN'), ' always on the module')));
  $('getUf2').disabled = !banks || banks > LIMITS.banks || size > LIMITS.flash;
  $('getBank').disabled = !banks || banks > LIMITS.banks;
  $('getZip').disabled = !state.words.length;
}

// ---- downloads --------------------------------------------------------------------------------

function download(parts, name) {
  const a = h('a', { href: URL.createObjectURL(new Blob(parts, { type: 'application/octet-stream' })), download: name });
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(a.href), 60000);
}
const fileName = () => state.name.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '') || 'my-words';

function exportBank(uf2) {
  const images = [...allBanks().map(bankImage).filter(Boolean), ...state.extras.map((x) => x.bytes)];
  let out = core.library(images);
  if (out && uf2) out = core.uf2();
  previewStale = true;  // library() opened other files
  if (!out) return toast("Couldn't build the bank. Is a word much too long?");
  const name = `${images.length > 1 ? 'cvspeak-banks' : fileName()}.${uf2 ? 'uf2' : 'cvbank'}`;
  download([out], name);
  toast(`${name} is in your downloads, with ${plural(images.length, 'bank')}.`);
}
function exportZip() {
  const enc = new TextEncoder();
  const lines = state.words.map((w) => w.name.toLowerCase() + (w.hint ? ` = ${w.hint}` : ''));
  const files = [
    { name: 'words.txt', data: enc.encode(`# Bank: ${state.name}\n${lines.join('\n')}\n`) },
    { name: 'phrases.txt', data: enc.encode(state.phrases.map((p) => p.toLowerCase() + '\n').join('')) },
    ...state.words.filter((w) => w.audio).map((w) => ({
      name: `${w.name.toLowerCase()}.wav`, data: writeWav(loudEnough(w.audio.samples.subarray(w.start, w.end)), w.audio.rate) })),
  ];
  const folder = fileName();
  download(writeZip(files.map((f) => ({ ...f, name: `${folder}/${f.name}` }))), `${folder}.zip`);
}

// ---- files in ------------------------------------------------------------------------------------

async function decode(buffer) {
  const wav = parseWav(buffer);
  if (wav) return wav;
  const b = await audioCtx().decodeAudioData(buffer.slice(0));
  const samples = new Float32Array(b.length);
  for (let c = 0; c < b.numberOfChannels; ++c) b.getChannelData(c).forEach((v, i) => { samples[i] += v / b.numberOfChannels; });
  return { samples, rate: b.sampleRate };
}

async function readProject(buffer, zipName) {
  const files = await readZip(buffer);
  const text = (n) => { const f = files.find((x) => x.name.toLowerCase() === n); return f ? new TextDecoder().decode(f.data) : ''; };
  const list = text('words.txt'), wavs = files.filter((f) => /\.(wav|mp3|m4a|ogg|flac|aiff?)$/i.test(f.name));
  if (!list && !wavs.length) throw new Error("there's no word list or sound in it");
  const old = state;
  state = { ...state, name: normalizeBankName(list.match(/^# Bank: (.+)$/m)?.[1] || zipName.replace(/\.zip$/i, '').replace(/[-_]/g, ' ')) || 'MY WORDS', words: [], phrases: parsePhrases(text('phrases.txt')) };
  try {
    const own = new Map();
    for (const w of parseWords(list)) { const word = addWord(w.name, w.hint); if (word && w.file) own.set(w.file.toLowerCase(), word); }
    state.phrases.forEach((p) => tokens(p).forEach((t) => addWord(t)));
    const failed = [];
    for (const f of wavs) {
      const w = own.get(f.name.toLowerCase()) || addWord(normalize(f.name.replace(/\.[^.]+$/, '')));
      try {
        const { samples, rate } = await decode(f.data.buffer);
        if (w && samples.length) setAudio(w, samples, rate);
      } catch { failed.push(f.name); }
    }
    return { project: current(), failed };
  } finally {
    state = old;
  }
}

async function takeFiles(files) {
  const bad = [], sounds = [];
  for (const f of files) {
    try {
      const buffer = await f.arrayBuffer();
      if (/\.zip$/i.test(f.name)) {
        const { project, failed } = await readProject(buffer, f.name);
        bad.push(...failed);
        commit(() => {
          const list = allBanks();
          if (!state.words.length && !state.phrases.length) list.splice(state.slot, 1);  // an empty bank gives way
          state.shelf = list;
          state.slot = 0;
          state.name = '';
          const used = new Set([...list, ...state.extras].map((b) => b.name));
          for (let n = 2, base = project.name; used.has(project.name); ++n) project.name = `${base.slice(0, LIMITS.bankName - 1 - String(n).length)} ${n}`;
          choose([...list, project], list.length);
        });
        toast(`Opened ${project.name}. Your other banks are still here.`);
      } else if (/\.(cvbank|uf2)$/i.test(f.name)) {
        const raw = new Uint8Array(buffer);
        previewStale = true;
        const banks = core.split(/\.uf2$/i.test(f.name) ? readUf2(raw) : raw);
        const made = new Set(allBanks().filter((b) => b.words.length || b.phrases.length).map((b) => b.name));
        const fresh = banks.filter((b) => !made.has(b.name) && b.name !== 'BUILT-IN');
        if (fresh.length) commit(() => {
          const names = new Set(fresh.map((b) => b.name));  // a newer file replaces an older bank
          state.extras = [...state.extras.filter((x) => !names.has(x.name)), ...fresh.map((b) => ({ ...b, file: f.name }))];
          // An empty bank of the same name makes room.
          const renamed = allBanks().map((b) => (names.has(b.name) ? { ...b, name: freeName(b.name) } : b));
          state = { ...state, ...renamed[state.slot], shelf: renamed.toSpliced(state.slot, 1) };
        });
        const kept = banks.filter((b) => made.has(b.name)).map((b) => b.name);
        toast([fresh.length ? `Added ${fresh.map((b) => b.name).join(', ')}.` : '',
          kept.length ? `Kept your own ${kept.join(', ')} instead of the one in the file.` : ''].filter(Boolean).join(' ') || 'Nothing to add from that file.');
      } else if (/\.txt$/i.test(f.name)) {
        const text = new TextDecoder().decode(buffer);
        commit(() => (/phrase/i.test(f.name) ? addLists('', text) : addLists(text, '')));
      } else {
        const name = normalize(f.name.replace(/\.[^.]+$/, ''));
        const { samples, rate } = await decode(buffer);
        if (!name || name.length > LIMITS.name) bad.push(`${f.name} (rename it after its word)`);
        else if (samples.length > rate * 30) bad.push(`${f.name} (over 30 seconds: cut it into one file per word)`);
        else if (samples.length) sounds.push({ name, samples, rate });
      }
    } catch (e) {
      bad.push(`${f.name}${/^(it|the)/.test(e.message) ? ` (${e.message})` : ''}`);
    }
  }
  if (sounds.length) {
    commit(() => sounds.forEach((s) => {
      const w = addWord(s.name);
      setAudio(w, s.samples, s.rate);
      target = { kind: 'word', id: w.id };
    }));
    toast(`Added ${plural(sounds.length, 'recording')}.`);
  }
  if (bad.length) toast(`Couldn't use ${bad.slice(0, 4).join(', ')}${bad.length > 4 ? ` and ${bad.length - 4} more` : ''}.`);
}
function pickFiles(accept) {
  $('pick').accept = accept;
  $('pick').value = '';
  $('pick').click();
}

// words.txt and phrases.txt, as in the banks/ folder.
function addLists(words, phrases) {
  parseWords(words).forEach((w) => { const word = addWord(w.name, w.hint); if (word && !word.hint) word.hint = w.hint; });
  const have = new Set(state.phrases);
  for (const p of parsePhrases(phrases)) {
    tokens(p).forEach((t) => addWord(t));
    if (!have.has(p)) state.phrases.push(p);
  }
}

// ---- recording ----------------------------------------------------------------------------------------

const rec = { queue: [], at: 0, stream: null, node: null, input: null, phase: 'off', last: '', test: new URLSearchParams(location.search).has('mictest') ? [] : null };
const BLOCK = 1024;
// Safari on a Mac opens the microphone about 35 dB down and turns it up 3.7 to 3.9 s later
// (measured on 26.6). Anything recorded across that jump is lost under the room's noise.
const SAFARI = /Safari\//.test(navigator.userAgent) && !/Chrom|Firefox|FxiOS|Edg|OPR/.test(navigator.userAgent);
const SETTLE = SAFARI ? 4.5 : 0.5;
const SETTLING = SAFARI ? 'Stay quiet until the count ends: Safari is turning the microphone up.' : 'Stay quiet until the count ends: measuring the room.';

function openRecorder(ids) {
  stop();
  Object.assign(rec, { queue: ids, at: 0, phase: 'off', last: '' });
  $('recorder').showModal();
  showRec('Press Start and allow the microphone.');
}
const recWord = () => state.words.find((w) => w.id === rec.queue[rec.at]);

function showRec(status) {
  const w = recWord();
  $('recCount').textContent = w ? (rec.queue.length > 1 ? `Word ${rec.at + 1} of ${rec.queue.length}` : 'Recording one word') : '';
  $('recWord').textContent = w ? w.name : 'All done';
  $('recHint').textContent = w?.hint ? `Say it like: ${w.hint}` : '';
  $('recStatus').textContent = [rec.last, status].filter(Boolean).join(' ');
  $('recGo').disabled = !w || rec.phase === 'opening';
  $('recGo').textContent = rec.phase === 'off' || rec.phase === 'opening' ? 'Start' : rec.phase === 'paused' ? ($('handsFree').checked ? 'Listen' : 'Record') : $('handsFree').checked ? 'Pause' : 'Stop';
  $('recBack').disabled = rec.at === 0;
  $('recSkip').disabled = !w;
  $('recClose').textContent = w ? 'Finish' : 'Close';
  if (w) paint(core.message(rec.queue.length > 1 ? `SAY ${rec.at + 1}/${rec.queue.length}` : 'SAY', w.name, rec.phase === 'speech' ? 'RECORDING' : rec.phase === 'wait' ? 'SPEAK NOW' : ''));
  showCue();
}

// The one big line: what to do now. Counts down while the microphone settles.
function showCue() {
  const count = rec.measuring && (rec.phase === 'wait' || rec.phase === 'speech') ? Math.max(1, Math.ceil(rec.ear.wait)) : 0;
  const [cue, text] = !recWord() ? ['', 'All done'] : count ? ['wait', `Get ready… ${count}`]
    : rec.phase === 'wait' ? ['speak', 'Speak now'] : rec.phase === 'speech' ? ['recording', 'Recording'] : rec.phase === 'opening' ? ['wait', 'Opening the microphone…']
    : ['', rec.phase === 'paused' ? 'Paused' : 'Press Start'];
  if ($('recCue').textContent === text) return;
  $('recCue').textContent = text;
  $('recCue').dataset.cue = cue;
  $('recorder').classList.toggle('waiting', cue === 'wait');
  if (count) paint(core.message('GET READY', String(count), 'QUIET PLEASE'));
}

async function openMic(deviceId) {
  closeMic();
  rec.phase = 'opening';
  showRec('Waiting for the microphone…');
  try {
    if (!navigator.mediaDevices) throw new Error('insecure');
    // A new context each time: one kept from an earlier microphone or sample rate can garble the next.
    const c = rec.ctx = new AudioContext();
    c.resume();
    rec.rate = c.sampleRate;
    await c.audioWorklet.addModule('recorder.js');
    const stream = await navigator.mediaDevices.getUserMedia({ audio: {
      ...(deviceId ? { deviceId: { exact: deviceId } } : {}), echoCancellation: false, noiseSuppression: false, autoGainControl: false } });
    if (!$('recorder').open) return stream.getTracks().forEach((t) => t.stop());
    // Firefox may hold sound back until the microphone is allowed: ask again now that it is.
    if (c.state !== 'running') await Promise.race([c.resume(), new Promise((r) => setTimeout(r, 1000))]);
    if (c.state !== 'running') {
      stream.getTracks().forEach((t) => t.stop());
      throw new Error('suspended');
    }
    rec.stream = stream;
    rec.ear = new WordListener(c.sampleRate, BLOCK, SETTLE);
    rec.zeros = rec.waited = 0;
    rec.input = c.createMediaStreamSource(stream);
    rec.node = new AudioWorkletNode(c, 'recorder', { numberOfOutputs: 0, channelCount: 1, channelCountMode: 'explicit' });
    rec.node.port.onmessage = (e) => hear(e.data);
    rec.input.connect(rec.node);
    clearTimeout(rec.watch);
    rec.watch = setTimeout(() => {
      closeMic();
      rec.phase = 'off';
      showRec('The microphone opened, but no sound is arriving. Press Start to try again, or restart the browser.');
    }, 3000);
    stream.getAudioTracks()[0].onended = () => { closeMic(); rec.phase = 'off'; showRec('The microphone was disconnected.'); };
    const devices = (await navigator.mediaDevices.enumerateDevices()).filter((d) => d.kind === 'audioinput');
    // Show the microphone in use: by id, or by name where the browser doesn't give a matching id.
    const track = stream.getAudioTracks()[0], id = track.getSettings().deviceId;
    const current = devices.find((d) => d.deviceId === id) || devices.find((d) => d.label === track.label);
    $('mic').replaceChildren(
      ...(current ? [] : [h('option', { value: '', selected: true }, track.label || 'Default microphone')]),
      ...devices.map((d, i) => h('option', { value: d.deviceId, selected: d === current }, d.label || `Microphone ${i + 1}`)));
    $('micField').hidden = false;
    return true;
  } catch (e) {
    closeMic();
    rec.phase = 'off';
    rec.choice = '';  // a chosen microphone may be gone: use the default next time
    showRec(e.name === 'NotAllowedError' ? "The browser blocked the microphone. Allow it in the address bar's site settings and press Start, or open this page in Chrome if there's no address bar."
      : e.name === 'NotFoundError' && /Firefox/.test(navigator.userAgent) && /Mac/.test(navigator.userAgent)
        ? 'Firefox found no microphone it may use. On a Mac that usually means macOS is blocking it: open System Settings → Privacy & Security → Microphone, turn on Firefox, then quit Firefox and open it again.'
      : e.name === 'NotFoundError' ? 'No microphone found. Plug one in, then press Start.'
      : e.message === 'suspended' ? "The browser is holding back sound on this page. Allow audio in the address bar's site settings, then press Start."
      : "Couldn't open the microphone. Is another program using it?");
    return false;
  }
}
function closeMic() {
  clearTimeout(rec.watch);
  rec.stream?.getTracks().forEach((t) => { t.onended = null; t.stop(); });
  rec.input?.disconnect();
  if (rec.node) rec.node.port.onmessage = null;
  rec.ctx?.close().catch(() => {});
  rec.stream = rec.input = rec.node = rec.ctx = null;
  $('meter').firstElementChild.style.transform = 'scaleX(0)';
  $('meter').lastElementChild.hidden = true;
}

// Starts the next word. Hands-free waits for the voice; otherwise it records at once.
function listen() {
  if (!recWord()) {
    rec.phase = 'paused';
    closeMic();
    return showRec('');
  }
  rec.waited = 0;
  rec.measuring = $('handsFree').checked ? !rec.ear.ready : !rec.ear.settled;
  rec.ear.listen($('handsFree').checked);
  rec.phase = $('handsFree').checked ? 'wait' : 'speech';
  showRec($('handsFree').checked ? (rec.measuring ? SETTLING : 'Say it now.') : rec.measuring ? SETTLING : 'Recording. Say it, then press Stop.');
}

function hear(block) {
  clearTimeout(rec.watch);
  if (rec.test) rec.test.push(block);
  const secs = (n) => (n * BLOCK) / rec.rate;
  rec.zeros = block.every((v) => v === 0) ? rec.zeros + 1 : 0;
  if (secs(rec.zeros) > 1.5) {
    rec.zeros = 0;
    closeMic();
    rec.phase = 'off';
    return showRec('The microphone sends only silence. On a Mac, check System Settings → Privacy & Security → Microphone, and allow this browser. Then press Start.');
  }
  const ear = rec.ear, event = ear.push(block);
  if (rec.measuring) showCue();
  // The bar runs from just under the room's loud moments to 45 dB above them, however quiet the microphone.
  const base = ear.ready ? ear.noise - 5 : -80;
  const scale = (d) => Math.max(0, Math.min(1, (d - base) / 50));
  const [bar, mark] = $('meter').children;
  bar.style.transform = `scaleX(${scale(ear.level)})`;
  mark.hidden = !ear.hands || !ear.ready;
  mark.style.left = `${scale(ear.startAt) * 100}%`;
  if (event === 'end' || event === 'full') return finishWord();
  if (event === 'start') { rec.phase = 'speech'; return showRec('Recording…'); }
  if (event === 'room') { rec.phase = 'wait'; rec.last = ''; return showRec('The room got louder, so I measured it again. Say it now.'); }
  if (rec.phase === 'speech' && rec.measuring && ear.settled) { rec.measuring = false; showRec('Recording. Say it, then press Stop.'); }
  if (rec.phase !== 'wait') return;
  if (rec.measuring && ear.ready) { rec.measuring = false; showRec('Say it now.'); }
  if (!rec.measuring && secs(++rec.waited) > 7) {
    rec.waited = 0;
    showRec('Still listening. Your voice should push the bar past the mark: move closer, or turn off Hands-free.');
  }
}

function finishWord() {
  const w = recWord(), rate = rec.rate, word = rec.ear.take();
  if (!word) {  // a click, or nothing
    rec.last = '';
    if ($('handsFree').checked) return listen();
    rec.phase = 'paused';
    return showRec("Didn't hear a word. Try again.");
  }
  const { samples, start, end } = word;
  const clean = highPass(75, rate, 2);  // rumble and hum: below any voice, and it would spoil the levels
  let clipped = false, peak = 0;
  samples.forEach((v, i) => { clipped ||= i >= start && i < end && Math.abs(v) >= 0.999; samples[i] = clean(v); });
  for (let i = start; i < end; ++i) peak = Math.max(peak, Math.abs(samples[i]));
  if (peak > 0 && peak < LEVEL) samples.forEach((v, i) => { samples[i] = Math.max(-1, Math.min(1, (v * LEVEL) / peak)); });
  commit(() => { setAudio(w, samples, rate, start, end); w.audio.peak = clipped ? 1 : Math.min(w.audio.peak, 0.99); });
  target = { kind: 'word', id: w.id };
  const bad = problem(w) || (word.clear < 15 ? 'Close to the room noise: move nearer the mic or find a quieter spot' : '');
  rec.last = bad ? `${w.name}: ${bad.toLowerCase()}. Press R to redo it.` : `${w.name} recorded.`;
  ++rec.at;
  if ($('handsFree').checked || !recWord()) return listen();
  rec.phase = 'paused';
  showRec('Press Record for the next one.');
}

// With ?mictest in the address, Finish also downloads everything the microphone sent, untouched.
function saveMicTest() {
  if (!rec.test?.length) return;
  const all = new Float32Array(rec.test.length * BLOCK);
  rec.test.forEach((b, i) => all.set(b, i * BLOCK));
  rec.test = [];
  let peak = 1e-9;
  for (const v of all) peak = Math.max(peak, Math.abs(v));
  download([writeWav(all.map((v) => v / peak), rec.rate)], `mic-test ${(20 * Math.log10(peak)).toFixed(0)}dB.wav`);
}

async function recGo() {
  if (rec.phase === 'opening') return;
  if (rec.phase === 'wait' || rec.phase === 'speech') {
    if (rec.phase === 'speech' && !$('handsFree').checked) return finishWord();
    rec.phase = 'paused';
    rec.ear.pause();
    return showRec('Paused.');
  }
  if (!recWord()) return;
  if (!rec.stream && !(await openMic(rec.choice))) return;
  listen();
}
function recStep(by) {
  if (rec.at + by < 0 || (by > 0 && !recWord())) return;
  rec.at += by;
  rec.last = '';
  if (rec.stream && $('handsFree').checked) return listen();
  rec.phase = rec.stream ? 'paused' : 'off';
  showRec(rec.stream ? 'Press Record when ready.' : 'Press Start when ready.');
}

// ---- wiring --------------------------------------------------------------------------------------------

const normalizeBankName = (s) => s.toUpperCase().replace(/[^A-Z0-9 '#&+!?.-]/g, '').replace(/\s+/g, ' ').trim().slice(0, LIMITS.bankName).trim();

function wire() {
  for (const k of KNOBS) {
    const out = h('output', { for: k.id }), input = h('input', { id: k.id, type: 'range', min: k.min, max: k.max, step: k.step });
    input.value = k.value;
    const show = () => { voice[k.id] = Number(input.value); out.textContent = k.show(voice[k.id]); };
    input.oninput = show;
    input.onchange = () => { if (!$('speak').disabled) speak(); };
    show();
    $('knobs').append(h('label', { for: k.id }, k.label, out, input));
  }
  $('resetVoice').onclick = () => KNOBS.forEach((k) => { $(k.id).value = k.value; $(k.id).oninput(); });
  $('speak').onclick = () => speak();
  $('stop').onclick = stop;
  $('undo').onclick = undo;
  $('bankName').onchange = (e) => { const n = normalizeBankName(e.target.value); if (n && n !== state.name) commit(() => { state.name = freeName(n); }); else refresh(); e.target.value = state.name; };
  $('openProject').onclick = () => pickFiles('.zip');
  $('deleteBank').onclick = () => {
    const name = state.name;
    commit(() => {
      const list = state.shelf.length ? state.shelf : [blank()];
      choose(list, Math.min(state.slot, list.length - 1));
    });
    toast(`${name} deleted. Undo brings it back, until you close this page.`);
  };
  $('addForm').onsubmit = (e) => {
    e.preventDefault();
    const names = tokens($('addWords').value), long = names.filter((n) => n.length > LIMITS.name);
    const fresh = names.filter((n) => !byName().has(n) && !long.includes(n));
    if (fresh.length) commit(() => fresh.forEach((n) => addWord(n)));
    if (long.length) toast(`Too long, over ${LIMITS.name} letters: ${long.join(', ')}`);
    else if (names.length && !fresh.length) toast(names.length === 1 ? `${names[0]} is already in the bank.` : 'Those are already in the bank.');
    $('addWords').value = '';
  };
  $('addFiles').onclick = () => pickFiles('audio/*,.wav,.mp3,.m4a,.flac,.ogg,.aif,.aiff,.txt');
  $('addExtra').onclick = () => pickFiles('.uf2,.cvbank');
  $('pick').onchange = (e) => takeFiles([...e.target.files]);
  $('lists').onchange = async (e) => {
    const list = e.target.value;
    e.target.value = '';
    if (!list) return;
    try {
      const [words, phrases] = await Promise.all(['words', 'phrases'].map(async (k) => {
        const r = await fetch(`lists/${list}.${k}.txt`);
        if (!r.ok) throw new Error(r.status);
        return r.text();
      }));
      const before = state.words.length;
      commit(() => {
        if (!before && /^MY WORDS( \d+)?$/.test(state.name)) state.name = freeName(normalizeBankName(list.replace('-', ' ')));
        addLists(words, phrases);
      });
      toast(`Added ${plural(state.words.length - before, 'word')}. Now record them in your own voice.`);
    } catch { toast("Couldn't load that list. Check your connection."); }
  };
  $('recordMissing').onclick = () => {
    const missing = state.words.filter((w) => !w.audio);
    openRecorder((missing.length ? missing : state.words).map((w) => w.id));
  };
  $('phraseForm').onsubmit = (e) => {
    e.preventDefault();
    const t = tokens($('newPhrase').value).join(' ');
    if (t) commit(() => state.phrases.push(t));
    $('newPhrase').value = '';
  };
  $('newPhrase').onfocus = () => { palettePhrase = null; };
  $('getUf2').onclick = () => exportBank(true);
  $('getBank').onclick = () => exportBank(false);
  $('getZip').onclick = exportZip;

  $('recGo').onclick = recGo;
  $('recBack').onclick = () => recStep(-1);
  $('recSkip').onclick = () => recStep(1);
  $('recClose').onclick = () => { closeMic(); rec.phase = 'off'; $('recorder').close(); drawScreen(); };
  // The close event can arrive after the next recording has opened: leave that one alone.
  $('recorder').onclose = () => { if ($('recorder').open) return; closeMic(); rec.phase = 'off'; saveMicTest(); drawScreen(); };
  $('mic').onchange = async () => { rec.choice = $('mic').value; if (await openMic(rec.choice)) { rec.phase = 'paused'; showRec('Ready.'); } };
  $('handsFree').onchange = () => { if (rec.phase === 'wait' || rec.phase === 'speech') { rec.phase = 'paused'; rec.ear.pause(); } showRec(rec.stream ? 'Ready.' : ''); };
  document.addEventListener('keydown', (e) => {
    const typing = e.target.matches('input:not([type=checkbox], [type=range]), select, textarea');
    if ($('recorder').open) {
      if (typing || (e.key === ' ' && e.target.matches('[type=checkbox]'))) return;
      const act = { ' ': recGo, r: () => recStep(-1), s: () => recStep(1) }[e.key.toLowerCase()];
      if (act && !e.repeat && !e.metaKey && !e.ctrlKey && !e.altKey) { e.preventDefault(); act(); }
    } else if ((e.metaKey || e.ctrlKey) && !e.shiftKey && e.key.toLowerCase() === 'z' && !typing) {
      e.preventDefault();
      undo();
    }
  });
  // A focused button would also fire on the Space that recGo handles.
  $('recorder').addEventListener('keyup', (e) => { if (e.key === ' ' && e.target.matches('button')) e.preventDefault(); });

  let depth = 0;
  const files = (e) => e.dataTransfer?.types.includes('Files');
  addEventListener('dragenter', (e) => { if (files(e)) { ++depth; $('drop').hidden = false; } });
  addEventListener('dragleave', (e) => { if (files(e) && --depth <= 0) { depth = 0; $('drop').hidden = true; } });
  addEventListener('dragover', (e) => { if (files(e)) e.preventDefault(); });
  addEventListener('drop', (e) => {
    if (!files(e)) return;
    e.preventDefault();
    depth = 0;
    $('drop').hidden = true;
    takeFiles([...e.dataTransfer.files]);
  });
  let width = innerWidth;
  addEventListener('resize', () => { if (innerWidth !== width) { width = innerWidth; refresh(); } });
  addEventListener('visibilitychange', () => { if (document.hidden && saveTimer) saveNow(); });
  addEventListener('beforeunload', (e) => { if (saveTimer) { saveNow(); e.preventDefault(); } });
}

try {
  core = await loadCore();
} catch (e) {
  $('saved').textContent = "This browser couldn't start the speech engine. Try a current Chrome, Firefox, Edge or Safari.";
  throw e;
}
try {
  mayStore = await claimTab();
  await openDb();
  await restore();
  $('saved').textContent = mayStore ? (state.words.length ? 'Saved in this browser' : '') : 'Open in another tab: changes here are not saved.';
} catch {
  db = null;
  $('saved').textContent = "This browser won't store your work. Save the recordings before you leave.";
}
wire();
render();
