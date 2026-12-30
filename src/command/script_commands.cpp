// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The file commands as a script gives them, DELAY and -PLOT.

#include <cctype>
#include <string>
#include <string_view>

#include "musacad/command/command.hpp"
#include "musacad/command/commands.hpp"
#include "musacad/core/io/dxf.hpp"

namespace musacad::command {

namespace {
std::string trim(const std::string& s) {
    const std::size_t a = s.find_first_not_of(" \t");
    return a == std::string::npos ? std::string() : s.substr(a, s.find_last_not_of(" \t") - a + 1);
}

/// The prompt a file command asks its path with, or "" when it needs none.
std::string_view path_prompt(std::string_view action) {
    if (action == "OPEN") return "Enter name of drawing to open: ";
    if (action == "SAVEAS") return "Save drawing as: ";
    if (action == "IMPORT") return "Enter name of DXF file to open: ";
    if (action == "EXPORT") return "Enter name of DXF file <same name as the drawing>: ";
    if (action == "EXPORTPDF") return "Enter name of PDF file <same name as the drawing>: ";
    if (action == "PNGOUT" || action == "JPGOUT") return "Enter name of image file <same name as the drawing>: ";
    if (action == "SVGOUT") return "Enter name of SVG file <same name as the drawing>: ";
    if (action == "ETRANSMIT") return "Enter name of ZIP file, or of a folder <same name as the drawing, .zip>: ";
    if (action == "SCRIPT") return "Enter script file name: ";
    return {};
}

ScriptHost* host_of(CommandContext& ctx) { return ctx.view() != nullptr ? ctx.view()->script_host() : nullptr; }

void report(CommandContext& ctx, const std::string& error) {
    if (!error.empty()) {
        ctx.echo("Could not finish: " + error);
    }
}
} // namespace

void WindowActionCommand::start(CommandContext& ctx) {
    ScriptHost* host = host_of(ctx);
    if (host != nullptr && host->scripted()) {
        if (const std::string_view ask = path_prompt(action_); !ask.empty()) {
            ctx.set_prompt(std::string(ask));
            return;
        }
        if (action_ == "CLOSEALL" && host->changed_drawings() > 0) {
            confirm_ = true;
            ctx.set_prompt("Really want to discard all changes to drawing? [Yes/No] <N>: ");
            return;
        }
        if ((action_ == "CLOSE" || action_ == "QUIT") && host->drawing_changed()) {
            confirm_ = true;
            ctx.set_prompt("Really want to discard all changes to drawing? [Yes/No] <N>: ");
            return;
        }
        if (action_ == "NEW" || action_ == "QSAVE" || action_ == "CLOSE" || action_ == "CLOSEALL" || action_ == "QUIT") {
            report(ctx, host->script_action(action_, {}));
            done_ = true;
            return;
        }
    }
    const bool shown = ctx.view() != nullptr &&
                       (action_ == "EXPORTPDF" ? ctx.view()->export_pdf() : ctx.view()->window_action(action_));
    if (!shown) {
        ctx.echo(name_ + " needs the drawing window.");
    }
    done_ = true;
}

void WindowActionCommand::input(CommandContext& ctx, const std::string& text) {
    done_ = true;
    ScriptHost* host = host_of(ctx);
    if (host == nullptr) {
        return;
    }
    const std::string t = trim(text);
    if (action_ == "EXPORT") {
        if (!file_) {
            file_ = t;
            ctx.set_prompt("Enter DXF version [R12/2000/2004/2007/2010/2013/2018] <2000>: ");
            done_ = false;
            return;
        }
        const auto version = t.empty() ? core::io::DxfVersion::R2000 : core::io::dxf_version_named(t);
        if (!version) {
            ctx.echo("Invalid option keyword.");
            done_ = false;
            return;
        }
        report(ctx, host->script_action("EXPORT " + core::io::dxf_version_name(*version), *file_));
        return;
    }
    if (confirm_) {
        if (!t.empty() && (t[0] == 'y' || t[0] == 'Y')) {
            report(ctx, host->script_action(action_, {}));
        } else if (action_ == "CLOSEALL") {
            report(ctx, host->script_action("CLOSEALL KEEP", {})); // the drawings with changes stay open
        }
        return;
    }
    if (t.empty() && (action_ == "OPEN" || action_ == "SAVEAS" || action_ == "IMPORT" || action_ == "SCRIPT")) {
        ctx.echo("A file name is required.");
        return;
    }
    report(ctx, action_ == "SCRIPT" ? host->start_script(t) : host->script_action(action_, t));
}

void DelayCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trim(text);
    if (t.empty() || t.size() > 5 || t.find_first_not_of("0123456789") != std::string::npos || std::stoi(t) > 32767) {
        ctx.echo("Requires an integer between 0 and 32767.");
        return;
    }
    if (ScriptHost* host = host_of(ctx); host != nullptr) {
        report(ctx, host->delay_script(std::stoi(t)));
    }
    done_ = true;
}

void DelayCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void PlotFileCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter a layout name, Model, or <the one in front>: ");
}

void PlotFileCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trim(text);
    ScriptHost* host = host_of(ctx);
    if (step_ == 0) {
        if (host != nullptr) {
            if (const std::string problem = host->plot_name_problem(t, {}); !problem.empty()) {
                ctx.echo("Could not finish: " + problem); // asked again
                return;
            }
        }
        layout_ = t;
        ctx.set_prompt("Enter a page setup name <none>: ");
    } else if (step_ == 1) {
        if (host != nullptr) {
            if (const std::string problem = host->plot_name_problem({}, t); !problem.empty()) {
                ctx.echo("Could not finish: " + problem);
                return;
            }
        }
        setup_ = t;
        ctx.set_prompt("Enter file name (.pdf, .svg, .png or .jpg) <same name as the drawing, .pdf>: ");
    } else {
        if (ScriptHost* host = host_of(ctx); host != nullptr) {
            report(ctx, host->plot_to_file(layout_, setup_, t));
        } else {
            ctx.echo("-PLOT needs the drawing window.");
        }
        done_ = true;
    }
    ++step_;
}

void PlotFileCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void SmartPlotFileCommand::ask(CommandContext& ctx, Step step) {
    step_ = step;
    ctx.set_prompt(step == Step::Kind    ? "Look for frames [Any/Block/Layer] <Any>: "
                   : step == Step::Names ? (kind_ == 1 ? "Enter title block name(s): " : "Enter layer name(s): ")
                                         : "Enter file name (.pdf) or a folder for a PDF each <same name as the drawing, .pdf>: ");
}

void SmartPlotFileCommand::start(CommandContext& ctx) {
    ask(ctx, Step::Kind);
}

void SmartPlotFileCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trim(text);
    switch (step_) {
    case Step::Kind: {
        std::string k = t;
        for (char& c : k) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        const auto is = [&](std::string_view word) { return !k.empty() && word.starts_with(k); };
        if (!k.empty() && !is("ANY") && !is("BLOCK") && !is("LAYER")) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        kind_ = is("BLOCK") ? 1 : is("LAYER") ? 2 : 0;
        ask(ctx, kind_ == 0 ? Step::File : Step::Names);
        return;
    }
    case Step::Names:
        if (t.empty()) {
            ctx.echo("A name is required.");
            return;
        }
        names_ = t;
        ask(ctx, Step::File);
        return;
    case Step::File:
        if (ScriptHost* host = host_of(ctx); host != nullptr) {
            report(ctx, host->smart_plot_to_file(kind_, names_, t));
        } else {
            ctx.echo("-SMARTPLOT needs the drawing window.");
        }
        done_ = true;
        return;
    }
}

void SmartPlotFileCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

} // namespace musacad::command
