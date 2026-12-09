#!/usr/bin/env python3
"""CVSpeak fab files for JLCPCB (4-layer, SMD assembled on the BOTTOM side).

Run from hardware/, KiCad closed:  python3 scripts/make_fab.py
Writes production/ (gitignored):
  gerbers/ (copper F, In1, In2, B; masks; paste; silk; edge; PTH/NPTH drill + maps), CVSpeak.zip
  bom.csv, positions.csv, designators.csv (via _tools/jlc_bom_cpl.py), CVSpeak_hand_solder.csv
Checks first: lock files, DRC (only the known, accepted errors), schematic parity, hand parts out of the CPL.

Accepted DRC errors (docs/Hardware Decisions.md):
  courtyards_overlap 6     jack rows 13.5 mm apart: only the sleeve-tab courtyards touch, bodies clear by ~1 mm
  pth_inside_courtyard 34  the OLED module stands on its header over the Pico socket rows
"""
import csv, glob, json, os, shutil, subprocess, sys, tempfile, zipfile

CLI = '/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli'
KPY = '/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3'
TOOL = os.path.expanduser('~/Documents/KiCad/projects/_tools/jlc_bom_cpl.py')
PCB, PRO, SCH = 'CVSpeak.kicad_pcb', 'CVSpeak.kicad_pro', 'CVSpeak.kicad_sch'
OUT = 'production'
GER = os.path.join(OUT, 'gerbers')
LAYERS = 'F.Cu,In1.Cu,In2.Cu,B.Cu,F.Mask,B.Mask,F.Paste,B.Paste,F.Silkscreen,B.Silkscreen,Edge.Cuts'
KNOWN = {'courtyards_overlap': 6, 'pth_inside_courtyard': 34}
HAND_PREFIX = ('J', 'RV', 'SW', 'DS', 'D_LED', 'U1', 'TP')


def die(msg):
    sys.exit('STOP: ' + msg)


def run(*args):
    r = subprocess.run(args, capture_output=True, text=True)
    if r.returncode not in (0, 5):          # kicad-cli drc returns 5 when it finds violations
        die('%s failed:\n%s%s' % (' '.join(args[:3]), r.stdout, r.stderr))
    return r


if glob.glob('~*.lck') or glob.glob('.~lock*'):
    die('KiCad has the project open; close it first.')
if not os.path.exists(PCB):
    die('run from the hardware folder')
pro_saved = open(PRO).read()
tmp = tempfile.mkdtemp(prefix='cvspeak_fab_')

try:
    # 1. DRC with schematic parity. --save-board keeps the refilled zones: the
    # gerbers below are plotted from the file, so without it they carry whatever
    # fill was last saved (v0.1, 2026-12-08: a stale fill shorted 7 vias to the
    # inner GND planes in the plotted In1/In2 while this DRC passed).
    rpt = os.path.join(tmp, 'drc.json')
    run(CLI, 'pcb', 'drc', '--refill-zones', '--save-board', '--schematic-parity', '--format', 'json', '-o', rpt, PCB)
    r = json.load(open(rpt))
    errs = {}
    for v in r.get('violations', []):
        if v['severity'] == 'error':
            errs[v['type']] = errs.get(v['type'], 0) + 1
    unc = len(r.get('unconnected_items', []))
    par = r.get('schematic_parity', [])
    print('DRC:      errors %s, unconnected %d, parity issues %d' % (errs or 0, unc, len(par)))
    if unc or any(errs.get(k, 0) > KNOWN.get(k, 0) for k in errs):
        die('DRC has new errors or unconnected items; fix them first.')
    if par:
        for p in par[:10]:
            print('  parity:', p.get('description'), [i['description'] for i in p.get('items', [])])
        die('board and schematic disagree.')

    # 2. gerbers and drill
    if os.path.isdir(OUT):
        shutil.rmtree(OUT)
    os.makedirs(GER)
    run(CLI, 'pcb', 'export', 'gerbers', '--layers', LAYERS, '--subtract-soldermask', '-o', GER + '/', PCB)
    run(CLI, 'pcb', 'export', 'drill', '--format', 'excellon', '--excellon-separate-th',
        '--generate-map', '--map-format', 'gerberx2', '-o', GER + '/', PCB)
    files = sorted(os.listdir(GER))
    print('Gerbers:  %d files: %s' % (len(files), ', '.join(f.replace('CVSpeak-', '') for f in files)))
    for need in ('F_Cu', 'In1_Cu', 'In2_Cu', 'B_Cu', 'Edge_Cuts', 'PTH.drl'):
        if not any(need in f for f in files):
            die('missing ' + need)
    zpath = os.path.join(OUT, 'CVSpeak.zip')
    with zipfile.ZipFile(zpath, 'w', zipfile.ZIP_DEFLATED) as z:
        for f in files:
            z.write(os.path.join(GER, f), f)

    # 3. BOM / CPL, from a scratch cwd (pcbnew may rewrite the .kicad_pro)
    shutil.copy(PCB, tmp); shutil.copy(PRO, tmp)
    r = subprocess.run([KPY, TOOL, os.path.join(tmp, PCB), os.path.abspath(OUT)], capture_output=True, text=True, cwd=tmp)
    out = [l for l in r.stdout.splitlines() if l.strip()]
    if r.returncode or not out:
        die('jlc_bom_cpl failed:\n' + r.stdout + r.stderr)
    print('BOM/CPL:  ' + out[0])
    hand = [eval(l[5:]) for l in out if l.startswith('hand ')]
    for l in out:
        if l.startswith(('rotation corrections', 'NO ROTATION DATA', 'CHECK:')):
            print('          ' + l)

    # 4. checks on the CPL
    rows = list(csv.reader(open(os.path.join(OUT, 'positions.csv'), encoding='utf-8-sig')))[1:]
    bad = [r[0] for r in rows if r[0].startswith(HAND_PREFIX)]
    if bad:
        die('hand-fitted parts in positions.csv: %s' % bad)
    sides = {r[4] for r in rows}
    if sides != {'bottom'}:
        die('expected every placement on the bottom, got %s' % sides)

    # 5. hand-solder list
    NOTE = {'U1': 'Raspberry Pi Pico 2 (non-W; a W works but its antenna is detuned) on 2 x 20 female headers, 8.5 mm, back',
            'J11': 'Eurorack 2 x 5 shrouded power header, back (red stripe = -12 V)',
            'DS1': '1.3in SH1106 SPI OLED module, front, on its 7-pin header (trim the joints under it flush)'}
    with open(os.path.join(OUT, 'CVSpeak_hand_solder.csv'), 'w', newline='') as fh:
        w = csv.writer(fh); w.writerow(['Designator', 'Value', 'Footprint', 'Side', 'Note'])
        for ref, val, fp, side in hand:
            if ref.startswith('TP'):
                continue
            w.writerow([ref, val, fp, 'front' if side == 'F' else 'back', NOTE.get(ref, '')])
    print('Hand:     %d parts (test points left out)' % sum(1 for h in hand if not h[0].startswith('TP')))
    print('Zip:      ' + zpath)
finally:
    open(PRO, 'w').write(pro_saved)
    shutil.rmtree(tmp, ignore_errors=True)
