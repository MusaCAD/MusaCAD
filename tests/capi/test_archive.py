# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Pranay Kiran
"""The packed library as someone who downloads it has it: unpacked in a folder of its own, with
nothing set up, `import musacad` finds the library and saves a drawing.

    tests/capi/test_archive.py musacad-library-<version>-<platform>.tar.gz
"""

import os
import shutil
import subprocess
import sys
import tempfile

USE = """
import os, sys
import musacad

root, version = sys.argv[1:]
library = os.path.realpath(musacad._lib._name)
assert os.path.dirname(library) == os.path.join(root, "lib"), "loaded " + library
assert os.path.realpath(musacad.__file__).startswith(os.path.join(root, "python")), musacad.__file__
found = musacad.version()
assert found == version, "version " + str(found)
for name in ("plate.musa", "plate.dxf"):
    with musacad.Drawing() as d:
        d.polyline([(0, 0), (100, 0), (100, 60), (0, 60)], closed=True)
        d.save(name)
    with musacad.Drawing(name) as again:
        assert [round(e.length, 6) for e in again] == [320.0], name
print("ok:", library, found)
"""


def main():
    if len(sys.argv) != 2:
        sys.exit("Give one archive: " + " ".join(sys.argv[1:]))
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        folder = os.path.realpath(folder)
        shutil.unpack_archive(sys.argv[1], folder)
        (name,) = os.listdir(folder)
        root = os.path.join(folder, name)
        for part in ("include/musacad.h", "C-API.md", "LICENSE"):
            if not os.path.exists(os.path.join(root, part)):
                sys.exit(part + " is missing from the archive")
        env = {k: v for k, v in os.environ.items()
               if k not in ("MUSACAD_LIBRARY", "LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH")}
        env["PYTHONPATH"] = os.path.join(root, "python")
        env["PYTHONDONTWRITEBYTECODE"] = "1"
        work = os.path.join(folder, "work")
        os.mkdir(work)
        version = name.split("-")[2]
        code = subprocess.run([sys.executable, "-c", USE, root, version], cwd=work, env=env).returncode
    sys.exit(code)


if __name__ == "__main__":
    main()
