// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/command/command_registry.hpp"

#include <algorithm>
#include <cctype>

#include "musacad/command/block_commands.hpp"
#include "musacad/command/compare_commands.hpp"
#include "musacad/command/constraint_commands.hpp"
#include "musacad/command/commands.hpp"
#include "musacad/command/canvas_messages.hpp"
#include "musacad/command/dyn_fields.hpp"
#include "musacad/core/dimension.hpp"

namespace musacad::command {

namespace {
std::string upper(std::string_view s) {
    std::string r(s);
    std::transform(r.begin(), r.end(), r.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return r;
}
struct CommandToken {
    std::string key;
    std::string prefix;
    bool standard = false;
};

CommandToken command_token(std::string_view text) {
    CommandToken token;
    bool global = false;
    std::size_t at = 0;
    while (at < text.size()) {
        if (text[at] == '.' && !token.standard) token.standard = true;
        else if (text[at] == '_' && !global) global = true;
        else break;
        ++at;
    }
    token.key = upper(text.substr(at));
    token.prefix = text.substr(0, at);
    return token;
}
} // namespace

void CommandRegistry::register_command(std::initializer_list<std::string_view> aliases,
                                       Factory factory, std::string_view icon,
                                       std::string_view description) {
    // Instantiate once to capture the command's full name for suggestions.
    std::string name;
    if (std::unique_ptr<ICommand> probe = factory()) {
        name = probe->name();
    }
    // The first alias is the short form (e.g. "L" for LINE); it doubles as the
    // tooltip alias unless it equals the command name (no separate short form).
    const std::string primary = aliases.size() > 0 ? upper(*aliases.begin()) : name;
    const CommandInfo meta{name, primary, std::string(icon), std::string(description)};
    for (const std::string_view a : aliases) {
        const std::string key = upper(a);
        table_[key] = factory;
        info_[key] = meta;
        standard_table_[key] = factory;
        standard_info_[key] = meta;
        entries_.push_back(CommandSuggestion{key, name, std::string(description)});
    }
}

bool CommandRegistry::register_external_command(const CommandInfo& info, Factory factory) {
    const std::string name = upper(info.name);
    const std::string alias = upper(info.primary_alias);
    if (name.empty() || contains(name) || (!alias.empty() && contains(alias))) {
        return false;
    }
    for (const std::string& key : {alias, name}) {
        if (key.empty() || table_.contains(key)) {
            continue; // no short form, or the same as the name
        }
        table_[key] = factory;
        info_[key] = info;
        standard_table_[key] = factory;
        standard_info_[key] = info;
        entries_.push_back(CommandSuggestion{key, name, info.description});
    }
    return true;
}

bool CommandRegistry::add_alias(std::string_view alias, std::string_view command) {
    const std::string key = upper(alias);
    const auto token = command_token(command);
    const auto& source = token.standard ? standard_table_ : table_;
    const auto it = source.find(token.key);
    if (key.empty() || key.front() == '.' || key.front() == '_' || it == source.end()) {
        return false;
    }
    Factory factory = it->second; // copied before table_ can rehash
    const CommandInfo meta = *(find(command));
    table_[key] = std::move(factory);
    info_[key] = meta;
    const auto e = std::find_if(entries_.begin(), entries_.end(), [&](const CommandSuggestion& s) { return s.alias == key; });
    if (e == entries_.end()) {
        entries_.push_back(CommandSuggestion{key, meta.name, meta.description});
    } else {
        e->name = meta.name;
        e->description = meta.description;
    }
    return true;
}

std::vector<std::pair<std::string, std::string>> parse_pgp(std::string_view text) {
    std::vector<std::pair<std::string, std::string>> out;
    const auto trim = [](std::string_view s) {
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())) != 0) {
            s.remove_prefix(1);
        }
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())) != 0) {
            s.remove_suffix(1);
        }
        return s;
    };
    while (!text.empty()) {
        const std::size_t nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        if (const std::size_t semi = line.find(';'); semi != std::string_view::npos) {
            line = line.substr(0, semi);
        }
        const std::size_t comma = line.find(',');
        if (comma == std::string_view::npos) {
            continue;
        }
        const std::string_view alias = trim(line.substr(0, comma));
        std::string_view command = trim(line.substr(comma + 1));
        if (alias.empty() || command.empty() || command.front() != '*') {
            continue;
        }
        command = trim(command.substr(1));
        if (const std::size_t end = command.find_first_of(" \t,"); end != std::string_view::npos) {
            command = command.substr(0, end);
        }
        if (!command.empty() && alias.find_first_of(" \t") == std::string_view::npos) {
            out.emplace_back(upper(alias), upper(command));
        }
    }
    return out;
}

const CommandInfo* CommandRegistry::find(std::string_view alias) const {
    const auto token = command_token(alias);
    const auto& info = token.standard ? standard_info_ : info_;
    const auto it = info.find(token.key);
    return it == info.end() ? nullptr : &it->second;
}

std::unique_ptr<ICommand> CommandRegistry::create(std::string_view alias) const {
    const auto token = command_token(alias);
    const auto& table = token.standard ? standard_table_ : table_;
    const auto it = table.find(token.key);
    return it == table.end() ? nullptr : it->second();
}

bool CommandRegistry::contains(std::string_view alias) const {
    return find(alias) != nullptr;
}

std::vector<CommandSuggestion> CommandRegistry::commands() const {
    std::vector<CommandSuggestion> out;
    for (const CommandSuggestion& e : entries_) {
        if (!e.name.empty() && std::none_of(out.begin(), out.end(), [&](const CommandSuggestion& o) { return o.name == e.name; })) {
            out.push_back(CommandSuggestion{e.name, e.name, e.description});
        }
    }
    std::sort(out.begin(), out.end(), [](const CommandSuggestion& a, const CommandSuggestion& b) { return a.name < b.name; });
    return out;
}

std::vector<std::string> CommandRegistry::aliases_of(std::string_view name) const {
    std::vector<std::string> out;
    for (const CommandSuggestion& e : entries_) {
        if (e.name == name && std::find(out.begin(), out.end(), e.alias) == out.end()) {
            out.push_back(e.alias);
        }
    }
    return out;
}

std::vector<CommandSuggestion> CommandRegistry::suggest(std::string_view prefix) const {
    const auto token = command_token(prefix);
    const std::string& p = token.key;
    std::vector<CommandSuggestion> out;
    if (p.empty()) {
        return out;
    }
    const auto starts_with = [](const std::string& s, const std::string& pre) {
        return s.size() >= pre.size() && s.compare(0, pre.size(), pre) == 0;
    };
    const auto& info = token.standard ? standard_info_ : info_;
    for (const auto& [alias, metadata] : info) {
        if (starts_with(alias, p) || starts_with(upper(metadata.name), p)) {
            out.push_back({alias, metadata.name, metadata.description});
        }
    }
    // Order: alias-prefix matches first, then by alias length (short aliases
    // first), then alphabetically. Stable, deterministic for the dropdown.
    std::sort(out.begin(), out.end(), [&](const CommandSuggestion& a, const CommandSuggestion& b) {
        const bool ap = starts_with(a.alias, p);
        const bool bp = starts_with(b.alias, p);
        if (ap != bp) {
            return ap;
        }
        if (a.alias.size() != b.alias.size()) {
            return a.alias.size() < b.alias.size();
        }
        return a.alias < b.alias;
    });
    out.erase(std::unique(out.begin(), out.end(),
                          [](const CommandSuggestion& a, const CommandSuggestion& b) {
                              return a.alias == b.alias;
                          }),
              out.end());
    for (auto& suggestion : out) suggestion.alias = token.prefix + suggestion.alias;
    return out;
}

CommandRegistry CommandRegistry::make_default() {
    CommandRegistry r;
    // The alias table: classic AutoCAD aliases -> command factory + ribbon icon + a one-line
    // description (the single source of command truth -- the ribbon reads icon + tooltip from
    // here). Icons are Musa-authored SVGs under assets/ribbon/ ("" => placeholder square).
    using A = std::initializer_list<std::string_view>;
    const auto reg = [&](A aliases, CommandRegistry::Factory f, std::string_view icon,
                         std::string_view desc) { r.register_command(aliases, std::move(f), icon, desc); };

    // --- Draw ---
    reg({"L", "LINE"}, [] { return std::make_unique<LineCommand>(); }, "assets/ribbon/line.svg",
        "Create a series of straight-line segments (Close, Undo; Enter continues the last line or arc).");
    reg({"C", "CIRCLE"}, [] { return std::make_unique<CircleCommand>(); }, "assets/ribbon/circle.svg",
        "Draw a circle by centre and radius or diameter, two or three points, or tangent to objects.");
    reg({"EL", "ELLIPSE"}, [] { return std::make_unique<EllipseCommand>(); },
        "assets/ribbon/ellipse.svg", "Draw an ellipse or an elliptical arc.");
    reg({"SPL", "SPLINE"}, [] { return std::make_unique<SplineCommand>(); },
        "assets/ribbon/spline.svg", "Draw a spline through fit points or by control vertices.");
    reg({"PL", "PLINE"}, [] { return std::make_unique<PolylineCommand>(); },
        "assets/ribbon/polyline.svg",
        "Draw a connected sequence of line and arc segments as one object (Arc, Close, Length, Undo).");
    reg({"A", "ARC"}, [] { return std::make_unique<ArcCommand>(); }, "assets/ribbon/arc.svg",
        "Draw an arc by three points, or from a start, centre or end with an angle, chord, direction or radius.");
    reg({"REC", "RECTANGLE", "RECTANG"}, [] { return std::make_unique<RectangleCommand>(); },
        "assets/ribbon/rectangle.svg", "Draw a rectangle from two opposite corners.");

    // --- Edit / view ---
    reg({"E", "ERASE"}, [] { return std::make_unique<EraseCommand>(); }, "assets/ribbon/erase.svg",
        "Delete selected objects from the drawing.");
    reg({"U", "UNDO"}, [] { return std::make_unique<UndoCommand>(); }, "assets/ribbon/undo.svg",
        "Reverse the most recent action.");
    reg({"Z", "ZOOM"}, [] { return std::make_unique<ZoomCommand>(); }, "assets/ribbon/zoom.svg",
        "Zoom in or out to change the view magnification.");

    // --- Modify (Phase 7) ---
    reg({"M", "MOVE"}, [] { return std::make_unique<MoveCommand>(); }, "assets/ribbon/move.svg",
        "Move selected objects a specified distance and direction.");
    reg({"CO", "CP", "COPY"}, [] { return std::make_unique<CopyCommand>(); },
        "assets/ribbon/copy.svg", "Duplicate selected objects at a specified offset.");
    reg({"PELLIPSE"}, [] { return std::make_unique<PellipseCommand>(); }, "",
        "1 makes ELLIPSE draw a polyline of arcs, 0 a true ellipse.");
    reg({"MIRRTEXT"}, [] { return std::make_unique<MirrtextCommand>(); }, "",
        "Whether MIRROR reflects text (1) or keeps it readable (0).");
    reg({"MI", "MIRROR"}, [] { return std::make_unique<MirrorCommand>(); },
        "assets/ribbon/mirror.svg", "Create a mirror-image copy of objects across an axis.");
    reg({"OFFSETGAPTYPE"}, [] { return std::make_unique<OffsetGapTypeCommand>(); }, "",
        "What joins a polyline's segments where an offset has parted them: 0 extend, 1 arc, 2 bevel.");
    reg({"O", "OFFSET"}, [] { return std::make_unique<OffsetCommand>(); }, "assets/ribbon/offset.svg",
        "Create a parallel copy of a curve at a specified distance.");
    reg({"TR", "TRIM"}, [] { return std::make_unique<TrimCommand>(); }, "assets/ribbon/trim.svg",
        "Trim objects to meet the edges of other objects.");
    using LK = LayToolCommand::Kind;
    reg({"LAYOFF"}, [] { return std::make_unique<LayToolCommand>(LK::Off); }, "assets/ribbon/layer-off.svg",
        "Turn off the layer of each object picked.");
    reg({"LAYFRZ"}, [] { return std::make_unique<LayToolCommand>(LK::Freeze); }, "assets/ribbon/layer-freeze.svg",
        "Freeze the layer of each object picked.");
    reg({"LAYLCK"}, [] { return std::make_unique<LayToolCommand>(LK::Lock); }, "assets/ribbon/layer-lock.svg",
        "Lock the layer of the object picked.");
    reg({"LAYULK"}, [] { return std::make_unique<LayToolCommand>(LK::Unlock); }, "assets/ribbon/layer-unlock.svg",
        "Unlock the layer of the object picked.");
    reg({"LAYMCUR"}, [] { return std::make_unique<LayToolCommand>(LK::MakeCurrent); },
        "assets/ribbon/layer-current.svg", "Make the layer of the object picked the current layer.");
    reg({"LAYCUR"}, [] { return std::make_unique<LayToolCommand>(LK::ToCurrent); }, "assets/ribbon/layer-change.svg",
        "Move the selected objects to the current layer.");
    reg({"LAYISO"}, [] { return std::make_unique<LayToolCommand>(LK::Isolate); }, "assets/ribbon/layer-iso.svg",
        "Turn off every layer but those of the selected objects.");
    reg({"LAYUNISO"}, [] { return std::make_unique<LayToolCommand>(LK::Unisolate); }, "assets/ribbon/layer-uniso.svg",
        "Turn back on the layers the last LAYISO turned off.");
    reg({"LAYON"}, [] { return std::make_unique<LayToolCommand>(LK::AllOn); }, "assets/ribbon/layer-on.svg", "Turn on every layer.");
    reg({"HELP", "?"}, [] { return std::make_unique<HelpCommand>(); }, "", "Open the command reference (F1).");
    reg({"MOCORO"}, [] { return std::make_unique<MocoroCommand>(); }, "",
        "Move, rotate and scale the selection in one command, with copies if asked.");
    reg({"TABLESTYLE", "TS"}, [] { return std::make_unique<TableStyleUiCommand>(); }, "assets/ribbon/table-style.svg",
        "Create, change and set the current table style.");
    reg({"GD", "GRADIENT"}, [] { return std::make_unique<HatchCommand>(false, true); }, "assets/ribbon/gradient.svg",
        "Fill an enclosed area or selected objects with a gradient.");
    reg({"TCOUNT"}, [] { return std::make_unique<TextCountUiCommand>(); }, "",
        "Number texts in order: the number before, after or instead of the text, or in place of a search string.");
    reg({"TEXTFIT"}, [] { return std::make_unique<TextFitUiCommand>(); }, "",
        "Stretch or shrink a text between two points by its width factor.");
    reg({"GATTE"}, [] { return std::make_unique<GlobalAttEditUiCommand>(); }, "",
        "Change an attribute's value on every reference of a block.");
    reg({"VPSCALE"}, [] { return std::make_unique<VpScaleUiCommand>(); }, "",
        "Report the scale of a layout viewport.");
    reg({"TXTEXP"}, [] { return std::make_unique<TextExplodeUiCommand>(); }, "",
        "Turn text into polylines: the strokes of its letters, or their outlines in a TrueType font.");
    reg({"FLATTEN"}, [] { return std::make_unique<FlattenUiCommand>(); }, "",
        "Set the elevation and thickness of the selected polylines to 0.");
    reg({"CHANGE", "-CH"}, [] { return std::make_unique<ChangeUiCommand>(); }, "",
        "Change lines' ends, circles' radii, texts and blocks by a point, or their properties.");
    reg({"HATCHEDIT", "HE"}, [] { return std::make_unique<HatchEditUiCommand>(); }, "",
        "Edit a hatch: its pattern, scale and angle, or a new boundary round it.");
    // The file commands, as AutoCAD names them; the window carries them out.
    const auto file_cmd = [&](std::initializer_list<std::string_view> names, const char* action, const char* icon,
                              const char* what) {
        const std::string name(*names.begin());
        const std::string act(action);
        reg(names, [name, act] { return std::make_unique<WindowActionCommand>(name, act); }, icon, what);
    };
    file_cmd({"NEW"}, "NEW", "assets/ribbon/new.svg", "Start a new drawing.");
    file_cmd({"OPEN"}, "OPEN", "assets/ribbon/open.svg", "Open a drawing.");
    file_cmd({"QSAVE"}, "QSAVE", "assets/ribbon/save.svg", "Save the drawing under its name (Save As the first time).");
    file_cmd({"SAVEAS", "SAVE"}, "SAVEAS", "assets/ribbon/saveas.svg", "Save the drawing under a name you choose.");
    file_cmd({"CLOSE"}, "CLOSE", "", "Close the drawing in front.");
    file_cmd({"ALIASEDIT"}, "ALIASEDIT", "assets/ribbon/aliases.svg",
             "Edit your command aliases: an alias of your own for any command, kept in your PGP file.");
    file_cmd({"REINIT"}, "REINIT", "", "Read your command aliases (the PGP file) again.");
    file_cmd({"MLEADERSTYLE", "MLS"}, "MLEADERSTYLE", "assets/ribbon/mleader-style.svg",
             "Open the Multileader Style Manager: the styles new multileaders take.");
    file_cmd({"SYSVDLG"}, "SYSVDLG", "assets/ribbon/sysvars.svg",
             "Open the System Variables window: every system variable with its value, to see and change.");
    file_cmd({"MLSTYLE"}, "MLSTYLE", "",
             "Open the Multiline Style window: the styles multilines are drawn in -- their lines, ends, joints and fill.");
    file_cmd({"CUI"}, "CUI", "assets/ribbon/keyboard.svg",
             "Customize the user interface: keyboard shortcuts of your own for any command, and command aliases.");
    file_cmd({"TOOLPALETTES", "TP"}, "TOOLPALETTES", "assets/ribbon/tool-palettes.svg",
             "Open the Tool Palettes: commands, hatches and the drawing's blocks a click away (Ctrl+3).");
    file_cmd({"TOOLPALETTESCLOSE"}, "TOOLPALETTESCLOSE", "", "Close the Tool Palettes.");
    reg({"UCS"}, [] { return std::make_unique<UcsUiCommand>(); }, "assets/ribbon/ucs.svg",
        "Move or turn the coordinate system you draw in.");
    reg({"UCSICON"}, [] { return std::make_unique<UcsIconCommand>(); }, "assets/ribbon/ucs-icon.svg",
        "Show or hide the UCS icon, at the origin or in the lower-left corner.");
    reg({"WORKSPACE"}, [] { return std::make_unique<WorkspaceCommand>(); }, "",
        "Make a workspace current, or save, rename, delete or list them.");
    reg({"WSCURRENT"}, [] { return std::make_unique<WorkspaceCommand>(WorkspaceCommand::Mode::Current); }, "",
        "The current workspace.");
    reg({"WSSAVE"}, [] { return std::make_unique<WorkspaceCommand>(WorkspaceCommand::Mode::Save); }, "",
        "Save the palettes, the ribbon and the Quick Access Toolbar as they are, as a workspace.");
    file_cmd({"CLOSEALL"}, "CLOSEALL", "", "Close every open drawing.");
    file_cmd({"QUIT", "EXIT"}, "QUIT", "", "Quit Musa CAD, asking to save what is not saved.");
    file_cmd({"IMPORT", "IMP", "DXFIN"}, "IMPORT", "assets/ribbon/import.svg", "Bring a DXF file into the drawing.");
    file_cmd({"EXPORT", "EXP", "DXFOUT"}, "EXPORT", "assets/ribbon/export.svg", "Write the drawing to a DXF file.");
    file_cmd({"PNGOUT", "IMAGEOUT"}, "PNGOUT", "assets/ribbon/image.svg",
             "Save the drawing, a part of it or the layout in front as a PNG image.");
    file_cmd({"JPGOUT"}, "JPGOUT", "assets/ribbon/image.svg",
             "Save the drawing, a part of it or the layout in front as a JPEG image.");
    file_cmd({"SVGOUT"}, "SVGOUT", "assets/ribbon/file-svg.svg",
             "Save the drawing, a part of it or the layout in front as an SVG file, in millimetres.");
    file_cmd({"EXPORTPDF"}, "EXPORTPDF", "assets/ribbon/file-pdf.svg",
             "Save the layout in front, or the model, as a PDF file.");
    file_cmd({"ETRANSMIT"}, "ETRANSMIT", "assets/ribbon/etransmit.svg",
             "Pack the drawing with every file it uses into a folder or a ZIP file.");
    file_cmd({"SPELL", "SP"}, "SPELL", "assets/ribbon/spell.svg",
             "Check the spelling of the drawing's text.");
    file_cmd({"SCRIPT", "SCR"}, "SCRIPT", "assets/ribbon/script.svg", "Run a script: a .scr text file of commands, as they are typed.");
    file_cmd({"RESUME"}, "RESUME", "", "Go on with a script that Escape or an error stopped.");
    file_cmd({"RSCRIPT"}, "RSCRIPT", "", "Run the last script again from its start.");
    reg({"DELAY"}, [] { return std::make_unique<DelayCommand>(); }, "", "Pause a script, for a number of milliseconds.");
    reg({"-PLOT"}, [] { return std::make_unique<PlotFileCommand>(); }, "assets/ribbon/plot.svg",
        "Plot to a file at the command line: the layout, a page setup and the file name.");
    reg({"-SMARTPLOT"}, [] { return std::make_unique<SmartPlotFileCommand>(); }, "assets/ribbon/smart-plot.svg",
        "Plot every sheet found by its frame, from the command line: what to look for and the PDF or folder.");
    reg({"PAGESETUP"}, [] { return std::make_unique<WindowCommand>("PAGESETUP", &ViewControl::page_setup_manager); },
        "assets/ribbon/pagesetup.svg", "Name, change and delete page setups, and choose the one PLOT starts from.");
    reg({"STYLESMANAGER"}, [] { return std::make_unique<WindowCommand>("STYLESMANAGER", &ViewControl::plot_style_manager); },
        "assets/ribbon/plot-styles.svg", "Make, edit and import plot style tables (.ctb), which say how each color plots.");
    reg({"PUBLISH"}, [] { return std::make_unique<WindowCommand>("PUBLISH", &ViewControl::publish); },
        "assets/ribbon/batch-plot.svg", "Plot the layouts and drawings chosen in one go: to one PDF, a PDF each or a printer.");
    file_cmd({"SMARTPLOT"}, "SMARTPLOT", "assets/ribbon/smart-plot.svg",
             "Find the sheets of a drawing by their title block frames and plot them all, each at its own paper and scale.");
    file_cmd({"MODULES"}, "MODULES", "assets/ribbon/modules.svg",
             "Install, see and remove modules, which add commands for one kind of work.");
    file_cmd({"PLOTTERMANAGER"}, "PLOTTERMANAGER", "assets/ribbon/plotter.svg",
             "Make and edit plotters: a printer or PDF files, with paper sizes of its own.");
    reg({"PREVIEW", "PRE"}, [] { return std::make_unique<PlotPreviewCommand>(); }, "assets/ribbon/preview.svg",
        "Show the plot as it will come out, with the last plot's settings.");
    reg({"FIND"}, [] { return std::make_unique<FindCommand>(); }, "",
        "Find text in the drawing and replace it.");
    reg({"TCASE"}, [] { return std::make_unique<TextCaseCommand>(); }, "",
        "Change the case of the selected text: Sentence, lower, UPPER, Title or tOGGLE.");
    reg({"BREAKLINE"}, [] { return std::make_unique<BreaklineCommand>(); }, "",
        "Draw a break line: a polyline with a zigzag break symbol.");
    reg({"SKETCH"}, [] { return std::make_unique<SketchCommand>(); }, "",
        "Draw freehand: press and drag; each stroke becomes lines, a polyline or a spline.");
    reg({"ADDSELECTED"}, [] { return std::make_unique<AddSelectedCommand>(); }, "",
        "Draw an object of the kind picked, on its layer and with its colour, linetype and lineweight.");
    reg({"LAYWALK"}, [] { return std::make_unique<LayerWalkCommand>(); }, "",
        "Show only the layers chosen in a list, one or several at a time.");
    reg({"LAYERP"}, [] { return std::make_unique<LayerPreviousCommand>(false); }, "assets/ribbon/layer-previous.svg",
        "Put the layer settings back as they were before the last change.");
    reg({"LAYERPMODE"}, [] { return std::make_unique<LayerPreviousCommand>(true); }, "",
        "Whether LAYERP keeps track of layer changes.");
    reg({"-LAYERSTATE"}, [] { return std::make_unique<LayerStateCommand>(false); }, "",
        "Named layer states at the command line.");
    reg({"LAYERSTATE", "LAS"}, [] { return std::make_unique<LayerStateCommand>(true); }, "assets/ribbon/layer-states.svg",
        "Save, restore, rename and delete named layer states.");
    reg({"LAYTHW"}, [] { return std::make_unique<LayToolCommand>(LK::AllThaw); }, "assets/ribbon/layer-thaw.svg", "Thaw every layer.");
    reg({"TRIMEXTENDMODE"},
        [] { return std::make_unique<IntVarCommand>("TRIMEXTENDMODE", 0, 1, &TrimCommand::s_mode_); }, "",
        "TRIM and EXTEND's mode: 1 Quick (every object an edge), 0 Standard (edges chosen first).");
    reg({"EDGEMODE"}, [] { return std::make_unique<IntVarCommand>("EDGEMODE", 0, 1, &TrimCommand::s_edgemode_); },
        "", "Whether TRIM and EXTEND's chosen edges count along their extension (1) or only as drawn (0).");
    reg({"PROJMODE"}, [] { return std::make_unique<IntVarCommand>("PROJMODE", 0, 2, &TrimCommand::s_projmode_); },
        "", "TRIM and EXTEND's projection: 0 None, 1 UCS, 2 View (a 2D drawing is the same in all three).");
    reg({"J", "JOIN"}, [] { return std::make_unique<JoinCommand>(); }, "assets/ribbon/join.svg",
        "Join collinear or connected objects into a single object.");

    // --- Modify (Phase 10) ---
    reg({"RO", "ROTATE"}, [] { return std::make_unique<RotateCommand>(); },
        "assets/ribbon/rotate.svg", "Rotate selected objects around a base point.");
    reg({"SC", "SCALE"}, [] { return std::make_unique<ScaleCommand>(); }, "assets/ribbon/scale.svg",
        "Resize selected objects uniformly about a base point.");
    reg({"-PURGE"}, [] { return std::make_unique<PurgeCommand>(false); }, "assets/ribbon/purge.svg",
        "Purge from the command line: the type, the names (wild cards), and Verify each name.");
    reg({"PU", "PURGE"}, [] { return std::make_unique<PurgeCommand>(true); },
        "assets/ribbon/purge.svg", "Remove unused blocks, layers, styles, linetypes and other named items from the drawing.");
    reg({"AL", "ALIGN"}, [] { return std::make_unique<AlignCommand>(); },
        "assets/ribbon/align.svg",
        "Move, rotate and optionally scale a selection onto two destination points.");
    reg({"LEN", "LENGTHEN"}, [] { return std::make_unique<LengthenCommand>(); },
        "assets/ribbon/lengthen.svg", "Change the length of a line or arc.");
    reg({"BR", "BREAK"}, [] { return std::make_unique<BreakCommand>(false); },
        "assets/ribbon/break.svg", "Break a curve between two points.");
    reg({"BREAKATPOINT"}, [] { return std::make_unique<BreakCommand>(true); },
        "assets/ribbon/break-point.svg", "Split a curve at one point, leaving no gap.");
    reg({"ML", "MLINE"}, [] { return std::make_unique<MlineCommand>(); }, "",
        "Draw a multiline: parallel lines along a path, in a multiline style ([Justification/Scale/STyle]).");
    reg({"MLEDIT"}, [] { return std::make_unique<MleditCommand>(false); }, "",
        "Edit multilines: crosses, tees, a corner joint, vertices added or deleted, cuts and welds.");
    reg({"-MLEDIT"}, [] { return std::make_unique<MleditCommand>(true); }, "",
        "MLEDIT on the command line: [CC/OC/MC/CT/OT/MT/CJ/AV/DV/CS/CA/WA].");
    reg({"XL", "XLINE"}, [] { return std::make_unique<XlineCommand>(false); },
        "assets/ribbon/xline.svg", "Draw an infinite construction line.");
    reg({"RAY"}, [] { return std::make_unique<XlineCommand>(true); },
        "assets/ribbon/ray.svg", "Draw a semi-infinite construction line.");
    reg({"WIPEOUT"}, [] { return std::make_unique<WipeoutCommand>(); }, "",
        "Mask what lies beneath a polygon (text and objects drawn after it show); [Frames] and [Polyline].");
    reg({"FIELD"}, [] { return std::make_unique<FieldCommand>(); }, "",
        "Place text showing the date, time, file name or login, refreshed on regen.");
    reg({"OS", "OSNAP", "DDOSNAP", "DS", "DSETTINGS", "SE", "DDRMODES", "RM"},
        [] { return std::make_unique<OsnapCommand>(); }, "",
        "Open the Drafting Settings: snap and grid, polar tracking, object snaps, dynamic input.");
    using TrackVar = TrackingVarCommand::Var;
    reg({"POLARANG"}, [] { return std::make_unique<TrackingVarCommand>(TrackVar::PolarAng); }, "",
        "The polar tracking increment angle, in degrees.");
    reg({"POLARADDANG"}, [] { return std::make_unique<TrackingVarCommand>(TrackVar::PolarAddAng); }, "",
        "Additional polar tracking angles, separated by semicolons.");
    reg({"POLARMODE"}, [] { return std::make_unique<TrackingVarCommand>(TrackVar::PolarMode); }, "",
        "Polar tracking: 1 relative angles, 2 object snap tracking along every polar angle, 4 additional angles.");
    reg({"POLARDIST"}, [] { return std::make_unique<TrackingVarCommand>(TrackVar::PolarDist); }, "",
        "The PolarSnap distance.");
    reg({"SNAPTYPE"}, [] { return std::make_unique<TrackingVarCommand>(TrackVar::SnapType); }, "",
        "The snap type: 0 the snap grid, 1 PolarSnap.");
    reg({"AUTOSNAP"}, [] { return std::make_unique<TrackingVarCommand>(TrackVar::AutoSnap); }, "",
        "AutoSnap and AutoTrack: 8 polar tracking, 16 object snap tracking.");
    reg({"TEMPOVERRIDES"}, [] { return std::make_unique<TrackingVarCommand>(TrackVar::TempOverrides); }, "",
        "Whether the temporary override keys (Shift, Shift + A, ...) are read.");
    reg({"OSMODE"}, [] { return std::make_unique<OsmodeCommand>(); }, "",
        "The running object snaps as a bit sum (1 END, 2 MID, 4 CEN, 8 NOD, 16 QUA, 32 INT, ...).");
    reg({"-OSNAP"}, [] { return std::make_unique<OsnapModesCommand>(); }, "",
        "Set the running object snaps from a list of modes.");
    reg({"LAYMRG", "-LAYMRG"}, [] { return std::make_unique<LayerMergeUiCommand>(false); }, "assets/ribbon/layer-props.svg",
        "Merge layers: their objects moved to a target layer.");
    reg({"LAYDEL", "-LAYDEL"}, [] { return std::make_unique<LayerMergeUiCommand>(true); }, "assets/ribbon/layer-props.svg",
        "Delete the objects on layers.");
    reg({"BEDIT", "BE"}, [] { return std::make_unique<BlockEditUiCommand>(BlockEditUiCommand::Mode::Open); },
        "assets/ribbon/block-edit.svg", "Open the Block Editor on a block: its objects to edit, the rest of the drawing hidden.");
    reg({"-BEDIT"}, [] { return std::make_unique<BlockEditUiCommand>(BlockEditUiCommand::Mode::OpenTyped); }, "",
        "Open the Block Editor on the block named at the command line.");
    reg({"BCLOSE"}, [] { return std::make_unique<BlockEditUiCommand>(BlockEditUiCommand::Mode::Close); }, "assets/ribbon/block-close.svg",
        "Close the Block Editor, saving the block or not.");
    reg({"BSAVE"}, [] { return std::make_unique<BlockEditUiCommand>(BlockEditUiCommand::Mode::Save); }, "assets/ribbon/save.svg",
        "Save the block in the Block Editor, which stays open.");
    reg({"BTESTBLOCK"}, [] { return std::make_unique<BlockEditUiCommand>(BlockEditUiCommand::Mode::Test); },
        "assets/ribbon/block-test.svg", "Try the current block in a temporary session without changing its definition.");
    reg({"BCLOSETEST"}, [] { return std::make_unique<BlockEditUiCommand>(BlockEditUiCommand::Mode::CloseTest); },
        "assets/ribbon/block-close.svg", "Discard test changes and return to the Block Editor.");
    reg({"BPARAMETER"}, [] { return std::make_unique<BlockParameterUiCommand>(); }, "assets/ribbon/block-parameter.svg",
        "Add a parameter to the block: what its references can set, such as a length, an angle, a flip or a visibility.");
    reg({"BACTION", "BACTIONTOOL"}, [] { return std::make_unique<BlockActionUiCommand>(); }, "assets/ribbon/block-action.svg",
        "Say what a parameter does to the block's objects: move, stretch, scale, array, rotate or flip them.");
    reg({"BVSTATE"}, [] { return std::make_unique<BlockStateUiCommand>(false); }, "assets/ribbon/block-states.svg",
        "The block's visibility states: make, rename, order and delete them.");
    reg({"-BVSTATE"}, [] { return std::make_unique<BlockStateUiCommand>(true); }, "",
        "The block's visibility states at the command line.");
    reg({"BVHIDE"}, [] { return std::make_unique<BlockVisibilityUiCommand>(true); }, "assets/ribbon/block-hide.svg",
        "Hide objects in the current visibility state of the block, or in every one.");
    reg({"BVSHOW"}, [] { return std::make_unique<BlockVisibilityUiCommand>(false); }, "assets/ribbon/block-show.svg",
        "Show objects hidden in the current visibility state of the block, or in every one.");
    reg({"RESETBLOCK"}, [] { return std::make_unique<ResetBlockUiCommand>(); }, "",
        "Put dynamic block references back to the block's own values.");
    reg({"EXTRIM"}, [] { return std::make_unique<ExtrimUiCommand>(); }, "",
        "Trim everything crossing a cutting edge on one side of it.");
    reg({"VPSYNC"}, [] { return std::make_unique<VpSyncUiCommand>(); }, "",
        "Line layout viewports up with a master viewport, at its scale.");
    reg({"XLIST"}, [] { return std::make_unique<XListCommand>(); }, "",
        "List an object nested in a block reference or xref: what it is, the block, its layer, colour and linetype.");
    reg({"ATTOUT"}, [] { return std::make_unique<AttFileCommand>(false); }, "",
        "Write the attribute values of block references to a tab-separated file, for a spreadsheet.");
    reg({"ATTIN"}, [] { return std::make_unique<AttFileCommand>(true); }, "",
        "Read attribute values back from a file ATTOUT wrote, and set them.");
    reg({"MPEDIT"}, [] { return std::make_unique<PeditCommand>(true); }, "",
        "Edit several polylines at once (PEDIT's Multiple).");
    reg({"DIMASSOC"}, [] { return std::make_unique<DimAssocUiCommand>(); }, "",
        "Whether the dimensions drawn follow the objects they measure.");
    reg({"BLOCKREPLACE"}, [] { return std::make_unique<BlockReplaceCommand>(true); }, "",
        "Replace every reference of one block by another.");
    reg({"-BLOCKREPLACE"}, [] { return std::make_unique<BlockReplaceCommand>(false); }, "",
        "Replace every reference of one block by another, at the command line.");
    reg({"HPASSOC"}, [] { return std::make_unique<HpAssocCommand>(); }, "",
        "Whether the hatches made follow their boundaries.");
    // The system variables that are numbers (SysVarCommand).
    const auto var = [&](const char* name, const char* help, SysVarCommand::Spec spec) {
        spec.name = name;
        reg({name}, [spec] { return std::make_unique<SysVarCommand>(spec); }, "", help);
    };
    var("3DOSMODE", "The 3D object snaps: 2 vertex, 4 midpoint on edge, 8 centre of face, 16 knot, 32 perpendicular, 64 nearest to face; 1 all off (F4).",
        {"", false, 0.0, 127.0, [](CommandContext&) { return static_cast<double>(threedosmode()); },
         [](CommandContext&, double v) { threedosmode() = static_cast<int>(v); }});
    var("UCSDETECT", "Dynamic UCS on (1) or off (0) (F6).",
        {"", false, 0.0, 1.0, [](CommandContext&) { return static_cast<double>(ucsdetect()); },
         [](CommandContext&, double v) { ucsdetect() = v != 0.0 ? 1 : 0; }});
    var("HPSEPARATE", "Whether one HATCH makes one hatch of the areas picked or selected (0), or one each (1).",
        {"", false, 0.0, 1.0, [](CommandContext&) { return hpseparate() ? 1.0 : 0.0; },
         [](CommandContext&, double v) { hpseparate() = v != 0.0; }});
    var("MEASUREMENT", "Imperial (0) or metric (1): the size of the standard hatch patterns and of the linetypes loaded from now on.",
        {"", false, 0.0, 1.0, [](CommandContext& ctx) { return static_cast<double>(ctx.units().measurement); },
         [](CommandContext& ctx, double v) {
             core::DrawingUnits u = ctx.units();
             u.measurement = static_cast<std::uint8_t>(v);
             ctx.submit(core::SetUnitsCommand{u});
             // CMLSCALE is 20 in a metric drawing and 1 in an imperial one: it follows while it
             // still has the other one's.
             const double other = v == 1.0 ? 1.0 : 20.0;
             if (ctx.mline_settings().scale == other) {
                 core::MLineStyleCommand c;
                 c.op = core::MLineStyleCommand::Op::Scale;
                 c.scale = v == 1.0 ? 20.0 : 1.0;
                 ctx.submit(std::move(c));
             }
         }});
    var("MEASUREINIT", "Imperial (0) or metric (1): what a new drawing's MEASUREMENT starts as.",
        {"", false, 0.0, 1.0, [](CommandContext&) { return static_cast<double>(measureinit()); },
         [](CommandContext& ctx, double v) {
             measureinit() = static_cast<int>(v);
             core::DimAssocCommand c;
             c.op = core::DimAssocCommand::Op::MeasureInit;
             c.value = static_cast<std::uint8_t>(v);
             ctx.submit(c);
         }});
    var("DYNPICOORDS", "Dynamic Input's second and next points as relative (0) or absolute (1) coordinates.",
        {"", false, 0.0, 1.0, [](CommandContext&) { return static_cast<double>(dynpicoords()); },
         [](CommandContext&, double v) { dynpicoords() = static_cast<int>(v); }});
    var("CMLJUST", "MLINE's justification: 0 Top, 1 Zero, 2 Bottom.",
        {"", false, 0.0, 2.0, [](CommandContext& ctx) { return static_cast<double>(ctx.mline_settings().justification); },
         [](CommandContext& ctx, double v) {
             core::MLineStyleCommand c;
             c.op = core::MLineStyleCommand::Op::Justification;
             c.justification = static_cast<std::uint8_t>(v);
             ctx.submit(std::move(c));
         }});
    var("CMLSCALE", "MLINE's scale: the multiline style's offsets times it (negative: the other way round).",
        {"", true, -1e9, 1e9, [](CommandContext& ctx) { return ctx.mline_settings().scale; },
         [](CommandContext& ctx, double v) {
             core::MLineStyleCommand c;
             c.op = core::MLineStyleCommand::Op::Scale;
             c.scale = v;
             ctx.submit(std::move(c));
         }});
    var("DYNDIGRIP", "The fields a grip's stretch shows: 1 the resulting length, 2 the length change, 4 the absolute angle, 8 the angle change, 16 an arc's radius (31).",
        {"", false, 0.0, 31.0, [](CommandContext&) { return static_cast<double>(dyndigrip()); },
         [](CommandContext&, double v) { dyndigrip() = static_cast<int>(v); }});
    var("DYNDIVIS", "How many of a grip's fields show: 0 the length change, 1 it and the resulting length, 2 all DYNDIGRIP asks for.",
        {"", false, 0.0, 2.0, [](CommandContext&) { return static_cast<double>(dyndivis()); },
         [](CommandContext&, double v) { dyndivis() = static_cast<int>(v); }});
    var("CLIPROMPTLINES", "How many lines of a command's answers the canvas shows for a few seconds when the command line is hidden (3; 0 shows none). F2 shows them all.",
        {"", false, 0.0, 50.0, [](CommandContext&) { return static_cast<double>(clipromptlines()); },
         [](CommandContext&, double v) { clipromptlines() = static_cast<int>(v); }});
    var("CLIPROMPTTIME", "How many seconds a one-line answer stays on the canvas before it fades (5); a longer text stays longer.",
        {"", false, 1.0, 60.0, [](CommandContext&) { return static_cast<double>(cliprompttime()); },
         [](CommandContext&, double v) { cliprompttime() = static_cast<int>(v); }});
    var("SPLINETYPE", "PEDIT Spline's curve: 5 a quadratic, 6 a cubic B-spline.",
        {"", false, 5.0, 6.0, [](CommandContext&) { return static_cast<double>(PeditCommand::s_splinetype_); },
         [](CommandContext&, double v) { PeditCommand::s_splinetype_ = static_cast<int>(v); }});
    var("SPLINESEGS", "The straight pieces a segment of a spline-fit polyline is drawn with (PEDIT Spline).",
        {"", false, 1.0, 32767.0, [](CommandContext&) { return static_cast<double>(PeditCommand::s_splinesegs_); },
         [](CommandContext&, double v) { PeditCommand::s_splinesegs_ = static_cast<int>(v); }});
    var("PEDITACCEPT", "Whether PEDIT turns a line or arc picked into a polyline without asking (1) or asks (0).",
        {"", false, 0.0, 1.0, [](CommandContext&) { return static_cast<double>(PeditCommand::s_peditaccept_); },
         [](CommandContext&, double v) { PeditCommand::s_peditaccept_ = static_cast<int>(v); }});
    var("TRIMMODE", "Whether FILLET and CHAMFER trim the objects to the corner (1) or leave them as they are (0).",
        {"", false, 0.0, 1.0, [](CommandContext&) { return FilletCommand::trimmode() ? 1.0 : 0.0; },
         [](CommandContext&, double v) { FilletCommand::trimmode() = v != 0.0; }});
    var("FILLETRAD", "The radius FILLET uses.",
        {"", true, 0.0, 0.0, [](CommandContext&) { return FilletCommand::filletrad(); },
         [](CommandContext&, double v) { FilletCommand::filletrad() = v; }});
    var("CHAMFERA", "CHAMFER's first distance.",
        {"", true, 0.0, 0.0, [](CommandContext&) { return ChamferCommand::chamfera(); },
         [](CommandContext&, double v) { ChamferCommand::chamfera() = v; }});
    var("CHAMFERB", "CHAMFER's second distance.",
        {"", true, 0.0, 0.0, [](CommandContext&) { return ChamferCommand::chamferb(); },
         [](CommandContext&, double v) { ChamferCommand::chamferb() = v; }});
    var("CHAMFERC", "CHAMFER's length, by the Angle method.",
        {"", true, 0.0, 0.0, [](CommandContext&) { return ChamferCommand::chamferc(); },
         [](CommandContext&, double v) { ChamferCommand::chamferc() = v; }});
    var("CHAMFERD", "CHAMFER's angle from the first line, by the Angle method.",
        {"", true, 0.0, 0.0, [](CommandContext&) { return ChamferCommand::chamferd(); },
         [](CommandContext&, double v) { ChamferCommand::chamferd() = v; }, true});
    var("CHAMMODE", "CHAMFER's method: 0 two distances, 1 a length and an angle.",
        {"", false, 0.0, 1.0, [](CommandContext&) { return ChamferCommand::chammode() ? 1.0 : 0.0; },
         [](CommandContext&, double v) { ChamferCommand::chammode() = v != 0.0; }});
    var("OFFSETDIST", "The distance OFFSET offers; a negative value offers Through.",
        {"", true, -1e300, 0.0,
         [](CommandContext&) { return OffsetCommand::offsetdist() > 0.0 ? OffsetCommand::offsetdist() : -1.0; },
         [](CommandContext&, double v) { OffsetCommand::offsetdist() = v > 0.0 ? v : 0.0; }});
    reg({"DIMDISASSOCIATE", "DDA"}, [] { return std::make_unique<DimDisassociateCommand>(); }, "",
        "Dimensions no longer follow the objects they measure.");
    reg({"DIMREASSOCIATE", "DRE"}, [] { return std::make_unique<DimDisassociateCommand>(true); }, "",
        "Dimensions follow the objects they measure again.");
    reg({"DIMREASSOC"}, [] { return std::make_unique<DimReassocCommand>(); }, "",
        "Take the text overrides off dimensions so they show their measurements again.");
    reg({"PE", "PEDIT"}, [] { return std::make_unique<PeditCommand>(); }, "assets/ribbon/polyline-edit.svg",
        "Edit a polyline, or several (Multiple): close/open, join, width, vertices, fit, spline, decurve, reverse.");
    reg({"ATTREDEF"}, [] { return std::make_unique<AttRedefCommand>(); }, "assets/ribbon/insert.svg",
        "Redefine a block from objects with attribute definitions; its references keep their values by tag.");
    reg({"DR", "DRAWORDER"}, [] { return std::make_unique<DrawOrderUiCommand>(); }, "assets/ribbon/draw-order.svg",
        "Draw the objects selected over or under the rest: Front, Back, or above or under objects you pick.");
    reg({"TEXTTOFRONT"}, [] { return std::make_unique<TextToFrontCommand>(false); }, "",
        "Draw the drawing's text, dimensions or leaders over everything else.");
    reg({"HATCHTOBACK"}, [] { return std::make_unique<TextToFrontCommand>(true); }, "",
        "Draw every hatch under everything else.");
    reg({"ATTSYNC"}, [] { return std::make_unique<AttSyncCommand>(); }, "assets/ribbon/attsync.svg",
        "Give a block's references its attributes as they are now; the values they have are kept.");
    reg({"B", "BLOCK", "-BLOCK"}, [] { return std::make_unique<BlockCommand>(); },
        "assets/ribbon/block.svg", "Make the selection a block definition (replaced by an insert).");
    reg({"ATT", "ATTDEF", "-ATTDEF"}, [] { return std::make_unique<AttdefCommand>(); },
        "assets/ribbon/attdef.svg",
        "Define a block attribute: modes, tag, prompt, default value and text placement.");
    reg({"ATTDISP"}, [] { return std::make_unique<AttdispCommand>(); }, "",
        "Attribute visibility: Normal (each attribute's own mode), ON or OFF for all.");
    reg({"EATTEDIT"}, [] { return std::make_unique<EatteditCommand>(); }, "assets/ribbon/attedit.svg",
        "Enhanced Attribute Editor: pick a block reference and edit its attribute values in a dialog.");
    reg({"BATTMAN"}, [] { return std::make_unique<BattmanCommand>(); }, "assets/ribbon/battman.svg",
        "Block Attribute Manager: edit, reorder, remove a block's attribute definitions and sync its references.");
    reg({"ATTEDIT", "-ATTEDIT"}, [] { return std::make_unique<AtteditCommand>(); }, "",
        "Change an attribute value on a block reference (one tag, or all).");
    reg({"REFEDIT"}, [] { return std::make_unique<RefeditCommand>(); }, "assets/ribbon/refedit.svg",
        "Edit a block definition in place: its members become a working set until REFCLOSE.");
    reg({"REFSET"}, [] { return std::make_unique<RefsetCommand>(); }, "",
        "Add objects to, or remove them from, the working set of the reference being edited.");
    reg({"REFCLOSE"}, [] { return std::make_unique<RefcloseCommand>(); }, "",
        "Save the working set back into the block definition, or discard the changes.");
    reg({"IAT", "IMAGEATTACH", "-IMAGEATTACH"}, [] { return std::make_unique<ImageAttachCommand>(); }, "",
        "Attach a raster image (PNG, JPEG, BMP, ...): file, embed or reference, insertion point, scale, rotation.");
    reg({"XC", "XCLIP"}, [] { return std::make_unique<XclipUiCommand>(); }, "assets/ribbon/imageclip.svg",
        "Show only part of a block reference or xref: a boundary, ON, OFF, Delete.");
    reg({"ICL", "IMAGECLIP"}, [] { return std::make_unique<ImageClipCommand>(); }, "",
        "Clip an image to a rectangular or polygonal boundary, or delete, switch on or off its boundary.");
    reg({"ISOPLANE"}, [] { return std::make_unique<IsoPlaneCommand>(false); }, "",
        "The isometric plane: Left, Top or Right (F5 cycles them).");
    reg({"ISODRAFT"}, [] { return std::make_unique<IsoPlaneCommand>(true); }, "",
        "Isometric drafting on, in a plane (Left, Top, Right), or off (Orthographic).");
    using CPK = CurrentPropCommand::Kind;
    reg({"COL", "COLOR", "COLOUR"}, [] { return std::make_unique<CurrentPropCommand>(CPK::Color, "COLOR", true); },
        "assets/ribbon/color-swatch.svg", "The colour new objects take: the Select Color window.");
    reg({"-COLOR", "-COL", "-COLOUR"}, [] { return std::make_unique<CurrentPropCommand>(CPK::Color, "-COLOR", false); }, "",
        "The colour new objects take, on the command line.");
    reg({"CECOLOR"}, [] { return std::make_unique<CurrentPropCommand>(CPK::Color, "CECOLOR", false); }, "",
        "The colour new objects take: BYLAYER, BYBLOCK, a colour number or name.");
    reg({"CETRANSPARENCY"}, [] { return std::make_unique<CurrentPropCommand>(CPK::Transparency, "CETRANSPARENCY", false); }, "",
        "The transparency new objects take: ByLayer, ByBlock, or 0 to 90 percent.");
    reg({"LW", "LWEIGHT", "LINEWEIGHT"}, [] { return std::make_unique<CurrentPropCommand>(CPK::Lineweight, "LWEIGHT", true); },
        "assets/ribbon/lwt.svg", "The lineweight new objects take, and whether lineweights show: Lineweight Settings.");
    reg({"-LWEIGHT", "-LW"}, [] { return std::make_unique<CurrentPropCommand>(CPK::Lineweight, "-LWEIGHT", false); }, "",
        "The lineweight new objects take, on the command line.");
    reg({"CELWEIGHT"}, [] { return std::make_unique<CurrentPropCommand>(CPK::Lineweight, "CELWEIGHT", false); }, "",
        "The lineweight new objects take: -1 ByLayer, -3 Default, or hundredths of a millimetre.");
    reg({"LT", "LINETYPE", "LTYPE"}, [] { return std::make_unique<CurrentPropCommand>(CPK::Linetype, "LINETYPE", true); }, "",
        "The Linetype Manager: the linetypes, the current one, the linetype scales, and Load... from a .lin file.");
    reg({"-LINETYPE", "-LT"}, [] { return std::make_unique<CurrentPropCommand>(CPK::Linetype, "-LINETYPE", false); }, "",
        "Linetypes on the command line: ? lists them, Load brings them from a .lin file, Create makes one, Set makes one current.");
    reg({"CELTYPE"}, [] { return std::make_unique<CurrentPropCommand>(CPK::Linetype, "CELTYPE", false); }, "",
        "The linetype new objects take.");
    reg({"LWDISPLAY"}, [] { return std::make_unique<LwDisplayCommand>(); }, "",
        "Lineweights shown on screen or not (LWT on the status bar).");
    reg({"REN", "RENAME"}, [] { return std::make_unique<RenameCommand>(false); }, "",
        "Change the name of a block, dimension style, layer, text style, table style or view.");
    reg({"-RENAME", "-REN"}, [] { return std::make_unique<RenameCommand>(true); }, "",
        "Change the name of a block, dimension style, layer, text style, table style or view; the same prompts as RENAME.");
    reg({"NCOPY"}, [] { return std::make_unique<NcopyCommand>(); }, "",
        "Copy objects out of a block reference, leaving the reference as it is.");
    reg({"DX", "DATAEXTRACTION", "EATTEXT"}, [] { return std::make_unique<DataExtractionCommand>(); }, "assets/ribbon/data-extract.svg",
        "Count blocks by their attributes, or objects by their properties, into a table or a CSV file.");
    reg({"-DATAEXTRACTION"}, [] { return std::make_unique<DataExtractionCommand>(false); }, "",
        "Data extraction on the command line.");
    reg({"DBLIST"}, [] { return std::make_unique<DbListCommand>(); }, "", "List every object in the drawing.");
    reg({"PLAN"}, [] { return std::make_unique<PlanCommand>(); }, "", "The drawing seen from above, its extents in view.");
    reg({"DIMREGEN"}, [] { return std::make_unique<RegenCommand>(); }, "", "Redraw the dimensions (with the drawing).");
    reg({"SETVAR", "SET"}, [] { return std::make_unique<SetVarCommand>(); }, "",
        "Change a system variable by its name.");
    reg({"NAVBAR"}, [] { return std::make_unique<NavBarCommand>(); }, "assets/ribbon/nav-bar.svg",
        "Show or hide the navigation bar: Pan and the Zoom tools at the drawing's right edge.");
    reg({"DIMEX"}, [] { return std::make_unique<DimStyleFileCommand>(false); }, "",
        "Write dimension styles to a file, for another drawing to take in with DIMIM.");
    reg({"DIMIM"}, [] { return std::make_unique<DimStyleFileCommand>(true); }, "",
        "Take in the dimension styles of a file DIMEX wrote.");
    reg({"TFRAMES"}, [] { return std::make_unique<ToggleFramesUiCommand>(); }, "",
        "Turn the frames of wipeouts and images off, or on again.");
    reg({"UPDATEFIELD"}, [] { return std::make_unique<UpdateFieldCommand>(); }, "assets/ribbon/update-fields.svg",
        "Work out the fields in the selected objects again.");
    reg({"IMAGEFRAME"}, [] { return std::make_unique<ImageFrameCommand>(); }, "",
        "Image frames: hidden, shown and plotted, or shown on screen only.");
    reg({"COMPARE", "-COMPARE"}, [] { return std::make_unique<CompareUiCommand>(); }, "assets/ribbon/compare.svg",
        "Show what changed between this drawing and another, in a drawing of its own.");
    reg({"COMPARENEXT"}, [] { return std::make_unique<CompareStepUiCommand>(true); }, "assets/ribbon/compare.svg",
        "Zoom to the next change of a comparison.");
    reg({"COMPAREPREV", "COMPAREPREVIOUS"}, [] { return std::make_unique<CompareStepUiCommand>(false); },
        "assets/ribbon/compare.svg", "Zoom to the change before of a comparison.");
    reg({"XR", "XREF", "-XREF"}, [] { return std::make_unique<XrefCommand>(); }, "assets/ribbon/xref.svg",
        "External references: attach or overlay a drawing as a block that follows its file; bind, detach, path, reload, unload, ?.");
    reg({"VPCLIP"}, [] { return std::make_unique<VpclipUiCommand>(); }, "",
        "Another boundary for a layout viewport: a closed object or a polygon; Delete for a rectangle.");
    reg({"MVIEW", "MV"}, [] { return std::make_unique<MviewCommand>(); }, "",
        "A viewport on the layout showing model space: two corners, Fit, a polygon or an object; ON, OFF, Scale, Center, Lock.");
    reg({"MSPACE", "MS"}, [] { return std::make_unique<MspaceCommand>(); }, "",
        "Edit model space through a viewport; PSPACE returns to the sheet with the view you leave.");
    reg({"VPORTS", "-VPORTS", "VIEWPORTS"}, [] { return std::make_unique<VportsCommand>(); }, "assets/ribbon/vports-named.svg",
        "Tiled model-space viewports: split the current one in 2, 3 or 4; SIngle; Join; Save, "
        "Restore, Delete and ? for named configurations.");
    reg({"VPLAYER"}, [] { return std::make_unique<VplayerCommand>(); }, "",
        "Layer visibility per viewport: Freeze / Thaw layers in the current, all or a picked "
        "viewport; Reset, Newfrz, Vpvisdflt, ?.");
    reg({"LAYOUT", "LO"}, [] { return std::make_unique<LayoutCommand>(); }, "",
        "Layouts (paper space sheets): Copy, Delete, New, Rename, Set, ?.");
    reg({"MODEL"}, [] { return std::make_unique<ModelSpaceCommand>(false); }, "",
        "Switch to model space.");
    reg({"PSPACE", "PS"}, [] { return std::make_unique<ModelSpaceCommand>(true); }, "",
        "Switch to paper space (the first layout).");
    reg({"I", "INSERT", "-INSERT"}, [] { return std::make_unique<InsertCommand>(); },
        "assets/ribbon/insert.svg", "Insert a block by name with scale and rotation.");
    reg({"W", "WBLOCK"}, [] { return std::make_unique<WblockCommand>(); }, "",
        "Write a block, or the whole drawing, to a .musa file.");
    reg({"P", "PAN"}, [] { return std::make_unique<PanCommand>(false); }, "", "Move the view with a drag.");
    reg({"-P", "-PAN"}, [] { return std::make_unique<PanCommand>(true); }, "",
        "Move the view by a displacement: a base point and a second point.");
    reg({"RE", "REGEN", "REA", "REGENALL", "R", "REDRAW", "RA", "REDRAWALL"}, [] { return std::make_unique<RegenCommand>(); }, "",
        "Rebuild and redraw the scene.");
    reg({"-ST", "-STYLE"}, [] { return std::make_unique<StyleCommand>(false); }, "",
        "Text styles at the command line: name, font, height, width factor and oblique angle.");
    reg({"ST", "STYLE"}, [] { return std::make_unique<StyleCommand>(true); }, "",
        "Create or change a named text style and make it current.");
    reg({"COPYCLIP"}, [] { return std::make_unique<ClipCopyCommand>(false, false); }, "",
        "Copy the selected objects to the clipboard (Ctrl+C), for this drawing, another one, or another program as a picture.");
    reg({"CUTCLIP"}, [] { return std::make_unique<ClipCopyCommand>(true, false); }, "",
        "Cut the selected objects to the clipboard (Ctrl+X).");
    reg({"COPYBASE"}, [] { return std::make_unique<ClipCopyCommand>(false, true); }, "",
        "Copy the selected objects to the clipboard with a base point to paste them by.");
    reg({"CUTBASE"}, [] { return std::make_unique<ClipCopyCommand>(true, true); }, "",
        "Cut the selected objects to the clipboard with a base point to paste them by.");
    reg({"PASTECLIP"}, [] { return std::make_unique<PasteClipCommand>(false); }, "",
        "Paste the clipboard (Ctrl+V): drawing objects, an image, or text as multiline text.");
    reg({"PASTEORIG"}, [] { return std::make_unique<PasteClipCommand>(true); }, "",
        "Paste copied objects at the coordinates they had.");
    reg({"PASTEBLOCK"}, [] { return std::make_unique<PasteClipCommand>(false, true); }, "",
        "Paste copied objects as one block at a point.");
    reg({"D", "DST", "DDIM", "DIMSTYLE"}, [] { return std::make_unique<DimStyleCommand>(true); }, "",
        "Create and change dimension styles: text, arrows, units and colours, and the current style.");
    reg({"-DIMSTYLE"}, [] { return std::make_unique<DimStyleCommand>(false); }, "",
        "Save, restore or list dimension styles at the command line.");
    for (const char* var : core::kDimVars) {
        reg({var}, [var] { return std::make_unique<DimVarCommand>(var); }, "",
            "Set a dimension variable of the current dimension style.");
    }
    reg({"UN", "UNITS"}, [] { return std::make_unique<UnitsCommand>(true); }, "",
        "Set the display format and precision of lengths and angles (the Drawing Units dialog).");
    reg({"-DWGUNITS", "DWGUNITS"}, [] { return std::make_unique<DwgUnitsCommand>(); }, "",
        "Take the drawing to another unit, scaling its objects to match.");
    reg({"-UNITS"}, [] { return std::make_unique<UnitsCommand>(false); }, "",
        "Set the units from the command line: the numbered format tables, angle base and direction.");
    reg({"INSUNITS"}, [] { return std::make_unique<InsunitsCommand>(); }, "",
        "The drawing unit blocks and images are scaled to on insertion (0 unitless, 4 millimeters, 1 inches ...).");
    reg({"SELECT"}, [] { return std::make_unique<SelectCommand>(); }, "assets/ribbon/quick-select.svg",
        "Select objects with AutoCAD's keywords (Window, Crossing, Fence, WPolygon, ALL, Last, Previous ...); the set stays for the next command.");
    reg({"SELECTSIMILAR"}, [] { return std::make_unique<SelectSimilarCommand>(); }, "assets/ribbon/quick-select.svg",
        "Select every object of the same kind and properties as the selected ones (SELECTSIMILARMODE).");
    reg({"SELECTSIMILARMODE"}, [] { return std::make_unique<SelectSimilarModeCommand>(); }, "",
        "Which properties SELECTSIMILAR compares: a bit sum (1 colour, 2 layer, 4 linetype, 8 linetype scale, 16 lineweight, 64 style, 128 name).");
    reg({"QSELECT"}, [] { return std::make_unique<QSelectCommand>(false); }, "assets/ribbon/quick-select.svg",
        "Select by object type and property (the Quick Select dialog).");
    reg({"FILTER", "FI"}, [] { return std::make_unique<QSelectCommand>(true); }, "assets/ribbon/quick-select.svg",
        "Select by several type and property conditions at once.");
    reg({"ISOLATEOBJECTS"}, [] { return std::make_unique<IsolateCommand>(0); }, "",
        "Hide everything but the selected objects until UNISOLATEOBJECTS.");
    reg({"HIDEOBJECTS"}, [] { return std::make_unique<IsolateCommand>(1); }, "",
        "Hide the selected objects until UNISOLATEOBJECTS.");
    reg({"UNISOLATEOBJECTS", "UNHIDEOBJECTS"}, [] { return std::make_unique<IsolateCommand>(2); }, "",
        "Show the objects ISOLATEOBJECTS or HIDEOBJECTS hid.");
    reg({"OOPS"}, [] { return std::make_unique<OopsCommand>(); }, "assets/ribbon/undo.svg",
        "Bring back the objects the last ERASE removed, keeping everything done since.");
    reg({"PICKBOX"}, [] { return std::make_unique<SelectionSettingCommand>("PICKBOX"); }, "",
        "The pick aperture in pixels (0 to 50).");
    reg({"PICKFIRST"}, [] { return std::make_unique<SelectionSettingCommand>("PICKFIRST"); }, "",
        "1: objects selected before a command are what it works on; 0: every command asks Select objects.");
    reg({"PICKADD"}, [] { return std::make_unique<SelectionSettingCommand>("PICKADD"); }, "",
        "2 (default): a click adds to the selection and Shift+click removes; 0: a click replaces it.");
    reg({"PICKAUTO"}, [] { return std::make_unique<SelectionSettingCommand>("PICKAUTO"); }, "",
        "Whether a click on empty space starts a window or crossing box (0 off, 1 on).");
    reg({"PICKDRAG"}, [] { return std::make_unique<SelectionSettingCommand>("PICKDRAG"); }, "",
        "How a selection box is drawn: 0 click and click, 1 press and drag, 2 both (press-and-drag is a lasso).");
    reg({"HIGHLIGHT"}, [] { return std::make_unique<SelectionSettingCommand>("HIGHLIGHT"); }, "",
        "Whether selected objects are highlighted (0 off, 1 on).");
    reg({"SELECTIONPREVIEW"}, [] { return std::make_unique<SelectionSettingCommand>("SELECTIONPREVIEW"); }, "",
        "Highlight the objects a selection box or lasso would select while it is dragged: 0 off, 1 when no command is active, 2 when a command asks, 3 both.");
    reg({"SELECTIONCYCLING"}, [] { return std::make_unique<SelectionSettingCommand>("SELECTIONCYCLING"); }, "",
        "Overlapping objects under a pick: 2 offers the list (Ctrl+W toggles), 0 picks the nearest.");
    reg({"TRANSPARENCYDISPLAY"}, [] { return std::make_unique<SelectionSettingCommand>("TRANSPARENCYDISPLAY"); }, "",
        "Layer transparency on screen: 1 shown, 0 every object opaque (TPY on the status bar).");
    reg({"GRIPS"}, [] { return std::make_unique<SelectionSettingCommand>("GRIPS"); }, "",
        "Grips on the selected objects: 1 shown, 0 none.");
    reg({"SAVETIME"}, [] { return std::make_unique<SelectionSettingCommand>("SAVETIME"); }, "",
        "The minutes between automatic saves of the drawings with unsaved changes (0 to 600; 0: off).");
    reg({"GRIPSIZE"}, [] { return std::make_unique<SelectionSettingCommand>("GRIPSIZE"); }, "",
        "The size of a grip, in pixels from its centre to its edge (1 to 255).");
    reg({"GRIPCOLOR"}, [] { return std::make_unique<SelectionSettingCommand>("GRIPCOLOR"); }, "",
        "The colour of the grips, an AutoCAD colour number (1 to 255).");
    reg({"GRIPHOT"}, [] { return std::make_unique<SelectionSettingCommand>("GRIPHOT"); }, "",
        "The colour of a grip picked, an AutoCAD colour number (1 to 255).");
    reg({"GRIPHOVER"}, [] { return std::make_unique<SelectionSettingCommand>("GRIPHOVER"); }, "",
        "The colour of a grip under the cursor, an AutoCAD colour number (1 to 255).");
    reg({"GRIPOBJLIMIT"}, [] { return std::make_unique<SelectionSettingCommand>("GRIPOBJLIMIT"); }, "",
        "No grips when more objects than this are selected (0: grips however many).");
    reg({"DYNMODE"}, [] { return std::make_unique<SelectionSettingCommand>("DYNMODE"); }, "",
        "Dynamic Input: 1 pointer input, 2 dimensional input, 3 both; 0 turns it off. While it is off the value reads as a negative number, such as -3, and F12 turns it back on.");
    reg({"DYNPROMPT"}, [] { return std::make_unique<SelectionSettingCommand>("DYNPROMPT"); }, "",
        "Dynamic Input shows the command's prompt at the cursor (1) or only the value (0).");
    reg({"DYNPIFORMAT"}, [] { return std::make_unique<SelectionSettingCommand>("DYNPIFORMAT"); }, "",
        "Pointer input shows a next point polar (0, distance<angle) or Cartesian (1, x,y).");
    reg({"AUDIT"}, [] { return std::make_unique<AuditDrawingCommand>(); }, "",
        "Check the drawing for bad references and structure; optionally fix them.");
    reg({"FILL"}, [] { return std::make_unique<FillCommand>(false); }, "",
        "Whether wide polylines, solids and hatches are filled (ON) or outlined (OFF).");
    reg({"FILLMODE"}, [] { return std::make_unique<FillCommand>(true); }, "",
        "Whether wide polylines, solids and hatches are filled (1) or outlined (0).");
    reg({"PLINEWID"}, [] { return std::make_unique<PlinewidCommand>(); }, "",
        "The width new polylines start with.");
    reg({"DO", "DONUT"}, [] { return std::make_unique<DonutCommand>(); },
        "assets/ribbon/donut.svg", "Draw a filled ring (or disc) from inside/outside diameters.");
    reg({"-V", "-VIEW"}, [] { return std::make_unique<ViewCommand>(false); }, "",
        "Named views at the command line: ?, Delete, Restore, Save, Window.");
    reg({"NEWVIEW"}, [] { return std::make_unique<NewViewCommand>(); }, "assets/ribbon/view-new.svg", "Save the current view under a name.");
    reg({"BURST"}, [] { return std::make_unique<ExplodeCommand>(true); }, "",
        "Explode blocks, keeping their attribute values as text.");
    reg({"TEXTMASK"}, [] { return std::make_unique<TextMaskUiCommand>(); }, "",
        "Put a wipeout behind the selected text.");
    reg({"SPLINEDIT", "SPE"}, [] { return std::make_unique<SplineEditUiCommand>(); }, "",
        "Edit a spline: its control points, reverse it, or make it a polyline.");
    reg({"DIMINSPECT"}, [] { return std::make_unique<DimInspectUiCommand>(true); }, "assets/ribbon/dim-inspect.svg",
        "Make the selected dimensions inspection dimensions: a frame, a label and an inspection rate.");
    reg({"-DIMINSPECT"}, [] { return std::make_unique<DimInspectUiCommand>(false); }, "",
        "Add or remove inspection data on dimensions from the command line.");
    reg({"DIMBREAK"}, [] { return std::make_unique<DimBreakUiCommand>(); }, "assets/ribbon/dim-break.svg",
        "Break a dimension's lines where objects cross them, or take the breaks away.");
    reg({"DIMJOGLINE", "DJL"}, [] { return std::make_unique<DimJogLineCommand>(); }, "assets/ribbon/dim-jogline.svg",
        "Add a jog to a linear or aligned dimension's line, or take one away.");
    reg({"V", "VIEW"}, [] { return std::make_unique<ViewCommand>(true); },
        "assets/ribbon/view.svg", "Save, restore or delete named views.");
    reg({"G", "GROUP"}, [] { return std::make_unique<GroupCommand>(); },
        "assets/ribbon/group.svg", "Make the selected objects a named group.");
    reg({"UNGROUP"}, [] { return std::make_unique<UngroupCommand>(); },
        "assets/ribbon/ungroup.svg", "Dissolve a group.");
    reg({"-GROUP", "-G"}, [] { return std::make_unique<DashGroupCommand>(); }, "assets/ribbon/group.svg",
        "Group options from the command line: ?, Order, Add, Remove, Explode, REName, Selectable, Create.");
    reg({"GROUPEDIT"}, [] { return std::make_unique<GroupEditCommand>(); }, "assets/ribbon/group-edit.svg",
        "Add objects to a group, remove objects from it, or rename it.");
    reg({"PICKSTYLE"}, [] { return std::make_unique<PickStyleCommand>(); }, "",
        "Whether picking a group member selects the whole group.");
    reg({"REVCLOUD"}, [] { return std::make_unique<RevcloudCommand>(); },
        "assets/ribbon/revcloud.svg", "Draw a revision cloud, or turn an object into one.");
    reg({"X", "EXPLODE"}, [] { return std::make_unique<ExplodeCommand>(); },
        "assets/ribbon/explode.svg", "Break compound objects into their components.");
    reg({"POL", "POLYGON"}, [] { return std::make_unique<PolygonCommand>(); },
        "assets/ribbon/polygon.svg", "Draw a regular polygon by centre or by one edge.");
    reg({"MULTIPLE"}, [] { return std::make_unique<MultipleCommand>(); }, "",
        "Repeat a command until Esc (MULTIPLE POINT places point after point).");
    reg({"PDMODE"}, [] { return std::make_unique<PointDisplayCommand>(PointDisplayCommand::Var::Mode); }, "",
        "How points are drawn: 0 a dot, 1 nothing, 2 a plus, 3 a cross, 4 a tick; +32 in a circle, +64 in a square.");
    reg({"PDSIZE"}, [] { return std::make_unique<PointDisplayCommand>(PointDisplayCommand::Var::Size); }, "",
        "The size of point markers: in drawing units, or 0 or less for a size on screen.");
    reg({"PTYPE", "DDPTYPE"}, [] { return std::make_unique<PointDisplayCommand>(PointDisplayCommand::Var::Both); }, "",
        "The point display mode and size (PDMODE and PDSIZE).");
    reg({"TEXTSIZE"}, [] { return std::make_unique<TextSizeCommand>(); }, "", "The height TEXT offers for new text.");
    reg({"INSUNITSDEFSOURCE"}, [] { return std::make_unique<UnitsDefaultCommand>(false); }, "",
        "The units a unitless drawing inserted or attached is taken to be in.");
    reg({"INSUNITSDEFTARGET"}, [] { return std::make_unique<UnitsDefaultCommand>(true); }, "",
        "The units this drawing is taken to be in, when it is unitless, for inserts and xrefs.");
    file_cmd({"DATALINK", "DL"}, "DATALINK", "assets/ribbon/data-link.svg",
             "Open the Data Link Manager: links from tables to CSV files of data.");
    reg({"DATALINKUPDATE", "DLU"}, [] { return std::make_unique<DataLinkUpdateUiCommand>(); }, "assets/ribbon/table.svg",
        "Read linked tables again from their files, or write them back.");
    reg({"BASE"}, [] { return std::make_unique<BaseCommand>(); }, "assets/ribbon/base-point.svg",
        "Set the drawing's insertion base point: where it sits when inserted into another drawing.");
    reg({"LIMITS"}, [] { return std::make_unique<LimitsCommand>(); }, "",
        "The drawing's limits, and whether points outside them are refused.");
    reg({"PO", "POINT"}, [] { return std::make_unique<PointCommand>(); },
        "assets/ribbon/point.svg", "Place point objects; Esc ends.");
    reg({"DIV", "DIVIDE"}, [] { return std::make_unique<DivideCommand>(false); },
        "assets/ribbon/divide.svg", "Mark a curve into a number of equal segments with points.");
    reg({"ME", "MEASURE"}, [] { return std::make_unique<DivideCommand>(true); },
        "assets/ribbon/measure.svg", "Mark a curve at set intervals with points.");
    // The AutoCAD array family. ARRAY/-ARRAY ask for the type; the three ARRAY* forms
    // go straight to their own prompts. -ARRAY always makes separate copies.
    reg({"AR", "ARRAY"}, [] { return std::make_unique<ArrayCommand>(); },
        "assets/ribbon/array.svg",
        "Create a rectangular, path or polar pattern of copies.");
    reg({"-ARRAY"}, [] { return std::make_unique<ArrayClassicCommand>(); },
        "assets/ribbon/array.svg",
        "Create a rectangular or polar pattern of copies, by the classic prompts.");
    reg({"ARRAYRECT"}, [] { return std::make_unique<ArrayCommand>(ArrayCommand::Type::Rect); },
        "assets/ribbon/array.svg",
        "Create a rectangular pattern of copies in rows and columns.");
    reg({"ARRAYPOLAR"}, [] { return std::make_unique<ArrayCommand>(ArrayCommand::Type::Polar); },
        "assets/ribbon/array.svg", "Create a circular pattern of copies about a centre point.");
    reg({"ARRAYPATH"}, [] { return std::make_unique<ArrayCommand>(ArrayCommand::Type::Path); },
        "assets/ribbon/array.svg", "Distribute copies evenly along a path curve.");
    reg({"ARRAYEDIT"}, [] { return std::make_unique<ArrayEditCommand>(); }, "assets/ribbon/array.svg",
        "Change the items, rows, spacing or source objects of an associative array.");
    reg({"ARRAYCLOSE"}, [] { return std::make_unique<BlockEditUiCommand>(BlockEditUiCommand::Mode::Close); },
        "assets/ribbon/block-close.svg", "Finish editing the source objects of an array, saving the changes or not.");
    var("ARRAYASSOCIATIVITY", "Whether ARRAY makes one associative array (1) or separate copies (0).",
        {"", false, 0.0, 1.0, [](CommandContext&) { return ArrayCommand::associativity() ? 1.0 : 0.0; },
         [](CommandContext&, double v) { ArrayCommand::associativity() = v != 0.0; }});
    reg({"EX", "EXTEND"}, [] { return std::make_unique<TrimCommand>(true); },
        "assets/ribbon/extend.svg", "Extend objects to meet the edges of other objects.");
    reg({"F", "FILLET"}, [] { return std::make_unique<FilletCommand>(); }, "assets/ribbon/fillet.svg",
        "Round corners between two intersecting lines, arcs, or polylines.");
    reg({"CHA", "CHAMFER"}, [] { return std::make_unique<ChamferCommand>(); },
        "assets/ribbon/chamfer.svg", "Bevel corners between two intersecting lines.");
    reg({"MA", "MATCHPROP", "PAINTER"}, [] { return std::make_unique<MatchPropCommand>(); },
        "assets/ribbon/matchprop.svg",
        "Copy properties from a source object to one or more target objects.");
    reg({"-H", "-HATCH"}, [] { return std::make_unique<HatchCommand>(true); }, "",
        "Hatch at the command line: an internal point or the selected boundaries, with Properties.");
    reg({"H", "HATCH", "BHATCH"}, [] { return std::make_unique<HatchCommand>(); },
        "assets/ribbon/hatch.svg", "Fill an enclosed area with a pattern or solid color.");

    // --- Annotation (Phase 13) ---
    reg({"DT", "TEXT", "DTEXT"}, [] { return std::make_unique<TextCommand>(); }, "assets/ribbon/text.svg",
        "Create a single-line text object.");
    reg({"DLI", "DIMLINEAR"},
        [] { return std::make_unique<LinearDimensionCommand>(core::DimType::Linear, "DIMLINEAR"); },
        "assets/ribbon/dim-linear.svg", "Create a horizontal or vertical linear dimension.");
    reg({"DAL", "DIMALIGNED"},
        [] { return std::make_unique<LinearDimensionCommand>(core::DimType::Aligned, "DIMALIGNED"); },
        "assets/ribbon/dim-aligned.svg", "Create a dimension aligned with two points.");
    reg({"DRA", "DIMRADIUS"},
        [] { return std::make_unique<RadialDimensionCommand>(core::DimType::Radius, "DIMRADIUS"); },
        "assets/ribbon/dim-radius.svg", "Create a radius dimension for a circle or arc.");
    reg({"DDI", "DIMDIAMETER"},
        [] {
            return std::make_unique<RadialDimensionCommand>(core::DimType::Diameter, "DIMDIAMETER");
        },
        "assets/ribbon/dim-diameter.svg", "Create a diameter dimension for a circle or arc.");
    reg({"DOR", "DIMORDINATE"}, [] { return std::make_unique<OrdinateDimensionCommand>(); },
        "assets/ribbon/dim-ordinate.svg", "Create an ordinate (X or Y datum) dimension.");
    reg({"DJO", "DIMJOGGED"}, [] { return std::make_unique<JoggedDimensionCommand>(); },
        "assets/ribbon/dim-jogged.svg", "Create a jogged radius dimension for a large arc.");
    reg({"DAR", "DIMARC"}, [] { return std::make_unique<ArcLengthDimensionCommand>(); },
        "assets/ribbon/dim-arc.svg", "Create an arc length dimension.");
    reg({"DAN", "DIMANGULAR"}, [] { return std::make_unique<AngularDimensionCommand>(); },
        "assets/ribbon/dim-angular.svg", "Create an angular dimension between two lines.");
    reg({"DIM"}, [] { return std::make_unique<DimCommand>(); }, "assets/ribbon/dim.svg",
        "Create a dimension suited to the selected object.");
    reg({"MLEADEREDIT", "MLE"}, [] { return std::make_unique<MLeaderEditUiCommand>(); }, "assets/ribbon/leader.svg",
        "Add leaders to a multileader, or take leaders away from it.");
    reg({"AIMLEADEREDITADD"}, [] { return std::make_unique<MLeaderEditUiCommand>(false, "AIMLEADEREDITADD"); },
        "assets/ribbon/mleader-add.svg", "Add Leader: another leader for a multileader, to its landing.");
    reg({"AIMLEADEREDITREMOVE"}, [] { return std::make_unique<MLeaderEditUiCommand>(true, "AIMLEADEREDITREMOVE"); },
        "assets/ribbon/mleader-remove.svg", "Remove Leader: take a leader away from a multileader.");
    reg({"RTEXT"}, [] { return std::make_unique<RTextCommand>(); }, "assets/ribbon/text.svg",
        "Place text that shows a file's contents (read again when the file changes) or a DIESEL expression.");
    reg({"SUPERHATCH"}, [] { return std::make_unique<SuperHatchUiCommand>(); }, "assets/ribbon/hatch.svg",
        "Fill an area with copies of a block or an image side by side, or with a wipeout.");
    reg({"ARCTEXT"}, [] { return std::make_unique<ArcTextUiCommand>(); }, "assets/ribbon/text.svg",
        "Place text along an arc, each character turned to it.");
    reg({"ALIGNSPACE"}, [] { return std::make_unique<AlignSpaceUiCommand>(); }, "",
        "Pan and scale a layout viewport so points of the model fall on points of the sheet.");
    reg({"LAYOUTMERGE", "-LAYOUTMERGE"}, [] { return std::make_unique<LayoutMergeCommand>(); }, "",
        "Merge layouts into one: their objects onto its sheet, and the layouts deleted.");
    reg({"MLEADERCOLLECT", "MLC"}, [] { return std::make_unique<MLeaderCollectCommand>(); }, "assets/ribbon/mleader-collect.svg",
        "Collects multileaders with blocks into one, the blocks in a row, a column or rows.");
    reg({"MLEADERALIGN", "MLA"}, [] { return std::make_unique<MLeaderAlignUiCommand>(); }, "assets/ribbon/mleader-align.svg",
        "Line up the text of the selected multileaders along a direction.");
    reg({"MLEADER", "MLD"}, [] { return std::make_unique<MLeaderCommand>(); }, "assets/ribbon/mleader.svg",
        "Draw a multileader: an arrowhead, a leader line and a landing, and its text.");
    reg({"LEADER"}, [] { return std::make_unique<LeaderCommand>(); }, "assets/ribbon/leader.svg",
        "Draw a leader line with an arrowhead and annotation.");
    // --- Dimension chaining (issue #28) ---
    reg({"DCO", "DIMCONTINUE"}, [] { return std::make_unique<ChainDimCommand>(false); },
        "assets/ribbon/dimcontinue.svg",
        "Continue a dimension chain from the last dimension's second extension line.");
    reg({"DIMLAYER"}, [] { return std::make_unique<DimLayerCommand>(); }, "",
        "The layer new dimensions go on; . for the current layer.");
    reg({"QDIM"}, [] { return std::make_unique<QuickDimUiCommand>(); }, "",
        "Dimension the selected geometry at once: a chain, staggered, from a baseline, ordinates, radii or diameters.");
    reg({"DED", "DIMEDIT"}, [] { return std::make_unique<DimEditTextCommand>(); }, "",
        "Put dimensions' text home, replace or rotate it, or slant their extension lines (Oblique).");
    reg({"DIMTED", "DIMTEDIT"}, [] { return std::make_unique<DimTextEditCommand>(); }, "",
        "Move or rotate a dimension's text, or slide it Left, Right or to the Center.");
    reg({"DIMSPACE"}, [] { return std::make_unique<DimSpaceCommand>(); }, "",
        "Space parallel dimensions evenly from a base dimension, or line them up with it.");
    reg({"DCE", "DIMCENTER"}, [] { return std::make_unique<DimCenterCommand>(); }, "",
        "Mark the centre of an arc or circle, with centre lines if asked.");
    reg({"DOV", "DIMOVERRIDE"}, [] { return std::make_unique<DimOverrideCommand>(); }, "",
        "Give dimensions settings of their own (DIMTXT, DIMASZ ...), or clear theirs.");
    // --- Modify and draw tools (issues #45, #55) ---
    reg({"LA", "LAYER"}, [] { return std::make_unique<LayerCommand>(true); }, "",
        "Open the Layer Properties Manager.");
    reg({"-LA", "-LAYER"}, [] { return std::make_unique<LayerCommand>(false); }, "",
        "Layers at the command line: make, set, add, rename, and switch them on, off, frozen, locked.");
    reg({"ORTHO"}, [] { return std::make_unique<DraftModeCommand>(DraftModeCommand::Mode::Ortho); }, "",
        "Turn orthogonal drawing on or off (F8).");
    reg({"SN", "SNAP"}, [] { return std::make_unique<DraftModeCommand>(DraftModeCommand::Mode::Snap); }, "",
        "Set the snap spacing, or turn grid snap on or off (F9).");
    reg({"GRID"}, [] { return std::make_unique<DraftModeCommand>(DraftModeCommand::Mode::Grid); }, "",
        "Show or hide the grid (F7).");
    reg({"REVERSE"}, [] { return std::make_unique<SelectThenCommand>(SelectThenCommand::Tool::Reverse); }, "",
        "Make lines, polylines and splines run the other way.");
    reg({"-OVERKILL", "OVERKILL"}, [] { return std::make_unique<SelectThenCommand>(SelectThenCommand::Tool::Overkill); }, "",
        "Delete duplicate objects and combine overlapping collinear lines.");
    reg({"COPYTOLAYER"}, [] { return std::make_unique<LayerCopyCommand>(true); }, "",
        "Copy objects to another layer, in place or moved.");
    reg({"LAYMCH"}, [] { return std::make_unique<LayerCopyCommand>(false); }, "",
        "Put objects on the layer of another object, or a layer named.");
    reg({"CHPROP"}, [] { return std::make_unique<ChPropCommand>(); }, "",
        "Change objects' colour, layer, linetype, linetype scale or lineweight at the command line.");
    reg({"BLEND"}, [] { return std::make_unique<BlendCurvesCommand>(); }, "",
        "A spline joining the ends of two objects, tangent (or smooth) to both.");
    reg({"REDO"}, [] { return std::make_unique<RedoStepsCommand>(false); }, "",
        "Redo the last step undone.");
    reg({"MREDO"}, [] { return std::make_unique<RedoStepsCommand>(true); }, "",
        "Redo several undone steps, or all of them.");
    reg({"TRACE"}, [] { return std::make_unique<TraceSolidCommand>(false); }, "",
        "Draw wide line segments (a polyline with a width).");
    reg({"SO", "SOLID"}, [] { return std::make_unique<TraceSolidCommand>(true); }, "",
        "Draw filled triangles and quadrilaterals.");
    reg({"CM", "CENTERMARK"}, [] { return std::make_unique<CenterBoundaryCommand>(CenterBoundaryCommand::Tool::CenterMark); }, "",
        "Mark the centres of circles and arcs, with centre lines.");
    reg({"CL", "CENTERLINE"}, [] { return std::make_unique<CenterBoundaryCommand>(CenterBoundaryCommand::Tool::CenterLine); }, "",
        "Draw the centre line between two lines.");
    reg({"CENTERDISASSOCIATE"}, [] { return std::make_unique<CenterObjectUiCommand>(core::CenterObjectCommand::Op::Disassociate); }, "",
        "Center marks and centerlines no longer follow the objects they are of.");
    reg({"CENTERREASSOCIATE"}, [] { return std::make_unique<CenterObjectUiCommand>(core::CenterObjectCommand::Op::Reassociate); }, "",
        "Make a center mark or centerline follow a circle, an arc or two lines.");
    reg({"CENTERRESET"}, [] { return std::make_unique<CenterObjectUiCommand>(core::CenterObjectCommand::Op::Reset); }, "",
        "Give center marks and centerlines their usual size again.");
    // --- Parametric (issue #70) ---
    reg({"GCCOINCIDENT"}, [] { return std::make_unique<ConstraintUiCommand>("GCCOINCIDENT", core::ConstraintKind::Coincident); },
        "assets/ribbon/c-coincident.svg", "Keep two points together, or a point on an object.");
    reg({"GCCOLLINEAR"}, [] { return std::make_unique<ConstraintUiCommand>("GCCOLLINEAR", core::ConstraintKind::Collinear); },
        "assets/ribbon/c-collinear.svg", "Keep two lines on one straight line.");
    reg({"GCCONCENTRIC"}, [] { return std::make_unique<ConstraintUiCommand>("GCCONCENTRIC", core::ConstraintKind::Concentric); },
        "assets/ribbon/c-concentric.svg", "Keep circles and arcs on one center.");
    reg({"GCEQUAL"}, [] { return std::make_unique<ConstraintUiCommand>("GCEQUAL", core::ConstraintKind::Equal); },
        "assets/ribbon/c-equal.svg", "Keep lines the same length, or circles and arcs the same radius.");
    reg({"GCFIX"}, [] { return std::make_unique<ConstraintUiCommand>("GCFIX", core::ConstraintKind::Fix); },
        "assets/ribbon/c-fix.svg", "Keep a point or an object where it is.");
    reg({"GCHORIZONTAL"}, [] { return std::make_unique<ConstraintUiCommand>("GCHORIZONTAL", core::ConstraintKind::Horizontal); },
        "assets/ribbon/c-horizontal.svg", "Keep a line, or two points, horizontal.");
    reg({"GCPARALLEL"}, [] { return std::make_unique<ConstraintUiCommand>("GCPARALLEL", core::ConstraintKind::Parallel); },
        "assets/ribbon/c-parallel.svg", "Keep two lines parallel.");
    reg({"GCPERPENDICULAR"}, [] { return std::make_unique<ConstraintUiCommand>("GCPERPENDICULAR", core::ConstraintKind::Perpendicular); },
        "assets/ribbon/c-perpendicular.svg", "Keep two lines at a right angle.");
    reg({"GCSYMMETRIC"}, [] { return std::make_unique<ConstraintUiCommand>("GCSYMMETRIC", core::ConstraintKind::Symmetric); },
        "assets/ribbon/c-symmetric.svg", "Keep two objects or points symmetric about a line.");
    reg({"GCSMOOTH"}, [] { return std::make_unique<ConstraintUiCommand>("GCSMOOTH", core::ConstraintKind::Smooth); },
        "assets/ribbon/c-smooth.svg", "Keep a spline joined to another spline, a line, an arc or a polyline with the same curvature.");
    reg({"GCTANGENT"}, [] { return std::make_unique<ConstraintUiCommand>("GCTANGENT", core::ConstraintKind::Tangent); },
        "assets/ribbon/c-tangent.svg", "Keep a circle or an arc tangent to a line, a circle or an arc.");
    reg({"GCVERTICAL"}, [] { return std::make_unique<ConstraintUiCommand>("GCVERTICAL", core::ConstraintKind::Vertical); },
        "assets/ribbon/c-vertical.svg", "Keep a line, or two points, vertical.");
    reg({"DCLINEAR"}, [] { return std::make_unique<ConstraintUiCommand>("DCLINEAR", core::ConstraintKind::DistanceX, true); },
        "assets/ribbon/dc-linear.svg", "Drive the horizontal or vertical distance between two points.");
    reg({"DCHORIZONTAL"}, [] { return std::make_unique<ConstraintUiCommand>("DCHORIZONTAL", core::ConstraintKind::DistanceX); },
        "assets/ribbon/dim-linear.svg", "Drive the horizontal distance between two points.");
    reg({"DCVERTICAL"}, [] { return std::make_unique<ConstraintUiCommand>("DCVERTICAL", core::ConstraintKind::DistanceY); },
        "assets/ribbon/dim-linear.svg", "Drive the vertical distance between two points.");
    reg({"DCALIGNED"}, [] { return std::make_unique<ConstraintUiCommand>("DCALIGNED", core::ConstraintKind::Distance); },
        "assets/ribbon/dc-aligned.svg", "Drive the distance between two points, or the length of a line.");
    reg({"DCRADIUS"}, [] { return std::make_unique<ConstraintUiCommand>("DCRADIUS", core::ConstraintKind::Radius); },
        "assets/ribbon/dc-radius.svg", "Drive the radius of a circle or an arc.");
    reg({"DCDIAMETER"}, [] { return std::make_unique<ConstraintUiCommand>("DCDIAMETER", core::ConstraintKind::Diameter); },
        "assets/ribbon/dc-diameter.svg", "Drive the diameter of a circle or an arc.");
    reg({"DCANGULAR"}, [] { return std::make_unique<ConstraintUiCommand>("DCANGULAR", core::ConstraintKind::Angle); },
        "assets/ribbon/dc-angular.svg", "Drive the angle between two lines.");
    reg({"GCON", "GEOMCONSTRAINT"}, [] { return std::make_unique<ConstraintUiCommand>("GEOMCONSTRAINT", ConstraintUiCommand::Start::AskGeometric); },
        "assets/ribbon/c-coincident.svg", "A geometric relation that objects keep: parallel, tangent, equal and others.");
    reg({"DCON", "DIMCONSTRAINT"}, [] { return std::make_unique<ConstraintUiCommand>("DIMCONSTRAINT", ConstraintUiCommand::Start::AskDimensional); },
        "assets/ribbon/dim-linear.svg", "A dimension that drives what it measures, by a number or an expression.");
    reg({"AUTOCONSTRAIN"}, [] { return std::make_unique<ConstraintSelectionCommand>(false); }, "assets/ribbon/auto-constrain.svg",
        "Constrain the selected objects the way they are drawn now.");
    reg({"DELCON", "DELCONSTRAINT"}, [] { return std::make_unique<ConstraintSelectionCommand>(true); },
        "assets/ribbon/delconstraint.svg", "Remove every constraint of the selected objects.");
    reg({"CBAR", "CONSTRAINTBAR"}, [] { return std::make_unique<ConstraintBarCommand>(); }, "assets/ribbon/constraint-marks.svg",
        "Show or hide the marks of the geometric constraints.");
    reg({"PAR", "PARAMETERS"}, [] { return std::make_unique<WindowCommand>("PARAMETERS", &ViewControl::parameters_manager); },
        "assets/ribbon/parameters.svg", "The Parameters Manager: named values and expressions behind the dimensional constraints.");
    reg({"-PAR", "-PARAMETERS"}, [] { return std::make_unique<ParametersUiCommand>(); }, "",
        "Make, edit, rename, delete and list parameters at the command line.");
    reg({"REG", "REGION"}, [] { return std::make_unique<RegionUiCommand>(RegionUiCommand::Tool::Region); }, "",
        "Make regions of closed shapes, or of objects whose ends meet.");
    reg({"UNI", "UNION"}, [] { return std::make_unique<RegionUiCommand>(RegionUiCommand::Tool::Union); }, "",
        "Join regions into one.");
    reg({"SU", "SUBTRACT"}, [] { return std::make_unique<RegionUiCommand>(RegionUiCommand::Tool::Subtract); }, "",
        "Take regions away from others.");
    reg({"IN", "INTERSECT"}, [] { return std::make_unique<RegionUiCommand>(RegionUiCommand::Tool::Intersect); }, "",
        "Keep only the area regions share.");
    reg({"BO", "-BOUNDARY", "BOUNDARY"}, [] { return std::make_unique<CenterBoundaryCommand>(CenterBoundaryCommand::Tool::Boundary); }, "",
        "Closed polylines round the area enclosing a point, and its islands.");
    reg({"DBA", "DIMBASELINE"}, [] { return std::make_unique<ChainDimCommand>(true); },
        "assets/ribbon/dimbaseline.svg",
        "Stack dimensions from a common first extension line.");

    // --- Inquiry (issue #30) ---
    reg({"DI", "DIST"}, [] { return std::make_unique<DistCommand>(); },
        "assets/ribbon/measure.svg", "Measure the distance and angle between two points, or along several (Multiple points).");
    reg({"ID"}, [] { return std::make_unique<IdCommand>(); }, "assets/ribbon/id-point.svg",
        "Report the coordinates of a point.");
    reg({"AA", "AREA"}, [] { return std::make_unique<AreaCommand>(); },
        "assets/ribbon/measure.svg", "The area and perimeter of an object or of picked points (Arc, Length, Undo), with Add and Subtract running totals.");
    reg({"LI", "LIST"}, [] { return std::make_unique<ListCommand>(); },
        "assets/ribbon/list.svg", "List the selected objects: kind, layer, space, handle, properties, geometry, area and perimeter.");
    reg({"MEA", "MEASUREGEOM"}, [] { return std::make_unique<MeasureGeomCommand>(); },
        "assets/ribbon/measure.svg", "Measure Distance, Radius, Angle, ARea or Volume, or click objects in Quick mode.");
    reg({"MASSPROP"}, [] { return std::make_unique<MassPropCommand>(); }, "assets/ribbon/measure.svg",
        "The area, perimeter, bounding box, centroid, moments of inertia and radii of gyration of closed shapes.");
    reg({"TIME"}, [] { return std::make_unique<TimeCommand>(); }, "",
        "The current time, the drawing's creation and last-saved times, the total editing time and the elapsed timer.");
    reg({"STATUS"}, [] { return std::make_unique<StatusCommand>(); }, "",
        "The drawing's object count, extents, drafting modes and current settings.");
    reg({"CAL"}, [] { return std::make_unique<CalCommand>(false); }, "assets/ribbon/calculator.svg",
        "Evaluate an expression: arithmetic, sin/cos/tan, sqrt, [x,y] points, dist, ang, vec, cvunit.");
    reg({"QC", "QUICKCALC"}, [] { return std::make_unique<CalCommand>(true); }, "assets/ribbon/calculator.svg",
        "The calculator palette: a number pad, scientific functions and unit conversion.");
    reg({"DWGPROPS"}, [] { return std::make_unique<DwgPropsCommand>(); }, "",
        "The drawing's properties: title, subject, author, keywords, comments and custom fields, with its statistics.");

    reg({"S", "STRETCH"}, [] { return std::make_unique<StretchCommand>(); },
        "assets/ribbon/stretch.svg",
        "Move the parts of objects inside a crossing window, keeping the rest anchored.");

    reg({"-TABLE"}, [] { return std::make_unique<TableCommand>(false); }, "assets/ribbon/table.svg",
        "Insert a table, asking its columns, rows and place on the command line.");
    reg({"TABLEEDIT"}, [] { return std::make_unique<TableEditCommand>(); }, "assets/ribbon/table.svg",
        "Edit the text of a table cell.");
    reg({"TABLEEXPORT"}, [] { return std::make_unique<TableExportUiCommand>(); }, "assets/ribbon/table.svg",
        "Write a table's cells to a CSV file.");
    reg({"TB", "TABLE"}, [] { return std::make_unique<TableCommand>(true); },
        "assets/ribbon/table.svg",
        "Insert a table of rows and columns for a BOM, revision block or parts list.");

    // --- GD&T (issue #8) ---
    reg({"TOL", "TOLERANCE"}, [] { return std::make_unique<ToleranceCommand>(); },
        "assets/ribbon/tolerance.svg",
        "Create a feature control frame with geometric tolerance symbols.");
    reg({"DATUM", "DIMDATUM"}, [] { return std::make_unique<DatumCommand>(); },
        "assets/ribbon/datum.svg", "Place a datum feature symbol with its leader triangle.");
    reg({"-MTEXT", "-T"}, [] { return std::make_unique<MTextCommand>(true); }, "",
        "Multiline text at the command line, line by line until an empty line.");
    reg({"MT", "MTEXT", "T"}, [] { return std::make_unique<MTextCommand>(); },
        "assets/ribbon/mtext.svg", "Create a multiline (paragraph) text object.");
    reg({"LE", "QLEADER", "QL"}, [] { return std::make_unique<QLeaderCommand>(); },
        "assets/ribbon/leader.svg", "Draw a quick leader with an arrowhead and annotation.");
    reg({"TEXTEDITMODE"}, [] { return std::make_unique<TextEditModeCommand>(); }, "",
        "Whether TEXTEDIT repeats (0) or edits one object (1).");
    reg({"JUSTIFYTEXT"}, [] { return std::make_unique<TextToolCommand>(TextToolCommand::Tool::Justify); }, "",
        "Change the justification of the selected text without moving it.");
    reg({"SCALETEXT"}, [] { return std::make_unique<TextToolCommand>(TextToolCommand::Tool::Scale); }, "",
        "Scale the selected text, each about a point of its own.");
    reg({"TXT2MTXT"}, [] { return std::make_unique<TextToolCommand>(TextToolCommand::Tool::ToMText); }, "",
        "Convert the selected single-line text to one multiline text.");
    reg({"ED", "TEXTEDIT", "DDEDIT"}, [] { return std::make_unique<TextEditCommand>(); },
        "assets/ribbon/text.svg", "Edit the contents of an existing text object.");
    reg({"PR", "PROPERTIES", "PROPS", "CH"}, [] { return std::make_unique<PropertiesCommand>(); },
        "assets/ribbon/properties.svg",
        "Open the Properties palette to view and edit object properties.");

    // --- File / settings ---
    reg({"DWGIN"}, [] { return std::make_unique<DwgInCommand>(); }, "assets/ribbon/import.svg",
        "Import geometry from a DWG file.");
    reg({"DWGOUT"}, [] { return std::make_unique<DwgOutCommand>(); }, "assets/ribbon/export.svg",
        "Export the drawing to a DWG file.");
    reg({"PLOT", "PRINT"}, [] { return std::make_unique<PlotCommand>(); }, "assets/ribbon/plot.svg",
        "Plot or print the drawing to paper or PDF.");
    reg({"OPTIONS", "OP"}, [] { return std::make_unique<OptionsCommand>(); }, "assets/ribbon/settings.svg",
        "Change application settings: update checks and the performance overlay.");
    reg({"LTSCALE", "LTS"}, [] { return std::make_unique<LtscaleCommand>(); },
        "assets/ribbon/ltscale.svg", "Set the global linetype scale factor.");
    reg({"CELTSCALE"}, [] { return std::make_unique<LtscaleVarCommand>("CELTSCALE"); },
        "assets/ribbon/ltscale.svg", "The linetype scale new objects are created with.");
    reg({"PSLTSCALE"}, [] { return std::make_unique<LtscaleVarCommand>("PSLTSCALE"); },
        "assets/ribbon/ltscale.svg", "1: linetypes seen through layout viewports are scaled by the viewport scale.");
    reg({"CANNOSCALE"}, [] { return std::make_unique<AnnotationScaleCommand>(); },
        "assets/ribbon/ltscale.svg", "The annotation scale: annotative text, dimensions and symbols are sized for it.");
    reg({"MSLTSCALE"}, [] { return std::make_unique<LtscaleVarCommand>("MSLTSCALE"); },
        "assets/ribbon/ltscale.svg", "1: model-space linetypes follow the annotation scale, 0: they do not.");
    return r;
}

} // namespace musacad::command
