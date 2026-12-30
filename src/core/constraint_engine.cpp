// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Parametric constraints in the drawing: adding them to picked objects, keeping them through
// every edit, and the dimensions that drive what they measure. The solving is constraints.hpp's.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <set>

#include "musacad/core/constraints.hpp"
#include "musacad/core/dimension.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/grips.hpp"
#include "musacad/core/math/math.hpp"
#include "musacad/core/spline_eval.hpp"

namespace musacad::core {
namespace {

using Kind = ConstraintKind;
using Shape = ConstrainedShape;

std::optional<Shape> shape_from(const Command& object) {
    if (const auto* l = std::get_if<AddLineCommand>(&object)) {
        return Shape{Shape::Kind::Line, {l->a.x, l->a.y, l->b.x, l->b.y}, {}, false};
    }
    if (const auto* c = std::get_if<AddCircleCommand>(&object)) {
        return Shape{Shape::Kind::Circle, {c->center.x, c->center.y, c->radius}, {}, false};
    }
    if (const auto* a = std::get_if<AddArcCommand>(&object)) {
        return Shape{Shape::Kind::Arc, {a->center.x, a->center.y, a->radius, a->start_angle, a->end_angle}, {}, false};
    }
    if (const auto* p = std::get_if<AddPolylineCommand>(&object)) {
        if (p->fit != 0 || p->points.size() < 2) {
            return std::nullopt; // a fitted curve's points are not its own
        }
        Shape s{Shape::Kind::Polyline, {}, p->bulges, p->closed};
        for (const Vec2& v : p->points) {
            s.v.insert(s.v.end(), {v.x, v.y});
        }
        return s;
    }
    if (const auto* sp = std::get_if<AddSplineCommand>(&object)) {
        // Only one that starts and ends at its end control points (clamped), as ones drawn here do.
        const std::size_t n = sp->control_points.size();
        if (n < 2) {
            return std::nullopt;
        }
        const int degree = spline::effective_degree(static_cast<int>(n), static_cast<int>(sp->degree));
        std::vector<double> knots = sp->knots.empty() ? spline::clamped_knots(static_cast<int>(n), degree) : sp->knots;
        const auto p1 = static_cast<std::size_t>(degree) + 1;
        if (knots.size() != n + p1 || !(knots.back() > knots.front()) ||
            !std::equal(knots.begin() + 1, knots.begin() + static_cast<std::ptrdiff_t>(p1), knots.begin()) ||
            !std::equal(knots.end() - static_cast<std::ptrdiff_t>(p1) + 1, knots.end(), knots.end() - static_cast<std::ptrdiff_t>(p1))) {
            return std::nullopt;
        }
        Shape s{Shape::Kind::Spline, {}, {}, false};
        s.degree = degree;
        s.knots = std::move(knots);
        for (const Vec2& v : sp->control_points) {
            s.v.insert(s.v.end(), {v.x, v.y});
        }
        return s;
    }
    const auto place = [](Vec2 p) { return Shape{Shape::Kind::Place, {p.x, p.y}, {}, false}; };
    if (const auto* t = std::get_if<AddTextCommand>(&object)) {
        return place(t->pos);
    }
    if (const auto* m = std::get_if<AddMTextCommand>(&object)) {
        return place(m->block.pos);
    }
    if (const auto* i = std::get_if<AddInsertCommand>(&object)) {
        return place(i->pos);
    }
    if (const auto* p = std::get_if<AddPointCommand>(&object)) {
        return place(p->p);
    }
    return std::nullopt;
}

void shape_into(const Shape& s, Command& object) {
    const Vec2 first{s.v[0], s.v[1]};
    if (auto* l = std::get_if<AddLineCommand>(&object)) {
        l->a = first;
        l->b = {s.v[2], s.v[3]};
    } else if (auto* c = std::get_if<AddCircleCommand>(&object)) {
        c->center = first;
        c->radius = s.v[2];
    } else if (auto* a = std::get_if<AddArcCommand>(&object)) {
        a->center = first;
        a->radius = s.v[2];
        a->start_angle = s.v[3];
        a->end_angle = s.v[4];
    } else if (auto* p = std::get_if<AddPolylineCommand>(&object)) {
        for (std::size_t i = 0; i < p->points.size(); ++i) {
            p->points[i] = s.point(i);
        }
    } else if (auto* sp = std::get_if<AddSplineCommand>(&object)) {
        bool changed = false;
        for (std::size_t i = 0; i < sp->control_points.size() && 2 * i + 1 < s.v.size(); ++i) {
            const Vec2 to{s.v[2 * i], s.v[2 * i + 1]};
            changed = changed || to != sp->control_points[i];
            sp->control_points[i] = to;
        }
        if (changed) {
            sp->fit = {}; // as with any edit of its control vertices
        }
    } else if (auto* t = std::get_if<AddTextCommand>(&object)) {
        t->align = t->align + (first - t->pos);
        t->pos = first;
    } else if (auto* m = std::get_if<AddMTextCommand>(&object)) {
        m->block.pos = first;
    } else if (auto* i = std::get_if<AddInsertCommand>(&object)) {
        i->pos = first;
    } else if (auto* q = std::get_if<AddPointCommand>(&object)) {
        q->p = first;
    }
}

std::uint16_t id_in(const Command& object) {
    return std::visit(
        [](const auto& x) -> std::uint16_t {
            if constexpr (requires { x.props->field_id; }) {
                return x.props ? x.props->field_id : std::uint16_t{0};
            } else {
                return 0;
            }
        },
        object);
}

/// What the dimension of a dimensional constraint says: d1=<>, or with an expression of other
/// names behind it fx: d1=<>.
std::string label_of(const Constraint& c) {
    const bool worked_out = std::any_of(c.expression.begin(), c.expression.end(),
                                        [](char ch) { return std::isalpha(static_cast<unsigned char>(ch)) != 0 || ch == '_'; });
    return (worked_out ? "fx: " : "") + c.name + "=<>";
}

std::string trimmed(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())) != 0) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())) != 0) s.remove_suffix(1);
    return std::string(s);
}

/// "name=expression" or only an expression; `name` stays as it was without one.
void read_value(std::string text, std::string& name, std::string& expression) {
    text = trimmed(text);
    if (text.starts_with("fx:") || text.starts_with("FX:")) {
        text = trimmed(std::string_view(text).substr(3));
    }
    if (const std::size_t at = text.find('='); at != std::string::npos) {
        name = trimmed(std::string_view(text).substr(0, at));
        text = trimmed(std::string_view(text).substr(at + 1));
    }
    expression = text;
}

std::string number_text(double v) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.10g", v);
    return buf;
}

bool names(const Constraint& c, std::uint16_t id) {
    return c.dimension == id || std::any_of(c.refs.begin(), c.refs.end(), [&](const ConstraintRef& r) { return r.object == id; });
}

std::vector<ConstraintRef> whole(std::uint16_t id, const Shape& s) {
    std::vector<ConstraintRef> out;
    if (s.kind == Shape::Kind::Polyline) {
        for (std::uint16_t i = 0; i < s.point_count(); ++i) {
            out.push_back({id, i, true});
        }
    } else {
        out.push_back({id, 0, s.kind == Shape::Kind::Place});
    }
    return out;
}

/// Where a point of an object goes when the object takes another shape: its own points to
/// its own points, one on a line at the same part of it, one on a circle at the same angle.
std::optional<Vec2> carried(Vec2 p, const Shape& was, const Shape& now) {
    const double near = 1e-6 * (1.0 + std::abs(p.x) + std::abs(p.y));
    for (std::size_t i = 0; i < was.point_count(); ++i) {
        if (distance(was.point(i), p) <= near) {
            return now.point(i);
        }
    }
    for (std::size_t i = 0; i < was.curve_count(); ++i) {
        const Shape::Curve a = was.curve(i);
        const Shape::Curve b = now.curve(i);
        if (a.round()) {
            if (std::abs(distance(a.a, p) - a.r) <= near) {
                return b.a + (p - a.a) * (b.r / a.r);
            }
            continue;
        }
        const Vec2 d = a.b - a.a;
        const double l2 = dot(d, d);
        if (l2 > 0.0) {
            const double t = dot(p - a.a, d) / l2;
            if (t >= 0.0 && t <= 1.0 && distance(a.a + d * t, p) <= near) {
                return b.a + (b.b - b.a) * t;
            }
        }
    }
    return std::nullopt;
}

/// The part of `now` a part of `was` became, when an edit made an object into one of another
/// kind or with other vertices: the one at the same place.
std::optional<ConstraintRef> part_now(const ConstraintRef& r, const Shape& was, const Shape& now) {
    if (was.kind == now.kind && was.point_count() == now.point_count()) {
        return r;
    }
    const auto same = [](Vec2 a, Vec2 b) { return distance(a, b) <= 1e-7 * (1.0 + std::abs(a.x) + std::abs(a.y)); };
    if (r.point) {
        if (r.part < was.point_count()) {
            for (std::size_t i = 0; i < now.point_count(); ++i) {
                if (same(was.point(r.part), now.point(i))) {
                    return ConstraintRef{r.object, static_cast<std::uint16_t>(i), true};
                }
            }
        }
        return std::nullopt;
    }
    if (r.part < was.curve_count()) {
        const Shape::Curve k = was.curve(r.part);
        for (std::size_t i = 0; i < now.curve_count(); ++i) {
            const Shape::Curve n = now.curve(i);
            if (k.round() ? n.round() && same(k.a, n.a) && std::abs(k.r - n.r) <= 1e-7 * (1.0 + k.r)
                          : !n.round() && ((same(k.a, n.a) && same(k.b, n.b)) || (same(k.a, n.b) && same(k.b, n.a)))) {
                return ConstraintRef{r.object, static_cast<std::uint16_t>(i), false};
            }
        }
    }
    return std::nullopt;
}

} // namespace

std::map<std::uint16_t, EntityHandle> GeometryEngine::constrained_objects(const ConstraintSet& set) const {
    std::set<std::uint16_t> wanted;
    for (const Constraint& c : set.constraints) {
        for (const ConstraintRef& r : c.refs) {
            wanted.insert(r.object);
        }
        if (c.dimension != 0) {
            wanted.insert(c.dimension);
        }
    }
    std::map<std::uint16_t, EntityHandle> out;
    if (wanted.empty()) {
        return out;
    }
    for (const EntityHandle h : all_live()) {
        if (const EntityProps* p = store_.props(h); p != nullptr && p->field_id != 0 && wanted.contains(p->field_id)) {
            out.try_emplace(p->field_id, h);
        }
    }
    return out;
}

ConstrainedShapes GeometryEngine::constrained_shapes(const std::map<std::uint16_t, EntityHandle>& objects) const {
    ConstrainedShapes out;
    for (const auto& [id, h] : objects) {
        if (std::optional<Shape> s = shape_from(capture_entity(h))) {
            out.emplace(id, std::move(*s));
        }
    }
    return out;
}

EntityHandle GeometryEngine::replace_object(EntityHandle h, const Command& with, std::uint64_t group) {
    const Command was = capture_entity(h);
    const auto at = std::find(selection_.begin(), selection_.end(), h);
    remove_indexed(h);
    push_erase_item(group, h, was);
    const EntityHandle made = create_indexed(with);
    push_create_item(group, made, with);
    if (at != selection_.end()) {
        *at = made;
    }
    geom_dirty_ = true;
    return made;
}

void GeometryEngine::change_constraints(ConstraintSet now, std::uint64_t group) {
    if (now == store_.constraints()) {
        return;
    }
    ChangeConstraintsCommand step{std::make_shared<const ConstraintSet>(store_.constraints()),
                                  std::make_shared<const ConstraintSet>(now)};
    if (undo_.empty() || undo_.back().id != group) {
        undo_.push_back(Group{group, {}});
    }
    undo_.back().items.push_back(Item{Command{std::move(step)}, EntityHandle::null(), true});
    redo_.clear();
    store_.set_constraints(std::move(now));
    dirty_ = true;
    geom_dirty_ = true;
}

bool GeometryEngine::satisfy_constraints(const ConstraintSet& set, const std::set<std::uint16_t>& seeds,
                                         const std::vector<ConstraintRef>& held, std::uint64_t group) {
    std::map<std::uint16_t, EntityHandle> objects = constrained_objects(set);
    const ConstrainedShapes all = constrained_shapes(objects);
    // The constraints that hang together with the seeds.
    std::set<std::uint16_t> reached = seeds;
    std::vector<bool> taken(set.constraints.size(), false);
    for (bool more = true; more;) {
        more = false;
        for (std::size_t i = 0; i < set.constraints.size(); ++i) {
            const std::vector<ConstraintRef>& refs = set.constraints[i].refs;
            if (!taken[i] && std::any_of(refs.begin(), refs.end(), [&](const ConstraintRef& r) { return reached.contains(r.object); })) {
                taken[i] = true;
                more = true;
                for (const ConstraintRef& r : refs) {
                    reached.insert(r.object);
                }
            }
        }
    }
    std::vector<Constraint> active;
    ConstrainedShapes shapes;
    for (std::size_t i = 0; i < taken.size(); ++i) {
        if (taken[i] && constraint_fits(set.constraints[i], all)) {
            active.push_back(set.constraints[i]);
            for (const ConstraintRef& r : set.constraints[i].refs) {
                if (const auto at = all.find(r.object); at != all.end()) {
                    shapes.insert(*at);
                }
            }
        }
    }
    if (active.empty()) {
        return true;
    }
    if (!solve_constraints(active, shapes, held)) {
        return false;
    }
    std::vector<EntityHandle> changed;
    std::vector<std::uint16_t> ids;
    for (const auto& [id, s] : shapes) {
        const Shape& was = all.at(id);
        double moved = 0.0;
        for (std::size_t i = 0; i < s.v.size(); ++i) {
            moved = std::max(moved, std::abs(s.v[i] - was.v[i]) / (1.0 + std::abs(was.v[i])));
        }
        if (moved > 1e-12) {
            changed.push_back(objects.at(id));
            ids.push_back(id);
        }
    }
    if (!changed.empty()) {
        // What is drawn on them goes along: associative dimensions and hatches.
        const Followers follows = followers_on(changed);
        for (const std::uint16_t id : ids) {
            Command now = capture_entity(objects.at(id));
            shape_into(shapes.at(id), now);
            objects[id] = replace_object(objects.at(id), now, group);
        }
        move_followers(
            follows,
            [&](Vec2 p) {
                for (const std::uint16_t id : ids) {
                    if (const std::optional<Vec2> to = carried(p, all.at(id), shapes.at(id))) {
                        return *to;
                    }
                }
                return p;
            },
            {}, group);
    }
    draw_constraint_dimensions(set, group);
    return true;
}

void GeometryEngine::draw_constraint_dimensions(const ConstraintSet& set, std::uint64_t group) {
    const std::map<std::uint16_t, EntityHandle> objects = constrained_objects(set);
    const ConstrainedShapes shapes = constrained_shapes(objects);
    for (const Constraint& c : set.constraints) {
        const auto at = objects.find(c.dimension);
        if (!is_dimensional(c.kind) || c.dimension == 0 || at == objects.end() || !constraint_fits(c, shapes)) {
            continue;
        }
        Command now = capture_entity(at->second);
        auto* d = std::get_if<AddDimensionCommand>(&now);
        if (d == nullptr) {
            continue;
        }
        const AddDimensionCommand was = *d;
        place_constraint_dimension(c, shapes, *d);
        d->text_override = label_of(c);
        const double near = 1e-9 * (1.0 + length(was.a) + length(was.b));
        if (distance(was.a, d->a) > near || distance(was.b, d->b) > near || distance(was.line_pt, d->line_pt) > near ||
            was.text_override != d->text_override) {
            (void)replace_object(at->second, now, group);
        }
    }
}

void GeometryEngine::place_constraint_dimension(const Constraint& c, const ConstrainedShapes& shapes, AddDimensionCommand& d) {
    const auto point = [&](std::size_t i) { return shapes.at(c.refs[i].object).point(c.refs[i].part); };
    const auto curve = [&](std::size_t i) { return shapes.at(c.refs[i].object).curve(c.refs[i].part); };
    switch (c.kind) {
    case Kind::Distance:
    case Kind::DistanceX:
    case Kind::DistanceY: {
        const Vec2 a = point(0);
        const Vec2 b = point(1);
        const Vec2 before = (d.a + d.b) * 0.5;
        const Vec2 after = (a + b) * 0.5;
        const Vec2 off = d.line_pt - before;
        if (c.kind == Kind::Distance && distance(d.a, d.b) > 1e-12 && distance(a, b) > 1e-12) {
            // The line stays as far from what it measures, on the same side.
            const Vec2 u = (d.b - d.a) / distance(d.a, d.b);
            const Vec2 w = (b - a) / distance(a, b);
            d.line_pt = after + w * dot(off, u) + Vec2{-w.y, w.x} * cross(u, off);
        } else {
            d.line_pt = after + off;
        }
        d.a = a;
        d.b = b;
        return;
    }
    case Kind::Radius:
    case Kind::Diameter: {
        const Shape::Curve k = curve(0);
        const Vec2 dir = distance(d.a, d.b) > 1e-12 ? (d.b - d.a) / distance(d.a, d.b) : Vec2{1.0, 0.0};
        const Vec2 b = k.a + dir * k.r;
        d.line_pt = d.line_pt + (b - d.b);
        d.a = k.a;
        d.b = b;
        return;
    }
    case Kind::Angle: {
        const Shape::Curve p = curve(0);
        const Shape::Curve q = curve(1);
        const Vec2 u = p.b - p.a;
        const Vec2 w = q.b - q.a;
        const double bent = cross(u, w);
        if (std::abs(bent) < 1e-12 * length(u) * length(w)) {
            return;
        }
        const Vec2 meet = p.a + u * (cross(q.a - p.a, w) / bent);
        const auto far_end = [&](const Shape::Curve& k) { return distance(meet, k.a) > distance(meet, k.b) ? k.a : k.b; };
        d.a = meet;
        d.b = far_end(p);
        d.line_pt = far_end(q);
        if (cross(d.b - d.a, d.line_pt - d.a) < 0.0) {
            std::swap(d.b, d.line_pt); // the arc goes counterclockwise
        }
        return;
    }
    default:
        return;
    }
}

void GeometryEngine::apply_add_constraint(const AddConstraintCommand& c) {
    if (refedit_.active) {
        report("Constraints are for the drawing itself: close the block being edited first.");
        return;
    }
    Constraint made;
    made.kind = c.kind;
    // The objects and their points or segments under the picks. Two picks at a corner find
    // the two objects that meet there.
    ConstrainedShapes shapes;
    for (const ConstraintPick& pick : c.picks) {
        std::vector<EntityHandle> near;
        grid_.query({pick.at.x - c.radius, pick.at.y - c.radius}, {pick.at.x + c.radius, pick.at.y + c.radius}, near);
        double best = std::numeric_limits<double>::max();
        std::optional<ConstraintRef> found;
        EntityHandle on;
        for (const EntityHandle h : near) {
            if (!selectable(h)) {
                continue;
            }
            const std::optional<Shape> s = shape_from(capture_entity(h));
            Vec2 closest;
            if (!s || !kernel_.closest_point(store_, h, pick.at, closest)) {
                continue;
            }
            const bool again = std::any_of(made.refs.begin(), made.refs.end(), [&](const ConstraintRef& r) {
                return store_.props(h)->field_id != 0 && r.object == store_.props(h)->field_id;
            });
            const double off = distance(closest, pick.at);
            if (off > c.radius) {
                continue;
            }
            if (pick.point) {
                std::size_t at = 0;
                double least = std::numeric_limits<double>::max();
                for (std::size_t i = 0; i < s->point_count(); ++i) {
                    if (const double away = distance(s->point(i), pick.at); away < least) {
                        least = away;
                        at = i;
                    }
                }
                // Another object's point at the same place before one of the same object's.
                const double cost = least + (again ? c.radius : 0.0);
                if (cost < best) {
                    best = cost;
                    found = ConstraintRef{0, static_cast<std::uint16_t>(at), true};
                    on = h;
                }
                continue;
            }
            if (s->curve_count() == 0 && c.kind != Kind::Fix && c.kind != Kind::Smooth) {
                continue;
            }
            std::size_t at = 0;
            double least = std::numeric_limits<double>::max();
            for (std::size_t i = 0; i < s->curve_count(); ++i) {
                const Shape::Curve k = s->curve(i);
                double away = 0.0;
                if (k.round()) {
                    away = std::abs(distance(k.a, pick.at) - k.r);
                } else {
                    const Vec2 u = k.b - k.a;
                    const double t = std::clamp(dot(pick.at - k.a, u) / std::max(dot(u, u), 1e-300), 0.0, 1.0);
                    away = distance(k.a + u * t, pick.at);
                }
                if (away < least) {
                    least = away;
                    at = i;
                }
            }
            const double cost = off + (again && s->kind != Shape::Kind::Polyline ? c.radius : 0.0);
            if (cost < best) {
                best = cost;
                found = ConstraintRef{0, static_cast<std::uint16_t>(at), false};
                on = h;
            }
        }
        if (!found) {
            report("No object there that can be constrained.");
            return;
        }
        found->object = static_cast<std::uint16_t>(object_id(on));
        if (found->object == 0) {
            report("The drawing has no object numbers left.");
            return;
        }
        shapes[found->object] = *shape_from(capture_entity(on));
        made.refs.push_back(*found);
    }
    // Smooth: the ends of the two objects that are nearest each other.
    std::optional<ConstraintRef> held_first;
    if (made.kind == Kind::Smooth && made.refs.size() == 2 && !made.refs[0].point && !made.refs[1].point) {
        const auto ends = [&](const ConstraintRef& r) {
            const Shape& s = shapes.at(r.object);
            std::vector<std::uint16_t> out{0, 1};
            if (s.kind == Shape::Kind::Polyline) {
                out = {0, static_cast<std::uint16_t>(s.point_count() - 1)};
            }
            return out;
        };
        double least = std::numeric_limits<double>::max();
        ConstraintRef best_a = made.refs[0];
        ConstraintRef best_b = made.refs[1];
        for (const std::uint16_t i : ends(made.refs[0])) {
            for (const std::uint16_t j : ends(made.refs[1])) {
                const double away = distance(shapes.at(made.refs[0].object).point(i), shapes.at(made.refs[1].object).point(j));
                if (away < least) {
                    least = away;
                    best_a = {made.refs[0].object, i, true};
                    best_b = {made.refs[1].object, j, true};
                }
            }
        }
        // The first object stays as it is: a polyline by the segment at the end.
        const Shape& first = shapes.at(best_a.object);
        held_first = ConstraintRef{best_a.object, static_cast<std::uint16_t>(first.kind == Shape::Kind::Polyline && best_a.part != 0 ? best_a.part - 1 : 0), false};
        made.refs = {best_a, best_b};
    }
    // One line picked for a distance: its two ends. A level or upright one by a polyline's
    // segment: the segment's.
    if ((c.kind == Kind::Distance || c.kind == Kind::DistanceX || c.kind == Kind::DistanceY) && made.refs.size() == 1 &&
        !made.refs[0].point) {
        const ConstraintRef r = made.refs[0];
        const Shape& s = shapes.at(r.object);
        if (s.kind == Shape::Kind::Line) {
            made.refs = {{r.object, 0, true}, {r.object, 1, true}};
        } else if (s.kind == Shape::Kind::Polyline) {
            const auto next = static_cast<std::uint16_t>((r.part + 1u) % s.point_count());
            made.refs = {{r.object, r.part, true}, {r.object, next, true}};
        }
    }
    if (c.either && made.refs.size() == 2 && made.refs[0].point && made.refs[1].point) {
        // DCLINEAR: horizontal or vertical by the side the dimension is put on.
        DimData d;
        d.type = DimType::Linear;
        d.a = shapes.at(made.refs[0].object).point(made.refs[0].part);
        d.b = shapes.at(made.refs[1].object).point(made.refs[1].part);
        d.line_pt = c.line_pt;
        orient_linear_dim(d, std::nullopt, false, 0.0);
        made.kind = std::abs(std::sin(d.aux)) > 0.5 ? Kind::DistanceY : Kind::DistanceX;
    }
    if (c.kind == Kind::Coincident && made.refs.size() == 2 && made.refs[0].point != made.refs[1].point) {
        made.kind = Kind::PointOnCurve;
        if (!made.refs[0].point) {
            std::swap(made.refs[0], made.refs[1]);
        }
    }
    if (!constraint_fits(made, shapes)) {
        report(std::string("That constraint cannot be between those objects: ") + constraint_name(made.kind) + ".");
        return;
    }
    begin_constraint(made, shapes);
    ConstraintSet now = store_.constraints();
    for (const Constraint& other : now.constraints) {
        if (other.kind == made.kind && other.refs == made.refs) {
            report("Those objects have that constraint already.");
            return;
        }
    }
    if (is_dimensional(made.kind)) {
        made.name = free_parameter_name(now, made.kind == Kind::Radius ? "rad" : made.kind == Kind::Diameter ? "dia" : made.kind == Kind::Angle ? "ang" : "d");
        read_value(c.value, made.name, made.expression);
        if (made.expression.empty()) {
            made.expression = number_text(measured(made, shapes));
        }
        const bool used = std::any_of(now.parameters.begin(), now.parameters.end(), [&](const Parameter& p) { return same_parameter_name(p.name, made.name); }) ||
                          std::any_of(now.constraints.begin(), now.constraints.end(), [&](const Constraint& o) { return same_parameter_name(o.name, made.name); });
        if (!parameter_name_ok(made.name) || used) {
            report(used ? "The name \"" + made.name + "\" is used already." : "\"" + made.name + "\" cannot be a parameter's name.");
            return;
        }
    }
    now.constraints.push_back(made);
    if (const std::string wrong = evaluate_parameters(now); !wrong.empty()) {
        report(wrong);
        return;
    }
    std::set<std::uint16_t> seeds;
    for (const ConstraintRef& r : made.refs) {
        seeds.insert(r.object);
    }
    // What was picked first stays where it is, as far as it can.
    if (!satisfy_constraints(now, seeds, {held_first.value_or(made.refs.front())}, c.group)) {
        report("The constraint was not added: it cannot be satisfied together with the others.");
        return;
    }
    if (is_dimensional(made.kind)) {
        const ConstrainedShapes moved = constrained_shapes(constrained_objects(now));
        AddDimensionCommand d;
        d.type = static_cast<std::uint8_t>(made.kind == Kind::Distance   ? DimType::Aligned
                                           : made.kind == Kind::Radius   ? DimType::Radius
                                           : made.kind == Kind::Diameter ? DimType::Diameter
                                           : made.kind == Kind::Angle    ? DimType::Angular
                                                                         : DimType::Linear);
        d.style = store_.current_dimstyle();
        d.group = c.group;
        d.text_override = label_of(made);
        if (made.kind == Kind::Radius || made.kind == Kind::Diameter) {
            const Shape::Curve k = moved.at(made.refs[0].object).curve(made.refs[0].part);
            const Vec2 dir = distance(k.a, c.line_pt) > 1e-12 ? (c.line_pt - k.a) / distance(k.a, c.line_pt) : Vec2{1.0, 0.0};
            d.a = k.a;
            d.b = k.a + dir * k.r;
            d.line_pt = c.line_pt;
        } else {
            place_constraint_dimension(made, moved, d);
            if (made.kind == Kind::Angle) {
                d.aux = std::max(distance(d.a, c.line_pt), 1e-6); // the arc's radius
            } else {
                d.line_pt = c.line_pt;
                d.aux = made.kind == Kind::DistanceY ? kPi / 2.0 : 0.0;
            }
        }
        const EntityHandle h = create_indexed(Command{d});
        push_create_item(c.group, h, capture_entity(h));
        now.constraints.back().dimension = static_cast<std::uint16_t>(object_id(h));
    }
    change_constraints(std::move(now), c.group);
}

void GeometryEngine::apply_constraint_tool(const ConstraintToolCommand& c) {
    ConstraintSet now = store_.constraints();
    using Op = ConstraintToolCommand::Op;
    if (c.op == Op::ShowBars || c.op == Op::HideBars) {
        now.bars = c.op == Op::ShowBars;
        store_.set_constraints(std::move(now)); // how the drawing is shown, not an edit to undo
        geom_dirty_ = true;
        return;
    }
    if (refedit_.active) {
        report("Constraints are for the drawing itself: close the block being edited first.");
        return;
    }
    prune_selection();
    const std::vector<EntityHandle> picked = selection_;
    if (c.op == Op::DeleteOfSelected) {
        std::vector<EntityHandle> dimensions;
        std::set<std::uint16_t> ids;
        for (const EntityHandle h : picked) {
            if (const EntityProps* p = store_.props(h); p != nullptr && p->field_id != 0) {
                ids.insert(p->field_id);
            }
        }
        const std::map<std::uint16_t, EntityHandle> objects = constrained_objects(now);
        const std::size_t before = now.constraints.size();
        std::erase_if(now.constraints, [&](const Constraint& k) {
            if (std::none_of(ids.begin(), ids.end(), [&](std::uint16_t id) { return names(k, id); })) {
                return false;
            }
            if (const auto at = objects.find(k.dimension); k.dimension != 0 && at != objects.end()) {
                dimensions.push_back(at->second);
            }
            return true;
        });
        const std::size_t gone = before - now.constraints.size();
        if (const std::string wrong = evaluate_parameters(now); !wrong.empty()) {
            report("The constraints were not deleted: " + wrong);
            return;
        }
        for (const EntityHandle h : dimensions) {
            const Command was = capture_entity(h);
            remove_indexed(h);
            push_erase_item(c.group, h, was);
        }
        prune_selection();
        change_constraints(std::move(now), c.group);
        report(std::to_string(gone) + (gone == 1 ? " constraint removed." : " constraints removed."));
        return;
    }
    // AUTOCONSTRAIN: what holds already between the selected objects, made to stay.
    ConstrainedShapes shapes;
    for (const EntityHandle h : picked) {
        if (std::optional<Shape> s = shape_from(capture_entity(h)); s && s->kind != Shape::Kind::Place) {
            if (const std::uint32_t id = object_id(h); id != 0) {
                shapes.emplace(static_cast<std::uint16_t>(id), std::move(*s));
            }
        }
    }
    std::size_t added = 0;
    std::set<std::uint16_t> seeds;
    for (Constraint& k : infer_constraints(shapes, c.tolerance)) {
        const bool there = std::any_of(now.constraints.begin(), now.constraints.end(), [&](const Constraint& o) {
            return o.kind == k.kind && (o.refs == k.refs || (o.refs.size() == 2 && k.refs.size() == 2 && o.refs[0] == k.refs[1] && o.refs[1] == k.refs[0]));
        });
        if (!there) {
            for (const ConstraintRef& r : k.refs) {
                seeds.insert(r.object);
            }
            now.constraints.push_back(std::move(k));
            ++added;
        }
    }
    if (added != 0 && !satisfy_constraints(now, seeds, {}, c.group)) {
        report("The constraints were not added: they cannot be satisfied together with the others.");
        return;
    }
    change_constraints(std::move(now), c.group);
    report("Applied " + std::to_string(added) + (added == 1 ? " constraint to " : " constraints to ") + std::to_string(shapes.size()) +
           (shapes.size() == 1 ? " object." : " objects."));
}

void GeometryEngine::apply_set_parameter(const SetParameterCommand& c) {
    using Op = SetParameterCommand::Op;
    ConstraintSet now = store_.constraints();
    const auto user = std::find_if(now.parameters.begin(), now.parameters.end(), [&](const Parameter& p) { return same_parameter_name(p.name, c.name); });
    const auto driving = std::find_if(now.constraints.begin(), now.constraints.end(), [&](const Constraint& k) { return is_dimensional(k.kind) && same_parameter_name(k.name, c.name); });
    const bool known = user != now.parameters.end() || driving != now.constraints.end();
    const auto bad_name = [&](const std::string& name) {
        if (!parameter_name_ok(name)) {
            report("\"" + name + "\" cannot be a parameter's name.");
            return true;
        }
        return false;
    };
    if (c.op == Op::Set) {
        if (!known) {
            if (bad_name(c.name)) {
                return;
            }
            now.parameters.push_back({c.name, trimmed(c.text), 0.0});
        } else {
            (user != now.parameters.end() ? user->expression : driving->expression) = trimmed(c.text);
        }
    } else if (!known) {
        report("There is no parameter named \"" + c.name + "\".");
        return;
    } else if (c.op == Op::Rename) {
        const std::string name = trimmed(c.text);
        const bool used = !same_parameter_name(name, c.name) &&
                          (std::any_of(now.parameters.begin(), now.parameters.end(), [&](const Parameter& p) { return same_parameter_name(p.name, name); }) ||
                           std::any_of(now.constraints.begin(), now.constraints.end(), [&](const Constraint& k) { return same_parameter_name(k.name, name); }));
        if (bad_name(name)) {
            return;
        }
        if (used) {
            report("The name \"" + name + "\" is used already.");
            return;
        }
        const std::string old = user != now.parameters.end() ? user->name : driving->name;
        (user != now.parameters.end() ? user->name : driving->name) = name;
        for (Parameter& p : now.parameters) {
            p.expression = rename_in_expression(p.expression, old, name);
        }
        for (Constraint& k : now.constraints) {
            k.expression = rename_in_expression(k.expression, old, name);
        }
    } else {
        if (user == now.parameters.end()) {
            report("\"" + c.name + "\" belongs to a dimension: erase the dimension to delete it.");
            return;
        }
        // A parameter another expression still uses stays: say which one uses it.
        const auto uses = [&](const std::string& expression) {
            return rename_in_expression(expression, c.name, c.name + "_") != expression;
        };
        for (const Parameter& p : now.parameters) {
            if (&p != &*user && uses(p.expression)) {
                report("\"" + c.name + "\" is used by " + p.name + " = " + p.expression + ", so it is not deleted.");
                return;
            }
        }
        for (const Constraint& k : now.constraints) {
            if (is_dimensional(k.kind) && uses(k.expression)) {
                report("\"" + c.name + "\" is used by " + k.name + " = " + k.expression + ", so it is not deleted.");
                return;
            }
        }
        now.parameters.erase(user);
    }
    (void)take_parameters(std::move(now), c.group);
}

/// The set with new names or expressions: worked out, the objects changed to suit, and kept.
bool GeometryEngine::take_parameters(ConstraintSet now, std::uint64_t group) {
    if (const std::string wrong = evaluate_parameters(now); !wrong.empty()) {
        report(wrong);
        return false;
    }
    std::set<std::uint16_t> seeds;
    std::vector<ConstraintRef> held;
    const ConstraintSet& was = store_.constraints();
    for (std::size_t i = 0; i < now.constraints.size() && i < was.constraints.size(); ++i) {
        if (now.constraints[i].value != was.constraints[i].value) {
            for (const ConstraintRef& r : now.constraints[i].refs) {
                seeds.insert(r.object);
            }
            held.push_back(now.constraints[i].refs.front());
        }
    }
    if (!seeds.empty() && !satisfy_constraints(now, seeds, held, group)) {
        report("The value was not changed: the constraints cannot be satisfied with it.");
        return false;
    }
    draw_constraint_dimensions(now, group); // the names in the dimensions
    change_constraints(std::move(now), group);
    return true;
}

void GeometryEngine::keep_constraints(std::size_t groups, std::uint64_t group, std::size_t items) {
    if (store_.constraints().constraints.empty() || refedit_.active || undo_.empty() || undo_.size() < groups) {
        return;
    }
    const Group& last = undo_.back();
    const std::size_t from = last.id == group && undo_.size() == groups ? items : 0;
    if (from >= last.items.size()) {
        return;
    }
    ConstraintSet now = store_.constraints();
    std::set<std::uint16_t> touched;
    for (std::size_t i = from; i < last.items.size(); ++i) {
        if (std::holds_alternative<ChangeConstraintsCommand>(last.items[i].data)) {
            return; // the constraint commands leave them satisfied themselves
        }
        if (const std::uint16_t id = id_in(last.items[i].data);
            id != 0 && std::any_of(now.constraints.begin(), now.constraints.end(), [&](const Constraint& c) { return names(c, id); })) {
            touched.insert(id);
        }
    }
    if (touched.empty()) {
        return;
    }
    const std::uint64_t id = last.id;
    const std::map<std::uint16_t, EntityHandle> objects = constrained_objects(now);
    const ConstrainedShapes shapes = constrained_shapes(objects);
    // A circle trimmed to an arc, a polyline with a vertex more or less: the constraints go
    // with the points and segments that are still there.
    std::set<std::uint16_t> seen;
    for (std::size_t i = from; i < last.items.size(); ++i) {
        const std::uint16_t object = last.items[i].is_create ? std::uint16_t{0} : id_in(last.items[i].data);
        const auto at = shapes.find(object);
        if (object == 0 || at == shapes.end() || !seen.insert(object).second) {
            continue;
        }
        const std::optional<Shape> was = shape_from(last.items[i].data);
        if (!was || (was->kind == at->second.kind && was->point_count() == at->second.point_count())) {
            continue;
        }
        for (Constraint& c : now.constraints) {
            for (ConstraintRef& r : c.refs) {
                if (r.object != object) {
                    continue;
                }
                const std::optional<ConstraintRef> to = part_now(r, *was, at->second);
                r = to ? *to : ConstraintRef{object, 0xFFFF, r.point}; // no such part: dropped below
                if (to && c.kind == Kind::Fix && !r.point) {
                    c.fixed = at->second.v;
                }
            }
        }
    }
    // An object erased, or made into something else, takes its constraints along; a dimension
    // erased frees what it drove.
    std::vector<EntityHandle> orphans;
    std::erase_if(now.constraints, [&](const Constraint& c) {
        const bool dimension_gone = c.dimension != 0 && !objects.contains(c.dimension);
        if (constraint_fits(c, shapes) && !dimension_gone) {
            return false;
        }
        if (c.dimension != 0 && !dimension_gone) {
            orphans.push_back(objects.at(c.dimension));
        }
        return true;
    });
    for (const EntityHandle h : orphans) {
        const Command was = capture_entity(h);
        remove_indexed(h);
        push_erase_item(id, h, was);
        geom_dirty_ = true;
    }
    if (now.constraints != store_.constraints().constraints) {
        if (!evaluate_parameters(now).empty()) {
            // An expression named what is gone: it keeps the value it had.
            for (Parameter& p : now.parameters) {
                p.expression = number_text(p.value);
            }
            for (Constraint& c : now.constraints) {
                if (is_dimensional(c.kind)) {
                    c.expression = number_text(c.value);
                }
            }
            (void)evaluate_parameters(now);
        }
        change_constraints(now, id);
    }
    // A dimension's text typed over: its new value, or name=value.
    for (std::size_t i = 0; i < now.constraints.size(); ++i) {
        const Constraint& c = now.constraints[i];
        if (c.dimension == 0 || !touched.contains(c.dimension)) {
            continue;
        }
        const Command shown = capture_entity(objects.at(c.dimension));
        const auto* d = std::get_if<AddDimensionCommand>(&shown);
        if (d == nullptr || d->text_override == label_of(c)) {
            continue;
        }
        std::string name = c.name;
        std::string expression;
        read_value(d->text_override, name, expression);
        ConstraintSet with = now;
        Constraint& changed = with.constraints[i];
        if (!expression.empty() && expression != "<>") {
            changed.expression = expression;
        }
        bool good = true;
        if (name != c.name) {
            good = parameter_name_ok(name) && std::none_of(with.parameters.begin(), with.parameters.end(), [&](const Parameter& p) { return same_parameter_name(p.name, name); });
            for (std::size_t k = 0; k < with.constraints.size() && good; ++k) {
                good = k == i || !same_parameter_name(with.constraints[k].name, name);
            }
            if (good) {
                const std::string old = c.name;
                changed.name = name;
                for (Parameter& p : with.parameters) {
                    p.expression = rename_in_expression(p.expression, old, name);
                }
                for (Constraint& k : with.constraints) {
                    k.expression = rename_in_expression(k.expression, old, name);
                }
            } else {
                report("\"" + name + "\" cannot be a parameter's name, or is used already.");
            }
        }
        if (good) {
            (void)take_parameters(std::move(with), id);
        }
        draw_constraint_dimensions(store_.constraints(), id); // its label as it should be
        return;
    }
    std::vector<ConstraintRef> held;
    for (const std::uint16_t t : touched) {
        if (const auto at = shapes.find(t); at != shapes.end()) {
            const std::vector<ConstraintRef> refs = whole(t, at->second);
            held.insert(held.end(), refs.begin(), refs.end());
        }
    }
    if (!satisfy_constraints(now, touched, held, id)) {
        report("The constraints could not be kept in this edit.");
    }
    draw_constraint_dimensions(now, id); // one moved by itself goes back to what it measures
}

void GeometryEngine::publish_constraints(RenderSnapshot& out) const {
    const ConstraintSet& set = store_.constraints();
    out.constraint_marks.clear();
    out.parameters.clear();
    out.constraint_bars = set.bars;
    for (const Parameter& p : set.parameters) {
        out.parameters.push_back({p.name, p.expression, p.value, false});
    }
    for (const Constraint& c : set.constraints) {
        if (is_dimensional(c.kind)) {
            out.parameters.push_back({c.name, c.expression, c.value, true});
        }
    }
    if (!set.bars || set.constraints.empty() || refedit_.active) {
        return;
    }
    std::map<std::uint16_t, EntityHandle> objects = constrained_objects(set);
    std::erase_if(objects, [&](const auto& o) {
        const EntityProps* p = store_.props(o.second);
        return p == nullptr || p->space() != store_.active_space() || p->hidden();
    });
    out.constraint_marks = constraint_marks(set, constrained_shapes(objects));
}

} // namespace musacad::core
