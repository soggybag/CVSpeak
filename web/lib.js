// The parts of the bank maker that don't touch the page: the WebAssembly core,
// and reading and writing word lists, WAVs and zips. web/test.mjs runs them in node.

import createCVSpeak from './cvspeak.js';

// ---- the module's C++ core (web/cvspeak_web.cpp) ---------------------------------

export const LIMITS = { name: 31, bankName: 15, banks: 16, flash: 3 * 1024 * 1024 };
const STATUS = ['', 'the file is cut short', "it isn't a CVSpeak bank", 'it was made by a newer version',
  'the file is damaged', 'the file is damaged', 'the file is damaged', 'the file is damaged'];

export async function loadCore() {
  const m = await createCVSpeak();
  const enc = new TextEncoder();

  // Copies arrays and strings into WebAssembly memory for one call.
  function call(fn, ...args) {
    const held = [];
    try {
      const raw = args.map((a) => {
        if (typeof a === 'number') return a;
        const bytes = typeof a === 'string' ? enc.encode(a + '\0')
          : new Uint8Array(a.buffer, a.byteOffset, a.byteLength);
        const p = m._malloc(Math.max(8, bytes.length));
        held.push(p);
        m.HEAPU8.set(bytes, p);
        return p;
      });
      return m['_cv_' + fn](...raw);
    } finally {
      held.forEach((p) => m._free(p));
    }
  }
  const bytes = (p, n) => m.HEAPU8.slice(p, p + n);

  const core = {
    // Float32Array at any rate -> {data, frames, period}, or null if silent.
    encode(samples, rate) {
      const frames = call('encode', samples, samples.length, rate);
      if (!frames) return null;
      return { data: bytes(m._cv_encoded(), m._cv_encoded_size()), frames, period: m._cv_encoded_period() };
    },
    // words: [{name, enc}], phrases: [{text, words: [index]}] -> image bytes or null.
    bank(name, words, phrases) {
      m._cv_bank_begin();
      for (const w of words) call('bank_word', w.name, w.enc.data, w.enc.data.length, w.enc.frames, w.enc.period);
      for (const p of phrases) call('bank_phrase', p.text, Uint16Array.from(p.words), p.words.length);
      const n = call('bank_finish', name);
      return n ? bytes(m._cv_out(), n) : null;
    },
    // Checks a .cvbank file and makes it the one speak() and screen() use.
    open(image) {
      const n = call('open', image, image.length);
      if (n <= 0) throw new Error(STATUS[-n] || "it isn't a CVSpeak bank");
      return Array.from({ length: n }, (_, i) => ({
        name: m.UTF8ToString(m._cv_open_name(i)) || 'UNNAMED',
        words: m._cv_open_words(i),
        phrases: m._cv_open_phrases(i),
      }));
    },
    // The banks in a .cvbank file, each as its own image.
    split(image) {
      return core.open(image).map((b, i) => {
        const size = m._cv_open_image(i);  // before cv_out: writing moves the buffer
        return { ...b, bytes: bytes(m._cv_out(), size) };
      });
    },
    // Several .cvbank files -> one library image, or null if over 16 banks.
    library(images) {
      m._cv_library_begin();
      for (const image of images) {
        core.open(image);
        m._cv_library_add_opened();
      }
      const n = m._cv_library_finish();
      return n ? bytes(m._cv_out(), n) : null;
    },
    // Wraps the bank or library just written by bank() or library().
    uf2() {
      const n = m._cv_uf2();
      return n ? bytes(m._cv_out(), n) : null;
    },
    speak(mode, index, rate, v) {
      const n = m._cv_speak(mode, index, rate, v.pitch, 2 ** v.speed, v.formant, v.bend, v.intone, v.chirp);
      const a = m._cv_audio() >> 2, s = m._cv_starts() >> 2;
      return { audio: m.HEAPF32.slice(a, a + n), starts: Array.from(m.HEAP32.subarray(s, s + m._cv_start_count())) };
    },
    screen: (mode, index, position) => bytes(m._cv_screen(mode, index, position), 1024),
    message: (top, big, bottom) => bytes(call('message', top, big, bottom), 1024),
  };
  return core;
}

// A bank UF2 (bytes) -> the .cvbank image inside it.
export function readUf2(data) {
  const v = new DataView(data.buffer, data.byteOffset, data.byteLength), parts = [];
  for (let at = 0; at + 512 <= data.length; at += 512) {
    if (v.getUint32(at, true) !== 0x0a324655 || v.getUint32(at + 4, true) !== 0x9e5d5157) throw new Error("it isn't a UF2 file");
    const address = v.getUint32(at + 12, true), size = v.getUint32(at + 16, true);
    if (address !== 0x10100000 + parts.length * 256 || size !== 256) throw new Error("it isn't a word bank: is it the firmware?");
    parts.push(data.subarray(at + 32, at + 32 + size));
  }
  const out = new Uint8Array(parts.length * 256);
  parts.forEach((x, i) => out.set(x, i * 256));
  return out;
}

// ---- words and phrases -----------------------------------------------------------

// As bank_tool: upper case letters, digits, ' and #. Accents are dropped first
// (É -> E) and curly apostrophes straightened.
export function normalize(s) {
  return s.normalize('NFD').replace(/[‘’]/g, "'").toUpperCase().replace(/[^A-Z0-9'#]/g, '')
    .replace(/^#+/, '');  // a line starting with # is a comment in words.txt
}
export const tokens = (text) => text.split(/\s+/).map(normalize).filter(Boolean);

const lines = (text) => text.split(/\r?\n/).map((l) => l.trim()).filter((l) => l && !l.startsWith('#'));

// words.txt: `word`, `word = file.wav` or `word = how to say it`.
export function parseWords(text) {
  return lines(text).map((l) => {
    const eq = l.indexOf('=');
    const name = normalize(eq < 0 ? l : l.slice(0, eq));
    const right = eq < 0 ? '' : l.slice(eq + 1).trim();
    const isFile = /\.wav$/i.test(right);
    return { name, hint: isFile ? '' : right, file: isFile ? right : '' };
  }).filter((w) => w.name);
}
export const parsePhrases = (text) => lines(text).map((l) => tokens(l).join(' ')).filter(Boolean);

// ---- WAV ---------------------------------------------------------------------------

// PCM or float WAV -> {samples (mono), rate} at the file's own rate, or null
// (the browser decodes anything else).
export function parseWav(buffer) {
  const v = new DataView(buffer);
  const tag = (at) => String.fromCharCode(v.getUint8(at), v.getUint8(at + 1), v.getUint8(at + 2), v.getUint8(at + 3));
  if (buffer.byteLength < 44 || tag(0) !== 'RIFF' || tag(8) !== 'WAVE') return null;
  let fmt = null;
  for (let at = 12; at + 8 <= buffer.byteLength;) {
    const id = tag(at), size = v.getUint32(at + 4, true), body = at + 8;
    if (id === 'fmt ' && body + 16 <= buffer.byteLength) {
      fmt = { code: v.getUint16(body, true), channels: v.getUint16(body + 2, true), rate: v.getUint32(body + 4, true), bits: v.getUint16(body + 14, true) };
      if (fmt.code === 0xfffe && size >= 26) fmt.code = v.getUint16(body + 24, true);
    } else if (id === 'data' && fmt) {
      const { code, channels, rate, bits } = fmt;
      const read = code === 1 && bits === 16 ? (p) => v.getInt16(p, true) / 32768
        : code === 1 && bits === 24 ? (p) => ((v.getUint8(p) | (v.getInt16(p + 1, true) << 8)) / 8388608)
        : code === 1 && bits === 32 ? (p) => v.getInt32(p, true) / 2147483648
        : code === 1 && bits === 8 ? (p) => (v.getUint8(p) - 128) / 128
        : code === 3 && bits === 32 ? (p) => v.getFloat32(p, true) : null;
      if (!read || !channels || !rate) return null;
      const step = bits / 8, n = Math.floor(Math.min(size, buffer.byteLength - body) / (step * channels));
      const samples = new Float32Array(n);
      for (let i = 0; i < n; ++i) {
        let sum = 0;
        for (let c = 0; c < channels; ++c) sum += read(body + (i * channels + c) * step);
        samples[i] = sum / channels;
      }
      return { samples, rate };
    }
    at = body + size + (size & 1);
  }
  return null;
}

export function writeWav(samples, rate) {
  const out = new DataView(new ArrayBuffer(44 + samples.length * 2));
  const text = (at, s) => [...s].forEach((c, i) => out.setUint8(at + i, c.charCodeAt(0)));
  text(0, 'RIFF'); out.setUint32(4, 36 + samples.length * 2, true); text(8, 'WAVEfmt ');
  out.setUint32(16, 16, true); out.setUint16(20, 1, true); out.setUint16(22, 1, true);
  out.setUint32(24, rate, true); out.setUint32(28, rate * 2, true); out.setUint16(32, 2, true); out.setUint16(34, 16, true);
  text(36, 'data'); out.setUint32(40, samples.length * 2, true);
  for (let i = 0; i < samples.length; ++i)
    out.setInt16(44 + i * 2, Math.max(-32768, Math.min(32767, Math.round(samples[i] * 32768))), true);
  return new Uint8Array(out.buffer);
}

// ---- zip (stored on writing; stored or deflated on reading) -----------------------------

const CRC = Uint32Array.from({ length: 256 }, (_, n) => {
  for (let k = 0; k < 8; ++k) n = n & 1 ? 0xedb88320 ^ (n >>> 1) : n >>> 1;
  return n;
});
export function crc32(data) {
  let c = 0xffffffff;
  for (let i = 0; i < data.length; ++i) c = CRC[(c ^ data[i]) & 255] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

// files: [{name, data: Uint8Array}] -> array of parts for a Blob
export function writeZip(files) {
  const parts = [], central = [];
  const now = new Date();
  const time = (now.getHours() << 11) | (now.getMinutes() << 5) | (now.getSeconds() >> 1);
  const date = ((now.getFullYear() - 1980) << 9) | ((now.getMonth() + 1) << 5) | now.getDate();
  let offset = 0, dirSize = 0;
  for (const f of files) {
    const name = new TextEncoder().encode(f.name), crc = crc32(f.data);
    const common = (v, at) => {
      v.setUint16(at, 20, true); v.setUint16(at + 2, 0x0800, true); v.setUint16(at + 4, 0, true);
      v.setUint16(at + 6, time, true); v.setUint16(at + 8, date, true); v.setUint32(at + 10, crc, true);
      v.setUint32(at + 14, f.data.length, true); v.setUint32(at + 18, f.data.length, true);
      v.setUint16(at + 22, name.length, true);
    };
    const local = new DataView(new ArrayBuffer(30)), dir = new DataView(new ArrayBuffer(46));
    local.setUint32(0, 0x04034b50, true); common(local, 4);
    dir.setUint32(0, 0x02014b50, true); dir.setUint16(4, 20, true); common(dir, 6); dir.setUint32(42, offset, true);
    parts.push(new Uint8Array(local.buffer), name, f.data);
    central.push(new Uint8Array(dir.buffer), name);
    offset += 30 + name.length + f.data.length;
    dirSize += 46 + name.length;
  }
  const end = new DataView(new ArrayBuffer(22));
  end.setUint32(0, 0x06054b50, true); end.setUint16(8, files.length, true); end.setUint16(10, files.length, true);
  end.setUint32(12, dirSize, true); end.setUint32(16, offset, true);
  return [...parts, ...central, new Uint8Array(end.buffer)];
}

// -> [{name, data}], without folders and macOS's hidden files
export async function readZip(buffer) {
  const v = new DataView(buffer), all = new Uint8Array(buffer);
  let end = buffer.byteLength - 22;
  while (end >= 0 && v.getUint32(end, true) !== 0x06054b50) --end;
  if (end < 0) throw new Error("it isn't a zip file");
  const files = [];
  let at = v.getUint32(end + 16, true);
  for (let i = v.getUint16(end + 10, true); i > 0; --i) {
    if (v.getUint32(at, true) !== 0x02014b50) throw new Error('the zip is damaged');
    const method = v.getUint16(at + 10, true), size = v.getUint32(at + 20, true);
    const nameLen = v.getUint16(at + 28, true), local = v.getUint32(at + 42, true);
    const path = new TextDecoder().decode(all.subarray(at + 46, at + 46 + nameLen));
    at += 46 + nameLen + v.getUint16(at + 30, true) + v.getUint16(at + 32, true);
    const name = path.split('/').pop();
    if (!name || name.startsWith('.') || path.startsWith('__MACOSX')) continue;
    const start = local + 30 + v.getUint16(local + 26, true) + v.getUint16(local + 28, true);
    let data = all.slice(start, start + size);
    if (method === 8) {
      const stream = new Blob([data]).stream().pipeThrough(new DecompressionStream('deflate-raw'));
      data = new Uint8Array(await new Response(stream).arrayBuffer());
    } else if (method !== 0) {
      throw new Error("the zip uses a compression this page can't read");
    }
    files.push({ name, data });
  }
  return files;
}

// ---- finding words in the microphone's sound ------------------------------------------

// A high-pass filter (Butterworth-like biquads in a row), one sample at a time.
export function highPass(hz, rate, stages) {
  const w = (2 * Math.PI * hz) / rate, cos = Math.cos(w), alpha = Math.sin(w) / Math.SQRT2, a0 = 1 + alpha;
  const b = (1 + cos) / 2 / a0, a1 = (-2 * cos) / a0, a2 = (1 - alpha) / a0;
  const s = Array.from({ length: stages }, () => [0, 0]);
  return (x) => {
    for (const z of s) {
      const y = b * x + z[0];
      z[0] = -2 * b * x - a1 * y + z[1];
      z[1] = b * x - a2 * y;
      x = y;
    }
    return x;
  };
}

const rank = (levels, q) => [...levels].sort((a, b) => a - b)[Math.min(levels.length - 1, Math.floor(levels.length * q))];
const middle = (a, b, c) => Math.max(Math.min(a, b), Math.min(Math.max(a, b), c));

// Feed it blocks from the microphone; it says when a word starts and ends. No fixed
// levels: microphones differ by 60 dB, and some go nearly silent between sounds, so
// "louder than the quietest moment" means nothing. It uses instead:
// - the room's LOUD moments (90th percentile of the last 1.5 s without a voice), to start;
// - the voice's own level, to end: 24 dB below its loudest for 0.6 s.
// Levels are the middle one of three blocks, so a click or a bump doesn't count.
export class WordListener {
  // settle: seconds to ignore after the microphone opens.
  constructor(rate, size, settle = 0.5) {
    this.rate = rate;
    this.size = size;
    this.hp = highPass(200, rate, 2);  // rumble and mains hum can be louder than the voice
    this.room = [];
    this.raw = [];
    this.warm = this.blocks(settle);   // microphones click or fade in as they open
    this.phase = 'idle';
    this.level = -140;
  }
  blocks(seconds) { return Math.round((seconds * this.rate) / this.size); }
  get settled() { return this.warm === 0; }
  // Seconds until it can hear a word: the microphone settling, then (hands-free) the room.
  get wait() {
    const room = this.hands ? Math.max(0, this.blocks(0.8) - this.room.length) : 0;
    return ((this.warm + room) * this.size) / this.rate;
  }
  get ready() { return this.room.length >= this.blocks(0.8); }
  get noise() { return this.room.length ? rank(this.room, 0.9) : -60; }
  get startAt() { return this.noise + 10; }

  // hands: wait for a voice and stop after it. Otherwise it records until take().
  listen(hands) {
    this.hands = hands;
    this.phase = hands ? 'wait' : 'speech';
    this.kept = [];
    this.levels = [];
    this.loud = this.quiet = 0;
    this.top = -140;
    this.skip = this.blocks(0.13);     // the key or mouse click
  }
  pause() { this.phase = 'idle'; }

  // Returns 'start', 'end', 'full' (time's up), 'room' (it was the room, now measured again) or ''.
  push(block) {
    let sum = 0;
    for (const v of block) { const x = this.hp(v); sum += x * x; }
    this.raw.push(10 * Math.log10(sum / block.length + 1e-14));
    if (this.raw.length > 3) this.raw.shift();
    const db = this.level = middle(...this.raw);
    if (this.warm > 0) { --this.warm; return ''; }
    if (this.phase !== 'speech') {
      this.room.push(db);
      if (this.room.length > this.blocks(1.5)) this.room.shift();
    }
    if (this.phase === 'idle') return '';
    if (this.skip > 0) { --this.skip; return ''; }
    this.kept.push(block);
    this.levels.push(db);
    if (this.phase === 'wait') {
      if (this.kept.length > this.blocks(0.4)) { this.kept.shift(); this.levels.shift(); }  // keep a soft start
      if (!this.ready) return '';
      this.loud = db > this.startAt ? this.loud + 1 : 0;
      if (this.loud < 3) return '';
      this.room.splice(-this.loud);    // that was the voice
      this.phase = 'speech';
      this.top = db;
      return 'start';
    }
    this.top = Math.max(this.top, db);
    if (this.hands) {
      this.quiet = db < Math.max(this.noise + 4, this.top - 24) ? this.quiet + 1 : 0;
      if (this.quiet > this.blocks(0.6)) return 'end';
    }
    if (this.kept.length < this.blocks(10)) return '';
    // Ten seconds of the same level isn't a word: the room got louder (a fan, a fridge).
    const last = this.levels.slice(-this.blocks(1.5));
    if (this.hands && rank(this.levels, 0.9) - rank(this.levels, 0.1) < 6) {
      this.room = last;
      this.listen(true);
      return 'room';
    }
    return 'full';
  }

  // The word around the loudest moment, or null: {samples, start, end, clear}. Sounds after a
  // gap of 0.35 s don't belong to it. clear: how far the voice stood out, in dB.
  take() {
    const { levels, kept, size, rate } = this;
    this.phase = 'idle';
    if (!levels.length) return null;
    let noise = this.ready ? this.noise : rank(levels, 0.2) + 6;
    // The quiet just after the word is the best sample of the room there is.
    if (this.hands && this.quiet > this.blocks(0.6)) {
      const after = levels.slice(-this.blocks(0.5));
      const now = rank(after, 0.5) + 3;
      if (now > noise) {               // the room got louder: remember that
        noise = now;
        this.room = [...this.room, ...after].slice(-this.blocks(1.5));
      }
    }
    const at = levels.indexOf(Math.max(...levels)), top = levels[at], gap = this.blocks(0.35);
    if (top < noise + 6) return null;
    const limit = Math.max(Math.min(noise + 3, top - 8), top - 32);
    let first = at, last = at;
    for (let i = at; i >= 0 && first - i <= gap; --i) if (levels[i] > limit) first = i;
    for (let i = at; i < levels.length && i - last <= gap; ++i) if (levels[i] > limit) last = i;
    if ((last - first + 1) * size < 0.09 * rate) return null;
    const samples = new Float32Array(kept.length * size);
    kept.forEach((b, i) => samples.set(b, i * size));
    return { samples, start: Math.max(0, (first - 1) * size - Math.round(rate * 0.05)),
      end: Math.min(samples.length, (last + 1) * size + Math.round(rate * 0.12)), clear: top - noise };
  }
}
