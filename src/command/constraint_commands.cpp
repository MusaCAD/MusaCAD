// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/command/constraint_commands.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <initializer_list>
#include <optional>

namespace musacad::command {

namespace {

using Kind = core::ConstraintKind;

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

struct KindOption {
    const char* word;
    std::size_t least; ///< letters that are enough
    Kind kind;
    bool either = false;
};

const std::initializer_list<KindOption> kGeometric = {
    {"HORIZONTAL", 1, Kind::Horizontal}, {"VERTICAL", 1, Kind::Vertical},   {"PERPENDICULAR", 1, Kind::Perpendicular},
    {"PARALLEL", 2, Kind::Parallel},     {"TANGENT", 1, Kind::Tangent},     {"COLLINEAR", 3, Kind::Collinear},
    {"COINCIDENT", 1, Kind::Coincident}, {"CONCENTRIC", 3, Kind::Concentric}, {"EQUAL", 1, Kind::Equal},
    {"SYMMETRIC", 1, Kind::Symmetric},   {"SMOOTH", 2, Kind::Smooth},   {"FIX", 1, Kind::Fix},
};
const std::initializer_list<KindOption> kDimensional = {
    {"LINEAR", 2, Kind::DistanceX, true}, {"HORIZONTAL", 1, Kind::DistanceX}, {"VERTICAL", 1, Kind::DistanceY},
    {"ALIGNED", 1, Kind::Distance},       {"ANGULAR", 2, Kind::Angle},        {"RADIUS", 1, Kind::Radius},
    {"DIAMETER", 1, Kind::Diameter},
};

const KindOption* option(const std::initializer_list<KindOption>& options, const std::string& word) {
    for (const KindOption& o : options) {
        if (word.size() >= o.least && std::string(o.word).starts_with(word)) {
            return &o;
        }
    }
    return nullptr;
}

/// The kinds that can be between two points as well as on an object.
bool may_use_points(Kind k) {
    return k == Kind::Coincident || k == Kind::Fix || k == Kind::Horizontal || k == Kind::Vertical || k == Kind::Symmetric ||
           k == Kind::Distance || k == Kind::DistanceX || k == Kind::DistanceY;
}

bool starts_with_points(Kind k) {
    return k == Kind::Coincident || k == Kind::Fix || k == Kind::Distance || k == Kind::DistanceX || k == Kind::DistanceY;
}

core::DimType dimension_of(Kind k) {
    switch (k) {
    case Kind::Distance:
        return core::DimType::Aligned;
    case Kind::Radius:
        return core::DimType::Radius;
    case Kind::Diameter:
        return core::DimType::Diameter;
    case Kind::Angle:
        return core::DimType::Angular;
    default:
        return core::DimType::Linear;
    }
}

} // namespace

// ---------------------------------------------------------------------------
// GEOMCONSTRAINT, DIMCONSTRAINT and the commands of each kind
// ---------------------------------------------------------------------------

void ConstraintUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (start_ != Start::Constraint) {
        ask_ = Ask::Kind;
        ctx.set_prompt(start_ == Start::AskGeometric
                           ? "Enter constraint type "
                             "[Horizontal/Vertical/Perpendicular/PArallel/Tangent/SMooth/COLlinear/Coincident/CONcentric/Equal/Symmetric/Fix] "
                             "<Coincident>: "
                           : "Enter a dimensional constraint option [LInear/Horizontal/Vertical/Aligned/ANgular/Radius/Diameter] "
                             "<Aligned>: ");
        return;
    }
    points_ = starts_with_points(kind_);
    next(ctx);
}

/// How many picks the constraint takes the way they are being made.
std::size_t ConstraintUiCommand::wanted() const {
    switch (kind_) {
    case Kind::Fix:
    case Kind::Radius:
    case Kind::Diameter:
        return 1;
    case Kind::Horizontal:
    case Kind::Vertical:
    case Kind::Distance:
    case Kind::DistanceX:
    case Kind::DistanceY:
        return points_ ? 2 : 1;
    case Kind::Symmetric:
        return 3;
    default:
        return 2;
    }
}

void ConstraintUiCommand::next(CommandContext& ctx) {
    const std::size_t n = made_.picks.size();
    if (n >= wanted()) {
        if (!core::is_dimensional(kind_)) {
            submit(ctx, {});
            return;
        }
        ask_ = Ask::Place;
        if (points_ && n == 2) {
            PreviewSpec s;
            s.kind = PreviewKind::Dimension;
            s.dim_type = static_cast<int>(dimension_of(kind_));
            s.points = {made_.picks[0].at, made_.picks[1].at};
            s.dim_angle_fixed = !either_ && kind_ != Kind::Distance;
            s.dim_angle = kind_ == Kind::DistanceY ? core::kPi / 2.0 : 0.0;
            ctx.set_preview(std::move(s));
        }
        ctx.set_prompt("Specify dimension line location: ");
        return;
    }
    ask_ = Ask::Pick;
    switch (kind_) {
    case Kind::Coincident:
        ctx.set_prompt(n == 0 ? (points_ ? "Specify first point or [Object] <Object>: " : "Select object: ")
                       : points_ || !made_.picks[0].point ? "Specify second point or [Object] <Object>: "
                                                          : "Select object: ");
        return;
    case Kind::Fix:
        ctx.set_prompt(points_ ? "Specify point or [Object] <Object>: " : "Select object: ");
        return;
    case Kind::Horizontal:
    case Kind::Vertical:
        ctx.set_prompt(!points_ ? "Select an object or [2Points] <2Points>: "
                       : n == 0 ? "Specify first point: "
                                : "Specify second point: ");
        return;
    case Kind::Symmetric:
        ctx.set_prompt(n == 2     ? "Select symmetry line: "
                       : !points_ ? (n == 0 ? "Select first object or [2Points] <2Points>: " : "Select second object: ")
                       : n == 0   ? "Specify first point: "
                                  : "Specify second point: ");
        return;
    case Kind::Distance:
    case Kind::DistanceX:
    case Kind::DistanceY:
        ctx.set_prompt(!points_ ? "Select object: "
                       : n == 0 ? "Specify first constraint point or [Object] <Object>: "
                                : "Specify second constraint point: ");
        return;
    case Kind::Radius:
    case Kind::Diameter:
        ctx.set_prompt("Select arc or circle: ");
        return;
    case Kind::Angle:
        ctx.set_prompt(n == 0 ? "Select first line: " : "Select second line: ");
        return;
    case Kind::Smooth:
        ctx.set_prompt(n == 0 ? "Select first spline curve: " : "Select second curve: ");
        return;
    default:
        ctx.set_prompt(n == 0 ? "Select first object: " : "Select second object: ");
        return;
    }
}

void ConstraintUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trim(text);
    const std::string u = upper(t);
    switch (ask_) {
    case Ask::Kind: {
        const bool geometric = start_ == Start::AskGeometric;
        const KindOption* o = option(geometric ? kGeometric : kDimensional, t.empty() ? (geometric ? "COINCIDENT" : "ALIGNED") : u);
        if (o == nullptr) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        kind_ = o->kind;
        either_ = o->either;
        points_ = starts_with_points(kind_);
        next(ctx);
        return;
    }
    case Ask::Pick: {
        const std::size_t n = made_.picks.size();
        const bool to_object = points_ && (n == 0 || kind_ == Kind::Coincident) && (t.empty() || u == "O" || u == "OBJECT") &&
                               starts_with_points(kind_);
        const bool to_points = !points_ && n == 0 && may_use_points(kind_) && !starts_with_points(kind_) &&
                               (t.empty() || u == "2P" || u == "2POINTS");
        if (to_object || to_points) {
            points_ = to_points;
            next(ctx);
            return;
        }
        const std::optional<core::Vec2> p = ask_point(ctx, text);
        if (!p) {
            return;
        }
        const bool axis = kind_ == Kind::Symmetric && n == 2; // always a line
        made_.picks.push_back({*p, points_ && !axis});
        if (kind_ == Kind::Coincident && n == 0) {
            points_ = true; // an object goes with a point
        }
        if (points_) {
            ctx.set_last_point(*p);
        }
        next(ctx);
        return;
    }
    case Ask::Place: {
        const std::optional<core::Vec2> p = ask_point(ctx, text);
        if (!p) {
            return;
        }
        made_.line_pt = *p;
        ask_ = Ask::Value;
        ctx.set_prompt("Enter value, expression or name=value <as measured>: ");
        return;
    }
    case Ask::Value:
        submit(ctx, t);
        return;
    }
}

void ConstraintUiCommand::submit(CommandContext& ctx, const std::string& value) {
    ctx.clear_preview();
    made_.kind = kind_;
    made_.either = either_;
    made_.value = value;
    made_.radius = ctx.pick_radius();
    made_.group = ctx.group_id();
    ctx.submit(made_);
    done_ = true;
}

void ConstraintUiCommand::cancel(CommandContext& ctx) {
    ctx.clear_preview();
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// AUTOCONSTRAIN, DELCONSTRAINT, CONSTRAINTBAR
// ---------------------------------------------------------------------------

void ConstraintSelectionCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.has_selection()) {
        finish(ctx);
        return;
    }
    select_.begin(ctx);
}

void ConstraintSelectionCommand::finish(CommandContext& ctx) {
    core::ConstraintToolCommand c;
    c.op = remove_ ? core::ConstraintToolCommand::Op::DeleteOfSelected : core::ConstraintToolCommand::Op::Auto;
    c.group = ctx.group_id();
    ctx.submit(c);
    done_ = true;
}

void ConstraintSelectionCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void ConstraintSelectionCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void ConstraintSelectionCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void ConstraintBarCommand::start(CommandContext& ctx) { ctx.set_prompt("Enter an option [Show/Hide] <Show>: "); }

void ConstraintBarCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trim(text));
    const bool hide = u == "H" || u == "HIDE";
    if (!hide && !u.empty() && u != "S" && u != "SHOW") {
        ctx.echo("Invalid option keyword.");
        return;
    }
    core::ConstraintToolCommand c;
    c.op = hide ? core::ConstraintToolCommand::Op::HideBars : core::ConstraintToolCommand::Op::ShowBars;
    ctx.submit(c);
    done_ = true;
}

void ConstraintBarCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// -PARAMETERS
// ---------------------------------------------------------------------------

void ParametersUiCommand::start(CommandContext& ctx) {
    ask_ = Ask::Option;
    ctx.set_prompt("Enter a parameter option [New/Edit/Rename/Delete/?] <New>: ");
}

void ParametersUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trim(text);
    const std::string u = upper(t);
    using Set = core::SetParameterCommand::Op;
    switch (ask_) {
    case Ask::Option:
        if (t == "?") {
            const std::vector<core::ParameterInfo> all = ctx.parameters();
            if (all.empty()) {
                ctx.echo("There are no parameters.");
            }
            for (const core::ParameterInfo& p : all) {
                char value[40];
                std::snprintf(value, sizeof value, "%.10g", p.value);
                ctx.echo(p.name + " = " + p.expression + (p.expression == value ? "" : std::string("  (") + value + ")"));
            }
            done_ = true;
            return;
        }
        if (u.empty() || u == "N" || u == "NEW") {
            op_ = Op::New;
        } else if (u == "E" || u == "EDIT") {
            op_ = Op::Edit;
        } else if (u == "R" || u == "RENAME") {
            op_ = Op::Rename;
        } else if (u == "D" || u == "DELETE") {
            op_ = Op::Delete;
        } else {
            ctx.echo("Invalid option keyword.");
            return;
        }
        ask_ = Ask::Name;
        ctx.set_prompt("Enter parameter name: ");
        return;
    case Ask::Name: {
        const std::vector<core::ParameterInfo> all = ctx.parameters();
        const bool known = std::any_of(all.begin(), all.end(), [&](const core::ParameterInfo& p) { return core::same_parameter_name(p.name, t); });
        if (op_ == Op::New && (!core::parameter_name_ok(t) || known)) {
            ctx.echo(known ? "There is a parameter of that name already."
                           : "A name starts with a letter and has letters, digits and _ only.");
            return;
        }
        if (t.empty()) {
            done_ = true;
            return;
        }
        parameter_ = t;
        if (op_ == Op::Delete) {
            ctx.submit(core::SetParameterCommand{Set::Delete, t, {}, ctx.group_id()});
            done_ = true;
            return;
        }
        ask_ = Ask::Text;
        ctx.set_prompt(op_ == Op::Rename ? "Enter new name: " : "Enter expression: ");
        return;
    }
    case Ask::Text:
        if (t.empty()) {
            ctx.echo(op_ == Op::Rename ? "A name is required." : "A number or an expression is required.");
            return;
        }
        ctx.submit(core::SetParameterCommand{op_ == Op::Rename ? Set::Rename : Set::Set, parameter_, t, ctx.group_id()});
        done_ = true;
        return;
    }
}

void ParametersUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

} // namespace musacad::command
