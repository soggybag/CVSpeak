# CVSpeak

CVSpeak is a Eurorack speech synthesizer in the spirit of the Speak & Spell. It speaks words and phrases with a gritty 8 kHz LPC voice. You trigger words from a sequencer, play them at a pitch with 1V/oct, stretch their timing, and step through whole sentences one trigger at a time.

The hardware will be an RP2350-based module with an OLED display and an encoder, in the style of Ornament & Crime, and will be built with SMD parts assembled by JLCPCB. The module is being prototyped first as a **VCV Rack 2 plugin**. The plugin and the future firmware share the same C++ DSP core, so what you hear in Rack is what the module will do.

**Status:** early development. The speech engine, Word and Phrase modes, the display and menu, the panel and the VCV plugin work. The vocoder and hardware are still to come. See [PLAN.md](PLAN.md) for the full roadmap.

## Features

- **LPC speech engine** modeled on the TMS5220 (the Speak & Spell chip family): 8 kHz, 10-pole lattice filter, 25 ms frames. It uses its own encoder and quantization tables, not TI ROM data.
- **Word mode**: TRIG speaks the selected word.
- **Phrase mode**: each TRIG speaks the *next* word of a sentence, RESET goes back to the first word, and EOW (end of word) can be patched back into TRIG to speak the whole phrase.
- **Pitch** (1V/oct) and **Speed** (0.25–4×) are independent of each other.
- **Intonation**: from a flat, singable robot monotone to the word's natural pitch contour.
- **Chirp**: from a clean pulse to a buzzy, metallic TI-style excitation.
- **Formant**: shifts the vocal tract from deep and huge to tiny, without changing pitch or speed.
- **Bend**: circuit-bending glitches, from bit flips in the stored speech data to stuttering frames.
- **Carrier In**: patch any audio in and the words speak *through* it (talking synth). Blend mixes it with the internal buzz.
- **Select CV** at one word or phrase per semitone, so a note sequencer can pick words.
- A tiny vocabulary footprint of about 100 bytes per word. the 90 built-in words take about 10 KB.

## Download

Prebuilt plugins for Windows, Linux, Intel Macs and Apple Silicon Macs are on the [Releases page](https://github.com/soggybag/CVSpeak/releases). Download the `.vcvplugin` file for your system. In Rack 2, choose **Help → Open user folder**, put the file in the `plugins-…` folder there, and restart Rack.

## VCV Rack module

The display and menu are shared code: VCV draws the same 128×64 pixels the hardware's OLED will show.

| Control | What it does |
|---|---|
| **Encoder** (SELECT) | Main screen: turn to choose the word (Word mode) or phrase (Phrase mode). Click to open the menu. Drag up and down or use the scroll wheel to turn it. |
| **BACK** | Main screen: switches between Word and Phrase mode. In the menu: stops editing, then leaves the menu. |
| **Menu** | MODE (Word / Phrase), TRIG (a trigger during a word: CUT it off, or SKIP the trigger) and CHIRP (excitation character, from clean to TI-style buzz). Turn to pick a setting, click to edit it, turn to change it, click or BACK when done. |
| **INTONE** | 0% = monotone at the set pitch, 100% = the recorded pitch contour. |
| **PITCH** / **V/OCT** | Speaking pitch. The word's median pitch lands on this note (default C3). |
| **SPEED** | How fast the word is spoken, without changing pitch. |
| **FORMANT** / **FORM** CV | Vocal tract size, ±1 octave, without changing pitch or speed. |
| **BEND** / **BEND** CV | Circuit-bend glitches: random bit flips in the speech data plus stuttering frames. Different every trigger. CV is 0–10 V. |
| **BLEND** | With CARRIER patched: 0 = internal buzz, 1 = carrier only. Hiss sounds always keep their noise, so words stay intelligible. |
| **CARRIER** | Audio to speak through, e.g. a saw or chord. Its level is evened out automatically. |
| **SPEED** CV | Adds to SPEED. |
| **TRIG** / **SPEAK** button | Speaks the word, or the next word in a phrase. The button can kick-start an EOW → TRIG loop. |
| **RESET** | Phrase mode: the next TRIG speaks the first word. It doesn't cut off the current word, and RESET plus TRIG together speak word 1. |
| **SEL CV** | Adds to the encoder's choice, one item per semitone (1/12 V), wrapping at the ends. The display header shows the offset (e.g. `CV+3`). |
| **EOW** | A trigger when each word finishes. |
| **OUT** | Audio, soft clipped to stay within ±5 V. |

For SPEED and FORM CV, ±5 V sweeps the knob's whole range.

The display is drawn 1.5× larger than the real 1.3" OLED so it's readable at 100% zoom. Right-click the module and choose **Hardware-size display** to see it at its actual size. Patches save the selected word and phrase by name, so they survive vocabulary changes. Patches from v2.0.x keep their settings.

## Make your own words

The bank maker page in [`web/`](web/README.md) records words in the browser, plays them in CVSpeak's voice, and makes a word bank for the module or for VCV Rack. The command line route is in [`banks/README.md`](banks/README.md).

## Building

You'll need macOS with the Xcode command line tools, plus VCV Rack 2 Free from <https://vcvrack.com/Rack>. Rack 1.x can't load this plugin. Creating new words also needs macOS, for `say` and `afconvert`, but building doesn't, because the generated word data is committed.

Download the Rack SDK once:

```sh
mkdir -p sdk && cd sdk
curl -LO https://vcvrack.com/downloads/Rack-SDK-2.6.6-mac-arm64.zip
unzip Rack-SDK-2.6.6-mac-arm64.zip && rm Rack-SDK-2.6.6-mac-arm64.zip
cd ..
```

Then:

```sh
make test          # run the DSP core's unit tests
make render        # speak every word into build/render.wav (no Rack needed)
make screens       # print the display screens as ASCII art (no Rack needed)
make panel         # regenerate the panel SVG and widget positions from tools/make_panel.py
make               # build the VCV Rack plugin
make install       # package it into Rack 2's plugin folder
make dist          # package dist/CVSpeak-<version>-<os>-<cpu>.vcvplugin to share
```

Restart Rack after installing, since Rack only loads plugins at startup. If you'd rather skip packaging while iterating, run `make vcv-link` once. It links Rack's plugin folder to this repository, and after that each change only needs `make` and a Rack restart. Don't mix the two: `make install` would put a packaged copy next to the link, so use `make vcv-install`, which refuses to run while the link exists.

The hardware lives in [`hardware/`](hardware/) and the Pico 2 firmware in [`firmware/`](firmware/) (`make firmware`; see its README).

The repository root is the plugin folder (`plugin.json`, `src/`, `res/`), which is the layout the VCV Library build expects.

### Releases

GitHub Actions ([`.github/workflows/build.yml`](.github/workflows/build.yml)) runs the unit tests and builds all four platforms on every push to `main` and every pull request. Those builds can be downloaded from the run's **Artifacts** section. To publish a release:

1. Bump `"version"` in `plugin.json` (e.g. `2.0.2`). The major number stays 2 to match Rack 2.
2. Commit, then tag and push: `git tag v2.0.2 && git push origin main v2.0.2`.

The workflow attaches the four `.vcvplugin` files to a new GitHub Release. It refuses to publish if the tag doesn't match `plugin.json`'s version.

## Creating words and phrases

The built-in bank is **CORE**: 90 words and 14 phrases from [`banks/core/`](banks/core/). The module and the plugin can load up to 16 more banks. To make your own, use the bank maker page (above) or see [`banks/README.md`](banks/README.md); neither needs a rebuild.

### Change the built-in bank

| In `banks/core/` | Contents |
|---|---|
| `words.txt` | The words, in SEL CV order (one per semitone), with optional pronunciation hints for `say` |
| `phrases.txt` | The phrases, one per line. Words that aren't in `words.txt` are added after it |
| `<word>.wav` | A recording of each word, any sample rate |

```sh
make builtin                              # every word needs a recording
make builtin SAY="Reed (English (US))"    # draft: macOS `say` fills in the missing ones
make test && make install                 # and `make firmware` for the module
```

`make builtin` encodes the words into `dsp/src/words_generated.cpp` and `phrases_generated.cpp`. Don't edit those by hand. They're committed so the project builds without the recordings, which aren't (`.gitignore` excludes `*.wav`).

**The words are still a draft made with `say`.** Apple's voices may not be used in a product you sell, so they need recording first: [`banks/RECORDING.md`](banks/RECORDING.md).

Moving a word changes which SEL CV note selects it. Saved patches find words by name.

### What to expect

LPC at 8 kHz is meant to sound robotic, and that's the charm. A few things are normal:
- Consonants like "s", "t", "k" and "p" are played as short bursts of hiss, because that's how they're encoded. Hard consonants at the start or end of a word, such as the "k" in "comic" or the "p" in "-tep", come out as brief clicks or puffs.
- Loud noise in the middle of a *vowel* is a bug: the encoder misjudged a vowel as hiss. The encoder guards against this, and `make test` checks for it, but if you hear one, note the word and open an issue.
- The output soft clips. Below 70% of full scale nothing changes. Above it, peaks are rounded off smoothly and never reach full scale. On normal words that's inaudible (under 0.2 dB of level change). With heavy Bend, glitch spikes turn into crunchy saturation, like a circuit-bent toy overdriving its speaker. A safety limiter catches only extreme spikes (above 3×), so they don't saturate into a harsh square wave.

## Project layout

| Folder | What |
|---|---|
| `dsp/` | Shared C++17 DSP core: no Rack or Pico dependencies, float only, no allocation in audio code |
| `tests/` | Unit tests for the core (`make test`) |
| `banks/` | Word lists and phrases for the built-in bank (`core`) and the others |
| `tools/` | Bank builder, render tool and generation scripts |
| `src/`, `res/`, `plugin.json` | The VCV Rack 2 plugin: a thin wrapper around `dsp/`, its panel, and its manifest |
| `firmware/` | RP2350 firmware (planned) |
| `hardware/` | KiCad project (planned) |
| `sdk/` | Rack SDK, downloaded locally and not committed |

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).
