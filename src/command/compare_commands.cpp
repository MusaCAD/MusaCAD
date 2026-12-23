// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/command/compare_commands.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <vector>

#include "musacad/core/compare.hpp"

namespace musacad::command {

namespace {

std::string trim(const std::string& s) {
    const std::size_t a = s.find_first_not_of(" \t");
    return a == std::string::npos ? std::string() : s.substr(a, s.find_last_not_of(" \t") - a + 1);
}

std::string upper(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return s;
}

} // namespace

void CompareUiCommand::ask(CommandContext& ctx, Ask what) {
    ask_ = what;
    const core::CompareOptions& o = compare_.options;
    switch (what) {
    case Ask::Drawing:
        ctx.set_prompt("Enter drawing to compare with (~ for the file dialog): ");
        break;
    case Ask::Option:
        ctx.set_prompt("Press Enter to compare or [Tolerance/tEXt/Hatches/Layers]: ");
        break;
    case Ask::Tolerance:
        ctx.set_prompt("Enter how near coordinates must be to be the same: ");
        break;
    case Ask::Text:
        ctx.set_prompt(std::string("Compare text? [Yes/No] <") + (o.text ? "Yes" : "No") + ">: ");
        break;
    case Ask::Hatches:
        ctx.set_prompt(std::string("Compare hatches? [Yes/No] <") + (o.hatches ? "Yes" : "No") + ">: ");
        break;
    case Ask::Layers:
        ctx.set_prompt("Enter layers to leave out, with commas between them <none>: ");
        break;
    }
}

void CompareUiCommand::start(CommandContext& ctx) { ask(ctx, Ask::Drawing); }

void CompareUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void CompareUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trim(text);
    const std::string u = upper(t);
    switch (ask_) {
    case Ask::Drawing:
        compare_.other = t;
        if (t.empty() || t == "~") {
            compare_.other = ctx.view() != nullptr
                                 ? ctx.view()->open_file_dialog("Drawings (*.musa *.dxf);;All files (*)")
                                 : std::string();
            if (compare_.other.empty()) {
                ctx.echo(t.empty() ? "A drawing is required." : "*Cancel*");
                done_ = !t.empty() || ctx.view() != nullptr;
                return;
            }
        }
        ask(ctx, Ask::Option);
        return;
    case Ask::Option:
        if (t.empty()) {
            ctx.submit(compare_);
            done_ = true;
        } else if (u == "T" || u == "TOLERANCE") {
            ask(ctx, Ask::Tolerance);
        } else if (u == "EX" || u == "EXT" || u == "TEXT") {
            ask(ctx, Ask::Text);
        } else if (u == "H" || u == "HATCHES") {
            ask(ctx, Ask::Hatches);
        } else if (u == "L" || u == "LAYERS") {
            ask(ctx, Ask::Layers);
        } else {
            ctx.echo("Invalid option.");
        }
        return;
    case Ask::Tolerance: {
        double v = 0.0;
        const auto [end, error] = std::from_chars(t.data(), t.data() + t.size(), v);
        if (error != std::errc{} || end != t.data() + t.size() || !(v > 0.0)) {
            ctx.echo("Enter a distance greater than 0.");
            return;
        }
        compare_.options.tolerance = v;
        ask(ctx, Ask::Option);
        return;
    }
    case Ask::Text:
    case Ask::Hatches: {
        bool& what = ask_ == Ask::Text ? compare_.options.text : compare_.options.hatches;
        if (!(t.empty() || u == "Y" || u == "YES" || u == "N" || u == "NO")) {
            ctx.echo("Enter Yes or No.");
            return;
        }
        what = t.empty() ? what : u[0] == 'Y';
        ask(ctx, Ask::Option);
        return;
    }
    case Ask::Layers: {
        std::vector<std::string>& layers = compare_.options.ignored_layers;
        layers.clear();
        for (std::size_t at = 0; at <= t.size();) {
            const std::size_t end = std::min(t.find(',', at), t.size());
            if (std::string layer = trim(t.substr(at, end - at)); !layer.empty()) {
                layers.push_back(std::move(layer));
            }
            at = end + 1;
        }
        ask(ctx, Ask::Option);
        return;
    }
    }
}

void CompareStepUiCommand::start(CommandContext& ctx) {
    std::vector<core::NamedView> changes;
    for (const core::NamedView& v : ctx.named_views()) {
        if (v.category == core::kCompareLayer) {
            changes.push_back(v);
        }
    }
    if (changes.empty()) {
        ctx.echo("There are no changes to go to. COMPARE shows them.");
        return;
    }
    core::Vec2 center{};
    double scale = 1.0;
    ViewControl* view = ctx.view();
    const bool known = view != nullptr && view->current_view(center, scale);
    // The one in view now: its center is within a pixel of the window's.
    const auto at = std::find_if(changes.begin(), changes.end(), [&](const core::NamedView& v) {
        return known && core::length(v.center - center) * scale < 1.0;
    });
    const std::size_t n = changes.size();
    std::size_t i = next_ ? 0 : n - 1;
    if (at != changes.end()) {
        i = (static_cast<std::size_t>(at - changes.begin()) + (next_ ? 1 : n - 1)) % n;
    }
    double fit = changes[i].scale;
    int w = 0;
    int h = 0;
    if (view != nullptr && view->viewport_size(w, h) && w > 0 && h > 0) {
        fit *= std::min(w / core::kCompareViewSize.x, h / core::kCompareViewSize.y);
    }
    if (view != nullptr) {
        view->set_view(changes[i].center, fit);
    }
    ctx.echo(changes[i].name + " of " + std::to_string(n) + ".");
}

} // namespace musacad::command
