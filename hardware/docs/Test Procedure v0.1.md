# CVSpeak v0.1: test procedure

Board: `CVSPEAK v0.1` (tag `hw-v0.1`; `archive/hw-v0.1/` has the schematic PDF, board PDFs, the interactive BOM and the parts list). 14 HP, 4-layer main board with all SMD on the back (JLC assembled), plus a separate front panel.
- General method: `../../../_tools/BENCH_TESTING.md`.
- Pins and firmware conventions: [Pin map.md](Pin%20map.md).
- Design notes and levels: [Hardware Decisions.md](Hardware%20Decisions.md).
- Firmware build, flash and the bring-up checklist: [../../firmware/README.md](../../firmware/README.md).

**This is the first board with the ES8388 codec.** Everything else (power, CV inputs, gates, mux, OLED, encoder) copies Palimpsest v0.2, which is built and working. If the codec doesn't come up, the screen, knobs and buttons still work, but there's no sound. Section 7 covers codec debugging.

## Getting it ready for a demo quickly

A demo needs, in order:
1. **Assembly** (section 1);
2. **Power checks without the Pico** (sections 2 and 3, about 10 minutes);
3. **The Pico running `cvspeak.uf2`** (section 4);
4. **The codec working** (section 5): the unknown part.

If section 5 fails, the module can still show its screen and menus, but it won't speak. Leave the codec debugging (section 7) for after the meetup.

**Firmware:** `make firmware` → `build/firmware/cvspeak.uf2`. It's built and up to date as of 2026-12-18. To flash, hold BOOTSEL, plug in USB, and drag the file onto the `RP2350` drive. **Flash the Pico on its own, before it goes into the board** (see 4.1).

## What's on the board

| Block | Parts | Test points |
|---|---|---|
| Power | J11 2 × 5 header → D1 / D2 1N5819WS → ±12 V. U8 AP63205 buck → **+5V** → D3 → **VSYS** (Pico). U9 TPS7A2033 LDO from +5V → **+3.3VA** (codec AVDD / HPVDD, pots, muxes, CV bias, Pico ADC_VREF). **+3V3** is the Pico's own regulator | TP1 +12V, TP2 −12V, TP3 +5V, TP6 VSYS, TP5 +3.3VA, TP4 +3V3, TP7 / TP8 GND (through-holes for the scope ground) |
| CV in ×4 (SEL, SPEED, FORM, BEND) | TL074 inverting: 100k in, 12k feedback, + input at **CV_BIAS** = 3V3A × 10k / 22k = 1.50 V. Out = **1.68 − 0.12 × Vin**; 1k + BAT54S clamp; to mux B | TP9 CV_BIAS, TP13 ADC_MUX_B |
| V/OCT | TL074 inverting: 100k / 33k, **VOCT_BIAS** 1.24 V. Out = **1.65 − 0.33 × Vin** (±5 V → 3.3..0 V), straight to ADC0 | TP10 VOCT_BIAS, TP11 ADC_VOCT |
| CV jacks J3–J7 | TN lug to GND: unpatched reads a true 0 V | — |
| Gates (TRIG, RESET) | MMBT3904 inverter: 100k series, 33k to GND (threshold ~2.4–2.6 V), 1N4148W clamp, 10k pull-up to 3V3. Jack high = GPIO low | TP16 GATE_TRIG, TP17 GATE_RESET |
| EOW out | GP10 → U4B ×3 non-inverting (10k / 20k) → 1k → J9. 0 / ~9.9 V | TP18 EOW_GPIO |
| Carrier in | J8 → U5A ×−0.2 (100k / 20k) → cap → codec LIN1. J8's TN lug = insertion detect: 1M to 3V3A, reads ~0.3 V unpatched, 3.3 V patched (mux B X5) | TP14 CODEC_IN_L, TP19 CARRIER_DET |
| Audio out | Codec LOUT1 → cap → U5B ×−3.4 (20k / 68k) → 1k → J10 OUT. DAC full scale = 9.6 Vpp | TP15 CODEC_OUT_L |
| Codec | U2 ES8388 (I2C 0x10) on I2C0 (GP0 / GP1, 4k7 pull-ups). MCLK 12 MHz from GP21 via 33R; I2S on GP16–19, each through 33R. The codec is the I2S clock master | probe at the Pico socket joints |
| Muxes | U6 (mux A → ADC1): 6 pots, BACK, encoder push. U7 (mux B → ADC2): 4 CVs, SPEAK, carrier detect, 2 spares. Shared selects GP12–14 | TP12 ADC_MUX_A, TP13 ADC_MUX_B, TP24 / TP25 MUX_B6 / B7 |
| Display, controls | DS1 SH1106 1.3" OLED on SPI0 (GP2–5, CS tied low). SW3 encoder (GP6 / GP7). SPEAKING LED on GP11 | — |
| Spares | GP15, GP20, GP22; RUN | TP21–23, TP20 RUN |

**Op-amps** (output pins 1 / 7 / 8 / 14 = units A / B / C / D):

| Chip | A (pin 1) | B (pin 7) | C (pin 8) | D (pin 14) |
|---|---|---|---|---|
| U3 TL074 | SEL CV | SPEED CV | FORM CV | BEND CV |
| U4 TL074 | V/OCT | EOW out | spare (follower to GND) | spare (follower to GND) |
| U5 OPA1678 | Carrier in | Audio out | | |

TL074: pin 4 = +12 V, pin 11 = −12 V. OPA1678: pin 8 = +12 V, pin 4 = −12 V.

## 1. Assembly (hand-fit parts)

The hand-fit list is in `hardware/production/` (or the iBOM in `archive/hw-v0.1/`). Front: 10 jacks, 6 pots, encoder, 2 buttons, the SPEAKING LED and the OLED. Back: the Pico 2 sockets and the power header.

| # | Step | Check | Done |
|---|---|---|---|
| 1.1 | **Inspect the JLC side first:** U2 (ES8388, QFN) for bridges, and pin 1 of U2–U9, D1–D10 and Q1 / Q2 against the iBOM | no bridges, pin 1 marks match | |
| 1.2 | **Pico orientation, before soldering anything.** Lay the Pico 2 on the back-side footprint, component side facing you (away from the main board), **USB toward the top edge**. Looking at the back of the board, pin 1 (GP0, I2C_SDA) is then top-left, as on the Pico's own pinout. Checked against the PCB 2026-12-18 | pins 3 / 38 GND, 36 3V3, 39 VSYS line up with the silk (Palimpsest's Seed footprint was mirrored, which is why this check exists) | |
| 1.3 | **Sockets:** solder the two 1 × 20 female sockets (8.5 mm) on the back, with the Pico plugged in to hold them straight. Then take the Pico out | | |
| 1.4 | **Power header J11** on the back: the **red stripe goes to −12 V**, the pin 1 triangle, marked "-12V" on the silk | | |
| 1.5 | **OLED:** fit the module on its header. It stands about 2.5 mm off the board, over the Pico socket rows. **Trim every through-hole joint under it flush** first: socket pins, J11 | nothing touches the module's back | |
| 1.6 | **Panel parts:** put the jacks, pots, encoder, buttons and LED in, fit the front panel with the nuts finger-tight, then solder. Set the LED so it just reaches its 3.2 mm hole; its **square pad is the cathode** (short lead), the long lead goes in the round pad | every shaft centred in its hole | |
| 1.7 | **OLED window:** look through the panel | the lit area sits inside the window | |

## 2. Before power (Pico NOT fitted)

| #   | Check                                  | Expected                                                    | Measured           |
|-----|----------------------------------------|-------------------------------------------------------------|--------------------|
| 2.1 | Ohms +12V (TP1) → GND (TP7)            | climbs into the kΩ range (caps charging). **Fail: a few Ω** | 1.5M               |
| 2.2 | Ohms −12V (TP2) → GND                  | the same                                                    | 1.2M               |
| 2.3 | Ohms +5V (TP3) → GND                   | not a short                                                 | 123K               |
| 2.4 | Ohms +3.3VA (TP5) and +3V3 (TP4) → GND | not a short. TP4 → TP5 is **not** 0 Ω (separate supplies)   | All show Mega Ohms |
| 2.5 | Ohms TP1 → TP2                         | not a short                                                 | 18M                |

## 3. First power, Pico NOT fitted

**Use a current limit:** a bench supply at ±12 V with a 50 mA limit, or a case through a meter in series with +12 V.

Expected current: 2 × TL074 + OPA1678 ≈ 15 mA on each rail. The buck idles, and the LDO feeds the codec's analog side, the pots and the muxes: a few mA more on +12 V.

| #    | Check                                                  | Expected                                                                                                           | Measured              |
|------|--------------------------------------------------------|--------------------------------------------------------------------------------------------------------------------|-----------------------|
| 3.1  | +12 V current                                          | **~15–25 mA**                                                                                                      |                       |
| 3.2  | −12 V current                                          | **~15 mA**                                                                                                         |                       |
| 3.3  | +12V at TP1 / −12V at TP2                              | ≈ **±11.7 V** (one Schottky drop)                                                                                  | 11.64V / -11.64V      |
| 3.4  | +5V at TP3                                             | **5.0 V** (±2 %)                                                                                                   | 4.99V                 |
| 3.5  | VSYS at TP6                                            | up to 5 V with no load (after D3)                                                                                  | 4.96V                 |
| 3.6  | +3.3VA at TP5                                          | **3.30 V**                                                                                                         |                       |
| 3.7  | +3V3 at TP4                                            | **0 V** (the Pico makes it)                                                                                        | 0.02V                 |
| 3.8  | CV_BIAS TP9 / VOCT_BIAS TP10                           | **1.50 V** / **1.24 V**                                                                                            | ✅                     |
| 3.9  | CV stage outputs, nothing patched: U3 pins 1, 7, 8, 14 | **1.68 V** each (TN grounds the input)                                                                             | ✅                     |
| 3.10 | V/OCT: U4 pin 1 (and TP11)                             | **1.65 V**                                                                                                         | ✅                     |
| 3.11 | EOW: U4 pin 7                                          | ~**0 V**. **A rail here = the EOW input is floating**: its pull-down is missing (the Pico isn't there to drive it) | ✅                     |
| 3.12 | U5 pins 1 and 7                                        | ~**0 V** (both inverting around GND, AC coupled)                                                                   | Pin 1 -0.05V Pin 7 0V |
| 3.13 | CARRIER_DET TP19, nothing in J8                        | ~**0.3 V**                                                                                                         | ✅                     |
| 3.14 | Touch each chip after 1 minute, U2 especially          | none warm. **A hot chip = unplug**                                                                                 |   ✅                   |

**Stop here if anything is off.**

## 4. Pico fitted, CVSpeak firmware

| # | Step | Expected | Measured |
|---|---|---|---|
| 4.1 | Flash `cvspeak.uf2` onto the Pico **on its own, by USB**. Unplug it. Power off, then plug the Pico into the sockets. | | |
| 4.2 | Power on (limit 100 mA). +12 V current | **~40–60 mA** (Pico + OLED through the buck) | |
| 4.3 | −12 V current | unchanged | |
| 4.4 | +3V3 TP4 / +3.3VA TP5 / VSYS TP6 | 3.3 / 3.30 / ~4.7 V | |
| 4.5 | **OLED** | the Word screen. Mirrored or upside down: flip `0xA1` / `0xC8` in `src/oled.cpp`; shifted 2 px: `kColumnOffset` | |
| 4.6 | **Serial:** plug USB in **with the rack power on** (D3 lets both supply VSYS). `screen /dev/tty.usbmodem* 115200` | once a second: `codec ok`, core 1 load, bank info. **`NOT FOUND`** = I2C to the codec failed (section 7) | |
| 4.7 | **Encoder:** one word per click, clockwise = next | skips or doubles: `kStepsPerDetent`; backwards: `kEncoderDirection` (both in `src/controls.cpp`) | |
| 4.8 | **Encoder push** opens the menu; **BACK** toggles Word / Phrase and leaves the menu | | |
| 4.9 | **Pots:** each one moves its setting the right way: PITCH up, SPEED faster, FORMANT up, BEND more glitch, BLEND toward carrier, INTONE more contour. All CW = more | a pot that runs backwards is a layout error: note it | |

## 5. Codec and audio (the first test of the ES8388)

| # | Step | Expected | Measured |
|---|---|---|---|
| 5.1 | **Clocks on the scope** at the Pico socket joints: GP21 (pin 27) MCLK; GP18 (pin 24) BCLK; GP19 (pin 25) LRCK | **12 MHz**; **2.4 MHz** (MCLK / 5); **48 kHz**, 25 BCLKs per half | |
| 5.2 | Codec DC levels: TP14 CODEC_IN_L and TP15 CODEC_OUT_L | about **1.65 V** (VMID) | |
| 5.3 | Press **SPEAK**. OUT into a mixer at a low level, or a scope | the word, and the SPEAKING LED lights while it speaks | |
| 5.4 | OUT level on the scope, loud word, FORMANT and BEND at 0 | up to ~±5 V, centred on 0 V | |
| 5.5 | OUT with nothing speaking | quiet. Note any hum or whine (buck at ~1 MHz, I2S, the OLED refresh at 30 Hz) | |

## 6. Inputs and outputs

### CV inputs

From a bench supply or a known CV. With the module running, listen or watch the screen. If something's wrong, measure the op-amp output: **out = 1.68 − 0.12 × Vin** (V/OCT: 1.65 − 0.33 × Vin).

| # | Input | Vin | Op-amp out | Does | Measured |
|---|---|---|---|---|---|
| 6.1 | SEL (U3 pin 1) | 0 / +1 / −1 V | 1.68 / 1.56 / 1.80 V | +1 V = 12 words on (the header shows `CV+12`) | |
| 6.2 | SPEED CV (U3 pin 7) | 0 / +5 / −5 V | 1.68 / 1.08 / 2.28 V | faster / slower | |
| 6.3 | FORM CV (U3 pin 8) | ±5 V | 1.08 / 2.28 V | formant up / down | |
| 6.4 | BEND CV (U3 pin 14) | 0 → +10 V | 1.68 → 0.48 V | more glitch | |
| 6.5 | V/OCT (U4 pin 1) | 0 / +1 / +2 V | 1.65 / 1.32 / 0.99 V | octaves up; tune against a reference | |
| 6.6 | Any CV at ±12 V (the rails) | | the ADC side stays inside the BAT54S clamp (−0.3..3.6 V) | no damage, no lock-up | |

### Gates and EOW

| # | Check | Expected | Measured |
|---|---|---|---|
| 6.7 | TRIG: 5 V gate or trigger | speaks; TP16 goes low while high | |
| 6.8 | TRIG threshold: raise a DC level slowly | switches at ~**2.4–2.6 V** | |
| 6.9 | RESET in Phrase mode | the next TRIG speaks word 1 | |
| 6.10 | EOW out on the scope | a 0 → ~**9.9 V** pulse, 5–10 ms, at each word's end. No pulse at power-up | |
| 6.11 | EOW → TRIG patch in Phrase mode, one SPEAK press | speaks the whole phrase | |

### Carrier

| # | Check | Expected | Measured |
|---|---|---|---|
| 6.12 | Patch a cable into CARRIER (other end free) | TP19 jumps to ~**3.3 V**; the module knows it's patched | |
| 6.13 | A saw or chord at 10 Vpp into CARRIER, BLEND fully CW | the words speak through it ("talking synth") | |
| 6.14 | TP14 with the 10 Vpp carrier | ~2 Vpp around 1.65 V, not clipped | |

## 7. If the codec doesn't come up

Work down the chain. **Don't spend tomorrow on this:** it's a bench job.

| Symptom | Check |
|---|---|
| Serial `NOT FOUND` | I2C: GP0 / GP1 high at idle (4k7 pull-ups); SDA / SCL activity at boot on the scope; U2 bridges (QFN); DVDD (from +3V3) and AVDD (+3.3VA) at their pins; CE low (address 0x10) |
| `codec ok` but no BCLK / LRCK | MCLK reaches the codec (after the 33R); register 0x08 (`src/es8388.cpp`) sets the master clock divide |
| Clocks OK, no sound | TP15 has audio? Yes → C / U5B / R14 / J10. No → DAC power-up and output routing registers; the I2S DOUT pin (GP16) toggles |
| Carrier not heard | TP14 has signal → the ADC input selection registers. No signal → U5A, the coupling cap |
| Core 1 load stuck or zero | core 1 waits for I2S frames: no LRCK = no audio loop |

## 8. Results

Write the measurements and anything that needed fixing in `hardware/docs/Build Log.md`, with the date. Board v0.2 candidates go in `Hardware Decisions.md`.
