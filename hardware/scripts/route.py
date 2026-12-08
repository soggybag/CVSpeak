#!/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3
"""
route.py: autoroute CVSpeak with In1 kept as a solid GND plane (In2 routes signals; its GND pour fills the rest).

_tools/autoroute.py takes the zones out and lets Freerouting use every copper layer,
which would cut the inner GND planes up with signal tracks. This script uses the
same steps, but:
  - In1.Cu / In2.Cu are set to layer type "power", so the DSN exports them as GND
    planes. Freerouting then routes signals on F.Cu / B.Cu only and connects each
    GND pad to the planes with a via.
  - The zones stay in the board.

Run from the project folder (KiCad must be closed):
  scripts/route.py [--passes N] [--out file.kicad_pcb]
Undo: copy the backup from autoroute-backups/ back over the board.
"""
import argparse, glob, json, math, os, re, shutil, subprocess, sys, time

TOOLS = os.path.expanduser('~/Documents/KiCad/projects/_tools')
sys.path.insert(0, TOOLS)
import autoroute as ar  # inset_boundary, find_freerouting, quiet, die

KICAD_CLI = ar.KICAD_CLI
BOARD = 'CVSpeak.kicad_pcb'
PRO = 'CVSpeak.kicad_pro'


VIA_D, VIA_DRILL, GND_W, CLR = 0.6, 0.3, 0.4, 0.22   # mm; board clearance rule is 0.2


def fanout_gnd(pcbnew, b):
    """Give every SMD GND pad a short locked track to its own via, so it reaches the
    In1/In2 planes. Freerouting doesn't drop plane vias by itself."""
    mm = pcbnew.FromMM
    V = lambda x, y: pcbnew.VECTOR2I(int(x), int(y))
    gnd = b.FindNet('GND')
    g = gnd.GetNetCode()
    pads = [p for f in b.GetFootprints() for p in f.Pads()]
    obst = []   # (layers, shape, net): copper a GND via / track must clear
    for p in pads:
        for L in (pcbnew.F_Cu, pcbnew.B_Cu):
            if p.IsOnLayer(L):
                obst.append((L, p.GetEffectiveShape(L), p.GetNetCode()))
    for t in b.GetTracks():
        if t.GetClass() == 'PCB_VIA':
            for L in (pcbnew.F_Cu, pcbnew.B_Cu):
                obst.append((L, pcbnew.SHAPE_SEGMENT(t.GetPosition(), t.GetPosition(), t.GetWidth(L)), t.GetNetCode()))
        elif t.GetLayer() in (pcbnew.F_Cu, pcbnew.B_Cu):   # routed tracks, when re-fanning a routed board
            obst.append((t.GetLayer(), pcbnew.SHAPE_SEGMENT(t.GetStart(), t.GetEnd(), t.GetWidth()), t.GetNetCode()))
    # rule areas that forbid vias (e.g. the jack footprints' keepouts), board-level and in footprints
    keepouts = [z.Outline() for z in list(b.Zones()) + [z for f in b.GetFootprints() for z in f.Zones()]
                if z.GetIsRuleArea() and z.GetDoNotAllowVias()]
    edge = b.GetBoardEdgesBoundingBox()
    margin = mm(1.0)

    def clear(shape, layers, own_pad=None):
        for L, s, n in obst:
            if L not in layers or s is own_pad:
                continue
            if n == g and own_pad is not None:
                continue          # touching other GND copper is fine for the track
            if s.Collide(shape, mm(CLR)):
                return False
        return True

    done = {(t.GetStart().x, t.GetStart().y) for t in b.GetTracks()
            if t.GetClass() == 'PCB_TRACK' and t.IsLocked() and t.GetNetCode() == g}
    added = stuck = 0
    for f in b.GetFootprints():
        if not f.IsFlipped():
            continue
        c = f.GetPosition()
        for p in f.Pads():
            if p.GetNetCode() != g or p.GetAttribute() != pcbnew.PAD_ATTRIB_SMD:
                continue
            pc = p.GetPosition()
            if (pc.x, pc.y) in done:
                continue      # fanned out on an earlier run
            # directions: away from the part centre first, then the rest
            ax, ay = pc.x - c.x, pc.y - c.y
            base = math.atan2(ay, ax) if (ax or ay) else 0.0
            best = None
            for dist in (1.1, 1.4, 1.8, 2.3):
                for k in range(16):
                    ang = base + (k + 1) // 2 * (1 if k % 2 else -1) * math.pi / 8
                    x, y = pc.x + mm(dist) * math.cos(ang), pc.y + mm(dist) * math.sin(ang)
                    if not (edge.GetLeft() + margin < x < edge.GetRight() - margin
                            and edge.GetTop() + margin < y < edge.GetBottom() - margin):
                        continue
                    via = pcbnew.SHAPE_SEGMENT(V(x, y), V(x, y), mm(VIA_D))
                    if not clear(via, (pcbnew.F_Cu, pcbnew.B_Cu)):
                        continue
                    if any(k.Collide(V(x, y), mm(VIA_D / 2 + 0.05)) for k in keepouts):
                        continue
                    seg = pcbnew.SHAPE_SEGMENT(pc, V(x, y), mm(GND_W))
                    ok = True
                    for L, s, n in obst:
                        if L == pcbnew.B_Cu and n != g and s.Collide(seg, mm(CLR)):
                            ok = False; break
                    if ok:
                        best = (x, y); break
                if best:
                    break
            if not best:
                stuck += 1
                print('  fanout: no room for a GND via at %s pad %s' % (f.GetReference(), p.GetNumber()))
                continue
            x, y = best
            v = pcbnew.PCB_VIA(b); v.SetPosition(V(x, y)); v.SetWidth(mm(VIA_D)); v.SetDrill(mm(VIA_DRILL))
            v.SetNet(gnd); v.SetLocked(True); b.Add(v)
            t = pcbnew.PCB_TRACK(b); t.SetStart(pc); t.SetEnd(V(x, y)); t.SetWidth(mm(GND_W))
            t.SetLayer(pcbnew.B_Cu); t.SetNet(gnd); t.SetLocked(True); b.Add(t)
            for L in (pcbnew.F_Cu, pcbnew.B_Cu):
                obst.append((L, pcbnew.SHAPE_SEGMENT(V(x, y), V(x, y), mm(VIA_D)), g))
            obst.append((pcbnew.B_Cu, pcbnew.SHAPE_SEGMENT(pc, V(x, y), mm(GND_W)), g))
            added += 1
    print('Fanout:  %d GND vias added, %d pads without room' % (added, stuck))


def ep_vias(pcbnew, b):
    """Four locked GND vias in each QFN exposed pad (U2 ES8388), so it and the corner GND pins reach In1."""
    mm = pcbnew.FromMM
    gnd = b.FindNet('GND')
    for f in b.GetFootprints():
        for p in f.Pads():
            if p.GetNetCode() != gnd.GetNetCode() or p.GetAttribute() != pcbnew.PAD_ATTRIB_SMD: continue
            if pcbnew.ToMM(p.GetSize().x) < 2.0: continue
            c = p.GetPosition()
            if any(t.GetClass() == 'PCB_VIA' and (t.GetPosition() - c).EuclideanNorm() < mm(1.5) for t in b.GetTracks()): continue
            for dx in (-0.6, 0.6):
                for dy in (-0.6, 0.6):
                    v = pcbnew.PCB_VIA(b); v.SetPosition(c + pcbnew.VECTOR2I(mm(dx), mm(dy))); v.SetWidth(mm(0.6)); v.SetDrill(mm(0.3))
                    v.SetNet(gnd); v.SetLocked(True); b.Add(v)
            # the other GND pins: a short straight track inward onto the exposed pad
            half = p.GetSize().x // 2
            n = 0
            for q in f.Pads():
                if q is p or q.GetNetCode() != gnd.GetNetCode() or q.GetSize().x >= mm(2.0): continue   # skip the EP's own copies
                qc = q.GetPosition(); d = qc - c
                if abs(d.x) > abs(d.y): end = pcbnew.VECTOR2I(c.x + (half if d.x > 0 else -half), qc.y)
                else: end = pcbnew.VECTOR2I(qc.x, c.y + (half if d.y > 0 else -half))
                t = pcbnew.PCB_TRACK(b); t.SetStart(qc); t.SetEnd(end); t.SetWidth(mm(0.2)); t.SetLayer(pcbnew.B_Cu)
                t.SetNet(gnd); t.SetLocked(True); b.Add(t); n += 1
            print('EP: 4 vias in %s pad %s, %d GND pins tied to it' % (f.GetReference(), p.GetNumber(), n))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--passes', type=int, default=200)
    ap.add_argument('--edge-margin', type=float, default=0.35, help='mm (board rule is 0.3)')
    ap.add_argument('--timeout', type=int, default=40, help='minutes')
    ap.add_argument('--out')
    ap.add_argument('--keep', action='store_true', help='keep the existing tracks and route only what is left')
    ap.add_argument('--planes', default='In1.Cu', help='inner layers kept as GND planes (comma list); the others route signals')
    a = ap.parse_args()

    locks = glob.glob('~*.lck') + glob.glob('.~lock*')
    if locks:
        ar.die('KiCad has the project open: ' + ', '.join(locks))
    if not os.path.exists(BOARD):
        ar.die('run from the project folder')
    jar = ar.find_freerouting(None)
    with ar.quiet():
        import pcbnew

    work = os.path.abspath('autoroute-backups')
    os.makedirs(work, exist_ok=True)
    stamp = time.strftime('%Y%m%d-%H%M%S')
    backup = os.path.join(work, 'CVSpeak-%s.kicad_pcb' % stamp)
    shutil.copy2(BOARD, backup)
    pro_saved = open(PRO).read()
    print('Backup:  ' + backup)

    # inner layers become power planes (kept that way in the saved board)
    txt = open(BOARD).read()
    for L in a.planes.split(','):
        txt = re.sub(r'(\(\d+ "%s" )signal\)' % re.escape(L), r'\1power)', txt)
    tmp = os.path.join(work, 'planes.kicad_pcb')
    open(tmp, 'w').write(txt)
    shutil.copy2(PRO, os.path.join(work, 'planes.kicad_pro'))

    with ar.quiet():
        b = pcbnew.LoadBoard(tmp)
    tracks = list(b.GetTracks())
    for t in tracks:
        if not t.IsLocked() and not a.keep:
            b.Remove(t)
    print('Tracks:  removed %d, kept %d locked' % (sum(not t.IsLocked() for t in tracks), sum(t.IsLocked() for t in tracks)))

    # GND pours on the routing inner layers would export as planes: take them out, put them back after routing
    plane_set = set(a.planes.split(','))
    pours = [z for z in b.Zones() if not z.GetIsRuleArea() and b.GetLayerName(z.GetLayer()) not in plane_set
             and b.GetLayerName(z.GetLayer()).startswith('In')]
    for z in pours: b.Remove(z)
    ep_vias(pcbnew, b)
    fanout_gnd(pcbnew, b)

    dsn = os.path.join(work, 'CVSpeak.dsn')
    ses = os.path.join(work, 'CVSpeak.ses')
    if os.path.exists(ses):
        os.remove(ses)
    if not pcbnew.ExportSpecctraDSN(b, dsn):
        ar.die('DSN export failed')
    d = open(dsn).read()
    planes = re.findall(r'\(plane (\S+) \(polygon (\S+)', d)
    print('Planes:  ' + ', '.join('%s on %s' % p for p in planes))
    cls = re.findall(r'\(class (\S+).*?\(rule\s*\(width ([\d.]+)\)', d, re.S)
    print('Classes: ' + ', '.join('%s %.2f mm' % (c, float(w) / 1000) for c, w in cls))
    open(dsn, 'w').write(ar.inset_boundary(d, a.edge_margin * 1000))

    print('\nRouting (up to %d passes). A Freerouting window opens; leave it alone.' % a.passes)
    t0 = time.time()
    try:
        with open(os.path.join(work, 'freerouting.log'), 'w') as lf:
            extra = []
            if not re.search(r'freerouting-1\.', os.path.basename(jar)):   # 2.x: no analytics, no window
                extra = ['--usage_and_diagnostic_data.disable_analytics=true', '--gui.enabled=false']
            # the macOS app bundles its own Java (2.6 needs Java 25): run its launcher when it's installed
            app = '/Applications/freerouting.app/Contents/MacOS/freerouting'
            cmd = [app] if os.path.exists(app) else ['java', '-jar', jar]
            if os.path.exists(app):
                extra = ['--usage_and_diagnostic_data.disable_analytics=true', '--gui.enabled=false']
            print('Router:  ' + (app if os.path.exists(app) else os.path.basename(jar)))
            subprocess.run(cmd + ['-de', dsn, '-do', ses, '-mp', str(a.passes), '-mt', '1'] + extra,
                           stdout=lf, stderr=subprocess.STDOUT, timeout=a.timeout * 60, cwd=work)
    except subprocess.TimeoutExpired:
        ar.die('Freerouting timed out. Board untouched.')
    if not os.path.exists(ses):
        ar.die('Freerouting made no result. Board untouched.')
    print('Routed in %.0f s' % (time.time() - t0))

    if not pcbnew.ImportSpecctraSES(b, ses):
        ar.die('Session import failed. Board untouched.')
    for z in pours: b.Add(z)
    dest = os.path.abspath(a.out or BOARD)
    pcbnew.SaveBoard(dest, b)
    for ext in ('.kicad_pcb', '.kicad_pro', '.kicad_prl'):
        p = os.path.splitext(tmp)[0] + ext
        if os.path.exists(p):
            os.remove(p)
    open(PRO, 'w').write(pro_saved)

    rpt = os.path.join(work, 'drc.json')
    subprocess.run([KICAD_CLI, 'pcb', 'drc', '--refill-zones', '--save-board',
                    '--format', 'json', '-o', rpt, dest], capture_output=True)
    open(PRO, 'w').write(pro_saved)

    with ar.quiet():
        b2 = pcbnew.LoadBoard(dest)
    tr = list(b2.GetTracks())
    print('\nResult:  %s: %d segments, %d vias' % (dest, sum(t.GetClass() == 'PCB_TRACK' for t in tr),
                                                  sum(t.GetClass() == 'PCB_VIA' for t in tr)))
    inner = sum(1 for t in tr if t.GetClass() == 'PCB_TRACK' and t.GetLayerName() in ('In1.Cu', 'In2.Cu'))
    print('         tracks on inner layers: %d' % inner)
    r = json.load(open(rpt))
    kinds = {}
    for v in r.get('violations', []):
        k = (v.get('severity'), v.get('type'))
        kinds[k] = kinds.get(k, 0) + 1
    print('DRC:     %d unconnected' % len(r.get('unconnected_items', [])))
    for k, n in sorted(kinds.items()):
        print('           %4d x %s %s' % (n, *k))
    sys.stdout.flush()
    os._exit(0)


if __name__ == '__main__':
    main()
