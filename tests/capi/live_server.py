# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Pranay Kiran
"""A live_test_server (tests/live_test_server.cpp) for the Python tests: a drawing file served on a
socket in a runtime folder of its own."""

import os
import subprocess
import tempfile


class Server:
    def __init__(self, drawing=None, read_only=False):
        self.runtime = tempfile.mkdtemp(prefix="musacad-live-")  # made with rights for the user only
        self.folder = os.path.join(self.runtime, "musacad")
        command = [os.environ["MUSACAD_LIVE_TEST_SERVER"], self.folder]
        if read_only:
            command.append("--read-only")
        if drawing:
            command.append(drawing)
        self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.endpoint = self.process.stdout.readline().strip()
        if not self.endpoint:
            raise RuntimeError("the test server did not start")
        self._old = os.environ.get("XDG_RUNTIME_DIR")
        os.environ["XDG_RUNTIME_DIR"] = self.runtime

    def stop(self):
        if self._old is None:
            os.environ.pop("XDG_RUNTIME_DIR", None)
        else:
            os.environ["XDG_RUNTIME_DIR"] = self._old
        self.process.stdin.close()
        self.process.wait(timeout=10)
        self.process.stdout.close()
        import shutil
        shutil.rmtree(self.runtime, ignore_errors=True)

    def __enter__(self):
        return self

    def __exit__(self, *unused):
        self.stop()
