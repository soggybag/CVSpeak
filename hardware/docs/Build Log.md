# CVSpeak: build log

## Unit 1, board v0.1

### 2026-12-18: assembly and first power (no Pico)

- PCBs and panel arrived 2026-12-18. Hand-fit parts soldered with the panel fitted.
- Pico 2 footprint checked against the official pinout before fitting the sockets: all 40 pins correct, not mirrored.

**Section 2, resistance (power off):**

| Check | Measured | Note |
|---|---|---|
| +12V → GND | 1.5 MΩ | |
| −12V → GND | 1.2 MΩ | |
| +5V → GND | 123 kΩ | |
| +3.3VA and +3V3 → GND | MΩ | Expected ~1.5 kΩ on +3.3VA (six 10k pots across it); the MΩ reading was probably TP4. Rechecked powered: RV1 pin 3 = 3.3 V, wiper sweeps 0–3.3 V. OK |
| +12V → −12V | 18 MΩ | |

**Section 3, first power without the Pico:** all as expected.

| Check | Expected | Measured |
|---|---|---|
| +12V / −12V | ±11.7 V | ±11.64 V |
| +5V / VSYS | 5.0 / ≤5 V | 4.99 / 4.96 V |
| +3.3VA / +3V3 | 3.30 / 0 V | not recorded / 0.02 V |
| CV_BIAS / VOCT_BIAS | 1.50 / 1.24 V | ✅ |
| CV stage outputs / V/OCT / EOW | 1.68 / 1.65 / 0 V | ✅ |
| U5 pins 1 / 7 | ~0 V | −0.05 / 0 V |
| CARRIER_DET (unpatched) | ~0.3 V | ✅ |
| Chips after 1 minute | cool | ✅ |
| Supply currents | ~15–25 / ~15 mA | not recorded |

Next: section 4, the Pico with `cvspeak.uf2`.

### 2026-12-18: Pico fitted, CVSpeak firmware: first speech

- OLED shows the Word screen. Serial: `codec ok` (ES8388 answers on I2C at 0x10), built-in bank 51 words / 13 phrases.
- **Core 1 load 0.0 %, no sound:** no I2S frames reached the PIO. Scope: MCLK present on GP21 (12 MHz, a blur at 0.2 µs/div), LRCK present, BCLK seemed flat at Pico pin 24 (probably a missed probe: a clock was seen at U2 pin 5, and pin 5 → R2 → pin 24 has continuity; no short to GND, 18 MΩ).
- **Cause: firmware.** The I2S input pins (GP17 DIN, GP18 BCLK, GP19 LRCK) were never given a pad function, so on the RP2350 they stayed isolated (default pull-down) and the PIO never saw the clocks. Fix in `firmware/src/i2s.pio`: `pio_gpio_init` + `gpio_disable_pulls` on all three inputs. The breadboard build never used I2S, so it couldn't show this.
- Flashed with `picotool load -x` (BOOTSEL + USB, rack off). **It speaks.** First sound from the ES8388.
- Serial after the fix: core 1 load **25.1 %**, as predicted on 2026-11-30 (about 25 %, budget 70 %).
- **Bank library loaded** (2026-12-18): `build/cvspeak-banks.uf2` (draft `say` voices) via `picotool load` in BOOTSEL. The BANK menu lists the six banks: the bank UF2 format works on hardware.

### 2026-12-26: saved settings

- Firmware with settings saved to flash (`firmware/src/storage.cpp`) loaded. The settings come back after a power cycle.

### 2026-12-26: CV inputs

Op-amp outputs, all within 10 mV (one meter digit) of the design:

| Input | Volts in | Expected | Measured |
|---|---|---|---|
| V/OCT (U4 pin 1) | 0 / +1 / +2 V | 1.65 / 1.32 / 0.99 V | 1.64 / 1.31 / 0.98 V |
| SEL (U3 pin 1) | 0 / +1 / −1 V | 1.68 / 1.56 / 1.80 V | 1.68 / 1.56 / 1.80 V |
| SPEED, FORM, BEND (U3 pins 7, 8, 14) | 0 / +5 V | 1.68 / 1.08 V | 1.68 / 1.08 V |

10 mV is 36 cents at V/OCT, so the module calibrates itself with its own ADC: hold BACK at power-up.

Calibration run on the module: it works, and the V/OCT octaves sound in tune by ear. Then measured with a Mordax DATA tuner, all knobs fully down, volts from a calibrated Ornament & Crime:

| V/OCT in | Target | Measured |
|---|---|---|
| 0 V | C2, 65.4 Hz | C2 (locks only sometimes) |
| 1 V | C3, 130.8 Hz | 130.3 Hz (−7 cents) |
| 2 V | C4, 261.6 Hz | 260.7 Hz (−6 cents) |
| 3 V | C5, 523.3 Hz | C5, slightly flat |

The octaves track to about 1 cent; what's left is a constant offset of about −6 cents (5 mV). Accepted. Notes from about C6 up are weak, at least with FORMANT fully down.

TUNE menu setting added for that offset (±50 cents, 1 cent steps). Confirmed working on the module.

### 2026-12-26: CARRIER

- Works with Plaits as the carrier, and sounds good (by ear). Bytebeat into CARRIER seemed to work too, in an earlier test.
- So the ES8388's input and the patched-cable detection work.
- Not measured: the level at TP14 (6.14) and the detect voltage at TP19 (6.12).

### 2026-12-26: TRIG, RESET and output level

- TRIG and RESET work (6.7, 6.9). The TRIG threshold (6.8) wasn't measured.
- OUT on a Mordax DATA: about −4 V at the lowest, up to about +3 V at the highest, mostly below 0 V.
- That's the expected shape. The voice itself is lopsided: over the 51 built-in words the DSP peaks at +4.5 V (median; 4.9 V at most) and −2.0 V (−3.5 V at most), with an average of 0 V. The output op-amp inverts it (×−3.4), so the tall peaks point down.
- OUT at rest: 0 V. No buzz or whine with nothing speaking (5.5).

**Unit 1 bench test done.** Everything works, and no board changes are needed for v0.2 so far. Not measured: the TRIG threshold (6.8), CVs at ±12 V (6.6), the EOW pulse (6.10, but EOW → TRIG works), and TP14 / TP19 with a carrier (6.12, 6.14).

### 2027-01-01: TRIG menu setting

- Firmware with TRIG CUT / SKIP loaded. SKIP works on the module: a trigger during a word is ignored.
