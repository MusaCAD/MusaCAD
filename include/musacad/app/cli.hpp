// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>
#include <vector>

#include "musacad/core/io/dxf.hpp"

// The shipped binary's command line. Parsed BEFORE any Qt application object
// exists, so `--help`, `--version` and `--check` work with no display and no
// windowing system. Qt-free (core only) and its own target, so the parser is
// unit-testable without linking the GUI.

namespace musacad::app {

/// Process exit codes. Documented in docs/CLI.md -- scripts depend on them, so
/// they are part of the interface, not an implementation detail.
enum ExitCode : int {
    kExitOk = 0,     ///< success
    kExitUsage = 1,  ///< malformed command line
    kExitLoad = 2,   ///< the drawing could not be read or parsed
    kExitOutput = 3, ///< the output could not be written
    kExitProblems = 4, ///< --check: the drawing opened, and its text has problems
    kExitScript = 5,   ///< --script: the script stopped at a line
};

/// A headless plot request (`--plot`). Mirrors the PLOT dialog's fields; the
/// values are handed to a `ui::PlotSpec` by the plot runner, which lives in the
/// Qt-linked half so this header stays Qt-free.
struct PlotRequest {
    enum class Area { Extents, Window };

    /// The background of an image: paper white, the drawing window's dark, or none.
    enum class Background { White, Dark, Transparent };

    std::string output;             ///< destination: .pdf, or .svg, .png, .jpg
    std::string paper = "A4";       ///< resolved against ui::standard_papers()
    bool landscape = true;          ///< --portrait flips it
    Area area = Area::Extents;
    double win[4] = {0, 0, 0, 0};   ///< x0,y0,x1,y1 for Area::Window
    bool fit = true;                ///< false when --scale gave an explicit ratio
    double scale_num = 1.0;         ///< plotted mm ...
    double scale_den = 1.0;         ///< ... per this many drawing units
    bool monochrome = false;        ///< --monochrome: the built-in mono CTB style
    std::string style_table;        ///< --plot-style: a .ctb file, or a name in the plot styles folder
    double dpi = 300.0;             ///< --dpi: a bitmap's resolution
    int pixels[2] = {0, 0};         ///< --size: a bitmap's size instead of the sheet's (0 = not given)
    /// --frames and --layouts: several sheets, a page each (or a file each, in a folder).
    enum class Frames { None, Auto, Block, Layer };
    enum class Order { Rows, Columns, Drawn };
    Frames frames = Frames::None;   ///< --frames auto, block:NAMES or layer:NAMES
    std::string frame_names;        ///< the names after "block:" or "layer:"
    bool layouts = false;           ///< --layouts: every layout
    Order order = Order::Rows;      ///< --order
    std::string name_by;            ///< --name-by: the attribute the files are named by
    bool paper_given = false;       ///< --paper was there: the frames are fitted to it
    [[nodiscard]] bool batch() const { return frames != Frames::None || layouts; }
    Background background = Background::White; ///< --background, for the image formats
};

/// The parsed command line. `mode` selects what `main` does; `error` being
/// non-empty means the line was malformed (print it to stderr, exit kExitUsage).
struct CliOptions {
    enum class Mode { Gui, Help, Version, Check, Plot, Convert, Script, DumpWikiData, Module, Mcp };

    Mode mode = Mode::Gui;
    std::string input;         ///< drawing to open (Gui), validate (Check) or plot (Plot)
    std::vector<std::string> more_inputs{}; ///< Gui: the other drawings to open
    bool input_is_dxf = false; ///< derived from the input's extension
    PlotRequest plot;          ///< meaningful when mode == Plot (--window also for Check)
    bool check_json = false;   ///< --check --json: the report as JSON on stdout
    bool check_lines = false;  ///< --check --lines: lines through letters are problems too
    std::string output;        ///< --convert: the .dxf or .musa file to write
    core::io::DxfVersion dxf_version = core::io::DxfVersion::R2000; ///< --convert --dxf-version
    std::string script; ///< --script: the .scr file to run
    std::string dump_path;     ///< --dump-wiki-data: where the JSON goes ("-" = stdout)
    std::string module_action; ///< --module: list, install or remove
    std::string module_argument; ///< install: a .zip or a folder; remove: the id
    bool mcp_read_only = false; ///< --mcp --read-only: tools that only read
    long long mcp_pid = 0;      ///< --mcp --pid N: the Musa CAD with this process number
    std::string error;         ///< non-empty => usage error

    /// Arguments we did not claim, forwarded verbatim to Qt (single-dash options
    /// like `-platform offscreen`, value included). argv[0] is always element 0.
    std::vector<std::string> qt_args;
};

/// Parses the command line. Never touches the filesystem and never constructs a
/// Qt object, so it is safe to call as the first statement of `main`.
///
/// Grammar (double-dash options are ours; single-dash ones belong to Qt):
///   musacad [<file>...]           open drawings in the GUI, a tab each (none = empty drawing)
///   musacad --check <file>        parse the drawing and exit (validator)
///   musacad --plot <file> <out.pdf> [--paper A4] [--portrait|--landscape]
///           [--scale 1:5 | --fit] [--window x0,y0,x1,y1 | --extents] [--monochrome]
///           (out.svg, out.png or out.jpg: [--dpi N] [--size WxH] [--background dark])
///           [--frames auto|block:NAMES|layer:NAMES] [--layouts] [--order rows] [--name-by TAG]
///   musacad --convert <file> <out.dxf> [--dxf-version 2018]   save as DXF or .musa
///   musacad --script <file.scr> [<drawing>]   run a script without a window
///   musacad --dump-wiki-data <out.json>   the documentation's data (commands, ribbon, keys)
///   musacad --module list | install <zip or folder> | remove <id>   the modules
///   musacad --mcp [--read-only] [--pid N] [<drawing>]   an MCP server on stdin and stdout
///   musacad --help | -h
///   musacad --version | -v
[[nodiscard]] CliOptions parse_cli(int argc, const char* const* argv);

/// The `--help` text (also the source of truth for docs/CLI.md).
[[nodiscard]] std::string help_text();

/// The `--version` line, e.g. "Musa CAD 0.1.0".
[[nodiscard]] std::string version_text();

/// Parses `path` through the SAME core loader the engine uses and returns
/// kExitOk, or kExitLoad with the parser's message in `message`. No Qt.
[[nodiscard]] int check_drawing(const std::string& path, bool dxf, std::string& message);

/// `--check`: opens the drawing as check_drawing does, then checks its text
/// (core::check_text) -- letters over letters, letters outside the frame (`--window`, or
/// the drawing's largest rectangle), characters the font draws blank, with `--lines`
/// lines through letters. `out` is what goes to stdout (the report, as JSON with
/// `--json`), `err` what goes to stderr. kExitOk, kExitLoad, or kExitProblems.
[[nodiscard]] int check_drawing(const CliOptions& o, std::string& out, std::string& err);

/// `--convert`: opens the drawing and saves it as `o.output`, DXF or .musa by its
/// extension. `message` is what the export says. kExitOk, kExitLoad or kExitOutput. No Qt.
[[nodiscard]] int convert_drawing(const CliOptions& o, std::string& message);

/// True when `path` ends in ".dxf" (case-insensitive) -- the one place the CLI
/// decides which loader a path implies.
[[nodiscard]] bool path_is_dxf(const std::string& path);

} // namespace musacad::app
