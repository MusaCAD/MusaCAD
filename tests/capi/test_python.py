# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Pranay Kiran
"""bindings/python/musacad.py against the library at MUSACAD_LIBRARY."""

import math
import os
import re
import sys
import tempfile
import unittest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
sys.path.insert(0, os.path.join(ROOT, "bindings", "python"))
import musacad  # noqa: E402


class PythonModule(unittest.TestCase):
    def test_every_function_of_the_header_is_declared(self):
        with open(os.path.join(ROOT, "include", "musacad.h"), encoding="utf-8") as f:
            header = set(re.findall(r"\b(mc_[a-z_]+)\(", re.sub(r"/\*.*?\*/", "", f.read(), flags=re.S)))
        self.assertEqual(header, set(musacad._FUNCTIONS))

    def test_a_plate(self):
        with tempfile.TemporaryDirectory() as folder, musacad.Drawing() as d:
            d.add_layer("CUT", 0xFF0000)
            d.layer = "CUT"
            outline = d.polyline([(0, 0), (100, 0), (100, 60), (0, 60)], closed=True)
            hole = d.circle((50, 30), 12)
            wider = outline.offset(-5)
            self.assertAlmostEqual(outline.length, 320)
            self.assertAlmostEqual(wider.bounds[0], -5)
            hole.move(10, 0).rotate(math.pi / 2, about=(0, 0))
            self.assertAlmostEqual(hole.center[1], 60)
            self.assertEqual((hole.layer, hole.color, hole.type), ("CUT", musacad.BY_LAYER, "circle"))
            self.assertEqual(d.linear_dimension((0, 0), (100, 0), (50, -20)).measurement, 100)
            for name, dxf in (("plate.musa", None), ("plate.dxf", None), ("old.dxf", "R12")):
                path = os.path.join(folder, name)
                d.save(path, dxf)
                with musacad.Drawing(path) as again:
                    self.assertIn("CUT", again.layers)
                    self.assertIn(outline.points, [e.points for e in again if e.type == "polyline"])

    def test_join_trim_and_errors(self):
        d = musacad.Drawing()
        joined = d.join([d.line((0, 0), (10, 0)), d.line((10, 10), (10, 0)), d.line((0, 0), (10, 10))])
        self.assertTrue(joined.closed)
        line, edge = d.line((100, 0), (200, 0)), d.line((150, -5), (150, 5))
        left = line.trim((110, 0), [edge])
        self.assertEqual([p.points for p in left], [[(150, 0), (200, 0)]])
        with self.assertRaisesRegex(musacad.MusaCadError, "no such object"):
            line.length
        with self.assertRaises(musacad.MusaCadError):
            musacad.Drawing("/no/such/file.dxf")
        with self.assertRaises(musacad.MusaCadError):
            d.circle((0, 0), -1)

    def test_blocks_and_the_text_check(self):
        d = musacad.Drawing()
        d.block("TAG", [d.circle((0, 0), 5), d.attribute_definition((-3, -1), "NO", "1")])
        ref = d.insert("TAG", (50, 50), scale=2, attributes={"NO": "17"})
        self.assertEqual((ref["no"], ref.text, ref.scale_factors, d.blocks), ("17", "TAG", (2, 2), ["TAG"]))
        self.assertEqual(d.check()["problems"], [])
        ref["NO"] = "Größe"
        self.assertEqual(ref["NO"], "Größe")
        ref.delete()
        d.text((0, 0), "WIDTH", 5)
        d.text((1, 1), "HEIGHT", 5)
        self.assertEqual(len(d.check()["problems"]), 1)


if __name__ == "__main__":
    unittest.main()
