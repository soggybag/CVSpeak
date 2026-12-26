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
