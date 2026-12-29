# Bank maker page

A web page where anyone can record their own words for CVSpeak, hear them in the
module's voice, and download a word bank for the module (`.uf2`) or VCV Rack (`.cvbank`).
It's a static page: recordings stay in the visitor's browser and nothing is uploaded.

The encoder, the voice, the screens and the bank and UF2 writers are the module's own C++
(`dsp/`), compiled to WebAssembly, so the page sounds like the module and its files match
`bank_tool`'s.

| File | What |
|---|---|
| `index.html`, `style.css`, `app.js` | The page |
| `recorder.js` | Takes uncompressed samples from the microphone (AudioWorklet) |
| `lib.js` | WebAssembly calls; word lists, WAV and zip files |
| `cvspeak_web.cpp` | The C++ functions the page calls |
| `test.mjs` | `make web-test`: the page's files against `bank_tool`'s, byte for byte |

## Build and run it here

Once, install the compiler (Emscripten, about 1.6 GB, in the gitignored `sdk/`):

```sh
git clone --depth 1 https://github.com/emscripten-core/emsdk.git sdk/emsdk
sdk/emsdk/emsdk install latest && sdk/emsdk/emsdk activate latest
```

Then:

```sh
make web-serve     # http://localhost:8123
make web-test
```

The microphone only works on `localhost` or over https.

**Quiet microphones:** Firefox and Safari can deliver a Mac's microphone about 40 dB down, whatever
System Settings shows (Firefox: bugzilla.mozilla.org 2074016). So the page judges a voice against the
room rather than by a fixed level, and brings each recording up to a normal level.

## Publish it

`.github/workflows/web.yml` tests, builds and publishes the page to GitHub Pages when a
push to `main` changes it. Turn that on once in the repository: Settings → Pages →
Source: **GitHub Actions**.

## Several banks

Loading a bank UF2 replaces every bank loaded before it, because they share one region of the
flash. So a download always holds all the banks in the page: the ones made here (the tabs at
the top) and any added from a `.uf2` or `.cvbank`. A bank from a file with the same name as an
earlier added one replaces it; one with the same name as a bank made here is skipped.

## Not in it yet

- Text to speech for typed words (Piper or eSpeak NG in the page, licence permitting).
- Opening a `.cvbank` to edit it. A bank holds encoded speech, not the recordings, so its
  words could be reordered and put in phrases but not trimmed.
- Cutting one long take into words (`make split` does this on the desktop).
- Sending a bank in as a community voice: needs a contributor licence first (PLAN.md).

## If recording misbehaves

Add `?mictest` to the address. Finish then also downloads `mic-test … dB.wav`: everything the
microphone sent, raised to full level (the name says how quiet it was). `WordListener` in `lib.js`
finds the words; `make web-test` runs it on simulated rooms.

Known microphone quirks: Safari on a Mac opens the microphone about 35 dB down and turns it up
3.7 to 3.9 s later (measured on 26.6, three takes), so there the page waits 4.5 s before listening.
