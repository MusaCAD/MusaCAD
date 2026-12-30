// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// Centre marks and centre lines as objects (#45): made, and made again when the circle, arc or
// lines they are of change. As a dimension's points, what they are of is known by where it is.

#include <algorithm>
#include <cmath>
#include <iterator>

#include "musacad/core/center_object.hpp"
#include "musacad/core/geometry_engine.hpp"

namespace musacad::core {

namespace {

using Kind = CenterObject::Kind;

bool same_place(Vec2 a, Vec2 b) {
    return distance(a, b) <= 1e-9 * std::max({1.0, std::abs(a.x), std::abs(a.y), std::abs(b.x), std::abs(b.y)});
}

/// The definition's lines. False when there is nothing to draw between the two lines.
bool draw(const CenterObject& c, BlockDef& def) {
    EntityProps plain{}; // on layer 0 and ByBlock: as the reference is set
    plain.set_color_by_block(true);
    plain.set_linetype_by_block(true);
    plain.set_lineweight_by_block(true);
    EntityProps dashed = plain;
    dashed.set_linetype_by_layer(false);
    dashed.linetype = Linetype::Center;
    const auto line = [&](Vec2 a, Vec2 b, const EntityProps& p) {
        def.content.lines.push_back(LineData{a, b, p});
    };
    if (c.kind == Kind::Mark) {
        def.base = c.center;
        line(c.center - Vec2{c.size, 0.0}, c.center + Vec2{c.size, 0.0}, plain);
        line(c.center - Vec2{0.0, c.size}, c.center + Vec2{0.0, c.size}, plain);
        if (c.radius > c.size) {
            for (const Vec2 u : {Vec2{1.0, 0.0}, Vec2{-1.0, 0.0}, Vec2{0.0, 1.0}, Vec2{0.0, -1.0}}) {
                line(c.center + u * (2.0 * c.size), c.center + u * (c.radius + c.size), dashed);
            }
        }
        return true;
    }
    const Vec2 s = (c.a1 + c.a2) * 0.5;
    const Vec2 e = (c.b1 + c.b2) * 0.5;
    if (distance(s, e) < 1e-9) {
        return false;
    }
    const Vec2 u = normalized(e - s) * c.size;
    def.base = (s + e) * 0.5;
    line(s - u, e + u, dashed);
    return true;
}

} // namespace

std::optional<CenterObject> GeometryEngine::center_object_of(EntityHandle h) const {
    const InsertData* in = h.kind == EntityKind::Insert && store_.is_valid(h) ? store_.insert(h) : nullptr;
    const BlockDef* b = in != nullptr ? store_.block(in->block) : nullptr;
    if (b == nullptr || b->center.kind == Kind::None) {
        return std::nullopt;
    }
    CenterObject c = b->center;
    c.center = store_.out_of_block(*in, c.center);
    c.radius *= std::abs(in->scale_x);
    for (Vec2* p : {&c.a1, &c.b1, &c.a2, &c.b2}) {
        *p = store_.out_of_block(*in, *p);
    }
    return c;
}

EntityHandle GeometryEngine::make_center_object(const CenterObject& c, const EntityProps& props, std::uint64_t group) {
    BlockDef def;
    if (!draw(c, def)) {
        return EntityHandle::null();
    }
    def.name = unique_block_name();
    def.units = store_.units().insunits;
    def.center = c;
    const Vec2 at = def.base;
    const Command made = AddInsertCommand{store_.add_block(def), at, 1.0, 1.0, 0.0, 0, props, {}};
    const EntityHandle h = create_indexed(made);
    push_create_item(group, h, made);
    return h;
}

EntityHandle GeometryEngine::remake_center_object(EntityHandle h, const CenterObject& c, std::uint64_t group) {
    const Command original = capture_entity(h);
    if (BlockDef probe; !draw(c, probe)) {
        return h;
    }
    // The old one goes first, so the new one takes its handle: it is the same object, changed.
    const EntityProps props = *store_.props(h);
    const std::uint64_t handle = store_.handle_of(h);
    remove_indexed(h);
    push_erase_item(group, h, original);
    store_.give_next_handle(handle);
    const EntityHandle made = make_center_object(c, props, group);
    store_.give_next_handle(0);
    std::replace(selection_.begin(), selection_.end(), h, made);
    geom_dirty_ = true;
    return made;
}

double GeometryEngine::center_mark_size() const {
    const DimStyle* st = store_.dimstyle(store_.current_dimstyle());
    return (st != nullptr ? st->arrow_size : 2.5) * 0.5;
}

void GeometryEngine::apply_center_object(const CenterObjectCommand& c) {
    using Op = CenterObjectCommand::Op;
    if (c.op == Op::Reassociate) {
        const EntityHandle h = pick_nearest(c.picks[0], c.radius);
        std::optional<CenterObject> now = center_object_of(h);
        if (!now) {
            report("Select a center mark or a centerline.");
            return;
        }
        now->follows = true;
        const EntityHandle to = pick_nearest(c.picks[1], c.radius);
        if (now->kind == Kind::Mark) {
            if (const CircleData* ci = to.kind == EntityKind::Circle ? store_.circle(to) : nullptr) {
                now->center = ci->center;
                now->radius = ci->radius;
            } else if (const ArcData* ar = to.kind == EntityKind::Arc ? store_.arc(to) : nullptr) {
                now->center = ar->center;
                now->radius = ar->radius;
            } else {
                report("Select an arc or a circle.");
                return;
            }
        } else {
            const EntityHandle other = pick_nearest(c.picks[2], c.radius);
            const LineData* l1 = to.kind == EntityKind::Line ? store_.line(to) : nullptr;
            const LineData* l2 = other.kind == EntityKind::Line ? store_.line(other) : nullptr;
            if (l1 == nullptr || l2 == nullptr || to == other) {
                report("Select two lines.");
                return;
            }
            const bool turned = dot(l2->b - l2->a, l1->b - l1->a) < 0.0;
            now->a1 = l1->a;
            now->b1 = l1->b;
            now->a2 = turned ? l2->b : l2->a;
            now->b2 = turned ? l2->a : l2->b;
        }
        remake_center_object(h, *now, c.group);
        redo_.clear();
        dirty_ = true;
        report("1 object reassociated.");
        return;
    }
    prune_selection();
    int changed = 0;
    for (const EntityHandle h : std::vector<EntityHandle>(selection_)) {
        std::optional<CenterObject> now = center_object_of(h);
        if (!now) {
            continue;
        }
        if (c.op == Op::Disassociate) {
            if (!now->follows) {
                continue;
            }
            now->follows = false;
        } else {
            now->size = now->kind == Kind::Mark ? center_mark_size() : CenterlineCommand{}.extension;
        }
        remake_center_object(h, *now, c.group);
        ++changed;
    }
    if (changed > 0) {
        redo_.clear();
        dirty_ = true;
    }
    report(std::to_string(changed) + (changed == 1 ? " object" : " objects") +
           (c.op == Op::Disassociate ? " disassociated." : " reset."));
}

void GeometryEngine::follow_center_objects(std::size_t groups, std::uint64_t group, std::size_t items) {
    if (undo_.empty() || undo_.size() < groups) {
        return;
    }
    const Group& last = undo_.back();
    const std::size_t from = last.id == group && undo_.size() == groups ? items : 0;
    if (from >= last.items.size()) {
        return;
    }
    // Is there any that could?
    std::vector<bool> center(store_.block_count(), false);
    bool any = false;
    for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
        const CenterObject& c = store_.block(i)->center;
        center[i] = c.kind != Kind::None && c.follows;
        any = any || center[i];
    }
    if (!any) {
        return;
    }
    // The circles, arcs and lines this edit replaced, and what replaced each.
    struct Round {
        Vec2 center{};
        double radius = 0.0;
    };
    std::vector<Round> old_round;
    std::vector<Round> new_round;
    std::vector<LineData> old_lines;
    std::vector<LineData> new_lines;
    for (auto it = last.items.begin() + static_cast<std::ptrdiff_t>(from); it != last.items.end(); ++it) {
        if (it->is_create && !store_.is_valid(it->handle)) {
            continue;
        }
        if (const auto* ci = std::get_if<AddCircleCommand>(&it->data)) {
            (it->is_create ? new_round : old_round).push_back({ci->center, ci->radius});
        } else if (const auto* ar = std::get_if<AddArcCommand>(&it->data)) {
            (it->is_create ? new_round : old_round).push_back({ar->center, ar->radius});
        } else if (const auto* l = std::get_if<AddLineCommand>(&it->data)) {
            (it->is_create ? new_lines : old_lines).push_back(LineData{l->a, l->b, {}});
        }
    }
    const bool rounds = !old_round.empty() && old_round.size() == new_round.size();
    const bool lines = !old_lines.empty() && old_lines.size() == new_lines.size();
    if (!rounds && !lines) {
        return; // erased, or made into something else: the mark stays as it is
    }
    const std::uint64_t id = last.id;
    std::vector<std::pair<EntityHandle, CenterObject>> follow;
    const auto& inserts = store_.inserts();
    for (std::uint32_t i = 0; i < inserts.slot_count(); ++i) {
        if (!inserts.alive(i) || inserts.data()[i].block >= center.size() || !center[inserts.data()[i].block]) {
            continue;
        }
        const EntityHandle h{i, inserts.generations()[i], EntityKind::Insert};
        CenterObject c = *center_object_of(h);
        bool moved = false;
        if (c.kind == Kind::Mark) {
            for (std::size_t k = 0; rounds && k < old_round.size() && !moved; ++k) {
                if (same_place(c.center, old_round[k].center) && std::abs(c.radius - old_round[k].radius) <= 1e-9 * std::max(1.0, c.radius)) {
                    c.center = new_round[k].center;
                    c.radius = new_round[k].radius;
                    moved = true;
                }
            }
        } else {
            for (const auto& [a, b] : {std::pair{&c.a1, &c.b1}, std::pair{&c.a2, &c.b2}}) {
                for (std::size_t k = 0; lines && k < old_lines.size(); ++k) {
                    if (same_place(*a, old_lines[k].a) && same_place(*b, old_lines[k].b)) {
                        *a = new_lines[k].a;
                        *b = new_lines[k].b;
                    } else if (same_place(*a, old_lines[k].b) && same_place(*b, old_lines[k].a)) {
                        *a = new_lines[k].b;
                        *b = new_lines[k].a;
                    } else {
                        continue;
                    }
                    moved = true;
                    break;
                }
            }
        }
        if (moved && !(c == *center_object_of(h))) {
            follow.emplace_back(h, c);
        }
    }
    for (const auto& [h, c] : follow) {
        remake_center_object(h, c, id);
    }
}

} // namespace musacad::core
