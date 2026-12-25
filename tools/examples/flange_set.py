#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Pranay Kiran
# This example is also yours under CC0: copy it into your own work without credit.
"""Write a drawing sheet for every flange in a table.

    python3 flange_set.py sheets

Add a row or change a number below and run it again. Then check and print them all with
Musa CAD (no window opens):

    for f in sheets/*.musa; do
        musacad --check "$f"
        musacad --plot "$f" "${f%.musa}.pdf" --paper A4 --landscape --fit --monochrome
    done
"""
import math
import os
import sys

# Name, outer diameter, bore, bolt circle, hole diameter, number of holes, thickness (mm).
FLANGES = [
    ("FL-025", 115, 34.5, 85, 14, 4, 16),
    ("FL-050", 165, 61.5, 125, 18, 4, 18),
    ("FL-080", 200, 90.5, 160, 18, 8, 20),
    ("FL-100", 220, 116, 180, 18, 8, 20),
]
MATERIAL, DENSITY = "S235JR", 7.85  # g/cm3

SCALE = 2  # 1:2 on A4. The part is drawn full size and the sheet around it is made larger.
PART, HATCHING, CENTRE, NOTES, SHEET = range(5)
HEADER = """MUSACAD 14
UNITS mm
CURRENT 0
LTSCALE 1
LAYER 255 255 255 0 50 1 0 0 0
LAYER 120 140 175 0 13 1 0 0 HATCHING
LAYER 235 105 95 2 18 1 0 0 CENTRE
LAYER 95 205 190 0 18 1 0 0 NOTES
LAYER 150 156 172 0 35 1 0 0 SHEET
DIMSTYLE 7 5 0 2 3 1 1 25 1 0 0 0 1 0 0 0 1 0 0 0 1 0 0 0 Standard"""


class Sheet:
    """Collects the records of one .musa file. Every length is in millimetres of the part."""

    def __init__(self):
        self.records = [HEADER]

    def add(self, record, layer, *lines):
        # The last seven numbers: the layer, then colour, linetype and lineweight from it.
        self.records.append(f"{record} {layer} 7 255 255 255 0 25")
        self.records.extend(lines)

    def line(self, a, b, layer=PART):
        self.add(f"LINE {a[0]:g} {a[1]:g} {b[0]:g} {b[1]:g}", layer)

    def circle(self, c, diameter, layer=PART):
        self.add(f"CIRCLE {c[0]:g} {c[1]:g} {diameter / 2:g}", layer)

    def rect(self, a, b, layer=PART):
        self.add(f"POLYLINE 1 4 {a[0]:g} {a[1]:g} {b[0]:g} {a[1]:g} {b[0]:g} {b[1]:g} {a[0]:g} {b[1]:g}", layer)

    def text(self, p, height, words, layer=NOTES, align=0):
        self.add(f"TEXT {p[0]:g} {p[1]:g} {height * SCALE:g} 0 {align}", layer, words, "")

    def fill(self, points, pattern, layer, scale=1.0):
        loop = " ".join(f"{x:g} {y:g}" for x, y in points)
        self.add(f"HATCH 1 {len(points)} {loop} {scale:g} 0 0 0", layer, pattern)

    def dimension(self, a, b, at, prefix=""):
        # Musa CAD measures the number from the two points.
        self.records.append(f"DIM 0 {a[0]:g} {a[1]:g} {b[0]:g} {b[1]:g} {at[0]:g} {at[1]:g} 0 "
                            f"{NOTES} 7 255 255 255 0 25" + " 0" * 18)
        self.records += [prefix, ""]

    def leader(self, tip, knee, words):
        self.add(f"LEADER {tip[0]:g} {tip[1]:g} {knee[0]:g} {knee[1]:g} {3.5 * SCALE:g} 0", NOTES, words, "")


def flange(name, outer, bore, bolt_circle, hole, count, thickness):
    s = Sheet()

    def at(x, y):  # a point on the A4 sheet
        return x * SCALE, y * SCALE

    # Front view.
    cx, cy = at(82, 122)
    s.circle((cx, cy), outer)
    s.circle((cx, cy), bore)
    s.circle((cx, cy), bolt_circle, CENTRE)
    for i in range(count):
        a = math.pi / 2 + 2 * math.pi * i / count
        s.circle((cx + bolt_circle / 2 * math.cos(a), cy + bolt_circle / 2 * math.sin(a)), hole)
    reach = outer / 2 + 5 * SCALE
    s.line((cx - reach, cy), (cx + reach, cy), CENTRE)
    s.line((cx, cy - reach), (cx, cy + reach), CENTRE)
    for side in (1, -1):  # the cutting plane of section A-A
        y = cy + side * (reach + 3 * SCALE)
        s.line((cx, y - side * 3 * SCALE), (cx, y))
        s.line((cx, y), (cx + 6 * SCALE, y))
        tip = cx + 10 * SCALE
        s.fill([(tip, y), (tip - 4 * SCALE, y + 1.3 * SCALE), (tip - 4 * SCALE, y - 1.3 * SCALE)], "SOLID", PART)
        s.text((tip + 2 * SCALE, y - 2.5 * SCALE), 5, "A")

    # Section A-A, cut through two holes.
    x0 = at(196, 0)[0]
    x1 = x0 + thickness
    edges = [bore / 2, bolt_circle / 2 - hole / 2, bolt_circle / 2 + hole / 2, outer / 2]
    for side in (1, -1):
        y = [cy + side * e for e in edges]
        for low, high in ((y[0], y[1]), (y[2], y[3])):
            s.fill([(x0, low), (x1, low), (x1, high), (x0, high)], "ANSI31", HATCHING, 36)
        s.line((x0 - 3 * SCALE, cy + side * bolt_circle / 2), (x1 + 3 * SCALE, cy + side * bolt_circle / 2), CENTRE)
    s.rect((x0, cy - outer / 2), (x1, cy + outer / 2))
    for e in edges[:3]:
        s.line((x0, cy + e), (x1, cy + e))
        s.line((x0, cy - e), (x1, cy - e))
    s.line((x0 - 6 * SCALE, cy), (x1 + 6 * SCALE, cy), CENTRE)

    # Dimensions and notes.
    def across(diameter, x, line_x):
        s.dimension((x, cy - diameter / 2), (x, cy + diameter / 2), (line_x, cy), "%%c")

    across(outer, x0, x0 - 24 * SCALE)
    across(bolt_circle, x0, x0 - 13 * SCALE)
    across(bore, x1, x1 + 14 * SCALE)
    s.dimension((x0, cy + outer / 2), (x1, cy + outer / 2), ((x0 + x1) / 2, cy + outer / 2 + 9 * SCALE))
    a = -math.pi / 6
    s.leader((cx + hole / 2 * math.cos(a), cy - bolt_circle / 2 + hole / 2 * math.sin(a)),
             (cx + 30 * SCALE, cy - outer / 2 - 13 * SCALE), f"{count} x %%c{hole:g} THRU")
    s.text((x0 - 8 * SCALE, cy - outer / 2 - 15 * SCALE), 4.5, "SECTION A-A")
    for i, words in enumerate(("DIMENSIONS IN MILLIMETRES", "TOLERANCES ISO 2768-m", "REMOVE BURRS")):
        s.text(at(14, 28 - 7 * i), 3.5, words)

    # The frame and the title block, with the mass worked out from the numbers above.
    area = math.pi / 4 * (outer**2 - bore**2 - count * hole**2)
    mass = area * thickness / 1000 * DENSITY / 1000
    s.rect(at(8, 8), at(289, 202), SHEET)
    s.rect(at(149, 8), at(289, 38), SHEET)
    s.line(at(149, 23), at(289, 23), SHEET)
    s.text(at(153, 27.5), 6, f"PLATE FLANGE {name}")
    for i, (label, value) in enumerate((("MATERIAL", MATERIAL), ("MASS", f"{mass:.2f} kg"),
                                        ("SCALE", f"1:{SCALE}"), ("SIZE", "A4"))):
        x = 149 + 35 * i
        if i:
            s.line(at(x, 8), at(x, 23), SHEET)
        s.text(at(x + 4, 18), 2.5, label)
        s.text(at(x + 4, 11), 4.5, value)
    return "\n".join(s.records + ["END"]) + "\n"


def main():
    folder = sys.argv[1] if len(sys.argv) > 1 else "sheets"
    os.makedirs(folder, exist_ok=True)
    for row in FLANGES:
        path = os.path.join(folder, f"{row[0]}.musa")
        with open(path, "w", encoding="utf-8") as f:
            f.write(flange(*row))
        print(f"wrote {path}")


if __name__ == "__main__":
    main()
