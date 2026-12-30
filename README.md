<p align="center">
  <img src="assets/branding/musacad_logo.svg" alt="Musa CAD logo" width="140" height="140">
</p>

# Musa CAD

**[Documentation & tutorials](https://wiki.musacad.org/)** ·
[Download](https://github.com/MusaCAD/MusaCAD/releases/latest) ·
[Report an issue](https://github.com/MusaCAD/MusaCAD/issues)

**Free and open-source 2D CAD. Draw it yourself, or let your AI tool or script draft it.**

Draw with the AutoCAD commands, ribbon and shortcuts you already know. Or have an AI
coding tool or a script write the drawing, and Musa CAD checks it and plots it to PDF
without opening a window. It runs on Linux, Windows and macOS on Apple silicon.

<p align="center">
  <a href="assets/screenshots/overview.png"><img src="assets/screenshots/overview.png" alt="The Musa CAD window: the ribbon, three drawings in tabs, the floor plan of a two-bedroom house with an outside wall selected, and the Properties palette showing its layer" width="100%"></a>
</p>

[![I did my own AutoCAD](https://idmo.app/badge/musa-cad)](https://idmo.app/p/musa-cad)

## Why Musa CAD

- **Works with AI tools.** A drawing is a plain text file, so an AI coding tool can write
  one, or write a script that makes many. Musa CAD then names every overlap and misplaced
  text, so the tool can fix its own work. You review the sheet.
- **Runs without a window.** `--check` and `--plot` work in scripts, scheduled jobs and CI,
  with JSON reports and exit codes. No display and no license server.
- **Familiar to draw in.** `L` draws a line, `TR` trims, F8 is ortho. Object snaps, Dynamic
  Input, layers, blocks, dimensions, hatches, tables, layouts and geometric tolerances.
- **Free and open source.** LGPL, no account, no telemetry. Your drawings stay on your
  computer.
- **Stable and fast.** About 1,500 automated tests, automatic saves with recovery after a
  crash, and a multi-threaded, GPU-accelerated viewport that stays smooth in large drawings.
- **Opens your files.** DXF is built in. DWG works through a free external converter.

## From a request to checked sheets

[flange_set.py](tools/examples/flange_set.py) is the kind of script an AI tool or a person
writes: a table of parts at the top, one drawing sheet per row. It uses only Python's
standard library. Run it from the repository (see [`musacad` in a terminal](#musacad-in-a-terminal)):

```sh
python3 tools/examples/flange_set.py sheets
musacad --check sheets/FL-080.musa
musacad --plot sheets/FL-080.musa FL-080.pdf --paper A4 --landscape --fit --monochrome
```

<p align="center">
  <img src="assets/screenshots/sheets/fl-025.png" alt="Plotted sheet of flange FL-025: four holes, section A-A, dimensions and a title block with the mass" width="49%">
  <img src="assets/screenshots/sheets/fl-050.png" alt="Plotted sheet of flange FL-050: four holes, section A-A, dimensions and a title block with the mass" width="49%">
  <img src="assets/screenshots/sheets/fl-080.png" alt="Plotted sheet of flange FL-080: eight holes, section A-A, dimensions and a title block with the mass" width="49%">
  <img src="assets/screenshots/sheets/fl-100.png" alt="Plotted sheet of flange FL-100: eight holes, section A-A, dimensions and a title block with the mass" width="49%">
  <br><em>Four sheets from one table, plotted by Musa CAD. Change a number, run it again, and the drawings follow.</em>
</p>

When something is wrong, the check says what and where:

```text
overlap: TEXT "SECTION A-A" (layer NOTES, at 232.78,118) and LEADER "8 x ⌀18 THRU" (layer NOTES, at 226.6066667,118)
20 texts checked, 1 problem
```

Both commands also read DXF files. To edit a drawing by hand, run
`musacad sheets/FL-080.musa`. On Windows, use the installed `musacad.exe` console launcher
from scripts. For AppImage and Flatpak commands, see the
[command-line guide](https://wiki.musacad.org/scripting/command-line/). A smaller first
example is [flange.py](tools/examples/flange.py).

Use this workflow for parts from a spreadsheet, drawing variants, title blocks from
project data, or a folder of review PDFs. The [fabrication pipeline](https://github.com/MusaCAD/fabrication_pipeline)
is a larger example that turns FreeCAD models into 2D drawing sheets with Musa CAD.

**Automation does not require a built-in scripting language.** Musa CAD uses files and
command-line processes for this workflow. It does not run AutoLISP, VBA or AutoCAD
plug-ins; existing routines need to be adapted. There is no remote-control API for the
running drawing window.

`--check` reports text overlaps, text outside the drawing frame and missing glyphs;
`--lines` adds text/line crossing checks. A clean report is not an engineering review.
Review the plotted sheet and verify dimensions, tolerances and design decisions before use.

- [Drawings from code](https://wiki.musacad.org/scripting/drawings-from-code/) — the file records and a worked Python example.
- [Command-line reference](https://wiki.musacad.org/scripting/command-line/) — options, exit codes, batch plotting and CI recipes.
- [AI workflows](https://wiki.musacad.org/scripting/ai-workflows/) — generate, check, plot, inspect and revise.
- [Documentation for AI tools](https://wiki.musacad.org/llms.txt) — a plain-text guide to the wiki.

## Documentation

The **[Musa CAD wiki](https://wiki.musacad.org/)** is the user guide and reference.

- **Start drawing:** [Installation and first steps](https://wiki.musacad.org/get-started/),
  [your first drawing](https://wiki.musacad.org/get-started/first-drawing/),
  or [coming from AutoCAD](https://wiki.musacad.org/get-started/coming-from-autocad/).
- **Learn the tools:** [User manual](https://wiki.musacad.org/user-manual/),
  [Dynamic Input](https://wiki.musacad.org/user-manual/dynamic-input/),
  and [command reference](https://wiki.musacad.org/reference/).
- **Find help:** [Keyboard shortcuts](https://wiki.musacad.org/reference/keyboard-shortcuts/)
  and [troubleshooting](https://wiki.musacad.org/troubleshooting/).
- **Use it from your program:** [The library with a C API and a Python module](docs/C-API.md)
  reads, makes and changes drawings without a window.
  [Working on the open drawing](docs/LIVE.md) lets a Python script or an AI tool (MCP) read and draw
  in the drawing that is open in Musa CAD.
- **Work on Musa CAD:** [Developer guide](https://wiki.musacad.org/developer/),
  [repository documentation](docs/README.md), and [open issues](https://github.com/MusaCAD/MusaCAD/issues).

---

## Screenshots

<p align="center">
  <a href="assets/screenshots/mechanical-detail.png"><img src="assets/screenshots/mechanical-detail.png" alt="A bearing housing in Musa CAD: front view, hatched section A-A, dimensions with fits, geometric tolerances, notes and a title block" width="100%"></a>
  <br><em>A bearing housing: section, fits, geometric tolerances and a title block.</em>
</p>

<p align="center">
  <a href="assets/screenshots/sheets/bearing-housing.png"><img src="assets/screenshots/sheets/bearing-housing.png" alt="The bearing housing plotted in black on an A3 sheet" width="49%"></a>
  <a href="assets/screenshots/sheets/house.png"><img src="assets/screenshots/sheets/house.png" alt="The floor plan of a two-bedroom house plotted in black on an A3 sheet" width="49%"></a>
  <br><em>Plotted to A3 PDF.</em>
</p>

<p align="center">
  <a href="assets/screenshots/hatch-section.png"><img src="assets/screenshots/hatch-section.png" alt="The Hatch Editor tab open over a section of a cavity wall on its footing, with each material labelled" width="100%"></a>
  <br><em>A wall section, with the Hatch Editor open for the blockwork.</em>
</p>

<p align="center">
  <a href="assets/screenshots/command-entry.png"><img src="assets/screenshots/command-entry.png" alt="REC typed at the cursor on a floor plan, with RECTANG and RECTANGLE offered below it" width="49%"></a>
  <a href="assets/screenshots/dynamic-input.png"><img src="assets/screenshots/dynamic-input.png" alt="A wide polyline being drawn beside a house, with its length and a 45 degree angle at the cursor" width="49%"></a>
  <br><em>Left: type a command anywhere and the matches appear at the cursor. Right: length and angle at the cursor, with polar tracking holding 45°.</em>
</p>

The drawings in these pictures come from `tools/screenshots/make_drawings.py`, and
`tools/screenshots/capture.sh` takes the pictures again.

---

## Install

**Linux, from Flathub** — updates arrive with the rest of your apps:

<a href="https://flathub.org/apps/org.musacad.MusaCAD"><img width="200" alt="Get it on Flathub" src="https://flathub.org/api/badge?svg&locale=en"></a>

```sh
flatpak install flathub org.musacad.MusaCAD
flatpak run org.musacad.MusaCAD
```

**Linux AppImage and Windows installer** — download from the
[latest stable release](https://github.com/MusaCAD/MusaCAD/releases/latest).

**macOS (Apple silicon, macOS 12 or later)** — download the DMG from the
[latest release](https://github.com/MusaCAD/MusaCAD/releases/latest).
See the [Mac installation guide](https://wiki.musacad.org/get-started/install-macos/)
for setup instructions.

### `musacad` in a terminal

After installing, open a new terminal and try `musacad --help`. This works from version
0.12.0:

- **Windows:** the installer adds `musacad` to PATH.
- **macOS:** Musa CAD asks to add it the first time you open it from Applications.
- **AppImage:** open it once. It adds `musacad` to `~/.local/bin`.
- **Flatpak:** apps in a sandbox cannot add commands, so run this line once. It works with
  0.11.0 too, and lets `musacad` read and write your files:

```sh
mkdir -p ~/.local/bin && printf '%s\n' '#!/bin/sh' 'exec flatpak run --filesystem=host org.musacad.MusaCAD "$@"' > ~/.local/bin/musacad && chmod +x ~/.local/bin/musacad
```

If the terminal does not find `musacad` on Linux, log out and in again, so that `~/.local/bin`
is on your PATH.

The Flatpak has a private `/tmp`, so there `musacad` cannot open or save files in your `/tmp`.
Use a folder in your home instead.

Musa CAD can check for updates once a day. Options (`OP`) turns the check off.
See [Updating Musa CAD](https://wiki.musacad.org/get-started/updating/) for each
installation method.

---

## Contributing and community

Bug reports, documentation fixes, testing, and code contributions are welcome.
You can also [translate Musa CAD on Weblate](https://hosted.weblate.org/projects/musacad/musacad/), in your browser.
Start with the [contribution guide](CONTRIBUTING.md) or
[open an issue](https://github.com/MusaCAD/MusaCAD/issues/new/choose).

- [Code of Conduct](https://github.com/MusaCAD/.github/blob/main/CODE_OF_CONDUCT.md)
- [Security policy and private vulnerability reporting](SECURITY.md)
- [Accessibility and reporting barriers](ACCESSIBILITY.md)

---

## Building

Musa CAD is **clone-and-build**:

```sh
cmake --preset dev          # Debug + AddressSanitizer/UBSan + unit tests
cmake --build --preset dev
```

The app lands at `build/dev/bin/musacad_app`. For an optimized build use the
`release` preset. Full prerequisites (a C++23 compiler, CMake 3.25+, Qt6 and
Ninja), Windows and macOS, and the ThreadSanitizer / CI notes are on the
wiki's [Building](https://wiki.musacad.org/developer/building/) page.

Run the tests:

```sh
ctest --preset dev
```

---

## Repository layout

```
src/core/      math, generational SoA store, IGeometryKernel + NativeKernel2D,
               threading primitives, snapshots, spatial index, undo/redo
src/render/    backend-agnostic GPU abstraction + OpenGL 4.1 backend, camera,
               grid, viewport renderer
src/command/   table-driven parser, per-command state machines, coordinate input
src/ui/        Qt6 frame, threaded GL viewport, command line, status bar
src/app/       main(), thread orchestration
src/capi/      the shared library with the C API (include/musacad.h)
src/live/      the connection for other programs: JSON-RPC server, client, MCP server
bindings/      the Python module over the library
include/musacad/   public headers mirroring src/
shaders/       GLSL (embedded into the build)
tests/         per-module unit tests + offscreen render & insertion benchmarks
docs/          technical references, release procedures and release history
scripts/       release + fixture-plotting helpers
assets/        branding (logo/icons), ribbon SVG icons, screenshots
```

---

## Support the project

Musa CAD is free and open source (LGPL-3.0). If it's useful to you, a donation helps
keep it actively developed and maintained — thank you!

- **Ko-fi:** [ko-fi.com/pranaykiran](https://ko-fi.com/pranaykiran)
- **PayPal:** [paypal.me/pranaykiran](https://paypal.me/pranaykiran)
- **UPI** (India): `kiranpranay12@okicici` &nbsp;·&nbsp; [tap to pay](upi://pay?pa=kiranpranay12@okicici&pn=Pranay%20Kiran&cu=INR)

---

## Acknowledgements

Musa CAD is authored and maintained by its [contributors](CONTRIBUTORS.md).

---

## License

Musa CAD is licensed under the **GNU Lesser General Public License, version 3 or
(at your option) any later version (LGPL-3.0-or-later)**. The full texts are in
[`COPYING`](COPYING) (GPL-3.0) and [`COPYING.LESSER`](COPYING.LESSER) (LGPL-3.0);
see [`LICENSE`](LICENSE) for a summary.

In plain terms: you may link Musa CAD into your own software,
**including proprietary software**, as long as you preserve the user's ability to
replace the Musa CAD component with a modified build (the LGPL "relink"
requirement) and keep the license notices. Modifications to **Musa CAD itself**,
if distributed, must remain available under the LGPL-3. Qt6 is linked
dynamically (also LGPL-3); DWG import/export runs through an **external converter
invoked as a separate process** — no DWG library is linked or shipped. Per-file
notices use SPDX identifiers; third-party licenses and the GPL-boundary evidence
are in [`docs/THIRD_PARTY_LICENSES.md`](docs/THIRD_PARTY_LICENSES.md).
