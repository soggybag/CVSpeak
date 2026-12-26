# CVSpeak firmware

Raspberry Pi Pico 2 (RP2350) firmware. It uses the same `dsp/` core as the VCV plugin (speech, sequencer, menus and screens), so the module behaves like the plugin.

- **Core 0:** sets up the codec; scans controls at 1 kHz (two 74HC4051 muxes, V/OCT, encoder); runs the UI; draws the OLED at 30 Hz.
- **Core 1:** audio. The ES8388 is the I2S clock master, at 48 kHz from a 12 MHz MCLK. The loop is paced by its frames.

**Status (2026-11-07):** builds, **not yet run on hardware.** The ES8388 register setup, the I2S PIO program and the SH1106 setup come from the datasheets and still need a scope check (bring-up below).

## Build

One-time setup: Homebrew `cmake` and `picotool`, and an Arm GCC (Arm GNU Toolchain 10.3 or newer). Then download the Pico SDK into `sdk/`, which is gitignored like the Rack SDK:

```sh
git clone --depth 1 --branch 2.3.1 https://github.com/raspberrypi/pico-sdk.git sdk/pico-sdk
git -C sdk/pico-sdk submodule update --init --depth 1 lib/tinyusb
```

Then, from the repository root:

```sh
make firmware             # build/firmware/cvspeak.uf2 (the dev board)
make firmware-breadboard  # build/firmware-breadboard/cvspeak.uf2 (a bare Pico 2 + MCP4725, see below)
```

The breadboard build sends audio to an **MCP4725** I2C DAC by default (no ES8388 needed). `MCP4725_SLOW=1` runs its I2C at the rated 400 kHz (12 kHz audio) if 1 MHz doesn't work; `MCP4725=0` builds for an ES8388 instead.

Add `SSD1306=1` to either for a 0.96" SSD1306 module (7-pin SPI, same wiring) instead of the 1.3" SH1106: `make firmware-breadboard SSD1306=1`.

**Flash:** hold BOOTSEL, plug the Pico 2 into USB, and drag the `.uf2` onto the `RP2350` drive. Debug text comes over USB serial at any baud rate, for example `screen /dev/tty.usbmodem* 115200`. Once a second it prints whether the codec (or the MCP4725) answered and core 1's load. The MCP4725 build adds the sample rate, **late** samples (started after their due time: timing jitter only, nothing lost), **drops** (lost because the I2C queue was full) and NACKed writes. Drops and NACKs should read 0; a few late samples are harmless.

**Both builds run from SRAM** (`copy_to_ram`), so flash-cache misses can't stall the audio loop. On the breadboard (2026-11-26, while speaking) this cut core 1's load from 25–29 % to 10–14 % and late samples from 40–90 a second to 0–6. The program is about 53 KB of the RP2350's 520 KB SRAM; the word bank is copied too, so a much bigger vocabulary may need to stay in flash later. `RAM=0` builds the flash version.

## Breadboard wiring (`make firmware-breadboard`)

The breadboard build has no analog stages: the knobs sit at their defaults (Pitch C3, Speed 1×, Formant 0, Bend 0, Blend and Intonation full), and Carrier In is off. Audio goes out on an MCP4725 at 24 kHz, paced by the Pico's timer. The pins match the dev board's pin map ([hardware/docs/Pin map.md](../hardware/docs/Pin%20map.md)), so the same wiring carries over.

**Schematic:** [hardware/breadboard/CVSpeak_Breadboard.pdf](../hardware/breadboard/CVSpeak_Breadboard.pdf) (KiCad: `hardware/breadboard/`, made by `hardware/scripts/build_breadboard.py`).

| Pico 2 | Goes to |
|---|---|
| GP0 / GP1 | MCP4725 SDA / SCL. Add **2k2 pull-ups to 3V3** on both: the 1 MHz bus needs them (breakout pull-ups are often 10k, too weak). The firmware finds the address (0x60–0x67), so boards without an A0 pin work as they come. On the 6-pin board (GND VCC SDA SCL GND OUT), use the GND next to OUT for the filter and jack grounds. |
| GP2 / GP3 | OLED SCK (D0) / MOSI (D1) |
| GP4 / GP5 | OLED DC / RES. Tie OLED CS to GND. |
| GP6 / GP7 | Encoder A / B; encoder common to GND |
| GP22 | Encoder push to GND |
| GP15 | BACK button to GND |
| GP20 | SPEAK button to GND |
| GP8 | TRIG: a button to GND acts as a gate (the board's transistor stage inverts, and so does a button to ground) |
| GP9 | RESET, the same way |
| GP10 | EOW out: 3.3 V, 8 ms (scope or LED) |
| GP11 | SPEAKING LED, through about 1k to GND |
| 3V3 (pin 36), GND | MCP4725 VDD and OLED power. The DAC swings 0–3.3 V; mid-scale 1.65 V is silence. |

GP16–19 and GP21 (I2S and MCLK) stay free: they're the ES8388's on the dev board.

**MCP4725 output to an amp:**

```
MCP4725 OUT ── 1k ──┬── 1k ──┬── 10u (+ toward DAC) ──┬── to amp / mixer input
                    10n      10n                      100k
                    │        │                        │
                   GND      GND                      GND
```

Two RC poles at about 16 kHz smooth the DAC's steps (it has no reconstruction filter); the 10u blocks the 1.65 V offset and the 100k gives it a DC path. The level is about 1 Vrms at full scale: line level, so an amp, mixer, audio interface or powered speaker. It can't drive headphones directly. At 12 kHz (`MCP4725_SLOW=1`) use 2k2 for both resistors (about 7 kHz).

**What the breadboard tells us and what it doesn't:** the voice, the screens, the encoder, the buttons and the core 1 load are real. The load reads slightly low: the 22.6 kHz synth (the costly part) runs the same, but the per-sample output work runs at 24 kHz instead of 48 kHz. Leave some margin under the 70 % budget; the dev board gives the real number. The ES8388 setup, I2S and Carrier In wait for the dev board.

## Bring-up checklist

1. **USB serial** prints `codec ok` (`MCP4725 ok` on the breadboard). If it prints `NOT FOUND`, check the I2C wiring, the address (CE on the ES8388; the MCP4725's is found automatically and printed) and the pull-ups. On the MCP4725, NACKs or drops above 0 mean the bus is too fast: add the 2k2 pull-ups, or build with `MCP4725_SLOW=1`.
2. **Clocks on the scope** (dev board only):
   - GP21 at 12 MHz;
   - BCLK at 2.4 MHz (MCLK/5);
   - LRCK at 48 kHz, with 25 BCLKs per half.

   If BCLK isn't MCLK/5, register 0x08 is wrong: see `src/es8388.cpp`.
3. **OLED** shows the Word screen. If it's mirrored or upside down, flip `0xA1` / `0xC8` in `src/oled.cpp`. If it's shifted by two pixels, change `kColumnOffset`.
4. **Encoder** scrolls one word per click. If it skips or doubles, change `kStepsPerDetent`. If it runs backwards, change `kEncoderDirection` (both in `src/controls.cpp`).
5. **SPEAK** says the word at the codec output (the MCP4725 filter on the breadboard). TRIG on GP8 does the same.
6. **Load:** the printed core 1 load at the defaults. For the worst case (Formant +1.5 octaves), build with `make firmware-breadboard LOADTEST=1` and read the load while it speaks; or wait for the dev board and turn the knob plus CV. The budget is under about 70 %.
7. **Word banks:** on a fresh Pico, the serial line ends with `bank 1/1 BUILT-IN (90 words, 14 phrases); flash: 0 banks (not a bank)`. Then:
   - Run `make banks SAY="Reed (English (US))"`.
   - Hold BOOTSEL, plug in, and drag `build/cvspeak-banks.uf2` onto the RP2350 drive.
   - After the reboot it should say `flash: 5 banks`, and the BANK menu should list SOLFEGE … NUMBERS STATION, then BUILT-IN.
   - Drag the firmware UF2 on again: the banks must survive.

   **Unverified:** the bank UF2 uses the ABSOLUTE family (0xe48bff57) so the boot ROM writes it at 0x10100000 without treating it as a program. If the drive ignores it, try the DATA family (0xe48bff58) in `tools/bank_tool.cpp`, or write it with `picotool load -o 0x10100000 build/cvspeak-banks.cvbank`.
8. **Carrier In:** the dev board's detect circuit enables it. On the breadboard, set `carrierPatched = true` in `controls::Readings` to try it.

## Files

| File | What |
|---|---|
| `src/main.cpp` | Core 0: setup, word bank from flash, control loop, UI, display |
| `src/audio.cpp` | Core 1: I2S, Voice, gates, EOW, LED, load meter |
| `src/i2s.pio` | Full-duplex I2S slave (16-bit). It never stalls: re-syncs on LRCK |
| `src/mcp4725.cpp` | Breadboard audio: one I2C fast write per sample, queued in the TX FIFO without waiting |
| `src/es8388.cpp` | Codec register setup (USB mode, master, 48 kHz, LIN1 in, LOUT1/ROUT1 out) |
| `src/oled.cpp` | OLED setup and page writes: SH1106, or SSD1306 with `SSD1306=1` |
| `src/storage.cpp` | Saves the settings to flash and loads them at power-up |
| `src/controls.cpp` | Muxes, ADC, encoder (IRQ), input scaling |
| `src/shared.h` | Data passed between the cores |
| `src/pins.h` | Pin assignment, mirroring `hardware/docs/Pin map.md` |

## Saved settings

The bank, mode, word, phrase, CHIRP, CHANGE, LENGTH and TUNE are saved about 3 seconds after the last change, and loaded at power-up. Knobs aren't saved: they're read from their positions.

- They're in the 16 KB of flash just below the banks (0x100FC000). New firmware or new banks leave them alone.
- The bank, word and phrase are found again by name, so they survive loading a different set of banks. If the bank has gone, the module starts on the first word of the first bank.
- Core 1 reads words from flash, so it's paused during a write (about 0.4 ms). The save waits for silence, but only up to 30 seconds, so an EOW → TRIG loop still gets saved, with a possible faint tick. Used-up sectors are erased at power-up, before the audio starts.
- The serial line ends with `settings none yet`, `loaded`, `saved` or `SAVE FAILED`.
- Format and tests: `dsp/include/cvspeak/settings_store.h`, `make test`.

## Calibration

Hold **BACK** while the module powers up (steps in `docs/Quick Reference.md`). It measures the zero of all five CV inputs with nothing patched, then the scale of V/OCT and SEL from a known voltage. SPEED, FORM and BEND keep the design scale. Until it's done, the design values are used.

- It runs before the audio starts, and saves to its own 4 KB of flash below the settings (0x100FB000), so new firmware and new banks leave it alone.
- It refuses a zero more than 0.06 V off at the ADC, or a scale more than 5 % off: a cable left in, or the wrong voltage.
- The serial line ends with `calibrated` or `not calibrated`.
- Code: `dsp/include/cvspeak/calibration.h` (steps, screens, record), `controls::measureCv()`. `make screens` prints the screens.

## Still to do

- Read the Carrier detect once its circuit is decided.
- I2S by DMA if the per-sample FIFO loop costs too much CPU.
