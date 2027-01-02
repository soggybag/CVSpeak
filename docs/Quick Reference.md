# CVSpeak: quick reference

A 14 HP speech module in the spirit of the Speak & Spell: an 8 kHz LPC voice that speaks words and phrases, pitched by 1 V/oct, sequenced by gates and CVs.

## Display, encoder and buttons

| Control | Main screen | Menu |
|---|---|---|
| **Encoder, turn** | Choose the word (WORD mode) or the phrase (PHRASE, SCAN, TURING) | Move between items; while editing, change the value |
| **Encoder, push** | Open the menu | Start or finish editing the item |
| **BACK** | Next mode: WORD → PHRASE → SCAN → TURING | Stop editing; press again to leave the menu |
| **SPEAK** | Same as a trigger into TRIG. Starts an EOW → TRIG loop | |
| **SPEAKING light** | On while a word is spoken | |

## Modes

| Mode | Encoder picks | TRIG | RESET | SEL CV |
|---|---|---|---|---|
| **WORD** | a word from the bank | speaks it | | adds one word per semitone (1/12 V), wrapping |
| **PHRASE** | a phrase | speaks the **next** word of the phrase | back to the first word (the current word finishes) | adds one phrase per semitone |
| **SCAN** | a phrase | speaks the word **at the SEL CV position** | | picks the word inside the phrase, one per semitone |
| **TURING** | a phrase | steps a looping random register and speaks the word it points to | rewinds the loop | adds to CHANGE (+5 V = full range) |

## Menu

| Item | Values | Does |
|---|---|---|
| **BANK** | BUILT-IN (numbers, colors, robot and synth words), SOLFEGE, POETRY, CHANT, SPEECHES, NUMBERS STATION, MEMES, LATIN, SAYINGS | Which vocabulary is loaded |
| **MODE** | WORD / PHRASE / SCAN / TURING | Same as BACK on the main screen |
| **TRIG** | CUT / SKIP | A trigger while a word is playing: CUT stops it and speaks the new one. SKIP ignores the trigger, so every word finishes; a phrase or TURING loop waits too. The SPEAK button follows the same setting |
| **CHIRP** | 0–100 % | The buzz behind the voice: 0 = clean pulse (most natural), 100 = metallic TI-style chirp |
| **CHANGE** | 0–100 % | TURING: 0 = the loop repeats, 50 % = slowly mutating, 100 % = random |
| **LENGTH** | 2–16 | TURING: loop length in triggers |
| **TUNE** | −50 to +50 cents | Fine tuning, added to PITCH and V/OCT |

## Knobs (all clockwise = more)

| Knob | Does |
|---|---|
| **PITCH** | Speaking pitch: the word's median pitch lands on this note (default C3). V/OCT adds to it |
| **SPEED** | 0.25× to 4×, without changing pitch |
| **FORMANT** | Vocal tract size, ±1 octave (±1.5 with CV): huge and deep to tiny, without changing pitch or speed |
| **BEND** | Circuit-bending glitches: bit flips in the speech data and stuttering frames, different every trigger. Nothing below about 10 %; heavy by noon |
| **BLEND** | With CARRIER patched: internal buzz (CCW) to carrier only (CW). Hiss sounds keep their noise, so words stay clear |
| **INTONE** | 0 = flat, singable robot monotone at PITCH; 100 % = the word's natural pitch contour |

## Jacks

| Jack | Level | Does |
|---|---|---|
| **TRIG** | gate, high above ~2.5 V | Speak (see Modes) |
| **RESET** | gate | PHRASE: back to word 1. TURING: rewind. RESET + TRIG together speak word 1 |
| **V/OCT** | ±5 V, 1 V/oct | Adds to PITCH |
| **SEL** | ±10 V, one item per 1/12 V | See Modes |
| **SPEED CV** | ±5 V = the whole knob range | Adds to SPEED |
| **FORM CV** | ±5 V = the whole knob range | Adds to FORMANT |
| **BEND CV** | 0–10 V | Adds to BEND |
| **CARRIER** | audio, up to ~14 Vpp | Speak *through* this sound (talking synth); patching it switches it in. Level is evened out automatically |
| **EOW** out | 0 / ~10 V, 5–10 ms | A trigger at the end of every word |
| **OUT** | ±5 V audio | The voice, soft-clipped |

Unpatched CV jacks read 0 V.

## Patch ideas

- **Talk a whole sentence:** PHRASE mode, EOW → TRIG, press SPEAK once.
- **A singing synth:** a saw or chord into CARRIER, BLEND fully CW, a melody into V/OCT, INTONE 0.
- **SOLFEGE sings its notes:** BANK SOLFEGE, WORD mode, encoder on DO (or C), the same V/OCT into both V/OCT and SEL, INTONE 0.
- **Numbers station:** BANK NUMBERS STATION, TURING on a phrase of digits, CHANGE low, LENGTH 5, a clock into TRIG.
- **Random words from a line:** SCAN mode, a random or S&H CV into SEL, a clock into TRIG.
- **Whole words from a fast clock:** TRIG set to SKIP. Each word finishes, then the next clock pulse speaks.
- **Glitch rhythm:** a fast clock into TRIG, BEND around noon, an LFO into BEND CV.

## Power and updates

- Power: Eurorack ±12 V, 10-pin header, red stripe to −12 V.
- The module remembers the bank, mode, word, phrase and menu settings. Leave them alone for about 5 seconds before switching off.
- **Calibrate the CV inputs** (once per module, warmed up for 10 minutes):
  1. Switch on while holding **BACK**, until CALIBRATE shows.
  2. Unplug all five CV inputs and push the encoder.
  3. Patch a steady, known voltage into **V/OCT**: 3 V to start with, or turn the encoder for 1–4 V. Push.
  4. Patch the same voltage into **SEL**. Push. When it says SAVED, push again to start.
  - BACK skips a voltage step, or quits at the first one. The tuning is only as good as the voltage: 10 mV off at 3 V is 4 cents per octave.
- **Firmware or word banks:** switch the rack off, hold **BOOTSEL** on the Pico (on the back), plug in USB, then drag the `.uf2` onto the `RP2350` drive. A bank library goes in its own place in flash and doesn't replace the firmware.
