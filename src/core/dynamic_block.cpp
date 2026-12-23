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

} // namespace

ParameterValues default_values(const DynamicBlock& d) {
    ParameterValues v;
    for (const BlockParameter& p : d.parameters) {
        v.push_back(p.kind == BlockParameter::Kind::Linear ? Vec2{measured(p), 0.0} : Vec2{});
    }
    return v;
}

Vec2 allowed_value(const BlockParameter& p, Vec2 value) {
    using K = BlockParameter::Kind;
    if (!std::isfinite(value.x) || !std::isfinite(value.y)) {
        return p.kind == K::Linear ? Vec2{measured(p), 0.0} : Vec2{};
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
    case K::Visibility:
        break;
    }
    return value;
}

BlockDef evaluate_dynamic(const BlockDef& def, const ParameterValues& given) {
    using A = BlockAction::Kind;
    BlockDef out = def;
    out.dynamic = {};
    const DynamicBlock& dyn = def.dynamic;
    ParameterValues values = default_values(dyn);
    for (std::size_t i = 0; i < values.size() && i < given.size(); ++i) {
        values[i] = allowed_value(dyn.parameters[i], given[i]);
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
