// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// REGION, UNION, SUBTRACT and INTERSECT on the drawing's objects. A region is a reference of an
// anonymous block that holds its boundary, so it is moved, copied, snapped to, plotted and
// exploded as any reference is; the areas are worked out in region.cpp.

#include <algorithm>
#include <cmath>
#include <random>

#include "musacad/core/dynamic_block.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/properties_registry.hpp"
#include "musacad/core/region.hpp"

namespace musacad::core {

std::string GeometryEngine::unique_block_name() const {
    // A number of its own, so what is pasted into another drawing does not meet a namesake.
    std::random_device random;
    for (;;) {
        std::string name = "*U" + std::to_string(random());
        bool used = false;
        for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()) && !used; ++i) {
            used = store_.block(i)->name == name;
        }
        if (!used) {
            return name;
        }
    }
}

std::string GeometryEngine::object_name(EntityHandle h) const {
    if (store_.is_wipeout(h)) {
        return "Wipeout";
    }
    if (h.kind == EntityKind::Insert && store_.is_valid(h)) {
        if (const BlockDef* b = store_.block(store_.insert(h)->block); b != nullptr && b->region) {
            return "Region";
        }
        if (const std::optional<CenterObject> c = center_object_of(h)) {
            return c->kind == CenterObject::Kind::Mark ? "Center Mark" : "Centerline";
        }
        if (const std::optional<DynamicReference> ref = dynamic_reference(h)) {
            if (const BlockArray::Kind k = store_.block(ref->source)->dynamic.array.kind; k != BlockArray::Kind::None) {
                return std::string(array_kind_name(k));
            }
        }
    }
    return kind_name(h.kind);
}

std::optional<region::Loops> GeometryEngine::region_of(EntityHandle h) const {
    const InsertData* in = h.kind == EntityKind::Insert && store_.is_valid(h) ? store_.insert(h) : nullptr;
    const BlockDef* b = in != nullptr ? store_.block(in->block) : nullptr;
    if (b == nullptr || !b->region) {
        return std::nullopt;
    }
    const bool even = std::abs(std::abs(in->scale_x) - std::abs(in->scale_y)) <= 1e-12 * std::abs(in->scale_x);
    const bool mirrored = (in->scale_x < 0.0) != (in->scale_y < 0.0);
    region::Loops out;
    for (const BlockPolyline& p : b->content.polylines) {
        region::Loop loop{p.verts, p.bulges};
        loop.bulges.resize(loop.points.size(), 0.0);
        if (!even && !p.bulges.empty()) { // its arcs are no longer arcs of circles
            GeometryStore one;
            std::vector<Vec2> flat;
            kernel_.tessellate(one, one.add_polyline(p.verts, p.bulges, true), kDefaultTessTolerance * 0.1, flat);
            if (flat.size() > 1 && distance(flat.front(), flat.back()) < 1e-9) {
                flat.pop_back();
            }
            loop = {flat, std::vector<double>(flat.size(), 0.0)};
        }
        for (Vec2& v : loop.points) {
            v = store_.out_of_block(*in, v);
        }
        for (double& bulge : loop.bulges) {
            bulge = mirrored ? -bulge : bulge;
        }
        out.push_back(std::move(loop));
    }
    return out;
}

EntityHandle GeometryEngine::make_region(const region::Loops& loops, const EntityProps& props, std::uint64_t group) {
    BlockDef def;
    def.name = unique_block_name();
    def.units = store_.units().insunits;
    def.region = true;
    Vec2 lo = loops.front().points.front();
    Vec2 hi = lo;
    EntityProps of_reference{}; // on layer 0 and ByBlock: it looks as its reference is set to
    of_reference.set_color_by_block(true);
    of_reference.set_linetype_by_block(true);
    of_reference.set_lineweight_by_block(true);
    of_reference.transparency = EntityProps::kTransparencyByBlock;
    for (const region::Loop& l : loops) {
        for (const Vec2 p : l.points) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
        }
        BlockPolyline line;
        line.verts = l.points;
        line.closed = true;
        line.props = of_reference;
        if (std::any_of(l.bulges.begin(), l.bulges.end(), [](double b) { return b != 0.0; })) {
            line.bulges = l.bulges;
        }
        def.content.polylines.push_back(std::move(line));
    }
    def.base = (lo + hi) * 0.5;
    const Vec2 at = def.base;
    EntityProps own = props;
    own.field_id = 0;
    own.order = 0;
    const Command made = AddInsertCommand{store_.add_block(def), at, 1.0, 1.0, 0.0, 0, own, {}};
    const EntityHandle h = create_indexed(made);
    push_create_item(group, h, made);
    return h;
}

void GeometryEngine::apply_region(const RegionCommand& c) {
    using Op = RegionCommand::Op;
    prune_selection();
    const auto erase = [&](EntityHandle h) {
        const Command original = capture_entity(h);
        remove_indexed(h);
        push_erase_item(c.group, h, original);
    };
    const auto changed = [&] {
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
    };
    if (c.op != Op::Create) {
        std::vector<EntityHandle> regions;
        for (const EntityHandle h : selection_) {
            if (region_of(h)) {
                regions.push_back(h);
            }
        }
        if (c.op == Op::SubtractFrom) {
            subtract_from_ = std::move(regions);
            selection_.clear();
            geom_dirty_ = true;
            if (subtract_from_.empty()) {
                report("No regions selected. REGION makes them from closed shapes.");
            }
            return;
        }
        std::vector<EntityHandle> first = c.op == Op::Subtract ? std::move(subtract_from_) : std::vector<EntityHandle>{};
        subtract_from_.clear();
        std::erase_if(first, [&](EntityHandle h) { return !region_of(h).has_value(); });
        std::erase_if(regions, [&](EntityHandle h) { return std::find(first.begin(), first.end(), h) != first.end(); });
        if (c.op == Op::Subtract ? first.empty() || regions.empty() : regions.size() < 2) {
            report(c.op == Op::Subtract ? "Select at least one region to subtract from and one to subtract."
                                        : "At least 2 regions must be selected. REGION makes them from closed shapes.");
            return;
        }
        const EntityProps props = *store_.props(c.op == Op::Subtract ? first.front() : regions.front());
        region::Loops result;
        if (c.op == Op::Subtract) {
            for (const EntityHandle h : first) {
                result = region::combine(result, *region_of(h), region::Operation::Union);
            }
            for (const EntityHandle h : regions) {
                result = region::combine(result, *region_of(h), region::Operation::Subtract);
            }
        } else {
            result = *region_of(regions.front());
            for (std::size_t i = 1; i < regions.size(); ++i) {
                result = region::combine(result, *region_of(regions[i]),
                                         c.op == Op::Union ? region::Operation::Union : region::Operation::Intersect);
            }
        }
        for (const EntityHandle h : first) {
            erase(h);
        }
        for (const EntityHandle h : regions) {
            erase(h);
        }
        selection_.clear();
        changed();
        if (result.empty()) {
            report("Null region created: no area is left, and the regions are erased.");
            return;
        }
        selection_ = {make_region(result, props, c.group)};
        report("Region created. Area = " + fmt_len(region::area(result)) +
               ",  Perimeter = " + fmt_len(region::perimeter(result)));
        return;
    }

    struct Found {
        region::Loop loop;
        EntityProps props;
        std::vector<EntityHandle> from;
    };
    std::vector<Found> found;
    std::vector<region::Path> open;
    std::vector<EntityHandle> open_from;
    const double fine = kDefaultTessTolerance * 0.1;
    for (const EntityHandle h : selection_) {
        const EntityProps props = *store_.props(h);
        std::vector<Vec2> flat;
        switch (h.kind) {
        case EntityKind::Circle: {
            const CircleData* d = store_.circle(h);
            found.push_back({{{d->center - Vec2{d->radius, 0.0}, d->center + Vec2{d->radius, 0.0}}, {1.0, 1.0}}, props, {h}});
            break;
        }
        case EntityKind::Line: {
            const LineData* d = store_.line(h);
            open.push_back({{d->a, d->b}, {0.0}});
            open_from.push_back(h);
            break;
        }
        case EntityKind::Arc: {
            const ArcData* d = store_.arc(h);
            double turn = d->end_angle - d->start_angle;
            turn -= kTwoPi * std::floor(turn / kTwoPi);
            // Two halves: one bulge cannot be a nearly full turn exactly.
            const auto at = [&](double angle) {
                return d->center + Vec2{std::cos(angle), std::sin(angle)} * d->radius;
            };
            const double half = std::tan(turn / 8.0);
            open.push_back({{at(d->start_angle), at(d->start_angle + turn * 0.5), at(d->end_angle)}, {half, half}});
            open_from.push_back(h);
            break;
        }
        case EntityKind::Polyline: {
            const PolylineData* d = store_.polyline(h);
            const auto v = store_.vertices_of(*d);
            const auto b = store_.bulges_of(*d);
            std::vector<Vec2> points(v.begin(), v.end());
            std::vector<double> bulges(b.begin(), b.end());
            bulges.resize(points.size(), 0.0);
            const bool ends_meet = points.size() > 2 && distance(points.front(), points.back()) < 1e-9;
            if (ends_meet) { // a corner drawn twice
                points.pop_back();
                bulges.pop_back();
            }
            if (d->closed || ends_meet) {
                found.push_back({{std::move(points), std::move(bulges)}, props, {h}});
            } else if (points.size() > 1) {
                bulges.pop_back();
                open.push_back({std::move(points), std::move(bulges)});
                open_from.push_back(h);
            }
            break;
        }
        case EntityKind::Ellipse:
        case EntityKind::Spline:
            kernel_.tessellate(store_, h, fine, flat);
            if (flat.size() < 2) {
                break;
            }
            if (flat.size() > 3 && distance(flat.front(), flat.back()) < 1e-9) {
                flat.pop_back();
                std::vector<double> none(flat.size(), 0.0);
                found.push_back({{std::move(flat), std::move(none)}, props, {h}});
            } else {
                std::vector<double> none(flat.size() - 1, 0.0);
                open.push_back({std::move(flat), std::move(none)});
                open_from.push_back(h);
            }
            break;
        default:
            break;
        }
    }
    std::vector<int> loop_of;
    const std::size_t closed = found.size();
    for (region::Loop& loop : region::join(open, loop_of)) {
        found.push_back({std::move(loop), {}, {}});
    }
    std::size_t left_out = 0;
    for (std::size_t i = 0; i < open_from.size(); ++i) {
        if (loop_of[i] < 0) {
            ++left_out;
            continue;
        }
        Found& f = found[closed + static_cast<std::size_t>(loop_of[i])];
        if (f.from.empty()) {
            f.props = *store_.props(open_from[i]);
        }
        f.from.push_back(open_from[i]);
    }
    std::vector<EntityHandle> made;
    std::size_t crossed = 0;
    for (const Found& f : found) {
        if (region::crosses_itself(f.loop) || std::abs(region::area(f.loop)) <= 0.0) {
            ++crossed;
            continue;
        }
        for (const EntityHandle h : f.from) {
            erase(h);
        }
        made.push_back(make_region({f.loop}, f.props, c.group));
    }
    std::string text = std::to_string(made.size()) + (made.size() == 1 ? " region created." : " regions created.");
    if (crossed > 0) {
        text += " " + std::to_string(crossed) + (crossed == 1 ? " loop crosses" : " loops cross") + " itself.";
    }
    if (left_out > 0) {
        text += " " + std::to_string(left_out) + (left_out == 1 ? " object is" : " objects are") + " not part of a closed loop.";
    }
    if (!made.empty()) {
        selection_ = made;
        changed();
    }
    report(text);
}

} // namespace musacad::core
