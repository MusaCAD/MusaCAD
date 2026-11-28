# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Pranay Kiran
"""Run with python3 -B tests/test_release_version.py."""

import importlib.util
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts/release_version.py"
spec = importlib.util.spec_from_file_location("release_version", SCRIPT)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class ReleaseVersionTests(unittest.TestCase):
    def test_source_and_explicit_versions(self):
        source = "project(MusaCAD\n    VERSION 0.10.0\n    LANGUAGES CXX)"
        self.assertEqual(module.release_version(source), "0.10.0")
        self.assertEqual(module.release_version(source, "0.10.0"), "0.10.0")
        for invalid in ("0.1.0", "v0.10.0", "0.10.0\nother=value"):
            with self.assertRaises(ValueError):
                module.release_version(source, invalid)
        with self.assertRaises(ValueError):
            module.release_version("project(Other VERSION 0.10.0)")

    @unittest.skipIf(os.name == "nt", "Local packaging scripts run on Linux and macOS")
    def test_packaging_rejects_wrong_version_before_building(self):
        for script, arguments in (
            ("packaging/linux/build_appimage.sh", ["0.0.0"]),
            ("packaging/flatpak/build_flatpak.sh", ["0.0.0"]),
            ("packaging/macos/build_app.sh", ["0.0.0", "unused-binary"]),
            ("scripts/release.sh", ["0.0.0"]),
        ):
            result = subprocess.run(["bash", str(ROOT / script), *arguments], cwd=ROOT,
                                    capture_output=True, text=True, timeout=10)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("does not match source version", result.stderr)

    def test_workflow_output_and_rejected_tags(self):
        version = module.release_version((ROOT / "CMakeLists.txt").read_text())
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "github-output"
            env = dict(os.environ, GITHUB_OUTPUT=str(output), INPUT_VERSION="", GITHUB_EVENT_NAME="workflow_dispatch")
            run = lambda: subprocess.run([sys.executable, str(SCRIPT), "--github-output"], env=env, capture_output=True, text=True)
            self.assertEqual(run().returncode, 0)
            self.assertEqual(output.read_text(), f"version={version}\n")
            env.update(GITHUB_EVENT_NAME="push", GITHUB_REF_NAME=f"v{version}")
            self.assertEqual(run().returncode, 0)
            before = output.read_text()
            for tag in ("v0.0.0", "vnext", "main", f"v{version}\nother=value"):
                env["GITHUB_REF_NAME"] = tag
                self.assertNotEqual(run().returncode, 0)
                self.assertEqual(output.read_text(), before)
            env.update(GITHUB_EVENT_NAME="workflow_dispatch", INPUT_VERSION="0.0.0")
            self.assertNotEqual(run().returncode, 0)


if __name__ == "__main__":
    unittest.main()
