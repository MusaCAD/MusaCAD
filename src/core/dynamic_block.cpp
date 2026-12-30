// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/dynamic_block.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_set>

#include "musacad/core/command_edits.hpp"
#include "musacad/core/geometry_store.hpp"

namespace musacad::core {

namespace {

constexpr std::size_t kMostCopies = 10000;
constexpr std::size_t kMostItems = kArrayItemLimit; // an array's, all its objects together

Vec2 turned(Vec2 v, double angle) {
    const double cs = std::cos(angle);
    const double sn = std::sin(angle);
    return {v.x * cs - v.y * sn, v.x * sn + v.y * cs};
}

Vec2 reflected(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 dir = normalized(b - a);
    return (a + dir * dot(p - a, dir)) * 2.0 - p;
}

// An object of the block as its Add command, for the edits, and what they made of it put back.
AddTextCommand text_command(const BlockText& t) {
    AddTextCommand c;
    c.pos = t.pos;
    c.height = t.height;
    c.rotation = t.rotation;
    c.justify = t.justify;
    c.align = t.align;
    c.width_factor = t.width_factor;
    c.gen = t.gen;
    return c;
}
void put_text(BlockText& t, const AddTextCommand& c) {
    t.pos = c.pos;
    t.height = c.height;
    t.rotation = c.rotation;
    t.align = c.align;
}

Command command_of(const LineData& l) { return AddLineCommand{l.a, l.b, 0, l.props}; }
Command command_of(const CircleData& c) { return AddCircleCommand{c.center, c.radius, 0, c.props}; }
Command command_of(const ArcData& a) {
    return AddArcCommand{a.center, a.radius, a.start_angle, a.end_angle, 0, a.props};
}
Command command_of(const BlockPolyline& p) {
    AddPolylineCommand c;
    c.points = p.verts;
    c.bulges = p.bulges;
    c.widths = p.widths;
    c.closed = p.closed;
    return c;
}
Command command_of(const BlockText& t) { return text_command(t); }
Command command_of(const BlockAttDef& a) {
    AddAttDefCommand c;
    c.text = text_command(a.text);
    return c;
}
Command command_of(const BlockMText& m) {
    AddMTextCommand c;
    c.block = m.block;
    return c;
}
Command command_of(const InsertData& i) {
    return AddInsertCommand{i.block, i.pos, i.scale_x, i.scale_y, i.rotation, 0, i.props, {}};
}
Command command_of(const BlockHatch& h) {
    AddHatchCommand c;
    c.loops = h.loops;
    c.pattern_name = h.pattern_name;
    c.pattern_scale = h.pattern_scale;
    c.pattern_angle = h.pattern_angle;
    c.pattern_origin = h.pattern_origin;
    return c;
}
Command command_of(const MLineData& m) {
    AddMLineCommand c;
    c.points = m.vertices;
    c.closed = m.closed;
    c.style = m.style;
    c.scale = m.scale;
    c.justification = m.justification;
    c.breaks = m.breaks;
    return c;
}

void put(LineData& l, const Command& c) {
    const auto& x = std::get<AddLineCommand>(c);
    l.a = x.a;
    l.b = x.b;
}
void put(CircleData& d, const Command& c) {
    const auto& x = std::get<AddCircleCommand>(c);
    d.center = x.center;
    d.radius = x.radius;
}
void put(ArcData& d, const Command& c) {
    const auto& x = std::get<AddArcCommand>(c);
    d.center = x.center;
    d.radius = x.radius;
    d.start_angle = x.start_angle;
    d.end_angle = x.end_angle;
}
void put(BlockPolyline& d, const Command& c) {
    const auto& x = std::get<AddPolylineCommand>(c);
    d.verts = x.points;
    d.bulges = x.bulges;
    d.widths = x.widths;
}
void put(BlockText& d, const Command& c) { put_text(d, std::get<AddTextCommand>(c)); }
void put(BlockAttDef& d, const Command& c) { put_text(d.text, std::get<AddAttDefCommand>(c).text); }
void put(BlockMText& d, const Command& c) { d.block = std::get<AddMTextCommand>(c).block; }
void put(InsertData& d, const Command& c) {
    const auto& x = std::get<AddInsertCommand>(c);
    d.pos = x.pos;
    d.scale_x = x.scale_x;
    d.scale_y = x.scale_y;
    d.rotation = x.rotation;
}
void put(BlockHatch& d, const Command& c) {
    const auto& x = std::get<AddHatchCommand>(c);
    d.loops = x.loops;
    d.pattern_scale = x.pattern_scale;
    d.pattern_angle = x.pattern_angle;
    d.pattern_origin = x.pattern_origin;
}
void put(MLineData& d, const Command& c) {
    const auto& x = std::get<AddMLineCommand>(c);
    d.vertices = x.points;
    d.scale = x.scale;
    d.breaks = x.breaks;
}

template <class T>
std::uint32_t id_of(const T& item) {
    if constexpr (requires { item.props; }) {
        return item.props.field_id;
    } else {
        return item.text.props.field_id;
    }
}
template <class T>
void clear_id(T& item) {
    if constexpr (requires { item.props; }) {
        item.props.field_id = 0;
    } else {
        item.text.props.field_id = 0;
    }
}

template <class Content, class Fn>
void each_list(Content& c, Fn&& fn) {
    fn(c.lines);
    fn(c.circles);
    fn(c.arcs);
    fn(c.polylines);
    fn(c.texts);
    fn(c.mtexts);
    fn(c.attdefs);
    fn(c.inserts);
    fn(c.hatches);
    fn(c.mlines);
}

/// Moves by `d` the points of `now` that were in the frame in `was`, the object as the block
/// has it: a second stretch goes by where things were, not by where the first one put them.
void stretch_from(Command& now, const Command& was, Vec2 d, Vec2 lo, Vec2 hi) {
    const auto inside = [&](Vec2 p) { return p.x >= lo.x && p.x <= hi.x && p.y >= lo.y && p.y <= hi.y; };
    const auto pull = [&](Vec2& p, Vec2 from) {
        if (inside(from)) {
            p += d;
        }
    };
    const auto pull_all = [&](std::vector<Vec2>& p, const std::vector<Vec2>& from) {
        for (std::size_t i = 0; i < p.size() && i < from.size(); ++i) {
            pull(p[i], from[i]);
        }
    };
    if (auto* l = std::get_if<AddLineCommand>(&now)) {
        const auto& w = std::get<AddLineCommand>(was);
        pull(l->a, w.a);
        pull(l->b, w.b);
    } else if (auto* pl = std::get_if<AddPolylineCommand>(&now)) {
        pull_all(pl->points, std::get<AddPolylineCommand>(was).points);
    } else if (auto* ml = std::get_if<AddMLineCommand>(&now)) {
        pull_all(ml->points, std::get<AddMLineCommand>(was).points);
    } else if (auto* h = std::get_if<AddHatchCommand>(&now)) {
        const auto& w = std::get<AddHatchCommand>(was);
        for (std::size_t i = 0; i < h->loops.size() && i < w.loops.size(); ++i) {
            pull_all(h->loops[i], w.loops[i]);
        }
    } else if (auto* a = std::get_if<AddArcCommand>(&now)) {
        const auto end = [](const AddArcCommand& x, double at) {
            return x.center + Vec2{std::cos(at), std::sin(at)} * x.radius;
        };
        const auto& w = std::get<AddArcCommand>(was);
        const bool first = inside(end(w, w.start_angle));
        const bool second = inside(end(w, w.end_angle));
        if (first && second) {
            a->center += d;
        } else if (first || second) {
            const Vec2 p = end(*a, first ? a->start_angle : a->end_angle);
            const double near = 1e-9 * (1.0 + a->radius + std::abs(p.x) + std::abs(p.y));
            edits::stretch(now, d, p - Vec2{near, near}, p + Vec2{near, near});
        }
    } else {
        // Everything else has one point, and moves with it.
        Command probe = was;
        if (edits::stretch(probe, d, lo, hi)) {
            edits::translate(now, d);
        }
    }
}

double measured(const BlockParameter& p) { return distance(p.a, p.b); }

Vec2 default_value(const BlockParameter& p) {
    using K = BlockParameter::Kind;
    switch (p.kind) {
    case K::Linear:
        return {measured(p), 0.0};
    case K::Count:
    case K::Switch:
        return {1.0, 0.0};
    case K::Sweep:
        return {kTwoPi, 0.0};
    case K::Point:
    case K::Rotation:
    case K::Flip:
    case K::Visibility:
    case K::Spacing:
        break;
    }
    return {};
}

/// The path's length from its start to each of its points.
std::vector<double> lengths_along(const std::vector<Vec2>& path) {
    std::vector<double> at(path.size(), 0.0);
    for (std::size_t i = 1; i < path.size(); ++i) {
        at[i] = at[i - 1] + distance(path[i - 1], path[i]);
    }
    return at;
}

/// The array's numbers, held to what they can be.
struct ArrayNumbers {
    double first = 1.0;   ///< columns or items
    double spacing = 0.0; ///< between them; a polar array's fill angle
    double rows = 1.0;
    double row_spacing = 0.0;
    bool turned = true;
};
ArrayNumbers array_numbers(const BlockArray& a, const ParameterValues& given) {
    const std::vector<BlockParameter> parameters = array_parameters(a.kind);
    ParameterValues v;
    for (std::size_t i = 0; i < parameters.size(); ++i) {
        v.push_back(i < given.size() ? allowed_value(parameters[i], given[i]) : default_value(parameters[i]));
    }
    ArrayNumbers n;
    if (v.size() < 4) {
        return n;
    }
    n = {v[0].x, v[1].x, v[2].x, v[3].x, v.size() < 5 || v[4].x != 0.0};
    if (a.kind == BlockArray::Kind::Path && n.spacing > 0.0) {
        // As many as the path has room for.
        const double room = a.path.empty() ? 0.0 : lengths_along(a.path).back();
        n.first = std::min(n.first, std::floor(room / n.spacing + 1e-9) + 1.0);
    }
    return n;
}

} // namespace

ParameterValues default_values(const DynamicBlock& d) {
    ParameterValues v;
    for (const BlockParameter& p : d.parameters) {
        v.push_back(default_value(p));
    }
    return v;
}

Vec2 allowed_value(const BlockParameter& p, Vec2 value) {
    using K = BlockParameter::Kind;
    if (!std::isfinite(value.x) || !std::isfinite(value.y)) {
        return default_value(p);
    }
    switch (p.kind) {
    case K::Point:
        return value;
    case K::Flip:
        return {value.x != 0.0 ? 1.0 : 0.0, 0.0};
    case K::Visibility:
        return {std::clamp(std::floor(value.x + 0.5), 0.0,
                           p.states.empty() ? 0.0 : static_cast<double>(p.states.size() - 1)),
                0.0};
    case K::Count:
        return {std::clamp(std::floor(value.x + 0.5), 1.0, static_cast<double>(kMostItems)), 0.0};
    case K::Spacing:
        return {value.x, 0.0};
    case K::Sweep: {
        const double v = std::clamp(value.x, -kTwoPi, kTwoPi);
        return {std::abs(v) < 1e-9 ? kTwoPi : v, 0.0};
    }
    case K::Switch:
        return {value.x != 0.0 ? 1.0 : 0.0, 0.0};
    case K::Linear:
    case K::Rotation:
        break;
    }
    double v = value.x;
    const double from = p.kind == K::Linear ? measured(p) : 0.0;
    if (!p.list.empty()) {
        // The nearest of the list, or the block's own value, which is always one of them.
        double best = from;
        for (const double x : p.list) {
            if (std::abs(x - v) < std::abs(best - v)) {
                best = x;
            }
        }
        return {best, 0.0};
    }
    if (p.step > 0.0) {
        v = from + std::round((v - from) / p.step) * p.step; // increments from the block's own value
    }
    const double room = 1e-9 * (1.0 + std::abs(v));
    if (p.min != 0.0 && v < p.min - room) {
        v = p.step > 0.0 ? from + std::ceil((p.min - from) / p.step - 1e-9) * p.step : p.min;
    }
    if (p.max != 0.0 && v > p.max + room) {
        v = p.step > 0.0 ? from + std::floor((p.max - from) / p.step + 1e-9) * p.step : p.max;
    }
    if (p.kind == K::Linear && v <= 0.0) {
        v = p.step > 0.0 ? from - std::ceil(from / p.step - 1.0 - 1e-9) * p.step : 1e-6 * std::max(from, 1.0);
    }
    return {v, 0.0};
}

ParameterValues values_by_name(const DynamicBlock& from, const ParameterValues& values, const DynamicBlock& to) {
    ParameterValues out = default_values(to);
    for (std::size_t i = 0; i < to.parameters.size(); ++i) {
        const BlockParameter& p = to.parameters[i];
        for (std::size_t k = 0; k < from.parameters.size() && k < values.size(); ++k) {
            const BlockParameter& q = from.parameters[k];
            if (q.kind != p.kind || q.name != p.name) {
                continue;
            }
            if (p.kind == BlockParameter::Kind::Visibility) {
                // The state of that name, wherever it is in the list now.
                const auto at = static_cast<std::size_t>(allowed_value(q, values[k]).x);
                for (std::size_t s = 0; at < q.states.size() && s < p.states.size(); ++s) {
                    if (p.states[s].name == q.states[at].name) {
                        out[i] = {static_cast<double>(s), 0.0};
                    }
                }
            } else if (values[k] != default_values(from)[k]) {
                out[i] = allowed_value(p, values[k]);
            }
        }
    }
    return out;
}

std::vector<BlockParameter> array_parameters(BlockArray::Kind kind) {
    using K = BlockParameter::Kind;
    const auto made = [](std::initializer_list<std::pair<K, const char*>> list) {
        std::vector<BlockParameter> out;
        for (const auto& [k, name] : list) {
            BlockParameter p;
            p.kind = k;
            p.name = name;
            out.push_back(std::move(p));
        }
        return out;
    };
    switch (kind) {
    case BlockArray::Kind::Rectangular:
        return made({{K::Count, "Columns"}, {K::Spacing, "Column spacing"}, {K::Count, "Rows"}, {K::Spacing, "Row spacing"}});
    case BlockArray::Kind::Polar:
        return made({{K::Count, "Items"},
                     {K::Sweep, "Fill angle"},
                     {K::Count, "Rows"},
                     {K::Spacing, "Row spacing"},
                     {K::Switch, "Rotate items"}});
    case BlockArray::Kind::Path:
        return made({{K::Count, "Items"},
                     {K::Spacing, "Item spacing"},
                     {K::Count, "Rows"},
                     {K::Spacing, "Row spacing"},
                     {K::Switch, "Align items"}});
    case BlockArray::Kind::None:
        break;
    }
    return {};
}

bool array_items_fit(const BlockDef& def, const ParameterValues& values) {
    const ArrayNumbers n = array_numbers(def.dynamic.array, values);
    std::size_t objects = 0;
    each_list(def.content, [&](const auto& list) { objects += list.size(); });
    return n.first * n.rows * static_cast<double>(std::max<std::size_t>(objects, 1)) <= static_cast<double>(kMostItems);
}

std::string_view array_kind_name(BlockArray::Kind kind) {
    switch (kind) {
    case BlockArray::Kind::Rectangular:
        return "Array (Rectangular)";
    case BlockArray::Kind::Polar:
        return "Array (Polar)";
    case BlockArray::Kind::Path:
        return "Array (Path)";
    case BlockArray::Kind::None:
        break;
    }
    return {};
}

std::vector<ArrayPlace> array_places(const BlockArray& array, const ParameterValues& values, std::size_t most) {
    const ArrayNumbers n = array_numbers(array, values);
    std::vector<ArrayPlace> out;
    const auto each = [&](auto&& place) {
        for (double r = 0.0; r < n.rows; r += 1.0) {
            for (double i = 0.0; i < n.first; i += 1.0) {
                if (out.size() >= most) {
                    return;
                }
                out.push_back(place(i, r));
            }
        }
    };
    switch (array.kind) {
    case BlockArray::Kind::Rectangular:
        each([&](double i, double r) {
            return ArrayPlace{turned({i * n.spacing, r * n.row_spacing}, array.angle), 0.0};
        });
        break;
    case BlockArray::Kind::Polar: {
        const bool full = std::abs(std::abs(n.spacing) - kTwoPi) < 1e-9;
        const double step = n.first > 1.0 ? n.spacing / (full ? n.first : n.first - 1.0) : 0.0;
        const Vec2 arm = array.base - array.center;
        const Vec2 out_dir = length(arm) > 1e-12 ? normalized(arm) : Vec2{};
        each([&](double i, double r) {
            const Vec2 at = turned(arm + out_dir * (r * n.row_spacing), i * step);
            return ArrayPlace{array.center + at - array.base, n.turned ? i * step : 0.0};
        });
        break;
    }
    case BlockArray::Kind::Path: {
        const std::vector<double> along = lengths_along(array.path);
        if (along.size() < 2 || along.back() <= 1e-12) {
            out.push_back({});
            break;
        }
        const bool closed = distance(array.path.front(), array.path.back()) <= 1e-9;
        const double step = n.spacing > 0.0 ? n.spacing
                            : n.first > 1.0 ? along.back() / (closed ? n.first : n.first - 1.0)
                                            : 0.0;
        double start = 0.0;
        bool first = true;
        each([&](double i, double r) {
            const double s = std::min(i * step, along.back());
            // The piece of the path the item is on.
            auto k = static_cast<std::size_t>(std::upper_bound(along.begin(), along.end(), s) - along.begin());
            k = std::clamp<std::size_t>(k, 1, along.size() - 1);
            while (k > 1 && along[k] - along[k - 1] <= 1e-12) {
                --k;
            }
            const Vec2 dir = array.path[k] - array.path[k - 1];
            const double piece = along[k] - along[k - 1];
            const Vec2 p = array.path[k - 1] + dir * (piece > 1e-12 ? (s - along[k - 1]) / piece : 0.0);
            const double angle = std::atan2(dir.y, dir.x);
            if (first) {
                start = angle;
                first = false;
            }
            const Vec2 across{-std::sin(angle), std::cos(angle)};
            return ArrayPlace{p + across * (r * n.row_spacing) - array.base, n.turned ? angle - start : 0.0};
        });
        break;
    }
    case BlockArray::Kind::None:
        out.push_back({});
        break;
    }
    return out;
}

void move_block_content(BlockDef& def, Vec2 about, double turn, Vec2 move) {
    each_list(def.content, [&](auto& list) {
        for (auto& item : list) {
            Command cmd = command_of(item);
            if (turn != 0.0) {
                edits::rotate(cmd, about, turn);
            }
            edits::translate(cmd, move);
            put(item, cmd);
        }
    });
}

namespace {
/// An array's grips: the spacings at the second item, the counts half a step past the last.
void place_array_parameters(const BlockArray& array, const ParameterValues& values, std::vector<PlacedParameter>& out) {
    const ArrayNumbers n = array_numbers(array, values);
    for (PlacedParameter& p : out) {
        p = {array.base, array.base, array.base, false, true};
    }
    const auto line = [&](std::size_t count, Vec2 dir, double number, double spacing) {
        if (spacing == 0.0 || length(dir) < 1e-12) {
            return;
        }
        out[count] = {array.base, array.base + dir * spacing, array.base + dir * (spacing * (number - 0.5)), false, false};
        out[count + 1] = {array.base, array.base + dir, array.base + dir * spacing, false, number < 2.0};
    };
    Vec2 across{};
    if (array.kind == BlockArray::Kind::Rectangular) {
        line(0, turned({1.0, 0.0}, array.angle), n.first, n.spacing);
        across = turned({0.0, 1.0}, array.angle);
    } else if (array.kind == BlockArray::Kind::Polar) {
        const Vec2 arm = array.base - array.center;
        across = length(arm) > 1e-12 ? normalized(arm) : Vec2{};
        if (std::abs(std::abs(n.spacing) - kTwoPi) >= 1e-9 && n.first > 1.0) {
            out[1] = {array.center, array.base, array.center + turned(arm, n.spacing), false, false};
        }
    } else if (array.path.size() >= 2) {
        const Vec2 dir = normalized(array.path[1] - array.path[0]);
        across = {-dir.y, dir.x};
    }
    line(2, across, n.rows, n.row_spacing);
}
} // namespace

std::vector<PlacedParameter> placed_parameters(const DynamicBlock& d, const ParameterValues& values) {
    using K = BlockParameter::Kind;
    std::vector<PlacedParameter> out;
    const ParameterValues plain = default_values(d);
    const auto value = [&](std::size_t i) { return i < values.size() ? values[i] : plain[i]; };
    for (std::size_t i = 0; i < d.parameters.size(); ++i) {
        const BlockParameter& p = d.parameters[i];
        PlacedParameter at{p.a, p.b, p.a, false};
        if (p.kind == K::Point) {
            at.grip = p.a + value(i);
        } else if (p.kind == K::Linear) {
            at.grip = p.a + normalized(p.b - p.a) * value(i).x;
        } else if (p.kind == K::Rotation) {
            at.grip = p.a + turned(p.b - p.a, value(i).x);
        } else if (p.kind == K::Flip) {
            at.grip = (p.a + p.b) * 0.5;
        }
        out.push_back(at);
    }
    if (d.array.kind != BlockArray::Kind::None && out.size() >= 4) {
        place_array_parameters(d.array, values, out);
        return out;
    }
    for (const BlockAction::Kind kind : {BlockAction::Kind::Rotate, BlockAction::Kind::Flip}) {
        for (const BlockAction& a : d.actions) {
            if (a.kind != kind || !a.whole || a.parameter >= d.parameters.size()) {
                continue;
            }
            const BlockParameter& own = d.parameters[a.parameter];
            const double v = value(a.parameter).x;
            if (v == 0.0) {
                continue;
            }
            for (std::size_t i = 0; i < out.size(); ++i) {
                if (i == a.parameter) {
                    continue;
                }
                for (Vec2* p : {&out[i].a, &out[i].b, &out[i].grip}) {
                    *p = kind == BlockAction::Kind::Flip ? reflected(*p, own.a, own.b) : own.a + turned(*p - own.a, v);
                }
                if (kind == BlockAction::Kind::Flip) {
                    out[i].mirrored = !out[i].mirrored;
                }
            }
        }
    }
    return out;
}

Vec2 value_at(const BlockParameter& param, const PlacedParameter& placed, Vec2 value, Vec2 p) {
    using K = BlockParameter::Kind;
    switch (param.kind) {
    case K::Point: {
        // The movement in the block's own directions: `a` to `b` is one of them, however the
        // other parameters have turned the block.
        Vec2 d = p - placed.a;
        const Vec2 was = param.b - param.a;
        const Vec2 now = placed.b - placed.a;
        if (length(was) > 1e-12 && length(now) > 1e-12) {
            d = turned(d, -std::atan2(now.y, now.x));
            if (placed.mirrored) {
                d.y = -d.y;
            }
            d = turned(d, std::atan2(was.y, was.x));
        }
        return allowed_value(param, d);
    }
    case K::Linear:
        return allowed_value(param, {dot(p - placed.a, normalized(placed.b - placed.a)), 0.0});
    case K::Rotation: {
        const Vec2 base = placed.b - placed.a;
        const Vec2 now = p - placed.a;
        if (length(now) < 1e-12) {
            return value;
        }
        double angle = std::atan2(now.y, now.x) - std::atan2(base.y, base.x);
        if (placed.mirrored) {
            angle = -angle;
        }
        angle = std::fmod(angle, kTwoPi);
        if (angle < 0.0) {
            angle += kTwoPi;
        }
        if (angle < 1e-12 || angle > kTwoPi - 1e-12) {
            angle = 0.0;
        }
        return allowed_value(param, {angle, 0.0});
    }
    case K::Flip:
        return {value.x != 0.0 ? 0.0 : 1.0, 0.0};
    case K::Count: {
        const Vec2 step = placed.b - placed.a;
        const double size = dot(step, step);
        return size > 0.0 ? allowed_value(param, {std::floor(dot(p - placed.a, step) / size) + 1.0, 0.0}) : value;
    }
    case K::Spacing:
        return allowed_value(param, {dot(p - placed.a, normalized(placed.b - placed.a)), 0.0});
    case K::Sweep: {
        const Vec2 from = placed.b - placed.a;
        const Vec2 now = p - placed.a;
        if (length(now) < 1e-12 || length(from) < 1e-12) {
            return value;
        }
        double angle = std::atan2(now.y, now.x) - std::atan2(from.y, from.x);
        angle -= kTwoPi * std::floor(angle / kTwoPi); // 0 to a full turn, the way it already goes
        return allowed_value(param, {value.x < 0.0 && angle > 0.0 ? angle - kTwoPi : angle, 0.0});
    }
    case K::Visibility:
    case K::Switch:
        break;
    }
    return value;
}

BlockDef evaluate_dynamic(const BlockDef& def, const ParameterValues& given) {
    using A = BlockAction::Kind;
    BlockDef out = def;
    out.dynamic = {};
    GeometryStore::clear_handles(out.content); // its objects are the block's own, not the dynamic one's
    const DynamicBlock& dyn = def.dynamic;
    ParameterValues values = default_values(dyn);
    for (std::size_t i = 0; i < values.size() && i < given.size(); ++i) {
        values[i] = allowed_value(dyn.parameters[i], given[i]);
    }
    if (dyn.array.kind != BlockArray::Kind::None) {
        std::size_t objects = 0;
        each_list(def.content, [&](const auto& list) { objects += list.size(); });
        const std::vector<ArrayPlace> places =
            array_places(dyn.array, values, kMostItems / std::max<std::size_t>(objects, 1));
        each_list(out.content, [&](auto& list) {
            using Item = typename std::decay_t<decltype(list)>::value_type;
            std::vector<Item> made;
            made.reserve(list.size() * places.size());
            for (std::size_t k = 0; k < places.size(); ++k) {
                for (const Item& item : list) {
                    Item next = item;
                    if (k > 0) {
                        Command cmd = command_of(next);
                        if (places[k].turn != 0.0) {
                            edits::rotate(cmd, dyn.array.base, places[k].turn);
                        }
                        edits::translate(cmd, places[k].move);
                        put(next, cmd);
                        clear_id(next);
                    }
                    made.push_back(std::move(next));
                }
            }
            list = std::move(made);
        });
        return out;
    }
    std::unordered_set<std::uint32_t> hidden;
    for (std::size_t i = 0; i < dyn.parameters.size(); ++i) {
        const BlockParameter& p = dyn.parameters[i];
        const auto s = static_cast<std::size_t>(values[i].x);
        if (p.kind == BlockParameter::Kind::Visibility && s < p.states.size()) {
            hidden.insert(p.states[s].hidden.begin(), p.states[s].hidden.end());
        }
    }
    // Move and Stretch first, all from where the block has things; then Scale, Array, Rotate
    // and Flip, each on what the ones before made.
    [[maybe_unused]] static constexpr A kPasses[][2] = {
        {A::Move, A::Stretch}, {A::Scale, A::Scale}, {A::Array, A::Array}, {A::Rotate, A::Rotate}, {A::Flip, A::Flip}};
    each_list(out.content, [&](auto& list) {
        using Item = typename std::decay_t<decltype(list)>::value_type;
        std::vector<Item> made;
        for (const Item& item : list) {
            const std::uint32_t id = id_of(item);
            if (hidden.contains(id) && id != 0) {
                if constexpr (std::is_same_v<Item, BlockAttDef>) {
                    // An attribute keeps its place, so the references' values stay in theirs.
                    made.push_back(item);
                    made.back().flags |= kAttInvisible;
                }
                continue;
            }
            std::vector<Item> copies{item};
            for (const auto& pass : kPasses) {
                for (const BlockAction& a : dyn.actions) {
                    if ((a.kind != pass[0] && a.kind != pass[1]) || a.parameter >= dyn.parameters.size() || id == 0 ||
                        std::find(a.members.begin(), a.members.end(), id) == a.members.end()) {
                        continue;
                    }
                    const BlockParameter& p = dyn.parameters[a.parameter];
                    const Vec2 v = values[a.parameter];
                    const Vec2 dir = normalized(p.b - p.a);
                    const double was = measured(p);
                    Vec2 d = p.kind == BlockParameter::Kind::Linear ? dir * (v.x - was) : v;
                    d = turned(d, a.offset) * a.multiplier;
                    const auto each = [&](auto&& fn) {
                        for (Item& c : copies) {
                            Command cmd = command_of(c);
                            fn(cmd);
                            put(c, cmd);
                        }
                    };
                    switch (a.kind) {
                    case A::Move:
                        if (length(d) > 0.0) {
                            each([&](Command& c) { edits::translate(c, d); });
                        }
                        break;
                    case A::Stretch:
                        if (length(d) > 0.0) {
                            const Command from = command_of(item);
                            each([&](Command& c) { stretch_from(c, from, d, a.lo, a.hi); });
                        }
                        break;
                    case A::Scale:
                        if (was > 0.0 && v.x > 0.0 && v.x != was) {
                            each([&](Command& c) { edits::scale(c, p.a, v.x / was); });
                        }
                        break;
                    case A::Array: {
                        if constexpr (std::is_same_v<Item, BlockAttDef>) {
                            break; // one attribute, one value
                        }
                        const double space = std::abs(a.spacing);
                        if (space <= 0.0 || v.x <= was) {
                            break;
                        }
                        const double more = std::floor((v.x - was) / space + 1e-9);
                        const std::size_t have = copies.size();
                        for (double k = 1.0; k <= more && copies.size() < kMostCopies; k += 1.0) {
                            for (std::size_t i = 0; i < have; ++i) {
                                Item next = copies[i];
                                Command cmd = command_of(next);
                                edits::translate(cmd, dir * (a.spacing * k));
                                put(next, cmd);
                                clear_id(next);
                                copies.push_back(std::move(next));
                            }
                        }
                        break;
                    }
                    case A::Rotate:
                        if (v.x != 0.0) {
                            each([&](Command& c) { edits::rotate(c, p.a, v.x); });
                        }
                        break;
                    case A::Flip:
                        if (v.x != 0.0) {
                            each([&](Command& c) { edits::mirror(c, p.a, p.b); });
                        }
                        break;
                    }
                }
            }
            for (Item& c : copies) {
                made.push_back(std::move(c));
            }
        }
        list = std::move(made);
    });
    return out;
}

std::string_view parameter_kind_name(BlockParameter::Kind k) {
    switch (k) {
    case BlockParameter::Kind::Point:
        return "Position";
    case BlockParameter::Kind::Linear:
        return "Distance";
    case BlockParameter::Kind::Rotation:
        return "Angle";
    case BlockParameter::Kind::Flip:
        return "Flip state";
    case BlockParameter::Kind::Visibility:
        return "Visibility";
    case BlockParameter::Kind::Count:
        return "Number";
    case BlockParameter::Kind::Spacing:
        return "Spacing";
    case BlockParameter::Kind::Sweep:
        return "Fill angle";
    case BlockParameter::Kind::Switch:
        return "Choice";
    }
    return {};
}

std::string_view action_kind_name(BlockAction::Kind k) {
    switch (k) {
    case BlockAction::Kind::Move:
        return "Move";
    case BlockAction::Kind::Stretch:
        return "Stretch";
    case BlockAction::Kind::Scale:
        return "Scale";
    case BlockAction::Kind::Array:
        return "Array";
    case BlockAction::Kind::Rotate:
        return "Rotate";
    case BlockAction::Kind::Flip:
        return "Flip";
    }
    return {};
}

bool action_fits(BlockAction::Kind a, BlockParameter::Kind p) {
    using A = BlockAction::Kind;
    using K = BlockParameter::Kind;
    switch (a) {
    case A::Move:
    case A::Stretch:
        return p == K::Point || p == K::Linear;
    case A::Scale:
    case A::Array:
        return p == K::Linear;
    case A::Rotate:
        return p == K::Rotation;
    case A::Flip:
        return p == K::Flip;
    }
    return false;
}

} // namespace musacad::core
