# Word banks

A word bank is a set of words and phrases. The module holds a **library** of up
to 16 banks, plus the built-in one, and the **BANK** item at the top of the
menu switches between them. You can replace the library without rebuilding
the firmware.

## The default library (draft)

Each bank is a folder here, with `words.txt` and `phrases.txt`. They have no
recordings yet; see "Voices" below.

| Bank | What | SEL CV layout (one word per semitone, from the encoder's position) |
|---|---|---|
| `core/` CORE | Numbers, colors, robot words, synth words, directions | 0 V numbers 0–11, 1 V colors, 2 V robot, 3 V synth, 4 V numbers 12–point, 5 V yes/no/stop/go… |
| `solfege/` SOLFEGE | Chromatic solfège and note names | 0 V do di re ri mi fa fi sol si la li ti, 1 V C C# D … B, 2 V flat syllables and names |
| `chant/` CHANT | Latin Mass and Office texts | Kyrie, Gloria, Sanctus, Agnus Dei, Requiem, Dies irae, Ave Maria, Salve Regina |
| `numbers-station/` NUMBERS STATION | Digits, NATO alphabet, station call words | 0 V digits 0–9 + ATTENTION, REPEAT; 1 V ALFA–ZULU |
| `speeches/` SPEECHES | Public-domain oratory and Apollo radio | Gettysburg, FDR, JFK, Eisenhower, Apollo 8/11/13 |

Playing ideas:
- **SOLFEGE:** patch one V/OCT into both V/OCT and SEL, set Intonation to 0, and
  turn the encoder to DO (or C). The module sings the name of the note it plays.
- **CHANT:** Intonation 0, a slow melody into V/OCT, PHRASE mode clocked by EOW.
- **NUMBERS STATION:** TURING mode on a phrase of digits, CHANGE low, LENGTH 5.
- **CORE:** a sequencer into SEL counts, names colors, or reads out synth words.

Rights: the chant texts, the speeches and the radio lines are public domain:
- US federal works (speeches by presidents in office, NASA transmissions);
- texts published before 1929;
- the liturgy.

Copyrighted speeches are left out on purpose: MLK's "I Have a Dream" is
enforced by his estate, and Churchill's status is unclear.

## Build the library

From the CVSpeak folder:

```
make banks SAY="Reed (English (US))"
```

- This builds each bank into `build/banks/<name>.cvbank`.
- It packs them into `build/cvspeak-banks.cvbank` (for VCV) and `build/cvspeak-banks.uf2` (for the module).
- `BANKS="core chant"` picks which banks go in, and in what order (the BANK menu order).
- `SAY=...` fills every word that has no recording with macOS `say`. It's for drafts only: Apple's voices may not be used in a product you sell.

## Make your own bank

1. Make a folder, e.g. `banks/mine/`.
2. Record one WAV per word, named after the word: `hello.wav`, `robot.wav`, ...
   - Any sample rate, PCM or float, mono or stereo.
   - One word per file, with a little silence around it. The silence is trimmed.
   - Record loud but not clipped, close to the mic, in a quiet room.
3. Optional files (see `example/` and the banks above for the syntax):
   - `words.txt` sets the word order: SEL CV plays the words one per semitone, in this order.
   - `words.txt` can also name a different file (`zero = take 3.wav`), or give a pronunciation for `SAY` (`kyrie = keer ee ay`).
   - `phrases.txt` lists the phrases for the PHRASE, SCAN and TURING modes, one per line.
4. Build it on its own:

   ```
   make mybank BANK=banks/mine
   ```

   This writes `build/mine.cvbank` and `build/mine.uf2`. The menu shows the folder name, upper case. Pass `--name` to `bank_tool make` to set a different one. The build lists every word, and flags clipped, very quiet, silent and over-long recordings.

   To have it in the library too, add it to `BANKS` and run `make banks`.

## Load it

- **VCV Rack:** right-click the module, choose "Load word banks…", and pick a `.cvbank` (a single bank or a library). The patch remembers the file and the bank. "Use built-in words only" goes back to the built-in bank.
- **Module:** hold BOOTSEL, plug in USB, and drag the `.uf2` onto the RP2350 drive.
  - Only the bank part of the flash is written.
  - Firmware updates leave the banks alone, and a bank update leaves the firmware alone.
  - The built-in bank is always last in the BANK menu.

## Limits

| What | Limit |
|---|---|
| Banks in a library | 16, plus the built-in bank |
| Library size on the module | 3 MB, about 20,000 words in all (words take ~100–150 bytes) |
| Library size in VCV | no practical limit |
| Words per bank | 65,535 |
| Phrases per bank | 65,535 |
| Words per phrase | 65,535. The display scrolls through any length, but split long texts into sentences: one phrase per sentence is easier to play |
| Word names | 31 characters: letters, digits, `'` and `#` |
| Bank names | 15 characters (the folder name, upper case) |
| Reach of SEL CV | about 120 words (10 V at one word per semitone) from wherever the encoder sits; the encoder reaches every word |

In practice the SEL CV reach is the limit that matters. Put the words you want
to play from CV within 10 octaves of each other. Lay a bank out in 12-word
octaves, as CORE does, so each volt lands on a family of words.

## Voices

The words still need a voice that may be used in a product you sell. The options:
- your own recordings, or a friend's;
- a TTS voice whose licence allows it (Piper: check each model card; eSpeak NG is GPL, like this project).

For CHANT, a real voice will beat any TTS. Try both sung and spoken takes:
with Intonation at 0, the pitch comes from V/OCT anyway.

## Tools

- `build/desktop/bank_tool info FILE.cvbank` lists what's in a bank or library.
- `bank_tool pack OUT.cvbank A.cvbank B.cvbank …` builds a library by hand.
- Format details: `dsp/include/cvspeak/bank.h`.
