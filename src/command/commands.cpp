// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/command/commands.hpp"

#include "musacad/core/annotation.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <optional>
#include <string>

#include "musacad/command/calc.hpp"
#include "musacad/command/coordinate.hpp"
#include "musacad/command/snap_keywords.hpp"
#include "musacad/core/viewport_shape.hpp"
#include "musacad/core/grips.hpp"
#include "musacad/core/image.hpp"
#include "musacad/core/hatch.hpp"
#include "musacad/core/hatch_pattern.hpp"
#include "musacad/core/mleader_blocks.hpp"
#include "musacad/core/linetype.hpp"
#include "musacad/core/dimension.hpp"
#include "musacad/core/ellipse.hpp"
#include "musacad/core/polygon.hpp"
#include "musacad/core/spline_eval.hpp"
#include "musacad/core/math/tangent_circle.hpp"
#include "musacad/core/text/justify.hpp"
#include "musacad/core/text/mtext.hpp"
#include "musacad/core/units.hpp"
#include "musacad/core/polyline_ops.hpp"
#include "musacad/core/io/dxf.hpp"

namespace musacad::command {

namespace {

std::string fmt4(double v); // "%.4f", defined with DONUT below

std::string upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

std::string trimmed(const std::string& s) {
    std::size_t a = 0;
    std::size_t b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) {
        ++a;
    }
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) {
        --b;
    }
    return s.substr(a, b - a);
}

/// The patterns of the .pat files on the support paths, read now (the folder's files may
/// change between commands).
std::vector<core::hatch::Pattern> support_patterns(const CommandContext& ctx) {
    std::vector<core::hatch::Pattern> out;
    for (const std::string& dir : ctx.support_paths()) {
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            std::string ext = entry.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext != ".pat" || !entry.is_regular_file(ec)) {
                continue;
            }
            std::ifstream f(entry.path(), std::ios::binary);
            std::ostringstream text;
            text << f.rdbuf();
            for (core::hatch::Pattern& p : core::hatch::parse_pat(text.str())) {
                out.push_back(std::move(p));
            }
        }
    }
    return out;
}

/// A hatch pattern by name: SOLID, built in, the drawing's own, or one in a .pat file on the
/// support paths -- which is then brought into the drawing, as AutoCAD keeps a pattern with
/// its hatch. False when there is none of that name.
bool find_hatch_pattern(CommandContext& ctx, const std::string& name) {
    if (name == "SOLID" || core::hatch::builtin_pattern(name) != nullptr) {
        return true;
    }
    for (const std::string& n : ctx.custom_patterns()) {
        if (upper(n) == name) {
            return true;
        }
    }
    for (core::hatch::Pattern& p : support_patterns(ctx)) {
        if (upper(p.name) == name && !p.lines.empty()) {
            p.name = name;
            ctx.submit(core::AddPatternCommand{std::move(p)});
            return true;
        }
    }
    return false;
}

/// HATCH's `?`: every pattern there is to name.
std::string hatch_pattern_list(const CommandContext& ctx) {
    std::string line = "Patterns: SOLID";
    for (const std::string& n : core::hatch::builtin_pattern_names()) {
        line += " " + n;
    }
    for (const std::string& n : ctx.custom_patterns()) {
        line += " " + upper(n);
    }
    for (const core::hatch::Pattern& p : support_patterns(ctx)) {
        line += " " + upper(p.name);
    }
    return line;
}

/// A direction typed in degrees, from the X axis of the UCS.
double typed_direction(const CommandContext& ctx, double degrees) {
    return core::to_radians(degrees) + ctx.ucs().angle;
}

/// Parses a point, echoing the interpretation on success or the error on
/// failure. Returns nullopt (after echoing the error) when invalid -- the caller
/// re-prompts rather than aborting.
std::optional<core::Vec2> read_point(CommandContext& ctx, const std::string& text) {
    // Enter at a point prompt with no default: AutoCAD asks again, saying nothing.
    if (trimmed(text).empty()) {
        return std::nullopt;
    }
    // An object snap for this one pick, or FROM / M2P / TT / TK: the point follows.
    if (ctx.point_modifier(text)) {
        return std::nullopt;
    }
    // Direct distance entry: a bare number goes along the cursor's bearing from the last
    // point (the cursor with ortho / polar applied, as AutoCAD does it).
    std::optional<double> bearing;
    const auto last = ctx.last_point();
    if (const auto cur = ctx.cursor_world(); last && cur && core::distance(*last, *cur) > 1e-12) {
        bearing = std::atan2(cur->y - last->y, cur->x - last->x);
    }
    const CoordParse p = parse_coordinate(text, last, bearing, ctx.input_in_world() ? core::Ucs{} : ctx.ucs(), ctx.units());
    if (!p.ok) {
        ctx.echo(p.error);
        return std::nullopt;
    }
    // LIMITS on: a point outside the drawing's limits is refused, as AutoCAD refuses it.
    if (const CommandContext::Limits lim = ctx.limits();
        lim.on && (p.point.x < lim.min.x || p.point.y < lim.min.y || p.point.x > lim.max.x || p.point.y > lim.max.y)) {
        ctx.echo("**Outside limits");
        return std::nullopt;
    }
    ctx.echo("  = " + p.interpretation);
    return p.point;
}

} // namespace

std::optional<core::Vec2> read_point_input(CommandContext& ctx, const std::string& text) { return read_point(ctx, text); }

// ---------------------------------------------------------------------------
// LINE
// ---------------------------------------------------------------------------
void LineCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Specify first point: ");
}

void LineCommand::prompt_next(CommandContext& ctx) {
    ctx.set_preview({PreviewKind::Segment, {points_.back()}});
    if (fixed_dir_) {
        ctx.set_prompt("Specify length of line: ");
    } else {
        ctx.set_prompt(points_.size() >= 3 ? "Specify next point or [Close/Undo]: "
                                           : "Specify next point or [Undo]: ");
    }
}

void LineCommand::add_segment(CommandContext& ctx, core::Vec2 to) {
    const core::Vec2 from = points_.back();
    ctx.submit(core::AddLineCommand{from, to, ctx.group_id()});
    points_.push_back(to);
    ctx.set_last_point(to);
    ctx.set_last_segment({to, std::atan2(to.y - from.y, to.x - from.x), false});
}

void LineCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    if (points_.empty()) {
        if (t.empty()) {
            // Continue: from the end of the last line or arc; tangent to an arc, with
            // only the length asked.
            const auto seg = ctx.last_segment();
            if (!seg) {
                done_ = true;
                return;
            }
            points_.push_back(seg->end);
            ctx.set_last_point(seg->end);
            if (seg->arc) {
                fixed_dir_ = seg->tangent;
            }
            prompt_next(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            points_.push_back(*p);
            ctx.set_last_point(*p);
            prompt_next(ctx);
        }
        return;
    }
    if (t.empty()) {
        done_ = true; // Enter ends LINE
        return;
    }
    if (u == "U" || u == "UNDO") {
        if (points_.size() >= 2) {
            points_.pop_back();
            ctx.submit(core::UndoLastOpCommand{});
            ctx.set_last_point(points_.back());
            ctx.echo("Undo last segment");
            prompt_next(ctx);
        } else {
            points_.clear();
            fixed_dir_.reset();
            ctx.clear_last_point();
            ctx.clear_preview();
            ctx.set_prompt("Specify first point: ");
        }
        return;
    }
    if ((u == "C" || u == "CLOSE") && points_.size() >= 3) {
        add_segment(ctx, points_.front());
        done_ = true;
        return;
    }
    if (fixed_dir_) {
        double len = 0.0;
        if (parse_number(t, len)) {
            // typed
        } else if (const auto p = read_point(ctx, text)) {
            len = core::distance(points_.back(), *p);
        } else {
            return;
        }
        if (!(len > 0.0)) {
            ctx.echo("Value must be positive and nonzero.");
            return;
        }
        const core::Vec2 to{points_.back().x + len * std::cos(*fixed_dir_),
                            points_.back().y + len * std::sin(*fixed_dir_)};
        fixed_dir_.reset();
        add_segment(ctx, to);
        prompt_next(ctx);
        return;
    }
    if (const auto p = read_point(ctx, text)) {
        add_segment(ctx, *p);
        prompt_next(ctx);
    }
}

void LineCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// CIRCLE
// ---------------------------------------------------------------------------
namespace {
double g_circle_rad = 0.0; // CIRCLERAD: the last radius, the next default
}

void CircleCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Specify center point for circle or [3P/2P/Ttr (tan tan radius)]: ");
}

void CircleCommand::prompt_radius(CommandContext& ctx) {
    const std::string dflt =
        g_circle_rad > 0.0
            ? " <" + core::units::format_length(state_ == State::Diameter ? 2.0 * g_circle_rad : g_circle_rad,
                                                ctx.units()) + ">"
            : "";
    PreviewSpec pv;
    pv.kind = PreviewKind::Circle;
    pv.points = {center_};
    pv.circle_mode = state_ == State::Diameter ? 1 : 0;
    ctx.set_preview(pv);
    ctx.set_prompt(state_ == State::Diameter ? "Specify diameter of circle" + dflt + ": "
                                             : "Specify radius of circle or [Diameter]" + dflt + ": ");
}

void CircleCommand::finish(CommandContext& ctx, core::Vec2 center, double radius) {
    if (!(radius > 0.0)) {
        ctx.echo("Value must be positive and nonzero.");
        return;
    }
    g_circle_rad = radius;
    ctx.submit(core::AddCircleCommand{center, radius, ctx.group_id()});
    ctx.echo("Circle: radius " + core::units::format_length(radius, ctx.units()));
    done_ = true;
}

void CircleCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    double value = 0.0;
    switch (state_) {
    case State::Center:
        if (u == "3P") {
            state_ = State::ThreeFirst;
            ctx.set_prompt("Specify first point on circle: ");
            return;
        }
        if (u == "2P") {
            state_ = State::TwoFirst;
            ctx.set_prompt("Specify first end point of circle's diameter: ");
            return;
        }
        if (u == "T" || u == "TTR") {
            state_ = State::TanFirst;
            ctx.set_prompt("Specify point on object for first tangent of circle: ");
            return;
        }
        if (u == "TTT") { // the ribbon's Tan, Tan, Tan
            state_ = State::TttFirst;
            ctx.set_prompt("Specify point on object for first tangent of circle: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            center_ = *p;
            ctx.set_last_point(*p);
            state_ = State::Radius;
            prompt_radius(ctx);
        }
        return;
    case State::Radius:
    case State::Diameter: {
        if (state_ == State::Radius && (u == "D" || u == "DIAMETER")) {
            state_ = State::Diameter;
            prompt_radius(ctx);
            return;
        }
        const bool by_diameter = state_ == State::Diameter;
        if (t.empty()) {
            if (!(g_circle_rad > 0.0)) {
                ctx.echo("Requires numeric distance or second point.");
                return;
            }
            finish(ctx, center_, g_circle_rad);
            return;
        }
        if (parse_number(t, value)) {
            finish(ctx, center_, by_diameter ? value * 0.5 : value);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            // A pick is the distance from the centre: the radius, or the diameter itself.
            const double d = core::distance(center_, *p);
            finish(ctx, center_, by_diameter ? d * 0.5 : d);
            return;
        }
        ctx.echo("Requires numeric distance or second point.");
        return;
    }
    case State::TwoFirst:
        if (const auto p = read_point(ctx, text)) {
            pts_ = {*p};
            ctx.set_last_point(*p);
            PreviewSpec pv;
            pv.kind = PreviewKind::Circle;
            pv.points = pts_;
            pv.circle_mode = 2;
            ctx.set_preview(pv);
            state_ = State::TwoSecond;
            ctx.set_prompt("Specify second end point of circle's diameter: ");
        }
        return;
    case State::TwoSecond:
        if (const auto p = read_point(ctx, text)) {
            const core::Vec2 c = (pts_[0] + *p) * 0.5;
            const double r = core::distance(pts_[0], *p) * 0.5;
            if (!(r > 0.0)) {
                ctx.echo("Circle does not exist.");
                return;
            }
            finish(ctx, c, r);
        }
        return;
    case State::ThreeFirst:
        if (const auto p = read_point(ctx, text)) {
            pts_ = {*p};
            ctx.set_last_point(*p);
            ctx.set_preview({PreviewKind::Segment, {*p}});
            state_ = State::ThreeSecond;
            ctx.set_prompt("Specify second point on circle: ");
        }
        return;
    case State::ThreeSecond:
        if (const auto p = read_point(ctx, text)) {
            pts_.push_back(*p);
            ctx.set_last_point(*p);
            PreviewSpec pv;
            pv.kind = PreviewKind::Circle;
            pv.points = pts_;
            pv.circle_mode = 3;
            ctx.set_preview(pv);
            state_ = State::ThreeThird;
            ctx.set_prompt("Specify third point on circle: ");
        }
        return;
    case State::ThreeThird:
        if (const auto p = read_point(ctx, text)) {
            core::Vec2 c;
            double r = 0.0;
            if (!core::circumcircle(pts_[0], pts_[1], *p, c, r)) {
                ctx.echo("Circle does not exist.");
                return;
            }
            finish(ctx, c, r);
        }
        return;
    case State::TanFirst:
    case State::TttFirst:
        if (const auto p = read_point(ctx, text)) {
            pts_ = {*p};
            state_ = state_ == State::TanFirst ? State::TanSecond : State::TttSecond;
            ctx.set_prompt("Specify point on object for second tangent of circle: ");
        }
        return;
    case State::TanSecond:
        if (const auto p = read_point(ctx, text)) {
            pts_.push_back(*p);
            state_ = State::TanRadius;
            ctx.set_prompt("Specify radius of circle" +
                           (g_circle_rad > 0.0 ? " <" + core::units::format_length(g_circle_rad, ctx.units()) + ">"
                                               : std::string()) +
                           ": ");
        }
        return;
    case State::TanRadius: {
        double r = 0.0;
        if (t.empty()) {
            r = g_circle_rad;
        } else if (parse_number(t, r)) {
            // typed
        } else if (const auto p = read_point(ctx, text)) {
            r = ctx.last_point() ? core::distance(*ctx.last_point(), *p) : 0.0;
        }
        if (!(r > 0.0)) {
            ctx.echo("Requires numeric distance or second point.");
            return;
        }
        g_circle_rad = r;
        ctx.submit(core::AddCircleTangentCommand{pts_, r, ctx.pick_radius(), ctx.group_id()});
        done_ = true;
        return;
    }
    case State::TttSecond:
        if (const auto p = read_point(ctx, text)) {
            pts_.push_back(*p);
            state_ = State::TttThird;
            ctx.set_prompt("Specify point on object for third tangent of circle: ");
        }
        return;
    case State::TttThird:
        if (const auto p = read_point(ctx, text)) {
            pts_.push_back(*p);
            ctx.submit(core::AddCircleTangentCommand{pts_, 0.0, ctx.pick_radius(), ctx.group_id()});
            done_ = true;
        }
        return;
    }
}

void CircleCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// PLINE
// ---------------------------------------------------------------------------
namespace {
constexpr const char* kPlineArcPrompt =
    "Specify endpoint of arc (hold Ctrl to switch direction) or "
    "[Angle/CEnter/CLose/Direction/Halfwidth/Line/Radius/Second pt/Undo/Width]: ";
}

void PolylineCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    start_w_ = s_width_;
    end_w_ = s_width_;
    ctx.echo("Current line-width is " + core::units::format_length(s_width_, ctx.units()));
    ctx.set_prompt("Specify start point: ");
}

void PolylineCommand::begin_width(CommandContext& ctx, bool half) {
    resume_ = state_;
    half_ = half;
    state_ = State::WidthStart;
    refresh_preview(ctx, 0);
    ctx.set_prompt(std::string("Specify starting ") + (half ? "half-width" : "width") + " <" +
                   core::units::format_length(half ? end_w_ * 0.5 : end_w_, ctx.units()) + ">: ");
}

double PolylineCommand::start_tangent(CommandContext& ctx) const {
    // The heading an arc leaves the last vertex with: the previous segment's end
    // tangent; for a first segment, the last line or arc drawn; else east.
    if (!tangents_.empty()) {
        return tangents_.back();
    }
    if (const auto seg = ctx.last_segment()) {
        return seg->tangent;
    }
    return 0.0;
}

void PolylineCommand::refresh_preview(CommandContext& ctx, int arc_mode) {
    PreviewSpec pv;
    pv.kind = PreviewKind::Polyline;
    pv.points = points_;
    pv.bulges = bulges_;
    pv.widths = widths_;
    pv.pline_w0 = start_w_;
    pv.pline_w1 = end_w_;
    pv.pline_dyn = arc_mode == 0 && state_ == State::Next;
    pv.pline_arc_mode = arc_mode;
    pv.pline_tangent = arc_mode == 4 ? direction_ : start_tangent(ctx);
    pv.pline_angle = angle_;
    pv.pline_radius = radius_;
    pv.pline_center = center_;
    pv.pline_second = second_;
    ctx.set_preview(pv);
}

void PolylineCommand::prompt_next(CommandContext& ctx) {
    if (state_ == State::ArcNext) {
        refresh_preview(ctx, 1);
        ctx.set_prompt(kPlineArcPrompt);
        return;
    }
    state_ = State::Next;
    refresh_preview(ctx, 0);
    ctx.set_prompt(can_close() ? "Specify next point or [Arc/Close/Halfwidth/Length/Undo/Width]: "
                               : "Specify next point or [Arc/Halfwidth/Length/Undo/Width]: ");
}

// Close is offered from the first segment, as in AutoCAD: after one straight segment the
// closing segment runs back over it, and after an arc it makes a shape.
bool PolylineCommand::can_close() const {
    return points_.size() >= 2;
}

void PolylineCommand::add_segment(CommandContext& ctx, core::Vec2 end, double bulge, double end_tangent) {
    bulges_.push_back(bulge);
    tangents_.push_back(end_tangent);
    widths_.push_back(start_w_);
    widths_.push_back(end_w_);
    start_w_ = end_w_; // the ending width stays in force
    points_.push_back(end);
    ctx.set_last_point(end);
}

void PolylineCommand::add_arc(CommandContext& ctx, const std::optional<core::ConstructedArc>& arc) {
    if (!arc) {
        ctx.echo("*Invalid*");
        state_ = State::ArcNext;
        prompt_next(ctx);
        return;
    }
    add_segment(ctx, arc->end_point, arc->bulge(), arc->end_tangent);
    state_ = State::ArcNext;
    prompt_next(ctx);
}

void PolylineCommand::undo_segment(CommandContext& ctx) {
    if (points_.size() >= 2) {
        points_.pop_back();
        bulges_.pop_back();
        tangents_.pop_back();
        if (widths_.size() >= 2) {
            widths_.resize(widths_.size() - 2);
        }
        ctx.set_last_point(points_.back());
        prompt_next(ctx);
        return;
    }
    points_.clear();
    bulges_.clear();
    tangents_.clear();
    widths_.clear();
    state_ = State::Start;
    ctx.clear_last_point();
    ctx.clear_preview();
    ctx.set_prompt("Specify start point: ");
}

void PolylineCommand::finish(CommandContext& ctx, bool closed) {
    if (points_.size() < 2) {
        done_ = true;
        return;
    }
    core::AddPolylineCommand poly;
    poly.points = points_;
    poly.closed = closed;
    poly.group = ctx.group_id();
    bool any_arc = false;
    for (const double b : bulges_) {
        any_arc = any_arc || std::abs(b) > 1e-12;
    }
    if (any_arc) {
        poly.bulges = bulges_;
        poly.bulges.resize(points_.size(), 0.0);
    }
    // Two widths per vertex: the closing segment (and the vertex an open polyline ends
    // on) takes the width in force.
    std::vector<double> widths = widths_;
    while (widths.size() < 2 * points_.size()) {
        widths.push_back(start_w_);
        widths.push_back(end_w_);
    }
    widths.resize(2 * points_.size());
    if (std::any_of(widths.begin(), widths.end(), [](double w) { return w > 0.0; })) {
        poly.widths = std::move(widths);
    }
    ctx.submit(std::move(poly));
    ctx.echo(closed ? "Closed polyline created."
                    : "Polyline created (" + std::to_string(points_.size()) + " vertices).");
    if (closed && bulges_.size() == points_.size()) {
        ctx.set_last_segment({points_.front(), tangents_.back(), std::abs(bulges_.back()) > 1e-12});
    } else if (closed) {
        const core::Vec2 a = points_.back();
        const core::Vec2 b = points_.front();
        ctx.set_last_segment({b, std::atan2(b.y - a.y, b.x - a.x), false});
    } else {
        ctx.set_last_segment({points_.back(), tangents_.back(), std::abs(bulges_.back()) > 1e-12});
    }
    done_ = true;
}

void PolylineCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    const bool ctrl = ctx.ctrl_held();
    const core::Vec2 last = points_.empty() ? core::Vec2{} : points_.back();
    double v = 0.0;
    switch (state_) {
    case State::Start:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            points_.push_back(*p);
            ctx.set_last_point(*p);
            prompt_next(ctx);
        }
        return;

    case State::Next:
        if (t.empty()) {
            finish(ctx, false);
            return;
        }
        if (u == "A" || u == "ARC") {
            state_ = State::ArcNext;
            prompt_next(ctx);
            return;
        }
        if ((u == "C" || u == "CLOSE") && can_close()) {
            finish(ctx, true);
            return;
        }
        if (u == "C" || u == "CLOSE") {
            ctx.echo("Need at least 2 points to close.");
            return;
        }
        if (u == "L" || u == "LENGTH") {
            state_ = State::Length;
            refresh_preview(ctx, 0);
            ctx.set_prompt("Specify length of line: ");
            return;
        }
        if (u == "U" || u == "UNDO") {
            undo_segment(ctx);
            return;
        }
        if (u == "W" || u == "WIDTH" || u == "H" || u == "HALFWIDTH") {
            begin_width(ctx, u.front() == 'H');
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            add_segment(ctx, *p, 0.0, std::atan2(p->y - last.y, p->x - last.x));
            prompt_next(ctx);
        }
        return;

    case State::WidthStart:
    case State::WidthEnd: {
        // A number, or a point whose distance from the last vertex is the value; Enter
        // keeps the default (the width in force, then the starting width just given).
        const bool ending = state_ == State::WidthEnd;
        double w = ending ? start_w_ : end_w_;
        if (!t.empty()) {
            double given = 0.0;
            if (parse_number(t, given)) {
                // typed
            } else if (const auto p = read_point(ctx, text)) {
                given = core::distance(last, *p);
            } else {
                return;
            }
            if (given < 0.0) {
                ctx.echo("Value must be positive or zero.");
                return;
            }
            w = half_ ? given * 2.0 : given;
        }
        if (!ending) {
            start_w_ = w;
            state_ = State::WidthEnd;
            ctx.set_prompt(std::string("Specify ending ") + (half_ ? "half-width" : "width") + " <" +
                           core::units::format_length(half_ ? w * 0.5 : w, ctx.units()) + ">: ");
            return;
        }
        end_w_ = w;
        s_width_ = w;
        state_ = resume_;
        prompt_next(ctx);
        return;
    }

    case State::Length: {
        // Along the previous segment (tangent to an arc), the length typed or picked.
        double len = 0.0;
        if (parse_number(t, len)) {
            // typed
        } else if (const auto p = read_point(ctx, text)) {
            len = core::distance(last, *p);
        } else {
            return;
        }
        if (!(len > 0.0)) {
            ctx.echo("Value must be positive and nonzero.");
            return;
        }
        const double dir = start_tangent(ctx);
        add_segment(ctx, {last.x + len * std::cos(dir), last.y + len * std::sin(dir)}, 0.0, dir);
        state_ = State::Next;
        prompt_next(ctx);
        return;
    }

    case State::ArcNext:
        if (t.empty()) {
            finish(ctx, false);
            return;
        }
        if (u == "A" || u == "ANGLE") {
            state_ = State::ArcAngle;
            ctx.set_prompt("Specify included angle: ");
            return;
        }
        if (u == "CE" || u == "CENTER") {
            state_ = State::ArcCenter;
            ctx.set_prompt("Specify center point of arc: ");
            return;
        }
        if (u == "CL" || u == "CLOSE") {
            if (points_.size() < 2) {
                ctx.echo("Need at least 2 points to close.");
                return;
            }
            // The closing arc: tangent to the last segment, back to the start.
            const auto arc = core::arc_start_end_direction(last, points_.front(), start_tangent(ctx));
            if (!arc) {
                ctx.echo("*Invalid*");
                return;
            }
            bulges_.push_back(arc->bulge());
            tangents_.push_back(arc->end_tangent);
            finish(ctx, true);
            return;
        }
        if (u == "D" || u == "DIRECTION") {
            state_ = State::ArcDirection;
            ctx.set_prompt("Specify the tangent direction for the start point of arc: ");
            return;
        }
        if (u == "L" || u == "LINE") {
            state_ = State::Next;
            prompt_next(ctx);
            return;
        }
        if (u == "R" || u == "RADIUS") {
            state_ = State::ArcRadius;
            ctx.set_prompt("Specify radius of arc: ");
            return;
        }
        if (u == "S" || u == "SECOND" || u == "SECOND PT") {
            state_ = State::ArcSecond;
            ctx.set_prompt("Specify second point on arc: ");
            return;
        }
        if (u == "U" || u == "UNDO") {
            undo_segment(ctx);
            return;
        }
        if (u == "W" || u == "WIDTH" || u == "H" || u == "HALFWIDTH") {
            begin_width(ctx, u.front() == 'H');
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            // Tangent to the previous segment; Ctrl bends it the other way (the arc
            // leaves in the opposite direction, as AutoCAD's Ctrl does here).
            const double dir = start_tangent(ctx) + (ctrl ? core::kPi : 0.0);
            add_arc(ctx, core::arc_start_end_direction(last, *p, dir));
        }
        return;

    case State::ArcAngle:
        if (parse_number(t, v)) {
            angle_ = core::to_radians(v);
            state_ = State::ArcAngleEnd;
            refresh_preview(ctx, 2);
            ctx.set_prompt("Specify endpoint of arc (hold Ctrl to switch direction) or [CEnter/Radius]: ");
        } else {
            ctx.echo("Requires valid numeric angle.");
        }
        return;
    case State::ArcAngleEnd:
        if (u == "CE" || u == "CENTER") {
            state_ = State::ArcCenterAngle;
            ctx.set_prompt("Specify center point of arc: ");
            return;
        }
        if (u == "R" || u == "RADIUS") {
            state_ = State::ArcAngleRadius;
            ctx.set_prompt("Specify radius of arc: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            add_arc(ctx, core::arc_start_end_angle(last, *p, angle_, ctrl));
        }
        return;
    case State::ArcAngleRadius:
        if (parse_number(t, v) && v > 0.0) {
            radius_ = v;
            state_ = State::ArcAngleChordDir;
            ctx.set_prompt("Specify direction of chord for arc <" +
                           core::units::format_angle(start_tangent(ctx), ctx.units()) + ">: ");
        } else {
            ctx.echo("Value must be positive and nonzero.");
        }
        return;
    case State::ArcAngleChordDir:
    case State::ArcRadiusChordDir: {
        // The chord of an arc of radius r and included angle a is 2 r sin(a / 2), laid
        // along the given direction from the last vertex.
        double dir = start_tangent(ctx);
        if (t.empty()) {
            // the default direction
        } else if (parse_number(t, v)) {
            dir = typed_direction(ctx, v);
        } else if (const auto p = read_point(ctx, text)) {
            dir = std::atan2(p->y - last.y, p->x - last.x);
        } else {
            return;
        }
        const double chord = 2.0 * radius_ * std::sin(std::abs(angle_) * 0.5);
        const core::Vec2 e{last.x + chord * std::cos(dir), last.y + chord * std::sin(dir)};
        add_arc(ctx, core::arc_start_end_angle(last, e, angle_, ctrl));
        return;
    }

    case State::ArcCenter:
        if (const auto p = read_point(ctx, text)) {
            center_ = *p;
            state_ = State::ArcCenterEnd;
            refresh_preview(ctx, 3);
            ctx.set_prompt("Specify endpoint of arc (hold Ctrl to switch direction) or [Angle/Length]: ");
        }
        return;
    case State::ArcCenterEnd:
        if (u == "A" || u == "ANGLE") {
            state_ = State::ArcCenterAngle;
            ctx.set_prompt("Specify included angle: ");
            return;
        }
        if (u == "L" || u == "LENGTH") {
            state_ = State::ArcCenterLength;
            ctx.set_prompt("Specify length of chord: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            add_arc(ctx, core::arc_start_center_end(last, center_, *p, ctrl));
        }
        return;
    case State::ArcCenterAngle:
        if (parse_number(t, v)) {
            add_arc(ctx, core::arc_start_center_angle(last, center_, core::to_radians(v), ctrl));
        } else if (const auto p = read_point(ctx, text)) {
            // From [Angle] > [CEnter]: the point is the centre, the angle already given.
            add_arc(ctx, core::arc_start_center_angle(last, *p, angle_, ctrl));
        }
        return;
    case State::ArcCenterLength:
        if (parse_number(t, v)) {
            add_arc(ctx, core::arc_start_center_length(last, center_, v, ctrl));
        } else if (const auto p = read_point(ctx, text)) {
            add_arc(ctx, core::arc_start_center_length(last, center_, core::distance(last, *p), ctrl));
        }
        return;

    case State::ArcDirection:
        if (parse_number(t, v)) {
            direction_ = typed_direction(ctx, v);
        } else if (const auto p = read_point(ctx, text)) {
            direction_ = std::atan2(p->y - last.y, p->x - last.x);
        } else {
            return;
        }
        state_ = State::ArcDirectionEnd;
        refresh_preview(ctx, 4);
        ctx.set_prompt("Specify endpoint of arc: ");
        return;
    case State::ArcDirectionEnd:
        if (const auto p = read_point(ctx, text)) {
            add_arc(ctx, core::arc_start_end_direction(last, *p, direction_));
        }
        return;

    case State::ArcRadius:
        if (parse_number(t, v) && v > 0.0) {
            radius_ = v;
            state_ = State::ArcRadiusEnd;
            refresh_preview(ctx, 5);
            ctx.set_prompt("Specify endpoint of arc (hold Ctrl to switch direction) or [Angle]: ");
        } else {
            ctx.echo("Value must be positive and nonzero.");
        }
        return;
    case State::ArcRadiusEnd:
        if (u == "A" || u == "ANGLE") {
            state_ = State::ArcRadiusAngle;
            ctx.set_prompt("Specify included angle: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            add_arc(ctx, core::arc_start_end_radius(last, *p, radius_, ctrl));
        }
        return;
    case State::ArcRadiusAngle:
        if (parse_number(t, v)) {
            angle_ = core::to_radians(v);
            state_ = State::ArcRadiusChordDir;
            ctx.set_prompt("Specify direction of chord for arc <" +
                           core::units::format_angle(start_tangent(ctx), ctx.units()) + ">: ");
        } else {
            ctx.echo("Requires valid numeric angle.");
        }
        return;

    case State::ArcSecond:
        if (const auto p = read_point(ctx, text)) {
            second_ = *p;
            state_ = State::ArcSecondEnd;
            refresh_preview(ctx, 6);
            ctx.set_prompt("Specify end point of arc: ");
        }
        return;
    case State::ArcSecondEnd:
        if (const auto p = read_point(ctx, text)) {
            add_arc(ctx, core::arc_three_points(last, second_, *p));
        }
        return;
    }
}

void PolylineCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// ARC (three-point)
// ---------------------------------------------------------------------------
namespace {
constexpr const char* kArcCenterEndPrompt =
    "Specify end point of arc (hold Ctrl to switch direction) or [Angle/chord Length]: ";
constexpr const char* kArcEndCenterPrompt =
    "Specify center point of arc (hold Ctrl to switch direction) or [Angle/Direction/Radius]: ";
double bearing_of(core::Vec2 from, core::Vec2 to) {
    return std::atan2(to.y - from.y, to.x - from.x);
}
double positive_turn(double a) {
    a = std::fmod(a, core::kTwoPi);
    return a < 0.0 ? a + core::kTwoPi : a;
}
} // namespace

void ArcCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Specify start point of arc or [Center]: ");
}

void ArcCommand::preview(CommandContext& ctx, int mode) {
    PreviewSpec pv;
    pv.kind = PreviewKind::Arc;
    pv.arc_mode = mode;
    switch (mode) {
    case 1:
        pv.points = {s_, m_};
        break;
    case 2:
    case 3:
    case 4:
        pv.points = {s_, c_};
        break;
    case 5:
    case 6:
    case 7:
    case 8:
        pv.points = {s_, e_};
        break;
    default:
        pv.points = {s_};
        pv.arc_tangent = tangent_;
        break;
    }
    ctx.set_preview(pv);
}

void ArcCommand::commit(CommandContext& ctx, const std::optional<core::ConstructedArc>& arc) {
    if (!arc) {
        ctx.echo("*Invalid*");
        return;
    }
    ctx.submit(core::AddArcCommand{arc->center, arc->radius, arc->start, arc->end, ctx.group_id()});
    ctx.set_last_point(arc->end_point);
    ctx.set_last_segment({arc->end_point, arc->end_tangent, true});
    done_ = true;
}

void ArcCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    const bool ctrl = ctx.ctrl_held();
    double v = 0.0;
    switch (state_) {
    case State::Start:
        if (t.empty()) {
            // Continue: tangent from the end of the last line or arc.
            const auto seg = ctx.last_segment();
            if (!seg) {
                return; // nothing to continue from: the prompt stands
            }
            s_ = seg->end;
            tangent_ = seg->tangent;
            ctx.set_last_point(s_);
            state_ = State::ContinueEnd;
            preview(ctx, 9);
            ctx.set_prompt("Specify end point of arc (hold Ctrl to switch direction): ");
            return;
        }
        if (u == "C" || u == "CENTER") {
            state_ = State::CenterFirst;
            ctx.set_prompt("Specify center point of arc: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            s_ = *p;
            ctx.set_last_point(s_);
            state_ = State::Second;
            ctx.set_preview({PreviewKind::Segment, {s_}});
            ctx.set_prompt("Specify second point of arc or [Center/End]: ");
        }
        return;
    case State::Second:
        if (u == "C" || u == "CENTER") {
            state_ = State::AwaitCenter;
            ctx.set_prompt("Specify center point of arc: ");
            return;
        }
        if (u == "E" || u == "END") {
            state_ = State::AwaitEnd;
            ctx.set_prompt("Specify end point of arc: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            m_ = *p;
            ctx.set_last_point(m_);
            state_ = State::ThreeEnd;
            preview(ctx, 1);
            ctx.set_prompt("Specify end point of arc: ");
        }
        return;
    case State::ThreeEnd:
        if (const auto p = read_point(ctx, text)) {
            const auto arc = core::arc_three_points(s_, m_, *p);
            if (!arc) {
                ctx.echo("*Invalid*"); // collinear: pick a different end point
                return;
            }
            commit(ctx, arc);
        }
        return;
    case State::AwaitCenter:
        if (const auto p = read_point(ctx, text)) {
            c_ = *p;
            ctx.set_last_point(c_);
            state_ = State::CenterEnd;
            preview(ctx, 2);
            ctx.set_prompt(kArcCenterEndPrompt);
        }
        return;
    case State::CenterEnd:
        if (u == "A" || u == "ANGLE") {
            state_ = State::CenterAngle;
            preview(ctx, 3);
            ctx.set_prompt("Specify included angle (hold Ctrl to switch direction): ");
            return;
        }
        if (u == "L" || u == "LENGTH") {
            state_ = State::CenterLength;
            preview(ctx, 4);
            ctx.set_prompt("Specify length of chord (hold Ctrl to switch direction): ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            commit(ctx, core::arc_start_center_end(s_, c_, *p, ctrl));
        }
        return;
    case State::CenterAngle:
        if (parse_number(t, v)) {
            commit(ctx, core::arc_start_center_angle(s_, c_, core::to_radians(v), ctrl));
        } else if (const auto p = read_point(ctx, text)) {
            // A point gives the angle it makes at the centre with the start point.
            const double ang = positive_turn(bearing_of(c_, *p) - bearing_of(c_, s_));
            commit(ctx, core::arc_start_center_angle(s_, c_, ang, ctrl));
        }
        return;
    case State::CenterLength:
        if (parse_number(t, v)) {
            commit(ctx, core::arc_start_center_length(s_, c_, v, ctrl));
        } else if (const auto p = read_point(ctx, text)) {
            commit(ctx, core::arc_start_center_length(s_, c_, core::distance(s_, *p), ctrl));
        }
        return;
    case State::AwaitEnd:
        if (const auto p = read_point(ctx, text)) {
            e_ = *p;
            ctx.set_last_point(e_);
            state_ = State::EndCenter;
            preview(ctx, 5);
            ctx.set_prompt(kArcEndCenterPrompt);
        }
        return;
    case State::EndCenter:
        if (u == "A" || u == "ANGLE") {
            state_ = State::EndAngle;
            preview(ctx, 6);
            ctx.set_prompt("Specify included angle (hold Ctrl to switch direction): ");
            return;
        }
        if (u == "D" || u == "DIRECTION") {
            state_ = State::EndDirection;
            preview(ctx, 7);
            ctx.set_prompt(
                "Specify tangent direction for the start point of arc (hold Ctrl to switch direction): ");
            return;
        }
        if (u == "R" || u == "RADIUS") {
            state_ = State::EndRadius;
            preview(ctx, 8);
            ctx.set_prompt("Specify radius of arc (hold Ctrl to switch direction): ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            commit(ctx, core::arc_start_center_end(s_, *p, e_, ctrl));
        }
        return;
    case State::EndAngle:
        if (parse_number(t, v)) {
            commit(ctx, core::arc_start_end_angle(s_, e_, core::to_radians(v), ctrl));
        } else if (const auto p = read_point(ctx, text)) {
            commit(ctx, core::arc_start_end_angle(s_, e_, positive_turn(bearing_of(s_, *p)), ctrl));
        }
        return;
    case State::EndDirection: {
        // Ctrl: the other arc of the same circle, which leaves the start the other way.
        const double flip = ctrl ? core::kPi : 0.0;
        if (parse_number(t, v)) {
            commit(ctx, core::arc_start_end_direction(s_, e_, typed_direction(ctx, v) + flip));
        } else if (const auto p = read_point(ctx, text)) {
            commit(ctx, core::arc_start_end_direction(s_, e_, bearing_of(s_, *p) + flip));
        }
        return;
    }
    case State::EndRadius:
        if (parse_number(t, v)) {
            commit(ctx, core::arc_start_end_radius(s_, e_, v, ctrl));
        } else if (const auto p = read_point(ctx, text)) {
            commit(ctx, core::arc_start_end_radius(s_, e_, core::distance(e_, *p), ctrl));
        }
        return;
    case State::CenterFirst:
        if (const auto p = read_point(ctx, text)) {
            c_ = *p;
            ctx.set_last_point(c_);
            state_ = State::CenterStart;
            ctx.set_preview({PreviewKind::Segment, {c_}});
            ctx.set_prompt("Specify start point of arc: ");
        }
        return;
    case State::CenterStart:
        if (const auto p = read_point(ctx, text)) {
            s_ = *p;
            ctx.set_last_point(s_);
            state_ = State::CenterEnd;
            preview(ctx, 2);
            ctx.set_prompt(kArcCenterEndPrompt);
        }
        return;
    case State::ContinueEnd:
        if (const auto p = read_point(ctx, text)) {
            // Ctrl: the other arc of the same circle, leaving against the last segment.
            commit(ctx, core::arc_start_end_direction(s_, *p, tangent_ + (ctrl ? core::kPi : 0.0)));
        }
        return;
    }
}

void ArcCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// RECTANGLE
// ---------------------------------------------------------------------------
void RectangleCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    // The modes in force, in AutoCAD's order; nothing is said when there are none.
    const auto fmt = [&](double v) { return core::units::format_length(v, ctx.units()); };
    std::string modes;
    if (chamfer_d1_ > 0.0 || chamfer_d2_ > 0.0) {
        modes += "  Chamfer=" + fmt(chamfer_d1_) + " x " + fmt(chamfer_d2_);
    }
    if (elevation_ != 0.0) {
        modes += "  Elevation=" + fmt(elevation_);
    }
    if (fillet_r_ > 0.0) {
        modes += "  Fillet=" + fmt(fillet_r_);
    }
    if (thickness_ != 0.0) {
        modes += "  Thickness=" + fmt(thickness_);
    }
    if (line_width_ > 0.0) {
        modes += "  Width=" + fmt(line_width_);
    }
    if (!modes.empty()) {
        ctx.echo("Current rectangle modes:" + modes.substr(1));
    }
    ctx.set_prompt(first_prompt());
}

void RectangleCommand::input(CommandContext& ctx, const std::string& text) {
    constexpr const char* kCornerPrompt = "Specify other corner point or [Area/Dimensions/Rotation]: ";
    const std::string up = upper(trimmed(text));
    const double axis = ctx.ucs().angle; // `rotation_` is from the UCS's X axis
    const auto fmt = [&](double v) { return core::units::format_length(v, ctx.units()); };

    // Push the cursor preview for the current state: corner-to-corner by default, or a
    // FIXED-SIZE quadrant-flip rectangle once dimensions/area are chosen. Carries rotation.
    const auto refresh_preview = [&] {
        PreviewSpec pv{PreviewKind::Rectangle, {first_}};
        if (has_dims_) {
            pv.fixed_w = length_;
            pv.fixed_h = width_;
        }
        pv.rect_rotation = rotation_ + axis;
        pv.rect_fillet = fillet_r_;
        pv.rect_chamfer_d1 = chamfer_d1_;
        pv.rect_chamfer_d2 = chamfer_d2_;
        // Every state except the corner pick is a single scalar/keyword sub-prompt:
        // with DYN on it shows the at-cursor cell, not the two-field corner drag.
        pv.scalar_prompt = state_ != State::First && state_ != State::AwaitCorner;
        ctx.set_preview(pv);
    };
    // Commit the closed polyline through the outline the rubber band draws (the corners
    // rounded or chamfered by the routines FILLET / CHAMFER use, so they cannot disagree).
    // A treatment that does not fit falls back to square corners and says so, which is
    // what AutoCAD does with an oversized radius.
    const auto commit = [&](core::Vec2 other) {
        std::vector<core::Vec2> c;
        std::vector<double> bulges;
        if (!core::polyline_ops::rectangle_outline(first_, other, rotation_ + axis, fillet_r_, chamfer_d1_,
                                                   chamfer_d2_, c, bulges)) {
            ctx.echo(fillet_r_ > 0.0
                         ? "Fillet radius too large for this rectangle: drawn with square corners."
                         : "Chamfer distances too large for this rectangle: drawn with square corners.");
        }
        core::AddPolylineCommand poly;
        if (line_width_ > 0.0) {
            poly.widths.assign(2 * c.size(), line_width_);
        }
        poly.elevation = elevation_;
        poly.thickness = thickness_;
        poly.points = std::move(c);
        poly.closed = true;
        poly.group = ctx.group_id();
        poly.bulges = std::move(bulges);
        ctx.submit(std::move(poly));
        ctx.echo("Rectangle created.");
        s_rotation_ = rotation_;
        done_ = true;
    };
    // The area the corner treatment removes: four quarter-round cut-outs, or four
    // chamfer triangles -- AutoCAD's Area option means the area of the finished shape.
    const auto corner_loss = [&] {
        if (fillet_r_ > 0.0) {
            return (4.0 - core::kPi) * fillet_r_ * fillet_r_;
        }
        return 2.0 * chamfer_d1_ * chamfer_d2_;
    };
    const auto fmt4 = [](double v) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.4f", v);
        return std::string(buf);
    };
    // A non-numeric entry at a value prompt must not trap the user: drop back to the
    // other-corner pick (AutoCAD-style), preserving any dims/rotation already chosen.
    const auto revert_to_corner = [&] {
        state_ = State::AwaitCorner;
        refresh_preview();
        ctx.set_prompt(kCornerPrompt);
    };

    switch (state_) {
    case State::First:
        if (up == "C" || up == "CHAMFER") {
            state_ = State::ChamferD1;
            ctx.set_prompt("Specify first chamfer distance for rectangles <" + fmt4(chamfer_d1_) +
                           ">: ");
            return;
        }
        if (up == "F" || up == "FILLET") {
            state_ = State::FilletR;
            ctx.set_prompt("Specify fillet radius for rectangles <" + fmt4(fillet_r_) + ">: ");
            return;
        }
        if (up == "W" || up == "WIDTH") {
            state_ = State::LineWidth;
            ctx.set_prompt("Specify line width for rectangles <" + fmt4(line_width_) + ">: ");
            return;
        }
        if (up == "E" || up == "ELEVATION") {
            state_ = State::Elevation;
            ctx.set_prompt("Specify the elevation for rectangles <" + fmt4(elevation_) + ">: ");
            return;
        }
        if (up == "T" || up == "THICKNESS") {
            state_ = State::Thickness;
            ctx.set_prompt("Specify thickness for rectangles <" + fmt4(thickness_) + ">: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            ctx.set_last_point(*p);
            state_ = State::AwaitCorner;
            refresh_preview();
            ctx.set_prompt(kCornerPrompt);
        }
        return;

    case State::LineWidth: {
        double v = line_width_;
        if (!up.empty() && (!parse_number(text, v) || v < 0.0)) {
            ctx.echo("Enter a width of zero or more.");
            return;
        }
        line_width_ = v;
        s_line_width_ = v;
        state_ = State::First;
        ctx.set_prompt(first_prompt());
        return;
    }
    case State::Elevation: {
        double v = elevation_;
        if (!up.empty() && !parse_number(text, v)) {
            ctx.echo("Requires numeric distance.");
            return;
        }
        elevation_ = v;
        s_elevation_ = v;
        state_ = State::First;
        ctx.set_prompt(first_prompt());
        return;
    }
    case State::Thickness: {
        double v = thickness_;
        if (!up.empty() && !parse_number(text, v)) {
            ctx.echo("Requires numeric distance.");
            return;
        }
        thickness_ = v;
        s_thickness_ = v;
        state_ = State::First;
        ctx.set_prompt(first_prompt());
        return;
    }
    case State::ChamferD1: {
        double v = chamfer_d1_; // Enter keeps the current default
        if (!up.empty() && (!parse_number(text, v) || v < 0.0)) {
            ctx.echo("Enter a distance of zero or more.");
            return;
        }
        chamfer_d1_ = v;
        state_ = State::ChamferD2;
        // AutoCAD defaults the second distance to the first just entered.
        ctx.set_prompt("Specify second chamfer distance for rectangles <" + fmt4(chamfer_d1_) +
                       ">: ");
        return;
    }
    case State::ChamferD2: {
        double v = chamfer_d1_;
        if (!up.empty() && (!parse_number(text, v) || v < 0.0)) {
            ctx.echo("Enter a distance of zero or more.");
            return;
        }
        chamfer_d2_ = v;
        fillet_r_ = 0.0; // the treatment set last wins
        s_chamfer_d1_ = chamfer_d1_;
        s_chamfer_d2_ = chamfer_d2_;
        s_fillet_r_ = 0.0;
        state_ = State::First;
        ctx.set_prompt(first_prompt());
        return;
    }
    case State::FilletR: {
        double v = fillet_r_;
        if (!up.empty() && (!parse_number(text, v) || v < 0.0)) {
            ctx.echo("Enter a radius of zero or more.");
            return;
        }
        fillet_r_ = v;
        chamfer_d1_ = chamfer_d2_ = 0.0;
        s_fillet_r_ = fillet_r_;
        s_chamfer_d1_ = s_chamfer_d2_ = 0.0;
        state_ = State::First;
        ctx.set_prompt(first_prompt());
        return;
    }

    case State::AwaitCorner: {
        if (up == "D" || up == "DIMENSIONS") {
            state_ = State::DimLen;
            refresh_preview();
            ctx.set_prompt("Specify length for rectangles <" + fmt(s_length_) + ">: ");
            return;
        }
        if (up == "A" || up == "AREA") {
            state_ = State::AreaVal;
            refresh_preview();
            ctx.set_prompt("Enter area of rectangle in current units <" + fmt(s_area_) + ">: ");
            return;
        }
        if (up == "R" || up == "ROTATION") {
            state_ = State::RotVal;
            refresh_preview();
            ctx.set_prompt("Specify rotation angle or [Pick points] <" +
                           core::units::format_angle(rotation_, ctx.units()) + ">: ");
            return;
        }
        const auto p = read_point(ctx, text);
        if (!p) {
            return; // read_point echoed the error; stay put
        }
        // The corner before the rectangle is turned about the first one: the pick is where it
        // ends up.
        const core::Vec2 d = core::Ucs{first_, rotation_ + axis}.to_ucs(*p);
        core::Vec2 other = rotation_ + axis == 0.0 ? *p : first_ + d;
        if (has_dims_) {
            // Fixed size; the pick's quadrant relative to first_ flips the direction.
            other = first_ + core::Vec2{d.x >= 0.0 ? length_ : -length_, d.y >= 0.0 ? width_ : -width_};
        }
        commit(other);
        return;
    }

    case State::DimLen: {
        double v = s_length_; // Enter keeps the remembered default
        if (!up.empty() && (!parse_number(text, v) || v <= 0.0)) {
            revert_to_corner();
            return;
        }
        length_ = v;
        s_length_ = v;
        state_ = State::DimWid;
        refresh_preview();
        ctx.set_prompt("Specify width for rectangles <" + fmt(s_width_) + ">: ");
        return;
    }
    case State::DimWid: {
        double v = s_width_;
        if (!up.empty() && (!parse_number(text, v) || v <= 0.0)) {
            revert_to_corner();
            return;
        }
        width_ = v;
        s_width_ = v;
        has_dims_ = true;
        revert_to_corner(); // back to the corner pick, now with a fixed-size preview
        return;
    }

    case State::AreaVal: {
        double v = s_area_;
        if (!up.empty() && (!parse_number(text, v) || v <= 0.0)) {
            revert_to_corner();
            return;
        }
        area_ = v;
        s_area_ = v;
        state_ = State::AreaSide;
        refresh_preview();
        ctx.set_prompt("Calculate rectangle dimensions based on [Length/Width] <Length>: ");
        return;
    }
    case State::AreaSide:
        area_by_length_ = !(up == "W" || up == "WIDTH"); // default + L/Length -> length
        state_ = State::AreaSideVal;
        refresh_preview();
        ctx.set_prompt(area_by_length_ ? "Enter rectangle length <" + fmt(s_length_) + ">: "
                                       : "Enter rectangle width <" + fmt(s_width_) + ">: ");
        return;
    case State::AreaSideVal: {
        double v = area_by_length_ ? s_length_ : s_width_;
        if (!up.empty() && (!parse_number(text, v) || v <= 0.0)) {
            revert_to_corner();
            return;
        }
        // The other side from the area of the finished shape: the corner treatment's
        // cut-outs are added back before dividing (both positive, so the side is too; corners
        // that do not fit the result are left square, as rectangle_outline does).
        const double gross = area_ + corner_loss();
        if (area_by_length_) {
            length_ = v;
            width_ = gross / v;
        } else {
            width_ = v;
            length_ = gross / v;
        }
        s_length_ = length_;
        s_width_ = width_;
        has_dims_ = true;
        revert_to_corner();
        return;
    }

    case State::RotVal: {
        if (up == "P" || up == "PICK" || up == "PICK POINTS") {
            state_ = State::RotPick1;
            ctx.set_prompt("Specify first point: ");
            return;
        }
        double deg = 0.0;
        if (up.empty()) {
            // Enter keeps the rotation in force
        } else if (parse_number(text, deg)) {
            rotation_ = core::to_radians(deg);
        } else if (const auto p = read_point(ctx, text)) {
            rotation_ = std::atan2(p->y - first_.y, p->x - first_.x) - axis; // the bearing from the corner
        }
        s_rotation_ = rotation_;
        revert_to_corner(); // anything else leaves the rotation unchanged
        return;
    }
    case State::RotPick1:
        if (const auto p = read_point(ctx, text)) {
            rot_p1_ = *p;
            ctx.set_last_point(*p);
            state_ = State::RotPick2;
            ctx.set_preview({PreviewKind::Segment, {rot_p1_}});
            ctx.set_prompt("Specify second point: ");
        }
        return;
    case State::RotPick2:
        if (const auto p = read_point(ctx, text)) {
            rotation_ = std::atan2(p->y - rot_p1_.y, p->x - rot_p1_.x) - axis;
            s_rotation_ = rotation_;
            ctx.set_last_point(first_);
            revert_to_corner();
        }
        return;
    }
}

void RectangleCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// ERASE
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// "Select objects:" (issue #46) -- the step every edit command starts with
// ---------------------------------------------------------------------------
void SelectObjectsPhase::begin(CommandContext& ctx, std::string prompt) {
    prompt_ = std::move(prompt);
    sub_ = Sub::Objects;
    active_ = true;
    remove_ = false;
    single_ = false;
    box_ = false;
    crossing_ = false;
    pts_.clear();
    reprompt(ctx);
}

void SelectObjectsPhase::reprompt(CommandContext& ctx) {
    ctx.set_prompt(remove_ ? "Remove objects: " : prompt_);
}

SelectObjectsPhase::Result SelectObjectsPhase::gesture(CommandContext& ctx) {
    if (single_) {
        active_ = false;
        ctx.clear_preview();
        return Result::Done;
    }
    return Result::Continue;
}

SelectObjectsPhase::Result SelectObjectsPhase::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    std::string u = upper(t);
    if (!u.empty() && u.front() == '_') u.erase(0, 1);
    switch (sub_) {
    case Sub::Corner1:
        if (const auto p = read_point(ctx, text)) {
            c1_ = *p;
            sub_ = Sub::Corner2;
            ctx.set_preview({PreviewKind::Rectangle, {c1_}});
            ctx.set_prompt("Specify opposite corner: ");
        }
        return Result::Continue;
    case Sub::Corner2:
        if (const auto p = read_point(ctx, text)) {
            const core::Vec2 mn{std::min(c1_.x, p->x), std::min(c1_.y, p->y)};
            const core::Vec2 mx{std::max(c1_.x, p->x), std::max(c1_.y, p->y)};
            const bool crossing = box_ ? p->x < c1_.x : crossing_; // BOX: by direction
            ctx.submit(core::SelectWindowCommand{mn, mx, crossing, true, true, remove_});
            ctx.clear_preview();
            sub_ = Sub::Objects;
            reprompt(ctx);
            return gesture(ctx);
        }
        return Result::Continue;
    case Sub::Fence:
    case Sub::Polygon: {
        const bool fence = sub_ == Sub::Fence;
        if (t.empty()) {
            if (fence && pts_.size() >= 2) {
                ctx.submit(core::SelectFenceCommand{pts_, remove_, true});
            } else if (!fence && pts_.size() >= 3) {
                ctx.submit(core::SelectPolygonCommand{pts_, crossing_, remove_, true});
            }
            pts_.clear();
            ctx.clear_preview();
            sub_ = Sub::Objects;
            reprompt(ctx);
            return gesture(ctx);
        }
        if (u == "U" || u == "UNDO") {
            if (!pts_.empty()) {
                pts_.pop_back();
            }
        } else if (const auto p = read_point(ctx, text)) {
            pts_.push_back(*p);
            ctx.set_last_point(*p);
        } else {
            return Result::Continue;
        }
        if (pts_.empty()) {
            ctx.clear_preview();
            ctx.set_prompt(fence ? "Specify first fence point or pick/drag cursor: "
                                 : "First polygon point or pick/drag cursor: ");
        } else {
            PreviewSpec pv;
            pv.kind = PreviewKind::Polyline;
            pv.points = pts_;
            ctx.set_preview(pv);
            ctx.set_prompt(fence ? "Specify next fence point or [Undo]: " : "Specify endpoint of line or [Undo]: ");
        }
        return Result::Continue;
    }
    case Sub::GroupName:
        if (!t.empty()) {
            ctx.submit(core::SelectGroupCommand{t, remove_, true});
        }
        sub_ = Sub::Objects;
        reprompt(ctx);
        return Result::Continue;
    case Sub::Objects:
        break;
    }
    if (t.empty()) {
        active_ = false;
        ctx.clear_preview();
        return Result::Done;
    }
    if (u == "W" || u == "WINDOW" || u == "C" || u == "CROSSING" || u == "BOX") {
        crossing_ = u == "C" || u == "CROSSING";
        box_ = u == "BOX";
        sub_ = Sub::Corner1;
        ctx.set_prompt("Specify first corner: ");
    } else if (u == "ALL") {
        ctx.submit(core::SelectAllCommand{true, remove_});
        return gesture(ctx);
    } else if (u == "F" || u == "FENCE") {
        sub_ = Sub::Fence;
        pts_.clear();
        ctx.set_prompt("Specify first fence point or pick/drag cursor: ");
    } else if (u == "WP" || u == "WPOLYGON" || u == "CP" || u == "CPOLYGON") {
        crossing_ = u == "CP" || u == "CPOLYGON";
        sub_ = Sub::Polygon;
        pts_.clear();
        ctx.set_prompt("First polygon point or pick/drag cursor: ");
    } else if (u == "G" || u == "GROUP") {
        sub_ = Sub::GroupName;
        ctx.set_prompt("Enter group name: ");
    } else if (u == "L" || u == "LAST") {
        ctx.submit(core::SelectLastCommand{remove_, true});
        return gesture(ctx);
    } else if (u == "P" || u == "PREVIOUS") {
        ctx.submit(core::SelectPreviousCommand{true, remove_});
        return gesture(ctx);
    } else if (u == "A" || u == "ADD") {
        remove_ = false;
        reprompt(ctx);
    } else if (u == "R" || u == "REMOVE") {
        remove_ = true;
        reprompt(ctx);
    } else if (u == "M" || u == "MULTIPLE" || u == "AU" || u == "AUTO") {
        reprompt(ctx); // the default way of working here
    } else if (u == "U" || u == "UNDO") {
        ctx.submit(core::SelectUndoCommand{});
        reprompt(ctx);
    } else if (u == "SI" || u == "SINGLE") {
        single_ = true;
        reprompt(ctx);
    } else if (const auto p = read_point(ctx, text)) {
        ctx.submit(core::SelectPickCommand{*p, ctx.pick_radius(), true, true, remove_});
        reprompt(ctx);
        return gesture(ctx);
    } else {
        ctx.echo("Expects a point or Window/Last/Crossing/BOX/ALL/Fence/WPolygon/CPolygon/Group/"
                 "Add/Remove/Multiple/Previous/Undo/AUto/SIngle");
        reprompt(ctx);
    }
    return Result::Continue;
}

// ---------------------------------------------------------------------------
// ERASE / OOPS
// ---------------------------------------------------------------------------
void EraseCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.has_selection()) {
        ctx.submit(core::EraseSelectionCommand{ctx.group_id()});
        done_ = true;
        return;
    }
    select_.begin(ctx);
}

void EraseCommand::finish(CommandContext& ctx) {
    if (ctx.has_selection()) {
        ctx.submit(core::EraseSelectionCommand{ctx.group_id()});
    }
    done_ = true;
}

void EraseCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void EraseCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void OopsCommand::start(CommandContext& ctx) {
    ctx.submit(core::OopsCommand{ctx.group_id()});
    done_ = true;
}


void EraseCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// U (undo)
// ---------------------------------------------------------------------------
void UndoCommand::start(CommandContext& ctx) {
    ctx.submit(core::UndoLastGroupCommand{});
    ctx.echo("Undo");
    done_ = true;
}

void UndoCommand::input(CommandContext&, const std::string&) {}

void UndoCommand::cancel(CommandContext&) { done_ = true; }

// ---------------------------------------------------------------------------
// ZOOM
// ---------------------------------------------------------------------------
void ZoomCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Specify corner of window, enter a scale factor (nX or nXP), or "
                   "[All/Center/Dynamic/Extents/Previous/Scale/Window/Object] <real time>: ");
}

void ZoomCommand::remember_view(CommandContext& ctx) {
    core::Vec2 c;
    double s = 0.0;
    if (ctx.view() != nullptr && ctx.view()->current_view(c, s) && s > 0.0) {
        s_previous_.emplace_back(c, s);
        if (s_previous_.size() > 10) {
            s_previous_.erase(s_previous_.begin());
        }
    }
}

bool ZoomCommand::apply_scale(CommandContext& ctx, const std::string& u0) {
    // nX: relative to the view now; nXP: the same here (paper space is one view); n: relative
    // to the drawing limits filling the view.
    std::string u = u0;
    bool relative = false;
    if (u.size() > 2 && u.compare(u.size() - 2, 2, "XP") == 0) {
        u.resize(u.size() - 2);
        relative = true;
    } else if (!u.empty() && u.back() == 'X') {
        u.pop_back();
        relative = true;
    }
    double factor = 0.0;
    if (!parse_number(u, factor) || factor <= 0.0) {
        return false;
    }
    ViewControl* v = ctx.view();
    remember_view(ctx);
    if (relative) {
        if (v != nullptr) {
            v->zoom_scale(factor);
        }
    } else if (v != nullptr) {
        int w = 0;
        int h = 0;
        core::Vec2 c;
        double s = 0.0;
        const CommandContext::Limits lim = ctx.limits();
        const core::Vec2 size = lim.max - lim.min;
        if (v->viewport_size(w, h) && v->current_view(c, s) && size.x > 0.0 && size.y > 0.0) {
            const double fit = std::min(w / size.x, h / size.y);
            v->set_view((lim.min + lim.max) * 0.5, fit * factor);
        }
    }
    ctx.echo("Zoom " + fmt4(factor) + (relative ? "x." : "."));
    done_ = true;
    return true;
}

bool ZoomCommand::frame_bounds(CommandContext& ctx, core::Vec2 min, core::Vec2 max) {
    auto* view = ctx.view();
    int w = 0;
    int h = 0;
    if (!view || !view->viewport_size(w, h) || w <= 0 || h <= 0) {
        return false;
    }
    const core::Vec2 size = max - min;
    if (!std::isfinite(size.x) || !std::isfinite(size.y) || size.x < 0 || size.y < 0) {
        return false;
    }
    core::Vec2 center;
    double scale = 1.0;
    (void)view->current_view(center, scale);
    // A point is centred without magnifying it to the camera's maximum scale.
    if (size.x > 1e-12 || size.y > 1e-12) {
        scale = std::min(w / std::max(size.x, 1e-12), h / std::max(size.y, 1e-12)) / 1.1;
    }
    remember_view(ctx);
    view->set_view((min + max) * 0.5, scale);
    return true;
}

void ZoomCommand::zoom_objects(CommandContext& ctx) {
    core::Vec2 min;
    core::Vec2 max;
    if (ctx.has_selection() && ctx.view() && ctx.view()->selection_bounds(min, max)) {
        frame_bounds(ctx, min, max);
    } else if (ctx.has_selection()) {
        ctx.echo("The selection has no finite extents to zoom to.");
    }
    done_ = true;
}

void ZoomCommand::selection_gesture(CommandContext& ctx) {
    if (step_ == Step::Objects && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        zoom_objects(ctx);
    }
}

void ZoomCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    ViewControl* v = ctx.view();
    switch (step_) {
    case Step::Main:
        if (u.empty()) {
            done_ = true; // real time: the wheel and a drag do it
            return;
        }
        if (u == "A" || u == "ALL") {
            auto limits = ctx.limits();
            core::Vec2 min;
            core::Vec2 max;
            if (v && v->content_bounds(min, max)) {
                limits.min = {std::min(limits.min.x, min.x), std::min(limits.min.y, min.y)};
                limits.max = {std::max(limits.max.x, max.x), std::max(limits.max.y, max.y)};
            }
            frame_bounds(ctx, limits.min, limits.max);
            done_ = true;
            return;
        }
        if (u == "E" || u == "EXTENTS") {
            remember_view(ctx);
            if (v != nullptr) {
                v->zoom_extents();
            }
            ctx.echo("Zoom extents.");
            done_ = true;
            return;
        }
        if (u == "P" || u == "PREVIOUS") {
            if (s_previous_.empty()) {
                ctx.echo("No previous view saved.");
            } else {
                const auto [c, s] = s_previous_.back();
                s_previous_.pop_back();
                if (v != nullptr) {
                    v->set_view(c, s);
                }
            }
            done_ = true;
            return;
        }
        if (u == "O" || u == "OBJECT") {
            if (ctx.has_selection()) {
                zoom_objects(ctx);
            } else {
                step_ = Step::Objects;
                select_.begin(ctx);
            }
            return;
        }
        if (u == "W" || u == "WINDOW" || u == "D" || u == "DYNAMIC") {
            if (u[0] == 'D') {
                ctx.echo("Dynamic zoom is not available; specify a window.");
            }
            step_ = Step::WindowFirst;
            ctx.set_prompt("Specify first corner: ");
            return;
        }
        if (u == "C" || u == "CENTER") {
            step_ = Step::Center;
            ctx.set_prompt("Specify center point: ");
            return;
        }
        if (u == "S" || u == "SCALE") {
            step_ = Step::Scale;
            ctx.set_prompt("Enter a scale factor (nX or nXP): ");
            return;
        }
        if (t.find(',') != std::string::npos || ctx.input_is_pick()) {
            if (const auto p = read_point(ctx, text)) {
                corner_ = *p; // a window's first corner, given at once
                step_ = Step::WindowSecond;
                ctx.set_preview(PreviewSpec{PreviewKind::Rectangle, {corner_}});
                ctx.set_prompt("Specify opposite corner: ");
            }
            return;
        }
        if (!apply_scale(ctx, u)) {
            ctx.echo("Requires a point, a scale factor (nX or nXP), or an option keyword.");
        }
        return;
    case Step::Objects:
        if (!select_.active() || select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            zoom_objects(ctx);
        }
        return;
    case Step::WindowFirst:
        if (const auto p = read_point(ctx, text)) {
            corner_ = *p;
            step_ = Step::WindowSecond;
            ctx.set_preview(PreviewSpec{PreviewKind::Rectangle, {corner_}});
            ctx.set_prompt("Specify opposite corner: ");
        }
        return;
    case Step::WindowSecond:
        if (const auto p = read_point(ctx, text)) {
            ctx.clear_preview();
            const core::Vec2 d{std::abs(p->x - corner_.x), std::abs(p->y - corner_.y)};
            int w = 0;
            int h = 0;
            if (v != nullptr && v->viewport_size(w, h) && d.x > 1e-12 && d.y > 1e-12) {
                remember_view(ctx);
                v->set_view((corner_ + *p) * 0.5, std::min(w / d.x, h / d.y));
            }
            done_ = true;
        }
        return;
    case Step::Center:
        if (const auto p = read_point(ctx, text)) {
            corner_ = *p;
            core::Vec2 c;
            double s = 0.0;
            int w = 0;
            int h = 0;
            const bool have = v != nullptr && v->current_view(c, s) && v->viewport_size(w, h) && s > 0.0;
            step_ = Step::CenterSize;
            ctx.set_prompt("Enter magnification or height <" + fmt4(have ? h / s : 0.0) + ">: ");
        }
        return;
    case Step::CenterSize: {
        core::Vec2 c;
        double s = 0.0;
        int w = 0;
        int h = 0;
        if (v == nullptr || !v->current_view(c, s) || !v->viewport_size(w, h) || s <= 0.0) {
            done_ = true;
            return;
        }
        double scale = s;
        if (!t.empty()) {
            std::string n = u;
            const bool times = !n.empty() && n.back() == 'X';
            if (times) {
                n.pop_back();
            }
            double val = 0.0;
            if (!parse_number(n, val) || val <= 0.0) {
                ctx.echo("Requires a positive magnification (nX) or height.");
                return;
            }
            scale = times ? s * val : h / val;
        }
        remember_view(ctx);
        v->set_view(corner_, scale);
        done_ = true;
        return;
    }
    case Step::Scale:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (!apply_scale(ctx, u)) {
            ctx.echo("Requires a scale factor (nX or nXP).");
        }
        return;
    }
}

void PanCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (!typed_) {
        ZoomCommand::remember_view(ctx);
        if (ctx.view() != nullptr) ctx.view()->set_pan_mode(true);
        ctx.echo("Drag with the left mouse button to pan. Press Esc or Enter to exit.");
        ctx.set_prompt("Pan: ");
        return;
    }
    ctx.set_prompt("Specify base point or displacement: ");
}

void PanCommand::input(CommandContext& ctx, const std::string& text) {
    if (!typed_) {
        if (ctx.view() != nullptr) ctx.view()->set_pan_mode(false);
        done_ = true;
        return;
    }
    if (trimmed(text).empty()) {
        if (base_ && ctx.view() != nullptr) {
            core::Vec2 center;
            double scale = 0.0;
            if (ctx.view()->current_view(center, scale)) {
                ZoomCommand::remember_view(ctx);
                ctx.view()->set_view(center - *base_, scale);
            }
        }
        done_ = true;
        return;
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    if (!base_) {
        base_ = *p;
        ctx.set_last_point(*p);
        ctx.set_preview(PreviewSpec{PreviewKind::Segment, {*p}});
        ctx.set_prompt("Specify second point: ");
        return;
    }
    ctx.clear_preview();
    core::Vec2 c;
    double s = 0.0;
    if (ctx.view() != nullptr && ctx.view()->current_view(c, s)) {
        ZoomCommand::remember_view(ctx);
        ctx.view()->set_view(c - (*p - *base_), s); // the drawing moves by the displacement
    }
    done_ = true;
}

void PanCommand::cancel(CommandContext& ctx) {
    if (!typed_ && ctx.view() != nullptr) ctx.view()->set_pan_mode(false);
    ctx.clear_preview();
    done_ = true;
}

void ZoomCommand::cancel(CommandContext& ctx) {
    ctx.clear_preview();
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// MOVE
// ---------------------------------------------------------------------------
namespace {
std::string displacement_default(CommandContext& ctx, core::Vec2 d) {
    return "<" + core::units::format_length(d.x, ctx.units()) + ", " +
           core::units::format_length(d.y, ctx.units()) + ", " + core::units::format_length(0.0, ctx.units()) + ">";
}
} // namespace

void MoveCommand::begin_base(CommandContext& ctx) {
    state_ = State::Base;
    ctx.set_prompt("Specify base point or [Displacement] <Displacement>: ");
}

void MoveCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (!ctx.has_selection()) {
        state_ = State::Select; // verb-noun: gather the set first
        select_.begin(ctx);
        return;
    }
    begin_base(ctx);
}

void MoveCommand::selection_gesture(CommandContext& ctx) {
    if (state_ == State::Select && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        input(ctx, "");
    }
}

void MoveCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Select:
        if (select_.active() && select_.input(ctx, text) == SelectObjectsPhase::Result::Continue) {
            return;
        }
        if (!ctx.has_selection()) {
            done_ = true; // nothing chosen: the command ends, as AutoCAD's does
            return;
        }
        begin_base(ctx);
        return;
    case State::Base:
        if (t.empty() || u == "D" || u == "DISPLACEMENT") {
            state_ = State::Displacement;
            ctx.set_prompt("Specify displacement " + displacement_default(ctx, s_displacement_) + ": ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            base_ = *p;
            ctx.set_last_point(*p);
            ctx.set_preview({PreviewKind::Move, {*p}});
            state_ = State::Second;
            ctx.set_prompt("Specify second point or <use first point as displacement>: ");
        }
        return;
    case State::Displacement: {
        // A coordinate here is the vector itself (x,y), not a point in the drawing.
        core::Vec2 d = s_displacement_;
        if (!t.empty()) {
            const auto p = read_point(ctx, text);
            if (!p) {
                return;
            }
            d = *p;
        }
        s_displacement_ = d;
        core::MoveSelectionCommand move{d, ctx.group_id()};
        move.say = true; // the drawing says "Moved.", or that fixed objects stayed
        ctx.submit(move);
        done_ = true;
        return;
    }
    case State::Second: {
        core::Vec2 d;
        if (t.empty()) {
            d = *base_; // the first point, taken as a displacement from the origin
        } else if (const auto p = read_point(ctx, text)) {
            d = *p - *base_;
        } else {
            return;
        }
        s_displacement_ = d;
        core::MoveSelectionCommand move{d, ctx.group_id()};
        move.say = true; // the drawing says "Moved.", or that fixed objects stayed
        ctx.submit(move);
        done_ = true;
        return;
    }
    }
}

void MoveCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// COPY (leaves originals; Multiple repeats until Enter/Esc, Single places one)
// ---------------------------------------------------------------------------
void CopyCommand::begin_base(CommandContext& ctx) {
    state_ = State::Base;
    ctx.echo(std::string("Current settings: Copy mode = ") + (s_single_ ? "Single" : "Multiple"));
    ctx.set_prompt("Specify base point or [Displacement/mOde] <Displacement>: ");
}

void CopyCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (!ctx.has_selection()) {
        state_ = State::Select;
        select_.begin(ctx);
        return;
    }
    begin_base(ctx);
}

void CopyCommand::selection_gesture(CommandContext& ctx) {
    if (state_ == State::Select && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        input(ctx, "");
    }
}

void CopyCommand::prompt_second(CommandContext& ctx) {
    state_ = State::Second;
    ctx.set_preview({PreviewKind::Move, {*base_}});
    ctx.set_prompt(placed_ == 0 ? "Specify second point or [Array] <use first point as displacement>: "
                                : "Specify second point or [Array/Exit/Undo] <Exit>: ");
}

void CopyCommand::place(CommandContext& ctx, core::Vec2 delta) {
    if (placed_ > 0) {
        (void)ctx.new_group(); // every placement its own undo step
    }
    ctx.submit(core::CopySelectionCommand{delta, ctx.group_id()});
    ++placed_;
    s_displacement_ = delta;
}

void CopyCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    double v = 0.0;
    switch (state_) {
    case State::Select:
        if (select_.active() && select_.input(ctx, text) == SelectObjectsPhase::Result::Continue) {
            return;
        }
        if (!ctx.has_selection()) {
            done_ = true;
            return;
        }
        begin_base(ctx);
        return;
    case State::Base:
        if (u == "O" || u == "MODE") {
            state_ = State::Mode;
            ctx.set_prompt(std::string("Enter a copy mode option [Single/Multiple] <") +
                           (s_single_ ? "Single" : "Multiple") + ">: ");
            return;
        }
        if (t.empty() || u == "D" || u == "DISPLACEMENT") {
            state_ = State::Displacement;
            ctx.set_prompt("Specify displacement " + displacement_default(ctx, s_displacement_) + ": ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            base_ = *p;
            ctx.set_last_point(*p);
            prompt_second(ctx);
        }
        return;
    case State::Mode:
        if (t.empty()) {
            // keeps the mode
        } else if (u == "S" || u == "SINGLE") {
            s_single_ = true;
        } else if (u == "M" || u == "MULTIPLE") {
            s_single_ = false;
        } else {
            ctx.echo("Enter Single or Multiple.");
            return;
        }
        state_ = State::Base;
        ctx.set_prompt("Specify base point or [Displacement/mOde] <Displacement>: ");
        return;
    case State::Displacement: {
        core::Vec2 d = s_displacement_;
        if (!t.empty()) {
            const auto p = read_point(ctx, text);
            if (!p) {
                return;
            }
            d = *p;
        }
        place(ctx, d);
        ctx.echo("Copy placed.");
        done_ = true;
        return;
    }
    case State::Second:
        if (t.empty() || u == "E" || u == "EXIT") {
            if (placed_ == 0 && t.empty()) {
                place(ctx, *base_); // the first point as a displacement from the origin
                ctx.echo("Copy placed.");
            }
            done_ = true;
            return;
        }
        if (u == "A" || u == "ARRAY") {
            state_ = State::ArrayCount;
            ctx.set_prompt("Enter number of items to array: ");
            return;
        }
        if ((u == "U" || u == "UNDO") && placed_ > 0) {
            ctx.submit(core::UndoLastGroupCommand{ctx.command_group()});
            --placed_;
            prompt_second(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            place(ctx, *p - *base_);
            ctx.echo("Copy placed.");
            if (s_single_) {
                done_ = true;
                return;
            }
            prompt_second(ctx);
        }
        return;
    case State::ArrayCount:
        if (!parse_number(t, v) || v < 2.0) {
            ctx.echo("Requires an integer value of 2 or more.");
            return;
        }
        array_count_ = static_cast<int>(v);
        state_ = State::ArrayEnd;
        ctx.set_prompt("Specify second point or [Fit]: ");
        return;
    case State::ArrayEnd:
    case State::ArrayFit: {
        if (state_ == State::ArrayEnd && (u == "F" || u == "FIT")) {
            state_ = State::ArrayFit;
            ctx.set_prompt("Specify second point or [Array]: ");
            return;
        }
        if (state_ == State::ArrayFit && (u == "A" || u == "ARRAY")) {
            state_ = State::ArrayEnd;
            ctx.set_prompt("Specify second point or [Fit]: ");
            return;
        }
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        // Array: `count` items counting the original, the vector between neighbours
        // being the pick (or, with Fit, the pick is where the last item lands).
        const core::Vec2 step = state_ == State::ArrayFit ? (*p - *base_) * (1.0 / (array_count_ - 1))
                                                          : (*p - *base_);
        for (int k = 1; k < array_count_; ++k) {
            place(ctx, step * static_cast<double>(k));
        }
        ctx.echo(std::to_string(array_count_ - 1) + " copies placed.");
        if (s_single_) {
            done_ = true;
            return;
        }
        prompt_second(ctx);
        return;
    }
    }
}

void CopyCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// MIRROR
// ---------------------------------------------------------------------------
void MirrtextCommand::start(CommandContext& ctx) {
    ctx.set_prompt(std::string("Enter new value for MIRRTEXT <") + (s_value_ ? "1" : "0") + ">: ");
}

void MirrtextCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!t.empty()) {
        if (t != "0" && t != "1") {
            ctx.echo("Requires 0 or 1.");
            return;
        }
        s_value_ = t == "1";
        ctx.submit(core::SetMirrtextCommand{s_value_});
    }
    done_ = true;
}

void DimAssocUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!t.empty()) {
        if (t != "0" && t != "1" && t != "2") {
            ctx.echo("Requires an integer between 0 and 2.");
            return;
        }
        s_value_ = t[0] - '0';
        core::DimAssocCommand c;
        c.value = static_cast<std::uint8_t>(s_value_);
        ctx.submit(std::move(c));
        ctx.echo("DIMASSOC set to " + std::to_string(s_value_) + ".");
    }
    done_ = true;
}

void BlockReplaceCommand::start(CommandContext& ctx) {
    std::vector<std::string> names;
    for (const std::string& n : ctx.block_names()) {
        if (!n.empty() && n.front() != '*') { // not the anonymous ones (dimensions, hatches)
            names.push_back(n);
        }
    }
    if (names.size() < 2) {
        ctx.echo("The drawing needs two blocks for one to replace the other.");
        done_ = true;
        return;
    }
    if (dialog_ && ctx.view() != nullptr) {
        std::string from;
        const int r = ctx.view()->choose_dialog("BLOCKREPLACE - Select the block to be replaced.", names, from);
        if (r >= 0) {
            std::vector<std::string> others;
            for (const std::string& n : names) {
                if (n != from) {
                    others.push_back(n);
                }
            }
            std::string to;
            if (r == 0 || ctx.view()->choose_dialog("BLOCKREPLACE - Select a block to replace all \"" + from +
                                                        "\" blocks.",
                                                    others, to) != 1) {
                done_ = true;
                return;
            }
            from_ = from;
            to_ = to;
            finish(ctx);
            return;
        }
    }
    ctx.set_prompt("Enter the name of the block to be replaced: ");
}

void BlockReplaceCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (t.empty()) {
        done_ = true;
        return;
    }
    if (step_ == 0) {
        from_ = t;
        step_ = 1;
        ctx.set_prompt("Enter the name of the replacement block: ");
        return;
    }
    to_ = t;
    finish(ctx);
}

void BlockReplaceCommand::finish(CommandContext& ctx) {
    ctx.submit(core::ReplaceBlockCommand{from_, to_, ctx.group_id()});
    done_ = true;
}

void HpAssocCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!t.empty()) {
        if (t != "0" && t != "1") {
            ctx.echo("Requires an integer between 0 and 1.");
            return;
        }
        s_value_ = t[0] - '0';
        core::DimAssocCommand c;
        c.op = core::DimAssocCommand::Op::HatchVariable;
        c.value = static_cast<std::uint8_t>(s_value_);
        ctx.submit(std::move(c));
    }
    done_ = true;
}

std::string SysVarCommand::shown(CommandContext& ctx, double v) const {
    if (spec_.angle) {
        return core::units::format_angle(core::to_radians(v), ctx.units());
    }
    return spec_.real ? core::units::format_length(v, ctx.units()) : std::to_string(static_cast<long>(std::lround(v)));
}

void SysVarCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter new value for " + spec_.name + " <" + shown(ctx, spec_.get(ctx)) + ">: ");
}

void SysVarCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (t.empty()) {
        done_ = true;
        return;
    }
    double v = 0.0;
    if (spec_.real) {
        if (!parse_number(t, v)) {
            ctx.echo("Requires a number.");
            return;
        }
        if (v < spec_.lo) {
            ctx.echo(spec_.lo > 0.0 ? "Requires a positive value." : "Requires a value of 0 or more.");
            return;
        }
    } else if (!parse_number(t, v) || v != std::floor(v) || v < spec_.lo || v > spec_.hi) {
        ctx.echo("Requires an integer between " + std::to_string(static_cast<long>(spec_.lo)) + " and " +
                 std::to_string(static_cast<long>(spec_.hi)) + ".");
        return;
    }
    spec_.set(ctx, v);
    done_ = true;
}

void MirrtextCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void MirrorCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (!ctx.has_selection()) {
        state_ = State::Select;
        select_.begin(ctx);
        return;
    }
    state_ = State::First;
    ctx.set_prompt("Specify first point of mirror line: ");
}

void MirrorCommand::selection_gesture(CommandContext& ctx) {
    if (state_ == State::Select && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        input(ctx, "");
    }
}

void MirrorCommand::input(CommandContext& ctx, const std::string& text) {
    if (state_ == State::Select) {
        if (select_.active() && select_.input(ctx, text) == SelectObjectsPhase::Result::Continue) {
            return;
        }
        if (!ctx.has_selection()) {
            done_ = true;
            return;
        }
        state_ = State::First;
        ctx.set_prompt("Specify first point of mirror line: ");
        return;
    }
    if (state_ == State::Ask) {
        const std::string u = upper(trimmed(text));
        const bool erase = (u == "Y" || u == "YES");
        ctx.submit(core::MirrorSelectionCommand{p1_, p2_, erase, ctx.group_id()});
        ctx.echo(erase ? "Mirrored (source erased)." : "Mirrored.");
        done_ = true;
        return;
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    if (state_ == State::First) {
        p1_ = *p;
        ctx.set_last_point(*p);
        ctx.set_preview({PreviewKind::Mirror, {*p}});
        state_ = State::Second;
        ctx.set_prompt("Specify second point of mirror line: ");
    } else {
        p2_ = *p;
        ctx.clear_preview();
        state_ = State::Ask;
        ctx.set_prompt("Erase source objects? [Yes/No] <No>: ");
    }
}

void MirrorCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// OFFSET (distance -> pick object -> pick side; repeats)
// ---------------------------------------------------------------------------
void OffsetCommand::prompt_distance(CommandContext& ctx) {
    state_ = State::Distance;
    ctx.set_prompt("Specify offset distance or [Through/Erase/Layer] <" +
                   (s_distance_ > 0.0 ? core::units::format_length(s_distance_, ctx.units()) : std::string("Through")) +
                   ">: ");
}

void OffsetCommand::show_preview(CommandContext& ctx, bool from_last) {
    core::OffsetPreviewCommand p;
    p.pick = object_pick_;
    p.radius = ctx.pick_radius();
    p.distance = s_distance_;
    p.through = s_distance_ <= 0.0;
    p.from_last = from_last;
    p.gap_type = static_cast<std::uint8_t>(s_gap_type_);
    p.active = true;
    ctx.submit(p);
    previewing_ = true;
}

void OffsetCommand::end_preview(CommandContext& ctx) {
    if (previewing_) {
        core::OffsetPreviewCommand p;
        p.active = false;
        ctx.submit(p);
        previewing_ = false;
    }
}

void OffsetCommand::prompt_object(CommandContext& ctx) {
    state_ = State::Object;
    ctx.clear_preview();
    end_preview(ctx);
    ctx.set_prompt("Select object to offset or [Exit/Undo] <Exit>: ");
}

void OffsetCommand::prompt_side(CommandContext& ctx) {
    state_ = State::Side;
    ctx.set_prompt(s_distance_ > 0.0 ? "Specify point on side to offset or [Exit/Multiple/Undo] <Exit>: "
                                     : "Specify through point or [Exit/Multiple/Undo] <Exit>: ");
    show_preview(ctx, false);
}

void OffsetCommand::start(CommandContext& ctx) {
    ctx.echo(std::string("Current settings: Erase source=") + (s_erase_ ? "Yes" : "No") +
             "  Layer=" + (s_layer_current_ ? "Current" : "Source") +
             "  OFFSETGAPTYPE=" + std::to_string(s_gap_type_));
    prompt_distance(ctx);
}

void OffsetGapTypeCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter new value for OFFSETGAPTYPE <" + std::to_string(OffsetCommand::s_gap_type_) +
                   ">: ");
}

void OffsetGapTypeCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!t.empty()) {
        if (t != "0" && t != "1" && t != "2") {
            ctx.echo("Requires an integer between 0 and 2.");
            return;
        }
        OffsetCommand::s_gap_type_ = t[0] - '0';
    }
    done_ = true;
}

void OffsetGapTypeCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void OffsetCommand::place(CommandContext& ctx, core::Vec2 side, bool from_last) {
    if (placed_ > 0) {
        (void)ctx.new_group(); // every offset its own undo step
    }
    core::OffsetPickCommand c{object_pick_, ctx.pick_radius(), s_distance_, side, ctx.group_id()};
    c.through = s_distance_ <= 0.0;
    c.erase_source = s_erase_;
    c.to_current_layer = s_layer_current_;
    c.from_last = from_last;
    c.gap_type = static_cast<std::uint8_t>(s_gap_type_);
    ctx.submit(c);
    ++placed_;
}

void OffsetCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    double v = 0.0;
    switch (state_) {
    case State::Distance:
        if (t.empty()) {
            prompt_object(ctx); // the remembered distance (or Through)
            return;
        }
        if (u == "T" || u == "THROUGH") {
            s_distance_ = 0.0;
            prompt_object(ctx);
            return;
        }
        if (u == "E" || u == "ERASE") {
            state_ = State::Erase;
            ctx.set_prompt(std::string("Erase source object after offsetting? [Yes/No] <") + (s_erase_ ? "Yes" : "No") + ">: ");
            return;
        }
        if (u == "L" || u == "LAYER") {
            state_ = State::Layer;
            ctx.set_prompt(std::string("Enter layer option for offset objects [Current/Source] <") +
                           (s_layer_current_ ? "Current" : "Source") + ">: ");
            return;
        }
        if (parse_number(t, v)) {
            if (!(v > 0.0)) {
                ctx.echo("Value must be positive and nonzero.");
                return;
            }
            s_distance_ = v;
            prompt_object(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            first_ = *p; // two points give the distance
            ctx.set_last_point(*p);
            state_ = State::Second;
            ctx.set_preview({PreviewKind::Segment, {*p}});
            ctx.set_prompt("Specify second point: ");
        }
        return;
    case State::Second:
        if (const auto p = read_point(ctx, text)) {
            const double d = core::distance(first_, *p);
            if (!(d > 0.0)) {
                ctx.echo("Value must be positive and nonzero.");
                return;
            }
            s_distance_ = d;
            prompt_object(ctx);
        }
        return;
    case State::Erase:
        if (t.empty()) {
            // keeps the setting
        } else if (u == "Y" || u == "YES") {
            s_erase_ = true;
        } else if (u == "N" || u == "NO") {
            s_erase_ = false;
        } else {
            ctx.echo("Enter Yes or No.");
            return;
        }
        prompt_distance(ctx);
        return;
    case State::Layer:
        if (t.empty()) {
            // keeps the setting
        } else if (u == "C" || u == "CURRENT") {
            s_layer_current_ = true;
        } else if (u == "S" || u == "SOURCE") {
            s_layer_current_ = false;
        } else {
            ctx.echo("Enter Current or Source.");
            return;
        }
        prompt_distance(ctx);
        return;
    case State::Object:
        if (t.empty() || u == "E" || u == "EXIT") {
            done_ = true;
            return;
        }
        if (u == "U" || u == "UNDO") {
            if (placed_ == 0) {
                ctx.echo("Nothing to undo.");
                return;
            }
            ctx.submit(core::UndoLastGroupCommand{ctx.command_group()});
            --placed_;
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            object_pick_ = *p;
            from_last_multiple_ = false;
            prompt_side(ctx);
        }
        return;
    case State::Side:
    case State::Multiple:
        if (t.empty() || u == "E" || u == "EXIT") {
            if (state_ == State::Multiple) {
                prompt_object(ctx); // Multiple ends back at the object prompt
                return;
            }
            end_preview(ctx);
            done_ = true;
            return;
        }
        if (u == "U" || u == "UNDO") {
            if (placed_ == 0) {
                ctx.echo("Nothing to undo.");
                return;
            }
            ctx.submit(core::UndoLastGroupCommand{ctx.command_group()});
            --placed_;
            return;
        }
        if ((u == "M" || u == "MULTIPLE") && state_ == State::Side) {
            state_ = State::Multiple;
            ctx.set_prompt(s_distance_ > 0.0 ? "Specify point on side to offset or [Exit/Undo] <Exit>: "
                                             : "Specify through point or [Exit/Undo] <Exit>: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            if (state_ == State::Multiple) {
                // Each further offset steps out from the one just made.
                place(ctx, *p, placed_ > 0 && from_last_multiple_);
                from_last_multiple_ = true;
                show_preview(ctx, true); // the next one steps out from this one
                ctx.set_prompt(s_distance_ > 0.0 ? "Specify point on side to offset or [Exit/Undo] <Exit>: "
                                                 : "Specify through point or [Exit/Undo] <Exit>: ");
                return;
            }
            place(ctx, *p, false);
            prompt_object(ctx);
        }
        return;
    }
}

void OffsetCommand::cancel(CommandContext& ctx) {
    end_preview(ctx);
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// JOIN (pick a source, then targets that share endpoints -> one polyline)
// ---------------------------------------------------------------------------
void JoinCommand::start(CommandContext& ctx) {
    // Noun-verb (the usual workflow): if objects are already selected, join all of them
    // that share endpoints -- each connected chain becomes one polyline -- in one step.
    if (ctx.has_selection()) {
        ctx.submit(core::JoinSelectionCommand{0.0, ctx.group_id()}); // ends that meet exactly
        done_ = true;
        return;
    }
    ctx.set_prompt("Select source object or multiple objects to join at once: ");
}

void JoinCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        ctx.submit(core::JoinSelectionCommand{0.0, ctx.group_id()}); // ends that meet exactly
        done_ = true;
    }
}

void JoinCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    if (state_ == State::Source) {
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        source_ = *p;
        const std::optional<core::EntityKind> k = ctx.input_is_pick() ? ctx.hovered_kind() : std::nullopt;
        closable_ = k == core::EntityKind::Arc || k == core::EntityKind::Ellipse;
        state_ = State::Targets;
        // The source first in the selection, then whatever is picked or windowed.
        ctx.submit(core::ClearSelectionCommand{});
        ctx.submit(core::SelectPickCommand{*p, ctx.pick_radius(), true, false});
        select_.begin(ctx, closable_ ? (k == core::EntityKind::Arc ? "Select arcs to join to source or [cLose]: "
                                                                   : "Select elliptical arcs to join to source or [cLose]: ")
                                     : "Select objects to join: ");
        return;
    }
    if (closable_ && (u == "L" || u == "CLOSE")) {
        core::JoinPickCommand c{{source_}, ctx.pick_radius(), ctx.group_id()};
        c.close = true;
        ctx.submit(std::move(c));
        done_ = true;
        return;
    }
    // Enter commits the join (the engine joins what is selected and reports).
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        ctx.submit(core::JoinSelectionCommand{0.0, ctx.group_id()}); // ends that meet exactly
        done_ = true;
    }
}

void JoinCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// HATCH / H (Part A: SOLID fill from the selected closed polyline boundaries)
// ---------------------------------------------------------------------------
void HatchCommand::main_prompt(CommandContext& ctx) {
    mode_ = Mode::PickPoint;
    ctx.set_prompt(typed_ ? "Specify internal point or [Properties/Select objects/draW boundary/remove Boundaries/Advanced/"
                            "DRaw order/Origin/ANnotative/hatch COlor/LAyer/Transparency]: "
                          : "Pick internal point or [Select objects/Undo/seTtings]: ");
}

void HatchCommand::start(CommandContext& ctx) {
    struct Refresh {
        const HatchCommand& self;
        CommandContext& ctx;
        ~Refresh() { self.hover_preview(ctx); }
    } refresh{*this, ctx};
    if (gradient_ && !core::hatch::is_gradient(pattern_)) {
        // GRADIENT: HATCH with the gradient fill, its shape, colours and angle as last set
        pattern_ = gradient_shape_ == "GR_LINEAR" ? "GRADIENT" : gradient_shape_;
        ctx.echo("Pattern: " + gradient_shape_);
    }
    // Noun-verb: with closed boundaries already selected, fill them immediately ("Select
    // objects" mode). Otherwise the default is AutoCAD's "Pick internal point". A
    // selection of hatches alone (the one just made, when HATCH is repeated) has no
    // boundary to fill: it is let go.
    if (ctx.has_selection() && ctx.selection_kinds() == (1u << static_cast<unsigned>(core::EntityKind::Hatch))) {
        ctx.submit(core::ClearSelectionCommand{});
    } else if (ctx.has_selection()) {
        ctx.submit(core::HatchFromSelectionCommand{pattern_, scale_, angle_, ctx.group_id(), color2_, extras()});
        done_ = true;
        return;
    }
    main_prompt(ctx);
}

void HatchCommand::fill_selection(CommandContext& ctx) {
    if (ctx.has_selection()) {
        ctx.submit(core::HatchFromSelectionCommand{pattern_, scale_, angle_, ctx.new_group(), color2_, extras()});
        ++picks_;
    }
    main_prompt(ctx);
}

void HatchCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        if (mode_ == Mode::AdvBoundarySelect) {
            boundary_set_ = ctx.has_selection() ? 2 : 0;
            advanced_prompt(ctx);
            return;
        }
        fill_selection(ctx);
    }
}

core::HatchExtras HatchCommand::extras() const {
    core::HatchExtras x;
    x.origin = origin_;
    x.origin_corner = origin_corner_;
    x.layer = layer_;
    x.color = color_;
    x.island_style = island_detect_ ? island_style_ : std::uint8_t{2}; // no detection: no islands
    x.retain = retain_;
    x.gap_tolerance = gap_tol_;
    x.boundary_set = boundary_set_;
    x.separate = hpseparate();
    return x;
}

void HatchCommand::draw_next_prompt(CommandContext& ctx) {
    mode_ = Mode::DrawNext;
    ctx.set_prompt(draw_pts_.size() >= 2 ? "Specify next point or [Arc/Close/Length/Undo]: "
                                         : "Specify next point or [Arc/Length/Undo]: ");
}

// -HATCH draW boundary, as AutoCAD asks it: each boundary point by point (Close, or Enter
// once it has three points, ends it), then `Specify start point for new boundary or
// <Accept>:` -- another boundary (an island inside the first), or Enter: the hatch.
void HatchCommand::draw_input(CommandContext& ctx, const std::string& text, const std::string& t,
                              const std::string& up) {
    const auto end_boundary = [&] {
        if (draw_pts_.size() < 3) {
            ctx.echo("A boundary needs three points or more.");
            return false;
        }
        drawn_.push_back(draw_pts_);
        draw_pts_.clear();
        mode_ = Mode::DrawNewBoundary;
        ctx.set_prompt("Specify start point for new boundary or <Accept>: ");
        return true;
    };
    switch (mode_) {
    case Mode::DrawRetain:
        if (up == "Y" || up == "YES" || up == "N" || up == "NO") {
            draw_retain_ = up[0] == 'Y';
        } else if (!up.empty()) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        mode_ = Mode::DrawStart;
        ctx.set_prompt("Specify start point: ");
        return;
    case Mode::DrawStart:
    case Mode::DrawNewBoundary:
        if (t.empty()) {
            if (mode_ == Mode::DrawNewBoundary && !drawn_.empty()) {
                core::HatchExtras x = extras();
                core::HatchDrawnCommand c{drawn_, pattern_, scale_, angle_, ctx.new_group(), color2_, x, draw_retain_};
                ctx.submit(std::move(c));
                ++picks_;
                drawn_.clear();
            }
            main_prompt(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            draw_pts_ = {*p};
            ctx.set_last_point(*p);
            draw_next_prompt(ctx);
        }
        return;
    case Mode::DrawLength: {
        double len = 0.0;
        if (!parse_number(t, len) || len <= 0.0) {
            ctx.echo("Requires a positive distance.");
            return;
        }
        const std::size_t n = draw_pts_.size();
        const core::Vec2 dir = n >= 2 ? core::normalized(draw_pts_[n - 1] - draw_pts_[n - 2]) : core::Vec2{1.0, 0.0};
        draw_pts_.push_back(draw_pts_.back() + dir * len);
        ctx.set_last_point(draw_pts_.back());
        draw_next_prompt(ctx);
        return;
    }
    case Mode::DrawNext:
        if (t.empty()) {
            end_boundary();
            return;
        }
        if (up == "C" || up == "CLOSE") {
            if (draw_pts_.size() >= 2) {
                end_boundary();
            } else {
                ctx.echo("Invalid option keyword.");
            }
            return;
        }
        if (up == "U" || up == "UNDO") {
            if (draw_pts_.size() > 1) {
                draw_pts_.pop_back();
                ctx.set_last_point(draw_pts_.back());
            } else {
                ctx.echo("All segments already undone.");
            }
            draw_next_prompt(ctx);
            return;
        }
        if (up == "L" || up == "LENGTH") {
            mode_ = Mode::DrawLength;
            ctx.set_prompt("Specify length of line: ");
            return;
        }
        if (up == "A" || up == "ARC") {
            ctx.echo("Arc segments are not available in a drawn boundary yet; its sides are straight.");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            draw_pts_.push_back(*p);
            ctx.set_last_point(*p);
            draw_next_prompt(ctx);
        }
        return;
    default:
        return;
    }
}

void HatchCommand::advanced_prompt(CommandContext& ctx) {
    mode_ = Mode::Advanced;
    ctx.set_prompt("Enter an option [Boundary set/Retain boundary/Island detection/Style/Associativity/Gap tolerance/"
                   "separate Hatches]: ");
}

// -HATCH Advanced: each option asks its question and comes back to the list; Enter at the list
// goes back to the main prompt.
void HatchCommand::advanced_input(CommandContext& ctx, const std::string& t, const std::string& up) {
    const auto yes_no = [&](bool& v) {
        if (up.empty()) {
            return true;
        }
        if (up == "Y" || up == "YES" || up == "N" || up == "NO") {
            v = up[0] == 'Y';
            return true;
        }
        ctx.echo("Invalid option keyword.");
        return false;
    };
    switch (mode_) {
    case Mode::Advanced: {
        if (up.empty()) {
            main_prompt(ctx);
            return;
        }
        const auto yn = [](bool v) { return std::string(v ? "Y" : "N"); };
        if (up == "B" || up == "BOUNDARY" || up == "BOUNDARY SET") {
            mode_ = Mode::AdvBoundarySet;
            ctx.set_prompt(std::string("Specify candidate set for boundary [New/Everything] <") +
                           (boundary_set_ != 0 ? "New" : "Everything") + ">: ");
        } else if (up == "R" || up == "RETAIN" || up == "RETAIN BOUNDARY") {
            mode_ = Mode::AdvRetain;
            ctx.set_prompt("Retain derived boundaries? [Yes/No] <" + yn(retain_) + ">: ");
        } else if (up == "I" || up == "ISLAND" || up == "ISLAND DETECTION") {
            mode_ = Mode::AdvIsland;
            ctx.set_prompt("Do you want island detection? [Yes/No] <" + yn(island_detect_) + ">: ");
        } else if (up == "S" || up == "STYLE") {
            mode_ = Mode::AdvStyle;
            static constexpr const char* kStyles[] = {"Normal", "Outer", "Ignore"};
            ctx.set_prompt(std::string("Enter hatching style [Ignore/Outer/Normal] <") + kStyles[island_style_ % 3] + ">: ");
        } else if (up == "A" || up == "ASSOCIATIVITY") {
            mode_ = Mode::AdvAssoc;
            ctx.set_prompt("Do you want associativity? [Yes/No] <" + yn(HpAssocCommand::s_value_ != 0) + ">: ");
        } else if (up == "G" || up == "GAP" || up == "GAP TOLERANCE") {
            mode_ = Mode::AdvGap;
            std::string g = std::to_string(gap_tol_); // as the value is: 0, 0.5, 2.25
            g.erase(g.find_last_not_of('0') + 1);
            if (!g.empty() && g.back() == '.') {
                g.pop_back();
            }
            ctx.set_prompt("Specify a boundary gap tolerance value <" + g + ">: ");
        } else if (up == "H" || up == "SEPARATE" || up == "SEPARATE HATCHES") {
            mode_ = Mode::AdvSeparate;
            ctx.set_prompt("Create separate hatches? [Yes/No] <" + yn(hpseparate()) + ">: ");
        } else {
            ctx.echo("Invalid option keyword.");
        }
        return;
    }
    case Mode::AdvBoundarySet:
        if (up == "N" || up == "NEW") {
            mode_ = Mode::AdvBoundarySelect;
            select_.begin(ctx);
            return;
        }
        if (!up.empty() && up != "E" && up != "EVERYTHING") {
            ctx.echo("Invalid option keyword.");
            return;
        }
        if (up == "E" || up == "EVERYTHING") {
            boundary_set_ = 0;
        }
        break;
    case Mode::AdvBoundarySelect:
        if (select_.input(ctx, t) == SelectObjectsPhase::Result::Done) {
            boundary_set_ = ctx.has_selection() ? 2 : 0; // the next pick takes them as the set
            advanced_prompt(ctx);
        }
        return;
    case Mode::AdvRetain:
        if (!yes_no(retain_)) {
            return;
        }
        break;
    case Mode::AdvIsland:
        if (!yes_no(island_detect_)) {
            return;
        }
        if (!island_detect_) {
            mode_ = Mode::AdvRayCast;
            ctx.set_prompt("Enter type of ray casting [Nearest/+X/-X/+Y/-Y/Angle] <" + ray_cast_ + ">: ");
            return;
        }
        break;
    case Mode::AdvRayCast: {
        static constexpr std::pair<const char*, const char*> kRays[] = {
            {"N", "Nearest"}, {"NEAREST", "Nearest"}, {"+X", "+X"}, {"-X", "-X"}, {"+Y", "+Y"}, {"-Y", "-Y"}};
        if (up == "A" || up == "ANGLE") {
            mode_ = Mode::AdvRayAngle;
            ctx.set_prompt("Specify ray casting angle: ");
            return;
        }
        std::string ray = up.empty() ? ray_cast_ : std::string();
        for (const auto& [k, v] : kRays) {
            ray = up == k ? v : ray;
        }
        if (ray.empty()) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        ray_cast_ = ray;
        break;
    }
    case Mode::AdvRayAngle: {
        double v = 0.0;
        if (!parse_number(t, v)) {
            ctx.echo("Requires a valid angle.");
            return;
        }
        ray_cast_ = "Angle";
        break;
    }
    case Mode::AdvStyle:
        if (up == "N" || up == "NORMAL") {
            island_style_ = 0;
        } else if (up == "O" || up == "OUTER") {
            island_style_ = 1;
        } else if (up == "I" || up == "IGNORE") {
            island_style_ = 2;
        } else if (!up.empty()) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        break;
    case Mode::AdvAssoc: {
        bool on = HpAssocCommand::s_value_ != 0;
        if (!yes_no(on)) {
            return;
        }
        HpAssocCommand::s_value_ = on ? 1 : 0;
        core::DimAssocCommand c;
        c.op = core::DimAssocCommand::Op::HatchVariable;
        c.value = on ? std::uint8_t{1} : std::uint8_t{0};
        ctx.submit(std::move(c));
        break;
    }
    case Mode::AdvGap: {
        double v = gap_tol_;
        if (!t.empty() && (!parse_number(t, v) || v < 0.0 || v > 5000.0)) {
            ctx.echo("Requires a value from 0 to 5000.");
            return;
        }
        gap_tol_ = v;
        break;
    }
    case Mode::AdvSeparate:
        if (!yes_no(hpseparate())) {
            return;
        }
        break;
    default:
        return;
    }
    advanced_prompt(ctx);
}

void HatchCommand::hover_preview(CommandContext& ctx) const {
    if (!done_ && mode_ == Mode::PickPoint) {
        PreviewSpec pv;
        pv.hatch_hover = true;
        ctx.set_preview(std::move(pv));
    } else {
        ctx.clear_preview();
    }
}

void HatchCommand::input(CommandContext& ctx, const std::string& text) {
    // The pick preview follows the prompt this input leaves the command at.
    struct Refresh {
        const HatchCommand& self;
        CommandContext& ctx;
        ~Refresh() { self.hover_preview(ctx); }
    } refresh{*this, ctx};
    const std::string t = trimmed(text);
    const std::string up = upper(t);
    switch (mode_) {
    case Mode::Advanced:
    case Mode::AdvBoundarySet:
    case Mode::AdvBoundarySelect:
    case Mode::AdvRetain:
    case Mode::AdvIsland:
    case Mode::AdvRayCast:
    case Mode::AdvRayAngle:
    case Mode::AdvStyle:
    case Mode::AdvAssoc:
    case Mode::AdvGap:
    case Mode::AdvSeparate:
        advanced_input(ctx, mode_ == Mode::AdvBoundarySelect ? text : t, up);
        return;
    case Mode::DrawRetain:
    case Mode::DrawStart:
    case Mode::DrawNext:
    case Mode::DrawLength:
    case Mode::DrawNewBoundary:
        draw_input(ctx, text, t, up);
        return;
    case Mode::RemoveBoundaries:
        // remove Boundaries: the islands of the hatch picked last, object by object.
        if (t.empty() || up == "A" || up == "ADD" || up == "ADD BOUNDARIES") {
            main_prompt(ctx);
            return;
        }
        if (up == "U" || up == "UNDO") {
            if (!removals_.empty()) {
                ctx.submit(core::UndoLastGroupCommand{removals_.back()});
                removals_.pop_back();
            }
        } else if (const auto p = read_point(ctx, text)) {
            removals_.push_back(ctx.new_group());
            ctx.submit(core::HatchRemoveBoundaryCommand{*p, ctx.pick_radius(), removals_.back()});
        } else {
            return;
        }
        ctx.set_prompt(removals_.empty() ? "Select objects or [Add boundaries]: "
                                         : "Select objects or [Add boundaries/Undo]: ");
        return;
    case Mode::Origin:
        if (up == "S" || up == "SET" || up == "SET NEW ORIGIN") {
            mode_ = Mode::OriginPoint;
            ctx.set_prompt("Specify origin point: ");
            return;
        }
        if (up == "D" || up == "DEFAULT" || up == "DEFAULT TO BOUNDARY EXTENTS") {
            mode_ = Mode::OriginCorner;
            ctx.set_prompt("[Bottomleft/bottomRight/topLeft/topRight/Center] <Bottomleft>: ");
            return;
        }
        if (!up.empty() && up != "U" && up != "USE" && up != "USE CURRENT ORIGIN") {
            ctx.echo("Invalid option keyword.");
            return;
        }
        origin_.reset(); // the current origin (0,0)
        origin_corner_ = 0;
        main_prompt(ctx);
        return;
    case Mode::OriginPoint:
        if (const auto p = read_point(ctx, text)) {
            origin_ = *p;
            origin_corner_ = 0;
            main_prompt(ctx);
        }
        return;
    case Mode::OriginCorner: {
        static constexpr std::pair<const char*, std::uint8_t> kCorners[] = {
            {"B", 1}, {"BOTTOMLEFT", 1}, {"R", 2}, {"BOTTOMRIGHT", 2}, {"L", 3}, {"TOPLEFT", 3},
            {"T", 4}, {"TOPRIGHT", 4}, {"C", 5}, {"CENTER", 5}};
        std::uint8_t corner = up.empty() ? 1 : 0;
        for (const auto& [k, v] : kCorners) {
            corner = up == k ? v : corner;
        }
        if (corner == 0) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        origin_.reset();
        origin_corner_ = corner;
        main_prompt(ctx);
        return;
    }
    case Mode::HatchColor:
        if (t.empty() || t == "." || up == "BYLAYER") {
            color_.reset();
        } else {
            double v = 0.0;
            if (!parse_number(t, v) || v < 1.0 || v > 255.0 || v != std::floor(v)) {
                ctx.echo("Enter a colour number from 1 to 255, BYLAYER or . for the current one.");
                return;
            }
            color_ = core::io::dxf_aci_to_rgb(static_cast<long>(v));
        }
        main_prompt(ctx);
        return;
    case Mode::HatchLayer:
        layer_ = (t.empty() || t == ".") ? std::string() : t;
        main_prompt(ctx);
        return;
    case Mode::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            fill_selection(ctx);
        }
        return;
    case Mode::Pattern: {
        if (t == "?") {
            ctx.echo(hatch_pattern_list(ctx));
            return;
        }
        if (up == "U" || up == "USER DEFINED" || up == "USER") {
            mode_ = Mode::UserAngle;
            ctx.set_prompt("Specify angle for crosshatch lines <" + std::to_string(std::lround(core::to_degrees(angle_))) +
                           ">: ");
            return;
        }
        if (up == "G" || up == "GRADIENT") {
            mode_ = Mode::GradientName;
            ctx.set_prompt("Enter gradient pattern name or [?] <" + gradient_shape_ + ">: ");
            return;
        }
        if (up == "S" || up == "SOLID") {
            pattern_ = "SOLID";
            main_prompt(ctx);
            return;
        }
        if (const std::optional<core::hatch::GradientShape> g = core::hatch::gradient_shape(up); g && !t.empty()) {
            gradient_shape_ = std::string(core::hatch::gradient_pattern_name(*g)); // a gradient by its name
            mode_ = Mode::GradientColor;
            ctx.set_prompt("Specify second colour as r,g,b <" + std::to_string(color2_.r) + "," +
                           std::to_string(color2_.g) + "," + std::to_string(color2_.b) + ">: ");
            return;
        }
        if (!t.empty()) {
            if (!find_hatch_pattern(ctx, up)) {
                ctx.echo("Unknown pattern \"" + t + "\"; ? lists them.");
                return;
            }
            pattern_ = up;
        }
        if (pattern_ == "SOLID" || core::hatch::is_gradient(pattern_)) {
            main_prompt(ctx);
            return;
        }
        mode_ = Mode::Scale;
        ctx.set_prompt("Specify a scale for the pattern <" + fmt4(scale_) + ">: ");
        return;
    }
    case Mode::Scale:
    case Mode::Angle: {
        if (!t.empty()) {
            double v = 0.0;
            if (!parse_number(t, v) || (mode_ == Mode::Scale && v <= 1e-9)) {
                ctx.echo(mode_ == Mode::Scale ? "Requires a positive scale." : "Requires an angle in degrees.");
                return;
            }
            if (mode_ == Mode::Scale) {
                scale_ = v;
            } else {
                angle_ = core::to_radians(v);
            }
        }
        if (mode_ == Mode::Scale) {
            mode_ = Mode::Angle;
            ctx.set_prompt("Specify an angle for the pattern <" + std::to_string(std::lround(core::to_degrees(angle_))) +
                           ">: ");
            return;
        }
        main_prompt(ctx);
        return;
    }
    case Mode::UserAngle:
    case Mode::UserSpacing: {
        // User defined: parallel lines at an angle, a spacing apart (the pattern's scale),
        // crossed at right angles when doubled.
        if (!t.empty()) {
            double v = 0.0;
            if (!parse_number(t, v) || (mode_ == Mode::UserSpacing && v <= 1e-9)) {
                ctx.echo(mode_ == Mode::UserSpacing ? "Requires a positive spacing." : "Requires an angle in degrees.");
                return;
            }
            if (mode_ == Mode::UserAngle) {
                angle_ = core::to_radians(v);
            } else {
                scale_ = v;
            }
        }
        if (mode_ == Mode::UserAngle) {
            mode_ = Mode::UserSpacing;
            ctx.set_prompt("Specify spacing between the lines <" + fmt4(scale_) + ">: ");
            return;
        }
        mode_ = Mode::UserDouble;
        ctx.set_prompt(std::string("Double hatch area? [Yes/No] <") + (pattern_ == "_USERDOUBLE" ? "Y" : "N") + ">: ");
        return;
    }
    case Mode::UserDouble:
        if (up == "Y" || up == "YES") {
            pattern_ = "_USERDOUBLE";
        } else if (up == "N" || up == "NO" || (t.empty() && pattern_ != "_USERDOUBLE")) {
            pattern_ = "_USER";
        } else if (!t.empty()) {
            ctx.echo("Enter Yes or No.");
            return;
        }
        main_prompt(ctx);
        return;
    case Mode::GradientColor:
        // The second colour as r,g,b; Enter keeps the current one. The first colour is
        // the entity colour (ByLayer resolves through the layer), as AutoCAD's
        // one-colour gradient works.
        if (!t.empty()) {
            int r = 0;
            int g = 0;
            int b = 0;
            if (std::sscanf(t.c_str(), "%d,%d,%d", &r, &g, &b) != 3 || r < 0 || g < 0 || b < 0 || r > 255 || g > 255 ||
                b > 255) {
                ctx.echo("Enter the colour as r,g,b (0-255 each).");
                return;
            }
            color2_ = core::Rgb{static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g), static_cast<std::uint8_t>(b)};
        }
        mode_ = Mode::GradientAngle;
        ctx.set_prompt("Specify gradient angle <" + std::to_string(std::lround(core::to_degrees(angle_))) + ">: ");
        return;
    case Mode::GradientAngle:
        if (!t.empty()) {
            double v = 0.0;
            if (!parse_number(t, v)) {
                ctx.echo("Enter an angle in degrees.");
                return;
            }
            angle_ = core::to_radians(v);
        }
        pattern_ = gradient_shape_ == "GR_LINEAR" ? "GRADIENT" : gradient_shape_;
        ctx.echo("Pattern: " + gradient_shape_);
        main_prompt(ctx);
        return;
    case Mode::GradientName:
        // AutoCAD's nine gradients, by their gallery names (the GR_ may be left out). A colour
        // typed here (r,g,b) is the second colour, the shape kept as it was.
        if (t.find(',') != std::string::npos) {
            mode_ = Mode::GradientColor;
            input(ctx, text);
            return;
        }
        if (t == "?") {
            std::string list;
            for (const core::hatch::GradientShape g : core::hatch::kGradientShapes) {
                list += (list.empty() ? "" : ", ") + std::string(core::hatch::gradient_pattern_name(g));
            }
            ctx.echo(list);
            return;
        }
        if (!t.empty()) {
            const std::optional<core::hatch::GradientShape> g =
                core::hatch::gradient_shape(up.starts_with("GR_") || up == "GRADIENT" ? up : "GR_" + up);
            if (!g) {
                ctx.echo("Unknown gradient \"" + t + "\"; ? lists them.");
                return;
            }
            gradient_shape_ = std::string(core::hatch::gradient_pattern_name(*g));
        }
        mode_ = Mode::GradientColor;
        ctx.set_prompt("Specify second colour as r,g,b <" + std::to_string(color2_.r) + "," + std::to_string(color2_.g) +
                       "," + std::to_string(color2_.b) + ">: ");
        return;
    case Mode::PickPoint:
        break;
    }

    if (t.empty()) {
        done_ = true; // Enter finishes the command
        return;
    }
    const auto settings = [&] {
        mode_ = Mode::Pattern;
        ctx.set_prompt("Enter a pattern name or [?/Solid/User defined/Gradient] <" + pattern_ + ">: ");
    };
    if (up == "T" || up == "SETTINGS" || up == "P" || up == "PROPERTIES" || up == "PATTERN") {
        settings();
        return;
    }
    if (up == "S" || up == "SELECT" || up == "SELECT OBJECTS") {
        mode_ = Mode::Select;
        select_.begin(ctx);
        return;
    }
    if (up == "U" || up == "UNDO") {
        if (picks_ == 0) {
            ctx.echo("Nothing to undo.");
        } else {
            ctx.submit(core::UndoLastGroupCommand{ctx.command_group()});
            --picks_;
        }
        main_prompt(ctx);
        return;
    }
    if (up == "G" || up == "GRADIENT") {
        mode_ = Mode::GradientName;
        ctx.set_prompt("Enter gradient pattern name or [?] <" + gradient_shape_ + ">: ");
        return;
    }
    if (typed_ && (up == "O" || up == "ORIGIN")) {
        mode_ = Mode::Origin;
        ctx.set_prompt("[Use current origin/Set new origin/Default to boundary extents] <Use current origin>: ");
        return;
    }
    if (typed_ && (up == "CO" || up == "HATCH COLOR" || up == "COLOR")) {
        mode_ = Mode::HatchColor;
        ctx.set_prompt("Enter new color for new hatch objects or [. (use current)] <use current>: ");
        return;
    }
    if (typed_ && (up == "LA" || up == "LAYER")) {
        mode_ = Mode::HatchLayer;
        ctx.set_prompt("Enter layer name or [. (use current)] <use current>: ");
        return;
    }
    if (typed_ && (up == "A" || up == "ADVANCED")) {
        advanced_prompt(ctx);
        return;
    }
    if (typed_ && (up == "W" || up == "DRAW BOUNDARY")) {
        mode_ = Mode::DrawRetain;
        drawn_.clear();
        draw_pts_.clear();
        ctx.set_prompt(std::string("Retain polyline boundary? [Yes/No] <") + (draw_retain_ ? "Y" : "N") + ">: ");
        return;
    }
    if (typed_ && (up == "B" || up == "REMOVE BOUNDARIES")) {
        mode_ = Mode::RemoveBoundaries;
        removals_.clear();
        ctx.set_prompt("Select objects or [Add boundaries]: ");
        return;
    }
    if (typed_ && (up == "DR" || up == "AN" || up == "TR" || up == "DRAW")) {
        ctx.echo("That option is not available yet.");
        return;
    }
    if (const auto p = read_point(ctx, text)) {
        // Click inside a closed region -> trace its boundary (+ islands) and hatch it. Each
        // pick is its own undo group; the command stays active for more picks. Unless
        // separate hatches are asked for, the areas picked are one hatch (HPSEPARATE 0).
        core::HatchExtras x = extras();
        x.merge = !hpseparate() && picked_area_;
        ctx.submit(core::HatchPickPointCommand{*p, pattern_, scale_, angle_, ctx.new_group(), color2_, x});
        picked_area_ = true;
        boundary_set_ = boundary_set_ == 2 ? 1 : boundary_set_;
        ++picks_;
        main_prompt(ctx);
    }
}

void HatchCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// MATCHPROP / MA (source -> N targets; paintbrush cursor; per-target undo)
// ---------------------------------------------------------------------------
namespace {
std::string match_settings_line(const core::MatchPropFilter& f) {
    // AutoCAD's "Current active settings:" line, in its order.
    std::string out = "Current active settings:";
    const auto add = [&](bool on, const char* name) {
        if (on) {
            out += std::string(" ") + name;
        }
    };
    add(f.color, "Color");
    add(f.layer, "Layer");
    add(f.linetype, "Ltype");
    add(f.celtscale, "Ltscale");
    add(f.lineweight, "Lineweight");
    add(f.transparency, "Transparency");
    add(f.thickness, "Thickness");
    add(f.plotstyle, "PlotStyle");
    add(f.dimension, "Dim");
    add(f.text, "Text");
    add(f.hatch, "Hatch");
    add(f.polyline, "Polyline");
    add(f.viewport, "Viewport");
    add(f.table, "Table");
    add(f.material, "Material");
    add(f.shadow, "Shadow display");
    add(f.multileader, "Multileader");
    add(f.center_object, "Center object");
    return out;
}
} // namespace

void MatchPropCommand::begin_targets(CommandContext& ctx) {
    state_ = State::Targets;
    if (ctx.view() != nullptr) {
        ctx.view()->set_match_cursor(true); // paintbrush while matching
        ctx.echo(match_settings_line(ctx.view()->match_filter()));
    }
    ctx.set_prompt("Select destination object(s) or [Settings]: ");
}

void MatchPropCommand::start(CommandContext& ctx) {
    // Noun-verb: if objects are already selected, the first becomes the source and we go
    // straight to picking destinations (same convenience as JOIN).
    if (ctx.has_selection()) {
        ctx.submit(core::MatchPropSourceFromSelectionCommand{});
        begin_targets(ctx);
        return;
    }
    ctx.set_prompt("Select source object: ");
}

void MatchPropCommand::selection_gesture(CommandContext& ctx) {
    // The viewport's pick / window / crossing chose the destinations: apply to them.
    const core::MatchPropFilter filter = ctx.view() != nullptr ? ctx.view()->match_filter() : core::MatchPropFilter{};
    ctx.submit(core::MatchPropApplySelectionCommand{filter, ctx.new_group()});
}

void MatchPropCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (state_ == State::Source) {
        const auto p = read_point(ctx, text);
        if (!p) {
            return; // read_point already echoed the error / awaits a real pick
        }
        // Capture the source on the geometry thread (the UI never reads the store).
        ctx.submit(core::MatchPropPickSourceCommand{*p, ctx.pick_radius()});
        begin_targets(ctx);
        return;
    }
    // Targets: Enter finishes; "S"/"Settings" opens the category dialog; a typed point
    // is one destination.
    if (t.empty()) {
        if (ctx.view() != nullptr) {
            ctx.view()->set_match_cursor(false);
        }
        done_ = true;
        return;
    }
    if (upper(t) == "S" || upper(t) == "SETTINGS") {
        if (ctx.view() != nullptr) {
            ctx.view()->match_settings_dialog(); // modal; persists the filter
            ctx.echo(match_settings_line(ctx.view()->match_filter()));
        }
        ctx.set_prompt("Select destination object(s) or [Settings]: ");
        return;
    }
    if (const auto p = read_point(ctx, text)) {
        ctx.submit(core::SelectPickCommand{*p, ctx.pick_radius(), true, true});
        selection_gesture(ctx);
    }
}

void MatchPropCommand::cancel(CommandContext& ctx) {
    if (ctx.view() != nullptr) {
        ctx.view()->set_match_cursor(false);
    }
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// TRIM / EXTEND
// ---------------------------------------------------------------------------
void TrimCommand::start(CommandContext& ctx) {
    picks_ = 0;
    fence_.clear();
    fence_open_ = false;
    corner_.reset();
    static constexpr const char* kProj[] = {"None", "UCS", "View"};
    ctx.echo(std::string("Current settings: Projection=") + kProj[std::clamp(s_projmode_, 0, 2)] +
             ", Edge=" + ((s_edgemode_ == 1) ? "Extend" : "None") + ", Mode=" + ((s_mode_ == 1) ? "Quick" : "Standard"));
    if (s_mode_ == 1) {
        ctx.submit(core::SetTrimEdgesCommand{core::SetTrimEdgesCommand::Op::All, false});
        state_ = State::Objects;
        prompt(ctx);
    } else if (ctx.has_selection()) {
        // Standard mode: objects selected before the command are the cutting edges.
        ctx.submit(core::SetTrimEdgesCommand{core::SetTrimEdgesCommand::Op::FromSelection, (s_edgemode_ == 1)});
        state_ = State::Objects;
        prompt(ctx);
    } else {
        begin_edges(ctx);
    }
}

void TrimCommand::begin_edges(CommandContext& ctx) {
    ctx.set_preview({});
    ctx.submit(core::SetTrimEdgesCommand{core::SetTrimEdgesCommand::Op::All, false});
    ctx.submit(core::ClearSelectionCommand{});
    state_ = State::Edges;
    ctx.echo(extend_ ? "Select boundary edges ..." : "Select cutting edges ...");
    select_.begin(ctx, "Select objects or <select all>: ");
}

void TrimCommand::end_edges(CommandContext& ctx) {
    // Nothing selected is every object (the engine decides on what it holds).
    ctx.submit(core::SetTrimEdgesCommand{core::SetTrimEdgesCommand::Op::FromSelection,
                                         s_mode_ == 0 && s_edgemode_ == 1});
    state_ = State::Objects;
    prompt(ctx);
}

void TrimCommand::end_erase(CommandContext& ctx) {
    if (ctx.has_selection()) {
        step(ctx);
        ctx.submit(core::EraseSelectionCommand{ctx.group_id()});
        ++picks_;
    }
    state_ = State::Objects;
    prompt(ctx);
}

void TrimCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        if (state_ == State::Edges) {
            end_edges(ctx);
        } else if (state_ == State::Erase) {
            end_erase(ctx);
        }
    }
}

void TrimCommand::prompt(CommandContext& ctx) {
    switch (state_) {
    case State::Fence:
        if (fence_open_) {
            ctx.set_prompt(fence_.empty() ? "Specify first fence point: " : "Specify next fence point or [Undo]: ");
        } else {
            ctx.set_prompt("Specify second fence point: ");
        }
        return;
    case State::Corner:
        ctx.set_prompt(corner_ ? "Specify opposite corner: " : "Specify first corner: ");
        return;
    case State::Mode:
        ctx.set_prompt(std::string(extend_ ? "Enter an extend mode option" : "Enter a trim mode option") +
                       " [Quick/Standard] <" + ((s_mode_ == 1) ? "Quick" : "Standard") + ">: ");
        return;
    case State::Project:
        ctx.set_prompt(std::string("Enter a projection option [None/Ucs/View] <") +
                       (s_projmode_ == 0 ? "None" : s_projmode_ == 2 ? "View" : "Ucs") + ">: ");
        return;
    case State::Edge:
        ctx.set_prompt(std::string("Enter an implied edge extension mode [Extend/No extend] <") +
                       ((s_edgemode_ == 1) ? "Extend" : "No extend") + ">: ");
        return;
    case State::Edges:
    case State::Erase:
        return; // the selection step prompts
    case State::Objects:
        break;
    }
    // The part a pick would trim away (or add) shows under the cursor.
    PreviewSpec band;
    band.trim_hover = true;
    band.trim_extend = extend_;
    band.trim_quick = s_mode_ == 1;
    ctx.set_preview(std::move(band));
    std::string opts = extend_ ? ((s_mode_ == 1) ? "Boundary edges/Crossing/mOde/Project"
                                           : "Boundary edges/Fence/Crossing/mOde/Project/Edge")
                               : ((s_mode_ == 1) ? "cuTting edges/Crossing/mOde/Project/eRase"
                                           : "cuTting edges/Fence/Crossing/mOde/Project/Edge/eRase");
    if (picks_ > 0) {
        opts += "/Undo";
    }
    ctx.set_prompt(std::string(extend_ ? "Select object to extend or shift-select to trim or ["
                                       : "Select object to trim or shift-select to extend or [") +
                   opts + "]: ");
}

void TrimCommand::step(CommandContext& ctx) {
    if (picks_ > 0) {
        (void)ctx.new_group(); // every pick, path or erase its own undo step
    }
}

void TrimCommand::path(CommandContext& ctx, std::vector<core::Vec2> points, bool extend, bool window) {
    if (points.size() < 2) {
        return;
    }
    step(ctx);
    core::TrimPathCommand c{std::move(points), extend, ctx.pick_radius(), ctx.group_id()};
    c.window = window;
    c.quick = (s_mode_ == 1);
    ctx.submit(std::move(c));
    ++picks_;
}

void TrimCommand::freehand(CommandContext& ctx, const std::vector<core::Vec2>& points) {
    fence_.clear();
    fence_open_ = false;
    ctx.set_preview({});
    path(ctx, points, extend_ != ctx.shift_held());
    state_ = State::Objects;
    prompt(ctx);
}

void TrimCommand::finish(CommandContext& ctx) {
    ctx.set_preview({});
    ctx.submit(core::SetTrimEdgesCommand{core::SetTrimEdgesCommand::Op::All, false}); // the edges let go
    done_ = true;
}

void TrimCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    switch (state_) {
    case State::Edges:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            end_edges(ctx);
        }
        return;
    case State::Erase:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            end_erase(ctx);
        }
        return;
    case State::Mode:
        if (u == "Q" || u == "QUICK") {
            s_mode_ = 1;
            ctx.submit(core::SetTrimEdgesCommand{core::SetTrimEdgesCommand::Op::All, false});
        } else if (u == "S" || u == "STANDARD") {
            s_mode_ = 0;
            begin_edges(ctx);
            return;
        } else if (!u.empty()) {
            ctx.echo("Invalid option keyword.");
            prompt(ctx);
            return;
        }
        state_ = State::Objects;
        prompt(ctx);
        return;
    case State::Project:
        if (u == "N" || u == "NONE") {
            s_projmode_ = 0;
        } else if (u == "U" || u == "UCS") {
            s_projmode_ = 1;
        } else if (u == "V" || u == "VIEW") {
            s_projmode_ = 2;
        } else if (!u.empty()) {
            ctx.echo("Invalid option keyword.");
            prompt(ctx);
            return;
        }
        state_ = State::Objects;
        prompt(ctx);
        return;
    case State::Edge:
        if (u == "E" || u == "EXTEND") {
            s_edgemode_ = 1;
        } else if (u == "N" || u == "NO" || u == "NO EXTEND" || u == "NOEXTEND") {
            s_edgemode_ = 0;
        } else if (!u.empty()) {
            ctx.echo("Invalid option keyword.");
            prompt(ctx);
            return;
        }
        ctx.submit(core::SetTrimEdgesCommand{core::SetTrimEdgesCommand::Op::EdgeMode, s_mode_ == 0 && s_edgemode_ == 1});
        state_ = State::Objects;
        prompt(ctx);
        return;
    case State::Corner: {
        if (u.empty()) {
            corner_.reset();
            ctx.set_preview({});
            state_ = State::Objects;
            prompt(ctx);
            return;
        }
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        if (!corner_) {
            corner_ = *p;
            ctx.set_preview({PreviewKind::Rectangle, {*p}});
            prompt(ctx);
            return;
        }
        const core::Vec2 first = *corner_;
        corner_.reset();
        ctx.set_preview({});
        path(ctx, {first, *p}, extend_ != ctx.shift_held(), true);
        state_ = State::Objects;
        prompt(ctx);
        return;
    }
    case State::Fence: {
        if (u.empty()) {
            if (fence_open_ && fence_.size() >= 2) {
                path(ctx, fence_, extend_);
            }
            fence_.clear();
            fence_open_ = false;
            ctx.set_preview({});
            state_ = State::Objects;
            prompt(ctx);
            return;
        }
        if (fence_open_ && (u == "U" || u == "UNDO")) {
            if (!fence_.empty()) {
                fence_.pop_back();
            }
            ctx.set_preview(fence_.empty() ? PreviewSpec{} : PreviewSpec{PreviewKind::Polyline, fence_});
            prompt(ctx);
            return;
        }
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        if (fence_open_) {
            fence_.push_back(*p);
            ctx.set_preview({PreviewKind::Polyline, fence_});
            prompt(ctx);
            return;
        }
        // The second of two picks on empty space.
        std::vector<core::Vec2> f{fence_.front(), *p};
        fence_.clear();
        ctx.set_preview({});
        path(ctx, std::move(f), extend_ != ctx.shift_held());
        state_ = State::Objects;
        prompt(ctx);
        return;
    }
    case State::Objects:
        break;
    }

    if (u.empty()) {
        finish(ctx);
        return;
    }
    if (u == "U" || u == "UNDO") {
        if (picks_ == 0) {
            ctx.echo("Nothing to undo.");
        } else {
            ctx.submit(core::UndoLastGroupCommand{ctx.command_group()}); // the last pick is its own step
            --picks_;
        }
        prompt(ctx);
        return;
    }
    if ((!extend_ && (u == "T" || u == "CUTTING" || u == "CUTTINGEDGES")) ||
        (extend_ && (u == "B" || u == "BOUNDARY" || u == "BOUNDARYEDGES"))) {
        begin_edges(ctx);
        return;
    }
    if (u == "F" || u == "FENCE") {
        ctx.set_preview({}); // the hover band goes while the fence is drawn
        fence_.clear();
        fence_open_ = true;
        state_ = State::Fence;
        prompt(ctx);
        return;
    }
    if (u == "C" || u == "CROSSING") {
        ctx.set_preview({});
        corner_.reset();
        state_ = State::Corner;
        prompt(ctx);
        return;
    }
    if (u == "O" || u == "MODE") {
        ctx.set_preview({});
        state_ = State::Mode;
        prompt(ctx);
        return;
    }
    if (u == "P" || u == "PROJECT") {
        ctx.set_preview({});
        state_ = State::Project;
        prompt(ctx);
        return;
    }
    if (u == "E" || u == "EDGE") {
        ctx.set_preview({});
        state_ = State::Edge;
        prompt(ctx);
        return;
    }
    if (!extend_ && (u == "R" || u == "ERASE")) {
        ctx.set_preview({});
        ctx.submit(core::ClearSelectionCommand{});
        state_ = State::Erase;
        select_.begin(ctx, "Select objects to erase or <exit>: ");
        return;
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    if (ctx.input_is_pick() && !ctx.hovered_kind().has_value()) {
        // A click on empty space: in Quick mode the first point of a fence, in Standard
        // mode the first corner of a crossing window -- as AutoCAD has them.
        if (s_mode_ == 1) {
            fence_ = {*p};
            fence_open_ = false;
            state_ = State::Fence;
            ctx.set_preview({PreviewKind::Segment, fence_});
        } else {
            corner_ = *p;
            state_ = State::Corner;
            ctx.set_preview({PreviewKind::Rectangle, {*p}});
        }
        prompt(ctx);
        return;
    }
    step(ctx);
    if (extend_ != ctx.shift_held()) {
        ctx.submit(core::ExtendPickCommand{*p, ctx.pick_radius(), ctx.group_id()});
    } else {
        ctx.submit(core::TrimPickCommand{*p, ctx.pick_radius(), ctx.group_id(), (s_mode_ == 1)});
    }
    ++picks_;
    prompt(ctx); // Undo appears after the first
    // The result is echoed by the engine (honest status), not assumed here.
}

void TrimCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    finish(ctx);
}

// ---------------------------------------------------------------------------
// The layer tools: LAYOFF, LAYFRZ, LAYLCK, LAYULK, LAYMCUR, LAYCUR, LAYISO, LAYUNISO,
// LAYON, LAYTHW
// ---------------------------------------------------------------------------
namespace {
core::LayerToolCommand::Op lay_op(LayToolCommand::Kind k) {
    using K = LayToolCommand::Kind;
    using Op = core::LayerToolCommand::Op;
    switch (k) {
    case K::Off:
        return Op::Off;
    case K::Freeze:
        return Op::Freeze;
    case K::Lock:
        return Op::Lock;
    case K::Unlock:
        return Op::Unlock;
    case K::MakeCurrent:
        return Op::MakeCurrent;
    case K::ToCurrent:
        return Op::ToCurrent;
    case K::Isolate:
        return Op::Isolate;
    case K::Unisolate:
        return Op::Unisolate;
    case K::AllOn:
        return Op::AllOn;
    case K::AllThaw:
        return Op::AllThaw;
    }
    return Op::Off;
}
} // namespace

std::string LayToolCommand::name() const {
    switch (kind_) {
    case Kind::Off:
        return "LAYOFF";
    case Kind::Freeze:
        return "LAYFRZ";
    case Kind::Lock:
        return "LAYLCK";
    case Kind::Unlock:
        return "LAYULK";
    case Kind::MakeCurrent:
        return "LAYMCUR";
    case Kind::ToCurrent:
        return "LAYCUR";
    case Kind::Isolate:
        return "LAYISO";
    case Kind::Unisolate:
        return "LAYUNISO";
    case Kind::AllOn:
        return "LAYON";
    case Kind::AllThaw:
        return "LAYTHW";
    }
    return "LAYOFF";
}

void LayToolCommand::prompt(CommandContext& ctx) {
    switch (kind_) {
    case Kind::Off:
        ctx.set_prompt(changed_ > 0 ? "Select an object on the layer to be turned off or [Undo]: "
                                    : "Select an object on the layer to be turned off: ");
        return;
    case Kind::Freeze:
        ctx.set_prompt(changed_ > 0 ? "Select an object on the layer to be frozen or [Undo]: "
                                    : "Select an object on the layer to be frozen: ");
        return;
    case Kind::Lock:
        ctx.set_prompt("Select an object on the layer to be locked: ");
        return;
    case Kind::Unlock:
        ctx.set_prompt("Select an object on the layer to be unlocked: ");
        return;
    case Kind::MakeCurrent:
        ctx.set_prompt("Select object whose layer will become current: ");
        return;
    default:
        return;
    }
}

void LayToolCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    switch (kind_) {
    case Kind::Unisolate:
    case Kind::AllOn:
    case Kind::AllThaw:
        ctx.submit(core::LayerToolCommand{lay_op(kind_), {}, 0.0, ctx.group_id()});
        done_ = true;
        return;
    case Kind::ToCurrent:
    case Kind::Isolate:
        if (ctx.has_selection()) {
            finish_selection(ctx);
            return;
        }
        select_.begin(ctx, kind_ == Kind::ToCurrent ? "Select objects to be changed to the current layer: "
                                                    : "Select objects on the layer(s) to be isolated: ");
        return;
    default:
        prompt(ctx);
        return;
    }
}

void LayToolCommand::finish_selection(CommandContext& ctx) {
    if (ctx.has_selection()) {
        ctx.submit(core::LayerToolCommand{lay_op(kind_), {}, 0.0, ctx.group_id()});
    }
    done_ = true;
}

void LayToolCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish_selection(ctx);
    }
}

void LayToolCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.active()) {
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            finish_selection(ctx);
        }
        return;
    }
    const std::string u = upper(trimmed(text));
    if (u.empty()) {
        done_ = true;
        return;
    }
    const bool repeats = kind_ == Kind::Off || kind_ == Kind::Freeze;
    if (repeats && (u == "U" || u == "UNDO")) {
        if (changed_ == 0) {
            ctx.echo("Nothing to undo.");
        } else {
            ctx.submit(core::LayerToolCommand{core::LayerToolCommand::Op::UndoLast, {}, 0.0, ctx.group_id()});
            --changed_;
        }
        prompt(ctx);
        return;
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    ctx.submit(core::LayerToolCommand{lay_op(kind_), *p, ctx.pick_radius(), ctx.group_id()});
    if (!repeats) {
        done_ = true;
        return;
    }
    ++changed_;
    prompt(ctx);
}

void LayToolCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void IntVarCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter new value for " + var_ + " <" + std::to_string(*value_) + ">: ");
}

void IntVarCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!t.empty()) {
        double v = 0.0;
        if (!parse_number(t, v) || v != std::floor(v) || v < lo_ || v > hi_) {
            ctx.echo("Requires an integer between " + std::to_string(lo_) + " and " + std::to_string(hi_) + ".");
            return;
        }
        *value_ = static_cast<int>(v);
    }
    done_ = true;
}

void IntVarCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// COPYCLIP / CUTCLIP / COPYBASE / CUTBASE, PASTECLIP / PASTEORIG
// ---------------------------------------------------------------------------
void ClipCopyCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (with_base_) {
        ctx.set_prompt("Specify base point: ");
        return;
    }
    if (ctx.has_selection()) {
        finish(ctx);
        return;
    }
    select_.begin(ctx);
}

void ClipCopyCommand::finish(CommandContext& ctx) {
    if (ctx.has_selection()) {
        if (cut_) {
            ctx.submit(core::CutClipboardCommand{ctx.group_id(), base_});
        } else {
            ctx.submit(core::CopyClipboardCommand{base_});
        }
    }
    done_ = true;
}

void ClipCopyCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void ClipCopyCommand::input(CommandContext& ctx, const std::string& text) {
    if (with_base_ && !base_) {
        if (const auto p = read_point(ctx, text)) {
            base_ = *p;
            if (ctx.has_selection()) {
                finish(ctx);
            } else {
                select_.begin(ctx);
            }
        }
        return;
    }
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void ClipCopyCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void PasteClipCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    kind_ = ctx.view() != nullptr ? ctx.view()->prepare_paste() : std::string();
    if (as_block_ && kind_ != "objects" && !kind_.empty()) {
        ctx.echo("PASTEBLOCK pastes objects copied from a drawing; the clipboard holds something else.");
        done_ = true;
        return;
    }
    if (original_) {
        if (kind_ != "objects" && !kind_.empty()) {
            ctx.echo("PASTEORIG pastes objects copied from a drawing; the clipboard holds something else.");
        } else if (ctx.view() == nullptr || !ctx.view()->paste_at({}, true)) {
            ctx.submit(core::PasteClipboardCommand{{}, ctx.group_id(), false});
        }
        done_ = true;
        return;
    }
    if (kind_ == "objects" || kind_.empty()) {
        PreviewSpec pv;
        pv.paste_band = true; // the objects follow the cursor
        ctx.set_preview(std::move(pv));
    }
    ctx.set_prompt("Specify insertion point: ");
}

void PasteClipCommand::input(CommandContext& ctx, const std::string& text) {
    if (trimmed(text).empty()) {
        ctx.set_preview({});
        done_ = true; // Enter: nothing pasted
        return;
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    ctx.set_preview({});
    if (as_block_) {
        // The objects pasted are the selection; BLOCK's own path makes them one insert at
        // the point, all in one undo step.
        static std::uint32_t serial = 0;
        const auto stamp = static_cast<std::uint32_t>(
            std::chrono::system_clock::now().time_since_epoch().count() / 1000 * 2654435761ULL);
        char name[16];
        std::snprintf(name, sizeof(name), "A$C%08X", stamp + (serial++ * 0x9E3779B9U));
        ctx.submit(core::PasteClipboardCommand{*p, ctx.group_id(), true});
        core::DefineBlockCommand define{name, *p, ctx.group_id()};
        define.pasted = true;
        ctx.submit(std::move(define));
        done_ = true;
        return;
    }
    if (ctx.view() == nullptr || !ctx.view()->paste_at(*p, false)) {
        ctx.submit(core::PasteClipboardCommand{*p, ctx.group_id(), true});
    }
    done_ = true;
}

void PasteClipCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.set_preview({});
    done_ = true;
}

// ---------------------------------------------------------------------------
// ROTATE
// ---------------------------------------------------------------------------
namespace {
// The [Points] option of ROTATE / SCALE Reference: a rubber line from the first point.
void rubber_from(CommandContext& ctx, core::Vec2 a) {
    PreviewSpec pv;
    pv.kind = PreviewKind::Segment;
    pv.points = {a};
    ctx.set_preview(pv);
}
} // namespace

void RotateCommand::begin_base(CommandContext& ctx) {
    const core::DrawingUnits u = ctx.units();
    char base[32];
    std::snprintf(base, sizeof(base), "%g", core::to_degrees(u.base_angle));
    ctx.echo(std::string("Current positive angle in UCS:  ANGDIR=") +
             (u.clockwise ? "clockwise" : "counterclockwise") + "  ANGBASE=" + base);
    state_ = State::Base;
    ctx.set_prompt("Specify base point: ");
}

void RotateCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (!ctx.has_selection()) {
        state_ = State::Select;
        select_.begin(ctx);
        return;
    }
    begin_base(ctx);
}

void RotateCommand::selection_gesture(CommandContext& ctx) {
    if (state_ == State::Select && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        input(ctx, "");
    }
}

void RotateCommand::prompt_angle(CommandContext& ctx) {
    // The live band: the selection turned by the cursor's bearing from the base point
    // (minus the reference angle once one is set), the angle shown at the cursor.
    PreviewSpec pv;
    pv.kind = PreviewKind::Rotate;
    pv.points = {*base_};
    pv.ref_angle = state_ == State::NewAngle ? ref_angle_ : 0.0;
    ctx.set_preview(pv);
    ctx.set_prompt(state_ == State::NewAngle ? "Specify the new angle or [Points] <0>: "
                                             : "Specify rotation angle or [Copy/Reference] <0>: ");
}

void RotateCommand::commit(CommandContext& ctx, double angle) {
    ctx.submit(core::RotateSelectionCommand{*base_, angle, ctx.group_id(), copy_});
    ctx.echo(copy_ ? "Rotated a copy." : "Rotated.");
    done_ = true;
}

void RotateCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    double deg = 0.0;
    // Typed angles go the way ANGDIR says, as the line ROTATE starts with tells: the
    // rotation angle as an amount of turn, the reference and new angles as directions
    // (from ANGBASE). Picked points are plain bearings.
    const core::DrawingUnits units = ctx.units();
    const double sense = units.clockwise ? -1.0 : 1.0;
    const auto typed_turn = [&](double d) { return sense * core::to_radians(d); };
    const auto typed_dir = [&](double d) { return ctx.ucs().angle + units.base_angle + sense * core::to_radians(d); };
    switch (state_) {
    case State::Select:
        if (select_.active() && select_.input(ctx, text) == SelectObjectsPhase::Result::Continue) {
            return;
        }
        if (!ctx.has_selection()) {
            done_ = true;
            return;
        }
        begin_base(ctx);
        return;
    case State::Base:
        if (const auto p = read_point(ctx, text)) {
            base_ = *p;
            ctx.set_last_point(*p);
            state_ = State::Angle;
            prompt_angle(ctx);
        }
        return;
    case State::Angle:
        if (u == "C" || u == "COPY") {
            copy_ = true;
            ctx.echo("Rotating a copy of the selected objects.");
            prompt_angle(ctx);
            return;
        }
        if (u == "R" || u == "REFERENCE") {
            state_ = State::RefAngle;
            ctx.clear_preview();
            ctx.set_prompt("Specify the reference angle <0>: ");
            return;
        }
        if (t.empty()) {
            commit(ctx, 0.0); // the default
            return;
        }
        if (parse_number(t, deg)) {
            commit(ctx, typed_turn(deg)); // a typed number is degrees
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            commit(ctx, std::atan2(p->y - base_->y, p->x - base_->x)); // the bearing to the point
            return;
        }
        ctx.echo("Requires valid numeric angle or second point.");
        return;
    case State::RefAngle:
        if (t.empty()) {
            ref_angle_ = typed_dir(0.0);
        } else if (parse_number(t, deg)) {
            ref_angle_ = typed_dir(deg);
        } else if (const auto p = read_point(ctx, text)) {
            first_ = *p; // two points define the reference angle
            state_ = State::RefSecond;
            rubber_from(ctx, first_);
            ctx.set_prompt("Specify second point: ");
            return;
        } else {
            ctx.echo("Requires valid numeric angle or two points.");
            return;
        }
        state_ = State::NewAngle;
        prompt_angle(ctx);
        return;
    case State::RefSecond:
        if (const auto p = read_point(ctx, text)) {
            ref_angle_ = std::atan2(p->y - first_.y, p->x - first_.x);
            state_ = State::NewAngle;
            prompt_angle(ctx);
        }
        return;
    case State::NewAngle:
        if (u == "P" || u == "POINTS") {
            state_ = State::NewFirst;
            ctx.clear_preview();
            ctx.set_prompt("Specify first point: ");
            return;
        }
        if (t.empty()) {
            commit(ctx, typed_dir(0.0) - ref_angle_); // the default new angle, 0
            return;
        }
        if (parse_number(t, deg)) {
            commit(ctx, typed_dir(deg) - ref_angle_);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            commit(ctx, std::atan2(p->y - base_->y, p->x - base_->x) - ref_angle_);
            return;
        }
        ctx.echo("Requires valid numeric angle or second point.");
        return;
    case State::NewFirst:
        if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            state_ = State::NewSecond;
            rubber_from(ctx, first_);
            ctx.set_prompt("Specify second point: ");
        }
        return;
    case State::NewSecond:
        if (const auto p = read_point(ctx, text)) {
            commit(ctx, std::atan2(p->y - first_.y, p->x - first_.x) - ref_angle_);
        }
        return;
    }
}

void RotateCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.submit(core::TransformPreviewCommand{core::TransformPreviewCommand::Kind::Rotate, {}, {}, 0.0, false});
    done_ = true;
}

// ---------------------------------------------------------------------------
// SCALE
// ---------------------------------------------------------------------------
void ScaleCommand::begin_base(CommandContext& ctx) {
    state_ = State::Base;
    ctx.set_prompt("Specify base point: ");
}

void ScaleCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (!ctx.has_selection()) {
        state_ = State::Select;
        select_.begin(ctx);
        return;
    }
    begin_base(ctx);
}

void ScaleCommand::selection_gesture(CommandContext& ctx) {
    if (state_ == State::Select && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        input(ctx, "");
    }
}

void ScaleCommand::prompt_factor(CommandContext& ctx) {
    // The live band: the selection scaled by the cursor's distance from the base point
    // in drawing units (divided by the reference length once one is set), the factor
    // shown at the cursor. AutoCAD's rule: one unit away is a factor of 1.
    PreviewSpec pv;
    pv.kind = PreviewKind::Scale;
    pv.points = {*base_};
    pv.ref_length = state_ == State::NewLength ? ref_len_ : 1.0;
    ctx.set_preview(pv);
    if (state_ == State::NewLength) {
        ctx.set_prompt("Specify new length or [Points] <" +
                       core::units::format_length(1.0, ctx.units()) + ">: ");
    } else {
        ctx.set_prompt("Specify scale factor or [Copy/Reference]: ");
    }
}

void ScaleCommand::commit(CommandContext& ctx, double factor) {
    if (!(factor > 0.0)) {
        ctx.echo("Value must be positive and nonzero.");
        return;
    }
    ctx.submit(core::ScaleSelectionCommand{*base_, factor, ctx.group_id(), copy_});
    ctx.echo(copy_ ? "Scaled a copy." : "Scaled.");
    done_ = true;
}

void ScaleCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    double v = 0.0;
    switch (state_) {
    case State::Select:
        if (select_.active() && select_.input(ctx, text) == SelectObjectsPhase::Result::Continue) {
            return;
        }
        if (!ctx.has_selection()) {
            done_ = true;
            return;
        }
        begin_base(ctx);
        return;
    case State::Base:
        if (const auto p = read_point(ctx, text)) {
            base_ = *p;
            ctx.set_last_point(*p);
            state_ = State::Factor;
            prompt_factor(ctx);
        }
        return;
    case State::Factor:
        if (u == "C" || u == "COPY") {
            copy_ = true;
            ctx.echo("Scaling a copy of the selected objects.");
            prompt_factor(ctx);
            return;
        }
        if (u == "R" || u == "REFERENCE") {
            state_ = State::RefLength;
            ctx.clear_preview();
            ctx.set_prompt("Specify reference length <" +
                           core::units::format_length(1.0, ctx.units()) + ">: ");
            return;
        }
        if (parse_number(t, v)) {
            commit(ctx, v);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            commit(ctx, core::distance(*base_, *p)); // the distance from the base point
            return;
        }
        ctx.echo("Requires numeric distance or second point.");
        return;
    case State::RefLength:
        if (t.empty()) {
            ref_len_ = 1.0;
        } else if (parse_number(t, v)) {
            if (!(v > 0.0)) {
                ctx.echo("Value must be positive and nonzero.");
                return;
            }
            ref_len_ = v;
        } else if (const auto p = read_point(ctx, text)) {
            first_ = *p; // two points define the reference length
            state_ = State::RefSecond;
            rubber_from(ctx, first_);
            ctx.set_prompt("Specify second point: ");
            return;
        } else {
            ctx.echo("Requires numeric distance or two points.");
            return;
        }
        state_ = State::NewLength;
        prompt_factor(ctx);
        return;
    case State::RefSecond:
        if (const auto p = read_point(ctx, text)) {
            const double len = core::distance(first_, *p);
            if (!(len > 0.0)) {
                ctx.echo("Value must be positive and nonzero.");
                return;
            }
            ref_len_ = len;
            state_ = State::NewLength;
            prompt_factor(ctx);
        }
        return;
    case State::NewLength:
        if (u == "P" || u == "POINTS") {
            state_ = State::NewFirst;
            ctx.clear_preview();
            ctx.set_prompt("Specify first point: ");
            return;
        }
        if (t.empty()) {
            commit(ctx, 1.0 / ref_len_); // the default new length, 1
            return;
        }
        if (parse_number(t, v)) {
            commit(ctx, v / ref_len_);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            commit(ctx, core::distance(*base_, *p) / ref_len_);
            return;
        }
        ctx.echo("Requires numeric distance or second point.");
        return;
    case State::NewFirst:
        if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            state_ = State::NewSecond;
            rubber_from(ctx, first_);
            ctx.set_prompt("Specify second point: ");
        }
        return;
    case State::NewSecond:
        if (const auto p = read_point(ctx, text)) {
            commit(ctx, core::distance(first_, *p) / ref_len_);
        }
        return;
    }
}

void ScaleCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.submit(core::TransformPreviewCommand{core::TransformPreviewCommand::Kind::Scale, {}, {}, 0.0, false});
    done_ = true;
}

// ---------------------------------------------------------------------------
// ARRAY (command-line driven: rectangular or polar)
// ---------------------------------------------------------------------------
namespace {
int parse_int(const std::string& t, int fallback) {
    double d = 0.0;
    return parse_number(t, d) ? static_cast<int>(std::lround(d)) : fallback;
}
} // namespace

// ---------------------------------------------------------------------------
// PURGE: drop unused symbol-table entries
// ---------------------------------------------------------------------------
void PurgeCommand::start(CommandContext& ctx) {
    if (dialog_ && ctx.view() != nullptr && ctx.view()->purge_dialog()) {
        done_ = true; // the dialog does the rest
        return;
    }
    state_ = State::Type;
    ctx.set_prompt("Enter type of unused objects to purge [Blocks/Dimstyles/Groups/LAyers/Tablestyles/"
                   "Images/textSTyles/Zero-length geometry/Empty text objects/All] <All>: ");
}

void PurgeCommand::ask_next(CommandContext& ctx) {
    static constexpr const char* kTypeNames[] = {"", "block", "dimension style", "group", "layer",
                                                 "table style", "image", "text style"};
    if (queue_.empty()) {
        done_ = true;
        return;
    }
    const auto& [what, name] = queue_.front();
    ctx.set_prompt(std::string("Purge ") + kTypeNames[what] + " \"" + name + "\"? [Yes/No/All] <N>: ");
}

void PurgeCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Type:
        if (u.empty() || u == "A" || u == "ALL") {
            what_ = 0;
        } else if (u == "B" || u == "BLOCKS") {
            what_ = 1;
        } else if (u == "D" || u == "DIMSTYLES") {
            what_ = 2;
        } else if (u == "G" || u == "GROUPS") {
            what_ = 3;
        } else if (u == "LA" || u == "LAYERS") {
            what_ = 4;
        } else if (u == "T" || u == "TABLESTYLES") {
            what_ = 5;
        } else if (u == "I" || u == "IMAGES") {
            what_ = 6;
        } else if (u == "ST" || u == "TEXTSTYLES") {
            what_ = 7;
        } else if (u == "Z" || u == "ZERO-LENGTH GEOMETRY" || u == "ZERO") {
            what_ = 8;
        } else if (u == "E" || u == "EMPTY TEXT OBJECTS" || u == "EMPTY") {
            what_ = 9;
        } else {
            ctx.echo("Enter Blocks, Dimstyles, Groups, LAyers, Tablestyles, Images, textSTyles, "
                     "Zero-length geometry, Empty text objects or All.");
            return;
        }
        if (what_ == 8 || what_ == 9) {
            // Objects, not names: no pattern to ask for.
            ctx.submit(core::PurgeCommand{ctx.group_id(), what_}); // the engine reports what went
            done_ = true;
            return;
        }
        state_ = State::Names;
        ctx.set_prompt("Enter name(s) to purge <*>: ");
        return;
    case State::Names:
        pattern_ = t.empty() ? "*" : t;
        state_ = State::Verify;
        ctx.set_prompt("Verify each name to be purged? [Yes/No] <Y>: ");
        return;
    case State::Verify: {
        if (u == "N" || u == "NO") {
            ctx.submit(core::PurgeCommand{ctx.group_id(), what_, pattern_});
            done_ = true;
            return;
        }
        if (!u.empty() && u != "Y" && u != "YES") {
            ctx.echo("Enter Yes or No.");
            return;
        }
        // One question per unused name, from the engine's published candidates.
        const core::RenderSnapshot::PurgeCandidates cand = ctx.purge_candidates();
        const auto take = [&](std::uint8_t what, const std::vector<std::string>& names) {
            if (what_ != 0 && what_ != what) {
                return;
            }
            for (const std::string& n : names) {
                if (pattern_ == "*" || upper(n) == upper(pattern_) ||
                    (pattern_.find('*') != std::string::npos && upper(n).rfind(upper(pattern_).substr(0, pattern_.find('*')), 0) == 0)) {
                    queue_.emplace_back(what, n);
                }
            }
        };
        take(1, cand.blocks);
        take(2, cand.dimstyles);
        take(3, cand.groups);
        take(4, cand.layers);
        take(5, cand.tablestyles);
        take(6, cand.images);
        take(7, cand.textstyles);
        if (queue_.empty()) {
            ctx.echo("No unused objects found.");
            done_ = true;
            return;
        }
        state_ = State::Each;
        ask_next(ctx);
        return;
    }
    case State::Each: {
        const auto [what, name] = queue_.front();
        queue_.erase(queue_.begin());
        if (u == "Y" || u == "YES") {
            ctx.submit(core::PurgeCommand{ctx.new_group(), what, name});
        } else if (u == "A" || u == "ALL") {
            ctx.submit(core::PurgeCommand{ctx.new_group(), what, name});
            // ... and everything still queued, without asking.
            for (const auto& [w2, n2] : queue_) {
                ctx.submit(core::PurgeCommand{ctx.new_group(), w2, n2});
            }
            queue_.clear();
        } else if (!u.empty() && u != "N" && u != "NO") {
            queue_.insert(queue_.begin(), {what, name});
            ctx.echo("Enter Yes, No or All.");
            return;
        }
        ask_next(ctx);
        return;
    }
    }
}

void PurgeCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// ALIGN: two source/destination pairs, optional uniform scale
// ---------------------------------------------------------------------------
void AlignCommand::begin_points(CommandContext& ctx) {
    state_ = State::Src1;
    ctx.set_prompt("Specify first source point: ");
}

void AlignCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (!ctx.has_selection()) {
        state_ = State::Select;
        select_.begin(ctx);
        return;
    }
    begin_points(ctx);
}

void AlignCommand::selection_gesture(CommandContext& ctx) {
    if (state_ == State::Select && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        input(ctx, "");
    }
}

void AlignCommand::align(CommandContext& ctx, bool scale) {
    core::AlignSelectionCommand cmd;
    cmd.src1 = src1_;
    cmd.dst1 = dst1_;
    cmd.src2 = src2_;
    cmd.dst2 = dst2_;
    cmd.scale = scale;
    cmd.group = ctx.group_id();
    ctx.submit(cmd);
    done_ = true;
}

void AlignCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    switch (state_) {
    case State::Select:
        if (select_.active() && select_.input(ctx, text) == SelectObjectsPhase::Result::Continue) {
            return;
        }
        if (!ctx.has_selection()) {
            done_ = true;
            return;
        }
        begin_points(ctx);
        return;
    case State::Src1:
        if (const auto p = read_point(ctx, text)) {
            src1_ = *p;
            ctx.set_last_point(*p);
            ctx.set_preview({PreviewKind::Segment, {src1_}});
            state_ = State::Dst1;
            ctx.set_prompt("Specify first destination point: ");
        }
        return;
    case State::Dst1:
        if (const auto p = read_point(ctx, text)) {
            dst1_ = *p;
            ctx.set_last_point(*p);
            ctx.clear_preview();
            state_ = State::Src2;
            ctx.set_prompt("Specify second source point or <continue>: ");
        }
        return;
    case State::Src2:
        if (t.empty()) {
            // One pair: the objects move from the source point to the destination.
            core::MoveSelectionCommand move{dst1_ - src1_, ctx.group_id()};
            move.say = true;
            ctx.submit(move);
            done_ = true;
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            src2_ = *p;
            ctx.set_last_point(*p);
            ctx.set_preview({PreviewKind::Segment, {src2_}});
            state_ = State::Dst2;
            ctx.set_prompt("Specify second destination point: ");
        }
        return;
    case State::Dst2:
        if (const auto p = read_point(ctx, text)) {
            dst2_ = *p;
            ctx.set_last_point(*p);
            ctx.clear_preview();
            state_ = State::Src3;
            ctx.set_prompt("Specify third source point or <continue>: ");
        }
        return;
    case State::Src3:
        if (t.empty()) {
            state_ = State::Scale;
            ctx.set_prompt("Scale objects based on alignment points? [Yes/No] <N>: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            ctx.set_last_point(*p);
            ctx.set_preview({PreviewKind::Segment, {*p}});
            state_ = State::Dst3;
            ctx.set_prompt("Specify third destination point: ");
        }
        return;
    case State::Dst3:
        if (read_point(ctx, text)) {
            // Three pairs fix a plane in 3D; in a plane the first two decide, unscaled.
            ctx.clear_preview();
            align(ctx, false);
        }
        return;
    case State::Scale: {
        const std::string u = upper(t);
        align(ctx, u == "Y" || u == "YES");
        return;
    }
    }
}

void AlignCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// LENGTHEN: mode, amount, then the end to move
// ---------------------------------------------------------------------------
void LengthenCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Measure;
    changed_ = 0;
    prompt_measure(ctx);
}

void LengthenCommand::prompt_measure(CommandContext& ctx) {
    using Mode = core::LengthenCommand::Mode;
    const char* def = s_mode_ == Mode::Delta || s_mode_ == Mode::DeltaAngle ? "DElta"
                      : s_mode_ == Mode::Percent                            ? "Percent"
                      : s_mode_ == Mode::Dynamic                            ? "DYnamic"
                                                                            : "Total";
    ctx.set_prompt(std::string("Select an object to measure or [DElta/Percent/Total/DYnamic] <") + def + ">: ");
}

void LengthenCommand::input(CommandContext& ctx, const std::string& text) {
    using Mode = core::LengthenCommand::Mode;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    const auto ask_change = [&] {
        state_ = State::Pick;
        ctx.set_prompt(changed_ > 0 ? "Select an object to change or [Undo]: " : "Select an object to change: ");
    };
    const auto ask_amount = [&](Mode m) {
        s_mode_ = m;
        asking_angle_ = false;
        state_ = State::Amount;
        if (m == Mode::Delta) {
            ctx.set_prompt("Enter delta length or [Angle] <" + core::units::format_length(s_delta_, ctx.units()) + ">: ");
        } else if (m == Mode::Percent) {
            ctx.set_prompt("Enter percentage length <" + core::units::format_length(s_percent_, ctx.units()) + ">: ");
        } else {
            ctx.set_prompt("Specify total length or [Angle] <" + core::units::format_length(s_total_, ctx.units()) + ">: ");
        }
    };
    switch (state_) {
    case State::Measure:
        if (t.empty()) {
            // Enter takes the default option.
            if (s_mode_ == Mode::Dynamic) {
                ask_change();
            } else {
                ask_amount(s_mode_ == Mode::DeltaAngle ? Mode::Delta : s_mode_ == Mode::TotalAngle ? Mode::Total : s_mode_);
            }
            return;
        }
        if (u == "DE" || u == "DELTA") {
            ask_amount(Mode::Delta);
            return;
        }
        if (u == "P" || u == "PERCENT") {
            ask_amount(Mode::Percent);
            return;
        }
        if (u == "T" || u == "TOTAL") {
            ask_amount(Mode::Total);
            return;
        }
        if (u == "DY" || u == "DYNAMIC") {
            s_mode_ = Mode::Dynamic;
            ask_change();
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            core::LengthenCommand q;
            q.pick = *p;
            q.pick_radius = ctx.pick_radius();
            q.mode = Mode::Measure;
            ctx.submit(q); // the engine reports `Current length: ...`
            prompt_measure(ctx);
        }
        return;
    case State::Amount: {
        if (!asking_angle_ && (u == "A" || u == "ANGLE") && s_mode_ != Mode::Percent) {
            asking_angle_ = true;
            const bool delta = s_mode_ == Mode::Delta;
            s_mode_ = delta ? Mode::DeltaAngle : Mode::TotalAngle;
            ctx.set_prompt(std::string(delta ? "Enter delta angle <" : "Specify total angle <") +
                           core::units::format_angle(s_angle_, ctx.units()) + ">: ");
            return;
        }
        double v = 0.0;
        if (!t.empty() && !parse_number(t, v)) {
            ctx.echo("Enter a number.");
            return;
        }
        if (asking_angle_) {
            if (!t.empty()) {
                s_angle_ = core::to_radians(v);
            }
        } else if (s_mode_ == Mode::Delta) {
            if (!t.empty()) {
                s_delta_ = v;
            }
        } else if (s_mode_ == Mode::Percent) {
            if (!t.empty()) {
                if (v <= 0.0) {
                    ctx.echo("Enter a value greater than zero.");
                    return;
                }
                s_percent_ = v;
            }
        } else if (!t.empty()) {
            if (v <= 0.0) {
                ctx.echo("Enter a value greater than zero.");
                return;
            }
            s_total_ = v;
        }
        ask_change();
        return;
    }
    case State::Pick: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "U" || u == "UNDO") {
            if (changed_ == 0) {
                ctx.echo("Nothing to undo.");
            } else {
                ctx.submit(core::UndoLastGroupCommand{ctx.command_group()});
                --changed_;
            }
            ask_change();
            return;
        }
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        if (s_mode_ == Mode::Dynamic) {
            dyn_pick_ = *p;
            state_ = State::DynEnd;
            ctx.set_preview({PreviewKind::Segment, {*p}});
            ctx.set_prompt("Specify new end point: ");
            return;
        }
        if (changed_ > 0) {
            (void)ctx.new_group(); // every change its own undo step
        }
        core::LengthenCommand cmd;
        cmd.pick = *p;
        cmd.pick_radius = ctx.pick_radius();
        cmd.mode = s_mode_;
        cmd.value = s_mode_ == Mode::Delta     ? s_delta_
                    : s_mode_ == Mode::Percent ? s_percent_
                    : (s_mode_ == Mode::DeltaAngle || s_mode_ == Mode::TotalAngle) ? s_angle_
                                                                                   : s_total_;
        cmd.group = ctx.group_id();
        ctx.submit(cmd);
        ++changed_;
        ask_change();
        return;
    }
    case State::DynEnd:
        if (const auto p = read_point(ctx, text)) {
            if (changed_ > 0) {
                (void)ctx.new_group();
            }
            core::LengthenCommand cmd;
            cmd.pick = dyn_pick_;
            cmd.pick_radius = ctx.pick_radius();
            cmd.mode = Mode::Dynamic;
            cmd.to = *p;
            cmd.group = ctx.group_id();
            ctx.submit(cmd);
            ++changed_;
            ctx.set_preview({});
            ask_change();
        }
        return;
    }
}

void LengthenCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// BREAK / BREAKATPOINT: cut a piece out of a curve, or just split it
// ---------------------------------------------------------------------------
void BreakCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Select;
    ctx.set_prompt("Select object: ");
}

void BreakCommand::input(CommandContext& ctx, const std::string& text) {
    const auto fire = [&](core::Vec2 a, core::Vec2 b) {
        core::BreakCommand cmd;
        cmd.pick = pick_;
        cmd.pick_radius = ctx.pick_radius();
        cmd.p1 = a;
        cmd.p2 = b;
        cmd.group = ctx.group_id();
        ctx.submit(cmd);
        // The engine reports what it actually did (Ph10.1).
        done_ = true;
    };
    switch (state_) {
    case State::Select:
        if (const auto p = read_point(ctx, text)) {
            // AutoCAD: the selecting click doubles as the first break point (and is the
            // last point, so "@" at the next prompt breaks at a single point).
            pick_ = *p;
            p1_ = *p;
            ctx.set_last_point(*p);
            if (at_point_) {
                state_ = State::AtPoint;
                ctx.set_prompt("Specify break point: ");
                return;
            }
            state_ = State::Second;
            ctx.set_prompt("Specify second break point or [First point]: ");
        }
        return;
    case State::AtPoint:
        if (const auto p = read_point(ctx, text)) {
            fire(*p, *p); // BREAKATPOINT: split with no gap
        }
        return;
    case State::Second: {
        if (upper(trimmed(text)) == "F" || upper(trimmed(text)) == "FIRST") {
            state_ = State::FirstAgain;
            ctx.set_prompt("Specify first break point: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            fire(p1_, *p);
        }
        return;
    }
    case State::FirstAgain:
        if (const auto p = read_point(ctx, text)) {
            p1_ = *p;
            ctx.set_last_point(*p);
            state_ = State::Second;
            ctx.set_prompt("Specify second break point: ");
        }
        return;
    }
}

void BreakCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// ELLIPSE
// ---------------------------------------------------------------------------
core::EllipseData EllipseCommand::shape() const {
    core::EllipseData e;
    e.center = center_;
    e.major = major_;
    e.ratio = ratio_;
    e.start = start_;
    e.end = end_;
    return e;
}

void EllipseCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Start;
    arc_ = false;
    // Isocircle is offered while isometric drafting is on, as AutoCAD offers it.
    ctx.set_prompt(ctx.grid_settings().isometric ? "Specify axis endpoint of ellipse or [Arc/Center/Isocircle]: "
                                                 : "Specify axis endpoint of ellipse or [Arc/Center]: ");
}

void EllipseCommand::commit_isocircle(CommandContext& ctx, double r) {
    if (r <= 1e-12) {
        ctx.echo("Requires a radius greater than zero.");
        return;
    }
    // Left: axes 90 and 150, the long axis square to 30 (at 120); Top: 30 and 150, long axis
    // horizontal; Right: 90 and 30, long axis at 60.
    static constexpr double kMajorDeg[3] = {120.0, 0.0, 60.0};
    const double a = core::to_radians(kMajorDeg[std::min<int>(ctx.grid_settings().isoplane, 2)]);
    const double major = r * std::sqrt(1.5);
    core::AddEllipseCommand e;
    e.center = iso_center_;
    e.major = core::Vec2{std::cos(a), std::sin(a)} * major;
    e.ratio = 1.0 / std::sqrt(3.0); // sqrt(1/2) / sqrt(3/2)
    e.group = ctx.group_id();
    ctx.set_preview({});
    ctx.submit(std::move(e));
    done_ = true;
}

void IsoPlaneCommand::start(CommandContext& ctx) {
    static constexpr const char* kNames[3] = {"Left", "Top", "Right"};
    const core::GridSettings g = ctx.grid_settings();
    const int cur = std::min<int>(g.isoplane, 2);
    if (draft_) {
        ctx.set_prompt(std::string("Enter isometric drafting option [Orthographic/isoplane Left/isoplane Top/isoplane Right] <") +
                       (g.isometric ? "Orthographic" : kNames[cur]) + ">: ");
    } else {
        ctx.set_prompt(std::string("Enter isometric plane setting [Left/Top/Right] <") + kNames[(cur + 1) % 3] + ">: ");
    }
}

void IsoPlaneCommand::input(CommandContext& ctx, const std::string& text) {
    static constexpr const char* kNames[3] = {"Left", "Top", "Right"};
    const std::string u = upper(trimmed(text));
    core::GridSettings g = ctx.grid_settings();
    const int cur = std::min<int>(g.isoplane, 2);
    int plane = -1;
    if (u == "L" || u == "LEFT" || u == "ISOPLANE LEFT") {
        plane = 0;
    } else if (u == "T" || u == "TOP" || u == "ISOPLANE TOP") {
        plane = 1;
    } else if (u == "R" || u == "RIGHT" || u == "ISOPLANE RIGHT") {
        plane = 2;
    } else if ((draft_ && (u == "O" || u == "ORTHOGRAPHIC")) || (draft_ && u.empty() && g.isometric)) {
        g.isometric = false;
        ctx.set_grid_settings(g);
        ctx.echo("Isometric drafting off.");
        done_ = true;
        return;
    } else if (u.empty()) {
        plane = draft_ ? cur : (cur + 1) % 3;
    } else {
        ctx.echo("Invalid option keyword.");
        return;
    }
    g.isoplane = static_cast<std::uint8_t>(plane);
    if (draft_) {
        g.isometric = true;
    }
    ctx.set_grid_settings(g);
    ctx.echo(std::string("Current isoplane: ") + kNames[plane]);
    done_ = true;
}

void EllipseCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.set_preview({});
    done_ = true;
}

// The first axis is known (centre, unit direction, half-length); the other half-axis
// is `other_half`. AutoCAD stores the LONGER axis as the major one, so if the second
// axis is longer the two swap and the ratio is inverted -- arc angles are still taken
// from the first axis the user gave (see param_from_input).
void EllipseCommand::define_axes(CommandContext& ctx, double other_half) {
    if (other_half <= 1e-9 || half_ <= 1e-9) {
        ctx.echo("Invalid axis length.");
        return;
    }
    if (other_half <= half_) {
        major_ = first_dir_ * half_;
        ratio_ = other_half / half_;
        swapped_ = false;
    } else {
        major_ = core::Vec2{-first_dir_.y, first_dir_.x} * other_half;
        ratio_ = half_ / other_half;
        swapped_ = true;
    }
    after_axes(ctx);
}

void EllipseCommand::after_axes(CommandContext& ctx) {
    if (!arc_) {
        start_ = 0.0;
        end_ = core::kTwoPi;
        commit(ctx);
        return;
    }
    state_ = State::ArcStart;
    start_param_mode_ = false;
    PreviewSpec pv{PreviewKind::Ellipse, {center_}};
    pv.major = major_;
    pv.ratio = ratio_;
    pv.ellipse_stage = 1;
    ctx.set_preview(std::move(pv));
    ctx.set_prompt("Specify start angle or [Parameter]: ");
}

// An arc angle/parameter from typed input: a number (degrees, from the first axis --
// or a parameter in Parameter mode) or a point (the parameter on the centre->point ray).
double EllipseCommand::param_from_input(const std::string& text, bool parameter_mode, bool* ok,
                                        CommandContext& ctx) const {
    *ok = true;
    double v = 0.0;
    if (parse_number(text, v)) {
        const double a = core::to_radians(v);
        if (parameter_mode) {
            return a;
        }
        // Angles are measured from the FIRST axis; if the axes swapped, the major axis
        // sits 90 degrees from it.
        const double rel = swapped_ ? a - core::kHalfPi : a;
        return core::ellipse::angle_to_param(rel, ratio_);
    }
    if (const auto p = read_point(ctx, text)) {
        return core::ellipse::param_of(shape(), *p);
    }
    *ok = false;
    return 0.0;
}

void EllipseCommand::commit(CommandContext& ctx) {
    ctx.set_preview({});
    done_ = true;
    if (!s_pellipse_) {
        ctx.submit(core::AddEllipseCommand{center_, major_, ratio_, start_, end_, ctx.group_id(), {}});
        return;
    }
    // PELLIPSE 1: a polyline of arcs, a biarc on each sixteenth of the turn, tangent to the
    // ellipse at every sample.
    core::EllipseData e = shape();
    const bool full = core::ellipse::is_full(e);
    const double sweep = core::ellipse::sweep_of(e);
    const int steps = std::max(2, static_cast<int>(std::ceil(sweep / (core::kTwoPi / 16.0) - 1e-9)));
    const core::Vec2 n = core::ellipse::minor_axis(e);
    const auto tangent = [&](double t) {
        return core::normalized(core::Vec2{-e.major.x * std::sin(t) + n.x * std::cos(t),
                                           -e.major.y * std::sin(t) + n.y * std::cos(t)});
    };
    core::AddPolylineCommand p;
    p.closed = full;
    p.group = ctx.group_id();
    const int count = full ? steps : steps + 1;
    for (int i = 0; i < steps; ++i) {
        const double t0 = e.start + sweep * i / steps;
        const double t1 = e.start + sweep * (i + 1) / steps;
        const core::polyline_ops::Biarc a = core::polyline_ops::biarc(
            core::ellipse::point_at(e, t0), tangent(t0), core::ellipse::point_at(e, t1), tangent(t1));
        p.points.push_back(core::ellipse::point_at(e, t0));
        p.bulges.push_back(a.bulge0);
        p.points.push_back(a.joint);
        p.bulges.push_back(a.bulge1);
    }
    if (count > steps) {
        p.points.push_back(core::ellipse::point_at(e, e.start + sweep));
        p.bulges.push_back(0.0);
    }
    ctx.submit(std::move(p));
}

void PellipseCommand::start(CommandContext& ctx) {
    ctx.set_prompt(std::string("Enter new value for PELLIPSE <") + (EllipseCommand::s_pellipse_ ? "1" : "0") + ">: ");
}

void PellipseCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!t.empty()) {
        if (t != "0" && t != "1") {
            ctx.echo("Requires 0 or 1.");
            return;
        }
        EllipseCommand::s_pellipse_ = t == "1";
    }
    done_ = true;
}

void PellipseCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void EllipseCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Start:
        if (u == "A" || u == "ARC") {
            arc_ = true;
            ctx.set_prompt("Specify axis endpoint of elliptical arc or [Center]: ");
            return;
        }
        if (u == "C" || u == "CENTER") {
            state_ = State::Center;
            ctx.set_prompt(arc_ ? "Specify center of elliptical arc: "
                                : "Specify center of ellipse: ");
            return;
        }
        if ((u == "I" || u == "ISOCIRCLE") && !arc_) {
            if (!ctx.grid_settings().isometric) {
                ctx.echo("Isocircle needs isometric drafting: ISODRAFT, or SNAP Style Isometric.");
                return;
            }
            state_ = State::IsoCenter;
            ctx.set_prompt("Specify center of isocircle: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            axis_a_ = *p;
            ctx.set_last_point(*p);
            state_ = State::OtherEnd;
            ctx.set_preview({PreviewKind::Segment, {*p}});
            ctx.set_prompt("Specify other endpoint of axis: ");
        }
        return;
    case State::IsoCenter:
        if (const auto p = read_point(ctx, text)) {
            iso_center_ = *p;
            ctx.set_last_point(*p);
            state_ = State::IsoRadius;
            ctx.set_preview({PreviewKind::Segment, {*p}});
            ctx.set_prompt("Specify radius of isocircle or [Diameter]: ");
        }
        return;
    case State::IsoRadius:
    case State::IsoDiameter: {
        if (state_ == State::IsoRadius && (u == "D" || u == "DIAMETER")) {
            state_ = State::IsoDiameter;
            ctx.set_prompt("Specify diameter of isocircle: ");
            return;
        }
        double v = 0.0;
        if (parse_number(t, v)) {
            commit_isocircle(ctx, state_ == State::IsoDiameter ? v * 0.5 : v);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            const double d = core::distance(*p, iso_center_);
            commit_isocircle(ctx, state_ == State::IsoDiameter ? d * 0.5 : d);
        }
        return;
    }
    case State::Center:
        if (const auto p = read_point(ctx, text)) {
            center_ = *p;
            ctx.set_last_point(*p);
            state_ = State::AxisEnd;
            ctx.set_preview({PreviewKind::Segment, {*p}});
            ctx.set_prompt("Specify endpoint of axis: ");
        }
        return;
    case State::AxisEnd:
        if (const auto p = read_point(ctx, text)) {
            const core::Vec2 v = *p - center_;
            half_ = core::length(v);
            if (half_ <= 1e-9) {
                ctx.echo("Invalid axis length.");
                return;
            }
            first_dir_ = v * (1.0 / half_);
            state_ = State::OtherDist;
            PreviewSpec pv{PreviewKind::Ellipse, {center_}};
            pv.major = first_dir_ * half_;
            pv.ellipse_stage = 0;
            ctx.set_preview(std::move(pv));
            ctx.set_prompt("Specify distance to other axis or [Rotation]: ");
        }
        return;
    case State::OtherEnd:
        if (const auto p = read_point(ctx, text)) {
            const core::Vec2 v = *p - axis_a_;
            const double len = core::length(v);
            if (len <= 1e-9) {
                ctx.echo("Invalid axis length.");
                return;
            }
            center_ = (axis_a_ + *p) * 0.5;
            half_ = len * 0.5;
            first_dir_ = v * (1.0 / len);
            ctx.set_last_point(*p);
            state_ = State::OtherDist;
            PreviewSpec pv{PreviewKind::Ellipse, {center_}};
            pv.major = first_dir_ * half_;
            pv.ellipse_stage = 0;
            ctx.set_preview(std::move(pv));
            ctx.set_prompt("Specify distance to other axis or [Rotation]: ");
        }
        return;
    case State::OtherDist: {
        if (u == "R" || u == "ROTATION") {
            state_ = State::Rotation;
            PreviewSpec pv{PreviewKind::Ellipse, {center_}};
            pv.major = first_dir_ * half_;
            pv.ellipse_stage = 3; // the circle on the first axis, turned by the cursor's angle
            ctx.set_preview(std::move(pv));
            ctx.set_prompt("Specify rotation around major axis: ");
            return;
        }
        double d = 0.0;
        if (parse_number(t, d)) {
            define_axes(ctx, d);
        } else if (const auto p = read_point(ctx, text)) {
            // AutoCAD: the distance from the midpoint of the first axis to the point.
            define_axes(ctx, core::distance(center_, *p));
        }
        return;
    }
    case State::Rotation: {
        // Rotation about the major axis: the ellipse is the first-axis circle seen at
        // that angle, so ratio = cos(angle). AutoCAD accepts 0 <= angle < 89.4 degrees.
        double deg = 0.0;
        if (!parse_number(t, deg)) {
            if (const auto p = read_point(ctx, text)) {
                const core::Vec2 v = *p - center_;
                deg = core::to_degrees(std::atan2(v.y, v.x) -
                                       std::atan2(first_dir_.y, first_dir_.x));
            } else {
                return;
            }
        }
        deg = std::abs(std::fmod(deg, 180.0));
        if (deg > 90.0) {
            deg = 180.0 - deg;
        }
        if (deg >= 89.4) {
            ctx.echo("Rotation must be less than 89.4 degrees.");
            return;
        }
        major_ = first_dir_ * half_;
        ratio_ = std::max(std::cos(core::to_radians(deg)), 1e-6);
        swapped_ = false;
        after_axes(ctx);
        return;
    }
    case State::ArcStart: {
        if (u == "P" || u == "PARAMETER") {
            start_param_mode_ = !start_param_mode_;
            ctx.set_prompt(start_param_mode_ ? "Specify start parameter or [Angle]: "
                                             : "Specify start angle or [Parameter]: ");
            return;
        }
        if (u == "A" || u == "ANGLE") {
            start_param_mode_ = false;
            ctx.set_prompt("Specify start angle or [Parameter]: ");
            return;
        }
        bool ok = false;
        const double v = param_from_input(text, start_param_mode_, &ok, ctx);
        if (!ok) {
            return;
        }
        start_ = v;
        state_ = State::ArcEnd;
        end_param_mode_ = start_param_mode_;
        PreviewSpec pv{PreviewKind::Ellipse, {center_}};
        pv.major = major_;
        pv.ratio = ratio_;
        pv.ellipse_stage = 2;
        pv.ellipse_start = start_;
        ctx.set_preview(std::move(pv));
        ctx.set_prompt(end_param_mode_ ? "Specify end parameter or [Angle/Included angle]: "
                                       : "Specify end angle or [Parameter/Included angle]: ");
        return;
    }
    case State::ArcEnd: {
        if (u == "P" || u == "PARAMETER") {
            end_param_mode_ = true;
            ctx.set_prompt("Specify end parameter or [Angle/Included angle]: ");
            return;
        }
        if (u == "A" || u == "ANGLE") {
            end_param_mode_ = false;
            ctx.set_prompt("Specify end angle or [Parameter/Included angle]: ");
            return;
        }
        if (u == "I" || u == "INCLUDED") {
            state_ = State::ArcIncluded;
            ctx.set_prompt("Specify included angle for arc <180>: ");
            return;
        }
        bool ok = false;
        const double v = param_from_input(text, end_param_mode_, &ok, ctx);
        if (!ok) {
            return;
        }
        end_ = v;
        commit(ctx);
        return;
    }
    case State::ArcIncluded: {
        double deg = 180.0;
        if (!t.empty() && !parse_number(t, deg)) {
            ctx.echo("Enter an included angle in degrees.");
            return;
        }
        if (std::abs(deg) < 1e-9) {
            ctx.echo("Included angle must be non-zero.");
            return;
        }
        // Included ANGLE (from the first axis) -> the end angle -> its parameter.
        const double start_angle_rel = std::atan2(ratio_ * std::sin(start_), std::cos(start_));
        const double end_rel = start_angle_rel + core::to_radians(deg);
        end_ = core::ellipse::angle_to_param(end_rel, ratio_);
        commit(ctx);
        return;
    }
    }
}

// ---------------------------------------------------------------------------
// SPLINE
// ---------------------------------------------------------------------------
namespace {
const char* knots_name(int k) {
    return k == 1 ? "Square root" : (k == 2 ? "Uniform" : "Chord");
}
} // namespace

void SplineCommand::prompt_first(CommandContext& ctx) const {
    ctx.set_prompt(fit_ ? "Specify first point or [Method/Knots/Object]: "
                        : "Specify first point or [Method/Degree/Object]: ");
}

void SplineCommand::prompt_next(CommandContext& ctx) const {
    const std::size_t n = pts_.size();
    if (fit_) {
        if (n < 2) {
            ctx.set_prompt("Enter next point or [start Tangency/toLerance]: ");
        } else if (n < 3) {
            ctx.set_prompt("Enter next point or [end Tangency/toLerance/Undo]: ");
        } else {
            ctx.set_prompt("Enter next point or [end Tangency/toLerance/Undo/Close]: ");
        }
    } else {
        if (n < 2) {
            ctx.set_prompt("Enter next point: ");
        } else if (n < 3) {
            ctx.set_prompt("Enter next point or [Undo]: ");
        } else {
            ctx.set_prompt("Enter next point or [Close/Undo]: ");
        }
    }
}

void SplineCommand::refresh_preview(CommandContext& ctx) const {
    PreviewSpec pv{PreviewKind::Spline, pts_};
    pv.spline_fit = fit_;
    pv.spline_degree = degree_;
    pv.spline_knots = knots_;
    pv.spline_start_tangent = start_tangent_;
    pv.spline_tolerance = tolerance_;
    pv.spline_tangent_cursor = state_ == State::StartTangent ? 1 : state_ == State::EndTangent ? 2 : 0;
    ctx.set_preview(std::move(pv));
}

void SplineCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    fit_ = s_fit_;
    degree_ = s_degree_;
    knots_ = s_knots_;
    pts_.clear();
    start_tangent_.reset();
    state_ = State::First;
    if (fit_) {
        ctx.echo(std::string("Current settings: Method=Fit   Knots=") + knots_name(knots_));
    } else {
        ctx.echo("Current settings: Method=CV   Degree=" + std::to_string(degree_));
    }
    prompt_first(ctx);
}

void SplineCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        convert_selection(ctx);
    }
}

void SplineCommand::convert_selection(CommandContext& ctx) {
    if (ctx.has_selection()) {
        // A spline in each polyline's place -- a spline-fit one's the same curve (one undo
        // step).
        core::PeditCommand c;
        c.op = 25;
        c.selection = true;
        c.group = ctx.group_id();
        ctx.submit(std::move(c));
    }
    done_ = true;
}

void SplineCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.set_preview({});
    done_ = true;
}

void SplineCommand::finish(CommandContext& ctx, bool close, std::optional<core::Vec2> end_tangent) {
    if (pts_.size() < 2) {
        ctx.echo("A spline needs at least two points.");
        ctx.set_preview({});
        done_ = true;
        return;
    }
    std::vector<core::Vec2> ctrl;
    core::SplineFit fit; // a spline by fit points keeps them, and how it was fitted to them
    if (fit_) {
        // Closed, the curve is smooth across its seam, not a corner there.
        ctrl = core::spline::fit_spline(pts_, degree_, static_cast<core::spline::FitParam>(knots_), tolerance_, close,
                                        start_tangent_, end_tangent);
        fit.points = pts_;
        fit.knots = static_cast<std::uint8_t>(knots_);
        fit.tolerance = tolerance_;
        fit.closed = close;
        fit.start_tangent = close ? std::nullopt : start_tangent_;
        fit.end_tangent = close ? std::nullopt : end_tangent;
    } else {
        ctrl = pts_;
        if (close) {
            ctrl.push_back(pts_.front()); // back to the start
        }
    }
    ctx.submit(core::AddSplineCommand{std::move(ctrl), static_cast<std::uint32_t>(degree_),
                                      ctx.group_id(), {}, {}, std::move(fit)});
    ctx.set_preview({});
    done_ = true;
}

void SplineCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Object:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            convert_selection(ctx);
        }
        return;
    case State::Tolerance: {
        if (!t.empty()) {
            double v = 0.0;
            if (!parse_number(t, v) || v < 0.0) {
                ctx.echo("Requires a distance of zero or more.");
                return;
            }
            tolerance_ = v;
        }
        state_ = State::Next;
        refresh_preview(ctx);
        prompt_next(ctx);
        return;
    }
    case State::StartTangent:
    case State::EndTangent: {
        const bool at_end = state_ == State::EndTangent;
        std::optional<core::Vec2> dir;
        if (!t.empty()) {
            const auto p = read_point(ctx, text);
            if (!p) {
                return;
            }
            dir = *p - (at_end ? pts_.back() : pts_.front());
            if (core::length(*dir) < 1e-12) {
                ctx.echo("The tangent needs a point away from the spline's end.");
                return;
            }
        }
        state_ = State::Next;
        if (at_end) {
            finish(ctx, false, dir); // the end tangent ends the spline
            return;
        }
        start_tangent_ = dir;
        refresh_preview(ctx);
        prompt_next(ctx);
        return;
    }
    case State::First:
        if (u == "M" || u == "METHOD") {
            state_ = State::MethodPick;
            ctx.set_prompt(std::string("Enter spline creation method [Fit/CV] <") +
                           (fit_ ? "Fit" : "CV") + ">: ");
            return;
        }
        if (fit_ && (u == "K" || u == "KNOTS")) {
            state_ = State::KnotsPick;
            ctx.set_prompt(std::string("Enter knot parameterization [Chord/Square root/Uniform] <") +
                           knots_name(knots_) + ">: ");
            return;
        }
        if (!fit_ && (u == "D" || u == "DEGREE")) {
            state_ = State::DegreePick;
            ctx.set_prompt("Enter degree of spline <" + std::to_string(degree_) + ">: ");
            return;
        }
        if (u == "O" || u == "OBJECT") {
            state_ = State::Object;
            select_.begin(ctx, "Select spline-fit polylines: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            pts_.push_back(*p);
            ctx.set_last_point(*p);
            state_ = State::Next;
            refresh_preview(ctx);
            prompt_next(ctx);
        }
        return;
    case State::MethodPick:
        if (u == "F" || u == "FIT" || (t.empty() && fit_)) {
            fit_ = true;
        } else if (u == "CV" || u == "C" || (t.empty() && !fit_)) {
            fit_ = false;
        } else {
            ctx.echo("Enter Fit or CV.");
            return;
        }
        s_fit_ = fit_;
        state_ = State::First;
        prompt_first(ctx);
        return;
    case State::KnotsPick:
        if (u == "C" || u == "CHORD") {
            knots_ = 0;
        } else if (u == "S" || u == "SQUARE ROOT" || u == "SQRT") {
            knots_ = 1;
        } else if (u == "U" || u == "UNIFORM") {
            knots_ = 2;
        } else if (!t.empty()) {
            ctx.echo("Enter Chord, Square root or Uniform.");
            return;
        }
        s_knots_ = knots_;
        state_ = State::First;
        prompt_first(ctx);
        return;
    case State::DegreePick: {
        double v = static_cast<double>(degree_);
        if (!t.empty() && (!parse_number(t, v) || v < 1.0 || v > 10.0)) {
            ctx.echo("Degree must be between 1 and 10.");
            return;
        }
        degree_ = static_cast<int>(v);
        s_degree_ = degree_;
        state_ = State::First;
        prompt_first(ctx);
        return;
    }
    case State::Next:
        if (t.empty()) {
            finish(ctx, false);
            return;
        }
        if (u == "U" || u == "UNDO") {
            if (!pts_.empty()) {
                pts_.pop_back();
            }
            if (pts_.empty()) {
                state_ = State::First;
                ctx.set_preview({});
                prompt_first(ctx);
            } else {
                ctx.set_last_point(pts_.back());
                refresh_preview(ctx);
                prompt_next(ctx);
            }
            return;
        }
        if (u == "C" || u == "CLOSE") {
            if (pts_.size() < 3) {
                ctx.echo("Close needs at least three points.");
                return;
            }
            finish(ctx, true);
            return;
        }
        if (fit_ && (u == "T" || u == "TANGENCY" || u == "START TANGENCY" || u == "END TANGENCY")) {
            // start Tangency before the second point; end Tangency after, which ends it.
            state_ = pts_.size() < 2 ? State::StartTangent : State::EndTangent;
            ctx.set_prompt(state_ == State::StartTangent ? "Specify start tangent: " : "Specify end tangent: ");
            refresh_preview(ctx);
            return;
        }
        if (fit_ && (u == "L" || u == "TOLERANCE")) {
            state_ = State::Tolerance;
            ctx.set_prompt("Specify fit tolerance <" + fmt4(tolerance_) + ">: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            pts_.push_back(*p);
            ctx.set_last_point(*p);
            refresh_preview(ctx);
            prompt_next(ctx);
        }
        return;
    }
}

// ---------------------------------------------------------------------------
// DONUT
// ---------------------------------------------------------------------------
namespace {
std::string fmt4(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.4f", v);
    return buf;
}
} // namespace

void DonutCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    inner_ = s_inner_;
    outer_ = s_outer_;
    state_ = State::Inner;
    ctx.set_prompt("Specify inside diameter of donut <" + fmt4(inner_) + ">: ");
}

void DonutCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.clear_preview();
    done_ = true;
}

void DonutCommand::take_inner(CommandContext& ctx, double v) {
    inner_ = v;
    state_ = State::Outer;
    ctx.set_prompt("Specify outside diameter of donut <" + fmt4(std::max(outer_, inner_)) + ">: ");
}

void DonutCommand::take_outer(CommandContext& ctx, double v) {
    if (v <= inner_) {
        ctx.echo("Value must be greater than the inside diameter.");
        state_ = State::Outer;
        return;
    }
    outer_ = v;
    s_inner_ = inner_;
    s_outer_ = outer_;
    state_ = State::Center;
    // The donut rides on the cursor while its centre is asked for: both edges of the ring.
    PreviewSpec pv;
    pv.kind = PreviewKind::Outline;
    constexpr int kSteps = 48;
    for (const double r : {inner_ * 0.5, outer_ * 0.5}) {
        if (r <= 0.0) {
            continue;
        }
        for (int i = 0; i < kSteps; ++i) {
            const double a0 = 2.0 * 3.14159265358979323846 * i / kSteps;
            const double a1 = 2.0 * 3.14159265358979323846 * (i + 1) / kSteps;
            pv.points.push_back({r * std::cos(a0), r * std::sin(a0)});
            pv.points.push_back({r * std::cos(a1), r * std::sin(a1)});
        }
    }
    ctx.set_preview(std::move(pv));
    ctx.set_prompt("Specify center of donut or <exit>: ");
}

void DonutCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    double v = 0.0;
    switch (state_) {
    case State::Inner:
        // A diameter typed, or shown as the distance between two points.
        if (t.empty()) {
            take_inner(ctx, inner_);
        } else if (parse_number(t, v)) {
            if (v < 0.0) {
                ctx.echo("Enter a diameter of 0 or more.");
                return;
            }
            take_inner(ctx, v);
        } else if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            ctx.set_last_point(*p);
            state_ = State::InnerSecond;
            ctx.set_preview({PreviewKind::Segment, {first_}});
            ctx.set_prompt("Specify second point: ");
        }
        return;
    case State::InnerSecond:
        if (const auto p = read_point(ctx, text)) {
            ctx.clear_preview();
            take_inner(ctx, core::distance(first_, *p));
        }
        return;
    case State::Outer:
        if (t.empty()) {
            take_outer(ctx, std::max(outer_, inner_));
        } else if (parse_number(t, v)) {
            take_outer(ctx, v);
        } else if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            ctx.set_last_point(*p);
            state_ = State::OuterSecond;
            ctx.set_preview({PreviewKind::Segment, {first_}});
            ctx.set_prompt("Specify second point: ");
        }
        return;
    case State::OuterSecond:
        if (const auto p = read_point(ctx, text)) {
            ctx.clear_preview();
            take_outer(ctx, core::distance(first_, *p));
            if (state_ == State::Outer) {
                ctx.set_prompt("Specify outside diameter of donut <" +
                               fmt4(std::max(outer_, inner_)) + ">: ");
            }
        }
        return;
    case State::Center: {
        if (t.empty()) {
            ctx.clear_preview();
            done_ = true;
            return;
        }
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        // AutoCAD's donut: a closed polyline of two half-circle arcs on the mean
        // diameter, as wide as the ring is thick. FILLMODE decides whether it is filled.
        const double mean_r = (inner_ + outer_) * 0.25;
        const double width = (outer_ - inner_) * 0.5;
        core::AddPolylineCommand ring;
        ring.points = {{p->x - mean_r, p->y}, {p->x + mean_r, p->y}};
        ring.bulges = {1.0, 1.0};
        ring.widths = {width, width, width, width};
        ring.closed = true;
        ring.group = ctx.group_id();
        ctx.submit(std::move(ring));
        ctx.set_last_point(*p);
        ctx.set_prompt("Specify center of donut or <exit>: ");
        return;
    }
    }
}

// ---------------------------------------------------------------------------
// FILL / FILLMODE / PLINEWID
// ---------------------------------------------------------------------------
void FillCommand::start(CommandContext& ctx) {
    if (sysvar_) {
        ctx.set_prompt(std::string("Enter new value for FILLMODE <") + (ctx.fillmode() ? "1" : "0") + ">: ");
    } else {
        ctx.set_prompt(std::string("Enter mode [ON/OFF] <") + (ctx.fillmode() ? "ON" : "OFF") + ">: ");
    }
}

void FillCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    if (u.empty()) {
        done_ = true; // Enter keeps the mode
        return;
    }
    if (sysvar_) {
        if (u != "0" && u != "1") {
            ctx.echo("Requires 0 or 1.");
            return;
        }
        ctx.submit(core::SetFillModeCommand{u == "1"});
    } else {
        if (u != "ON" && u != "OFF") {
            ctx.echo("Invalid option keyword.");
            return;
        }
        ctx.submit(core::SetFillModeCommand{u == "ON"});
    }
    done_ = true;
}

void FillCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void PlinewidCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter new value for PLINEWID <" + fmt4(PolylineCommand::s_width_) + ">: ");
}

void PlinewidCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!t.empty()) {
        double v = 0.0;
        if (!parse_number(t, v) || v < 0.0) {
            ctx.echo("Requires a width of zero or more.");
            return;
        }
        PolylineCommand::s_width_ = v;
    }
    done_ = true;
}

void PlinewidCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// VIEW
// ---------------------------------------------------------------------------
void ViewCommand::start(CommandContext& ctx) {
    if (dialog_ && ctx.view() != nullptr && ctx.view()->view_manager()) {
        done_ = true; // the View Manager does the rest
        return;
    }
    ctx.clear_last_point();
    state_ = State::Option;
    ctx.set_prompt("Enter an option [?/Delete/Orthographic/Restore/Save/Ucs/Window]: ");
}

void ViewCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void ViewCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Option:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "?") {
            const std::vector<core::NamedView> views = ctx.named_views();
            if (views.empty()) {
                ctx.echo("No saved views.");
            } else {
                std::string line = "Saved views:";
                for (const core::NamedView& v : views) {
                    line += " \"" + v.name + "\"";
                }
                ctx.echo(line);
            }
            ctx.set_prompt("Enter an option [?/Delete/Orthographic/Restore/Save/Ucs/Window]: ");
            return;
        }
        if (u == "S" || u == "SAVE") {
            state_ = State::SaveName;
            ctx.set_prompt("Enter view name to save: ");
            return;
        }
        if (u == "R" || u == "RESTORE") {
            state_ = State::RestoreName;
            ctx.set_prompt("Enter view name to restore: ");
            return;
        }
        if (u == "D" || u == "DELETE") {
            state_ = State::DeleteName;
            ctx.set_prompt("Enter view name to delete: ");
            return;
        }
        if (u == "W" || u == "WINDOW") {
            state_ = State::WinFirst;
            ctx.set_prompt("Specify first corner: ");
            return;
        }
        if (u == "O" || u == "ORTHOGRAPHIC" || u == "U" || u == "UCS") {
            ctx.echo("Orthographic and UCS views do not apply to a 2D drawing.");
            return;
        }
        ctx.echo("Enter ?, Delete, Restore, Save or Window.");
        return;
    case State::SaveName: {
        if (t.empty()) {
            ctx.echo("A view name is required.");
            return;
        }
        core::Vec2 center{};
        double scale = 0.0;
        if (ctx.view() == nullptr || !ctx.view()->current_view(center, scale)) {
            ctx.echo("The current view is not available here.");
            done_ = true;
            return;
        }
        ctx.submit(core::SaveNamedViewCommand{core::NamedView{t, center, scale}});
        done_ = true;
        return;
    }
    case State::RestoreName: {
        for (const core::NamedView& v : ctx.named_views()) {
            if (v.name == t) {
                if (ctx.view() != nullptr) {
                    ctx.view()->set_view(v.center, v.scale);
                }
                if (!v.layer_state.empty()) { // and the layers as they were saved with it
                    ctx.submit(core::LayerStateCommand{core::LayerStateCommand::Op::Restore, v.layer_state, {}, ctx.group_id()});
                }
                ctx.echo("View \"" + t + "\" restored.");
                done_ = true;
                return;
            }
        }
        ctx.echo("View \"" + t + "\" not found.");
        done_ = true;
        return;
    }
    case State::DeleteName:
        if (t.empty()) {
            done_ = true;
            return;
        }
        ctx.submit(core::DeleteNamedViewCommand{t});
        done_ = true;
        return;
    case State::WinFirst:
        if (const auto p = read_point(ctx, text)) {
            w0_ = *p;
            ctx.set_last_point(*p);
            state_ = State::WinSecond;
            ctx.set_preview({PreviewKind::Rectangle, {*p}});
            ctx.set_prompt("Specify opposite corner: ");
        }
        return;
    case State::WinSecond:
        if (const auto p = read_point(ctx, text)) {
            w1_ = *p;
            ctx.set_preview({});
            state_ = State::WinName;
            ctx.set_prompt("Enter view name to save: ");
        }
        return;
    case State::WinName: {
        if (t.empty()) {
            ctx.echo("A view name is required.");
            return;
        }
        const core::Vec2 center = (w0_ + w1_) * 0.5;
        const double wx = std::abs(w1_.x - w0_.x);
        const double wy = std::abs(w1_.y - w0_.y);
        double scale = 1.0;
        int pw = 0;
        int ph = 0;
        core::Vec2 cur_c{};
        double cur_s = 0.0;
        if (ctx.view() != nullptr && ctx.view()->viewport_size(pw, ph) && wx > 1e-9 && wy > 1e-9) {
            scale = std::min(static_cast<double>(pw) / wx, static_cast<double>(ph) / wy);
        } else if (ctx.view() != nullptr && ctx.view()->current_view(cur_c, cur_s)) {
            scale = cur_s;
        }
        ctx.submit(core::SaveNamedViewCommand{core::NamedView{t, center, scale}});
        done_ = true;
        return;
    }
    }
}

// ---------------------------------------------------------------------------
// GROUP / UNGROUP / PICKSTYLE
// ---------------------------------------------------------------------------
void GroupCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Select;
    ctx.set_prompt("Select objects or [Name/Description]: ");
}

void GroupCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void GroupCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Select:
        if (t.empty()) {
            if (ctx.selection_count() == 0) {
                ctx.echo("Nothing selected.");
                done_ = true;
                return;
            }
            ctx.submit(core::CreateGroupCommand{name_, description_});
            done_ = true;
            return;
        }
        if (u == "N" || u == "NAME") {
            state_ = State::Name;
            ctx.set_prompt("Enter a group name or [?]: ");
            return;
        }
        if (u == "D" || u == "DESCRIPTION") {
            state_ = State::Description;
            ctx.set_prompt("Enter a group description: ");
            return;
        }
        if (u == "ALL") {
            ctx.submit(core::SelectAllCommand{});
            ctx.set_prompt("Select objects or [Name/Description]: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            ctx.submit(core::SelectPickCommand{*p, ctx.pick_radius(), true, true});
            ctx.set_prompt("Select objects or [Name/Description]: ");
        }
        return;
    case State::Name:
        if (u == "?") {
            ctx.submit(core::ListGroupsCommand{}); // the engine lists them
            return;
        }
        name_ = t;
        state_ = State::Select;
        ctx.set_prompt("Select objects or [Name/Description]: ");
        return;
    case State::Description:
        description_ = t;
        state_ = State::Select;
        ctx.set_prompt("Select objects or [Name/Description]: ");
        return;
    }
}

void UngroupCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    by_name_ = false;
    ctx.set_prompt("Select group or [Name]: ");
}

void UngroupCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void UngroupCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    if (by_name_) {
        if (t.empty()) {
            done_ = true;
            return;
        }
        ctx.submit(core::UngroupCommand{t, {}, 0.0, true});
        done_ = true;
        return;
    }
    if (u == "N" || u == "NAME") {
        by_name_ = true;
        ctx.set_prompt("Enter group name: ");
        return;
    }
    if (const auto p = read_point(ctx, text)) {
        ctx.submit(core::UngroupCommand{{}, *p, ctx.pick_radius(), false});
        done_ = true;
    }
}

void PickStyleCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter new value for PICKSTYLE <" + std::to_string(ctx.pickstyle()) + ">: ");
}

void PickStyleCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void PickStyleCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    double v = ctx.pickstyle();
    if (!t.empty() && (!parse_number(t, v) || v < 0.0 || v > 1.0 || v != std::floor(v))) {
        ctx.echo("Enter 0 (members only) or 1 (a group is picked whole).");
        return;
    }
    const int iv = static_cast<int>(v);
    ctx.submit(core::SetPickStyleCommand{(iv & 1) != 0, false});
    done_ = true;
}

// ---------------------------------------------------------------------------
// OSNAP / -OSNAP: running object snaps
// ---------------------------------------------------------------------------
void OsnapCommand::start(CommandContext& ctx) {
    if (ctx.view() != nullptr) {
        ctx.view()->osnap_settings_dialog();
    } else {
        ctx.echo("Object snap settings are not available here; use -OSNAP.");
    }
    done_ = true;
}

void OsnapCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void OsnapModesCommand::start(CommandContext& ctx) {
    const std::uint32_t cur = ctx.view() != nullptr ? ctx.view()->snap_mask() : 0;
    ctx.echo("Current osnap modes: " + snap_list(cur));
    ctx.set_prompt("Enter list of object snap modes <" + snap_codes(cur) + ">: ");
}

void OsnapModesCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void OsnapModesCommand::input(CommandContext& ctx, const std::string& text) {
    if (trimmed(text).empty()) {
        done_ = true; // Enter keeps the modes
        return;
    }
    std::uint32_t mask = 0;
    std::string unknown;
    if (!parse_snap_list(text, mask, nullptr, nullptr, &unknown)) {
        ctx.echo("Invalid object snap mode \"" + unknown +
                 "\". Use END, MID, CEN, GCEN, NOD, QUA, INT, EXT, INS, PER, TAN, NEA, APP, PAR, NONE or ALL.");
        return;
    }
    if (ctx.view() != nullptr) {
        ctx.view()->set_snap_mask(mask);
    }
    ctx.echo("Object snap modes: " + snap_list(mask));
    done_ = true;
}

namespace {
// An angle in degrees as a system variable shows it: no trailing zeros.
std::string degrees_text(double radians) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.4f", core::to_degrees(radians));
    std::string t(buf);
    while (!t.empty() && t.back() == '0') {
        t.pop_back();
    }
    if (!t.empty() && t.back() == '.') {
        t.pop_back();
    }
    return t;
}
} // namespace

std::string TrackingVarCommand::name() const {
    switch (var_) {
    case Var::PolarAng:
        return "POLARANG";
    case Var::PolarAddAng:
        return "POLARADDANG";
    case Var::PolarMode:
        return "POLARMODE";
    case Var::PolarDist:
        return "POLARDIST";
    case Var::SnapType:
        return "SNAPTYPE";
    case Var::AutoSnap:
        return "AUTOSNAP";
    case Var::TempOverrides:
        return "TEMPOVERRIDES";
    }
    return "POLARANG";
}

std::string TrackingVarCommand::current(CommandContext& ctx) const {
    const TrackingSettings t = ctx.tracking_settings();
    switch (var_) {
    case Var::PolarAng:
        return degrees_text(t.polar_increment);
    case Var::PolarAddAng: {
        std::string list;
        for (const double a : t.additional) {
            list += (list.empty() ? "" : ";") + degrees_text(a);
        }
        return "\"" + list + "\"";
    }
    case Var::PolarMode:
        return std::to_string(t.polarmode());
    case Var::PolarDist:
        return fmt4(t.polar_distance);
    case Var::SnapType:
        return std::to_string(ctx.snap_type());
    case Var::AutoSnap:
        // Marker, tooltips and magnet are always on (1 + 2 + 4 + 32); 8 and 16 are the
        // two tracking modes.
        return std::to_string(39 + (ctx.polar_tracking() ? 8 : 0) + (ctx.object_snap_tracking() ? 16 : 0));
    case Var::TempOverrides:
        return ctx.temp_overrides() ? "1" : "0";
    }
    return {};
}

void TrackingVarCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter new value for " + name() + (var_ == Var::PolarAddAng ? ", or . for none" : "") +
                   " <" + current(ctx) + ">: ");
}

void TrackingVarCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void TrackingVarCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (t.empty()) {
        done_ = true; // Enter keeps the value
        return;
    }
    TrackingSettings settings = ctx.tracking_settings();
    double v = 0.0;
    const auto whole = [&](double lo, double hi) {
        return parse_number(t, v) && v >= lo && v <= hi && v == std::floor(v);
    };
    switch (var_) {
    case Var::PolarAng:
        if (!parse_number(t, v) || !(v > 0.0) || v > 360.0) {
            ctx.echo("Requires an angle greater than 0, up to 360.");
            return;
        }
        settings.polar_increment = core::to_radians(v);
        break;
    case Var::PolarAddAng: {
        std::vector<double> angles;
        if (t != ".") {
            std::string item;
            std::stringstream list(t);
            while (std::getline(list, item, ';')) {
                if (trimmed(item).empty()) {
                    continue;
                }
                double a = 0.0;
                if (!parse_number(trimmed(item), a)) {
                    ctx.echo("Requires angles separated by semicolons, or . for none.");
                    return;
                }
                angles.push_back(core::to_radians(a));
            }
            if (angles.size() > 10) {
                ctx.echo("No more than 10 additional angles.");
                return;
            }
        }
        settings.additional = std::move(angles);
        break;
    }
    case Var::PolarMode:
        if (!whole(0.0, 7.0)) {
            ctx.echo("Requires an integer between 0 and 7.");
            return;
        }
        settings.set_polarmode(static_cast<int>(v));
        break;
    case Var::PolarDist:
        if (!parse_number(t, v) || v < 0.0) {
            ctx.echo("Requires a distance of zero or more.");
            return;
        }
        settings.polar_distance = v;
        break;
    case Var::SnapType:
        if (!whole(0.0, 1.0)) {
            ctx.echo("Requires 0 or 1.");
            return;
        }
        ctx.set_snap_type(static_cast<int>(v));
        break;
    case Var::AutoSnap:
        if (!whole(0.0, 63.0)) {
            ctx.echo("Requires an integer between 0 and 63.");
            return;
        }
        ctx.set_polar_tracking((static_cast<int>(v) & 8) != 0);
        ctx.set_object_snap_tracking((static_cast<int>(v) & 16) != 0);
        break;
    case Var::TempOverrides:
        if (!whole(0.0, 1.0)) {
            ctx.echo("Requires 0 or 1.");
            return;
        }
        ctx.set_temp_overrides(v == 1.0);
        break;
    }
    ctx.set_tracking_settings(settings);
    done_ = true;
}

void OsmodeCommand::start(CommandContext& ctx) {
    const std::uint32_t cur = ctx.view() != nullptr ? ctx.view()->snap_mask() : 0;
    ctx.set_prompt("Enter new value for OSMODE <" + std::to_string(osmode_of(cur)) + ">: ");
}

void OsmodeCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void OsmodeCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (t.empty()) {
        done_ = true;
        return;
    }
    double v = 0.0;
    if (!parse_number(t, v) || v < 0.0 || v > 32767.0 || v != std::floor(v)) {
        ctx.echo("Requires an integer between 0 and 32767.");
        return;
    }
    if (ctx.view() != nullptr) {
        ctx.view()->set_snap_mask(mask_of_osmode(static_cast<int>(v)));
    }
    done_ = true;
}

// ---------------------------------------------------------------------------
// WIPEOUT / FIELD
// ---------------------------------------------------------------------------
void WipeoutCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::First;
    pts_.clear();
    ctx.set_prompt("Specify first point or [Frames/Polyline] <Polyline>: ");
}

void WipeoutCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.set_preview({});
    done_ = true;
}

void WipeoutCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::First:
        if (u == "F" || u == "FRAMES") {
            state_ = State::Frames;
            ctx.set_prompt("Enter mode [ON/OFF/Display but not plot] <ON>: ");
            return;
        }
        if (t.empty() || u == "P" || u == "POLYLINE") {
            state_ = State::PolyPick;
            ctx.set_prompt("Select a closed polyline: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            pts_ = {*p};
            ctx.set_last_point(*p);
            state_ = State::Next;
            ctx.set_preview({PreviewKind::Polyline, pts_});
            ctx.set_prompt("Specify next point: ");
        }
        return;
    case State::Next:
        if (t.empty() || u == "C" || u == "CLOSE") {
            if (pts_.size() < 3) {
                ctx.echo("A wipeout needs at least three points.");
                return;
            }
            core::AddHatchCommand w;
            w.loops = {pts_};
            w.pattern_name = "WIPEOUT";
            w.group = ctx.group_id();
            ctx.submit(std::move(w));
            ctx.set_preview({});
            ctx.echo("Wipeout created.");
            done_ = true;
            return;
        }
        if (u == "U" || u == "UNDO") {
            if (!pts_.empty()) {
                pts_.pop_back();
            }
            if (pts_.empty()) {
                state_ = State::First;
                ctx.set_preview({});
                ctx.set_prompt("Specify first point or [Frames/Polyline] <Polyline>: ");
            } else {
                ctx.set_last_point(pts_.back());
                ctx.set_preview({PreviewKind::Polyline, pts_});
            }
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            pts_.push_back(*p);
            ctx.set_last_point(*p);
            ctx.set_preview({PreviewKind::Polyline, pts_});
            ctx.set_prompt(pts_.size() >= 3 ? "Specify next point or [Close/Undo]: "
                                            : "Specify next point or [Undo]: ");
        }
        return;
    case State::Frames:
        if (u == "OFF") {
            ctx.submit(core::SetWipeoutFramesCommand{false});
        } else if (t.empty() || u == "ON") {
            ctx.submit(core::SetWipeoutFramesCommand{true});
        } else if (u == "D" || u == "DISPLAY" || u == "DISPLAY BUT NOT PLOT") {
            ctx.submit(core::SetWipeoutFramesCommand{true, false});
        } else {
            ctx.echo("Enter ON, OFF or Display but not plot.");
            return;
        }
        done_ = true;
        return;
    case State::PolyPick:
        if (const auto p = read_point(ctx, text)) {
            poly_pick_ = *p;
            state_ = State::PolyErase;
            ctx.set_prompt("Erase polyline? [Yes/No] <No>: ");
        }
        return;
    case State::PolyErase: {
        bool erase = false;
        if (u == "Y" || u == "YES") {
            erase = true;
        } else if (!t.empty() && u != "N" && u != "NO") {
            ctx.echo("Enter Yes or No.");
            return;
        }
        ctx.submit(core::WipeoutFromPolylineCommand{poly_pick_, ctx.pick_radius(), erase, ctx.group_id()});
        done_ = true;
        return;
    }
    }
}

void FieldCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Name;
    if (ctx.view() != nullptr) {
        // The Field window, as AutoCAD opens; the command line only where there is none.
        std::string code;
        const int r = ctx.view()->field_dialog(code);
        if (r == 0 || (r == 1 && code.empty())) {
            done_ = true;
            return;
        }
        if (r == 2) { // the window comes back with the object picked
            state_ = State::Object;
            ctx.set_prompt("Select object: ");
            return;
        }
        if (r == 1) {
            code_ = code;
            state_ = State::Point;
            ctx.set_prompt("Specify start point: ");
            return;
        }
    }
    ctx.set_prompt("Enter field name [Date/Time/Filename/Login]: ");
}

void FieldCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void FieldCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Name:
        if (u == "D" || u == "DATE") {
            code_ = "%<Date>%";
        } else if (u == "T" || u == "TIME") {
            code_ = "%<Time>%";
        } else if (u == "F" || u == "FILENAME") {
            code_ = "%<Filename>%";
        } else if (u == "L" || u == "LOGIN") {
            code_ = "%<Login>%";
        } else {
            ctx.echo("Enter Date, Time, Filename or Login.");
            return;
        }
        state_ = State::Point;
        ctx.set_prompt("Specify start point: ");
        return;
    case State::Object:
        if (const auto p = read_point(ctx, text)) {
            ctx.submit(core::FieldObjectCommand{*p, ctx.pick_radius()});
            done_ = true;
        }
        return;
    case State::Point:
        if (const auto p = read_point(ctx, text)) {
            pos_ = *p;
            ctx.set_last_point(*p);
            state_ = State::Height;
            ctx.set_prompt("Specify text height <" + fmt4(height_) + ">: ");
        }
        return;
    case State::Height:
        if (!t.empty()) {
            double h = 0.0;
            try {
                h = std::stod(t);
            } catch (...) {
                h = 0.0;
            }
            if (h <= 0.0) {
                ctx.echo("Enter a height greater than 0.");
                return;
            }
            height_ = h;
        }
        state_ = State::Rotation;
        ctx.set_prompt("Specify rotation angle <0>: ");
        return;
    case State::Rotation: {
        double deg = 0.0;
        if (!t.empty()) {
            try {
                deg = std::stod(t);
            } catch (...) {
                ctx.echo("Enter an angle in degrees.");
                return;
            }
        }
        core::AddTextCommand tc;
        tc.pos = pos_;
        tc.height = height_;
        tc.rotation = core::to_radians(deg);
        tc.content = code_;
        tc.group = ctx.group_id();
        ctx.submit(std::move(tc));
        ctx.echo("Field placed; it updates on the next regen.");
        done_ = true;
        return;
    }
    }
}

// ---------------------------------------------------------------------------
// PEDIT
// ---------------------------------------------------------------------------
void PeditCommand::prompt_option(CommandContext& ctx) const {
    // AutoCAD offers Close for an open polyline and Open for a closed one (both for several).
    const std::string ends = multiple_ || !closed_ ? "Close/Open" : *closed_ ? "Open" : "Close";
    ctx.set_prompt(multiple_ ? "Enter an option [" + ends + "/Join/Width/Fit/Spline/Decurve/Ltype gen/Reverse/Undo]: "
                             : "Enter an option [" + ends +
                                   "/Join/Width/Edit vertex/Fit/Spline/Decurve/Ltype gen/Reverse/Undo]: ");
}

void PeditCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        if (!ctx.has_selection()) {
            done_ = true;
            return;
        }
        state_ = State::Option;
        prompt_option(ctx);
    }
}

void PeditCommand::prompt_vertex(CommandContext& ctx) const {
    ctx.set_prompt("Enter a vertex editing option [Next/Previous/Break/Insert/Move/Regen/Straighten/Tangent/Width/eXit] "
                   "<N>: ");
}

void PeditCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Select;
    if (mpedit_) {
        input(ctx, "M"); // MPEDIT: Multiple from the start
        return;
    }
    ctx.set_prompt("Select polyline or [Multiple]: ");
}

void PeditCommand::cancel(CommandContext& ctx) {
    if (state_ == State::Vertex || state_ == State::VInsert || state_ == State::VMoveTo || state_ == State::VBreak ||
        state_ == State::VTangent || state_ == State::VWidthStart || state_ == State::VWidthEnd) {
        ctx.submit(core::PeditCommand{pick_, ctx.pick_radius(), 17, {}, {}, 0}); // the X goes
    }
    ctx.set_preview({});
    ctx.echo("*Cancel*");
    done_ = true;
}

void PeditCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    const auto op = [&](std::uint8_t code, core::Vec2 p1 = {}, core::Vec2 p2 = {}) {
        core::PeditCommand c{pick_, ctx.pick_radius(), code, p1, p2, ctx.new_group()};
        c.selection = multiple_;
        ctx.submit(c);
    };
    switch (state_) {
    case State::Select:
        if (u == "M" || u == "MULTIPLE") {
            multiple_ = true;
            state_ = State::MultiSelect;
            if (ctx.has_selection()) {
                state_ = State::Option;
                prompt_option(ctx);
                return;
            }
            select_.begin(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            pick_ = *p;
            ctx.set_last_point(*p);
            closed_.reset();
            if (ctx.input_is_pick() && ctx.hovered_kind() == core::EntityKind::Polyline) {
                closed_ = ctx.hovered_closed();
            } else if (ctx.input_is_pick() && ctx.hovered_kind().has_value()) {
                closed_ = false; // a line or an arc to become a polyline: open
            }
            const bool line_or_arc =
                ctx.hovered_kind() == core::EntityKind::Line || ctx.hovered_kind() == core::EntityKind::Arc;
            if (ctx.input_is_pick() && ctx.hovered_kind().has_value() && !line_or_arc &&
                ctx.hovered_kind() != core::EntityKind::Polyline) {
                ctx.echo("Object selected is not a polyline, line or arc."); // nothing PEDIT edits
                return;
            }
            // PEDITACCEPT 0: a line or arc picked is offered as a polyline first (1: it is one
            // at once). Turned into one, it is a polyline from then on, whatever comes next.
            if (ctx.input_is_pick() && line_or_arc) {
                if (s_peditaccept_ == 0) {
                    state_ = State::Accept;
                    ctx.echo("Object selected is not a polyline");
                    ctx.set_prompt("Do you want to turn it into one? <Y> ");
                    return;
                }
                op(24);
            }
            state_ = State::Option;
            prompt_option(ctx);
        }
        return;
    case State::Accept:
        if (t.empty() || u == "Y" || u == "YES") {
            op(24); // made a polyline now, as AutoCAD does
            state_ = State::Option;
            prompt_option(ctx);
        } else if (u == "N" || u == "NO") {
            state_ = State::Select;
            ctx.set_prompt("Select polyline or [Multiple]: ");
        } else {
            ctx.echo("Enter Y or N.");
        }
        return;
    case State::MultiSelect:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            if (!ctx.has_selection()) {
                done_ = true;
                return;
            }
            state_ = State::Option;
            prompt_option(ctx);
        }
        return;
    case State::LtypeGen:
        if (u == "ON" || u == "OFF" || t.empty()) {
            op(22, {u == "ON" ? 1.0 : 0.0, 0.0});
        } else {
            ctx.echo("Enter ON or OFF.");
            return;
        }
        state_ = State::Option;
        prompt_option(ctx);
        return;
    case State::Fuzz: {
        if (u == "J" || u == "JOINTYPE") {
            state_ = State::Jointype;
            static constexpr const char* kTypes[] = {"Extend", "Add", "Both"};
            ctx.set_prompt(std::string("Enter join type [Extend/Add/Both] <") + kTypes[s_jointype_] + ">: ");
            return;
        }
        double fuzz = 0.0;
        if (!t.empty() && (!parse_number(t, fuzz) || fuzz < 0.0)) {
            ctx.echo("Requires a distance of zero or more.");
            return;
        }
        core::JoinSelectionCommand join{fuzz, ctx.new_group(), true}; // a polyline, as PEDIT makes
        join.jointype = s_jointype_;
        ctx.submit(join);
        state_ = State::Option;
        prompt_option(ctx);
        return;
    }
    case State::Jointype:
        if (u == "E" || u == "EXTEND") {
            s_jointype_ = 0;
        } else if (u == "A" || u == "ADD") {
            s_jointype_ = 1;
        } else if (u == "B" || u == "BOTH") {
            s_jointype_ = 2;
        } else if (!t.empty()) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        state_ = State::Fuzz;
        ctx.set_prompt("Enter fuzz distance or [Jointype] <0.0000>: ");
        return;
    case State::Option:
        if (t.empty() || u == "X" || u == "EXIT") {
            done_ = true;
            return;
        }
        if (u == "C" || u == "CLOSE") {
            op(0);
            closed_ = closed_ ? std::optional<bool>(true) : std::nullopt;
        } else if (u == "O" || u == "OPEN") {
            op(1);
            closed_ = closed_ ? std::optional<bool>(false) : std::nullopt;
        } else if ((u == "J" || u == "JOIN") && multiple_) {
            // The ends within the fuzz distance of each other are joined.
            state_ = State::Fuzz;
            ctx.set_prompt("Enter fuzz distance or [Jointype] <0.0000>: ");
            return;
        } else if (u == "J" || u == "JOIN") {
            join_picks_ = {pick_};
            state_ = State::JoinTargets;
            ctx.set_prompt("Select objects to join: ");
            return;
        } else if (u == "W" || u == "WIDTH") {
            state_ = State::WidthVal;
            ctx.set_prompt("Specify new width for all segments: ");
            return;
        } else if ((u == "E" || u == "EDIT VERTEX" || u == "EDIT") && !multiple_) {
            ctx.submit(core::PeditCommand{pick_, ctx.pick_radius(), 11, {}, {}, 0}); // the X on the first vertex
            state_ = State::Vertex;
            prompt_vertex(ctx);
            return;
        } else if (u == "F" || u == "FIT") {
            op(10);
        } else if (u == "S" || u == "SPLINE") {
            // A spline-fit polyline (SPLINETYPE 5 quadratic, 6 cubic; SPLINESEGS pieces a
            // segment); Decurve takes it back to its vertices.
            op(4, {static_cast<double>(s_splinetype_), static_cast<double>(s_splinesegs_)});
        } else if (u == "D" || u == "DECURVE") {
            op(3);
        } else if (u == "L" || u == "LTYPE GEN" || u == "LTYPE") {
            state_ = State::LtypeGen;
            ctx.set_prompt("Enter polyline linetype generation option [ON/OFF] <Off>: ");
            return;
        } else if (u == "R" || u == "REVERSE") {
            op(2);
        } else if (u == "U" || u == "UNDO") {
            // Multiple: the polylines as they were are the ones selected again.
            ctx.submit(core::UndoLastGroupCommand{ctx.command_group(), multiple_});
        } else {
            ctx.echo(multiple_ ? "Enter Close, Open, Join, Width, Fit, Spline, Decurve, Reverse, Undo or Enter to finish."
                               : "Enter Close, Open, Join, Width, Edit vertex, Fit, Spline, Decurve, Reverse, Undo or Enter to finish.");
        }
        prompt_option(ctx);
        return;
    case State::JoinTargets:
        if (t.empty()) {
            if (join_picks_.size() > 1) {
                core::JoinPickCommand j{join_picks_, ctx.pick_radius(), ctx.new_group()};
                j.polyline = true; // PEDIT joins into a polyline, never one line or arc
                ctx.submit(std::move(j));
            }
            state_ = State::Option;
            prompt_option(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            join_picks_.push_back(*p);
            ctx.set_prompt("Select objects to join: ");
        }
        return;
    case State::Vertex: {
        const auto vop = [&](std::uint8_t code, core::Vec2 p1 = {}, core::Vec2 p2 = {}) {
            ctx.submit(core::PeditCommand{pick_, ctx.pick_radius(), code, p1, p2, ctx.new_group()});
        };
        if (u == "X" || u == "EXIT") {
            vop(17);
            state_ = State::Option;
            prompt_option(ctx);
            return;
        }
        if (t.empty() || u == "N" || u == "NEXT") {
            vop(12);
        } else if (u == "P" || u == "PREVIOUS") {
            vop(13);
        } else if (u == "B" || u == "BREAK" || u == "S" || u == "STRAIGHTEN") {
            straighten_ = u[0] == 'S';
            vop(14); // the vertex the break or straightening starts at
            state_ = State::VBreak;
            ctx.set_prompt("Enter an option [Next/Previous/Go/eXit] <N>: ");
            return;
        } else if (u == "I" || u == "INSERT") {
            state_ = State::VInsert;
            ctx.set_prompt("Specify location for new vertex: ");
            return;
        } else if (u == "M" || u == "MOVE") {
            state_ = State::VMoveTo;
            ctx.set_prompt("Specify new location for marked vertex: ");
            return;
        } else if (u == "W" || u == "WIDTH") {
            state_ = State::VWidthStart;
            ctx.set_prompt("Specify starting width for next segment <0.0000>: ");
            return;
        } else if (u == "T" || u == "TANGENT") {
            state_ = State::VTangent;
            ctx.set_prompt("Specify direction of vertex tangent: ");
            return;
        } else if (u != "R" && u != "REGEN") {
            ctx.echo("Enter Next, Previous, Break, Insert, Move, Regen, Straighten, Tangent, Width or eXit.");
        }
        prompt_vertex(ctx);
        return;
    }
    case State::VBreak:
        if (t.empty() || u == "N" || u == "NEXT") {
            op(12);
        } else if (u == "P" || u == "PREVIOUS") {
            op(13);
        } else if (u == "G" || u == "GO") {
            op(straighten_ ? 16 : 15);
            state_ = State::Vertex;
            prompt_vertex(ctx);
            return;
        } else if (u == "X" || u == "EXIT") {
            op(21);
            state_ = State::Vertex;
            prompt_vertex(ctx);
            return;
        } else {
            ctx.echo("Enter Next, Previous, Go or eXit.");
        }
        ctx.set_prompt("Enter an option [Next/Previous/Go/eXit] <N>: ");
        return;
    case State::VTangent: {
        // A direction: an angle typed, or a point (from the current vertex towards it).
        double deg = 0.0;
        if (t.empty()) {
            state_ = State::Vertex;
            prompt_vertex(ctx);
            return;
        }
        if (t.find(',') == std::string::npos && !ctx.input_is_pick() && parse_number(t, deg)) {
            op(23, {core::to_radians(deg), 0.0});
        } else if (const auto p = read_point(ctx, text)) {
            op(23, {0.0, 1.0}, *p);
        } else {
            return;
        }
        state_ = State::Vertex;
        prompt_vertex(ctx);
        return;
    }
    case State::WidthVal: {
        double w = 0.0;
        if (t.empty()) {
            state_ = State::Option;
            prompt_option(ctx);
            return;
        }
        if (!parse_number(t, w) || w < 0.0) {
            ctx.echo("Requires a width of zero or more.");
            return;
        }
        op(8, {w, 0.0});
        state_ = State::Option;
        prompt_option(ctx);
        return;
    }
    case State::VWidthStart: {
        double w = 0.0;
        if (!t.empty() && (!parse_number(t, w) || w < 0.0)) {
            ctx.echo("Requires a width of zero or more.");
            return;
        }
        vw_start_ = w;
        state_ = State::VWidthEnd;
        ctx.set_prompt("Specify ending width for next segment <" + fmt4(w) + ">: ");
        return;
    }
    case State::VWidthEnd: {
        double w = vw_start_;
        if (!t.empty() && (!parse_number(t, w) || w < 0.0)) {
            ctx.echo("Requires a width of zero or more.");
            return;
        }
        op(20, {}, {vw_start_, w});
        state_ = State::Vertex;
        prompt_vertex(ctx);
        return;
    }
    case State::VInsert:
        if (const auto p = read_point(ctx, text)) {
            op(18, *p);
            state_ = State::Vertex;
            prompt_vertex(ctx);
        }
        return;
    case State::VMoveTo:
        if (const auto p = read_point(ctx, text)) {
            op(19, *p);
            pick_ = *p; // the moved vertex is on the polyline: keep picking there
            state_ = State::Vertex;
            prompt_vertex(ctx);
        }
        return;
    }
}

// ---------------------------------------------------------------------------
// BLOCK / INSERT / WBLOCK / REGEN
// ---------------------------------------------------------------------------
namespace {
void echo_block_names(CommandContext& ctx) {
    const std::vector<std::string> names = ctx.block_names();
    if (names.empty()) {
        ctx.echo("No blocks defined.");
        return;
    }
    std::string line = "Blocks:";
    for (const std::string& n : names) {
        line += " \"" + n + "\"";
    }
    ctx.echo(line);
}
} // namespace

void AttRedefCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Name: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        const std::vector<std::string> names = ctx.block_names();
        const auto it = std::find_if(names.begin(), names.end(), [&](const std::string& n) { return upper(n) == u; });
        if (it == names.end()) {
            ctx.echo("Block \"" + t + "\" does not exist.");
            return;
        }
        name_ = *it;
        ctx.echo("Select objects for new Block...");
        state_ = State::Select;
        ctx.set_prompt("Select objects: ");
        return;
    }
    case State::Select:
        if (t.empty()) {
            if (ctx.selection_count() == 0) {
                ctx.echo("Nothing selected.");
                done_ = true;
                return;
            }
            state_ = State::Base;
            ctx.set_prompt("Specify insertion base point of new Block: ");
            return;
        }
        if (u == "ALL") {
            ctx.submit(core::SelectAllCommand{});
        } else if (const auto p = read_point(ctx, text)) {
            ctx.submit(core::SelectPickCommand{*p, ctx.pick_radius(), true, true});
        }
        ctx.set_prompt("Select objects: ");
        return;
    case State::Base:
        if (const auto p = read_point(ctx, text)) {
            core::DefineBlockCommand c{name_, *p, ctx.group_id()};
            c.attredef = true;
            ctx.submit(std::move(c));
            done_ = true;
        }
        return;
    }
}

void AttSyncCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    const std::vector<std::string> names = ctx.block_names();
    // ?: the blocks with attributes.
    const auto list = [&] {
        int n = 0;
        for (const std::string& b : names) {
            if (!ctx.block_attdefs(b).empty()) {
                ctx.echo("  " + b);
                ++n;
            }
        }
        ctx.echo(n == 0 ? "No block has attributes." : std::to_string(n) + " block(s) with attributes.");
    };
    const auto ask_confirm = [&](const std::string& block) {
        block_ = block;
        state_ = State::Confirm;
        ctx.set_prompt("ATTSYNC block " + block_ + "? [Yes/No] <Yes>: ");
    };
    switch (state_) {
    case State::Option:
        if (t.empty() || u == "S" || u == "SELECT") {
            state_ = State::Select;
            ctx.set_prompt("Select a block: ");
        } else if (u == "N" || u == "NAME") {
            state_ = State::Name;
            ctx.set_prompt("Enter name of block to sync or [?]: ");
        } else if (u == "?") {
            list();
            ctx.set_prompt("Enter an option [?/Name/Select] <Select>: ");
        } else {
            ctx.echo("Invalid option keyword.");
            ctx.set_prompt("Enter an option [?/Name/Select] <Select>: ");
        }
        return;
    case State::Name: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "?") {
            list();
            ctx.set_prompt("Enter name of block to sync or [?]: ");
            return;
        }
        if (t.find_first_of("*?") != std::string::npos) { // every block the wild card names
            ctx.submit(core::AttSyncCommand{t, {}, 0.0, ctx.group_id()});
            done_ = true;
            return;
        }
        const auto it = std::find_if(names.begin(), names.end(), [&](const std::string& n) { return upper(n) == u; });
        if (!names.empty() && it == names.end()) {
            ctx.echo("Block \"" + t + "\" does not exist.");
            return;
        }
        const std::string block = it != names.end() ? *it : t;
        if (!names.empty() && ctx.block_attdefs(block).empty()) {
            ctx.echo("Block \"" + block + "\" has no attributes.");
            ctx.set_prompt("Enter name of block to sync or [?]: ");
            return;
        }
        ask_confirm(block);
        return;
    }
    case State::Select: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        const std::optional<std::string> hovered = ctx.input_is_pick() ? ctx.hovered_block() : std::nullopt;
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        if (hovered) {
            if (ctx.block_attdefs(*hovered).empty()) {
                ctx.echo("Block \"" + *hovered + "\" has no attributes.");
                ctx.set_prompt("Select a block: ");
                return;
            }
            ask_confirm(*hovered);
            return;
        }
        // A point typed (or nothing known under it here): the engine finds the reference.
        ctx.submit(core::AttSyncCommand{"", *p, ctx.pick_radius(), ctx.group_id()});
        done_ = true;
        return;
    }
    case State::Confirm:
        if (t.empty() || u == "Y" || u == "YES") {
            ctx.submit(core::AttSyncCommand{block_, {}, 0.0, ctx.group_id()});
            done_ = true;
        } else if (u == "N" || u == "NO") {
            done_ = true;
        } else {
            ctx.set_prompt("ATTSYNC block " + block_ + "? [Yes/No] <Yes>: ");
        }
        return;
    }
}

void BlockCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Name;
    ctx.set_prompt("Enter block name or [?]: ");
}

void BlockCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void BlockCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Name:
        if (u == "?") {
            echo_block_names(ctx);
            return;
        }
        if (t.empty()) {
            ctx.echo("A block name is required.");
            return;
        }
        name_ = t;
        state_ = State::Base;
        ctx.set_prompt("Specify insertion base point: ");
        return;
    case State::Base:
        if (const auto p = read_point(ctx, text)) {
            base_ = *p;
            ctx.set_last_point(*p);
            state_ = State::Select;
            ctx.set_prompt("Select objects: ");
        }
        return;
    case State::Select:
        if (t.empty()) {
            if (ctx.selection_count() == 0) {
                ctx.echo("Nothing selected.");
                done_ = true;
                return;
            }
            ctx.submit(core::DefineBlockCommand{name_, base_, ctx.group_id()});
            done_ = true;
            return;
        }
        if (u == "ALL") {
            ctx.submit(core::SelectAllCommand{});
            ctx.set_prompt("Select objects: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            ctx.submit(core::SelectPickCommand{*p, ctx.pick_radius(), true, true});
            ctx.set_prompt("Select objects: ");
        }
        return;
    }
}

void InsertCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Name;
    ctx.set_prompt("Enter block name or [?]" + (s_last_.empty() ? std::string() : " <" + s_last_ + ">") + ": ");
}

void InsertCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.set_preview({});
    done_ = true;
}

void InsertCommand::point_prompt(CommandContext& ctx) {
    state_ = State::Point;
    if (!preset_rot_) {
        rot_ = ctx.ucs().angle; // along the UCS until it is turned
    }
    ghost(ctx);
    ctx.set_prompt("Specify insertion point or [Scale/X/Y/Z/Rotate]: ");
}

void InsertCommand::ghost(CommandContext& ctx, bool anchored, bool corner, bool turn) {
    const std::vector<core::Vec2> pairs = ctx.block_preview(name_);
    if (pairs.empty()) {
        ctx.set_preview({});
        return;
    }
    PreviewSpec pv;
    pv.kind = PreviewKind::Outline;
    const double c = std::cos(rot_);
    const double s = std::sin(rot_);
    pv.points.reserve(pairs.size());
    for (const core::Vec2& q : pairs) {
        // At the cursor: the scale and angle so far. Sized by the cursor: at scale 1 (the
        // cursor gives it), turned as asked. Turned by the cursor: scaled, not yet turned.
        const core::Vec2 sc = anchored && !turn ? q : core::Vec2{q.x * sx_, q.y * sy_};
        const double cc = turn ? 1.0 : c;
        const double ss = turn ? 0.0 : s;
        pv.points.push_back({sc.x * cc - sc.y * ss, sc.x * ss + sc.y * cc});
    }
    if (anchored) {
        pv.outline_anchor = pos_;
        pv.outline_corner = corner;
        pv.outline_rotate = turn;
    }
    ctx.set_preview(pv);
}

void InsertCommand::after_point(CommandContext& ctx) {
    if (!preset_scale_) {
        state_ = State::ScaleX;
        ghost(ctx, true, true);
        ctx.set_prompt("Enter X scale factor, specify opposite corner, or [Corner/XYZ] <1>: ");
        return;
    }
    rotation_prompt(ctx);
}

void InsertCommand::rotation_prompt(CommandContext& ctx) {
    if (preset_rot_) {
        ctx.set_preview({});
        // Attributes: every value starts at its default; the ones that are neither
        // Constant nor Preset are asked for, as AutoCAD does with ATTDIA off.
        attdefs_ = ctx.block_attdefs(name_);
        values_.clear();
        for (const core::BlockAttDefInfo& a : attdefs_) {
            values_.push_back(a.def);
        }
        attrib_index_ = 0;
        if (!attdefs_.empty()) {
            ctx.echo("Enter attribute values");
        }
        next_attrib_or_finish(ctx);
        return;
    }
    state_ = State::Rotation;
    ghost(ctx, true, false, true);
    ctx.set_prompt("Specify rotation angle <0>: ");
}

void InsertCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    double v = 0.0;
    // A scale factor typed: a number, not 0.
    const auto factor = [&](double& out) {
        if (t.empty()) {
            return true;
        }
        if (!parse_number(t, v) || v == 0.0) {
            ctx.echo("Enter a non-zero scale factor.");
            return false;
        }
        out = v;
        return true;
    };
    // The opposite corner: the block's X and Y scale from the insertion point.
    const auto corner = [&](core::Vec2 p) {
        const core::Vec2 d = p - pos_;
        if (std::abs(d.x) < 1e-12 || std::abs(d.y) < 1e-12) {
            ctx.echo("The corner is in line with the insertion point: a scale of 0.");
            return false;
        }
        sx_ = d.x;
        sy_ = d.y;
        return true;
    };
    switch (state_) {
    case State::Name:
        if (u == "?") {
            echo_block_names(ctx);
            return;
        }
        if (t.empty() && s_last_.empty()) {
            ctx.echo("A block name is required.");
            return;
        }
        if (const bool pick = t == "~"; pick || u.ends_with(".MUSA") || u.ends_with(".DXF") ||
                                        t.find_first_of("/\\") != std::string::npos) {
            // A drawing: read in as a block named after the file.
            file_ = pick && ctx.view() != nullptr
                        ? ctx.view()->open_file_dialog("Drawings (*.musa *.dxf);;All files (*)")
                        : (pick ? std::string() : t);
            if (file_.empty()) {
                return; // nothing chosen: the name is asked again
            }
            name_ = std::filesystem::path(file_).stem().string();
            const std::vector<std::string> names = ctx.block_names();
            if (std::any_of(names.begin(), names.end(),
                            [&](const std::string& n) { return core::same_table_name(n, name_); })) {
                state_ = State::Redefine;
                ctx.set_prompt("Block \"" + name_ + "\" already exists. Redefine it? [Yes/No] <N>: ");
                return;
            }
            ctx.submit(core::LoadBlockFileCommand{file_, name_, false});
            point_prompt(ctx);
            return;
        }
        name_ = t.empty() ? s_last_ : t;
        {
            bool known = false;
            for (const std::string& n : ctx.block_names()) {
                if (!known && core::same_table_name(n, name_)) {
                    name_ = n; // the block's own spelling: names are compared without case
                    known = true;
                }
            }
            if (!known) {
                ctx.echo("Block \"" + name_ + "\" not found.");
                return;
            }
        }
        point_prompt(ctx);
        return;
    case State::Redefine:
        if (!u.empty() && u != "Y" && u != "YES" && u != "N" && u != "NO") {
            ctx.echo("Enter Yes or No.");
            return;
        }
        ctx.submit(core::LoadBlockFileCommand{file_, name_, u == "Y" || u == "YES"});
        point_prompt(ctx);
        return;
    case State::Point:
        if (u == "S" || u == "SCALE") {
            state_ = State::PresetScale;
            ctx.set_prompt("Specify scale factor for XYZ axes <1>: ");
            return;
        }
        if (u == "X" || u == "Y" || u == "Z") {
            state_ = u == "X" ? State::PresetX : u == "Y" ? State::PresetY : State::PresetZ;
            ctx.set_prompt("Specify " + u + " scale factor <1>: ");
            return;
        }
        if (u == "R" || u == "ROTATE") {
            state_ = State::PresetRot;
            ctx.set_prompt("Specify rotation angle <0>: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            pos_ = *p;
            ctx.set_last_point(*p);
            after_point(ctx);
        }
        return;
    case State::PresetScale:
    case State::PresetX:
    case State::PresetY:
    case State::PresetZ: {
        double f = 1.0;
        if (!factor(f)) {
            return;
        }
        if (state_ == State::PresetScale || state_ == State::PresetX) {
            sx_ = f;
        }
        if (state_ == State::PresetScale || state_ == State::PresetY) {
            sy_ = f;
        }
        preset_scale_ = preset_scale_ || state_ != State::PresetZ; // Z: a 2D block keeps its own
        point_prompt(ctx);
        return;
    }
    case State::PresetRot: {
        double deg = 0.0;
        if (!t.empty() && !parse_number(t, deg)) {
            ctx.echo("Enter an angle in degrees.");
            return;
        }
        rot_ = typed_direction(ctx, deg);
        preset_rot_ = true;
        point_prompt(ctx);
        return;
    }
    case State::ScaleX:
        if (u == "C" || u == "CORNER") {
            state_ = State::Corner;
            ctx.set_prompt("Specify opposite corner: ");
            return;
        }
        if (u == "XYZ") {
            state_ = State::XyzX;
            ghost(ctx, true, false);
            ctx.set_prompt("Specify X scale factor or [Corner] <1>: ");
            return;
        }
        if (!t.empty() && !parse_number(t, v)) {
            if (const auto p = read_point(ctx, text)) {
                if (corner(*p)) {
                    rotation_prompt(ctx);
                }
            }
            return;
        }
        if (!factor(sx_)) {
            return;
        }
        sy_ = sx_;
        state_ = State::ScaleY;
        ctx.set_preview({});
        ctx.set_prompt("Enter Y scale factor <use X scale factor>: ");
        return;
    case State::Corner:
        if (const auto p = read_point(ctx, text)) {
            if (corner(*p)) {
                rotation_prompt(ctx);
            }
        }
        return;
    case State::XyzX:
        if (u == "C" || u == "CORNER") {
            state_ = State::Corner;
            ghost(ctx, true, true);
            ctx.set_prompt("Specify opposite corner: ");
            return;
        }
        if (!t.empty() && !parse_number(t, v)) {
            if (const auto p = read_point(ctx, text)) {
                sx_ = core::distance(pos_, *p); // dragged: the distance is the factor
                sy_ = sx_;
                state_ = State::XyzY;
                ctx.set_preview({});
                ctx.set_prompt("Specify Y scale factor or <use X scale factor>: ");
            }
            return;
        }
        if (!factor(sx_)) {
            return;
        }
        sy_ = sx_;
        state_ = State::XyzY;
        ctx.set_preview({});
        ctx.set_prompt("Specify Y scale factor or <use X scale factor>: ");
        return;
    case State::XyzY:
        if (!factor(sy_)) {
            return;
        }
        state_ = State::XyzZ;
        ctx.set_prompt("Specify Z scale factor or <use X scale factor>: ");
        return;
    case State::XyzZ: {
        double z = 1.0;
        if (!factor(z)) {
            return; // Z: taken and left, a 2D block has no depth
        }
        rotation_prompt(ctx);
        return;
    }
    case State::ScaleY:
        if (!factor(sy_)) {
            return;
        }
        rotation_prompt(ctx);
        return;
    case State::Rotation: {
        double deg = 0.0;
        if (!t.empty() && !parse_number(t, deg)) {
            if (const auto p = read_point(ctx, text)) {
                rot_ = std::atan2(p->y - pos_.y, p->x - pos_.x); // the angle shown
                preset_rot_ = true;
                rotation_prompt(ctx);
            }
            return;
        }
        rot_ = typed_direction(ctx, deg);
        preset_rot_ = true;
        rotation_prompt(ctx);
        return;
    }
    case State::Attrib:
        if (!t.empty()) {
            values_[attrib_index_] = t;
        }
        ++attrib_index_;
        next_attrib_or_finish(ctx);
        return;
    }
}

void InsertCommand::next_attrib_or_finish(CommandContext& ctx) {
    while (attrib_index_ < attdefs_.size()) {
        const core::BlockAttDefInfo& a = attdefs_[attrib_index_];
        if ((a.flags & (core::kAttConstant | core::kAttPreset)) == 0) {
            state_ = State::Attrib;
            const std::string label = a.prompt.empty() ? a.tag : a.prompt;
            ctx.set_prompt(label + (a.def.empty() ? ": " : " <" + a.def + ">: "));
            return;
        }
        ++attrib_index_;
    }
    s_last_ = name_;
    ctx.submit(core::InsertBlockCommand{name_, pos_, sx_, sy_, rot_, ctx.group_id(), values_});
    done_ = true;
}

// ---------------------------------------------------------------------------
// ATTDEF / ATTDISP / ATTEDIT
// ---------------------------------------------------------------------------
void AttdefCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Modes;
    flags_ = 0;
    height_ = s_height_;
    prompt_modes(ctx);
}

void AttdefCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void AttdefCommand::prompt_modes(CommandContext& ctx) {
    const auto yn = [this](std::uint8_t bit) { return (flags_ & bit) != 0 ? "Y" : "N"; };
    ctx.echo(std::string("Current attribute modes: Invisible=") + yn(core::kAttInvisible) +
             " Constant=" + yn(core::kAttConstant) + " Verify=" + yn(core::kAttVerify) +
             " Preset=" + yn(core::kAttPreset));
    ctx.set_prompt("Enter an option to change [Invisible/Constant/Verify/Preset] <done>: ");
}

void AttdefCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Modes:
        if (u == "I" || u == "INVISIBLE") {
            flags_ ^= core::kAttInvisible;
        } else if (u == "C" || u == "CONSTANT") {
            flags_ ^= core::kAttConstant;
        } else if (u == "V" || u == "VERIFY") {
            flags_ ^= core::kAttVerify;
        } else if (u == "P" || u == "PRESET") {
            flags_ ^= core::kAttPreset;
        } else if (t.empty()) {
            state_ = State::Tag;
            ctx.set_prompt("Enter attribute tag name: ");
            return;
        } else {
            ctx.echo("Enter Invisible, Constant, Verify, Preset, or press Enter.");
            return;
        }
        prompt_modes(ctx);
        return;
    case State::Tag:
        if (t.empty() || t.find(' ') != std::string::npos) {
            ctx.echo("A tag is required and cannot contain spaces.");
            return;
        }
        tag_ = u; // tags are upper-case, as in AutoCAD
        state_ = State::Prompt;
        ctx.set_prompt("Enter attribute prompt: ");
        return;
    case State::Prompt:
        prompt_ = t;
        state_ = State::Default;
        ctx.set_prompt((flags_ & core::kAttConstant) != 0 ? "Enter attribute value: "
                                                          : "Enter default attribute value: ");
        return;
    case State::Default:
        default_ = t;
        state_ = State::Point;
        ctx.set_prompt("Specify start point: ");
        return;
    case State::Point:
        if (const auto p = read_point(ctx, text)) {
            pos_ = *p;
            ctx.set_last_point(*p);
            state_ = State::Height;
            ctx.set_prompt("Specify height <" + fmt4(height_) + ">: ");
        }
        return;
    case State::Height: {
        if (!t.empty()) {
            double h = 0.0;
            if (!parse_number(t, h) || h <= 0.0) {
                ctx.echo("Enter a height greater than 0.");
                return;
            }
            height_ = h;
        }
        state_ = State::Rotation;
        ctx.set_prompt("Specify rotation angle of text <0>: ");
        return;
    }
    case State::Rotation: {
        double deg = 0.0;
        if (!t.empty() && !parse_number(t, deg)) {
            ctx.echo("Enter an angle in degrees.");
            return;
        }
        s_height_ = height_;
        std::string style_name;
        const std::vector<core::TextStyle> styles = ctx.text_styles();
        const std::uint16_t cur = ctx.current_text_style();
        if (cur > 0 && cur < styles.size()) {
            style_name = styles[cur].name;
        }
        core::AddAttDefCommand c;
        c.text.pos = pos_;
        c.text.height = height_;
        c.text.rotation = typed_direction(ctx, deg);
        c.text.content = tag_;
        c.text.style = style_name;
        c.prompt = prompt_;
        c.def = default_;
        c.flags = flags_;
        c.group = ctx.group_id();
        ctx.submit(std::move(c));
        done_ = true;
        return;
    }
    }
}

void RefeditCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Select reference: ");
}

void RefeditCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void RefeditCommand::input(CommandContext& ctx, const std::string& text) {
    if (const auto p = read_point(ctx, text)) {
        ctx.submit(core::RefEditCommand{*p, ctx.pick_radius(), ctx.group_id()});
        done_ = true;
    }
}

void RefsetCommand::start(CommandContext& ctx) {
    state_ = State::Option;
    ctx.set_prompt("Enter an option [Add/Remove] <Add>: ");
}

void RefsetCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void RefsetCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Option:
        if (u == "R" || u == "REMOVE") {
            add_ = false;
        } else if (!(t.empty() || u == "A" || u == "ADD")) {
            ctx.echo("Enter Add or Remove.");
            return;
        }
        state_ = State::Select;
        ctx.set_prompt("Select objects: ");
        return;
    case State::Select:
        if (t.empty()) {
            if (ctx.selection_count() == 0) {
                ctx.echo("Nothing selected.");
                done_ = true;
                return;
            }
            ctx.submit(core::RefSetCommand{add_, ctx.group_id()});
            done_ = true;
            return;
        }
        if (u == "ALL") {
            ctx.submit(core::SelectAllCommand{});
            ctx.set_prompt("Select objects: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            ctx.submit(core::SelectPickCommand{*p, ctx.pick_radius(), true, true});
            ctx.set_prompt("Select objects: ");
        }
        return;
    }
}

void RefcloseCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter option [Save/Discard reference changes] <Save>: ");
}

void RefcloseCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void RefcloseCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    bool save = true;
    if (u == "D" || u == "DISCARD") {
        save = false;
    } else if (!(u.empty() || u == "S" || u == "SAVE")) {
        ctx.echo("Enter Save or Discard.");
        return;
    }
    ctx.submit(core::RefCloseCommand{save, ctx.group_id()});
    done_ = true;
}

void ImageAttachCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::File;
    ctx.set_prompt("Enter image file name (~ for the file dialog): ");
}

void ImageAttachCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.set_preview({});
    done_ = true;
}

void ImageAttachCommand::read_base(CommandContext& ctx) {
    base_.reset();
    std::ifstream in(path_, std::ios::binary);
    if (!in) {
        return;
    }
    std::vector<std::uint8_t> head(512 * 1024);
    in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<std::size_t>(std::max<std::streamsize>(in.gcount(), 0)));
    if (const auto px = core::image_pixel_size(head); px && (*px)[0] > 0 && (*px)[1] > 0) {
        base_ = core::image_base_size((*px)[0], (*px)[1], core::image_resolution(head), ctx.units().insunits);
    }
}

void ImageAttachCommand::frame(CommandContext& ctx, bool anchored, bool turn) {
    if (!base_) {
        ctx.set_preview({});
        return;
    }
    // At the cursor: its size so far. Sized by the cursor: at scale 1, the cursor's distance
    // the factor. Turned by the cursor: at its scale.
    const double s = anchored && !turn ? 1.0 : scale_;
    const double w = base_->x * s;
    const double h = base_->y * s;
    PreviewSpec pv;
    pv.kind = PreviewKind::Outline;
    pv.points = {{0, 0}, {w, 0}, {w, 0}, {w, h}, {w, h}, {0, h}, {0, h}, {0, 0}, {0, 0}, {w, h}, {w, 0}, {0, h}};
    if (anchored) {
        pv.outline_anchor = pos_;
        pv.outline_rotate = turn;
    }
    ctx.set_preview(pv);
}

void ImageAttachCommand::ask_embed(CommandContext& ctx) {
    state_ = State::Embed;
    ctx.set_prompt("Keep a copy of the image inside the drawing? [Yes/No] <No>: ");
}

void ImageAttachCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::File:
        if (t == "~" || t.empty()) {
            path_ = ctx.view() != nullptr ? ctx.view()->image_file_dialog() : std::string();
            if (path_.empty()) {
                if (t.empty()) {
                    ctx.echo("A file name is required (~ opens the file dialog).");
                    return;
                }
                ctx.echo("*Cancel*");
                done_ = true;
                return;
            }
        } else {
            path_ = t;
        }
        read_base(ctx);
        ask_embed(ctx);
        return;
    case State::Embed:
        if (u == "Y" || u == "YES") {
            embed_ = true;
        } else if (!(t.empty() || u == "N" || u == "NO")) {
            ctx.echo("Enter Yes or No.");
            return;
        }
        state_ = State::Point;
        frame(ctx);
        ctx.set_prompt("Specify insertion point <0,0>: ");
        return;
    case State::Point:
        if (t.empty()) {
            pos_ = {0.0, 0.0};
        } else if (const auto p = read_point(ctx, text)) {
            pos_ = *p;
        } else {
            return;
        }
        ctx.set_last_point(pos_);
        if (base_) {
            // AutoCAD's -IMAGEATTACH says the size at scale 1, in the drawing's unit.
            char buf[160];
            std::snprintf(buf, sizeof(buf), "Base image size: Width: %f, Height: %f, %s", base_->x, base_->y,
                          core::units::insunits_name(ctx.units().insunits));
            ctx.echo(buf);
        }
        state_ = State::Scale;
        frame(ctx, true);
        ctx.set_prompt("Specify scale factor <1>: ");
        return;
    case State::Scale: {
        if (!t.empty()) {
            double v = 0.0;
            if (parse_number(t, v)) {
                if (v <= 0.0) {
                    ctx.echo("Enter a scale factor greater than 0.");
                    return;
                }
                scale_ = v;
            } else if (const auto p = read_point(ctx, text)) {
                const double d = core::distance(pos_, *p); // dragged: the distance is the factor
                if (d <= 0.0) {
                    ctx.echo("Enter a scale factor greater than 0.");
                    return;
                }
                scale_ = d;
            } else {
                return;
            }
        }
        state_ = State::Rotation;
        frame(ctx, true, true);
        ctx.set_prompt("Specify rotation angle <0>: ");
        return;
    }
    case State::Rotation: {
        double rad = ctx.ucs().angle;
        if (!t.empty()) {
            double deg = 0.0;
            if (parse_number(t, deg)) {
                rad = typed_direction(ctx, deg);
            } else if (const auto p = read_point(ctx, text)) {
                rad = std::atan2(p->y - pos_.y, p->x - pos_.x); // the angle shown
            } else {
                return;
            }
        }
        ctx.set_preview({});
        ctx.submit(core::AttachImageCommand{path_, embed_, pos_, scale_, rad, ctx.group_id()});
        done_ = true;
        return;
    }
    }
}

void ImageClipCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Pick;
    ctx.set_prompt("Select image to clip: ");
}

void XclipUiCommand::start(CommandContext& ctx) {
    if (ctx.has_selection()) {
        selected(ctx);
        return;
    }
    select_.begin(ctx, "Select objects: ");
}

void XclipUiCommand::selection_gesture(CommandContext& ctx) {
    if (state_ == State::Select && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        selected(ctx);
    }
}

void XclipUiCommand::selected(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    state_ = State::Option;
    ctx.set_prompt("Enter clipping option [ON/OFF/Delete/generate Polyline/New boundary] <New>: ");
}

void XclipUiCommand::cancel(CommandContext& ctx) {
    ctx.set_preview({});
    ctx.echo("*Cancel*");
    done_ = true;
}

void XclipUiCommand::send(CommandContext& ctx, core::XclipCommand c) {
    ctx.set_preview({});
    c.group = ctx.group_id();
    ctx.submit(std::move(c));
    done_ = true;
}

void XclipUiCommand::input(CommandContext& ctx, const std::string& text) {
    using Op = core::XclipCommand::Op;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    core::XclipCommand c;
    switch (state_) {
    case State::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            selected(ctx);
        }
        return;
    case State::Option:
        if (t.empty() || u == "N" || u == "NEW" || u == "NEW BOUNDARY") {
            state_ = State::Shape;
            ctx.set_prompt("Specify clipping boundary [Select polyline/Polygonal/Rectangular] <Rectangular>: ");
            return;
        }
        if (u == "ON") {
            c.op = Op::On;
        } else if (u == "OFF") {
            c.op = Op::Off;
        } else if (u == "D" || u == "DELETE") {
            c.op = Op::Delete;
        } else if (u == "P" || u == "POLYLINE" || u == "GENERATE POLYLINE") {
            c.op = Op::Polyline;
        } else {
            ctx.echo("Enter ON, OFF, Delete, Polyline or New.");
            return;
        }
        send(ctx, std::move(c));
        return;
    case State::Shape:
        if (u == "S" || u == "SELECT" || u == "SELECT POLYLINE") {
            state_ = State::Pick;
            ctx.set_prompt("Select polyline: ");
        } else if (u == "P" || u == "POLYGONAL") {
            state_ = State::PolyFirst;
            ctx.set_prompt("Specify first point: ");
        } else if (t.empty() || u == "R" || u == "RECTANGULAR") {
            state_ = State::First;
            ctx.set_prompt("Specify first corner: ");
        } else {
            ctx.echo("Enter Select, Polygonal or Rectangular.");
        }
        return;
    case State::Pick:
        if (const auto p = read_point(ctx, text)) {
            c.op = Op::FromPolyline;
            c.pick = *p;
            c.pick_radius = ctx.pick_radius();
            send(ctx, std::move(c));
        }
        return;
    case State::First:
        if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            ctx.set_last_point(*p);
            state_ = State::Second;
            ctx.set_preview({PreviewKind::Rectangle, {first_}});
            ctx.set_prompt("Specify opposite corner: ");
        }
        return;
    case State::Second:
        if (const auto p = read_point(ctx, text)) {
            c.boundary = {first_, {p->x, first_.y}, *p, {first_.x, p->y}};
            send(ctx, std::move(c));
        }
        return;
    case State::PolyFirst:
        if (const auto p = read_point(ctx, text)) {
            poly_ = {*p};
            ctx.set_last_point(*p);
            state_ = State::PolyNext;
            ctx.set_preview({PreviewKind::Polyline, poly_});
            ctx.set_prompt("Specify next point or [Undo]: ");
        }
        return;
    case State::PolyNext:
        if (t.empty() || u == "C" || u == "CLOSE") {
            if (poly_.size() < 3) {
                ctx.echo("A polygonal boundary needs at least three points.");
                return;
            }
            c.boundary = poly_;
            send(ctx, std::move(c));
            return;
        }
        if (u == "U" || u == "UNDO") {
            poly_.pop_back();
            if (poly_.empty()) {
                state_ = State::PolyFirst;
                ctx.set_preview({});
                ctx.set_prompt("Specify first point: ");
                return;
            }
        } else if (const auto p = read_point(ctx, text)) {
            poly_.push_back(*p);
        } else {
            return;
        }
        ctx.set_last_point(poly_.back());
        ctx.set_preview({PreviewKind::Polyline, poly_});
        ctx.set_prompt(poly_.size() >= 3 ? "Specify next point or [Undo/Close] <Close>: "
                                         : "Specify next point or [Undo]: ");
        return;
    }
}

void ImageClipCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void ImageClipCommand::input(CommandContext& ctx, const std::string& text) {
    using Mode = core::SetImageClipCommand::Mode;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Pick:
        if (const auto p = read_point(ctx, text)) {
            pick_ = *p;
            state_ = State::Option;
            ctx.set_prompt("Enter image clipping option [ON/OFF/Delete/New boundary] <New>: ");
        }
        return;
    case State::Option: {
        std::optional<Mode> mode;
        if (u == "ON") {
            mode = Mode::On;
        } else if (u == "OFF") {
            mode = Mode::Off;
        } else if (u == "D" || u == "DELETE") {
            mode = Mode::Delete;
        } else if (t.empty() || u == "N" || u == "NEW" || u == "NEW BOUNDARY") {
            state_ = State::Shape;
            ctx.set_prompt("Enter clipping type [Polygonal/Rectangular] <Rectangular>: ");
            return;
        } else {
            ctx.echo("Enter ON, OFF, Delete or New.");
            return;
        }
        ctx.submit(core::SetImageClipCommand{pick_, ctx.pick_radius(), *mode, {}, {}, ctx.group_id()});
        done_ = true;
        return;
    }
    case State::Shape:
        if (u == "P" || u == "POLYGONAL") {
            poly_.clear();
            state_ = State::PolyFirst;
            ctx.set_prompt("Specify first point: ");
            return;
        }
        if (!(t.empty() || u == "R" || u == "RECTANGULAR")) {
            ctx.echo("Enter Polygonal or Rectangular.");
            return;
        }
        state_ = State::First;
        ctx.set_prompt("Specify first corner point: ");
        return;
    case State::First:
        if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            ctx.set_last_point(*p);
            state_ = State::Second;
            ctx.set_preview({PreviewKind::Rectangle, {first_}});
            ctx.set_prompt("Specify opposite corner point: ");
        }
        return;
    case State::Second:
        if (const auto p = read_point(ctx, text)) {
            ctx.set_preview({});
            ctx.submit(core::SetImageClipCommand{pick_, ctx.pick_radius(), Mode::NewRect, first_, *p,
                                                 ctx.group_id()});
            done_ = true;
        }
        return;
    case State::PolyFirst:
        if (const auto p = read_point(ctx, text)) {
            poly_ = {*p};
            ctx.set_last_point(*p);
            state_ = State::PolyNext;
            ctx.set_preview({PreviewKind::Polyline, poly_});
            ctx.set_prompt("Specify next point: ");
        }
        return;
    case State::PolyNext:
        if (t.empty() || u == "C" || u == "CLOSE") {
            if (poly_.size() < 3) {
                ctx.echo("A polygonal boundary needs at least three points.");
                return;
            }
            ctx.set_preview({});
            ctx.submit(core::SetImagePolyClipCommand{pick_, ctx.pick_radius(), poly_, ctx.group_id()});
            done_ = true;
            return;
        }
        if (u == "U" || u == "UNDO") {
            if (!poly_.empty()) {
                poly_.pop_back();
            }
            if (poly_.empty()) {
                state_ = State::PolyFirst;
                ctx.set_preview({});
                ctx.set_prompt("Specify first point: ");
            } else {
                ctx.set_last_point(poly_.back());
                ctx.set_preview({PreviewKind::Polyline, poly_});
            }
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            poly_.push_back(*p);
            ctx.set_last_point(*p);
            ctx.set_preview({PreviewKind::Polyline, poly_});
            ctx.set_prompt(poly_.size() >= 3 ? "Specify next point or [Undo/Close] <Close>: "
                                             : "Specify next point or [Undo]: ");
        }
        return;
    }
}

namespace {
constexpr const char* kAciNames[8] = {"", "RED", "YELLOW", "GREEN", "CYAN", "BLUE", "MAGENTA", "WHITE"};
constexpr const char* kLinetypeNames[4] = {"Continuous", "Dashed", "Center", "Hidden"};
constexpr const char* kLinetypeDescriptions[4] = {"Solid line", "Dashed __ __ __ __", "Center ____ _ ____ _",
                                                  "Hidden __ __ __ __ (shorter)"};
/// The linetype a name means at a prompt (any case): one loaded by that name, else a
/// built-in one.
std::optional<core::Linetype> linetype_named(const CommandContext& ctx, const std::string& name) {
    const std::string u = upper(name);
    const std::vector<core::LinetypeDef> loaded = ctx.linetypes();
    for (std::size_t i = 0; i < loaded.size(); ++i) {
        if (upper(loaded[i].name) == u) {
            return static_cast<core::Linetype>(core::kFirstLoadedLinetype + i);
        }
    }
    for (int i = 0; i < 4; ++i) {
        if (upper(kLinetypeNames[i]) == u) {
            return static_cast<core::Linetype>(i);
        }
    }
    return std::nullopt;
}
/// A linetype's name as the prompts show it.
std::string linetype_label(const CommandContext& ctx, core::Linetype lt) {
    const auto v = static_cast<std::size_t>(lt);
    if (v < core::kFirstLoadedLinetype) {
        return kLinetypeNames[v];
    }
    const std::vector<core::LinetypeDef> loaded = ctx.linetypes();
    return v - core::kFirstLoadedLinetype < loaded.size() ? loaded[v - core::kFirstLoadedLinetype].name
                                                          : std::string("Continuous");
}
/// Every loaded linetype's name, the built-in ones first: `a, b, c` or (`or_last`) `a, b or c`.
std::string loaded_linetypes_text(const CommandContext& ctx, bool or_last = false) {
    std::vector<std::string> names(std::begin(kLinetypeNames), std::end(kLinetypeNames));
    for (const core::LinetypeDef& d : ctx.linetypes()) {
        names.push_back(d.name);
    }
    std::string out;
    for (std::size_t i = 0; i < names.size(); ++i) {
        out += (i == 0 ? "" : (or_last && i + 1 == names.size()) ? " or " : ", ") + names[i];
    }
    return out;
}
/// AutoCAD's wild cards in a name list: `*` any run, `?` any one; names separated by commas.
bool names_match(const std::string& list, const std::string& name) {
    const std::string n = upper(name);
    std::size_t at = 0;
    while (at <= list.size()) {
        std::size_t comma = list.find(',', at);
        if (comma == std::string::npos) {
            comma = list.size();
        }
        const std::string pat = upper(trimmed(list.substr(at, comma - at)));
        // Wild-card match, backtracking on the last `*`.
        std::size_t p = 0;
        std::size_t t = 0;
        std::size_t star = std::string::npos;
        std::size_t mark = 0;
        bool ok = true;
        while (t < n.size()) {
            if (p < pat.size() && (pat[p] == '?' || pat[p] == n[t])) {
                ++p;
                ++t;
            } else if (p < pat.size() && pat[p] == '*') {
                star = p++;
                mark = t;
            } else if (star != std::string::npos) {
                p = star + 1;
                t = ++mark;
            } else {
                ok = false;
                break;
            }
        }
        while (ok && p < pat.size() && pat[p] == '*') {
            ++p;
        }
        if (ok && p == pat.size() && !pat.empty()) {
            return true;
        }
        at = comma + 1;
    }
    return false;
}
/// Can the command open a file window? A script types the name at the prompt instead.
bool has_file_window(CommandContext& ctx) {
    ScriptHost* host = ctx.view() != nullptr ? ctx.view()->script_host() : nullptr;
    return ctx.view() != nullptr && (host == nullptr || !host->scripted());
}
/// A file name typed at a prompt.
std::string typed_file(CommandContext& ctx, const std::string& name) {
    ScriptHost* host = ctx.view() != nullptr ? ctx.view()->script_host() : nullptr;
    return host != nullptr && host->scripted() ? host->script_path(name) : name;
}

/// The linetypes of a .lin file: a path, or a name found in the drawing's folder or the
/// support folder. Empty when there is none.
std::vector<core::LinetypeDef> read_lin_file(const CommandContext& ctx, const std::string& name) {
    std::vector<std::filesystem::path> tries{std::filesystem::path(name)};
    for (const std::string& dir : ctx.support_paths()) {
        tries.push_back(std::filesystem::path(dir) / name);
    }
    for (const std::filesystem::path& p : tries) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(p, ec)) {
            continue;
        }
        std::ifstream f(p, std::ios::binary);
        std::ostringstream text;
        text << f.rdbuf();
        return core::parse_lin(text.str());
    }
    return {};
}
/// A colour as AutoCAD names it: BYLAYER, a colour name for 1..7, else r,g,b.
std::string color_text(const core::EntityProps& p) {
    if (p.color_by_block()) {
        return "BYBLOCK";
    }
    if (p.color_by_layer()) {
        return "BYLAYER";
    }
    for (long i = 1; i <= 7; ++i) {
        if (core::io::dxf_aci_to_rgb(i) == p.color) {
            return kAciNames[i];
        }
    }
    return std::to_string(p.color.r) + "," + std::to_string(p.color.g) + "," + std::to_string(p.color.b);
}
std::string lineweight_text(const core::EntityProps& p) {
    if (p.lineweight_by_block()) {
        return "BYBLOCK";
    }
    if (p.lineweight_by_layer()) {
        return "BYLAYER";
    }
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.2f mm", p.lineweight / 100.0);
    return buf;
}
/// AutoCAD's lineweights (1/100 mm): a typed one goes to the nearest of them.
constexpr int kStdLineweights[] = {0, 5, 9, 13, 15, 18, 20, 25, 30, 35, 40, 50, 53, 60, 70, 80, 90, 100, 106, 120, 140, 158, 200, 211};
int nearest_lineweight(double hundredths) {
    int best = 0;
    for (const int w : kStdLineweights) {
        if (std::abs(w - hundredths) < std::abs(best - hundredths)) {
            best = w;
        }
    }
    return best;
}
} // namespace

void CurrentPropCommand::start(CommandContext& ctx) {
    if (dialog_ && ctx.view() != nullptr) {
        core::EntityProps p = ctx.current_props();
        int r = -1;
        if (kind_ == Kind::Color) {
            bool by_layer = p.color_by_layer();
            core::Rgb c = p.color;
            r = ctx.view()->select_color_dialog(by_layer, c);
            if (r == 1) {
                p.set_color_by_layer(by_layer);
                p.color = c;
            }
        } else if (kind_ == Kind::Lineweight) {
            bool by_layer = p.lineweight_by_layer();
            std::uint8_t lw = p.lineweight;
            r = ctx.view()->lineweight_dialog(by_layer, lw);
            if (r == 1) {
                p.set_lineweight_by_layer(by_layer);
                p.lineweight = lw;
            }
        } else {
            r = ctx.view()->linetype_manager() ? 0 : -1;
        }
        if (r >= 0) {
            if (r == 1) {
                set(ctx, p);
            }
            done_ = true;
            return;
        }
    }
    ask(ctx);
}

void CurrentPropCommand::ask(CommandContext& ctx) {
    const core::EntityProps p = ctx.current_props();
    switch (kind_) {
    case Kind::Color:
        step_ = Step::Value;
        if (name_ == "CECOLOR") {
            ctx.set_prompt("Enter new value for CECOLOR <\"" + color_text(p) + "\">: ");
        } else {
            ctx.set_prompt("Enter default object color [Truecolor/COlorbook] <" + color_text(p) + ">: ");
        }
        return;
    case Kind::Lineweight:
        step_ = Step::Value;
        if (name_ == "CELWEIGHT") {
            ctx.set_prompt("Enter new value for CELWEIGHT <" +
                           std::to_string(p.lineweight_by_block() ? -2
                                          : p.lineweight_by_layer() ? -1
                                                                    : static_cast<int>(p.lineweight)) +
                           ">: ");
        } else {
            ctx.echo("Current lineweight: " + lineweight_text(p));
            ctx.set_prompt("Enter default lineweight for new objects or [?]: ");
        }
        return;
    case Kind::Transparency: {
        step_ = Step::Value;
        const std::string now = p.transparency == core::EntityProps::kTransparencyByBlock ? "ByBlock"
                                : p.transparency <= 90 ? std::to_string(p.transparency)
                                                       : "ByLayer";
        ctx.set_prompt("Enter new value for CETRANSPARENCY <\"" + now + "\">: ");
        return;
    }
    case Kind::Linetype:
        if (name_ == "CELTYPE") {
            step_ = Step::LtSet;
            ctx.set_prompt(std::string("Enter new value for CELTYPE <\"") +
                           (p.linetype_by_block()   ? std::string("BYBLOCK")
                            : p.linetype_by_layer() ? std::string("BYLAYER")
                                                    : linetype_label(ctx, p.linetype)) +
                           "\">: ");
        } else {
            step_ = Step::LtOption;
            ctx.set_prompt("Enter an option [?/Create/Load/Set]: ");
        }
        return;
    }
}

void CurrentPropCommand::set(CommandContext& ctx, const core::EntityProps& p) {
    ctx.submit(core::SetCurrentPropsCommand{p});
}

void CurrentPropCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    std::string u = upper(t);
    if (u.size() >= 2 && u.front() == '"' && u.back() == '"') {
        u = u.substr(1, u.size() - 2); // CECOLOR "RED" as the prompt shows it
    }
    core::EntityProps p = ctx.current_props();
    switch (step_) {
    case Step::Value:
        if (kind_ == Kind::Transparency) {
            // ByLayer, ByBlock or 0 to 90 percent: the transparency new objects take.
            if (t.empty()) {
                done_ = true;
                return;
            }
            double n = 0.0;
            if (u == "BYLAYER") {
                p.transparency = core::EntityProps::kTransparencyByLayer;
            } else if (u == "BYBLOCK") {
                p.transparency = core::EntityProps::kTransparencyByBlock;
            } else if (parse_number(t, n) && n >= 0.0 && n <= 90.0 && n == std::floor(n)) {
                p.transparency = static_cast<std::uint8_t>(n);
            } else {
                ctx.echo("Requires ByLayer, ByBlock, or an integer between 0 and 90.");
                return;
            }
            set(ctx, p);
            done_ = true;
            return;
        }
        if (kind_ == Kind::Color) {
            if (t.empty()) {
                done_ = true;
                return;
            }
            if (u == "T" || u == "TRUECOLOR") {
                step_ = Step::TrueColor;
                ctx.set_prompt("Red, Green, Blue: ");
                return;
            }
            if (u == "CO" || u == "COLORBOOK") {
                ctx.echo("Color books are not available; use a colour number or Truecolor.");
                return;
            }
            if (u == "BYLAYER") {
                p.set_color_by_layer(true);
            } else if (u == "BYBLOCK") {
                p.set_color_by_block(true);
            } else {
                long aci = 0;
                for (long i = 1; i <= 7; ++i) {
                    aci = u == kAciNames[i] ? i : aci;
                }
                if (aci == 0) {
                    double n = 0.0;
                    const std::optional<double> v = parse_number(t, n) ? std::optional<double>(n) : std::nullopt;
                    if (!v || *v < 1.0 || *v > 255.0 || *v != std::floor(*v)) {
                        ctx.echo("Enter a colour number from 1 to 255, a colour name, BYLAYER or Truecolor.");
                        return;
                    }
                    aci = static_cast<long>(*v);
                }
                p.set_color_by_layer(false);
                p.color = core::io::dxf_aci_to_rgb(aci);
            }
            set(ctx, p);
            done_ = true;
            return;
        }
        // Lineweight.
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "?") {
            // CELWEIGHT takes hundredths of a millimetre; CELWEIGHT's own variable lists the
            // numbers it takes, the others the millimetres they take.
            const bool hundredths = name_ == "CELWEIGHT";
            std::string list = hundredths ? "-1 (BYLAYER), -2 (BYBLOCK), -3 (DEFAULT)" : "BYLAYER, DEFAULT";
            for (const int w : kStdLineweights) {
                char buf[16];
                if (hundredths) {
                    std::snprintf(buf, sizeof buf, ", %d", w);
                } else {
                    std::snprintf(buf, sizeof buf, ", %.2f", w / 100.0);
                }
                list += buf;
            }
            ctx.echo(hundredths ? list + " (1/100 mm)" : list + " (mm)");
            return;
        }
        if (u == "BYLAYER" || (name_ == "CELWEIGHT" && t == "-1")) {
            p.set_lineweight_by_layer(true);
        } else if (u == "DEFAULT" || (name_ == "CELWEIGHT" && t == "-3")) {
            p.set_lineweight_by_layer(false);
            p.lineweight = 25; // LWDEFAULT
        } else if (u == "BYBLOCK" || (name_ == "CELWEIGHT" && t == "-2")) {
            p.set_lineweight_by_block(true);
        } else {
            double n = 0.0;
            const std::optional<double> v = parse_number(t, n) ? std::optional<double>(n) : std::nullopt;
            const double hundredths = v ? (name_ == "CELWEIGHT" ? *v : *v * 100.0) : -1.0;
            if (!v || hundredths < 0.0 || hundredths > 211.0) {
                ctx.echo(name_ == "CELWEIGHT" ? "Requires -1, -3 or 0 to 211." : "Requires a lineweight from 0 to 2.11 mm.");
                return;
            }
            p.set_lineweight_by_layer(false);
            p.lineweight = static_cast<std::uint8_t>(nearest_lineweight(hundredths));
        }
        set(ctx, p);
        done_ = true;
        return;
    case Step::TrueColor: {
        int r = -1;
        int g = -1;
        int b = -1;
        if (std::sscanf(t.c_str(), "%d,%d,%d", &r, &g, &b) != 3 || r < 0 || r > 255 || g < 0 || g > 255 || b < 0 ||
            b > 255) {
            ctx.echo("Enter red, green and blue, 0 to 255 each.");
            return;
        }
        p.set_color_by_layer(false);
        p.color = core::Rgb{static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g), static_cast<std::uint8_t>(b)};
        set(ctx, p);
        done_ = true;
        return;
    }
    case Step::LtOption:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "?") {
            step_ = Step::LtList;
            ctx.set_prompt("Enter linetype(s) to list <*>: ");
            return;
        }
        if (u == "S" || u == "SET") {
            step_ = Step::LtSet;
            ctx.set_prompt(std::string("Specify linetype name or [?] <") +
                           (p.linetype_by_layer() ? std::string("BYLAYER") : linetype_label(ctx, p.linetype)) + ">: ");
            return;
        }
        if (u == "L" || u == "LOAD") {
            step_ = Step::LtLoadNames;
            ctx.set_prompt("Enter linetype(s) to load: ");
            return;
        }
        if (u == "C" || u == "CREATE") {
            step_ = Step::LtCreateName;
            ctx.set_prompt("Enter name of linetype to create: ");
            return;
        }
        ctx.echo("Invalid option keyword.");
        return;
    case Step::LtList: {
        ctx.echo("Name           Description");
        const std::string pattern = t.empty() ? std::string("*") : t;
        for (int i = 0; i < 4; ++i) {
            if (!names_match(pattern, kLinetypeNames[i])) {
                continue;
            }
            std::string line = kLinetypeNames[i];
            line.resize(15, ' ');
            ctx.echo(line + kLinetypeDescriptions[i]);
        }
        for (const core::LinetypeDef& d : ctx.linetypes()) {
            if (!names_match(pattern, d.name)) {
                continue;
            }
            std::string line = d.name;
            line.resize(std::max<std::size_t>(line.size() + 1, 15), ' ');
            ctx.echo(line + d.description);
        }
        step_ = Step::LtOption;
        ctx.set_prompt("Enter an option [?/Create/Load/Set]: ");
        return;
    }
    case Step::LtLoadNames:
        if (t.empty()) {
            step_ = Step::LtOption;
            ctx.set_prompt("Enter an option [?/Create/Load/Set]: ");
            return;
        }
        names_ = t;
        if (has_file_window(ctx)) {
            // The Select Linetype File window; without a file, Musa CAD's own linetypes at the
            // drawing's MEASUREMENT (acad.lin's sizes, or acadiso.lin's).
            const std::string path = ctx.view()->open_file_dialog("Linetype files (*.lin);;All files (*)");
            load_from(ctx, path.empty() ? core::linetype_library(ctx.units().measurement == 1) : read_lin_file(ctx, path));
            return;
        }
        step_ = Step::LtLoadFile;
        ctx.set_prompt("Enter name of linetype file to search <musacad.lin>: ");
        return;
    case Step::LtLoadFile: {
        if (t.empty() || u == "MUSACAD.LIN") {
            load_from(ctx, core::linetype_library(ctx.units().measurement == 1));
            return;
        }
        std::vector<core::LinetypeDef> defs = read_lin_file(ctx, typed_file(ctx, t));
        if (defs.empty()) {
            defs = read_lin_file(ctx, t); // by name, in the drawing's folder or the support folder
        }
        if (defs.empty() && (u == "ACAD.LIN" || u == "ACADISO.LIN")) {
            load_from(ctx, core::linetype_library(u == "ACADISO.LIN")); // the same linetypes at that size
            return;
        }
        if (defs.empty()) {
            ctx.echo("Cannot find a linetype file " + t + ".");
            ctx.set_prompt("Enter name of linetype file to search <musacad.lin>: ");
            return;
        }
        load_from(ctx, defs);
        return;
    }
    case Step::LtReload:
        if (u.empty() || u == "Y" || u == "YES") {
            accepted_.push_back(pending_.front());
        } else if (u != "N" && u != "NO") {
            ctx.echo("Invalid option keyword.");
            return;
        }
        pending_.erase(pending_.begin());
        next_reload(ctx);
        return;
    case Step::LtCreateName: {
        if (t.empty()) {
            step_ = Step::LtOption;
            ctx.set_prompt("Enter an option [?/Create/Load/Set]: ");
            return;
        }
        const bool builtin = std::any_of(std::begin(kLinetypeNames), std::end(kLinetypeNames),
                                         [&](const char* n) { return upper(n) == u; });
        if (builtin || t.find_first_of(" ,*?<>/\\\":;|=`") != std::string::npos) {
            ctx.echo(builtin ? "Linetype " + t + " is built in." : std::string("Invalid linetype name."));
            return;
        }
        created_ = core::LinetypeDef{t, {}, {}};
        step_ = Step::LtCreateDesc;
        ctx.set_prompt("Descriptive text: ");
        return;
    }
    case Step::LtCreateDesc:
        created_.description = t;
        ctx.echo("Enter linetype pattern (on next line):");
        step_ = Step::LtCreatePattern;
        ctx.set_prompt("A,");
        return;
    case Step::LtCreatePattern: {
        // Outside the [...] elements, every item is a number.
        std::string bad;
        {
            int depth = 0;
            bool quoted = false;
            std::string item;
            const auto check = [&] {
                const std::string v = trimmed(item);
                item.clear();
                if (v.empty() || !bad.empty()) {
                    return;
                }
                char* end = nullptr;
                (void)std::strtod(v.c_str(), &end);
                if (end != v.c_str() + v.size()) {
                    bad = v;
                }
            };
            for (const char ch : t) {
                if (depth > 0 && (quoted || ch == '"')) {
                    quoted = quoted != (ch == '"');
                } else if (ch == '[') {
                    ++depth;
                } else if (ch == ']' && depth > 0) {
                    --depth;
                } else if (depth == 0 && ch == ',') {
                    check();
                } else if (depth == 0) {
                    item += ch;
                }
            }
            check();
        }
        if (!bad.empty()) {
            ctx.echo("\"" + bad + "\" is not a number. Enter the dash (positive), gap (negative) and dot (0) lengths, separated by commas.");
            return;
        }
        const std::vector<core::LinetypeDef> parsed = core::parse_lin("*X\nA," + t + "\n");
        if (parsed.empty() || parsed.front().pattern.empty() ||
            std::all_of(parsed.front().pattern.begin(), parsed.front().pattern.end(),
                        [](double e) { return e == 0.0; })) {
            ctx.echo("Enter the dash (positive), gap (negative) and dot (0) lengths, separated by commas.");
            return;
        }
        created_.pattern = parsed.front().pattern;
        created_.texts = parsed.front().texts; // text elements typed as a .lin file has them
        ctx.submit(core::LoadLinetypesCommand{{created_}}); // says "Linetype <name> loaded."
        step_ = Step::LtOption;
        ctx.set_prompt("Enter an option [?/Create/Load/Set]: ");
        return;
    }
    case Step::LtSet: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "?") {
            ctx.echo("Linetypes: BYLAYER, " + loaded_linetypes_text(ctx));
            return;
        }
        if (u == "BYLAYER") {
            p.set_linetype_by_layer(true);
        } else if (u == "BYBLOCK") {
            p.set_linetype_by_block(true);
        } else {
            const std::optional<core::Linetype> found = linetype_named(ctx, t);
            if (!found) {
                ctx.echo("Linetype " + t + " is not loaded: " + loaded_linetypes_text(ctx, true) + ".");
                return;
            }
            p.set_linetype_by_layer(false);
            p.linetype = *found;
        }
        set(ctx, p);
        done_ = true;
        return;
    }
    }
}

void CurrentPropCommand::load_from(CommandContext& ctx, const std::vector<core::LinetypeDef>& defs) {
    pending_.clear();
    accepted_.clear();
    const std::vector<core::LinetypeDef> loaded = ctx.linetypes();
    bool any = false;
    for (const core::LinetypeDef& d : defs) {
        if (!names_match(names_, d.name)) {
            continue;
        }
        any = true;
        // DASHED, CENTER and HIDDEN are loaded in every drawing: as AutoCAD does with a loaded
        // one, Load asks whether to reload it (its definition then comes from this file).
        const bool builtin = std::any_of(std::begin(kLinetypeNames), std::end(kLinetypeNames),
                                         [&](const char* n) { return upper(n) == upper(d.name); });
        const bool again = builtin || std::any_of(loaded.begin(), loaded.end(), [&](const core::LinetypeDef& l) {
                               return upper(l.name) == upper(d.name);
                           });
        if (upper(d.name) == "CONTINUOUS") {
            ctx.echo("Linetype " + d.name + " is already loaded.");
        } else if (again) {
            pending_.push_back(d);
        } else {
            accepted_.push_back(d);
        }
    }
    if (!any) {
        ctx.echo("No linetype matching " + names_ + " found.");
    }
    next_reload(ctx);
}

void CurrentPropCommand::next_reload(CommandContext& ctx) {
    if (!pending_.empty()) {
        step_ = Step::LtReload;
        ctx.set_prompt("Linetype " + pending_.front().name + " is already loaded.  Reload it? <Y>: ");
        return;
    }
    if (!accepted_.empty()) {
        ctx.submit(core::LoadLinetypesCommand{accepted_});
        accepted_.clear();
    }
    step_ = Step::LtOption;
    ctx.set_prompt("Enter an option [?/Create/Load/Set]: ");
}

void LwDisplayCommand::start(CommandContext& ctx) {
    const int on = ctx.view() != nullptr ? ctx.view()->selection_setting("LWDISPLAY") : 1;
    ctx.set_prompt(std::string("Enter new value for LWDISPLAY <") + (on != 0 ? "ON" : "OFF") + ">: ");
}

void LwDisplayCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    if (!u.empty()) {
        const bool on = u == "ON" || u == "1";
        if (!on && u != "OFF" && u != "0") {
            ctx.echo("Enter ON or OFF.");
            return;
        }
        if (ctx.view() == nullptr || !ctx.view()->set_selection_setting("LWDISPLAY", on ? 1 : 0)) {
            ctx.submit(core::SetLineweightDisplayCommand{on});
        }
    }
    done_ = true;
}

void RenameCommand::start(CommandContext& ctx) {
    step_ = Step::Kind;
    ctx.set_prompt("Enter object type to rename "
                   "[Block/Dimstyle/LAyer/LType/Material/multileadeRstyle/Plotstyle/textStyle/Tablestyle/Ucs/VPort/View]: ");
}

void RenameCommand::input(CommandContext& ctx, const std::string& text) {
    using K = core::RenameObjectCommand::Kind;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Kind:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "B" || u == "BLOCK") {
            c_.kind = K::Block;
            what_ = "block";
        } else if (u == "D" || u == "DIMSTYLE") {
            c_.kind = K::DimStyle;
            what_ = "dimension style";
        } else if (u == "LA" || u == "LAYER") {
            c_.kind = K::Layer;
            what_ = "layer";
        } else if (u == "S" || u == "TEXTSTYLE") {
            c_.kind = K::TextStyle;
            what_ = "text style";
        } else if (u == "T" || u == "TABLESTYLE") {
            c_.kind = K::TableStyle;
            what_ = "table style";
        } else if (u == "V" || u == "VIEW") {
            c_.kind = K::View;
            what_ = "view";
        } else if (u == "LT" || u == "LTYPE" || u == "M" || u == "MATERIAL" || u == "R" || u == "MULTILEADERSTYLE" ||
                   u == "P" || u == "PLOTSTYLE" || u == "U" || u == "UCS" || u == "VP" || u == "VPORT") {
            ctx.echo("Those have no names to change here: the drawing has none of its own.");
            return;
        } else {
            ctx.echo("Invalid option keyword.");
            return;
        }
        step_ = Step::From;
        ctx.set_prompt("Enter old " + what_ + " name: ");
        return;
    case Step::From:
        if (t.empty()) {
            done_ = true;
            return;
        }
        c_.from = t;
        step_ = Step::To;
        ctx.set_prompt("Enter new " + what_ + " name: ");
        return;
    case Step::To:
        if (t.empty()) {
            done_ = true;
            return;
        }
        c_.to = t;
        c_.group = ctx.group_id();
        ctx.submit(c_);
        done_ = true;
        return;
    }
}

void NcopyCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Select nested objects to copy: ");
}

void NcopyCommand::copy_all(CommandContext& ctx, core::Vec2 offset) {
    for (const core::Vec2& p : picks_) {
        ctx.submit(core::NestedCopyCommand{p, radius_, offset, ctx.group_id()});
    }
}

void NcopyCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Pick:
        if (t.empty()) {
            if (picks_.empty()) {
                done_ = true;
                return;
            }
            step_ = Step::Base;
            ctx.set_prompt("Specify base point or displacement, or [Multiple]: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            picks_.push_back(*p);
            radius_ = ctx.pick_radius();
            ctx.set_prompt("Select nested objects to copy: ");
        }
        return;
    case Step::Base:
        if (t.empty()) {
            copy_all(ctx, {}); // in place
            done_ = true;
            return;
        }
        if (u == "M" || u == "MULTIPLE") {
            multiple_ = true;
            ctx.set_prompt("Specify base point or displacement: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            base_ = *p;
            ctx.set_last_point(*p);
            step_ = Step::Second;
            ctx.set_preview(PreviewSpec{PreviewKind::Segment, {*p}});
            ctx.set_prompt(multiple_ ? "Specify second point of displacement: "
                                     : "Specify second point of displacement, or <use first point as displacement>: ");
        }
        return;
    case Step::Second:
        if (t.empty()) {
            ctx.clear_preview();
            if (!multiple_) {
                copy_all(ctx, base_); // the first point as the displacement
            }
            done_ = true;
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            copy_all(ctx, *p - base_);
            if (!multiple_) {
                ctx.clear_preview();
                done_ = true;
                return;
            }
            (void)ctx.new_group(); // each copy its own undo step
        }
        return;
    }
}

void DataExtractionCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (dialog_ && ctx.view() != nullptr) {
        DataExtractionSettings io;
        io.all = !ctx.has_selection();
        const int r = ctx.view()->data_extraction_dialog(io);
        if (r == 0) {
            done_ = true;
            return;
        }
        if (r == 1) {
            c_.what = io.what;
            c_.all = io.all;
            c_.path = io.path;
            table_ = io.table;
            after_file(ctx);
            return;
        }
    }
    ask_from(ctx);
}

void DataExtractionCommand::ask_from(CommandContext& ctx) {
    step_ = Step::From;
    ctx.set_prompt("Extract from [Drawing/Selection/Properties] <Drawing>: ");
}

void DataExtractionCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        ask_output(ctx);
    }
}

void DataExtractionCommand::ask_output(CommandContext& ctx) {
    step_ = Step::Output;
    ctx.set_prompt("Output to [Table/File/Both] <Table>: ");
}

void DataExtractionCommand::after_file(CommandContext& ctx) {
    if (table_) {
        step_ = Step::Place;
        ctx.set_prompt("Specify insertion point: ");
        return;
    }
    c_.group = ctx.group_id();
    ctx.submit(c_);
    done_ = true;
}

void DataExtractionCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::From:
        if (u == "S" || u == "SELECTION") {
            c_.all = false;
            if (ctx.has_selection()) {
                ask_output(ctx);
                return;
            }
            step_ = Step::Select;
            select_.begin(ctx, "Select objects: ");
            return;
        }
        if (u == "P" || u == "PROPERTIES") {
            step_ = Step::Properties;
            ctx.set_prompt("Enter the properties of the objects, with commas between them, or [?/Blocks] <Layer,Length,Area>: ");
            return;
        }
        if (!t.empty() && u != "D" && u != "DRAWING") {
            ctx.echo("Invalid option keyword.");
            return;
        }
        c_.all = true;
        ask_output(ctx);
        return;
    case Step::Properties: {
        if (u == "?") {
            std::string all;
            for (const std::string_view p : core::extract_properties()) {
                all += (all.empty() ? "" : ", ") + std::string(p);
            }
            ctx.echo(all);
            return;
        }
        c_.what = {};
        if (u != "B" && u != "BLOCKS") { // Blocks: their names and attributes only
            c_.what.all_objects = true;
            std::stringstream list(t.empty() ? std::string("Layer,Length,Area") : t);
            for (std::string one; std::getline(list, one, ',');) {
                const std::string_view known = core::extract_property_named(one);
                if (known.empty()) {
                    ctx.echo("There is no property \"" + trimmed(one) + "\"; ? lists them.");
                    return;
                }
                if (std::find(c_.what.properties.begin(), c_.what.properties.end(), known) == c_.what.properties.end()) {
                    c_.what.properties.emplace_back(known);
                }
            }
        }
        ask_from(ctx);
        return;
    }
    case Step::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            ask_output(ctx);
        }
        return;
    case Step::Output:
        if (u == "F" || u == "FILE") {
            table_ = false;
            file_ = true;
        } else if (u == "B" || u == "BOTH") {
            table_ = true;
            file_ = true;
        } else if (t.empty() || u == "T" || u == "TABLE") {
            table_ = true;
            file_ = false;
        } else {
            ctx.echo("Invalid option keyword.");
            return;
        }
        if (!file_) {
            after_file(ctx);
            return;
        }
        step_ = Step::File;
        if (has_file_window(ctx)) {
            const std::string path = ctx.view()->save_file_dialog("CSV (comma delimited) (*.csv)", "extraction.csv");
            if (!path.empty()) {
                c_.path = path;
                after_file(ctx);
                return;
            }
        }
        ctx.set_prompt("Enter file name: ");
        return;
    case Step::File:
        if (t.empty()) {
            done_ = true;
            return;
        }
        c_.path = typed_file(ctx, t.size() >= 4 && upper(t.substr(t.size() - 4)) == ".CSV" ? t : t + ".csv");
        after_file(ctx);
        return;
    case Step::Place:
        if (const auto p = read_point(ctx, text)) {
            c_.table_at = *p;
            c_.group = ctx.group_id();
            ctx.submit(c_);
            done_ = true;
        }
        return;
    }
}

namespace {
constexpr const char* kUcsPrompt = "Specify origin of UCS or [NAmed/OBject/Previous/World/Z] <World>: ";

std::optional<core::NamedUcs> ucs_named(const CommandContext& ctx, const std::string& name) {
    for (const core::NamedUcs& u : ctx.named_ucs()) {
        if (upper(u.name) == upper(name)) {
            return u;
        }
    }
    return std::nullopt;
}
} // namespace

void UcsUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    const core::Ucs now = ctx.ucs();
    std::string name = now.is_world() ? "*WORLD*" : "*NO NAME*";
    for (const core::NamedUcs& u : ctx.named_ucs()) {
        name = !now.is_world() && u.ucs == now ? u.name : name;
    }
    ctx.echo("Current ucs name:  " + name);
    if (ctx.active_space() != 0 && !ctx.mspace_active()) {
        ctx.echo("UCS works in model space.");
        done_ = true;
        return;
    }
    ctx.set_prompt(kUcsPrompt);
}

void UcsUiCommand::set(CommandContext& ctx, const core::Ucs& ucs) {
    core::UcsCommand c;
    c.ucs = ucs;
    c.ucs.angle = std::remainder(ucs.angle, 2.0 * core::kPi);
    ctx.set_ucs(c.ucs); // what is typed next is in it already
    ctx.submit(std::move(c));
    ctx.clear_last_point();
    ctx.set_preview({});
    done_ = true;
}

void UcsUiCommand::input(CommandContext& ctx, const std::string& text) {
    using Op = core::UcsCommand::Op;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    const auto submit = [&](Op op, std::string name) {
        core::UcsCommand c;
        c.op = op;
        c.name = std::move(name);
        ctx.submit(std::move(c));
        done_ = true;
    };
    switch (step_) {
    case Step::Origin:
        if (t.empty() || u == "W" || u == "WORLD") {
            set(ctx, {});
        } else if (u == "NA" || u == "NAMED" || u == "N") {
            step_ = Step::Named;
            ctx.set_prompt("Enter an option [Restore/Save/Delete/?]: ");
        } else if (u == "S" || u == "SAVE" || u == "R" || u == "RESTORE" || u == "D" || u == "DELETE" || u == "?") {
            step_ = Step::Named; // the older form without NAmed
            input(ctx, text);
        } else if (u == "P" || u == "PREVIOUS") {
            submit(Op::Previous, {});
        } else if (u == "OB" || u == "OBJECT" || u == "E" || u == "ENTITY") {
            step_ = Step::Object;
            ctx.set_prompt("Select object to align UCS: ");
        } else if (u == "Z") {
            step_ = Step::Angle;
            ctx.set_prompt("Specify rotation angle about Z axis <90>: ");
        } else if (u == "X" || u == "Y" || u == "ZA" || u == "ZAXIS" || u == "F" || u == "FACE" || u == "V" || u == "VIEW") {
            ctx.echo("That option is for 3D drawings.");
        } else if (const auto p = read_point(ctx, text)) {
            made_ = {*p, ctx.ucs().angle};
            ctx.set_last_point(*p);
            ctx.set_preview({PreviewKind::Segment, {*p}});
            step_ = Step::XAxis;
            ctx.set_prompt("Specify point on X-axis or <accept>: ");
        }
        return;
    case Step::XAxis:
        if (t.empty()) {
            set(ctx, made_);
        } else if (const auto p = read_point(ctx, text)) {
            if (core::distance(made_.origin, *p) < 1e-12) {
                ctx.echo("The point is the origin. Specify another one.");
                return;
            }
            made_.angle = std::atan2(p->y - made_.origin.y, p->x - made_.origin.x);
            set(ctx, made_);
        }
        return;
    case Step::Angle: {
        double degrees = 90.0;
        if (!t.empty() && !parse_number(t, degrees)) {
            if (const auto p = read_point(ctx, text)) { // two points show the angle
                if (!first_) {
                    first_ = *p;
                    ctx.set_last_point(*p);
                    ctx.set_preview({PreviewKind::Segment, {*p}});
                    ctx.set_prompt("Specify second point: ");
                    return;
                }
                degrees = core::to_degrees(std::atan2(p->y - first_->y, p->x - first_->x) - ctx.ucs().angle);
            } else {
                return;
            }
        }
        core::Ucs turned = ctx.ucs();
        turned.angle += core::to_radians(degrees);
        set(ctx, turned);
        return;
    }
    case Step::Object:
        if (t.empty()) {
            done_ = true;
        } else if (const auto p = read_point(ctx, text)) {
            core::UcsCommand c;
            c.op = Op::FromObject;
            c.pick = *p;
            c.radius = ctx.pick_radius();
            ctx.submit(std::move(c));
            done_ = true;
        }
        return;
    case Step::Named:
        if (t.empty()) {
            done_ = true;
        } else if (u == "?") {
            const core::DrawingUnits units = ctx.units();
            const core::Ucs now = ctx.ucs();
            ctx.echo("Saved coordinate systems:");
            for (const core::NamedUcs& n : ctx.named_ucs()) {
                const core::Vec2 at = now.to_ucs(n.ucs.origin);
                ctx.echo("  \"" + n.name + "\"  Origin = " + core::units::format_length(at.x, units) + "," +
                         core::units::format_length(at.y, units) +
                         "  X Axis = " + core::units::format_angle(n.ucs.angle - now.angle, units));
            }
            if (ctx.named_ucs().empty()) {
                ctx.echo("  None");
            }
            done_ = true;
        } else if (u == "S" || u == "SAVE") {
            step_ = Step::SaveName;
            ctx.set_prompt("Enter name to save current UCS: ");
        } else if (u == "R" || u == "RESTORE") {
            step_ = Step::RestoreName;
            ctx.set_prompt("Enter name of UCS to restore: ");
        } else if (u == "D" || u == "DELETE") {
            step_ = Step::DeleteName;
            ctx.set_prompt("Enter name(s) of UCS to delete <none>: ");
        } else {
            ctx.echo("Invalid option keyword.");
        }
        return;
    case Step::SaveName:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (t.find_first_of("<>/\\\":;?*|,=`") != std::string::npos) {
            ctx.echo("Invalid name.");
            return;
        }
        submit(Op::Save, t);
        return;
    case Step::RestoreName:
        if (t.empty()) {
            done_ = true;
        } else if (const auto n = ucs_named(ctx, t)) {
            set(ctx, n->ucs);
        } else {
            ctx.echo("Cannot find UCS \"" + t + "\".");
        }
        return;
    case Step::DeleteName: {
        std::string name;
        for (const char c : t + ",") {
            if (c != ',') {
                name += c;
            } else if (!trimmed(name).empty()) {
                core::UcsCommand d;
                d.op = Op::Delete;
                d.name = trimmed(name);
                ctx.submit(std::move(d));
                name.clear();
            }
        }
        done_ = true;
        return;
    }
    }
}

void UcsUiCommand::cancel(CommandContext& ctx) {
    ctx.set_preview({});
    ctx.echo("*Cancel*");
    done_ = true;
}

void PlanCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    const bool ucs = u == "U" || u == "UCS";
    if (!u.empty() && !ucs && u != "C" && u != "CURRENT" && u != "CURRENT UCS" && u != "W" && u != "WORLD") {
        ctx.echo("Invalid option keyword.");
        return;
    }
    if (ucs) {
        ctx.echo("The view stays level: it does not turn to a turned UCS.");
    }
    if (ctx.view() != nullptr) {
        ctx.view()->zoom_extents();
    }
    done_ = true;
}

void SetVarCommand::input(CommandContext& ctx, const std::string& text) {
    // The system variables there are commands for (each asks for its new value).
    const std::span<const char* const> kVariables = system_variable_names();
    if (sub_) {
        sub_->input(ctx, text);
        done_ = sub_->done();
        return;
    }
    const std::string u = upper(trimmed(text));
    if (u.empty()) {
        done_ = true;
        return;
    }
    if (u == "?") {
        std::vector<std::string> names(kVariables.begin(), kVariables.end());
        std::sort(names.begin(), names.end());
        std::string list;
        for (const std::string& v : names) {
            list += (list.empty() ? "" : ", ") + v;
        }
        ctx.echo(list);
        return;
    }
    const bool known = std::any_of(kVariables.begin(), kVariables.end(), [&](const char* v) { return u == v; });
    sub_ = known ? ctx.make_command(u) : nullptr;
    if (!sub_) {
        ctx.echo("Unknown variable name.  Type SETVAR ? for a list of variables.");
        return;
    }
    sub_->start(ctx);
    done_ = sub_->done();
}

void NavBarCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    if (!u.empty() && u != "ON" && u != "OFF") {
        ctx.echo("Enter ON or OFF.");
        return;
    }
    if (ctx.view() == nullptr || !ctx.view()->set_navbar(u != "OFF")) {
        ctx.echo("NAVBAR needs the drawing window.");
    }
    done_ = true;
}

void UcsIconCommand::start(CommandContext& ctx) {
    if (ctx.view() == nullptr) {
        ctx.echo("UCSICON needs the drawing window.");
        done_ = true;
        return;
    }
    ask(ctx);
}

void UcsIconCommand::ask(CommandContext& ctx) {
    const bool on = (ctx.view()->selection_setting("UCSICON") & 1) != 0;
    ctx.set_prompt(std::string("Enter an option [ON/OFF/") + (all_ ? "" : "All/") + "Noorigin/ORigin] <" +
                   (on ? "ON" : "OFF") + ">: ");
}

void UcsIconCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    int v = ctx.view()->selection_setting("UCSICON");
    if (u.empty()) {
        done_ = true;
        return;
    }
    if ((u == "A" || u == "ALL") && !all_) {
        all_ = true;
        ask(ctx);
        return;
    }
    if (u == "ON") {
        v |= 1;
    } else if (u == "OFF") {
        v &= ~1;
    } else if (u == "N" || u == "NOORIGIN") {
        v &= ~2;
    } else if (u == "OR" || u == "ORIGIN") {
        v |= 2;
    } else {
        ctx.echo("Invalid option keyword.");
        ask(ctx);
        return;
    }
    (void)ctx.view()->set_selection_setting("UCSICON", v);
    done_ = true;
}

void WorkspaceCommand::start(CommandContext& ctx) {
    if (ctx.view() == nullptr || ctx.view()->workspaces().empty()) {
        ctx.echo(name() + " needs the drawing window.");
        done_ = true;
        return;
    }
    if (mode_ == Mode::Save) {
        (void)ctx.view()->workspace_op("dialog", {}, {});
        done_ = true;
        return;
    }
    ask(ctx, mode_ == Mode::Current ? Step::Current : Step::Option);
}

void WorkspaceCommand::ask(CommandContext& ctx, Step step) {
    step_ = step;
    const std::string cur = ctx.view()->current_workspace();
    switch (step) {
    case Step::Option:
        ctx.set_prompt("Enter workspace option [setCurrent/SAveas/Rename/Delete/?] <setCurrent>: ");
        break;
    case Step::Current:
        ctx.set_prompt(mode_ == Mode::Current ? "Enter new value for WSCURRENT <\"" + cur + "\">: "
                                              : "Enter name of workspace to make current [?] <" + cur + ">: ");
        break;
    case Step::SaveAs:
        ctx.set_prompt("Enter name of workspace to save [?] <" + cur + ">: ");
        break;
    case Step::Replace:
        ctx.set_prompt("Workspace \"" + name_ + "\" already exists. Replace it? [Yes/No] <N>: ");
        break;
    case Step::Rename:
        ctx.set_prompt("Enter name of workspace to rename [?]: ");
        break;
    case Step::RenameTo:
        ctx.set_prompt("Enter new name for workspace \"" + name_ + "\": ");
        break;
    case Step::Delete:
        ctx.set_prompt("Enter name of workspace to delete [?]: ");
        break;
    }
}

void WorkspaceCommand::list(CommandContext& ctx) const {
    const std::string cur = ctx.view()->current_workspace();
    ctx.echo("Workspaces:");
    for (const std::string& w : ctx.view()->workspaces()) {
        ctx.echo((w == cur ? "  * " : "    ") + w);
    }
}

void WorkspaceCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    const std::vector<std::string> names = ctx.view()->workspaces();
    // A name as the user typed it, matched to a workspace whatever its case.
    const auto known = [&](const std::string& n) -> std::string {
        for (const std::string& w : names) {
            if (upper(w) == upper(n)) {
                return w;
            }
        }
        return {};
    };
    if (u == "?" && step_ != Step::Replace && step_ != Step::RenameTo) {
        list(ctx);
        ask(ctx, step_);
        return;
    }
    switch (step_) {
    case Step::Option:
        if (u.empty() || u == "C" || u == "SETCURRENT") {
            ask(ctx, Step::Current);
        } else if (u == "SA" || u == "SAVEAS") {
            ask(ctx, Step::SaveAs);
        } else if (u == "R" || u == "RENAME") {
            ask(ctx, Step::Rename);
        } else if (u == "D" || u == "DELETE") {
            ask(ctx, Step::Delete);
        } else {
            ctx.echo("Invalid option keyword.");
            ask(ctx, Step::Option);
        }
        return;
    case Step::Current: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        const std::string w = known(t);
        if (w.empty()) {
            ctx.echo("Workspace \"" + t + "\" not found.");
            ask(ctx, Step::Current);
            return;
        }
        (void)ctx.view()->workspace_op("current", w, {});
        done_ = true;
        return;
    }
    case Step::SaveAs:
        name_ = t.empty() ? ctx.view()->current_workspace() : t;
        if (const std::string w = known(name_); !w.empty()) {
            name_ = w;
            if (!t.empty()) {
                ask(ctx, Step::Replace);
                return;
            }
        }
        if (!ctx.view()->workspace_op("saveas", name_, {})) {
            ctx.echo("\"" + name_ + "\" is built in: save the workspace under another name.");
        }
        done_ = true;
        return;
    case Step::Replace:
        if (u == "Y" || u == "YES") {
            if (!ctx.view()->workspace_op("saveas", name_, {})) {
                ctx.echo("\"" + name_ + "\" is built in: save the workspace under another name.");
            }
        }
        done_ = true;
        return;
    case Step::Rename:
    case Step::Delete: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        const std::string w = known(t);
        if (w.empty()) {
            ctx.echo("Workspace \"" + t + "\" not found.");
            ask(ctx, step_);
            return;
        }
        if (w == names.front()) {
            ctx.echo("\"" + w + "\" is built in: it cannot be renamed or deleted.");
            done_ = true;
            return;
        }
        name_ = w;
        if (step_ == Step::Rename) {
            ask(ctx, Step::RenameTo);
            return;
        }
        if (!ctx.view()->workspace_op("delete", name_, {})) {
            ctx.echo("The current workspace cannot be deleted.");
        }
        done_ = true;
        return;
    }
    case Step::RenameTo:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (!known(t).empty() && upper(t) != upper(name_)) {
            ctx.echo("Workspace \"" + t + "\" already exists.");
            ask(ctx, Step::RenameTo);
            return;
        }
        (void)ctx.view()->workspace_op("rename", name_, t);
        done_ = true;
        return;
    }
}

void DimStyleFileCommand::start(CommandContext& ctx) {
    if (import_) {
        ask_file(ctx);
        return;
    }
    step_ = Step::Names;
    ctx.set_prompt("Dimension styles to export <*>: ");
}

void DimStyleFileCommand::ask_file(CommandContext& ctx) {
    step_ = Step::File;
    if (has_file_window(ctx)) {
        const std::string filter = "Dimension styles (*.dim);;All files (*)";
        const std::string path =
            import_ ? ctx.view()->open_file_dialog(filter) : ctx.view()->save_file_dialog(filter, "styles.dim");
        if (!path.empty()) {
            got_file(ctx, path);
            return;
        }
    }
    ctx.set_prompt(import_ ? "Import filename: " : "Export filename: ");
}

void DimStyleFileCommand::got_file(CommandContext& ctx, const std::string& path) {
    path_ = path;
    if (!import_) {
        if (path_.size() < 4 || upper(path_.substr(path_.size() - 4)) != ".DIM") {
            path_ += ".dim";
        }
        ctx.submit(core::ExportDimStylesCommand{path_, names_ == "*" ? std::string() : names_});
        done_ = true;
        return;
    }
    step_ = Step::Overwrite;
    ctx.set_prompt("Existing styles of the same name [Keep/Overwrite] <Keep>: ");
}

void DimStyleFileCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Names:
        names_ = t.empty() ? std::string("*") : t;
        ask_file(ctx);
        return;
    case Step::File:
        if (t.empty()) {
            done_ = true; // no file: nothing done
            return;
        }
        got_file(ctx, typed_file(ctx, t));
        return;
    case Step::Overwrite:
        if (!t.empty() && u != "K" && u != "KEEP" && u != "O" && u != "OVERWRITE") {
            ctx.echo("Enter Keep or Overwrite.");
            return;
        }
        ctx.submit(core::ImportDimStylesCommand{path_, u == "O" || u == "OVERWRITE"});
        done_ = true;
        return;
    }
}

void DimStyleFileCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void UpdateFieldCommand::start(CommandContext& ctx) {
    if (ctx.has_selection()) {
        after(ctx);
        return;
    }
    select_.begin(ctx, "Select objects: ");
}

void UpdateFieldCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        after(ctx);
    }
}

void UpdateFieldCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        after(ctx);
    }
}

void UpdateFieldCommand::after(CommandContext& ctx) {
    if (ctx.has_selection()) {
        ctx.submit(core::UpdateFieldsCommand{}); // counts them; a field is worked out each time it is drawn
    }
    done_ = true;
}

void UpdateFieldCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void LayerMergeUiCommand::ask_source(CommandContext& ctx) {
    step_ = Step::Source;
    const bool some = !cmd_.sources.empty() || !cmd_.source_picks.empty();
    ctx.set_prompt(std::string("Select object on layer to ") + (erase_ ? "delete" : "merge") +
                   (some ? " or [Name/Undo]: " : " or [Name]: "));
}

void LayerMergeUiCommand::ask_confirm(CommandContext& ctx) {
    step_ = Step::Confirm;
    const std::size_t count = cmd_.sources.size() + cmd_.source_picks.size();
    // Named layers are named in the warning, as AutoCAD's; picked ones the engine finds.
    std::string which;
    if (cmd_.source_picks.empty()) {
        for (const std::string& s : cmd_.sources) {
            which += (which.empty() ? "\"" : ", \"") + s + "\"";
        }
    }
    ctx.echo("******** WARNING ********");
    if (erase_) {
        ctx.echo("You are about to delete " + (which.empty() ? std::string("the layers picked") : "layer " + which) +
                 " from this drawing.");
    } else {
        const std::string into = cmd_.target_pick ? std::string("the target layer") : "layer \"" + cmd_.target + "\"";
        ctx.echo("You are about to merge " + (which.empty() ? std::to_string(count) + " layer(s)" : which) + " into " + into +
                 ".");
    }
    ctx.set_prompt("Do you wish to continue? [Yes/No] <No>: ");
}

void LayerMergeUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Source:
        if (t.empty()) {
            if (cmd_.sources.empty() && cmd_.source_picks.empty()) {
                done_ = true;
                return;
            }
            if (erase_) {
                ask_confirm(ctx);
            } else {
                step_ = Step::Target;
                ctx.set_prompt("Select object on target layer or [Name]: ");
            }
            return;
        }
        if (u == "N" || u == "NAME") {
            step_ = Step::SourceName;
            ctx.set_prompt("Enter layer name: ");
            return;
        }
        if (u == "U" || u == "UNDO") {
            if (!cmd_.source_picks.empty()) {
                cmd_.source_picks.pop_back();
            } else if (!cmd_.sources.empty()) {
                cmd_.sources.pop_back();
            }
            ask_source(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            cmd_.source_picks.push_back(*p);
            ask_source(ctx);
        }
        return;
    case Step::SourceName:
    case Step::TargetName:
        if (!t.empty()) {
            if (step_ == Step::SourceName) {
                cmd_.sources.push_back(t);
            } else {
                cmd_.target = t;
                ask_confirm(ctx);
                return;
            }
        }
        if (step_ == Step::SourceName) {
            ask_source(ctx);
        } else {
            step_ = Step::Target;
            ctx.set_prompt("Select object on target layer or [Name]: ");
        }
        return;
    case Step::Target:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "N" || u == "NAME") {
            step_ = Step::TargetName;
            ctx.set_prompt("Enter layer name: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            cmd_.target_pick = *p;
            ask_confirm(ctx);
        }
        return;
    case Step::Confirm:
        if (u == "Y" || u == "YES") {
            cmd_.erase = erase_;
            cmd_.pick_radius = ctx.pick_radius();
            cmd_.group = ctx.group_id();
            ctx.submit(cmd_);
        }
        done_ = true;
        return;
    }
}

void BlockEditUiCommand::start(CommandContext& ctx) {
    using Op = core::BlockEditCommand::Op;
    switch (mode_) {
    case Mode::Open:
        if (ctx.view() != nullptr && ctx.view()->window_action("BEDIT")) {
            done_ = true; // the Edit Block Definition window asks
            return;
        }
        [[fallthrough]];
    case Mode::OpenTyped:
        ctx.set_prompt("Enter block name or [?]: ");
        return;
    case Mode::Close:
        ctx.set_prompt("Save changes to block? [Yes/No] <Yes>: ");
        return;
    case Mode::Save:
    case Mode::Test:
    case Mode::CloseTest: {
        core::BlockEditCommand c;
        c.op = mode_ == Mode::Test ? Op::Test : mode_ == Mode::CloseTest ? Op::CloseTest : Op::Save;
        c.group = ctx.group_id();
        ctx.submit(std::move(c));
        done_ = true;
        return;
    }
    }
}

void BlockEditUiCommand::input(CommandContext& ctx, const std::string& text) {
    using Op = core::BlockEditCommand::Op;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    if (mode_ == Mode::Close) {
        if (!u.empty() && u != "Y" && u != "YES" && u != "N" && u != "NO") {
            ctx.echo("Enter Yes or No.");
            return;
        }
        core::BlockEditCommand c;
        c.op = Op::Close;
        c.save = !(u == "N" || u == "NO");
        c.group = ctx.group_id();
        ctx.submit(std::move(c));
        done_ = true;
        return;
    }
    if (t.empty()) {
        done_ = true;
        return;
    }
    if (u == "?") {
        std::string list;
        for (const std::string& n : ctx.block_names()) {
            list += (list.empty() ? "" : ", ") + n;
        }
        ctx.echo(list.empty() ? std::string("No blocks in this drawing.") : list);
        ctx.set_prompt("Enter block name or [?]: ");
        return;
    }
    core::BlockEditCommand c;
    c.op = Op::Open;
    c.name = t;
    c.group = ctx.group_id();
    ctx.submit(std::move(c));
    done_ = true;
}

void ExtrimUiCommand::input(CommandContext& ctx, const std::string& text) {
    if (trimmed(text).empty()) {
        done_ = true;
        return;
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    if (!edge_) {
        // A click on something that cannot be a cutting edge is refused at once.
        if (const auto over = ctx.hovered_kind(); ctx.input_is_pick() && over &&
            *over != core::EntityKind::Line && *over != core::EntityKind::Arc && *over != core::EntityKind::Circle &&
            *over != core::EntityKind::Polyline && *over != core::EntityKind::Ellipse) {
            ctx.echo("Pick a polyline, line, circle, arc or ellipse for the cutting edge.");
            return;
        }
        edge_ = *p;
        ctx.set_prompt("Specify the side to trim on:");
        return;
    }
    ctx.submit(core::ExtrimCommand{*edge_, *p, ctx.pick_radius(), ctx.group_id()});
    done_ = true;
}

void VpSyncUiCommand::input(CommandContext& ctx, const std::string& text) {
    if (!picked_) {
        if (trimmed(text).empty()) {
            done_ = true;
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            master_ = *p;
            picked_ = true;
            select_.begin(ctx, "Select viewports to be aligned to master viewport: ");
        }
        return;
    }
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void VpSyncUiCommand::finish(CommandContext& ctx) {
    if (ctx.has_selection()) {
        ctx.submit(core::VpSyncCommand{master_, ctx.pick_radius(), ctx.group_id()});
    }
    done_ = true;
}

bool XListCommand::trimmed_empty(const std::string& t) {
    return trimmed(t).empty();
}

std::optional<core::Vec2> XListCommand::pick_point(CommandContext& ctx, const std::string& text) {
    return read_point(ctx, text);
}

void AttFileCommand::start(CommandContext& ctx) {
    if (in_ || ctx.has_selection()) {
        ask_file(ctx);
        return;
    }
    select_.begin(ctx, "Select objects: ");
}

void AttFileCommand::ask_file(CommandContext& ctx) {
    if (!in_ && !ctx.has_selection()) {
        done_ = true;
        return;
    }
    if (has_file_window(ctx)) {
        const std::string filter = "Text files (*.txt);;All files (*)";
        const std::string path =
            in_ ? ctx.view()->open_file_dialog(filter) : ctx.view()->save_file_dialog(filter, "attributes.txt");
        if (!path.empty()) {
            finish(ctx, path);
        }
        done_ = true;
        return;
    }
    asking_name_ = true;
    ctx.set_prompt("Enter file name: ");
}

void MLeaderEditUiCommand::prompt(CommandContext& ctx) {
    ctx.set_prompt(remove_ ? "Specify leaders to remove or [Add leaders]: "
                           : "Specify leader arrowhead location or [Remove leaders]: ");
}

void MLeaderEditUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string up = upper(trimmed(text));
    if (!picked_) {
        if (up.empty()) {
            done_ = true;
            return;
        }
        const std::optional<core::EntityKind> kind = ctx.hovered_kind();
        if (const auto p = read_point(ctx, text)) {
            if (ctx.input_is_pick() && kind != core::EntityKind::MLeader) {
                ctx.echo("The object selected is not a multileader.");
                return;
            }
            ctx.submit(core::MLeaderEditCommand{core::MLeaderEditCommand::Op::Begin, *p, ctx.pick_radius(), 0});
            picked_ = true;
            prompt(ctx);
        }
        return;
    }
    if (up.empty()) {
        ctx.submit(core::MLeaderEditCommand{core::MLeaderEditCommand::Op::End, {}, 0.0, 0});
        done_ = true;
        return;
    }
    if (!remove_ && (up == "R" || up == "REMOVE" || up == "REMOVE LEADERS")) {
        remove_ = true;
        prompt(ctx);
        return;
    }
    if (remove_ && (up == "A" || up == "ADD" || up == "ADD LEADERS")) {
        remove_ = false;
        prompt(ctx);
        return;
    }
    if (const auto p = read_point(ctx, text)) {
        using Op = core::MLeaderEditCommand::Op;
        ctx.submit(core::MLeaderEditCommand{remove_ ? Op::Remove : Op::Add, *p, ctx.pick_radius(), ctx.group_id()});
        prompt(ctx);
    }
}

void MLeaderEditUiCommand::cancel(CommandContext& ctx) {
    ctx.submit(core::MLeaderEditCommand{core::MLeaderEditCommand::Op::End, {}, 0.0, 0});
    ctx.echo("*Cancel*");
    done_ = true;
}

void TableExportUiCommand::input(CommandContext& ctx, const std::string& text) {
    if (!pick_) {
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        pick_ = *p;
        if (has_file_window(ctx)) {
            const std::string path = ctx.view()->save_file_dialog("Comma delimited (*.csv)", "table.csv");
            if (!path.empty()) {
                ctx.submit(core::TableExportCommand{*pick_, ctx.pick_radius(), path});
            }
            done_ = true;
            return;
        }
        ctx.set_prompt("Enter file name: ");
        return;
    }
    const std::string t = trimmed(text);
    if (!t.empty()) {
        ctx.submit(core::TableExportCommand{*pick_, ctx.pick_radius(), typed_file(ctx, t)});
    }
    done_ = true;
}

void AttFileCommand::finish(CommandContext& ctx, const std::string& path) {
    if (in_) {
        ctx.submit(core::AttInCommand{path, ctx.group_id()});
    } else {
        ctx.submit(core::AttOutCommand{path});
    }
}

void AttFileCommand::input(CommandContext& ctx, const std::string& text) {
    if (asking_name_) {
        const std::string t = trimmed(text);
        if (!t.empty()) {
            finish(ctx, typed_file(ctx, t));
        }
        done_ = true;
        return;
    }
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        ask_file(ctx);
    }
}

void DataLinkUpdateUiCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Select an option [Update data link/Write data link] <Update data link>: ");
}

void DataLinkUpdateUiCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        after_select(ctx);
    }
}

void DataLinkUpdateUiCommand::after_select(CommandContext& ctx) {
    if (ctx.has_selection()) {
        core::DataLinkUpdateCommand c;
        c.write = write_;
        c.selection = true;
        c.group = ctx.group_id();
        ctx.submit(std::move(c));
    }
    done_ = true;
}

void DataLinkUpdateUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Option:
        if (u.empty() || u == "U" || u == "UPDATE" || u == "UPDATE DATA LINK") {
            write_ = false;
        } else if (u == "W" || u == "WRITE" || u == "WRITE DATA LINK") {
            write_ = true;
        } else {
            ctx.echo("Invalid option keyword.");
            start(ctx);
            return;
        }
        step_ = Step::Objects;
        select_.begin(ctx, write_ ? "Select objects: " : "Select objects or [Data link/all data linKs]: ");
        return;
    case Step::Objects:
        if (!write_ && (u == "D" || u == "DATA LINK")) {
            step_ = Step::LinkName;
            ctx.set_prompt("Enter data link name or [?]: ");
            return;
        }
        if (!write_ && (u == "K" || u == "ALL DATA LINKS")) {
            core::DataLinkUpdateCommand c;
            c.group = ctx.group_id();
            ctx.submit(std::move(c));
            done_ = true;
            return;
        }
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            after_select(ctx);
        }
        return;
    case Step::LinkName: {
        const std::vector<std::string> names = ctx.data_link_names();
        if (u == "?") {
            ctx.echo(names.empty() ? std::string("No data links in this drawing.") : "Data links:");
            for (const std::string& n : names) {
                ctx.echo("  " + n);
            }
            ctx.set_prompt("Enter data link name or [?]: ");
            return;
        }
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (std::none_of(names.begin(), names.end(), [&](const std::string& n) { return upper(n) == u; })) {
            ctx.echo("Data link \"" + t + "\" not found.");
            ctx.set_prompt("Enter data link name or [?]: ");
            return;
        }
        core::DataLinkUpdateCommand c;
        c.link = t;
        c.group = ctx.group_id();
        ctx.submit(std::move(c));
        done_ = true;
        return;
    }
    }
}

void DataLinkUpdateUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void ImageFrameCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter new value for IMAGEFRAME [0 hidden/1 shown and plotted/2 shown only] <" +
                   std::to_string(ctx.image_frame()) + ">: ");
}

void ImageFrameCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void ImageFrameCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    auto mode = static_cast<std::uint8_t>(ctx.image_frame());
    if (!t.empty()) {
        if (t != "0" && t != "1" && t != "2") {
            ctx.echo("Enter 0, 1 or 2.");
            return;
        }
        mode = static_cast<std::uint8_t>(t[0] - '0');
    }
    ctx.submit(core::SetImageFrameCommand{mode});
    done_ = true;
}

namespace {
std::string layout_list(CommandContext& ctx) {
    std::string out = "Model";
    for (const std::string& n : ctx.layout_names()) {
        out += ", " + n;
    }
    return out;
}
} // namespace

void LayoutCommand::start(CommandContext& ctx) {
    state_ = State::Option;
    ctx.set_prompt("Enter layout option [Copy/Delete/New/Rename/Set/?] <Set>: ");
}

void LayoutCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void LayoutCommand::input(CommandContext& ctx, const std::string& text) {
    using Op = core::LayoutCommand::Op;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Option:
        set_ = false;
        if (u == "?") {
            ctx.echo("Layouts: " + layout_list(ctx));
            ctx.set_prompt("Enter layout option [Copy/Delete/New/Rename/Set/?] <Set>: ");
            return;
        }
        if (u == "C" || u == "COPY") {
            op_ = Op::Copy;
            ctx.set_prompt("Enter name of layout to copy: ");
        } else if (u == "D" || u == "DELETE") {
            op_ = Op::Delete;
            ctx.set_prompt("Enter name of layout to delete: ");
        } else if (u == "N" || u == "NEW") {
            op_ = Op::New;
            ctx.set_prompt("Enter new layout name: ");
        } else if (u == "R" || u == "RENAME") {
            op_ = Op::Rename;
            ctx.set_prompt("Enter name of layout to rename: ");
        } else if (t.empty() || u == "S" || u == "SET") {
            set_ = true;
            ctx.set_prompt("Enter layout to make current (or Model) <" +
                           (ctx.layout_names().empty() ? std::string("Model") : ctx.layout_names().front()) +
                           ">: ");
        } else {
            ctx.echo("Enter Copy, Delete, New, Rename, Set or ?.");
            return;
        }
        state_ = State::Name;
        return;
    case State::Name:
        if (set_) {
            std::string want = t.empty() ? (ctx.layout_names().empty() ? std::string("Model")
                                                                       : ctx.layout_names().front())
                                         : t;
            if (upper(want) == "MODEL") {
                ctx.submit(core::SetActiveSpaceCommand{0, std::string()});
                done_ = true;
                return;
            }
            ctx.submit(core::SetActiveSpaceCommand{0, want}); // the engine resolves the name
            done_ = true;
            return;
        }
        if (t.empty()) {
            ctx.echo("A layout name is required.");
            return;
        }
        name_ = t;
        if (op_ == Op::New) {
            ctx.submit(core::LayoutCommand{Op::New, name_, std::string(), ctx.group_id()});
            done_ = true;
            return;
        }
        if (op_ == Op::Delete) {
            ctx.submit(core::LayoutCommand{Op::Delete, name_, std::string(), ctx.group_id()});
            done_ = true;
            return;
        }
        state_ = State::NewName;
        ctx.set_prompt(op_ == Op::Copy ? "Enter layout name for copy: " : "Enter new layout name: ");
        return;
    case State::NewName:
        if (t.empty()) {
            ctx.echo("A name is required.");
            return;
        }
        ctx.submit(core::LayoutCommand{op_, name_, t, ctx.group_id()});
        done_ = true;
        return;
    }
}

namespace {
/// PSPACE from a viewport edit: the model view on screen becomes the viewport's view.
void leave_mspace(CommandContext& ctx) {
    core::Vec2 center{};
    double scale = 0.0;
    if (ctx.view() == nullptr || !ctx.view()->current_view(center, scale)) {
        scale = 0.0; // keep the viewport's scale when there is no camera (headless)
    }
    ctx.submit(core::LeaveMspaceCommand{center, scale});
}
} // namespace

void ModelSpaceCommand::start(CommandContext& ctx) {
    if (ctx.mspace_active()) {
        leave_mspace(ctx);
        if (!to_paper_) {
            ctx.submit(core::SetActiveSpaceCommand{0, std::string()});
        }
    } else if (!to_paper_) {
        ctx.submit(core::SetActiveSpaceCommand{0, std::string()});
    } else if (ctx.active_space() != 0) {
        ctx.echo("Already in paper space.");
    } else {
        ctx.submit(core::SetActiveSpaceCommand{0xFF, std::string()}); // the engine picks the first layout
    }
    done_ = true;
}

void MspaceCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.mspace_active()) {
        ctx.echo("Already editing model space through a viewport; PSPACE returns to the sheet.");
        done_ = true;
        return;
    }
    if (ctx.active_space() == 0) {
        ctx.echo("MSPACE works on a layout with a viewport (double-click inside one).");
        done_ = true;
        return;
    }
    ctx.set_prompt("Select viewport (or double-click inside one): ");
}

void MspaceCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void MspaceCommand::input(CommandContext& ctx, const std::string& text) {
    if (const auto p = read_point(ctx, text)) {
        core::Vec2 center{};
        double ppm = 1.0;
        if (ctx.view() == nullptr || !ctx.view()->current_view(center, ppm) || ppm <= 0.0) {
            ppm = 1.0;
        }
        ctx.submit(core::EnterMspaceCommand{*p, ctx.pick_radius(), ppm});
        done_ = true;
    }
}

// ---------------------------------------------------------------------------
// VPORTS
// ---------------------------------------------------------------------------
namespace {
/// The live tiles, or one whole-window tile when the view cannot say.
std::vector<core::TiledViewport> live_tiles(CommandContext& ctx, int& active) {
    std::vector<core::TiledViewport> tiles = ctx.view() != nullptr ? ctx.view()->tiled_viewports()
                                                                   : std::vector<core::TiledViewport>{};
    active = ctx.view() != nullptr ? ctx.view()->active_tile() : 0;
    if (tiles.empty()) {
        tiles.push_back(core::TiledViewport{});
        active = 0;
    }
    if (active < 0 || static_cast<std::size_t>(active) >= tiles.size()) {
        active = 0;
    }
    return tiles;
}
/// The tile containing the point (window fractions), or none.
std::optional<std::size_t> tile_at(const std::vector<core::TiledViewport>& tiles, core::Vec2 p) {
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        const core::TiledViewport& t = tiles[i];
        if (p.x >= t.x0 && p.x <= t.x1 && p.y >= t.y0 && p.y <= t.y1) {
            return i;
        }
    }
    return std::nullopt;
}
} // namespace

void VportsCommand::prompt_option(CommandContext& ctx) {
    state_ = State::Option;
    ctx.set_prompt("Enter an option [Save/Restore/Delete/Join/SIngle/?/2/3/4] <3>: ");
}

void VportsCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.active_space() != 0 && !ctx.mspace_active()) {
        ctx.echo("VPORTS tiles the model-space window; a layout has MVIEW viewports instead.");
        done_ = true;
        return;
    }
    prompt_option(ctx);
}

void VportsCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void VportsCommand::apply_split(CommandContext& ctx, const char* kind) {
    int active = 0;
    std::vector<core::TiledViewport> tiles = live_tiles(ctx, active);
    const std::vector<core::TiledViewport> parts =
        core::split_vport(tiles[static_cast<std::size_t>(active)], kind);
    tiles.erase(tiles.begin() + active);
    tiles.insert(tiles.begin() + active, parts.begin(), parts.end());
    core::VportsCommand c;
    c.op = core::VportsCommand::Op::Set;
    c.tiles = std::move(tiles);
    c.active = active;
    ctx.submit(c);
    done_ = true;
}

void VportsCommand::input(CommandContext& ctx, const std::string& text) {
    using Op = core::VportsCommand::Op;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Option: {
        if (t.empty() || u == "3") {
            state_ = State::Three;
            ctx.set_prompt("Enter a configuration option [Horizontal/Vertical/Above/Below/Left/Right] <Right>: ");
            return;
        }
        if (u == "2") {
            state_ = State::Two;
            ctx.set_prompt("Enter a configuration option [Horizontal/Vertical] <Vertical>: ");
            return;
        }
        if (u == "4") {
            apply_split(ctx, "4");
            return;
        }
        if (u == "SI" || u == "SINGLE") {
            int active = 0;
            const std::vector<core::TiledViewport> tiles = live_tiles(ctx, active);
            core::TiledViewport one = tiles[static_cast<std::size_t>(active)];
            one.x0 = 0.0;
            one.y0 = 0.0;
            one.x1 = 1.0;
            one.y1 = 1.0;
            core::VportsCommand c;
            c.op = Op::Set;
            c.tiles = {one};
            ctx.submit(c);
            done_ = true;
            return;
        }
        if (u == "S" || u == "SAVE") {
            state_ = State::SaveName;
            ctx.set_prompt("Enter name for new viewport configuration: ");
            return;
        }
        if (u == "R" || u == "RESTORE") {
            state_ = State::RestoreName;
            ctx.set_prompt("Enter name of viewport configuration to restore: ");
            return;
        }
        if (u == "D" || u == "DELETE") {
            state_ = State::DeleteName;
            ctx.set_prompt("Enter name of viewport configuration to delete: ");
            return;
        }
        if (u == "J" || u == "JOIN") {
            int active = 0;
            if (live_tiles(ctx, active).size() < 2) {
                ctx.echo("Only one viewport: nothing to join.");
                return;
            }
            state_ = State::JoinDominant;
            ctx.set_prompt("Select dominant viewport <current>: ");
            return;
        }
        if (u == "?") {
            core::VportsCommand c;
            c.op = Op::List;
            ctx.submit(c);
            return;
        }
        ctx.echo("Enter S, R, D, J, SI, ?, 2, 3 or 4.");
        return;
    }
    case State::Two: {
        if (t.empty() || u == "V" || u == "VERTICAL") {
            apply_split(ctx, "2v");
        } else if (u == "H" || u == "HORIZONTAL") {
            apply_split(ctx, "2h");
        } else {
            ctx.echo("Enter H (horizontal) or V (vertical).");
        }
        return;
    }
    case State::Three: {
        if (t.empty() || u == "R" || u == "RIGHT") {
            apply_split(ctx, "3r");
        } else if (u == "L" || u == "LEFT") {
            apply_split(ctx, "3l");
        } else if (u == "A" || u == "ABOVE") {
            apply_split(ctx, "3a");
        } else if (u == "B" || u == "BELOW") {
            apply_split(ctx, "3b");
        } else if (u == "V" || u == "VERTICAL") {
            apply_split(ctx, "3v");
        } else if (u == "H" || u == "HORIZONTAL") {
            apply_split(ctx, "3h");
        } else {
            ctx.echo("Enter H, V, A, B, L or R.");
        }
        return;
    }
    case State::SaveName:
    case State::RestoreName:
    case State::DeleteName: {
        if (t.empty()) {
            prompt_option(ctx);
            return;
        }
        core::VportsCommand c;
        c.name = t;
        if (state_ == State::SaveName) {
            int active = 0;
            c.op = Op::Save;
            c.tiles = live_tiles(ctx, active);
        } else {
            c.op = state_ == State::RestoreName ? Op::Restore : Op::Delete;
        }
        ctx.submit(c);
        done_ = true;
        return;
    }
    case State::JoinDominant: {
        int active = 0;
        const std::vector<core::TiledViewport> tiles = live_tiles(ctx, active);
        dominant_ = static_cast<std::size_t>(active);
        if (!t.empty()) {
            // A point in window fractions (0..1) names a viewport, as the dialog would.
            const auto p = read_point(ctx, text);
            const auto hit = p ? tile_at(tiles, *p) : std::nullopt;
            if (!hit) {
                ctx.echo("Enter a point inside a viewport (window fractions, 0..1) or press Enter.");
                return;
            }
            dominant_ = *hit;
        }
        state_ = State::JoinOther;
        ctx.set_prompt("Select viewport to join: ");
        return;
    }
    case State::JoinOther: {
        int active = 0;
        std::vector<core::TiledViewport> tiles = live_tiles(ctx, active);
        const auto p = read_point(ctx, text);
        const auto hit = p ? tile_at(tiles, *p) : std::nullopt;
        if (!hit) {
            ctx.echo("Enter a point inside the viewport to join (window fractions, 0..1).");
            return;
        }
        if (!core::join_vports(tiles, dominant_, *hit)) {
            ctx.echo("The selected viewports do not form a rectangle.");
            done_ = true;
            return;
        }
        core::VportsCommand c;
        c.op = Op::Set;
        c.tiles = std::move(tiles);
        c.active = static_cast<int>(dominant_ < *hit ? dominant_ : dominant_ - 1);
        ctx.submit(c);
        done_ = true;
        return;
    }
    }
}

// ---------------------------------------------------------------------------
// EATTEDIT / BATTMAN (dialogs through the view)
// ---------------------------------------------------------------------------
void EatteditCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Select a block reference: ");
}

void EatteditCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void EatteditCommand::input(CommandContext& ctx, const std::string& text) {
    if (const auto p = read_point(ctx, text)) {
        if (ctx.view() != nullptr) {
            ctx.view()->attribute_editor_at(*p, ctx.pick_radius());
        }
        done_ = true;
        return;
    }
    if (trimmed(text).empty()) {
        done_ = true;
        return;
    }
    ctx.echo("Pick a block reference that has attributes.");
}

void BattmanCommand::start(CommandContext& ctx) {
    if (ctx.view() != nullptr) {
        ctx.view()->block_attribute_manager();
    }
    done_ = true;
}

void BattmanCommand::input(CommandContext&, const std::string&) {}

void BattmanCommand::cancel(CommandContext&) { done_ = true; }

// ---------------------------------------------------------------------------
// VPLAYER
// ---------------------------------------------------------------------------
namespace {
/// "walls, doors  TEXT" -> {"walls", "doors", "TEXT"}: layer lists are comma or space
/// separated, as at AutoCAD's layer-name prompts.
std::vector<std::string> split_layer_names(const std::string& text) {
    std::vector<std::string> out;
    std::string cur;
    for (const char ch : text) {
        if (ch == ',' || ch == ' ' || ch == '\t') {
            if (!cur.empty()) {
                out.push_back(cur);
                cur.clear();
            }
        } else {
            cur += ch;
        }
    }
    if (!cur.empty()) {
        out.push_back(cur);
    }
    return out;
}
} // namespace

void VplayerCommand::prompt_option(CommandContext& ctx) {
    state_ = State::Option;
    names_.clear();
    from_selection_ = false;
    default_mode_ = false;
    ctx.set_prompt("Enter an option [?/Freeze/Thaw/Reset/Newfrz/Vpvisdflt]: ");
}

void VplayerCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    prompt_option(ctx);
}

void VplayerCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void VplayerCommand::ask_target(CommandContext& ctx) {
    state_ = State::Target;
    ctx.set_prompt("Enter an option [All/Select/Current] <Current>: ");
}

void VplayerCommand::finish(CommandContext& ctx, core::SetViewportLayerFreezeCommand::Target target,
                            core::Vec2 pick) {
    core::SetViewportLayerFreezeCommand c;
    c.op = op_;
    c.target = target;
    c.pick = pick;
    c.pick_radius = ctx.pick_radius();
    c.layer_names = names_;
    c.from_selection = from_selection_;
    ctx.submit(c);
    prompt_option(ctx); // AutoCAD: VPLAYER returns to its option prompt until Enter
}

void VplayerCommand::input(CommandContext& ctx, const std::string& text) {
    using Op = core::SetViewportLayerFreezeCommand::Op;
    using Target = core::SetViewportLayerFreezeCommand::Target;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Option: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "?") {
            core::SetViewportLayerFreezeCommand c;
            c.op = Op::List;
            ctx.submit(c);
            return;
        }
        if (u == "F" || u == "FREEZE" || u == "T" || u == "THAW") {
            op_ = (u[0] == 'F') ? Op::Freeze : Op::Thaw;
            state_ = State::Layers;
            ctx.set_prompt(std::string("Enter layer name(s) to ") + (op_ == Op::Freeze ? "freeze" : "thaw") +
                           " or <select objects>: ");
            return;
        }
        if (u == "R" || u == "RESET") {
            op_ = Op::Reset;
            ask_target(ctx);
            return;
        }
        if (u == "N" || u == "NEWFRZ") {
            state_ = State::NewNames;
            ctx.set_prompt("Enter name(s) of new layers frozen in all viewports: ");
            return;
        }
        if (u == "V" || u == "VPVISDFLT") {
            state_ = State::DefaultLayers;
            ctx.set_prompt("Enter layer name(s) to change viewport visibility or <select objects>: ");
            return;
        }
        ctx.echo("Enter ?, F (freeze), T (thaw), R (reset), N (newfrz) or V (vpvisdflt).");
        return;
    }
    case State::Layers:
    case State::DefaultLayers: {
        default_mode_ = state_ == State::DefaultLayers;
        if (t.empty()) {
            state_ = State::SelectObjects;
            ctx.set_prompt("Select objects: ");
            return;
        }
        names_ = split_layer_names(t);
        if (default_mode_) {
            state_ = State::DefaultValue;
            ctx.set_prompt("Enter a viewport visibility [Frozen/Thawed] <Thawed>: ");
        } else {
            ask_target(ctx);
        }
        return;
    }
    case State::SelectObjects: {
        if (t.empty()) {
            if (!ctx.has_selection()) {
                ctx.echo("Nothing selected.");
                prompt_option(ctx);
                return;
            }
            from_selection_ = true;
            if (default_mode_) {
                state_ = State::DefaultValue;
                ctx.set_prompt("Enter a viewport visibility [Frozen/Thawed] <Thawed>: ");
            } else {
                ask_target(ctx);
            }
            return;
        }
        if (u == "ALL") {
            ctx.submit(core::SelectAllCommand{});
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            ctx.submit(core::SelectPickCommand{*p, ctx.pick_radius(), true, true});
            return;
        }
        ctx.echo("Pick objects, type ALL, or press Enter to finish.");
        return;
    }
    case State::Target: {
        if (t.empty() || u == "C" || u == "CURRENT") {
            finish(ctx, Target::Current, {});
        } else if (u == "A" || u == "ALL") {
            finish(ctx, Target::All, {});
        } else if (u == "S" || u == "SELECT") {
            state_ = State::PickViewport;
            ctx.set_prompt("Select viewport: ");
        } else {
            ctx.echo("Enter A (all), S (select) or C (current).");
        }
        return;
    }
    case State::PickViewport: {
        if (const auto p = read_point(ctx, text)) {
            finish(ctx, Target::Pick, *p);
            return;
        }
        ctx.echo("Pick a point inside the viewport (or on its frame).");
        return;
    }
    case State::NewNames: {
        if (!t.empty()) {
            core::SetViewportLayerFreezeCommand c;
            c.op = Op::Newfrz;
            c.layer_names = split_layer_names(t);
            ctx.submit(c);
        }
        prompt_option(ctx);
        return;
    }
    case State::DefaultValue: {
        core::SetViewportLayerFreezeCommand c;
        c.op = Op::VisDefault;
        c.layer_names = names_;
        c.from_selection = from_selection_;
        c.value = (u == "F" || u == "FROZEN");
        if (!t.empty() && !c.value && u != "T" && u != "THAWED") {
            ctx.echo("Enter F (frozen) or T (thawed).");
            return;
        }
        ctx.submit(c);
        prompt_option(ctx);
        return;
    }
    }
}

void ViewportOutlinePhase::begin(CommandContext& ctx) {
    points_.clear();
    bulges_.clear();
    arc_ = false;
    second_ = false;
    through_.reset();
    ctx.set_prompt("Specify start point: ");
}

void ViewportOutlinePhase::ask(CommandContext& ctx) {
    ctx.set_last_point(points_.back());
    ctx.set_preview({PreviewKind::Polyline, core::viewport::flatten(points_, bulges_, false,
                                                                    core::viewport::extents(points_, bulges_).width * 1e-3)});
    if (second_) {
        ctx.set_prompt(through_ ? "Specify end point of arc: " : "Specify second point on arc: ");
    } else if (arc_) {
        ctx.set_prompt(points_.size() >= 2 ? "Specify endpoint of arc or [CLose/Line/Second pt/Undo]: "
                                           : "Specify endpoint of arc or [Line/Second pt/Undo]: ");
    } else {
        ctx.set_prompt(points_.size() >= 3 ? "Specify next point or [Arc/Close/Undo] <Close>: "
                                           : "Specify next point or [Arc/Undo]: ");
    }
}

double ViewportOutlinePhase::tangent_bulge(core::Vec2 to) const {
    // The way the last side ends; to the right when there is none yet.
    double way = 0.0;
    if (!bulges_.empty()) {
        const core::Vec2 side = points_.back() - points_[points_.size() - 2];
        way = std::atan2(side.y, side.x) + 2.0 * std::atan(bulges_.back());
    }
    const core::Vec2 chord = to - points_.back();
    // The chord turns from the tangent by half the arc's sweep; the bulge is the tangent of a quarter.
    const double half = std::remainder(std::atan2(chord.y, chord.x) - way, 2.0 * core::kPi);
    return std::tan(std::clamp(half, -3.1, 3.1) * 0.5);
}

ViewportOutlinePhase::Result ViewportOutlinePhase::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    if (points_.empty()) {
        if (const auto p = read_point(ctx, text)) {
            points_.push_back(*p);
            ask(ctx);
        }
        return Result::Continue;
    }
    if ((t.empty() && !second_) || u == "CL" || u == "CLOSE" || (u == "C" && !arc_)) {
        if (points_.size() < 3 && (points_.size() < 2 || (!arc_ && bulges_.back() == 0.0))) {
            ctx.echo("A polygonal boundary needs at least three points.");
            return Result::Continue;
        }
        bulges_.push_back(arc_ ? tangent_bulge(points_.front()) : 0.0);
        if (std::all_of(bulges_.begin(), bulges_.end(), [](double b) { return b == 0.0; })) {
            bulges_.clear();
        }
        ctx.set_preview({});
        return Result::Done;
    }
    if (u == "U" || u == "UNDO") {
        if (second_) {
            second_ = false;
            through_.reset();
        } else {
            points_.pop_back();
            if (!bulges_.empty()) {
                bulges_.pop_back();
            }
        }
        if (points_.empty()) {
            ctx.set_preview({});
            ctx.set_prompt("Specify start point: ");
        } else {
            ask(ctx);
        }
        return Result::Continue;
    }
    if (!second_ && (u == "A" || u == "ARC" || u == "L" || u == "LINE")) {
        arc_ = u[0] == 'A';
        ask(ctx);
        return Result::Continue;
    }
    if (arc_ && !second_ && (u == "S" || u == "SECOND" || u == "SECOND PT")) {
        second_ = true;
        ask(ctx);
        return Result::Continue;
    }
    const auto p = read_point(ctx, text);
    if (!p || *p == points_.back()) {
        return Result::Continue;
    }
    if (second_ && !through_) {
        through_ = *p;
        ask(ctx);
        return Result::Continue;
    }
    bulges_.push_back(second_ ? core::bulge_through(points_.back(), *through_, *p) : arc_ ? tangent_bulge(*p) : 0.0);
    points_.push_back(*p);
    second_ = false;
    through_.reset();
    ask(ctx);
    return Result::Continue;
}

void VpclipUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.active_space() == 0) {
        ctx.echo("VPCLIP works on a layout: pick a layout tab (or LAYOUT Set) first.");
        done_ = true;
        return;
    }
    ctx.set_prompt("Select viewport to clip: ");
}

void VpclipUiCommand::cancel(CommandContext& ctx) {
    ctx.set_preview({});
    ctx.echo("*Cancel*");
    done_ = true;
}

void VpclipUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    core::ViewportBoundaryCommand c;
    c.viewport = pick_;
    c.pick_radius = ctx.pick_radius();
    c.group = ctx.group_id();
    switch (state_) {
    case State::Viewport:
        if (const auto p = read_point(ctx, text)) {
            pick_ = *p;
            state_ = State::Object;
            ctx.set_prompt("Select clipping object or [Polygonal/Delete] <Polygonal>: ");
        }
        return;
    case State::Object:
        if (t.empty() || u == "P" || u == "POLYGONAL") {
            state_ = State::Outline;
            outline_.begin(ctx);
            return;
        }
        if (u == "D" || u == "DELETE") {
            c.remove = true;
        } else if (const auto p = read_point(ctx, text)) {
            c.object = *p;
        } else {
            return;
        }
        break;
    case State::Outline:
        if (outline_.input(ctx, text) != ViewportOutlinePhase::Result::Done) {
            return;
        }
        c.points = outline_.points();
        c.bulges = outline_.bulges();
        break;
    }
    ctx.submit(std::move(c));
    done_ = true;
}

void MviewCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::First;
    if (ctx.active_space() == 0) {
        ctx.echo("MVIEW works on a layout: pick a layout tab (or LAYOUT Set) first.");
        done_ = true;
        return;
    }
    ctx.set_prompt("Specify corner of viewport or [ON/OFF/Fit/Scale/Center/Lock/Object/Polygonal] <Fit>: ");
}

void MviewCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.set_preview({});
    done_ = true;
}

void MviewCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::First:
        if (t.empty() || u == "F" || u == "FIT") {
            ctx.submit(core::CreateViewportCommand{{}, {}, true, ctx.group_id()});
            done_ = true;
            return;
        }
        if (u == "ON" || u == "OFF") {
            on_ = u == "ON" ? 1 : 0;
            state_ = State::PickOnOff;
            ctx.set_prompt("Select viewport: ");
            return;
        }
        if (u == "S" || u == "SCALE") {
            state_ = State::PickScale;
            ctx.set_prompt("Select viewport: ");
            return;
        }
        if (u == "C" || u == "CENTER") {
            state_ = State::PickCenter;
            ctx.set_prompt("Select viewport: ");
            return;
        }
        if (u == "L" || u == "LOCK") {
            state_ = State::LockMode;
            ctx.set_prompt("Viewport view locking [ON/OFF] <ON>: ");
            return;
        }
        if (u == "O" || u == "OBJECT") {
            state_ = State::Object;
            ctx.set_prompt("Select object to clip viewport: ");
            return;
        }
        if (u == "P" || u == "POLYGONAL") {
            state_ = State::Outline;
            outline_.begin(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            ctx.set_last_point(*p);
            state_ = State::Second;
            ctx.set_preview({PreviewKind::Rectangle, {first_}});
            ctx.set_prompt("Specify opposite corner: ");
        }
        return;
    case State::Second:
        if (const auto p = read_point(ctx, text)) {
            ctx.set_preview({});
            ctx.submit(core::CreateViewportCommand{first_, *p, false, ctx.group_id()});
            done_ = true;
        }
        return;
    case State::PickOnOff:
        if (const auto p = read_point(ctx, text)) {
            ctx.submit(core::SetViewportViewCommand{*p, ctx.pick_radius(), on_, 0.0, std::nullopt, ctx.group_id()});
            done_ = true;
        }
        return;
    case State::LockMode:
        if (!t.empty() && u != "ON" && u != "OFF") {
            ctx.echo("Enter ON or OFF.");
            return;
        }
        on_ = u == "OFF" ? 0 : 1;
        state_ = State::PickLock;
        ctx.set_prompt("Select viewport: ");
        return;
    case State::PickLock:
        if (const auto p = read_point(ctx, text)) {
            core::SetViewportViewCommand c;
            c.pick = *p;
            c.pick_radius = ctx.pick_radius();
            c.group = ctx.group_id();
            c.lock = on_;
            ctx.submit(c);
            done_ = true;
        }
        return;
    case State::Object:
    case State::Outline: {
        core::ViewportBoundaryCommand c;
        c.pick_radius = ctx.pick_radius();
        c.group = ctx.group_id();
        if (state_ == State::Outline) {
            if (outline_.input(ctx, text) != ViewportOutlinePhase::Result::Done) {
                return;
            }
            c.points = outline_.points();
            c.bulges = outline_.bulges();
        } else if (const auto p = read_point(ctx, text)) {
            c.object = *p;
        } else {
            return;
        }
        ctx.submit(std::move(c));
        done_ = true;
        return;
    }
    case State::PickScale:
        if (const auto p = read_point(ctx, text)) {
            pick_ = *p;
            state_ = State::Scale;
            ctx.set_prompt("Enter viewport scale (paper mm per model unit, e.g. 0.5 for 1:2): ");
        }
        return;
    case State::Scale: {
        double v = 0.0;
        if (!parse_number(t, v) || v <= 0.0) {
            ctx.echo("Enter a scale greater than 0.");
            return;
        }
        ctx.submit(core::SetViewportViewCommand{pick_, ctx.pick_radius(), -1, v, std::nullopt, ctx.group_id()});
        done_ = true;
        return;
    }
    case State::PickCenter:
        if (const auto p = read_point(ctx, text)) {
            pick_ = *p;
            state_ = State::Center;
            ctx.set_prompt("Specify the model point to show at the viewport's centre: ");
        }
        return;
    case State::Center:
        if (const auto p = read_point(ctx, text)) {
            ctx.submit(core::SetViewportViewCommand{pick_, ctx.pick_radius(), -1, 0.0, *p, ctx.group_id()});
            done_ = true;
        }
        return;
    }
}

void XrefCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Option;
    ctx.set_prompt("Enter an option [?/Attach/Bind/Detach/Overlay/Path/pAthtype/Reload/Type/Unload] <Attach>: ");
}

void XrefCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void XrefCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Option:
        if (u == "?") {
            ctx.submit(core::XrefListCommand{});
            done_ = true;
            return;
        }
        if (u == "D" || u == "DETACH" || u == "R" || u == "RELOAD" || u == "B" || u == "BIND" || u == "P" || u == "PATH" ||
            u == "U" || u == "UNLOAD" || u == "T" || u == "TYPE" || u == "AT" || u == "PATHTYPE") {
            op_ = u == "AT" || u == "PATHTYPE" ? Op::PathType
                  : u[0] == 'D'                ? Op::Detach
                  : u[0] == 'B'                ? Op::Bind
                  : u[0] == 'P'                ? Op::Path
                  : u[0] == 'U'                ? Op::Unload
                  : u[0] == 'T'                ? Op::Type
                                               : Op::Reload;
            state_ = State::Name;
            ctx.set_prompt(op_ == Op::Detach ? "Enter xref name to detach: "
                           : op_ == Op::Bind ? "Enter xref name to bind, or * for all: "
                           : op_ == Op::Path ? "Enter xref name to edit its path: "
                           : op_ == Op::Unload ? "Enter xref name to unload, or * for all: "
                           : op_ == Op::Type || op_ == Op::PathType ? "Enter xref name to change, or * for all: "
                                             : "Enter xref name to reload <all>: ");
            return;
        }
        overlay_ = u == "O" || u == "OVERLAY";
        if (!(t.empty() || overlay_ || u == "A" || u == "ATTACH")) {
            ctx.echo("Enter ?, Attach, Bind, Detach, Overlay, Path, pAthtype, Reload, Type or Unload.");
            return;
        }
        state_ = State::File;
        ctx.set_prompt("Enter drawing file name (~ for the file dialog): ");
        return;
    case State::File:
        if (t == "~" || t.empty()) {
            path_ = ctx.view() != nullptr
                        ? ctx.view()->open_file_dialog("Drawings (*.musa *.dxf);;All files (*)")
                        : std::string();
            if (path_.empty()) {
                if (t.empty()) {
                    ctx.echo("A file name is required (~ opens the file dialog).");
                    return;
                }
                ctx.echo("*Cancel*");
                done_ = true;
                return;
            }
        } else {
            path_ = t;
        }
        state_ = State::Point;
        ctx.set_prompt("Specify insertion point <0,0>: ");
        return;
    case State::Point:
        if (t.empty()) {
            pos_ = {0.0, 0.0};
        } else if (const auto p = read_point(ctx, text)) {
            pos_ = *p;
        } else {
            return;
        }
        ctx.set_last_point(pos_);
        state_ = State::Scale;
        ctx.set_prompt("Specify scale factor <1>: ");
        return;
    case State::Scale: {
        if (!t.empty()) {
            double v = 0.0;
            if (!parse_number(t, v) || v <= 0.0) {
                ctx.echo("Enter a scale factor greater than 0.");
                return;
            }
            scale_ = v;
        }
        state_ = State::Rotation;
        ctx.set_prompt("Specify rotation angle <0>: ");
        return;
    }
    case State::Rotation: {
        double deg = 0.0;
        if (!t.empty() && !parse_number(t, deg)) {
            ctx.echo("Enter an angle in degrees.");
            return;
        }
        ctx.submit(core::XrefAttachCommand{path_, pos_, scale_, typed_direction(ctx, deg), ctx.group_id(), overlay_});
        done_ = true;
        return;
    }
    case State::Name:
        if (op_ == Op::Reload) {
            ctx.submit(core::XrefReloadCommand{t, ctx.group_id()});
            done_ = true;
            return;
        }
        if (t.empty()) {
            ctx.echo("An xref name is required.");
            return;
        }
        if (op_ == Op::Detach) {
            ctx.submit(core::XrefDetachCommand{t, ctx.group_id()});
            done_ = true;
            return;
        }
        if (op_ == Op::Unload) {
            ctx.submit(core::XrefModeCommand{t, core::XrefModeCommand::Mode::Unload, ctx.group_id()});
            done_ = true;
            return;
        }
        name_ = t;
        if (op_ == Op::Type || op_ == Op::PathType) {
            state_ = State::Mode;
            ctx.set_prompt(op_ == Op::Type ? "Enter reference type [Attachment/Overlay]: "
                                           : "Enter path type [Full/Relative/None]: ");
            return;
        }
        state_ = op_ == Op::Bind ? State::BindType : State::NewPath;
        ctx.set_prompt(op_ == Op::Bind ? "Enter bind type [Bind/Insert] <Bind>: "
                                       : "Enter new path (~ for the file dialog): ");
        return;
    case State::Mode: {
        using Mode = core::XrefModeCommand::Mode;
        std::optional<Mode> mode;
        if (op_ == Op::Type) {
            if (u == "A" || u == "ATTACHMENT") {
                mode = Mode::Attachment;
            } else if (u == "O" || u == "OVERLAY") {
                mode = Mode::Overlay;
            }
        } else if (u == "F" || u == "FULL") {
            mode = Mode::FullPath;
        } else if (u == "R" || u == "RELATIVE") {
            mode = Mode::RelativePath;
        } else if (u == "N" || u == "NONE") {
            mode = Mode::NoPath;
        }
        if (!mode) {
            ctx.echo(op_ == Op::Type ? "Enter Attachment or Overlay." : "Enter Full, Relative or None.");
            return;
        }
        ctx.submit(core::XrefModeCommand{name_, *mode, ctx.group_id()});
        done_ = true;
        return;
    }
    case State::BindType:
        if (!(u.empty() || u == "B" || u == "BIND" || u == "I" || u == "INSERT")) {
            ctx.echo("Enter Bind or Insert.");
            return;
        }
        ctx.submit(core::XrefBindCommand{name_, u == "I" || u == "INSERT", ctx.group_id()});
        done_ = true;
        return;
    case State::NewPath: {
        std::string file = t;
        if (t == "~") {
            file = ctx.view() != nullptr ? ctx.view()->open_file_dialog("Drawings (*.musa *.dxf);;All files (*)")
                                         : std::string();
        }
        if (file.empty()) {
            ctx.echo(t.empty() ? "A file name is required (~ opens the file dialog)." : "*Cancel*");
            done_ = !t.empty();
            return;
        }
        ctx.submit(core::XrefPathCommand{name_, file, ctx.group_id()});
        done_ = true;
        return;
    }
    }
}

void AttdispCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter attribute visibility setting [Normal/ON/OFF] <Normal>: ");
}

void AttdispCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void AttdispCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    std::uint8_t mode = 0;
    if (u == "ON") {
        mode = 1;
    } else if (u == "OFF") {
        mode = 2;
    } else if (!(u.empty() || u == "N" || u == "NORMAL")) {
        ctx.echo("Enter Normal, ON or OFF.");
        return;
    }
    ctx.submit(core::SetAttDispCommand{mode});
    done_ = true;
}

void AtteditCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Pick;
    ctx.set_prompt("Select block reference: ");
}

void AtteditCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void AtteditCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    switch (state_) {
    case State::Pick:
        if (const auto p = read_point(ctx, text)) {
            pick_ = *p;
            state_ = State::Tag;
            ctx.set_prompt("Enter attribute tag to change <all>: ");
        }
        return;
    case State::Tag:
        tag_ = upper(t);
        state_ = State::Value;
        ctx.set_prompt("Enter new attribute value: ");
        return;
    case State::Value:
        ctx.submit(core::SetInsertAttribCommand{pick_, ctx.pick_radius(), tag_, t, ctx.group_id()});
        done_ = true;
        return;
    }
}

void WblockCommand::start(CommandContext& ctx) {
    state_ = State::Name;
    ctx.set_prompt("Enter name of existing block or [?/* (whole drawing)] <*>: ");
}

void WblockCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void WblockCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (state_ == State::Name) {
        if (t == "?") {
            echo_block_names(ctx);
            return;
        }
        name_ = (t.empty() || t == "*") ? std::string() : t;
        state_ = State::Path;
        ctx.set_prompt("Specify output file (.musa): ");
        return;
    }
    if (t.empty()) {
        ctx.echo("A file name is required.");
        return;
    }
    ctx.submit(core::WriteBlockCommand{name_, t});
    done_ = true;
}

void RegenCommand::start(CommandContext& ctx) {
    ctx.submit(core::RegenCommand{});
    done_ = true;
}

void RegenCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// STYLE (-STYLE): the command-line flow, prompt by prompt
// ---------------------------------------------------------------------------
void StyleCommand::start(CommandContext& ctx) {
    if (dialog_ && ctx.view() != nullptr && ctx.view()->text_style_dialog()) {
        done_ = true; // the Text Style window does the rest
        return;
    }
    state_ = State::Name;
    const std::vector<core::TextStyle> styles = ctx.text_styles();
    const std::uint16_t cur = ctx.current_text_style();
    const std::string cur_name = cur < styles.size() ? styles[cur].name : "Standard";
    ctx.echo("Current text style: \"" + cur_name + "\"");
    ctx.set_prompt("Enter name of text style or [?] <" + cur_name + ">: ");
}

void StyleCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void StyleCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    double v = 0.0;
    switch (state_) {
    case State::Name: {
        const std::vector<core::TextStyle> styles = ctx.text_styles();
        if (u == "?") {
            std::string line = "Text styles:";
            for (const core::TextStyle& s : styles) {
                line += " \"" + s.name + "\"";
            }
            ctx.echo(styles.empty() ? "Text styles: \"Standard\"" : line);
            return;
        }
        const std::uint16_t cur = ctx.current_text_style();
        std::string name = t.empty() ? (cur < styles.size() ? styles[cur].name : "Standard") : t;
        bool found = false;
        for (const core::TextStyle& s : styles) {
            if (core::same_table_name(s.name, name)) { // names are not case-sensitive; it keeps its spelling
                ts_ = s;
                found = true;
            }
        }
        if (!found) {
            ts_ = core::TextStyle{};
            ts_.name = name;
            ctx.echo("New style.");
        }
        state_ = State::Font;
        ctx.set_prompt("Specify full font name or font filename (TTF or SHX) <" +
                       (ts_.font.empty() ? std::string("txt") : ts_.font) + ">: ");
        return;
    }
    case State::Font:
        if (!t.empty()) {
            ts_.font = (u == "TXT" || u == "TXT.SHX") ? std::string{} : t;
        }
        state_ = State::Height;
        ctx.set_prompt((ts_.annotative ? "Specify paper text height or [Annotative] <" : "Specify height of text or [Annotative] <") +
                       fmt4(ts_.height) + ">: ");
        return;
    case State::Height:
        if (u == "A" || u == "ANNOTATIVE") {
            ts_.annotative = !ts_.annotative;
            ctx.echo(ts_.annotative ? "The style is annotative." : "The style is not annotative.");
            ctx.set_prompt((ts_.annotative ? "Specify paper text height or [Annotative] <" : "Specify height of text or [Annotative] <") +
                           fmt4(ts_.height) + ">: ");
            return;
        }
        if (!t.empty()) {
            if (!parse_number(t, v) || v < 0.0) {
                ctx.echo("Enter a height of 0 (not fixed) or more.");
                return;
            }
            ts_.height = v;
        }
        state_ = State::Width;
        ctx.set_prompt("Specify width factor <" + fmt4(ts_.width_factor) + ">: ");
        return;
    case State::Width:
        if (!t.empty()) {
            if (!parse_number(t, v) || v <= 0.0) {
                ctx.echo("Enter a width factor greater than 0.");
                return;
            }
            ts_.width_factor = v;
        }
        state_ = State::Oblique;
        ctx.set_prompt("Specify obliquing angle <" + fmt4(core::to_degrees(ts_.oblique)) + ">: ");
        return;
    case State::Oblique:
        if (!t.empty()) {
            if (!parse_number(t, v) || v <= -85.0 || v >= 85.0) {
                ctx.echo("Enter an angle between -85 and 85 degrees.");
                return;
            }
            ts_.oblique = core::to_radians(v);
        }
        state_ = State::Backwards;
        ctx.set_prompt("Display text backwards? [Yes/No] <N>: ");
        return;
    case State::Backwards:
    case State::Upside:
    case State::Vertical:
        if (!t.empty() && u != "Y" && u != "YES" && u != "N" && u != "NO") {
            ctx.echo("Enter Yes or No.");
            return;
        }
        if (state_ == State::Backwards) {
            ts_.backwards = u == "Y" || u == "YES";
        } else if (state_ == State::Upside) {
            ts_.upside_down = u == "Y" || u == "YES";
        } else {
            ts_.vertical = u == "Y" || u == "YES";
        }
        if (state_ == State::Backwards) {
            state_ = State::Upside;
            ctx.set_prompt("Display text upside-down? [Yes/No] <N>: ");
            return;
        }
        if (state_ == State::Upside) {
            state_ = State::Vertical;
            if (!ts_.font.empty() && !upper(ts_.font).ends_with(".SHX")) {
                ts_.vertical = false; // TrueType letters stay side by side, as in AutoCAD
                ctx.submit(core::SetTextStyleCommand{ts_, true});
                done_ = true;
                return;
            }
            ctx.set_prompt("Vertical? [Yes/No] <N>: ");
            return;
        }
        ctx.submit(core::SetTextStyleCommand{ts_, true});
        done_ = true;
        return;
    }
}

// ---------------------------------------------------------------------------
// UNITS (-UNITS): the command-line flow, prompt by prompt
// ---------------------------------------------------------------------------
void UnitsCommand::prompts(CommandContext& ctx) {
    ctx.echo("Report formats:      (Examples)");
    ctx.echo("1.  Scientific       1.55E+01");
    ctx.echo("2.  Decimal          15.50");
    ctx.echo("3.  Engineering      1'-3.50\"");
    ctx.echo("4.  Architectural    1'-3 1/2\"");
    ctx.echo("5.  Fractional       15 1/2");
    ctx.set_prompt("Enter choice, 1 to 5 <" + std::to_string(static_cast<int>(u_.linear)) + ">: ");
}

void UnitsCommand::start(CommandContext& ctx) {
    u_ = ctx.units();
    if (dialog_ && ctx.view() != nullptr && ctx.view()->units_dialog()) {
        done_ = true; // the Drawing Units dialog does the rest
        return;
    }
    state_ = State::Linear;
    prompts(ctx);
}

void UnitsCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void UnitsCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    double v = 0.0;
    const bool fractional = u_.linear == core::LinearFormat::Architectural || u_.linear == core::LinearFormat::Fractional;
    switch (state_) {
    case State::Linear:
        if (u == "S" || u == "SCIENTIFIC" || u == "1") {
            u_.linear = core::LinearFormat::Scientific;
        } else if (u == "D" || u == "DECIMAL" || u == "2") {
            u_.linear = core::LinearFormat::Decimal;
        } else if (u == "E" || u == "ENGINEERING" || u == "3") {
            u_.linear = core::LinearFormat::Engineering;
        } else if (u == "A" || u == "ARCHITECTURAL" || u == "4") {
            u_.linear = core::LinearFormat::Architectural;
        } else if (u == "F" || u == "FRACTIONAL" || u == "5") {
            u_.linear = core::LinearFormat::Fractional;
        } else if (!t.empty()) {
            ctx.echo("Enter a choice from 1 to 5.");
            return;
        }
        state_ = State::LinearPrecision;
        if (u_.linear == core::LinearFormat::Architectural || u_.linear == core::LinearFormat::Fractional) {
            ctx.set_prompt("Enter denominator of smallest fraction to display (1, 2, 4, 8, 16, 32, 64, 128, or 256) <" +
                           std::to_string(1 << std::min<int>(u_.linear_precision, 8)) + ">: ");
        } else {
            ctx.set_prompt("Enter number of digits to right of decimal point (0 to 8) <" +
                           std::to_string(u_.linear_precision) + ">: ");
        }
        return;
    case State::LinearPrecision:
        if (!t.empty()) {
            if (!parse_number(t, v) || v < 0.0) {
                ctx.echo(fractional ? "Enter 1, 2, 4, 8, 16, 32, 64, 128 or 256." : "Enter a value from 0 to 8.");
                return;
            }
            if (fractional) {
                int n = 0;
                while (n < 8 && (1 << n) < static_cast<int>(v)) {
                    ++n;
                }
                if ((1 << n) != static_cast<int>(v)) {
                    ctx.echo("Enter 1, 2, 4, 8, 16, 32, 64, 128 or 256.");
                    return;
                }
                u_.linear_precision = static_cast<std::uint8_t>(n);
            } else {
                if (v > 8.0) {
                    ctx.echo("Enter a value from 0 to 8.");
                    return;
                }
                u_.linear_precision = static_cast<std::uint8_t>(v);
            }
        }
        state_ = State::Angular;
        ctx.echo("Systems of angle measure:      (Examples)");
        ctx.echo("1.  Decimal degrees          45.0000");
        ctx.echo("2.  Degrees/minutes/seconds  45d0'0\"");
        ctx.echo("3.  Grads                    50.0000g");
        ctx.echo("4.  Radians                  0.7854r");
        ctx.echo("5.  Surveyor's units         N 45d0'0\" E");
        ctx.set_prompt("Enter choice, 1 to 5 <" + std::to_string(static_cast<int>(u_.angular) + 1) + ">: ");
        return;
    case State::Angular:
        if (u == "D" || u == "DECIMAL DEGREES" || u == "1") {
            u_.angular = core::AngleFormat::DecimalDegrees;
        } else if (u == "DMS" || u == "DEG-MIN-SEC" || u == "M" || u == "2") {
            u_.angular = core::AngleFormat::DegMinSec;
        } else if (u == "G" || u == "GRADS" || u == "3") {
            u_.angular = core::AngleFormat::Grads;
        } else if (u == "R" || u == "RADIANS" || u == "4") {
            u_.angular = core::AngleFormat::Radians;
        } else if (u == "S" || u == "SURVEYOR" || u == "5") {
            u_.angular = core::AngleFormat::Surveyor;
        } else if (!t.empty()) {
            ctx.echo("Enter a choice from 1 to 5.");
            return;
        }
        state_ = State::AngularPrecision;
        ctx.set_prompt("Enter number of fractional places for display of angles (0 to 8) <" +
                       std::to_string(u_.angular_precision) + ">: ");
        return;
    case State::AngularPrecision:
        if (!t.empty()) {
            if (!parse_number(t, v) || v < 0.0 || v > 8.0) {
                ctx.echo("Enter a value from 0 to 8.");
                return;
            }
            u_.angular_precision = static_cast<std::uint8_t>(v);
        }
        state_ = State::Base;
        ctx.echo("Direction for angle 0:");
        ctx.echo("   East    3 o'clock =    0");
        ctx.echo("   North  12 o'clock =   90");
        ctx.echo("   West    9 o'clock =  180");
        ctx.echo("   South   6 o'clock =  270");
        ctx.set_prompt("Enter direction for angle 0 <" + fmt4(core::to_degrees(u_.base_angle)) + ">: ");
        return;
    case State::Base:
        if (!t.empty()) {
            if (!parse_number(t, v)) {
                ctx.echo("Enter an angle in degrees.");
                return;
            }
            u_.base_angle = core::to_radians(v);
        }
        state_ = State::Clockwise;
        ctx.set_prompt(std::string("Do you want angles measured clockwise? [Yes/No] <") + (u_.clockwise ? "Y" : "N") + ">: ");
        return;
    case State::Clockwise:
        if (u == "Y" || u == "YES") {
            u_.clockwise = true;
        } else if (u == "N" || u == "NO") {
            u_.clockwise = false;
        } else if (!t.empty()) {
            ctx.echo("Enter Yes or No.");
            return;
        }
        ctx.submit(core::SetUnitsCommand{u_});
        done_ = true;
        return;
    }
}

void InsunitsCommand::start(CommandContext& ctx) {
    const core::DrawingUnits u = ctx.units();
    ctx.set_prompt("Enter new value for INSUNITS <" + std::to_string(u.insunits) + ">: ");
}

void InsunitsCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    core::DrawingUnits u = ctx.units();
    if (!t.empty()) {
        double v = 0.0;
        if (!parse_number(t, v) || v < 0.0 || v > 20.0 || v != std::floor(v)) {
            ctx.echo("Enter a value from 0 to 20 (0 unitless, 1 inches, 2 feet, 4 millimeters, 5 centimeters, 6 meters ...).");
            return;
        }
        u.insunits = static_cast<std::uint8_t>(v);
        ctx.submit(core::SetUnitsCommand{u});
        ctx.echo(std::string("INSUNITS = ") + std::to_string(u.insunits) + " (" + core::units::insunits_name(u.insunits) + ")");
    }
    done_ = true;
}

void InsunitsCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// AUDIT
// ---------------------------------------------------------------------------
void AuditDrawingCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Fix any errors detected? [Yes/No] <N>: ");
}

void AuditDrawingCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void AuditDrawingCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    bool fix = false;
    if (u == "Y" || u == "YES") {
        fix = true;
    } else if (!u.empty() && u != "N" && u != "NO") {
        ctx.echo("Enter Yes or No.");
        return;
    }
    ctx.submit(core::AuditCommand{fix, ctx.group_id()});
    done_ = true;
}

// ---------------------------------------------------------------------------
// XLINE / RAY: construction lines
// ---------------------------------------------------------------------------
void XlineCommand::emit(CommandContext& ctx, core::Vec2 base, core::Vec2 dir) {
    if (core::length(dir) < 1e-9) {
        return;
    }
    ctx.submit(core::AddXlineCommand{base, core::normalized(dir), ray_, ctx.group_id(), {}});
}

void XlineCommand::preview(CommandContext& ctx, int mode) {
    PreviewSpec pv;
    pv.kind = PreviewKind::Xline;
    pv.xline_mode = mode;
    pv.xline_ray = ray_;
    pv.xline_angle = angle_;
    if (const double axis = ctx.ucs().angle; axis != 0.0 && (mode == 1 || mode == 2)) {
        pv.xline_mode = 3; // horizontal and vertical are the UCS's
        pv.xline_angle = axis + (mode == 2 ? core::kHalfPi : 0.0);
    }
    if (mode == 0) {
        pv.points = {root_};
    } else if (mode == 4) {
        pv.points = {bvertex_, bstart_};
    }
    ctx.set_preview(pv);
}

void XlineCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::First;
    mode_ = 0;
    if (ray_) {
        ctx.set_prompt("Specify start point: ");
    } else {
        ctx.set_prompt("Specify a point or [Hor/Ver/Ang/Bisect/Offset]: ");
    }
}

void XlineCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    double v = 0.0;
    switch (state_) {
    case State::First: {
        if (!ray_) {
            if (u == "H" || u == "HOR") {
                mode_ = 1;
                state_ = State::Through;
                preview(ctx, 1);
                ctx.set_prompt("Specify through point: ");
                return;
            }
            if (u == "V" || u == "VER") {
                mode_ = 2;
                state_ = State::Through;
                preview(ctx, 2);
                ctx.set_prompt("Specify through point: ");
                return;
            }
            if (u == "A" || u == "ANG") {
                state_ = State::Angle;
                ctx.set_prompt("Enter angle of xline (0) or [Reference]: ");
                return;
            }
            if (u == "B" || u == "BISECT") {
                state_ = State::BisectVertex;
                ctx.set_prompt("Specify angle vertex point: ");
                return;
            }
            if (u == "O" || u == "OFFSET") {
                state_ = State::OffsetDist;
                ctx.set_prompt("Specify offset distance or [Through] <" +
                               (s_offset_ > 0.0 ? core::units::format_length(s_offset_, ctx.units()) : std::string("Through")) +
                               ">: ");
                return;
            }
        }
        if (const auto p = read_point(ctx, text)) {
            root_ = *p;
            ctx.set_last_point(*p);
            state_ = State::Through;
            preview(ctx, 0);
            ctx.set_prompt("Specify through point: ");
        }
        return;
    }
    case State::Angle: {
        if (u == "R" || u == "REFERENCE") {
            state_ = State::RefLine;
            ctx.set_prompt("Select a line object: ");
            return;
        }
        double deg = 0.0;
        if (!t.empty() && !parse_number(t, deg)) {
            ctx.echo("Enter an angle in degrees.");
            return;
        }
        angle_ = typed_direction(ctx, deg);
        mode_ = 3;
        state_ = State::Through;
        preview(ctx, 3);
        ctx.set_prompt("Specify through point: ");
        return;
    }
    case State::RefLine:
        if (const auto p = read_point(ctx, text)) {
            ref_pick_ = *p;
            state_ = State::RefAngle;
            ctx.set_prompt("Enter angle of xline <0>: ");
        }
        return;
    case State::RefAngle: {
        double deg = 0.0;
        if (!t.empty() && !parse_number(t, deg)) {
            ctx.echo("Enter an angle in degrees.");
            return;
        }
        angle_ = core::to_radians(deg);
        mode_ = 4; // relative to the reference line: the engine resolves it per point
        state_ = State::Through;
        ctx.clear_preview();
        ctx.set_prompt("Specify through point: ");
        return;
    }
    case State::Through: {
        if (t.empty()) {
            done_ = true; // Enter ends the repeating family, as in AutoCAD
            return;
        }
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        if (mode_ == 4) {
            ctx.submit(core::XlineReferenceCommand{*p, ref_pick_, ctx.pick_radius(), angle_, ctx.group_id()});
            ctx.set_prompt("Specify through point: ");
            return;
        }
        core::Vec2 base = *p;
        core::Vec2 dir;
        if (mode_ == 1) {
            dir = ctx.ucs().turn_to_world({1.0, 0.0});
        } else if (mode_ == 2) {
            dir = ctx.ucs().turn_to_world({0.0, 1.0});
        } else if (mode_ == 3) {
            dir = {std::cos(angle_), std::sin(angle_)};
        } else {
            // Two-point / RAY: the line runs through the root toward this point.
            base = root_;
            dir = *p - root_;
            if (core::length_squared(dir) <= 1e-24) {
                ctx.echo("The through point must differ from the first point.");
                return;
            }
        }
        emit(ctx, base, dir);
        // XLINE repeats through the SAME root; the Hor/Ver/Ang families repeat at new
        // points; RAY keeps its start. Enter (empty) ends it.
        if (ray_ || mode_ == 0) {
            ctx.set_last_point(root_);
        }
        ctx.set_prompt("Specify through point: ");
        return;
    }
    case State::BisectVertex:
        if (const auto p = read_point(ctx, text)) {
            bvertex_ = *p;
            ctx.set_last_point(*p);
            state_ = State::BisectStart;
            ctx.set_preview({PreviewKind::Segment, {bvertex_}});
            ctx.set_prompt("Specify angle start point: ");
        }
        return;
    case State::BisectStart:
        if (const auto p = read_point(ctx, text)) {
            bstart_ = *p;
            state_ = State::BisectEnd;
            preview(ctx, 4);
            ctx.set_prompt("Specify angle end point: ");
        }
        return;
    case State::BisectEnd: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        const core::Vec2 d0 = core::normalized(bstart_ - bvertex_);
        const core::Vec2 d1 = core::normalized(*p - bvertex_);
        const core::Vec2 bis = d0 + d1; // the angle bisector direction
        if (core::length_squared(bis) <= 1e-24) {
            ctx.echo("The two directions are opposite: no bisector.");
            return;
        }
        emit(ctx, bvertex_, bis);
        ctx.set_prompt("Specify angle end point: "); // more bisectors from the same start
        return;
    }
    case State::OffsetDist:
        if (t.empty()) {
            // the remembered distance (or Through)
        } else if (u == "T" || u == "THROUGH") {
            s_offset_ = 0.0;
        } else if (parse_number(t, v) && v > 0.0) {
            s_offset_ = v;
        } else {
            ctx.echo("Value must be positive and nonzero.");
            return;
        }
        state_ = State::OffsetLine;
        ctx.set_prompt("Select a line object: ");
        return;
    case State::OffsetLine:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            offset_pick_ = *p;
            state_ = State::OffsetSide;
            ctx.set_prompt(s_offset_ > 0.0 ? "Specify side to offset: " : "Specify through point: ");
        }
        return;
    case State::OffsetSide:
        if (const auto p = read_point(ctx, text)) {
            ctx.submit(core::XlineOffsetCommand{offset_pick_, ctx.pick_radius(), s_offset_, *p,
                                                s_offset_ <= 0.0, ctx.group_id()});
            state_ = State::OffsetLine; // the next line, until Enter
            ctx.set_prompt("Select a line object: ");
        }
        return;
    }
}

void XlineCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// DIMDISASSOCIATE / DIMREASSOCIATE
// ---------------------------------------------------------------------------
void DimDisassociateCommand::start(CommandContext& ctx) {
    if (ctx.has_selection()) {
        after(ctx);
        return;
    }
    select_.begin(ctx, reassociate_ ? "Select dimensions to reassociate: " : "Select dimensions to disassociate: ");
}

void DimDisassociateCommand::after(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    dims_ = reassociate_ ? ctx.selected_dims() : std::vector<core::SelectedDim>{};
    if (dims_.empty()) {
        // DIMDISASSOCIATE, or dimensions whose points are not known here: each follows the
        // objects its points are on.
        core::DimAssocCommand c;
        c.op = reassociate_ ? core::DimAssocCommand::Op::Reassociate : core::DimAssocCommand::Op::Disassociate;
        c.group = ctx.group_id();
        ctx.submit(std::move(c));
        done_ = true;
        return;
    }
    dim_ = 0;
    point_ = 0;
    points_ = dims_[0].points;
    changed_ = false;
    ask(ctx);
}

void DimDisassociateCommand::ask(CommandContext& ctx) {
    using core::DimType;
    const core::SelectedDim& d = dims_[dim_];
    const bool radial = d.type == DimType::Radius || d.type == DimType::Diameter || d.type == DimType::Jogged ||
                        d.type == DimType::ArcLength;
    // A rubber band from the point there is now, as AutoCAD marks it.
    const core::Vec2 from = radial ? points_[1] : points_[point_];
    ctx.set_last_point(from);
    PreviewSpec pv;
    pv.kind = PreviewKind::Segment;
    pv.points = {from};
    ctx.set_preview(std::move(pv));
    if (picking_object_) {
        ctx.set_prompt("Select object <next>: ");
        return;
    }
    switch (d.type) {
    case DimType::Radius:
    case DimType::Diameter:
    case DimType::Jogged:
        ctx.set_prompt("Select arc or circle <next>: ");
        return;
    case DimType::ArcLength:
        ctx.set_prompt("Select arc <next>: ");
        return;
    case DimType::Ordinate:
        ctx.set_prompt("Specify feature location <next>: ");
        return;
    case DimType::Angular: {
        static constexpr const char* kAngular[] = {"Specify angle vertex <next>: ", "Specify first angle endpoint <next>: ",
                                                   "Specify second angle endpoint <next>: "};
        ctx.set_prompt(kAngular[std::min<std::size_t>(point_, 2)]);
        return;
    }
    default:
        ctx.set_prompt(point_ == 0 ? "Specify first extension line origin or [Select object] <next>: "
                                   : "Specify second extension line origin <next>: ");
        return;
    }
}

void DimDisassociateCommand::next_dim(CommandContext& ctx) {
    if (changed_) {
        core::DimAssocCommand c;
        c.op = core::DimAssocCommand::Op::Points;
        c.group = ctx.group_id();
        c.dim = dims_[dim_].handle;
        c.points = points_;
        ctx.submit(std::move(c));
    }
    picking_object_ = false;
    changed_ = false;
    point_ = 0;
    if (++dim_ >= dims_.size()) {
        ctx.clear_preview();
        done_ = true;
        return;
    }
    points_ = dims_[dim_].points;
    ask(ctx);
}

void DimDisassociateCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.active()) {
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            after(ctx);
        }
        return;
    }
    if (dims_.empty() || dim_ >= dims_.size()) {
        return;
    }
    using core::DimType;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    const core::SelectedDim& d = dims_[dim_];
    const bool radial = d.type == DimType::Radius || d.type == DimType::Diameter || d.type == DimType::Jogged ||
                        d.type == DimType::ArcLength;
    const bool linear = d.type == DimType::Linear || d.type == DimType::Aligned;
    if (t.empty()) {
        // <next>: this point stays as it is (Select object's: the next dimension).
        if (radial || picking_object_ || ++point_ >= points_.size()) {
            next_dim(ctx);
            return;
        }
        ask(ctx);
        return;
    }
    if (linear && point_ == 0 && !picking_object_ && (u == "S" || u == "SELECT" || u == "SELECT OBJECT")) {
        picking_object_ = true;
        ask(ctx);
        return;
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    if (radial || picking_object_) {
        // The object picked: the engine finds it and measures it.
        core::DimAssocCommand c;
        c.op = core::DimAssocCommand::Op::Points;
        c.group = ctx.group_id();
        c.dim = d.handle;
        c.pick = *p;
        c.pick_radius = ctx.pick_radius();
        ctx.submit(std::move(c));
        changed_ = false;
        next_dim(ctx);
        return;
    }
    points_[point_] = *p;
    changed_ = true;
    if (++point_ >= points_.size()) {
        next_dim(ctx);
        return;
    }
    ask(ctx);
}

void DimDisassociateCommand::cancel(CommandContext& ctx) {
    ctx.clear_preview();
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// REVCLOUD
// ---------------------------------------------------------------------------
void RevcloudCommand::main_prompt(CommandContext& ctx) {
    state_ = State::Main;
    path_.clear();
    ctx.clear_preview();
    // The prompt follows the type in force, which is remembered for the session.
    static constexpr const char* kFirst[] = {"Specify first corner point", "Specify start point",
                                             "Specify first point"};
    ctx.set_prompt(std::string(kFirst[s_type_]) +
                   " or [Arc length/Object/Rectangular/Polygonal/Freehand/Style/Modify] <Object>: ");
}

void RevcloudCommand::submit_modify(CommandContext& ctx, bool reverse) {
    core::RevcloudObjectCommand cmd;
    cmd.pick = path_.front();
    cmd.pick_radius = ctx.pick_radius();
    cmd.arc_len = arc_len();
    cmd.group = ctx.group_id();
    cmd.calligraphy = s_calligraphy_;
    cmd.modify = true;
    cmd.path = path_;
    cmd.side = side_;
    cmd.reverse = reverse;
    ctx.clear_preview();
    ctx.submit(std::move(cmd));
    done_ = true;
}

void RevcloudCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    static constexpr const char* kType[] = {"Rectangular", "Polygonal", "Freehand"};
    char buf[160];
    std::snprintf(buf, sizeof(buf), "Minimum arc length: %.4f   Maximum arc length: %.4f   Style: %s   Type: %s",
                  min_arc_, max_arc_, s_calligraphy_ ? "Calligraphy" : "Normal", kType[s_type_]);
    ctx.echo(buf);
    main_prompt(ctx);
}

void RevcloudCommand::emit_cloud(CommandContext& ctx, const std::vector<core::Vec2>& path,
                                 bool closed) {
    std::vector<core::Vec2> verts;
    std::vector<double> bulges;
    core::polyline_ops::revcloud_from_path(path, closed, arc_len(), false, verts, bulges);
    if (verts.size() < 2) {
        ctx.echo("Revision cloud: the arc length is too large for that shape.");
        done_ = true;
        return;
    }
    core::AddPolylineCommand pc;
    pc.points = std::move(verts);
    pc.bulges = std::move(bulges);
    pc.closed = closed;
    if (s_calligraphy_) {
        pc.widths = core::polyline_ops::calligraphy_widths(pc.points, closed);
    }
    pc.group = ctx.group_id();
    ctx.clear_preview();
    ctx.submit(std::move(pc));
    ctx.echo("Revision cloud created.");
    done_ = true;
}

void RevcloudCommand::freehand(CommandContext& ctx, const std::vector<core::Vec2>& path) {
    // Thin the drag to points an arc apart, then cloud it: closed when it ends back near
    // where it started (within two arc lengths), open otherwise.
    const double step = arc_len();
    std::vector<core::Vec2> pts;
    for (const core::Vec2& p : path) {
        if (pts.empty() || core::distance(pts.back(), p) >= step) {
            pts.push_back(p);
        }
    }
    if (pts.size() < 2) {
        ctx.echo("Drag further: the path is shorter than an arc.");
        return;
    }
    const bool closed = pts.size() >= 3 && core::distance(pts.front(), path.back()) <= 2.0 * step;
    if (!closed && core::distance(pts.back(), path.back()) > 1e-9) {
        pts.push_back(path.back());
    }
    emit_cloud(ctx, pts, closed);
}

void RevcloudCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Main: {
        if (t.empty() || u == "O" || u == "OBJECT") {
            state_ = State::ObjectPick;
            ctx.set_prompt("Select object: ");
            return;
        }
        if (u == "A" || u == "ARC" || u == "ARC LENGTH") {
            state_ = State::ArcMin;
            char buf[64];
            std::snprintf(buf, sizeof(buf), "Specify minimum length of arc <%.4f>: ", min_arc_);
            ctx.set_prompt(buf);
            return;
        }
        if (u == "R" || u == "RECTANGULAR" || u == "P" || u == "POLYGONAL" || u == "F" || u == "FREEHAND") {
            s_type_ = u.front() == 'R' ? 0 : (u.front() == 'P' ? 1 : 2);
            main_prompt(ctx);
            return;
        }
        if (u == "S" || u == "STYLE") {
            state_ = State::Style;
            ctx.set_prompt(std::string("Select arc style [Normal/Calligraphy] <") +
                           (s_calligraphy_ ? "Calligraphy" : "Normal") + ">: ");
            return;
        }
        if (u == "M" || u == "MODIFY") {
            state_ = State::ModifyPick;
            ctx.set_prompt("Select polyline: ");
            return;
        }
        // A point at the main prompt starts the type in force: a rectangle's first corner,
        // or a path clicked point by point.
        if (const auto p = read_point(ctx, text); p && s_type_ == 0) {
            first_ = *p;
            ctx.set_last_point(*p);
            state_ = State::RectSecond;
            ctx.set_preview(PreviewSpec{PreviewKind::Rectangle, {first_}});
            ctx.set_prompt("Specify opposite corner: ");
        } else if (p) {
            state_ = State::PathNext;
            path_ = {*p};
            ctx.set_last_point(*p);
            ctx.set_preview(PreviewSpec{PreviewKind::Polyline, path_});
            ctx.set_prompt("Specify next point (Enter closes): ");
        }
        return;
    }
    case State::ArcMin: {
        double v = min_arc_;
        if (!t.empty() && (!parse_number(t, v) || v <= 0.0)) {
            ctx.echo("Enter a length greater than zero.");
            return;
        }
        min_arc_ = v;
        state_ = State::ArcMax;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "Specify maximum length of arc <%.4f>: ",
                      std::max(max_arc_, min_arc_));
        ctx.set_prompt(buf);
        return;
    }
    case State::ArcMax: {
        double v = std::max(max_arc_, min_arc_);
        if (!t.empty() && (!parse_number(t, v) || v < min_arc_)) {
            ctx.echo("The maximum must be at least the minimum length.");
            return;
        }
        max_arc_ = v;
        s_min_arc_ = min_arc_;
        s_max_arc_ = max_arc_;
        main_prompt(ctx);
        return;
    }
    case State::RectFirst:
        if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            ctx.set_last_point(*p);
            state_ = State::RectSecond;
            ctx.set_preview(PreviewSpec{PreviewKind::Rectangle, {first_}});
            ctx.set_prompt("Specify opposite corner: ");
        }
        return;
    case State::RectSecond:
        if (const auto p = read_point(ctx, text)) {
            // Counter-clockwise corners, whatever quadrant the second pick is in.
            const core::Vec2 mn{std::min(first_.x, p->x), std::min(first_.y, p->y)};
            const core::Vec2 mx{std::max(first_.x, p->x), std::max(first_.y, p->y)};
            emit_cloud(ctx, {{mn.x, mn.y}, {mx.x, mn.y}, {mx.x, mx.y}, {mn.x, mx.y}}, true);
        }
        return;
    case State::PathNext: {
        if (t.empty()) {
            if (path_.size() < 3) {
                ctx.echo("A cloud needs at least three points.");
                return;
            }
            emit_cloud(ctx, path_, true);
            return;
        }
        if (u == "U" || u == "UNDO") {
            if (!path_.empty()) {
                path_.pop_back();
            }
            ctx.set_preview(PreviewSpec{PreviewKind::Polyline, path_});
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            path_.push_back(*p);
            ctx.set_last_point(*p);
            ctx.set_preview(PreviewSpec{PreviewKind::Polyline, path_});
            ctx.set_prompt("Specify next point or [Undo] (Enter closes): ");
        }
        return;
    }
    case State::ObjectPick:
        if (const auto p = read_point(ctx, text)) {
            core::RevcloudObjectCommand cmd;
            cmd.pick = *p;
            cmd.pick_radius = ctx.pick_radius();
            cmd.arc_len = arc_len();
            cmd.group = ctx.group_id();
            cmd.calligraphy = s_calligraphy_;
            ctx.submit(cmd);
            state_ = State::ObjectReverse;
            ctx.set_prompt("Reverse direction [Yes/No] <No>: ");
        }
        return;
    case State::ObjectReverse:
        if (u == "Y" || u == "YES") {
            ctx.submit(core::RevcloudReverseCommand{ctx.group_id()});
        }
        done_ = true;
        return;
    case State::ModifyPick:
        // Where the polyline is picked is where the new stretch leaves it.
        if (const auto p = read_point(ctx, text)) {
            modify_closed_ = !ctx.input_is_pick() || ctx.hovered_closed();
            path_ = {*p};
            ctx.set_last_point(*p);
            state_ = State::ModifyNext;
            ctx.set_preview(PreviewSpec{PreviewKind::Polyline, path_});
            ctx.set_prompt("Specify next point or [Undo]: ");
        }
        return;
    case State::ModifyNext: {
        if (t.empty()) {
            // Enter: the last point is where the stretch comes back onto the polyline.
            if (path_.size() < 2) {
                ctx.echo("Specify a point for the new stretch first.");
                return;
            }
            if (modify_closed_) {
                state_ = State::ModifySide;
                ctx.set_prompt("Pick a side to erase: ");
            } else {
                state_ = State::ModifyReverse;
                ctx.set_prompt("Reverse direction [Yes/No] <No>: ");
            }
            return;
        }
        if (u == "U" || u == "UNDO") {
            if (path_.size() > 1) {
                path_.pop_back();
            }
            ctx.set_preview(PreviewSpec{PreviewKind::Polyline, path_});
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            path_.push_back(*p);
            ctx.set_last_point(*p);
            ctx.set_preview(PreviewSpec{PreviewKind::Polyline, path_});
        }
        return;
    }
    case State::ModifySide:
        if (const auto p = read_point(ctx, text)) {
            side_ = *p;
            state_ = State::ModifyReverse;
            ctx.set_prompt("Reverse direction [Yes/No] <No>: ");
        }
        return;
    case State::ModifyReverse:
        if (u == "Y" || u == "YES") {
            submit_modify(ctx, true);
        } else if (t.empty() || u == "N" || u == "NO") {
            submit_modify(ctx, false);
        } else {
            ctx.echo("Invalid option keyword.");
        }
        return;
    case State::Style:
        if (u == "C" || u == "CALLIGRAPHY") {
            s_calligraphy_ = true;
        } else if (u == "N" || u == "NORMAL") {
            s_calligraphy_ = false;
        } else if (!t.empty()) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        main_prompt(ctx);
        return;
    }
}

void RevcloudCommand::cancel(CommandContext& ctx) {
    ctx.clear_preview();
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// MLINE
// ---------------------------------------------------------------------------
namespace {
const char* mline_just_name(std::uint8_t j) {
    return j == 1 ? "Zero" : j == 2 ? "Bottom" : "Top";
}
std::string mline_scale_text(double s) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", s);
    return buf;
}
} // namespace

void MlineCommand::settings(CommandContext& ctx) {
    const std::string style =
        set_.current < set_.styles.size() ? set_.styles[set_.current].name : std::string("STANDARD");
    ctx.echo(std::string("Current settings: Justification = ") + mline_just_name(set_.justification) +
             ", Scale = " + mline_scale_text(set_.scale) + ", Style = " + style);
}

void MlineCommand::prompt(CommandContext& ctx) {
    step_ = Step::Points;
    static const core::MLineStyle kStandard{};
    const core::MLineStyle& st = set_.current < set_.styles.size() ? set_.styles[set_.current] : kStandard;
    PreviewSpec pv;
    pv.kind = PreviewKind::Polyline;
    pv.points = points_;
    pv.mline_offsets = core::mline::offsets(st, set_.scale, set_.justification);
    pv.mline_start_angle = st.start_angle;
    pv.mline_end_angle = st.end_angle;
    ctx.set_preview(std::move(pv));
    if (points_.empty()) {
        ctx.set_prompt("Specify start point or [Justification/Scale/STyle]: ");
    } else if (points_.size() == 1) {
        ctx.set_prompt("Specify next point: ");
    } else if (points_.size() == 2) {
        ctx.set_prompt("Specify next point or [Undo]: ");
    } else {
        ctx.set_prompt("Specify next point or [Close/Undo]: ");
    }
}

void MlineCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    set_ = ctx.mline_settings();
    if (set_.styles.empty()) {
        set_.styles.push_back(core::MLineStyle{});
    }
    settings(ctx);
    prompt(ctx);
}

void MlineCommand::finish(CommandContext& ctx, bool closed) {
    core::AddMLineCommand c;
    c.points = points_;
    c.closed = closed;
    c.style = set_.current;
    c.scale = set_.scale;
    c.justification = set_.justification;
    c.group = ctx.group_id();
    ctx.clear_preview();
    ctx.submit(std::move(c));
    done_ = true;
}

void MlineCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Points:
        if (t.empty()) {
            if (points_.size() >= 2) {
                finish(ctx, false);
            } else {
                ctx.clear_preview();
                done_ = true;
            }
            return;
        }
        if (points_.empty() && (u == "J" || u == "JUSTIFICATION")) {
            step_ = Step::Justification;
            std::string def = mline_just_name(set_.justification);
            def[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(def[0])));
            ctx.set_prompt("Enter justification type [Top/Zero/Bottom] <" + def + ">: ");
            return;
        }
        if (points_.empty() && (u == "S" || u == "SCALE")) {
            step_ = Step::Scale;
            ctx.set_prompt("Enter mline scale <" + mline_scale_text(set_.scale) + ">: ");
            return;
        }
        if (points_.empty() && (u == "ST" || u == "STYLE")) {
            step_ = Step::Style;
            ctx.set_prompt("Enter mline style name or [?]: ");
            return;
        }
        if (!points_.empty() && (u == "U" || u == "UNDO")) {
            points_.pop_back();
            if (!points_.empty()) {
                ctx.set_last_point(points_.back());
            }
            prompt(ctx);
            return;
        }
        if (points_.size() >= 3 && (u == "C" || u == "CLOSE")) {
            finish(ctx, true);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            if (!points_.empty() && core::distance(*p, points_.back()) < 1e-12) {
                return; // the same point again: nothing to draw
            }
            points_.push_back(*p);
            ctx.set_last_point(*p);
            prompt(ctx);
        }
        return;
    case Step::Justification: {
        std::uint8_t j = set_.justification;
        if (u == "T" || u == "TOP") {
            j = 0;
        } else if (u == "Z" || u == "ZERO") {
            j = 1;
        } else if (u == "B" || u == "BOTTOM") {
            j = 2;
        } else if (!t.empty()) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        set_.justification = j;
        core::MLineStyleCommand c;
        c.op = core::MLineStyleCommand::Op::Justification;
        c.justification = j;
        ctx.submit(std::move(c));
        settings(ctx);
        prompt(ctx);
        return;
    }
    case Step::Scale: {
        double s = set_.scale;
        if (!t.empty() && !parse_number(t, s)) {
            ctx.echo("Requires a number.");
            return;
        }
        set_.scale = s;
        core::MLineStyleCommand c;
        c.op = core::MLineStyleCommand::Op::Scale;
        c.scale = s;
        ctx.submit(std::move(c));
        settings(ctx);
        prompt(ctx);
        return;
    }
    case Step::Style:
        if (t == "?") {
            ctx.echo("Loaded multiline styles:");
            for (const core::MLineStyle& st : set_.styles) {
                ctx.echo("  " + st.name + (st.description.empty() ? std::string() : "  " + st.description));
            }
            ctx.set_prompt("Enter mline style name or [?]: ");
            return;
        }
        if (!t.empty()) {
            std::size_t found = set_.styles.size();
            for (std::size_t i = 0; i < set_.styles.size(); ++i) {
                if (upper(set_.styles[i].name) == u) {
                    found = i;
                }
            }
            if (found == set_.styles.size()) {
                ctx.echo("Cannot find multiline style \"" + t + "\".");
                ctx.set_prompt("Enter mline style name or [?]: ");
                return;
            }
            set_.current = static_cast<std::uint16_t>(found);
            core::MLineStyleCommand c;
            c.op = core::MLineStyleCommand::Op::SetCurrent;
            c.name = set_.styles[found].name;
            ctx.submit(std::move(c));
        }
        settings(ctx);
        prompt(ctx);
        return;
    }
}

void MlineCommand::cancel(CommandContext& ctx) {
    ctx.clear_preview();
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// MLEDIT
// ---------------------------------------------------------------------------
namespace {
// The tools in the Multilines Edit Tools' order, with -MLEDIT's abbreviations.
struct MleditTool {
    const char* key;
    const char* name;
    core::MLineEditCommand::Op op;
};
constexpr MleditTool kMleditTools[] = {
    {"CC", "Closed Cross", core::MLineEditCommand::Op::ClosedCross},
    {"OC", "Open Cross", core::MLineEditCommand::Op::OpenCross},
    {"MC", "Merged Cross", core::MLineEditCommand::Op::MergedCross},
    {"CT", "Closed Tee", core::MLineEditCommand::Op::ClosedTee},
    {"OT", "Open Tee", core::MLineEditCommand::Op::OpenTee},
    {"MT", "Merged Tee", core::MLineEditCommand::Op::MergedTee},
    {"CJ", "Corner Joint", core::MLineEditCommand::Op::CornerJoint},
    {"AV", "Add Vertex", core::MLineEditCommand::Op::AddVertex},
    {"DV", "Delete Vertex", core::MLineEditCommand::Op::DeleteVertex},
    {"CS", "Cut Single", core::MLineEditCommand::Op::CutSingle},
    {"CA", "Cut All", core::MLineEditCommand::Op::CutAll},
    {"WA", "Weld All", core::MLineEditCommand::Op::WeldAll},
};
bool mledit_two_mlines(int tool) {
    return tool <= 6; // the crosses, the tees and the corner
}
bool mledit_two_points(int tool) {
    return tool >= 9; // the cuts and the weld
}
} // namespace

bool MleditCommand::choose(CommandContext& ctx, const std::string& option) {
    const std::string u = upper(trimmed(option));
    for (std::size_t i = 0; i < sizeof(kMleditTools) / sizeof(kMleditTools[0]); ++i) {
        if (u == kMleditTools[i].key || u == upper(kMleditTools[i].name)) {
            tool_ = static_cast<int>(i);
            second_ = false;
            ask(ctx);
            return true;
        }
    }
    (void)ctx;
    return false;
}

void MleditCommand::ask(CommandContext& ctx) {
    const bool undo = !groups_.empty();
    if (second_) {
        ctx.set_prompt(mledit_two_mlines(tool_) ? "Select second mline: " : "Select second point: ");
        return;
    }
    ctx.set_prompt(std::string(mledit_two_mlines(tool_) ? "Select first mline" : "Select mline") +
                   (undo ? " or [Undo]: " : ": "));
}

void MleditCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (!dash_ && ctx.view() != nullptr) {
        std::vector<std::string> names;
        for (const MleditTool& tool : kMleditTools) {
            names.emplace_back(tool.name);
        }
        std::string chosen;
        const int r = ctx.view()->choose_dialog("Multilines Edit Tools", names, chosen);
        if (r == 0) {
            done_ = true;
            return;
        }
        if (r == 1 && choose(ctx, chosen)) {
            return;
        }
    }
    ctx.set_prompt("Enter mline editing option [CC/OC/MC/CT/OT/MT/CJ/AV/DV/CS/CA/WA]: ");
}

void MleditCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    if (tool_ < 0) {
        if (t.empty()) {
            done_ = true;
        } else if (!choose(ctx, t)) {
            ctx.echo("Invalid option keyword.");
        }
        return;
    }
    if (t.empty()) {
        done_ = true; // Enter: done
        return;
    }
    if (!second_ && !groups_.empty() && (u == "U" || u == "UNDO")) {
        ctx.submit(core::UndoLastGroupCommand{ctx.command_group()});
        groups_.pop_back();
        ask(ctx);
        return;
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    core::MLineEditCommand c;
    c.op = kMleditTools[tool_].op;
    c.pick_radius = ctx.pick_radius();
    if ((mledit_two_mlines(tool_) || mledit_two_points(tool_)) && !second_) {
        first_ = *p;
        second_ = true;
        ctx.set_last_point(*p);
        ask(ctx);
        return;
    }
    c.pick = second_ ? first_ : *p;
    c.pick2 = *p;
    c.group = ctx.new_group();
    groups_.push_back(c.group);
    ctx.submit(std::move(c));
    second_ = false;
    ask(ctx);
}

void MleditCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// EXPLODE
// ---------------------------------------------------------------------------
void RegionUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (tool_ == Tool::Subtract) {
        // A selection made before cannot say which regions are which.
        ctx.submit(core::ClearSelectionCommand{});
        select_.begin(ctx, "Select regions to subtract from: ");
        return;
    }
    if (ctx.has_selection()) {
        finish(ctx);
        return;
    }
    select_.begin(ctx);
}

void RegionUiCommand::finish(CommandContext& ctx) {
    using Op = core::RegionCommand::Op;
    if (tool_ == Tool::Subtract && !second_) {
        ctx.submit(core::RegionCommand{Op::SubtractFrom, ctx.group_id()});
        second_ = true;
        select_.begin(ctx, "Select regions to subtract: ");
        return;
    }
    ctx.submit(core::RegionCommand{tool_ == Tool::Region  ? Op::Create
                                   : tool_ == Tool::Union ? Op::Union
                                   : second_              ? Op::Subtract
                                                          : Op::Intersect,
                                   ctx.group_id()});
    done_ = true;
}

void RegionUiCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void RegionUiCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void RegionUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void ExplodeCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.has_selection()) {
        ctx.submit(core::ExplodeSelectionCommand{ctx.group_id(), burst_});
        done_ = true; // the engine reports what it broke and what it could not (Ph10.1)
        return;
    }
    select_.begin(ctx);
}

void ExplodeCommand::finish(CommandContext& ctx) {
    if (ctx.has_selection()) {
        ctx.submit(core::ExplodeSelectionCommand{ctx.group_id(), burst_});
    }
    done_ = true;
}

void ExplodeCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void ExplodeCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void ExplodeCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// POLYGON: n sides, sized about a centre (inscribed/circumscribed) or by one edge
// ---------------------------------------------------------------------------
void PolygonCommand::refresh_preview(CommandContext& ctx) {
    PreviewSpec pv{PreviewKind::Polygon, {center_}};
    pv.sides = sides_;
    pv.inscribed = inscribed_;
    ctx.set_preview(pv);
}

void PolygonCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Sides;
    ctx.set_prompt("Enter number of sides <" + std::to_string(s_sides_) + ">: ");
}

void PolygonCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    switch (state_) {
    case State::Sides: {
        if (!t.empty()) {
            const int n = parse_int(t, 0);
            if (n < 3 || n > 1024) {
                ctx.echo("Requires an integer between 3 and 1024.");
                return;
            }
            sides_ = n;
            s_sides_ = n;
        }
        state_ = State::Center;
        ctx.set_prompt("Specify center of polygon or [Edge]: ");
        return;
    }
    case State::Center: {
        if (upper(t) == "E" || upper(t) == "EDGE") {
            state_ = State::Edge1;
            ctx.set_prompt("Specify first endpoint of edge: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            center_ = *p;
            ctx.set_last_point(*p);
            state_ = State::Fit;
            // The default is the last choice, which Enter keeps.
            ctx.set_prompt(std::string("Enter an option [Inscribed in circle/Circumscribed about circle] <") +
                           (inscribed_ ? "I" : "C") + ">: ");
        }
        return;
    }
    case State::Fit: {
        const std::string u = upper(t);
        if (!t.empty()) {
            inscribed_ = !(u == "C" || u == "CIRCUMSCRIBED");
            s_inscribed_ = inscribed_;
        }
        state_ = State::Radius;
        refresh_preview(ctx);
        ctx.set_prompt("Specify radius of circle: ");
        return;
    }
    case State::Radius: {
        double dist = 0.0;
        double angle = 0.0;
        if (double typed = 0.0; parse_number(t, typed)) {
            // A typed radius stands the polygon on a horizontal bottom edge (AutoCAD):
            // inscribed, a vertex sits half a step past straight down; circumscribed, the
            // bottom edge's midpoint is straight down.
            dist = typed;
            angle = ctx.ucs().angle + (inscribed_ ? -core::kHalfPi - core::kPi / static_cast<double>(sides_) : -core::kHalfPi);
        } else {
            const auto p = read_point(ctx, text);
            if (!p) {
                return;
            }
            const core::Vec2 r = *p - center_; // the pick fixes the orientation
            dist = core::length(r);
            angle = std::atan2(r.y, r.x);
        }
        if (dist <= 1e-12) {
            ctx.echo("The radius must be greater than zero.");
            return;
        }
        const std::vector<core::Vec2> v = core::polygon_vertices(center_, dist, sides_, inscribed_, angle);
        ctx.clear_preview();
        core::AddPolylineCommand poly;
        poly.points = v;
        poly.closed = true;
        poly.group = ctx.group_id();
        ctx.submit(poly);
        ctx.echo("Polygon created.");
        done_ = true;
        return;
    }
    case State::Edge1:
        if (const auto p = read_point(ctx, text)) {
            edge1_ = *p;
            ctx.set_last_point(*p);
            state_ = State::Edge2;
            PreviewSpec pv{PreviewKind::Polygon, {edge1_}};
            pv.sides = sides_;
            pv.polygon_edge = true;
            ctx.set_preview(pv);
            ctx.set_prompt("Specify second endpoint of edge: ");
        }
        return;
    case State::Edge2: {
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        // Edge mode: the two picks ARE one side; the polygon stands on it, to its left
        // (the side AutoCAD builds towards) -- the same rule the band draws.
        const std::vector<core::Vec2> v = core::polygon_on_edge(edge1_, *p, sides_);
        if (v.empty()) {
            ctx.echo("The two edge endpoints must differ.");
            return;
        }
        ctx.clear_preview();
        core::AddPolylineCommand poly;
        poly.points = v;
        poly.closed = true;
        poly.group = ctx.group_id();
        ctx.submit(poly);
        ctx.echo("Polygon created.");
        done_ = true;
        return;
    }
    }
}

void PolygonCommand::cancel(CommandContext& ctx) {
    ctx.clear_preview();
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// POINT: place a point at each pick until Esc
// ---------------------------------------------------------------------------
void PointCommand::start(CommandContext& ctx) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "Current point modes:  PDMODE=%u  PDSIZE=%s", static_cast<unsigned>(ctx.pdmode()),
                  fmt4(ctx.pdsize()).c_str());
    ctx.echo(buf);
    ctx.set_prompt("Specify a point: ");
}

void PointCommand::input(CommandContext& ctx, const std::string& text) {
    if (const auto p = read_point(ctx, text)) {
        ctx.submit(core::AddPointCommand{*p, ctx.group_id(), {}});
        ctx.set_last_point(*p);
        done_ = true; // one point; MULTIPLE POINT (the ribbon's Multiple Points) goes on
    }
}

void PointCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// DIVIDE / MEASURE: mark a curve with points
// ---------------------------------------------------------------------------
void DivideCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Pick;
    block_.clear();
    ctx.set_prompt(measure_ ? "Select object to measure: " : "Select object to divide: ");
}

void DivideCommand::amount_prompt(CommandContext& ctx) {
    state_ = State::Amount;
    if (block_.empty()) {
        ctx.set_prompt(measure_ ? "Specify length of segment or [Block]: " : "Enter the number of segments or [Block]: ");
    } else {
        ctx.set_prompt(measure_ ? "Specify length of segment: " : "Enter the number of segments: ");
    }
}

void DivideCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Pick:
        if (const auto p = read_point(ctx, text)) {
            pick_ = *p;
            amount_prompt(ctx);
        }
        return;
    case State::BlockName:
        if (t.empty()) {
            ctx.echo("Enter the name of a block.");
            return;
        }
        block_ = t;
        state_ = State::BlockAlign;
        ctx.set_prompt("Align block with object? [Yes/No] <Y>: ");
        return;
    case State::BlockAlign:
        if (t.empty() || u == "Y" || u == "YES") {
            align_ = true;
        } else if (u == "N" || u == "NO") {
            align_ = false;
        } else {
            ctx.echo("Enter Yes or No.");
            return;
        }
        amount_prompt(ctx);
        return;
    case State::Amount: {
        if (block_.empty() && (u == "B" || u == "BLOCK")) {
            state_ = State::BlockName;
            ctx.set_prompt("Enter name of block to insert: ");
            return;
        }
        core::DividePathCommand cmd;
        cmd.pick = pick_;
        cmd.pick_radius = ctx.pick_radius();
        cmd.group = ctx.group_id();
        cmd.block = block_;
        cmd.align = align_;
        if (measure_) {
            double d = 0.0;
            if (!parse_number(t, d) || d <= 0.0) {
                ctx.echo("Enter a positive segment length.");
                return;
            }
            cmd.distance = d;
        } else {
            const int n = parse_int(t, 0);
            if (n < 2) {
                ctx.echo("Enter a number of segments of 2 or more.");
                return;
            }
            cmd.segments = n;
        }
        ctx.submit(cmd);
        // The engine reports how many marks it actually placed (Ph10.1).
        done_ = true;
        return;
    }
    }
}

void DivideCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// ARRAY / ARRAYRECT / ARRAYPOLAR / ARRAYPATH (#51)
// ---------------------------------------------------------------------------
namespace {
/// An option keyword: what was typed is its capitals at least, and a start of its name.
bool array_kw(const std::string& u, std::string_view abbrev, std::string_view full) {
    return u == abbrev || (u.size() >= abbrev.size() && full.substr(0, u.size()) == u);
}
} // namespace

std::string ArrayCommand::len(CommandContext& ctx, double v) const {
    return core::units::format_length(v, ctx.units());
}

double ArrayCommand::angle_between() const {
    const bool full = std::abs(std::abs(fill_) - 360.0) < 1e-9;
    return items_ <= 1 ? fill_ : fill_ / static_cast<double>(full ? items_ : items_ - 1);
}

core::ArrayPathCommand ArrayCommand::path_command(CommandContext& ctx) const {
    core::ArrayPathCommand c;
    c.pick = path_pick_;
    c.pick_radius = ctx.pick_radius();
    c.count = measure_ ? path_items_ : std::max(path_items_, 2);
    c.spacing = measure_ ? path_space_ : 0.0;
    c.auto_spacing = measure_ && path_auto_;
    c.align = align_;
    c.base = base_.value_or(core::Vec2{});
    c.has_base = base_.has_value();
    c.rows = std::max(item_rows_, 1);
    c.row_spacing = item_row_space_;
    c.tangent = tangent_;
    return c;
}

void ArrayCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (!ctx.has_selection()) {
        state_ = State::Select;
        select_.begin(ctx);
        return;
    }
    begin(ctx);
}

void ArrayCommand::selection_gesture(CommandContext& ctx) {
    if (state_ == State::Select && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        input(ctx, "");
    }
}

void ArrayCommand::begin(CommandContext& ctx) {
    if (type_ == Type::Ask) {
        state_ = State::Type;
        ctx.set_prompt("Enter array type [Rectangular/PAth/POlar] <Rectangular>: ");
        return;
    }
    begin_type(ctx);
}

void ArrayCommand::begin_type(CommandContext& ctx) {
    // The defaults: spacing one and a half times the selection's size, as AutoCAD sets it.
    const core::Vec2 size = ctx.selection_size();
    double w = size.x > 1e-12 ? size.x : size.y;
    double h = size.y > 1e-12 ? size.y : size.x;
    if (w > 1e-12) {
        dx_ = w * 1.5;
        dy_ = h * 1.5;
        path_space_ = dx_;
        // Rows: rings of a polar array clear the items' widest side; a path array's rows
        // stand one and a half items' height apart across the path.
        item_row_space_ = type_ == Type::Path ? dy_ : std::max(dx_, dy_);
        auto_spacing_ = false;
        path_auto_ = false;
    } else {
        dx_ = dy_ = path_space_ = item_row_space_ = 1.0; // the engine sizes them from the selection
    }
    switch (type_) {
    case Type::Rect:
        ctx.echo("Type = Rectangular  Associative = " + std::string(s_associative_ ? "Yes" : "No"));
        state_ = State::Main;
        preview(ctx);
        main_prompt(ctx);
        return;
    case Type::Polar:
        ctx.echo("Type = Polar  Associative = " + std::string(s_associative_ ? "Yes" : "No"));
        state_ = State::Center;
        ctx.set_prompt("Specify center point of array or [Base point/Axis of rotation]: ");
        return;
    case Type::Path:
        ctx.echo("Type = Path  Associative = " + std::string(s_associative_ ? "Yes" : "No"));
        state_ = State::PathPick;
        ctx.set_prompt("Select path curve: ");
        return;
    case Type::Ask:
        break;
    }
}

void ArrayCommand::main_prompt(CommandContext& ctx) {
    switch (type_) {
    case Type::Polar:
        ctx.set_prompt("Select grip to edit array or [ASsociative/Base point/Items/Angle between/Fill angle/ROWs/"
                       "Levels/ROTate items/eXit]<eXit>: ");
        return;
    case Type::Path:
        ctx.set_prompt("Select grip to edit array or [ASsociative/Method/Base point/Tangent direction/Items/Rows/"
                       "Levels/Align items/Z direction/eXit]<eXit>: ");
        return;
    default:
        ctx.set_prompt("Select grip to edit array or [ASsociative/Base point/COUnt/Spacing/COLumns/Rows/Levels/"
                       "eXit]<eXit>: ");
        return;
    }
}

void ArrayCommand::preview(CommandContext& ctx) {
    core::ArrayPreviewCommand pv;
    switch (type_) {
    case Type::Polar:
        pv.type = 2;
        pv.polar = core::ArrayPolarCommand{center_, items_, core::to_radians(fill_), rotate_, 0, item_rows_,
                                           item_row_space_};
        pv.polar.base = base_.value_or(core::Vec2{});
        pv.polar.has_base = base_.has_value();
        break;
    case Type::Path:
        pv.type = 3;
        pv.path = path_command(ctx);
        break;
    default:
        pv.type = 1;
        pv.rect.rows = rows_;
        pv.rect.cols = cols_;
        pv.rect.dx = dx_;
        pv.rect.dy = dy_;
        pv.rect.auto_spacing = auto_spacing_;
        break;
    }
    ctx.submit(std::move(pv));
}

void ArrayCommand::finish(CommandContext& ctx) {
    switch (type_) {
    case Type::Polar: {
        core::ArrayPolarCommand c{center_, items_, core::to_radians(fill_), rotate_, ctx.group_id(),
                                  item_rows_, item_row_space_};
        c.base = base_.value_or(core::Vec2{});
        c.has_base = base_.has_value();
        c.associative = s_associative_;
        ctx.submit(c);
        break;
    }
    case Type::Path: {
        core::ArrayPathCommand c = path_command(ctx);
        c.associative = s_associative_;
        c.group = ctx.group_id();
        ctx.submit(c);
        break;
    }
    default: {
        core::ArrayRectCommand c;
        c.rows = rows_;
        c.cols = cols_;
        c.dx = dx_;
        c.dy = dy_;
        c.auto_spacing = auto_spacing_;
        c.base = base_.value_or(core::Vec2{});
        c.has_base = base_.has_value();
        c.associative = s_associative_;
        c.group = ctx.group_id();
        ctx.submit(c);
        break;
    }
    }
    done_ = true;
}

void ArrayCommand::ask(CommandContext& ctx, std::vector<Q> qs) {
    queue_ = std::move(qs);
    state_ = State::Ask;
    ask_next(ctx);
}

void ArrayCommand::ask_next(CommandContext& ctx) {
    if (queue_.empty()) {
        if (type_ == Type::Polar && !center_set_) {
            state_ = State::Center; // a base point given before the centre: the centre next
            ctx.set_prompt("Specify center point of array or [Base point/Axis of rotation]: ");
            return;
        }
        state_ = State::Main;
        preview(ctx);
        main_prompt(ctx);
        return;
    }
    const auto n = [](int v) { return std::to_string(v); };
    const auto yn = [](bool b) { return std::string(b ? "Yes" : "No"); };
    std::string p;
    switch (queue_.front()) {
    case Q::Assoc: p = "Create associative array [Yes/No] <" + yn(s_associative_) + ">: "; break;
    case Q::Base:
        p = type_ == Type::Path ? "Specify base point or [Key point] <end of path curve>: "
                                : "Specify base point or [Key point] <centroid>: ";
        break;
    case Q::Cols: p = "Enter the number of columns or [Expression] <" + n(cols_) + ">: "; break;
    case Q::Rows: p = "Enter the number of rows or [Expression] <" + n(rows_) + ">: "; break;
    case Q::ColSpace:
        p = queue_.size() > 1 && queue_[1] == Q::RowSpace
                ? "Specify the distance between columns or [Unit cell] <" + len(ctx, dx_) + ">: "
                : "Specify the distance between columns or [Total/Expression] <" + len(ctx, dx_) + ">: ";
        break;
    case Q::RowSpace:
        p = queue_.size() > 1 ? "Specify the distance between rows or [Total/Expression] <" + len(ctx, dy_) + ">: "
                              : "Specify the distance between rows <" + len(ctx, dy_) + ">: ";
        break;
    case Q::ColTotal:
        p = "Specify the total distance between first and last columns <" + len(ctx, dx_ * (cols_ - 1)) + ">: ";
        break;
    case Q::RowTotal:
        p = "Specify the total distance between first and last rows <" +
            len(ctx, (type_ == Type::Polar ? item_row_space_ * (item_rows_ - 1) : dy_ * (rows_ - 1))) + ">: ";
        break;
    case Q::RowElev: p = "Specify the incrementing elevation between rows or [Expression] <0>: "; break;
    case Q::Levels: p = "Enter the number of levels or [Expression] <" + n(levels_) + ">: "; break;
    case Q::LevelSpace:
        p = "Specify the distance between levels or [Total/Expression] <" + len(ctx, level_space_) + ">: ";
        break;
    case Q::LevelTotal:
        p = "Specify the total distance between first and last levels <" + len(ctx, level_space_ * (levels_ - 1)) +
            ">: ";
        break;
    case Q::Items: p = "Enter number of items in array or [Expression] <" + n(items_) + ">: "; break;
    // Amounts of turn in degrees, as they are typed: not directions, so a full circle
    // shows 360 and neither ANGBASE nor ANGDIR moves them.
    case Q::AngleBetween:
        p = "Specify angle between items or [EXpression] <" + degrees_text(core::to_radians(angle_between())) + ">: ";
        break;
    case Q::Fill:
        p = "Specify the angle to fill (+=ccw, -=cw) or [EXpression] <" + degrees_text(core::to_radians(fill_)) + ">: ";
        break;
    case Q::RotItems: p = "Rotate arrayed items? [Yes/No] <" + yn(rotate_) + ">: "; break;
    case Q::ItemRows: p = "Enter the number of rows or [Expression] <" + n(item_rows_) + ">: "; break;
    case Q::ItemRowSpace:
        p = "Specify the distance between rows or [Total/Expression] <" + len(ctx, item_row_space_) + ">: ";
        break;
    case Q::ItemRowTotal: p = "Specify the total distance between first and last rows <" + len(ctx, item_row_space_ * (item_rows_ - 1)) + ">: "; break;
    case Q::Method: p = std::string("Enter path method [Divide/Measure] <") + (measure_ ? "Measure" : "Divide") + ">: "; break;
    case Q::PathSpace:
        p = "Specify the distance between items along path or [Expression] <" + len(ctx, path_space_) + ">: ";
        break;
    case Q::PathItems:
        p = "Specify number of items or [Fill entire path/Expression] <" +
            (path_items_ > 0 ? n(path_items_) : std::string("Fill entire path")) + ">: ";
        break;
    case Q::PathDivideItems:
        p = "Enter number of items along path or [Expression] <" + n(std::max(path_items_, 2)) + ">: ";
        break;
    case Q::Align: p = "Align arrayed items to the path? [Yes/No] <" + yn(align_) + ">: "; break;
    case Q::ZDir: p = "Maintain Z direction of items? [Yes/No] <Yes>: "; break;
    case Q::Tangent: p = "Specify first point of tangent vector or [Normal]: "; break;
    case Q::Tangent2: p = "Specify second point of tangent vector: "; break;
    case Q::CellCorner1: p = "Specify first corner of unit cell: "; break;
    case Q::CellCorner2: p = "Specify other corner: "; break;
    case Q::Expression: p = "Enter an expression: "; break;
    }
    ctx.set_prompt(p);
}

void ArrayCommand::answer(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    Q q = queue_.front();
    double v = 0.0;
    bool have = false;
    if (q == Q::Expression) {
        std::string error;
        const auto r = calc::evaluate(t, error);
        if (!r || r->vector) {
            ctx.echo(error.empty() ? "Requires a number." : error);
            return;
        }
        q = *expression_for_;
        v = r->x;
        have = true;
    }
    const auto counts = q == Q::Cols || q == Q::Rows || q == Q::Levels || q == Q::Items || q == Q::ItemRows ||
                        q == Q::PathItems || q == Q::PathDivideItems;
    const auto lengths = q == Q::ColSpace || q == Q::RowSpace || q == Q::ColTotal || q == Q::RowTotal ||
                         q == Q::RowElev || q == Q::LevelSpace || q == Q::LevelTotal || q == Q::ItemRowSpace || q == Q::ItemRowTotal ||
                         q == Q::PathSpace || q == Q::AngleBetween || q == Q::Fill;
    if (!have && (counts || lengths) && (u == "E" || u == "EX" || u == "EXPRESSION")) {
        expression_for_ = q;
        queue_.front() = Q::Expression;
        ask_next(ctx);
        return;
    }
    if (!have && !t.empty() && (counts || lengths)) {
        if (!parse_number(t, v)) {
            if (q == Q::ColSpace && queue_.size() > 1 && queue_[1] == Q::RowSpace && (u == "U" || u == "UNIT CELL")) {
                queue_.clear();
                queue_.push_back(Q::CellCorner1);
                queue_.push_back(Q::CellCorner2);
                ask_next(ctx);
                return;
            }
            if ((q == Q::ColSpace || q == Q::RowSpace || q == Q::ItemRowSpace || q == Q::LevelSpace) &&
                !(q == Q::ColSpace && queue_.size() > 1 && queue_[1] == Q::RowSpace) && (u == "T" || u == "TOTAL")) {
                queue_.front() = q == Q::ColSpace   ? Q::ColTotal
                                 : q == Q::RowSpace ? Q::RowTotal
                                 : q == Q::LevelSpace ? Q::LevelTotal
                                                      : Q::ItemRowTotal;
                ask_next(ctx);
                return;
            }
            if (q == Q::PathItems && array_kw(u, "F", "FILL ENTIRE PATH")) {
                path_items_ = 0;
                queue_.erase(queue_.begin());
                ask_next(ctx);
                return;
            }
            ctx.echo(counts ? "Requires a positive integer." : "Requires a number.");
            return;
        }
        have = true;
    }
    if (have && !std::isfinite(v)) {
        ctx.echo("Requires a finite number.");
        return;
    }
    if (counts && have && (v < 1.0 || v > std::numeric_limits<int>::max() ||
                          std::abs(v - std::round(v)) > 1e-9)) {
        ctx.echo("Requires a positive integer.");
        return;
    }
    const int iv = counts && have ? static_cast<int>(std::round(v)) : 0;
    switch (q) {
    case Q::Assoc:
        if (array_kw(u, "Y", "YES")) {
            s_associative_ = true;
        } else if (array_kw(u, "N", "NO")) {
            s_associative_ = false;
        } else if (!u.empty()) {
            ctx.echo("Enter Yes or No.");
            return;
        }
        break;
    case Q::Base:
        if (array_kw(u, "K", "KEY POINT")) {
            ctx.set_prompt("Specify key point on source objects as base point: ");
            return; // the point that follows answers it
        }
        if (t.empty()) {
            base_.reset(); // the centroid
        } else {
            const auto p = read_point(ctx, text);
            if (!p) {
                return;
            }
            base_ = *p;
        }
        break;
    case Q::Cols: cols_ = have ? iv : cols_; break;
    case Q::Rows: rows_ = have ? iv : rows_; break;
    case Q::ColSpace:
        if (have) {
            dx_ = v;
            auto_spacing_ = false;
        }
        break;
    case Q::RowSpace:
        if (have) {
            dy_ = v;
            auto_spacing_ = false;
        }
        break;
    case Q::ColTotal:
        if (have && cols_ > 1) {
            dx_ = v / (cols_ - 1);
            auto_spacing_ = false;
        }
        break;
    case Q::RowTotal:
        if (have && rows_ > 1) {
            dy_ = v / (rows_ - 1);
            auto_spacing_ = false;
        }
        break;
    case Q::RowElev:
        break; // rows rise in Z: nothing to see in plan
    case Q::Levels:
        if (have && iv > 1) {
            ctx.echo("Levels stack the array in Z: a 2D drawing keeps one level.");
        }
        break;
    case Q::LevelSpace:
        level_space_ = have ? v : level_space_;
        break;
    case Q::LevelTotal:
        if (have && levels_ > 1) {
            level_space_ = v / (levels_ - 1);
        }
        break;
    case Q::Items:
        items_ = have ? iv : items_;
        break;
    case Q::AngleBetween:
        if (have) {
            fill_ = std::abs(std::abs(v * items_) - 360.0) < 1e-9 ? std::copysign(360.0, v) : v * (items_ - 1);
        }
        break;
    case Q::Fill:
        if (have) {
            if (std::abs(v) < 1e-12 || std::abs(v) > 360.0) {
                ctx.echo("Requires an angle between -360 and 360, not 0.");
                return;
            }
            fill_ = v;
        }
        break;
    case Q::RotItems:
        if (!t.empty()) {
            rotate_ = !array_kw(u, "N", "NO");
        }
        break;
    case Q::ItemRows: item_rows_ = have ? iv : item_rows_; break;
    case Q::ItemRowSpace: item_row_space_ = have ? v : item_row_space_; break;
    case Q::ItemRowTotal:
        if (have && item_rows_ > 1) {
            item_row_space_ = v / (item_rows_ - 1);
        }
        break;
    case Q::Method:
        if (array_kw(u, "D", "DIVIDE")) {
            measure_ = false;
        } else if (array_kw(u, "M", "MEASURE")) {
            measure_ = true;
        }
        break;
    case Q::PathSpace:
        if (have) {
            if (v <= 0.0) {
                ctx.echo("Requires a positive distance.");
                return;
            }
            path_space_ = v;
            path_auto_ = false;
        }
        break;
    case Q::PathItems: path_items_ = have ? iv : path_items_; break;
    case Q::PathDivideItems:
        if (have && iv < 2) {
            ctx.echo("Requires an integer of 2 or more.");
            return;
        }
        path_items_ = have ? iv : std::max(path_items_, 2);
        break;
    case Q::Align:
        if (!t.empty()) {
            align_ = !array_kw(u, "N", "NO");
        }
        break;
    case Q::ZDir:
        break; // a 2D drawing's items keep their Z direction
    case Q::Tangent: {
        // Two points on the selection: that direction is set along the path at the first
        // item. Normal: the selection as drawn (a 2D drawing's normal is its Z).
        if (array_kw(u, "N", "NORMAL")) {
            tangent_.reset();
            break;
        }
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        tangent_from_ = *p;
        ctx.set_last_point(*p);
        queue_.insert(queue_.begin() + 1, Q::Tangent2);
        break;
    }
    case Q::Tangent2: {
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        if (core::length(*p - tangent_from_) < 1e-12) {
            ctx.echo("The two points of the tangent vector must differ.");
            return;
        }
        tangent_ = std::atan2(p->y - tangent_from_.y, p->x - tangent_from_.x);
        break;
    }
    case Q::CellCorner1: {
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        cell1_ = *p;
        ctx.set_last_point(*p);
        break;
    }
    case Q::CellCorner2: {
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        dx_ = p->x - cell1_.x;
        dy_ = p->y - cell1_.y;
        auto_spacing_ = false;
        break;
    }
    case Q::Expression:
        break;
    }
    queue_.erase(queue_.begin());
    ask_next(ctx);
}

void ArrayCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Select:
        if (select_.active() && select_.input(ctx, text) == SelectObjectsPhase::Result::Continue) {
            return;
        }
        if (!ctx.has_selection()) {
            done_ = true;
            return;
        }
        begin(ctx);
        return;
    case State::Type:
        if (u.empty() || array_kw(u, "R", "RECTANGULAR")) {
            type_ = Type::Rect;
        } else if (array_kw(u, "PA", "PATH")) {
            type_ = Type::Path;
        } else if (array_kw(u, "PO", "POLAR")) {
            type_ = Type::Polar;
        } else {
            ctx.echo(u == "P" ? "Ambiguous: enter PA for path or PO for polar." : "Enter R, PA or PO.");
            return;
        }
        begin_type(ctx);
        return;
    case State::Center:
        if (array_kw(u, "B", "BASE POINT")) {
            ask(ctx, {Q::Base});
            return;
        }
        if (array_kw(u, "A", "AXIS OF ROTATION")) {
            ctx.echo("An axis of rotation is for 3D: a 2D array turns about a centre point.");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            center_ = *p;
            center_set_ = true;
            ctx.set_last_point(*p);
            state_ = State::Main;
            preview(ctx);
            main_prompt(ctx);
        }
        return;
    case State::PathPick:
        if (const auto p = read_point(ctx, text)) {
            path_pick_ = *p;
            state_ = State::Main;
            preview(ctx);
            main_prompt(ctx);
        }
        return;
    case State::Ask:
        answer(ctx, text);
        return;
    case State::Main:
        break;
    }
    if (u.empty() || array_kw(u, "X", "EXIT")) {
        finish(ctx);
        return;
    }
    if (array_kw(u, "AS", "ASSOCIATIVE")) {
        ask(ctx, {Q::Assoc});
        return;
    }
    if (array_kw(u, "B", "BASE POINT")) {
        ask(ctx, {Q::Base});
        return;
    }
    if (array_kw(u, "L", "LEVELS")) {
        ask(ctx, {Q::Levels, Q::LevelSpace});
        return;
    }
    if (type_ == Type::Rect) {
        if (array_kw(u, "COU", "COUNT")) {
            ask(ctx, {Q::Cols, Q::Rows});
        } else if (array_kw(u, "S", "SPACING")) {
            ask(ctx, {Q::ColSpace, Q::RowSpace});
        } else if (array_kw(u, "COL", "COLUMNS")) {
            ask(ctx, {Q::Cols, Q::ColSpace});
        } else if (array_kw(u, "R", "ROWS")) {
            ask(ctx, {Q::Rows, Q::RowSpace, Q::RowElev});
        } else {
            ctx.echo("Pick an option, or Enter to make the array.");
        }
        return;
    }
    if (type_ == Type::Polar) {
        if (array_kw(u, "I", "ITEMS")) {
            ask(ctx, {Q::Items});
        } else if (array_kw(u, "A", "ANGLE BETWEEN")) {
            ask(ctx, {Q::AngleBetween});
        } else if (array_kw(u, "F", "FILL ANGLE")) {
            ask(ctx, {Q::Fill});
        } else if (array_kw(u, "ROW", "ROWS")) {
            ask(ctx, {Q::ItemRows, Q::ItemRowSpace, Q::RowElev});
        } else if (array_kw(u, "ROT", "ROTATE ITEMS")) {
            ask(ctx, {Q::RotItems});
        } else {
            ctx.echo("Pick an option, or Enter to make the array.");
        }
        return;
    }
    // Path
    if (array_kw(u, "M", "METHOD")) {
        ask(ctx, {Q::Method});
    } else if (array_kw(u, "T", "TANGENT DIRECTION")) {
        ask(ctx, {Q::Tangent});
    } else if (array_kw(u, "I", "ITEMS")) {
        if (measure_) {
            ask(ctx, {Q::PathSpace, Q::PathItems});
        } else {
            ask(ctx, {Q::PathDivideItems});
        }
    } else if (array_kw(u, "R", "ROWS")) {
        ask(ctx, {Q::ItemRows, Q::ItemRowSpace, Q::RowElev});
    } else if (array_kw(u, "A", "ALIGN ITEMS")) {
        ask(ctx, {Q::Align});
    } else if (array_kw(u, "Z", "Z DIRECTION")) {
        ask(ctx, {Q::ZDir});
    } else {
        ctx.echo("Pick an option, or Enter to make the array.");
    }
}

void ArrayCommand::cancel(CommandContext& ctx) {
    ctx.submit(core::ArrayPreviewCommand{}); // the preview goes
    ctx.echo("*Cancel*");
    done_ = true;
}

void ArrayEditCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.has_selection() && ctx.selected_array().kind != core::BlockArray::Kind::None) {
        begin(ctx);
        return;
    }
    select_.begin(ctx, "Select array: ");
}

void ArrayEditCommand::begin(CommandContext& ctx) {
    array_ = ctx.selected_array();
    if (array_.kind == core::BlockArray::Kind::None || array_.values.size() < 4) {
        ctx.echo("Select one associative array. ARRAY makes them; -ARRAY and older arrays are separate objects.");
        done_ = true;
        return;
    }
    ask(ctx, Q::Main);
}

void ArrayEditCommand::set(CommandContext& ctx, std::size_t parameter, double value) {
    if (parameter >= array_.values.size()) {
        return;
    }
    array_.values[parameter].x = value;
    core::DynamicValueCommand c; // the one selected
    c.parameter = static_cast<std::uint32_t>(parameter);
    c.value = {value, 0.0};
    c.group = ctx.group_id();
    ctx.submit(c);
}

void ArrayEditCommand::ask(CommandContext& ctx, Q q) {
    using K = core::BlockArray::Kind;
    q_ = q;
    const bool path = array_.kind == K::Path;
    const auto count = [&](std::size_t i) { return std::to_string(static_cast<long long>(array_.values[i].x)); };
    const auto length = [&](double v) { return core::units::format_length(v, ctx.units()); };
    const double items = array_.values[0].x;
    const double fill = array_.values[1].x;
    std::string p;
    switch (q) {
    case Q::Main:
        p = array_.kind == K::Rectangular ? "Enter an option [Source/Rows/Columns/eXit] <eXit>: "
            : path ? "Enter an option [Source/Method/Items/Rows/Align items/eXit] <eXit>: "
                   : "Enter an option [Source/Items/Angle between/Fill angle/Rows/ROTate items/eXit] <eXit>: ";
        break;
    case Q::First:
        p = array_.kind == K::Rectangular ? "Enter the number of columns <" + count(0) + ">: "
            : path && fill > 0.0          ? "Specify number of items or [Fill entire path] <" + count(0) + ">: "
                                          : "Enter number of items in array <" + count(0) + ">: ";
        break;
    case Q::Spacing:
        p = path ? "Specify the distance between items along path <" + length(fill) + ">: "
                 : "Specify the distance between columns or [Total] <" + length(fill) + ">: ";
        break;
    case Q::Total:
        p = "Specify the total distance between first and last columns <" + length(fill * (items - 1.0)) + ">: ";
        break;
    case Q::Between: {
        const bool full = std::abs(std::abs(fill) - core::kTwoPi) < 1e-9;
        p = "Specify angle between items <" + degrees_text(items > 1.0 ? fill / (full ? items : items - 1.0) : fill) + ">: ";
        break;
    }
    case Q::Fill:
        p = "Specify the angle to fill (+=ccw, -=cw) <" + degrees_text(fill) + ">: ";
        break;
    case Q::Rows:
        p = "Enter the number of rows <" + count(2) + ">: ";
        break;
    case Q::RowSpacing:
        p = "Specify the distance between rows or [Total] <" + length(array_.values[3].x) + ">: ";
        break;
    case Q::RowTotal:
        p = "Specify the total distance between first and last rows <" +
            length(array_.values[3].x * (array_.values[2].x - 1.0)) + ">: ";
        break;
    case Q::Method:
        p = std::string("Enter path method [Divide/Measure] <") + (fill > 0.0 ? "Measure" : "Divide") + ">: ";
        break;
    case Q::Turn: {
        const std::string now = array_.values.size() > 4 && array_.values[4].x != 0.0 ? "Yes" : "No";
        p = (path ? "Align arrayed items to the path? [Yes/No] <" : "Rotate arrayed items? [Yes/No] <") + now + ">: ";
        break;
    }
    }
    ctx.set_prompt(p);
}

void ArrayEditCommand::answer(CommandContext& ctx, const std::string& t) {
    using K = core::BlockArray::Kind;
    const std::string u = upper(t);
    const bool path = array_.kind == K::Path;
    if (q_ == Q::Method) {
        const double items = std::max(array_.values[0].x, 2.0);
        if (array_kw(u, "D", "DIVIDE")) {
            set(ctx, 1, 0.0);
        } else if (array_kw(u, "M", "MEASURE")) {
            if (array_.values[1].x <= 0.0 && array_.path_length > 0.0) {
                set(ctx, 1, array_.path_length / items); // as they are now, for the distance to be given
            }
            ask(ctx, Q::Spacing);
            return;
        } else if (!u.empty()) {
            ctx.echo("Enter Divide or Measure.");
            return;
        }
        ask(ctx, Q::Main);
        return;
    }
    if (q_ == Q::Turn) {
        if (array_kw(u, "Y", "YES") || array_kw(u, "N", "NO")) {
            set(ctx, 4, u.front() == 'Y' ? 1.0 : 0.0);
        } else if (!u.empty()) {
            ctx.echo("Enter Yes or No.");
            return;
        }
        ask(ctx, Q::Main);
        return;
    }
    const bool total = array_kw(u, "T", "TOTAL");
    if (total && q_ == Q::Spacing && !path) {
        ask(ctx, Q::Total);
        return;
    }
    if (total && q_ == Q::RowSpacing) {
        ask(ctx, Q::RowTotal);
        return;
    }
    const bool counted = q_ == Q::First || q_ == Q::Rows;
    double v = 0.0;
    const bool given = !t.empty();
    if (given && q_ == Q::First && path && array_.values[1].x > 0.0 && array_kw(u, "F", "FILL ENTIRE PATH")) {
        v = std::floor(array_.path_length / array_.values[1].x + 1e-9) + 1.0;
    } else if (given && (!parse_number(t, v) || !std::isfinite(v))) {
        ctx.echo(counted ? "Requires a positive integer." : "Requires a number.");
        return;
    }
    if (given && counted && (v < 1.0 || v > static_cast<double>(core::kArrayItemLimit) || v != std::floor(v))) {
        ctx.echo("Requires a positive integer.");
        return;
    }
    const auto spread = [](double whole, double number) { return number > 1.0 ? whole / (number - 1.0) : whole; };
    const double items = array_.values[0].x;
    switch (q_) {
    case Q::First:
        if (given) {
            set(ctx, 0, v);
        }
        if (array_.kind == K::Rectangular) {
            ask(ctx, Q::Spacing);
            return;
        }
        break;
    case Q::Spacing:
        if (given && path && v <= 0.0) {
            ctx.echo("Requires a positive distance.");
            return;
        }
        if (given) {
            set(ctx, 1, v);
        }
        if (path) {
            ask(ctx, Q::First);
            return;
        }
        break;
    case Q::Total:
        if (given) {
            set(ctx, 1, spread(v, items));
        }
        break;
    case Q::Between:
        if (given) {
            const double whole = std::abs(std::abs(v * items) - 360.0) < 1e-9 ? v * items : v * std::max(items - 1.0, 1.0);
            if (v == 0.0 || std::abs(whole) > 360.0) {
                ctx.echo("The items would go more than once around.");
                return;
            }
            set(ctx, 1, core::to_radians(whole));
        }
        break;
    case Q::Fill:
        if (given && (std::abs(v) < 1e-9 || std::abs(v) > 360.0)) {
            ctx.echo("Requires an angle between -360 and 360, not 0.");
            return;
        }
        if (given) {
            set(ctx, 1, core::to_radians(v));
        }
        break;
    case Q::Rows:
        if (given) {
            set(ctx, 2, v);
        }
        ask(ctx, Q::RowSpacing);
        return;
    case Q::RowSpacing:
        if (given) {
            set(ctx, 3, v);
        }
        break;
    case Q::RowTotal:
        if (given) {
            set(ctx, 3, spread(v, array_.values[2].x));
        }
        break;
    case Q::Main:
    case Q::Method:
    case Q::Turn:
        break;
    }
    ask(ctx, Q::Main);
}

void ArrayEditCommand::input(CommandContext& ctx, const std::string& text) {
    using K = core::BlockArray::Kind;
    if (select_.active()) {
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            begin(ctx);
        }
        return;
    }
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    if (q_ != Q::Main) {
        answer(ctx, t);
        return;
    }
    const bool polar = array_.kind == K::Polar;
    const bool path = array_.kind == K::Path;
    if (u.empty() || array_kw(u, "X", "EXIT")) {
        done_ = true;
    } else if (array_kw(u, "S", "SOURCE")) {
        core::BlockEditCommand c;
        c.name = array_.source;
        c.group = ctx.group_id();
        ctx.submit(std::move(c));
        ctx.echo("Edit the objects of the first item. ARRAYCLOSE saves them to every item.");
        done_ = true;
    } else if (array_kw(u, "R", "ROWS")) {
        ask(ctx, Q::Rows);
    } else if (!polar && !path && array_kw(u, "C", "COLUMNS")) {
        ask(ctx, Q::First);
    } else if ((polar || path) && array_kw(u, "I", "ITEMS")) {
        ask(ctx, path && array_.values[1].x > 0.0 ? Q::Spacing : Q::First);
    } else if (polar && array_kw(u, "A", "ANGLE BETWEEN")) {
        ask(ctx, Q::Between);
    } else if (polar && array_kw(u, "F", "FILL ANGLE")) {
        ask(ctx, Q::Fill);
    } else if ((polar && array_kw(u, "ROT", "ROTATE ITEMS")) || (path && array_kw(u, "A", "ALIGN ITEMS"))) {
        ask(ctx, Q::Turn);
    } else if (path && array_kw(u, "M", "METHOD")) {
        ask(ctx, Q::Method);
    } else {
        ctx.echo("Pick an option, or Enter to finish.");
    }
}

void ArrayEditCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void ArrayClassicCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (!ctx.has_selection()) {
        state_ = State::Select;
        select_.begin(ctx);
        return;
    }
    begin(ctx);
}

void ArrayClassicCommand::selection_gesture(CommandContext& ctx) {
    if (state_ == State::Select && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        input(ctx, "");
    }
}

void ArrayClassicCommand::begin(CommandContext& ctx) {
    state_ = State::Type;
    ctx.set_prompt("Enter the type of array [Rectangular/Polar] <R>: ");
}

void ArrayClassicCommand::make_rect(CommandContext& ctx) {
    core::ArrayRectCommand cmd;
    cmd.rows = rows_;
    cmd.cols = cols_;
    cmd.dx = col_space_;
    cmd.dy = row_space_;
    cmd.group = ctx.group_id();
    ctx.submit(cmd);
    done_ = true;
}

void ArrayClassicCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    double v = 0.0;
    const auto read_count = [&](int fallback, int minimum, int& result) {
        double value = fallback;
        if ((!t.empty() && !parse_number(t, value)) || !std::isfinite(value) || value < minimum ||
            value > std::numeric_limits<int>::max() || value != std::floor(value)) {
            ctx.echo("Requires a positive integer within the supported range.");
            return false;
        }
        result = static_cast<int>(value);
        return true;
    };
    switch (state_) {
    case State::Select:
        if (select_.active() && select_.input(ctx, text) == SelectObjectsPhase::Result::Continue) {
            return;
        }
        if (!ctx.has_selection()) {
            done_ = true;
            return;
        }
        begin(ctx);
        return;
    case State::Type:
        if (u == "P" || u == "PO" || u == "POLAR") {
            state_ = State::Center;
            ctx.set_prompt("Specify center point of array or [Base]: ");
        } else if (u.empty() || u == "R" || u == "RECTANGULAR") {
            state_ = State::Rows;
            ctx.set_prompt("Enter the number of rows (---) <1>: ");
        } else {
            ctx.echo("Enter R or P.");
        }
        return;
    case State::Rows:
        if (!read_count(1, 1, rows_)) return;
        state_ = State::Cols;
        ctx.set_prompt("Enter the number of columns (|||) <1>: ");
        return;
    case State::Cols:
        if (!read_count(1, 1, cols_)) return;
        if (rows_ == 1 && cols_ == 1) {
            ctx.echo("One-element array, nothing to do.");
            done_ = true;
            return;
        }
        if (rows_ > 1) {
            state_ = State::RowSpace;
            ctx.set_prompt("Enter the distance between rows or specify unit cell (---): ");
        } else {
            state_ = State::ColSpace;
            ctx.set_prompt("Specify the distance between columns (|||): ");
        }
        return;
    case State::RowSpace:
        if (t.find(',') == std::string::npos && !ctx.input_is_pick() && parse_number(t, v)) {
            row_space_ = v;
            if (cols_ == 1) {
                make_rect(ctx);
                return;
            }
            state_ = State::ColSpace;
            ctx.set_prompt("Specify the distance between columns (|||): ");
        } else if (const auto p = read_point(ctx, text)) {
            corner_ = *p; // a unit cell: its two corners give both distances
            ctx.set_last_point(*p);
            state_ = State::CellCorner;
            ctx.set_prompt("Specify other corner: ");
        }
        return;
    case State::CellCorner:
        if (const auto p = read_point(ctx, text)) {
            col_space_ = p->x - corner_.x;
            row_space_ = p->y - corner_.y;
            make_rect(ctx);
        }
        return;
    case State::ColSpace:
        if (!parse_number(t, v)) {
            ctx.echo("Requires a distance.");
            return;
        }
        col_space_ = v;
        make_rect(ctx);
        return;
    case State::Center:
        if (u == "B" || u == "BASE") {
            state_ = State::Base;
            ctx.set_prompt("Specify base point of objects: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            center_ = *p;
            ctx.set_last_point(*p);
            state_ = State::Items;
            ctx.set_prompt("Enter the number of items in the array: ");
        }
        return;
    case State::Base:
        if (const auto p = read_point(ctx, text)) {
            base_ = *p; // the point of the objects that goes round the centre
            state_ = State::Center;
            ctx.set_prompt("Specify center point of array: ");
        }
        return;
    case State::Items:
        if (t.empty()) items_ = 0;
        else if (!read_count(0, 2, items_)) return;
        state_ = State::Fill;
        ctx.set_prompt("Specify the angle to fill (+=ccw, -=cw) <360>: ");
        return;
    case State::Fill:
        fill_ = t.empty() ? 360.0 : (parse_number(t, v) ? v : 360.0);
        if (items_ == 0 || std::abs(fill_) < 1e-12) {
            state_ = State::Between;
            ctx.set_prompt(items_ == 0 ? "Angle between items: " : "Angle between items (+=ccw, -=cw): ");
            return;
        }
        state_ = State::Rotate;
        ctx.set_prompt("Rotate arrayed objects? [Yes/No] <Y>: ");
        return;
    case State::Between:
        if (!parse_number(t, v) || !std::isfinite(v) || std::abs(v) < 1e-12) {
            ctx.echo("Requires a nonzero angle.");
            return;
        }
        if (items_ == 0) {
            const double count = std::floor(std::abs(fill_ / v) + 1e-9) +
                                 (std::abs(std::abs(fill_) - 360.0) < 1e-9 ? 0 : 1);
            if (!std::isfinite(count) || count > std::numeric_limits<int>::max()) {
                ctx.echo("Too many array items. Increase the angle between items.");
                return;
            }
            items_ = std::max(2, static_cast<int>(count));
            fill_ = std::abs(std::abs(fill_) - 360.0) < 1e-9 ? std::copysign(360.0, v) : v * (items_ - 1);
        } else {
            fill_ = v * (items_ - 1);
        }
        state_ = State::Rotate;
        ctx.set_prompt("Rotate arrayed objects? [Yes/No] <Y>: ");
        return;
    case State::Rotate: {
        core::ArrayPolarCommand c{center_, items_, core::to_radians(fill_), !(u == "N" || u == "NO"), ctx.group_id()};
        c.base = base_.value_or(core::Vec2{});
        c.has_base = base_.has_value();
        c.own_anchors = true; // without a base point, each object's own reference point
        ctx.submit(c);
        done_ = true;
        return;
    }
    }
}

void ArrayClassicCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}


// ---------------------------------------------------------------------------
// EXTEND (pick the object to extend; repeats)
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// FILLET (radius, then two lines)
// ---------------------------------------------------------------------------
void FilletCommand::prompt_first(CommandContext& ctx) {
    state_ = State::First;
    ctx.set_prompt("Select first object or [Undo/Polyline/Radius/Trim/Multiple]: ");
}

namespace {
/// FILLET / CHAMFER's second-object prompt: what a pick there would make shows under the
/// cursor.
void fillet_band(CommandContext& ctx, core::Vec2 first, double radius, bool trim, bool chamfer, double d1, double d2,
                 double chamfer_angle = -1.0) {
    PreviewSpec pv;
    pv.fillet_hover = true;
    pv.fillet_first = first;
    pv.fillet_radius = radius;
    pv.fillet_trim = trim;
    pv.fillet_chamfer = chamfer;
    pv.chamfer_d1 = d1;
    pv.chamfer_d2 = d2;
    pv.chamfer_angle = chamfer_angle;
    ctx.set_preview(std::move(pv));
}
} // namespace

void FilletCommand::start(CommandContext& ctx) {
    ctx.echo(std::string("Current settings: Mode = ") + (s_trim_ ? "TRIM" : "NOTRIM") +
             ", Radius = " + core::units::format_length(s_radius_, ctx.units()));
    prompt_first(ctx);
}

void FilletCommand::after_fillet(CommandContext& ctx) {
    if (multiple_) {
        (void)ctx.new_group(); // each fillet its own undo step
        prompt_first(ctx);
    } else {
        done_ = true;
    }
}

void FilletCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    double v = 0.0;
    switch (state_) {
    case State::First:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "U" || u == "UNDO") {
            // Each Undo takes back one more of this run's corners; the engine says "Nothing
            // to undo." once they are all gone.
            ctx.submit(core::UndoLastGroupCommand{ctx.command_group()});
            return;
        }
        if (u == "P" || u == "POLYLINE") {
            state_ = State::Polyline;
            ctx.set_prompt("Select 2D polyline or [Radius]: ");
            return;
        }
        if (u == "R" || u == "RADIUS") {
            return_ = State::First;
            state_ = State::Radius;
            ctx.set_prompt("Specify fillet radius <" + core::units::format_length(s_radius_, ctx.units()) + ">: ");
            return;
        }
        if (u == "T" || u == "TRIM") {
            state_ = State::TrimMode;
            ctx.set_prompt(std::string("Enter Trim mode option [Trim/No trim] <") + (s_trim_ ? "Trim" : "No trim") + ">: ");
            return;
        }
        if (u == "M" || u == "MULTIPLE") {
            multiple_ = true;
            prompt_first(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            pick1_ = *p;
            state_ = State::Second;
            fillet_band(ctx, pick1_, s_radius_, s_trim_, false, 0.0, 0.0);
            ctx.set_prompt("Select second object or shift-select to apply corner or [Radius]: ");
        }
        return;
    case State::Second:
        if (u == "R" || u == "RADIUS") {
            ctx.set_preview({});
            return_ = State::Second;
            state_ = State::Radius;
            ctx.set_prompt("Specify fillet radius <" + core::units::format_length(s_radius_, ctx.units()) + ">: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            // Shift at the pick: a sharp corner (radius 0) this once.
            const double r = ctx.shift_held() ? 0.0 : s_radius_;
            ctx.set_preview({});
            last_group_ = ctx.group_id();
            ctx.submit(core::FilletPickCommand{pick1_, *p, r, ctx.pick_radius(), last_group_, s_trim_});
            after_fillet(ctx);
        }
        return;
    case State::Radius:
        if (t.empty()) {
            // Enter keeps the radius
        } else if (parse_number(t, v) && v >= 0.0) {
            s_radius_ = v;
        } else if (const auto p = read_point(ctx, text)) {
            s_radius_ = ctx.last_point() ? core::distance(*ctx.last_point(), *p) : 0.0;
        } else {
            ctx.echo("Value must be positive or zero.");
            return;
        }
        state_ = return_;
        if (state_ == State::First) {
            prompt_first(ctx);
        } else if (state_ == State::Second) {
            fillet_band(ctx, pick1_, s_radius_, s_trim_, false, 0.0, 0.0);
            ctx.set_prompt("Select second object or shift-select to apply corner or [Radius]: ");
        } else {
            ctx.set_prompt("Select 2D polyline or [Radius]: ");
        }
        return;
    case State::TrimMode:
        if (t.empty()) {
            // Enter keeps the mode shown in the brackets.
        } else if (u == "T" || u == "TRIM") {
            s_trim_ = true;
        } else if (u == "N" || u == "NO TRIM" || u == "NOTRIM" || u == "NO") {
            s_trim_ = false;
        } else {
            ctx.echo("Enter Trim or No trim.");
            return;
        }
        prompt_first(ctx);
        return;
    case State::Polyline:
        if (u == "R" || u == "RADIUS") {
            return_ = State::Polyline;
            state_ = State::Radius;
            ctx.set_prompt("Specify fillet radius <" + core::units::format_length(s_radius_, ctx.units()) + ">: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            last_group_ = ctx.group_id();
            ctx.submit(core::FilletPolylineCommand{*p, s_radius_, ctx.pick_radius(), last_group_});
            after_fillet(ctx);
        }
        return;
    }
}

void FilletCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// CHAMFER (Distance method, or Angle method: a length on the first line and an angle)
// ---------------------------------------------------------------------------
double ChamferCommand::dist1() const {
    return s_angle_method_ ? s_length_ : s_dist1_;
}

// The Angle method's second distance depends on the corner, so the engine works it out
// from angle() at each one.
double ChamferCommand::dist2() const {
    return s_angle_method_ ? 0.0 : s_dist2_;
}

double ChamferCommand::angle() const {
    return s_angle_method_ ? core::to_radians(s_angle_) : -1.0;
}

void ChamferCommand::prompt_first(CommandContext& ctx) {
    state_ = State::First;
    ctx.set_prompt("Select first line or [Undo/Polyline/Distance/Angle/Trim/mEthod/Multiple]: ");
}

void ChamferCommand::start(CommandContext& ctx) {
    const std::string mode = s_trim() ? "(TRIM mode) " : "(NOTRIM mode) ";
    if (s_angle_method_) {
        ctx.echo(mode + "Current chamfer Length = " + core::units::format_length(s_length_, ctx.units()) +
                 ", Angle = " + core::units::format_angle(core::to_radians(s_angle_), ctx.units()));
    } else {
        ctx.echo(mode + "Current chamfer Dist1 = " + core::units::format_length(s_dist1_, ctx.units()) +
                 ", Dist2 = " + core::units::format_length(s_dist2_, ctx.units()));
    }
    prompt_first(ctx);
}

void ChamferCommand::after_chamfer(CommandContext& ctx) {
    if (multiple_) {
        (void)ctx.new_group();
        prompt_first(ctx);
    } else {
        done_ = true;
    }
}

void ChamferCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    const auto back = [&] {
        state_ = return_;
        if (state_ == State::First) {
            prompt_first(ctx);
        } else if (state_ == State::Second) {
            fillet_band(ctx, pick1_, 0.0, s_trim(), true, dist1(), dist2(), angle());
            ctx.set_prompt("Select second line or shift-select to apply corner or [Distance/Angle/Method]: ");
        } else {
            ctx.set_prompt("Select 2D polyline or [Distance/Angle/mEthod]: ");
        }
    };
    const auto ask_distance = [&](State ret) {
        return_ = ret;
        state_ = State::Dist1;
        ctx.set_prompt("Specify first chamfer distance <" + core::units::format_length(s_dist1_, ctx.units()) + ">: ");
    };
    const auto ask_angle = [&](State ret) {
        return_ = ret;
        state_ = State::AngleLen;
        ctx.set_prompt("Specify chamfer length on the first line <" +
                       core::units::format_length(s_length_, ctx.units()) + ">: ");
    };
    const auto ask_method = [&](State ret) {
        return_ = ret;
        state_ = State::Method;
        ctx.set_prompt(std::string("Enter trim method [Distance/Angle] <") + (s_angle_method_ ? "Angle" : "Distance") + ">: ");
    };
    double v = 0.0;
    switch (state_) {
    case State::First:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "U" || u == "UNDO") {
            // Each Undo takes back one more of this run's corners; the engine says "Nothing
            // to undo." once they are all gone.
            ctx.submit(core::UndoLastGroupCommand{ctx.command_group()});
            return;
        }
        if (u == "P" || u == "POLYLINE") {
            state_ = State::Polyline;
            ctx.set_prompt("Select 2D polyline or [Distance/Angle/mEthod]: ");
            return;
        }
        if (u == "D" || u == "DISTANCE") {
            ask_distance(State::First);
            return;
        }
        if (u == "A" || u == "ANGLE") {
            ask_angle(State::First);
            return;
        }
        if (u == "T" || u == "TRIM") {
            state_ = State::TrimMode;
            ctx.set_prompt(std::string("Enter Trim mode option [Trim/No trim] <") + (s_trim() ? "Trim" : "No trim") + ">: ");
            return;
        }
        if (u == "E" || u == "METHOD") {
            ask_method(State::First);
            return;
        }
        if (u == "M" || u == "MULTIPLE") {
            multiple_ = true;
            prompt_first(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            pick1_ = *p;
            state_ = State::Second;
            fillet_band(ctx, pick1_, 0.0, s_trim(), true, dist1(), dist2(), angle());
            ctx.set_prompt("Select second line or shift-select to apply corner or [Distance/Angle/Method]: ");
        }
        return;
    case State::Second:
        if (u == "D" || u == "DISTANCE" || u == "A" || u == "ANGLE" || u == "M" || u == "METHOD") {
            ctx.set_preview({});
        }
        if (u == "D" || u == "DISTANCE") {
            ask_distance(State::Second);
            return;
        }
        if (u == "A" || u == "ANGLE") {
            ask_angle(State::Second);
            return;
        }
        if (u == "M" || u == "METHOD") {
            ask_method(State::Second);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            const bool sharp = ctx.shift_held(); // a clean corner this once
            ctx.set_preview({});
            last_group_ = ctx.group_id();
            core::ChamferPickCommand c{pick1_, *p, sharp ? 0.0 : dist1(), sharp ? 0.0 : dist2(),
                                       ctx.pick_radius(), last_group_, s_trim()};
            c.angle = sharp ? -1.0 : angle();
            ctx.submit(c);
            after_chamfer(ctx);
        }
        return;
    case State::Dist1:
        if (t.empty()) {
            // keeps the first distance
        } else if (parse_number(t, v) && v >= 0.0) {
            s_dist1_ = v;
        } else if (const auto p = read_point(ctx, text)) {
            s_dist1_ = ctx.last_point() ? core::distance(*ctx.last_point(), *p) : 0.0;
        } else {
            ctx.echo("Value must be positive or zero.");
            return;
        }
        s_angle_method_ = false;
        state_ = State::Dist2;
        // AutoCAD defaults the second distance to the first just entered.
        ctx.set_prompt("Specify second chamfer distance <" + core::units::format_length(s_dist1_, ctx.units()) + ">: ");
        return;
    case State::Dist2:
        if (t.empty()) {
            s_dist2_ = s_dist1_;
        } else if (parse_number(t, v) && v >= 0.0) {
            s_dist2_ = v;
        } else if (const auto p = read_point(ctx, text)) {
            s_dist2_ = ctx.last_point() ? core::distance(*ctx.last_point(), *p) : 0.0;
        } else {
            ctx.echo("Value must be positive or zero.");
            return;
        }
        back();
        return;
    case State::AngleLen:
        if (t.empty()) {
            // keeps the length
        } else if (parse_number(t, v) && v >= 0.0) {
            s_length_ = v;
        } else if (const auto p = read_point(ctx, text)) {
            s_length_ = ctx.last_point() ? core::distance(*ctx.last_point(), *p) : 0.0;
        } else {
            ctx.echo("Value must be positive or zero.");
            return;
        }
        state_ = State::AngleVal;
        ctx.set_prompt("Specify chamfer angle from the first line <" +
                       core::units::format_angle(core::to_radians(s_angle_), ctx.units()) + ">: ");
        return;
    case State::AngleVal:
        if (t.empty()) {
            // keeps the angle
        } else if (parse_number(t, v)) {
            s_angle_ = v;
        } else {
            ctx.echo("Requires valid numeric angle.");
            return;
        }
        s_angle_method_ = true;
        back();
        return;
    case State::Method:
        if (t.empty()) {
            // keeps the method
        } else if (u == "D" || u == "DISTANCE") {
            s_angle_method_ = false;
        } else if (u == "A" || u == "ANGLE") {
            s_angle_method_ = true;
        } else {
            ctx.echo("Enter Distance or Angle.");
            return;
        }
        back();
        return;
    case State::TrimMode:
        if (t.empty()) {
            // Enter keeps the mode shown in the brackets.
        } else if (u == "T" || u == "TRIM") {
            s_trim() = true;
        } else if (u == "N" || u == "NO TRIM" || u == "NOTRIM" || u == "NO") {
            s_trim() = false;
        } else {
            ctx.echo("Enter Trim or No trim.");
            return;
        }
        prompt_first(ctx);
        return;
    case State::Polyline:
        if (u == "D" || u == "DISTANCE") {
            ask_distance(State::Polyline);
            return;
        }
        if (u == "A" || u == "ANGLE") {
            ask_angle(State::Polyline);
            return;
        }
        if (u == "E" || u == "METHOD") {
            ask_method(State::Polyline);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            last_group_ = ctx.group_id();
            core::ChamferPolylineCommand c{*p, dist1(), dist2(), ctx.pick_radius(), last_group_};
            c.angle = angle();
            ctx.submit(c);
            after_chamfer(ctx);
        }
        return;
    }
}

void ChamferCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// TEXT (single-line): point -> height -> rotation -> content
// ---------------------------------------------------------------------------
namespace {
constexpr const char* kJustifyList = "[Left/Center/Right/Align/Middle/Fit/TL/TC/TR/ML/MC/MR/BL/BC/BR]";
// The line under a line: AutoCAD's single-line spacing, 5 / 3 of the height.
constexpr double kTextLineSpacing = 5.0 / 3.0;
} // namespace

void TextCommand::read_style(CommandContext& ctx) {
    const std::vector<core::TextStyle> styles = ctx.text_styles();
    const std::uint16_t cur = ctx.current_text_style();
    style_.clear();
    style_factor_ = 1.0;
    fixed_height_ = false;
    vertical_ = false;
    annotative_ = cur < styles.size() && styles[cur].annotative;
    height_ = s_height_ * (annotative_ ? ctx.paper_factor() : 1.0); // the last one, on paper
    if (cur > 0 && cur < styles.size()) {
        style_ = styles[cur].name;
        style_factor_ = styles[cur].width_factor;
        vertical_ = styles[cur].vertical;
        if (styles[cur].height > 0.0) {
            height_ = styles[cur].height * (annotative_ ? ctx.paper_factor() : 1.0); // a style with a height fixes it: no prompt
            fixed_height_ = true;
        }
    }
}

void TextCommand::prompt_point(CommandContext& ctx) {
    state_ = State::Point;
    ctx.clear_preview();
    ctx.set_prompt(justify_ == 0 ? std::string("Specify start point of text or [Justify/Style]: ")
                                 : std::string(core::text::kJustifyInfo[justify_].prompt));
}

void TextCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    read_style(ctx);
    ctx.echo("Current text style: \"" + (style_.empty() ? std::string("Standard") : style_) +
             "\"  Text height: " + core::units::format_length(height_, ctx.units()) +
             (annotative_ ? "  Annotative: Yes  Justify: " : "  Annotative: No  Justify: ") + core::text::kJustifyInfo[justify_].name);
    // The remembered justification is said, but each run starts at the start point
    // prompt, as AutoCAD's does.
    ctx.set_prompt("Specify start point of text or [Justify/Style]: ");
}

void TextCommand::prompt_height(CommandContext& ctx) {
    state_ = State::Height;
    ctx.set_preview({PreviewKind::Segment, {pos_}});
    ctx.set_prompt((annotative_ ? "Specify paper height <" : "Specify height <") +
                   core::units::format_length(height_ / (annotative_ ? ctx.paper_factor() : 1.0), ctx.units()) + ">: ");
}

void TextCommand::prompt_rotation(CommandContext& ctx) {
    state_ = State::Rotation;
    if (vertical_) {
        rotation_ = typed_direction(ctx, 270.0); // straight down
    } else if (!turned_) {
        rotation_ += ctx.ucs().angle; // the angle kept is from the UCS's X axis
        turned_ = true;
    }
    ctx.set_preview({PreviewKind::Segment, {pos_}});
    ctx.set_prompt("Specify rotation angle of text <" + core::units::format_angle(rotation_ - ctx.ucs().angle, ctx.units()) +
                   ">: ");
}

void TextCommand::show_line(CommandContext& ctx) {
    PreviewSpec pv;
    pv.kind = PreviewKind::Text;
    pv.points = {pos_, align_};
    pv.text_justify = justify_;
    pv.text_height = height_;
    pv.text_rotation = rotation_;
    pv.text_width_factor = style_factor_;
    ctx.set_preview(pv);
}

void TextCommand::begin_content(CommandContext& ctx) {
    state_ = State::Content;
    s_height_ = height_ / (annotative_ ? ctx.paper_factor() : 1.0);
    s_rotation_ = vertical_ ? s_rotation_ : rotation_ - ctx.ucs().angle;
    s_justify_ = justify_;
    show_line(ctx);
    ctx.set_prompt("Enter text: ");
}

void TextCommand::after_point(CommandContext& ctx) {
    // Aligned takes its height and its direction from its two points, Fit its direction.
    if (justify_ == 3) {
        begin_content(ctx);
    } else if (justify_ == 5) {
        if (fixed_height_) {
            begin_content(ctx);
        } else {
            prompt_height(ctx);
        }
    } else if (fixed_height_) {
        prompt_rotation(ctx);
    } else {
        prompt_height(ctx);
    }
}

void TextCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Point: {
        if (u == "J" || u == "JUSTIFY") {
            state_ = State::Justify;
            ctx.set_prompt(std::string("Enter an option ") + kJustifyList + ": ");
            return;
        }
        if (u == "S" || u == "STYLE") {
            state_ = State::Style;
            ctx.set_prompt("Enter style name or [?] <" + (style_.empty() ? std::string("Standard") : style_) +
                           ">: ");
            return;
        }
        // A justification may be given here without going through Justify.
        if (const int j = core::text::justify_of_keyword(u); j >= 0 && !t.empty()) {
            justify_ = static_cast<std::uint8_t>(j);
            prompt_point(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            pos_ = *p;
            align_ = *p;
            ctx.set_last_point(*p);
            if (core::text::two_point(justify_)) {
                state_ = State::Second;
                ctx.set_preview({PreviewKind::Segment, {pos_}});
                ctx.set_prompt("Specify second endpoint of text baseline: ");
                return;
            }
            after_point(ctx);
        }
        return;
    }
    case State::Justify: {
        if (t.empty()) {
            prompt_point(ctx);
            return;
        }
        const int j = core::text::justify_of_keyword(u);
        if (j < 0) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        justify_ = static_cast<std::uint8_t>(j);
        prompt_point(ctx);
        return;
    }
    case State::Style: {
        const std::vector<core::TextStyle> styles = ctx.text_styles();
        if (u == "?") {
            ctx.echo("Text styles:");
            ctx.echo("  Standard");
            for (std::size_t i = 1; i < styles.size(); ++i) {
                ctx.echo("  " + styles[i].name);
            }
            return;
        }
        if (!t.empty()) {
            bool found = u == "STANDARD";
            std::string name;
            double factor = 1.0;
            double fixed = 0.0;
            bool upright = false;
            bool annotative = !styles.empty() && styles[0].annotative;
            for (std::size_t i = 1; i < styles.size() && !found; ++i) {
                if (upper(styles[i].name) == u) {
                    found = true;
                    name = styles[i].name;
                    factor = styles[i].width_factor;
                    fixed = styles[i].height;
                    upright = styles[i].vertical;
                    annotative = styles[i].annotative;
                }
            }
            if (!found) {
                ctx.echo("Cannot find text style \"" + t + "\".");
                return;
            }
            style_ = name;
            style_factor_ = factor;
            vertical_ = upright;
            fixed_height_ = fixed > 0.0;
            annotative_ = annotative;
            height_ = (fixed_height_ ? fixed : s_height_) * (annotative_ ? ctx.paper_factor() : 1.0);
            ctx.submit(core::SetCurrentTextStyleCommand{name.empty() ? std::string("Standard") : name});
        }
        prompt_point(ctx);
        return;
    }
    case State::Second:
        if (const auto p = read_point(ctx, text)) {
            if (core::distance(pos_, *p) < 1e-12) {
                ctx.echo("The two endpoints must differ.");
                return;
            }
            align_ = *p;
            rotation_ = std::atan2(p->y - pos_.y, p->x - pos_.x);
            after_point(ctx);
        }
        return;
    case State::Height: {
        if (!t.empty()) {
            double h = 0.0;
            if (parse_number(t, h)) {
                h *= annotative_ ? ctx.paper_factor() : 1.0; // typed
            } else if (const auto p = read_point(ctx, text)) {
                h = core::distance(pos_, *p);
            } else {
                return;
            }
            if (!(h > 0.0)) {
                ctx.echo("Value must be positive and nonzero.");
                return;
            }
            height_ = h;
        }
        if (justify_ == 5) {
            begin_content(ctx); // Fit's direction is its two points'
        } else {
            prompt_rotation(ctx);
        }
        return;
    }
    case State::Rotation: {
        if (!t.empty()) {
            double deg = 0.0;
            if (parse_number(t, deg)) {
                rotation_ = typed_direction(ctx, deg);
            } else if (const auto p = read_point(ctx, text)) {
                if (core::distance(pos_, *p) > 1e-12) {
                    rotation_ = std::atan2(p->y - pos_.y, p->x - pos_.x);
                }
            } else {
                return;
            }
        }
        begin_content(ctx);
        return;
    }
    case State::Content: {
        if (t.empty()) {
            // An empty line ends the command.
            ctx.clear_preview();
            if (lines_ > 0) {
                ctx.echo(std::to_string(lines_) + (lines_ == 1 ? " line of text placed." : " lines of text placed."));
            }
            done_ = true;
            return;
        }
        core::AddTextCommand cmd{pos_, height_, rotation_, justify_, text, ctx.group_id()};
        cmd.style = style_; // the text style (its font applies)
        cmd.align = align_;
        ctx.submit(std::move(cmd));
        ++lines_;
        // The next line stands under this one: down the page in the text's own frame.
        const double drop = height_ * kTextLineSpacing;
        const core::Vec2 down{std::sin(rotation_) * drop, -std::cos(rotation_) * drop};
        pos_ = pos_ + down;
        align_ = align_ + down;
        (void)ctx.new_group(); // every line its own undo step
        show_line(ctx);
        ctx.set_prompt("Enter text: ");
        return;
    }
    }
}

// ---------------------------------------------------------------------------
// JUSTIFYTEXT / SCALETEXT / TXT2MTXT
// ---------------------------------------------------------------------------
void TextToolCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.has_selection()) {
        selected(ctx);
        return;
    }
    select_.begin(ctx);
}

void TextToolCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void TextToolCommand::selection_gesture(CommandContext& ctx) {
    if (state_ == State::Select && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        selected(ctx);
    }
}

void TextToolCommand::selected(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    switch (tool_) {
    case Tool::Justify:
        state_ = State::Justify;
        ctx.set_prompt(std::string("Enter a justification option "
                                   "[Left/Align/Fit/Center/Middle/Right/TL/TC/TR/ML/MC/MR/BL/BC/BR] <") +
                       core::text::kJustifyInfo[s_justify_].name + ">: ");
        return;
    case Tool::Scale:
        state_ = State::Base;
        ctx.set_prompt("Enter a base point option for scaling "
                       "[Existing/Left/Center/Middle/Right/TL/TC/TR/ML/MC/MR/BL/BC/BR] <Existing>: ");
        return;
    case Tool::ToMText:
        ctx.submit(core::TextToMTextCommand{ctx.group_id()});
        done_ = true;
        return;
    }
}

void TextToolCommand::prompt_height(CommandContext& ctx) {
    state_ = State::Height;
    ctx.set_prompt("Specify new model height or [Paper height/Match object/Scale factor] <" +
                   core::units::format_length(s_height_, ctx.units()) + ">: ");
}

void TextToolCommand::scale(CommandContext& ctx, std::uint8_t mode, double value, core::Vec2 pick) {
    core::ScaleTextCommand c;
    c.base = base_;
    c.mode = mode;
    c.value = value;
    c.match_pick = pick;
    c.pick_radius = ctx.pick_radius();
    c.group = ctx.group_id();
    ctx.submit(c);
    done_ = true;
}

void TextToolCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    double v = 0.0;
    switch (state_) {
    case State::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            selected(ctx);
        }
        return;
    case State::Justify: {
        int j = s_justify_;
        if (!t.empty()) {
            j = core::text::justify_of_keyword(u);
            if (j < 0) {
                ctx.echo("Invalid option keyword.");
                return;
            }
        }
        s_justify_ = static_cast<std::uint8_t>(j);
        ctx.submit(core::JustifyTextCommand{s_justify_, ctx.group_id()});
        done_ = true;
        return;
    }
    case State::Base: {
        base_ = 0;
        if (!t.empty() && u != "E" && u != "EXISTING") {
            const int j = core::text::justify_of_keyword(u);
            if (j < 0 || core::text::two_point(static_cast<std::uint8_t>(j))) {
                ctx.echo("Invalid option keyword.");
                return;
            }
            base_ = static_cast<std::uint8_t>(j + 1);
        }
        prompt_height(ctx);
        return;
    }
    case State::Height:
        if (t.empty()) {
            scale(ctx, 0, s_height_);
            return;
        }
        if (u == "P" || u == "PAPER" || u == "PAPER HEIGHT") {
            ctx.echo("Paper height applies to annotative objects; none are selected.");
            return;
        }
        if (u == "M" || u == "MATCH" || u == "MATCH OBJECT") {
            state_ = State::Match;
            ctx.set_prompt("Select a text object with the desired height: ");
            return;
        }
        if (u == "S" || u == "SCALE" || u == "SCALE FACTOR") {
            state_ = State::Factor;
            ctx.set_prompt("Specify scale factor or [Reference] <" + fmt4(s_factor_) + ">: ");
            return;
        }
        if (!parse_number(t, v) || !(v > 0.0)) {
            ctx.echo("Value must be positive and nonzero.");
            return;
        }
        s_height_ = v;
        scale(ctx, 0, v);
        return;
    case State::Match:
        if (const auto p = read_point(ctx, text)) {
            scale(ctx, 2, 0.0, *p);
        }
        return;
    case State::Factor:
        if (t.empty()) {
            scale(ctx, 1, s_factor_);
            return;
        }
        if (u == "R" || u == "REFERENCE") {
            state_ = State::RefLength;
            ctx.set_prompt("Specify reference length <1>: ");
            return;
        }
        if (!parse_number(t, v) || !(v > 0.0)) {
            ctx.echo("Value must be positive and nonzero.");
            return;
        }
        s_factor_ = v;
        scale(ctx, 1, v);
        return;
    case State::RefLength:
        ref_ = 1.0;
        if (!t.empty() && (!parse_number(t, ref_) || !(ref_ > 0.0))) {
            ctx.echo("Value must be positive and nonzero.");
            ref_ = 1.0;
            return;
        }
        state_ = State::RefNew;
        ctx.set_prompt("Specify new length: ");
        return;
    case State::RefNew:
        if (!parse_number(t, v) || !(v > 0.0)) {
            ctx.echo("Value must be positive and nonzero.");
            return;
        }
        s_factor_ = v / ref_;
        scale(ctx, 1, s_factor_);
        return;
    }
}

void TextCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

namespace {
/// A plain number ("30", "-12.5"), or nothing: what an angle prompt takes as a value
/// before it tries the text as a point.
std::optional<double> parse_number(const std::string& t) {
    // A decimal, a fraction, or feet and inches (units::parse_length_text).
    return core::units::parse_length_text(t);
}

/// Mtext / Text / Angle at a dimension's placement prompt: true when `u` asked for one
/// (the next input is then the text, or the text's angle -- see read_dim_text_angle).
bool dim_text_option(CommandContext& ctx, const std::string& u, bool& typing, bool& angling) {
    if (u == "M" || u == "MTEXT" || u == "T" || u == "TEXT") {
        typing = true;
        ctx.set_prompt("Enter dimension text (<> for the measurement): ");
        return true;
    }
    if (u == "A" || u == "ANGLE") {
        angling = true;
        ctx.set_prompt("Specify angle of dimension text: ");
        return true;
    }
    return false;
}

/// The answer to `Specify angle of dimension text:` -- degrees, 0 (or Enter) for the
/// dimension's own lay-out. Nothing when it is not a number (the prompt stays).
std::optional<double> read_dim_text_angle(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (t.empty()) {
        return 0.0;
    }
    if (const std::optional<double> deg = parse_number(t)) {
        return core::to_radians(*deg);
    }
    ctx.echo("Requires an angle in degrees.");
    return std::nullopt;
}

/// The current dimension style, as the command layer last heard of it (Standard's
/// defaults when it has not yet).
core::DimStyle current_dim_style_of(const CommandContext& ctx) {
    const std::vector<core::DimStyle> styles = ctx.dim_styles();
    const std::uint16_t i = ctx.current_dim_style();
    return i < styles.size() ? styles[i] : core::DimStyle{"Standard"};
}
/// A leader's text stands at its dimension style's text height.
double current_dim_text_height(const CommandContext& ctx) { return current_dim_style_of(ctx).text_height; }

bool is_object_keyword(const std::string& text) {
    std::string u;
    for (const char c : text) {
        u += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return u == "O" || u == "OBJECT";
}
} // namespace

namespace {
// Rubber-band the full dimension at the cursor (Phase 16 Part C). Object dims pass no
// points: the UI uses the snapshot's resolved pending_dim_* (set by
// ResolveDimObjectCommand at the object pick). DIMLINEAR / DIMALIGNED / DIMANGULAR
// build their own (with the angle or the three points).
void preview_object_dim(CommandContext& ctx, core::DimType t) {
    PreviewSpec s;
    s.kind = PreviewKind::Dimension;
    s.dim_type = static_cast<int>(t);
    ctx.set_preview(std::move(s)); // def points come from the snapshot pending_dim
}
} // namespace

// ---------------------------------------------------------------------------
// DIMLINEAR / DIMALIGNED: two-point flow, or [Object] -> select a line/segment.
// ---------------------------------------------------------------------------
void LinearDimensionCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Specify first extension line origin or <select object>: ");
}

void LinearDimensionCommand::show_preview(CommandContext& ctx) const {
    PreviewSpec s;
    s.kind = PreviewKind::Dimension;
    s.dim_type = static_cast<int>(type_);
    if (!object_) {
        s.points = {a_, b_}; // an object's def points come from the snapshot's pending_dim
    }
    s.dim_angle_fixed = angle_fixed_;
    s.dim_angle = angle_;
    s.dim_axis = ctx.ucs().angle;
    ctx.set_preview(std::move(s));
}

void LinearDimensionCommand::place_prompt(CommandContext& ctx) {
    state_ = State::Place;
    ctx.set_prompt(type_ == core::DimType::Linear && !angle_fixed_
                       ? "Specify dimension line location or [Mtext/Text/Angle/Horizontal/Vertical/Rotated]: "
                       : "Specify dimension line location or [Mtext/Text/Angle]: ");
}

void LinearDimensionCommand::enter_place(CommandContext& ctx) {
    show_preview(ctx); // rubber-band to the cursor
    place_prompt(ctx);
}

void LinearDimensionCommand::place(CommandContext& ctx, core::Vec2 at) {
    const std::optional<double> fixed = angle_fixed_ ? std::optional<double>(angle_) : std::nullopt;
    if (object_) {
        core::AddObjectDimensionCommand c;
        c.type = static_cast<std::uint8_t>(type_);
        c.pick1 = obj_pick_;
        c.pick2 = at;
        c.pick_radius = ctx.pick_radius();
        c.style = ctx.current_dim_style();
        c.group = ctx.group_id();
        if (type_ == core::DimType::Linear) {
            c.line_angle = fixed;
            c.axis = ctx.ucs().angle;
        }
        c.text_override = text_;
        c.text_angle = text_angle_;
        ctx.submit(std::move(c)); // the engine says whether the object could be dimensioned
    } else {
        core::DimData d;
        d.type = type_;
        d.a = a_;
        d.b = b_;
        d.line_pt = at;
        if (type_ == core::DimType::Linear) {
            core::orient_linear_dim(d, fixed, false, ctx.ucs().angle);
        }
        ctx.submit(core::AddDimensionCommand{.type = static_cast<std::uint8_t>(type_),
                                             .a = a_,
                                             .b = b_,
                                             .line_pt = at,
                                             .style = ctx.current_dim_style(),
                                             .group = ctx.group_id(),
                                             .text_override = text_,
                                             .aux = d.aux,
                                             .text_angle = text_angle_});
        ctx.echo("Dimension placed.");
    }
    ctx.set_preview({});
    done_ = true;
}

void LinearDimensionCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::First:
        // Enter selects the object to dimension (AutoCAD's <select object>); [Object] is
        // kept for the scripts that type it.
        if (t.empty() || is_object_keyword(t)) {
            state_ = State::SelectObj;
            ctx.set_prompt("Select object to dimension: ");
            return;
        }
        break;
    case State::Text:
        // The text as typed; `<>` stands for the measurement. Enter keeps what the prompt
        // shows: the text typed before, or the measurement alone when there is none.
        if (!t.empty()) {
            text_ = t;
        }
        show_preview(ctx);
        place_prompt(ctx);
        return;
    case State::TextAngle:
        if (const std::optional<double> a = read_dim_text_angle(ctx, text)) {
            text_angle_ = *a;
            show_preview(ctx);
            place_prompt(ctx);
        }
        return;
    case State::Rotation:
        if (t.empty()) {
            angle_ = ctx.ucs().angle;
        } else if (const std::optional<double> deg = parse_number(t)) {
            angle_ = typed_direction(ctx, *deg);
        } else if (const auto p = read_point(ctx, text)) {
            angle_from_ = *p;
            state_ = State::Rotation2;
            ctx.set_prompt("Specify second point: ");
            return;
        } else {
            return;
        }
        angle_fixed_ = true;
        show_preview(ctx);
        place_prompt(ctx);
        return;
    case State::Rotation2:
        if (const auto p = read_point(ctx, text)) {
            const core::Vec2 d = *p - angle_from_;
            if (core::length_squared(d) < 1e-18) {
                ctx.echo("The two points are the same; specify a second point.");
                return;
            }
            angle_ = std::atan2(d.y, d.x);
            angle_fixed_ = true;
            show_preview(ctx);
            place_prompt(ctx);
        }
        return;
    case State::Place:
        if (u == "M" || u == "MTEXT" || u == "T" || u == "TEXT") {
            state_ = State::Text;
            // What Enter keeps: the text typed before, else the measurement -- shown when
            // the points are known (an object's are on the geometry side).
            std::string keep = text_;
            if (keep.empty() && !object_) {
                core::DimData d;
                d.type = type_;
                d.a = a_;
                d.b = b_;
                d.line_pt = ctx.cursor_world().value_or((a_ + b_) * 0.5);
                if (type_ == core::DimType::Linear) {
                    core::orient_linear_dim(d, angle_fixed_ ? std::optional<double>(angle_) : std::nullopt, false,
                                            ctx.ucs().angle);
                }
                keep = core::units::format_length(core::dim_measure(d), ctx.units());
            }
            ctx.set_prompt(keep.empty() ? "Enter dimension text (<> for the measurement): "
                                        : "Enter dimension text <" + keep + ">: ");
            return;
        }
        if (u == "A" || u == "ANGLE") {
            state_ = State::TextAngle;
            ctx.set_prompt("Specify angle of dimension text: ");
            return;
        }
        if (type_ == core::DimType::Linear && !angle_fixed_) {
            if (u == "H" || u == "HORIZONTAL" || u == "V" || u == "VERTICAL") {
                angle_fixed_ = true;
                angle_ = ctx.ucs().angle + (u[0] == 'H' ? 0.0 : core::kHalfPi);
                show_preview(ctx);
                place_prompt(ctx);
                return;
            }
            if (u == "R" || u == "ROTATED") {
                state_ = State::Rotation;
                ctx.set_prompt("Specify angle of dimension line <0>: ");
                return;
            }
        }
        break;
    case State::Second:
    case State::SelectObj:
        break;
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    switch (state_) {
    case State::First:
        a_ = *p;
        ctx.set_last_point(*p);
        state_ = State::Second;
        ctx.set_prompt("Specify second extension line origin: ");
        return;
    case State::Second:
        b_ = *p;
        ctx.set_last_point(*p);
        enter_place(ctx);
        return;
    case State::SelectObj:
        obj_pick_ = *p;
        ctx.set_last_point(*p);
        object_ = true;
        // Resolve the object's def points once for the placement preview.
        ctx.submit(core::ResolveDimObjectCommand{static_cast<std::uint8_t>(type_), obj_pick_,
                                                 obj_pick_, ctx.pick_radius()});
        enter_place(ctx);
        return;
    case State::Place:
        place(ctx, *p);
        return;
    case State::Text:
    case State::TextAngle:
    case State::Rotation:
    case State::Rotation2:
        return;
    }
}

void LinearDimensionCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.set_preview({});
    done_ = true;
}

// ---------------------------------------------------------------------------
// DIMRADIUS / DIMDIAMETER: select the circle/arc -> place. The value comes from
// the entity's own geometry (resolved on the geometry thread).
// ---------------------------------------------------------------------------
void RadialDimensionCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Select arc or circle: ");
}

void RadialDimensionCommand::input(CommandContext& ctx, const std::string& text) {
    if (state_ == State::Place) {
        if (typing_) {
            typing_ = false;
            text_ = trimmed(text);
            ctx.set_prompt("Specify dimension line location or [Mtext/Text/Angle]: ");
            return;
        }
        if (angling_) {
            if (const std::optional<double> a = read_dim_text_angle(ctx, text)) {
                angling_ = false;
                text_angle_ = *a;
                ctx.set_prompt("Specify dimension line location or [Mtext/Text/Angle]: ");
            }
            return;
        }
        if (dim_text_option(ctx, upper(trimmed(text)), typing_, angling_)) {
            return;
        }
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    if (state_ == State::Select) {
        obj_pick_ = *p;
        ctx.set_last_point(*p);
        state_ = State::Place;
        // Resolve centre+radius once so the preview can rubber-band to the cursor.
        ctx.submit(core::ResolveDimObjectCommand{static_cast<std::uint8_t>(type_), obj_pick_,
                                                 obj_pick_, ctx.pick_radius()});
        preview_object_dim(ctx, type_);
        ctx.set_prompt("Specify dimension line location or [Mtext/Text/Angle]: ");
        return;
    }
    core::AddObjectDimensionCommand c{static_cast<std::uint8_t>(type_), obj_pick_, *p,
                                      ctx.pick_radius(), ctx.current_dim_style(), ctx.group_id()};
    c.text_override = text_;
    c.text_angle = text_angle_;
    ctx.submit(std::move(c)); // the engine says whether the object could be dimensioned
    done_ = true;
}

void RadialDimensionCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// DIMORDINATE
// ---------------------------------------------------------------------------
void OrdinateDimensionCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Feature;
    forced_ = -1;
    ctx.set_prompt("Specify feature location: ");
}

void OrdinateDimensionCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    if (state_ == State::Feature) {
        if (const auto p = read_point(ctx, text)) {
            feature_ = *p;
            ctx.set_last_point(*p);
            state_ = State::End;
            ctx.set_preview({PreviewKind::Segment, {*p}});
            ctx.set_prompt("Specify leader endpoint or [Xdatum/Ydatum/Mtext/Text/Angle]: ");
        }
        return;
    }
    if (u == "X" || u == "XDATUM") {
        forced_ = 0;
        ctx.set_prompt("Specify leader endpoint or [Xdatum/Ydatum/Mtext/Text/Angle]: ");
        return;
    }
    if (u == "Y" || u == "YDATUM") {
        forced_ = 1;
        ctx.set_prompt("Specify leader endpoint or [Xdatum/Ydatum/Mtext/Text/Angle]: ");
        return;
    }
    if (typing_) {
        typing_ = false;
        text_ = trimmed(text);
        ctx.set_prompt("Specify leader endpoint or [Xdatum/Ydatum/Mtext/Text/Angle]: ");
        return;
    }
    if (angling_) {
        if (const std::optional<double> a = read_dim_text_angle(ctx, text)) {
            angling_ = false;
            text_angle_ = *a;
            ctx.set_prompt("Specify leader endpoint or [Xdatum/Ydatum/Mtext/Text/Angle]: ");
        }
        return;
    }
    if (dim_text_option(ctx, u, typing_, angling_)) {
        return;
    }
    if (const auto p = read_point(ctx, text)) {
        // AutoCAD's automatic choice: a mostly vertical leader measures X.
        const core::Vec2 d = ctx.ucs().turn_to_ucs(*p - feature_);
        const double aux = forced_ >= 0 ? static_cast<double>(forced_)
                                        : (std::abs(d.y) >= std::abs(d.x) ? 0.0 : 1.0);
        core::AddDimensionCommand dim;
        dim.type = static_cast<std::uint8_t>(core::DimType::Ordinate);
        dim.a = feature_;
        dim.b = *p;
        dim.line_pt = *p;
        dim.group = ctx.group_id();
        dim.style = ctx.current_dim_style();
        dim.text_override = text_;
        dim.aux = aux;
        dim.origin = ctx.ucs().origin;
        dim.oblique = ctx.ucs().angle;
        dim.text_angle = text_angle_;
        ctx.submit(std::move(dim));
        ctx.set_preview({});
        ctx.echo("Dimension placed.");
        done_ = true;
    }
}

void OrdinateDimensionCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.set_preview({});
    done_ = true;
}

// ---------------------------------------------------------------------------
// DIMJOGGED
// ---------------------------------------------------------------------------
void JoggedDimensionCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Select;
    ctx.set_prompt("Select arc or circle: ");
}

void JoggedDimensionCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    if (state_ == State::Place) {
        if (typing_) {
            typing_ = false;
            text_ = trimmed(text);
            ctx.set_prompt("Specify dimension line location or [Mtext/Text/Angle]: ");
            return;
        }
        if (angling_) {
            if (const std::optional<double> a = read_dim_text_angle(ctx, text)) {
                angling_ = false;
                text_angle_ = *a;
                ctx.set_prompt("Specify dimension line location or [Mtext/Text/Angle]: ");
            }
            return;
        }
        if (dim_text_option(ctx, u, typing_, angling_)) {
            return;
        }
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    switch (state_) {
    case State::Select:
        obj_pick_ = *p;
        ctx.set_last_point(*p);
        state_ = State::Override;
        ctx.submit(core::ResolveDimObjectCommand{static_cast<std::uint8_t>(core::DimType::Jogged),
                                                 obj_pick_, obj_pick_, ctx.pick_radius()});
        ctx.set_prompt("Specify center location override: ");
        return;
    case State::Override:
        override_ = *p;
        ctx.set_last_point(*p);
        state_ = State::Place;
        ctx.set_preview({PreviewKind::Segment, {*p}});
        ctx.set_prompt("Specify dimension line location or [Mtext/Text/Angle]: ");
        return;
    case State::Place:
        place_ = *p;
        state_ = State::Jog;
        ctx.set_prompt("Specify jog location: ");
        return;
    case State::Jog:
        core::AddObjectDimensionCommand c{static_cast<std::uint8_t>(core::DimType::Jogged),
                                          obj_pick_, place_, ctx.pick_radius(), ctx.current_dim_style(),
                                          ctx.group_id(), override_, *p};
        c.text_override = text_;
        c.text_angle = text_angle_;
        ctx.submit(std::move(c)); // the engine says whether the object could be dimensioned
        ctx.set_preview({});
        done_ = true;
        return;
    }
}

void JoggedDimensionCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.set_preview({});
    done_ = true;
}

// ---------------------------------------------------------------------------
// DIMARC
// ---------------------------------------------------------------------------
void ArcLengthDimensionCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Select;
    ctx.set_prompt("Select arc or polyline arc segment: ");
}

void ArcLengthDimensionCommand::place_prompt(CommandContext& ctx) {
    state_ = State::Place;
    ctx.set_prompt(std::string("Specify arc length dimension location, or [Mtext/Text/Angle/Partial/") +
                   (leader_ ? "No leader" : "Leader") + "]: ");
}

void ArcLengthDimensionCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    if (state_ == State::Place) {
        if (typing_) {
            typing_ = false;
            text_ = trimmed(text);
            place_prompt(ctx);
            return;
        }
        if (angling_) {
            if (const std::optional<double> a = read_dim_text_angle(ctx, text)) {
                angling_ = false;
                text_angle_ = *a;
                place_prompt(ctx);
            }
            return;
        }
        if (dim_text_option(ctx, u, typing_, angling_)) {
            return;
        }
        if (u == "P" || u == "PARTIAL") {
            state_ = State::Partial1;
            ctx.set_prompt("Specify first point for arc length dimension: ");
            return;
        }
        if (u == "L" || u == "LEADER" || u == "N" || u == "NO LEADER" || u == "NOLEADER") {
            leader_ = u[0] == 'L';
            place_prompt(ctx);
            return;
        }
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    if (state_ == State::Select) {
        obj_pick_ = *p;
        ctx.set_last_point(*p);
        ctx.submit(core::ResolveDimObjectCommand{static_cast<std::uint8_t>(core::DimType::ArcLength),
                                                 obj_pick_, obj_pick_, ctx.pick_radius()});
        preview_object_dim(ctx, core::DimType::ArcLength);
        place_prompt(ctx);
        return;
    }
    if (state_ == State::Partial1) {
        partial_from_ = *p;
        state_ = State::Partial2;
        ctx.set_prompt("Specify second point for arc length dimension: ");
        return;
    }
    if (state_ == State::Partial2) {
        partial_to_ = *p;
        place_prompt(ctx);
        return;
    }
    core::AddObjectDimensionCommand c{static_cast<std::uint8_t>(core::DimType::ArcLength),
                                      obj_pick_, *p, ctx.pick_radius(), ctx.current_dim_style(), ctx.group_id()};
    c.text_override = text_;
    c.text_angle = text_angle_;
    c.arc_leader = leader_;
    c.partial_from = partial_from_;
    c.partial_to = partial_to_;
    ctx.submit(std::move(c)); // the engine says whether the object could be dimensioned
    ctx.set_preview({});
    done_ = true;
}

void ArcLengthDimensionCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.set_preview({});
    done_ = true;
}

// ---------------------------------------------------------------------------
// DIMANGULAR: select two lines/edges; the angle is read from their directions.
// ---------------------------------------------------------------------------
void AngularDimensionCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::Select;
    ctx.set_prompt("Select arc, circle, line, or <specify vertex>: ");
}

void AngularDimensionCommand::show_preview(CommandContext& ctx) const {
    PreviewSpec s;
    s.kind = PreviewKind::Dimension;
    s.dim_type = static_cast<int>(core::DimType::Angular);
    if (points_) {
        s.points = {vertex_, end1_, end2_};
    }
    s.dim_has_quadrant = quadrant_.has_value();
    s.dim_quadrant = quadrant_.value_or(core::Vec2{});
    ctx.set_preview(std::move(s));
}

void AngularDimensionCommand::place_prompt(CommandContext& ctx) {
    state_ = State::Place;
    show_preview(ctx);
    ctx.set_prompt("Specify dimension arc line location or [Mtext/Text/Angle/Quadrant]: ");
}

void AngularDimensionCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    if (state_ == State::Select && t.empty()) {
        state_ = State::Vertex;
        ctx.set_prompt("Specify angle vertex: ");
        return;
    }
    if (state_ == State::Text) {
        text_ = t; // `<>` stands for the measurement; empty keeps it alone
        place_prompt(ctx);
        return;
    }
    if (state_ == State::TextAngle) {
        if (const std::optional<double> a = read_dim_text_angle(ctx, text)) {
            text_angle_ = *a;
            place_prompt(ctx);
        }
        return;
    }
    if (state_ == State::Place) {
        if (u == "Q" || u == "QUADRANT") {
            state_ = State::Quadrant;
            ctx.set_prompt("Specify quadrant: ");
            return;
        }
        bool typing = false;
        bool angling = false;
        if (dim_text_option(ctx, u, typing, angling)) {
            if (typing) {
                state_ = State::Text;
            } else if (angling) {
                state_ = State::TextAngle;
            }
            return;
        }
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    switch (state_) {
    case State::Select: {
        pick1_ = *p;
        ctx.set_last_point(*p);
        // What is under the pick decides the next prompt (as the smart DIM reads it);
        // typed coordinates with nothing hovered are taken as a line.
        const std::optional<core::EntityKind> k = ctx.hovered_kind();
        if (k == core::EntityKind::Arc) {
            ctx.submit(core::ResolveDimObjectCommand{static_cast<std::uint8_t>(core::DimType::Angular), pick1_,
                                                     pick1_, ctx.pick_radius()});
            place_prompt(ctx);
        } else if (k == core::EntityKind::Circle) {
            state_ = State::CircleEnd;
            ctx.set_prompt("Specify second angle endpoint: ");
        } else {
            state_ = State::Line2;
            ctx.set_prompt("Select second line: ");
        }
        return;
    }
    case State::Line2:
    case State::CircleEnd:
        pick2_ = *p;
        ctx.submit(core::ResolveDimObjectCommand{static_cast<std::uint8_t>(core::DimType::Angular), pick1_, pick2_,
                                                 ctx.pick_radius()});
        place_prompt(ctx);
        return;
    case State::Vertex:
        vertex_ = *p;
        ctx.set_last_point(*p);
        state_ = State::First;
        ctx.set_prompt("Specify first angle endpoint: ");
        return;
    case State::First:
        end1_ = *p;
        ctx.set_last_point(*p);
        state_ = State::Second;
        ctx.set_prompt("Specify second angle endpoint: ");
        return;
    case State::Second:
        end2_ = *p;
        points_ = true;
        place_prompt(ctx);
        return;
    case State::Quadrant:
        quadrant_ = *p;
        place_prompt(ctx);
        return;
    case State::Place:
        if (points_) {
            core::DimData d;
            d.type = core::DimType::Angular;
            d.a = vertex_;
            d.b = end1_;
            d.line_pt = end2_;
            core::place_angular_dim(d, *p, core::AngularFrom::Points, quadrant_);
            core::AddDimensionCommand c;
            c.type = static_cast<std::uint8_t>(core::DimType::Angular);
            c.a = d.a;
            c.b = d.b;
            c.line_pt = d.line_pt;
            c.aux = d.aux;
            c.style = ctx.current_dim_style();
            c.group = ctx.group_id();
            c.text_override = text_;
            c.text_angle = text_angle_;
            ctx.submit(std::move(c));
            ctx.echo("Angular dimension placed.");
        } else {
            core::AddObjectDimensionCommand c{static_cast<std::uint8_t>(core::DimType::Angular), pick1_, pick2_,
                                              ctx.pick_radius(), ctx.current_dim_style(), ctx.group_id()};
            c.arc_at = *p;
            c.quadrant = quadrant_;
            c.text_override = text_;
            c.text_angle = text_angle_;
            ctx.submit(std::move(c)); // the engine says whether the objects could be dimensioned
        }
        ctx.set_preview({});
        done_ = true;
        return;
    case State::Text:
    case State::TextAngle:
        return;
    }
}

void AngularDimensionCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.set_preview({});
    done_ = true;
}

// ---------------------------------------------------------------------------
// DIM: smart all-in-one. Hover previews the type; on pick it reads the hovered
// entity kind and dispatches to the shared object-aware machinery.
// ---------------------------------------------------------------------------
namespace {
bool dimensionable(core::EntityKind k) {
    return k == core::EntityKind::Line || k == core::EntityKind::Polyline ||
           k == core::EntityKind::Circle || k == core::EntityKind::Arc;
}
} // namespace

void DimCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    made_ = 0;
    state_ = State::Main;
    prompt(ctx);
}

void DimCommand::prompt(CommandContext& ctx) {
    switch (state_) {
    case State::Main:
        ctx.set_prompt("Select objects or specify first extension line origin or "
                       "[Angular/Baseline/Continue/Ordinate/aliGn/Distribute/Layer/Undo]: ");
        return;
    case State::AlignBase:
    case State::DistBase:
        ctx.set_prompt("Select base dimension: ");
        return;
    case State::DistMethod:
        ctx.set_prompt(std::string("Specify method of distribution [Equal/Offset] <") + (equal_ ? "Equal" : "Offset") +
                       ">: ");
        return;
    case State::DistOffset:
        ctx.set_prompt("Specify offset distance <" + core::units::format_length(offset_, ctx.units()) + ">: ");
        return;
    case State::Layer:
        ctx.set_prompt("Enter layer name or select object <use current>: ");
        return;
    case State::Select:
        return; // the selection step prompts
    }
}

void DimCommand::begin(CommandContext& ctx, std::unique_ptr<ICommand> sub) {
    if (made_ > 0) {
        (void)ctx.new_group(); // every dimension its own undo step
    }
    ctx.set_preview({});
    sub_ = std::move(sub);
    sub_from_line_ = false;
    sub_->start(ctx);
}

void DimCommand::after_sub(CommandContext& ctx) {
    if (sub_ && sub_->done()) {
        sub_.reset();
        sub_from_line_ = false;
        ++made_;
        ctx.set_preview({});
        state_ = State::Main;
        prompt(ctx);
    }
}

void DimCommand::hover(CommandContext& ctx, std::optional<core::EntityKind> kind) {
    if (sub_) {
        sub_->hover(ctx, kind);
        return;
    }
    if (state_ != State::Main) {
        return;
    }
    // What a pick here would make, previewed at the cursor.
    const std::optional<core::Vec2> at = ctx.cursor_world();
    if (kind && dimensionable(*kind) && at) {
        const core::DimType t = *kind == core::EntityKind::Circle ? core::DimType::Diameter
                                : *kind == core::EntityKind::Arc  ? core::DimType::Radius
                                                                  : core::DimType::Aligned;
        ctx.submit(core::ResolveDimObjectCommand{static_cast<std::uint8_t>(t), *at, *at, ctx.pick_radius()});
        preview_object_dim(ctx, t);
    } else {
        ctx.set_preview({});
    }
}

void DimCommand::arrange(CommandContext& ctx) {
    if (ctx.has_selection()) {
        if (made_ > 0) {
            (void)ctx.new_group();
        }
        core::DimArrangeCommand c;
        c.op = align_ ? core::DimArrangeCommand::Op::Align
                      : (equal_ ? core::DimArrangeCommand::Op::DistributeEqual : core::DimArrangeCommand::Op::DistributeOffset);
        c.base_pick = base_;
        c.radius = ctx.pick_radius();
        c.offset = offset_;
        c.group = ctx.group_id();
        ctx.submit(c);
        ++made_;
    }
    state_ = State::Main;
    prompt(ctx);
}

void DimCommand::selection_gesture(CommandContext& ctx) {
    if (sub_) {
        sub_->selection_gesture(ctx);
        after_sub(ctx);
        return;
    }
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        arrange(ctx);
    }
}

void DimCommand::input(CommandContext& ctx, const std::string& text) {
    if (sub_) {
        // A line's dimension being placed: a second line picked makes the angle between them.
        if (sub_from_line_ && ctx.input_is_pick() && ctx.hovered_kind() == core::EntityKind::Line) {
            if (const auto p = read_point(ctx, text)) {
                sub_->cancel(ctx);
                ctx.set_preview({});
                sub_ = std::make_unique<AngularDimensionCommand>();
                sub_from_line_ = false;
                sub_->start(ctx);
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%.10g,%.10g", line_pick_.x, line_pick_.y);
                sub_->input(ctx, buf); // the first line (its kind is a line, as hovered now)
                sub_->input(ctx, text); // the second
                after_sub(ctx);
                return;
            }
        }
        sub_->input(ctx, text);
        after_sub(ctx);
        return;
    }
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            arrange(ctx);
        }
        return;
    case State::AlignBase:
    case State::DistBase: {
        if (t.empty()) {
            state_ = State::Main;
            prompt(ctx);
            return;
        }
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        base_ = *p;
        state_ = State::Select;
        ctx.submit(core::ClearSelectionCommand{});
        select_.begin(ctx, align_ ? "Select dimensions to align: " : "Select dimensions to distribute: ");
        return;
    }
    case State::DistMethod:
        if (t.empty() || u == "E" || u == "EQUAL") {
            equal_ = true;
            state_ = State::Select;
            ctx.submit(core::ClearSelectionCommand{});
            select_.begin(ctx, "Select dimensions to distribute: ");
        } else if (u == "O" || u == "OFFSET") {
            equal_ = false;
            state_ = State::DistOffset;
            prompt(ctx);
        } else {
            ctx.echo("Invalid option keyword.");
            prompt(ctx);
        }
        return;
    case State::DistOffset:
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            if (!v || *v <= 0.0) {
                ctx.echo("Requires a positive distance.");
                return;
            }
            offset_ = *v;
        }
        state_ = State::DistBase;
        prompt(ctx);
        return;
    case State::Layer: {
        core::SetDimLayerCommand c;
        if (ctx.input_is_pick()) {
            if (const auto p = read_point(ctx, text)) {
                c.pick = *p;
                c.radius = ctx.pick_radius();
            }
        } else {
            c.name = t;
        }
        ctx.submit(std::move(c));
        state_ = State::Main;
        prompt(ctx);
        return;
    }
    case State::Main:
        break;
    }

    if (t.empty()) {
        ctx.set_preview({});
        done_ = true;
        return;
    }
    if (u == "A" || u == "ANGULAR") {
        begin(ctx, std::make_unique<AngularDimensionCommand>());
        return;
    }
    if (u == "B" || u == "BASELINE") {
        begin(ctx, std::make_unique<ChainDimCommand>(true));
        return;
    }
    if (u == "C" || u == "CONTINUE") {
        begin(ctx, std::make_unique<ChainDimCommand>(false));
        return;
    }
    if (u == "O" || u == "ORDINATE") {
        begin(ctx, std::make_unique<OrdinateDimensionCommand>());
        return;
    }
    if (u == "G" || u == "ALIGN") {
        align_ = true;
        state_ = State::AlignBase;
        prompt(ctx);
        return;
    }
    if (u == "D" || u == "DISTRIBUTE") {
        align_ = false;
        state_ = State::DistMethod;
        prompt(ctx);
        return;
    }
    if (u == "L" || u == "LAYER") {
        state_ = State::Layer;
        prompt(ctx);
        return;
    }
    if (u == "U" || u == "UNDO") {
        if (made_ == 0) {
            ctx.echo("Nothing to undo.");
        } else {
            ctx.submit(core::UndoLastGroupCommand{ctx.command_group()});
            --made_;
        }
        prompt(ctx);
        return;
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    // What is under the pick decides the kind.
    const std::optional<core::EntityKind> kind = ctx.input_is_pick() ? ctx.hovered_kind() : std::nullopt;
    if (kind == core::EntityKind::Circle || kind == core::EntityKind::Arc) {
        const bool circle = kind == core::EntityKind::Circle;
        begin(ctx, std::make_unique<RadialDimensionCommand>(circle ? core::DimType::Diameter : core::DimType::Radius,
                                                            circle ? "DIMDIAMETER" : "DIMRADIUS"));
        sub_->input(ctx, text); // the circle or arc
    } else if (kind == core::EntityKind::Line || kind == core::EntityKind::Polyline) {
        begin(ctx, std::make_unique<LinearDimensionCommand>(core::DimType::Aligned, "DIMALIGNED"));
        sub_->input(ctx, "");   // <select object>
        sub_->input(ctx, text); // the line
        sub_from_line_ = kind == core::EntityKind::Line;
        line_pick_ = *p;
        if (sub_from_line_) {
            ctx.set_prompt("Specify dimension line location or second line for angle [Mtext/Text/Angle]: ");
        }
    } else {
        begin(ctx, std::make_unique<LinearDimensionCommand>(core::DimType::Linear, "DIMLINEAR"));
        sub_->input(ctx, text); // the first extension line origin
    }
    after_sub(ctx);
}

void DimCommand::cancel(CommandContext& ctx) {
    if (sub_) {
        sub_->cancel(ctx);
        sub_.reset();
    } else {
        ctx.echo("*Cancel*");
    }
    ctx.set_preview({});
    done_ = true;
}

// ---------------------------------------------------------------------------
// DIMCONTINUE / DIMBASELINE (issues #28, #57), DIMLAYER
// ---------------------------------------------------------------------------
void ChainDimCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    core::ChainDimensionCommand c;
    c.op = core::ChainDimensionCommand::Op::Start;
    c.baseline = baseline_;
    ctx.submit(c);
    state_ = State::Origin;
    prompt(ctx);
}

void ChainDimCommand::prompt(CommandContext& ctx) {
    switch (state_) {
    case State::Origin:
        ctx.set_prompt(baseline_ ? "Specify a second extension line origin or [Select/Offset/Undo] <Select>: "
                                 : "Specify a second extension line origin or [Select/Undo] <Select>: ");
        return;
    case State::Select:
        ctx.set_prompt(baseline_ ? "Select base dimension: " : "Select continued dimension: ");
        return;
    case State::Offset: {
        const double show = spacing_ > 0.0 ? spacing_ : current_dim_text_height(ctx) * 1.5;
        ctx.set_prompt("Specify the baseline offset distance <" + core::units::format_length(show, ctx.units()) + ">: ");
        return;
    }
    }
}

void ChainDimCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Select: {
        if (t.empty()) {
            done_ = true; // Enter at the Select prompt ends, as in AutoCAD
            return;
        }
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        core::ChainDimensionCommand c;
        c.op = core::ChainDimensionCommand::Op::Select;
        c.at = *p;
        c.baseline = baseline_;
        c.pick_radius = ctx.pick_radius();
        ctx.submit(c);
        state_ = State::Origin;
        prompt(ctx);
        return;
    }
    case State::Offset:
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            if (!v || *v < 0.0) {
                ctx.echo("Requires a distance of zero or more.");
                return;
            }
            spacing_ = *v;
        }
        state_ = State::Origin;
        prompt(ctx);
        return;
    case State::Origin:
        break;
    }
    if (t.empty() || u == "S" || u == "SELECT") {
        state_ = State::Select;
        prompt(ctx);
        return;
    }
    if (u == "U" || u == "UNDO") {
        // The last dimension this run made, and the chain back to where it was before it:
        // the engine knows which picks made one (a refused pick made none) and says
        // "Nothing to undo." when there is none left.
        ctx.submit(core::UndoLastGroupCommand{ctx.command_group()});
        core::ChainDimensionCommand back;
        back.op = core::ChainDimensionCommand::Op::Back;
        back.baseline = baseline_;
        ctx.submit(back);
        prompt(ctx);
        return;
    }
    if (baseline_ && (u == "O" || u == "OFFSET")) {
        state_ = State::Offset;
        prompt(ctx);
        return;
    }
    if (const auto p = read_point(ctx, text)) {
        // A FRESH undo group per pick, so each chained dimension undoes on its own.
        core::ChainDimensionCommand c{*p, baseline_, ctx.new_group()};
        c.spacing = spacing_;
        ctx.submit(c);
        ctx.set_last_point(*p);
        // The engine reports success or the honest reason it could not.
        prompt(ctx);
    }
}

void ChainDimCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void DimLayerCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter new value for DIMLAYER, or . for use current <use current>: ");
}

void DimLayerCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!t.empty()) {
        ctx.submit(core::SetDimLayerCommand{t == "." ? std::string() : t});
    }
    done_ = true;
}

void DimLayerCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// Inquiry (issues #30, #63): DIST / ID / AREA / LIST / MEASUREGEOM / MASSPROP / TIME /
// STATUS / CAL / DWGPROPS
// ---------------------------------------------------------------------------
namespace {
double poly_area(const std::vector<core::Vec2>& p) {
    double a = 0.0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const core::Vec2 u = p[i];
        const core::Vec2 v = p[(i + 1) % p.size()];
        a += u.x * v.y - v.x * u.y;
    }
    return std::abs(a) * 0.5;
}
double poly_length(const std::vector<core::Vec2>& p, bool closed) {
    double l = 0.0;
    for (std::size_t i = 1; i < p.size(); ++i) {
        l += core::distance(p[i - 1], p[i]);
    }
    if (closed && p.size() > 2) {
        l += core::distance(p.back(), p.front());
    }
    return l;
}
std::string dist_readout(CommandContext& ctx, core::Vec2 a, core::Vec2 b) {
    // AutoCAD's DIST block, the Z figures included (always zero in 2D).
    const core::Vec2 d = b - a;
    const core::DrawingUnits u = ctx.units();
    return "Distance = " + core::units::format_length(core::length(d), u) +
           ",  Angle in XY Plane = " + core::units::format_angle(std::atan2(d.y, d.x), u) +
           ",  Angle from XY Plane = " + core::units::format_angle(u.base_angle, u) + "\nDelta X = " +
           core::units::format_length(d.x, u) + ",  Delta Y = " + core::units::format_length(d.y, u) +
           ",  Delta Z = " + core::units::format_length(0.0, u);
}
} // namespace

void DistCommand::prompt_next(CommandContext& ctx) {
    PreviewSpec pv;
    pv.kind = PreviewKind::Polyline;
    pv.points = pts_;
    ctx.set_preview(pv);
    ctx.set_prompt("Specify next point or [Length/Undo/Total] <Total>: ");
}

void DistCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    state_ = State::First;
    pts_.clear();
    total_ = 0.0;
    ctx.set_prompt("Specify first point or [Multiple points]: ");
}

void DistCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::First:
        if (u == "M" || u == "MULTIPLE" || u == "MULTIPLE POINTS") {
            state_ = State::MultiFirst;
            ctx.set_prompt("Specify first point: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            ctx.set_last_point(*p);
            ctx.set_preview({PreviewKind::Segment, {*p}});
            state_ = State::Second;
            ctx.set_prompt("Specify second point or [Multiple points]: ");
        }
        return;
    case State::Second:
        if (u == "M" || u == "MULTIPLE" || u == "MULTIPLE POINTS") {
            pts_ = {first_};
            state_ = State::MultiNext;
            prompt_next(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            // Answered from the picked points alone -- no store access, so no round trip.
            ctx.echo(dist_readout(ctx, first_, *p));
            done_ = true;
        }
        return;
    case State::MultiFirst:
        if (const auto p = read_point(ctx, text)) {
            pts_ = {*p};
            ctx.set_last_point(*p);
            state_ = State::MultiNext;
            prompt_next(ctx);
        }
        return;
    case State::MultiNext:
        if (t.empty() || u == "T" || u == "TOTAL") {
            ctx.echo("Distance = " + core::units::format_length(total_, ctx.units()));
            done_ = true;
            return;
        }
        if (u == "U" || u == "UNDO") {
            if (pts_.size() > 1) {
                total_ -= core::distance(pts_[pts_.size() - 2], pts_.back());
                pts_.pop_back();
                ctx.set_last_point(pts_.back());
            }
            prompt_next(ctx);
            return;
        }
        if (u == "L" || u == "LENGTH") {
            ctx.set_prompt("Specify length of line: ");
            return; // a number goes along the cursor (direct distance entry)
        }
        if (const auto p = read_point(ctx, text)) {
            total_ += core::distance(pts_.back(), *p);
            pts_.push_back(*p);
            ctx.set_last_point(*p);
            ctx.echo("Distance = " + core::units::format_length(total_, ctx.units()));
            prompt_next(ctx);
        }
        return;
    }
}

void DistCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void IdCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Specify point: ");
}

void IdCommand::input(CommandContext& ctx, const std::string& text) {
    if (const auto p = read_point(ctx, text)) {
        const core::DrawingUnits u = ctx.units();
        const core::Vec2 at = ctx.ucs().to_ucs(*p);
        ctx.echo("X = " + core::units::format_length(at.x, u) + "     Y = " + core::units::format_length(at.y, u) +
                 "     Z = " + core::units::format_length(0.0, u));
        ctx.set_last_point(*p);
        done_ = true;
    }
}

void IdCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// --- AREA -----------------------------------------------------------------
void AreaCommand::prompt_first(CommandContext& ctx) {
    state_ = State::First;
    pts_.clear();
    marks_.clear();
    have_dir_ = false;
    ctx.clear_preview();
    if (mode_ > 0) {
        ctx.set_prompt("Specify first corner point or [Object/Subtract area/eXit] <Object>: ");
    } else if (mode_ < 0) {
        ctx.set_prompt("Specify first corner point or [Object/Add area/eXit] <Object>: ");
    } else {
        ctx.set_prompt("Specify first corner point or [Object/Add area/Subtract area] <Object>: ");
    }
}

void AreaCommand::refresh_preview(CommandContext& ctx) {
    PreviewSpec pv;
    pv.kind = PreviewKind::Polyline;
    pv.points = pts_;
    ctx.set_preview(pv);
}

void AreaCommand::prompt_next(CommandContext& ctx) {
    state_ = State::Next;
    refresh_preview(ctx);
    ctx.set_prompt(pts_.size() >= 3 ? "Specify next point or [Arc/Length/Undo/Total] <Total>: "
                                    : "Specify next point or [Arc/Length/Undo]: ");
}

void AreaCommand::add_point(CommandContext& ctx, core::Vec2 p) {
    marks_.push_back(pts_.size());
    if (!pts_.empty()) {
        const core::Vec2 d = p - pts_.back();
        if (core::length(d) > 1e-12) {
            last_dir_ = std::atan2(d.y, d.x);
            have_dir_ = true;
        }
    }
    pts_.push_back(p);
    ctx.set_last_point(p);
}

void AreaCommand::add_arc(CommandContext& ctx, const core::ConstructedArc& arc) {
    // The arc as the polygon sees it: sampled from its start round to the end point.
    marks_.push_back(pts_.size());
    const int n = std::max(8, static_cast<int>(std::abs(arc.sweep) / core::kTwoPi * 64.0));
    // `start` is where the stored (counter-clockwise) arc begins: a clockwise arc is drawn from its `end`.
    const double drawn_start = arc.sweep >= 0.0 ? arc.start : arc.end;
    for (int i = 1; i <= n; ++i) {
        const double a = drawn_start + arc.sweep * static_cast<double>(i) / n;
        pts_.push_back({arc.center.x + arc.radius * std::cos(a), arc.center.y + arc.radius * std::sin(a)});
    }
    pts_.back() = arc.end_point;
    last_dir_ = arc.end_tangent;
    have_dir_ = true;
    ctx.set_last_point(arc.end_point);
}

void AreaCommand::undo_segment(CommandContext& ctx) {
    if (marks_.empty()) {
        ctx.echo("Nothing to undo.");
        return;
    }
    pts_.resize(marks_.back());
    marks_.pop_back();
    if (pts_.size() >= 2) {
        const core::Vec2 d = pts_.back() - pts_[pts_.size() - 2];
        last_dir_ = std::atan2(d.y, d.x);
        have_dir_ = core::length(d) > 1e-12;
    } else {
        have_dir_ = false;
    }
    if (!pts_.empty()) {
        ctx.set_last_point(pts_.back());
    }
}

void AreaCommand::submit(CommandContext& ctx, core::AreaQueryCommand q) {
    q.pick_radius = ctx.pick_radius();
    q.mode = mode_;
    q.reset = mode_ != 0 && first_total_;
    if (volume_ && q.height <= 0.0) {
        pending_ = q;
        state_ = State::Height;
        ctx.set_prompt("Specify height: ");
        return;
    }
    ctx.submit(q); // the engine reports the value and keeps the running total
    first_total_ = false;
    if (mode_ == 0) {
        done_ = true;
        ctx.clear_preview();
    } else {
        prompt_first(ctx);
    }
}

void AreaCommand::finish_points(CommandContext& ctx) {
    core::AreaQueryCommand q;
    q.from_points = true;
    q.points_area = pts_.size() >= 3 ? poly_area(pts_) : 0.0;
    q.points_perimeter = poly_length(pts_, pts_.size() >= 3);
    submit(ctx, q);
}

void AreaCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    mode_ = 0;
    first_total_ = true;
    prompt_first(ctx);
}

void AreaCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::First:
        if (t.empty() || u == "O" || u == "OBJECT") {
            state_ = State::Object;
            ctx.set_prompt("Select objects: ");
            return;
        }
        if (u == "A" || u == "ADD" || u == "ADD AREA") {
            mode_ = 1;
            prompt_first(ctx);
            return;
        }
        if (u == "S" || u == "SUBTRACT" || u == "SUBTRACT AREA") {
            mode_ = -1;
            prompt_first(ctx);
            return;
        }
        if ((u == "X" || u == "EXIT") && mode_ != 0) {
            done_ = true;
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            add_point(ctx, *p);
            prompt_next(ctx);
        }
        return;
    case State::Object:
        if (t.empty()) {
            if (mode_ == 0) {
                done_ = true;
            } else {
                prompt_first(ctx);
            }
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            core::AreaQueryCommand q;
            q.at = *p;
            submit(ctx, q);
        }
        return;
    case State::Next:
        if (t.empty() || u == "T" || u == "TOTAL") {
            finish_points(ctx);
            return;
        }
        if (u == "A" || u == "ARC") {
            state_ = State::ArcEnd;
            ctx.set_prompt("Specify endpoint of arc or [Second pt/Line/Undo]: ");
            return;
        }
        if (u == "L" || u == "LENGTH") {
            state_ = State::Length;
            ctx.set_prompt("Specify length of line: ");
            return;
        }
        if (u == "U" || u == "UNDO") {
            undo_segment(ctx);
            prompt_next(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            add_point(ctx, *p);
            prompt_next(ctx);
        }
        return;
    case State::Length:
        if (const auto p = read_point(ctx, text)) { // a bare number goes along the cursor
            add_point(ctx, *p);
        }
        prompt_next(ctx);
        return;
    case State::ArcEnd:
        if (t.empty() || u == "T" || u == "TOTAL") {
            finish_points(ctx);
            return;
        }
        if (u == "L" || u == "LINE") {
            prompt_next(ctx);
            return;
        }
        if (u == "S" || u == "SECOND" || u == "SECOND PT") {
            state_ = State::ArcSecond;
            ctx.set_prompt("Specify second point on arc: ");
            return;
        }
        if (u == "U" || u == "UNDO") {
            undo_segment(ctx);
            refresh_preview(ctx);
            ctx.set_prompt("Specify endpoint of arc or [Second pt/Line/Undo]: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            if (!have_dir_) {
                ctx.echo("No direction to continue from: give a Second pt first.");
                return;
            }
            // Tangent to the last segment: the centre sits on the normal at the start.
            const core::Vec2 s0 = pts_.back();
            const core::Vec2 tdir{std::cos(last_dir_), std::sin(last_dir_)};
            const core::Vec2 n{-tdir.y, tdir.x};
            const core::Vec2 d = *p - s0;
            const double nd = n.x * d.x + n.y * d.y;
            if (std::abs(nd) < 1e-9 * (1.0 + core::length(d))) {
                add_point(ctx, *p); // collinear: a straight segment
            } else {
                const double r = core::length_squared(d) / (2.0 * nd); // signed: + centre to the left
                const core::Vec2 c = s0 + n * r;
                const double a0 = std::atan2(s0.y - c.y, s0.x - c.x);
                const double a1 = std::atan2(p->y - c.y, p->x - c.x);
                double sweep = a1 - a0;
                if (r > 0.0) { // counter-clockwise
                    while (sweep <= 0.0) {
                        sweep += core::kTwoPi;
                    }
                } else {
                    while (sweep >= 0.0) {
                        sweep -= core::kTwoPi;
                    }
                }
                core::ConstructedArc arc = core::arc_detail::from_sweep(c, std::abs(r), a0, sweep);
                arc.end_point = *p;
                add_arc(ctx, arc);
            }
            refresh_preview(ctx);
            ctx.set_prompt("Specify endpoint of arc or [Second pt/Line/Undo]: ");
        }
        return;
    case State::ArcSecond:
        if (const auto p = read_point(ctx, text)) {
            arc_second_ = *p;
            state_ = State::ArcSecondEnd;
            ctx.set_prompt("Specify end point of arc: ");
        }
        return;
    case State::ArcSecondEnd:
        if (const auto p = read_point(ctx, text)) {
            const core::Vec2 s0 = pts_.back();
            if (const auto arc = core::arc_three_points(s0, arc_second_, *p)) {
                add_arc(ctx, *arc);
            } else {
                ctx.echo("The three points are in a line: a straight segment is used.");
                add_point(ctx, *p);
            }
            state_ = State::ArcEnd;
            refresh_preview(ctx);
            ctx.set_prompt("Specify endpoint of arc or [Second pt/Line/Undo]: ");
        }
        return;
    case State::Height: {
        double h = 0.0;
        if (!parse_number(t, h) || !(h > 0.0)) {
            ctx.echo("Enter a positive height.");
            return;
        }
        core::AreaQueryCommand q = pending_;
        q.height = h;
        ctx.submit(q);
        first_total_ = false;
        if (mode_ == 0) {
            done_ = true;
            ctx.clear_preview();
        } else {
            prompt_first(ctx);
        }
        return;
    }
    }
}

void AreaCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// --- LIST -----------------------------------------------------------------
void ListCommand::finish(CommandContext& ctx) {
    if (ctx.has_selection()) {
        core::ListQueryCommand q;
        q.selection = true;
        ctx.submit(q);
    }
    done_ = true;
}

void ListCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.has_selection()) {
        finish(ctx);
        return;
    }
    select_.begin(ctx);
}

void ListCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void ListCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void ListCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// --- MEASUREGEOM ----------------------------------------------------------
void MeasureGeomCommand::prompt_option(CommandContext& ctx) {
    state_ = State::Option;
    ctx.clear_preview();
    if (quick_) {
        ctx.set_prompt("Click an object to measure, or [Distance/Radius/Angle/ARea/Volume/Mode/eXit] <eXit>: ");
    } else if (measured_) {
        ctx.set_prompt("Enter an option [Distance/Radius/Angle/ARea/Volume/Quick/Mode/eXit] <eXit>: ");
    } else {
        ctx.set_prompt("Enter an option [Distance/Radius/Angle/ARea/Volume/Quick/Mode] <Distance>: ");
    }
}

void MeasureGeomCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    measured_ = false;
    prompt_option(ctx);
}

void MeasureGeomCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void MeasureGeomCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    if (state_ == State::Area) {
        area_->input(ctx, text);
        if (area_->done()) {
            area_.reset();
            measured_ = true;
            prompt_option(ctx);
        }
        return;
    }
    switch (state_) {
    case State::Option:
        if (t.empty()) {
            if (measured_ || quick_) {
                done_ = true;
                return;
            }
            state_ = State::DistFirst;
            ctx.set_prompt("Specify first point: ");
            return;
        }
        if (u == "X" || u == "EXIT") {
            done_ = true;
        } else if (u == "D" || u == "DISTANCE") {
            state_ = State::DistFirst;
            ctx.set_prompt("Specify first point: ");
        } else if (u == "R" || u == "RADIUS") {
            state_ = State::Radius;
            ctx.set_prompt("Select arc or circle: ");
        } else if (u == "A" || u == "ANGLE") {
            state_ = State::AngleFirst;
            ctx.set_prompt("Select arc, circle, line, or <specify vertex>: ");
        } else if (u == "AR" || u == "AREA" || u == "V" || u == "VOLUME") {
            area_ = std::make_unique<AreaCommand>();
            area_->set_volume(u == "V" || u == "VOLUME");
            state_ = State::Area;
            area_->start(ctx);
        } else if (u == "Q" || u == "QUICK") {
            quick_ = true;
            prompt_option(ctx);
        } else if (u == "M" || u == "MODE") {
            state_ = State::Mode;
            ctx.set_prompt(std::string("Enter a mode [Quick/Standard] <") + (quick_ ? "Quick" : "Standard") + ">: ");
        } else if (quick_) {
            if (const auto p = read_point(ctx, text)) {
                core::MeasureQueryCommand q;
                q.at = *p;
                q.pick_radius = ctx.pick_radius();
                q.what = 2;
                ctx.submit(q);
                measured_ = true;
                prompt_option(ctx);
            }
        } else {
            ctx.echo("Enter Distance, Radius, Angle, ARea, Volume, Quick, Mode or eXit.");
        }
        return;
    case State::Mode:
        if (u == "Q" || u == "QUICK") {
            quick_ = true;
        } else if (u == "S" || u == "STANDARD") {
            quick_ = false;
        } else if (!t.empty()) {
            ctx.echo("Enter Quick or Standard.");
            return;
        }
        prompt_option(ctx);
        return;
    case State::DistFirst:
        if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            ctx.set_last_point(*p);
            ctx.set_preview({PreviewKind::Segment, {*p}});
            state_ = State::DistSecond;
            ctx.set_prompt("Specify second point: ");
        }
        return;
    case State::DistSecond:
        if (const auto p = read_point(ctx, text)) {
            ctx.echo(dist_readout(ctx, first_, *p));
            measured_ = true;
            prompt_option(ctx);
        }
        return;
    case State::Radius:
        if (const auto p = read_point(ctx, text)) {
            core::MeasureQueryCommand q;
            q.at = *p;
            q.pick_radius = ctx.pick_radius();
            q.what = 0;
            ctx.submit(q);
            measured_ = true;
            prompt_option(ctx);
        }
        return;
    case State::AngleFirst:
        if (t.empty()) { // <specify vertex>
            state_ = State::AngleVertex;
            ctx.set_prompt("Specify angle vertex: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            const auto k = ctx.hovered_kind();
            if (k.has_value() && *k == core::EntityKind::Circle) {
                state_ = State::AngleCircleSecond;
                ctx.set_prompt("Specify second angle endpoint: ");
                return;
            }
            if (k.has_value() && *k == core::EntityKind::Arc) {
                core::MeasureQueryCommand q;
                q.at = *p;
                q.at2 = *p;
                q.pick_radius = ctx.pick_radius();
                q.what = 1;
                ctx.submit(q);
                measured_ = true;
                prompt_option(ctx);
                return;
            }
            state_ = State::AngleSecond;
            ctx.set_prompt("Select second line: ");
        }
        return;
    case State::AngleSecond:
        if (const auto p = read_point(ctx, text)) {
            core::MeasureQueryCommand q;
            q.at = first_;
            q.at2 = *p;
            q.pick_radius = ctx.pick_radius();
            q.what = 1;
            ctx.submit(q);
            measured_ = true;
            prompt_option(ctx);
        }
        return;
    case State::AngleCircleSecond:
    case State::AngleVertexSecond:
        if (const auto p = read_point(ctx, text)) {
            core::MeasureQueryCommand q;
            q.at = first_;
            q.at2 = state_ == State::AngleVertexSecond ? second_ : *p;
            q.at3 = *p;
            q.pick_radius = ctx.pick_radius();
            q.what = state_ == State::AngleVertexSecond ? 3 : 1;
            ctx.submit(q);
            measured_ = true;
            state_ = State::Option;
            prompt_option(ctx);
        }
        return;
    case State::AngleVertex:
        if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            ctx.set_last_point(*p);
            state_ = State::AngleVertexFirst;
            ctx.set_prompt("Specify first angle endpoint: ");
        }
        return;
    case State::AngleVertexFirst:
        if (const auto p = read_point(ctx, text)) {
            second_ = *p;
            state_ = State::AngleVertexSecond;
            ctx.set_prompt("Specify second angle endpoint: ");
        }
        return;
    case State::Quick:
    case State::Area:
        return;
    }
}

// --- MASSPROP / TIME / STATUS / CAL / DWGPROPS ----------------------------
void MassPropCommand::finish(CommandContext& ctx) {
    if (ctx.has_selection()) {
        ctx.submit(core::MassPropQueryCommand{});
    }
    done_ = true;
}

void MassPropCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.has_selection()) {
        finish(ctx);
        return;
    }
    select_.begin(ctx);
}

void MassPropCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void MassPropCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void MassPropCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

namespace {
/// Seconds until the next automatic save, or -1 when there is none.
int next_save(CommandContext& ctx) { return ctx.view() != nullptr ? ctx.view()->autosave_seconds_left() : -1; }
} // namespace

void TimeCommand::start(CommandContext& ctx) {
    ctx.submit(core::TimeCommand{0, next_save(ctx)}); // the engine prints the times
    ctx.set_prompt("Enter option [Display/ON/OFF/Reset]: ");
}

void TimeCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    if (u.empty()) {
        done_ = true;
        return;
    }
    if (u == "D" || u == "DISPLAY") {
        ctx.submit(core::TimeCommand{0, next_save(ctx)});
    } else if (u == "ON") {
        ctx.submit(core::TimeCommand{1, next_save(ctx)});
    } else if (u == "OFF") {
        ctx.submit(core::TimeCommand{2, next_save(ctx)});
    } else if (u == "R" || u == "RESET") {
        ctx.submit(core::TimeCommand{3, next_save(ctx)});
    } else {
        ctx.echo("Enter Display, ON, OFF or Reset.");
    }
    ctx.set_prompt("Enter option [Display/ON/OFF/Reset]: ");
}

void TimeCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void StatusCommand::start(CommandContext& ctx) {
    ctx.submit(core::StatusQueryCommand{ctx.status_modes()});
    done_ = true;
}

void CalCommand::start(CommandContext& ctx) {
    if (palette_ && ctx.view() != nullptr && ctx.view()->quickcalc_dialog()) {
        done_ = true;
        return;
    }
    ctx.set_prompt(">> Expression: ");
}

void CalCommand::input(CommandContext& ctx, const std::string& text) {
    std::string error;
    const auto v = calc::evaluate(text, error);
    if (!v) {
        ctx.echo("CAL: " + error);
        return;
    }
    ctx.echo(calc::format(*v));
    done_ = true;
}

void CalCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void DwgPropsCommand::start(CommandContext& ctx) {
    if (ctx.view() != nullptr && ctx.view()->dwgprops_dialog()) {
        done_ = true;
        return;
    }
    const core::DrawingProps p = ctx.drawing_props();
    ctx.echo("Title: " + p.title + "\nSubject: " + p.subject + "\nAuthor: " + p.author + "\nKeywords: " + p.keywords +
             "\nComments: " + p.comments + "\nHyperlink base: " + p.hyperlink_base);
    for (const auto& [k, v] : p.custom) {
        ctx.echo(k + ": " + v);
    }
    done_ = true;
}

// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// STRETCH: crossing window -> base point -> displacement
// ---------------------------------------------------------------------------
void StretchCommand::begin_base(CommandContext& ctx) {
    mode_ = Mode::Base;
    ctx.set_prompt("Specify base point or [Displacement] <Displacement>: ");
}

void StretchCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.has_selection()) {
        // Noun-verb (AutoCAD PICKFIRST): the selection, and the crossing window that
        // made it, are already on record in the engine.
        begin_base(ctx);
        return;
    }
    mode_ = Mode::Select;
    ctx.echo("Select objects to stretch by crossing-window or crossing-polygon...");
    select_.begin(ctx);
}

void StretchCommand::after_select(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        ctx.echo("Nothing selected.");
        done_ = true;
        return;
    }
    begin_base(ctx);
}

void StretchCommand::selection_gesture(CommandContext& ctx) {
    if (mode_ == Mode::Select && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        after_select(ctx);
    }
}

void StretchCommand::finish(CommandContext& ctx, core::Vec2 delta) {
    ctx.clear_preview();
    s_displacement_ = delta;
    ctx.submit(core::StretchSelectionCommand{delta, ctx.group_id()});
    // The engine reports what it actually did -- how many objects, or why none (Ph10.1).
    done_ = true;
}

void StretchCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    switch (mode_) {
    case Mode::Select:
        // Picks, crossing windows and lassos accumulate in the viewport; typed answers
        // (C, CP, ALL, a point, ...) go through AutoCAD's Select objects step. The engine
        // keeps each crossing window and crossing polygon: what it caught is stretched.
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            after_select(ctx);
        }
        return;
    case Mode::Base: {
        const std::string u = upper(t);
        if (t.empty() || u == "D" || u == "DISPLACEMENT") {
            mode_ = Mode::Displacement;
            // The last displacement, in the drawing's units, as MOVE and COPY show theirs.
            ctx.set_prompt("Specify displacement " + displacement_default(ctx, s_displacement_) + ": ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            base_ = *p;
            ctx.set_last_point(*p); // ortho/polar for the second point run from here
            mode_ = Mode::Second;
            // A rubber line from the base point, and the selection stretched live under
            // the cursor (the engine previews it on a scratch store).
            PreviewSpec pv{PreviewKind::Segment, {base_}};
            pv.live_stretch = true;
            ctx.set_preview(pv);
            ctx.set_prompt("Specify second point or <use first point as displacement>: ");
        }
        return;
    }
    case Mode::Displacement: {
        if (t.empty()) {
            if (s_displacement_ == core::Vec2{}) {
                ctx.echo("Zero displacement: nothing to stretch.");
                done_ = true;
                return;
            }
            finish(ctx, s_displacement_); // Enter: the displacement shown
            return;
        }
        // The value IS the displacement vector, typed as x,y (or a picked point taken
        // as a vector from the origin), as in AutoCAD.
        if (const auto p = read_point(ctx, text)) {
            finish(ctx, *p);
        }
        return;
    }
    case Mode::Second: {
        if (t.empty()) {
            // AutoCAD: the first point's coordinates are the displacement.
            finish(ctx, base_);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            finish(ctx, *p - base_);
        }
        return;
    }
    }
}

void StretchCommand::cancel(CommandContext& ctx) {
    ctx.clear_preview();
    ctx.submit(core::StretchPreviewCommand{{}, false}); // drop the rubber band
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// TABLE: rows -> columns -> column width -> row height -> placement
// ---------------------------------------------------------------------------
namespace {
/// The name of table style `i` in `styles` ("Standard" when the list is not known).
std::string table_style_name(const std::vector<core::TableStyle>& styles, std::uint16_t i) {
    return i < styles.size() ? styles[i].name : std::string("Standard");
}
/// The index of the table style named `name` (any case), if there is one.
std::optional<std::uint16_t> find_table_style(const std::vector<core::TableStyle>& styles, const std::string& name) {
    if (styles.empty()) {
        return upper(name) == "STANDARD" ? std::optional<std::uint16_t>(0) : std::nullopt;
    }
    for (std::size_t i = 0; i < styles.size(); ++i) {
        if (upper(styles[i].name) == upper(name)) {
            return static_cast<std::uint16_t>(i);
        }
    }
    return std::nullopt;
}
std::string table_style_list(const std::vector<core::TableStyle>& styles) {
    std::string s = "Table styles:";
    if (styles.empty()) {
        return s + " Standard";
    }
    for (std::size_t i = 0; i < styles.size(); ++i) {
        s += (i == 0 ? " " : ", ") + styles[i].name;
    }
    return s;
}
} // namespace

void TableCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    mode_ = Mode::Cols;
    style_ = ctx.current_table_style();
    if (dialog_ && ctx.view() != nullptr) {
        InsertTableSettings io{style_, cols_, col_w_, rows_, row_lines_, title_, header_};
        const int r = ctx.view()->insert_table_dialog(io);
        if (r == 0) {
            done_ = true; // cancelled
            return;
        }
        if (r == 1) {
            style_ = io.style;
            cols_ = std::clamp(io.cols, 1, 500);
            col_w_ = io.col_width > 1e-6 ? io.col_width : col_w_;
            rows_ = std::clamp(io.rows, 1, 500);
            row_lines_ = std::max(io.row_lines, 1);
            title_ = io.title;
            header_ = io.header;
            link_ = io.link;
            if (io.window && link_.empty()) {
                // Specify window: the columns as set, their width from the window's, and the
                // data rows that fit its height.
                window_cols_ = true;
                mode_ = Mode::AutoFirst;
                ctx.set_prompt("Specify first corner: ");
                return;
            }
            mode_ = Mode::DialogPlace;
            outline(ctx);
            ctx.set_prompt("Specify insertion point: ");
            return;
        }
    }
    ctx.echo("Current table style: " + table_style_name(ctx.table_styles(), style_) + "  Cell width: " + fmt4(col_w_) +
             "  Cell height: " + std::to_string(row_lines_) + " line(s)");
    ctx.set_prompt("Enter number of columns or [Auto] <" + std::to_string(cols_) + ">: ");
}

void TableCommand::outline(CommandContext& ctx) const {
    if (!link_.empty()) {
        return; // the file decides its size
    }
    const std::vector<core::TableStyle> styles = ctx.table_styles();
    const double line = style_ < styles.size() ? kLine * styles[style_].data_height / 2.5 : kLine;
    const int rows = rows_ + (title_ ? 1 : 0) + (header_ ? 1 : 0);
    const double w = col_w_ * cols_;
    const double h = line * row_lines_;
    PreviewSpec pv;
    pv.kind = PreviewKind::Outline;
    for (int r = 0; r <= rows; ++r) { // the top-left corner at the cursor
        pv.points.push_back({0.0, -h * r});
        pv.points.push_back({w, -h * r});
    }
    for (int c = 0; c <= cols_; ++c) {
        // The title row is one cell across: its column lines start below it.
        const double top = (title_ && c > 0 && c < cols_) ? -h : 0.0;
        pv.points.push_back({col_w_ * c, top});
        pv.points.push_back({col_w_ * c, -h * rows});
    }
    ctx.set_preview(std::move(pv));
}

void TableCommand::place_prompt(CommandContext& ctx) {
    mode_ = Mode::Place;
    outline(ctx);
    ctx.set_prompt("Specify insertion point or [Style/Width/Height]: ");
}

void TableCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const auto number = [&](double& into, double min_value) {
        if (t.empty()) {
            return; // Enter keeps the default
        }
        try {
            const double v = std::stod(t);
            if (v >= min_value) {
                into = v;
            }
        } catch (...) {
        }
    };
    const std::string u = upper(t);
    switch (mode_) {
    case Mode::Cols:
    case Mode::Rows: {
        if (u == "A" || u == "AUTO") {
            // A window the table fills: the columns from its width (or the data rows from its
            // height), placed at its top-left corner.
            auto_cols_ = mode_ == Mode::Cols;
            mode_ = Mode::AutoFirst;
            ctx.set_prompt("Specify first corner: ");
            return;
        }
        double v = mode_ == Mode::Cols ? cols_ : rows_;
        if (!t.empty()) {
            const std::optional<double> n = parse_number(t);
            if (!n || *n < 1.0 || *n > 500.0 || *n != std::floor(*n)) {
                ctx.echo("Requires a whole number from 1 to 500.");
                return;
            }
            v = *n;
        }
        if (mode_ == Mode::Cols) {
            cols_ = static_cast<int>(v);
            mode_ = Mode::Rows;
            ctx.set_prompt("Enter number of data rows or [Auto] <" + std::to_string(rows_) + ">: ");
        } else {
            rows_ = static_cast<int>(v);
            place_prompt(ctx);
        }
        return;
    }
    case Mode::ColWidth:
        number(col_w_, 1e-6);
        place_prompt(ctx);
        return;
    case Mode::RowHeight: {
        double v = row_lines_;
        number(v, 1.0);
        row_lines_ = static_cast<int>(v);
        place_prompt(ctx);
        return;
    }
    case Mode::Style:
        if (t == "?") {
            ctx.echo(table_style_list(ctx.table_styles()));
            return;
        }
        if (!t.empty()) {
            const std::optional<std::uint16_t> i = find_table_style(ctx.table_styles(), t);
            if (!i) {
                ctx.echo("Cannot find table style \"" + t + "\".");
                return;
            }
            style_ = *i;
        }
        place_prompt(ctx);
        return;
    case Mode::AutoFirst:
        if (const auto p = read_point(ctx, text)) {
            auto_corner_ = *p;
            ctx.set_last_point(*p);
            mode_ = Mode::AutoSecond;
            ctx.set_preview({PreviewKind::Rectangle, {*p}});
            ctx.set_prompt("Specify second corner: ");
        }
        return;
    case Mode::AutoSecond: {
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        const double w = std::abs(p->x - auto_corner_.x);
        const double h = std::abs(p->y - auto_corner_.y);
        const std::vector<core::TableStyle> styles = ctx.table_styles();
        const double line = style_ < styles.size() ? kLine * styles[style_].data_height / 2.5 : kLine;
        if (auto_cols_) {
            cols_ = std::clamp(static_cast<int>(std::lround(w / std::max(col_w_, 1e-9))), 1, 500);
            col_w_ = w > 1e-9 ? w / cols_ : col_w_;
        } else if (window_cols_ && w > 1e-9) {
            col_w_ = w / cols_;
        }
        const int fixed = (title_ ? 1 : 0) + (header_ ? 1 : 0);
        rows_ = std::clamp(static_cast<int>(std::floor(h / (line * row_lines_) + 1e-9)) - fixed, 1, 500);
        mode_ = Mode::Place;
        // The table hangs from the window's top-left corner.
        const core::Vec2 top_left{std::min(p->x, auto_corner_.x), std::max(p->y, auto_corner_.y)};
        input(ctx, std::to_string(top_left.x) + "," + std::to_string(top_left.y));
        return;
    }
    case Mode::DialogPlace:
    case Mode::Place:
        if (mode_ == Mode::Place && (u == "W" || u == "WIDTH")) {
            mode_ = Mode::ColWidth;
            ctx.set_prompt("Specify column width <" + fmt4(col_w_) + ">: ");
            return;
        }
        if (mode_ == Mode::Place && (u == "H" || u == "HEIGHT")) {
            mode_ = Mode::RowHeight;
            ctx.set_prompt("Specify row height in lines <" + std::to_string(row_lines_) + ">: ");
            return;
        }
        if (mode_ == Mode::Place && (u == "S" || u == "STYLE")) {
            mode_ = Mode::Style;
            ctx.set_prompt("Enter a table style name or [?] <" + table_style_name(ctx.table_styles(), style_) + ">: ");
            return;
        }
        if (const auto p = read_point(ctx, text); p && !link_.empty()) {
            // From a data link: the file's rows and columns, read by the engine.
            ctx.submit(core::InsertLinkedTableCommand{link_, *p, ctx.group_id(), style_});
            done_ = true;
            return;
        } else if (p) {
            ctx.set_preview({});
            // A title row and a header row above the data rows, as AutoCAD's Standard style
            // (the Insert Table window can leave either out).
            const int rows = rows_ + (title_ ? 1 : 0) + (header_ ? 1 : 0);
            const std::vector<core::TableStyle> styles = ctx.table_styles();
            // A line is Standard's (2.5 text) scaled to the style's data text height.
            const double line = style_ < styles.size() ? kLine * styles[style_].data_height / 2.5 : kLine;
            core::AddTableCommand cmd;
            cmd.rows = static_cast<std::uint16_t>(rows);
            cmd.cols = static_cast<std::uint16_t>(cols_);
            cmd.style = style_;
            cmd.col_widths.assign(static_cast<std::size_t>(cols_), col_w_);
            cmd.row_heights.assign(static_cast<std::size_t>(rows), line * row_lines_);
            cmd.has_title = title_;
            cmd.has_header = header_;
            const std::size_t n = static_cast<std::size_t>(rows) * cols_;
            cmd.cells.assign(n, core::TableCell{});
            cmd.texts.assign(n, std::string{});
            if (title_ && cols_ > 1) {
                // The title is one cell across the table, as the previews show it.
                cmd.cells[0].span_cols = static_cast<std::uint16_t>(cols_);
                for (std::size_t c = 1; c < static_cast<std::size_t>(cols_); ++c) {
                    cmd.cells[c].span_cols = 0;
                }
            }
            cmd.pos = *p;
            cmd.group = ctx.group_id();
            ctx.submit(std::move(cmd));
            // From the Insert Table window the first cell opens for typing, as in AutoCAD.
            const core::Vec2 first{p->x + col_w_ * 0.5, p->y - line * row_lines_ * 0.5};
            if (!dialog_ || ctx.view() == nullptr || !ctx.view()->edit_text_soon(first)) {
                ctx.echo("Table placed. Double-click a cell to edit it.");
            }
            done_ = true;
        }
        return;
    }
}

void TableCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.set_preview({});
    done_ = true;
}

void TableEditCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Pick a table cell: ");
}

void TableEditCommand::input(CommandContext& ctx, const std::string& text) {
    if (picked_) {
        ctx.submit(core::EditTextContentCommand{at_, radius_, text, ctx.group_id()});
        done_ = true;
        return;
    }
    if (trimmed(text).empty()) {
        done_ = true;
        return;
    }
    if (const auto p = read_point(ctx, text)) {
        if (ctx.view() != nullptr && ctx.view()->edit_text_at(*p)) {
            done_ = true; // the editor does the rest
            return;
        }
        at_ = *p;
        radius_ = ctx.pick_radius();
        picked_ = true;
        ctx.set_prompt("Enter new text: ");
    }
}

void TableEditCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void TableStyleUiCommand::start(CommandContext& ctx) {
    if (ctx.view() != nullptr && ctx.view()->table_style_dialog()) {
        done_ = true; // the Table Style window does the rest
        return;
    }
    ctx.set_prompt("Enter table style name to make current or [?] <" +
                   table_style_name(ctx.table_styles(), ctx.current_table_style()) + ">: ");
}

void TableStyleUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (t == "?") {
        ctx.echo(table_style_list(ctx.table_styles()));
        return;
    }
    if (!t.empty()) {
        if (!find_table_style(ctx.table_styles(), t)) {
            ctx.echo("Cannot find table style \"" + t + "\".");
            return;
        }
        ctx.submit(core::TableStyleCommand{core::TableStyleCommand::Op::SetCurrent, t, {}});
    }
    done_ = true;
}

void TableStyleUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// TOLERANCE / TOL: cell list -> placement (GD&T feature control frame)
// ---------------------------------------------------------------------------
void ToleranceCommand::prompt_cell(CommandContext& ctx) {
    if (cells_.empty()) {
        // The characteristic. The symbols live in the stroke font (issue #9), so the
        // author types the escape and gets the glyph -- no GD&T-specific input mode.
        ctx.set_prompt("Characteristic (e.g. \\U+2316 position, \\U+27C2 perpendicularity): ");
    } else if (cells_.size() == 1) {
        ctx.set_prompt("Tolerance (e.g. %%c0.05 \\U+24C2), or Enter to finish: ");
    } else {
        ctx.set_prompt("Datum reference (e.g. A), or Enter to finish: ");
    }
}

void ToleranceCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    cells_.clear();
    mode_ = Mode::Cells;
    if (ctx.view() != nullptr) {
        // The Geometric Tolerance window, as AutoCAD opens; the command line only where
        // there is no window.
        std::vector<std::string> cells;
        const int r = ctx.view()->tolerance_dialog(cells);
        if (r == 0 || (r == 1 && cells.empty())) {
            done_ = true;
            return;
        }
        if (r == 1) {
            cells_ = std::move(cells);
            mode_ = Mode::Place;
            ctx.set_prompt("Enter tolerance location: ");
            return;
        }
    }
    prompt_cell(ctx);
}

void ToleranceCommand::input(CommandContext& ctx, const std::string& text) {
    if (mode_ == Mode::Cells) {
        const std::string t = trimmed(text);
        if (t.empty()) {
            if (cells_.empty()) {
                ctx.echo("A feature control frame needs at least a characteristic symbol.");
                prompt_cell(ctx);
                return;
            }
            mode_ = Mode::Place;
            ctx.set_prompt("Enter tolerance location: ");
            return;
        }
        if (cells_.size() >= 5) { // characteristic + tolerance + up to three datums
            ctx.echo("A feature control frame carries at most five cells.");
            mode_ = Mode::Place;
            ctx.set_prompt("Enter tolerance location: ");
            return;
        }
        cells_.push_back(t); // stored RAW; codes expand at layout time
        prompt_cell(ctx);
        return;
    }
    if (const auto p = read_point(ctx, text)) {
        core::AddFcfCommand cmd;
        cmd.cells = cells_;
        cmd.pos = *p;
        cmd.style = ctx.current_dim_style();
        cmd.group = ctx.group_id();
        ctx.submit(std::move(cmd));
        ctx.echo("Feature control frame placed.");
        done_ = true;
    }
}

void ToleranceCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// DATUM: letter -> point on the feature -> box placement
// ---------------------------------------------------------------------------
void DatumCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    mode_ = Mode::Letter;
    ctx.set_prompt("Datum identifier <A>: ");
}

void DatumCommand::input(CommandContext& ctx, const std::string& text) {
    switch (mode_) {
    case Mode::Letter: {
        const std::string t = trimmed(text);
        if (!t.empty()) {
            letter_ = t;
        }
        mode_ = Mode::Tip;
        ctx.set_prompt("Specify point on the feature: ");
        return;
    }
    case Mode::Tip:
        if (const auto p = read_point(ctx, text)) {
            tip_ = *p;
            ctx.set_last_point(*p);
            mode_ = Mode::Place;
            ctx.set_prompt("Specify datum symbol location: ");
        }
        return;
    case Mode::Place:
        if (const auto p = read_point(ctx, text)) {
            core::AddDatumCommand cmd;
            cmd.letter = letter_;
            cmd.tip = tip_;
            cmd.pos = *p;
            cmd.style = ctx.current_dim_style();
            cmd.group = ctx.group_id();
            ctx.submit(std::move(cmd));
            ctx.echo("Datum feature symbol placed.");
            done_ = true;
        }
        return;
    }
}

void DatumCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// LEADER: arrow tip -> landing point -> text
// ---------------------------------------------------------------------------
void LeaderCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Specify leader start point: ");
}

void LeaderCommand::more_prompt(CommandContext& ctx) {
    state_ = pts_.size() < 2 ? State::Next : State::More;
    ctx.set_preview(PreviewSpec{PreviewKind::Polyline, pts_});
    ctx.set_prompt(pts_.size() < 2 ? "Specify next point: "
                                   : "Specify next point or [Annotation/Format/Undo] <Annotation>: ");
}

void LeaderCommand::finish(CommandContext& ctx) {
    ctx.clear_preview();
    std::string content;
    for (std::size_t i = 0; i < lines_.size(); ++i) {
        content += (i > 0 ? "\n" : "") + lines_[i];
    }
    const double h = current_dim_text_height(ctx);
    if (pts_.size() == 2 && lines_.size() <= 1 && !spline_ && !no_arrow_) {
        ctx.submit(core::AddLeaderCommand{pts_[0], pts_[1], h, ctx.current_dim_style(), content, ctx.group_id()});
    } else {
        // The text beside the last point, on the side the leader comes in from.
        const bool right = pts_.back().x >= pts_[pts_.size() - 2].x;
        core::MTextBlock b;
        b.height = h;
        b.attach = right ? 3 : 5; // middle left / middle right
        b.pos = pts_.back() + core::Vec2{right ? h * 0.5 : -h * 0.5, 0.0};
        core::AddMLeaderCommand ml{pts_, ctx.current_dim_style(), b, content, ctx.group_id()};
        ml.leader_flags = static_cast<std::uint8_t>((spline_ ? core::LeaderForm::kSpline : 0) |
                                                    (no_arrow_ ? core::LeaderForm::kNoArrow : 0));
        ctx.submit(std::move(ml));
    }
    ctx.echo("Leader placed.");
    done_ = true;
}

void LeaderCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Start:
    case State::Next:
        if (const auto p = read_point(ctx, text)) {
            pts_.push_back(*p);
            ctx.set_last_point(*p);
            more_prompt(ctx);
        }
        return;
    case State::More:
        if (t.empty() || u == "A" || u == "ANNOTATION") {
            ctx.clear_preview();
            state_ = State::AnnoFirst;
            ctx.set_prompt("Enter first line of annotation text or <options>: ");
            return;
        }
        if (u == "F" || u == "FORMAT") {
            state_ = State::Format;
            ctx.set_prompt("Enter leader format option [Spline/STraight/Arrow/None] <Exit>: ");
            return;
        }
        if (u == "U" || u == "UNDO") {
            pts_.pop_back();
            ctx.set_last_point(pts_.back());
            more_prompt(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            pts_.push_back(*p);
            ctx.set_last_point(*p);
            more_prompt(ctx);
        }
        return;
    case State::Format:
        if (u == "S" || u == "SPLINE") {
            spline_ = true;
        } else if (u == "ST" || u == "STRAIGHT") {
            spline_ = false;
        } else if (u == "N" || u == "NONE") {
            no_arrow_ = true;
        } else if (u == "A" || u == "ARROW") {
            no_arrow_ = false;
        } else if (!t.empty() && u != "E" && u != "EXIT") {
            ctx.echo("Enter Spline, STraight, Arrow, None or Exit.");
            return;
        }
        more_prompt(ctx);
        return;
    case State::AnnoFirst:
        if (t.empty()) {
            state_ = State::AnnoOption;
            ctx.set_prompt("Enter an annotation option [Tolerance/Copy/Block/None/Mtext] <Mtext>: ");
            return;
        }
        lines_.push_back(t);
        state_ = State::AnnoNext;
        ctx.set_prompt("Enter next line of annotation text: ");
        return;
    case State::AnnoNext:
        if (t.empty()) {
            finish(ctx);
            return;
        }
        lines_.push_back(t);
        return;
    case State::AnnoOption:
        if (u == "N" || u == "NONE") {
            finish(ctx);
            return;
        }
        if (t.empty() || u == "M" || u == "MTEXT") {
            state_ = State::AnnoMtext;
            ctx.set_prompt("Enter annotation text: ");
            return;
        }
        if (u == "T" || u == "TOLERANCE" || u == "C" || u == "COPY" || u == "B" || u == "BLOCK") {
            ctx.echo("Tolerance, Copy and Block annotations are not available yet.");
        } else {
            ctx.echo("Enter Tolerance, Copy, Block, None or Mtext.");
        }
        return;
    case State::AnnoMtext:
        if (!t.empty()) {
            lines_.push_back(t);
        }
        finish(ctx);
        return;
    }
}

void LeaderCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.clear_preview();
    done_ = true;
}

// ---------------------------------------------------------------------------
// MLEADER (issue #61)
// ---------------------------------------------------------------------------
void MLeaderCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    // The current multileader style: its leader points, landing and content to begin with
    // (the Options change them for this leader), its arrow and text when it is placed.
    const std::vector<core::MLeaderStyle> styles = ctx.mleader_styles();
    const std::uint16_t cur = ctx.current_mleader_style();
    style_ = cur < styles.size() ? styles[cur] : core::MLeaderStyle{};
    style_index_ = cur < styles.size() ? cur : std::uint16_t{0};
    s_max_points_ = style_.max_points;
    s_block_content_ = !style_.block.empty(); // Multileader type Block: the style's block
    if (s_block_content_) {
        s_block_ = style_.block;
    }
    s_content_ = style_.text && !s_block_content_;
    s_landing_ = style_.landing;
    s_leader_type_ = style_.leader_type;
    first_prompt(ctx);
}

void MLeaderCommand::first_prompt(CommandContext& ctx) {
    state_ = State::First;
    switch (order_) {
    case Order::Arrow:
        ctx.set_prompt("Specify leader arrowhead location or [leader Landing first/Content first/Options] <Options>: ");
        return;
    case Order::Landing:
        ctx.set_prompt("Specify leader landing location or [leader arrowHead first/Content first/Options] <Options>: ");
        return;
    case Order::Content:
        ctx.set_prompt("Specify location of the text or [leader arrowHead first/leader Landing first/Options] <Options>: ");
        return;
    }
}

void MLeaderCommand::after_points(CommandContext& ctx) {
    ctx.set_preview(PreviewSpec{PreviewKind::Polyline, pts_});
    if (order_ == Order::Arrow) {
        // A style's 0 is "No limit": next points until Enter, as QLEADER does.
        if (s_max_points_ == 0 || static_cast<int>(pts_.size()) < s_max_points_ - 1) {
            state_ = State::Next;
            ctx.set_prompt("Specify next point: ");
        } else {
            state_ = State::Landing;
            ctx.set_prompt("Specify leader landing location: ");
        }
        return;
    }
    state_ = State::Arrow; // the landing (or the text) is there: the arrowhead next
    ctx.set_prompt("Specify leader arrowhead location: ");
}

void MLeaderCommand::finish(CommandContext& ctx, const std::string& text) {
    ctx.clear_preview();
    const double h = style_.text_height > 0.0 ? style_.text_height : current_dim_text_height(ctx);
    std::vector<core::Vec2> v = pts_;
    const bool right = v.back().x >= v[v.size() - 2].x;
    const double side = right ? 1.0 : -1.0;
    if (s_landing_) {
        v.push_back(v.back() + core::Vec2{side * style_.landing_distance, 0.0}); // the horizontal landing
    }
    using F = core::LeaderForm;
    if (s_block_content_) {
        // Block content: the block against the landing, its attribute values asked first.
        block_cmd_ = core::AddBlockMLeaderCommand{};
        block_cmd_.vertices = std::move(v);
        block_cmd_.block = s_block_;
        block_cmd_.scale = h;
        block_cmd_.style = ctx.current_dim_style();
        block_cmd_.overrides.arrow_type = style_.arrow;
        block_cmd_.overrides.arrow_size = style_.arrow_size;
        block_cmd_.overrides.set(core::DimOverrides::kArrowType, true);
        block_cmd_.overrides.set(core::DimOverrides::kArrowSize, true);
        block_cmd_.leader_flags = static_cast<std::uint8_t>(
            (s_leader_type_ == 1 ? F::kSpline : s_leader_type_ == 2 ? F::kNoLine : 0) | (s_landing_ ? F::kLanding : 0));
        block_cmd_.mlstyle = style_index_;
        attdefs_ = ctx.block_attdefs(s_block_);
        if (attdefs_.empty()) {
            attdefs_ = core::standard_tag_attdefs(s_block_);
        }
        if (!attdefs_.empty()) {
            ctx.echo("Enter attribute values");
        }
        next_attrib(ctx);
        return;
    }
    core::MTextBlock b;
    b.height = h;
    b.attach = right ? 3 : 5; // middle left / middle right, a gap beyond the landing
    b.pos = v.back() + core::Vec2{side * style_.landing_gap, 0.0};
    core::AddMLeaderCommand c{v, ctx.current_dim_style(), b, s_content_ ? text : std::string(), ctx.group_id()};
    c.overrides.arrow_type = style_.arrow; // the style's arrowhead
    c.overrides.arrow_size = style_.arrow_size;
    c.overrides.set(core::DimOverrides::kArrowType, true);
    c.overrides.set(core::DimOverrides::kArrowSize, true);
    c.leader_flags = static_cast<std::uint8_t>((s_leader_type_ == 1 ? F::kSpline : s_leader_type_ == 2 ? F::kNoLine : 0) |
                                               (s_landing_ ? F::kLanding : 0));
    c.mlstyle = style_index_;
    ctx.submit(std::move(c));
    ctx.echo("Multileader placed.");
    done_ = true;
}

void MLeaderCommand::next_attrib(CommandContext& ctx) {
    const std::size_t i = block_cmd_.values.size();
    if (i < attdefs_.size()) {
        state_ = State::Attrib;
        const core::BlockAttDefInfo& a = attdefs_[i];
        ctx.set_prompt(a.prompt.empty() ? a.tag + " <" + a.def + ">: " : a.prompt + " <" + a.def + ">: ");
        return;
    }
    block_cmd_.group = ctx.group_id();
    ctx.submit(block_cmd_);
    done_ = true;
}

void MLeaderCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Attrib:
        // Enter keeps the default, as INSERT asks them.
        block_cmd_.values.push_back(text.empty() ? attdefs_[block_cmd_.values.size()].def : text);
        next_attrib(ctx);
        return;
    case State::BlockName:
        if (t == "?") {
            std::string list;
            for (const std::string_view n : core::kStandardTagBlocks) {
                list += (list.empty() ? "" : ", ") + std::string(n);
            }
            ctx.echo(list + ", or a block of the drawing.");
            return;
        }
        if (!t.empty()) {
            if (core::standard_tag_block_name(t).empty() && ctx.block_attdefs(t).empty()) {
                const std::vector<std::string> names = ctx.block_names();
                if (std::none_of(names.begin(), names.end(), [&](const std::string& n) { return core::same_table_name(n, t); })) {
                    ctx.echo("Block \"" + t + "\" not found.");
                    return;
                }
            }
            const std::string_view standard = core::standard_tag_block_name(t);
            s_block_ = standard.empty() ? t : std::string(standard);
        }
        s_block_content_ = true;
        s_content_ = false;
        state_ = State::Options;
        ctx.set_prompt("Enter an option [Leader type/leader lAnding/Content type/Maxpoints/First angle/Second "
                       "angle/eXit options] <eXit options>: ");
        return;
    case State::First:
        if (t.empty() || u == "O" || u == "OPTIONS") {
            state_ = State::Options;
            ctx.set_prompt("Enter an option [Leader type/leader lAnding/Content type/Maxpoints/First angle/Second "
                           "angle/eXit options] <eXit options>: ");
            return;
        }
        if (u == "L" || u == "LANDING" || u == "LEADER LANDING FIRST") {
            order_ = Order::Landing;
            first_prompt(ctx);
            return;
        }
        if (u == "H" || u == "ARROWHEAD" || u == "LEADER ARROWHEAD FIRST") {
            order_ = Order::Arrow;
            first_prompt(ctx);
            return;
        }
        if (u == "C" || u == "CONTENT" || u == "CONTENT FIRST") {
            order_ = Order::Content;
            first_prompt(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            ctx.set_last_point(*p);
            if (order_ == Order::Content) {
                text_at_ = *p;
                if (!s_content_) {
                    pts_ = {*p};
                    after_points(ctx);
                    return;
                }
                state_ = State::Text;
                ctx.set_prompt("Enter annotation text: ");
                return;
            }
            pts_ = {*p};
            after_points(ctx);
        }
        return;
    case State::Next:
    case State::Landing:
        if (state_ == State::Next && t.empty()) {
            state_ = State::Landing; // Enter: the last point is the landing
            if (pts_.size() >= 2) {
                if (s_content_) {
                    state_ = State::Text;
                    ctx.set_prompt("Enter annotation text: ");
                } else {
                    finish(ctx, {});
                }
            }
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            pts_.push_back(*p);
            ctx.set_last_point(*p);
            if (state_ == State::Next) {
                after_points(ctx);
                return;
            }
            if (s_content_) {
                ctx.clear_preview();
                state_ = State::Text;
                ctx.set_prompt("Enter annotation text: ");
            } else {
                finish(ctx, {});
            }
        }
        return;
    case State::Arrow:
        if (const auto p = read_point(ctx, text)) {
            pts_.insert(pts_.begin(), *p); // the arrowhead first, the landing (or text) last
            if (order_ == Order::Content) {
                finish(ctx, text_);
            } else if (s_content_) {
                ctx.clear_preview();
                state_ = State::Text;
                ctx.set_prompt("Enter annotation text: ");
            } else {
                finish(ctx, {});
            }
        }
        return;
    case State::Text:
        if (order_ == Order::Content && pts_.empty()) {
            text_ = t;
            pts_ = {*text_at_};
            after_points(ctx);
            return;
        }
        finish(ctx, t);
        return;
    case State::Options:
        if (t.empty() || u == "X" || u == "EXIT" || u == "EXIT OPTIONS") {
            first_prompt(ctx);
        } else if (u == "M" || u == "MAXPOINTS") {
            state_ = State::MaxPoints;
            ctx.set_prompt("Enter the maximum points for leader line (0 for no limit) <" +
                           (s_max_points_ == 0 ? std::string("No limit") : std::to_string(s_max_points_)) + ">: ");
        } else if (u == "C" || u == "CONTENT TYPE") {
            state_ = State::ContentType;
            ctx.set_prompt(std::string("Select a content type [Block/Mtext/None] <") +
                           (s_block_content_ ? "Block" : s_content_ ? "Mtext" : "None") + ">: ");
        } else if (u == "L" || u == "LEADER TYPE") {
            state_ = State::LeaderType;
            ctx.set_prompt(std::string("Select a leader type [Straight/sPline/None] <") +
                           (s_leader_type_ == 1 ? "sPline" : s_leader_type_ == 2 ? "None" : "Straight") + ">: ");
        } else if (u == "A" || u == "LANDING" || u == "LEADER LANDING") {
            state_ = State::UseLanding;
            ctx.set_prompt(std::string("Use landing [Yes/No] <") + (s_landing_ ? "Yes" : "No") + ">: ");
        } else if (u == "F" || u == "S" || u == "FIRST ANGLE" || u == "SECOND ANGLE") {
            ctx.echo("Angle constraints are not available yet.");
        } else {
            ctx.echo("Invalid option keyword.");
        }
        return;
    case State::MaxPoints: {
        if (!t.empty()) {
            const std::optional<double> n = parse_number(t);
            if (!n || (*n != 0.0 && *n < 2.0) || *n > 99.0 || *n != std::floor(*n)) {
                ctx.echo("Requires a whole number from 2 to 99, or 0 for no limit.");
                return;
            }
            s_max_points_ = static_cast<int>(*n);
        }
        state_ = State::Options;
        ctx.set_prompt("Enter an option [Leader type/leader lAnding/Content type/Maxpoints/First angle/Second "
                       "angle/eXit options] <eXit options>: ");
        return;
    }
    case State::ContentType:
    case State::LeaderType:
    case State::UseLanding:
        if (state_ == State::ContentType) {
            if (u == "N" || u == "NONE") {
                s_content_ = false;
                s_block_content_ = false;
            } else if (t.empty() || u == "M" || u == "MTEXT") {
                if (!t.empty()) {
                    s_content_ = true;
                    s_block_content_ = false;
                }
            } else if (u == "B" || u == "BLOCK") {
                state_ = State::BlockName;
                ctx.set_prompt("Enter block name or [?] <" + s_block_ + ">: ");
                return;
            } else {
                ctx.echo("Enter Block, Mtext or None.");
                return;
            }
        } else if (state_ == State::LeaderType) {
            if (u == "P" || u == "SPLINE") {
                s_leader_type_ = 1;
            } else if (u == "N" || u == "NONE") {
                s_leader_type_ = 2;
            } else if (u == "S" || u == "STRAIGHT") {
                s_leader_type_ = 0;
            } else if (!t.empty()) {
                ctx.echo("Enter Straight, sPline or None.");
                return;
            }
        } else if (u == "Y" || u == "YES" || u == "N" || u == "NO") {
            s_landing_ = u[0] == 'Y';
        } else if (!t.empty()) {
            ctx.echo("Enter Yes or No.");
            return;
        }
        state_ = State::Options;
        ctx.set_prompt("Enter an option [Leader type/leader lAnding/Content type/Maxpoints/First angle/Second "
                       "angle/eXit options] <eXit options>: ");
        return;
    }
}

void MLeaderCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.clear_preview();
    done_ = true;
}

// ---------------------------------------------------------------------------
// MTEXT: two corners (insertion + wrap width) -> paragraph text.
// ---------------------------------------------------------------------------
void MTextCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    // The current text style: its font, and its height when it has one (else 2.5).
    const std::vector<core::TextStyle> styles = ctx.text_styles();
    const std::uint16_t cur = ctx.current_text_style();
    height_ = 2.5;
    bool annotative = false;
    std::string style_name = "Standard";
    if (cur < styles.size()) {
        style_name = styles[cur].name;
        font_ = styles[cur].font;
        if (styles[cur].height > 0.0) {
            height_ = styles[cur].height;
        }
        if (styles[cur].annotative) {
            annotative = true;
            height_ *= ctx.paper_factor();
        }
    }
    ctx.echo("Current text style:  \"" + style_name + "\"  Text height:  " + fmt4(height_) + (annotative ? "  Annotative:  Yes" : "  Annotative:  No"));
    ctx.set_prompt("Specify first corner: ");
}

void MTextCommand::corner_prompt(CommandContext& ctx) {
    state_ = State::Second;
    PreviewSpec pv{PreviewKind::Rectangle, {c1_}};
    pv.rect_rotation = ctx.ucs().angle;
    pv.mtext_attach = attach_; // the box shows the way the text will flow
    ctx.set_preview(std::move(pv));
    ctx.set_prompt("Specify opposite corner or [Height/Justify/Line spacing/Rotation/Style/Width/Columns]: ");
}

void MTextCommand::place(CommandContext& ctx, core::Vec2 other) {
    // The justification picks the point of the box the text hangs from. The box stands along
    // the axes of the UCS.
    const core::Ucs ucs = ctx.ucs();
    const core::Vec2 a = ucs.to_ucs(c1_);
    const core::Vec2 b = ucs.to_ucs(other);
    const double x0 = std::min(a.x, b.x);
    const double x1 = std::max(a.x, b.x);
    const double y0 = std::min(a.y, b.y);
    const double y1 = std::max(a.y, b.y);
    const auto hang = [&] {
        const int col = attach_ % 3;
        const int row = attach_ / 3;
        pos_ = ucs.to_world(
            {col == 0 ? x0 : col == 1 ? (x0 + x1) * 0.5 : x1, row == 0 ? y1 : row == 1 ? (y0 + y1) * 0.5 : y0});
    };
    hang();
    width_ = x1 - x0;
    state_ = State::Content;
    ctx.clear_preview();
    ctx.set_prompt(typed_ ? "MText: " : "Enter text: ");
    if (!typed_ && ctx.view()) {
        std::string content;
        int attach = attach_;
        const int result = ctx.view()->mtext_editor(pos_, content, height_, font_, attach);
        if (result == 1 && attach >= 0 && attach < 9 && attach != attach_) {
            attach_ = static_cast<std::uint8_t>(attach); // chosen in the editor: hung from the box drawn
            hang();
        }
        if (result == 0 || (result == 1 && content.empty())) {
            done_ = true;
        } else if (result == 1) {
            input(ctx, content);
        }
    }
}

void MTextCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Content: {
        if (typed_) {
            // -MTEXT: one line at a time; an empty line ends the text.
            if (!text.empty()) {
                lines_.push_back(text);
                ctx.set_prompt("MText: ");
                return;
            }
            if (lines_.empty()) {
                done_ = true;
                return;
            }
        }
        std::string content = text;
        if (typed_) {
            content.clear();
            for (std::size_t i = 0; i < lines_.size(); ++i) {
                content += (i > 0 ? "\n" : "") + lines_[i];
            }
        }
        // \P typed here is AutoCAD's paragraph break, as it is in a DXF's MTEXT. (Text with
        // other format codes keeps it: the formatted layout reads it there.)
        if (!core::text::has_mtext_codes(content)) {
            for (std::size_t at = content.find("\\P"); at != std::string::npos; at = content.find("\\P", at)) {
                content.replace(at, 2, "\n");
                ++at;
            }
        }
        core::MTextBlock b;
        b.pos = pos_;
        b.width = width_;
        b.height = height_;
        b.attach = attach_;
        b.rotation = rotation_ + ctx.ucs().angle;
        b.line_spacing = spacing_;
        if (columns_.columns != core::MTextBlock::Columns::None) {
            b.columns = columns_.columns;
            b.width = columns_.width;
            b.column_gutter = columns_.column_gutter;
            b.column_count = columns_.column_count;
            b.column_height = columns_.column_height;
        }
        core::AddMTextCommand m{b, content, ctx.group_id()};
        m.font = font_;
        ctx.submit(std::move(m));
        ctx.echo("MText placed.");
        ctx.clear_preview();
        done_ = true;
        return;
    }
    case State::First:
        if (const auto p = read_point(ctx, text)) {
            c1_ = *p;
            ctx.set_last_point(*p);
            corner_prompt(ctx);
        }
        return;
    case State::Second:
        if (u == "H" || u == "HEIGHT") {
            state_ = State::Height;
            ctx.set_prompt("Specify height <" + fmt4(height_) + ">: ");
            return;
        }
        if (u == "J" || u == "JUSTIFY") {
            static constexpr const char* kJ[] = {"TL", "TC", "TR", "ML", "MC", "MR", "BL", "BC", "BR"};
            state_ = State::Justify;
            ctx.set_prompt(std::string("Enter justification [TL/TC/TR/ML/MC/MR/BL/BC/BR] <") + kJ[attach_ % 9] + ">: ");
            return;
        }
        if (u == "L" || u == "LINE SPACING") {
            state_ = State::SpacingType;
            ctx.set_prompt("Enter line spacing type [At least/Exactly] <At least>: ");
            return;
        }
        if (u == "R" || u == "ROTATION") {
            state_ = State::Rotation;
            ctx.set_prompt("Specify rotation angle <" + fmt4(core::to_degrees(rotation_)) + ">: ");
            return;
        }
        if (u == "S" || u == "STYLE") {
            state_ = State::Style;
            ctx.set_prompt("Enter style name or [?] <" +
                           (ctx.current_text_style() < ctx.text_styles().size()
                                ? ctx.text_styles()[ctx.current_text_style()].name
                                : std::string("Standard")) +
                           ">: ");
            return;
        }
        if (u == "W" || u == "WIDTH") {
            state_ = State::Width;
            ctx.set_prompt("Specify width: ");
            return;
        }
        if (u == "C" || u == "COLUMNS") {
            state_ = State::Columns;
            ctx.set_prompt("Enter column type [Dynamic/Static/No columns] <Dynamic>: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            place(ctx, *p);
        }
        return;
    case State::Height:
    case State::Rotation:
    case State::Spacing:
    case State::Width: {
        if (t.empty() && state_ != State::Width) {
            corner_prompt(ctx);
            return;
        }
        std::string num = t;
        const bool times = state_ == State::Spacing && !num.empty() && (num.back() == 'x' || num.back() == 'X');
        if (times) {
            num.pop_back();
        }
        const std::optional<double> v = state_ == State::Width ? std::optional<double>{} : parse_number(num);
        if (state_ == State::Width) {
            // A width typed, or a point that gives it from the first corner.
            if (const std::optional<double> w = parse_number(t); w && *w >= 0.0) {
                place(ctx, c1_ + core::Vec2{*w, -height_});
                width_ = *w;
                pos_ = c1_; // the first corner is where the text hangs from
                return;
            }
            if (const auto p = read_point(ctx, text)) {
                place(ctx, core::Vec2{p->x, c1_.y - height_});
                pos_ = c1_;
            }
            return;
        }
        if (!v || (state_ != State::Rotation && *v <= 0.0)) {
            ctx.echo(state_ == State::Rotation ? "Requires an angle." : "Requires a positive value.");
            return;
        }
        if (state_ == State::Height) {
            height_ = *v;
        } else if (state_ == State::Rotation) {
            rotation_ = core::to_radians(*v);
        } else {
            spacing_ = times ? *v : *v / (height_ * 5.0 / 3.0); // a distance is a multiple of the single line
        }
        corner_prompt(ctx);
        return;
    }
    case State::Justify: {
        static constexpr const char* kJ[] = {"TL", "TC", "TR", "ML", "MC", "MR", "BL", "BC", "BR"};
        if (!t.empty()) {
            int hit = -1;
            for (int i = 0; i < 9; ++i) {
                hit = u == kJ[i] ? i : hit;
            }
            if (hit < 0) {
                ctx.echo("Enter TL, TC, TR, ML, MC, MR, BL, BC or BR.");
                return;
            }
            attach_ = static_cast<std::uint8_t>(hit);
        }
        corner_prompt(ctx);
        return;
    }
    case State::SpacingType:
        if (!t.empty() && u != "A" && u != "AT LEAST" && u != "E" && u != "EXACTLY") {
            ctx.echo("Enter At least or Exactly.");
            return;
        }
        if (u == "E" || u == "EXACTLY") {
            // Said, not taken silently: lines are spaced At least as far apart as asked.
            ctx.echo("Exactly is not available yet: the lines are spaced At least.");
        }
        state_ = State::Spacing;
        ctx.set_prompt("Enter line spacing factor or distance <" + fmt4(spacing_) + "x>: ");
        return;
    case State::Style: {
        const std::vector<core::TextStyle> styles = ctx.text_styles();
        if (t == "?") {
            std::string line = "Text styles:";
            for (const core::TextStyle& s : styles) {
                line += " " + s.name;
            }
            ctx.echo(line);
            return;
        }
        if (!t.empty()) {
            const auto it = std::find_if(styles.begin(), styles.end(), [&](const core::TextStyle& s) {
                return upper(s.name) == u;
            });
            if (it == styles.end()) {
                ctx.echo("Cannot find text style \"" + t + "\".");
                return;
            }
            font_ = it->font;
            if (it->height > 0.0) {
                height_ = it->height * (it->annotative ? ctx.paper_factor() : 1.0);
            }
        }
        corner_prompt(ctx);
        return;
    }
    case State::Columns:
        if (u == "N" || u == "NO COLUMNS") {
            columns_.columns = core::MTextBlock::Columns::None;
            corner_prompt(ctx);
            return;
        }
        if (!t.empty() && u != "D" && u != "DYNAMIC" && u != "S" && u != "STATIC") {
            ctx.echo("Enter Dynamic, Static or No columns.");
            return;
        }
        columns_.columns = u.empty() || u[0] == 'D' ? core::MTextBlock::Columns::Dynamic : core::MTextBlock::Columns::Static;
        columns_.width = columns_.width > 0.0 ? columns_.width : 30.0 * height_;
        columns_.column_gutter = columns_.column_gutter > 0.0 ? columns_.column_gutter : 5.0 * height_;
        columns_.column_count = std::max<std::uint16_t>(columns_.column_count, 2);
        columns_.column_height = columns_.column_height > 0.0 ? columns_.column_height : 50.0 * height_;
        state_ = State::ColumnWidth;
        ctx.set_prompt("Specify column width <" + fmt4(columns_.width) + ">: ");
        return;
    case State::ColumnWidth:
    case State::ColumnGutter:
    case State::ColumnCount:
    case State::ColumnHeight: {
        const std::optional<double> v = t.empty() ? std::optional<double>{} : parse_number(t);
        const bool gutter = state_ == State::ColumnGutter;
        const bool count = state_ == State::ColumnCount;
        if (!t.empty() && (!v || (gutter ? *v < 0.0 : *v <= 0.0) || (count && (*v < 1.0 || *v > 1000.0 || *v != std::floor(*v))))) {
            ctx.echo(count ? "Requires a whole number." : "Requires a positive value.");
            return;
        }
        const auto ask_height = [&] {
            state_ = State::ColumnHeight;
            ctx.set_prompt("Specify column height <" + fmt4(columns_.column_height) + ">: ");
        };
        if (state_ == State::ColumnWidth) {
            columns_.width = v.value_or(columns_.width);
            state_ = State::ColumnGutter;
            ctx.set_prompt("Specify gutter width <" + fmt4(columns_.column_gutter) + ">: ");
        } else if (gutter) {
            columns_.column_gutter = v.value_or(columns_.column_gutter);
            if (columns_.columns == core::MTextBlock::Columns::Static) {
                state_ = State::ColumnCount;
                ctx.set_prompt("Enter number of columns <" + std::to_string(columns_.column_count) + ">: ");
            } else {
                ask_height();
            }
        } else if (count) {
            columns_.column_count = static_cast<std::uint16_t>(v.value_or(columns_.column_count));
            ask_height();
        } else {
            columns_.column_height = v.value_or(columns_.column_height);
            corner_prompt(ctx);
        }
        return;
    }
    }
}

void MTextCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.clear_preview();
    done_ = true;
}

// ---------------------------------------------------------------------------
// QLEADER: arrow point -> leader vertices (Enter to finish) -> annotation text.
// ---------------------------------------------------------------------------
void QLeaderCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Specify first leader point, or [Settings] <Settings>: ");
}

void QLeaderCommand::after_points(CommandContext& ctx) {
    ctx.clear_preview();
    if (!s_.mtext) {
        finish(ctx); // annotation None: the leader alone
        return;
    }
    if (s_.prompt_width) {
        state_ = State::Width;
        ctx.set_prompt("Specify text width <" + fmt4(width_) + ">: ");
        return;
    }
    state_ = State::FirstLine;
    ctx.set_prompt("Enter first line of annotation text <Mtext>: ");
}

void QLeaderCommand::finish(CommandContext& ctx) {
    std::string content;
    for (std::size_t i = 0; i < lines_.size(); ++i) {
        content += (i == 0 ? "" : "\n") + lines_[i];
    }
    core::MTextBlock b;
    b.pos = verts_.back(); // the text at the last point
    b.height = current_dim_text_height(ctx);
    b.width = width_;
    // Text to the right of a leader coming from the left, to the left of one from the right
    // (Always left justify: to the right whichever way it comes).
    const bool leftward = verts_.size() >= 2 && verts_.back().x < verts_[verts_.size() - 2].x;
    b.attach = (leftward && !s_.left_justify) ? 2 : 0; // TR or TL
    core::AddMLeaderCommand m{verts_, ctx.current_dim_style(), b, content, ctx.group_id()};
    if (s_.arrow != 255) {
        m.overrides.arrow_type = s_.arrow;
        m.overrides.set(core::DimOverrides::kArrowType, true);
    }
    ctx.submit(std::move(m));
    ctx.echo("Leader placed.");
    done_ = true;
}

void QLeaderCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Arrow:
        if (t.empty() || u == "S" || u == "SETTINGS") {
            QLeaderSettings io = s_;
            const int r = ctx.view() != nullptr ? ctx.view()->qleader_settings_dialog(io) : -1;
            if (r == 1) {
                s_ = io;
            } else if (r < 0) {
                ctx.echo("Leader Settings need the drawing window.");
            }
            start(ctx);
            return;
        }
        break;
    case State::Vertices:
        if (t.empty()) {
            if (verts_.size() >= 2) {
                after_points(ctx);
            }
            return;
        }
        break;
    case State::Width: {
        if (!t.empty()) {
            double v = 0.0;
            if (parse_number(t, v) && v >= 0.0) {
                width_ = v;
            } else if (const auto p = read_point(ctx, text)) {
                width_ = core::distance(*p, verts_.back());
            } else {
                return;
            }
        }
        state_ = State::FirstLine;
        ctx.set_prompt("Enter first line of annotation text <Mtext>: ");
        return;
    }
    case State::FirstLine:
    case State::NextLine:
        if (text.empty()) {
            finish(ctx); // the lines typed so far (none: the leader alone)
            return;
        }
        lines_.push_back(text);
        state_ = State::NextLine;
        ctx.set_prompt("Enter next line of annotation text: ");
        return;
    }
    auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    // Angle constraints: the first and second segments held to multiples of the angle set.
    const std::size_t seg = verts_.size(); // 1: the first segment, 2: the second
    if (seg == 1 || seg == 2) {
        static constexpr double kStep[6] = {0.0, 180.0, 90.0, 45.0, 30.0, 15.0};
        const std::uint8_t c = seg == 1 ? s_.first_angle : s_.second_angle;
        if (c > 0 && c < 6) {
            const core::Vec2 d = *p - verts_.back();
            const double len = core::length(d);
            const double step = core::to_radians(kStep[c]);
            const double a = std::round(std::atan2(d.y, d.x) / step) * step;
            p = verts_.back() + core::Vec2{std::cos(a), std::sin(a)} * len;
        }
    }
    verts_.push_back(*p);
    ctx.set_last_point(*p);
    state_ = State::Vertices;
    if (s_.max_points > 0 && static_cast<int>(verts_.size()) >= s_.max_points) {
        after_points(ctx); // as many points as the settings take
        return;
    }
    ctx.set_preview(PreviewSpec{PreviewKind::Polyline, verts_});
    ctx.set_prompt("Specify next point: ");
}

void QLeaderCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.clear_preview();
    done_ = true;
}

// ---------------------------------------------------------------------------
// TEXTEDIT / DDEDIT: pick a text entity, then type its new content.
// ---------------------------------------------------------------------------
void TextEditCommand::prompt_pick(CommandContext& ctx) {
    state_ = State::Pick;
    ctx.set_prompt("Select an annotation object or [Undo/Mode]: ");
}

void TextEditCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.echo(std::string("Current settings: Edit mode = ") + (s_single_ ? "Single" : "Multiple"));
    prompt_pick(ctx);
}

void TextEditCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Content:
        // The engine says "Text edited." or why not (no editable text there).
        ctx.submit(core::EditTextContentCommand{at_, radius_, text, ctx.group_id()});
        ++edits_;
        if (s_single_) {
            done_ = true;
            return;
        }
        (void)ctx.new_group(); // every edit its own undo step
        prompt_pick(ctx);
        return;
    case State::Mode:
        if (u == "S" || u == "SINGLE") {
            s_single_ = true;
        } else if (u == "M" || u == "MULTIPLE") {
            s_single_ = false;
        } else if (!t.empty()) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        prompt_pick(ctx);
        return;
    case State::Pick:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "U" || u == "UNDO") {
            if (edits_ == 0) {
                ctx.echo("Nothing to undo.");
                return;
            }
            ctx.submit(core::UndoLastGroupCommand{ctx.command_group()});
            --edits_;
            return;
        }
        if (u == "M" || u == "MODE") {
            state_ = State::Mode;
            ctx.set_prompt(std::string("Enter a text edit mode option [Single/Multiple] <") +
                           (s_single_ ? "Single" : "Multiple") + ">: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            at_ = *p;
            radius_ = ctx.pick_radius();
            state_ = State::Content;
            ctx.set_prompt("Enter new text: ");
        }
        return;
    }
}

void TextEditModeCommand::start(CommandContext& ctx) {
    ctx.set_prompt(std::string("Enter new value for TEXTEDITMODE <") + (TextEditCommand::s_single_ ? "1" : "0") +
                   ">: ");
}

void TextEditModeCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!t.empty()) {
        if (t != "0" && t != "1") {
            ctx.echo("Requires 0 or 1.");
            return;
        }
        TextEditCommand::s_single_ = t == "1";
    }
    done_ = true;
}

void TextEditModeCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void TextEditCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// PROPERTIES (PR): toggle the Properties palette via the view, then finish.
// ---------------------------------------------------------------------------
void PropertiesCommand::start(CommandContext& ctx) {
    if (ViewControl* v = ctx.view(); v != nullptr) {
        v->open_properties();
    }
    ctx.echo("Properties palette toggled.");
    done_ = true;
}

void DwgInCommand::start(CommandContext& ctx) {
    if (ViewControl* v = ctx.view(); v != nullptr) {
        v->import_dwg();
    }
    done_ = true;
}

void DwgOutCommand::start(CommandContext& ctx) {
    if (ViewControl* v = ctx.view(); v != nullptr) {
        v->export_dwg();
    }
    done_ = true;
}

void PlotCommand::start(CommandContext& ctx) {
    if (ViewControl* v = ctx.view(); v != nullptr) {
        v->plot_dialog();
    }
    done_ = true;
}

void OptionsCommand::start(CommandContext& ctx) {
    if (ViewControl* v = ctx.view(); v != nullptr) {
        v->options_dialog();
    }
    done_ = true;
}

// ---------------------------------------------------------------------------
// LTSCALE: prompt for the global linetype scale factor, then apply it.
// ---------------------------------------------------------------------------
void LtscaleCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter new linetype scale factor <" + core::units::format_length(ctx.ltscale(), ctx.units()) + ">: ");
}

void LtscaleCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (t.empty()) {
        done_ = true; // Enter keeps the current value
        return;
    }
    double scale = 0.0;
    if (!parse_number(t, scale)) {
        ctx.echo("Requires a numeric scale.");
        return;
    }
    if (!(scale > 0.0)) {
        ctx.echo("Value must be positive.");
        return;
    }
    ctx.submit(core::SetLtscaleCommand{scale});
    ctx.echo("Regenerating model.");
    done_ = true;
}

void LtscaleCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// -GROUP / GROUPEDIT (issue #53)
// ---------------------------------------------------------------------------
void DashGroupCommand::prompt_option(CommandContext& ctx) {
    state_ = State::Option;
    ctx.set_prompt("Enter a group option [?/Order/Add/Remove/Explode/REName/Selectable/Create] <Create>: ");
}

void DashGroupCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    prompt_option(ctx);
}

void DashGroupCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void DashGroupCommand::finish_select(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        ctx.echo("Nothing selected.");
        done_ = true;
        return;
    }
    if (op_ == 'C') {
        ctx.submit(core::CreateGroupCommand{name_, text_});
    } else {
        core::GroupEditCommand cmd;
        cmd.name = name_;
        cmd.op = op_ == 'A' ? 0 : 1;
        ctx.submit(cmd);
    }
    done_ = true;
}

void DashGroupCommand::selection_gesture(CommandContext& ctx) {
    if (state_ == State::Select && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish_select(ctx);
    }
}

namespace {
/// Whether the named group is selectable now (a group is, until it is known not to be).
bool group_selectable(CommandContext& ctx, const std::string& name) {
    return ctx.view() == nullptr || ctx.view()->group_selectable(name).value_or(true);
}
} // namespace

void DashGroupCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    double v = 0.0;
    switch (state_) {
    case State::Option:
        if (u == "?") {
            ctx.submit(core::ListGroupsCommand{});
            prompt_option(ctx);
            return;
        }
        if (u.empty() || u == "C" || u == "CREATE") {
            op_ = 'C';
            state_ = State::Name;
            ctx.set_prompt("Enter a group name or [?]: ");
            return;
        }
        if (u == "O" || u == "ORDER" || u == "A" || u == "ADD" || u == "R" || u == "REMOVE" || u == "E" ||
            u == "EXPLODE" || u == "RE" || u == "REN" || u == "RENAME" || u == "S" || u == "SELECTABLE") {
            op_ = u[0] == 'R' && u.size() >= 2 && u[1] == 'E' ? 'N' : u[0];
            state_ = State::Name;
            ctx.set_prompt("Enter a group name or [?]: ");
            return;
        }
        ctx.echo("Enter ?, Order, Add, Remove, Explode, REName, Selectable or Create.");
        return;
    case State::Name:
        if (u == "?") {
            ctx.submit(core::ListGroupsCommand{});
            return;
        }
        if (t.empty() && op_ != 'C') {
            ctx.echo("A group name is needed.");
            return;
        }
        name_ = t;
        switch (op_) {
        case 'C':
            state_ = State::Description;
            ctx.set_prompt("Enter a group description: ");
            return;
        case 'A':
        case 'R':
            state_ = State::Select;
            select_.begin(ctx, op_ == 'A' ? "Select objects to add to group: " : "Select objects to remove from group: ");
            return;
        case 'E': {
            core::GroupEditCommand cmd;
            cmd.name = name_;
            cmd.op = 6;
            ctx.submit(cmd);
            done_ = true;
            return;
        }
        case 'N':
            state_ = State::NewName;
            ctx.set_prompt("Enter a new name for the group: ");
            return;
        case 'S':
            state_ = State::Selectable;
            ctx.set_prompt(group_selectable(ctx, name_)
                               ? "This group is selectable. Do you want to change it? [Yes/No] <N>: "
                               : "This group is not selectable. Do you want to change it? [Yes/No] <N>: ");
            return;
        case 'O':
            state_ = State::From;
            ctx.set_prompt("Enter object position number to reorder (0 is first): ");
            return;
        default:
            done_ = true;
            return;
        }
    case State::Description:
        text_ = t;
        state_ = State::Select;
        select_.begin(ctx);
        return;
    case State::NewName: {
        core::GroupEditCommand cmd;
        cmd.name = name_;
        cmd.op = 2;
        cmd.text = t;
        ctx.submit(cmd);
        done_ = true;
        return;
    }
    case State::Selectable: {
        core::GroupEditCommand cmd;
        cmd.name = name_;
        cmd.op = 4;
        const bool now = group_selectable(ctx, name_);
        cmd.flag = (u == "Y" || u == "YES") ? !now : now; // "change it" flips the state
        if (cmd.flag != now) {
            ctx.submit(cmd);
        }
        done_ = true;
        return;
    }
    case State::From:
        if (!parse_number(t, v) || v < 0.0) {
            ctx.echo("Enter a position number.");
            return;
        }
        from_ = static_cast<int>(v);
        state_ = State::To;
        ctx.set_prompt("Enter new position number for the object: ");
        return;
    case State::To: {
        if (!parse_number(t, v) || v < 0.0) {
            ctx.echo("Enter a position number.");
            return;
        }
        core::GroupEditCommand cmd;
        cmd.name = name_;
        cmd.op = 5;
        cmd.from = from_;
        cmd.to = static_cast<int>(v);
        ctx.submit(cmd);
        done_ = true;
        return;
    }
    case State::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            finish_select(ctx);
        }
        return;
    }
}

void GroupEditCommand::prompt_option(CommandContext& ctx) {
    state_ = State::Option;
    ctx.set_prompt("Enter an option [Add objects/Remove objects/REName]: ");
}

void GroupEditCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    cmd_ = core::GroupEditCommand{};
    state_ = State::Pick;
    ctx.set_prompt("Select group or [Name]: ");
}

void GroupEditCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void GroupEditCommand::selection_gesture(CommandContext& ctx) {
    if (state_ == State::Select && select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        input(ctx, "");
    }
}

void GroupEditCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Pick:
        if (u == "N" || u == "NAME") {
            state_ = State::Name;
            ctx.set_prompt("Enter group name or [?]: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            cmd_.by_pick = true;
            cmd_.pick = *p;
            cmd_.pick_radius = ctx.pick_radius();
            prompt_option(ctx);
        }
        return;
    case State::Name:
        if (u == "?") {
            ctx.submit(core::ListGroupsCommand{});
            return;
        }
        if (t.empty()) {
            ctx.echo("A group name is needed.");
            return;
        }
        cmd_.by_pick = false;
        cmd_.name = t;
        prompt_option(ctx);
        return;
    case State::Option:
        if (u == "A" || u == "ADD" || u == "ADD OBJECTS") {
            cmd_.op = 0;
            state_ = State::Select;
            select_.begin(ctx, "Select objects to add to group: ");
        } else if (u == "R" || u == "REMOVE" || u == "REMOVE OBJECTS") {
            cmd_.op = 1;
            state_ = State::Select;
            select_.begin(ctx, "Select objects to remove from group: ");
        } else if (u == "RE" || u == "RENAME") {
            cmd_.op = 2;
            state_ = State::NewName;
            ctx.set_prompt("Enter a new name for the group: ");
        } else {
            ctx.echo("Enter Add objects, Remove objects or REName.");
        }
        return;
    case State::NewName:
        cmd_.text = t;
        ctx.submit(cmd_);
        done_ = true;
        return;
    case State::Select:
        if (select_.active() && select_.input(ctx, text) == SelectObjectsPhase::Result::Continue) {
            return;
        }
        if (!ctx.has_selection()) {
            ctx.echo("Nothing selected.");
            done_ = true;
            return;
        }
        ctx.submit(cmd_);
        done_ = true;
        return;
    }
}

// ---------------------------------------------------------------------------
// SELECT / SELECTSIMILAR / QSELECT / FILTER / ISOLATEOBJECTS and the selection
// system variables (issue #46)
// ---------------------------------------------------------------------------
void SelectCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    select_.begin(ctx);
}

void SelectCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        done_ = true; // the set stays selected for the next command
    }
}

void SelectCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        done_ = true;
    }
}

void SelectCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void SelectSimilarCommand::finish(CommandContext& ctx) {
    if (ctx.has_selection()) {
        ctx.submit(core::SelectSimilarCommand{s_mode_});
    }
    done_ = true;
}

void SelectSimilarCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.has_selection()) {
        finish(ctx);
        return;
    }
    selecting_ = true;
    select_.begin(ctx);
}

void SelectSimilarCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void SelectSimilarCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void SelectSimilarCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

int selectsimilarmode() noexcept { return static_cast<int>(SelectSimilarCommand::s_mode_); }
void set_selectsimilarmode(int mode) noexcept { SelectSimilarCommand::s_mode_ = static_cast<std::uint32_t>(mode); }
int dimassoc_value() noexcept { return DimAssocUiCommand::s_value_; }
void set_dimassoc_value(int value) noexcept { DimAssocUiCommand::s_value_ = value; }

void SelectSimilarModeCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter new value for SELECTSIMILARMODE <" + std::to_string(SelectSimilarCommand::s_mode_) + ">: ");
}

void SelectSimilarModeCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!t.empty()) {
        double v = 0.0;
        if (!parse_number(t, v) || v < 0.0 || v > 255.0 || v != std::floor(v) ||
            (static_cast<std::uint32_t>(v) & 32U) != 0) {
            ctx.echo("Enter a bit sum from 0 to 255 without 32 (1 colour, 2 layer, 4 linetype, "
                     "8 linetype scale, 16 lineweight, 64 object style, 128 name)."); // there are no plot styles
            return;
        }
        SelectSimilarCommand::s_mode_ = static_cast<std::uint32_t>(v);
    }
    done_ = true;
}

void SelectSimilarModeCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void QSelectCommand::start(CommandContext& ctx) {
    if (ctx.view() == nullptr || !ctx.view()->quick_select_dialog(filter_)) {
        ctx.echo(std::string(filter_ ? "FILTER" : "QSELECT") + " needs the Quick Select dialog, which is not available here.");
    }
    done_ = true;
}

void IsolateCommand::finish(CommandContext& ctx) {
    if (mode_ == 2 || ctx.has_selection()) {
        ctx.submit(core::IsolateObjectsCommand{mode_});
    }
    done_ = true;
}

void IsolateCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (mode_ == 2 || ctx.has_selection()) {
        finish(ctx);
        return;
    }
    selecting_ = true;
    select_.begin(ctx);
}

void IsolateCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void IsolateCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void IsolateCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void SelectionSettingCommand::start(CommandContext& ctx) {
    const int cur = ctx.view() != nullptr ? ctx.view()->selection_setting(var_) : 0;
    ctx.set_prompt("Enter new value for " + var_ + " <" + std::to_string(cur) + ">: ");
}

void SelectionSettingCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!t.empty()) {
        double v = 0.0;
        if (!parse_number(t, v) || v != std::floor(v)) {
            ctx.echo("Requires an integer value.");
            return;
        }
        if (ctx.view() == nullptr || !ctx.view()->set_selection_setting(var_, static_cast<int>(v))) {
            ctx.echo(var_ == "SELECTIONCYCLING" ? std::string("Requires 0 (off) or 2 (on).")
                     : var_ == "GRIPS" || var_ == "PICKAUTO" ? "Requires 0 or 1."
                                                             : "Value out of range for " + var_ + ".");
            return;
        }
    }
    done_ = true;
}

void SelectionSettingCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void AnnotationScaleCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter new value for CANNOSCALE <\"" + ctx.annotation_scale() + "\">: ");
}

void AnnotationScaleCommand::input(CommandContext& ctx, const std::string& text) {
    std::string t = trimmed(text);
    if (t.size() > 1 && t.front() == '"' && t.back() == '"' && t.find('=') == std::string::npos) {
        t = t.substr(1, t.size() - 2);
    }
    if (t.empty()) {
        done_ = true;
        return;
    }
    const std::optional<core::AnnotationScale> scale = core::parse_annotation_scale(t);
    if (!scale) {
        ctx.echo("Enter a scale such as 1:50, 2:1 or 1/4\"=1'-0\".");
        return;
    }
    ctx.submit(core::SetAnnotationScaleCommand{scale->name, scale->factor, ctx.group_id(), {}, 1.0});
    done_ = true;
}

void AnnotationScaleCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void LtscaleVarCommand::start(CommandContext& ctx) {
    std::string cur;
    if (var_ == "CELTSCALE") {
        cur = core::units::format_length(ctx.current_celtscale(), ctx.units());
    } else if (var_ == "PSLTSCALE") {
        cur = ctx.psltscale() ? "1" : "0";
    } else {
        cur = ctx.msltscale() ? "1" : "0";
    }
    ctx.set_prompt("Enter new value for " + var_ + " <" + cur + ">: ");
}

void LtscaleVarCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (t.empty()) {
        done_ = true;
        return;
    }
    double v = 0.0;
    if (!parse_number(t, v)) {
        ctx.echo("Requires a numeric value.");
        return;
    }
    if (var_ == "CELTSCALE") {
        if (!(v > 0.0)) {
            ctx.echo("Value must be positive.");
            return;
        }
        ctx.submit(core::SetCeltscaleCommand{v});
    } else if (v != 0.0 && v != 1.0) {
        ctx.echo("Enter 0 or 1.");
        return;
    } else if (var_ == "PSLTSCALE") {
        ctx.submit(core::SetLtscaleModesCommand{v != 0.0, ctx.msltscale()});
        ctx.echo("Regenerating model.");
    } else {
        ctx.submit(core::SetLtscaleModesCommand{ctx.psltscale(), v != 0.0});
    }
    done_ = true;
}

void LtscaleVarCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// DIMSTYLE / -DIMSTYLE, and the dimension variables.
// ---------------------------------------------------------------------------
namespace {
std::string dim_value_text(std::string_view var, double v) {
    const std::string u = upper(std::string(var));
    if (u == "DIMTXT" || u == "DIMASZ" || u == "DIMEXO" || u == "DIMEXE" || u == "DIMRND" || u == "DIMLFAC" ||
        u == "DIMALTF" || u == "DIMALTRND" || u == "DIMTFAC") {
        return fmt4(v);
    }
    if (u == "DIMDSEP") {
        return std::string(1, v == 44.0 ? ',' : '.');
    }
    if (u == "DIMCLRD" || u == "DIMCLRE" || u == "DIMCLRT") {
        return v >= 256.0 ? std::string("BYLAYER") : (v < 0.0 ? std::string("(true colour)") : std::to_string(static_cast<int>(v)));
    }
    return std::to_string(static_cast<int>(v));
}
void dim_styles_list(CommandContext& ctx) {
    const std::vector<core::DimStyle> styles = ctx.dim_styles();
    std::string line = "Named dimension styles:";
    if (styles.empty()) {
        line += " Standard";
    }
    for (const core::DimStyle& st : styles) {
        line += " " + st.name;
    }
    ctx.echo(line);
}
const char* dim_var_meaning(std::string_view var) {
    const std::string u = upper(std::string(var));
    if (u == "DIMTXT") return "Text height";
    if (u == "DIMASZ") return "Arrow size";
    if (u == "DIMBLK") return "Arrowhead: 0 filled, 1 tick, 2 open, 3 dot";
    if (u == "DIMDEC") return "Decimal places";
    if (u == "DIMDSEP") return "Decimal separator";
    if (u == "DIMZIN") return "Zero suppression: 4 leading, 8 trailing";
    if (u == "DIMEXO") return "Extension line offset";
    if (u == "DIMEXE") return "Extension beyond the dimension line";
    if (u == "DIMTAD") return "Text above the dimension line (0 centred)";
    if (u == "DIMATFIT") return "Text fit: 0 automatic, 1 inside, 2 outside";
    if (u == "DIMJUST") return "Text along the line: 0 centred, 1 at ext line 1, 2 at ext line 2, 3 over 1, 4 over 2";
    if (u == "DIMTXTDIRECTION") return "Text reading direction: 0 left to right, 1 right to left";
    if (u == "DIMTFAC") return "Tolerance text height over the dimension text's";
    if (u == "DIMTMOVE") return "Moved text: 0 with its dimension line, 1 with a leader, 2 alone";
    if (u == "DIMLWD") return "Dimension lineweight (1/100 mm)";
    if (u == "DIMCLRD") return "Dimension line and arrowhead colour (ACI, 256 BYLAYER)";
    if (u == "DIMCLRE") return "Extension line colour";
    if (u == "DIMLUNIT") return "Linear units: 1 scientific, 2 decimal, 3 engineering, 4 architectural, 5 fractional";
    if (u == "DIMFRAC") return "Fractions: 0 horizontal, 1 diagonal, 2 not stacked";
    if (u == "DIMRND") return "Rounding of lengths (0 none)";
    if (u == "DIMLFAC") return "Measurement scale factor";
    if (u == "DIMAUNIT") return "Angles: 0 degrees, 1 deg/min/sec, 2 grads, 3 radians";
    if (u == "DIMADEC") return "Angular decimal places (-1 as DIMDEC)";
    if (u == "DIMALT") return "Alternate units shown";
    if (u == "DIMALTU") return "Alternate units format";
    if (u == "DIMALTD") return "Alternate units decimal places";
    if (u == "DIMALTF") return "Alternate units multiplier";
    if (u == "DIMALTRND") return "Rounding of alternate units";
    return "Text colour";
}
} // namespace

void DimStyleCommand::option_prompt(CommandContext& ctx) {
    state_ = State::Option;
    ctx.set_prompt("Enter a dimension style option [Save/Restore/STatus/?] <Restore>: ");
}

void DimStyleCommand::start(CommandContext& ctx) {
    if (dialog_ && ctx.view() != nullptr && ctx.view()->dimstyle_dialog()) {
        done_ = true; // the Dimension Style Manager does the rest
        return;
    }
    ctx.echo("Current dimension style: " + current_dim_style_of(ctx).name);
    option_prompt(ctx);
}

void DimStyleCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void DimStyleCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    const std::vector<core::DimStyle> styles = ctx.dim_styles();
    const auto exists = [&](const std::string& name) {
        for (const core::DimStyle& st : styles) {
            if (st.name == name) {
                return true;
            }
        }
        return name == "Standard";
    };
    switch (state_) {
    case State::Option:
        if (u == "?") {
            dim_styles_list(ctx);
            option_prompt(ctx);
            return;
        }
        if (u.empty() || u == "R" || u == "RESTORE") {
            state_ = State::Restore;
            ctx.set_prompt("Enter a dimension style name or [?] <" + current_dim_style_of(ctx).name + ">: ");
            return;
        }
        if (u == "S" || u == "SAVE") {
            state_ = State::Save;
            ctx.set_prompt("Enter name for new dimension style or [?]: ");
            return;
        }
        if (u == "ST" || u == "STATUS") {
            const core::DimStyle cur = current_dim_style_of(ctx);
            ctx.echo("DIMSTYLE  " + cur.name + "  Current dimension style");
            for (const char* var : core::kDimVars) {
                if (const std::optional<double> v = core::dim_var_value(cur, var)) {
                    std::string row = var;
                    row.resize(std::max<std::size_t>(10, row.size() + 1), ' ');
                    std::string val = dim_value_text(var, *v);
                    val.resize(std::max<std::size_t>(10, val.size() + 1), ' ');
                    ctx.echo(row + val + dim_var_meaning(var));
                }
            }
            done_ = true;
            return;
        }
        ctx.echo("Enter Save, Restore, STatus or ?.");
        option_prompt(ctx);
        return;
    case State::Restore:
        if (u == "?") {
            dim_styles_list(ctx);
            return;
        }
        if (t.empty()) {
            done_ = true; // the current style stays
            return;
        }
        if (!exists(t)) {
            ctx.echo("Dimension style \"" + t + "\" not found.");
            return;
        }
        ctx.submit(core::SetCurrentDimStyleCommand{t, false});
        done_ = true;
        return;
    case State::Save:
        if (u == "?") {
            dim_styles_list(ctx);
            return;
        }
        if (t.empty()) {
            ctx.echo("Enter a name for the new dimension style.");
            return;
        }
        // The names the Dimension Style Manager takes, with the same message.
        if (const std::size_t bad = t.find_first_of("<>/\\\":;?*|,=`"); bad != std::string::npos) {
            ctx.echo("A style name cannot contain " + std::string(1, t[bad]));
            return;
        }
        if (exists(t)) {
            save_name_ = t;
            state_ = State::Redefine;
            ctx.set_prompt("That name is already in use, redefine it? [Yes/No] <N>: ");
            return;
        }
        ctx.submit(core::SetCurrentDimStyleCommand{t, true});
        done_ = true;
        return;
    case State::Redefine:
        if (u == "Y" || u == "YES") {
            ctx.submit(core::SetCurrentDimStyleCommand{save_name_, true});
        } else {
            ctx.echo("Dimension style \"" + save_name_ + "\" left as it was.");
        }
        done_ = true;
        return;
    }
}

void DimVarCommand::start(CommandContext& ctx) {
    const core::DimStyle cur = current_dim_style_of(ctx);
    const std::optional<double> v = core::dim_var_value(cur, var_);
    ctx.set_prompt("Enter new value for " + var_ + " <" + (v ? dim_value_text(var_, *v) : std::string()) + ">: ");
}

void DimVarCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void DimVarCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    if (t.empty()) {
        done_ = true; // the value stays
        return;
    }
    double v = 0.0;
    if (var_ == "DIMDSEP" && t.size() == 1 && (t[0] == '.' || t[0] == ',')) {
        v = t[0] == ',' ? 44.0 : 46.0;
    } else if ((var_ == "DIMCLRD" || var_ == "DIMCLRE" || var_ == "DIMCLRT") && (u == "BYLAYER" || u == "BYBLOCK")) {
        v = 256.0;
    } else if (const std::optional<double> n = parse_number(t)) {
        v = *n;
    } else {
        ctx.echo("Enter a number.");
        return;
    }
    core::DimStyle probe = current_dim_style_of(ctx);
    if (!core::apply_dim_var(probe, var_, v)) {
        ctx.echo(std::string(dim_var_meaning(var_)) + ": that value is out of range.");
        return;
    }
    ctx.submit(core::SetDimVarCommand{var_, v});
    done_ = true;
}


// ---------------------------------------------------------------------------
// Dimension editing (issue #60): DIMEDIT / DIMTEDIT / DIMSPACE / DIMCENTER / DIMOVERRIDE
// ---------------------------------------------------------------------------
void DimEditTextCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter type of dimension editing [Home/New/Rotate/Oblique] <Home>: ");
}

void DimEditTextCommand::to_select(CommandContext& ctx) {
    state_ = State::Select;
    if (ctx.has_selection()) {
        finish(ctx);
        return;
    }
    select_.begin(ctx);
}

void DimEditTextCommand::finish(CommandContext& ctx) {
    if (ctx.has_selection()) {
        edit_.group = ctx.group_id();
        ctx.submit(edit_);
    }
    done_ = true;
}

void DimEditTextCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void DimEditTextCommand::input(CommandContext& ctx, const std::string& text) {
    using Op = core::DimEditCommand::Op;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Type:
        if (t.empty() || u == "H" || u == "HOME") {
            edit_.op = Op::Home;
            to_select(ctx);
        } else if (u == "N" || u == "NEW") {
            edit_.op = Op::New;
            state_ = State::Text;
            ctx.set_prompt("Enter dimension text (<> for the measurement) <<>>: ");
        } else if (u == "R" || u == "ROTATE") {
            edit_.op = Op::Rotate;
            state_ = State::Angle;
            ctx.set_prompt("Specify angle for dimension text: ");
        } else if (u == "O" || u == "OBLIQUE") {
            edit_.op = Op::Oblique;
            state_ = State::Angle;
            ctx.set_prompt("Enter obliquing angle (press ENTER for none): ");
        } else {
            ctx.echo("Invalid option keyword.");
            start(ctx);
        }
        return;
    case State::Text:
        edit_.text = t == "<>" ? std::string() : t;
        to_select(ctx);
        return;
    case State::Angle:
        if (const std::optional<double> a = read_dim_text_angle(ctx, text)) {
            edit_.angle = *a;
            to_select(ctx);
        }
        return;
    case State::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            finish(ctx);
        }
        return;
    }
}

void DimEditTextCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void DimTextEditCommand::start(CommandContext& ctx) { ctx.set_prompt("Select dimension: "); }

void DimTextEditCommand::submit(CommandContext& ctx, core::DimEditCommand::Op op) {
    core::DimEditCommand c;
    c.op = op;
    c.pick = pick_;
    c.radius = radius_;
    c.group = ctx.group_id();
    ctx.submit(c);
    done_ = true;
}

void DimTextEditCommand::input(CommandContext& ctx, const std::string& text) {
    using Op = core::DimEditCommand::Op;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Pick: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (ctx.input_is_pick() && ctx.hovered_kind() != core::EntityKind::Dimension) {
            ctx.echo("Select a dimension.");
            return;
        }
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        pick_ = *p;
        radius_ = ctx.pick_radius();
        state_ = State::Where;
        ctx.set_prompt("Specify new location for dimension text or [Left/Right/Center/Home/Angle]: ");
        return;
    }
    case State::Where:
        if (u == "L" || u == "LEFT") {
            submit(ctx, Op::Left);
        } else if (u == "R" || u == "RIGHT") {
            submit(ctx, Op::Right);
        } else if (u == "C" || u == "CENTER") {
            submit(ctx, Op::Center);
        } else if (u == "H" || u == "HOME") {
            submit(ctx, Op::Home);
        } else if (u == "A" || u == "ANGLE") {
            state_ = State::Angle;
            ctx.set_prompt("Specify angle for dimension text: ");
        } else if (t.empty()) {
            done_ = true;
        } else if (const auto p = read_point(ctx, text)) {
            core::DimEditCommand c;
            c.op = Op::Move;
            c.pick = pick_;
            c.radius = radius_;
            c.to = *p;
            c.group = ctx.group_id();
            ctx.submit(c);
            done_ = true;
        }
        return;
    case State::Angle:
        if (const std::optional<double> a = read_dim_text_angle(ctx, text)) {
            core::DimEditCommand c;
            c.op = Op::Rotate;
            c.angle = *a;
            c.pick = pick_;
            c.radius = radius_;
            c.group = ctx.group_id();
            ctx.submit(c);
            done_ = true;
        }
        return;
    }
}

void DimTextEditCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void DimSpaceCommand::start(CommandContext& ctx) { ctx.set_prompt("Select base dimension: "); }

void DimSpaceCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        state_ = State::Value;
        ctx.set_prompt("Enter value or [Auto] <Auto>: ");
    }
}

void DimSpaceCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Base: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (ctx.input_is_pick() && ctx.hovered_kind() != core::EntityKind::Dimension) {
            ctx.echo("Select a dimension.");
            return;
        }
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        base_ = *p;
        radius_ = ctx.pick_radius();
        state_ = State::Select;
        ctx.submit(core::ClearSelectionCommand{});
        select_.begin(ctx, "Select dimensions to space: ");
        return;
    }
    case State::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            state_ = State::Value;
            ctx.set_prompt("Enter value or [Auto] <Auto>: ");
        }
        return;
    case State::Value: {
        double offset = -1.0; // Auto
        if (!t.empty() && u != "A" && u != "AUTO") {
            const std::optional<double> v = parse_number(t);
            if (!v || *v < 0.0) {
                ctx.echo("Requires a distance of 0 or more, or Auto.");
                return;
            }
            offset = *v;
        }
        if (ctx.has_selection()) {
            core::DimArrangeCommand c;
            c.op = offset == 0.0 ? core::DimArrangeCommand::Op::Align : core::DimArrangeCommand::Op::DistributeOffset;
            c.base_pick = base_;
            c.radius = radius_;
            c.offset = offset;
            c.group = ctx.group_id();
            ctx.submit(c);
        }
        done_ = true;
        return;
    }
    }
}

void DimSpaceCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void DimCenterCommand::start(CommandContext& ctx) {
    ctx.set_prompt(s_lines_ ? "Select arc or circle or [Lines] <with center lines>: "
                            : "Select arc or circle or [Lines] <mark only>: ");
}

void DimCenterCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    if (t.empty()) {
        done_ = true;
        return;
    }
    if (u == "L" || u == "LINES") {
        s_lines_ = !s_lines_;
        ctx.echo(s_lines_ ? "Center lines on." : "Center lines off.");
        start(ctx);
        return;
    }
    if (ctx.input_is_pick() && ctx.hovered_kind() != core::EntityKind::Circle &&
        ctx.hovered_kind() != core::EntityKind::Arc) {
        ctx.echo("Select an arc or a circle.");
        return;
    }
    if (const auto p = read_point(ctx, text)) {
        core::AddCenterMarkCommand c;
        c.pick = *p;
        c.radius = ctx.pick_radius();
        c.lines = s_lines_;
        c.group = ctx.group_id();
        ctx.submit(c);
        done_ = true;
    }
}

void DimCenterCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void DimOverrideCommand::start(CommandContext& ctx) { prompt(ctx); }

void DimOverrideCommand::prompt(CommandContext& ctx) {
    state_ = State::Name;
    ctx.set_prompt(set_.vars.empty() ? "Enter dimension variable name to override or [Clear overrides]: "
                                     : "Enter dimension variable name to override: ");
}

void DimOverrideCommand::to_select(CommandContext& ctx) {
    state_ = State::Select;
    if (ctx.has_selection()) {
        finish(ctx);
        return;
    }
    select_.begin(ctx);
}

void DimOverrideCommand::finish(CommandContext& ctx) {
    if (ctx.has_selection()) {
        set_.group = ctx.group_id();
        ctx.submit(set_);
    }
    done_ = true;
}

void DimOverrideCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void DimOverrideCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Name: {
        if (t.empty()) {
            if (set_.vars.empty()) {
                done_ = true;
            } else {
                to_select(ctx);
            }
            return;
        }
        if (set_.vars.empty() && (u == "C" || u == "CLEAR")) {
            set_.clear = true;
            to_select(ctx);
            return;
        }
        const auto is = [&](const auto& names) {
            return std::any_of(std::begin(names), std::end(names), [&](const char* n) { return u == n; });
        };
        if (is(core::kDimOverrideVars)) {
            var_ = u;
            const std::optional<double> v = core::dim_var_value(current_dim_style_of(ctx), var_);
            state_ = State::Value;
            ctx.set_prompt("Enter new value for dimension variable <" + (v ? dim_value_text(var_, *v) : std::string()) +
                           ">: ");
        } else if (is(core::kDimVars)) {
            ctx.echo(u + " is a style setting; a dimension cannot have its own.");
            prompt(ctx);
        } else {
            ctx.echo("Unknown dimension variable.");
            prompt(ctx);
        }
        return;
    }
    case State::Value: {
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            core::DimOverrides probe;
            if (!v || !core::apply_dim_override(probe, var_, *v)) {
                ctx.echo(std::string(dim_var_meaning(var_)) + ": that value is out of range" +
                         (var_.starts_with("DIMCLR") ? " (an ACI colour, 1 to 255)." : "."));
                return;
            }
            set_.vars.emplace_back(var_, *v);
        }
        prompt(ctx);
        return;
    }
    case State::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            finish(ctx);
        }
        return;
    }
}

void DimOverrideCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}


// ---------------------------------------------------------------------------
// Modify and draw tools (issues #45, #55): REVERSE / OVERKILL / COPYTOLAYER / LAYMCH /
// CHPROP / BLEND / REDO / MREDO / TRACE / SOLID / CENTERMARK / CENTERLINE / BOUNDARY
// ---------------------------------------------------------------------------
void SelectThenCommand::start(CommandContext& ctx) {
    if (ctx.has_selection()) {
        selected(ctx);
        return;
    }
    select_.begin(ctx);
}

void SelectThenCommand::selected(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    if (tool_ == Tool::Reverse) {
        ctx.submit(core::ReverseSelectionCommand{ctx.group_id()});
        done_ = true;
        return;
    }
    state_ = State::Option;
    option_prompt(ctx);
}

void SelectThenCommand::option_prompt(CommandContext& ctx) {
    char buf[160];
    std::snprintf(buf, sizeof(buf), "Current settings: Tolerance=%.6g, Combine partial overlap=%s, Combine end to end=%s",
                  s_overkill_.tolerance, s_overkill_.combine ? "Yes" : "No", s_overkill_.end_to_end ? "Yes" : "No");
    ctx.echo(buf);
    ctx.set_prompt("Enter an option to change [Done/tOlerance/combine parTial overlap/combine Endtoend] <done>: ");
}

void SelectThenCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        selected(ctx);
    }
}

void SelectThenCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            selected(ctx);
        }
        return;
    case State::Option:
        if (t.empty() || u == "D" || u == "DONE") {
            core::OverkillCommand c = s_overkill_;
            c.group = ctx.group_id();
            ctx.submit(c);
            done_ = true;
        } else if (u == "O" || u == "TOLERANCE") {
            state_ = State::Tolerance;
            ctx.set_prompt("Specify tolerance <" + fmt4(s_overkill_.tolerance) + ">: ");
        } else if (u == "T" || u == "PARTIAL") {
            s_overkill_.combine = !s_overkill_.combine;
            option_prompt(ctx);
        } else if (u == "E" || u == "ENDTOEND") {
            s_overkill_.end_to_end = !s_overkill_.end_to_end;
            option_prompt(ctx);
        } else {
            ctx.echo("Invalid option keyword.");
            option_prompt(ctx);
        }
        return;
    case State::Tolerance:
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            if (!v || *v < 0.0) {
                ctx.echo("Requires a distance of 0 or more.");
                return;
            }
            s_overkill_.tolerance = *v;
        }
        state_ = State::Option;
        option_prompt(ctx);
        return;
    }
}

void SelectThenCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void LayerCopyCommand::start(CommandContext& ctx) {
    if (ctx.has_selection()) {
        to_layer(ctx);
        return;
    }
    select_.begin(ctx, copy_ ? "Select objects to copy: " : "Select objects to be changed: ");
}

void LayerCopyCommand::to_layer(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    state_ = State::Layer;
    ctx.set_prompt(copy_ ? "Select object on destination layer or [Name] <Name>: "
                         : "Select object on destination layer or [Name]: ");
}

void LayerCopyCommand::to_base(CommandContext& ctx) {
    if (!copy_) {
        if (c_.pick) {
            ctx.submit(core::LayerToolCommand{core::LayerToolCommand::Op::Match, *c_.pick, c_.radius, ctx.group_id()});
        } else {
            core::ChangePropsCommand c;
            c.layer = c_.name;
            c.group = ctx.group_id();
            ctx.submit(c);
        }
        done_ = true;
        return;
    }
    state_ = State::Base;
    ctx.set_prompt("Specify base point or [Displacement/eXit] <eXit>: ");
}

void LayerCopyCommand::finish(CommandContext& ctx, core::Vec2 offset) {
    c_.offset = offset;
    c_.group = ctx.group_id();
    ctx.submit(c_);
    done_ = true;
}

void LayerCopyCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        to_layer(ctx);
    }
}

void LayerCopyCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            to_layer(ctx);
        }
        return;
    case State::Layer:
        if ((t.empty() && copy_) || u == "N" || u == "NAME") {
            state_ = State::Name;
            ctx.set_prompt("Enter layer name: ");
            return;
        }
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            c_.pick = *p;
            c_.radius = ctx.pick_radius();
            to_base(ctx);
        }
        return;
    case State::Name:
        if (t.empty()) {
            done_ = true;
            return;
        }
        c_.name = t;
        to_base(ctx);
        return;
    case State::Base:
        if (t.empty() || u == "X" || u == "EXIT") {
            finish(ctx, {});
        } else if (u == "D" || u == "DISPLACEMENT") {
            state_ = State::Displacement;
            ctx.set_prompt("Specify displacement <0,0>: ");
        } else if (const auto p = read_point(ctx, text)) {
            base_ = *p;
            state_ = State::Second;
            ctx.set_preview({PreviewKind::Move, {base_}});
            ctx.set_prompt("Specify second point of displacement or <use first point as displacement>: ");
        }
        return;
    case State::Second:
        ctx.set_preview({});
        if (t.empty()) {
            finish(ctx, base_);
        } else if (const auto p = read_point(ctx, text)) {
            finish(ctx, *p - base_);
        }
        return;
    case State::Displacement:
        if (t.empty()) {
            finish(ctx, {});
        } else if (const auto p = read_point(ctx, text)) {
            finish(ctx, *p);
        }
        return;
    }
}

void LayerCopyCommand::cancel(CommandContext& ctx) {
    ctx.set_preview({});
    ctx.echo("*Cancel*");
    done_ = true;
}

void ChPropCommand::start(CommandContext& ctx) {
    if (ctx.has_selection()) {
        property_prompt(ctx);
        return;
    }
    select_.begin(ctx);
}

void ChPropCommand::property_prompt(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    state_ = State::Property;
    ctx.set_prompt("Enter property to change [Color/LAyer/LType/ltScale/LWeight]: ");
}

void ChPropCommand::finish(CommandContext& ctx) {
    if (c_.color || !c_.layer.empty() || c_.linetype || c_.celtscale > 0.0 || c_.lineweight) {
        c_.group = ctx.group_id();
        ctx.submit(c_);
    }
    done_ = true;
}

void ChPropCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        property_prompt(ctx);
    }
}

void ChPropCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            property_prompt(ctx);
        }
        return;
    case State::Property:
        if (t.empty()) {
            finish(ctx);
        } else if (u == "C" || u == "COLOR" || u == "COLOUR") {
            state_ = State::Color;
            ctx.set_prompt("Enter new color [Truecolor] <BYLAYER>: ");
        } else if (u == "LA" || u == "LAYER") {
            state_ = State::Layer;
            ctx.set_prompt("Enter new layer name: ");
        } else if (u == "LT" || u == "LTYPE") {
            state_ = State::Linetype;
            ctx.set_prompt("Enter new linetype name [Continuous/Dashed/Center/Hidden] <BYLAYER>: ");
        } else if (u == "S" || u == "LTSCALE") {
            state_ = State::Ltscale;
            ctx.set_prompt("Specify new linetype scale <1.0000>: ");
        } else if (u == "LW" || u == "LWEIGHT") {
            state_ = State::Lineweight;
            ctx.set_prompt("Enter new lineweight in mm <BYLAYER>: ");
        } else {
            ctx.echo("Invalid option keyword.");
            property_prompt(ctx);
        }
        return;
    case State::Color: {
        static constexpr const char* kNames[] = {"RED", "YELLOW", "GREEN", "CYAN", "BLUE", "MAGENTA", "WHITE"};
        if (t.empty() || u == "BYLAYER" || u == "BYBLOCK") {
            c_.color = std::make_pair(true, core::Rgb{});
            set_by_block(core::EntityProps::kColorByBlock, u == "BYBLOCK");
            property_prompt(ctx);
            return;
        }
        set_by_block(core::EntityProps::kColorByBlock, false);
        if (u == "T" || u == "TRUECOLOR") {
            state_ = State::TrueColor;
            ctx.set_prompt("Red, Green, Blue: ");
            return;
        }
        long aci = 0;
        for (long i = 0; i < 7; ++i) {
            aci = u == kNames[i] ? i + 1 : aci;
        }
        if (aci == 0) {
            const std::optional<double> v = parse_number(t);
            if (v && *v >= 1.0 && *v <= 255.0 && *v == std::floor(*v)) {
                aci = static_cast<long>(*v);
            }
        }
        if (aci == 0) {
            ctx.echo("Enter a colour number (1 to 255), a colour name, BYLAYER or Truecolor.");
            return;
        }
        c_.color = std::make_pair(false, core::io::dxf_aci_to_rgb(aci));
        property_prompt(ctx);
        return;
    }
    case State::TrueColor: {
        int r = -1;
        int g = -1;
        int b = -1;
        if (std::sscanf(t.c_str(), "%d,%d,%d", &r, &g, &b) != 3 || r < 0 || r > 255 || g < 0 || g > 255 || b < 0 ||
            b > 255) {
            ctx.echo("Enter three values from 0 to 255, separated by commas.");
            return;
        }
        c_.color = std::make_pair(false, core::Rgb{static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g),
                                                   static_cast<std::uint8_t>(b)});
        property_prompt(ctx);
        return;
    }
    case State::Layer:
        if (!t.empty()) {
            c_.layer = t;
        }
        property_prompt(ctx);
        return;
    case State::Linetype:
        if (t.empty() || u == "BYLAYER" || u == "BYBLOCK") {
            c_.linetype = std::make_pair(true, core::Linetype::Continuous);
            set_by_block(core::EntityProps::kLinetypeByBlock, u == "BYBLOCK");
        } else if (const std::optional<core::Linetype> lt = linetype_named(ctx, t)) {
            c_.linetype = std::make_pair(false, *lt);
            set_by_block(core::EntityProps::kLinetypeByBlock, false);
        } else {
            ctx.echo("Linetype " + t + " is not loaded: " + loaded_linetypes_text(ctx, true) + ".");
            return;
        }
        property_prompt(ctx);
        return;
    case State::Ltscale:
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            if (!v || *v <= 0.0) {
                ctx.echo("Requires a positive number.");
                return;
            }
            c_.celtscale = *v;
        }
        property_prompt(ctx);
        return;
    case State::Lineweight:
        if (t.empty() || u == "BYLAYER" || u == "BYBLOCK") {
            c_.lineweight = std::make_pair(true, std::uint8_t{0});
            set_by_block(core::EntityProps::kLineweightByBlock, u == "BYBLOCK");
        } else {
            const std::optional<double> v = parse_number(t);
            if (!v || *v < 0.0 || *v > 2.11) {
                ctx.echo("Requires a lineweight from 0 to 2.11 mm, or BYLAYER.");
                return;
            }
            // The nearest of the standard lineweights, as -LWEIGHT takes it.
            c_.lineweight = std::make_pair(false, static_cast<std::uint8_t>(nearest_lineweight(*v * 100.0)));
            set_by_block(core::EntityProps::kLineweightByBlock, false);
        }
        property_prompt(ctx);
        return;
    }
}

void ChPropCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void BlendCurvesCommand::start(CommandContext& ctx) {
    ctx.echo(std::string("Current setting: Continuity = ") + (s_smooth_ ? "Smooth" : "Tangent"));
    first_prompt(ctx);
}

void BlendCurvesCommand::first_prompt(CommandContext& ctx) {
    state_ = State::First;
    ctx.set_prompt("Select first object or [CONtinuity]: ");
}

void BlendCurvesCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::First:
        if (t.empty()) {
            done_ = true;
        } else if (u == "CON" || u == "CONTINUITY") {
            state_ = State::Continuity;
            ctx.set_prompt(std::string("Enter continuity [Tangent/Smooth] <") + (s_smooth_ ? "Smooth" : "Tangent") + ">: ");
        } else if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            radius_ = ctx.pick_radius();
            state_ = State::Second;
            ctx.set_prompt("Select second object: ");
        }
        return;
    case State::Continuity:
        if (u == "T" || u == "TANGENT") {
            s_smooth_ = false;
        } else if (u == "S" || u == "SMOOTH") {
            s_smooth_ = true;
        } else if (!t.empty()) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        first_prompt(ctx);
        return;
    case State::Second:
        if (t.empty()) {
            done_ = true;
        } else if (const auto p = read_point(ctx, text)) {
            ctx.submit(core::BlendCommand{first_, *p, std::max(radius_, ctx.pick_radius()), s_smooth_, ctx.group_id()});
            done_ = true;
        }
        return;
    }
}

void BlendCurvesCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void RedoStepsCommand::start(CommandContext& ctx) {
    if (!many_) {
        ctx.submit(core::RedoLastGroupCommand{});
        ctx.echo("Redo");
        done_ = true;
        return;
    }
    ctx.set_prompt("Enter number of actions or [All/Last]: ");
}

void RedoStepsCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    if (t.empty()) {
        done_ = true;
        return;
    }
    std::uint32_t n = 0;
    if (u == "A" || u == "ALL") {
        n = 0xFFFFFFFFu;
    } else if (u == "L" || u == "LAST") {
        n = 1;
    } else if (const std::optional<double> v = parse_number(t); v && *v >= 1.0 && *v == std::floor(*v)) {
        n = *v > 1e9 ? 0xFFFFFFFFu : static_cast<std::uint32_t>(*v);
    } else {
        ctx.echo("Requires a positive whole number, All or Last.");
        return;
    }
    ctx.submit(core::RedoLastGroupCommand{n});
    done_ = true;
}

void RedoStepsCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void TraceSolidCommand::start(CommandContext& ctx) { prompt(ctx); }

void TraceSolidCommand::prompt(CommandContext& ctx) {
    if (!solid_) {
        if (!width_asked_) {
            ctx.set_prompt("Specify trace width <" + fmt4(s_width_) + ">: ");
        } else {
            ctx.set_prompt(pts_.empty() ? "Specify start point: " : "Specify next point: ");
        }
        return;
    }
    static constexpr const char* kAsk[] = {"Specify first point: ", "Specify second point: ",
                                           "Specify third point: ", "Specify fourth point or <exit>: "};
    ctx.set_prompt(kAsk[std::min<std::size_t>(pts_.size(), 3)]);
}

void TraceSolidCommand::finish_trace(CommandContext& ctx) {
    ctx.set_preview({});
    if (pts_.size() >= 2) {
        core::AddPolylineCommand p;
        p.points = pts_;
        p.widths = {s_width_, s_width_};
        p.group = ctx.group_id();
        ctx.submit(p);
    }
    done_ = true;
}

void TraceSolidCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!solid_ && !width_asked_) {
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            if (!v || *v < 0.0) {
                ctx.echo("Requires a width of 0 or more.");
                return;
            }
            s_width_ = *v;
        }
        width_asked_ = true;
        prompt(ctx);
        return;
    }
    if (t.empty()) {
        if (!solid_) {
            finish_trace(ctx);
            return;
        }
        if (pts_.size() == 3) { // a triangle
            ctx.submit(core::AddHatchCommand{{pts_}, "SOLID", 1.0, 0.0, {}, ctx.new_group()});
        }
        ctx.set_preview({});
        done_ = true;
        return;
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    pts_.push_back(*p);
    ctx.set_last_point(*p);
    if (solid_ && pts_.size() == 4) {
        // 1, 2, 4, 3 round the edge: the third and fourth points are across from the first two.
        ctx.submit(core::AddHatchCommand{{{pts_[0], pts_[1], pts_[3], pts_[2]}}, "SOLID", 1.0, 0.0, {}, ctx.new_group()});
        pts_ = {pts_[2], pts_[3]};
    }
    ctx.set_preview({PreviewKind::Polyline, pts_});
    prompt(ctx);
}

void TraceSolidCommand::cancel(CommandContext& ctx) {
    ctx.set_preview({});
    ctx.echo("*Cancel*");
    done_ = true;
}

void CenterBoundaryCommand::start(CommandContext& ctx) {
    switch (tool_) {
    case Tool::CenterMark:
        ctx.set_prompt("Select circle or arc to add centermark: ");
        return;
    case Tool::CenterLine:
        ctx.set_prompt(first_ ? "Select second line: " : "Select first line: ");
        return;
    case Tool::Boundary:
        ctx.set_prompt(type_ ? "Enter type of boundary object [Region/Polyline] <Polyline>: "
                             : "Pick internal point or [Object type]: ");
        return;
    }
}

void CenterBoundaryCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (tool_ == Tool::Boundary) {
        const std::string u = upper(t);
        if (type_) {
            if (!t.empty() && u != "R" && u != "REGION" && u != "P" && u != "POLYLINE") {
                ctx.echo("Enter Region or Polyline.");
                return;
            }
            region_ = u == "R" || u == "REGION";
            type_ = false;
            start(ctx);
            return;
        }
        if (u == "O" || u == "OBJECT TYPE") {
            type_ = true;
            start(ctx);
            return;
        }
    }
    if (t.empty()) {
        done_ = true;
        return;
    }
    switch (tool_) {
    case Tool::CenterMark:
        if (ctx.input_is_pick() && ctx.hovered_kind() != core::EntityKind::Circle &&
            ctx.hovered_kind() != core::EntityKind::Arc) {
            ctx.echo("Select a circle or an arc.");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            core::AddCenterMarkCommand c;
            c.pick = *p;
            c.radius = ctx.pick_radius();
            c.lines = true;
            c.center_linetype = true;
            c.associative = true;
            c.group = made_ > 0 ? ctx.new_group() : ctx.group_id();
            ctx.submit(c);
            ++made_;
            start(ctx);
        }
        return;
    case Tool::CenterLine:
        if (ctx.input_is_pick() && ctx.hovered_kind() != core::EntityKind::Line) {
            ctx.echo("Select a line.");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            if (!first_) {
                first_ = *p;
                radius_ = ctx.pick_radius();
                start(ctx);
                return;
            }
            core::CenterlineCommand c;
            c.pick1 = *first_;
            c.pick2 = *p;
            c.radius = std::max(radius_, ctx.pick_radius());
            c.group = ctx.group_id();
            c.associative = true;
            ctx.submit(c);
            done_ = true;
        }
        return;
    case Tool::Boundary:
        if (const auto p = read_point(ctx, text)) {
            ctx.submit(core::BoundaryCommand{*p, true, made_ > 0 ? ctx.new_group() : ctx.group_id(), region_});
            ++made_;
            start(ctx);
        }
        return;
    }
}

void CenterObjectUiCommand::start(CommandContext& ctx) {
    if (op_ == core::CenterObjectCommand::Op::Reassociate) {
        ctx.set_prompt("Select center mark or centerline to reassociate: ");
        return;
    }
    if (ctx.has_selection()) {
        finish(ctx);
        return;
    }
    select_.begin(ctx, op_ == core::CenterObjectCommand::Op::Reset ? "Select center marks or centerlines to reset: "
                                                                   : "Select center marks or centerlines to disassociate: ");
}

void CenterObjectUiCommand::finish(CommandContext& ctx) {
    core::CenterObjectCommand c;
    c.op = op_;
    std::copy(picks_.begin(), picks_.end(), c.picks.begin());
    c.radius = ctx.pick_radius();
    c.group = ctx.group_id();
    ctx.submit(c);
    done_ = true;
}

void CenterObjectUiCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        finish(ctx);
    }
}

void CenterObjectUiCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.active()) {
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            finish(ctx);
        }
        return;
    }
    if (trimmed(text).empty()) {
        if (picks_.size() == 2) {
            finish(ctx);
        }
        done_ = true;
        return;
    }
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    picks_.push_back(*p);
    if (picks_.size() == 1) {
        ctx.set_prompt("Select circle or arc, or the first line: ");
    } else if (picks_.size() == 2 && ctx.hovered_kind() == core::EntityKind::Line) {
        ctx.set_prompt("Select second line: ");
    } else {
        finish(ctx);
    }
}

void CenterObjectUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void CenterBoundaryCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}


// ---------------------------------------------------------------------------
// LAYER / -LAYER (issue #69), ORTHO / SNAP / GRID (issue #65)
// ---------------------------------------------------------------------------
void LayerCommand::start(CommandContext& ctx) {
    if (dialog_ && ctx.view() != nullptr && ctx.view()->layer_dialog()) {
        done_ = true; // the Layer Properties Manager does the rest
        return;
    }
    option_prompt(ctx);
}

void LayerCommand::option_prompt(CommandContext& ctx) {
    state_ = State::Option;
    edit_ = {};
    value_text_.clear();
    ctx.set_prompt(
        "Enter an option "
        "[?/Make/Set/New/Rename/ON/OFF/Color/Ltype/LWeight/TRansparency/MATerial/Plot/Freeze/Thaw/LOck/Unlock/stAte/"
        "Description/rEconcile/Xref]: ");
}

void LayerCommand::names_prompt(CommandContext& ctx) {
    using Op = core::LayerEditCommand::Op;
    state_ = State::Names;
    switch (edit_.op) {
    case Op::List:
        ctx.set_prompt("Enter layer name(s) to list <*>: ");
        return;
    case Op::Make:
        ctx.set_prompt("Enter name for new layer (becomes the current layer): ");
        return;
    case Op::Set:
        ctx.set_prompt("Enter layer name to make current or <select object>: ");
        return;
    case Op::New:
        ctx.set_prompt("Enter name list for new layer(s): ");
        return;
    case Op::Rename:
        ctx.set_prompt("Enter old layer name: ");
        return;
    case Op::On:
        ctx.set_prompt("Enter name list of layer(s) to turn On: ");
        return;
    case Op::Off:
        ctx.set_prompt("Enter name list of layer(s) to turn off <current>: ");
        return;
    case Op::Freeze:
        ctx.set_prompt("Enter name list of layer(s) to freeze: ");
        return;
    case Op::Thaw:
        ctx.set_prompt("Enter name list of layer(s) to thaw: ");
        return;
    case Op::Lock:
        ctx.set_prompt("Enter name list of layer(s) to lock <current>: ");
        return;
    case Op::Unlock:
        ctx.set_prompt("Enter name list of layer(s) to unlock <current>: ");
        return;
    case Op::Color:
    case Op::Ltype:
    case Op::LWeight:
    case Op::Transparency:
        ctx.set_prompt("Enter name list of layer(s) for " + value_text_ + " <current>: ");
        return;
    case Op::Plot:
        ctx.set_prompt("Enter layer name(s) for this plot preference <current>: ");
        return;
    case Op::Description:
        ctx.set_prompt("Enter name list of layer(s) to apply the description to <current>: ");
        return;
    }
}

void LayerCommand::input(CommandContext& ctx, const std::string& text) {
    using Op = core::LayerEditCommand::Op;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (state_) {
    case State::Option: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        struct Kw {
            const char* full;
            const char* abbr;
            Op op;
        };
        static constexpr Kw kKeys[] = {{"?", "?", Op::List},         {"MAKE", "M", Op::Make},
                                       {"SET", "S", Op::Set},         {"NEW", "N", Op::New},
                                       {"RENAME", "R", Op::Rename},   {"ON", "ON", Op::On},
                                       {"OFF", "OFF", Op::Off},       {"COLOR", "C", Op::Color},
                                       {"LTYPE", "L", Op::Ltype},     {"LWEIGHT", "LW", Op::LWeight},
                                       {"FREEZE", "F", Op::Freeze},   {"THAW", "T", Op::Thaw},
                                       {"LOCK", "LO", Op::Lock},      {"UNLOCK", "U", Op::Unlock},
                                       {"PLOT", "P", Op::Plot},       {"DESCRIPTION", "D", Op::Description},
                                       {"TRANSPARENCY", "TR", Op::Transparency}};
        if (u == "MAT" || u == "MATERIAL" || u == "E" || u == "RECONCILE" || u == "X" || u == "XREF") {
            ctx.echo(u.front() == 'M' ? "Layers carry no materials here: drawings are 2D."
                     : u.front() == 'E' ? "Every layer counts as reconciled: new layers are not tracked."
                                         : "Xref layers are set through the xref, not here yet.");
            option_prompt(ctx);
            return;
        }
        if (u == "A" || u == "STATE") {
            ctx.echo("Layer states: -LAYERSTATE on the command line, LAYERSTATE for the Layer States Manager.");
            option_prompt(ctx);
            return;
        }
        const Kw* hit = nullptr;
        for (const Kw& k : kKeys) {
            if (u == k.full || u == k.abbr) {
                hit = &k;
            }
        }
        if (hit == nullptr) {
            ctx.echo("Invalid option keyword.");
            option_prompt(ctx);
            return;
        }
        edit_.op = hit->op;
        if (hit->op == Op::Color) {
            state_ = State::Value;
            ctx.set_prompt("New color [Truecolor]: ");
        } else if (hit->op == Op::Ltype) {
            state_ = State::Value;
            ctx.set_prompt("Enter a loaded linetype name [Continuous/Dashed/Center/Hidden] <Continuous>: ");
        } else if (hit->op == Op::LWeight) {
            state_ = State::Value;
            ctx.set_prompt("Enter lineweight (0.0mm - 2.11mm): ");
        } else if (hit->op == Op::Plot) {
            state_ = State::Value;
            ctx.set_prompt("Enter a plotting preference [Plot/No plot] <Plot>: ");
        } else if (hit->op == Op::Description) {
            state_ = State::Value;
            ctx.set_prompt("Enter layer description: ");
        } else if (hit->op == Op::Transparency) {
            state_ = State::Value;
            ctx.set_prompt("Enter transparency value (0-90): ");
        } else {
            names_prompt(ctx);
        }
        return;
    }
    case State::Value: {
        if (edit_.op == Op::Color) {
            static constexpr const char* kNames[] = {"RED", "YELLOW", "GREEN", "CYAN", "BLUE", "MAGENTA", "WHITE"};
            long aci = 0;
            for (long i = 0; i < 7; ++i) {
                aci = u == kNames[i] ? i + 1 : aci;
            }
            int r = -1;
            int g = -1;
            int b = -1;
            if (aci == 0) {
                if (const std::optional<double> v = parse_number(t); v && *v >= 1.0 && *v <= 255.0 && *v == std::floor(*v)) {
                    aci = static_cast<long>(*v);
                } else if (std::sscanf(t.c_str(), "%d,%d,%d", &r, &g, &b) == 3 && r >= 0 && r <= 255 && g >= 0 &&
                           g <= 255 && b >= 0 && b <= 255) {
                    edit_.color = core::Rgb{static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g),
                                            static_cast<std::uint8_t>(b)};
                    value_text_ = "color " + t;
                    names_prompt(ctx);
                    return;
                } else {
                    ctx.echo("Enter a colour number (1 to 255), a colour name, or red,green,blue.");
                    return;
                }
            }
            edit_.color = core::io::dxf_aci_to_rgb(aci);
            value_text_ = "color " + std::to_string(aci);
        } else if (edit_.op == Op::Ltype) {
            const std::string n = t.empty() ? std::string("CONTINUOUS") : u;
            const std::optional<core::Linetype> lt = linetype_named(ctx, n);
            if (!lt) {
                ctx.echo("Linetype " + t + " is not loaded: " + loaded_linetypes_text(ctx, true) + ".");
                return;
            }
            edit_.linetype = *lt;
            value_text_ = "linetype \"" + n + "\"";
        } else if (edit_.op == Op::Plot) {
            if (t.empty() || u == "P" || u == "PLOT") {
                edit_.plot = true;
            } else if (u == "N" || u == "NO" || u == "NO PLOT" || u == "NOPLOT") {
                edit_.plot = false;
            } else {
                ctx.echo("Enter Plot or No plot.");
                return;
            }
        } else if (edit_.op == Op::Description) {
            edit_.description = trimmed(text); // as typed, capitals and all
        } else if (edit_.op == Op::Transparency) {
            const std::optional<double> v = parse_number(t);
            if (!v || *v < 0.0 || *v > 90.0 || *v != std::floor(*v)) {
                ctx.echo("Requires a whole number from 0 to 90.");
                return;
            }
            edit_.transparency = static_cast<std::uint8_t>(*v);
            value_text_ = "transparency " + std::to_string(edit_.transparency) + "%";
        } else {
            const std::optional<double> v = parse_number(t);
            if (!v || *v < 0.0 || *v > 2.11) {
                ctx.echo("Requires a lineweight from 0 to 2.11 mm.");
                return;
            }
            edit_.lineweight = static_cast<std::uint8_t>(std::lround(*v * 100.0));
            char buf[32];
            std::snprintf(buf, sizeof(buf), "lineweight %.2fmm", *v);
            value_text_ = buf;
        }
        names_prompt(ctx);
        return;
    }
    case State::Names:
        if (edit_.op == Op::Set && t.empty()) {
            state_ = State::SetPick;
            ctx.set_prompt("Select object: ");
            return;
        }
        if (t.empty() && (edit_.op == Op::Make || edit_.op == Op::New || edit_.op == Op::Rename ||
                          edit_.op == Op::On || edit_.op == Op::Freeze || edit_.op == Op::Thaw)) {
            option_prompt(ctx); // nothing named: back to the options
            return;
        }
        edit_.names = t;
        if (edit_.op == Op::Rename) {
            state_ = State::RenameTo;
            ctx.set_prompt("Enter new layer name: ");
            return;
        }
        edit_.group = ctx.group_id();
        ctx.submit(edit_);
        option_prompt(ctx);
        return;
    case State::RenameTo:
        if (!t.empty()) {
            edit_.to = t;
            edit_.group = ctx.group_id();
            ctx.submit(edit_);
        }
        option_prompt(ctx);
        return;
    case State::SetPick:
        if (const auto p = read_point(ctx, text)) {
            ctx.submit(core::LayerToolCommand{core::LayerToolCommand::Op::MakeCurrent, *p, ctx.pick_radius(), ctx.group_id()});
        }
        option_prompt(ctx);
        return;
    }
}

void LayerCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void DraftModeCommand::start(CommandContext& ctx) {
    switch (mode_) {
    case Mode::Ortho:
        ctx.set_prompt(std::string("Enter mode [ON/OFF] <") + (ctx.ortho_mode() ? "ON" : "OFF") + ">: ");
        return;
    case Mode::Snap:
        ctx.set_prompt("Specify snap spacing or [ON/OFF/Aspect/Legacy/Style/Type] <" + fmt4(ctx.snap_spacing()) + ">: ");
        return;
    case Mode::Grid:
        ctx.set_prompt("Specify grid spacing(X) or [ON/OFF/Snap/Major/aDaptive/Limits/Follow/Aspect] <" +
                       fmt4(ctx.grid_settings().x) + ">: ");
        return;
    }
}

void DraftModeCommand::grid_set(CommandContext& ctx, const core::GridSettings& g) {
    ctx.set_grid_settings(g);
    if (ctx.view() != nullptr) {
        ctx.view()->set_grid_mode(true);
    }
    done_ = true;
}

void DraftModeCommand::main_prompt(CommandContext& ctx) {
    step_ = Step::Main;
    start(ctx);
}

void DraftModeCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::AspectX:
    case Step::AspectY: {
        if (mode_ == Mode::Grid) {
            core::GridSettings g = ctx.grid_settings();
            double v = step_ == Step::AspectX ? g.x : g.y;
            if (!t.empty()) {
                const std::optional<double> n = parse_number(t);
                if (!n || *n < 0.0) {
                    ctx.echo("Requires a spacing of zero or more.");
                    return;
                }
                v = *n;
            }
            if (step_ == Step::AspectX) {
                x_ = v;
                step_ = Step::AspectY;
                ctx.set_prompt("Specify the vertical spacing(Y) <" + fmt4(g.y) + ">: ");
                return;
            }
            g.x = x_;
            g.y = v;
            grid_set(ctx, g);
            return;
        }
        double v = step_ == Step::AspectX ? ctx.snap_spacing() : ctx.snap_spacing_y();
        if (!t.empty()) {
            const std::optional<double> n = parse_number(t);
            if (!n || *n <= 0.0) {
                ctx.echo("Requires a positive spacing.");
                return;
            }
            v = *n;
        }
        if (step_ == Step::AspectX) {
            x_ = v;
            step_ = Step::AspectY;
            ctx.set_prompt("Specify vertical spacing <" + fmt4(ctx.snap_spacing_y()) + ">: ");
            return;
        }
        ctx.set_snap_spacing_xy(x_, v);
        ctx.set_snap_mode(true);
        done_ = true;
        return;
    }
    case Step::Type:
        if (u == "P" || u == "POLAR") {
            ctx.set_snap_type(1);
        } else if (u == "G" || u == "GRID" || t.empty()) {
            ctx.set_snap_type(0);
        } else {
            ctx.echo("Enter Polar or Grid.");
            return;
        }
        done_ = true;
        return;
    case Step::Style: {
        core::GridSettings g = ctx.grid_settings();
        if (u == "I" || u == "ISOMETRIC") {
            step_ = Step::IsoSpacing;
            ctx.set_prompt("Specify vertical spacing <" + fmt4(ctx.snap_spacing_y()) + ">: ");
            return;
        }
        if (!t.empty() && u != "S" && u != "STANDARD") {
            ctx.echo("Enter Standard or Isometric.");
            return;
        }
        g.isometric = false;
        ctx.set_grid_settings(g);
        done_ = true;
        return;
    }
    case Step::IsoSpacing: {
        double v = ctx.snap_spacing_y();
        if (!t.empty()) {
            const std::optional<double> n = parse_number(t);
            if (!n || *n <= 0.0) {
                ctx.echo("Requires a positive spacing.");
                return;
            }
            v = *n;
        }
        core::GridSettings g = ctx.grid_settings();
        g.isometric = true;
        ctx.set_grid_settings(g);
        ctx.set_snap_spacing_xy(v, v);
        ctx.set_snap_mode(true);
        done_ = true;
        return;
    }
    case Step::Legacy:
        if (u == "Y" || u == "YES") {
            ctx.echo("Legacy snap behaviour is not available; the cursor snaps only at a point prompt.");
        }
        done_ = true;
        return;
    case Step::Major: {
        core::GridSettings g = ctx.grid_settings();
        if (!t.empty()) {
            const std::optional<double> n = parse_number(t);
            if (!n || *n < 1.0 || *n > 100.0 || *n != std::floor(*n)) {
                ctx.echo("Requires a whole number from 1 to 100.");
                return;
            }
            g.major = static_cast<int>(*n);
        }
        grid_set(ctx, g);
        return;
    }
    case Step::Adaptive:
    case Step::Subdivide:
    case Step::Limits:
    case Step::Follow: {
        const bool yes = u == "Y" || u == "YES";
        if (!t.empty() && !yes && u != "N" && u != "NO") {
            ctx.echo("Enter Yes or No.");
            return;
        }
        core::GridSettings g = ctx.grid_settings();
        if (step_ == Step::Adaptive) {
            g.adaptive = t.empty() ? g.adaptive : yes;
            if (g.adaptive) {
                ctx.set_grid_settings(g);
                step_ = Step::Subdivide;
                ctx.set_prompt(std::string("Allow subdivision below grid spacing [Yes/No] <") +
                               (g.subdivide ? "Yes" : "No") + ">: ");
                return;
            }
        } else if (step_ == Step::Subdivide) {
            g.subdivide = t.empty() ? g.subdivide : yes;
        } else if (step_ == Step::Limits) {
            g.beyond_limits = t.empty() ? g.beyond_limits : yes;
        } else if (yes) {
            ctx.echo("There is no dynamic UCS here; the grid stays on the world's axes.");
        }
        grid_set(ctx, g);
        return;
    }
    case Step::Main:
        break;
    }
    if (t.empty()) {
        done_ = true;
        return;
    }
    if (mode_ == Mode::Grid) {
        core::GridSettings g = ctx.grid_settings();
        if (u == "S" || u == "SNAP") {
            g.x = ctx.snap_spacing(); // the snap spacing, as it is now
            g.y = ctx.snap_spacing_y();
            grid_set(ctx, g);
            return;
        }
        if (u == "M" || u == "MAJOR") {
            step_ = Step::Major;
            ctx.set_prompt("Specify the number of grid divisions per major grid line <" + std::to_string(g.major) +
                           ">: ");
            return;
        }
        if (u == "D" || u == "ADAPTIVE") {
            step_ = Step::Adaptive;
            ctx.set_prompt(std::string("Turn adaptive behavior on [Yes/No] <") + (g.adaptive ? "Yes" : "No") + ">: ");
            return;
        }
        if (u == "L" || u == "LIMITS") {
            step_ = Step::Limits;
            ctx.set_prompt(std::string("Display grid beyond Limits [Yes/No] <") + (g.beyond_limits ? "Yes" : "No") +
                           ">: ");
            return;
        }
        if (u == "F" || u == "FOLLOW") {
            step_ = Step::Follow;
            ctx.set_prompt("Follow Dynamic UCS [Yes/No] <No>: ");
            return;
        }
        if (u == "A" || u == "ASPECT") {
            step_ = Step::AspectX;
            ctx.set_prompt("Specify the horizontal spacing(X) <" + fmt4(g.x) + ">: ");
            return;
        }
        if (u != "ON" && u != "OFF") {
            // A spacing, or a multiple of the snap spacing ("2x"); 0 follows the zoom.
            std::string num = t;
            const bool times = !num.empty() && (num.back() == 'x' || num.back() == 'X');
            if (times) {
                num.pop_back();
            }
            const std::optional<double> v = parse_number(num);
            if (!v || *v < 0.0) {
                ctx.echo("Requires a spacing of zero or more, ON, OFF or an option.");
                return;
            }
            g.x = times ? *v * ctx.snap_spacing() : *v;
            g.y = times ? *v * ctx.snap_spacing_y() : *v;
            grid_set(ctx, g);
            return;
        }
    }
    if (mode_ == Mode::Snap) {
        if (u == "A" || u == "ASPECT") {
            step_ = Step::AspectX;
            ctx.set_prompt("Specify horizontal spacing <" + fmt4(ctx.snap_spacing()) + ">: ");
            return;
        }
        if (u == "T" || u == "TYPE") {
            step_ = Step::Type;
            ctx.set_prompt(std::string("Enter snap type [Polar/Grid] <") + (ctx.snap_type() == 1 ? "Polar" : "Grid") +
                           ">: ");
            return;
        }
        if (u == "S" || u == "STYLE") {
            step_ = Step::Style;
            ctx.set_prompt("Enter snap grid style [Standard/Isometric] <S>: ");
            return;
        }
        if (u == "L" || u == "LEGACY") {
            step_ = Step::Legacy;
            ctx.set_prompt("Enter new value for legacy snap behavior [Yes/No] <No>: ");
            return;
        }
    }
    const bool on = u == "ON";
    if (!on && u != "OFF") {
        if (mode_ == Mode::Snap) {
            const std::optional<double> v = parse_number(t);
            if (!v || *v <= 0.0) {
                ctx.echo("Requires a positive spacing, ON, OFF or an option.");
                return;
            }
            ctx.set_snap_spacing(*v);
            ctx.set_snap_mode(true); // a new spacing turns snap on, as AutoCAD does
            done_ = true;
            return;
        }
        ctx.echo("Enter ON or OFF.");
        return;
    }
    switch (mode_) {
    case Mode::Ortho:
        ctx.set_ortho_mode(on);
        break;
    case Mode::Snap:
        ctx.set_snap_mode(on);
        break;
    case Mode::Grid:
        if (ctx.view() != nullptr) {
            ctx.view()->set_grid_mode(on);
        }
        break;
    }
    done_ = true;
}

void DraftModeCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}


// ---------------------------------------------------------------------------
// QDIM (issue #60)
// ---------------------------------------------------------------------------
void QuickDimUiCommand::start(CommandContext& ctx) {
    if (ctx.has_selection()) {
        position_prompt(ctx);
        return;
    }
    select_.begin(ctx, "Select geometry to dimension: ");
}

void QuickDimUiCommand::position_prompt(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    positioning_ = true;
    step_ = Step::Position;
    static constexpr const char* kNames[] = {"Continuous", "Staggered", "Baseline", "Ordinate", "Radius", "Diameter"};
    ctx.set_prompt(std::string("Specify dimension line position, or [Continuous/Staggered/Baseline/Ordinate/Radius/"
                               "Diameter/datumPoint/Edit/seTtings] <") +
                   kNames[static_cast<std::size_t>(s_mode_)] + ">: ");
}

void QuickDimUiCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        position_prompt(ctx);
    }
}

void QuickDimUiCommand::input(CommandContext& ctx, const std::string& text) {
    using Mode = core::QuickDimCommand::Mode;
    if (!positioning_) {
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            position_prompt(ctx);
        }
        return;
    }
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Datum:
        if (const auto p = read_point(ctx, text)) {
            datum_ = *p;
            position_prompt(ctx);
        }
        return;
    case Step::EditRemove:
    case Step::EditAdd:
        if (t.empty() || u == "X" || u == "EXIT") {
            position_prompt(ctx);
            return;
        }
        if (u == "A" || u == "ADD" || u == "R" || u == "REMOVE") {
            step_ = u[0] == 'A' ? Step::EditAdd : Step::EditRemove;
            ctx.set_prompt(step_ == Step::EditAdd ? "Indicate dimension point to add, or [Remove/eXit] <eXit>: "
                                                  : "Indicate dimension point to remove, or [Add/eXit] <eXit>: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            (step_ == Step::EditAdd ? added_ : removed_).push_back(*p);
            ctx.echo(step_ == Step::EditAdd ? "One dimension point added." : "One dimension point removed.");
        }
        return;
    case Step::Settings:
        if (u == "I" || u == "INTERSECTION") {
            s_intersection_ = true;
        } else if (u == "E" || u == "ENDPOINT") {
            s_intersection_ = false;
        } else if (!t.empty()) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        position_prompt(ctx);
        return;
    case Step::Position:
        break;
    }
    if (t.empty()) {
        done_ = true;
        return;
    }
    if (u == "P" || u == "DATUMPOINT") {
        step_ = Step::Datum;
        ctx.set_prompt("Select new datum point: ");
        return;
    }
    if (u == "E" || u == "EDIT") {
        step_ = Step::EditRemove;
        ctx.set_prompt("Indicate dimension point to remove, or [Add/eXit] <eXit>: ");
        return;
    }
    if (u == "T" || u == "SETTINGS") {
        step_ = Step::Settings;
        ctx.set_prompt(std::string("Associative dimension priority [Endpoint/Intersection] <") +
                       (s_intersection_ ? "Intersection" : "Endpoint") + ">: ");
        return;
    }
    const std::pair<const char*, Mode> keys[] = {{"CONTINUOUS", Mode::Continuous}, {"STAGGERED", Mode::Staggered},
                                                 {"BASELINE", Mode::Baseline},     {"ORDINATE", Mode::Ordinate},
                                                 {"RADIUS", Mode::Radius},         {"DIAMETER", Mode::Diameter}};
    for (const auto& [word, mode] : keys) {
        if (u == word || (u.size() == 1 && u[0] == word[0])) {
            s_mode_ = mode;
            position_prompt(ctx);
            return;
        }
    }
    if (const auto p = read_point(ctx, text)) {
        core::QuickDimCommand c;
        c.mode = s_mode_;
        c.at = *p;
        c.group = ctx.group_id();
        c.datum = datum_;
        c.removed = removed_;
        c.added = added_;
        c.pick_radius = ctx.pick_radius();
        c.intersection_priority = s_intersection_;
        ctx.submit(c);
        done_ = true;
    }
}

void QuickDimUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}


// ---------------------------------------------------------------------------
// MULTIPLE, PDMODE / PDSIZE / PTYPE, LIMITS (issues #40, #65)
// ---------------------------------------------------------------------------
void MultipleCommand::start(CommandContext& ctx) { ctx.set_prompt("Enter command name to repeat: "); }

void BreaklineCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.echo("Block= BRKLINE.DWG, Size= " + fmt4(s_size_) + ", Extension= " + fmt4(s_extension_));
    first_prompt(ctx);
}

void BreaklineCommand::first_prompt(CommandContext& ctx) {
    step_ = Step::First;
    ctx.set_prompt("Specify first point for breakline or [Block/Size/Extension]: ");
}

void BreaklineCommand::make(CommandContext& ctx, core::Vec2 at) {
    const core::Vec2 d = p2_ - p1_;
    const double len = core::length(d);
    const core::Vec2 u = d / len;
    const core::Vec2 n{-u.y, u.x};
    // The symbol's centre on the line, kept clear of its ends.
    const double t = std::clamp(core::dot(at - p1_, u), s_size_ * 0.5, std::max(s_size_ * 0.5, len - s_size_ * 0.5));
    const core::Vec2 c = p1_ + u * t;
    const double s = s_size_;
    const std::vector<core::Vec2> pts{p1_ - u * s_extension_,
                                      c - u * (s * 0.5),
                                      c - u * (s / 6.0) + n * (s * 0.75),
                                      c + u * (s / 6.0) - n * (s * 0.75),
                                      c + u * (s * 0.5),
                                      p2_ + u * s_extension_};
    ctx.clear_preview();
    ctx.submit(core::AddPolylineCommand{pts, false, ctx.group_id()});
    done_ = true;
}

void BreaklineCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::First:
        if (u == "B" || u == "BLOCK") {
            ctx.echo("Only the standard break symbol is drawn here.");
            return;
        }
        if (u == "S" || u == "SIZE") {
            step_ = Step::Size;
            ctx.set_prompt("Breakline symbol size <" + fmt4(s_size_) + ">: ");
            return;
        }
        if (u == "E" || u == "EXTENSION") {
            step_ = Step::Extension;
            ctx.set_prompt("Breakline extension distance <" + fmt4(s_extension_) + ">: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            p1_ = *p;
            ctx.set_last_point(*p);
            step_ = Step::Second;
            ctx.set_preview(PreviewSpec{PreviewKind::Segment, {*p}});
            ctx.set_prompt("Specify second point for breakline: ");
        }
        return;
    case Step::Second:
        if (const auto p = read_point(ctx, text)) {
            if (core::distance(*p, p1_) <= s_size_) {
                ctx.echo("The two points must be further apart than the break symbol.");
                return;
            }
            p2_ = *p;
            ctx.set_last_point(*p);
            step_ = Step::Location;
            ctx.clear_preview();
            ctx.set_prompt("Specify location for break symbol <Midpoint>: ");
        }
        return;
    case Step::Location:
        if (t.empty()) {
            make(ctx, (p1_ + p2_) * 0.5);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            make(ctx, *p);
        }
        return;
    case Step::Size:
    case Step::Extension: {
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            if (!v || *v < 0.0 || (step_ == Step::Size && *v == 0.0)) {
                ctx.echo(step_ == Step::Size ? "Requires a positive size." : "Requires a distance of zero or more.");
                return;
            }
            (step_ == Step::Size ? s_size_ : s_extension_) = *v;
        }
        first_prompt(ctx);
        return;
    }
    }
}

void BreaklineCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.clear_preview();
    done_ = true;
}

// ---------------------------------------------------------------------------
// FIND (issue #62); TCASE and TXT2MTXT (issue #77)
// ---------------------------------------------------------------------------
void FindCommand::start(CommandContext& ctx) {
    if (ctx.view() != nullptr && ctx.view()->find_dialog()) {
        done_ = true; // the Find and Replace window does the rest
        return;
    }
    ctx.set_prompt("Enter the text to find: ");
}

void FindCommand::submit(CommandContext& ctx) {
    find_.group = ctx.group_id();
    ctx.submit(find_);
    done_ = true;
}

void FindCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    const auto yes_no = [&](bool& into) {
        if (u.empty() || u == "N" || u == "NO") {
            into = false;
        } else if (u == "Y" || u == "YES") {
            into = true;
        } else {
            ctx.echo("Enter Yes or No.");
            return false;
        }
        return true;
    };
    switch (step_) {
    case Step::What:
        if (text.empty()) {
            done_ = true;
            return;
        }
        find_.find = text;
        step_ = Step::With;
        ctx.set_prompt("Enter the replacement text, or Enter to find only: ");
        return;
    case Step::With:
        find_.replace = text;
        find_.do_replace = !text.empty();
        step_ = Step::Case;
        ctx.set_prompt("Match case [Yes/No] <No>: ");
        return;
    case Step::Case:
        if (yes_no(find_.match_case)) {
            step_ = Step::Whole;
            ctx.set_prompt("Find whole words only [Yes/No] <No>: ");
        }
        return;
    case Step::Whole:
        if (!yes_no(find_.whole_word)) {
            return;
        }
        if (ctx.has_selection()) {
            step_ = Step::Where;
            ctx.set_prompt("Find where [Selection/Entire drawing] <Entire drawing>: ");
            return;
        }
        submit(ctx);
        return;
    case Step::Where:
        if (u == "S" || u == "SELECTION") {
            find_.selection_only = true;
        } else if (!u.empty() && u != "E" && u != "ENTIRE DRAWING" && u != "ENTIRE") {
            ctx.echo("Enter Selection or Entire drawing.");
            return;
        }
        submit(ctx);
        return;
    }
}

void FindCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void TextCaseCommand::start(CommandContext& ctx) {
    if (ctx.has_selection()) {
        after_selection(ctx);
        return;
    }
    selecting_ = true;
    select_.begin(ctx);
}

void TextCaseCommand::after_selection(CommandContext& ctx) {
    selecting_ = false;
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    ctx.set_prompt("Enter case [Sentence/Lower/Upper/Title/tOggle] <Upper>: ");
}

void TextCaseCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        after_selection(ctx);
    }
}

void TextCaseCommand::input(CommandContext& ctx, const std::string& text) {
    if (selecting_) {
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            after_selection(ctx);
        }
        return;
    }
    using M = core::TextCaseCommand::Mode;
    const std::string u = upper(trimmed(text));
    M mode = M::Upper;
    if (u == "S" || u == "SENTENCE") {
        mode = M::Sentence;
    } else if (u == "L" || u == "LOWER") {
        mode = M::Lower;
    } else if (u == "T" || u == "TITLE") {
        mode = M::Title;
    } else if (u == "O" || u == "TOGGLE") {
        mode = M::Toggle;
    } else if (!u.empty() && u != "U" && u != "UPPER") {
        ctx.echo("Enter Sentence, Lower, Upper, Title or tOggle.");
        return;
    }
    ctx.submit(core::TextCaseCommand{mode, ctx.group_id()});
    done_ = true;
}

void TextCaseCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// Hot grips (issue #54)
// ---------------------------------------------------------------------------
void GripModeCommand::start(CommandContext& ctx) {
    stretching_ = true; // the press on the grip began the engine's drag
    enter(ctx, Mode::Stretch);
}

void GripModeCommand::prompt(CommandContext& ctx) {
    switch (mode_) {
    case Mode::Stretch:
        ctx.echo(copy_ ? "** STRETCH (multiple) **" : "** STRETCH **");
        ctx.set_prompt("Specify stretch point or [Base point/Copy/Undo/eXit]: ");
        return;
    case Mode::Move:
        ctx.echo(copy_ ? "** MOVE (multiple) **" : "** MOVE **");
        ctx.set_prompt("Specify move point or [Base point/Copy/Undo/eXit]: ");
        return;
    case Mode::Rotate:
        ctx.echo(copy_ ? "** ROTATE (multiple) **" : "** ROTATE **");
        ctx.set_prompt("Specify rotation angle or [Base point/Copy/Undo/Reference/eXit]: ");
        return;
    case Mode::Scale:
        ctx.echo(copy_ ? "** SCALE (multiple) **" : "** SCALE **");
        ctx.set_prompt("Specify scale factor or [Base point/Copy/Undo/Reference/eXit]: ");
        return;
    case Mode::Mirror:
        ctx.echo(copy_ ? "** MIRROR (multiple) **" : "** MIRROR **");
        ctx.set_prompt("Specify second point or [Base point/Copy/Undo/eXit]: ");
        return;
    }
}

void GripModeCommand::enter(CommandContext& ctx, Mode m) {
    if (stretching_ && m != Mode::Stretch) {
        ctx.submit(core::GripDragCommand{core::GripDragCommand::Phase::Cancel, {}, 0, {}, 0});
        stretching_ = false;
    } else if (!stretching_ && m == Mode::Stretch) {
        core::GripDragCommand begin = begin_;
        begin.phase = core::GripDragCommand::Phase::Begin;
        ctx.submit(std::move(begin));
        stretching_ = true;
    }
    mode_ = m;
    ctx.set_last_point(base_);
    PreviewSpec pv;
    pv.points = {base_};
    switch (m) {
    case Mode::Stretch:
        pv.kind = PreviewKind::Segment;
        pv.grip_hot = true;
        // One grip of one object, stretched as itself: measured from the object.
        if (begin_.also.empty() && begin_.variant == 0 && begin_.text_move < 0) {
            pv.grip_anchor = anchor_;
            pv.grip_radius = radius_;
        }
        break;
    case Mode::Move:
        pv.kind = PreviewKind::Move;
        break;
    case Mode::Rotate:
        pv.kind = PreviewKind::Rotate;
        break;
    case Mode::Scale:
        pv.kind = PreviewKind::Scale;
        break;
    case Mode::Mirror:
        pv.kind = PreviewKind::Mirror;
        break;
    }
    ctx.set_preview(std::move(pv));
    prompt(ctx);
}

void GripModeCommand::apply(CommandContext& ctx, core::Vec2 p, std::optional<double> typed) {
    if (ctx.ctrl_held() && ctx.input_is_pick() && !copy_) {
        copy_ = true; // Ctrl at the pick: copies, as Copy does
    }
    const std::uint64_t group = ctx.new_group();
    switch (mode_) {
    case Mode::Stretch:
        ctx.submit(core::GripDragCommand{core::GripDragCommand::Phase::Commit, {}, 0, p, group, copy_});
        stretching_ = false;
        break;
    case Mode::Move:
        if (copy_) {
            ctx.submit(core::CopySelectionCommand{p - base_, group});
        } else {
            ctx.submit(core::MoveSelectionCommand{p - base_, group});
        }
        break;
    case Mode::Rotate: {
        const double angle = typed ? core::to_radians(*typed) : std::atan2(p.y - base_.y, p.x - base_.x);
        ctx.submit(core::RotateSelectionCommand{base_, angle, group, copy_});
        break;
    }
    case Mode::Scale: {
        const double f = typed ? *typed : core::distance(p, base_);
        if (f <= 0.0) {
            ctx.echo("Requires a positive scale factor.");
            return;
        }
        ctx.submit(core::ScaleSelectionCommand{base_, f, group, copy_});
        break;
    }
    case Mode::Mirror:
        if (core::distance(p, base_) < 1e-12) {
            ctx.echo("The mirror line needs two different points.");
            return;
        }
        ctx.submit(core::MirrorSelectionCommand{base_, p, !copy_, group});
        break;
    }
    ++copies_;
    if (!copy_) {
        ctx.clear_preview();
        done_ = true;
        return;
    }
    if (mode_ == Mode::Stretch) {
        enter(ctx, Mode::Stretch); // a fresh drag for the next one
    }
}

void GripModeCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    if (asking_base_) {
        if (const auto p = read_point(ctx, text)) {
            base_ = *p;
            asking_base_ = false;
            enter(ctx, mode_);
        }
        return;
    }
    if (t.empty()) {
        // Enter or Space: the next mode.
        enter(ctx, mode_ == Mode::Mirror ? Mode::Stretch : static_cast<Mode>(static_cast<int>(mode_) + 1));
        return;
    }
    if (u == "X" || u == "EXIT") {
        cancel(ctx);
        return;
    }
    if (u == "B" || u == "BASE" || u == "BASE POINT") {
        if (mode_ == Mode::Stretch) {
            ctx.echo("STRETCH moves the grip itself; a base point is for MOVE, ROTATE, SCALE and MIRROR.");
            return;
        }
        asking_base_ = true;
        ctx.set_prompt("Specify base point: ");
        return;
    }
    if (ref_step_ != 0) {
        // Reference: the angle or length there is, then the one wanted -- typed, or a point
        // (its angle or distance from the base point).
        const bool rot = mode_ == Mode::Rotate;
        double v = 0.0;
        if (t.empty()) {
            v = ref_step_ == 1 ? (rot ? 0.0 : 1.0) : ref_value_;
        } else if (t.find(',') == std::string::npos && !ctx.input_is_pick() && parse_number(t, v)) {
            // typed
        } else if (const auto p = read_point(ctx, text)) {
            v = rot ? core::to_degrees(std::atan2(p->y - base_.y, p->x - base_.x)) : core::distance(*p, base_);
        } else {
            return;
        }
        if (ref_step_ == 1) {
            if (!rot && v <= 0.0) {
                ctx.echo("Requires a positive length.");
                return;
            }
            ref_value_ = v;
            ref_step_ = 2;
            ctx.set_prompt(rot ? "Specify new angle <0>: " : "Specify new length <1.0000>: ");
            return;
        }
        ref_step_ = 0;
        if (!rot && v <= 0.0) {
            ctx.echo("Requires a positive length.");
            prompt(ctx);
            return;
        }
        apply(ctx, base_, rot ? v - ref_value_ : v / ref_value_);
        if (!done_) {
            prompt(ctx);
        }
        return;
    }
    if (u == "C" || u == "COPY") {
        copy_ = true;
        prompt(ctx);
        return;
    }
    if (u == "U" || u == "UNDO") {
        if (copies_ == 0) {
            ctx.echo("Nothing to undo.");
        } else {
            ctx.submit(core::UndoLastGroupCommand{ctx.group_id()});
            --copies_;
        }
        prompt(ctx);
        return;
    }
    if ((u == "R" || u == "REFERENCE") && (mode_ == Mode::Rotate || mode_ == Mode::Scale)) {
        ref_step_ = 1;
        ctx.set_prompt(mode_ == Mode::Rotate ? "Specify reference angle <0>: " : "Specify reference length <1.0000>: ");
        return;
    }
    if ((mode_ == Mode::Rotate || mode_ == Mode::Scale) && t.find(',') == std::string::npos && !ctx.input_is_pick()) {
        double v = 0.0;
        if (parse_number(t, v)) {
            apply(ctx, base_, v);
            return;
        }
    }
    if (const auto p = read_point(ctx, text)) {
        apply(ctx, *p, std::nullopt);
    }
}

void GripModeCommand::cancel(CommandContext& ctx) {
    if (stretching_) {
        ctx.submit(core::GripDragCommand{core::GripDragCommand::Phase::Cancel, {}, 0, {}, 0});
        stretching_ = false;
    }
    ctx.clear_preview();
    done_ = true;
}

// ---------------------------------------------------------------------------
// ADDSELECTED (issue #45)
// ---------------------------------------------------------------------------
void AddSelectedCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Select object: ");
}

void AddSelectedCommand::after(CommandContext& ctx) {
    if (sub_ && sub_->done()) {
        ctx.submit(core::PropsFromPickCommand{{}, 0.0, true}); // the current properties back
        done_ = true;
    }
}

void AddSelectedCommand::input(CommandContext& ctx, const std::string& text) {
    if (sub_) {
        sub_->input(ctx, text);
        after(ctx);
        return;
    }
    if (trimmed(text).empty()) {
        done_ = true;
        return;
    }
    const std::optional<core::EntityKind> kind = ctx.hovered_kind();
    const auto p = read_point(ctx, text);
    if (!p) {
        return;
    }
    using K = core::EntityKind;
    const char* alias = nullptr;
    if (kind) {
        switch (*kind) {
        case K::Line: alias = "LINE"; break;
        case K::Polyline: alias = "PLINE"; break;
        case K::Circle: alias = "CIRCLE"; break;
        case K::Arc: alias = "ARC"; break;
        case K::Ellipse: alias = "ELLIPSE"; break;
        case K::Spline: alias = "SPLINE"; break;
        case K::Point: alias = "POINT"; break;
        case K::Text: alias = "TEXT"; break;
        case K::MText: alias = "MTEXT"; break;
        case K::Hatch: alias = "HATCH"; break;
        case K::Dimension: alias = "DIM"; break;
        case K::Leader: alias = "LEADER"; break;
        case K::MLeader: alias = "MLEADER"; break;
        case K::Insert: alias = "INSERT"; break;
        case K::Xline: alias = "XLINE"; break;
        case K::Table: alias = "TABLE"; break;
        default: break;
        }
    }
    if (alias == nullptr) {
        ctx.echo(kind ? "ADDSELECTED does not draw that kind of object." : "No object found.");
        return;
    }
    sub_ = ctx.make_command(alias);
    if (!sub_) {
        done_ = true;
        return;
    }
    ctx.submit(core::PropsFromPickCommand{*p, ctx.pick_radius(), false});
    ctx.echo("Command: " + sub_->name());
    sub_->start(ctx);
    after(ctx);
}

void AddSelectedCommand::selection_gesture(CommandContext& ctx) {
    if (sub_) {
        sub_->selection_gesture(ctx);
        after(ctx);
    }
}

void AddSelectedCommand::freehand(CommandContext& ctx, const std::vector<core::Vec2>& path) {
    if (sub_) {
        sub_->freehand(ctx, path);
        after(ctx);
    }
}

void AddSelectedCommand::cancel(CommandContext& ctx) {
    if (sub_) {
        sub_->cancel(ctx);
        ctx.submit(core::PropsFromPickCommand{{}, 0.0, true});
    } else {
        ctx.echo("*Cancel*");
    }
    done_ = true;
}

// ---------------------------------------------------------------------------
// MLEADERALIGN (issue #61)
// ---------------------------------------------------------------------------
void AlignSpaceUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.active_space() == 0) {
        ctx.echo("ALIGNSPACE aligns a viewport on a layout: switch to a layout tab first.");
        done_ = true;
        return;
    }
    ctx.set_prompt("Specify first alignment point in model space: ");
}

void AlignSpaceUiCommand::input(CommandContext& ctx, const std::string& text) {
    const bool enter = trimmed(text).empty();
    const auto point = [&]() -> std::optional<core::Vec2> { return read_point(ctx, text); };
    switch (step_) {
    case Step::Model1:
        if (const auto p = point()) {
            cmd_.model1 = *p;
            ctx.set_last_point(*p);
            step_ = Step::Model2;
            ctx.set_prompt("Specify second alignment point in model space or <continue>: ");
        }
        return;
    case Step::Model2:
        if (!enter) {
            const auto p = point();
            if (!p) {
                return;
            }
            cmd_.model2 = *p;
        }
        step_ = Step::Paper1;
        ctx.set_prompt("Specify first alignment point in paper space: ");
        return;
    case Step::Paper1:
        if (const auto p = point()) {
            cmd_.paper1 = *p;
            ctx.set_last_point(*p);
            if (!cmd_.model2) {
                cmd_.group = ctx.group_id();
                ctx.submit(cmd_);
                done_ = true;
                return;
            }
            step_ = Step::Paper2;
            ctx.set_prompt("Specify second alignment point in paper space or <continue>: ");
        }
        return;
    case Step::Paper2:
        if (!enter) {
            const auto p = point();
            if (!p) {
                return;
            }
            cmd_.paper2 = *p;
        }
        cmd_.group = ctx.group_id();
        ctx.submit(cmd_);
        done_ = true;
        return;
    }
}

void AlignSpaceUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void RTextCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    option_prompt(ctx);
}

void RTextCommand::option_prompt(CommandContext& ctx) {
    step_ = Step::Option;
    ctx.set_prompt("Enter an option [Style/Height/Rotation/File/Diesel] <File>: ");
}

void RTextCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Option:
        if (u == "S" || u == "STYLE") {
            step_ = Step::Style;
            ctx.set_prompt("Enter text style name <current>: ");
        } else if (u == "H" || u == "HEIGHT") {
            step_ = Step::Height;
            ctx.set_prompt("Specify height <" + fmt4(s_height_) + ">: ");
        } else if (u == "R" || u == "ROTATION") {
            step_ = Step::Rotation;
            ctx.set_prompt("Specify rotation of text <" + fmt4(core::to_degrees(s_rotation_)) + ">: ");
        } else if (u == "D" || u == "DIESEL") {
            step_ = Step::Diesel;
            ctx.set_prompt("Enter a DIESEL expression: ");
        } else if (t.empty() || u == "F" || u == "FILE") {
            step_ = Step::File;
            ctx.set_prompt("Enter file name: ");
        } else {
            ctx.echo("Invalid option keyword.");
        }
        return;
    case Step::Style:
        ctx.echo("RText takes the current text style.");
        option_prompt(ctx);
        return;
    case Step::Height:
    case Step::Rotation: {
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            if (!v || (step_ == Step::Height && *v <= 0.0)) {
                ctx.echo(step_ == Step::Height ? "Requires a positive number." : "Requires an angle in degrees.");
                return;
            }
            (step_ == Step::Height ? s_height_ : s_rotation_) = step_ == Step::Height ? *v : core::to_radians(*v);
        }
        option_prompt(ctx);
        return;
    }
    case Step::File:
    case Step::Diesel:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (step_ == Step::File) {
            std::string path = t;
            if (path.size() >= 2 && path.front() == '"' && path.back() == '"') {
                path = path.substr(1, path.size() - 2);
            }
            if (!std::filesystem::exists(path)) {
                ctx.echo("Cannot find \"" + path + "\".");
                return;
            }
            field_ = "%<\\RText \"" + path + "\">%";
        } else {
            field_ = "%<\\AcDiesel " + t + ">%";
        }
        step_ = Step::Point;
        ctx.set_prompt("Specify start point of RText: ");
        return;
    case Step::Point:
        if (const auto p = read_point(ctx, text)) {
            core::MTextBlock b;
            b.pos = *p;
            b.height = s_height_;
            b.rotation = s_rotation_ + ctx.ucs().angle;
            ctx.submit(core::AddMTextCommand{b, field_, ctx.group_id()});
            done_ = true;
        }
        return;
    }
}

void RTextCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void SuperHatchUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Enter a pattern type [Block/Wipeout/Select existing] <Block>: ");
}

void SuperHatchUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    const auto point_prompt = [&] {
        step_ = Step::Point;
        ctx.set_prompt("Specify an internal point: ");
    };
    switch (step_) {
    case Step::Type:
        if (u == "W" || u == "WIPEOUT") {
            cmd_.wipeout = true;
            point_prompt();
        } else if (u == "S" || u == "SELECT EXISTING") {
            step_ = Step::Existing;
            ctx.set_prompt("Select a block reference or an image: ");
        } else if (t.empty() || u == "B" || u == "BLOCK") {
            step_ = Step::Block;
            ctx.set_prompt(s_block_.empty() ? std::string("Enter block name or [?]: ")
                                            : "Enter block name or [?] <" + s_block_ + ">: ");
        } else {
            ctx.echo("Invalid option keyword.");
        }
        return;
    case Step::Block: {
        if (t == "?") {
            std::string list;
            for (const std::string& n : ctx.block_names()) {
                if (!n.empty() && n.front() != '*') {
                    list += (list.empty() ? "" : ", ") + n;
                }
            }
            ctx.echo(list.empty() ? std::string("The drawing has no blocks.") : list);
            return;
        }
        const std::string name = t.empty() ? s_block_ : t;
        const std::vector<std::string> names = ctx.block_names();
        const auto it = std::find_if(names.begin(), names.end(),
                                     [&](const std::string& n) { return !name.empty() && core::same_table_name(n, name); });
        if (it == names.end()) {
            ctx.echo(name.empty() ? std::string("Enter a block name.") : "Block \"" + name + "\" not found.");
            return;
        }
        s_block_ = *it;
        cmd_.block = *it;
        step_ = Step::Scale;
        ctx.set_prompt("Specify block scale <" + fmt4(s_scale_) + ">: ");
        return;
    }
    case Step::Scale: {
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            if (!v || *v <= 0.0) {
                ctx.echo("Requires a positive number.");
                return;
            }
            s_scale_ = *v;
        }
        cmd_.scale = s_scale_;
        step_ = Step::Rotation;
        ctx.set_prompt("Specify rotation angle <0>: ");
        return;
    }
    case Step::Rotation: {
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            if (!v) {
                ctx.echo("Requires an angle in degrees.");
                return;
            }
            cmd_.rotation = core::to_radians(*v);
        }
        point_prompt();
        return;
    }
    case Step::Existing:
        if (const auto p = read_point(ctx, text)) {
            cmd_.tile_pick = *p;
            cmd_.pick_radius = ctx.pick_radius();
            point_prompt();
        }
        return;
    case Step::Point:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            cmd_.at = *p;
            cmd_.group = ctx.new_group();
            ctx.submit(cmd_);
        }
        return;
    }
}

void SuperHatchUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void ArcTextUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Select an arc: ");
}

void ArcTextUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Arc:
        if (ctx.input_is_pick() && ctx.hovered_kind() && *ctx.hovered_kind() != core::EntityKind::Arc) {
            ctx.echo("The object selected is not an arc.");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            cmd_.pick = *p;
            cmd_.pick_radius = ctx.pick_radius();
            step_ = Step::Text;
            ctx.set_prompt("Enter text: ");
        }
        return;
    case Step::Text:
        if (text.empty()) {
            done_ = true;
            return;
        }
        cmd_.content = text;
        step_ = Step::Height;
        ctx.set_prompt("Specify text height <" + fmt4(s_height_) + ">: ");
        return;
    case Step::Height: {
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            if (!v || *v <= 0.0) {
                ctx.echo("Requires a positive number.");
                return;
            }
            s_height_ = *v;
        }
        cmd_.height = s_height_;
        step_ = Step::Position;
        ctx.set_prompt("Specify position [Outward/Inward] <Outward>: ");
        return;
    }
    case Step::Position:
        if (u == "I" || u == "INWARD") {
            cmd_.inward = true;
        } else if (!t.empty() && u != "O" && u != "OUTWARD") {
            ctx.echo("Invalid option keyword.");
            return;
        }
        step_ = Step::Align;
        ctx.set_prompt("Specify alignment [Fit/Left/Right/Center] <Fit>: ");
        return;
    case Step::Align:
        if (u == "L" || u == "LEFT") {
            cmd_.align = 1;
        } else if (u == "R" || u == "RIGHT") {
            cmd_.align = 2;
        } else if (u == "C" || u == "CENTER") {
            cmd_.align = 3;
        } else if (!t.empty() && u != "F" && u != "FIT") {
            ctx.echo("Invalid option keyword.");
            return;
        }
        step_ = Step::Offset;
        ctx.set_prompt("Specify offset from arc <0>: ");
        return;
    case Step::Offset: {
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            if (!v || *v < 0.0) {
                ctx.echo("Requires a number, 0 or more.");
                return;
            }
            cmd_.offset = *v;
        }
        cmd_.group = ctx.group_id();
        ctx.submit(cmd_);
        done_ = true;
        return;
    }
    }
}

void ArcTextUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void LayoutMergeCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter layout name(s) to merge, separated by commas, or [*] <*>: ");
}

void LayoutMergeCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::vector<std::string> names = ctx.layout_names();
    if (!asked_from_) {
        from_.clear();
        if (t.empty() || t == "*") {
            from_ = names; // all of them: one is the destination, the rest merge into it
        } else {
            std::size_t start = 0;
            while (start <= t.size()) {
                const std::size_t comma = t.find(',', start);
                std::string n = trimmed(t.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
                if (!n.empty()) {
                    const auto it = std::find_if(names.begin(), names.end(),
                                                 [&](const std::string& x) { return core::same_table_name(x, n); });
                    if (it == names.end()) {
                        ctx.echo("No layout named \"" + n + "\".");
                        return;
                    }
                    from_.push_back(*it);
                }
                if (comma == std::string::npos) {
                    break;
                }
                start = comma + 1;
            }
        }
        if (from_.empty()) {
            ctx.echo("No layouts to merge.");
            done_ = true;
            return;
        }
        asked_from_ = true;
        ctx.set_prompt("Enter destination layout name or [Current] <Current>: ");
        return;
    }
    std::string to;
    const std::string u = upper(t);
    if (!t.empty() && u != "C" && u != "CURRENT") {
        const auto it = std::find_if(names.begin(), names.end(), [&](const std::string& x) { return core::same_table_name(x, t); });
        if (it == names.end()) {
            ctx.echo("No layout named \"" + t + "\".");
            return;
        }
        to = *it;
    }
    const std::uint64_t group = ctx.group_id();
    for (const std::string& n : from_) {
        if (!to.empty() && core::same_table_name(n, to)) {
            continue; // the destination itself
        }
        ctx.submit(core::LayoutCommand{core::LayoutCommand::Op::Merge, n, to, group});
    }
    ctx.echo("UNDO does not bring a merged layout back.");
    done_ = true;
}

void LayoutMergeCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void MLeaderCollectCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.has_selection()) {
        location_prompt(ctx);
        return;
    }
    select_.begin(ctx, "Select multileaders: ");
}

void MLeaderCollectCommand::location_prompt(CommandContext& ctx) {
    step_ = Step::Location;
    ctx.set_prompt(std::string("Specify collected multileader location or [Vertical/Horizontal/Wrap] <") +
                   (s_collect_ == 1 ? "Vertical" : s_collect_ >= 2 ? "Wrap" : "Horizontal") + ">: ");
}

void MLeaderCollectCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        if (!ctx.has_selection()) {
            done_ = true;
            return;
        }
        location_prompt(ctx);
    }
}

void MLeaderCollectCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            if (!ctx.has_selection()) {
                done_ = true;
                return;
            }
            location_prompt(ctx);
        }
        return;
    case Step::Location:
        if (u == "V" || u == "VERTICAL") {
            s_collect_ = 1;
            location_prompt(ctx);
            return;
        }
        if (u == "H" || u == "HORIZONTAL") {
            s_collect_ = 0;
            location_prompt(ctx);
            return;
        }
        if (u == "W" || u == "WRAP") {
            step_ = Step::Wrap;
            ctx.set_prompt("Specify wrap width or [Number]: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            ctx.submit(core::CollectMLeadersCommand{*p, s_collect_, ctx.group_id()});
            done_ = true;
        }
        return;
    case Step::Wrap:
        if (u == "N" || u == "NUMBER") {
            step_ = Step::Number;
            ctx.set_prompt("Enter the maximum number of blocks per row <" +
                           std::to_string(s_collect_ >= 2 ? s_collect_ : 2) + ">: ");
            return;
        }
        ctx.echo("Enter Number: a wrap is the number of blocks a row.");
        return;
    case Step::Number: {
        int n = s_collect_ >= 2 ? s_collect_ : 2;
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            if (!v || *v < 2.0 || *v > 99.0 || *v != std::floor(*v)) {
                ctx.echo("Requires a whole number from 2 to 99.");
                return;
            }
            n = static_cast<int>(*v);
        }
        s_collect_ = static_cast<std::uint8_t>(n);
        location_prompt(ctx);
        return;
    }
    }
}

void MLeaderCollectCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.clear_preview();
    done_ = true;
}

void MLeaderAlignUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.has_selection()) {
        base_prompt(ctx);
        return;
    }
    step_ = Step::Select;
    select_.begin(ctx, "Select multileaders: ");
}

void MLeaderAlignUiCommand::base_prompt(CommandContext& ctx) {
    static constexpr const char* kModes[4] = {"Use current spacing", "Specify spacing", "Distribute", "Parallel"};
    ctx.echo(std::string("Current mode: ") + kModes[static_cast<int>(s_mode_)]);
    if (s_mode_ == Mode::Distribute) {
        step_ = Step::First;
        ctx.set_prompt("Specify first point or [Options]: ");
        return;
    }
    step_ = Step::Base;
    ctx.set_prompt("Select multileader to align to or [Options]: ");
}

void MLeaderAlignUiCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        if (!ctx.has_selection()) {
            done_ = true;
            return;
        }
        base_prompt(ctx);
    }
}

void MLeaderAlignUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    switch (step_) {
    case Step::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            if (!ctx.has_selection()) {
                done_ = true;
                return;
            }
            base_prompt(ctx);
        }
        return;
    case Step::Base:
    case Step::First:
        if (u.empty()) {
            done_ = true;
            return;
        }
        if (u == "O" || u == "OPTIONS") {
            step_ = Step::Option;
            ctx.set_prompt("Enter an option [Distribute/make leader segments Parallel/specify Spacing/Use current] "
                           "<Use current>: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            ctx.set_last_point(*p);
            if (step_ == Step::First) {
                first_ = *p;
                step_ = Step::Second;
                ctx.set_preview(PreviewSpec{PreviewKind::Segment, {*p}});
                ctx.set_prompt("Specify second point: ");
                return;
            }
            base_ = *p;
            if (s_mode_ == Mode::Parallel) {
                core::MLeaderAlignCommand c{base_, ctx.pick_radius(), {}, ctx.group_id()};
                c.mode = Mode::Parallel;
                ctx.submit(c);
                done_ = true;
                return;
            }
            step_ = Step::Direction;
            ctx.set_preview(PreviewSpec{PreviewKind::Segment, {*p}});
            ctx.set_prompt("Specify direction: ");
        }
        return;
    case Step::Option:
        if (u == "D" || u == "DISTRIBUTE") {
            s_mode_ = Mode::Distribute;
        } else if (u == "P" || u == "PARALLEL") {
            s_mode_ = Mode::Parallel;
        } else if (u == "S" || u == "SPACING") {
            step_ = Step::Spacing;
            ctx.set_prompt("Specify spacing <" + fmt4(s_spacing_) + ">: ");
            return;
        } else if (u.empty() || u == "U" || u == "USE CURRENT") {
            s_mode_ = Mode::UseCurrent;
        } else {
            ctx.echo("Invalid option keyword.");
            return;
        }
        base_prompt(ctx);
        return;
    case Step::Spacing:
        if (!u.empty()) {
            const std::optional<double> v = parse_number(u);
            if (!v || *v < 0.0) {
                ctx.echo("Requires a spacing of zero or more.");
                return;
            }
            s_spacing_ = *v;
        }
        s_mode_ = Mode::Spacing;
        base_prompt(ctx);
        return;
    case Step::Second:
        if (const auto p = read_point(ctx, text)) {
            ctx.clear_preview();
            core::MLeaderAlignCommand c{};
            c.mode = Mode::Distribute;
            c.from = first_;
            c.to = *p;
            c.group = ctx.group_id();
            ctx.submit(c);
            done_ = true;
        }
        return;
    case Step::Direction:
        if (const auto p = read_point(ctx, text)) {
            ctx.clear_preview();
            core::MLeaderAlignCommand c{base_, ctx.pick_radius(), *p, ctx.group_id()};
            c.mode = s_mode_;
            c.spacing = s_spacing_;
            ctx.submit(c);
            done_ = true;
        }
        return;
    }
}

void MLeaderAlignUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.clear_preview();
    done_ = true;
}

// ---------------------------------------------------------------------------
// -DWGUNITS (issue #81)
// ---------------------------------------------------------------------------
namespace {
// -DWGUNITS's six units, as INSUNITS codes.
constexpr std::uint8_t kDwgUnits[] = {1, 2, 4, 5, 14, 6};
constexpr const char* kDwgUnitNames[] = {"Inches", "Feet", "Millimeters", "Centimeters", "Decimeters", "Meters"};
} // namespace

void DwgUnitsCommand::start(CommandContext& ctx) {
    units_ = ctx.units();
    from_ = units_.insunits;
    step_ = Step::Unit;
    ask(ctx);
}

void DwgUnitsCommand::ask(CommandContext& ctx) {
    switch (step_) {
    case Step::Unit: {
        ctx.echo("Drawing units:");
        int cur = 3;
        for (int i = 0; i < 6; ++i) {
            ctx.echo("  " + std::to_string(i + 1) + ". " + kDwgUnitNames[i]);
            cur = kDwgUnits[i] == units_.insunits ? i + 1 : cur;
        }
        ctx.set_prompt("Unit for length <" + std::to_string(cur) + ">: ");
        return;
    }
    case Step::Format:
        ctx.echo("Linear display format:");
        ctx.echo("  1. Scientific  2. Decimal  3. Engineering  4. Architectural  5. Fractional");
        ctx.set_prompt("Linear display format <" + std::to_string(static_cast<int>(units_.linear)) + ">: ");
        return;
    case Step::Precision:
        ctx.set_prompt("Linear display precision <" + std::to_string(units_.linear_precision) + ">: ");
        return;
    case Step::InsertScale:
        ctx.set_prompt("Scale objects from other drawings upon insert? [Yes/No] <Yes>: ");
        return;
    case Step::Match:
        ctx.set_prompt("Match INSUNITS to drawing units? [Yes/No] <Yes>: ");
        return;
    case Step::Scale:
        ctx.set_prompt("Scale objects in current drawing to reflect change in units? [Yes/No] <Yes>: ");
        return;
    }
}

void DwgUnitsCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    const auto whole = [&](int lo, int hi, int& out) {
        double v = 0.0;
        if (t.empty()) {
            return true;
        }
        if (!parse_number(t, v) || v < lo || v > hi || v != std::floor(v)) {
            ctx.echo("Requires a whole number from " + std::to_string(lo) + " to " + std::to_string(hi) + ".");
            return false;
        }
        out = static_cast<int>(v);
        return true;
    };
    const auto yes_no = [&](bool& out) {
        if (t.empty() || u == "Y" || u == "YES") {
            out = true;
        } else if (u == "N" || u == "NO") {
            out = false;
        } else {
            ctx.echo("Enter Yes or No.");
            return false;
        }
        return true;
    };
    switch (step_) {
    case Step::Unit: {
        int choice = 0;
        if (!whole(1, 6, choice)) {
            return;
        }
        if (choice > 0) {
            units_.insunits = kDwgUnits[choice - 1];
        } else if (units_.insunits == 0) {
            units_.insunits = 4; // Millimeters, the default offered
        }
        step_ = Step::Format;
        break;
    }
    case Step::Format: {
        int f = static_cast<int>(units_.linear);
        if (!whole(1, 5, f)) {
            return;
        }
        units_.linear = static_cast<core::LinearFormat>(f);
        step_ = Step::Precision;
        break;
    }
    case Step::Precision: {
        int p = units_.linear_precision;
        if (!whole(0, 8, p)) {
            return;
        }
        units_.linear_precision = static_cast<std::uint8_t>(p);
        step_ = Step::InsertScale;
        break;
    }
    case Step::InsertScale:
    case Step::Match: {
        bool yes = true;
        if (!yes_no(yes)) {
            return;
        }
        if (!yes) {
            ctx.echo(step_ == Step::InsertScale ? "Objects from other drawings are always scaled by their units here."
                                                : "INSUNITS is the drawing unit here.");
        }
        step_ = step_ == Step::InsertScale ? Step::Match : Step::Scale;
        break;
    }
    case Step::Scale: {
        bool yes = true;
        if (!yes_no(yes)) {
            return;
        }
        const double f = core::units::insunits_factor(from_, units_.insunits);
        if (yes && f != 1.0) {
            ctx.submit(core::ScaleDrawingCommand{f, ctx.group_id()});
        }
        ctx.submit(core::SetUnitsCommand{units_});
        done_ = true;
        return;
    }
    }
    ask(ctx);
}

void DwgUnitsCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// MOCORO and FLATTEN (issue #77), CHANGE and HATCHEDIT (issue #55)
// ---------------------------------------------------------------------------
void MocoroCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.has_selection()) {
        step_ = Step::Base;
        ctx.set_prompt("Base point: ");
        return;
    }
    step_ = Step::Select;
    select_.begin(ctx);
}

void MocoroCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        if (!ctx.has_selection()) {
            done_ = true;
            return;
        }
        step_ = Step::Base;
        ctx.set_prompt("Base point: ");
    }
}

void MocoroCommand::prompt(CommandContext& ctx) {
    step_ = Step::Main;
    ctx.set_last_point(base_);
    PreviewSpec pv;
    pv.points = {base_};
    switch (mode_) {
    case Mode::Move:
        pv.kind = PreviewKind::Move;
        ctx.set_prompt("Second point or [Copy/Base/Rotate/Scale/Undo] <eXit>: ");
        break;
    case Mode::Rotate:
        pv.kind = PreviewKind::Rotate;
        ctx.set_prompt("Rotation angle or [Copy/Base/Move/Scale/Undo] <eXit>: ");
        break;
    case Mode::Scale:
        pv.kind = PreviewKind::Scale;
        ctx.set_prompt("Scale factor or [Copy/Base/Move/Rotate/Undo] <eXit>: ");
        break;
    }
    ctx.set_preview(std::move(pv));
}

void MocoroCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            if (!ctx.has_selection()) {
                done_ = true;
                return;
            }
            step_ = Step::Base;
            ctx.set_prompt("Base point: ");
        }
        return;
    case Step::Base:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            base_ = *p;
            prompt(ctx);
        }
        return;
    case Step::Main:
        break;
    }
    if (new_base_) {
        if (const auto p = read_point(ctx, text)) {
            base_ = *p;
            new_base_ = false;
            prompt(ctx);
        }
        return;
    }
    if (t.empty() || u == "X" || u == "EXIT") {
        ctx.clear_preview();
        done_ = true;
        return;
    }
    if (u == "C" || u == "COPY") {
        copy_ = !copy_;
        ctx.echo(copy_ ? "Copy mode on: the next ones are copies." : "Copy mode off.");
        prompt(ctx);
        return;
    }
    if (u == "B" || u == "BASE") {
        new_base_ = true;
        ctx.set_prompt("Base point: ");
        return;
    }
    if (u == "M" || u == "MOVE" || u == "R" || u == "ROTATE" || u == "S" || u == "SCALE") {
        mode_ = u[0] == 'M' ? Mode::Move : u[0] == 'R' ? Mode::Rotate : Mode::Scale;
        prompt(ctx);
        return;
    }
    if (u == "U" || u == "UNDO") {
        if (ops_ == 0) {
            ctx.echo("Nothing to undo.");
        } else {
            ctx.submit(core::UndoLastGroupCommand{ctx.command_group()});
            --ops_;
        }
        prompt(ctx);
        return;
    }
    std::optional<double> typed;
    if (mode_ != Mode::Move && t.find(',') == std::string::npos && !ctx.input_is_pick()) {
        double v = 0.0;
        if (parse_number(t, v)) {
            typed = v;
        }
    }
    std::optional<core::Vec2> p;
    if (!typed) {
        p = read_point(ctx, text);
        if (!p) {
            return;
        }
    }
    const std::uint64_t group = ctx.new_group();
    switch (mode_) {
    case Mode::Move:
        if (copy_) {
            ctx.submit(core::CopySelectionCommand{*p - base_, group});
        } else {
            ctx.submit(core::MoveSelectionCommand{*p - base_, group});
            base_ = *p; // the objects, and their base, are there now
        }
        break;
    case Mode::Rotate: {
        const double a = typed ? core::to_radians(*typed) : std::atan2(p->y - base_.y, p->x - base_.x);
        ctx.submit(core::RotateSelectionCommand{base_, a, group, copy_});
        break;
    }
    case Mode::Scale: {
        const double f = typed ? *typed : core::distance(*p, base_);
        if (f <= 0.0) {
            ctx.echo("Requires a positive scale factor.");
            return;
        }
        ctx.submit(core::ScaleSelectionCommand{base_, f, group, copy_});
        break;
    }
    }
    ++ops_;
    prompt(ctx);
}

void MocoroCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    ctx.clear_preview();
    done_ = true;
}

void TextCountUiCommand::start(CommandContext& ctx) {
    if (ctx.has_selection()) {
        after(ctx);
        return;
    }
    step_ = Step::Select;
    select_.begin(ctx, "Select objects: ");
}

void TextCountUiCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        after(ctx);
    }
}

void TextCountUiCommand::after(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    step_ = Step::Sort;
    using S = core::TextCountCommand::Sort;
    ctx.set_prompt(std::string("Sort selected objects by [X/Y/Select-order] <") +
                   (s_.sort == S::X ? "X" : s_.sort == S::Y ? "Y" : "Select-order") + ">: ");
}

void TextCountUiCommand::submit(CommandContext& ctx) {
    core::TextCountCommand c = s_;
    c.group = ctx.group_id();
    ctx.submit(std::move(c));
    done_ = true;
}

void TextCountUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    using S = core::TextCountCommand::Sort;
    using P = core::TextCountCommand::Place;
    switch (step_) {
    case Step::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            after(ctx);
        }
        return;
    case Step::Sort:
        if (u == "X") {
            s_.sort = S::X;
        } else if (u == "Y") {
            s_.sort = S::Y;
        } else if (u == "S" || u == "SELECT-ORDER") {
            s_.sort = S::Selected;
        } else if (!t.empty()) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        step_ = Step::Numbers;
        ctx.set_prompt("Specify starting number and increment (Start,increment) <" + std::to_string(s_.start) + "," +
                       std::to_string(s_.step) + ">: ");
        return;
    case Step::Numbers:
        if (!t.empty()) {
            long long a = 0;
            long long b = 1;
            char tail = 0;
            const int got = std::sscanf(t.c_str(), "%lld , %lld %c", &a, &b, &tail);
            if (got < 1 || got > 2) {
                ctx.echo("Enter the starting number, or the starting number and the increment, as whole numbers.");
                return;
            }
            s_.start = a;
            if (got == 2) {
                s_.step = b;
            }
        }
        step_ = Step::Place;
        ctx.set_prompt(std::string("Placement of numbers in text [Overwrite/Prefix/Suffix/Find&replace..] <") +
                       (s_.place == P::Overwrite ? "Overwrite"
                        : s_.place == P::Suffix  ? "Suffix"
                        : s_.place == P::Replace ? "Find&replace.."
                                                 : "Prefix") +
                       ">: ");
        return;
    case Step::Place:
        if (u == "O" || u == "OVERWRITE") {
            s_.place = P::Overwrite;
        } else if (u == "P" || u == "PREFIX") {
            s_.place = P::Prefix;
        } else if (u == "S" || u == "SUFFIX") {
            s_.place = P::Suffix;
        } else if (u == "F" || u.starts_with("FIND")) {
            s_.place = P::Replace;
        } else if (!t.empty()) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        if (s_.place == P::Replace) {
            step_ = Step::Find;
            ctx.set_prompt(s_.find.empty() ? std::string("Enter search string: ")
                                           : "Enter search string <" + s_.find + ">: ");
            return;
        }
        submit(ctx);
        return;
    case Step::Find:
        if (!t.empty()) {
            s_.find = t;
        }
        if (s_.find.empty()) {
            ctx.echo("Enter the text the numbers replace.");
            return;
        }
        submit(ctx);
        return;
    }
}

void TextCountUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void TextFitUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Select Text to stretch or shrink: ");
}

void TextFitUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Pick:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            c_.pick = *p;
            c_.radius = ctx.pick_radius();
            step_ = Step::End;
            ctx.set_prompt("Specify end point or [Start point]: ");
        }
        return;
    case Step::End:
    case Step::EndAfterStart:
        if (step_ == Step::End && (u == "S" || u == "START" || u == "START POINT")) {
            step_ = Step::Start;
            ctx.set_prompt("Specify new starting point: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            c_.end = *p;
            c_.group = ctx.group_id();
            ctx.submit(c_);
            done_ = true;
        }
        return;
    case Step::Start:
        if (const auto p = read_point(ctx, text)) {
            c_.start = *p;
            step_ = Step::EndAfterStart;
            ctx.set_prompt("Specify end point: ");
        }
        return;
    }
}

void TextFitUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void GlobalAttEditUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Select block or attribute [Block name]: ");
}

void GlobalAttEditUiCommand::ask_tag(CommandContext& ctx) {
    step_ = Step::Tag;
    if (!c_.block.empty()) {
        std::string tags;
        for (const core::BlockAttDefInfo& a : ctx.block_attdefs(c_.block)) {
            tags += " " + a.tag;
        }
        ctx.echo("Known tag names for block:" + (tags.empty() ? std::string(" (none)") : tags));
    }
    ctx.set_prompt("Select attribute or type attribute name: ");
}

void GlobalAttEditUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Pick:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "B" || u == "BLOCK" || u == "BLOCK NAME") {
            step_ = Step::BlockName;
            ctx.set_prompt("Enter block name: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            c_.pick = *p;
            c_.radius = ctx.pick_radius();
            ask_tag(ctx);
        }
        return;
    case Step::BlockName: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        bool known = false;
        for (const std::string& n : ctx.block_names()) {
            if (upper(n) == u) {
                c_.block = n;
                known = true;
            }
        }
        if (!known) {
            ctx.echo("Block \"" + t + "\" not found.");
            return;
        }
        ask_tag(ctx);
        return;
    }
    case Step::Tag:
        if (t.empty()) {
            done_ = true;
            return;
        }
        c_.tag = t;
        step_ = Step::Value;
        ctx.set_prompt("Enter new text: ");
        return;
    case Step::Value:
        c_.value = t;
        if (!c_.pick) {
            c_.group = ctx.group_id(); // by name: every reference
            ctx.submit(c_);
            done_ = true;
            return;
        }
        step_ = Step::All;
        ctx.set_prompt("Process all of them? [Yes/No] <Yes>: ");
        return;
    case Step::All:
        if (u == "N" || u == "NO") {
            c_.all = false;
        } else if (!t.empty() && u != "Y" && u != "YES") {
            ctx.echo("Enter Yes or No.");
            return;
        }
        c_.group = ctx.group_id();
        ctx.submit(c_);
        done_ = true;
        return;
    }
}

void GlobalAttEditUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void VpScaleUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.mspace_active()) {
        // Inside a viewport: its own scale, with nothing to pick.
        ctx.submit(core::VpScaleQueryCommand{});
        done_ = true;
        return;
    }
    ctx.set_prompt("Select the viewport to list the scale: ");
}

void VpScaleUiCommand::input(CommandContext& ctx, const std::string& text) {
    if (trimmed(text).empty()) {
        done_ = true;
        return;
    }
    if (const auto p = read_point(ctx, text)) {
        ctx.submit(core::VpScaleQueryCommand{*p, ctx.pick_radius()});
        done_ = true;
    }
}

void VpScaleUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void TextExplodeUiCommand::start(CommandContext& ctx) {
    if (ctx.has_selection()) {
        after(ctx);
        return;
    }
    select_.begin(ctx, "Select objects: ");
}

void TextExplodeUiCommand::after(CommandContext& ctx) {
    if (ctx.has_selection()) {
        ctx.submit(core::TextExplodeCommand{ctx.group_id()});
    }
    done_ = true;
}

void TextExplodeUiCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        after(ctx);
    }
}

void TextExplodeUiCommand::input(CommandContext& ctx, const std::string& text) {
    if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
        after(ctx);
    }
}

void TextExplodeUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void FlattenUiCommand::start(CommandContext& ctx) {
    if (ctx.has_selection()) {
        after(ctx);
        return;
    }
    selecting_ = true;
    select_.begin(ctx, "Select objects to convert to 2d: ");
}

void FlattenUiCommand::after(CommandContext& ctx) {
    selecting_ = false;
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    asked_ = true;
    ctx.set_prompt("Remove hidden lines? <No>: ");
}

void FlattenUiCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        after(ctx);
    }
}

void FlattenUiCommand::input(CommandContext& ctx, const std::string& text) {
    if (selecting_) {
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            after(ctx);
        }
        return;
    }
    const std::string u = upper(trimmed(text));
    if (u == "Y" || u == "YES") {
        ctx.echo("The drawing has no hidden lines to remove; everything stays.");
    } else if (!u.empty() && u != "N" && u != "NO") {
        ctx.echo("Enter Yes or No.");
        return;
    }
    ctx.submit(core::FlattenCommand{ctx.group_id()});
    done_ = true;
}

void FlattenUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void ChangeUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.has_selection()) {
        after_selection(ctx);
        return;
    }
    step_ = Step::Select;
    select_.begin(ctx);
}

void ChangeUiCommand::after_selection(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    step_ = Step::Point;
    ctx.set_prompt("Specify change point or [Properties]: ");
}

void ChangeUiCommand::selection_gesture(CommandContext& ctx) {
    if (sub_) {
        sub_->selection_gesture(ctx);
        done_ = sub_->done();
        return;
    }
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        after_selection(ctx);
    }
}

void ChangeUiCommand::next(CommandContext& ctx, Step from) {
    // The text prompts when texts are selected, the block ones when blocks are, then done.
    const std::uint32_t kinds = ctx.selection_kinds();
    const bool texts = (kinds & (1u << static_cast<unsigned>(core::EntityKind::Text))) != 0;
    const bool blocks = (kinds & (1u << static_cast<unsigned>(core::EntityKind::Insert))) != 0;
    const auto ask = [&](Step s) {
        step_ = s;
        switch (s) {
        case Step::TextPos:
            ctx.set_prompt("Specify new text insertion point <no change>: ");
            return;
        case Step::TextStyle:
            ctx.set_prompt("Enter new text style <no change>: ");
            return;
        case Step::TextHeight:
            ctx.set_prompt("Specify new height <no change>: ");
            return;
        case Step::TextRotation:
            ctx.set_prompt("Specify new rotation angle <no change>: ");
            return;
        case Step::TextContent:
            ctx.set_prompt("Enter new text <no change>: ");
            return;
        case Step::BlockPos:
            ctx.set_prompt("Specify new block insertion point <no change>: ");
            return;
        case Step::BlockRotation:
            ctx.set_prompt("Specify new block rotation angle <no change>: ");
            return;
        default:
            return;
        }
    };
    switch (from) {
    case Step::Point:
        if (texts) {
            ask(Step::TextPos);
            return;
        }
        [[fallthrough]];
    case Step::TextContent:
        if (blocks) {
            ask(Step::BlockPos);
            return;
        }
        break;
    case Step::TextPos:
        ask(Step::TextStyle);
        return;
    case Step::TextStyle:
        ask(Step::TextHeight);
        return;
    case Step::TextHeight:
        ask(Step::TextRotation);
        return;
    case Step::TextRotation:
        ask(Step::TextContent);
        return;
    case Step::BlockPos:
        ask(Step::BlockRotation);
        return;
    default:
        break;
    }
    change_.group = ctx.group_id();
    ctx.submit(change_);
    done_ = true;
}

void ChangeUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            after_selection(ctx);
        }
        return;
    case Step::Sub:
        sub_->input(ctx, text);
        done_ = sub_->done();
        return;
    case Step::Point:
        if (u == "P" || u == "PROPERTIES") {
            sub_ = ctx.make_command("CHPROP");
            if (!sub_) {
                done_ = true;
                return;
            }
            step_ = Step::Sub;
            sub_->start(ctx);
            done_ = sub_->done();
            return;
        }
        if (!t.empty()) {
            const auto p = read_point(ctx, text);
            if (!p) {
                return;
            }
            change_.point = *p;
        }
        next(ctx, Step::Point);
        return;
    case Step::TextPos:
    case Step::BlockPos:
        if (!t.empty()) {
            const auto p = read_point(ctx, text);
            if (!p) {
                return;
            }
            (step_ == Step::TextPos ? change_.text_pos : change_.block_pos) = *p;
        }
        next(ctx, step_);
        return;
    case Step::TextStyle:
        if (!t.empty()) {
            change_.text_style = t;
        }
        next(ctx, step_);
        return;
    case Step::TextHeight:
    case Step::TextRotation:
    case Step::BlockRotation:
        if (!t.empty()) {
            double v = 0.0;
            if (!parse_number(t, v) || (step_ == Step::TextHeight && v <= 0.0)) {
                ctx.echo(step_ == Step::TextHeight ? "Requires a positive height." : "Requires an angle.");
                return;
            }
            if (step_ == Step::TextHeight) {
                change_.text_height = v;
            } else {
                (step_ == Step::TextRotation ? change_.text_rotation : change_.block_rotation) = core::to_radians(v);
            }
        }
        next(ctx, step_);
        return;
    case Step::TextContent:
        if (!text.empty()) {
            change_.text_content = text;
        }
        next(ctx, step_);
        return;
    }
}

void ChangeUiCommand::cancel(CommandContext& ctx) {
    if (sub_) {
        sub_->cancel(ctx);
    } else {
        ctx.echo("*Cancel*");
    }
    done_ = true;
}

void HatchEditUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    // Noun-verb: one hatch already selected (the Hatch Editor tab's) is the one edited.
    if (ctx.selection_count() == 1 &&
        ctx.selection_kinds() == (1u << static_cast<unsigned>(core::EntityKind::Hatch))) {
        options(ctx);
        return;
    }
    ctx.set_prompt("Select hatch object: ");
}

void HatchEditUiCommand::options(CommandContext& ctx) {
    step_ = Step::Option;
    ctx.set_prompt("Enter hatch option [Disassociate/Style/Properties/DRaw order/ADd boundaries/Remove boundaries/"
                   "recreate Boundary/ASsociative/separate Hatches/Origin/ANnotative/hatch COlor/LAyer/Transparency] "
                   "<Properties>: ");
}

void HatchEditUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    const auto set = [&](core::PropertyId id, core::PropertyValue v) {
        ctx.submit(core::SetPropertyCommand{id, std::move(v), ctx.group_id()});
    };
    switch (step_) {
    case Step::Pick: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        const std::optional<core::EntityKind> kind = ctx.hovered_kind();
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        if (ctx.input_is_pick() && kind && *kind != core::EntityKind::Hatch) {
            ctx.echo("The object selected is not a hatch.");
            return;
        }
        ctx.submit(core::ClearSelectionCommand{});
        ctx.submit(core::SelectPickCommand{*p, ctx.pick_radius()});
        options(ctx);
        return;
    }
    case Step::Option:
        if (t.empty() || u == "P" || u == "PROPERTIES") {
            step_ = Step::Pattern;
            ctx.set_prompt("Enter a pattern name or [?/Solid/User defined] <unchanged>: ");
        } else if (u == "B" || u == "RECREATE BOUNDARY" || u == "BOUNDARY") {
            step_ = Step::BoundaryType;
            ctx.set_prompt("Enter type of boundary object [Region/Polyline] <Polyline>: ");
        } else if (u == "D" || u == "DISASSOCIATE") {
            ctx.submit(core::HatchEditCommand{core::HatchEditCommand::Op::Disassociate, {}, true, {}, ctx.group_id()});
            done_ = true;
        } else if (u == "H" || u == "SEPARATE HATCHES") {
            ctx.submit(core::HatchEditCommand{core::HatchEditCommand::Op::Separate, {}, true, {}, ctx.group_id()});
            done_ = true;
        } else if (u == "CO" || u == "HATCH COLOR" || u == "COLOR") {
            step_ = Step::Color;
            ctx.set_prompt("Enter new color for hatch objects or [. (use current)] <BYLAYER>: ");
        } else if (u == "LA" || u == "LAYER") {
            step_ = Step::Layer;
            ctx.set_prompt("Enter layer name or [. (use current)] <use current>: ");
        } else if (u == "O" || u == "ORIGIN") {
            step_ = Step::Origin;
            ctx.set_prompt("[Use current origin/Set new origin/Default to boundary extents] <Use current origin>: ");
        } else if (u == "AD" || u == "ADD BOUNDARIES" || u == "ADD") {
            step_ = Step::AddPick;
            ctx.set_prompt("Pick internal point or [Select objects/remove Boundaries]: ");
        } else if (u == "R" || u == "REMOVE BOUNDARIES" || u == "REMOVE") {
            step_ = Step::RemovePick;
            ctx.set_prompt("Select Objects or [Add boundaries]: ");
        } else if (u == "S" || u == "STYLE") {
            step_ = Step::Style;
            ctx.set_prompt("Enter hatching style [Ignore/Outer/Normal] <Normal>: ");
        } else if (u == "DR" || u == "DRAW ORDER") {
            step_ = Step::DrawOrder;
            ctx.set_prompt("Enter draw order [do Not assign/send to Back/bring to Front/send beHind boundary/"
                           "bring in front of bounDary] <send beHind boundary>: ");
        } else if (u == "AS" || u == "ASSOCIATIVE") {
            step_ = Step::Associative;
            ctx.set_prompt("Enter associativity [Yes/No] <Yes>: ");
        } else if (u == "T" || u == "TRANSPARENCY") {
            step_ = Step::Transparency;
            ctx.set_prompt("Enter transparency value [ByLayer/ByBlock] <ByLayer>: ");
        } else if (u == "AN" || u == "ANNOTATIVE") {
            ctx.echo("Select the hatch and set Annotative in Properties to keep its pattern one size on paper.");
            options(ctx);
        } else {
            ctx.echo("Invalid option keyword.");
            options(ctx);
        }
        return;
    case Step::Style: {
        // Normal keeps every island, Outer the outermost ones, Ignore none.
        std::uint8_t mode = 0;
        if (u == "I" || u == "IGNORE") {
            mode = 2;
        } else if (u == "O" || u == "OUTER") {
            mode = 1;
        } else if (!t.empty() && u != "N" && u != "NORMAL") {
            ctx.echo("Invalid option keyword.");
            return;
        }
        core::HatchEditCommand c{core::HatchEditCommand::Op::Style, {}, true, {}, ctx.group_id()};
        c.mode = mode;
        ctx.submit(std::move(c));
        done_ = true;
        return;
    }
    case Step::DrawOrder: {
        std::uint8_t mode = 3;
        if (u == "N" || u == "DO NOT ASSIGN") {
            mode = 0;
        } else if (u == "B" || u == "SEND TO BACK") {
            mode = 1;
        } else if (u == "F" || u == "BRING TO FRONT") {
            mode = 2;
        } else if (u == "D" || u == "BRING IN FRONT OF BOUNDARY") {
            mode = 4;
        } else if (!t.empty() && u != "H" && u != "SEND BEHIND BOUNDARY") {
            ctx.echo("Invalid option keyword.");
            return;
        }
        core::HatchEditCommand c{core::HatchEditCommand::Op::DrawOrder, {}, true, {}, ctx.group_id()};
        c.mode = mode;
        ctx.submit(std::move(c));
        done_ = true;
        return;
    }
    case Step::Associative:
        if (t.empty() || u == "Y" || u == "YES") {
            ctx.submit(core::HatchEditCommand{core::HatchEditCommand::Op::Associate, {}, true, {}, ctx.group_id()});
        } else if (u == "N" || u == "NO") {
            ctx.submit(core::HatchEditCommand{core::HatchEditCommand::Op::Disassociate, {}, true, {}, ctx.group_id()});
        } else {
            ctx.echo("Enter Yes or No.");
            return;
        }
        done_ = true;
        return;
    case Step::Transparency: {
        std::uint8_t value = core::EntityProps::kTransparencyByLayer;
        if (u == "B" || u == "BYBLOCK") {
            value = core::EntityProps::kTransparencyByBlock;
        } else if (!t.empty() && u != "L" && u != "BYLAYER") {
            double v = 0.0;
            if (!parse_number(t, v) || v < 0.0 || v > 90.0) {
                ctx.echo("Enter a transparency from 0 to 90, ByLayer or ByBlock.");
                return;
            }
            value = static_cast<std::uint8_t>(std::lround(v));
        }
        core::HatchEditCommand c{core::HatchEditCommand::Op::Transparency, {}, true, {}, ctx.group_id()};
        c.transparency = value;
        ctx.submit(std::move(c));
        done_ = true;
        return;
    }
    case Step::Origin:
        if (u == "S" || u == "SET" || u == "SET NEW ORIGIN") {
            step_ = Step::OriginPoint;
            ctx.set_prompt("Specify origin point: ");
        } else if (u == "D" || u == "DEFAULT" || u == "DEFAULT TO BOUNDARY EXTENTS") {
            step_ = Step::OriginCorner;
            ctx.set_prompt("[Bottomleft/bottomRight/topLeft/topRight/Center] <Bottomleft>: ");
        } else if (t.empty() || u == "U" || u == "USE" || u == "USE CURRENT ORIGIN") {
            done_ = true; // the origin as it is
        } else {
            ctx.echo("Invalid option keyword.");
        }
        return;
    case Step::OriginPoint:
        if (const auto p = read_point(ctx, text)) {
            core::HatchEditCommand c{core::HatchEditCommand::Op::Origin, {}, true, {}, ctx.group_id()};
            c.origin = *p;
            ctx.submit(std::move(c));
            done_ = true;
        }
        return;
    case Step::OriginCorner: {
        static constexpr std::pair<const char*, std::uint8_t> kCorners[] = {
            {"B", 1}, {"BOTTOMLEFT", 1}, {"R", 2}, {"BOTTOMRIGHT", 2}, {"L", 3}, {"TOPLEFT", 3},
            {"T", 4}, {"TOPRIGHT", 4}, {"C", 5}, {"CENTER", 5}};
        std::uint8_t corner = t.empty() ? 1 : 0;
        for (const auto& [k, v] : kCorners) {
            corner = u == k ? v : corner;
        }
        if (corner == 0) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        core::HatchEditCommand c{core::HatchEditCommand::Op::Origin, {}, true, {}, ctx.group_id()};
        c.origin_corner = corner;
        ctx.submit(std::move(c));
        done_ = true;
        return;
    }
    case Step::AddPick:
    case Step::RemovePick: {
        // Each point an area added round it, or the hatch's boundary under it taken out, as
        // it is given; Enter ends. Both in the command's one undo step.
        const bool adding = step_ == Step::AddPick;
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (adding && (u == "B" || u == "REMOVE BOUNDARIES")) {
            step_ = Step::RemovePick;
            ctx.set_prompt("Select Objects or [Add boundaries]: ");
            return;
        }
        if (!adding && (u == "A" || u == "ADD BOUNDARIES")) {
            step_ = Step::AddPick;
            ctx.set_prompt("Pick internal point or [Select objects/remove Boundaries]: ");
            return;
        }
        if (adding && (u == "S" || u == "SELECT OBJECTS")) {
            ctx.echo("Pick a point inside each area to add.");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            core::HatchEditCommand c{adding ? core::HatchEditCommand::Op::AddAreas : core::HatchEditCommand::Op::RemoveBoundaries,
                                     {}, true, {}, ctx.group_id()};
            c.points = {*p};
            c.radius = ctx.pick_radius();
            ctx.submit(std::move(c));
        }
        return;
    }
    case Step::Color: {
        core::HatchEditCommand c{core::HatchEditCommand::Op::Color, {}, true, {}, ctx.group_id()};
        if (!(t.empty() || t == "." || u == "BYLAYER")) {
            double v = 0.0;
            if (!parse_number(t, v) || v < 1.0 || v > 255.0 || v != std::floor(v)) {
                ctx.echo("Enter a colour number from 1 to 255, BYLAYER or . for the current one.");
                return;
            }
            c.by_layer = false;
            c.color = core::io::dxf_aci_to_rgb(static_cast<long>(v));
        }
        ctx.submit(std::move(c));
        done_ = true;
        return;
    }
    case Step::Layer:
        ctx.submit(core::HatchEditCommand{core::HatchEditCommand::Op::Layer, {}, true,
                                          t == "." ? std::string() : t, ctx.group_id()});
        done_ = true;
        return;
    case Step::Pattern: {
        if (t == "?") {
            ctx.echo(hatch_pattern_list(ctx));
            return;
        }
        if (u == "U" || u == "USER DEFINED") {
            step_ = Step::UserAngle;
            ctx.set_prompt("Specify angle for crosshatch lines <" + fmt4(user_angle_) + ">: ");
            return;
        }
        if (!t.empty()) {
            std::string name = (u == "S" || u == "SOLID") ? std::string("SOLID") : u;
            // A gradient is changed to another by its name, as HATCH takes it.
            const bool known = find_hatch_pattern(ctx, name);
            const std::optional<core::hatch::GradientShape> gradient =
                known ? std::nullopt : core::hatch::gradient_shape(u.starts_with("GR_") || u == "GRADIENT" ? u : "GR_" + u);
            if (gradient) {
                name = std::string(core::hatch::gradient_pattern_name(*gradient));
                if (name == "GR_LINEAR") {
                    name = "GRADIENT";
                }
            } else if (!known) {
                ctx.echo("Unknown pattern \"" + t + "\"; ? lists them.");
                return;
            }
            core::PropertyValue v;
            v.text = name;
            set(core::PropertyId::HatchPattern, v);
            if (name == "SOLID") {
                done_ = true;
                return;
            }
            if (gradient) { // no scale: the angle turns it
                step_ = Step::Angle;
                ctx.set_prompt("Specify an angle for the pattern <unchanged>: ");
                return;
            }
        }
        step_ = Step::Scale;
        ctx.set_prompt("Specify a scale for the pattern <unchanged>: ");
        return;
    }
    case Step::Scale:
    case Step::Angle:
        if (!t.empty()) {
            double v = 0.0;
            if (!parse_number(t, v) || (step_ == Step::Scale && v <= 0.0)) {
                ctx.echo(step_ == Step::Scale ? "Requires a positive scale." : "Requires an angle in degrees.");
                return;
            }
            core::PropertyValue pv;
            pv.num = v;
            set(step_ == Step::Scale ? core::PropertyId::HatchScale : core::PropertyId::HatchAngle, pv);
        }
        if (step_ == Step::Scale) {
            step_ = Step::Angle;
            ctx.set_prompt("Specify an angle for the pattern <unchanged>: ");
            return;
        }
        done_ = true;
        return;
    case Step::UserAngle:
    case Step::UserSpacing: {
        if (!t.empty()) {
            double v = 0.0;
            if (!parse_number(t, v) || (step_ == Step::UserSpacing && v <= 1e-9)) {
                ctx.echo(step_ == Step::UserSpacing ? "Requires a positive spacing." : "Requires an angle in degrees.");
                return;
            }
            (step_ == Step::UserAngle ? user_angle_ : user_spacing_) = v;
        }
        if (step_ == Step::UserAngle) {
            step_ = Step::UserSpacing;
            ctx.set_prompt("Specify spacing between the lines <" + fmt4(user_spacing_) + ">: ");
            return;
        }
        step_ = Step::UserDouble;
        ctx.set_prompt("Double hatch area? [Yes/No] <N>: ");
        return;
    }
    case Step::UserDouble: {
        const bool twice = u == "Y" || u == "YES";
        if (!t.empty() && !twice && u != "N" && u != "NO") {
            ctx.echo("Enter Yes or No.");
            return;
        }
        core::PropertyValue name;
        name.text = twice ? "_USERDOUBLE" : "_USER";
        set(core::PropertyId::HatchPattern, name);
        core::PropertyValue spacing;
        spacing.num = user_spacing_;
        set(core::PropertyId::HatchScale, spacing);
        core::PropertyValue angle;
        angle.num = user_angle_;
        set(core::PropertyId::HatchAngle, angle);
        done_ = true;
        return;
    }
    case Step::BoundaryType:
        if (u == "R" || u == "REGION") {
            region_ = true;
        } else if (!t.empty() && u != "P" && u != "POLYLINE") {
            ctx.echo("Enter Region or Polyline.");
            return;
        }
        step_ = Step::Associate;
        ctx.set_prompt("Associate hatch with new boundary? [Yes/No] <N>: ");
        return;
    case Step::Associate: {
        // Yes: the hatch follows the boundary made round it; No: it does not follow anything.
        const bool yes = u == "Y" || u == "YES";
        if (!yes && !t.empty() && u != "N" && u != "NO") {
            ctx.echo("Enter Yes or No.");
            return;
        }
        ctx.submit(core::HatchBoundaryCommand{ctx.group_id(), region_});
        ctx.submit(core::HatchEditCommand{yes ? core::HatchEditCommand::Op::Associate : core::HatchEditCommand::Op::Disassociate,
                                          {}, true, {}, ctx.group_id()});
        done_ = true;
        return;
    }
    }
}

void HatchEditUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void DrawOrderUiCommand::start(CommandContext& ctx) {
    if (ctx.has_selection()) {
        options(ctx);
        return;
    }
    step_ = Step::Select;
    select_.begin(ctx, "Select objects: ");
}

bool DrawOrderUiCommand::choose(CommandContext& ctx, const std::string& u) {
    using Op = core::DrawOrderCommand::Op;
    if (u.empty() || u == "B" || u == "BACK") {
        ctx.submit(core::DrawOrderCommand{Op::Back, 7, ctx.group_id()});
        done_ = true;
    } else if (u == "F" || u == "FRONT") {
        ctx.submit(core::DrawOrderCommand{Op::Front, 7, ctx.group_id()});
        done_ = true;
    } else if (u == "A" || u == "ABOVE" || u == "ABOVE OBJECTS" || u == "U" || u == "UNDER" || u == "UNDER OBJECTS") {
        op_ = u[0] == 'A' ? Op::Above : Op::Under;
        ctx.submit(core::DrawOrderCommand{Op::Keep, 7, ctx.group_id()}); // the objects to move
        ctx.submit(core::ClearSelectionCommand{});
        step_ = Step::Reference;
        select_.begin(ctx, "Select reference objects: ");
    } else {
        return false;
    }
    return true;
}

void DrawOrderUiCommand::options(CommandContext& ctx) {
    step_ = Step::Option;
    ctx.set_prompt("Enter object ordering option [Above objects/Under objects/Front/Back] <Back>: ");
}

void DrawOrderUiCommand::after(CommandContext& ctx) {
    if (step_ == Step::Reference) {
        ctx.submit(core::DrawOrderCommand{op_, 7, ctx.group_id()});
        done_ = true;
        return;
    }
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    if (!preset_.empty() && choose(ctx, preset_)) {
        return;
    }
    options(ctx);
}

void DrawOrderUiCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        after(ctx);
    }
}

void DrawOrderUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    switch (step_) {
    case Step::Select:
        // A whole-word option before the objects (FRONT, BACK, ABOVE, UNDER -- none of them a
        // selection keyword): applied once they are selected.
        if (u == "FRONT" || u == "BACK" || u == "ABOVE" || u == "UNDER") {
            preset_ = u;
            return;
        }
        [[fallthrough]];
    case Step::Reference:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            after(ctx);
        }
        return;
    case Step::Option:
        if (!choose(ctx, u)) {
            ctx.echo("Invalid option keyword.");
            options(ctx);
        }
        return;
    }
}

void TextToFrontCommand::start(CommandContext& ctx) {
    if (hatches_) {
        ctx.submit(core::DrawOrderCommand{core::DrawOrderCommand::Op::HatchToBack, 7, ctx.group_id()});
        done_ = true;
        return;
    }
    ctx.set_prompt("Bring to front [Text/Dimensions/Leaders/All] <All>: ");
}

void TextToFrontCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    std::uint8_t kinds = 0;
    if (u.empty() || u == "A" || u == "ALL") {
        kinds = 7;
    } else if (u == "T" || u == "TEXT") {
        kinds = 1;
    } else if (u == "D" || u == "DIMENSIONS") {
        kinds = 2;
    } else if (u == "L" || u == "LEADERS") {
        kinds = 4;
    } else {
        ctx.echo("Invalid option keyword.");
        ctx.set_prompt("Bring to front [Text/Dimensions/Leaders/All] <All>: ");
        return;
    }
    ctx.submit(core::DrawOrderCommand{core::DrawOrderCommand::Op::TextToFront, kinds, ctx.group_id()});
    done_ = true;
}

void TextMaskUiCommand::prompt(CommandContext& ctx) {
    ctx.echo("Current settings: Offset factor = " + fmt4(s_offset_) + ", Mask type = Wipeout");
    step_ = Step::Select;
    select_.begin(ctx, "Select text objects to mask or [Masktype/Offset]: ");
}

void TextMaskUiCommand::start(CommandContext& ctx) {
    if (ctx.has_selection()) {
        after(ctx);
        return;
    }
    prompt(ctx);
}

void TextMaskUiCommand::after(CommandContext& ctx) {
    if (ctx.has_selection()) {
        ctx.submit(core::TextMaskCommand{s_offset_, ctx.group_id()});
    }
    done_ = true;
}

void TextMaskUiCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        after(ctx);
    }
}

void TextMaskUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Select:
        if (u == "O" || u == "OFFSET") {
            step_ = Step::Offset;
            ctx.set_prompt("Enter offset factor relative to text height <" + fmt4(s_offset_) + ">: ");
            return;
        }
        if (u == "M" || u == "MASKTYPE") {
            step_ = Step::Masktype;
            ctx.set_prompt("Specify object type to use for mask [Wipeout/3dface/Solid] <Wipeout>: ");
            return;
        }
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            after(ctx);
        }
        return;
    case Step::Offset: {
        double v = 0.0;
        if (!t.empty()) {
            if (!parse_number(t, v) || v < 0.0) {
                ctx.echo("Requires an offset of zero or more.");
                return;
            }
            s_offset_ = v;
        }
        prompt(ctx);
        return;
    }
    case Step::Masktype:
        if (!t.empty() && u != "W" && u != "WIPEOUT") {
            ctx.echo("Only Wipeout masks are available here.");
        }
        prompt(ctx);
        return;
    }
}

void TextMaskUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void DimInspectUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    if (ctx.has_selection()) {
        after(ctx);
        return;
    }
    step_ = Step::Select;
    select_.begin(ctx, "Select dimensions: ");
}

void DimInspectUiCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        after(ctx);
    }
}

void DimInspectUiCommand::after(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    if (dialog_ && ctx.view() != nullptr) {
        core::DimInspectCommand io{false, s_shape_, s_label_, s_rate_, 0};
        const int r = ctx.view()->dim_inspect_dialog(io);
        if (r >= 0) {
            if (r == 1) {
                s_shape_ = io.shape;
                s_label_ = io.label;
                s_rate_ = io.rate;
                submit(ctx, io.remove);
            }
            done_ = true;
            return;
        }
    }
    step_ = Step::Option;
    ctx.set_prompt("Add inspection data or [Remove] <Add>: ");
}

void DimInspectUiCommand::submit(CommandContext& ctx, bool remove) {
    ctx.submit(core::DimInspectCommand{remove, s_shape_, s_label_, s_rate_, ctx.group_id()});
    done_ = true;
}

void DimInspectUiCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Select:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            after(ctx);
        }
        return;
    case Step::Option:
        if (u == "R" || u == "REMOVE") {
            submit(ctx, true);
            return;
        }
        if (!t.empty() && u != "A" && u != "ADD") {
            ctx.echo("Invalid option keyword.");
            return;
        }
        step_ = Step::Shape;
        ctx.set_prompt(std::string("Enter shape option [Round/Angular/None] <") +
                       (s_shape_ == 2 ? "Angular" : s_shape_ == 3 ? "None" : "Round") + ">: ");
        return;
    case Step::Shape:
        if (u == "R" || u == "ROUND") {
            s_shape_ = 1;
        } else if (u == "A" || u == "ANGULAR") {
            s_shape_ = 2;
        } else if (u == "N" || u == "NONE") {
            s_shape_ = 3;
        } else if (!t.empty()) {
            ctx.echo("Invalid option keyword.");
            return;
        }
        step_ = Step::Label;
        ctx.set_prompt(s_label_.empty() ? std::string("Enter label data or <None>: ")
                                        : "Enter label data or <" + s_label_ + ">: ");
        return;
    case Step::Label:
        if (t == ".") {
            s_label_.clear();
        } else if (!t.empty()) {
            s_label_ = t;
        }
        step_ = Step::Rate;
        ctx.set_prompt("Enter inspection rate <" + (s_rate_.empty() ? std::string("100%") : s_rate_) + ">: ");
        return;
    case Step::Rate:
        if (t == ".") {
            s_rate_.clear();
        } else if (!t.empty()) {
            s_rate_ = t;
        }
        submit(ctx, false);
        return;
    }
}

void DimInspectUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void SplineEditUiCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Select spline: ");
}

void SplineEditUiCommand::options(CommandContext& ctx) {
    step_ = Step::Option;
    ctx.set_prompt("Enter an option [Close/Join/Fit data/Edit vertex/convert to Polyline/Reverse/Undo/eXit] <eXit>: ");
}

void SplineEditUiCommand::vertex_options(CommandContext& ctx) {
    step_ = Step::Vertex;
    ctx.set_prompt("Enter a vertex editing option [Add/Delete/Elevate order/Move/Weight/eXit] <eXit>: ");
}

void SplineEditUiCommand::edit(CommandContext& ctx, core::SplineEditCommand::Op op, core::Vec2 p1, core::Vec2 p2,
                               int precision) {
    ctx.submit(core::SplineEditCommand{op, pick_, ctx.pick_radius(), p1, p2, precision, ctx.new_group()});
    ++edits_;
}

void SplineEditUiCommand::finish(CommandContext& ctx) {
    ctx.submit(core::SplineEditCommand{core::SplineEditCommand::Op::End, {}, 0.0, {}, {}, 10, 0});
    done_ = true;
}

void SplineEditUiCommand::input(CommandContext& ctx, const std::string& text) {
    using Op = core::SplineEditCommand::Op;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Pick: {
        if (t.empty()) {
            done_ = true;
            return;
        }
        const std::optional<core::EntityKind> kind = ctx.hovered_kind();
        const auto p = read_point(ctx, text);
        if (!p) {
            return;
        }
        if (ctx.input_is_pick() && kind && *kind != core::EntityKind::Spline) {
            ctx.echo("The object selected is not a spline.");
            return;
        }
        pick_ = *p;
        ctx.submit(core::SplineEditCommand{Op::Begin, pick_, ctx.pick_radius(), {}, {}, 10, 0});
        options(ctx);
        return;
    }
    case Step::Option:
        if (t.empty() || u == "X" || u == "EXIT") {
            finish(ctx);
        } else if (u == "E" || u == "EDIT VERTEX") {
            vertex_options(ctx);
        } else if (u == "P" || u == "CONVERT TO POLYLINE") {
            step_ = Step::Precision;
            ctx.set_prompt("Specify a precision <10>: ");
        } else if (u == "R" || u == "REVERSE") {
            edit(ctx, Op::Reverse);
            options(ctx);
        } else if (u == "U" || u == "UNDO") {
            if (edits_ == 0) {
                ctx.echo("Nothing to undo.");
            } else {
                ctx.submit(core::UndoLastGroupCommand{ctx.command_group()});
                --edits_;
                // The spline as it was is a new object: take it again where it was picked.
                ctx.submit(core::SplineEditCommand{Op::Begin, pick_, ctx.pick_radius(), {}, {}, 10, 0});
            }
            options(ctx);
        } else if (u == "C" || u == "CLOSE" || u == "J" || u == "JOIN" || u == "F" || u == "FIT DATA") {
            ctx.echo("That option is not available yet: Edit vertex, convert to Polyline, Reverse and Undo are.");
            options(ctx);
        } else {
            ctx.echo("Invalid option keyword.");
            options(ctx);
        }
        return;
    case Step::Precision: {
        double v = 10.0;
        if (!t.empty() && (!parse_number(t, v) || v < 0.0 || v > 99.0)) {
            ctx.echo("Requires a precision from 0 to 99.");
            return;
        }
        edit(ctx, Op::ToPolyline, {}, {}, static_cast<int>(v));
        finish(ctx); // the spline is a polyline now
        return;
    }
    case Step::Vertex:
        if (t.empty() || u == "X" || u == "EXIT") {
            options(ctx);
        } else if (u == "A" || u == "ADD") {
            step_ = Step::Add;
            ctx.set_prompt("Specify a control point location on the spline <exit>: ");
        } else if (u == "D" || u == "DELETE") {
            step_ = Step::Delete;
            ctx.set_prompt("Specify control point <exit>: ");
        } else if (u == "M" || u == "MOVE") {
            step_ = Step::MoveFrom;
            ctx.set_prompt("Specify control point to move: ");
        } else if (u == "E" || u == "ELEVATE ORDER" || u == "W" || u == "WEIGHT") {
            ctx.echo("Elevate order and Weight are not available yet.");
            vertex_options(ctx);
        } else {
            ctx.echo("Invalid option keyword.");
            vertex_options(ctx);
        }
        return;
    case Step::Add:
    case Step::Delete:
        if (t.empty()) {
            vertex_options(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            edit(ctx, step_ == Step::Add ? Op::AddVertex : Op::DeleteVertex, *p);
        }
        return; // the same prompt, for another
    case Step::MoveFrom:
        if (t.empty()) {
            vertex_options(ctx);
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            from_ = *p;
            ctx.set_last_point(*p);
            step_ = Step::MoveTo;
            ctx.set_prompt("Specify new location: ");
        }
        return;
    case Step::MoveTo:
        if (const auto p = read_point(ctx, text)) {
            edit(ctx, Op::MoveVertex, from_, *p);
            vertex_options(ctx);
        }
        return;
    }
}

void SplineEditUiCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    finish(ctx);
}

void DimJogLineCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    ctx.set_prompt("Select dimension to add jog or [Remove]: ");
}

void DimBreakUiCommand::submit(CommandContext& ctx, core::DimBreakCommand c) {
    c.pick = pick_;
    c.pick_radius = ctx.pick_radius();
    c.group = ctx.group_id();
    ctx.submit(std::move(c));
}

void DimBreakUiCommand::selection_gesture(CommandContext& ctx) {
    if (select_.gesture(ctx) == SelectObjectsPhase::Result::Done) {
        after_select(ctx);
    }
}

void DimBreakUiCommand::after_select(CommandContext& ctx) {
    if (!ctx.has_selection()) {
        done_ = true;
        return;
    }
    step_ = Step::MultipleOption;
    ctx.set_prompt("Enter an option [Auto/Remove] <Auto>: ");
}

void DimBreakUiCommand::input(CommandContext& ctx, const std::string& text) {
    using Mode = core::DimBreakCommand::Mode;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Dim:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "M" || u == "MULTIPLE") {
            step_ = Step::Multiple;
            select_.begin(ctx, "Select dimensions: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            pick_ = *p;
            step_ = Step::Object;
            ctx.set_prompt("Select object to break dimension or [Auto/Manual/Remove] <Auto>: ");
        }
        return;
    case Step::Object:
        if (t.empty()) {
            if (!broke_) {
                core::DimBreakCommand c; // Enter: Auto
                submit(ctx, c);
            }
            done_ = true;
            return;
        }
        if (!broke_ && (u == "A" || u == "AUTO")) {
            submit(ctx, core::DimBreakCommand{});
            done_ = true;
            return;
        }
        if (!broke_ && (u == "R" || u == "REMOVE")) {
            core::DimBreakCommand c;
            c.mode = Mode::Remove;
            submit(ctx, c);
            done_ = true;
            return;
        }
        if (!broke_ && (u == "M" || u == "MANUAL")) {
            step_ = Step::First;
            ctx.set_prompt("Specify first break point: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            core::DimBreakCommand c;
            c.mode = Mode::Object;
            c.object = *p;
            submit(ctx, c);
            broke_ = true;
            ctx.set_prompt("Select object to break dimension: ");
        }
        return;
    case Step::First:
        if (const auto p = read_point(ctx, text)) {
            first_ = *p;
            ctx.set_last_point(*p);
            step_ = Step::Second;
            ctx.set_prompt("Specify second break point: ");
        }
        return;
    case Step::Second:
        if (const auto p = read_point(ctx, text)) {
            core::DimBreakCommand c;
            c.mode = Mode::Manual;
            c.p1 = first_;
            c.p2 = *p;
            submit(ctx, c);
            done_ = true;
        }
        return;
    case Step::Multiple:
        if (select_.input(ctx, text) == SelectObjectsPhase::Result::Done) {
            after_select(ctx);
        }
        return;
    case Step::MultipleOption: {
        if (!u.empty() && u != "A" && u != "AUTO" && u != "R" && u != "REMOVE") {
            ctx.echo("Invalid option keyword.");
            ctx.set_prompt("Enter an option [Auto/Remove] <Auto>: ");
            return;
        }
        core::DimBreakCommand c;
        c.selection = true;
        c.mode = (u == "R" || u == "REMOVE") ? Mode::Remove : Mode::Auto;
        c.group = ctx.group_id();
        ctx.submit(std::move(c));
        done_ = true;
        return;
    }
    }
}

void DimJogLineCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Pick:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "R" || u == "REMOVE") {
            step_ = Step::Remove;
            ctx.set_prompt("Select jog to remove: ");
            return;
        }
        if (const auto p = read_point(ctx, text)) {
            pick_ = *p;
            step_ = Step::Location;
            ctx.set_prompt("Specify jog location (or press ENTER): ");
        }
        return;
    case Step::Location: {
        core::DimJogCommand c{pick_, ctx.pick_radius(), std::nullopt, false, ctx.group_id()};
        if (!t.empty()) {
            const auto p = read_point(ctx, text);
            if (!p) {
                return;
            }
            c.at = *p;
        }
        ctx.submit(c);
        done_ = true;
        return;
    }
    case Step::Remove:
        if (const auto p = read_point(ctx, text)) {
            ctx.submit(core::DimJogCommand{*p, ctx.pick_radius(), std::nullopt, true, ctx.group_id()});
            done_ = true;
        }
        return;
    }
}

void DimJogLineCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void NewViewCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (t.empty()) {
        done_ = true;
        return;
    }
    core::Vec2 center;
    double scale = 0.0;
    if (ctx.view() == nullptr || !ctx.view()->current_view(center, scale)) {
        ctx.echo("NEWVIEW needs the drawing window.");
        done_ = true;
        return;
    }
    // As the New View window saves it: with a snapshot of the layers.
    ctx.submit(core::SaveNamedViewCommand{core::NamedView{t, center, scale, "*VIEW|" + t}});
    done_ = true;
}

void HelpCommand::start(CommandContext& ctx) {
    if (ctx.view() == nullptr || !ctx.view()->open_help()) {
        ctx.echo("The command reference: https://github.com/MusaCAD/MusaCAD/blob/main/docs/COMMANDS.md");
    }
    done_ = true;
}

// ---------------------------------------------------------------------------
// SKETCH (issue #45)
// ---------------------------------------------------------------------------
void SketchCommand::start(CommandContext& ctx) {
    static constexpr const char* kTypes[] = {"Line", "Polyline", "Spline"};
    ctx.echo(std::string("Type = ") + kTypes[std::clamp(s_type_, 0, 2)] + "  Increment = " + fmt4(s_increment_) +
             "  Tolerance = " + fmt4(s_tolerance_));
    main_prompt(ctx);
}

void SketchCommand::main_prompt(CommandContext& ctx) {
    step_ = Step::Sketch;
    ctx.set_prompt("Specify sketch or [Type/increment/toLerance]: ");
}

namespace {
std::vector<core::Vec2> sketch_thinned(const std::vector<core::Vec2>& pts, double tolerance) {
    // The points that matter: the stroke without those that lie within `tolerance` of the
    // line between their neighbours kept (Douglas-Peucker).
    if (pts.size() < 3) {
        return pts;
    }
    std::vector<bool> keep(pts.size(), false);
    keep.front() = keep.back() = true;
    std::vector<std::pair<std::size_t, std::size_t>> spans{{0, pts.size() - 1}};
    while (!spans.empty()) {
        const auto [a, b] = spans.back();
        spans.pop_back();
        const core::Vec2 d = pts[b] - pts[a];
        const double len = core::length(d);
        double far = 0.0;
        std::size_t at = a;
        for (std::size_t i = a + 1; i < b; ++i) {
            const core::Vec2 v = pts[i] - pts[a];
            const double off = len > 1e-12 ? std::abs(d.x * v.y - d.y * v.x) / len : core::length(v);
            if (off > far) {
                far = off;
                at = i;
            }
        }
        if (far > tolerance) {
            keep[at] = true;
            spans.emplace_back(a, at);
            spans.emplace_back(at, b);
        }
    }
    std::vector<core::Vec2> out;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        if (keep[i]) {
            out.push_back(pts[i]);
        }
    }
    return out;
}
} // namespace

void SketchCommand::freehand(CommandContext& ctx, const std::vector<core::Vec2>& path) {
    // The stroke's points, each at least the increment from the last one kept.
    std::vector<core::Vec2> pts;
    for (const core::Vec2& p : path) {
        if (pts.empty() || core::distance(pts.back(), p) >= s_increment_) {
            pts.push_back(p);
        }
    }
    if (pts.size() >= 2 && core::distance(pts.back(), path.back()) > 1e-12) {
        pts.push_back(path.back()); // it ends where the pen came up
    }
    if (pts.size() < 2) {
        return;
    }
    if (s_type_ == 1) {
        ctx.submit(core::AddPolylineCommand{pts, false, ctx.group_id()});
    } else if (s_type_ == 2 && pts.size() >= 3) {
        // The spline's tolerance: points that lie closer than that to the curve's path are left out.
        if (std::vector<core::Vec2> thin = sketch_thinned(pts, s_tolerance_); thin.size() >= 3) {
            pts = std::move(thin);
        }
        ctx.submit(core::AddSplineCommand{pts, 3, ctx.group_id()});
    } else {
        for (std::size_t i = 1; i < pts.size(); ++i) {
            ctx.submit(core::AddLineCommand{pts[i - 1], pts[i], ctx.group_id()});
        }
    }
    ++strokes_;
}

void SketchCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Sketch:
        if (t.empty()) {
            ctx.echo(std::to_string(strokes_) + (strokes_ == 1 ? " sketch stroke recorded." : " sketch strokes recorded."));
            done_ = true;
        } else if (u == "T" || u == "TYPE") {
            step_ = Step::Type;
            static constexpr const char* kTypes[] = {"Line", "Polyline", "Spline"};
            ctx.set_prompt(std::string("Enter sketch type [Line/Polyline/Spline] <") + kTypes[std::clamp(s_type_, 0, 2)] +
                           ">: ");
        } else if (u == "I" || u == "INCREMENT") {
            step_ = Step::Increment;
            ctx.set_prompt("Specify sketch increment <" + fmt4(s_increment_) + ">: ");
        } else if (u == "L" || u == "TOLERANCE") {
            step_ = Step::Tolerance;
            ctx.set_prompt("Specify spline fit tolerance <" + fmt4(s_tolerance_) + ">: ");
        } else {
            ctx.echo("Press and drag to sketch, or enter Type, increment or toLerance.");
        }
        return;
    case Step::Type:
        if (u == "L" || u == "LINE") {
            s_type_ = 0;
        } else if (u == "P" || u == "POLYLINE") {
            s_type_ = 1;
        } else if (u == "S" || u == "SPLINE") {
            s_type_ = 2;
        } else if (!t.empty()) {
            ctx.echo("Enter Line, Polyline or Spline.");
            return;
        }
        main_prompt(ctx);
        return;
    case Step::Increment:
    case Step::Tolerance: {
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            if (!v || *v <= 0.0) {
                ctx.echo("Requires a positive value.");
                return;
            }
            (step_ == Step::Increment ? s_increment_ : s_tolerance_) = *v;
        }
        main_prompt(ctx);
        return;
    }
    }
}

void SketchCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

// ---------------------------------------------------------------------------
// LAYERP / LAYERPMODE, LAYERSTATE (issue #69)
// ---------------------------------------------------------------------------
void LayerPreviousCommand::start(CommandContext& ctx) {
    if (!mode_) {
        ctx.submit(core::LayerPreviousCommand{});
        done_ = true;
        return;
    }
    ctx.set_prompt("Enter LAYERP mode [ON/OFF]: ");
}

void LayerPreviousCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string u = upper(trimmed(text));
    if (u.empty()) {
        ctx.submit(core::SetLayerpModeCommand{}); // says which
    } else if (u == "ON") {
        ctx.submit(core::SetLayerpModeCommand{true});
    } else if (u == "OFF") {
        ctx.submit(core::SetLayerpModeCommand{false});
    } else {
        ctx.echo("Enter ON or OFF.");
        return;
    }
    done_ = true;
}

void LayerPreviousCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void LayerStateCommand::options(CommandContext& ctx) {
    step_ = Step::Option;
    ctx.set_prompt("Enter an option [?/Save/Restore/Delete/Name/Import/EXport]: ");
}

void LayerStateCommand::start(CommandContext& ctx) {
    if (dialog_ && ctx.view() != nullptr && ctx.view()->layer_states_manager()) {
        done_ = true; // the Layer States Manager does the rest
        return;
    }
    options(ctx);
}

void LayerStateCommand::input(CommandContext& ctx, const std::string& text) {
    using Op = core::LayerStateCommand::Op;
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    switch (step_) {
    case Step::Option:
        if (t.empty()) {
            done_ = true;
            return;
        }
        if (u == "?") {
            ctx.submit(core::LayerStateCommand{Op::List, {}, {}});
            options(ctx);
            return;
        }
        if (u == "S" || u == "SAVE") {
            op_ = Op::Save;
            ctx.set_prompt("Enter new layer state name: ");
        } else if (u == "R" || u == "RESTORE") {
            op_ = Op::Restore;
            ctx.set_prompt("Enter name of layer state to restore or [?]: ");
        } else if (u == "D" || u == "DELETE") {
            op_ = Op::Delete;
            ctx.set_prompt("Enter name of layer state to delete or [?]: ");
        } else if (u == "N" || u == "NAME") {
            op_ = Op::Rename;
            ctx.set_prompt("Enter name of layer state to rename or [?]: ");
        } else if (u == "I" || u == "IMPORT") {
            op_ = Op::Import;
            ctx.set_prompt("Enter file name to import: ");
        } else if (u == "EX" || u == "EXPORT") {
            op_ = Op::Export;
            ctx.set_prompt("Enter name of layer state to export or [?]: ");
        } else {
            ctx.echo("Invalid option keyword.");
            options(ctx);
            return;
        }
        step_ = Step::Name;
        return;
    case Step::Name:
        if (t.empty()) {
            options(ctx);
            return;
        }
        if (t == "?" && op_ != Op::Save && op_ != Op::Import) {
            ctx.submit(core::LayerStateCommand{Op::List, {}, {}});
            return; // the same prompt again
        }
        if (op_ == Op::Rename) {
            from_ = t;
            step_ = Step::NewName;
            ctx.set_prompt("Enter new layer state name: ");
            return;
        }
        if (op_ == Op::Export) {
            from_ = t;
            step_ = Step::NewName;
            ctx.set_prompt("Enter file name to export <" + t + ".las>: ");
            return;
        }
        if (op_ == Op::Import) {
            ctx.submit(core::LayerStateCommand{Op::Import, {}, t});
            options(ctx);
            return;
        }
        ctx.submit(core::LayerStateCommand{op_, t, {}, ctx.group_id()});
        options(ctx);
        return;
    case Step::NewName:
        if (op_ == Op::Export) {
            ctx.submit(core::LayerStateCommand{Op::Export, from_, t.empty() ? from_ + ".las" : t});
        } else if (!t.empty()) {
            ctx.submit(core::LayerStateCommand{Op::Rename, from_, t, ctx.group_id()});
        }
        options(ctx);
        return;
    }
}

void LayerStateCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

std::unique_ptr<ICommand> CommandContext::make_command(const std::string& alias) {
    (void)alias;
    return nullptr; // only a context with a command registry makes commands
}

void MultipleCommand::again(CommandContext& ctx) {
    sub_ = ctx.make_command(alias_);
    if (!sub_) {
        done_ = true;
        return;
    }
    (void)ctx.new_group(); // each repetition its own undo step, as a command typed again
    ctx.echo("Command: " + sub_->name());
    sub_->start(ctx);
    if (sub_->done()) {
        done_ = true; // a command that ends at once (a setting) would spin: one run is enough
    }
}

void MultipleCommand::input(CommandContext& ctx, const std::string& text) {
    if (!sub_) {
        const std::string t = upper(trimmed(text));
        if (t.empty()) {
            done_ = true;
            return;
        }
        const auto command = ctx.make_command(t);
        if (!command) {
            ctx.echo("Unknown command \"" + t + "\".");
            start(ctx);
            return;
        }
        if (command->name() == "MULTIPLE") {
            ctx.echo("MULTIPLE cannot repeat itself. Enter another command.");
            return;
        }
        alias_ = t;
        again(ctx);
        return;
    }
    sub_->input(ctx, text);
    if (sub_->done()) {
        again(ctx);
    }
}

void MultipleCommand::hover(CommandContext& ctx, std::optional<core::EntityKind> kind) {
    if (sub_) {
        sub_->hover(ctx, kind);
    }
}

void MultipleCommand::selection_gesture(CommandContext& ctx) {
    if (sub_) {
        sub_->selection_gesture(ctx);
        if (sub_->done()) {
            again(ctx);
        }
    }
}

void MultipleCommand::freehand(CommandContext& ctx, const std::vector<core::Vec2>& path) {
    if (sub_) {
        sub_->freehand(ctx, path);
        if (sub_->done()) {
            again(ctx);
        }
    }
}

void MultipleCommand::cancel(CommandContext& ctx) {
    if (sub_) {
        sub_->cancel(ctx);
        sub_.reset();
    } else {
        ctx.echo("*Cancel*");
    }
    done_ = true;
}

void PointDisplayCommand::start(CommandContext& ctx) {
    mode_ = ctx.pdmode();
    if (var_ == Var::Size) {
        ask_size(ctx);
        return;
    }
    ctx.set_prompt(std::string(var_ == Var::Both ? "Enter point display mode (PDMODE) <" : "Enter new value for PDMODE <") +
                   std::to_string(ctx.pdmode()) + ">: ");
}

void PointDisplayCommand::ask_size(CommandContext& ctx) {
    sizing_ = true;
    ctx.set_prompt(std::string(var_ == Var::Both ? "Enter point size (PDSIZE) <" : "Enter new value for PDSIZE <") +
                   fmt4(ctx.pdsize()) + ">: ");
}

void PointDisplayCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!sizing_) {
        if (!t.empty()) {
            const std::optional<double> v = parse_number(t);
            const bool whole = v && *v == std::floor(*v) && *v >= 0.0 && *v <= 100.0;
            const int m = whole ? static_cast<int>(*v) : -1;
            if (!whole || (m & 7) > 4 || (m & 24) != 0) { // 0..4, with 32 and 64 added
                ctx.echo("Requires 0, 1, 2, 3 or 4, with 32 or 64 added for a circle or a square round it.");
                return;
            }
            mode_ = static_cast<std::uint8_t>(m);
        }
        if (var_ == Var::Mode) {
            ctx.submit(core::SetPointDisplayCommand{mode_, ctx.pdsize()});
            done_ = true;
            return;
        }
        ask_size(ctx);
        return;
    }
    double size = ctx.pdsize();
    if (!t.empty()) {
        const std::optional<double> v = parse_number(t);
        if (!v) {
            ctx.echo("Requires a size: drawing units, or 0 or less for a size on screen.");
            return;
        }
        size = *v;
    }
    ctx.submit(core::SetPointDisplayCommand{mode_, size});
    done_ = true;
}

void PointDisplayCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

void UnitsDefaultCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter new value for " + name() + " <" + std::to_string(target_ ? s_target_ : s_source_) + ">: ");
}

void UnitsDefaultCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!t.empty()) {
        double v = 0.0;
        if (!parse_number(t, v) || v != std::floor(v) || v < 0.0 || v > 24.0) {
            ctx.echo("Requires an integer between 0 and 24.");
            return;
        }
        (target_ ? s_target_ : s_source_) = static_cast<int>(v);
        ctx.submit(core::SetUnitsDefaultsCommand{static_cast<std::uint8_t>(s_source_), static_cast<std::uint8_t>(s_target_)});
    }
    done_ = true;
}

void TextSizeCommand::start(CommandContext& ctx) {
    ctx.set_prompt("Enter new value for TEXTSIZE <" + fmt4(TextCommand::text_size()) + ">: ");
}

void TextSizeCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    if (!t.empty()) {
        double v = 0.0;
        if (!parse_number(t, v) || v <= 0.0) {
            ctx.echo("Requires a positive value.");
            return;
        }
        TextCommand::set_text_size(v);
    }
    done_ = true;
}

void BaseCommand::start(CommandContext& ctx) {
    ctx.clear_last_point();
    const core::Vec2 b = ctx.insbase();
    ctx.set_prompt("Enter base point <" + fmt4(b.x) + "," + fmt4(b.y) + ",0.0000>: ");
}

void BaseCommand::input(CommandContext& ctx, const std::string& text) {
    if (trimmed(text).empty()) {
        done_ = true; // kept as it is
        return;
    }
    if (const auto p = read_point(ctx, text)) {
        ctx.submit(core::SetInsBaseCommand{*p});
        done_ = true;
    }
}

void LimitsCommand::start(CommandContext& ctx) {
    const CommandContext::Limits lim = ctx.limits();
    ctx.echo(std::string("Reset Model space limits (limits checking ") + (lim.on ? "on" : "off") + "):");
    ctx.set_prompt("Specify lower left corner or [ON/OFF] <" + fmt4(lim.min.x) + "," + fmt4(lim.min.y) + ">: ");
}

void LimitsCommand::input(CommandContext& ctx, const std::string& text) {
    const std::string t = trimmed(text);
    const std::string u = upper(t);
    const CommandContext::Limits lim = ctx.limits();
    if (!second_) {
        if (u == "ON" || u == "OFF") {
            core::SetLimitsCommand c;
            c.on = u == "ON";
            c.corners = false;
            ctx.submit(c);
            done_ = true;
            return;
        }
        lower_ = lim.min;
        if (!t.empty()) {
            const CoordParse p = parse_coordinate(t, std::nullopt);
            if (!p.ok) {
                ctx.echo(p.error);
                return;
            }
            lower_ = p.point;
        }
        second_ = true;
        ctx.set_prompt("Specify upper right corner <" + fmt4(lim.max.x) + "," + fmt4(lim.max.y) + ">: ");
        return;
    }
    core::Vec2 upper_pt = lim.max;
    if (!t.empty()) {
        const CoordParse p = parse_coordinate(t, std::nullopt);
        if (!p.ok) {
            ctx.echo(p.error);
            return;
        }
        upper_pt = p.point;
    }
    if (upper_pt.x <= lower_.x || upper_pt.y <= lower_.y) {
        ctx.echo("The upper right corner must be above and to the right of the lower left.");
        return;
    }
    ctx.submit(core::SetLimitsCommand{lower_, upper_pt, lim.on, true});
    done_ = true;
}

void LimitsCommand::cancel(CommandContext& ctx) {
    ctx.echo("*Cancel*");
    done_ = true;
}

std::optional<core::Vec2> ask_point(CommandContext& ctx, const std::string& text) { return read_point(ctx, text); }

} // namespace musacad::command
