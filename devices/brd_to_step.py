#!/usr/bin/env python3
"""
Generate a simplified single-solid STEP model from an Eagle .brd for case design.

  python brd_to_step.py board.brd out.step [--skip J101,...]

Board outline (layer 20), mounting holes (plain <hole>), and every placed part as
a bounding block with an estimated height. All parts are fused into ONE solid.
Z=0 is the bottom of the main PCB. Heights below are estimates - tweak PKG.

Needs cadquery (pip install cadquery).
"""
import math, sys, argparse
import xml.etree.ElementTree as ET
import cadquery as cq

PCB_T = 1.6          # main board thickness
THT_BELOW = 2.0      # how far THT leads stick out under the board
EPS = 0.02           # overlap so touching blocks fuse into one solid

# EVB-Pico (WIZnet W5x00/W6100-EVB-Pico), soldered flat (castellated) on PICO-PKG
EVB_LEN, EVB_W, EVB_T = 75.0, 21.0, 1.6
EVB_USB_EDGE = 25.5             # local y of the USB end edge (same as Pico)
RJ45_LEN, RJ45_W, RJ45_H = 22.0, 15.0, 13.5
RJ45_OVERHANG = 80.0 - EVB_LEN  # RJ45 sticks out past the EVB pcb end
EVB_PARTS_H = 2.5               # envelope of RP2040 / W5x00 / button etc.

# package -> list of blocks (x1, y1, x2, y2, height) in package-local coords, on top side.
# None = derive from pads/silk bbox with default height.
PKG = {
    'R0603':        [(-0.8, -0.4, 0.8, 0.4, 0.55)],
    'C0603':        [(-0.8, -0.4, 0.8, 0.4, 0.9)],
    'SML0603':      [(-0.8, -0.4, 0.8, 0.4, 0.6)],
    'CAPPM3528X210N': [(-1.75, -1.4, 1.75, 1.4, 2.1)],
    'DO214AC':      [(-2.65, -1.3, 2.65, 1.3, 2.4)],
    'SOP65P640X120-20N': [(-3.25, -3.3, 3.25, 3.3, 1.2)],
    'SOP65P640X110-20N': [(-3.25, -3.3, 3.25, 3.3, 1.1)],
    'SOT230P700X185-4N': [(-3.5, -3.25, 3.5, 3.25, 1.85)],
    'SOT230P700X180-4N': [(-3.5, -3.25, 3.5, 3.25, 1.8)],
    'SOT95P237X112-3N': [(-1.25, -1.5, 1.25, 1.5, 1.12)],
    'SOT95P280X145-5N': [(-1.4, -1.5, 1.4, 1.5, 1.45)],
    'SOT65P212X110-5N': [(-1.05, -1.05, 1.05, 1.05, 1.1)],
    'SOD2613X100N': [(-1.3, -0.65, 1.3, 0.65, 1.0)],
    'CTS742C083':   [(-1.6, -0.8, 1.6, 0.8, 0.6)],
    'WS2812C2020':  [(-1.0, -1.0, 1.0, 1.0, 0.84)],
    'USB4125GFA':   [(-4.47, -3.70, 4.47, 4.10, 3.3)],      # USB-C receptacle
    'MA04-1':       [(-5.08, -1.27, 5.08, 1.27, 8.5)],      # 1x4 2.54 male header
    'JP1':          [(-1.27, -2.54, 1.27, 2.54, 8.5)],      # 1x2 header + jumper cap
    'ML50':         [(-35.56, -4.45, 35.56, 4.45, 9.1)],    # 2x25 box header
    '7395-04':      [(-5.08, -13.59, 5.08, 1.27, 7.0)],     # Molex KK RA 4 pin
    'SMRS-1':       [(0.0, 0.4, 14.0, 8.9, 12.0)],          # mini rocker switch
    'M19_EDGE':     'db19',
    'PICO-PKG':     'evb',
    # (x1, y1, x2, y2, h, z0): optional z0 = start height above board top
    # Waveshare RP2040-Zero soldered flat: 1.0 mm pcb, USB-C overhangs top edge, parts envelope
    'MODULE_RP2040-ZERO': [(-9.0, -11.75, 9.0, 11.75, 1.0),
                           (-4.5, 6.0, 4.5, 12.95, 3.2, 1.0),
                           (-8.0, -11.0, 8.0, 6.0, 1.5, 1.0)],
    # Alps-style EC12E encoder: body 12.4 x 13.4 x 6.5, 6 mm shaft to 20 mm above board
    'EC12E2024P24CSW': [(2.5 - 6.2, 7.5 - 6.7, 2.5 + 6.2, 7.5 + 6.7, 6.5),
                        (2.5 - 3.0, 7.5 - 3.0, 2.5 + 3.0, 7.5 + 3.0, 20.0)],
    'ML16':         [(-13.97, -4.45, 13.97, 4.45, 9.1)],    # 2x8 box header (HUB75)
}
# THT parts: block under the board around their pads
THT_PKGS = {'EC12E2024P24CSW', 'ML16', 'USB4125GFA', 'MA04-1', 'JP1', 'ML50', '7395-04', 'SMRS-1', 'M19'}


def xf(el, x, y):
    """package-local -> board coords for element el"""
    rot = el.get('rot', 'R0')
    mirror = rot.startswith('M')
    ang = float(rot.lstrip('MSR') or 0)
    if mirror:
        x = -x
    a = math.radians(ang)
    return (float(el.get('x')) + x * math.cos(a) - y * math.sin(a),
            float(el.get('y')) + x * math.sin(a) + y * math.cos(a))


def block(el, x1, y1, x2, y2, z1, z2):
    """axis-aligned box in package coords, placed in board coords (rotations are multiples of 90)"""
    pts = [xf(el, x, y) for x, y in ((x1, y1), (x2, y2))]
    gx1, gx2 = sorted(p[0] for p in pts)
    gy1, gy2 = sorted(p[1] for p in pts)
    return cq.Workplane().box(gx2 - gx1, gy2 - gy1, z2 - z1, centered=False).translate((gx1, gy1, z1))


def outline(root):
    segs = [((float(w.get('x1')), float(w.get('y1'))), (float(w.get('x2')), float(w.get('y2'))))
            for w in root.iter('wire') if w.get('layer') == '20']
    pts = [segs[0][0], segs[0][1]]
    segs = segs[1:]
    while segs:
        last = pts[-1]
        for i, (a, b) in enumerate(segs):
            if math.dist(a, last) < 0.01:
                pts.append(b); break
            if math.dist(b, last) < 0.01:
                pts.append(a); break
        else:
            raise SystemExit('board outline is not a closed chain')
        segs.pop(i)
    if math.dist(pts[0], pts[-1]) < 0.01:
        pts.pop()
    return pts


def evb(el):
    t0, t1 = PCB_T - EPS, PCB_T + EVB_T
    end = EVB_USB_EDGE - EVB_LEN
    w = EVB_W / 2
    out = [block(el, -w, end, w, EVB_USB_EDGE, t0, t1)]                                  # EVB pcb
    out.append(block(el, -RJ45_W / 2, end - RJ45_OVERHANG, RJ45_W / 2,
                     end - RJ45_OVERHANG + RJ45_LEN, t1 - EPS, t1 + RJ45_H))               # RJ45
    out.append(block(el, -7.0, end, 7.0, end - RJ45_OVERHANG + RJ45_LEN - 1.0,
                     PCB_T - 3.3, t0 + EPS))                                               # RJ45 pins under EVB
    out.append(block(el, -3.75, EVB_USB_EDGE - 5.0, 3.75, EVB_USB_EDGE + 1.3,
                     t1 - EPS, t1 + 2.9))                                                  # micro USB
    out.append(block(el, -w + 2.0, end - RJ45_OVERHANG + RJ45_LEN, w - 2.0, EVB_USB_EDGE - 5.0,
                     t1 - EPS, t1 + EVB_PARTS_H))                                          # parts envelope
    return out


def db19(el):
    """Atari DB19 male, straddle-mounted on the board edge (pads at local y -0.48 +-3)."""
    mid = PCB_T / 2
    edge = -4.055  # local y of board edge (board edge y=9.2075, element y=13.2625)
    out = []
    # solder tails on top & bottom over the pads
    out.append(block(el, -13.6, edge, 13.5, 2.6, PCB_T - EPS, PCB_T + 0.6))
    out.append(block(el, -13.6, edge, 13.5, 2.6, -0.6, EPS))
    # rear insulator, flange, D shell (outward = -y local)
    y = edge + 0.2
    out.append(block(el, -19.0, y - 4.0, 19.0, y, mid - 5.0, mid + 5.0)); y -= 4.0
    out.append(block(el, -22.5, y - 1.0, 22.5, y + EPS, mid - 6.25, mid + 6.25)); y -= 1.0
    # trapezoid D (top 31, bottom 28.2, 7.9 high, 6 deep)
    d = (cq.Workplane('XZ').polyline([(-15.5, 3.95), (15.5, 3.95), (14.1, -3.95), (-14.1, -3.95)])
         .close().extrude(6.0 + EPS))   # XZ extrudes toward -Y
    a = float(el.get('rot', 'R0').lstrip('MSR') or 0)
    gx, gy = xf(el, 0, y + EPS)
    d = d.rotate((0, 0, 0), (0, 0, 1), a).translate((gx, gy, mid))
    out.append(d)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('brd'); ap.add_argument('step')
    ap.add_argument('--skip', default='', help='comma separated element names to leave out')
    args = ap.parse_args()
    skip = set(filter(None, args.skip.split(',')))

    root = ET.parse(args.brd).getroot()
    pkgs = {p.get('name'): p for lib in root.iter('library') for p in lib.iter('package')}

    board = cq.Workplane().polyline(outline(root)).close().extrude(PCB_T)
    for h in root.find('.//plain').iter('hole'):
        board = board.cut(cq.Workplane().circle(float(h.get('drill')) / 2).extrude(PCB_T)
                          .translate((float(h.get('x')), float(h.get('y')), 0)))

    solids = []
    for el in root.iter('element'):
        name, pk = el.get('name'), el.get('package')
        if name in skip:
            print('skip', name); continue
        bottom = el.get('rot', 'R0').startswith('M')
        spec = PKG.get(pk)
        if spec == 'evb':
            solids += evb(el)
        elif spec == 'db19':
            solids += db19(el)
        elif spec is None:
            print(f'WARNING: no model for {name} ({pk}), skipped'); continue
        else:
            for x1, y1, x2, y2, h, *z0 in spec:
                z0 = z0[0] if z0 else 0.0
                if bottom:
                    solids.append(block(el, x1, y1, x2, y2, -z0 - h, -z0 + EPS))
                else:
                    solids.append(block(el, x1, y1, x2, y2, PCB_T + z0 - EPS, PCB_T + z0 + h))
        if pk in THT_PKGS:
            pads = [(float(p.get('x')), float(p.get('y'))) for p in pkgs[pk] if p.tag == 'pad']
            if pk == 'SMRS-1':
                pads = [(7.0, 2.7), (11.5, 6.7)]
            if pads:
                xs, ys = [p[0] for p in pads], [p[1] for p in pads]
                if bottom:   # leads stick out on top
                    solids.append(block(el, min(xs) - 1, min(ys) - 1, max(xs) + 1, max(ys) + 1,
                                        PCB_T - EPS, PCB_T + THT_BELOW))
                else:
                    solids.append(block(el, min(xs) - 1, min(ys) - 1, max(xs) + 1, max(ys) + 1,
                                        -THT_BELOW, EPS))

    shape = board.val()
    shape = shape.fuse(*[s.val() for s in solids]).clean()
    n = len(shape.Solids())
    print(f'{len(solids)} part blocks, result has {n} solid(s)')
    bb = shape.BoundingBox()
    print(f'bbox X {bb.xmin:.2f}..{bb.xmax:.2f}  Y {bb.ymin:.2f}..{bb.ymax:.2f}  Z {bb.zmin:.2f}..{bb.zmax:.2f}')
    if n != 1:
        print('WARNING: not a single solid')
    cq.exporters.export(cq.Workplane().add(shape), args.step)


if __name__ == '__main__':
    main()
