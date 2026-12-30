<!-- SPDX-License-Identifier: LGPL-3.0-or-later -->
<!-- Copyright (C) 2026 Pranay Kiran -->

# Musa CAD — command line

The `musacad` program opens drawings in the GUI, or checks, plots, converts and scripts
them without a window from a terminal or script. The wiki covers every option, exit codes, the
JSON report from `--check`, batch plotting, CI and Windows scripts:

* **The command line:** https://wiki.musacad.org/scripting/command-line/

Its option tables are read from `musacad --help` when the wiki is built, so they follow
each release. Offline, the short version:

```
musacad [<drawing>...]           open drawings in the GUI, each in a tab
musacad --check <drawing> [--window x0,y0,x1,y1] [--lines] [--json]
                                 read a drawing, check its text, report, exit
musacad --plot <drawing> <output> [--paper A3] [--portrait] [--scale 1:5] ...
                                 plot to a .pdf, .svg, .png or .jpg file, no display needed
                                 (images: [--dpi 300] [--size 1920x1080] [--background dark])
musacad --plot <drawing> <output> --frames auto|block:NAMES|layer:NAMES [--layouts]
                                 plot every sheet in the drawing, found by its frame: to one
                                 PDF, or a PDF for each when <output> is a folder
                                 ([--order rows|columns|drawn] [--name-by DWG_NO])
musacad --convert <drawing> <output> [--dxf-version R12|2000|2004|2007|2010|2013|2018]
                                 save as .dxf or .musa
musacad --script <file.scr> [<drawing>]
                                 run a script of commands on a drawing, or on a new one
musacad --module list | install <zip or folder> | remove <id>
                                 the modules, which add commands
musacad --mcp [--read-only] [--pid N] [<drawing>]
                                 an MCP server on standard input and output, for AI tools: it
                                 works on the drawing open in the running Musa CAD, or on the
                                 file when one is given (see LIVE.md)
musacad --dump-wiki-data <out.json>
                                 the commands, ribbon and shortcuts as JSON, for the wiki
musacad --help                   every option
```

`<drawing>` is a `.musa` or a `.dxf` file. The exit codes are `0` success, `1` a usage
error, `2` the drawing could not be read, `3` the output could not be written, `4`
`--check` found text problems and `5` a line of the `--script` file failed. Options with one dash (`-platform offscreen`) go to Qt.

`--mcp` prints nothing but the protocol on standard output, and its errors on standard error. It
exits with `2` when the drawing it was given could not be read. [Working on the open drawing](LIVE.md)
says how to use it.

The installers make `musacad` work in a terminal; [the README](../README.md#musacad-in-a-terminal)
says how for each system. In a build tree the program is `build/release/bin/musacad_app`.

On Windows, run `musacad.exe` from scripts, not `musacad_app.exe`, so the script waits for
it and sees its exit code.

How the command line is built -- parsed before any Qt object exists, the plot path it
shares with PLOT, and how `--dump-wiki-data` reads the program -- is in
[ARCHITECTURE.md](ARCHITECTURE.md#the-cli-issue-11).
