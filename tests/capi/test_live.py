# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Pranay Kiran
"""musacad.connect() of bindings/python/musacad.py against a server over a drawing file."""

import math
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..", "..")
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "bindings", "python"))
import musacad  # noqa: E402
from live_server import Server  # noqa: E402


@unittest.skipUnless(os.environ.get("MUSACAD_LIVE_TEST_SERVER"), "no test server")
class LiveDrawing(unittest.TestCase):
    def test_a_plate(self):
        with Server() as server, musacad.connect() as d:
            self.assertEqual(d.mode, "file")
            d.add_layer("CUT", 0xFF0000)
            d.layer = "CUT"
            outline = d.polyline([(0, 0), (100, 0), (100, 60), (0, 60)], closed=True)
            hole = d.circle((50, 30), 12)
            self.assertAlmostEqual(outline.length, 320)
            self.assertEqual((hole.layer, hole.type, hole.radius), ("CUT", "circle", 12))
            hole.move(10, 0).rotate(math.pi / 2, about=(0, 0))
            self.assertAlmostEqual(hole.center[1], 60)
            self.assertEqual(len(d), 2)
            self.assertIn("CUT", d.layers)
            wider = outline.offset(-5)
            self.assertAlmostEqual(wider.bounds[0], -5)
            self.assertEqual(d.linear_dimension((0, 0), (100, 0), (50, -20)).measurement, 100)
            hole.delete()
            self.assertEqual([e.type for e in d].count("circle"), 0)
            self.assertEqual(server.endpoint, musacad.instances()[0]["endpoint"])

    def test_an_object_follows_its_changes(self):
        with Server(), musacad.connect() as d:
            line = d.line((0, 0), (10, 0))
            first = line.id
            line.move(0, 5)
            self.assertNotEqual(line.id, first)
            self.assertEqual(line.start, (0, 5))
            self.assertEqual(d.get(line.id).end, (10, 5))
            self.assertIsNone(d.get(first))

    def test_a_transaction_is_one_request(self):
        with Server(), musacad.connect() as d:
            with d.transaction():
                a = d.circle((0, 0), 1)
                b = d.circle((5, 0), 2)
                a.move(1, 1)
                with self.assertRaises(musacad.MusaCadError):
                    a.radius  # not in the drawing yet
            self.assertEqual(len(d), 2)
            self.assertEqual(a.center, (1, 1))
            self.assertEqual(b.radius, 2)

    def test_a_transaction_that_fails_changes_nothing(self):
        with Server(), musacad.connect() as d:
            d.circle((0, 0), 1)
            with self.assertRaises(musacad.MusaCadError) as raised:
                with d.transaction():
                    d.circle((9, 9), 1)
                    d.layer = "NOPE"
                    d.line((0, 0), (1, 1))
            self.assertEqual(raised.exception.kind, "bad_op")
            self.assertIn("NOPE", str(raised.exception))
            self.assertEqual(len(d), 1)
            with self.assertRaises(musacad.MusaCadError):
                with d.transaction():
                    d.circle((9, 9), 1)
                    raise musacad.MusaCadError("stop")
            self.assertEqual(len(d), 1)

    def test_blocks_and_attributes(self):
        with Server(), musacad.connect() as d:
            with d.transaction():
                d.block("TAG", [d.circle((0, 0), 8), d.attribute_definition((-5, -1.5), "NO")])
                ref = d.insert("TAG", (10, 20), attributes={"NO": "A7"})
            self.assertEqual(d.blocks, ["TAG"])
            self.assertEqual(ref.text, "TAG")
            self.assertEqual(ref["NO"], "A7")
            ref["NO"] = "B9"
            self.assertEqual(d.get(ref.id).attributes, {"NO": "B9"})

    def test_what_a_file_cannot_do(self):
        with Server(), musacad.connect() as d:
            for call in (lambda: d.run("ZOOM E"), lambda: d.selection, d.zoom_extents):
                with self.assertRaises(musacad.MusaCadError) as raised:
                    call()
                self.assertEqual(raised.exception.kind, "unavailable")

    def test_read_only(self):
        with Server(read_only=True), musacad.connect() as d:
            self.assertFalse(d.can_change)
            self.assertEqual(len(d), 0)
            with self.assertRaises(musacad.MusaCadError) as raised:
                d.circle((0, 0), 1)
            self.assertEqual(raised.exception.kind, "read_only")

    def test_save_and_iterate_a_file(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "plate.musa")
            with Server() as server, musacad.connect() as d:
                d.polyline([(0, 0), (10, 0), (10, 5)], bulges=[0, 1, 0])
                d.text((1, 1), "Plate", height=3)
                self.assertIsNone(d.path)
                d.save(path)
                self.assertEqual(d.path, path)
                self.assertEqual(sorted(e.type for e in d), ["polyline", "text"])
            with Server(path), musacad.connect() as again:
                kinds = {e.type: e for e in again}
                self.assertEqual(kinds["text"].text, "Plate")
                self.assertEqual(kinds["polyline"].bulges, [0, 1, 0])
                self.assertEqual(again.check()["problems"], [])

    def test_a_big_drawing_is_read_in_pages(self):
        with Server(), musacad.connect() as d:
            with d.transaction():
                for i in range(2500):
                    d.point((i, 0))
            self.assertEqual(len(d), 2500)
            self.assertEqual(len(list(d)), 2500)
            self.assertEqual(len(d.objects(window=(10, -1, 19, 1))), 10)

    def test_no_musa_cad_running(self):
        old = os.environ.get("XDG_RUNTIME_DIR")
        with tempfile.TemporaryDirectory() as empty:
            os.environ["XDG_RUNTIME_DIR"] = empty
            try:
                with self.assertRaises(musacad.MusaCadError) as raised:
                    musacad.connect()
            finally:
                if old is None:
                    del os.environ["XDG_RUNTIME_DIR"]
                else:
                    os.environ["XDG_RUNTIME_DIR"] = old
        self.assertIn("Options", str(raised.exception))

    def test_a_folder_of_another_user_or_open_to_others_is_not_trusted(self):
        with Server() as server:
            os.chmod(server.folder, 0o755)
            self.assertEqual(musacad.instances(), [])
            os.chmod(server.folder, 0o700)
            self.assertEqual(len(musacad.instances()), 1)




class WithoutTheLibrary(unittest.TestCase):
    def test_connect_needs_no_library(self):
        code = ("import os, sys; sys.path.insert(0, %r); import musacad; "
                "print(callable(musacad.connect)); "
                "\ntry:\n musacad.Drawing()\nexcept ImportError: print('needs it')" % os.path.join(ROOT, "bindings", "python"))
        env = dict(os.environ, MUSACAD_LIBRARY=os.path.join(HERE, "no-such-library"))
        out = subprocess.run([sys.executable, "-I", "-c", code], env=env, capture_output=True, text=True, check=True).stdout
        self.assertEqual(out.split(), ["True", "needs", "it"])


if __name__ == "__main__":
    unittest.main()
