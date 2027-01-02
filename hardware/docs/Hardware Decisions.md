# CVSpeak hardware: decisions

Decisions made with Mitchell for the first board (dev board v0). The VCV plugin is the behavioural reference: where this file says "as in VCV", the plugin's numbers in `PLAN.md` section 6 apply. The pin map is in [Pin map.md](Pin%20map.md).

## 2026-11-07

| Topic | Decision |
|---|---|
| Boards | **One PCB + front panel**, as in Palimpsest. Panel parts (jacks, pots, encoder, buttons, OLED, LED) go on the front. The Pico 2 (on female headers), the power header and all SMD parts go on the back, and JLC assembles the back side. 14 HP: the board is about 66 × 100 mm, clear of the rails (top and bottom 10 mm). |
| MCU | **Raspberry Pi Pico 2 module** (RP2350A) on female headers for v0. This keeps USB and BOOTSEL reachable and avoids the riskiest SMD work. ~~Chip-down RP2350 is for v1, to cut cost.~~ Kept for V2 too (2026-12-29, see the end). |
| Codec | **ES8388** (Everest, QFN-28 4×4, LCSC C365736, Extended part, about $1.10, around 15k in stock on 2026-11-07; 2026-11-25: 33,977 at LCSC ($1.12 each), 34,846 in the JLC assembly library, Extended, MSL 3). One chip covers Carrier In and the audio out. PCM3060 was the alternative: better known in Eurorack (Daisy Seed 1.2), but $3–5 with only a few hundred in stock. |
| Codec clock | **USB mode: MCLK = 12 MHz, Fs = MCLK/250 = 48 kHz.** The Pico 2's 12 MHz crystal is brought out on GPIO21 (GPOUT0), so the clock is exact and needs no extra parts. The ES8388 is the **I2S master** (it makes BCLK and LRCK from MCLK); the RP2350 receives and sends data with PIO. |
| Levels | Doepfer A-100 levels, as on Palimpsest: CV inputs ±10 V at 100k, gates trigger at about 2.4 V (changed from 1.2 V on 2026-11-30), outputs through 1k. V/OCT is the exception (see below). |
| Pots | 6 × Alpha RD901F 9 mm, linear: PITCH, SPEED, FORMANT, BEND, BLEND, INTONE. |
| Display | 1.3" 128×64 OLED, **SH1106, SPI 7-pin module**. A new footprint: measure a real module (outline, header position, active area) before placing. |
| Encoder | EC11 type, with push. |
| Buttons | BACK and SPEAK: the same round 12 mm tact switch as Palimpsest (DAIER TSL-A064). |
| Light | SPEAKING: a 3 mm LED on a GPIO. |

## Audio path (ES8388 numbers from its datasheet, Rev 5.0)

- **Full scale is 1 Vrms = 2.83 Vpp at AVDD = 3.3 V**, for both the ADC input and the DAC output. The ADC input impedance is 20 kΩ.
- **Carrier In:** ×−0.2 (100k in, 20k feedback), as on Palimpsest. 10 Vpp becomes 2 Vpp at the codec, about −3 dBFS, with headroom up to about 14 Vpp. AC coupled into LIN1. The DSP normalises the carrier's level, so the exact gain doesn't matter much; **noise does** (see the input notes in `PLAN.md` section 6).
- **Audio out:** the DSP's ±1.0 is the DAC's full scale, 2.83 Vpp. ×−3.5 makes ±5 V (10 Vpp) at the jack. Then 1k in series. AC coupled from the codec, whose outputs sit at VMID; the DSP already removes DC.
- **Op-amp:** OPA1678 (LCSC C192421), as on Palimpsest.
- Performance: ADC SNR 95 dB, DAC SNR 96 dB, both A-weighted. That's plenty for an 8 kHz LPC voice.

## Analog supply and the ADC

- The Pico 2's own 3.3 V comes from a switching regulator and is noisy. **A separate low-noise 3.3 V LDO (3V3A), fed from the 5 V buck output,** supplies the ES8388's AVDD and HPVDD, the pots, the mux, the CV bias and the Pico's **ADC_VREF** pin.
- Everything analog is then ratiometric to 3V3A. Calibration takes care of the LDO's initial tolerance.
- The ES8388's DVDD and PVDD come from the Pico's 3V3, the same as the logic levels.

## V/OCT accuracy

- The RP2350's ADC has about 9 effective bits.
- **V/OCT gets its own ADC pin** (no mux) and a **±5 V range**: 0.33 V per volt, 27.5 mV per semitone, about 34 codes per semitone at 12 bits.
- Averaging at control rate (64 samples) brings the noise to about one code.
- 0.1 % resistors, as on Palimpsest's SPEED input. Two-point calibration is stored in flash.
- If that isn't good enough on the bench, v1 adds an external ADC for V/OCT only.

## Inputs, gates and outputs

| Block | Circuit |
|---|---|
| CV inputs | TL074 inverting stage with a bias offset; BAT54S clamp to 0..3V3A. ±10 V → 3.3..0 V. This is Palimpsest's v0.2 stage. Jack TN to GND, so an unpatched input reads 0 V (added 2026-12-09, before v0.1 was ordered). |
| V/OCT | The same stage with ±5 V → 3.3..0 V and 0.1 % resistors. Direct to ADC0. |
| Gates (TRIG, RESET) | MMBT3904 inverter: 100k series, 33k to ground (about 2.4 V threshold, as Palimpsest; was 100k / 1.2 V until 2026-11-30), 1N4148W base clamp, 10k pull-up to 3V3. Passes 1 kHz trains. Firmware applies RESET before TRIG in the same tick. |
| EOW out | GPIO → ×2.8 non-inverting stage → 0 / 9.2 V, then 1k. Firmware makes a **5–10 ms** pulse (VCV uses 1 ms). |
| Carrier insertion detect | The Carrier jack's switch lug (TN) has a 1M pull-up to 3V3A and 100n to ground, and goes to mux B X5. Unpatched, TN touches the tip, which sits at 0 V through the 100k input resistor, so it reads about 0.3 V. Patched, the plug lifts TN and it reads 3.3 V. Firmware threshold: 2.5 V. |
| Pots and slow CVs | **Two 74HC4051** on 3V3A share one set of select lines (GP12–14). Mux A has the 6 pots plus BACK and encoder push. Mux B has 4 CVs plus SPEAK, Carrier detect and 2 spares. Buttons on mux channels read 0 or 3V3A through a pull-up; a 1 kHz scan is plenty for them. |
| Power | 2×5 Eurorack header; 1N5819WS in series with each rail; 10u + 100n per rail. AP63205 buck, 12 V → 5 V. The 5 V goes to the Pico 2's VSYS through a Schottky diode, as the Pico datasheet recommends (USB can be plugged in at the same time). The 3V3A LDO also runs from the 5 V. Op-amps run on ±12 V. |
| Test points | Palimpsest style: the rails, 5 V, 3V3, 3V3A, CV bias, every ADC pin, codec in and out, I2S, MCLK, gates. Two GND through-holes for a scope ground. |

## RP2350 notes

- **Erratum E9:** GPIO inputs with internal pull-downs can latch high. Use no internal pull-downs. The gate inputs are actively driven, and the encoder uses pull-ups. Disable the digital input buffer on ADC pins (the SDK's `adc_gpio_init` does).
- ADC pins: the Pico 2 brings out GPIO26–28 (ADC0–2); ADC3 is used for VSYS sensing on the module.
- PIO: I2S in and out on one state machine pair, with BCLK and LRCK on adjacent pins (GP18, GP19) for the PIO `wait` instructions.

## 2026-11-07: schematic v0.0

Drawn by `hardware/scripts/build_sch.py` (`make schematic`), with the same scripted flow as Palimpsest. ERC: no errors; one warning for the OLED footprint, which waits for the module measurements.

| Topic | Decision |
|---|---|
| 3V3A LDO | **LP5907MFX-3.3** (SOT-23-5, 250 mA, about 6.5 µVrms), 1u in, 1u + 10u out. LCSC number still to pick. |
| Codec references | VREF, ADCVREF and VMID each get 10u + 100n. Each supply pin (DVDD, PVDD, AVDD, HPVDD) gets 10u + 100n. All four ground pins (DGND, AGND, HPGND, EPAD) tie together under the chip. |
| MCLK | 33R in series, placed at the Pico. |
| Audio out gain | 20k in, 68k feedback: ×−3.4, so DAC full scale gives 9.6 Vpp. |
| V/OCT bias | 3V3A × 12k / 32k = 1.24 V, so 0 V reads mid-scale (1.65 V). |
| Encoder | 10k pull-ups and 10n to ground on A and B (0.1 ms debounce), as well as the internal pull-ups. |
| Spare op-amps | U4 units C and D: followers to ground. |
| Mux B spares | X6 and X7: 100k to ground, plus test pads. |
| Pico symbol | A project copy of KiCad's `RaspberryPi_Pico` named `Pico2`, with GND and AGND retyped as power inputs. |

## 2026-12-09: board v0.1 ordered

Main board and front panel ordered from JLCPCB. Tag `hw-v0.1` (the `v2.x` tags are software releases); archive in `archive/hw-v0.1/`: schematic and board PDFs, interactive BOM, parts list and the exact fab files.

## 2026-11-08: OLED module ordered

Mitchell ordered 5 × "1.3 Inch 128x64 OLED Module IIC SPI Dual Interface 7 Pin SH1106". The header silkscreen (display side, pins out the back) reads **1 GND VDD SCK SDA RES DC CS 7**. That matches the schematic symbol in order. In SPI mode SDA is MOSI (GP3). Leave the I2C/SPI selection resistors as shipped (SPI). Measure on arrival: outline, header pin 1 position, mounting holes, active area, glass height and standoff height.

Until then, firmware can be tested with a 0.96" SSD1306 (`make firmware-breadboard SSD1306=1`). A Pico 2 is ordered too.

## Still open

- LP5907MFX-3.3 LCSC part and stock, or another low-noise 3.3 V LDO in SOT-23-5.
- ES8388 reference caps: check them against the datasheet's application figure (it's an image, so it isn't in the extracted text).
- OLED module measurements (module ordered 2026-11-08), then the `CVSpeak:OLED_SH1106_1.3in_SPI_7pin` footprint.
- LCSC numbers marked NEW in `build_sch.py` (68k, 1M, 33R, 10n): check them.
- LCSC numbers and stock for each new part, on the day of the order.
- Current budget, to measure: expected about 40 mA on +12 V (through the buck) and 20–30 mA on −12 V.

## Testing before ordering (Palimpsest boards, arriving week of 2026-11-09)

Palimpsest v0.2 uses the same power, CV, gate and output blocks. Bench them there first:
1. The buck's ripple and noise on 5 V, and on 3V3A if fitted.
2. CV stage accuracy and noise at the ADC pin, including the 0.1 % SPEED stage, our model for V/OCT.
3. Gate threshold and the 1 kHz pulse response.
4. The OLED over SPI and the encoder.

Anything we learn changes this file before the CVSpeak schematic is drawn.

In parallel, firmware bring-up can start on a bare Pico 2 with an ES8388 breakout module, the 1.3" OLED and an encoder on a breadboard. That proves I2C setup, 12 MHz MCLK, I2S both ways, and the CPU budget at Formant +1.5 octaves, before the PCB is ordered.

**ES8388 breakouts are hard to find (2026-11-07).** Plan: skip the breakout. The dev board puts the codec on the PCB with test points on I2C, I2S, MCLK and the codec's analog pins, and JLC assembles it. Until then the breadboard can still check the OLED, the encoder, the buttons and the CPU load. **2026-11-24:** without a codec, core 1 waited forever for I2S frames, so the load was never measured and nothing was heard. The breadboard build now uses an **MCP4725** I2C DAC instead (24 kHz on a 1 MHz bus, timer-paced): see `firmware/README.md`.

## 2026-11-30: worst-case load passed (breadboard)

`make firmware-breadboard LOADTEST=1` holds FORMANT at +1.5 octaves. While speaking, core 1 load was **19–21 %** (idle 12 %), with 0 drops and 0 NACKs; the voice was audibly high and thin, so the test build was the one running. The dev board's 48 kHz output adds only the per-sample output work: expect about 25 %, well under the 70 % budget. The CPU is not a reason to delay the PCB.

## 2026-11-30: OLED module measurements (1.3" SH1106, 7-pin SPI), part 1

| Item | mm |
|---|---|
| Module PCB | 35.74 wide × 33.5 high |
| Glass | 34.59 × 22.99; 6.05 from the PCB's top edge, 4.46 from its bottom edge (6.05 + 22.99 + 4.46 = 33.5). Centred left–right: about 0.58 each side |
| Header | the same type as Palimpsest's OLED; that module stood about 2.5 mm off the board and fitted under the panel on 9 mm pots and 3.5 mm jacks |

Part 2 (same day):

| Item | mm |
|---|---|
| Header | top edge, 7 pins at 2.54: pin 1 (GND) centre 10.2 from the left edge, pin 7 10.2 from the right (centred: 10.25 + 15.24 + 10.25 = 35.74) |
| Mounting holes | Ø3.0, centres 2.5 from the left and right edges; top pair 3.5 from the top edge; bottom pair about 1.82 from the bottom edge (to be confirmed: centre or hole edge) |
| Lit area | 29.44 wide (a full-width line in the demo), about 14 high by eye. 128 × 64 at 0.23 mm pitch = 29.44 × 14.72, so use 14.72 |

Part 3 (same day):

| Item | mm |
|---|---|
| Header row | pin centres 1.45 from the top edge |
| Mounting holes (corrected) | Ø3.0. Top pair: hole edge 1.42 from the top edge → **centres 2.92** from the top. Bottom pair: hole edge 0.39 from the bottom edge → **centres 1.89** from the bottom (31.61 from the top). Centres 2.5 from the left and right edges. Hole spacing 30.74 × 28.69 |
| Lit area, vertical | demo app: 2.0 from the glass top to the top lit row and 2.99 from the glass bottom to the bottom lit row. That spans 18.0, more than a 64-row panel can (14.72), so at least one figure isn't the edge row. **Re-measure with `build/cvspeak-oledframe.uf2`**, which lights only rows 0 / 63 and columns 0 / 127 |

Part 4, lit area with the frame test (`OLEDFRAME=1`): glass top → row 0 1.74; glass bottom → row 63 6.38; glass left → column 0 2.59; glass right → column 127 2.47. Check: 1.74 + 14.72 + 6.38 = 22.84 (glass 22.99) and 2.59 + 29.44 + 2.47 = 34.50 (glass 34.59), so both agree within 0.15.

**Lit area on the module** (origin = the module PCB's top-left corner, header at the top, seen from the display side): x 3.17–32.61, y 7.79–22.51. Centre (17.89, 15.15): on the module's centre line left–right, **1.6 mm above the module's centre** (16.75), toward the header.

Footprint drawn: `CVSpeak.pretty/OLED_SH1106_1.3in_SPI_7pin.kicad_mod` (origin pin 1; module, glass, lit area and holes on F.Fab). Pin 1 → lit-area centre: (+7.635, +13.70).

**Layout conflict found:** `tools/make_panel.py` puts the lit-area centre at y 21.0 from the panel top. The module's top edge then lands at y 5.85 and its header row at 7.3, inside the top ~10 mm rail zone and off the main PCB (which starts below the rail). The display has to move down about 4.5 mm (lit centre y ≥ ~25.5), which brings the module's bottom edge (y ~43.9) up against the first knob row's pot bodies (knobs at y 50). See the proposal in the conversation of 2026-11-30.

## 2026-11-30: pre-PCB review (schematic v0.1 changes)

**Panel:** the display moved down to lit-area centre y 25.5 (was 21.0) and the knob rows to y 51.5 / 69.5 (were 50 / 68), in `tools/make_panel.py`; the VCV panel follows. The module now spans about y 10.4–43.9, clear of the rail zone and the first row of pot bodies.

**Parts:**
- **3V3A LDO → TPS7A2033PDBVR** (TI, C2862740, 54,300 in stock, 300 mA, about 7 µVrms). The LP5907MFX-3.3/NOPB (C80670) had 0 stock at LCSC. Same SOT-23-5 pinout (1 IN, 2 GND, 3 EN, 4 NC, 5 OUT), and the same 1 µF in / out caps.
- The "NEW" LCSC numbers check out on lcsc.com: C17801 68k, C17514 1M, C17634 33R (all UNI-ROYAL 0805 1 %), C1710 10n X7R 0805.

**ES8388, checked against the user guide's application circuit (2011-06-17, page 5):**
- Reference pins (VREF, ADCVREF, VMID): the guide uses 4.7 µF + 0.1 µF each. We keep 10 µF + 100 nF: more filtering, slightly slower start-up.
- **HPVDD now comes from 3V3A through 10 Ω**, as the guide asks when AVDD and HPVDD share a supply. AVDD stays on 3V3A directly.
- **33 Ω in series on all four I2S lines** (BCLK, LRCK, DSDIN, ASDOUT), as in the guide. They also serve as cut / probe points for the codec bring-up. MCLK already had 33 Ω.
- CE to GND → I2C address 0x10 (7-bit; the guide's 0x20 is the 8-bit form), which matches the firmware.
- Not taken from the guide: 1k I2C pull-ups with 330 Ω + 2.2 nF on the clock (we keep 4k7, proven at 400 kHz on Palimpsest), and 30 pF on the I2S lines.

**Lessons from Palimpsest v0.2, for the layout and the pre-fab check:**
1. **Pico 2 footprint orientation.** It sits on the back on female headers, the setup where Palimpsest's Seed footprint came out mirrored. Before the fab files: compare the placed footprint's pin numbers with the Pico 2 pinout (pin 1 GP0 at the USB end), and lay the real Pico on a 1:1 print.
2. **Pot direction from the netlist** (all six: CW = more). The schematic has pin 3 on 3V3A; confirm on the placed footprints.
3. **Encoder direction:** Palimpsest's turned out B-leads-A clockwise. Check on the bench and set `kEncoderDirection`.
4. **Edge clearance:** no power trace within about 1 mm of the board edge.
5. **Gate threshold:** Palimpsest measured 2.4 V on 100k / 33k. CVSpeak now uses the same divider (see the Doepfer review below).
6. **Joints under the OLED:** the module stands about 2.5 mm off the board; trim through-hole joints under it flush.
7. If the OLED module is the two-colour type, keep text off rows 15–16 (Palimpsest's had a 16-row yellow band).

ERC clean after these changes.

## 2026-11-30: Doepfer A-100 review

Checked against the house standard (Doepfer A-100 levels, via hardwarebook.info). Matches: the 10-pin power header with the red stripe at −12 V and series Schottkys; 100k inputs; 1k outputs; audio out 9.6 Vpp AC coupled; Carrier In clips at about 14 Vpp; CV inputs ±10 V and survive ±12 V; EOW 0 / 9.2 V with a boot pull-down; panel height 128.5.

| Deviation | Decision (Mitchell) |
|---|---|
| Gate threshold about 1.2 V (Doepfer: "above about +3 V" is high) | **Changed to about 2.4 V:** 100k series / 33k to ground (C17633), the Palimpsest divider |
| V/OCT ±5 V (Doepfer pitch: 0 to +10 V) | **Kept ±5 V** for ADC resolution (about 34 codes per semitone). Notes above +5 V clip |
| Panel width 71.12 (14 × 5.08) in `make_panel.py` | The VCV panel keeps 71.12. **The metal panel uses Doepfer's 70.8 mm**, holes Ø3.2 at x 7.5 and 63.38, 3.0 from the top and bottom (`HW_PANEL_W`, `HW_HOLES_X/Y` in `make_panel.py`) |
| EOW pulse 5–10 ms (Doepfer trigger about 1 ms) | Kept: still a valid trigger, and slow-scanning modules won't miss it |

## 2026-12-01: board v0.1 routed, fab files

Routed with Freerouting 2.6, then finished by hand (D9 / R35, V/OCT, R27, BCLK, R24, the ADCVREF caps). DRC: 0 unconnected, no copper errors. `scripts/make_fab.py` writes `production/` (gerbers + zip, BOM, CPL, hand-solder list); it stops on any DRC error beyond the accepted ones below, or on a schematic mismatch.

**Accepted DRC errors** (counted in `make_fab.py`; mark them as exclusions in KiCad's DRC window if you like):
- **6 × courtyards_overlap**, jack rows 13.5 mm apart: only the sleeve-tab courtyards touch; the jack bodies clear by about 1 mm.
- **34 × pth_inside_courtyard**: the OLED module stands on its header over the Pico socket rows.
- Warnings: U1 doesn't match the library (the socketed-Pico edit: keepout off, courtyard on the sockets only); DS1's outline runs 0.45 mm past the top edge (the module overhangs on purpose).

**Layout choices:**
- **U1 = Raspberry Pi Pico 2, non-W.** The footprint's antenna keepout is disabled: it only matters for the W. A Pico 2 W still works, but its Wi-Fi antenna is detuned by the board.
- ES8388 ground pad: 4 vias to the In1 GND plane. ADCVREF (C14 10u, C15 100n) is fed through 3 vias, since pin 19 is boxed in by the +3.3VA and VMID tracks.
- The digital codec test points were dropped for room: probe I2S / I2C / MCLK at the Pico socket joints.
- Pre-fab checks done: Pico pin 1 (GP0) at the USB end and on the correct side seen from the back (pins 3/38 GND, 36 3V3, 39 VSYS); no power trace within 1.2 mm of the edge; pots CW = more (pin 1 GND, pin 3 3V3A).

## 2026-12-01: front panel v0.1

`scripts/build_panel.py` (from `hardware/`) writes `Front-Panel/Front-Panel.kicad_pcb` and `Front-Panel/production/Front-Panel.zip`. Order as 1.6 mm FR4, **red** solder mask, **white** silkscreen, no copper.
- Artwork: the CVSPEAK logo in the 5×7 pixel font; labels and footer in **bold Helvetica Neue 1.6 mm** (as on Palimpsest; bold because thin TrueType strokes fail JLC's 0.15 mm minimum); the white OUT box with red knocked-out labels. Positions come from the same `tools/make_panel.py` numbers the main board is placed from. Every hole lines up with its part on the main board (checked by the script: 0.000 mm).
- Holes: jacks 6.2, pots and encoder 7.5, buttons 9.6 (9 mm cap), LED 3.2. Rail slots 3.2 × 5.2 centred on Doepfer's hole positions.
- OLED window = lit area + 0.5 mm all round (30.44 × 15.72), with a silk frame 1.2 mm outside it. The VCV panel's frame is larger because VCV draws the display at 1.5×.
- Labels sit clear of 13 mm knobs and 9 mm button caps, so they are a little higher above the knobs than on the VCV panel.
- The SPEAKING LED has to stand tall enough to reach the 3.2 mm hole: set its height against the jacks' panel spacing when fitting.

## 2026-12-08: pre-production review (board v0.1)

**Fixed: stale zone fill in the gerbers.** The board file held a GND fill from before the hand-finished routing, and `make_fab.py` refilled zones only inside its DRC run (in memory), then plotted from the file. The In1 / In2 gerbers of 2026-12-01 shorted **7 vias to the GND planes**: CODEC_BCLK ×2, CV_SPEED, D9 cathode (TRIG gate base) and ADCVREF ×3. `make_fab.py` now runs DRC with `--save-board`, so it plots the refilled zones. After a fresh run: 0 vias in the GND fill; only In1 / In2 changed; BOM and CPL identical.

**Checked, no problem found:**
- Pico 2 (U1): all 40 pin nets match the Pico 2 pinout and `Pin map.md`; the footprint is on the back, rows 17.78 apart, USB toward the top edge, pin 1 top-left seen from behind (the Pico's top view), so the module seats underside-to-board in its sockets. Firmware `pins.h` matches. GP21 = GPOUT0, GP0/1 = I2C0, GP2/3 = SPI0, GP26–28 = ADC0–2, BCLK/LRCK adjacent.
- ES8388 (U2): all 28 pins + EP match the JLC/EasyEDA library entry for C365736; QFN-28 4×4, **0.45 mm pitch** (the KiCad footprint matches; JLC's land pattern has a 2.40 mm EP, ours 2.60). CE low = 0x10.
- AP63205 (pin 1 FB, 2 EN, 3 VIN, 4 GND, 5 SW, 6 BST) and its parts (4.7 µH, 10 µF in, 2 × 22 µF out, 100 nF BST) match the datasheet. TPS7A20 SOT-23: 1 IN, 2 GND, 3 EN, 4 NC, 5 OUT (TI datasheet table), matches.
- TL074, OPA1678, 74HC4051, MMBT3904, BAT54S, 1N5819WS / 1N4148W polarity, Eurorack header (pins 1–2 −12 V through D1, 9–10 +12 V through D2).
- Every LCSC number is the right package (JLC library); C2849182 (33k 0.1 %) is not in the EasyEDA library but is in stock (11,340, Extended).
- Levels: CV ±10 V → 3.24…0.04 V; V/OCT ±5 V → 3.30…0 V; gate threshold about 2.6 V; EOW 9.2 V; audio out ×−3.4; Carrier In ×−0.2; carrier detect 0.3 V / 3.3 V.
- Board ID on B.Silk; no non-GND track within 1 mm of the edge; parts under the Pico are all low SMD.

**Layout fixes (same day), then fab files regenerated:**
1. ~~U3 has no local +12 V decoupling~~: wrong, my distance check missed C4. U3 has C4 (100 nF, +12 V) about 7 mm from pin 4 and C3 (−12 V) about 8 mm from pin 11, like U4. No change.
2. **C8 moved** from beside U9 (74 mm away, where it was a junction in the +5V route; the route stays connected) to 2.2 mm from L1's +5V pad, at (126.75, 161.25), vertical, GND through a new via. Both 22 µF output caps now sit at the buck.
3. **"-12V" added** on B.Silk beside J11 pin 1's triangle. The board ID texts moved 2.25 mm right to clear C8.
4. Reference overlaps (C10/R6, C13/R11, D10/TP17, C27): left as they are (cosmetic).

DRC after the fixes: the same counts as before (accepted courtyard items and silk warnings only), 0 unconnected, schematic parity clean.

**At order time:** `make_fab.py` writes KiCad rotations with no per-part correction. In JLC's placement preview, check pin 1 of every IC (U2–U9), the diodes (D1–D10) and Q1–Q2. Note that JLC's own ES8388 footprint has pin 1 on a different side from KiCad's (rotated 90°).

**Powered from USB only** (module out of the rack, e.g. installing banks): 3V3A is unpowered and its LDO's 150 Ω discharge pulls ADC_VREF, which the Pico feeds from 3V3 through its 200 Ω, to about 1.4 V. That's harmless (about 9 mA), but the codec and the controls won't read correctly without rack power.

## 2026-12-08: front panel pre-order check

- All 20 holes match their parts on the main board (0.000 mm), checked against each footprint's own shaft circle, not the shared layout table. The OLED window is the lit area plus 0.5 mm, inside the glass. The outline is 70.8 × 128.5; the slots are centred on x 7.5 / 63.38, y 3.0 / 125.5. Every label sits over the right part. Knobs, nuts and caps clear the rail screws.
- **Footer enlarged from 1.6 to 1.8 mm** (`build_panel.py`): at 1.6 its lowercase strokes failed KiCad's TrueType stroke-weight check, a JLC 0.15 mm silk risk. Palimpsest's 1.8 mm footer is clean. The panel DRC is now 0 violations; only F.Silkscreen changed.
- Cosmetic, left as is: the FORMANT label's right end is 0.49 mm from the BACK button hole (the rule is 0.3). The SPEAKING LED has no label.
- `build_panel.py` empties `top_level_sheets` in `Front-Panel.kicad_pro`; restore it after a rebuild.

## 2026-12-08: JLC rotations

At upload, JLC's preview needed: Q1–2, D4–8 and U9 rotated 180°; U2–U8 rotated 90° CW; L1 was correct. The CPL now carries these corrections automatically: `_tools/jlc_bom_cpl.py` compares pin 1 of each footprint with pin 1 of JLC's footprint for the LCSC part (`_tools/jlc_rotations.json`, from the JLCEDA / EasyEDA library). The regenerated `positions.csv` matches every hand correction; nothing else moved.

## 2026-12-08: Basic JLC parts instead of four Extended resistors

JLC's quote charged about $3 for each of 12 Extended part types. Four were resistors, and they're now Basic values already on the BOM (no layout change):

| Was (Extended) | Now (Basic) | Effect |
|---|---|---|
| 16k CV feedback (R20, R23, R26, R29) and CV bias top (R15); R16 12k | 12k (R15, R20, R23, R26, R29); R16 10k | CV stage: ADC = 1.68 − 0.12 × CV, so ±10 V → 0.48..2.88 V (was 1.65 − 0.165 × CV, 0.04..3.24 V). About 25 ADC codes per SEL word step. `firmware/src/controls.cpp` updated (separate V/OCT bias). |
| 18k EOW gain (R42) | 20k | EOW ×3.0 → 9.9 V (was 9.2 V). The TL074 swings to about 10.5 V on +12 V. |
| 100k 0.1 % (R31), 33k 0.1 % (R32) | 100k 1 % (C149504), 33k 1 % (C17633) | V/OCT gets a two-point calibration in flash anyway, which removes the gain error. Thin-film tempco is lost (thick film is ±100 ppm/°C). |

The schematic was edited in place (regenerating it would give every symbol a new UUID and break the board link); `build_sch.py` carries the same values. ERC 0, DRC unchanged, parity clean, BOM 31 → 27 lines. Still Extended: BAT54S, the SRN4018 inductor, TL074, OPA1678, 74HC4051 (Basic alternatives to look for), and the ES8388, AP63205, TPS7A2033 (none).

## 2026-12-09: CV jack normals to ground (v0.1, before ordering)

Found while writing the Bytebeat firmware, which copied this CV stage, while v0.1 was still in the JLC cart. Before the fix, the TN lug of J3 V/OCT, J4 SEL, J5 SPEED CV, J6 FORM CV and J7 BEND CV was a no-connect. Unpatched, the tip floats, no current flows through the 100k, and the inverting stage outputs its + input: CV_BIAS 1.50 V (V/OCT: VOCT_BIAS 1.24 V). The firmware's 0 V point is 1.68 V (1.12 × CV_BIAS; V/OCT 1.65 V), so an unpatched CV read **+1.5 V** and an unpatched V/OCT **+1.24 V**. Checked from the netlist and the stage values before changing anything.

| Change | Where |
|---|---|
| TN of J3–J7 to GND (wire + GND symbol, replacing the no-connect). Unpatched, the switch ties the tip to ground, so the stage reads a true 0 V; a plug lifts it, so patched inputs are unchanged | `scripts/build_sch.py`, `CVSpeak.kicad_sch` (edited in place, new #PWR157–161) |
| TN pads of J3–J7 on GND; the In1 GND plane picks them up as through-hole pads (no tracks added) | `CVSpeak.kicad_pcb` |

Left alone: J1 TRIG and J2 RESET (gate inputs: a floating input is already off), J8 CARRIER (its TN is the insertion detect), J9 / J10 (outputs). No firmware change: `kCvBias` / `kVoctBias` already assume 0 V in.

ERC 0. DRC (zones refilled, board saved): 0 unconnected, parity clean, errors unchanged (34 OLED pth-in-courtyard, 6 jack courtyards). The script and the edited schematic give the same connectivity. Fixed in v0.1 itself (version unchanged); `make_fab.py` rerun, so `production/` has the corrected gerbers to re-upload before submitting.

## 2026-12-29: V2

**Pico 2 stays for V2 (2026-12-29).** The RP2350 won't move onto the main board: at 5 to 50 boards it would save at most about $3 per module (estimate), and it adds layout risk to a board that works. A socketed Pico is also a $5 swap if it fails. Look at it again if there's enough demand to manufacture the module (50 or more), or for USB on the front panel; then design the chip section once for both Bytebeat and CVSpeak.
