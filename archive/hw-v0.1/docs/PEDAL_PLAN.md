# Talking Guitar pedal: plan sketch (working name)

A guitar pedal built on CVSpeak's DSP. The guitar **is** the voice: its signal replaces CVSpeak's internal buzz, so the stored words come out through what you play. Each new note can speak the next word of a phrase.

Started 2026-11-25. A sketch to argue with, not a decided design.

## 1. Why this, and not a Miku clone

The Korg Miku Stomp (2014) tracks the guitar's pitch and sings a syllable at that pitch. That needs pitch tracking, so it's monophonic, adds delay, and hunts on chords, bends and the low strings.

Using the guitar as the carrier needs **no pitch tracking**:

- **Chords work.** The whole chord says the word.
- **No added delay** beyond the codec, a few ms at most.
- **The DSP is already written.** It's CVSpeak's Carrier In (`Voice::Inputs::carrier`, plus `blend`).
- **Consonants stay clear.** The carrier replaces voiced excitation only, so s, t and k still come from CVSpeak's own noise.

Miku-style pitch-tracked singing can come later as a mode (section 8).

## 2. What it does

| Feature | How |
|---|---|
| **Talk** | Guitar → carrier → LPC words. Speaks the selected word, or steps through a phrase |
| **Pick trigger** | An onset detector on the guitar input fires TRIG on each new note, so the phrase advances one word per note, like the Miku's lyric advance (section 3a) |
| **Gate + dynamics** | The voice follows your picking and goes quiet when you stop (section 3a) |
| **Foot trigger** | The SPEAK footswitch fires TRIG by hand |
| **Loop** | The EOW → TRIG self-patch done internally: the phrase repeats while you play |
| **Hold (talking wah)** | Freeze one frame (a vowel) and move between vowels with the expression pedal or the pick envelope |
| **Grit** | Saturate the guitar before it becomes the carrier (see section 3) |
| **Dry / wet** | The dry guitar stays analog with a MIX knob, so the clean sound never goes through the converters |

## 3. The one real sound risk: intelligibility

LPC words need a **bright, buzzy carrier**. A clean guitar is mostly fundamental, and its highs fall away fast, so the words can sound muffled. That's why talk boxes are almost always used with distortion.

- **GRIT:** a digital saturator (tanh, then hard clip) on the carrier only, before `Voice`. It adds the harmonics the formants need to shape. The dry path stays clean.
- The carrier is already normalised to unit power, so GRIT changes the tone, not the level.
- The synth runs at 8 kHz × 2^formant. With FORMANT at 0, the band ends at about 4 kHz. That's the Speak & Spell character, and FORMANT up opens it.
- **Test this first, in VCV** (section 6), before any hardware.

## 3a. The input envelope: pick trigger, gate, dynamics

**What the module does today.** `Voice` follows the carrier's level (20 ms, `kCarrierSeconds`) and **normalises** it to unit power, with boost capped at +40 dB (`kCarrierFloor`). On the module, that makes any oscillator talk at the same loudness. With a guitar, it does two unwanted things:

- **Flattens your playing.** A decaying note talks at full volume until it's 40 dB down, so soft picking talks as loud as hard picking.
- **Brings up noise.** When you stop playing, pickup hum and hiss get up to 40 dB of boost, and any word still playing talks through them.

**New block in `dsp/` (shared with VCV): one input envelope, three jobs.**

1. **Pick trigger.** Rectify the input and track two envelopes:
   - **fast:** about 1 ms attack, 10 ms release;
   - **slow:** about 100 ms.

   A pick counts when fast rises well above slow (about +6 dB) *and* fast is above the SENS floor. After a pick, the input is ignored for 50–80 ms, so one pick can't fire twice. Each pick fires TRIG.
2. **Gate.** The voice mutes (with a short fade) when the slow envelope falls below a threshold just above the noise floor. The threshold is a menu setting, or tied to SENS.
3. **Dynamics.** A DYNAMICS amount, 0..1, sets the carrier gain:
   - **0:** the module's flat, normalised level;
   - **1:** the raw level, so the voice follows your playing like a talk box.

   In between is a gentle compressor. This goes where `Voice` normalises the carrier. It can be a `VoiceInputs` field, so the module keeps its current behaviour at 0.

**Settings to tune in VCV with a real guitar:**

- the +6 dB jump ratio;
- the hold-off time (fast passages vs double-triggers on one pick);
- the gate threshold vs pickup hum;
- where DYNAMICS sounds best by default.

For fast playing, a "finish word first" option (already noted in `PLAN.md`) may be needed, so words aren't cut off every note.

## 4. Controls (first draft)

| Control | Kind | Does |
|---|---|---|
| Encoder + OLED | Digital | Picks the word or phrase. Push opens the menu: trigger mode (PICK / FOOT / LOOP / HOLD), Word or Phrase mode, DYNAMICS, gate threshold, pick hold-off, intonation, chirp, input gain |
| SPEED | Pot → ADC | Frame rate, 0.25–4×, as on the module |
| FORMANT | Pot → ADC | ±1 octave, as on the module |
| GRIT | Pot → ADC | Saturation before the carrier |
| SENS | Pot → ADC | Pick-trigger threshold |
| MIX | Analog pot | Dry ↔ wet. Fully CW = wet only |
| LEVEL | Analog pot | Output volume. CW = louder |
| BYPASS footswitch | Momentary → Pico | Toggles a relay bypass |
| SPEAK footswitch | Momentary → Pico | Tap = speak or next word. Hold (menu option) = reset the phrase, or hold the vowel |
| EXP jack (TRS) | → ADC | Assignable: FORMANT, vowel in HOLD, or **scrub** through the word |

- **Pot inputs:** four pots plus EXP make five analog inputs. The Pico 2 has three ADC pins, so one 74HC4051 stays, as on the module.
- **MIX and LEVEL are purely analog,** in the mixer stage, so they need no ADC.
- **Scrub:** rock the pedal to move through a word, like a talk box with a fixed mouth shape per position. It's a new DSP feature (an external frame-position input).

## 5. Hardware: what carries over, what's new

### The Pico, USB and words

- **The board must be a Pico 2 (RP2350).** The DSP is float-only, which needs the RP2350's hardware FPU. The RP2040 has none and would be too slow.
- **Words and phrases are compiled into the firmware** (`make words`, `make phrases`). 30 words take about 3 KB of the 4 MB flash.
- **USB is only for firmware updates:** a UF2 flash through BOOTSEL. Reaching the Pico's micro-USB inside the box is enough.
- **Add a "reboot to BOOTSEL" command** (a menu item, or a footswitch combo at power-up, calling `reset_usb_boot`), so updating doesn't mean pressing the Pico's button inside the box.
- **A USB jack on the enclosure** only if users can load their own words (`PLAN.md`'s future USB loader).

### Carries over unchanged

- `dsp/`: LPC synth, word bank, sequencer, carrier and blend, output limiter, UI and framebuffer.
- Firmware: the I2S and DMA audio loop, the ES8388 driver, the OLED, encoder handling, and the core 0 / core 1 split.
- The ES8388 (LCSC C365736): stereo ADC + DAC. Its input PGA (0 to +24 dB) gives digital input gain for weak pickups.
- The 1.3" SH1106 OLED and the EC11 encoder.

### New for the pedal

- **Power:** 9 V center-negative → series reverse-protection diode.
  - An LDO from 9 V to 5 V feeds the Pico's VSYS.
  - The 3V3A LDO feeds the codec's analog side, as on the module.
  - Use LDOs, not a buck, to keep switching noise out of the audio. At an estimated 80–100 mA, a 5 V LDO burns about 0.4 W, which is fine in SOT-223.
  - Note the current draw in the manual: it's more than a single-chip pedal, so it needs a proper isolated supply output.
- **Input:** 1M to ground, then an op-amp buffer at 4.5 V bias.
  - The buffer's output splits two ways: AC-coupled into the ES8388 LIN1, and to the dry path.
  - Guitar peaks of about ±1 V fit the codec's ±1.41 V full scale at unity. Set the PGA for extra gain, or for hot pickups.
- **Output mixer:** an op-amp summing stage at 4.5 V bias. It takes the dry signal and the wet signal (codec out, AC-coupled and scaled down to about guitar level), with MIX and LEVEL.
- **Bypass:** a DPDT signal relay driven by the Pico, as most modern digital pedals do. The footswitch becomes multi-function (tap or hold), and the pedal comes back up in its last state. *Check a relay's JLC stock before choosing one.*
- **Enclosure:** 1590BB (OLED, encoder, 6 pots, 2 footswitches). Jacks on top: IN, OUT, EXP, DC, as on Loop Echo.

### Block diagram

```
IN ─ 1M ─ buffer ─┬─────────────── dry ────────────────┐
                  │                                    ├─ MIX ─ LEVEL ─ relay ─ OUT
                  └─ ES8388 ADC ─ Pico 2 ─ ES8388 DAC ─┘   (relay bypasses IN→OUT)
                                    │
                    pick detect, GRIT, LPC words
                    pots (4051 mux), EXP, encoder, OLED, 2 footswitches
```

## 6. Phase 0: test the idea in VCV (no hardware)

**Built:** `tools/make_guitar_patch.py` writes `CVSpeak Guitar Test.vcv` to Rack's patches folder, using only Fundamental modules.

- **Pick trigger:** Compare (A > SENS) → Gates (a retriggerable 80 ms gate) → TRIG. A re-pick while the last note still rings above SENS doesn't retrigger; the real detector is section 3a.
- **GRIT:** VCF DRIVE, with the filter wide open.
- **Voice gate:** Gates → Process (20 ms slew) → VCMixer channel 2 CV.
- **Mix:** VCMixer channel 1 is the dry guitar, channel 2 the voice.

The general idea:

1. Guitar → audio interface → VCV Audio module → **CVSpeak CARRIER**.
2. CVSpeak: Phrase mode, Blend fully external.
3. The same guitar signal goes into an envelope follower (e.g. Bogaudio FOLLOW), then a comparator or gate (e.g. Bogaudio CMP), then **TRIG**. This fakes the pick trigger.
4. For GRIT, put any saturator or distortion module in front of CARRIER.

Questions to answer:

- Are the words clear with a clean guitar? With distortion? This decides how much GRIT matters.
- Single notes vs chords?
- Does one word per pick feel playable? Fast passages may need a minimum gap between triggers, or "finish word first" mode.
- Is the 8 kHz voice band too dark at FORMANT 0?

## 7. Phases

| Phase | Work |
|---|---|
| 0 | VCV test patch (section 6) |
| 1 | DSP additions in `dsp/`, tested in VCV: the input envelope (pick trigger, gate, DYNAMICS), GRIT, HOLD / scrub (a frame-position input). Maybe a "CVSpeak Pedal" VCV module with exactly the pedal's controls |
| 2 | Breadboard: Pico 2 + OLED + encoder. Audio in on the Pico's own ADC (9 effective bits: noisy, but OK for a proof at an 8 kHz voice) through a simple bias and buffer circuit; audio out on the MCP4725 |
| 3 | Schematic and PCB: the module's digital and codec blocks + the pedal power, buffer, mixer and relay blocks |
| 4 | Bench: noise floor, pick-trigger feel, latency, current draw |

## 8. Later and maybe

- **Sing mode:** pitch-track the guitar (YIN or similar) and drive the internal buzz at that pitch, for single notes, with octave and harmony options. Expect 20–30 ms of tracking delay on the low strings.
- **Channel vocoder:** the module's stretch goal; the guitar as carrier, a mic as modulator.
- **Stereo:** dry on one side and voice on the other. The ES8388 has two channels.

## 9. Open questions

1. **Where it lives:** suggested in this repo, sharing `dsp/`, as a `firmware-pedal` build target and a `hardware/pedal/` folder. One DSP core, two products.
2. **Vocabulary licence:** the words are made with macOS `say` (voice "Reed"). Check Apple's licence for commercial use; it may limit system voices to personal, non-commercial use. Recording our own voice through `tools/lpc_encode` avoids the question. This applies to the module too.
3. **Display:** keep the OLED, or use phrase banks on a knob with LEDs, to fit a 125B?
4. **Bypass:** relay (multi-function footswitch) or 3PDT (simpler, but the second switch must do all the triggering)?
5. **Name.**
