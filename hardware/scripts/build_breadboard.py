"""CVSpeak breadboard schematic (2026-11-24): a bare Pico 2, the 1.3" SH1106 OLED, an EC11 encoder, four buttons,
two LEDs and a 6-pin MCP4725 breakout for audio out. Matches `make firmware-breadboard` (firmware/README.md).
Plain python3, from the hardware folder:
   python3 scripts/build_breadboard.py      -> breadboard/CVSpeak_Breadboard.kicad_sch (+ its symbol library)
No footprints: this is a wiring diagram, not a board. The dev board's schematic is scripts/build_sch.py.
"""
import os
import sys
sys.path.insert(0, 'scripts')
import lib
from sch import Sheet
from sx import parse

OUTDIR = 'breadboard'
OUT = f'{OUTDIR}/CVSpeak_Breadboard.kicad_sch'
SYMLIB = 'CVSpeak_Breadboard'
g = lambda n: round(n * 2.54, 3)

# ---------------------------------------------------------------- MCP4725 breakout symbol
# Pin numbers follow the header, left to right, on the user's 6-pin board: GND VCC SDA SCL GND OUT.
# No A0 pin: the address is fixed on the board (the firmware scans 0x60-0x67).
MCP_PINS = [('1', 'GND', 'power_in', 'l'), ('2', 'VCC', 'power_in', 'l'), ('3', 'SDA', 'bidirectional', 'l'),
            ('4', 'SCL', 'input', 'l'), ('5', 'GND', 'power_in', 'l'), ('6', 'OUT', 'output', 'r')]
def pin(num, name, typ, x, y, ang):
    return (f'      (pin {typ} line (at {x} {y} {ang}) (length 2.54)\n'
            f'        (name "{name}" (effects (font (size 1.27 1.27))))\n'
            f'        (number "{num}" (effects (font (size 1.27 1.27)))))\n')
sym = f'(kicad_symbol_lib (version 20241209) (generator "build_breadboard.py") (generator_version "9.0")\n'
sym += '  (symbol "MCP4725_Module" (exclude_from_sim no) (in_bom yes) (on_board yes)\n'
for k, v, at, hide in (('Reference', 'U', '0 8.89 0', ''), ('Value', 'MCP4725 breakout', '0 -8.89 0', ''),
                       ('Footprint', '', '0 0 0', ' (hide yes)'), ('Datasheet', '', '0 0 0', ' (hide yes)'),
                       ('Description', '12-bit I2C DAC breakout, 6 pins', '0 0 0', ' (hide yes)')):
    sym += f'    (property "{k}" "{v}" (at {at}){hide} (effects (font (size 1.27 1.27))))\n'
sym += ('    (symbol "MCP4725_Module_0_1"\n      (rectangle (start -7.62 7.62) (end 7.62 -7.62) '
        '(stroke (width 0.254) (type default)) (fill (type background)))\n    )\n')
sym += '    (symbol "MCP4725_Module_1_1"\n'
left = [p for p in MCP_PINS if p[3] == 'l']
for i, (num, nm, typ, _) in enumerate(left):
    sym += pin(num, nm, typ, -10.16, round(5.08 - i * 2.54, 2), 0)
sym += pin('6', 'OUT', 'output', 10.16, 0, 180)
sym += '    )\n  )\n)\n'
os.makedirs(OUTDIR, exist_ok=True)
open(f'{OUTDIR}/{SYMLIB}.kicad_sym', 'w').write(sym)
lib._cache[SYMLIB] = parse(sym)

# ---------------------------------------------------------------- sheet helpers
s = Sheet('CVSpeak_Breadboard', 'A3')
W, P = s.wire, s.P
def pw(kind, p, d=None): s.power(kind, p, d)
def lab(name, p, side='r'): s.label(name, p, side)
def stub(p, name, dx):
    q = (round(p[0] + dx, 3), p[1]); W(p, q); lab(name, q, 'r' if dx > 0 else 'l'); return q
_n = {}
def nx(p):
    _n[p] = _n.get(p, 0) + 1
    return f'{p}{_n[p]}'
def R(v, x, y, rot, text='t', d=''):
    r = nx('R'); s.part(r, 'Device', 'R', v, x, y, rot, desc=d, text=text); return r
def C(v, x, y, rot, text='r', d='', polar=False):
    c = nx('C'); s.part(c, 'Device', 'C_Polarized' if polar else 'C', v, x, y, rot, desc=d, text=text); return c

# ---------------------------------------------------------------- PICO 2
PX, PY = g(30), g(54)
s.box('PICO 2 (USB powers everything)', g(8), g(34), g(52), g(74))
s.part('U1', 'CVSpeak', 'Pico2', 'Pico 2', PX, PY, 0, desc='Raspberry Pi Pico 2 (RP2350)',
       text=((PX - 7.62, PY - 40.64), (PX + 7.62, PY - 40.64), None))
NETS = {1: 'I2C_SDA', 2: 'I2C_SCL', 4: 'OLED_SCK', 5: 'OLED_MOSI', 6: 'OLED_DC', 7: 'OLED_RES', 9: 'ENC_A', 10: 'ENC_B',
        11: 'BTN_TRIG', 12: 'BTN_RESET', 14: 'EOW', 15: 'LED_SPEAK', 20: 'BTN_BACK', 26: 'BTN_SPEAK', 29: 'ENC_PUSH'}
for n, net in NETS.items():
    p = P('U1', str(n)); stub(p, net, -5.08 if p[0] < PX else 5.08)
for n in (16, 17, 19, 21, 22, 24, 25, 27, 30, 31, 32, 34, 35, 37, 39, 40):
    s.noconnect(P('U1', str(n)))
p = P('U1', '36'); W(p, (p[0], p[1] - 2.54)); pw('+3V3', (p[0], p[1] - 2.54))
p = P('U1', '3'); W(p, (p[0], p[1] + 2.54)); pw('GND', (p[0], p[1] + 2.54))
s.power('PWR_FLAG', (p[0], p[1] + 2.54), 'right')
p = P('U1', '33'); W(p, (p[0] + 2.54, p[1]), (p[0] + 2.54, p[1] + 2.54)); pw('GND', (p[0] + 2.54, p[1] + 2.54))
s.text('All GND pins are joined inside the symbol: use any of them.\n'
       'GP16-19 and GP21 stay free (the ES8388 I2S and MCLK on the dev board).\n'
       'Buttons and the encoder use the Pico\'s internal pull-ups: no resistors.', g(9), g(78))

# ---------------------------------------------------------------- OLED
OX, OY = g(70), g(19)
s.box('OLED: 1.3in SH1106, 7-pin SPI', g(56), g(8), g(94), g(30))
s.part('DS1', 'CVSpeak', 'OLED_SH1106_SPI', 'SH1106 1.3in SPI', OX, OY, 0,
       text=((OX, OY - 12.7), (OX, OY + 12.7), None))
pw('GND', P('DS1', '1'), 'left'); pw('+3V3', P('DS1', '2'), 'left')
for n, net in (('3', 'OLED_SCK'), ('4', 'OLED_MOSI'), ('5', 'OLED_RES'), ('6', 'OLED_DC')):
    stub(P('DS1', n), net, -7.62)
pw('GND', P('DS1', '7'), 'left')
s.text('CS to GND.\nCheck the module\'s pin order:\nsome swap GND / VCC.', OX + g(5), OY - g(3))

# ---------------------------------------------------------------- CONTROLS
s.box('CONTROLS (press = GND)', g(56), g(34), g(94), g(74))
EX, EY = g(72), g(42)
s.part('SW5', 'Device', 'RotaryEncoder_Switch', 'EC11 encoder', EX, EY, 0, text=((EX, EY - 6.35), (EX, EY + 6.35), None))
for pn, net, dy in (('A', 'ENC_A', -2.54), ('B', 'ENC_B', 2.54)):
    p = P('SW5', pn); q = (p[0] - 2.54, p[1]); W(p, q, (q[0], q[1] + dy)); stub((q[0], q[1] + dy), net, -7.62)
p = P('SW5', 'C'); W(p, (p[0] - 5.08, p[1])); pw('GND', (p[0] - 5.08, p[1]), 'left')
stub(P('SW5', 'S1'), 'ENC_PUSH', 7.62)
p = P('SW5', 'S2'); W(p, (p[0] + 2.54, p[1])); pw('GND', (p[0] + 2.54, p[1]), 'right')
for i, (ref, name, net) in enumerate((('SW1', 'BACK', 'BTN_BACK'), ('SW2', 'SPEAK', 'BTN_SPEAK'),
                                      ('SW3', 'TRIG', 'BTN_TRIG'), ('SW4', 'RESET', 'BTN_RESET'))):
    x, y = g(72), g(50) + i * g(5)
    s.part(ref, 'Switch', 'SW_Push', name, x, y, 0, text='t')
    stub(P(ref, '1'), net, -7.62)
    p = P(ref, '2'); W(p, (p[0] + 2.54, p[1])); pw('GND', (p[0] + 2.54, p[1]), 'right')
s.text('TRIG and RESET stand in for the gate inputs:\na press acts as a gate (the board\'s transistor\nstage inverts too).',
       g(57), g(69))

# ---------------------------------------------------------------- LEDS
s.box('LEDS', g(56), g(78), g(94), g(94))
for i, (net, name, d) in enumerate((('LED_SPEAK', 'SPEAKING', 'lit while a word plays'),
                                    ('EOW', 'EOW', '8 ms flash at the end of each word (or scope it)'))):
    y = g(84) + i * g(5)
    x0 = g(66)
    lab(net, (x0, y), 'l')
    r = R('1k', x0 + g(3), y, 90, d='LED current ~1.3 mA')
    W((x0, y), P(r, '1'))
    led = nx('D'); s.part(led, 'Device', 'LED', name, x0 + g(9), y, 180, desc=d, text='t')
    W(P(r, '2'), P(led, '2'))
    p = P(led, '1'); W(p, (p[0] + 2.54, p[1])); pw('GND', (p[0] + 2.54, p[1]), 'right')

# ---------------------------------------------------------------- DAC + OUTPUT
s.box('AUDIO OUT: MCP4725 breakout, 2-pole filter, AC coupling', g(98), g(8), g(160), g(56))
MX, MY = g(118), g(26)
s.part('U2', SYMLIB, 'MCP4725_Module', 'MCP4725 breakout', MX, MY, 0, text=((MX, MY - 10.16), (MX, MY + 10.16), None))
# pull-ups: SCL / SDA up to 3V3
g1, pv, sda, scl, g2 = (P('U2', n) for n in '12345')
for q in (g1, g2): W(q, (q[0] - 2.54, q[1])); pw('GND', (q[0] - 2.54, q[1]), 'left')
W(pv, (pv[0] - 5.08, pv[1])); pw('+3V3', (pv[0] - 5.08, pv[1]), 'left')
xr = sda[0] - g(7)                        # pull-ups clear of the power symbols
ra = R('2k2', xr, sda[1] - 3.81 - 2.54, 0, 'l', d='SDA pull-up (1 MHz bus)')
W(P(ra, '2'), (xr, sda[1])); pw('+3V3', P(ra, '1'))
rb = R('2k2', xr, scl[1] + 3.81 + 2.54, 0, 'l', d='SCL pull-up (1 MHz bus)')
W(P(rb, '1'), (xr, scl[1])); pw('+3V3', P(rb, '2'), 'down')
W(sda, (sda[0] - g(11), sda[1])); lab('I2C_SDA', (sda[0] - g(11), sda[1]), 'l')
W(scl, (scl[0] - g(11), scl[1])); lab('I2C_SCL', (scl[0] - g(11), scl[1]), 'l')
# filter: OUT -> 1k -> (10n) -> 1k -> (10n) -> 10u -> (100k) -> jack tip
o = P('U2', '6'); y = o[1]
r1 = R('1k', o[0] + g(3) + 1.27, y, 90, d='RC pole 1, ~16 kHz')
W(o, P(r1, '1'))
n1 = (P(r1, '2')[0] + g(2), y); W(P(r1, '2'), n1)
c1 = C('10n', n1[0], y + 3.81 + 2.54, 0, 'r', d='RC pole 1'); W(n1, P(c1, '1')); pw('GND', P(c1, '2'))
r2 = R('1k', n1[0] + g(2) + 3.81, y, 90, d='RC pole 2, ~16 kHz')
W(n1, P(r2, '1'))
n2 = (P(r2, '2')[0] + g(2), y); W(P(r2, '2'), n2)
c2 = C('10n', n2[0], y + 3.81 + 2.54, 0, 'r', d='RC pole 2'); W(n2, P(c2, '1')); pw('GND', P(c2, '2'))
c3 = C('10u', n2[0] + g(2) + 3.81, y, 90, 't', d='blocks the 1.65 V offset; + toward the DAC', polar=True)
W(n2, P(c3, '1'))
n3 = (P(c3, '2')[0] + g(2), y); W(P(c3, '2'), n3)
r3 = R('100k', n3[0], y + 3.81 + 2.54, 0, 'r', d='DC path after the coupling cap'); W(n3, P(r3, '1')); pw('GND', P(r3, '2'))
JX = n3[0] + g(5) + 5.08
s.part('J1', 'Connector_Audio', 'AudioJack2', 'AUDIO OUT', JX, y, 0, mirror='y', desc='to an amp, mixer or interface (line level)',
       text=((JX, y - 7.62), (JX, y - 5.08), None))
W(n3, P('J1', 'T'))
sl = P('J1', 'S'); W(sl, (sl[0] - 2.54, sl[1])); pw('GND', (sl[0] - 2.54, sl[1]), 'left')
s.text('Pins as on the board, left to right: GND VCC SDA SCL GND OUT.\n'
       'Use the GND next to OUT for the filter and jack grounds; the other GND to the Pico.\n'
       'No A0 pin: the address is fixed on the board. The firmware finds it (0x60-0x67).\n'
       'The 2k2 pull-ups go in even if the board has its own (often 10k: too weak at 1 MHz).\n'
       'Output 0-3.3 V, about 1 Vrms full scale: line level, not for headphones.\n'
       'MCP4725_SLOW=1 build (12 kHz audio): use 2k2 for both filter resistors.', g(99), g(44))

TITLE = {'title': 'CVSpeak breadboard: Pico 2 + SH1106 + MCP4725', 'date': '2026-11-24',
         'rev': '0.1', 'company': 'Super-Freq.com',
         'comments': ['Wiring diagram for firmware bring-up; no board', 'Pins: firmware/README.md, hardware/docs/Pin map.md',
                      'Generated by scripts/build_breadboard.py']}
s.write(OUT, TITLE)
print('wrote', OUT, len(s.syms), 'symbols')
