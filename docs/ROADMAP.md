<!-- SPDX-License-Identifier: LGPL-3.0-or-later -->
<!-- Copyright (C) 2026 Pranay Kiran -->

# Musa CAD roadmap

Musa CAD focuses on 2D drafting, drawing exchange and automation. The
[issue tracker](https://github.com/MusaCAD/MusaCAD/issues) holds current work and
its discussion. Issue scope can be partly implemented; an open issue does not mean
every feature in its title is missing.

## First after the next release

**The Python module works on the drawing that is open.** Today it works on files. A local connection
to the running Musa CAD will let a script read a spreadsheet and place the parts in the drawing on
the screen, and read back what is there. The connection stays on the same computer, for the same
user. This comes before the other items below.

## Areas of ongoing work

- [Annotation scaling](https://github.com/MusaCAD/MusaCAD/issues/76): scale lists of single
  objects, and [sheet set fields](https://github.com/MusaCAD/MusaCAD/issues/62).
- [Parametric constraints](https://github.com/MusaCAD/MusaCAD/issues/70): the Smooth constraint,
  and constraints in DXF files.
- [Plotting and publishing](https://github.com/MusaCAD/MusaCAD/issues/74): named
  plot styles and DWF.
- [Linetypes and colors](https://github.com/MusaCAD/MusaCAD/issues/68): color books and shapes
  from other .shx files.
- [PDF underlays](https://github.com/MusaCAD/MusaCAD/issues/176) and
  [STEP import](https://github.com/MusaCAD/MusaCAD/issues/180).
- [macOS testing and distribution](https://github.com/MusaCAD/MusaCAD/issues/2).

These are areas for contribution, not a release schedule. Read each issue for its
current scope and status. [Command status](COMMANDS.md) and
[settings status](AUTOCAD_CONFIG.md) describe individual features.

## Releases and documentation

Use the [release notes](https://github.com/MusaCAD/MusaCAD/releases) to check what
has shipped and the [wiki](https://wiki.musacad.org/) for instructions. Linux and
Windows packages are available for 0.9.0. macOS has a separate experimental build.
Flathub is an active distribution channel.

## Earlier planning records

The early phase checklists mixed completed features with unresolved ideas and no
longer describe the app. Their details remain in the repository history:

- [Earlier TODO and deferred-work notes](https://github.com/MusaCAD/MusaCAD/blob/bf479901fecccf3ed92ca2158648fd320156c0b9/docs/TODO.md)
- [Earlier implementation roadmap](https://github.com/MusaCAD/MusaCAD/blob/bf479901fecccf3ed92ca2158648fd320156c0b9/docs/ROADMAP.md)
- [Earlier phase status and design notes](https://github.com/MusaCAD/MusaCAD/blob/bf479901fecccf3ed92ca2158648fd320156c0b9/docs/ARCHITECTURE.md)

Check the current source and issues before taking an item from these records;
many have already been implemented.
