# Word banks

A word bank is the set of words and phrases CVSpeak speaks. The module ships
with a built-in bank. You can replace it with your own without rebuilding
the firmware.

## Make a bank from recordings

1. Make a folder, e.g. `banks/mine/`.
2. Record one WAV per word and name it after the word: `hello.wav`, `robot.wav`, ...
   - Any sample rate, PCM or float, mono or stereo.
   - One word per file, with a little silence around it. The silence is trimmed.
   - Record loud but not clipped, close to the mic, in a quiet room.
3. Optional: `words.txt` sets the word order (the SEL CV plays them one per
   semitone, in this order). `phrases.txt` lists phrases for Phrase, Scan and
   Turing modes, one per line. See `example/` for the syntax.
4. Build it:

   ```
   make mybank BANK=banks/mine
   ```

   This writes `build/mine.cvbank` (for VCV) and `build/mine.uf2` (for the
   module). It lists every word with its length and size, and flags clipped,
   very quiet, silent and over-long recordings.

   No recording for some words yet? Add `SAY="Reed (English (US))"` to speak the
   missing ones with macOS `say` (`say -v ?` lists the voices). This is for
   trying things out: Apple's voices may not be used in a product you sell.

   `example/` has no recordings, so it only builds with `SAY=...`.

## Load it

- **VCV Rack:** right-click the module → Load word bank… and pick the `.cvbank`.
  The patch remembers the file. "Use built-in words" goes back to the built-in bank.
- **Module:** hold BOOTSEL, plug in USB, and drag the `.uf2` onto the RP2350
  drive. Only the bank part of the flash is written. Firmware updates leave the
  bank alone, and a bank update leaves the firmware alone.

## Notes

- Words are stored at about 100–150 bytes each, so the module's 3 MB bank
  region holds about 20,000 words.
- Names: letters, digits and apostrophes, up to 31 characters. Shown upper case.
- `build/desktop/bank_tool info FILE.cvbank` lists what's in a bank.
- Format details: `dsp/include/cvspeak/bank.h`.
