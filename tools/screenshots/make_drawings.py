#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Pranay Kiran
"""Write the drawings the screenshots show, as DXF files in <out_dir>:

    bearing-housing.dxf  a machined bearing housing: front view, section A-A, GD&T, title block
    house.dxf            a two-bedroom house: the ground floor plan at 1:50
    wall-section.dxf     an outside wall on its strip footing, with every material

Every line of them is made here, so the screenshots carry no third-party drawing.

    tools/screenshots/make_drawings.py <out_dir>
"""
import math
import random
import os
import sys

# ---------------------------------------------------------------------------
# A small DXF writer: just what these drawings use, in the form Musa CAD reads.
# ---------------------------------------------------------------------------


def num(v):
    s = f"{v:.4f}".rstrip("0").rstrip(".")
    return "0" if s in ("-0", "") else s


def rgb_int(c):
    return (c[0] << 16) | (c[1] << 8) | c[2]


FONT_STYLE = "SHEET"
FONT_FILE = "arial.ttf"


class Dxf:
    def __init__(self, ltscale=1.0):
        self.ltscale = ltscale
        self.layers = []
        self.dimstyles = []
        self.ents = []

    # --- tables ---
    def layer(self, name, color, ltype="CONTINUOUS", lw=25):
        self.layers.append((name, color, ltype, lw))

    def dimstyle(self, name, text, arrow, prec=0):
        self.dimstyles.append((name, text, arrow, prec))

    # --- entities ---
    def _add(self, kind, layer, pairs, color=None):
        e = [(0, kind), (8, layer)]
        if color is not None:
            e.append((420, rgb_int(color)))
        e.extend(pairs)
        self.ents.append(e)

    def line(self, a, b, layer, color=None):
        self._add("LINE", layer, [(10, a[0]), (20, a[1]), (30, 0), (11, b[0]), (21, b[1]), (31, 0)], color)

    def poly(self, pts, layer, closed=False, width=None, bulges=None, color=None):
        pairs = [(90, len(pts)), (70, 1 if closed else 0)]
        if width:
            pairs.append((43, width))
        for i, p in enumerate(pts):
            pairs += [(10, p[0]), (20, p[1])]
            if bulges and bulges[i]:
                pairs.append((42, bulges[i]))
        self._add("LWPOLYLINE", layer, pairs, color)

    def rect(self, x0, y0, x1, y1, layer, width=None, color=None):
        self.poly([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], layer, True, width, color=color)

    def circle(self, c, r, layer, color=None):
        self._add("CIRCLE", layer, [(10, c[0]), (20, c[1]), (30, 0), (40, r)], color)

    def arc(self, c, r, a0, a1, layer, color=None):
        """Counter-clockwise from a0 to a1, in degrees."""
        self._add("ARC", layer, [(10, c[0]), (20, c[1]), (30, 0), (40, r), (50, a0), (51, a1)], color)

    def ellipse(self, c, major, ratio, layer, color=None):
        self._add("ELLIPSE", layer, [(10, c[0]), (20, c[1]), (30, 0), (11, major[0]), (21, major[1]),
                                     (31, 0), (40, ratio), (41, 0), (42, repr(2 * math.pi))], color)

    def text(self, p, h, s, layer, just=0, rot=0.0, color=None):
        """just: 0 left, 1 centred, 2 right -- on the point given."""
        pairs = [(10, p[0]), (20, p[1]), (30, 0), (40, h), (1, s), (50, rot), (7, FONT_STYLE), (72, just)]
        if just:
            pairs += [(11, p[0]), (21, p[1]), (31, 0)]
        self._add("TEXT", layer, pairs, color)

    def mtext(self, p, h, lines, layer, width=0.0, color=None):
        pairs = [(10, p[0]), (20, p[1]), (30, 0), (40, h), (41, width), (71, 1), (7, FONT_STYLE), (44, 1.15),
                 (1, "\\P".join(lines))]
        self._add("MTEXT", layer, pairs, color)

    def hatch(self, loops, pattern, layer, scale=1.0, angle=0.0, color=None):
        solid = pattern == "SOLID"
        pairs = [(10, 0), (20, 0), (30, 0), (210, 0), (220, 0), (230, 1), (2, pattern),
                 (70, 1 if solid else 0), (71, 0), (91, len(loops))]
        for loop in loops:
            pairs += [(92, 2), (72, 0), (73, 1), (93, len(loop))]
            for p in loop:
                pairs += [(10, p[0]), (20, p[1])]
            pairs.append((97, 0))
        pairs += [(75, 0), (76, 1)]
        if not solid:
            pairs += [(52, angle), (41, scale), (77, 0)]
        pairs.append((98, 0))
        self._add("HATCH", layer, pairs, color)

    def dim(self, a, b, place, layer, style, vertical=False, text=None):
        """A linear dimension from a to b, across or up, its line and text at place."""
        pairs = [(2, "*D0"), (3, style), (10, place[0]), (20, place[1]), (30, 0),
                 (11, place[0]), (21, place[1]), (31, 0), (70, 0)]
        if text:
            pairs.append((1, text))
        pairs += [(13, a[0]), (23, a[1]), (33, 0), (14, b[0]), (24, b[1]), (34, 0), (50, 90 if vertical else 0)]
        self._add("DIMENSION", layer, pairs)

    def leader(self, tip, knee, layer, style):
        self._add("LEADER", layer, [(3, style), (71, 1), (76, 2), (10, tip[0]), (20, tip[1]), (30, 0),
                                    (10, knee[0]), (20, knee[1]), (30, 0)])

    def tolerance(self, p, cells, layer, style):
        self._add("TOLERANCE", layer, [(3, style), (10, p[0]), (20, p[1]), (30, 0), (1, "%%v".join(cells)),
                                       (11, 1), (21, 0), (31, 0)])

    # --- file ---
    def save(self, path):
        out = []

        def put(code, value):
            out.append(str(code))
            out.append(num(value) if isinstance(value, (int, float)) and not isinstance(value, bool)
                       and code not in (62, 70, 71, 72, 73, 75, 76, 77, 90, 91, 92, 93, 97, 98, 370, 420)
                       else str(value))

        put(0, "SECTION"), put(2, "HEADER")
        put(9, "$ACADVER"), put(1, "AC1015")
        put(9, "$INSUNITS"), put(70, 4)
        put(9, "$LTSCALE"), put(40, self.ltscale)
        put(0, "ENDSEC")
        put(0, "SECTION"), put(2, "TABLES")
        put(0, "TABLE"), put(2, "LTYPE"), put(70, 4)
        for name, desc, elems in (("CONTINUOUS", "Solid line", []),
                                  ("DASHED", "Dashed __ __ __", [5.0, -2.5]),
                                  ("HIDDEN", "Hidden _ _ _", [2.5, -1.25]),
                                  ("CENTER", "Center ____ _ ____", [12.5, -2.5, 2.5, -2.5])):
            put(0, "LTYPE"), put(2, name), put(70, 0), put(3, desc), put(72, 65), put(73, len(elems))
            put(40, sum(abs(e) for e in elems))
            for e in elems:
                put(49, e)
        put(0, "ENDTAB")
        put(0, "TABLE"), put(2, "LAYER"), put(70, len(self.layers))
        for name, color, ltype, lw in self.layers:
            put(0, "LAYER"), put(2, name), put(70, 0), put(62, 7), put(420, rgb_int(color)), put(6, ltype), put(370, lw)
        put(0, "ENDTAB")
        put(0, "TABLE"), put(2, "STYLE"), put(70, 1)
        put(0, "STYLE"), put(5, "1A"), put(2, FONT_STYLE), put(70, 0), put(40, 0), put(41, 1), put(50, 0)
        put(71, 0), put(42, 2.5), put(3, FONT_FILE), put(4, "")
        put(0, "ENDTAB")
        put(0, "TABLE"), put(2, "DIMSTYLE"), put(70, len(self.dimstyles))
        for name, text, arrow, prec in self.dimstyles:
            put(0, "DIMSTYLE"), put(2, name), put(70, 0), put(140, text), put(41, arrow), put(271, prec)
            put(42, text * 0.35), put(44, text * 0.5), put(147, text * 0.35), put(77, 1), put(73, 0), put(74, 0), put(340, "1A")
        put(0, "ENDTAB")
        put(0, "ENDSEC")
        put(0, "SECTION"), put(2, "ENTITIES")
        for e in self.ents:
            for code, value in e:
                put(code, value)
        put(0, "ENDSEC")
        put(0, "EOF")
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join(out) + "\n")


# ---------------------------------------------------------------------------
# Shared pieces
# ---------------------------------------------------------------------------


def arc_points(c, r, a0, a1, n=8):
    return [(c[0] + r * math.cos(math.radians(a0 + (a1 - a0) * i / n)),
             c[1] + r * math.sin(math.radians(a0 + (a1 - a0) * i / n))) for i in range(n + 1)]


def solid(d, pts, layer):
    d.hatch([pts], "SOLID", layer)


def box(x0, y0, x1, y1):
    return [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]


def title_block(d, x1, y0, k, rows, edge, text):
    """A 180 x 48 block with its lower right corner at (x1, y0), k drawing units to a sheet mm."""
    x0 = x1 - 180 * k
    d.rect(x0, y0, x1, y0 + 48 * k, edge)
    d.line((x0, y0 + 28 * k), (x1, y0 + 28 * k), edge)
    d.line((x0, y0 + 14 * k), (x1, y0 + 14 * k), edge)
    d.line((x0 + 90 * k, y0), (x0 + 90 * k, y0 + 28 * k), edge)
    d.line((x0 + 135 * k, y0), (x0 + 135 * k, y0 + 28 * k), edge)
    title, sub, cells = rows
    d.text((x0 + 5 * k, y0 + 37.5 * k), 6.5 * k, title, text)
    d.text((x0 + 5 * k, y0 + 31 * k), 3.4 * k, sub, text)
    for (cx, cy), (name, value) in zip(((0, 14), (90, 14), (135, 14), (0, 0), (90, 0), (135, 0)), cells):
        d.text((x0 + (cx + 5) * k, y0 + (cy + 9.4) * k), 2.3 * k, name, text)
        d.text((x0 + (cx + 5) * k, y0 + (cy + 3) * k), 4 * k, value, text)


# ---------------------------------------------------------------------------
# 1. The bearing housing (mm, 1:1 on A3)
# ---------------------------------------------------------------------------


def bearing_housing(path):
    """For a 6205 bearing (25 x 52 x 15) held by a DIN 472 ring."""
    d = Dxf(ltscale=0.9)
    d.layer("OUTLINE", (240, 240, 244), lw=50)
    d.layer("HATCH", (112, 132, 168), lw=13)
    d.layer("CENTRE", (232, 104, 96), "CENTER", lw=18)
    d.layer("DIMS", (96, 208, 188), lw=18)
    d.layer("TEXT", (240, 214, 130), lw=18)
    d.layer("SHEET", (150, 156, 172), lw=35)
    d.dimstyle("ISO-35", 4.2, 3.4, 1)
    D = "ISO-35"

    # Front view.
    cx, cy = 92.0, 172.0
    for r in (65, 38, 37, 26, 22):
        d.circle((cx, cy), r, "OUTLINE")
    d.circle((cx, cy), 52, "CENTRE")
    for i in range(4):
        a = math.radians(90 * i)
        hx, hy = cx + 52 * math.cos(a), cy + 52 * math.sin(a)
        d.circle((hx, hy), 5.5, "OUTLINE")
    d.line((cx - 73, cy), (cx + 73, cy), "CENTRE")
    d.line((cx, cy - 73), (cx, cy + 73), "CENTRE")
    for s in (1, -1):  # the cutting plane and the way it looks
        y = cy + s * 80
        d.poly([(cx, y - s * 8), (cx, y)], "OUTLINE", width=0.9)
        d.line((cx, y), (cx + 11, y), "OUTLINE")
        tip = (cx + 17, y)
        solid(d, [tip, (cx + 11, y + 1.8), (cx + 11, y - 1.8)], "OUTLINE")
        d.text((cx + 21, y - 2.6), 5.2, "A", "TEXT")

    # Section A-A. x along the bore, from the mounting face; y from the axis.
    sx = 236.0
    P = lambda x, y: (sx + x, cy + y)
    fillet = arc_points((18, 42), 4, 270, 180)
    upper = [(-5, 22), (22, 22), (22, 26), (37, 26), (37, 27.5), (39.2, 27.5), (39.2, 26), (41, 26), (42, 27),
             (42, 37), (41, 38)] + fillet + [(14, 46.5), (0, 46.5), (0, 31), (-4, 31), (-5, 30)]
    rim = [(0, 57.5), (14, 57.5), (14, 64), (13, 65), (1, 65), (0, 64)]
    for s in (1, -1):
        for part in (upper, rim):
            pts = [P(x, s * y) for x, y in part]
            d.hatch([pts], "ANSI31", "HATCH", scale=20)
            d.poly(pts, "OUTLINE", closed=True)
        for x in (0, 14):  # the bolt hole
            d.line(P(x, s * 46.5), P(x, s * 57.5), "OUTLINE")
        d.line(P(-6, s * 52), P(20, s * 52), "CENTRE")
    for x, r in ((-5, 22), (22, 22), (37, 26), (39.2, 26), (41, 26), (42, 27)):
        d.line(P(x, -r), P(x, r), "OUTLINE")
    d.line(P(-14, 0), P(52, 0), "CENTRE")

    # Dimensions of the section.
    v = lambda x, r, at, text: d.dim(P(x, -r), P(x, r), P(at, 0), "DIMS", D, vertical=True, text=text)
    v(-5, 22, -19, "%%c44")
    v(-4, 31, -31, "%%c62 h7")
    v(0, 65, -43, "%%c130")
    v(41, 26, 57, "%%c52 H7")
    v(41, 38, 69, "%%c76")
    h = lambda x0, r0, x1, r1, at: d.dim(P(x0, r0), P(x1, r1), P((x0 + x1) / 2, at), "DIMS", D)
    h(0, 65, 14, 65, 76)
    h(22, -26, 42, -27, -77)
    h(-5, -30, 42, -27, -89)

    # Notes on the features.
    def note(tip, knee, lines, right=True):
        d.leader(tip, knee, "DIMS", D)
        d.mtext((knee[0] + (2 if right else -2), knee[1] + 2), 3.8, lines, "TEXT", width=0)

    a = math.radians(-25)
    note((cx + 5.5 * math.cos(a), cy - 52 + 5.5 * math.sin(a)), (cx + 52, cy - 66), ["4 x %%c11 THRU"])
    d.tolerance((cx + 54, cy - 79), ["\\U+2316", "%%c0.2", "A", "B"], "DIMS", D)
    note(P(38.2, 27.5), P(78, 47), ["RING GROOVE", "%%c55 x 2.2"])
    d.text((cx, cy - 98), 5.2, "FRONT VIEW", "TEXT", just=1)
    d.text((sx + 18, cy - 104), 5.2, "SECTION A-A", "TEXT", just=1)

    # Datum A, the mounting face; datum B, the axis of the spigot; the bore's runout to them.
    solid(d, [P(0, -61), P(-3.4, -59), P(-3.4, -63)], "DIMS")
    d.line(P(-3.4, -61), P(-9, -61), "DIMS")
    d.tolerance(P(-15.8, -65.2), ["A"], "DIMS", D)
    solid(d, [P(-31, -31), P(-33, -34.4), P(-29, -34.4)], "DIMS")
    d.line(P(-31, -34.4), P(-31, -39), "DIMS")
    d.tolerance(P(-34.4, -47.4), ["B"], "DIMS", D)
    d.tolerance(P(60, -48), ["\\U+2330", "0.02", "A", "B"], "DIMS", D)
    d.leader(P(39.9, -26), P(59, -48), "DIMS", D)

    # The sheet.
    d.rect(10, 10, 410, 287, "SHEET")
    d.mtext((316, 277), 3.3, ["NOTES", "1. DIMENSIONS IN MILLIMETRES.", "2. TOLERANCES ISO 2768-mK.",
                              "3. BREAK SHARP EDGES 0.3 x 45%%d.", "4. BORE Ra 1.6, OTHERWISE Ra 3.2.",
                              "5. FOR BEARING 6205 WITH", "    RETAINING RING DIN 472 - 52 x 2."], "TEXT", width=0)
    title_block(d, 410, 10, 1, ("BEARING HOUSING", "FLANGED, FOR DEEP GROOVE BALL BEARING 6205",
                                (("DRAWING NO.", "MC-2040"), ("SCALE", "1:1"), ("SHEET", "1 OF 1"),
                                 ("MATERIAL", "EN-GJL-250"), ("SIZE", "A3"), ("REVISION", "B"))), "SHEET", "TEXT")
    d.save(path)


# ---------------------------------------------------------------------------
# 2. The house (mm, 1:50)
# ---------------------------------------------------------------------------


def house(path):
    d = Dxf(ltscale=35)
    d.layer("A-WALL", (222, 224, 230), lw=35)
    d.layer("A-DOOR", (132, 208, 150), lw=18)
    d.layer("A-GLAZ", (112, 192, 240), lw=25)
    d.layer("A-FURN", (134, 142, 164), lw=13)
    d.layer("A-FLOR", (62, 72, 92), lw=9)
    d.layer("A-ANNO-DIMS", (96, 200, 208), lw=13)
    d.layer("A-ANNO-TEXT", (242, 214, 130), lw=18)
    d.layer("A-ANNO-NOTE", (190, 196, 210), lw=13)
    d.dimstyle("ARCH-50", 190, 130, 0)
    D, F = "ARCH-50", "A-FURN"
    W, H = 12000, 8600

    # Walls, cut at their openings: (x0, y0, x1, y1), openings along the wall.
    def wall(x0, y0, x1, y1, openings=()):
        across = x1 - x0 > y1 - y0
        at = x0 if across else y0
        for a, b in list(openings) + [(x1 if across else y1, None)]:
            if a > at:
                solid(d, box(at, y0, a, y1) if across else box(x0, at, x1, a), "A-WALL")
                d.rect(*((at, y0, a, y1) if across else (x0, at, x1, a)), "A-WALL")
            at = b

    south = [(1000, 2000), (3600, 6000), (8200, 10400)]
    north = [(3400, 5200), (7400, 8300), (9700, 11300)]
    west = [(1200, 3600), (5600, 7400)]
    wall(0, 0, W, 200, south)
    wall(0, H - 200, W, H, north)
    wall(0, 200, 200, H - 200, west)
    wall(W - 200, 200, W, H - 200, [(4000, 4700)])
    wall(6700, 200, 6800, 8400, [(3900, 4800)])
    wall(6800, 3700, 11800, 3800, [(10700, 11500)])
    wall(6800, 4900, 11800, 5000, [(7000, 7800), (9200, 10000)])
    wall(8900, 5000, 9000, 8400)

    def window(x0, y0, x1, y1):
        d.rect(x0, y0, x1, y1, "A-GLAZ")
        if x1 - x0 > y1 - y0:
            d.line((x0, (y0 + y1) / 2), (x1, (y0 + y1) / 2), "A-GLAZ")
        else:
            d.line(((x0 + x1) / 2, y0), ((x0 + x1) / 2, y1), "A-GLAZ")

    for a, b in south[1:]:
        window(a, 0, b, 200)
    for a, b in north:
        window(a, H - 200, b, H)
    for a, b in west:
        window(0, a, 200, b)
    window(W - 200, 4000, W, 4700)

    def door(hx, hy, along, into):
        """Hinged at (hx, hy); the opening runs along x by `along`, the leaf stands into the room by `into`."""
        r = abs(along)
        d.rect(min(hx, hx + math.copysign(40, along)), min(hy, hy + into),
               max(hx, hx + math.copysign(40, along)), max(hy, hy + into), "A-DOOR")
        a0, a1 = (0 if along > 0 else 180), (90 if into > 0 else 270)
        if a0 == 0 and a1 == 270:
            a0 = 360
        d.arc((hx, hy), r, min(a0, a1), max(a0, a1), "A-DOOR")

    door(1000, 200, 1000, 1000)
    door(10700, 3700, 800, -800)
    door(7000, 5000, 800, 800)
    door(9200, 5000, 800, 800)

    # Living: a rug, a sofa, two chairs, a low table and a media unit.
    for m in (0, 100):  # it runs under the sofa
        d.poly([(3000, 3500 - m), (2500 + m, 3500 - m), (2500 + m, 1150 + m), (5900 - m, 1150 + m),
                (5900 - m, 3500 - m), (5400, 3500 - m)], "A-FLOR")
    d.rect(3000, 3300, 5400, 4200, F)
    d.rect(3000, 3980, 5400, 4200, F)
    d.rect(3000, 3300, 3200, 3980, F)
    d.rect(5200, 3300, 5400, 3980, F)
    d.line((4200, 3300), (4200, 3980), F)
    d.rect(3550, 2050, 4850, 2650, F)
    for x in (2650, 5050):
        d.rect(x, 1350, x + 750, 2050, F)
        d.rect(x, 1350, x + 750, 1500, F)
    d.rect(3500, 260, 5900, 620, F)

    # Dining: a table for six.
    d.rect(900, 5700, 2700, 6600, F)
    for x in (1000, 1600, 2200):
        for y0, y1, back in ((5250, 5640, 5250), (6660, 7050, 7000)):
            d.rect(x, y0, x + 400, y1, F)
            d.rect(x, back, x + 400, back + 50, F)

    # Kitchen: an L of units, the sink under the window, hob, fridge, and an island with stools.
    d.poly([(3300, 8400), (3300, 7800), (6100, 7800), (6100, 5700), (6700, 5700)], F)
    d.rect(3750, 7900, 4850, 8300, F)
    d.rect(3820, 7960, 4300, 8240, F)
    d.circle((4320 + 260, 8100), 40, F)
    for hx, hy in ((6260, 6700), (6540, 6700), (6260, 7050), (6540, 7050)):
        d.circle((hx, hy), 105, F)
    d.rect(6050, 5000, 6700, 5650, F)
    d.line((6050, 5000), (6700, 5650), F)
    d.line((6050, 5650), (6700, 5000), F)
    d.rect(3700, 5900, 5200, 6600, F)
    for x in (4050, 4450, 4850):
        d.circle((x, 5680), 150, F)

    # Bedroom 1: a double bed, side tables, a wardrobe.
    def bed(x0, y0, x1, y1, pillows):
        d.rect(x0, y0, x1, y1, F)
        d.line((x1 - 750, y0), (x1 - 750, y1), F)
        d.line((x1 - 950, y0), (x1 - 950, y1), F)
        n = len(pillows)
        for p in pillows:
            d.rect(x1 - 560, p, x1 - 120, p + (y1 - y0) / n - 200, F)

    bed(9700, 1000, 11800, 2600, (1100, 1900))
    d.rect(11350, 500, 11800, 950, F)
    d.rect(11350, 2650, 11800, 3100, F)
    d.rect(6800, 500, 7400, 3100, F)
    d.line((7100, 500), (7100, 3100), F)
    d.line((6800, 1800), (7400, 1800), F)

    # Bath: shower, toilet, basin.
    d.rect(6800, 7400, 7800, 8400, F)
    d.line((6800, 7400), (7800, 8400), F)
    d.line((6800, 8400), (7800, 7400), F)
    d.circle((7300, 7900), 60, F)
    d.rect(8700, 7300, 8900, 7800, F)
    d.ellipse((8450, 7550), (260, 0), 0.72, F)
    d.rect(8400, 5700, 8900, 6500, F)
    d.ellipse((8640, 6100), (0, 260), 0.66, F)

    # Bedroom 2: a single bed, a desk and its chair, a wardrobe.
    d.rect(10900, 6300, 11800, 8400, F)
    d.line((10900, 7650), (11800, 7650), F)
    d.line((10900, 7500), (11800, 7500), F)
    d.rect(11030, 7800, 11670, 8250, F)
    d.rect(9050, 7800, 10500, 8400, F)
    d.rect(9550, 7250, 10000, 7700, F)
    d.rect(10500, 5000, 11800, 5600, F)
    d.line((11150, 5000), (11150, 5600), F)

    T = "A-ANNO-TEXT"
    for x, y, name, area in ((1350, 3150, "LIVING", "28.6 m\\U+00B2"), (1720, 7650, "KITCHEN / DINING", "24.7 m\\U+00B2"),
                             (8550, 1900, "BEDROOM 1", "17.5 m\\U+00B2"), (8950, 4330, "HALL", "5.5 m\\U+00B2"),
                             (7900, 6850, "BATH", "7.1 m\\U+00B2"), (9930, 6550, "BEDROOM 2", "9.5 m\\U+00B2")):
        d.text((x, y), 190, name, T, just=1)
        d.text((x, y - 270), 160, area, "A-ANNO-NOTE", just=1)

    # Dimensions: openings first, then the whole.
    def chain(points, at, vertical, side):
        for a, b in zip(points, points[1:]):
            if vertical:
                d.dim((side, a), (side, b), (at, (a + b) / 2), "A-ANNO-DIMS", D, vertical=True)
            else:
                d.dim((a, side), (b, side), ((a + b) / 2, at), "A-ANNO-DIMS", D)

    chain([0, 1000, 2000, 3600, 6000, 8200, 10400, W], -650, False, 0)
    chain([0, W], -1200, False, 0)
    chain([0, 3400, 5200, 7400, 8300, 9700, 11300, W], H + 650, False, H)
    chain([0, 1200, 3600, 5600, 7400, H], -650, True, 0)
    chain([0, H], -1200, True, 0)
    chain([0, 4000, 4700, H], W + 650, True, W)

    # Title, scale bar, north point.
    d.text((0, -2150), 320, "GROUND FLOOR PLAN", T)
    d.text((0, -2600), 230, "SCALE 1:50", "A-ANNO-NOTE")
    for i in range(5):
        cells = box(i * 1000, -3150, 1000 + i * 1000, -3010)
        d.poly(cells, "A-ANNO-NOTE", closed=True)
        if i % 2 == 0:
            solid(d, cells, "A-ANNO-NOTE")
        d.text((i * 1000, -3420), 180, str(i), "A-ANNO-NOTE", just=1)
    d.text((5000, -3420), 180, "5 m", "A-ANNO-NOTE", just=1)
    n = (14500, 8300)
    d.circle(n, 420, "A-ANNO-NOTE")
    solid(d, [(n[0], n[1] + 420), (n[0] - 170, n[1] - 300), (n[0], n[1] - 150)], T)
    d.poly([(n[0], n[1] + 420), (n[0] + 170, n[1] - 300), (n[0], n[1] - 150)], T, closed=True)
    d.text((n[0], n[1] + 500), 230, "N", T, just=1)
    d.layer("A-TTLB", (150, 156, 172), lw=35)
    d.rect(-3750, -3800, 15750, 9800, "A-TTLB")
    title_block(d, 15750, -3800, 50, ("GROUND FLOOR PLAN", "TWO-BEDROOM HOUSE, 103 m\\U+00B2",
                                      (("DRAWING NO.", "A-101"), ("SCALE", "1:50"), ("SHEET", "1 OF 1"),
                                       ("PROJECT", "TWO-BEDROOM HOUSE"), ("SIZE", "A3"), ("REVISION", "C"))),
                "A-TTLB", T)
    d.save(path)


# ---------------------------------------------------------------------------
# 3. The outside wall on its strip footing (mm, 1:10)
# ---------------------------------------------------------------------------


def wall_section(path):
    d = Dxf(ltscale=6)
    d.layer("S-CONC", (200, 202, 210), lw=35)
    d.layer("S-CONC-PATT", (138, 144, 156), lw=9)
    d.layer("A-BRCK", (224, 128, 96), lw=35)
    d.layer("A-BRCK-PATT", (188, 104, 78), lw=9)
    d.layer("A-BLCK", (200, 202, 210), lw=35)
    d.layer("A-BLCK-PATT", (118, 126, 142), lw=9)
    d.layer("A-INSL", (238, 208, 92), lw=18)
    d.layer("A-MEMB", (92, 156, 244), lw=18)
    d.layer("G-SOIL", (142, 114, 82), lw=9)
    d.layer("G-FILL", (160, 150, 130), lw=9)
    d.layer("A-ANNO-TEXT", (242, 214, 130), lw=18)
    d.layer("A-ANNO-DIMS", (96, 208, 192), lw=13)
    d.layer("A-TTLB", (150, 156, 172), lw=35)
    d.dimstyle("DET-10", 40, 32, 0)
    D, T = "DET-10", "A-ANNO-TEXT"

    def region(pts, pattern, patt_layer, scale, edge_layer, angle=0.0):
        d.hatch([pts], pattern, patt_layer, scale=scale, angle=angle)
        d.poly(pts, edge_layer, closed=True)

    TOP, FLOOR = 860, 165
    rnd = random.Random(7)

    def concrete(x0, y0, x1, y1, edge=True):
        """Speckle and small angular stones, as concrete is drawn by hand."""
        area = (x1 - x0) * (y1 - y0)
        for _ in range(int(area / 520)):
            x, y = rnd.uniform(x0 + 4, x1 - 4), rnd.uniform(y0 + 4, y1 - 4)
            d.line((x, y), (x + 2.5, y + rnd.uniform(-2, 2)), "S-CONC-PATT")
        cell = 58
        for i in range(int((x1 - x0) // cell)):
            for j in range(int((y1 - y0) // cell)):
                cx, cy = x0 + (i + rnd.uniform(0.35, 0.65)) * cell, y0 + (j + rnd.uniform(0.35, 0.65)) * cell
                r, a = rnd.uniform(6, 13), rnd.uniform(0, 120)
                d.poly([(cx + r * rnd.uniform(0.8, 1.2) * math.cos(math.radians(a + k)),
                         cy + r * rnd.uniform(0.6, 1.0) * math.sin(math.radians(a + k))) for k in (0, 120, 240)],
                       "S-CONC-PATT", closed=True)
        if edge:
            d.rect(x0, y0, x1, y1, "S-CONC")

    def hardcore(x0, y0, x1, y1):
        """Broken stone: a grid of corners moved about, each cell drawn a little smaller."""
        nx, ny = round((x1 - x0) / 62), round((y1 - y0) / 50)
        w, h = (x1 - x0) / nx, (y1 - y0) / ny
        at = {}
        for i in range(nx + 1):
            for j in range(ny + 1):
                at[i, j] = (x0 + i * w + (rnd.uniform(-17, 17) if 0 < i < nx else 0),
                            y0 + j * h + (rnd.uniform(-13, 13) if 0 < j < ny else 0))
        for i in range(nx):
            for j in range(ny):
                c = [at[i, j], at[i + 1, j], at[i + 1, j + 1], at[i, j + 1]]
                mx, my = sum(p[0] for p in c) / 4, sum(p[1] for p in c) / 4
                d.poly([(mx + (x - mx) * 0.84, my + (y - my) * 0.8) for x, y in c], "G-FILL", closed=True)
        d.rect(x0, y0, x1, y1, "G-FILL")
    # Ground.
    region([(-900, 0), (-290, 0), (-290, -500), (-350, -500), (-350, -800), (-900, -800)],
           "EARTH", "G-SOIL", 190, "G-SOIL")
    region([(10, -335), (1000, -335), (1000, -800), (450, -800), (450, -500), (10, -500)],
           "EARTH", "G-SOIL", 190, "G-SOIL")
    concrete(-350, -800, 450, -500)
    # The two leaves, the cavity between them.
    region(box(-290, -500, -190, TOP), "BRICK", "A-BRCK-PATT", 260, "A-BRCK")
    region(box(-90, -500, 10, TOP), "ANSI32", "A-BLCK-PATT", 160, "A-BLCK")
    concrete(-190, -500, -90, -75)
    region(box(-165, -75, -90, TOP), "INSUL", "A-INSL", 80, "A-INSL")
    # The floor.
    hardcore(10, -335, 1000, -185)
    concrete(10, -185, 1000, -50)
    region(box(35, -50, 1000, 90), "INSUL", "A-INSL", 100, "A-INSL")
    region(box(35, 90, 1000, FLOOR), "DOTS", "S-CONC-PATT", 160, "S-CONC")
    region(box(10, -50, 35, FLOOR), "INSUL", "A-INSL", 60, "A-INSL")
    # Membranes.
    d.poly([(1000, -188), (12, -188), (12, 150)], "A-MEMB", width=9)
    d.poly([(-290, 150), (-190, 150)], "A-MEMB", width=12)
    d.poly([(-90, 150), (10, 150)], "A-MEMB", width=12)
    d.poly([(-900, 0), (-290, 0)], "G-SOIL", width=10)
    # Break lines.
    d.poly([(-330, TOP), (-180, TOP), (-160, TOP + 45), (-120, TOP - 45), (-100, TOP), (50, TOP)], "A-TTLB")
    d.poly([(1000, 210), (1000, -430), (1045, -450), (955, -490), (1000, -510), (1000, -840)], "A-TTLB")

    left = [((-240, 690), 760, "102.5 FACING BRICK"), ((-128, 480), 560, "75 INSULATION BOARD"),
            ((-240, 156), 360, "DPC 150 ABOVE GROUND")]
    for tip, y, label in left:
        d.leader(tip, (-420, y), T, D)
        d.text((-440, y - 14), 38, label, T, just=2)
    right = [((-40, 700), 700, "100 CONCRETE BLOCK"), ((560, 125), 500, "75 SCREED"),
             ((640, 20), 380, "140 FLOOR INSULATION"), ((720, -120), 130, "135 CONCRETE SLAB"),
             ((800, -188), 0, "DAMP-PROOF MEMBRANE"), ((880, -270), -130, "150 HARDCORE"),
             ((300, -650), -650, "800 x 300 FOOTING, C25/30")]
    for tip, y, label in right:
        d.leader(tip, (1130, y), T, D)
        d.text((1150, y - 14), 38, label, T)

    d.dim((-350, -800), (450, -800), (50, -910), "A-ANNO-DIMS", D)
    for y0, y1, x in ((-800, -500, -990), (-500, 0, -990), (-800, 0, -1100)):
        d.dim((-900, y0), (-900, y1), (x, (y0 + y1) / 2), "A-ANNO-DIMS", D, vertical=True)

    def level(x, y, label):
        tri = [(x, y), (x - 24, y + 40), (x + 24, y + 40)]
        solid(d, tri, T)
        d.line((x - 24, y), (x + 40, y), T)
        d.text((x + 40, y + 12), 38, label, T)

    level(-800, 6, "GL  +0.000")
    level(230, FLOOR, "FFL  +0.165")

    d.rect(-1250, -1330, 2050, 980, "A-TTLB")
    d.text((-1200, -1200), 56, "EXTERNAL WALL AT STRIP FOOTING", T)
    d.text((-1200, -1285), 38, "SCALE 1:10", T)
    title_block(d, 2050, -1330, 7.2, ("WALL SECTION", "CAVITY WALL, GROUND FLOOR AND FOOTING",
                                    (("DRAWING NO.", "A-501"), ("SCALE", "1:10"), ("SHEET", "1 OF 1"),
                                     ("PROJECT", "TWO-BEDROOM HOUSE"), ("SIZE", "A3"), ("REVISION", "C"))),
                "A-TTLB", T)
    d.save(path)


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    bearing_housing(os.path.join(out, "bearing-housing.dxf"))
    house(os.path.join(out, "house.dxf"))
    wall_section(os.path.join(out, "wall-section.dxf"))
    print(f"drawings written to {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
