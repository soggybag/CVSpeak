#!/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3
"""CVSpeak 14 HP front panel (2026-12-01). From hardware/, KiCad closed:  scripts/build_panel.py

Writes Front-Panel/Front-Panel.kicad_pcb from scratch: a 1.6 mm FR4 panel, no copper, red mask + white silk.
  Edge.Cuts   outline 70.8 x 128.5 (Doepfer 14 HP) and the OLED window only
  NPTH drill  part holes and rail slots (non-plated pads; JLC misread the outline when they were on Edge.Cuts)
  F.Silkscreen the artwork of res/CVSpeak.svg (tools/make_panel.py): CVSpeak's 5x7 pixel font, the white OUT box
              with red (knocked-out) labels, a frame round the display; plus Super-Freq.com and the version.
Positions come from tools/make_panel.py through scripts/panel_layout.py, the same table the main board is placed from,
and every hole is checked against its part on CVSpeak.kicad_pcb. KiCad coords = panel + ORIGIN, so the boards overlay.
Then writes Front-Panel/production/Front-Panel.zip (gerbers + drill) for JLC.

Hardware differences from the VCV artwork (which is drawn for VCV's 1.5x display and 71.12 mm width):
  - the display frame hugs the real OLED window instead of VCV's enlarged view;
  - knob / button labels sit clear of real knobs (13 mm) and 9 mm button caps.
"""
import glob, math, os, shutil, subprocess, sys, zipfile
import pcbnew
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from panel_layout import ORIGIN, PANEL_W, PANEL_H, HOLES_X, HOLES_Y, PARTS, FOOT, DISPLAY, mp

VERSION = 'V0.1'                    # bump with the main board (buildpcb.py board ID)
CLI = '/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli'
OUTDIR = 'Front-Panel'
PCB = os.path.join(OUTDIR, 'Front-Panel.kicad_pcb')
DRU_SRC = os.path.expanduser('~/Documents/KiCad/projects/Palimpsest/Front-Panel/Front-Panel.kicad_dru')

HOLE = {'jack': 6.2, 'pot': 7.5, 'encoder': 7.5, 'button': 9.6, 'led': 3.2}   # M6 jack bush, M7 bushes, 9 mm cap, 3 mm LED
SLOT_W, SLOT_L = 3.2, 5.2           # rail slots centred on Doepfer's D3.2 hole positions
SLOTS = [(x, y) for x in HOLES_X for y in HOLES_Y]
LIT = mp.OLED                       # 29.44 x 14.72 lit area, centred on DISPLAY
WIN = (DISPLAY[0] - LIT[0] / 2 - 0.5, DISPLAY[1] - LIT[1] / 2 - 0.5,
       DISPLAY[0] + LIT[0] / 2 + 0.5, DISPLAY[1] + LIT[1] / 2 + 0.5)      # lit area + 0.5 mm all round
FRAME_GAP, FRAME_W = 1.2, 0.35      # silk frame round the window
R_HW = {'knob': 6.5, 'encoder': 6.5, 'button': 5.0, 'in': 4.0, 'out': 4.0, 'light': 1.1}   # label clearance radius
PX, TITLE_PX, GAP = mp.PX, mp.TITLE_PX, mp.LABEL_GAP
SILK_HOLE = 0.3                     # silk kept this far from any cut edge
LABEL_FONT = 'Helvetica Neue'       # labels as on Palimpsest; the pixel font is kept for the CVSPEAK logo only
LABEL_SIZE = {}                     # every label 1.6 mm (Palimpsest's jack size); LABEL_SIZE.get(kind, 1.6)

mm = pcbnew.FromMM
def V(x, y): return pcbnew.VECTOR2I(mm(ORIGIN[0] + x), mm(ORIGIN[1] + y))
os.makedirs(OUTDIR, exist_ok=True)
b = pcbnew.BOARD()
b.SetCopperLayerCount(2)
EC, SK = pcbnew.Edge_Cuts, pcbnew.F_SilkS
silk_boxes = []                     # every silk rectangle, for the clearance check


def shape(kind, layer, w):
    s = pcbnew.PCB_SHAPE(b); s.SetShape(kind); s.SetLayer(layer); s.SetWidth(mm(w)); b.Add(s); return s
def line(x0, y0, x1, y1, layer=EC, w=0.1):
    s = shape(pcbnew.SHAPE_T_SEGMENT, layer, w); s.SetStart(V(x0, y0)); s.SetEnd(V(x1, y1))
def circle(x, y, d, layer=EC, w=0.1):
    s = shape(pcbnew.SHAPE_T_CIRCLE, layer, w); s.SetCenter(V(x, y)); s.SetEnd(V(x + d / 2, y))
def rect(x0, y0, x1, y1, layer=EC, w=0.1):
    s = shape(pcbnew.SHAPE_T_RECT, layer, w); s.SetStart(V(x0, y0)); s.SetEnd(V(x1, y1))
def arc(cx, cy, sx, sy, ex, ey, layer=EC, w=0.1):
    s = shape(pcbnew.SHAPE_T_ARC, layer, w); s.SetCenter(V(cx, cy)); s.SetStart(V(sx, sy)); s.SetEnd(V(ex, ey))
def npth(name, x, y, w, h=None):
    # Round holes and rail slots go in the NPTH drill file, not on Edge.Cuts: with every hole on Edge.Cuts,
    # JLC's outline reader took a 6.2 mm jack hole for the board (2026-12-09 order page: 6.2 x 6.2 mm).
    fp = pcbnew.FOOTPRINT(b); fp.SetReference(name); fp.Reference().SetVisible(False); fp.Value().SetVisible(False)
    fp.SetAttributes(pcbnew.FP_EXCLUDE_FROM_BOM | pcbnew.FP_EXCLUDE_FROM_POS_FILES | pcbnew.FP_BOARD_ONLY)
    pad = pcbnew.PAD(fp); pad.SetAttribute(pcbnew.PAD_ATTRIB_NPTH); pad.SetLayerSet(pad.UnplatedHoleMask())
    if h is None:
        pad.SetShape(pcbnew.PAD_SHAPE_CIRCLE); pad.SetSize(pcbnew.VECTOR2I(mm(w), mm(w))); pad.SetDrillSize(pcbnew.VECTOR2I(mm(w), mm(w)))
    else:
        pad.SetShape(pcbnew.PAD_SHAPE_OVAL); pad.SetDrillShape(pcbnew.PAD_DRILL_SHAPE_OBLONG)
        pad.SetSize(pcbnew.VECTOR2I(mm(w), mm(h))); pad.SetDrillSize(pcbnew.VECTOR2I(mm(w), mm(h)))
    fp.Add(pad); b.Add(fp); fp.SetPosition(V(x, y))
def slot(x, y, k=[0]):
    k[0] += 1; npth('SLOT%d' % k[0], x, y, SLOT_L, SLOT_W)


def pixel_runs(s, cx, bottom, px):
    """CVSpeak's 5x7 font, centred on cx with its bottom at `bottom`: (x0, y0, x1, y1) per run of lit pixels."""
    x = cx - mp.text_width(s, px) / 2; y = bottom - 7 * px; out = []
    for i, ch in enumerate(s.upper()):
        rows = mp.FONT.get(ch, mp.FONT['?']); gx = x + i * 6 * px
        for r, row in enumerate(rows):
            c = 0
            while c < 5:
                if row[c] != '#': c += 1; continue
                s0 = c
                while c < 5 and row[c] == '#': c += 1
                out.append((gx + s0 * px, y + r * px, gx + c * px, y + (r + 1) * px))
    return out


def poly_of_rects(rects):
    p = pcbnew.SHAPE_POLY_SET()
    for x0, y0, x1, y1 in rects:
        q = pcbnew.SHAPE_POLY_SET(); q.NewOutline()
        for x, y in ((x0, y0), (x1, y0), (x1, y1), (x0, y1)): q.Append(V(x, y))
        p.BooleanAdd(q)
    return p


def add_poly(p):
    p.Fracture()
    for i in range(p.OutlineCount()):
        one = pcbnew.SHAPE_POLY_SET(); one.AddOutline(p.Outline(i))
        s = shape(pcbnew.SHAPE_T_POLY, SK, 0); s.SetPolyShape(one); s.SetFilled(True)


def silk_text(s, cx, bottom, px=PX):
    runs = pixel_runs(s, cx, bottom, px); silk_boxes.extend(runs); add_poly(poly_of_rects(runs))


def label_text(s, cx, bottom, size, add=True):
    """Bold Helvetica (thin TrueType strokes fail JLC's 0.15 mm minimum), centred, bottom edge at `bottom`."""
    t = pcbnew.PCB_TEXT(b); t.SetText(s); t.SetLayer(SK)
    t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size))); t.SetTextThickness(mm(0.15))
    t.SetUnresolvedFontName(LABEL_FONT); t.ResolveFont(None); t.SetBold(True)
    t.SetVertJustify(pcbnew.GR_TEXT_V_ALIGN_BOTTOM)
    t.SetPosition(V(cx, bottom))
    if add:
        b.Add(t)
        gp = pcbnew.SHAPE_POLY_SET(); t.TransformTextToPolySet(gp, 0, mm(0.005), pcbnew.ERROR_INSIDE)
        bb = gp.BBox()                                      # the letters themselves, not the text cell
        silk_boxes.append((pcbnew.ToMM(bb.GetLeft()) - ORIGIN[0], pcbnew.ToMM(bb.GetTop()) - ORIGIN[1],
                           pcbnew.ToMM(bb.GetRight()) - ORIGIN[0], pcbnew.ToMM(bb.GetBottom()) - ORIGIN[1]))
    return t


def text_poly(s, cx, bottom, size):
    p = pcbnew.SHAPE_POLY_SET()
    label_text(s, cx, bottom, size, add=False).TransformTextToPolySet(p, 0, mm(0.005), pcbnew.ERROR_INSIDE)
    return p


def round_rect_pts(x0, y0, x1, y1, r, n=8):
    pts = []
    for cx, cy, a0 in ((x1 - r, y0 + r, -90), (x1 - r, y1 - r, 0), (x0 + r, y1 - r, 90), (x0 + r, y0 + r, 180)):
        for k in range(n + 1):
            a = math.radians(a0 + 90 * k / n); pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return pts


def circle_poly(x, y, r, n=48):
    q = pcbnew.SHAPE_POLY_SET(); q.NewOutline()
    for k in range(n): q.Append(V(x + r * math.cos(2 * math.pi * k / n), y + r * math.sin(2 * math.pi * k / n)))
    return q


# ------------------------------------------------------------- outline, slots, holes, OLED window
rect(0, 0, PANEL_W, PANEL_H)
for x, y in SLOTS: slot(x, y)
holes = {}
for ref, kind, label, x, y in PARTS:
    if kind in HOLE:
        npth('H_' + ref, x, y, HOLE[kind]); holes[ref] = (kind, x, y)
rect(*WIN)

# ------------------------------------------------------------- artwork
silk_text('CVSPEAK', PANEL_W / 2, 6.6, TITLE_PX)
label_text('Super-Freq.com   ' + VERSION.lower(), PANEL_W / 2, PANEL_H - 2.3, 1.8)   # 1.8: at 1.6 the lowercase strokes fail KiCad's TrueType stroke check

g = FRAME_GAP                                                # display frame (a 0.35 mm rounded outline)
outer = pcbnew.SHAPE_POLY_SET(); outer.NewOutline()
for x, y in round_rect_pts(WIN[0] - g - FRAME_W, WIN[1] - g - FRAME_W, WIN[2] + g + FRAME_W, WIN[3] + g + FRAME_W, 1.6): outer.Append(V(x, y))
inner = pcbnew.SHAPE_POLY_SET(); inner.NewOutline()
for x, y in round_rect_pts(WIN[0] - g, WIN[1] - g, WIN[2] + g, WIN[3] + g, 1.6 - FRAME_W): inner.Append(V(x, y))
outer.BooleanSubtract(inner); add_poly(outer)

bx, by, bw, bh = mp.OUT_BOX                                  # outputs: white box, labels and jack holes cut out
box = pcbnew.SHAPE_POLY_SET(); box.NewOutline()
for x, y in round_rect_pts(bx, by, bx + bw, by + bh, 1.6): box.Append(V(x, y))
kind_of = {name: kind for kind, name, *_ in mp.ITEMS}
for kind, name, cx, cy, text in mp.ITEMS:
    if not text:
        continue
    bottom = cy - R_HW[kind] - GAP
    if kind == 'out':
        box.BooleanSubtract(text_poly(text, cx, bottom, LABEL_SIZE.get(kind, 1.6)))
        box.BooleanSubtract(circle_poly(cx, cy, HOLE['jack'] / 2 + SILK_HOLE + 0.1))
    else:
        label_text(text, cx, bottom, LABEL_SIZE.get(kind, 1.6))
add_poly(box)

b.Save(PCB)
shutil.copy(DRU_SRC, os.path.join(OUTDIR, 'Front-Panel.kicad_dru'))
print('saved', PCB, ':', len(holes), 'holes,', len(SLOTS), 'slots, OLED window %.2f x %.2f' % (WIN[2] - WIN[0], WIN[3] - WIN[1]))

# ------------------------------------------------------------- silk vs holes, window, slots, edge
cuts = [(x, y, HOLE[k] / 2) for k, x, y in holes.values()] + [(x, y, SLOT_L / 2) for x, y in SLOTS]
def rect_circle_gap(r, c):
    x0, y0, x1, y1 = r; cx, cy, rad = c
    dx = max(x0 - cx, 0, cx - x1); dy = max(y0 - cy, 0, cy - y1)
    return math.hypot(dx, dy) - rad
worst = min((rect_circle_gap(r, c), r, c) for r in silk_boxes for c in cuts)
win_hit = [r for r in silk_boxes if r[2] > WIN[0] - SILK_HOLE and r[0] < WIN[2] + SILK_HOLE and r[3] > WIN[1] - SILK_HOLE and r[1] < WIN[3] + SILK_HOLE]
edge = min(min(r[0], r[1], PANEL_W - r[2], PANEL_H - r[3]) for r in silk_boxes)
print('silk: nearest hole/slot %.2f mm, nearest edge %.2f mm, over the window %d' % (worst[0], edge, len(win_hit)))
if worst[0] < SILK_HOLE or win_hit or edge < 0.5:
    sys.exit('STOP: silk too close to a cut: %s' % (worst,))

# ------------------------------------------------------------- holes vs the main board
main = pcbnew.LoadBoard('CVSpeak.kicad_pcb')
worst = 0.0
for ref, (kind, x, y) in holes.items():
    fp = main.FindFootprintByReference(ref)
    lib, name, rot, anchor = FOOT[kind]
    p = pcbnew.PCB_SHAPE(fp); p.SetShape(pcbnew.SHAPE_T_CIRCLE); p.SetCenter(pcbnew.VECTOR2I(mm(anchor[0]), mm(anchor[1])))
    p.Rotate(pcbnew.VECTOR2I(0, 0), pcbnew.EDA_ANGLE(fp.GetOrientationDegrees(), pcbnew.DEGREES_T))
    c = fp.GetPosition() + p.GetCenter()
    err = max(abs(pcbnew.ToMM(c.x) - ORIGIN[0] - x), abs(pcbnew.ToMM(c.y) - ORIGIN[1] - y))
    worst = max(worst, err)
    if err > 0.01: print('  MISMATCH %s: %.3f mm' % (ref, err))
ds = main.FindFootprintByReference('DS1')                    # OLED lit-area centre vs the window centre
lit = ds.GetPosition() + pcbnew.VECTOR2I(mm(FOOT['oled'][3][0]), mm(FOOT['oled'][3][1]))
derr = max(abs(pcbnew.ToMM(lit.x) - ORIGIN[0] - DISPLAY[0]), abs(pcbnew.ToMM(lit.y) - ORIGIN[1] - DISPLAY[1]))
print('holes vs main board: worst error %.3f mm; OLED lit centre vs window %.3f mm' % (worst, derr))

# ------------------------------------------------------------- JLC gerbers
prod = os.path.join(OUTDIR, 'production'); ger = os.path.join(prod, 'gerbers')
shutil.rmtree(prod, ignore_errors=True); os.makedirs(ger)
subprocess.run([CLI, 'pcb', 'export', 'gerbers', '--layers', 'F.Cu,B.Cu,F.Mask,B.Mask,F.Silkscreen,B.Silkscreen,Edge.Cuts',
                '-o', ger + '/', PCB], check=True, capture_output=True)
subprocess.run([CLI, 'pcb', 'export', 'drill', '--format', 'excellon', '--excellon-separate-th', '-o', ger + '/', PCB],
               check=True, capture_output=True)
with zipfile.ZipFile(os.path.join(prod, 'Front-Panel.zip'), 'w', zipfile.ZIP_DEFLATED) as z:
    for f in sorted(glob.glob(ger + '/*')): z.write(f, os.path.basename(f))
print('wrote', os.path.join(prod, 'Front-Panel.zip'))
