<!-- SPDX-License-Identifier: LGPL-3.0-or-later -->
<!-- Copyright (C) 2026 Pranay Kiran -->

# The Musa CAD library

The library reads, makes and changes drawings from another program. It is one shared library
with a plain C API, so C, C++, Python, C#, Rust, Go and most other languages can call it. It
needs neither Qt nor a screen, and Musa CAD does not have to be installed.

Use it to turn a table of parts into drawings, to clean up a folder of DXF files, to check
labels before a drawing goes out, or to give your own program DXF files.

- The functions: [`include/musacad.h`](../include/musacad.h), with a comment on each.
- The Python module: [`bindings/python/musacad.py`](../bindings/python/musacad.py), one file.

## Getting it

Each release has the library for Linux, Windows and macOS as `musacad-library-...`, with
the header and the Python module. To build it yourself:

```sh
cmake --preset release -DMUSACAD_BUILD_LIBRARY=ON
cmake --build --preset release --target musacad_library
```

The library is then in `build/release/lib`: `libmusacad.so`, `libmusacad.dylib` or
`musacad.dll`.

## C

```c
#include <musacad.h>
#include <stdio.h>

int main(void) {
    const double corners[] = {0, 0, 100, 0, 100, 60, 0, 60};
    mc_doc* doc = mc_new();
    mc_entity outline;

    mc_add_layer(doc, "CUT", 0xFF0000);
    mc_set_current_layer(doc, "CUT");
    outline = mc_add_polyline(doc, corners, NULL, 4, 1);
    mc_add_circle(doc, 50, 30, 12);
    printf("Cutting length: %.1f\n", mc_length(doc, outline));

    if (mc_save(doc, "plate.dxf") != MC_OK) {
        fprintf(stderr, "%s\n", mc_last_error());
    }
    mc_close(doc);
    return 0;
}
```

```sh
cc plate.c -I include -L lib -lmusacad -o plate
```

## The drawing that is open

The library works on files. To work on the drawing that is open in the running Musa CAD, use
`musacad.connect()` from Python, or the connection itself from any language. It is
[described on its own page](LIVE.md); it is off until you switch it on in File > Options.

```python
import musacad

d = musacad.connect()
d.circle((50, 30), 12)     # appears on the screen, one undo step
```

## Other languages

The C API is the way in from every language. Rust, C#, Go and others that can call a C library can
drive Musa CAD today, without waiting for anything from this project.

| | Made and supported by MusaCAD |
|---|---|
| The C API, `musacad.h` | Yes |
| The Python module | Yes |
| [Modules](MODULES.md) in Lua, inside Musa CAD | Yes |
| AutoLISP, inside Musa CAD | Planned |
| Bindings for Rust, C#, Go and other languages | No. They belong to the people who write them |

If you write a binding, `mc_api_version()` tells which functions there are, and none is removed or
changed within a major version. Report a fault in the C API here, and a fault in a binding to its
author.

## Python

In the downloaded archive, `python/musacad.py` finds the library in `lib` by itself: add the
`python` folder to `PYTHONPATH`, or keep your script in it. If you move the file, keep the
library beside it, or set `MUSACAD_LIBRARY` to the library's path. There is nothing else to
install.

```python
import musacad

with musacad.Drawing("plate.dxf") as d:
    for e in d:
        if e.type == "circle":
            x, y = e.center
            print(f"hole at {x:.1f}, {y:.1f}, diameter {2 * e.radius:.1f}")
    d.save("plate-r12.dxf", "R12")
```

Blocks with attributes, one reference for each row of a table:

```python
import csv
import musacad

with musacad.Drawing() as d:
    d.block("TAG", [d.circle((0, 0), 8), d.attribute_definition((-5, -1.5), "NO")])
    with open("parts.csv", newline="") as f:
        for row in csv.DictReader(f):
            d.insert("TAG", (float(row["x"]), float(row["y"])), attributes={"NO": row["number"]})
    report = d.check()
    print(len(report["problems"]), "labels to look at")
    d.save("parts.musa")
```

A function that fails raises `musacad.MusaCadError` with the reason.

## What to know

- **Files**: `.musa` and `.dxf`. `mc_save` writes DXF in the 2000 format, `mc_save_dxf` in R12 to
  2018. What the library has no function for (tables, leaders, images, layouts) stays in the
  drawing and is written again.
- **Errors**: a function gives `MC_OK` or an error code, and one that makes an object gives 0
  when it fails. `mc_last_error()` says what went wrong.
- **Entities**: an `mc_entity` is good until its object is deleted or replaced. Moving,
  rotating, scaling, reversing, joining and trimming replace the object and give the new one.
  In Python the object you hold follows the change by itself.
- **Text** is UTF-8. A function that gives text takes a buffer and its size, and returns the
  length of the whole text; call it with `NULL` and 0 to learn the length first.
- **Units**: lengths are in the drawing's units and angles are in radians, counter-clockwise.
- **Arcs in polylines** are given as bulges, as in DXF: the tangent of a quarter of the angle
  the arc turns. 1 is a half circle to the right of the way from one point to the next, and 0 a
  straight line.
- **Threads**: use one drawing on one thread at a time. Different drawings can be used on
  different threads.
- **Safety**: a program that uses the library, in Python too, runs with all your rights. The limits
  of [modules](MODULES.md) are not there: run only scripts you trust.
- **No library for `connect()`**: the Python module needs the library for the file functions
  (`Drawing`) only. `musacad.connect()` works with the `musacad.py` file alone.
- **Versions**: `mc_api_version()` goes up when functions are added. None is removed or changed
  within one major version.

## License

The library is part of Musa CAD and is licensed under the LGPL 3.0 or later. A program under any
license can use it as a shared library.
