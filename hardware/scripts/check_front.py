"""Check the placement study: anchors, courtyard overlaps per side, through-hole pad clashes (any side), board edge."""
import pcbnew, itertools
b = pcbnew.LoadBoard('CVSpeak.kicad_pcb'); T = pcbnew.ToMM; OX, OY = 100.0, 50.0
fps = list(b.GetFootprints())
def crt(f):
    c = f.GetCourtyard(pcbnew.B_CrtYd if f.IsFlipped() else pcbnew.F_CrtYd); bb = c.BBox()
    return (T(bb.GetLeft()) - OX, T(bb.GetTop()) - OY, T(bb.GetRight()) - OX, T(bb.GetBottom()) - OY)
def hit(a, c, g=0): return not (a[2] + g <= c[0] or c[2] + g <= a[0] or a[3] + g <= c[1] or c[3] + g <= a[1])
E = (1.4, 10.5, 69.4, 118.0)
for f in fps:
    c = crt(f)
    if c[0] < E[0] or c[1] < E[1] or c[2] > E[2] or c[3] > E[3]: print('OUTSIDE board', f.GetReference(), [round(v, 2) for v in c])
for f, g in itertools.combinations(fps, 2):
    if f.IsFlipped() == g.IsFlipped() and hit(crt(f), crt(g)): print('courtyard', f.GetReference(), g.GetReference(), 'side', 'B' if f.IsFlipped() else 'F')
pads = [(f.GetReference(), p) for f in fps for p in f.Pads() if p.GetAttribute() in (pcbnew.PAD_ATTRIB_PTH, pcbnew.PAD_ATTRIB_NPTH)]
for (ra, a), (rb, c) in itertools.combinations(pads, 2):
    if ra == rb: continue
    d = T((a.GetPosition() - c.GetPosition()).EuclideanNorm()); r = (T(a.GetBoundingBox().GetWidth()) + T(c.GetBoundingBox().GetWidth())) / 2
    if d < r + 0.4: print('pad clash', ra, a.GetNumber(), rb, c.GetNumber(), 'gap', round(d - r, 2))
# back-side THT pins only matter to back parts; also report THT pins under the Seed / power header courtyards
for f in fps:
    if not f.IsFlipped(): continue
    c = crt(f); inside = [(r, p.GetNumber()) for r, p in pads if r != f.GetReference() and hit(c, (T(p.GetPosition().x) - OX,) * 1 + (T(p.GetPosition().y) - OY,) + (T(p.GetPosition().x) - OX, T(p.GetPosition().y) - OY))]
    print(f.GetReference(), 'courtyard', [round(v, 2) for v in c], 'front-part pins under it:', inside)
