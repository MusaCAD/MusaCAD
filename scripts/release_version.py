#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Pranay Kiran
"""Read the source version and reject packages labelled for another release."""

import argparse
import os
from pathlib import Path
import re
import sys


def release_version(source: str, requested: str = "") -> str:
    match = re.search(r"project\(\s*MusaCAD\s+VERSION\s+(\d+\.\d+\.\d+)(?=\s|\))", source)
    if not match:
        raise ValueError("Cannot find the MusaCAD project version in CMakeLists.txt.")
    version = match.group(1)
    if requested and requested != version:
        raise ValueError(f"Requested version {requested!r} does not match source version {version}.")
    return version


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version", nargs="?", default="", help="Expected package version; blank uses the source version")
    parser.add_argument("--github-output", action="store_true", help="Validate the workflow tag/input and write its version output")
    args = parser.parse_args()
    try:
        requested = args.version
        if args.github_output:
            requested = os.environ.get("INPUT_VERSION", "")
            if os.environ.get("GITHUB_EVENT_NAME") == "push":
                tag = os.environ.get("GITHUB_REF_NAME", "")
                if not re.fullmatch(r"v\d+\.\d+\.\d+", tag):
                    raise ValueError(f"Expected a release tag vX.Y.Z, got {tag!r}.")
                requested = tag[1:]
        source = Path(__file__).resolve().parents[1] / "CMakeLists.txt"
        version = release_version(source.read_text(encoding="utf-8"), requested)
        if args.github_output:
            with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as output:
                output.write(f"version={version}\n")
        print(version)
    except (OSError, ValueError, KeyError) as error:
        print(f"Version check failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
