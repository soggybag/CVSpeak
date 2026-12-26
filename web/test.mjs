// `make web-test`: the page's WebAssembly core and file code against the
// desktop bank_tool, on made-up recordings.

import assert from 'node:assert';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { loadCore, parsePhrases, parseWav, parseWords, readUf2, readZip, writeWav, writeZip } from '../build/web/lib.mjs';

const TOOL = 'build/desktop/bank_tool';
const core = await loadCore();

// A vowel-like sound (a buzz through two resonances) with a hissy start.
function speech(seconds, hz, f1, f2, rate) {
  const x = new Float32Array(Math.round((seconds + 0.4) * rate));
  const y = [[0, 0], [0, 0]];
  let phase = 0, seed = 1;
  for (let i = 0; i < seconds * rate; ++i) {
    const t = i / rate;
    seed = (seed * 16807) % 2147483647;
    phase += (hz * (1 + 0.15 * Math.sin(5 * t))) / rate;
    let s = t < 0.08 ? 0.3 * (seed / 1073741824 - 1) : 0;
    if (phase >= 1) { phase -= 1; s += 1; }
    [f1, f2].forEach((f, k) => {
      const r = Math.exp((-Math.PI * 90) / rate);
      const out = s + 2 * r * Math.cos((2 * Math.PI * f) / rate) * y[k][0] - r * r * y[k][1];
      y[k] = [out, y[k][0]];
      s = out * 0.1;
    });
    x[Math.round(0.2 * rate) + i] = s;
  }
  const peak = x.reduce((m, v) => Math.max(m, Math.abs(v)), 0);
  return x.map((v) => (v * 0.6) / peak);
}

const rates = { hello: 48000, robot: 44100, "don't": 8000, 'c#': 22050 };
const dir = mkdtempSync(join(tmpdir(), 'cvspeak-web-'));
const bankDir = join(dir, 'Test Bank');
const recordings = Object.entries(rates).map(([name, rate], i) =>
  ({ name: `${name}.wav`, data: writeWav(speech(0.4 + i * 0.15, 90 + i * 40, 400 + i * 120, 1100 + i * 350, rate), rate) }));
const texts = { 'words.txt': "# order\nhello\nrobot = roe bot\ndon't\nc#\n", 'phrases.txt': "Hello, robot!\nrobot DON'T hello c#\n" };

execFileSync('mkdir', [bankDir]);
for (const f of recordings) writeFileSync(join(bankDir, f.name), f.data);
for (const [n, t] of Object.entries(texts)) writeFileSync(join(bankDir, n), t);
execFileSync(TOOL, ['make', bankDir, join(dir, 'desktop.cvbank')]);
const desktop = readFileSync(join(dir, 'desktop.cvbank'));

// The same bank in the page's code.
const list = parseWords(texts['words.txt']);
assert.deepEqual(list.map((w) => w.name), ['HELLO', 'ROBOT', "DON'T", 'C#']);
assert.equal(list[1].hint, 'roe bot');
const words = list.map((w, i) => {
  const { samples, rate } = parseWav(recordings[i].data.buffer);
  return { name: w.name, enc: core.encode(samples, rate) };
});
const phrases = parsePhrases(texts['phrases.txt']).map((text) =>
  ({ text, words: text.split(' ').map((t) => list.findIndex((w) => w.name === t)) }));
const image = core.bank('TEST BANK', words, phrases);
assert.ok(Buffer.from(image).equals(desktop), 'bank image differs from bank_tool');
assert.ok(Buffer.from(core.uf2()).equals(readFileSync(join(dir, 'desktop.uf2'))), 'UF2 differs from bank_tool');
console.log(`bank and UF2 identical to bank_tool (${image.length} bytes)`);

// A library with an existing one kept beside it.
const second = core.bank('SECOND', words.slice(0, 1), []);
const both = core.library([image, second]);
writeFileSync(join(dir, 'second.cvbank'), second);
execFileSync(TOOL, ['pack', join(dir, 'both.cvbank'), join(dir, 'desktop.cvbank'), join(dir, 'second.cvbank')]);
assert.ok(Buffer.from(both).equals(readFileSync(join(dir, 'both.cvbank'))), 'library differs from bank_tool');
assert.deepEqual(core.open(both).map((b) => [b.name, b.words, b.phrases]), [['TEST BANK', 4, 2], ['SECOND', 1, 0]]);
const parts = core.split(both);
assert.ok(Buffer.from(parts[0].bytes).equals(desktop) && Buffer.from(parts[1].bytes).equals(Buffer.from(second)), 'split differs');
const fromUf2 = readUf2(new Uint8Array(readFileSync(join(dir, 'both.uf2'))));
assert.ok(Buffer.from(core.library(core.split(fromUf2).map((b) => b.bytes))).equals(Buffer.from(both)), 'UF2 round trip differs');
assert.throws(() => readUf2(new Uint8Array(512)), /isn't a UF2/);
assert.equal(core.library(Array(17).fill(second)), null);
console.log('library identical to bank_tool');

// Speaking, screens, and refusing bad files.
core.open(image);
const voice = { pitch: -1, speed: 0, formant: 0, bend: 0, intone: 1, chirp: 0.5 };
const word = core.speak(0, 0, 48000, voice), phrase = core.speak(1, 1, 48000, voice);
assert.ok(word.audio.some((v) => Math.abs(v) > 0.05) && word.audio.every((v) => Math.abs(v) <= 1));
assert.equal(phrase.starts.length, 4);
assert.ok(core.speak(0, 0, 48000, { ...voice, speed: 1 }).audio.length < word.audio.length * 0.7);
assert.ok(core.screen(0, 0, 0).some(Boolean) && core.message('A', 'HELLO', 'B').some(Boolean));
const damaged = image.slice();
damaged[60] ^= 1;
assert.throws(() => core.open(damaged), /damaged/);
assert.throws(() => core.open(new Uint8Array(100)), /isn't a CVSpeak bank/);
assert.equal(core.encode(new Float32Array(8000), 8000), null);
assert.equal(core.bank('X', [], []), null);
console.log('voice, screens and file checks OK');

// Zips: read back here, and by the system's unzip.
const zip = Buffer.concat(writeZip(recordings));
writeFileSync(join(dir, 'bank.zip'), zip);
const back = await readZip(zip.buffer.slice(zip.byteOffset, zip.byteOffset + zip.length));
assert.deepEqual(back, recordings);
execFileSync('unzip', ['-tq', join(dir, 'bank.zip')]);
let deflate = true;
try { new DecompressionStream('deflate-raw'); } catch { deflate = false; }  // node 21.2 and up; every browser
if (deflate) {
  execFileSync('zip', ['-qr', 'deflated.zip', 'Test Bank'], { cwd: dir });
  const packed = readFileSync(join(dir, 'deflated.zip'));
  const unpacked = await readZip(packed.buffer.slice(packed.byteOffset, packed.byteOffset + packed.length));
  assert.deepEqual(unpacked.find((f) => f.name === 'hello.wav').data, recordings[0].data);
}
console.log(deflate ? 'zip OK' : 'zip OK (deflated zips not checked: this node is too old)');
