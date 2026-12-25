#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Pranay Kiran
#
# Regenerate the pictures in assets/screenshots: the README, the website, the wiki and
# Flathub use them.
#
#   tools/screenshots/capture.sh [path/to/musacad_app]
#
# *.png          the window at 1280 x 800
# store/*.png    the window at 1000 x 700, the largest Flathub's guidelines ask for
# sheets/*.png   drawings plotted to PDF and turned into pictures with Poppler
#
# All windows are drawn at double resolution. The drawings come from make_drawings.py and
# tools/examples/flange_set.py. Each window picture is made by the app itself
# (MUSACAD_LISTING_SHOT): the window's own widgets and the viewport's own OpenGL frame,
# composed in the app -- never a screen grab, so nothing the desktop draws over the window
# (a volume or brightness OSD, a notification, the pointer) can get into it.
#
# Runs on a virtual display (xvfb-run) with Mesa's software OpenGL, so the pictures are the
# same on every computer, and with settings of its own. Needs a release build (the default
# is build/release/bin/musacad_app) and pdftoppm.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-$root/build/release/bin/musacad_app}
out=$root/assets/screenshots

if [ ! -x "$app" ]; then
    echo "capture.sh: no app at $app (build the release preset, or pass its path)" >&2
    exit 1
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT INT TERM
python3 "$here/make_drawings.py" "$work"
python3 "$root/tools/examples/flange_set.py" "$work/flanges"
mkdir -p "$out/store" "$out/sheets" "$work/config"

window() { # kind size out.png
    XDG_CONFIG_HOME="$work/config" QT_QPA_PLATFORM=xcb QT_SCALE_FACTOR=2 LIBGL_ALWAYS_SOFTWARE=1 \
        MUSACAD_LISTING_SHOT="$1|$work|$3|$2" \
        xvfb-run -a -s "-screen 0 2600x1700x24" "$app" | grep '^\[listing_shot\].*saved' || {
        echo "capture.sh: $3 failed" >&2
        exit 1
    }
}
for shot in 0:overview 1:architectural-plan 2:mechanical-detail 3:hatch-section \
    4:command-entry 5:dynamic-input; do
    window "${shot%%:*}" 1280x800 "$out/${shot#*:}.png"
    window "${shot%%:*}" 1000x700 "$out/store/${shot#*:}.png"
done

sheet() { # drawing paper name
    "$app" --plot "$1" "$work/$3.pdf" --paper "$2" --landscape --fit --monochrome
    pdftoppm -png -gray -singlefile -scale-to-x 1754 -scale-to-y -1 "$work/$3.pdf" "$out/sheets/$3"
}
for name in bearing-housing house wall-section; do
    sheet "$work/$name.dxf" A3 "$name"
done
for f in "$work"/flanges/*.musa; do
    sheet "$f" A4 "$(basename "$f" .musa | tr 'A-Z' 'a-z')"
done
