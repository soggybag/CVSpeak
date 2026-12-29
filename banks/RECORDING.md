# Recording a word bank

How to record a voice for CVSpeak. It is written for anyone who wants to
contribute one, not only for the maker. No audio-editing skills are needed:
you read a list into one long recording, and a tool cuts it into words.

## What you need

- **A mic.** Any decent USB or dynamic mic (an SM58 is plenty). The module
  plays words at 8 kHz, so the mic matters much less than the room and how you speak.
- **A quiet, dead room.** Reverb and background noise hurt most. A closet full
  of clothes, or blankets around the mic, works better than a nice-sounding room.
  Turn off fans, fridges and heaters.
- **A pop filter**, or speak slightly past the mic rather than straight into it.
- **Any recorder** that saves WAV: Audacity, a DAW, or a phone voice-memo app
  set to WAV. Mono, 44.1 or 48 kHz, 16 or 24-bit.

## How to speak

The encoder rebuilds each word from a filter estimated 40 times a second. It
likes clean, steady, dry speech.

- **Close and level.** 10–15 cm from the mic. Peaks around −6 dB: loud, never clipping.
- **Each word on its own**, about one second of silence between words.
- **Even.** The same pitch, loudness and pace for every word. The module
  re-pitches and re-times everything, so consistency beats expression.
- **Clear endings.** Finish every consonant: the t in "start", the k in "clock".
  Over-articulate a little.
- **No vocal fry or breathiness**, especially at the ends of words. A creak at
  the end turns into a chirp.
- **Natural, not sung**, unless the bank says otherwise. Read the performance notes at the
  top of its `words.txt` first: SOLFEGE, CHANT and VOCALISE are sung. Sing below B4 (500 Hz):
  the encoder can't follow a higher pitch.
- **Flubbed a word?** Say it again straight away, then carry on. You drop the
  bad take when splitting.

Start with a test: record the first 12–20 words of a bank, build it, and play
it in VCV Rack before recording the rest. Mic position and delivery are much
easier to change early.

## Step by step

From the CVSpeak folder (`make` needs the command-line tools: on macOS,
`xcode-select --install`).

1. **Print the script**: the words to read, in order.

   ```
   make script BANK=banks/core
   ```

   Words in brackets are pronunciation hints, e.g. `KYRIE (keer ee ay)`.
   Language banks (CHANT, the German and Spanish digits) are best read by
   someone who speaks the language.

2. **Record it** in one take (or several; see step 5), and save it as a WAV,
   e.g. `core-take1.wav`.

3. **Split it** into one file per word:

   ```
   make split BANK=banks/core TAKE=core-take1.wav
   ```

   If the number of words in the take matches the script, it writes
   `zero.wav`, `one.wav`, … into the bank folder and prints where each word was found.
   If it doesn't match, nothing is written. You get a table of what was found,
   and every piece is saved in `banks/core/split-check/` to listen to. Then:
   - a flubbed or doubled word: `DROP=8` (its number in the table; `DROP=8,23` for more);
   - one word cut in two (a long pause inside it): `GAP=0.5`;
   - two words run together: `GAP=0.2`, or re-record with longer pauses.

4. **Build and listen:**

   ```
   make banks
   make listen
   ```

   `build/listen/<bank>/words/` has every word as the module speaks it. Load
   `build/cvspeak-banks.cvbank` in VCV Rack to play it.

5. **Fix the bad ones.** Delete their WAVs, then record only those:

   ```
   make script BANK=banks/core MISSING=1
   make split BANK=banks/core TAKE=core-fixes.wav MISSING=1
   ```

   `FROM=word` starts the split at a given word, for a bank read over several sessions.
   `FORCE=1` lets a split replace recordings that are already there.

## Contributing a voice

Contributions of voices and of whole banks are welcome. The terms below are
drafts until the project settles them (see PLAN.md, "Community voices").

- **Send** the bank folder: your WAVs plus `words.txt` and `phrases.txt`.
  A GitHub pull request is easiest, or a zip by email.
- **Rights.** By contributing you agree:
  - that the recordings may be used in CVSpeak, including modules that are sold;
  - that they may be published under the licence the project chooses for voices;
  - that the recordings are your own voice, or you have the speaker's written OK.
- **Credit.** Contributors are credited by name (or a handle) in the manual and the bank's README.
- **Content.** Public-domain or original text only, no copyrighted lyrics or film lines.
  Keep it suitable for a general audience.
