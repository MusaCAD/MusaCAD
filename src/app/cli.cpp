// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/app/cli.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>

#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/object_fields.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/native_kernel_2d.hpp"
#include "musacad/core/text/text_codes.hpp"
#include "musacad/core/text_check.hpp"
#include "musacad/core/version.hpp"

namespace musacad::app {

namespace {

/// Options we claim. Everything else that starts with a SINGLE dash belongs to
/// Qt (`-platform`, `-style`, `-qwindowgeometry`, …) and is forwarded untouched;
/// an unknown DOUBLE-dash option is a usage error, because Qt's are single-dash.
bool is_ours(std::string_view a) {
    return a == "--help" || a == "-h" || a == "--version" || a == "-v" || a == "--check" ||
           a == "--plot" || a == "--paper" || a == "--portrait" || a == "--landscape" ||
           a == "--scale" || a == "--fit" || a == "--window" || a == "--extents" ||
           a == "--monochrome" || a == "--plot-style" || a == "--frames" || a == "--layouts" || a == "--order" || a == "--name-by" || a == "--dpi" || a == "--size" || a == "--background" || a == "--json" || a == "--lines" || a == "--script" || a == "--dump-wiki-data" || a == "--module";
}

/// Parses "1:5" (or "1/5", or a bare "0.2") into plotted-mm per drawing-unit.
/// Returns false on anything that would not produce a usable scale.
bool parse_scale(std::string_view s, double& num, double& den) {
    const std::size_t sep = s.find_first_of(":/");
    const std::string a(sep == std::string_view::npos ? s : s.substr(0, sep));
    const std::string b(sep == std::string_view::npos ? "1" : std::string(s.substr(sep + 1)));
    try {
        num = std::stod(a);
        den = std::stod(b);
    } catch (...) {
        return false;
    }
    return num > 0.0 && den > 0.0;
}

/// A whole argument as a number.
bool parse_number(std::string_view s, double& out) {
    try {
        const std::string text(s);
        std::size_t used = 0;
        out = std::stod(text, &used);
        return used == text.size();
    } catch (...) {
        return false;
    }
}

/// Parses "x0,y0,x1,y1" into `out`, normalising the corners so min < max.
bool parse_window(std::string_view s, double (&out)[4]) {
    std::size_t start = 0;
    for (int i = 0; i < 4; ++i) {
        if (start > s.size()) {
            return false;
        }
        const std::size_t comma = s.find(',', start);
        const std::string tok(s.substr(start, comma == std::string_view::npos
                                                  ? std::string_view::npos
                                                  : comma - start));
        if (tok.empty() || (comma == std::string_view::npos && i != 3)) {
            return false;
        }
        try {
            out[i] = std::stod(tok);
        } catch (...) {
            return false;
        }
        start = comma == std::string_view::npos ? s.size() + 1 : comma + 1;
    }
    if (out[0] > out[2]) {
        std::swap(out[0], out[2]);
    }
    if (out[1] > out[3]) {
        std::swap(out[1], out[3]);
    }
    return true;
}

/// The Qt options that consume a FOLLOWING value (per the Qt 6 QGuiApplication /
/// QApplication documented command line). We must know these, or `musacad -platform
/// offscreen part.musa` would read "offscreen" as the drawing. Anything else starting
/// with a single dash is treated as a valueless flag and forwarded as-is.
bool qt_option_takes_value(std::string_view a) {
    constexpr std::string_view kWithValue[] = {
        "-display",      "-geometry",         "-graphicssystem",  "-platform",
        "-platformpluginpath", "-platformtheme", "-plugin",       "-qmljsdebugger",
        "-qwindowgeometry",    "-qwindowicon",   "-qwindowtitle", "-session",
        "-style",        "-stylesheet",
    };
    for (const std::string_view k : kWithValue) {
        if (a == k) {
            return true;
        }
    }
    return false;
}

} // namespace

bool path_is_dxf(const std::string& path) {
    if (path.size() < 4) {
        return false;
    }
    std::string tail = path.substr(path.size() - 4);
    std::transform(tail.begin(), tail.end(), tail.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return tail == ".dxf";
}

CliOptions parse_cli(int argc, const char* const* argv) {
    CliOptions o;
    if (argc > 0 && argv != nullptr && argv[0] != nullptr) {
        o.qt_args.emplace_back(argv[0]);
    }
    bool want_check = false;
    bool want_plot = false;
    bool want_convert = false;
    bool have_version = false;
    bool have_input = false;
    // --plot takes TWO positionals (drawing, output); the second fills o.plot.output.
    const auto need_value = [&](int& i, std::string_view opt, std::string_view& value) {
        if (i + 1 >= argc || argv[i + 1] == nullptr) {
            o.error = std::string(opt) + " needs a value";
            return false;
        }
        value = argv[++i];
        return true;
    };

    if (argc > 1 && argv[1] != nullptr && std::string_view(argv[1]) == "--module") {
        const auto word = [&](int i) { return i < argc && argv[i] != nullptr ? std::string(argv[i]) : std::string(); };
        o.mode = CliOptions::Mode::Module;
        o.module_action = word(2);
        o.module_argument = word(3);
        const bool list = o.module_action == "list";
        if ((!list && o.module_action != "install" && o.module_action != "remove") || argc > (list ? 3 : 4) ||
            (!list && o.module_argument.empty())) {
            o.error = "--module takes list, install <zip or folder> or remove <id>";
        }
        return o;
    }

    if (argc > 1 && argv[1] != nullptr && std::string_view(argv[1]) == "--mcp") {
        o.mode = CliOptions::Mode::Mcp;
        for (int i = 2; i < argc; ++i) {
            const std::string_view a = argv[i] != nullptr ? argv[i] : "";
            if (a == "--read-only") {
                o.mcp_read_only = true;
            } else if (a == "--pid" && i + 1 < argc && argv[i + 1] != nullptr) {
                const std::string value = argv[++i];
                const bool digits = !value.empty() && value.size() < 10 && std::all_of(value.begin(), value.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
                if (!digits) {
                    o.error = "--pid takes a process number";
                    return o;
                }
                o.mcp_pid = std::stoll(value);
            } else if (a == "--help" || a == "-h") {
                o.mode = CliOptions::Mode::Help;
                return o;
            } else if (a.starts_with("--") || !o.input.empty()) {
                o.error = "--mcp takes [--read-only] [--pid N] [<drawing>]";
                return o;
            } else {
                o.input = std::string(a);
                o.input_is_dxf = path_is_dxf(o.input);
            }
        }
        if (o.mcp_pid != 0 && !o.input.empty()) {
            o.error = "--pid and a drawing do not go together: a drawing is read here, without Musa CAD running";
        }
        return o;
    }

    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i] != nullptr ? argv[i] : "";
        if (a == "--help" || a == "-h") {
            o.mode = CliOptions::Mode::Help;
            return o; // an explicit help request wins over anything else on the line
        }
        if (a == "--version" || a == "-v") {
            o.mode = CliOptions::Mode::Version;
            return o;
        }
        if (a == "--check") {
            want_check = true;
            continue;
        }
        if (a == "--plot") {
            want_plot = true;
            continue;
        }
        if (a == "--convert") {
            want_convert = true;
            continue;
        }
        if (a == "--dxf-version") {
            std::string_view v;
            if (!need_value(i, a, v)) {
                return o;
            }
            const auto version = core::io::dxf_version_named(v);
            if (!version) {
                o.error = "--dxf-version is R12, 2000, 2004, 2007, 2010, 2013 or 2018 (got \"" + std::string(v) + "\")";
                return o;
            }
            o.dxf_version = *version;
            have_version = true;
            continue;
        }
        if (a == "--script") {
            std::string_view v;
            if (!need_value(i, a, v)) {
                return o;
            }
            o.script = std::string(v);
            continue;
        }
        if (a == "--dump-wiki-data") {
            std::string_view v;
            if (!need_value(i, a, v)) {
                return o;
            }
            o.dump_path = std::string(v);
            continue;
        }
        if (a == "--portrait" || a == "--landscape") {
            o.plot.landscape = a == "--landscape";
            continue;
        }
        if (a == "--extents") {
            o.plot.area = PlotRequest::Area::Extents;
            continue;
        }
        if (a == "--fit") {
            o.plot.fit = true;
            continue;
        }
        if (a == "--monochrome") {
            o.plot.monochrome = true;
            continue;
        }
        if (a == "--json") {
            o.check_json = true;
            continue;
        }
        if (a == "--lines") {
            o.check_lines = true;
            continue;
        }
        if (a == "--paper") {
            std::string_view v;
            if (!need_value(i, a, v)) {
                return o;
            }
            o.plot.paper = std::string(v);
            o.plot.paper_given = true;
            continue;
        }
        if (a == "--layouts") {
            o.plot.layouts = true;
            continue;
        }
        if (a == "--frames") {
            std::string_view v;
            if (!need_value(i, a, v)) {
                return o;
            }
            using Frames = PlotRequest::Frames;
            const std::size_t colon = v.find(':');
            const std::string_view kind = v.substr(0, colon);
            const std::string_view names = colon == std::string_view::npos ? std::string_view{} : v.substr(colon + 1);
            if (v == "auto") {
                o.plot.frames = Frames::Auto;
            } else if ((kind == "block" || kind == "layer") && !names.empty()) {
                o.plot.frames = kind == "block" ? Frames::Block : Frames::Layer;
                o.plot.frame_names = std::string(names);
            } else {
                o.error = "--frames is auto, block:NAME or layer:NAME (got \"" + std::string(v) + "\")";
                return o;
            }
            continue;
        }
        if (a == "--order") {
            std::string_view v;
            if (!need_value(i, a, v)) {
                return o;
            }
            using Order = PlotRequest::Order;
            if (v != "rows" && v != "columns" && v != "drawn") {
                o.error = "--order is rows, columns or drawn (got \"" + std::string(v) + "\")";
                return o;
            }
            o.plot.order = v == "rows" ? Order::Rows : v == "columns" ? Order::Columns : Order::Drawn;
            continue;
        }
        if (a == "--name-by") {
            std::string_view v;
            if (!need_value(i, a, v)) {
                return o;
            }
            o.plot.name_by = std::string(v);
            continue;
        }
        if (a == "--scale") {
            std::string_view v;
            if (!need_value(i, a, v)) {
                return o;
            }
            if (!parse_scale(v, o.plot.scale_num, o.plot.scale_den)) {
                o.error = "--scale wants a ratio like 1:5 (got \"" + std::string(v) + "\")";
                return o;
            }
            o.plot.fit = false; // an explicit ratio means "not fit-to-paper"
            continue;
        }
        if (a == "--plot-style") {
            std::string_view v;
            if (!need_value(i, a, v)) {
                return o;
            }
            o.plot.style_table = std::string(v);
            continue;
        }
        if (a == "--dpi") {
            std::string_view v;
            if (!need_value(i, a, v)) {
                return o;
            }
            if (!parse_number(v, o.plot.dpi) || o.plot.dpi < 10.0 || o.plot.dpi > 4800.0) {
                o.error = "--dpi wants a number from 10 to 4800 (got \"" + std::string(v) + "\")";
                return o;
            }
            continue;
        }
        if (a == "--size") {
            std::string_view v;
            if (!need_value(i, a, v)) {
                return o;
            }
            const std::size_t x = v.find_first_of("xX");
            double w = 0.0;
            double h = 0.0;
            if (x == std::string_view::npos || !parse_number(v.substr(0, x), w) || !parse_number(v.substr(x + 1), h) ||
                w < 1.0 || h < 1.0 || w > 32000.0 || h > 32000.0) {
                o.error = "--size wants pixels like 1920x1080 (got \"" + std::string(v) + "\")";
                return o;
            }
            o.plot.pixels[0] = static_cast<int>(w);
            o.plot.pixels[1] = static_cast<int>(h);
            continue;
        }
        if (a == "--background") {
            std::string_view v;
            if (!need_value(i, a, v)) {
                return o;
            }
            using Background = PlotRequest::Background;
            if (v == "white") {
                o.plot.background = Background::White;
            } else if (v == "dark") {
                o.plot.background = Background::Dark;
            } else if (v == "transparent") {
                o.plot.background = Background::Transparent;
            } else {
                o.error = "--background is white, dark or transparent (got \"" + std::string(v) + "\")";
                return o;
            }
            continue;
        }
        if (a == "--window") {
            std::string_view v;
            if (!need_value(i, a, v)) {
                return o;
            }
            if (!parse_window(v, o.plot.win)) {
                o.error = "--window wants x0,y0,x1,y1 (got \"" + std::string(v) + "\")";
                return o;
            }
            o.plot.area = PlotRequest::Area::Window;
            continue;
        }
        if (a.size() > 2 && a.substr(0, 2) == "--" && !is_ours(a)) {
            o.error = "unknown option: " + std::string(a);
            return o;
        }
        if (!a.empty() && a[0] == '-' && a != "-") {
            // A Qt option; carry it -- and its value, when it takes one -- across untouched,
            // so the value is never mistaken for the drawing argument.
            o.qt_args.emplace_back(a);
            if (qt_option_takes_value(a) && i + 1 < argc && argv[i + 1] != nullptr) {
                o.qt_args.emplace_back(argv[i + 1]);
                ++i;
            }
            continue;
        }
        if (!have_input) {
            o.input = std::string(a);
            have_input = true;
            continue;
        }
        if (want_plot && o.plot.output.empty()) {
            o.plot.output = std::string(a); // --plot's second positional is the destination
            continue;
        }
        if (want_convert && o.output.empty()) {
            o.output = std::string(a);
            continue;
        }
        o.more_inputs.emplace_back(a);
    }

    // Several drawings open together in the window; every other mode takes one.
    if (!o.more_inputs.empty() &&
        (want_check || want_plot || want_convert || !o.script.empty() || !o.dump_path.empty())) {
        o.error = "unexpected extra argument: " + o.more_inputs.front();
        return o;
    }

    if (want_check && want_plot) {
        o.error = "--check and --plot are mutually exclusive";
        return o;
    }
    if (have_version && !want_convert) {
        o.error = "--dxf-version goes with --convert";
        return o;
    }
    if (want_convert) {
        if (want_check || want_plot || !o.script.empty() || !o.dump_path.empty()) {
            o.error = "--convert does not go with --check, --plot, --script or --dump-wiki-data";
            return o;
        }
        if (!have_input || o.output.empty()) {
            o.error = "--convert needs a drawing file and an output file";
            return o;
        }
        const bool musa = o.output.size() > 5 && o.output.ends_with(".musa");
        if (!musa && !path_is_dxf(o.output)) {
            o.error = "--convert writes a .dxf or a .musa file (got \"" + o.output + "\")";
            return o;
        }
        if (musa && have_version) {
            o.error = "--dxf-version goes with a .dxf output";
            return o;
        }
        o.mode = CliOptions::Mode::Convert;
        o.input_is_dxf = path_is_dxf(o.input);
        return o;
    }
    if (!o.script.empty()) {
        if (want_check || want_plot || !o.dump_path.empty()) {
            o.error = "--script does not go with --check, --plot or --dump-wiki-data";
            return o;
        }
        o.mode = CliOptions::Mode::Script;
        o.input_is_dxf = path_is_dxf(o.input);
        return o;
    }
    if (!o.dump_path.empty()) {
        if (want_check || want_plot || have_input) {
            o.error = "--dump-wiki-data takes no drawing and goes alone";
            return o;
        }
        o.mode = CliOptions::Mode::DumpWikiData;
        return o;
    }
    if ((o.check_json || o.check_lines) && !want_check) {
        o.error = std::string(o.check_json ? "--json" : "--lines") + " goes with --check";
        return o;
    }
    if (want_check) {
        if (!have_input) {
            o.error = "--check needs a drawing file";
            return o;
        }
        o.mode = CliOptions::Mode::Check;
    }
    if (want_plot) {
        if (!have_input || o.plot.output.empty()) {
            o.error = "--plot needs a drawing file and an output file";
            return o;
        }
        o.mode = CliOptions::Mode::Plot;
    }
    o.input_is_dxf = path_is_dxf(o.input);
    return o;
}

std::string help_text() {
    return "Musa CAD -- 2D CAD engine\n"
           "\n"
           "Usage:\n"
           "  musacad [<drawing>...]           open drawings in the GUI, each in a tab\n"
           "  musacad --check <drawing> [check options]\n"
           "                                   read a drawing, check its text, report, exit\n"
           "  musacad --plot <drawing> <output> [plot options]\n"
           "                                   plot without a window (no display needed) to a\n"
           "                                   .pdf, .svg, .png or .jpg file\n"
           "  musacad --convert <drawing> <output> [--dxf-version VERSION]\n"
           "                                   save a drawing as .dxf or .musa; the DXF version is\n"
           "                                   R12, 2000 (unless given), 2004, 2007, 2010, 2013 or 2018\n"
           "  musacad --script <file.scr> [<drawing>]\n"
           "                                   run a script of commands without a window, on the\n"
           "                                   drawing or on a new one\n"
           "  musacad --dump-wiki-data <out.json>\n"
           "                                   write the commands, ribbon and keyboard\n"
           "                                   shortcuts as JSON, for the documentation\n"
           "  musacad --module list | install <zip or folder> | remove <id>\n"
           "                                   the modules that add commands\n"
           "  musacad --mcp [--read-only] [--pid N] [<drawing>]\n"
           "                                   an MCP server on standard input and output, for AI\n"
           "                                   tools: it works on the drawing open in the running\n"
           "                                   Musa CAD, or on the file when one is given\n"
           "  musacad --help                   show this help\n"
           "  musacad --version                show the version\n"
           "\n"
           "<drawing> is a .musa or .dxf file. The window opens .dwg files too, with the DWG\n"
           "converter chosen in DWG Setup.\n"
           "\n"
           "Plot options:\n"
           "  --paper <name>    sheet: A5 to A0, B3 to B1, Letter, Legal, Tabloid, \"ANSI C\" to\n"
           "                    \"ANSI E\", \"ARCH A\" to \"ARCH E1\"             (default A4)\n"
           "  --landscape       sheet orientation                      (default)\n"
           "  --portrait        sheet orientation\n"
           "  --extents         plot the drawing's extents             (default)\n"
           "  --window x0,y0,x1,y1   plot an explicit world rectangle\n"
           "  --fit             scale the area to fill the sheet       (default)\n"
           "  --scale <n:m>     plot n mm per m drawing units, e.g. 1:5\n"
           "  --frames <what>   plot every sheet in the drawing, each at its own paper and scale:\n"
           "                    auto finds frames shaped like paper, block:NAME the title blocks\n"
           "                    of that name, layer:NAME the frames on that layer (* and ? work).\n"
           "                    One PDF, or a PDF for each sheet when <output> is a folder\n"
           "  --layouts         plot every layout, a page each; goes with --frames too\n"
           "  --order <o>       the frames in rows, columns or as drawn     (default rows)\n"
           "  --name-by <tag>   name the files by this title block attribute\n"
           "  --monochrome      plot everything black (the mono CTB style)\n"
           "  --plot-style <f>  plot by a plot style table: a .ctb file, or the name of one\n"
           "                    in the Plot Style Manager\n"
           "  --dpi <n>         PNG and JPEG: pixels per inch of the sheet  (default 300)\n"
           "  --size <WxH>      PNG and JPEG: the size in pixels, instead of a sheet\n"
           "  --background <b>  PNG, JPEG and SVG: white, dark or transparent (default white)\n"
           "\n"
           "Check options:\n"
           "  --window x0,y0,x1,y1   the frame text must stay inside (default: the\n"
           "                    drawing's largest rectangle)\n"
           "  --lines           also report text that a line crosses\n"
           "  --json            print the report as JSON\n"
           "\n"
           "Exit codes:\n"
           "  0  success\n"
           "  1  usage error (bad command line)\n"
           "  2  the drawing could not be read or parsed\n"
           "  3  the output could not be written\n"
           "  4  --check: text overlaps text, leaves the frame, crosses a line (--lines)\n"
           "     or uses a character the font has no glyph for\n"
           "  5  --script: a line of the script failed\n"
           "\n"
           "Single-dash options are passed through to Qt (e.g. -platform offscreen).\n";
}

std::string version_text() {
    return std::string(core::app_name()) + " " + std::string(core::version_string());
}

int convert_drawing(const CliOptions& o, std::string& message) {
    core::io::Document doc;
    if (const int rc = [&] {
            const core::io::IoResult r =
                o.input_is_dxf ? core::io::load_dxf(o.input, doc) : core::io::load_native(o.input, doc);
            message = o.input + ": " + r.message;
            return r.ok ? kExitOk : kExitLoad;
        }();
        rc != kExitOk) {
        return rc;
    }
    const core::io::IoResult r =
        path_is_dxf(o.output)
            ? core::io::save_dxf(doc, o.output, o.dxf_version)
            : core::io::save_native(doc, o.output);
    message = o.output + ": " + r.message;
    return r.ok ? kExitOk : kExitOutput;
}

int check_drawing(const std::string& path, bool dxf, std::string& message) {
    // The SAME loaders GeometryEngine::load_document_replace calls -- one parse
    // path, so `--check` can never disagree with what opening the file would do.
    core::io::Document doc;
    const core::io::IoResult r =
        dxf ? core::io::load_dxf(path, doc) : core::io::load_native(path, doc);
    message = r.message;
    return r.ok ? kExitOk : kExitLoad;
}

int check_drawing(const CliOptions& o, std::string& out, std::string& err) {
    core::io::Document doc;
    const core::io::IoResult r = o.input_is_dxf ? core::io::load_dxf(o.input, doc) : core::io::load_native(o.input, doc);
    if (!r.ok) {
        err = o.input + ": " + r.message + "\n";
        return kExitLoad;
    }
    // The store as --plot builds it (with no font engine: the command line has no Qt, so
    // letters are measured with the stroke font), FIELD values resolved for this file.
    core::GeometryStore store;
    core::io::populate_store(store, doc);
    core::NativeKernel2D kernel;
    core::text::set_field_context(core::text::field_context_of(store, kernel, o.input));
    core::TextCheckOptions options;
    options.lines = o.check_lines;
    if (o.plot.area == PlotRequest::Area::Window) {
        options.window = std::pair<core::Vec2, core::Vec2>{{o.plot.win[0], o.plot.win[1]}, {o.plot.win[2], o.plot.win[3]}};
    }
    const core::TextCheckReport report = core::check_text(store, kernel, options);
    if (o.check_json) {
        out = core::text_check_json(report, o.input);
    } else {
        out = o.input + ": " + r.message + "\n" + core::text_check_text(report, o.input);
        out += o.input + ": " + std::to_string(report.runs.size()) + (report.runs.size() == 1 ? " text" : " texts") +
               " checked, " +
               (report.problems.empty() ? std::string("no problems")
                                        : std::to_string(report.problems.size()) +
                                              (report.problems.size() == 1 ? " problem" : " problems")) +
               "\n";
    }
    return report.problems.empty() ? kExitOk : kExitProblems;
}

} // namespace musacad::app
