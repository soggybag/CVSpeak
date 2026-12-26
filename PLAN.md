# CVSpeak — Project Plan

A Eurorack speech module in the style of the Speak & Spell, built on the RP2350.
We prototype it as a VCV Rack module first, using a DSP core that is shared with the firmware.

## 1. Feature set

### Display and menu (Ornament & Crime style)
- **128×64 OLED** with a **push encoder**, plus a **back/shift button**. Starting point: one encoder and one button. Try it in VCV and add a second encoder only if the menu feels cramped.
- The display shows the current mode, bank or phrase name, and the word being spoken (with the current word highlighted in Phrase mode). It also has a settings menu: retrigger behavior, excitation source, calibration, and so on.
- **Main screen:** turn the encoder to scroll through banks or phrases, and push it to open the menu.
- The UI is shared code: it lives in `dsp/` (`ui.h`, `framebuffer.h`) and draws into a 1-bit 128×64 framebuffer. VCV draws that framebuffer on screen, and the firmware sends it to the OLED. Menus behave the same on both, and we design them in VCV first.

### Speech modes (selected from the menu)
| Mode | Word / Phrase knob + CV | TRIG | RESET |
|---|---|---|---|
| **Word** | Selects a word from the whole vocabulary | Speaks the selected word | — |
| **Phrase** | Selects a phrase (a sentence or paragraph bank) | Speaks the **next word** in the phrase, wrapping at the end | Moves back to the first word (doesn't cut off the current word) |
| **Scan** | Knob selects the phrase. **SEL CV picks the word inside it** (one word per semitone, wrapping) | Speaks the word at the CV position | — |
| **Turing** | Knob selects the phrase. **SEL CV adds to CHANGE** (+5 V = full range) | Steps a Turing-machine register and speaks the word it points to | Rewinds the loop to its first step |

- **Scan** covers "random word from a phrase": patch a random or S&H CV into SEL. A sequencer CV gives a fixed word order, and a slow LFO sweeps through the phrase.
- **Turing** (added 2026-12-08), after Music Thing's Turing Machine:
  - A 16-bit register rotates one step per trigger. On each step the bit coming round is flipped with probability CHANGE / 2, so CHANGE 0 = a locked loop that repeats, 50% = slowly mutating, 100% = fully random.
  - LENGTH (2–16, menu) sets the loop length in triggers.
  - The word is the register's top 8 bits scaled onto the phrase: `value8 × phrase length >> 8`.
  - The display shows the loop as a row of cells along the bottom, with the current step marked, and CHANGE % in the header.
  - The register is seeded from a hardware random number at power-up (`get_rand_32()` on the Pico, `random::u32()` in VCV).
- **Switching modes**: BACK on the main screen cycles Word → Phrase → Scan → Turing. CHANGE and LENGTH are in the menu.

- **EOW out**: fires a trigger when each word ends. Patch it back into TRIG to speak a whole phrase on its own, or use it to clock other modules.
- **Retrigger behavior**: if a trigger arrives while a word is still playing, the current word is cut off and the next one starts. A "finish word first" setting can come later.
- **Phrase changes**: if the Phrase CV changes partway through, the next trigger starts at word 0 of the new phrase. This keeps the behavior predictable when you sequence phrases.
- **Phrase files**: phrases are written as plain text, e.g. `phrases.txt` → `HELLO / I AM / A ROBOT`. A tool script turns them into tables of word indices at build time.

### Sound controls (apply in every mode)
- **Pitch**: 1V/oct, and independent of speed
- **Speed**: how fast the LPC frames advance, i.e. time-stretch
- **Formant**: shifts or warps the filter coefficients
- **Bend**: imitates circuit bending by corrupting bits, freezing frames, scrambling coefficients, and so on

### Excitation and vocoder
1. **Internal excitation**: the classic buzz-and-noise source of the TMS5220
2. **Carrier In (talking synth)**: when a cable is plugged in, external audio replaces the internal excitation, so the LPC words "speak through" your oscillator. The DSP cost is close to zero. A **Blend** control mixes internal and external excitation.
3. **Channel vocoder mode** *(stretch goal)*: a 12–16-band vocoder. **Mod In** is the modulator (a live voice, drums, etc.) and **Carrier In** is the carrier. If Mod In is empty, the module's own speech becomes the modulator.

## 2. Panel I/O draft (14 HP)
- **Display**: 128×64 OLED, 1.3" SH1106, SPI
- **Encoder** (with push) and a **Back/Shift button**
- **Speak button**: a manual trigger that ORs with TRIG. It's needed to kick-start an EOW → TRIG self-patch, since EOW can't fire until a word has played.
- **Knobs**: Pitch, Speed, Formant, Bend, Blend, Intonation. Word/Phrase selection is on the encoder, and its CV is added on top. Mode and Chirp are menu settings (decided in Phase 3).
- **Inputs**: Trig, Reset, Word/Phrase CV, Pitch 1V/oct, Speed CV, Formant CV, Bend CV, Carrier In, Mod In
- **Outputs**: Audio Out, EOW

## 2a. Manufacturing constraints
- The PCBs will be **assembled by JLCPCB using SMD parts**. Prefer **LCSC Basic** parts, and use **Extended** parts only when no Basic part fits. Each Extended part adds a setup fee per order, so keep the number of different Extended parts low.
- Use **0603 passives** from the Basic library, and pick standard values (E12/E24 series) that are in Basic.
- Expected Extended parts: the audio codec (ES8388), the buck, the op-amps, and in v1 the RP2350 and its QSPI flash. *Check stock on LCSC before locking the schematic.*
- **Through-hole panel parts**: jacks, pots, the encoder, the OLED and the power header. These are hand-soldered. **One board** (decided 2026-11-07, as on Palimpsest): panel parts on the front; the Pico 2, power header and all SMD parts on the back, assembled by JLC.
- Keep the design JLC-friendly: 2- or 4-layer board, standard via sizes, and fiducials and tooling holes per JLC's guidelines.

## 3. Architecture
```
CVSpeak/
  dsp/        plain C++17, float only: LPC decoder, word bank, phrase sequencer,
              excitation, vocoder. No dependency on Rack or the Pico SDK.
              plus the shared menu and screens (ui, framebuffer), drawn into a 128x64 1-bit framebuffer
  tests/      unit tests for the core (make test)
  tools/      Python: WAV → LPC encoding, phrases.txt → C++ tables, render-to-WAV test
  src/ res/   VCV Rack plugin wrapper and panel (GPLv3); plugin.json + Makefile at the repo root
  firmware/   Pico SDK wrapper: ADC/I2S/GPIO → dsp core
  hardware/   KiCad schematic + PCB + panel
```
- The core runs at its own internal rate (8 kHz for LPC; 32–48 kHz for the vocoder). Each wrapper handles resampling.
- One `Voice::process(const Inputs&, float* out, int n)` API, called by both wrappers.

## 4. Phases

### Phase 0: Setup ✅ (2026-11-07)
- Git repo, folder layout, Rack SDK 2.6.6 in `sdk/` (gitignored).
- Desktop harness: `make test` (unit tests) and `make render` (renders the core to WAV).
- VCV plugin skeleton: Trig, Reset, V/Oct, Audio and EOW, plus a stand-in OLED display, all driven by a placeholder buzz voice.
- ☐ Install VCV Rack 2 Free. The machine currently has Rack 1.1.6, which can't load v2 plugins.

### Phase 1: LPC core ✅ (2026-11-07)
- TMS5220-style bitstream (`dsp/include/cvspeak/lpc_format.h`): 4-bit energy, 6-bit pitch, repeat flag, K1–K10 at 5/5/4/4/4/4/4/3/3/3 bits, and unvoiced frames carry only K1–K4. The quantization tables are our own (arcsine-spaced K, log-spaced energy and pitch), not TI's.
- Decoder (`LpcSynth`): runs at 8 kHz with 25 ms frames, interpolates parameters per sample, and uses a 10-pole lattice filter, de-emphasis and a DC blocker. Voice resamples to the host rate with a 3.6 kHz anti-image low-pass.
- Our own encoder (`tools/lpc_encode`) shares the format and analysis code with the decoder. `make words` speaks `tools/words.txt` with macOS `say` (voice "Reed", 150 wpm) and writes `dsp/src/words_generated.cpp`: 30 words in about 3 KB.
- Controls: Pitch (1V/oct; word median → V/Oct), Speed (0.25–4×, independent of pitch), **Intonation** (0 = monotone, 1 = recorded contour), **Chirp** (impulse ↔ TI-style chirp excitation, loudness-normalized).
- Verified: 12 unit tests. Decoded loudness is within about 1.3 dB of the originals on average (worst case 3 dB) at the default Chirp of 0.5, and the frame-loudness envelope tracks the originals (correlation 0.67–0.99).
- Not done yet: a TI-compatible table mode, so existing TMS5220 LPC data could be played.

### Phase 2: Modes and sequencer ✅ (2026-11-07)
- Word mode and Phrase mode (`dsp/include/cvspeak/sequencer.h`). TRIG advances and wraps. RESET rewinds without cutting off the current word, and it applies before TRIG, so RESET and TRIG together speak word 1. Changing phrase starts the new one from word 1. In Word mode, RESET does nothing.
- Selection = knob (0..1 across the list) + CV at **one item per semitone** (1/12 V), wrapping at both ends, so note sequencers and quantizers can pick words.
- `tools/phrases.txt` → `make phrases` (`tools/make_phrases.py`) → `dsp/src/phrases_generated.cpp`. The script rejects words that aren't in `words.txt`, and `make words` rebuilds phrases too, since word indices can shift. 11 phrases so far.
- VCV: Mode switch (moves to the menu in Phase 3), Select knob with name tooltip, SEL CV jack. The Phrase display highlights the spoken word, underlines the next one, and scrolls long phrases.
- 19 unit tests.

### Phase 3: VCV Rack module
**3a ✅ (2026-11-07):**
- **Formant:** the synth runs at 8 kHz × 2^formant, with pitch and frame timing in real time; ±1 octave on the knob, ±1.5 octaves with CV.
- **Bend:** bitstream bit flips (up to 3%/bit) and frame stutters (up to 50%), both scaling with amount². Reseeded on every trigger.
- **Carrier In + Blend:** the carrier is decimated to the synth rate and normalized to unit power. It replaces voiced excitation only.
- CV inputs for Speed, Formant and Bend.
- Output stage: a safety limiter above 3× (instant attack, 50 ms release), then a tanh soft clipper with its knee at 0.7, so the output stays within ±1. Bend could spike to 16×, and some words reach about 1.3×. Normal words change level by under 0.2 dB; the limiter is active 0% / 0.6% / 2.6% of the time at Bend 0 / 0.5 / 1. The same stage goes before the hardware DAC, so overloads sound the same in VCV and on the module.
- 28 unit tests.

**3b ✅ (2026-11-07): shared display and menu**
- `dsp/include/cvspeak/framebuffer.h`: 128×64 1-bit framebuffer in SSD1306/SH1106 page order (the firmware sends `data()` as-is), plus our own 5×7 font, uppercase only (lowercase prints as uppercase), at 1× or 2×.
- `dsp/include/cvspeak/ui.h`: screens and menu, driven by `turn()`, `push()` and `back()`. The UI owns the settings (mode, word, phrase, intonation, chirp).
  - Main screen, Word mode: the selected word large (2×, or 1× if it doesn't fit), its neighbours above and below, and the word being spoken.
  - Main screen, Phrase mode: the phrase word-wrapped, spoken word inverted, next word underlined, scrolling, word position in the header.
  - The header shows the SEL CV offset (`CV+3`).
  - Menu: Mode, Intonation, Chirp (5% steps).
- **Decided: Chirp and Mode move into the menu.** Intonation was in the menu too, but came back as a knob in 3c: it's the most playable of the three. Back on the main screen toggles Word/Phrase for quick live switching.
- `SelectCv`: SEL CV with hysteresis (0.15 semitone past the halfway point), so a CV sitting on a boundary doesn't flicker. Shared, so the hardware gets it too.
- VCV:
  - An endless encoder widget (drag or scroll to turn, click to push) plus Back, Speak and the display grouped together at the top.
  - Events are applied on the audio thread.
  - The display is drawn 1.5× the real OLED size by default (one OLED pixel ≈ one screen pixel at 100% zoom). The context menu has a true 1.3" size option.
  - Settings are saved in the patch JSON, with the word and phrase saved by name. v2.0.x patches migrate from their old knob and switch values; the old param ids are kept but hidden.
- `make screens` prints every screen as ASCII art.
- 32 unit tests.

**3c ✅ (2026-11-07): panel artwork**
- `tools/make_panel.py` is the single source of the layout. It writes `res/CVSpeak.svg` and `src/panel_layout.hpp` (positions the VCV widgets use), and fails if any component bodies or labels overlap. `make panel`; `make panel-preview` also renders `build/panel_preview.png` with component outlines.
- Two colours, so it can be made as an FR4 panel at JLCPCB: red solder mask, white silkscreen. Labels use the OLED's own 5×7 pixel font, drawn as paths (stdlib Python, no font tools needed).
- Layout, top to bottom: title; display on the left with the encoder and Back in a column to its right (O&C style); Pitch, Speed, Formant; Bend, Blend, Intonation; 8 input jacks in two rows; Speak beside TRIG's column, and EOW and OUT on a white output block. Putting the encoder beside the display, rather than in a row under it, freed a knob slot, which went to Intonation. The space between Speak and the outputs is free for a future Mod In (Phase 4).
- ✅ Done when: the module is fun to patch. Keep iterating on the controls here, where changes are cheap; the layout is one script away.

### Phase 4: Vocoder mode (stretch)
- Channel vocoder in the core, with a tunable band count and an envelope follower.
- Measure its CPU cost and confirm it fits the RP2350 budget at 32 kHz on one core.

### Phase 5: Firmware (Pico 2 + ES8388 breakout), in parallel with Phase 6
Mitchell builds and designs Eurorack PCBs, so there's no full analog breadboard: the analog blocks come from Palimpsest and are benched on its boards (`hardware/docs/Hardware Decisions.md`).
- `firmware/` with the Pico SDK, sharing `dsp/` with VCV. **Skeleton done (2026-11-07):** builds with SDK 2.3.1 (`make firmware`, `make firmware-breadboard`), about 59 KB of flash. ES8388 setup, I2S PIO, SH1106, mux/ADC/encoder controls, UI and display on core 0, audio on core 1, a USB serial load meter. Not yet run on hardware: see the bring-up checklist in `firmware/README.md`.
- Breadboard: a bare Pico 2, an ES8388 breakout, the 1.3" OLED and an encoder. Prove the I2C setup, the 12 MHz MCLK on GPOUT0, I2S both ways, the screens, and the CPU budget at Formant +1.5 octaves.
- Core 0 handles UI and CV; core 1 runs the audio DSP, with I2S driven by DMA. The word bank lives in QSPI flash.
- ✅ Done when: it sounds the same as the VCV version.

### Phase 6: Hardware (dev board v0)
- Decisions, pin map and test plan: `hardware/docs/`.
- One board with a Pico 2 module, ES8388, Palimpsest's power / CV / gate / output blocks, two 74HC4051s, and the 1.3" OLED.
- Schematic and board scripted after Palimpsest's flow. The panel PCB is generated from `tools/make_panel.py`'s layout.
- Bench the shared blocks on the Palimpsest boards (arriving the week of 2026-11-09) before ordering.
- 1V/oct calibration routine in firmware.
- v1 later: chip-down RP2350 for cost.

### Phase 7: Scan and Turing modes ✅ (2026-12-08)
- Shared core (`sequencer.h/.cpp`): `Mode::Scan` and `Mode::Turing`, `TuringRegister` (16-bit, xorshift RNG, LENGTH 2–16), `PhraseSequencer::scan()`, `turing()`, `cue()`. RESET also rewinds the Turing loop.
- `resolveSelection()` in `ui.h` maps the knob and SEL CV for each mode, so VCV and the firmware share one mapping.
- UI: the BACK button cycles all four modes; CHANGE and LENGTH menu items; Scan and Turing main screens (`make screens`).
- VCV: patch JSON saves the mode as word/phrase/scan/turing, plus change and length. Tooltips updated.
- Firmware: the new controls pass to core 1; the RNG is seeded with `get_rand_32()` (`pico_rand`).
- 37 unit tests. `make vcv`, `make firmware` and `make firmware-breadboard` build.
- **No hardware change.** The modes reuse TRIG, RESET and the SEL CV jack.

### Phase 8: Bank format (started 2026-12-08)
Move the vocabulary out of the firmware image so words can change without a rebuild.
- ✅ **Format v1** (`dsp/include/cvspeak/bank.h`): 32-byte header (magic `CVSB`, version, size, CRC-32), word table (name, LPC data, frames, median pitch), phrase table (text, word indices). Read in place, with no copy and no heap, so a big bank costs no RAM. `Bank::open()` checks the CRC and every offset and word index; bad data falls back to the built-in vocabulary. `writeBank()` writes one (desktop, VCV, and later the web tool).
- ✅ **`Bank` layer**: the voice, sequencer and UI take a `const Bank*` (default: the built-in words), so VCV and the firmware can switch banks.
- ✅ **`bank_tool`** (`make bank`): `build` writes the built-in vocabulary as `build/builtin.cvbank` (51 words, 7.5 KB, about 148 bytes a word); `info` checks and lists a bank; `uf2` wraps one for BOOTSEL drag and drop.
- ✅ **Firmware**: at boot, reads a bank from flash at 1 MB (0x10100000, up to 3 MB) or uses the built-in words. Prints which over USB serial, and warns if the firmware image ever grows past 1 MB. A firmware UF2 and a bank UF2 never overwrite each other.
- ✅ **VCV**: right-click → "Load word bank…" / "Use built-in words". The path is saved in the patch; if the file is missing, the built-in words play and the path is kept. Words and phrases are saved by name, so patches survive bank edits.
- 3 new unit tests: round trip, damaged images rejected, and voice and UI on a loaded bank (including a switch mid-word). 40 in all.
- ✅ **Banks from recordings** (2026-12-08): `make mybank BANK=banks/<folder>` builds a `.cvbank` and a `.uf2` from a folder of WAVs (one per word, any rate, PCM or float, mono or stereo), with optional `words.txt` (order, file names, pronunciations) and `phrases.txt`. `SAY="voice"` fills missing words with macOS `say` for trying ideas out. Flags clipped, quiet, silent and over-long takes. How-to: `banks/README.md`; example: `banks/example/`.
  - The LPC encoder moved into the shared core (`dsp/src/lpc_encoder.cpp`, with a windowed-sinc resampler to 8 kHz), ready for the web tool's WASM build. Checked: it encodes the built-in vocabulary byte for byte as before.
  - 1 more test (resampler level, pitch and anti-aliasing). 41 in all.
- ✅ **Several banks** (2026-12-08): a bank library (`CVSL` header and a table of up to 16 banks) in flash or in a VCV file. A plain bank still works as a library of one. Banks carry a name (up to 15 characters). **BANK** is the first menu item; the built-in bank is always last. A damaged bank is skipped and the rest still load. Stale flash after a shorter library is ignored. `bank_tool pack` builds a library; `make banks` builds and packs the default set. CRC is now table-driven for the 3 MB power-up check. VCV saves the bank by name. Fixed on the way: the phrase screen read past its 128-word layout on longer phrases (now a window around the current word).
  - 2 more tests (library + BANK menu, 300-word phrase display), 43 in all, also clean under ASan/UBSan.
- Limits, user-facing: `banks/README.md` "Limits". The one that matters in practice is SEL CV reach, about 120 words.
- **To do**:
  - Bench the bank UF2 on a Pico 2 (firmware README, bring-up step 7). The UF2 family (ABSOLUTE) is unverified.

### Phase 9: Web vocabulary tool
**First version built 2026-12-26** in `web/` (`make web-serve`, `make web-test`; details in `web/README.md`): record hands-free with the mic or add sound files, trim, hear words and phrases in the module's voice with its knobs and screen, reorder, download `.uf2` / `.cvbank` / a `.zip` of the recordings. The page holds several banks, and existing banks can be added from a `.uf2` or `.cvbank`; every download has them all, since loading one replaces what was on the module. The UF2 bank drag and drop is confirmed on hardware. Not yet: text to speech, editing a `.cvbank`, submitting community voices. The user's first bank from the page (MY WORDS) loaded and shows in the BANK menu (2026-12-26).

The original plan:

A static page on **GitHub Pages** (free hosting, no server, works offline once loaded).
- **Voice sources**: record with the mic, drop in a WAV, or type text for TTS. TTS must run in the page so the audio can be captured: Piper or eSpeak NG compiled to WASM. (Browser Web Speech can't be recorded, so it's out.)
- **Encode and preview**: the shared `dsp/` LPC encoder and decoder compiled to WASM with Emscripten, so the preview sounds exactly like the module, including Pitch, Speed and Formant.
- **Edit**: trim the word, name it, build phrases by dragging words into order.
- **Export**:
  - a **UF2 bank** that writes only the bank region. Hold BOOTSEL, plug in USB, drag the file on. No tools to install.
  - a bank file for VCV.
- Import an existing bank to edit it.
- A desktop app isn't needed. If it's ever wanted, the same page can be wrapped later.

### Phase 10: Shipped vocabulary
- **CORE is the built-in bank since 2026-12-26** (`make builtin`, from `banks/core`), so one recording session covers both. The old 51-word bank is in `banks/classic`. Still the `say` draft voice until CORE is recorded.
- **Drafted 2026-12-08** (word lists, no recordings): `banks/core`, `solfege`, `chant`, `numbers-station`, `speeches`. Each is laid out in 12-word octaves for SEL CV. `make banks SAY="..."` builds a test library (49 KB) with macOS `say`. Details and playing ideas: `banks/README.md`.
- **Reworked 2026-12-08** after the first listen in VCV: longer phrases (8–25 words) and no one- or two-word filler. Added POETRY (Stein, Poe, Shakespeare, Blake, Carroll, Dickinson, Frost 1923, Coleridge, Lear, nursery rhymes). NUMBERS STATION became digits in English, German and Spanish, an octave apart, plus NATO and longer transmissions (including 867-5309). Order: CORE, SOLFEGE, POETRY, CHANT, SPEECHES, NUMBERS STATION.
- `make listen` speaks every word and phrase into `build/listen/` for auditioning. A frame scan found the encoder clean on 499 of 539 drafted words; the garble heard so far comes from the `say` draft voice and the respelled Latin, German and Spanish words.
- Ideas not drafted yet: vocal percussion (boom, tss, ka), vowels and syllables for choir pads, a countdown and launch bank.
- Next: record the words (voice licence, see Open decisions), listen in VCV, and trim the lists to what plays well.
- **Recording tools** (2026-12-08): `make script` prints a bank's reading script (every word in order, pronunciation hints, `MISSING=1` for the gaps). `make split` cuts one long take at the pauses into `<word>.wav` files. It refuses to write if the word count doesn't match, then shows a table and saves each piece to `split-check/` so a flub can be dropped (`DROP=8`). Tested on synthetic takes (44.1/48 kHz, a doubled word, −45 dB hiss): all 90 CORE words land in the right files. Guide: `banks/RECORDING.md`.

### Community voices (idea, 2026-12-08)
Recording ~540 words in several voices and languages is a natural community project, and it gives users a stake in the module.
- **Ask for**:
  - first, a voice per bank (low male for CHANT, a flat voice for NUMBERS STATION);
  - native speakers for the Latin, German and Spanish words;
  - later, whole new banks (other languages, vocal percussion, choir syllables).
- **Where**: the project's GitHub (issues for "I'll record X", pull requests with the WAVs), ModWiggler, VCV Rack community forum, Lines (llllllll.co), and the Super-Freq site. A short demo video of the banks (SOLFEGE singing its own notes, TURING on numbers) would help the call.
- **Contributor path today**: `banks/RECORDING.md` (script → one take → split → `make banks` → listen → pull request). That needs a terminal and the toolchain.
- **Contributor path later, the real one**: the Phase 9 web tool, run as a recording booth. It would:
  - show one word at a time, record it in the browser, and trim it automatically;
  - play it back through the WASM encoder, exactly as the module will sound;
  - let the contributor re-record that word on the spot;
  - export the bank folder, or submit it.
  The `split` logic (silence detection) and the encoder are already in shared code, ready to compile to WASM.
- **Licence for voices** (open):
  - Code is GPL-3.0. Recordings are better under a Creative Commons licence: CC BY 4.0 (credit required, commercial use allowed) or CC0 (no conditions).
  - Either way, contributors must grant use in sold modules. A one-paragraph contributor agreement, or a checkbox in the web tool, covers it. Have a lawyer look at the wording before taking outside recordings.
  - A sign-off line in each pull request records consent.
- **Credits**: per-bank voice credits in the manual and each bank's README, and on the website.
- **Quality bar**: before accepting a voice, run `make listen` on it and play it in VCV. Reject clipping, reverb and noise. Keep a reference set ("a good take sounds like this").

### Later ideas
- WebSerial bank upload without BOOTSEL (needs USB CDC in the firmware).
- A SAM- or Votrax-style phoneme mode for arbitrary words.

## 5. Open decisions
1. ~~**Audio I/O chip**~~: decided. **ES8388** (LCSC C365736), with a 12 MHz MCLK from the Pico's crystal (2026-11-07). See `hardware/docs/Hardware Decisions.md`.
2. **Width**: 14 HP for now. Revisit once the VCV panel layout is settled.
3. **Vocabulary**: word lists drafted (`banks/`). Whose voice records them is open. The voice must allow commercial use, and macOS `say` voices don't. Options:
   - your own recordings;
   - community voices (see "Community voices");
   - a Piper voice with a permissive licence (check each model card);
   - eSpeak NG (GPL, matching our licence).
4. ~~**License**~~: decided. GPL-3.0-or-later for everything (`LICENSE`, 2026-11-07).
5. **Licence for contributed recordings**: CC BY 4.0 or CC0, plus a grant for sold modules (see "Community voices").

## 6. Hardware notes (collected during VCV development)

Things the VCV prototype has settled that the firmware and PCB must match, so the module behaves the same as the plugin.

### Audio output
- **The DSP output stage is final and runs before the DAC:** a safety limiter above 3× (instant attack, 50 ms release), then a tanh soft clipper (knee 0.7). The core's output is always strictly within ±1.
- **Map ±1.0 to the DAC's full scale, and full scale to ±5 V at the jack.** The DAC then never clips, and the analog stage never sees more than ±5 V. That's comfortable headroom on ±12 V rails, so rail-to-rail op-amps aren't needed.
- Output buffer: op-amp gain stage to ±5 V, with about 1 kΩ in series at the jack for protection. The DSP removes DC (blocker at about 13 Hz), so DC coupling is fine. Add a coupling capacitor only if the codec's output has a DC offset.
- Bandwidth: speech fills up to about 3.6 kHz × the formant ratio, so about 10 kHz at +1.5 octaves. The codec's own 48 kHz reconstruction filter is enough; no extra analog anti-image filter is needed.
- Firmware: `tanh` only runs above the knee. On the M33, replace it with a cheap rational approximation if profiling shows it matters.

### Inputs
- **Carrier In needs a clean audio ADC** (see open decision 1). The DSP evens out the carrier's level, boosting it by up to 40 dB, so the input's **noise floor matters more than its gain**: an unpatched, noisy input would get boosted and "speak noise".
- **Use switched jacks with insertion detection on Carrier In (and Mod In).** VCV switches the carrier path on with `isConnected()`. The hardware needs the same: a jack with a normalling contact to ground plus a GPIO sense line. Without it, the module can't tell an empty jack from a silent cable.
- CV ranges, to match VCV:
  - Speed and Formant CV: ±5 V sweeps the whole knob range.
  - Bend CV: 0–10 V.
  - **SEL CV: one item per semitone (1/12 V ≈ 83 mV).** A 12-bit ADC across ±5 V gives about 2.4 mV per step, which is plenty. It still needs calibration, plus **hysteresis at item boundaries** so a CV sitting between two items doesn't flicker.
  - V/Oct needs calibration: offset and scale, stored in flash. This is already in Phase 6.
- TRIG and RESET: Schmitt behavior like Rack's (on above about 1 V, re-arms below about 0.1 V). Use a transistor or comparator front end, not the RP2350's internal pull-downs (erratum E9).
- RESET and TRIG arriving on the same step must speak word 1. In firmware, process RESET before TRIG within the same control tick, like the core does.

### Outputs
- EOW: in VCV it's a 1 ms, 10 V pulse. **On hardware, use 5–10 ms.** Some modules miss 1 ms triggers, especially if they scan their inputs slowly. Output 0–10 V (or 0–5 V) through a transistor or op-amp stage.

### CPU budget (to profile in Phase 5)
- The synth's tick rate is 8 kHz × 2^formant, so **at +1.5 octaves it runs at 22.6 kHz. That's the worst case to measure.** Each tick runs a 10-stage lattice filter, `log2`/`exp2` for pitch, a `sqrt`, and the noise or pulse generator.
- Each output sample at 48 kHz: interpolation, a biquad, the limiter, and the soft clip.
- If the worst case is too heavy: compute the pitch math once per frame instead of per tick, or limit Formant to +1 octave on the hardware.
- Bend adds only a xorshift random number per bit read and per frame: negligible.

### Controls
- SPEAK: a momentary tactile button that ORs with TRIG (needed to kick-start an EOW → TRIG self-patch).
- The encoder and back button take over Mode and Chirp: 6 pots (Pitch, Speed, Formant, Bend, Blend, Intonation), 1 encoder with push, and 2 buttons (Back, Speak).
- Display: 1.3" 128×64 OLED, SH1106, SPI version (7-pin), on the control board. Send the framebuffer by DMA. Its active area is 29.42 × 14.71 mm; the VCV panel reserves that area (drawn 1.5× by default).

### Panel and control board
- Use the coordinates in `tools/make_panel.py` (also in `src/panel_layout.hpp`) for the control board footprints, so the panel and PCB line up.
- **Check the OLED module's outline before committing the layout.** A 1.3" SPI module is about 35 × 33 mm, larger than its glass. On the left of the panel it should span roughly x 3–38 mm and y 10–43.5 mm: below the top rail zone (about 10 mm), left of the encoder column (EC11 body at about x 55–67 mm), and above the first pot row (bodies from about y 45 mm). Confirm against the real module's drawing.
- The hardware's display window is the OLED's glass (about 31 × 17 mm visible), smaller than the VCV view, which draws it 1.5×.
- Bottom outputs sit at y = 113.2 mm. A jack body (about 9 mm square) then ends near 117.7 mm, clear of the bottom rail zone.

### Memory
- The word bank is about 110 bytes per word (51 words ≈ 5.6 KB). Even thousands of words fit easily in QSPI flash.
