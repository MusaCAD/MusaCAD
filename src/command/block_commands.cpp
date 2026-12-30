// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/command/block_commands.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>

#include "musacad/core/dynamic_block.hpp"

namespace musacad::command {

namespace {

using Kind = core::BlockParameter::Kind;
using Action = core::BlockAction::Kind;
using Op = core::BlockParameterCommand::Op;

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

/// `text` is `word`, or a part of it from its start that is at least `least` letters long.
bool is_option(const std::string& text, std::string_view word, std::size_t least = 1) {
    const std::string u = upper(text);
    return u.size() >= least && word.starts_with(u);
}

std::optional<double> number(CommandContext& ctx, const std::string& text) {
    try {
        std::size_t used = 0;
        const double v = std::stod(text, &used);
        if (used == text.size() && std::isfinite(v)) {
            return v;
        }
    } catch (const std::exception&) {
        // said below
    }
    ctx.echo("Requires a number.");
    return std::nullopt;
}

/// The Block Editor's block, or nothing (said) when it is not open.
std::optional<core::EditedBlock> edited(CommandContext& ctx) {
    core::EditedBlock b = ctx.edited_block();
    if (!b.open) {
        ctx.echo("** BEDIT needed: this command works in the Block Editor. **");
        return std::nullopt;
    }
    return b;
}

const core::BlockParameter* visibility(const core::EditedBlock& b) {
    for (const core::BlockParameter& p : b.dynamic.parameters) {
        if (p.kind == Kind::Visibility) {
            return &p;
        }
    }
    return nullptr;
}

double from_segment(core::Vec2 p, core::Vec2 a, core::Vec2 b) {
    const core::Vec2 d = b - a;
    const double len2 = core::length_squared(d);
    const double t = len2 > 0.0 ? std::clamp(core::dot(p - a, d) / len2, 0.0, 1.0) : 0.0;
    return core::distance(p, a + d * t);
}

} // namespace

// --- BPARAMETER ---------------------------------------------------------------------------

void BlockParameterUiCommand::start(CommandContext& ctx) {
    if (!edited(ctx)) {
        done_ = true;
        return;
    }
    ask(ctx, Ask::Type);
}

void BlockParameterUiCommand::ask(CommandContext& ctx, Ask what) {
    ask_ = what;
    const bool angle = p_.kind == Kind::Rotation;
    switch (what) {
    case Ask::Type:
        ctx.set_prompt("Enter parameter type [pOint/Linear/Rotation/Flip/Visibility/Delete]: ");
        break;
    case Ask::First:
        ctx.set_prompt(p_.kind == Kind::Linear     ? "Specify start point or [Name/Value set]: "
                       : p_.kind == Kind::Rotation ? "Specify base point or [Name/Value set]: "
                       : p_.kind == Kind::Flip     ? "Specify base point of reflection line or [Name]: "
                                                   : "Specify parameter location or [Name]: ");
        break;
    case Ask::Second:
        ctx.set_last_point(p_.a);
        ctx.set_preview(PreviewSpec{PreviewKind::Segment, {p_.a}});
        ctx.set_prompt(p_.kind == Kind::Linear     ? "Specify endpoint: "
                       : p_.kind == Kind::Rotation ? "Specify radius of parameter: "
                                                   : "Specify endpoint of reflection line: ");
        break;
    case Ask::Angle:
        ctx.set_prompt("Specify default rotation angle <0>: ");
        break;
    case Ask::Name:
        ctx.set_prompt("Enter parameter name <" + std::string(core::parameter_kind_name(p_.kind)) + ">: ");
        break;
    case Ask::ValueSet:
        ctx.set_prompt(angle ? "Enter angle value set type [None/List/Increment] <None>: "
                             : "Enter distance value set type [None/List/Increment] <None>: ");
        break;
    case Ask::Values:
        ctx.set_prompt(angle ? "Enter list of angles (separated by commas): "
                             : "Enter list of distance values (separated by commas): ");
        break;
    case Ask::Step:
        ctx.set_prompt(angle ? "Enter angle increment <0: any>: " : "Enter distance increment <0: any>: ");
        break;
    case Ask::Smallest:
        ctx.set_prompt(angle ? "Enter minimum angle <0: none>: " : "Enter minimum distance <0: none>: ");
        break;
    case Ask::Largest:
        ctx.set_prompt(angle ? "Enter maximum angle <0: none>: " : "Enter maximum distance <0: none>: ");
        break;
    case Ask::DeleteName: {
        std::string names;
        for (const core::BlockParameter& p : ctx.edited_block().dynamic.parameters) {
            names += (names.empty() ? "" : ", ") + p.name;
        }
        if (names.empty()) {
            ctx.echo("The block has no parameters.");
            done_ = true;
            return;
        }
        ctx.echo("Parameters: " + names);
        ctx.set_prompt("Enter name of parameter to delete: ");
        break;
    }
    }
}

void BlockParameterUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trim(text);
    const double unit = p_.kind == Kind::Rotation ? core::kPi / 180.0 : 1.0;
    const auto value = [&](double& into) {
        if (!t.empty()) {
            const std::optional<double> v = number(ctx, t);
            if (!v) {
                return false;
            }
            if (*v < 0.0) {
                ctx.echo("Value must be positive or zero.");
                return false;
            }
            into = *v * unit;
        }
        return true;
    };
    switch (ask_) {
    case Ask::Type:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (is_option(t, "POINT") || upper(t) == "O") {
            p_.kind = Kind::Point;
        } else if (is_option(t, "LINEAR")) {
            p_.kind = Kind::Linear;
        } else if (is_option(t, "ROTATION")) {
            p_.kind = Kind::Rotation;
        } else if (is_option(t, "FLIP")) {
            p_.kind = Kind::Flip;
        } else if (is_option(t, "VISIBILITY")) {
            if (visibility(ctx.edited_block()) != nullptr) {
                ctx.echo("The block already has a visibility parameter: BVSTATE makes more states.");
                return;
            }
            p_.kind = Kind::Visibility;
        } else if (is_option(t, "DELETE")) {
            ask(ctx, Ask::DeleteName);
            return;
        } else {
            ctx.echo("Invalid option keyword.");
            return;
        }
        ask(ctx, Ask::First);
        return;
    case Ask::First: {
        if (is_option(t, "NAME") && !t.empty()) {
            ask(ctx, Ask::Name);
            return;
        }
        if ((p_.kind == Kind::Linear || p_.kind == Kind::Rotation) && !t.empty() && is_option(t, "VALUE SET")) {
            ask(ctx, Ask::ValueSet);
            return;
        }
        const std::optional<core::Vec2> p = ask_point(ctx, text);
        if (!p) {
            return;
        }
        p_.a = *p;
        p_.b = *p + core::Vec2{1.0, 0.0};
        if (p_.kind == Kind::Point || p_.kind == Kind::Visibility) {
            finish(ctx);
        } else {
            ask(ctx, Ask::Second);
        }
        return;
    }
    case Ask::Second: {
        std::optional<core::Vec2> p;
        if (p_.kind == Kind::Rotation && !t.empty() && t.find(',') == std::string::npos && t.front() != '@' &&
            t.front() != '<') {
            // A number is the radius itself (the grip stands at the default angle after it).
            const std::optional<double> r = number(ctx, t);
            if (!r) {
                return;
            }
            p = p_.a + core::Vec2{*r, 0.0};
        } else {
            p = ask_point(ctx, text);
        }
        if (!p) {
            return;
        }
        if (core::distance(*p, p_.a) < 1e-9) {
            ctx.echo("The two points must not be the same.");
            return;
        }
        p_.b = *p;
        ctx.clear_preview();
        if (p_.kind == Kind::Rotation) {
            // The radius alone, as AutoCAD takes it: the grip stands at the default angle.
            p_.b = p_.a + core::Vec2{core::distance(*p, p_.a), 0.0};
            ask(ctx, Ask::Angle);
        } else {
            finish(ctx);
        }
        return;
    }
    case Ask::Angle: {
        double angle = 0.0;
        if (!t.empty()) {
            const std::optional<double> v = number(ctx, t);
            if (!v) {
                return;
            }
            angle = *v * unit;
        }
        const double r = core::distance(p_.a, p_.b);
        p_.b = p_.a + core::Vec2{std::cos(angle), std::sin(angle)} * r;
        finish(ctx);
        return;
    }
    case Ask::Name:
        p_.name = t;
        ask(ctx, Ask::First);
        return;
    case Ask::ValueSet:
        p_.list.clear();
        p_.step = p_.min = p_.max = 0.0;
        if (t.empty() || is_option(t, "NONE")) {
            ask(ctx, Ask::First);
        } else if (is_option(t, "LIST")) {
            ask(ctx, Ask::Values);
        } else if (is_option(t, "INCREMENT")) {
            ask(ctx, Ask::Step);
        } else {
            ctx.echo("Invalid option keyword.");
        }
        return;
    case Ask::Values: {
        std::vector<double> list;
        for (std::size_t at = 0; at <= t.size();) {
            const std::size_t end = std::min(t.find(',', at), t.size());
            if (const std::string word = trim(t.substr(at, end - at)); !word.empty()) {
                const std::optional<double> v = number(ctx, word);
                if (!v) {
                    return;
                }
                list.push_back(*v * unit);
            }
            at = end + 1;
        }
        std::sort(list.begin(), list.end());
        p_.list = std::move(list);
        ask(ctx, Ask::First);
        return;
    }
    case Ask::Step:
        if (value(p_.step)) {
            ask(ctx, Ask::Smallest);
        }
        return;
    case Ask::Smallest:
        if (value(p_.min)) {
            ask(ctx, Ask::Largest);
        }
        return;
    case Ask::Largest: {
        double most = 0.0;
        if (!value(most)) {
            return;
        }
        if (most != 0.0 && most < p_.min) {
            ctx.echo("The maximum must not be less than the minimum.");
            return;
        }
        p_.max = most;
        ask(ctx, Ask::First);
        return;
    }
    case Ask::DeleteName:
        if (!t.empty()) {
            core::BlockParameterCommand c;
            c.op = Op::DeleteParameter;
            c.name = t;
            ctx.submit(std::move(c));
        }
        done_ = true;
        return;
    }
}

void BlockParameterUiCommand::finish(CommandContext& ctx) {
    core::BlockParameterCommand c;
    c.op = Op::AddParameter;
    c.parameter = p_;
    ctx.submit(std::move(c));
    ctx.clear_preview();
    done_ = true;
}

void BlockParameterUiCommand::cancel(CommandContext& ctx) {
    ctx.clear_preview();
    ctx.echo("*Cancel*");
    done_ = true;
}

// --- BACTION ------------------------------------------------------------------------------

void BlockActionUiCommand::start(CommandContext& ctx) {
    const std::optional<core::EditedBlock> b = edited(ctx);
    if (!b) {
        done_ = true;
        return;
    }
    if (std::none_of(b->dynamic.parameters.begin(), b->dynamic.parameters.end(),
                     [](const core::BlockParameter& p) { return p.kind != Kind::Visibility; })) {
        ctx.echo("The block has no parameter to give an action (BPARAMETER first).");
        done_ = true;
        return;
    }
    ask(ctx, Ask::Parameter);
}

void BlockActionUiCommand::ask(CommandContext& ctx, Ask what) {
    ask_ = what;
    switch (what) {
    case Ask::Parameter:
        ctx.set_prompt("Select parameter (or enter its name): ");
        break;
    case Ask::Type: {
        const bool linear = parameter_.kind == Kind::Linear;
        const bool one = parameter_.kind == Kind::Rotation || parameter_.kind == Kind::Flip;
        ctx.set_prompt(linear ? "Enter action type [Array/Move/Scale/STretch/MUltiplier/Offset/Delete]: "
                       : one  ? std::string("Enter action type [") +
                                   (parameter_.kind == Kind::Flip ? "Flip/Delete] <Flip>: " : "Rotate/Delete] <Rotate>: ")
                              : "Enter action type [Move/STretch/MUltiplier/Offset/Delete]: ");
        break;
    }
    case Ask::Multiplier:
        ctx.set_prompt("Enter distance multiplier <1.0000>: ");
        break;
    case Ask::Offset:
        ctx.set_prompt("Enter angle offset <0>: ");
        break;
    case Ask::Corner1:
        ctx.set_prompt("Specify first corner of stretch frame: ");
        break;
    case Ask::Corner2:
        ctx.set_prompt("Specify opposite corner: ");
        break;
    case Ask::Objects:
        select_.begin(ctx);
        break;
    case Ask::Spacing:
        ctx.set_prompt("Enter the distance between columns (|||): ");
        break;
    }
}

void BlockActionUiCommand::chosen(CommandContext& ctx, Action kind) {
    action_.kind = kind;
    ask(ctx, kind == Action::Stretch ? Ask::Corner1 : Ask::Objects);
}

void BlockActionUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trim(text);
    switch (ask_) {
    case Ask::Parameter: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        const core::BlockParameter* found = nullptr;
        const core::EditedBlock b = ctx.edited_block();
        for (const core::BlockParameter& p : b.dynamic.parameters) {
            if (upper(p.name) == upper(t)) {
                found = &p;
            }
        }
        if (found == nullptr) {
            const std::optional<core::Vec2> at = ask_point(ctx, text);
            if (!at) {
                return;
            }
            double best = std::numeric_limits<double>::infinity();
            for (const core::BlockParameter& p : b.dynamic.parameters) {
                const bool one_point = p.kind == Kind::Point || p.kind == Kind::Visibility;
                const double d = one_point ? core::distance(*at, p.a) : from_segment(*at, p.a, p.b);
                if (p.kind != Kind::Visibility && d < best) {
                    best = d;
                    found = &p;
                }
            }
            if (found == nullptr || best > std::max(ctx.pick_radius() * 3.0, 1e-9)) {
                ctx.echo("No parameter found at that point.");
                return;
            }
        }
        if (found->kind == Kind::Visibility) {
            ctx.echo("A visibility parameter takes no action: BVHIDE and BVSHOW say what its states show.");
            return;
        }
        parameter_ = *found;
        ctx.echo("Parameter: " + parameter_.name);
        ask(ctx, Ask::Type);
        return;
    }
    case Ask::Type: {
        if (t.empty()) {
            if (parameter_.kind == Kind::Flip || parameter_.kind == Kind::Rotation) {
                chosen(ctx, parameter_.kind == Kind::Flip ? Action::Flip : Action::Rotate);
            }
            return;
        }
        if (is_option(t, "DELETE")) {
            core::BlockParameterCommand c;
            c.op = Op::DeleteActions;
            c.name = parameter_.name;
            ctx.submit(std::move(c));
            done_ = true;
            return;
        }
        const bool moves = parameter_.kind == Kind::Linear || parameter_.kind == Kind::Point;
        if (moves && is_option(t, "MULTIPLIER", 2)) {
            ask(ctx, Ask::Multiplier);
            return;
        }
        if (moves && is_option(t, "OFFSET")) {
            ask(ctx, Ask::Offset);
            return;
        }
        for (const auto& [kind, word, least] :
             {std::tuple{Action::Array, "ARRAY", 1}, std::tuple{Action::Move, "MOVE", 1},
              std::tuple{Action::Scale, "SCALE", 1}, std::tuple{Action::Stretch, "STRETCH", 2},
              std::tuple{Action::Rotate, "ROTATE", 1}, std::tuple{Action::Flip, "FLIP", 1}}) {
            if (core::action_fits(kind, parameter_.kind) && is_option(t, word, static_cast<std::size_t>(least))) {
                chosen(ctx, kind);
                return;
            }
        }
        ctx.echo("Invalid option keyword.");
        return;
    }
    case Ask::Multiplier:
    case Ask::Offset: {
        if (!t.empty()) {
            const std::optional<double> v = number(ctx, t);
            if (!v) {
                return;
            }
            if (ask_ == Ask::Multiplier) {
                action_.multiplier = *v;
            } else {
                action_.offset = *v * core::kPi / 180.0;
            }
        }
        ask(ctx, Ask::Type);
        return;
    }
    case Ask::Corner1:
        if (const std::optional<core::Vec2> p = ask_point(ctx, text)) {
            action_.lo = *p;
            ctx.set_preview(PreviewSpec{PreviewKind::Rectangle, {*p}});
            ask(ctx, Ask::Corner2);
        }
        return;
    case Ask::Corner2:
        if (const std::optional<core::Vec2> p = ask_point(ctx, text)) {
            const core::Vec2 a = action_.lo;
            action_.lo = {std::min(a.x, p->x), std::min(a.y, p->y)};
            action_.hi = {std::max(a.x, p->x), std::max(a.y, p->y)};
            ctx.clear_preview();
            ask(ctx, Ask::Objects);
        }
        return;
    case Ask::Objects:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            picked(ctx);
        }
        return;
    case Ask::Spacing: {
        const std::optional<double> v = t.empty() ? std::nullopt : number(ctx, t);
        if (!v || *v == 0.0) {
            if (v) {
                ctx.echo("Value must not be zero.");
            }
            return;
        }
        action_.spacing = *v;
        finish(ctx);
        return;
    }
    }
}

void BlockActionUiCommand::selection_gesture(CommandContext& ctx) {
    if (ask_ == Ask::Objects && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        picked(ctx);
    }
}

void BlockActionUiCommand::picked(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    if (action_.kind == Action::Array) {
        ask(ctx, Ask::Spacing);
        return;
    }
    finish(ctx);
}

void BlockActionUiCommand::finish(CommandContext& ctx) {
    core::BlockParameterCommand c;
    c.op = Op::AddAction;
    c.name = parameter_.name;
    c.action = action_;
    ctx.submit(std::move(c));
    done_ = true;
}

void BlockActionUiCommand::cancel(CommandContext& ctx) {
    ctx.clear_preview();
    ctx.echo("*Cancel*");
    done_ = true;
}

// --- BVSTATE ------------------------------------------------------------------------------

void BlockStateUiCommand::start(CommandContext& ctx) {
    const std::optional<core::EditedBlock> b = edited(ctx);
    if (!b) {
        done_ = true;
        return;
    }
    if (visibility(*b) == nullptr) {
        ctx.echo("The block has no visibility parameter (BPARAMETER Visibility first).");
        done_ = true;
        return;
    }
    if (!typed_ && ctx.view() != nullptr && ctx.view()->window_action("BVSTATE")) {
        done_ = true; // the Visibility States window
        return;
    }
    list(ctx);
    option(ctx);
}

void BlockStateUiCommand::list(CommandContext& ctx) const {
    const core::EditedBlock b = ctx.edited_block();
    const core::BlockParameter* p = visibility(b);
    for (std::size_t i = 0; p != nullptr && i < p->states.size(); ++i) {
        ctx.echo((i == b.state ? "* " : "  ") + p->states[i].name);
    }
}

void BlockStateUiCommand::option(CommandContext& ctx) {
    ask_ = Ask::Option;
    ctx.set_prompt("Enter an option [?/New/Set/Rename/Delete] <Set>: ");
}

void BlockStateUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trim(text);
    const auto send = [&](Op op) {
        cmd_.op = op;
        ctx.submit(cmd_);
        done_ = true;
    };
    if (ask_ != Ask::Option && ask_ != Ask::Start && t.empty()) {
        done_ = true;
        return;
    }
    switch (ask_) {
    case Ask::Option:
        if (t == "?") {
            list(ctx);
        } else if (t.empty() || is_option(t, "SET")) {
            ask_ = Ask::SetName;
            ctx.set_prompt("Enter name of visibility state to make current: ");
        } else if (is_option(t, "NEW")) {
            ask_ = Ask::NewName;
            ctx.set_prompt("Enter name of new visibility state: ");
        } else if (is_option(t, "RENAME")) {
            ask_ = Ask::From;
            ctx.set_prompt("Enter name of visibility state to rename: ");
        } else if (is_option(t, "DELETE")) {
            ask_ = Ask::DeleteName;
            ctx.set_prompt("Enter name of visibility state to delete: ");
        } else {
            ctx.echo("Invalid option keyword.");
        }
        return;
    case Ask::NewName:
        cmd_.name = t;
        ask_ = Ask::Start;
        ctx.set_prompt("Enter an option [Hide all/Show all/current Visibility] <Visibility>: ");
        return;
    case Ask::Start:
        using Start = core::BlockParameterCommand::Start;
        if (t.empty() || is_option(t, "VISIBILITY")) {
            cmd_.start = Start::AsCurrent;
        } else if (is_option(t, "HIDE ALL")) {
            cmd_.start = Start::HideAll;
        } else if (is_option(t, "SHOW ALL")) {
            cmd_.start = Start::ShowAll;
        } else {
            ctx.echo("Invalid option keyword.");
            return;
        }
        send(Op::NewState);
        return;
    case Ask::SetName:
        cmd_.name = t;
        send(Op::SetState);
        return;
    case Ask::From:
        cmd_.name = t;
        ask_ = Ask::To;
        ctx.set_prompt("Enter new name: ");
        return;
    case Ask::To:
        cmd_.new_name = t;
        send(Op::RenameState);
        return;
    case Ask::DeleteName:
        cmd_.name = t;
        send(Op::DeleteState);
        return;
    }
}

void BlockStateUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// --- BVHIDE, BVSHOW -----------------------------------------------------------------------

void BlockVisibilityUiCommand::start(CommandContext& ctx) {
    const std::optional<core::EditedBlock> b = edited(ctx);
    if (!b) {
        done_ = true;
        return;
    }
    if (visibility(*b) == nullptr) {
        ctx.echo("The block has no visibility parameter (BPARAMETER Visibility first).");
        done_ = true;
        return;
    }
    if (!hide_) {
        core::BlockParameterCommand c;
        c.op = Op::ShowHidden;
        ctx.submit(std::move(c));
    } else if (ctx.has_selection()) {
        picked(ctx);
        return;
    }
    select_.begin(ctx, hide_ ? "Select objects to hide: " : "Select objects to make visible: ");
}

void BlockVisibilityUiCommand::restore(CommandContext& ctx) {
    // The state's hidden objects hidden again.
    const core::EditedBlock b = ctx.edited_block();
    const core::BlockParameter* p = visibility(b);
    if (!hide_ && p != nullptr && b.state < p->states.size()) {
        core::BlockParameterCommand c;
        c.op = Op::SetState;
        c.name = p->states[b.state].name;
        ctx.submit(std::move(c));
    }
}

void BlockVisibilityUiCommand::picked(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        restore(ctx);
        done_ = true;
        return;
    }
    asking_ = true;
    ctx.set_prompt(std::string(hide_ ? "Hide for" : "Make visible for") +
                   " current state or all visibility states [Current/All] <Current>: ");
}

void BlockVisibilityUiCommand::input(CommandContext& ctx, const std::string& text) {
    if (!asking_) {
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            picked(ctx);
        }
        return;
    }
    const std::string t = trim(text);
    const bool all = !t.empty() && is_option(t, "ALL");
    if (!t.empty() && !all && !is_option(t, "CURRENT")) {
        ctx.echo("Invalid option keyword.");
        return;
    }
    core::BlockParameterCommand c;
    c.op = hide_ ? Op::Hide : Op::Show;
    c.all_states = all;
    ctx.submit(std::move(c));
    done_ = true;
}

void BlockVisibilityUiCommand::selection_gesture(CommandContext& ctx) {
    if (!asking_ && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        picked(ctx);
    }
}

void BlockVisibilityUiCommand::cancel(CommandContext& ctx) {
    restore(ctx);
    ctx.echo("*Cancel*");
    done_ = true;
}

// --- RESETBLOCK ---------------------------------------------------------------------------

void ResetBlockUiCommand::start(CommandContext& ctx) {
    if (ctx.has_selection()) {
        finish(ctx);
        return;
    }
    select_.begin(ctx, "Select objects: ");
}

void ResetBlockUiCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void ResetBlockUiCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void ResetBlockUiCommand::finish(CommandContext& ctx) {
    if (ctx.has_selection()) {
        core::DynamicValueCommand c;
        c.reset = true;
        c.group = ctx.group_id();
        ctx.submit(std::move(c));
    }
    done_ = true;
}

void ResetBlockUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

} // namespace musacad::command
