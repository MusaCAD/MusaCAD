// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/image.hpp"

#include "musacad/core/math/tangent_circle.hpp"
#include "musacad/core/text_mirror.hpp"

#include "musacad/core/ellipse.hpp"
#include "musacad/core/spline_eval.hpp"
#include "musacad/core/units.hpp"

#include "musacad/core/dimension.hpp"
#include "musacad/core/properties_registry.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <ctime>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <iterator>
#include <limits>
#include <map>
#include <span>
#include <optional>
#include <unordered_set>
#include <utility>
#include <variant>

#include "musacad/core/block_resolve.hpp"
#include "musacad/core/entity_bounds.hpp"
#include "musacad/core/grips.hpp"
#include "musacad/core/hatch.hpp"
#include "musacad/core/mleader_blocks.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/csv.hpp"
#include "musacad/core/properties_registry.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/xlsx.hpp"
#include "musacad/core/io/file_writer.hpp"
#include "musacad/core/io/recovery.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/osnap.hpp"
#include "musacad/core/scene_snapshot.hpp"
#include "musacad/core/polyline_ops.hpp"
#include "musacad/core/polyline_width.hpp"
#include "musacad/core/text/text_frame.hpp"
#include "musacad/core/text/mtext.hpp"
#include "musacad/core/text/text_edit.hpp"
#include "musacad/core/text/text_run.hpp"
#include "musacad/core/font_engine.hpp"
#include "musacad/core/hatch_pattern.hpp"
#include "musacad/core/table.hpp"

namespace musacad::core {

namespace {
text::EditSyntax text_edit_syntax(EntityKind kind) {
    if (kind == EntityKind::MText || kind == EntityKind::MLeader) {
        return text::EditSyntax::MText;
    }
    return kind == EntityKind::Dimension ? text::EditSyntax::Dimension : text::EditSyntax::Plain;
}

constexpr std::size_t kArrayObjectLimit = 100000;
constexpr const char* kArrayLimitMessage = "Array exceeds the limit of 100,000 objects. Reduce the item count or increase the spacing.";

bool array_fits(std::size_t sources, int rows, int columns) {
    return sources > 0 && rows > 0 && columns > 0 && sources <= kArrayObjectLimit &&
           static_cast<std::size_t>(rows) <= kArrayObjectLimit / sources &&
           static_cast<std::size_t>(columns) <= kArrayObjectLimit / sources / static_cast<std::size_t>(rows);
}

/// Filename portion of a path (after the last '/' or '\\'), for a document tab name.
/// The directory a drawing lives in ("" for an unsaved one): relative image paths
/// resolve against it.
std::string doc_dir_of(const std::string& path) {
    if (path.empty()) {
        return std::string();
    }
    return std::filesystem::path(path).parent_path().string();
}

std::string doc_basename(const std::string& path) {
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

/// Segment-segment intersection (returns the crossing point if within both).
bool segment_intersection(Vec2 p1, Vec2 p2, Vec2 p3, Vec2 p4, Vec2& out) {
    const Vec2 r = p2 - p1;
    const Vec2 s = p4 - p3;
    const double rxs = cross(r, s);
    if (std::abs(rxs) < 1e-12) {
        return false;
    }
    const Vec2 qp = p3 - p1;
    const double t = cross(qp, s) / rxs;
    const double u = cross(qp, r) / rxs;
    if (t >= 0.0 && t <= 1.0 && u >= 0.0 && u <= 1.0) {
        out = p1 + r * t;
        return true;
    }
    return false;
}
// The draw order an Add* command carries (defined with modify_cmd_props).
std::uint32_t cmd_order(const Command& c);
void set_cmd_order(Command& c, std::uint32_t order);
void as_new_object(Command& c);
} // namespace

void GeometryEngine::start() {
    if (worker_.joinable()) {
        return; // already running
    }
    // The first document ("Drawing1") -- its heavy state is the engine's live members.
    // Initialised here (before the worker launches, so the geometry thread sees it).
    if (doc_metas_.empty()) {
        DocMeta m;
        m.id = next_doc_id_++;
        m.name = "Drawing" + std::to_string(++doc_name_counter_);
        doc_metas_.push_back(std::move(m));
        active_idx_ = 0;
    }
    worker_ = threading::jthread([this](threading::stop_token token) { run(std::move(token)); });
}

void GeometryEngine::stop() noexcept {
    if (worker_.joinable()) {
        worker_.request_stop(); // wakes wait_pop via the stop_token
        worker_.join();
    }
}

void GeometryEngine::run(threading::stop_token token) {
    while (!token.stop_requested()) {
        std::optional<Command> cmd = queue_.wait_pop(token);
        if (!cmd) {
            break; // stop requested with an empty queue
        }
        apply(*cmd);
        // Drain any further pending commands before rebuilding the snapshot, so
        // a burst of edits yields a single coherent publish.
        while (std::optional<Command> more = queue_.try_pop()) {
            apply(*more);
        }
        rebuild_and_publish();
    }
}

EntityHandle GeometryEngine::create_entity(const Command& add_command) {
    // A fresh draw (props unset) lands on the current layer, fully ByLayer; a
    // captured/restored/transformed entity carries its exact props. The apply logic
    // is shared with the grip-preview path via core::add_command_to_store.
    // The current entity properties (CECOLOR / CELTYPE / CELWEIGHT) on the current layer.
    EntityProps fresh = current_props_;
    fresh.layer = store_.current_layer();
    if (dim_layer_ && *dim_layer_ < store_.layers().size() && std::holds_alternative<AddDimensionCommand>(add_command)) {
        fresh.layer = *dim_layer_; // DIMLAYER
    }
    fresh.set_space(store_.active_space()); // a new object belongs to the space being edited
    if (poly_inherit_) {
        if (const auto* pc = std::get_if<AddPolylineCommand>(&add_command);
            pc != nullptr && pc->widths.empty()) {
            AddPolylineCommand with = *pc;
            pline::inherit_widths(poly_inherit_->verts, poly_inherit_->bulges, poly_inherit_->widths,
                                  poly_inherit_->closed, with.points, with.bulges, with.closed,
                                  with.widths);
            if (with.elevation == 0.0) {
                with.elevation = poly_inherit_->elevation;
            }
            if (with.thickness == 0.0) {
                with.thickness = poly_inherit_->thickness;
            }
            return add_command_to_store(store_, Command{std::move(with)}, fresh);
        }
    }
    const EntityHandle h = add_command_to_store(store_, add_command, fresh);
    if (const auto* dc = std::get_if<AddDimensionCommand>(&add_command);
        dc != nullptr && !dc->props && dimassoc_ < 2) {
        store_.set_dim_unassoc(h, true); // DIMASSOC 0 or 1: drawn not associative
    }
    if (const auto* hc = std::get_if<AddHatchCommand>(&add_command); hc != nullptr && !hc->props && !hpassoc_) {
        store_.set_hatch_unassoc(h, true); // HPASSOC 0
    }
    if (const auto* hc = std::get_if<AddHatchCommand>(&add_command);
        hc != nullptr && !hc->props && store_.units().measurement == 1) {
        store_.set_hatch_iso(h, true); // MEASUREMENT 1: the standard pattern as acadiso.pat has it
    }
    return h;
}

void GeometryEngine::inherit_polyline(const Command& original) {
    poly_inherit_.reset();
    const auto* pc = std::get_if<AddPolylineCommand>(&original);
    if (pc == nullptr || (pc->widths.empty() && pc->elevation == 0.0 && pc->thickness == 0.0)) {
        return;
    }
    poly_inherit_ = PolylineInherit{pc->points, pc->bulges, pc->widths,
                                    pc->closed, pc->elevation, pc->thickness};
}

namespace {
// A wide polyline is picked anywhere on its band, not only along its centre line.
double pick_distance_squared(const GeometryStore& store, EntityHandle h, double d2) {
    if (h.kind != EntityKind::Polyline) {
        return d2;
    }
    const PolylineData* p = store.polyline(h);
    if (p == nullptr) {
        return d2;
    }
    const double half = pline::max_width(store.widths_of(*p)) * 0.5;
    if (!(half > 0.0)) {
        return d2;
    }
    const double d = std::max(0.0, std::sqrt(d2) - half);
    return d * d;
}
} // namespace

EntityHandle GeometryEngine::create_indexed(const Command& add_command) {
    const EntityHandle h = create_entity(add_command);
    // CELTSCALE: a fresh draw (props unset in the command) takes the current linetype
    // scale; a captured entity carries its own through the command's props path.
    if (std::abs(current_celtscale_ - 1.0) > 1e-12 && !h.is_null() &&
        std::abs(store_.celtscale(h) - 1.0) < 1e-12) {
        store_.set_celtscale(h, current_celtscale_);
    }
    Vec2 lo;
    Vec2 hi;
    if (entity_aabb(store_, h, lo, hi)) {
        grid_.insert(h, lo, hi);
    }
    return h;
}

void GeometryEngine::remove_indexed(EntityHandle h) {
    grid_.remove(h); // while the handle is still valid
    store_.remove(h);
}

Command GeometryEngine::capture_entity(EntityHandle h) const {
    // Shared with the grip-edit/preview path (core::grips). One capture definition.
    return core::capture_entity(store_, h);
}

EntityHandle GeometryEngine::most_recent_live() const {
    for (auto git = undo_.rbegin(); git != undo_.rend(); ++git) {
        for (auto it = git->items.rbegin(); it != git->items.rend(); ++it) {
            if (it->is_create && store_.is_valid(it->handle)) {
                return it->handle;
            }
        }
    }
    return EntityHandle::null();
}

EntityHandle GeometryEngine::pick_nearest(Vec2 world, double radius) const {
    if (radius <= 0.0) {
        return EntityHandle::null();
    }
    std::vector<EntityHandle> candidates;
    grid_.query({world.x - radius, world.y - radius}, {world.x + radius, world.y + radius},
                candidates);
    EntityHandle best = EntityHandle::null();
    double best_d2 = radius * radius;
    Vec2 cp;
    for (const EntityHandle h : candidates) {
        if (!selectable(h)) {
            continue; // off/frozen aren't drawn; locked is inert
        }
        if (kernel_.closest_point(store_, h, world, cp)) {
            const double d2 = pick_distance_squared(store_, h, length_squared(cp - world));
            if (d2 <= best_d2) {
                best_d2 = d2;
                best = h;
            }
        }
    }
    const auto& xl = store_.xlines();
    for (std::uint32_t i = 0; i < xl.slot_count(); ++i) {
        if (!xl.alive(i)) {
            continue;
        }
        const EntityHandle h{i, xl.generations()[i], EntityKind::Xline};
        if (selectable(h) && kernel_.closest_point(store_, h, world, cp)) {
            const double d2 = length_squared(cp - world);
            if (d2 <= best_d2) {
                best_d2 = d2;
                best = h;
            }
        }
    }
    return best;
}

bool GeometryEngine::selectable(EntityHandle h) const {
    const EntityProps* p = store_.props(h);
    if (p == nullptr) {
        return false;
    }
    const Layer* l = store_.layer(p->layer);
    return l != nullptr && l->on && !l->frozen && !l->locked && !p->hidden() &&
           p->space() == store_.active_space();
}

std::vector<EntityHandle> GeometryEngine::all_live() const { return all_live_in(store_); }

std::vector<EntityHandle> GeometryEngine::all_live_in(const GeometryStore& store) {
    std::vector<EntityHandle> live;
    const auto collect = [&](const auto& arena, EntityKind kind) {
        for (std::uint32_t i = 0; i < arena.slot_count(); ++i) {
            if (arena.alive(i)) {
                live.push_back(EntityHandle{i, arena.generations()[i], kind});
            }
        }
    };
    collect(store.points(), EntityKind::Point);
    collect(store.lines(), EntityKind::Line);
    collect(store.circles(), EntityKind::Circle);
    collect(store.arcs(), EntityKind::Arc);
    collect(store.polylines(), EntityKind::Polyline);
    collect(store.splines(), EntityKind::Spline);
    collect(store.texts(), EntityKind::Text);
    collect(store.attdefs(), EntityKind::AttDef);
    collect(store.dimensions(), EntityKind::Dimension);
    collect(store.leaders(), EntityKind::Leader);
    collect(store.mtexts(), EntityKind::MText);
    collect(store.mleaders(), EntityKind::MLeader);
    collect(store.inserts(), EntityKind::Insert);
    // Hatches were MISSING here. all_live() feeds the load-time spatial-index rebuild,
    // SelectAll and ERASE All -- so a hatch loaded from a file was never indexed and
    // could not be picked, hovered, window-selected or erased (one created in-session
    // worked, because create_indexed inserts it directly, which is why it went unseen).
    // Pre-existing; fixed here because the GD&T arenas would have inherited it exactly.
    collect(store.xlines(), EntityKind::Xline);
    collect(store.ellipses(), EntityKind::Ellipse);
    collect(store.hatches(), EntityKind::Hatch);
    collect(store.fcfs(), EntityKind::Fcf);
    collect(store.datums(), EntityKind::Datum);
    collect(store.images(), EntityKind::Image);
    collect(store.viewports(), EntityKind::Viewport);
    collect(store.tables(), EntityKind::Table);
    collect(store.mlines(), EntityKind::MLine);
    return live;
}

void GeometryEngine::push_create_item(std::uint64_t group, EntityHandle handle, Command data) {
    if (undo_.empty() || undo_.back().id != group) {
        undo_.push_back(Group{group, {}});
    }
    // The draw order the store gave it: a redo makes it again in the same place.
    if (const EntityProps* made = store_.props(handle); made != nullptr && cmd_order(data) == 0) {
        set_cmd_order(data, made->order);
    }
    // A polyline may have taken its widths from the one it replaces (create_entity):
    // the history keeps what was made, so redo makes the same object again.
    if (auto* pc = std::get_if<AddPolylineCommand>(&data);
        pc != nullptr && handle.kind == EntityKind::Polyline) {
        if (const PolylineData* p = store_.polyline(handle)) {
            const std::span<const double> w = store_.widths_of(*p);
            pc->widths.assign(w.begin(), w.end());
            pc->elevation = p->elevation;
            pc->thickness = p->thickness;
        }
    }
    undo_.back().items.push_back(Item{std::move(data), handle, true});
}

void GeometryEngine::push_erase_item(std::uint64_t group, EntityHandle erased, Command data) {
    if (undo_.empty() || undo_.back().id != group) {
        undo_.push_back(Group{group, {}});
    }
    // The erased entity's (now dead) handle is kept as its identity in the history, so
    // when undo re-creates it the neighbouring items can be remapped to the new handle.
    undo_.back().items.push_back(Item{std::move(data), erased, false});
}

void GeometryEngine::do_undo_group() {
    if (undo_.empty()) {
        return;
    }
    Group g = std::move(undo_.back());
    undo_.pop_back();
    // Reverse the items in reverse order so a mixed (erase+create) group undoes
    // cleanly. A re-created entity gets a NEW handle; every history item that named the
    // old one is rewritten to it (see remap_history_handle). Handles are never nulled:
    // a dead handle stays as the identity token the next remap keys on.
    for (auto it = g.items.rbegin(); it != g.items.rend(); ++it) {
        if (const auto* setup = std::get_if<AddPageSetupCommand>(&it->data)) {
            if (it->is_create) store_.remove_page_setup(setup->setup.name);
            else store_.add_page_setup(setup->setup);
            continue;
        }
        if (it->is_create) {
            remove_indexed(it->handle);
        } else {
            const EntityHandle old = it->handle;
            it->handle = create_indexed(it->data);
            remap_history_handle(old, it->handle, g);
        }
    }
    redo_.push_back(std::move(g));
}

void GeometryEngine::do_redo_group() {
    if (redo_.empty()) {
        return;
    }
    Group g = std::move(redo_.back());
    redo_.pop_back();
    for (Item& it : g.items) {
        if (const auto* setup = std::get_if<AddPageSetupCommand>(&it.data)) {
            if (it.is_create) store_.add_page_setup(setup->setup);
            else store_.remove_page_setup(setup->setup.name);
            continue;
        }
        if (it.is_create) {
            const EntityHandle old = it.handle;
            it.handle = create_indexed(it.data);
            remap_history_handle(old, it.handle, g);
        } else {
            remove_indexed(it.handle);
        }
    }
    undo_.push_back(std::move(g));
}

// An entity re-created by undo/redo comes back under a NEW generational handle. Its
// other history items -- the create item of the edit that first made it, the erase item
// of a later edit that replaced it -- still name the old handle; left stale, the next
// undo's remove misses silently and the drawing keeps a duplicate (move, rotate, undo,
// undo once left two objects). Handles are unique over time, so rewriting old -> new
// across both stacks and the group in flight is exact.
void GeometryEngine::remap_history_handle(EntityHandle from, EntityHandle to, Group& in_flight) {
    if (from == to || from.is_null()) {
        return;
    }
    const auto fix = [&](Group& g) {
        for (Item& i : g.items) {
            if (i.handle == from) {
                i.handle = to;
            }
        }
    };
    fix(in_flight);
    for (Group& g : undo_) {
        fix(g);
    }
    for (Group& g : redo_) {
        fix(g);
    }
    std::replace(trim_edges_.begin(), trim_edges_.end(), from, to); // TRIM's chosen edges
    std::replace(pick_hatches_.begin(), pick_hatches_.end(), from, to); // HATCH's picked areas
}

EntityHandle GeometryEngine::last_pick_hatch() const {
    for (auto it = pick_hatches_.rbegin(); it != pick_hatches_.rend(); ++it) {
        if (it->kind == EntityKind::Hatch && store_.is_valid(*it)) {
            return *it;
        }
    }
    return EntityHandle::null();
}

void GeometryEngine::do_undo_op() {
    redo_.clear(); // a transient in-command edit invalidates redo
    while (!undo_.empty() && undo_.back().items.empty()) {
        undo_.pop_back();
    }
    if (undo_.empty()) {
        return;
    }
    Group& g = undo_.back();
    Item it = std::move(g.items.back());
    g.items.pop_back();
    if (const auto* setup = std::get_if<AddPageSetupCommand>(&it.data)) {
        if (it.is_create) store_.remove_page_setup(setup->setup.name);
        else store_.add_page_setup(setup->setup);
    } else if (it.is_create) {
        remove_indexed(it.handle);
    } else {
        create_indexed(it.data);
    }
    if (g.items.empty()) {
        undo_.pop_back();
    }
}

// ---------------------------------------------------------------------------
// Selection
// ---------------------------------------------------------------------------

bool GeometryEngine::sel_contains(EntityHandle h) const {
    return std::find(selection_.begin(), selection_.end(), h) != selection_.end();
}

void GeometryEngine::sel_add(EntityHandle h) {
    if (!h.is_null() && store_.is_valid(h) && !sel_contains(h)) {
        selection_.push_back(h);
    }
}

void GeometryEngine::prune_selection() {
    std::erase_if(selection_, [this](EntityHandle h) { return !store_.is_valid(h); });
}

void GeometryEngine::sel_remove(EntityHandle h) { std::erase(selection_, h); }

void GeometryEngine::remember_selection_step() {
    if (selection_history_.size() >= 64) {
        selection_history_.erase(selection_history_.begin());
    }
    selection_history_.push_back(selection_);
}

void GeometryEngine::announce_found(std::size_t matched, std::size_t before, bool additive,
                                    bool remove, bool announce) {
    if (!announce) {
        return;
    }
    if (remove) {
        const std::size_t removed = before > selection_.size() ? before - selection_.size() : 0;
        report(std::to_string(matched) + " found, " + std::to_string(removed) + " removed, " +
               std::to_string(selection_.size()) + " total.");
        return;
    }
    std::string msg = std::to_string(matched) + " found";
    if (additive && before > 0) {
        msg += ", " + std::to_string(selection_.size()) + " total";
    }
    report(msg + ".");
}

std::size_t GeometryEngine::select_where(const std::function<bool(EntityHandle)>& hit, bool remove,
                                         bool announce) {
    if (announce) {
        remember_selection_step();
    }
    const std::size_t before = selection_.size();
    std::size_t matched = 0;
    for (const EntityHandle h : all_live()) {
        if (!selectable(h) || !hit(h)) {
            continue;
        }
        ++matched;
        if (remove) {
            sel_remove(h);
        } else {
            sel_add(h);
        }
    }
    note_selection_for_windows();
    announce_found(matched, before, true, remove, announce);
    return matched;
}

std::vector<EntityHandle> GeometryEngine::pick_all(Vec2 world, double radius) const {
    std::vector<std::pair<double, EntityHandle>> hits;
    if (radius <= 0.0) {
        return {};
    }
    std::vector<EntityHandle> candidates;
    grid_.query({world.x - radius, world.y - radius}, {world.x + radius, world.y + radius},
                candidates);
    Vec2 cp;
    for (const EntityHandle h : candidates) {
        if (selectable(h) && kernel_.closest_point(store_, h, world, cp)) {
            const double d2 = pick_distance_squared(store_, h, length_squared(cp - world));
            if (d2 <= radius * radius) {
                hits.emplace_back(d2, h);
            }
        }
    }
    std::sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<EntityHandle> out;
    out.reserve(hits.size());
    for (const auto& [d2, h] : hits) {
        out.push_back(h);
    }
    return out;
}

namespace {
// Defined further down (the inquiry helpers); used by the selection filters above them.
double shoelace(const std::vector<Vec2>& p);
double path_length(const std::vector<Vec2>& p, bool closed);
// Does the segment a-b cross any edge of the closed polygon `poly`?
bool segment_crosses_polygon(Vec2 a, Vec2 b, const std::vector<Vec2>& poly) {
    Vec2 hit{};
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const Vec2 p = poly[i];
        const Vec2 q = poly[(i + 1) % poly.size()];
        if (segment_intersection(a, b, p, q, hit)) {
            return true;
        }
    }
    return false;
}
// Case-insensitive wild-card match: `*` any run of characters, `?` any one (AutoCAD's).
bool glob_match(std::string_view pattern, std::string_view text) {
    std::size_t p = 0;
    std::size_t t = 0;
    std::size_t star = std::string_view::npos;
    std::size_t mark = 0;
    const auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
    while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || lower(pattern[p]) == lower(text[t]))) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            mark = t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++mark;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') {
        ++p;
    }
    return p == pattern.size();
}
bool blank(std::string_view sv) {
    return std::all_of(sv.begin(), sv.end(),
                       [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; });
}
} // namespace

bool GeometryEngine::entity_hits_polygon(EntityHandle h, const std::vector<Vec2>& poly,
                                         bool crossing) const {
    if (poly.size() < 3) {
        return false;
    }
    std::vector<Vec2> tess;
    kernel_.tessellate(store_, h, kDefaultTessTolerance, tess);
    if (tess.empty()) {
        return false;
    }
    const bool pairs = h.kind == EntityKind::Insert || h.kind == EntityKind::MLine;
    const std::span<const Vec2> ring(poly.data(), poly.size());
    bool any_inside = false;
    bool all_inside = true;
    for (const Vec2& p : tess) {
        const bool in = point_in_polygon(ring, p);
        any_inside = any_inside || in;
        all_inside = all_inside && in;
    }
    bool crosses = false;
    if (pairs) {
        for (std::size_t i = 0; i + 1 < tess.size() && !crosses; i += 2) {
            crosses = segment_crosses_polygon(tess[i], tess[i + 1], poly);
        }
    } else {
        for (std::size_t i = 1; i < tess.size() && !crosses; ++i) {
            crosses = segment_crosses_polygon(tess[i - 1], tess[i], poly);
        }
    }
    return crossing ? (any_inside || crosses) : (all_inside && !crosses);
}

bool GeometryEngine::entity_hits_fence(EntityHandle h, const std::vector<Vec2>& fence) const {
    if (fence.size() < 2) {
        return false;
    }
    std::vector<Vec2> tess;
    kernel_.tessellate(store_, h, kDefaultTessTolerance, tess);
    const bool pairs = h.kind == EntityKind::Insert || h.kind == EntityKind::MLine;
    Vec2 hit{};
    const auto seg_hits = [&](Vec2 a, Vec2 b) {
        for (std::size_t f = 1; f < fence.size(); ++f) {
            if (segment_intersection(a, b, fence[f - 1], fence[f], hit)) {
                return true;
            }
        }
        return false;
    };
    if (pairs) {
        for (std::size_t i = 0; i + 1 < tess.size(); i += 2) {
            if (seg_hits(tess[i], tess[i + 1])) {
                return true;
            }
        }
    } else {
        for (std::size_t i = 1; i < tess.size(); ++i) {
            if (seg_hits(tess[i - 1], tess[i])) {
                return true;
            }
        }
    }
    return false;
}

void GeometryEngine::select_preview(const SelectPreviewCommand& c) {
    preview_lines_.clear();
    const bool box = c.polygon.empty() && !c.fence;
    if (box && c.min == c.max) {
        return; // cleared
    }
    std::vector<EntityHandle> candidates;
    if (box) {
        grid_.query(c.min, c.max, candidates);
    } else {
        candidates = all_live();
    }
    for (const EntityHandle h : candidates) {
        if (!selectable(h)) {
            continue;
        }
        const bool hit = box       ? entity_hits_rect(h, c.min, c.max, c.crossing)
                         : c.fence ? entity_hits_fence(h, c.polygon)
                                   : entity_hits_polygon(h, c.polygon, c.crossing);
        if (!hit) {
            continue;
        }
        std::vector<Vec2> tess;
        kernel_.tessellate(store_, h, kDefaultTessTolerance, tess);
        if (h.kind == EntityKind::Insert || h.kind == EntityKind::MLine) {
            for (std::size_t i = 0; i + 1 < tess.size(); i += 2) {
                preview_lines_.push_back(tess[i]);
                preview_lines_.push_back(tess[i + 1]);
            }
        } else {
            for (std::size_t i = 1; i < tess.size(); ++i) {
                preview_lines_.push_back(tess[i - 1]);
                preview_lines_.push_back(tess[i]);
            }
        }
    }
}

void GeometryEngine::select_similar(std::uint32_t mode) {
    prune_selection();
    const std::vector<EntityHandle> seeds = selection_;
    if (seeds.empty()) {
        report("SELECTSIMILAR: nothing selected.");
        return;
    }
    const auto style_of = [this](EntityHandle h) -> int {
        switch (h.kind) {
        case EntityKind::Text: return store_.text(h)->style;
        case EntityKind::Dimension: return store_.dimension(h)->style;
        case EntityKind::Leader: return store_.leader(h)->style;
        case EntityKind::MLeader: return store_.mleader(h)->style;
        case EntityKind::Table: return store_.table(h)->style;
        case EntityKind::MLine: return store_.mline(h)->style;
        default: return -1;
        }
    };
    const auto similar = [&](EntityHandle a, EntityHandle b) {
        const EntityProps* pa = store_.props(a);
        const EntityProps* pb = store_.props(b);
        if (pa == nullptr || pb == nullptr) {
            return false;
        }
        if ((mode & 1u) != 0 && (pa->color_by_layer() != pb->color_by_layer() ||
                                 (!pa->color_by_layer() && !(pa->color == pb->color)))) {
            return false;
        }
        if ((mode & 2u) != 0 && pa->layer != pb->layer) {
            return false;
        }
        if ((mode & 4u) != 0 && (pa->linetype_by_layer() != pb->linetype_by_layer() ||
                                 (!pa->linetype_by_layer() && pa->linetype != pb->linetype))) {
            return false;
        }
        if ((mode & 8u) != 0 && std::abs(store_.celtscale(a) - store_.celtscale(b)) > 1e-9) {
            return false;
        }
        if ((mode & 16u) != 0 && (pa->lineweight_by_layer() != pb->lineweight_by_layer() ||
                                  (!pa->lineweight_by_layer() && pa->lineweight != pb->lineweight))) {
            return false;
        }
        if ((mode & 64u) != 0 && style_of(a) != style_of(b)) {
            return false;
        }
        if ((mode & 128u) != 0 && a.kind == EntityKind::Insert &&
            store_.insert(a)->block != store_.insert(b)->block) {
            return false;
        }
        return true;
    };
    remember_selection_step();
    const std::size_t before = selection_.size();
    std::size_t found = 0;
    for (const EntityHandle h : all_live()) {
        if (!selectable(h) || sel_contains(h)) {
            continue;
        }
        for (const EntityHandle sd : seeds) {
            if (sd.kind == h.kind && store_.is_wipeout(sd) == store_.is_wipeout(h) && similar(sd, h)) {
                sel_add(h);
                ++found;
                break;
            }
        }
    }
    note_selection_for_windows();
    report(std::to_string(found) + " found, " + std::to_string(before + found) + " total.");
}

void GeometryEngine::select_filter(const SelectFilterCommand& c) {
    const auto props_of = [this](EntityHandle h) { return store_.props(h); };
    // The property's value for `h`: a number and/or a text; false when `h` has no such
    // property (a circle has no text contents), which is simply "no match".
    const auto value_of = [&](EntityHandle h, double& num, std::string& text) -> bool {
        const EntityProps* p = props_of(h);
        if (p == nullptr) {
            return false;
        }
        switch (c.property) {
        case 0:
            return true;
        case 1:
            text = p->color_by_layer() ? "ByLayer"
                                       : std::to_string(p->color.r) + "," + std::to_string(p->color.g) + "," +
                                             std::to_string(p->color.b);
            return true;
        case 2:
            text = p->layer < store_.layers().size() ? store_.layers()[p->layer].name : "";
            return true;
        case 3: {
            const Linetype lt = p->linetype_by_layer() && p->layer < store_.layers().size()
                                    ? store_.layers()[p->layer].linetype
                                    : p->linetype;
            text = store_.linetype_name(lt);
            return true;
        }
        case 4:
            num = p->lineweight_by_layer() && p->layer < store_.layers().size()
                      ? store_.layers()[p->layer].lineweight
                      : p->lineweight;
            return true;
        case 5:
            num = store_.celtscale(h);
            return true;
        case 6:
            if (h.kind == EntityKind::Circle) {
                num = store_.circle(h)->radius;
                return true;
            }
            if (h.kind == EntityKind::Arc) {
                num = store_.arc(h)->radius;
                return true;
            }
            return false;
        case 7: {
            if (h.kind == EntityKind::Circle || h.kind == EntityKind::Text || h.kind == EntityKind::MText ||
                h.kind == EntityKind::Insert || h.kind == EntityKind::Hatch || h.kind == EntityKind::Point) {
                return false;
            }
            std::vector<Vec2> pts;
            kernel_.tessellate(store_, h, kDefaultTessTolerance, pts);
            if (pts.size() < 2) {
                return false;
            }
            bool closed = false;
            if (h.kind == EntityKind::Polyline) {
                closed = store_.polyline(h)->closed;
            }
            num = path_length(pts, closed);
            return true;
        }
        case 8:
            if (h.kind == EntityKind::Text) {
                text = std::string(store_.string_of(*store_.text(h)));
                return true;
            }
            if (h.kind == EntityKind::MText) {
                text = std::string(store_.string_of(store_.mtext(h)->text));
                return true;
            }
            return false;
        case 9:
            if (h.kind == EntityKind::Insert) {
                const BlockDef* b = store_.block(store_.insert(h)->block);
                text = b != nullptr ? b->name : "";
                return true;
            }
            return false;
        case 10:
            if (h.kind == EntityKind::Text) {
                num = store_.text(h)->height;
                return true;
            }
            if (h.kind == EntityKind::MText) {
                num = store_.mtext(h)->text.height;
                return true;
            }
            return false;
        case 11: {
            if (h.kind == EntityKind::Circle) {
                const double r = store_.circle(h)->radius;
                num = kPi * r * r;
                return true;
            }
            if (h.kind != EntityKind::Polyline && h.kind != EntityKind::Ellipse && h.kind != EntityKind::Spline) {
                return false;
            }
            std::vector<Vec2> pts;
            kernel_.tessellate(store_, h, kDefaultTessTolerance, pts);
            if (pts.size() < 3) {
                return false;
            }
            num = std::abs(shoelace(pts));
            return true;
        }
        default:
            return false;
        }
    };
    const bool textual = c.property == 1 || c.property == 2 || c.property == 3 || c.property == 8 || c.property == 9;
    const auto lower = [](std::string v) {
        for (char& ch : v) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        return v;
    };
    const auto matches = [&](EntityHandle h) {
        if (c.kind == SelectFilterCommand::kWipeout) {
            if (!store_.is_wipeout(h)) {
                return false;
            }
        } else if (c.kind >= 0 && (static_cast<int>(h.kind) != c.kind || store_.is_wipeout(h))) {
            return false;
        }
        double num = 0.0;
        std::string text;
        if (!value_of(h, num, text)) {
            return false;
        }
        if (c.property == 0) {
            return true;
        }
        if (textual) {
            switch (c.op) {
            case 1: return lower(text) != lower(c.text);
            case 4: return glob_match(c.text, text);
            default: return lower(text) == lower(c.text);
            }
        }
        switch (c.op) {
        case 1: return std::abs(num - c.number) > 1e-9;
        case 2: return num > c.number;
        case 3: return num < c.number;
        default: return std::abs(num - c.number) <= 1e-9;
        }
    };
    prune_selection();
    const std::vector<EntityHandle> pool = c.whole_drawing ? all_live() : selection_;
    std::vector<EntityHandle> result;
    for (const EntityHandle h : pool) {
        if (!selectable(h)) {
            continue;
        }
        if (matches(h) == c.include) {
            result.push_back(h);
        }
    }
    remember_selection_step();
    if (!c.append) {
        selection_.clear();
        forget_stretch_windows();
    }
    std::size_t added = 0;
    for (const EntityHandle h : result) {
        if (!sel_contains(h)) {
            sel_add(h);
            ++added;
        }
    }
    note_selection_for_windows();
    report(std::to_string(added) + " found, " + std::to_string(selection_.size()) + " total.");
}

void GeometryEngine::apply_isolate(std::uint8_t mode) {
    std::size_t n = 0;
    if (mode == 2) {
        for (const EntityHandle h : all_live()) {
            const EntityProps* p = store_.props(h);
            if (p != nullptr && p->hidden()) {
                EntityProps np = *p;
                np.set_hidden(false);
                store_.set_props(h, np);
                ++n;
            }
        }
        geom_dirty_ = true;
        dirty_ = n > 0 || dirty_;
        report(n == 0 ? "No hidden objects." : std::to_string(n) + " object(s) shown again.");
        return;
    }
    prune_selection();
    if (selection_.empty()) {
        report(mode == 0 ? "ISOLATEOBJECTS: nothing selected." : "HIDEOBJECTS: nothing selected.");
        return;
    }
    const std::vector<EntityHandle> sel = selection_;
    for (const EntityHandle h : all_live()) {
        const EntityProps* p = store_.props(h);
        if (p == nullptr || p->hidden() || p->space() != store_.active_space()) {
            continue;
        }
        const bool in_sel = std::find(sel.begin(), sel.end(), h) != sel.end();
        if ((mode == 0) ? in_sel : !in_sel) {
            continue;
        }
        EntityProps np = *p;
        np.set_hidden(true);
        store_.set_props(h, np);
        ++n;
    }
    if (mode == 1) {
        selection_.clear();
        forget_stretch_windows();
    }
    geom_dirty_ = true;
    dirty_ = true;
    report(std::to_string(n) + " object(s) hidden. UNISOLATEOBJECTS shows them again.");
}

void GeometryEngine::apply_oops(std::uint64_t group) {
    if (oops_.empty()) {
        report("OOPS: nothing to restore.");
        return;
    }
    std::size_t n = 0;
    for (const Command& cmd : oops_) {
        const EntityHandle h = create_indexed(cmd);
        push_create_item(group, h, cmd);
        ++n;
    }
    oops_.clear();
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(std::to_string(n) + " object(s) restored.");
}

void GeometryEngine::apply_group_edit(const GroupEditCommand& c) {
    std::vector<EntityGroup> gs = store_.groups();
    std::size_t gi = static_cast<std::size_t>(-1);
    if (c.by_pick) {
        if (const EntityHandle h = pick_nearest(c.pick, c.pick_radius); !h.is_null()) {
            gi = store_.group_of(h);
        }
        if (gi == static_cast<std::size_t>(-1)) {
            report("That object is not in a group.");
            return;
        }
    } else {
        gi = store_.group_index(c.name);
        if (gi == static_cast<std::size_t>(-1)) {
            report("No group named \"" + c.name + "\".");
            return;
        }
    }
    EntityGroup& g = gs[gi];
    prune_selection();
    std::string msg;
    switch (c.op) {
    case 0: {
        std::size_t n = 0;
        for (const EntityHandle h : selection_) {
            if (std::find(g.members.begin(), g.members.end(), h) == g.members.end()) {
                g.members.push_back(h);
                ++n;
            }
        }
        msg = std::to_string(n) + " object(s) added to group \"" + g.name + "\".";
        break;
    }
    case 1: {
        const std::size_t before = g.members.size();
        for (const EntityHandle h : selection_) {
            std::erase(g.members, h);
        }
        msg = std::to_string(before - g.members.size()) + " object(s) removed from group \"" + g.name + "\".";
        if (g.members.empty()) {
            gs.erase(gs.begin() + static_cast<std::ptrdiff_t>(gi));
            msg += " The empty group was deleted.";
        }
        break;
    }
    case 2:
        if (c.text.empty() || store_.group_index(c.text) != static_cast<std::size_t>(-1)) {
            report(c.text.empty() ? "A group needs a name." : "Group \"" + c.text + "\" already exists.");
            return;
        }
        msg = "Group \"" + g.name + "\" renamed to \"" + c.text + "\".";
        g.name = c.text;
        break;
    case 3:
        g.description = c.text;
        msg = "Description of group \"" + g.name + "\" set.";
        break;
    case 4:
        g.selectable = c.flag;
        msg = "Group \"" + g.name + "\" is " + (c.flag ? "selectable." : "not selectable.");
        break;
    case 5: {
        const int n = static_cast<int>(g.members.size());
        if (c.from < 0 || c.from >= n || c.to < 0 || c.to >= n) {
            report("Positions run from 0 to " + std::to_string(n - 1) + ".");
            return;
        }
        const EntityHandle m = g.members[static_cast<std::size_t>(c.from)];
        g.members.erase(g.members.begin() + c.from);
        g.members.insert(g.members.begin() + c.to, m);
        msg = "Member " + std::to_string(c.from) + " of group \"" + g.name + "\" moved to " + std::to_string(c.to) + ".";
        break;
    }
    case 6:
        msg = "Group \"" + g.name + "\" exploded.";
        gs.erase(gs.begin() + static_cast<std::ptrdiff_t>(gi));
        break;
    default:
        return;
    }
    store_.set_groups(std::move(gs));
    dirty_ = true;
    geom_dirty_ = true;
    report(msg);
}

void GeometryEngine::list_groups() {
    if (store_.groups().empty()) {
        report("No groups defined.");
        return;
    }
    std::string out = "Group name          Selectable  Objects  Description";
    for (const EntityGroup& g : store_.groups()) {
        std::size_t live = 0;
        for (const EntityHandle m : g.members) {
            live += store_.is_valid(m) ? 1u : 0u;
        }
        std::string line = "\n" + g.name;
        while (line.size() < 21) {
            line += ' ';
        }
        line += g.selectable ? "Yes         " : "No          ";
        std::string n = std::to_string(live);
        while (n.size() < 9) {
            n += ' ';
        }
        out += line + n + g.description;
    }
    report(out);
}

namespace {
bool point_in_rect(Vec2 p, Vec2 mn, Vec2 mx) {
    return p.x >= mn.x && p.x <= mx.x && p.y >= mn.y && p.y <= mx.y;
}
// True if segment a-b intersects the axis-aligned rect [mn,mx].
bool segment_hits_rect(Vec2 a, Vec2 b, Vec2 mn, Vec2 mx) {
    if (point_in_rect(a, mn, mx) || point_in_rect(b, mn, mx)) {
        return true;
    }
    Vec2 hit{};
    const Vec2 c1{mn.x, mn.y};
    const Vec2 c2{mx.x, mn.y};
    const Vec2 c3{mx.x, mx.y};
    const Vec2 c4{mn.x, mx.y};
    return segment_intersection(a, b, c1, c2, hit) || segment_intersection(a, b, c2, c3, hit) ||
           segment_intersection(a, b, c3, c4, hit) || segment_intersection(a, b, c4, c1, hit);
}
} // namespace

bool GeometryEngine::entity_hits_rect(EntityHandle h, Vec2 mn, Vec2 mx, bool crossing) const {
    // Bounding box first: a box entirely outside the rect cannot touch it, and one
    // entirely inside satisfies either mode. Only the straddling cases tessellate.
    Vec2 lo;
    Vec2 hi;
    if (entity_aabb(store_, h, lo, hi)) {
        if (hi.x < mn.x || lo.x > mx.x || hi.y < mn.y || lo.y > mx.y) {
            return false;
        }
        if (lo.x >= mn.x && hi.x <= mx.x && lo.y >= mn.y && hi.y <= mx.y) {
            return true;
        }
    }
    std::vector<Vec2> tess;
    kernel_.tessellate(store_, h, kDefaultTessTolerance, tess);
    if (tess.empty()) {
        return false;
    }
    // An INSERT tessellates to disjoint segment PAIRS (no phantom connectors);
    // crossing must test pair (2i, 2i+1), not consecutive points. So does a multiline.
    const bool pairs = h.kind == EntityKind::Insert || h.kind == EntityKind::MLine;
    if (crossing) {
        if (pairs) {
            for (std::size_t i = 0; i + 1 < tess.size(); i += 2) {
                if (segment_hits_rect(tess[i], tess[i + 1], mn, mx)) {
                    return true;
                }
            }
        } else {
            for (std::size_t i = 1; i < tess.size(); ++i) {
                if (segment_hits_rect(tess[i - 1], tess[i], mn, mx)) {
                    return true;
                }
            }
        }
        return tess.size() == 1 && point_in_rect(tess[0], mn, mx);
    }
    for (const Vec2& p : tess) { // window: every point must be inside
        if (!point_in_rect(p, mn, mx)) {
            return false;
        }
    }
    return true;
}

namespace {
/// Does the (semi-)infinite construction line pass through the rect [mn,mx]? Clips the
/// parametric line base + t*dir to the rect (Liang-Barsky); a RAY restricts t >= 0.
bool xline_hits_rect(const XlineData& x, Vec2 mn, Vec2 mx) {
    double t0 = x.ray ? 0.0 : -std::numeric_limits<double>::infinity();
    double t1 = std::numeric_limits<double>::infinity();
    const double px[2] = {-x.dir.x, x.dir.x};
    const double pq[2] = {x.base.x - mn.x, mx.x - x.base.x};
    const double py[2] = {-x.dir.y, x.dir.y};
    const double qy[2] = {x.base.y - mn.y, mx.y - x.base.y};
    const auto clip = [&](double pp, double qq) {
        if (std::abs(pp) < 1e-12) {
            return qq >= 0.0; // parallel: inside iff on the correct side
        }
        const double r = qq / pp;
        if (pp < 0.0) {
            t0 = std::max(t0, r);
        } else {
            t1 = std::min(t1, r);
        }
        return true;
    };
    for (int i = 0; i < 2; ++i) {
        if (!clip(px[i], pq[i]) || !clip(py[i], qy[i])) {
            return false;
        }
    }
    return t0 <= t1;
}
} // namespace

void GeometryEngine::select_window(Vec2 mn, Vec2 mx, bool crossing, bool additive,
                                   bool announce, bool remove) {
    if (announce) {
        remember_selection_step();
    }
    if (!additive && !remove) {
        selection_.clear();
        forget_stretch_windows();
    }
    const std::size_t before = selection_.size();
    std::size_t matched = 0;
    std::vector<EntityHandle> candidates;
    grid_.query(mn, mx, candidates);
    for (const EntityHandle h : candidates) {
        if (!selectable(h)) {
            continue; // window/crossing select ignores off/frozen/locked layers
        }
        if (entity_hits_rect(h, mn, mx, crossing)) {
            ++matched;
            if (remove) {
                sel_remove(h);
            } else {
                sel_add(h);
            }
        }
    }
    // Construction lines are not in the grid. A CROSSING window catches one whose
    // infinite (or semi-infinite) line passes through the rect; a plain WINDOW never
    // encloses an infinite line, so it is skipped there.
    if (crossing) {
        const auto& xl = store_.xlines();
        for (std::uint32_t i = 0; i < xl.slot_count(); ++i) {
            if (!xl.alive(i)) {
                continue;
            }
            const EntityHandle h{i, xl.generations()[i], EntityKind::Xline};
            const XlineData* xd = xl.get(i, xl.generations()[i]);
            if (xd != nullptr && selectable(h) && xline_hits_rect(*xd, mn, mx)) {
                ++matched;
                if (remove) {
                    sel_remove(h);
                } else {
                    sel_add(h);
                }
            }
        }
    }
    // A CROSSING window is remembered for STRETCH: it is the record of which vertices
    // the user caught. An ordinary window is not -- everything it selects is enclosed,
    // and enclosed objects move whole, which needs no window to decide.
    if (crossing) {
        stretch_windows_.emplace_back(mn, mx);
    }
    note_selection_for_windows();
    announce_found(matched, before, additive, remove, announce);
}

// ---------------------------------------------------------------------------
// Modify
// ---------------------------------------------------------------------------

namespace {

/// STRETCH (issue #24): move only the stored points that lie inside `mn..mx`, leaving the
/// rest of the entity anchored. THE per-kind rule, in one place next to translate_cmd.
///
/// Returns true if anything moved, so the caller can skip entities the window did not
/// touch rather than churning the undo log with no-op recreations.
///
/// Kinds whose shape is defined by a single point (circle, arc, text, insert, image,
/// table, hatch, GD&T) MOVE ENTIRELY when that point is enclosed and are otherwise
/// untouched -- AutoCAD does the same (a circle cannot be stretched). Dimensions move
/// their enclosed DEF POINTS, so a stretched feature's dimension RE-MEASURES for free:
/// the value is computed from those points, never baked.
/// A crossing window on record: {min, max}.
using StretchWindow = std::pair<Vec2, Vec2>;

/// Apply STRETCH's per-kind rule to one captured entity: every "stretch point" (vertex,
/// endpoint, or the single anchor of a rigid object) that lies inside ANY of `windows`,
/// or of the crossing polygons and lassos in `polygons`, moves by `d`; the rest stay.
/// Returns false if nothing moved. A point inside two overlapping windows moves once --
/// membership is a predicate, not a sum.
bool stretch_cmd(Command& c, Vec2 d, std::span<const StretchWindow> windows,
                 std::span<const std::vector<Vec2>> polygons = {}) {
    const auto inside = [&](Vec2 p) {
        for (const StretchWindow& w : windows) {
            if (p.x >= w.first.x && p.x <= w.second.x && p.y >= w.first.y && p.y <= w.second.y) {
                return true;
            }
        }
        for (const std::vector<Vec2>& poly : polygons) {
            if (poly.size() >= 3 && point_in_polygon(poly, p)) {
                return true;
            }
        }
        return false;
    };
    bool moved = false;
    const auto pull = [&](Vec2& p) {
        if (inside(p)) {
            p += d;
            moved = true;
        }
    };
    std::visit(
        [&](auto& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, AddPointCommand>) {
                pull(x.p);
            } else if constexpr (std::is_same_v<T, AddMLineCommand>) {
                for (Vec2& p : x.points) {
                    pull(p); // the vertices inside the window move, as AutoCAD stretches one
                }
            } else if constexpr (std::is_same_v<T, AddXlineCommand>) {
                pull(x.base);
            } else if constexpr (std::is_same_v<T, AddEllipseCommand>) {
                pull(x.center); // rigid, like a circle: moves whole when its centre is caught
            } else if constexpr (std::is_same_v<T, AddSplineCommand>) {
                if (!x.fit.empty()) {
                    // A spline by fit points: those inside the window move, and it is fitted again.
                    for (Vec2& p : x.fit.points) {
                        pull(p);
                    }
                    x.control_points = spline::fit_spline(x.fit.points, static_cast<int>(x.degree),
                                                          static_cast<spline::FitParam>(x.fit.knots), x.fit.tolerance,
                                                          x.fit.closed, x.fit.start_tangent, x.fit.end_tangent);
                    x.knots.clear();
                } else {
                    for (Vec2& p : x.control_points) {
                        pull(p); // control points inside the window move, the rest stay
                    }
                }
            } else if constexpr (std::is_same_v<T, AddLineCommand>) {
                pull(x.a);
                pull(x.b);
            } else if constexpr (std::is_same_v<T, AddPolylineCommand>) {
                if (x.fit != 0 && !x.frame.empty()) {
                    // A fitted polyline: its frame vertices in the window move, and it is
                    // fitted again.
                    const int segs = polyline_ops::fit_segments(x.points.size(), x.frame.size(), x.closed);
                    const bool before = moved;
                    moved = false;
                    for (Vec2& v : x.frame) {
                        pull(v);
                    }
                    if (moved) {
                        polyline_ops::refit(x.fit, x.frame, x.closed, x.tangents, segs, x.points, x.bulges, x.widths);
                    }
                    moved = moved || before;
                } else {
                    for (Vec2& v : x.points) {
                        pull(v);
                    }
                }
            } else if constexpr (std::is_same_v<T, AddArcCommand>) {
                // An arc's stretch points are its two ENDPOINTS. Both inside -> it moves
                // whole. One inside -> that end moves and the arc is rebuilt through the
                // new chord keeping its SAGITTA (height above the chord), the AutoCAD
                // rule: the arc flattens or bulges as its chord changes rather than
                // swinging about a fixed centre. Neither inside -> untouched, even if the
                // centre happens to be in the window: the centre is not a stretch point.
                double sweep = x.end_angle - x.start_angle;
                while (sweep <= 0.0) {
                    sweep += kTwoPi;
                }
                const Vec2 p0{x.center.x + x.radius * std::cos(x.start_angle),
                              x.center.y + x.radius * std::sin(x.start_angle)};
                const Vec2 p1{x.center.x + x.radius * std::cos(x.end_angle),
                              x.center.y + x.radius * std::sin(x.end_angle)};
                const bool i0 = inside(p0);
                const bool i1 = inside(p1);
                if (i0 && i1) {
                    x.center += d;
                    moved = true;
                } else if (i0 || i1) {
                    // Signed sagitta: the arc's midpoint measured along the chord's left
                    // normal. Negative for a minor CCW arc (it bulges away from the centre,
                    // which sits on the left), positive for a major one.
                    const double mid = x.start_angle + sweep * 0.5;
                    const Vec2 m{x.center.x + x.radius * std::cos(mid),
                                 x.center.y + x.radius * std::sin(mid)};
                    const Vec2 chord = p1 - p0;
                    const double len = length(chord);
                    if (len > 1e-12) {
                        const Vec2 n{-chord.y / len, chord.x / len};
                        const Vec2 q{(p0.x + p1.x) * 0.5, (p0.y + p1.y) * 0.5};
                        const double h = dot(m - q, n);
                        const Vec2 np0 = i0 ? p0 + d : p0;
                        const Vec2 np1 = i1 ? p1 + d : p1;
                        const Vec2 nc = np1 - np0;
                        const double nl = length(nc);
                        if (nl > 1e-12 && std::abs(h) > 1e-9) {
                            const Vec2 nn{-nc.y / nl, nc.x / nl};
                            const Vec2 nq{(np0.x + np1.x) * 0.5, (np0.y + np1.y) * 0.5};
                            const double r = (nl * nl * 0.25 + h * h) / (2.0 * std::abs(h));
                            // Centre: r back from the new arc midpoint, on the side away
                            // from it -- left of the chord for a minor arc, right for major.
                            const double sgn = h < 0.0 ? -1.0 : 1.0;
                            const Vec2 centre{nq.x + nn.x * (h - sgn * r), nq.y + nn.y * (h - sgn * r)};
                            x.center = centre;
                            x.radius = r;
                            x.start_angle = std::atan2(np0.y - centre.y, np0.x - centre.x);
                            x.end_angle = std::atan2(np1.y - centre.y, np1.x - centre.x);
                            moved = true;
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, AddDimensionCommand>) {
                // Def points re-measure; the placement point follows so the dimension
                // line keeps its offset from the feature it now describes.
                pull(x.a);
                pull(x.b);
                pull(x.line_pt);
                pull(x.origin);
            } else if constexpr (std::is_same_v<T, AddLeaderCommand>) {
                pull(x.tip);
                pull(x.knee);
            } else if constexpr (std::is_same_v<T, AddMLeaderCommand>) {
                for (Vec2& v : x.vertices) {
                    pull(v);
                }
                for (Vec2& v : x.extra_tips) {
                    pull(v);
                }
            } else if constexpr (std::is_same_v<T, AddHatchCommand>) {
                for (std::vector<Vec2>& loop : x.loops) {
                    for (Vec2& v : loop) {
                        pull(v);
                    }
                }
            } else if constexpr (std::is_same_v<T, AddDatumCommand>) {
                pull(x.tip);
                pull(x.pos);
            } else if constexpr (requires { x.center; }) {
                pull(x.center); // circle: cannot be stretched; moves if its centre is caught
            } else if constexpr (requires { x.pos; }) {
                pull(x.pos); // text, mtext, insert, image, table, FCF: one anchor
            }
        },
        c);
    return moved;
}

void translate_cmd(Command& c, Vec2 d) {
    std::visit(
        [&](auto& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, AddViewportCommand>) {
                x.center += d;
            } else if constexpr (std::is_same_v<T, AddImageCommand>) {
                x.pos += d;
            } else if constexpr (std::is_same_v<T, AddPointCommand>) {
                x.p += d;
            } else if constexpr (std::is_same_v<T, AddMLineCommand>) {
                for (Vec2& p : x.points) {
                    p += d;
                }
            } else if constexpr (std::is_same_v<T, AddXlineCommand>) {
                x.base += d;
            } else if constexpr (std::is_same_v<T, AddEllipseCommand>) {
                x.center += d;
            } else if constexpr (std::is_same_v<T, AddSplineCommand>) {
                for (Vec2& p : x.control_points) {
                    p += d;
                }
                for (Vec2& p : x.fit.points) {
                    p += d;
                }
            } else if constexpr (std::is_same_v<T, AddLineCommand>) {
                x.a += d;
                x.b += d;
            } else if constexpr (std::is_same_v<T, AddCircleCommand>) {
                x.center += d;
            } else if constexpr (std::is_same_v<T, AddArcCommand>) {
                x.center += d;
            } else if constexpr (std::is_same_v<T, AddPolylineCommand>) {
                for (Vec2& p : x.points) {
                    p += d;
                }
                for (Vec2& p : x.frame) {
                    p += d;
                }
            } else if constexpr (std::is_same_v<T, AddAttDefCommand>) {
                x.text.pos += d;
                x.text.align += d;
            } else if constexpr (std::is_same_v<T, AddTextCommand>) {
                x.pos += d;
                x.align += d;
            } else if constexpr (std::is_same_v<T, AddDimensionCommand>) {
                x.a += d;
                x.b += d;
                x.line_pt += d;
                x.origin += d; // an ordinate keeps its value
            } else if constexpr (std::is_same_v<T, AddLeaderCommand>) {
                x.tip += d;
                x.knee += d;
            } else if constexpr (std::is_same_v<T, AddMTextCommand>) {
                x.block.pos += d;
            } else if constexpr (std::is_same_v<T, AddMLeaderCommand>) {
                for (Vec2& v : x.vertices) {
                    v += d;
                }
                for (Vec2& v : x.extra_tips) {
                    v += d;
                }
                x.block.pos += d; // the owned label moves with the leader
            } else if constexpr (std::is_same_v<T, AddInsertCommand>) {
                x.pos += d;
            } else if constexpr (std::is_same_v<T, AddHatchCommand>) {
                for (std::vector<Vec2>& loop : x.loops) {
                    for (Vec2& p : loop) {
                        p += d;
                    }
                }
                x.pattern_origin += d;
            }
        },
        c);
}

/// A dimension's text angle or oblique angle after a turn, kept off 0: 0 there means "as
/// laid out" / "square", so an angle that lands on it takes the same direction one
/// `period` round (2pi for the text, pi for an extension line's slant).
double turned_dim_angle(double a, double period) {
    a = std::fmod(a, period);
    if (a < 0.0) {
        a += period;
    }
    return a < 1e-12 || a > period - 1e-12 ? period : a;
}

void mirror_cmd(Command& c, Vec2 A, Vec2 B, bool mirrtext = false) {
    const Vec2 dir = normalized(B - A);
    const double axis = std::atan2(dir.y, dir.x);
    const auto refl = [&](Vec2 p) {
        const Vec2 ap = p - A;
        const double t = dot(ap, dir);
        const Vec2 proj = A + dir * t;
        return proj * 2.0 - p;
    };
    const auto refl_ang = [&](double th) { return 2.0 * axis - th; };
    // A text's two ends are both reflected. Text kept readable (MIRRTEXT 0) and running
    // between two points reads from the end that is now on the left.
    const auto mirror_text = [&](AddTextCommand& t) {
        const bool two = t.justify == 3 || t.justify == 5;
        t.pos = refl(t.pos);
        t.align = refl(t.align);
        t.rotation = mirrored_text_rotation(t.rotation, axis, mirrtext, t.justify);
        if (two && !mirrtext) {
            // Reading direction pointing left (or straight down): the ends change places.
            const Vec2 now = t.align - t.pos;
            const double len = length(now);
            if (len > 1e-12 && (now.x < -1e-9 * len || (std::abs(now.x) <= 1e-9 * len && now.y < 0.0))) {
                std::swap(t.pos, t.align);
            }
        }
    };
    std::visit(
        [&](auto& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, AddViewportCommand>) {
                x.center = refl(x.center); // a viewport stays axis-aligned
            } else if constexpr (std::is_same_v<T, AddImageCommand>) {
                x.pos = refl(x.pos);
                x.rotation = refl_ang(x.rotation);
            } else if constexpr (std::is_same_v<T, AddPointCommand>) {
                x.p = refl(x.p);
            } else if constexpr (std::is_same_v<T, AddMLineCommand>) {
                // A reflection turns the left side right: the elements keep their places
                // mirrored with the scale's sign turned, as AutoCAD's own does.
                for (Vec2& p : x.points) {
                    p = refl(p);
                }
                x.scale = -x.scale;
            } else if constexpr (std::is_same_v<T, AddXlineCommand>) {
                const Vec2 tip = refl(x.base + x.dir);
                x.base = refl(x.base);
                x.dir = normalized(tip - x.base);
            } else if constexpr (std::is_same_v<T, AddSplineCommand>) {
                for (Vec2& p : x.control_points) {
                    p = refl(p);
                }
                for (Vec2& p : x.fit.points) {
                    p = refl(p);
                }
                for (std::optional<Vec2>* t : {&x.fit.start_tangent, &x.fit.end_tangent}) {
                    if (*t) {
                        *t = refl(**t) - refl(Vec2{}); // a direction: its reflection
                    }
                }
            } else if constexpr (std::is_same_v<T, AddEllipseCommand>) {
                // Reflection reverses orientation: the mirrored curve is the ellipse with
                // the reflected axes traversed through parameters -end..-start.
                const Vec2 tip = refl(x.center + x.major);
                const EllipseData before{x.center, x.major, x.ratio, x.start, x.end, {}};
                x.center = refl(x.center);
                x.major = tip - x.center;
                if (!ellipse::is_full(before)) {
                    const auto norm = [](double a) {
                        a = std::fmod(a, kTwoPi);
                        return a < 0.0 ? a + kTwoPi : a;
                    };
                    const double s = norm(-x.end);
                    const double e = norm(-x.start);
                    x.start = s;
                    x.end = e;
                }
            } else if constexpr (std::is_same_v<T, AddLineCommand>) {
                x.a = refl(x.a);
                x.b = refl(x.b);
            } else if constexpr (std::is_same_v<T, AddCircleCommand>) {
                x.center = refl(x.center);
            } else if constexpr (std::is_same_v<T, AddArcCommand>) {
                const double s = x.start_angle;
                const double e = x.end_angle;
                x.center = refl(x.center);
                x.start_angle = refl_ang(e); // reflection reverses orientation
                x.end_angle = refl_ang(s);
            } else if constexpr (std::is_same_v<T, AddPolylineCommand>) {
                for (Vec2& p : x.points) {
                    p = refl(p);
                }
                for (double& b : x.bulges) {
                    b = -b; // reflection flips arc orientation
                }
                for (Vec2& p : x.frame) {
                    p = refl(p);
                }
                for (double& a : x.tangents) {
                    a = std::isnan(a) ? a : refl_ang(a);
                }
            } else if constexpr (std::is_same_v<T, AddAttDefCommand>) {
                mirror_text(x.text);
            } else if constexpr (std::is_same_v<T, AddTextCommand>) {
                mirror_text(x);
            } else if constexpr (std::is_same_v<T, AddDimensionCommand>) {
                // The angle datum is reflected with the points: a linear dimension's line,
                // and an arc length's arc -- whose turn reverses, so its two ends swap.
                const auto type = static_cast<DimType>(x.type);
                const Vec2 arc_end = x.a + Vec2{std::cos(x.aux), std::sin(x.aux)} * distance(x.a, x.b);
                const Vec2 arc_start = x.b;
                if (type == DimType::Linear) {
                    DimData d;
                    d.type = DimType::Linear;
                    d.a = x.a;
                    d.b = x.b;
                    d.aux = x.aux;
                    const Vec2 u = dim_line_direction(d);
                    x.aux = linear_dim_aux(refl_ang(std::atan2(u.y, u.x)));
                }
                x.a = refl(x.a);
                x.b = refl(x.b);
                x.line_pt = refl(x.line_pt);
                x.origin = refl(x.origin);
                if (type == DimType::ArcLength) {
                    x.b = refl(arc_end);
                    const Vec2 s = refl(arc_start) - x.a;
                    x.aux = std::atan2(s.y, s.x);
                }
                if (type == DimType::Angular && x.aux > 0.0) {
                    std::swap(x.b, x.line_pt); // the counter-clockwise turn is now clockwise
                }
                // The text's own angle is reflected and stays readable, as dimension text
                // always does; the extension lines' slant is reflected.
                if (x.text_angle != 0.0) {
                    double t = refl_ang(x.text_angle);
                    while (t > kHalfPi + 1e-12) {
                        t -= kPi;
                    }
                    while (t <= -kHalfPi + 1e-12) {
                        t += kPi;
                    }
                    x.text_angle = turned_dim_angle(t, kTwoPi);
                }
                if (x.oblique != 0.0) {
                    x.oblique = turned_dim_angle(refl_ang(x.oblique), kPi);
                }
            } else if constexpr (std::is_same_v<T, AddLeaderCommand>) {
                x.tip = refl(x.tip);
                x.knee = refl(x.knee);
            } else if constexpr (std::is_same_v<T, AddMTextCommand>) {
                x.block.pos = refl(x.block.pos);
                x.block.rotation = mirrored_mtext_rotation(x.block.rotation, axis, mirrtext, x.block.attach);
            } else if constexpr (std::is_same_v<T, AddMLeaderCommand>) {
                for (Vec2& v : x.vertices) {
                    v = refl(v);
                }
                for (Vec2& v : x.extra_tips) {
                    v = refl(v);
                }
                x.block.pos = refl(x.block.pos);
                x.block.rotation = mirrored_mtext_rotation(x.block.rotation, axis, mirrtext, x.block.attach);
            } else if constexpr (std::is_same_v<T, AddInsertCommand>) {
                // Mirror the insertion point + orientation; negating one scale axis
                // reflects the referenced geometry without baking it.
                x.pos = refl(x.pos);
                x.rotation = refl_ang(x.rotation);
                x.scale_y = -x.scale_y;
            } else if constexpr (std::is_same_v<T, AddHatchCommand>) {
                for (std::vector<Vec2>& loop : x.loops) {
                    for (Vec2& p : loop) {
                        p = refl(p);
                    }
                }
                x.pattern_origin = refl(x.pattern_origin);
                x.pattern_angle = refl_ang(x.pattern_angle);
            }
        },
        c);
}

void rotate_cmd(Command& c, Vec2 base, double ang) {
    const double cs = std::cos(ang);
    const double sn = std::sin(ang);
    const auto rot = [&](Vec2 p) {
        const Vec2 d = p - base;
        return Vec2{base.x + d.x * cs - d.y * sn, base.y + d.x * sn + d.y * cs};
    };
    std::visit(
        [&](auto& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, AddViewportCommand>) {
                x.center = rot(x.center); // a viewport stays axis-aligned
            } else if constexpr (std::is_same_v<T, AddImageCommand>) {
                x.pos = rot(x.pos);
                x.rotation += ang;
            } else if constexpr (std::is_same_v<T, AddPointCommand>) {
                x.p = rot(x.p);
            } else if constexpr (std::is_same_v<T, AddMLineCommand>) {
                for (Vec2& p : x.points) {
                    p = rot(p);
                }
            } else if constexpr (std::is_same_v<T, AddXlineCommand>) {
                const Vec2 tip = rot(x.base + x.dir);
                x.base = rot(x.base);
                x.dir = normalized(tip - x.base);
            } else if constexpr (std::is_same_v<T, AddEllipseCommand>) {
                const Vec2 tip = rot(x.center + x.major);
                x.center = rot(x.center);
                x.major = tip - x.center;
            } else if constexpr (std::is_same_v<T, AddSplineCommand>) {
                for (Vec2& p : x.control_points) {
                    p = rot(p);
                }
                for (Vec2& p : x.fit.points) {
                    p = rot(p);
                }
                for (std::optional<Vec2>* t : {&x.fit.start_tangent, &x.fit.end_tangent}) {
                    if (*t) {
                        *t = rot(**t) - rot(Vec2{}); // a direction: turned
                    }
                }
            } else if constexpr (std::is_same_v<T, AddLineCommand>) {
                x.a = rot(x.a);
                x.b = rot(x.b);
            } else if constexpr (std::is_same_v<T, AddCircleCommand>) {
                x.center = rot(x.center);
            } else if constexpr (std::is_same_v<T, AddArcCommand>) {
                x.center = rot(x.center);
                x.start_angle += ang;
                x.end_angle += ang;
            } else if constexpr (std::is_same_v<T, AddPolylineCommand>) {
                for (Vec2& p : x.points) {
                    p = rot(p);
                }
                for (Vec2& p : x.frame) {
                    p = rot(p);
                }
                for (double& a : x.tangents) {
                    a = std::isnan(a) ? a : a + ang;
                }
            } else if constexpr (std::is_same_v<T, AddAttDefCommand>) {
                x.text.pos = rot(x.text.pos);
                x.text.align = rot(x.text.align);
                x.text.rotation += ang;
            } else if constexpr (std::is_same_v<T, AddTextCommand>) {
                x.pos = rot(x.pos);
                x.align = rot(x.align);
                x.rotation += ang;
            } else if constexpr (std::is_same_v<T, AddDimensionCommand>) {
                // A linear dimension's line turns with it (one from before v38 takes the
                // angle it was drawn at); an arc length's end angle too.
                if (x.type == static_cast<std::uint8_t>(DimType::Linear)) {
                    DimData d;
                    d.type = DimType::Linear;
                    d.a = x.a;
                    d.b = x.b;
                    d.aux = x.aux;
                    const Vec2 u = dim_line_direction(d);
                    x.aux = linear_dim_aux(std::atan2(u.y, u.x) + ang);
                } else if (x.type == static_cast<std::uint8_t>(DimType::ArcLength)) {
                    x.aux += ang;
                }
                x.a = rot(x.a);
                x.b = rot(x.b);
                x.line_pt = rot(x.line_pt);
                x.origin = rot(x.origin);
                // The text's own angle and the extension lines' slant are absolute: they turn too.
                if (x.text_angle != 0.0) {
                    x.text_angle = turned_dim_angle(x.text_angle + ang, kTwoPi);
                }
                if (x.oblique != 0.0) {
                    x.oblique = turned_dim_angle(x.oblique + ang, kPi);
                }
            } else if constexpr (std::is_same_v<T, AddLeaderCommand>) {
                x.tip = rot(x.tip);
                x.knee = rot(x.knee);
            } else if constexpr (std::is_same_v<T, AddMTextCommand>) {
                x.block.pos = rot(x.block.pos);
                x.block.rotation += ang;
            } else if constexpr (std::is_same_v<T, AddMLeaderCommand>) {
                for (Vec2& v : x.vertices) {
                    v = rot(v);
                }
                for (Vec2& v : x.extra_tips) {
                    v = rot(v);
                }
                x.block.pos = rot(x.block.pos);
                x.block.rotation += ang;
            } else if constexpr (std::is_same_v<T, AddInsertCommand>) {
                x.pos = rot(x.pos);
                x.rotation += ang;
            } else if constexpr (std::is_same_v<T, AddHatchCommand>) {
                for (std::vector<Vec2>& loop : x.loops) {
                    for (Vec2& p : loop) {
                        p = rot(p);
                    }
                }
                x.pattern_origin = rot(x.pattern_origin);
                x.pattern_angle += ang;
            }
        },
        c);
}

/// True if point p (assumed on the arc's circle) lies within the CCW sweep.
bool angle_on_arc(const ArcData& arc, Vec2 p) {
    double sweep = arc.end_angle - arc.start_angle;
    while (sweep < 0.0) {
        sweep += kTwoPi;
    }
    if (sweep <= 0.0) {
        sweep = kTwoPi;
    }
    double rel = std::atan2(p.y - arc.center.y, p.x - arc.center.x) - arc.start_angle;
    while (rel < 0.0) {
        rel += kTwoPi;
    }
    return rel <= sweep + 1e-9;
}

/// A representative anchor point for an add-command (used by polar array when the
/// items should orbit the centre without rotating themselves).
Vec2 command_anchor(const Command& c) {
    Vec2 out{0.0, 0.0};
    std::visit(
        [&](const auto& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, AddViewportCommand>) {
                out = x.center;
            } else if constexpr (std::is_same_v<T, AddImageCommand>) {
                out = x.pos;
            } else if constexpr (std::is_same_v<T, AddPointCommand>) {
                out = x.p;
            } else if constexpr (std::is_same_v<T, AddMLineCommand>) {
                out = x.points.empty() ? Vec2{0.0, 0.0} : x.points.front();
            } else if constexpr (std::is_same_v<T, AddXlineCommand>) {
                out = x.base;
            } else if constexpr (std::is_same_v<T, AddEllipseCommand>) {
                out = x.center;
            } else if constexpr (std::is_same_v<T, AddSplineCommand>) {
                out = x.control_points.empty() ? Vec2{0.0, 0.0} : x.control_points.front();
            } else if constexpr (std::is_same_v<T, AddLineCommand>) {
                out = x.a;
            } else if constexpr (std::is_same_v<T, AddCircleCommand>) {
                out = x.center;
            } else if constexpr (std::is_same_v<T, AddArcCommand>) {
                out = x.center;
            } else if constexpr (std::is_same_v<T, AddPolylineCommand>) {
                out = x.points.empty() ? Vec2{0.0, 0.0} : x.points.front();
            } else if constexpr (std::is_same_v<T, AddAttDefCommand>) {
                out = x.text.pos;
            } else if constexpr (std::is_same_v<T, AddTextCommand>) {
                out = x.pos;
            } else if constexpr (std::is_same_v<T, AddDimensionCommand>) {
                out = x.a;
            } else if constexpr (std::is_same_v<T, AddLeaderCommand>) {
                out = x.tip;
            } else if constexpr (std::is_same_v<T, AddMTextCommand>) {
                out = x.block.pos;
            } else if constexpr (std::is_same_v<T, AddMLeaderCommand>) {
                out = x.vertices.empty() ? x.block.pos : x.vertices.front();
            } else if constexpr (std::is_same_v<T, AddInsertCommand>) {
                out = x.pos;
            } else if constexpr (std::is_same_v<T, AddHatchCommand>) {
                out = (x.loops.empty() || x.loops.front().empty()) ? Vec2{0.0, 0.0}
                                                                   : x.loops.front().front();
            }
        },
        c);
    return out;
}

void scale_cmd(Command& c, Vec2 base, double f) {
    const auto scl = [&](Vec2 p) { return base + (p - base) * f; };
    std::visit(
        [&](auto& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, AddViewportCommand>) {
                x.center = scl(x.center);
                x.width *= f;
                x.height *= f;
            } else if constexpr (std::is_same_v<T, AddImageCommand>) {
                x.pos = scl(x.pos);
                x.width *= f;
                x.height *= f;
            } else if constexpr (std::is_same_v<T, AddPointCommand>) {
                x.p = scl(x.p);
            } else if constexpr (std::is_same_v<T, AddMLineCommand>) {
                for (Vec2& p : x.points) {
                    p = scl(p);
                }
                x.scale *= f; // the elements as far apart as the rest grows
                for (auto& seg : x.breaks) {
                    for (auto& el : seg) {
                        for (double& g : el) {
                            g *= f;
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, AddXlineCommand>) {
                x.base = scl(x.base);
            } else if constexpr (std::is_same_v<T, AddEllipseCommand>) {
                x.center = scl(x.center);
                x.major = x.major * f;
            } else if constexpr (std::is_same_v<T, AddSplineCommand>) {
                for (Vec2& p : x.control_points) {
                    p = scl(p);
                }
                for (Vec2& p : x.fit.points) {
                    p = scl(p);
                }
            } else if constexpr (std::is_same_v<T, AddLineCommand>) {
                x.a = scl(x.a);
                x.b = scl(x.b);
            } else if constexpr (std::is_same_v<T, AddCircleCommand>) {
                x.center = scl(x.center);
                x.radius *= f;
            } else if constexpr (std::is_same_v<T, AddArcCommand>) {
                x.center = scl(x.center);
                x.radius *= f;
            } else if constexpr (std::is_same_v<T, AddPolylineCommand>) {
                for (Vec2& p : x.points) {
                    p = scl(p);
                }
                for (double& w : x.widths) {
                    w *= std::abs(f);
                }
                for (Vec2& p : x.frame) {
                    p = scl(p);
                }
            } else if constexpr (std::is_same_v<T, AddAttDefCommand>) {
                x.text.pos = scl(x.text.pos);
                x.text.align = scl(x.text.align);
                x.text.height *= f;
            } else if constexpr (std::is_same_v<T, AddTextCommand>) {
                x.pos = scl(x.pos);
                x.align = scl(x.align);
                x.height *= f;
            } else if constexpr (std::is_same_v<T, AddDimensionCommand>) {
                x.a = scl(x.a);
                x.b = scl(x.b);
                x.line_pt = scl(x.line_pt);
                x.origin = scl(x.origin);
                if (x.type == static_cast<std::uint8_t>(DimType::Angular) && x.aux > 0.0) {
                    x.aux *= std::abs(f); // the arc's radius
                }
            } else if constexpr (std::is_same_v<T, AddLeaderCommand>) {
                x.tip = scl(x.tip);
                x.knee = scl(x.knee);
                x.text_height *= f;
            } else if constexpr (std::is_same_v<T, AddMTextCommand>) {
                x.block.pos = scl(x.block.pos);
                x.block.height *= f;
                x.block.width *= f;
            } else if constexpr (std::is_same_v<T, AddMLeaderCommand>) {
                for (Vec2& v : x.vertices) {
                    v = scl(v);
                }
                for (Vec2& v : x.extra_tips) {
                    v = scl(v);
                }
                x.block.pos = scl(x.block.pos);
                x.block.height *= f;
                x.block.width *= f;
            } else if constexpr (std::is_same_v<T, AddInsertCommand>) {
                x.pos = scl(x.pos);
                x.scale_x *= f;
                x.scale_y *= f;
            } else if constexpr (std::is_same_v<T, AddHatchCommand>) {
                for (std::vector<Vec2>& loop : x.loops) {
                    for (Vec2& p : loop) {
                        p = scl(p);
                    }
                }
                x.pattern_origin = scl(x.pattern_origin);
                x.pattern_scale *= f; // the pattern scales with the boundary
            }
        },
        c);
}

} // namespace

namespace {
/// Which of a dimension's def points (a, b, line_pt) are on the objects it measures. The
/// third is where its line goes, except on an angular one (a point on the second ray); an
/// ordinate one's b is where its leader ends.
std::array<bool, 3> assoc_slots(DimType t) {
    switch (t) {
    case DimType::Angular: return {true, true, true};
    case DimType::Ordinate: return {true, false, false};
    default: return {true, true, false};
    }
}
/// The kinds a dimension's points can be on (geometry, not annotation).
bool assoc_target(EntityKind k) {
    switch (k) {
    case EntityKind::Point:
    case EntityKind::Line:
    case EntityKind::Polyline:
    case EntityKind::Circle:
    case EntityKind::Arc:
    case EntityKind::Spline:
    case EntityKind::Insert:
    case EntityKind::Xline:
    case EntityKind::Ellipse: return true;
    default: return false;
    }
}
double assoc_tol(Vec2 p) { return 1e-6 * (1.0 + std::max(std::abs(p.x), std::abs(p.y))); }
std::uint64_t handle_key(EntityHandle h) {
    return (static_cast<std::uint64_t>(h.kind) << 32) | h.index;
}
/// Whether point `p`, of an annotation in `space`, is on the objects being edited and goes
/// with them. A point also on an object that stays follows only when it is a key point (a
/// grip) of an edited one and not of the other -- a line's end where another line merely
/// passes goes; a corner two lines share, only one of them edited, stays.
bool point_follows(const GeometryStore& store, const SpatialGrid& grid, const NativeKernel2D& kernel, Vec2 p,
                   std::uint8_t space, const std::unordered_set<std::uint64_t>& in_edit) {
    const double tol = assoc_tol(p);
    std::vector<EntityHandle> cand;
    grid.query({p.x - tol, p.y - tol}, {p.x + tol, p.y + tol}, cand);
    std::vector<Grip> grips;
    bool e = false;
    bool eg = false;
    bool n = false;
    bool ng = false;
    for (const EntityHandle c : cand) {
        if (!assoc_target(c.kind) || !store.is_valid(c)) {
            continue;
        }
        const EntityProps* cp = store.props(c);
        if (cp == nullptr || cp->space() != space) {
            continue;
        }
        grips.clear();
        grips_of(store, c, grips);
        const bool at_grip =
            std::any_of(grips.begin(), grips.end(), [&](const Grip& g) { return distance(g.pos, p) <= tol; });
        Vec2 q;
        const bool on = at_grip || (kernel.closest_point(store, c, p, q) && distance(q, p) <= tol);
        if (!on) {
            continue;
        }
        if (in_edit.count(handle_key(c)) != 0) {
            e = true;
            eg = eg || at_grip;
        } else {
            n = true;
            ng = ng || at_grip;
        }
    }
    return e && (!n || (eg && !ng));
}
} // namespace

GeometryEngine::Followers GeometryEngine::collect_followers(
    const std::function<bool(EntityHandle)>& skip, Vec2 lo, Vec2 hi,
    const std::function<bool(Vec2, std::uint8_t)>& follows) const {
    Followers out;
    // Only points in the edited objects' extents can be on them.
    const auto in_reach = [&](Vec2 p) {
        const double t = assoc_tol(p);
        return p.x >= lo.x - t && p.x <= hi.x + t && p.y >= lo.y - t && p.y <= hi.y + t;
    };
    const auto& dims = store_.dimensions();
    for (std::uint32_t i = 0; i < dims.slot_count(); ++i) {
        if (!dims.alive(i)) {
            continue;
        }
        const DimData& d = dims.data()[i];
        const EntityHandle dh{i, dims.generations()[i], EntityKind::Dimension};
        if (d.unassoc || skip(dh)) {
            continue; // not associative, or edited itself, as selected
        }
        const std::array<bool, 3> slots = assoc_slots(d.type);
        const std::array<Vec2, 3> pts{d.a, d.b, d.line_pt};
        DimFollow f{dh, {}};
        bool any = false;
        for (std::size_t k = 0; k < 3; ++k) {
            f.on[k] = slots[k] && in_reach(pts[k]) && follows(pts[k], d.props.space());
            any = any || f.on[k];
        }
        if (any) {
            out.dims.push_back(f);
        }
    }
    const auto& hatches = store_.hatches();
    for (std::uint32_t i = 0; i < hatches.slot_count(); ++i) {
        if (!hatches.alive(i)) {
            continue;
        }
        const HatchData& hd = hatches.data()[i];
        const EntityHandle hh{i, hatches.generations()[i], EntityKind::Hatch};
        if (hd.unassoc || skip(hh)) {
            continue;
        }
        const std::span<const Vec2> verts = store_.hatch_verts(hd);
        HatchFollow f{hh, std::vector<bool>(verts.size(), false)};
        bool any = false;
        for (std::size_t k = 0; k < verts.size(); ++k) {
            f.on[k] = in_reach(verts[k]) && follows(verts[k], hd.props.space());
            any = any || f.on[k];
        }
        if (any) {
            out.hatches.push_back(std::move(f));
        }
    }
    return out;
}

namespace {
/// How AutoCAD's DIMASSOC names point `p` on object `h` (#59): the object snap that finds it,
/// a polyline's segment and the point's parameter -- or nothing when `p` is not on it in a way
/// a DIMASSOC says. `centre` asks for the object's centre only (a radial dimension's).
std::optional<io::DocDimRef> dim_ref_on(const GeometryStore& store, EntityHandle h, Vec2 p, bool centre) {
    const double tol = assoc_tol(p);
    const auto at = [&](Vec2 q) { return distance(p, q) <= tol; };
    io::DocDimRef r;
    r.kind = static_cast<std::uint8_t>(h.kind);
    const auto snap = [&](std::uint8_t osnap, double param, std::uint32_t segment = 0) {
        r.osnap = osnap;
        r.param = param;
        r.segment = segment;
        return std::optional<io::DocDimRef>(r);
    };
    // A point on a circle of centre c and radius rad, round from angle a0 through `sweep`.
    const auto on_round = [&](Vec2 c, double rad, double a0, double sweep) -> std::optional<double> {
        if (std::abs(distance(p, c) - rad) > tol) {
            return std::nullopt;
        }
        const double ang = std::atan2(p.y - c.y, p.x - c.x);
        double off = std::fmod(ang - a0, 2.0 * kPi);
        if (off < 0.0) {
            off += 2.0 * kPi;
        }
        if (off > sweep + tol / std::max(rad, 1e-12)) {
            return std::nullopt;
        }
        return a0 + off;
    };
    switch (h.kind) {
    case EntityKind::Point:
        if (!centre && at(store.points().data()[h.index].p)) {
            return snap(4, 0.0);
        }
        return std::nullopt;
    case EntityKind::Line: {
        if (centre) {
            return std::nullopt;
        }
        const LineData& l = store.lines().data()[h.index];
        if (at(l.a)) {
            return snap(13, 0.0);
        }
        if (at(l.b)) {
            return snap(1, 1.0);
        }
        if (at((l.a + l.b) * 0.5)) {
            return snap(2, 0.5);
        }
        const Vec2 d = l.b - l.a;
        const double len2 = dot(d, d);
        const double t = len2 > 0.0 ? std::clamp(dot(p - l.a, d) / len2, 0.0, 1.0) : 0.0;
        if (at(l.a + d * t)) {
            return snap(10, t);
        }
        return std::nullopt;
    }
    case EntityKind::Circle: {
        const CircleData& c = store.circles().data()[h.index];
        if (at(c.center)) {
            return snap(3, 0.0);
        }
        if (centre) {
            return std::nullopt;
        }
        if (const std::optional<double> a = on_round(c.center, c.radius, 0.0, 2.0 * kPi)) {
            return snap(10, *a);
        }
        return std::nullopt;
    }
    case EntityKind::Arc: {
        const ArcData& a = store.arcs().data()[h.index];
        if (at(a.center)) {
            return snap(3, 0.0);
        }
        if (centre) {
            return std::nullopt;
        }
        const Vec2 s0 = a.center + Vec2{std::cos(a.start_angle), std::sin(a.start_angle)} * a.radius;
        const Vec2 s1 = a.center + Vec2{std::cos(a.end_angle), std::sin(a.end_angle)} * a.radius;
        if (at(s0)) {
            return snap(13, a.start_angle);
        }
        if (at(s1)) {
            return snap(1, a.end_angle);
        }
        double sweep = std::fmod(a.end_angle - a.start_angle, 2.0 * kPi);
        if (sweep <= 0.0) {
            sweep += 2.0 * kPi;
        }
        if (const std::optional<double> ang = on_round(a.center, a.radius, a.start_angle, sweep)) {
            return snap(10, *ang);
        }
        return std::nullopt;
    }
    case EntityKind::Polyline: {
        // A vertex, as AutoCAD names it: the end of the segment that comes to it (the closing
        // one at a closed polyline's first vertex), the start of the first at an open one's.
        const PolylineData& pl = store.polylines().data()[h.index];
        if (centre || pl.fit != 0) {
            return std::nullopt; // a fitted polyline is drawn through other points
        }
        const std::span<const Vec2> v = store.vertices_of(pl);
        const auto n = static_cast<std::uint32_t>(v.size());
        for (std::uint32_t i = 0; i < n; ++i) {
            if (!at(v[i])) {
                continue;
            }
            if (i == 0) {
                return pl.closed ? snap(1, 1.0, n) : snap(13, 0.0, 1);
            }
            return snap(1, 1.0, i);
        }
        return std::nullopt;
    }
    default:
        return std::nullopt;
    }
}
} // namespace

std::vector<io::DocDimRef> GeometryEngine::dim_refs_for_dxf() const {
    std::vector<io::DocDimRef> out;
    std::vector<EntityHandle> cand;
    const auto& dims = store_.dimensions();
    std::uint32_t doc_index = 0; // the dimension's place in the Document: live ones in slot order
    for (std::uint32_t i = 0; i < dims.slot_count(); ++i) {
        if (!dims.alive(i)) {
            continue;
        }
        const std::uint32_t di = doc_index++;
        const DimData& d = dims.data()[i];
        if (d.unassoc) {
            continue;
        }
        // AutoCAD's numbers for the points, and where each is (`look` is where to find the
        // object: a radial dimension's centre is found from the circle its point b is on).
        struct Want {
            std::uint8_t point;
            Vec2 p;
            Vec2 look;
            bool centre;
        };
        std::vector<Want> want;
        switch (d.type) {
        case DimType::Linear:
        case DimType::Aligned:
            want = {{0, d.a, d.a, false}, {1, d.b, d.b, false}};
            break;
        case DimType::Radius:
        case DimType::Diameter:
        case DimType::Jogged:
            want = {{1, d.a, d.b, true}};
            break;
        case DimType::Angular: // written as AutoCAD's three-point angular: 13, 14, then 15
            want = {{0, d.b, d.b, false}, {1, d.line_pt, d.line_pt, false}, {2, d.a, d.a, false}};
            break;
        case DimType::Ordinate:
            want = {{1, d.a, d.a, false}};
            break;
        default:
            break; // an arc length's association has no DIMASSOC form here
        }
        for (const Want& w : want) {
            const double tol = assoc_tol(w.look);
            cand.clear();
            grid_.query({w.look.x - tol, w.look.y - tol}, {w.look.x + tol, w.look.y + tol}, cand);
            std::optional<io::DocDimRef> best;
            for (const EntityHandle c : cand) {
                if (!assoc_target(c.kind) || !store_.is_valid(c)) {
                    continue;
                }
                const EntityProps* cp = store_.props(c);
                if (cp == nullptr || cp->space() != d.props.space()) {
                    continue;
                }
                if (w.centre && distance(w.look, w.p) > tol) {
                    // b must be on the circle whose centre the dimension measures from
                    Vec2 q;
                    if (!kernel_.closest_point(store_, c, w.look, q) || distance(q, w.look) > tol) {
                        continue;
                    }
                }
                std::optional<io::DocDimRef> r = dim_ref_on(store_, c, w.p, w.centre);
                if (!r) {
                    continue;
                }
                r->index = io::document_index(store_, c);
                if (!best || (best->osnap == 10 && r->osnap != 10)) {
                    best = r; // a key point (an end, the middle, the centre) before "nearest"
                }
            }
            if (best) {
                best->dim = di;
                best->point = w.point;
                out.push_back(*best);
            }
        }
    }
    return out;
}

namespace {
/// The objects each of `loops` lies on (a vertex at one of their grips or along them), in the
/// order met, each once per loop -- a hatch's boundary objects, in `space`.
std::vector<std::vector<EntityHandle>> objects_under(const GeometryStore& store, const SpatialGrid& grid,
                                                     const NativeKernel2D& kernel,
                                                     const std::vector<std::vector<Vec2>>& loops, std::uint8_t space) {
    std::vector<std::vector<EntityHandle>> out(loops.size());
    std::vector<EntityHandle> cand;
    std::vector<Grip> grips;
    for (std::size_t l = 0; l < loops.size(); ++l) {
        std::vector<EntityHandle>& on = out[l];
        for (const Vec2 p : loops[l]) {
            const double tol = assoc_tol(p);
            cand.clear();
            grid.query({p.x - tol, p.y - tol}, {p.x + tol, p.y + tol}, cand);
            for (const EntityHandle c : cand) {
                if (!assoc_target(c.kind) || !store.is_valid(c) || std::find(on.begin(), on.end(), c) != on.end()) {
                    continue;
                }
                const EntityProps* cp = store.props(c);
                if (cp == nullptr || cp->space() != space) {
                    continue;
                }
                grips.clear();
                grips_of(store, c, grips);
                const bool at_grip =
                    std::any_of(grips.begin(), grips.end(), [&](const Grip& g) { return distance(g.pos, p) <= tol; });
                Vec2 q;
                if (at_grip || (kernel.closest_point(store, c, p, q) && distance(q, p) <= tol)) {
                    on.push_back(c);
                }
            }
        }
    }
    return out;
}
} // namespace

std::vector<io::DocHatchRef> GeometryEngine::hatch_refs_for_dxf() const {
    std::vector<io::DocHatchRef> out;
    const auto& hatches = store_.hatches();
    std::uint32_t doc_index = 0; // the hatch's place in the Document: live ones in slot order
    for (std::uint32_t i = 0; i < hatches.slot_count(); ++i) {
        if (!hatches.alive(i)) {
            continue;
        }
        const std::uint32_t hi = doc_index++;
        const HatchData& hd = hatches.data()[i];
        if (hd.unassoc) {
            continue;
        }
        const std::vector<std::vector<EntityHandle>> under =
            objects_under(store_, grid_, kernel_, store_.hatch_loops(hd), hd.props.space());
        for (std::uint32_t l = 0; l < under.size(); ++l) {
            for (const EntityHandle c : under[l]) {
                out.push_back({hi, l, static_cast<std::uint8_t>(c.kind), io::document_index(store_, c)});
            }
        }
    }
    return out;
}

GeometryEngine::Followers GeometryEngine::followers_on(const std::vector<EntityHandle>& edited) const {
    std::unordered_set<std::uint64_t> in_edit;
    bool targets = false;
    Vec2 lo{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
    Vec2 hi{-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    for (const EntityHandle h : edited) {
        if (!store_.is_valid(h)) {
            continue;
        }
        in_edit.insert(handle_key(h));
        Vec2 a;
        Vec2 b;
        if (assoc_target(h.kind) && entity_aabb(store_, h, a, b)) {
            targets = true;
            lo = {std::min(lo.x, a.x), std::min(lo.y, a.y)};
            hi = {std::max(hi.x, b.x), std::max(hi.y, b.y)};
        }
    }
    if (!targets) {
        return {};
    }
    return collect_followers([&](EntityHandle h) { return in_edit.count(handle_key(h)) != 0; }, lo, hi,
                             [&](Vec2 p, std::uint8_t space) {
                                 return point_follows(store_, grid_, kernel_, p, space, in_edit);
                             });
}

void GeometryEngine::follow_replaced(std::uint64_t group) {
    if (undo_.empty() || undo_.back().id != group) {
        return;
    }
    // What the edit replaced (as it was, on a scratch store) and what replaced it.
    GeometryStore was;
    was.set_layer_table(store_.layers(), store_.current_layer());
    was.set_dimstyle_table(store_.dimstyles());
    std::vector<EntityHandle> olds;
    std::vector<EntityHandle> made;
    std::unordered_set<std::uint64_t> made_keys;
    for (const Item& it : undo_.back().items) {
        if (!assoc_target(it.handle.kind)) {
            continue;
        }
        if (it.is_create) {
            if (store_.is_valid(it.handle)) {
                made.push_back(it.handle);
                made_keys.insert(handle_key(it.handle));
            }
        } else {
            olds.push_back(add_command_to_store(was, it.data, EntityProps{store_.current_layer()}));
        }
    }
    if (olds.empty() || made.empty()) {
        return;
    }
    Vec2 lo{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
    Vec2 hi{-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    for (const EntityHandle o : olds) {
        Vec2 a;
        Vec2 b;
        if (entity_aabb(was, o, a, b)) {
            lo = {std::min(lo.x, a.x), std::min(lo.y, a.y)};
            hi = {std::max(hi.x, b.x), std::max(hi.y, b.y)};
        }
    }
    std::vector<Grip> grips;
    constexpr std::uint8_t kAnySpace = 0xFF;
    // Was the point on one of the objects replaced (and at which of its grips)?
    const auto on_old = [&](Vec2 p, std::uint8_t space, EntityHandle* which, std::uint32_t* grip) {
        const double tol = assoc_tol(p);
        bool at = false;
        bool on = false;
        for (const EntityHandle o : olds) {
            const EntityProps* op = was.props(o);
            if (op == nullptr || (space != kAnySpace && op->space() != space)) {
                continue;
            }
            grips.clear();
            grips_of(was, o, grips);
            for (const Grip& g : grips) {
                if (distance(g.pos, p) <= tol) {
                    at = true;
                    on = true;
                    if (which != nullptr) {
                        *which = o;
                        *grip = g.index;
                    }
                }
            }
            Vec2 q;
            if (!on && kernel_.closest_point(was, o, p, q) && distance(q, p) <= tol) {
                on = true;
                if (which != nullptr) {
                    *which = o;
                    *grip = 0xFFFFFFFFu;
                }
            }
        }
        return std::pair<bool, bool>{on, at};
    };
    const Followers follows = collect_followers(
        [](EntityHandle) { return false; }, lo, hi, [&](Vec2 p, std::uint8_t space) {
            const auto [e, eg] = on_old(p, space, nullptr, nullptr);
            if (!e) {
                return false;
            }
            // Others there that stayed (what replaced the old ones aside).
            const double tol = assoc_tol(p);
            std::vector<EntityHandle> cand;
            grid_.query({p.x - tol, p.y - tol}, {p.x + tol, p.y + tol}, cand);
            bool n = false;
            bool ng = false;
            std::vector<Grip> gs;
            for (const EntityHandle c : cand) {
                if (!assoc_target(c.kind) || !store_.is_valid(c) || made_keys.count(handle_key(c)) != 0) {
                    continue;
                }
                const EntityProps* cp = store_.props(c);
                if (cp == nullptr || cp->space() != space) {
                    continue;
                }
                gs.clear();
                grips_of(store_, c, gs);
                const bool at_grip =
                    std::any_of(gs.begin(), gs.end(), [&](const Grip& g) { return distance(g.pos, p) <= tol; });
                Vec2 q;
                if (at_grip || (kernel_.closest_point(store_, c, p, q) && distance(q, p) <= tol)) {
                    n = true;
                    ng = ng || at_grip;
                }
            }
            return !n || (eg && !ng);
        });
    if (follows.empty()) {
        return;
    }
    move_followers(
        follows,
        [&](Vec2 p) {
            const double tol = assoc_tol(p);
            std::vector<Grip> gs;
            // Still a key point of what is there now: it stays.
            for (const EntityHandle m : made) {
                gs.clear();
                grips_of(store_, m, gs);
                if (std::any_of(gs.begin(), gs.end(), [&](const Grip& g) { return distance(g.pos, p) <= tol; })) {
                    return p;
                }
            }
            EntityHandle old{};
            std::uint32_t grip = 0xFFFFFFFFu;
            on_old(p, kAnySpace, &old, &grip);
            // A grip of the old object (a trimmed line's end): the same grip of what replaced
            // it, the nearest when there are several.
            Vec2 best = p;
            double best_d = std::numeric_limits<double>::infinity();
            if (grip != 0xFFFFFFFFu) {
                for (const EntityHandle m : made) {
                    if (m.kind != old.kind) {
                        continue;
                    }
                    gs.clear();
                    grips_of(store_, m, gs);
                    for (const Grip& g : gs) {
                        if (g.index == grip && distance(g.pos, p) < best_d) {
                            best_d = distance(g.pos, p);
                            best = g.pos;
                        }
                    }
                }
                if (best_d < std::numeric_limits<double>::infinity()) {
                    return best;
                }
            }
            // Elsewhere on it: the nearest point of what replaced it.
            for (const EntityHandle m : made) {
                Vec2 q;
                if (kernel_.closest_point(store_, m, p, q) && distance(q, p) < best_d) {
                    best_d = distance(q, p);
                    best = q;
                }
            }
            return best;
        },
        {}, group);
}

void GeometryEngine::move_followers(const Followers& follows, const std::function<Vec2(Vec2)>& map,
                            const std::function<void(Command&)>& whole, std::uint64_t group) {
    const auto recreate = [&](EntityHandle h, const Command& original, const Command& edited) {
        remove_indexed(h);
        push_erase_item(group, h, original);
        const EntityHandle nh = create_indexed(edited);
        push_create_item(group, nh, edited);
    };
    for (const DimFollow& f : follows.dims) {
        if (!store_.is_valid(f.dim)) {
            continue;
        }
        const Command original = capture_entity(f.dim);
        Command edited = original;
        auto* x = std::get_if<AddDimensionCommand>(&edited);
        if (x == nullptr) {
            continue;
        }
        const auto type = static_cast<DimType>(x->type);
        const std::array<bool, 3> slots = assoc_slots(type);
        bool all = true;
        for (std::size_t s = 0; s < 3; ++s) {
            all = all && (!slots[s] || f.on[s]);
        }
        if (all && whole && type != DimType::Linear && type != DimType::Ordinate) {
            whole(edited); // the whole dimension goes with its object
        } else if (type == DimType::ArcLength && !all) {
            continue; // its arc's angles would need measuring again
        } else {
            // A linear dimension keeps its direction (a horizontal one stays horizontal), and
            // an ordinate one its leader's end, as AutoCAD's do.
            if (f.on[0]) {
                x->a = map(x->a);
            }
            if (f.on[1] && slots[1]) {
                x->b = map(x->b);
            }
            if (slots[2] ? f.on[2] : (all && whole && type != DimType::Ordinate)) {
                x->line_pt = map(x->line_pt);
            }
        }
        const auto& was = std::get<AddDimensionCommand>(original);
        const auto& now = std::get<AddDimensionCommand>(edited);
        if (now.a == was.a && now.b == was.b && now.line_pt == was.line_pt && now.aux == was.aux) {
            continue; // nothing moved
        }
        recreate(f.dim, original, edited);
    }
    for (const HatchFollow& f : follows.hatches) {
        if (!store_.is_valid(f.hatch)) {
            continue;
        }
        const Command original = capture_entity(f.hatch);
        Command edited = original;
        auto* x = std::get_if<AddHatchCommand>(&edited);
        if (x == nullptr) {
            continue;
        }
        const bool all = std::all_of(f.on.begin(), f.on.end(), [](bool b) { return b; });
        if (all && whole) {
            whole(edited); // the boundary went whole: the hatch with it, its pattern too
        } else {
            // The boundary reshaped: the points on what changed go with it.
            std::size_t k = 0;
            for (std::vector<Vec2>& loop : x->loops) {
                for (Vec2& v : loop) {
                    if (k < f.on.size() && f.on[k]) {
                        v = map(v);
                    }
                    ++k;
                }
            }
        }
        const auto& was = std::get<AddHatchCommand>(original);
        if (x->loops == was.loops && x->pattern_origin == was.pattern_origin) {
            continue; // nothing moved
        }
        recreate(f.hatch, original, edited);
    }
}

void GeometryEngine::apply_dim_assoc(const DimAssocCommand& c) {
    using Op = DimAssocCommand::Op;
    if (c.op == Op::Variable) {
        dimassoc_ = std::min<std::uint8_t>(c.value, 2);
        return;
    }
    if (c.op == Op::HatchVariable) {
        hpassoc_ = c.value != 0;
        return;
    }
    if (c.op == Op::MeasureInit || c.op == Op::MeasureInitNow) {
        measureinit_ = std::min<std::uint8_t>(c.value, 1);
        // At start-up the drawing open is a new one, so far untouched: it starts so too.
        if (c.op == Op::MeasureInitNow && document_version_ == 0 && !dirty_ && undo_.empty() && all_live().empty()) {
            apply_measureinit(*measureinit_);
        }
        return;
    }
    if (c.op == Op::Points) {
        const DimData* d = c.dim.kind == EntityKind::Dimension && store_.is_valid(c.dim) ? store_.dimension(c.dim) : nullptr;
        if (d == nullptr || !editable_entity(c.dim)) {
            report("That dimension is no longer there.");
            return;
        }
        const Command original = capture_entity(c.dim);
        Command edited = original;
        auto& ad = std::get<AddDimensionCommand>(edited);
        const auto type = static_cast<DimType>(ad.type);
        if (c.pick && (type == DimType::Linear || type == DimType::Aligned)) {
            // Select object: a line's ends, or an arc's.
            const EntityHandle oh = pick_nearest(*c.pick, c.pick_radius);
            if (const LineData* l = oh.kind == EntityKind::Line ? store_.line(oh) : nullptr; l != nullptr) {
                ad.a = l->a;
                ad.b = l->b;
            } else if (const ArcData* a = oh.kind == EntityKind::Arc ? store_.arc(oh) : nullptr; a != nullptr) {
                ad.a = a->center + Vec2{std::cos(a->start_angle), std::sin(a->start_angle)} * a->radius;
                ad.b = a->center + Vec2{std::cos(a->end_angle), std::sin(a->end_angle)} * a->radius;
            } else {
                report("Select a line or an arc.");
                return;
            }
        } else if (c.pick) {
            // A radial dimension measures the circle or arc picked: its centre, and the point
            // on it the way the dimension pointed.
            const EntityHandle ch = pick_nearest(*c.pick, c.pick_radius);
            Vec2 center;
            double r = 0.0;
            double start = 0.0;
            double end = 0.0;
            bool is_arc = false;
            if (const CircleData* circle = ch.kind == EntityKind::Circle ? store_.circle(ch) : nullptr; circle != nullptr) {
                center = circle->center;
                r = circle->radius;
            } else if (const ArcData* arc = ch.kind == EntityKind::Arc ? store_.arc(ch) : nullptr; arc != nullptr) {
                center = arc->center;
                r = arc->radius;
                start = arc->start_angle;
                end = arc->end_angle;
                is_arc = true;
            }
            if (r <= 0.0 || (type == DimType::ArcLength && !is_arc)) {
                report(type == DimType::ArcLength ? "Select an arc." : "Select an arc or a circle.");
                return;
            }
            const Vec2 shift = center - ad.a;
            if (type == DimType::ArcLength) {
                ad.b = center + Vec2{std::cos(start), std::sin(start)} * r;
                ad.aux = end;
            } else {
                const Vec2 dir = ad.b - ad.a;
                const double len = length(dir);
                ad.b = center + (len > 1e-12 ? dir * (r / len) : Vec2{r, 0.0});
            }
            ad.a = center;
            ad.line_pt = ad.line_pt + shift;
        } else {
            if (!c.points.empty()) {
                ad.a = c.points[0];
            }
            if (c.points.size() > 1 && type != DimType::Ordinate) {
                ad.b = c.points[1];
            }
            if (c.points.size() > 2 && type == DimType::Angular) {
                ad.line_pt = c.points[2];
            }
        }
        ad.unassoc = false;
        remove_indexed(c.dim);
        push_erase_item(c.group, c.dim, original);
        const EntityHandle nh = create_indexed(edited);
        push_create_item(c.group, nh, edited);
        for (EntityHandle& s : selection_) {
            if (s == c.dim) {
                s = nh;
            }
        }
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
        report("Dimension reassociated.");
        return;
    }
    prune_selection();
    const bool to = c.op == Op::Disassociate;
    std::size_t n = 0;
    std::vector<EntityHandle> keep;
    for (const EntityHandle h : selection_) {
        const DimData* d = h.kind == EntityKind::Dimension ? store_.dimension(h) : nullptr;
        if (d == nullptr || d->unassoc == to) {
            keep.push_back(h);
            continue;
        }
        const Command original = capture_entity(h);
        Command edited = original;
        std::get<AddDimensionCommand>(edited).unassoc = to;
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        const EntityHandle nh = create_indexed(edited);
        push_create_item(c.group, nh, edited);
        keep.push_back(nh);
        ++n;
    }
    selection_ = keep;
    if (n > 0) {
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
    }
    if (to) {
        report(std::to_string(n) + " disassociated.");
    } else {
        report(std::to_string(n) + (n == 1 ? " dimension" : " dimensions") + " associated with the objects their points are on.");
    }
}

void GeometryEngine::redefine_block_by_tags(std::uint16_t index, const BlockDef& def) {
    const BlockDef* old = store_.block(index);
    const std::vector<BlockAttDef> was = old != nullptr ? old->content.attdefs : std::vector<BlockAttDef>{};
    store_.redefine_block(index, def);
    const std::vector<BlockAttDef>& now = def.content.attdefs;
    const auto lower = [](std::string t) {
        for (char& ch : t) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        return t;
    };
    bool same = was.size() == now.size();
    for (std::size_t i = 0; same && i < was.size(); ++i) {
        same = lower(was[i].tag) == lower(now[i].tag);
    }
    if (same) {
        return; // the attributes as they were: every value still in its place
    }
    // The references' values follow their tags to where the new definition has them; a new
    // attribute takes its default.
    for (const EntityHandle h : all_live()) {
        const InsertData* in = h.kind == EntityKind::Insert ? store_.insert(h) : nullptr;
        if (in == nullptr || in->block != index) {
            continue;
        }
        const std::vector<std::string> values = store_.insert_attribs(*in);
        std::vector<std::string> moved;
        for (const BlockAttDef& nd : now) {
            std::string v = nd.def;
            for (std::size_t k = 0; k < was.size(); ++k) {
                if (lower(was[k].tag) == lower(nd.tag) && k < values.size()) {
                    v = values[k];
                }
            }
            moved.push_back(std::move(v));
        }
        store_.set_insert_attribs(h, moved);
    }
}

namespace {
// A multileader drawn again as its style now is: the arrowhead and its size, the text height,
// the landing (there or not, its length and the gap to the text) and the leader type. The
// leader's own points stay; the text follows the landing.
AddMLeaderCommand mleader_restyled(AddMLeaderCommand m, const MLeaderStyle& st) {
    using F = LeaderForm;
    m.overrides.arrow_type = st.arrow;
    m.overrides.arrow_size = st.arrow_size;
    m.overrides.set(DimOverrides::kArrowType, true);
    m.overrides.set(DimOverrides::kArrowSize, true);
    if (st.text_height > 0.0) {
        m.block.height = st.text_height;
    }
    std::vector<Vec2>& v = m.vertices;
    if (v.size() >= 2) {
        const std::size_t n = v.size();
        const bool had_landing = (m.leader_flags & F::kLanding) != 0 ||
                                 (n >= 3 && std::abs(v[n - 1].y - v[n - 2].y) < 1e-9);
        const double side = v[n - 1].x >= v[n - 2].x ? 1.0 : -1.0;
        if (had_landing) {
            v.pop_back(); // back to where the landing starts
        }
        if (st.landing) {
            v.push_back(v.back() + Vec2{side * st.landing_distance, 0.0});
        }
        m.block.pos = v.back() + Vec2{side * st.landing_gap, 0.0};
    }
    const auto kept = static_cast<std::uint8_t>(m.leader_flags & ~(F::kSpline | F::kNoLine | F::kLanding));
    m.leader_flags = static_cast<std::uint8_t>(kept | (st.leader_type == 1 ? F::kSpline : st.leader_type == 2 ? F::kNoLine : 0) |
                                               (st.landing ? F::kLanding : 0));
    return m;
}
} // namespace

bool GeometryEngine::mleader_style_in_use(std::uint16_t style) const {
    for (const EntityHandle h : all_live()) {
        const MLeaderData* m = h.kind == EntityKind::MLeader ? store_.mleader(h) : nullptr;
        if (m != nullptr && m->mlstyle == style) {
            return true;
        }
    }
    return false;
}

int GeometryEngine::restyle_mleaders(std::uint16_t style, std::uint64_t group) {
    if (style >= store_.mleader_styles().size()) {
        return 0;
    }
    const MLeaderStyle st = store_.mleader_styles()[style];
    std::vector<EntityHandle> drawn;
    for (const EntityHandle h : all_live()) {
        const MLeaderData* m = h.kind == EntityKind::MLeader ? store_.mleader(h) : nullptr;
        if (m != nullptr && m->mlstyle == style) {
            drawn.push_back(h);
        }
    }
    for (const EntityHandle h : drawn) {
        const Command original = capture_entity(h);
        const Command made = mleader_restyled(std::get<AddMLeaderCommand>(original), st);
        remove_indexed(h);
        push_erase_item(group, h, original);
        push_create_item(group, create_indexed(made), made);
    }
    if (!drawn.empty()) {
        prune_selection();
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
    }
    return static_cast<int>(drawn.size());
}

void GeometryEngine::apply_draw_order(const DrawOrderCommand& c) {
    using Op = DrawOrderCommand::Op;
    prune_selection();
    const auto order_of = [&](EntityHandle h) {
        const EntityProps* p = store_.props(h);
        return p != nullptr ? p->order : 0u;
    };
    if (c.op == Op::Keep) {
        draworder_moving_ = selection_;
        return;
    }
    // The objects moved: the selection, the ones kept for Above / Under, or the drawing's text
    // or hatches.
    std::vector<EntityHandle> moving;
    if (c.op == Op::Above || c.op == Op::Under) {
        for (const EntityHandle h : draworder_moving_) {
            if (store_.is_valid(h) && selectable(h) && !sel_contains(h)) {
                moving.push_back(h);
            }
        }
    } else if (c.op == Op::TextToFront || c.op == Op::HatchToBack) {
        for (const EntityHandle h : all_live()) {
            const bool text = h.kind == EntityKind::Text || h.kind == EntityKind::MText || h.kind == EntityKind::AttDef;
            const bool dim = h.kind == EntityKind::Dimension;
            const bool leader = h.kind == EntityKind::Leader || h.kind == EntityKind::MLeader;
            const bool want = c.op == Op::HatchToBack ? h.kind == EntityKind::Hatch
                                                       : ((c.kinds & 1) != 0 && text) || ((c.kinds & 2) != 0 && dim) ||
                                                             ((c.kinds & 4) != 0 && leader);
            if (want && selectable(h)) {
                moving.push_back(h);
            }
        }
    } else {
        for (const EntityHandle h : selection_) {
            if (store_.is_valid(h) && selectable(h)) {
                moving.push_back(h);
            }
        }
    }
    if (moving.empty()) {
        report(c.op == Op::TextToFront   ? "No text, dimensions or leaders to bring to the front."
               : c.op == Op::HatchToBack ? "No hatches to send to the back."
               : c.op == Op::Above || c.op == Op::Under ? "No objects to move: select them first."
                                                        : "Nothing selected.");
        return;
    }
    std::stable_sort(moving.begin(), moving.end(), [&](EntityHandle a, EntityHandle b) { return order_of(a) < order_of(b); });
    // Whether an object is one of those moved (a sorted copy, searched): a live object is
    // one slot of one kind.
    const auto key = [](EntityHandle h) { return (static_cast<std::uint64_t>(h.kind) << 32) | h.index; };
    std::vector<std::uint64_t> moving_keys;
    for (const EntityHandle h : moving) {
        moving_keys.push_back(key(h));
    }
    std::sort(moving_keys.begin(), moving_keys.end());
    const auto is_moving = [&](EntityHandle h) { return std::binary_search(moving_keys.begin(), moving_keys.end(), key(h)); };
    // The orders of the rest, to find room above or below.
    std::vector<std::uint32_t> others;
    for (const EntityHandle h : all_live()) {
        if (!is_moving(h)) {
            others.push_back(order_of(h));
        }
    }
    std::sort(others.begin(), others.end());
    const std::uint32_t step = EntityProps::kOrderStep;
    const auto n = static_cast<std::uint32_t>(moving.size());
    std::vector<std::uint32_t> orders(moving.size());
    // Between `lo` and `hi` (exclusive), evenly; false when there is no room.
    const auto between = [&](std::uint64_t lo, std::uint64_t hi) {
        if (hi <= lo || hi - lo <= n || hi > 0xFFFFFFFFull) {
            return false;
        }
        for (std::uint32_t i = 0; i < n; ++i) {
            orders[i] = static_cast<std::uint32_t>(lo + (hi - lo) * (i + 1) / (n + 1));
        }
        return true;
    };
    bool placed = false;
    if (c.op == Op::Front || c.op == Op::TextToFront) {
        const std::uint64_t top = std::max<std::uint64_t>(store_.top_order(), others.empty() ? 0 : others.back());
        placed = between(top, top + static_cast<std::uint64_t>(step) * (n + 1));
    } else if (c.op == Op::Back || c.op == Op::HatchToBack) {
        const std::uint64_t bottom = others.empty() ? EntityProps::kFirstOrder : others.front();
        placed = between(bottom > static_cast<std::uint64_t>(step) * (n + 1) ? bottom - static_cast<std::uint64_t>(step) * (n + 1) : 0,
                         bottom);
    } else {
        // Above or Under the reference objects: just over the topmost of them, or under the
        // lowest, before the next object of the rest.
        std::uint32_t ref = c.op == Op::Above ? 0u : 0xFFFFFFFFu;
        bool any_ref = false;
        for (const EntityHandle h : selection_) {
            if (store_.is_valid(h) && !is_moving(h)) {
                ref = c.op == Op::Above ? std::max(ref, order_of(h)) : std::min(ref, order_of(h));
                any_ref = true;
            }
        }
        if (!any_ref) {
            report("No reference objects selected.");
            return;
        }
        const std::uint64_t room = static_cast<std::uint64_t>(step) * (n + 1);
        if (c.op == Op::Above) {
            const auto next = std::upper_bound(others.begin(), others.end(), ref);
            const std::uint64_t hi = next != others.end() ? *next : static_cast<std::uint64_t>(ref) + room;
            placed = between(ref, hi);
        } else {
            const auto prev = std::lower_bound(others.begin(), others.end(), ref);
            const std::uint64_t lo = prev != others.begin() ? *(prev - 1) : (ref > room ? ref - room : 0);
            placed = between(lo, ref);
        }
    }
    if (!placed) {
        report("No room in the draw order there.");
        return;
    }
    for (std::size_t i = 0; i < moving.size(); ++i) {
        const EntityHandle h = moving[i];
        const Command original = capture_entity(h);
        Command moved = original;
        set_cmd_order(moved, orders[i]);
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        const EntityHandle nh = create_indexed(moved);
        push_create_item(c.group, nh, moved);
    }
    selection_.clear(); // as AutoCAD leaves it
    draworder_moving_.clear();
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    if (c.op == Op::TextToFront) {
        report(std::to_string(moving.size()) + (moving.size() == 1 ? " object" : " objects") + " brought to front.");
    } else if (c.op == Op::HatchToBack) {
        report(std::to_string(moving.size()) + (moving.size() == 1 ? " hatch object" : " hatch objects") + " sent to back.");
    }
}

void GeometryEngine::apply_attsync(const AttSyncCommand& c) {
    // The blocks to sync: by name (a wild card too), or the one the reference picked shows.
    std::vector<std::uint16_t> wanted;
    if (c.block.empty()) {
        const EntityHandle h = pick_nearest(c.pick, c.pick_radius);
        if (const InsertData* in = h.kind == EntityKind::Insert ? store_.insert(h) : nullptr) {
            wanted.push_back(in->block);
        } else {
            report("ATTSYNC: that is not a block reference.");
            return;
        }
    } else {
        for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
            if (glob_match(c.block, store_.block(i)->name)) {
                wanted.push_back(i);
            }
        }
        if (wanted.empty()) {
            report("Block \"" + c.block + "\" not found.");
            return;
        }
    }
    std::size_t with_attributes = 0;
    std::size_t synced = 0;
    for (const std::uint16_t bi : wanted) {
        const BlockDef* def = store_.block(bi);
        if (def == nullptr || def->content.attdefs.empty()) {
            continue;
        }
        ++with_attributes;
        const std::vector<BlockAttDef>& defs = def->content.attdefs;
        for (const EntityHandle h : all_live()) {
            const InsertData* in = h.kind == EntityKind::Insert ? store_.insert(h) : nullptr;
            if (in == nullptr || in->block != bi) {
                continue;
            }
            const std::vector<std::string> before = store_.insert_attribs(*in);
            if (before.empty() || before.size() == defs.size()) {
                continue; // in step (none kept: every attribute at its default)
            }
            std::vector<std::string> after = before;
            for (std::size_t i = after.size(); i < defs.size(); ++i) {
                after.push_back(defs[i].def);
            }
            after.resize(defs.size());
            const Command original = capture_entity(h);
            remove_indexed(h);
            push_erase_item(c.group, h, original);
            AddInsertCommand nc = std::get<AddInsertCommand>(original);
            nc.attribs = after;
            const Command add = nc;
            push_create_item(c.group, create_indexed(add), add);
            ++synced;
        }
    }
    if (with_attributes == 0) {
        report(wanted.size() == 1 ? "Block \"" + store_.block(wanted.front())->name + "\" has no attributes."
                                  : "No block of that name has attributes.");
        return;
    }
    if (synced > 0) {
        selection_.clear();
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
    }
    report("ATTSYNC complete.");
}

void GeometryEngine::apply_replace_block(const ReplaceBlockCommand& c) {
    const auto lower = [](std::string s) {
        for (char& ch : s) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        return s;
    };
    const std::vector<BlockDef>& blocks = store_.blocks();
    std::size_t from = blocks.size();
    std::size_t to = blocks.size();
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        from = lower(blocks[i].name) == lower(c.from) ? i : from;
        to = lower(blocks[i].name) == lower(c.to) ? i : to;
    }
    if (from == blocks.size() || to == blocks.size()) {
        report("Block \"" + (from == blocks.size() ? c.from : c.to) + "\" not found.");
        return;
    }
    if (from == to) {
        report("A block cannot replace itself.");
        return;
    }
    // The replacement's attribute values: the replaced block's, tag for tag; its own defaults
    // for the rest.
    const std::vector<BlockAttDef>& old_defs = blocks[from].content.attdefs;
    const std::vector<BlockAttDef>& new_defs = blocks[to].content.attdefs;
    const auto remap = [&](const std::vector<std::string>& values) {
        std::vector<std::string> out;
        for (const BlockAttDef& nd : new_defs) {
            std::string v = nd.def;
            for (std::size_t k = 0; k < old_defs.size() && k < values.size(); ++k) {
                if (lower(old_defs[k].tag) == lower(nd.tag)) {
                    v = values[k];
                }
            }
            out.push_back(std::move(v));
        }
        return out;
    };
    const std::string from_name = blocks[from].name;
    const std::string to_name = blocks[to].name;
    std::size_t n = 0;
    for (const EntityHandle h : all_live()) {
        const InsertData* in = h.kind == EntityKind::Insert ? store_.insert(h) : nullptr;
        if (in == nullptr || in->block != from) {
            continue;
        }
        const Command original = capture_entity(h);
        Command edited = original;
        auto& x = std::get<AddInsertCommand>(edited);
        x.attribs = remap(store_.insert_attribs(*in));
        x.block = static_cast<std::uint16_t>(to);
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        const EntityHandle nh = create_indexed(edited);
        push_create_item(c.group, nh, edited);
        ++n;
    }
    // References inside other blocks.
    std::vector<BlockDef> table = store_.blocks();
    bool nested = false;
    for (BlockDef& b : table) {
        for (InsertData& in : b.content.inserts) {
            if (in.block == from) {
                in.block = static_cast<std::uint16_t>(to);
                nested = true;
                ++n;
            }
        }
    }
    if (nested) {
        store_.set_block_table(std::move(table));
    }
    selection_.clear();
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(std::to_string(n) + (n == 1 ? " reference of \"" : " references of \"") + from_name +
           "\" replaced by \"" + to_name + "\".");
}

namespace {
// A hatch's loops as separate areas: each outer loop (inside an even number of the others)
// with the loops one level in from it as its islands.
std::vector<std::vector<std::vector<Vec2>>> hatch_areas(const std::vector<std::vector<Vec2>>& loops) {
    const std::size_t n = loops.size();
    std::vector<std::size_t> depth(n, 0);
    const auto inside = [&](std::size_t a, std::size_t b) {
        return a != b && !loops[a].empty() && loops[b].size() >= 3 && point_in_polygon(loops[b], loops[a].front());
    };
    for (std::size_t a = 0; a < n; ++a) {
        for (std::size_t b = 0; b < n; ++b) {
            depth[a] += inside(a, b) ? 1u : 0u;
        }
    }
    std::vector<std::vector<std::vector<Vec2>>> areas;
    for (std::size_t a = 0; a < n; ++a) {
        if (depth[a] % 2 != 0) {
            continue;
        }
        std::vector<std::vector<Vec2>> one{loops[a]};
        for (std::size_t b = 0; b < n; ++b) {
            if (depth[b] == depth[a] + 1 && inside(b, a)) {
                one.push_back(loops[b]);
            }
        }
        areas.push_back(std::move(one));
    }
    return areas;
}
} // namespace

void GeometryEngine::apply_hatch_edit(const HatchEditCommand& c) {
    using Op = HatchEditCommand::Op;
    prune_selection();
    if (c.op == Op::DrawOrder) {
        // Draw order: the hatches to the back or the front, or behind or in front of the objects
        // their boundaries lie on (DRAWORDER's Under / Above, those objects the reference).
        std::vector<EntityHandle> hatches;
        for (const EntityHandle h : selection_) {
            if (h.kind == EntityKind::Hatch && store_.is_valid(h) && selectable(h) && !store_.is_wipeout(h)) {
                hatches.push_back(h);
            }
        }
        if (hatches.empty()) {
            report("No hatch selected.");
            return;
        }
        if (c.mode == 0) {
            return; // Do not assign
        }
        const std::vector<EntityHandle> was = selection_;
        if (c.mode <= 2) {
            selection_ = hatches;
            apply_draw_order(DrawOrderCommand{c.mode == 1 ? DrawOrderCommand::Op::Back : DrawOrderCommand::Op::Front,
                                              7, c.group});
            selection_ = was;
            return;
        }
        std::vector<EntityHandle> boundary;
        for (const EntityHandle h : hatches) {
            const HatchData* hd = store_.hatch(h);
            if (hd == nullptr) {
                continue;
            }
            for (const std::vector<EntityHandle>& loop :
                 objects_under(store_, grid_, kernel_, store_.hatch_loops(*hd), hd->props.space())) {
                for (const EntityHandle o : loop) {
                    if (std::find(boundary.begin(), boundary.end(), o) == boundary.end() &&
                        std::find(hatches.begin(), hatches.end(), o) == hatches.end()) {
                        boundary.push_back(o);
                    }
                }
            }
        }
        if (boundary.empty()) {
            report("The hatch has no boundary objects to go behind or in front of.");
            return;
        }
        draworder_moving_ = hatches;
        selection_ = boundary;
        apply_draw_order(DrawOrderCommand{c.mode == 3 ? DrawOrderCommand::Op::Under : DrawOrderCommand::Op::Above, 7,
                                          c.group});
        selection_ = was;
        return;
    }
    std::uint16_t layer = store_.current_layer();
    if (c.op == Op::Layer && !c.layer.empty()) {
        const auto lower = [](std::string s) {
            for (char& ch : s) {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            return s;
        };
        bool found = false;
        for (std::size_t i = 0; i < store_.layers().size(); ++i) {
            if (lower(store_.layers()[i].name) == lower(c.layer)) {
                layer = static_cast<std::uint16_t>(i);
                found = true;
            }
        }
        if (!found) {
            report("Cannot find layer \"" + c.layer + "\".");
            return;
        }
    }
    std::vector<EntityHandle> keep;
    int edited = 0;
    for (const EntityHandle h : selection_) {
        if (h.kind != EntityKind::Hatch || !store_.is_valid(h) || !selectable(h) || store_.is_wipeout(h)) {
            keep.push_back(h); // a wipeout is not a hatch
            continue;
        }
        const Command original = capture_entity(h);
        AddHatchCommand x = std::get<AddHatchCommand>(original);
        EntityProps props = x.props.value_or(EntityProps{store_.current_layer()});
        std::vector<AddHatchCommand> made;
        switch (c.op) {
        case Op::Disassociate:
            x.unassoc = true;
            made.push_back(x);
            break;
        case Op::Associate:
            x.unassoc = false;
            made.push_back(x);
            break;
        case Op::Transparency:
            props.transparency = c.transparency;
            x.props = props;
            made.push_back(x);
            break;
        case Op::Style: {
            // The islands a style keeps: a loop inside k others is k deep; Outer keeps those one
            // deep, Ignore none (Normal leaves the hatch as it is).
            if (c.mode == 0) {
                keep.push_back(h);
                continue;
            }
            const std::size_t deepest = c.mode == 1 ? 1 : 0;
            std::vector<std::vector<Vec2>> kept;
            for (std::size_t i = 0; i < x.loops.size(); ++i) {
                std::size_t depth = 0;
                for (std::size_t j = 0; j < x.loops.size(); ++j) {
                    if (j != i && !x.loops[i].empty() && hatch::point_in_loops({x.loops[j]}, x.loops[i].front())) {
                        ++depth;
                    }
                }
                if (depth <= deepest) {
                    kept.push_back(x.loops[i]);
                }
            }
            if (kept.size() == x.loops.size() || kept.empty()) {
                keep.push_back(h);
                continue;
            }
            x.loops = std::move(kept);
            made.push_back(x);
            break;
        }
        case Op::DrawOrder:
            break; // above
        case Op::Color:
            props.set_color_by_layer(c.by_layer);
            if (!c.by_layer) {
                props.color = c.color;
            }
            x.props = props;
            made.push_back(x);
            break;
        case Op::Layer:
            props.layer = layer;
            x.props = props;
            made.push_back(x);
            break;
        case Op::Origin: {
            HatchExtras ex;
            if (c.origin_corner == 0) {
                ex.origin = c.origin;
            } else {
                ex.origin_corner = c.origin_corner;
            }
            apply_hatch_extras(x, ex);
            made.push_back(x);
            break;
        }
        case Op::AddAreas: {
            std::size_t added = 0;
            for (const Vec2 p : c.points) {
                if (const std::optional<std::vector<std::vector<Vec2>>> loops = boundary_loops(p)) {
                    x.loops.insert(x.loops.end(), loops->begin(), loops->end());
                    ++added;
                }
            }
            if (added == 0) {
                keep.push_back(h);
                continue;
            }
            made.push_back(x);
            break;
        }
        case Op::RemoveBoundaries: {
            const auto to_edge = [](Vec2 q, Vec2 a, Vec2 b) {
                const Vec2 ab = b - a;
                const double l2 = dot(ab, ab);
                const double t = l2 > 0.0 ? std::clamp(dot(q - a, ab) / l2, 0.0, 1.0) : 0.0;
                return length(q - (a + ab * t));
            };
            std::size_t removed = 0;
            for (const Vec2 q : c.points) {
                std::size_t best = x.loops.size();
                double best_d = std::max(c.radius, 1e-9);
                for (std::size_t i = 0; i < x.loops.size() && x.loops.size() > 1; ++i) {
                    const std::vector<Vec2>& loop = x.loops[i];
                    for (std::size_t k = 0; k < loop.size(); ++k) {
                        const double d = to_edge(q, loop[k], loop[(k + 1) % loop.size()]);
                        if (d <= best_d) {
                            best = i;
                            best_d = d;
                        }
                    }
                }
                if (best < x.loops.size()) {
                    x.loops.erase(x.loops.begin() + static_cast<std::ptrdiff_t>(best));
                    ++removed;
                }
            }
            if (removed == 0) {
                keep.push_back(h);
                continue;
            }
            made.push_back(x);
            break;
        }
        case Op::Separate: {
            // Each outer loop, with the loops one level in from it as its islands, a hatch.
            for (std::vector<std::vector<Vec2>>& area : hatch_areas(x.loops)) {
                AddHatchCommand one = x;
                one.loops = std::move(area);
                made.push_back(std::move(one));
            }
            if (made.size() < 2) {
                keep.push_back(h); // one area: nothing to separate
                continue;
            }
            break;
        }
        }
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        for (const AddHatchCommand& m : made) {
            const Command add = m;
            const EntityHandle nh = create_indexed(add);
            push_create_item(c.group, nh, add);
            keep.push_back(nh);
        }
        ++edited;
    }
    selection_ = keep;
    if (edited == 0) {
        report(c.op == Op::Separate           ? "Nothing to separate: the hatch has one area."
               : c.op == Op::Style            ? "The hatch has no islands that style leaves out."
               : c.op == Op::AddAreas         ? "Valid hatch boundary not found."
               : c.op == Op::RemoveBoundaries ? "No boundary of the hatch there."
                                              : "No hatch selected.");
        return;
    }
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    if (c.op == Op::Separate) {
        report(std::to_string(edited) + (edited == 1 ? " hatch" : " hatches") + " separated.");
    } else if (c.op == Op::AddAreas) {
        report("Boundaries added.");
    } else if (c.op == Op::RemoveBoundaries) {
        report("Boundaries removed.");
    } else if (c.op == Op::Origin) {
        report("Hatch origin set.");
    }
}

void GeometryEngine::apply_dim_grip_menu(const DimGripMenuCommand& c) {
    using Op = DimGripMenuCommand::Op;
    const DimData* d = c.dim.kind == EntityKind::Dimension ? store_.dimension(c.dim) : nullptr;
    if (d == nullptr || !selectable(c.dim)) {
        return;
    }
    const auto type = d->type;
    if (c.op == Op::FlipArrow && type != DimType::Linear && type != DimType::Aligned && type != DimType::Radius &&
        type != DimType::Diameter && type != DimType::Angular) {
        report("Flip Arrow is for linear, aligned, radial, diameter and angular dimensions.");
        return;
    }
    const Command original = capture_entity(c.dim);
    Command edited = original;
    auto& x = std::get<AddDimensionCommand>(edited);
    switch (c.op) {
    case Op::FlipArrow: {
        // The arrowhead nearer the grip: an extension line's (linear), the measured point's or
        // the far end's (radial: b, or the diameter's other end), a ray's (angular: b or the
        // second ray's point, by the angle round the vertex).
        bool first = distance(c.at, x.a) <= distance(c.at, x.b);
        if (type == DimType::Radius) {
            first = true;
        } else if (type == DimType::Diameter) {
            first = distance(c.at, x.b) <= distance(c.at, x.a * 2.0 - x.b);
        } else if (type == DimType::Angular) {
            const auto off = [&](Vec2 p) {
                const double ang = std::atan2(p.y - x.a.y, p.x - x.a.x) - std::atan2(c.at.y - x.a.y, c.at.x - x.a.x);
                return std::abs(std::remainder(ang, kTwoPi));
            };
            first = off(x.b) <= off(x.line_pt);
        }
        x.flip = static_cast<std::uint8_t>(x.flip ^ (first ? 1u : 2u));
        break;
    }
    case Op::AboveLine:
    case Op::CenterVertically:
        x.overrides.text_above = c.op == Op::AboveLine;
        x.overrides.set(DimOverrides::kTextAbove, true);
        break;
    case Op::ResetText:
        x.text_offset = {};
        break;
    }
    remove_indexed(c.dim);
    push_erase_item(c.group, c.dim, original);
    const EntityHandle nh = create_indexed(edited);
    push_create_item(c.group, nh, edited);
    std::replace(selection_.begin(), selection_.end(), c.dim, nh);
    redo_.clear();
    geom_dirty_ = true;
}

void GeometryEngine::apply_move(Vec2 delta, bool copy, std::uint64_t group) {
    transform_preview_active_ = false; // the band ends with the commit
    const std::vector<EntityHandle> sel = selection_;
    const Followers follows = copy ? Followers{} : followers_on(sel);
    std::vector<EntityHandle> moved;
    for (const EntityHandle h : sel) {
        if (!store_.is_valid(h)) {
            continue;
        }
        const Command original = capture_entity(h);
        Command result = original;
        translate_cmd(result, delta);
        if (!copy) {
            remove_indexed(h);
            push_erase_item(group, h, original);
        } else {
            as_new_object(result);
        }
        const EntityHandle nh = create_indexed(result);
        push_create_item(group, nh, result);
        moved.push_back(nh);
    }
    move_followers(
        follows, [&](Vec2 p) { return p + delta; }, [&](Command& c) { translate_cmd(c, delta); }, group);
    if (!copy && !moved.empty()) {
        selection_ = moved; // the moved entities stay selected
    }
    redo_.clear();
    geom_dirty_ = true;
}

namespace {
/// Signed area of a closed point list (the shoelace formula); the sign encodes winding,
/// which callers do not need, so they take the absolute value.
double shoelace(const std::vector<Vec2>& p) {
    double a = 0.0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Vec2& u = p[i];
        const Vec2& v = p[(i + 1) % p.size()];
        a += u.x * v.y - v.x * u.y;
    }
    return a * 0.5;
}
double path_length(const std::vector<Vec2>& p, bool closed) {
    double L = 0.0;
    for (std::size_t i = 1; i < p.size(); ++i) {
        L += distance(p[i - 1], p[i]);
    }
    if (closed && p.size() > 2) {
        L += distance(p.back(), p.front());
    }
    return L;
}
} // namespace

EntityHandle GeometryEngine::most_recent_dimension() const {
    // Walk the undo log backwards, exactly as most_recent_live() does -- no new state to
    // keep in sync, and it naturally follows undo: undo the last dimension and the chain
    // continues from the one before it.
    for (auto git = undo_.rbegin(); git != undo_.rend(); ++git) {
        for (auto it = git->items.rbegin(); it != git->items.rend(); ++it) {
            if (it->is_create && it->handle.kind == EntityKind::Dimension &&
                store_.is_valid(it->handle)) {
                return it->handle;
            }
        }
    }
    return EntityHandle::null();
}

void GeometryEngine::apply_chain_dimension(const ChainDimensionCommand& c) {
    using Op = ChainDimensionCommand::Op;
    const bool baseline = c.baseline;
    if (c.op == Op::Start) {
        chain_base_ = EntityHandle::null();
        chain_from_a_.reset();
        chain_stack_.clear();
        return;
    }
    if (c.op == Op::Back) {
        if (!chain_stack_.empty()) {
            chain_base_ = chain_stack_.back().first;
            chain_from_a_ = chain_stack_.back().second;
            chain_stack_.pop_back();
        }
        return;
    }
    if (c.op == Op::Select) {
        // The nearest dimension under the pick, of a kind that chains.
        std::vector<EntityHandle> cand;
        const double r = c.pick_radius > 0.0 ? c.pick_radius : 1e-9;
        grid_.query({c.at.x - r, c.at.y - r}, {c.at.x + r, c.at.y + r}, cand);
        EntityHandle best = EntityHandle::null();
        double best_d2 = r * r;
        Vec2 cp;
        for (const EntityHandle h : cand) {
            if (h.kind == EntityKind::Dimension && selectable(h) && kernel_.closest_point(store_, h, c.at, cp) &&
                length_squared(cp - c.at) <= best_d2) {
                best_d2 = length_squared(cp - c.at);
                best = h;
            }
        }
        if (best.is_null()) {
            report("No dimension found.");
            return;
        }
        const DimData* d = store_.dimension(best);
        if (d->type != DimType::Linear && d->type != DimType::Aligned && d->type != DimType::Angular &&
            d->type != DimType::Ordinate) {
            report("The dimension selected is not a linear, aligned, ordinate or angular dimension.");
            return;
        }
        chain_base_ = best;
        // Go on from the extension line (the ray) nearer the pick.
        if (d->type == DimType::Angular) {
            chain_from_a_ = distance(c.at, d->b) <= distance(c.at, d->line_pt);
        } else if (d->type != DimType::Ordinate) {
            chain_from_a_ = distance(c.at, d->a) <= distance(c.at, d->b);
        } else {
            chain_from_a_.reset();
        }
        return;
    }

    const EntityHandle prev = store_.is_valid(chain_base_) ? chain_base_ : most_recent_dimension();
    if (!store_.is_valid(prev)) {
        report(baseline ? "DIMBASELINE: no previous dimension to stack from; select a base dimension."
                        : "DIMCONTINUE: no previous dimension to continue from; select a dimension.");
        return;
    }
    const DimData* p = store_.dimension(prev);
    if (p->type != DimType::Linear && p->type != DimType::Aligned && p->type != DimType::Angular &&
        p->type != DimType::Ordinate) {
        report(baseline ? "DIMBASELINE needs a linear, aligned, ordinate or angular dimension to stack from."
                        : "DIMCONTINUE needs a linear, aligned, ordinate or angular dimension to continue from.");
        return;
    }
    const DimStyle* raw = store_.dimstyle(p->style);
    const DimStyle st = apply_dim_overrides(raw != nullptr ? *raw : DimStyle{}, p->overrides);
    // Baseline spacing follows AutoCAD's DIMDLI default proportion (3.75 mm at 2.5 mm
    // text), unless Offset gave one.
    const double spacing = c.spacing > 0.0 ? c.spacing : st.text_height * 1.5;
    // Which extension line (ray) of the previous dimension this one starts from.
    const bool from_a = chain_from_a_.value_or(baseline);

    DimData d;
    d.type = p->type;
    d.style = p->style;
    d.props = p->props;
    d.overrides = p->overrides; // the chain inherits the previous dimension's look
    bool swapped = false;       // an angular one measured from its new ray (see below)
    if (p->type == DimType::Ordinate) {
        // The next feature on the same datum, its leader ending level with the last one's.
        d.a = c.at;
        d.b = p->aux < 0.5 ? Vec2{c.at.x, p->b.y} : Vec2{p->b.x, c.at.y};
        d.line_pt = d.b;
        d.aux = p->aux;
    } else if (p->type == DimType::Angular) {
        // The same vertex and the same arc (a baseline one a spacing further out), from the
        // previous dimension's ray to the new point -- the smaller of the two angles.
        const Vec2 v = p->a;
        const Vec2 origin = from_a ? p->b : p->line_pt;
        const double r0 = p->aux > 0.0 ? p->aux : std::max(distance(v, p->b), distance(v, p->line_pt));
        d.a = v;
        d.b = origin;
        d.line_pt = c.at;
        if (ccw_sweep(d.b - v, d.line_pt - v) > kPi) {
            std::swap(d.b, d.line_pt); // counter-clockwise from the new ray instead
            swapped = true;
        }
        d.aux = baseline ? r0 + spacing : r0;
    } else {
        // The previous dimension's line direction and which way its dim line sits relative to
        // the def points -- both derived, so a chain follows a dimension that was later moved.
        const Vec2 dir = dim_line_direction(*p);
        // Which side of the def points the dimension line sits on, measured along the
        // PERPENDICULAR (`line_pt - foot_of_a` is parallel to `dir` by construction).
        const Vec2 perp{-dir.y, dir.x};
        const Vec2 away = dot(p->line_pt - p->a, perp) >= 0.0 ? perp : perp * -1.0;
        d.a = from_a ? p->a : p->b; // stack from, or continue from, the extension line taken
        d.b = c.at;
        d.line_pt = baseline ? p->line_pt + away * spacing : p->line_pt;
        // ... and a linear one its angle: the next dimension of a vertical chain is vertical,
        // whatever its two points differ most on.
        if (p->type == DimType::Linear) {
            d.aux = p->aux != 0.0 ? p->aux : linear_dim_aux(std::atan2(dir.y, dir.x));
        }
    }

    AddDimensionCommand cmd;
    cmd.type = static_cast<std::uint8_t>(d.type);
    cmd.a = d.a;
    cmd.b = d.b;
    cmd.line_pt = d.line_pt;
    cmd.style = d.style;
    cmd.group = c.group;
    cmd.props = d.props;
    if (dim_layer_ && *dim_layer_ < store_.layers().size()) {
        cmd.props->layer = *dim_layer_; // DIMLAYER, as for any new dimension
    }
    cmd.overrides = d.overrides;
    cmd.aux = d.aux;
    const Command command = cmd;
    const EntityHandle nh = create_indexed(command);
    push_create_item(c.group, nh, command);
    // The next one goes on from this one (the last drawn); Undo comes back to `prev`.
    chain_stack_.emplace_back(chain_base_, chain_from_a_);
    chain_base_ = EntityHandle::null();
    chain_from_a_.reset();
    if (swapped) {
        // The rays changed places: the next one continues from the new ray (now `b`), or
        // stacks from the base ray (now `line_pt`).
        chain_from_a_ = !baseline;
    }
    redo_.clear();
    geom_dirty_ = true;
    report(baseline ? "Baseline dimension added." : "Continued dimension added.");
}

void GeometryEngine::apply_dim_arrange(const DimArrangeCommand& c) {
    using Op = DimArrangeCommand::Op;
    std::vector<EntityHandle> dims;
    for (const EntityHandle h : selection_) {
        if (h.kind == EntityKind::Dimension && store_.is_valid(h)) {
            dims.push_back(h);
        }
    }
    EntityHandle base = EntityHandle::null();
    if (c.op != Op::DistributeEqual) {
        std::vector<EntityHandle> cand;
        const double r = c.radius > 0.0 ? c.radius : 1e-9;
        grid_.query({c.base_pick.x - r, c.base_pick.y - r}, {c.base_pick.x + r, c.base_pick.y + r}, cand);
        double best = r * r;
        Vec2 cp;
        for (const EntityHandle h : cand) {
            if (h.kind == EntityKind::Dimension && selectable(h) && kernel_.closest_point(store_, h, c.base_pick, cp) &&
                length_squared(cp - c.base_pick) <= best) {
                best = length_squared(cp - c.base_pick);
                base = h;
            }
        }
        if (base.is_null()) {
            report("No base dimension found.");
            return;
        }
        std::erase(dims, base);
    }
    if (dims.empty()) {
        report("No dimensions selected.");
        return;
    }
    // One change: a dimension re-created with new placement, the old one erased.
    std::vector<EntityHandle> made;
    const auto replace = [&](EntityHandle h, const DimData& nd) {
        Command original = capture_entity(h);
        Command changed = original;
        if (auto* a = std::get_if<AddDimensionCommand>(&changed)) {
            a->line_pt = nd.line_pt;
            a->b = nd.b;
            a->aux = nd.aux;
            a->group = c.group;
        }
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        const EntityHandle nh = create_indexed(changed);
        push_create_item(c.group, nh, changed);
        made.push_back(nh);
    };
    const auto parallel = [](const DimData& a, const DimData& b) {
        const Vec2 da = dim_line_direction(a);
        const Vec2 db = dim_line_direction(b);
        return std::abs(da.x * db.y - da.y * db.x) < 1e-6;
    };
    const auto is_line_dim = [](const DimData& d) { return d.type == DimType::Linear || d.type == DimType::Aligned; };
    int moved = 0;
    int skipped = 0;
    if (c.op == Op::Align) {
        const DimData b = *store_.dimension(base);
        for (const EntityHandle h : dims) {
            DimData d = *store_.dimension(h);
            if (is_line_dim(b) && is_line_dim(d) && parallel(b, d)) {
                const Vec2 dir = dim_line_direction(b);
                const Vec2 perp{-dir.y, dir.x};
                d.line_pt = d.line_pt + perp * dot(b.line_pt - d.line_pt, perp);
            } else if (b.type == DimType::Angular && d.type == DimType::Angular && distance(b.a, d.a) < 1e-9 &&
                       b.aux > 0.0) {
                d.aux = b.aux; // concentric: the same arc
            } else if (b.type == DimType::Ordinate && d.type == DimType::Ordinate && (b.aux < 0.5) == (d.aux < 0.5)) {
                d.b = b.aux < 0.5 ? Vec2{d.b.x, b.b.y} : Vec2{b.b.x, d.b.y}; // the leaders end level
                d.line_pt = d.b;
            } else {
                ++skipped;
                continue;
            }
            replace(h, d);
            ++moved;
        }
    } else {
        // Parallel line dimensions, ordered by how far each line stands from the first's.
        const DimData first = *store_.dimension(c.op == Op::DistributeOffset ? base : dims.front());
        if (!is_line_dim(first)) {
            report("Distribute works on parallel linear and aligned dimensions.");
            return;
        }
        const Vec2 dir = dim_line_direction(first);
        Vec2 perp{-dir.y, dir.x};
        // Outward: the side the dimension lines stand on from the measured points.
        if (dot(first.line_pt - first.a, perp) < 0.0) {
            perp = perp * -1.0;
        }
        std::vector<std::pair<double, EntityHandle>> order;
        for (const EntityHandle h : dims) {
            const DimData* d = store_.dimension(h);
            if (is_line_dim(*d) && parallel(first, *d)) {
                order.emplace_back(dot(d->line_pt - first.line_pt, perp), h);
            } else {
                ++skipped;
            }
        }
        std::sort(order.begin(), order.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        if (c.op == Op::DistributeEqual) {
            if (order.size() < 3) {
                report("Distribute Equal needs three or more parallel dimensions.");
                return;
            }
            const double lo = order.front().first;
            const double hi = order.back().first;
            for (std::size_t i = 1; i + 1 < order.size(); ++i) {
                DimData d = *store_.dimension(order[i].second);
                const double want = lo + (hi - lo) * static_cast<double>(i) / static_cast<double>(order.size() - 1);
                d.line_pt = d.line_pt + perp * (want - order[i].first);
                replace(order[i].second, d);
                ++moved;
            }
        } else {
            // No offset: twice the base dimension's text height (DIMSPACE Auto).
            const DimStyle* st = store_.dimstyle(first.style);
            const double step = c.offset > 0.0
                                    ? c.offset
                                    : 2.0 * apply_dim_overrides(st != nullptr ? *st : DimStyle{}, first.overrides).text_height;
            for (std::size_t i = 0; i < order.size(); ++i) {
                DimData d = *store_.dimension(order[i].second);
                const double want = step * static_cast<double>(i + 1);
                d.line_pt = d.line_pt + perp * (want - order[i].first);
                replace(order[i].second, d);
                ++moved;
            }
        }
    }
    selection_ = made;
    redo_.clear();
    geom_dirty_ = true;
    if (moved > 0) {
        dirty_ = true;
    }
    report(std::to_string(moved) + (moved == 1 ? " dimension " : " dimensions ") +
           (c.op == Op::Align ? "aligned" : "distributed") +
           (skipped > 0 ? "; " + std::to_string(skipped) + " left as they were (not parallel, concentric or on the same datum)." : "."));
}

EntityHandle GeometryEngine::replace_dimension(EntityHandle h, Command original, Command edited,
                                               std::uint64_t group) {
    if (auto* a = std::get_if<AddDimensionCommand>(&edited)) {
        a->group = group;
    }
    remove_indexed(h);
    push_erase_item(group, h, std::move(original));
    const EntityHandle nh = create_indexed(edited);
    push_create_item(group, nh, std::move(edited));
    return nh;
}

void GeometryEngine::apply_dim_edit(const DimEditCommand& c) {
    using Op = DimEditCommand::Op;
    std::vector<EntityHandle> dims;
    if (c.pick) {
        const EntityHandle h = pick_nearest(*c.pick, c.radius);
        if (h.kind == EntityKind::Dimension) {
            dims.push_back(h);
        }
    } else {
        for (const EntityHandle h : selection_) {
            if (h.kind == EntityKind::Dimension && store_.is_valid(h)) {
                dims.push_back(h);
            }
        }
    }
    if (dims.empty()) {
        report(c.pick ? "No dimension found." : "No dimensions selected.");
        return;
    }
    std::vector<EntityHandle> made;
    int skipped = 0;
    for (const EntityHandle h : dims) {
        const DimData d = *store_.dimension(h);
        const bool line_dim = d.type == DimType::Linear || d.type == DimType::Aligned;
        const bool line_only = c.op == Op::Oblique || c.op == Op::Left || c.op == Op::Right || c.op == Op::Center;
        if (line_only && !line_dim) {
            ++skipped;
            continue;
        }
        Command original = capture_entity(h);
        Command edited = c.op == Op::Move ? edit_for_grip_drag(store_, h, DimData::kTextGripIndex, c.to) : original;
        auto* a = std::get_if<AddDimensionCommand>(&edited);
        if (a == nullptr) {
            continue;
        }
        switch (c.op) {
        case Op::Home:
            a->text_offset = {};
            a->text_angle = 0.0;
            break;
        case Op::New:
            a->text_override = c.text;
            break;
        case Op::Rotate:
            a->text_angle = c.angle;
            break;
        case Op::Oblique:
            a->oblique = c.angle;
            break;
        case Op::Move:
            break;
        case Op::Left:
        case Op::Right:
        case Op::Center: {
            // Along the line, the label's near edge an arrow's length in from the
            // extension line; centred when there is no room for that.
            double x = 0.0;
            if (c.op != Op::Center) {
                DimData home = d;
                home.text_offset = {};
                const DimStyle* st = store_.dimstyle(d.style);
                const DimStyle base = st != nullptr ? *st : DimStyle{};
                const DimGeometry g = compute_dim_geometry(home, base, Rgb{}, store_.dim_text_parts(d));
                // Along the dimension line: the layout frame text_offset is measured in.
                const Vec2 ax{std::cos(g.layout_rotation), std::sin(g.layout_rotation)};
                Vec2 q[4];
                double w = 0.0;
                if (dim_label_quad(g, false, q)) {
                    double lo = dot(q[0], ax);
                    double hi = lo;
                    for (const Vec2 p : q) {
                        lo = std::min(lo, dot(p, ax));
                        hi = std::max(hi, dot(p, ax));
                    }
                    w = hi - lo;
                }
                const double span = std::abs(dot(d.b - d.a, dim_line_direction(d)));
                const double room = span * 0.5 - w * 0.5 - apply_dim_overrides(base, d.overrides).arrow_size;
                x = room > 0.0 ? (c.op == Op::Left ? -room : room) : 0.0;
            }
            a->text_offset = {x, 0.0};
            break;
        }
        }
        made.push_back(replace_dimension(h, std::move(original), std::move(edited), c.group));
    }
    if (!c.pick) {
        selection_ = made;
    }
    if (!made.empty()) {
        redo_.clear();
        dirty_ = true;
        geom_dirty_ = true;
    }
    const std::size_t n = made.size();
    report(std::to_string(n) + (n == 1 ? " dimension edited" : " dimensions edited") +
           (skipped > 0 ? "; " + std::to_string(skipped) + " left as they were (" +
                              (c.op == Op::Oblique ? "Oblique" : "Left, Right and Center") +
                              " work on linear and aligned dimensions)."
                        : "."));
}

void GeometryEngine::apply_set_dim_override(const SetDimOverrideCommand& c) {
    std::vector<EntityHandle> dims;
    for (const EntityHandle h : selection_) {
        if (h.kind == EntityKind::Dimension && store_.is_valid(h)) {
            dims.push_back(h);
        }
    }
    if (dims.empty()) {
        report("No dimensions selected.");
        return;
    }
    DimOverrides probe;
    for (const auto& [var, v] : c.vars) {
        if (!apply_dim_override(probe, var, v)) {
            report(var + " is not a dimension variable a dimension can have of its own at that value.");
            return;
        }
    }
    std::vector<EntityHandle> made;
    for (const EntityHandle h : dims) {
        Command original = capture_entity(h);
        Command edited = original;
        if (auto* a = std::get_if<AddDimensionCommand>(&edited)) {
            if (c.clear) {
                a->overrides = {};
            } else {
                for (const auto& [var, v] : c.vars) {
                    (void)apply_dim_override(a->overrides, var, v);
                }
            }
            made.push_back(replace_dimension(h, std::move(original), std::move(edited), c.group));
        }
    }
    selection_ = made;
    redo_.clear();
    dirty_ = true;
    geom_dirty_ = true;
    const std::size_t n = made.size();
    report((c.clear ? "Overrides cleared on " : "Overrides set on ") + std::to_string(n) +
           (n == 1 ? " dimension." : " dimensions."));
}

void GeometryEngine::apply_center_mark(const AddCenterMarkCommand& c) {
    const EntityHandle h = pick_nearest(c.pick, c.radius);
    Vec2 ctr;
    double r = 0.0;
    if (const CircleData* ci = h.kind == EntityKind::Circle ? store_.circle(h) : nullptr) {
        ctr = ci->center;
        r = ci->radius;
    } else if (const ArcData* ar = h.kind == EntityKind::Arc ? store_.arc(h) : nullptr) {
        ctr = ar->center;
        r = ar->radius;
    } else {
        report("Select an arc or a circle.");
        return;
    }
    const DimStyle* st = store_.dimstyle(store_.current_dimstyle());
    const double m = c.size > 0.0 ? c.size : (st != nullptr ? st->arrow_size : 2.5) * 0.5;
    std::vector<std::pair<Vec2, Vec2>> segs{{ctr - Vec2{m, 0.0}, ctr + Vec2{m, 0.0}},
                                            {ctr - Vec2{0.0, m}, ctr + Vec2{0.0, m}}};
    if (c.lines && r + m > 2.0 * m) {
        for (const Vec2 u : {Vec2{1.0, 0.0}, Vec2{-1.0, 0.0}, Vec2{0.0, 1.0}, Vec2{0.0, -1.0}}) {
            segs.emplace_back(ctr + u * (2.0 * m), ctr + u * (r + m));
        }
    }
    for (std::size_t i = 0; i < segs.size(); ++i) {
        AddLineCommand l{segs[i].first, segs[i].second, c.group};
        if (c.center_linetype && i >= 2) {
            EntityProps p = fresh_props();
            p.set_linetype_by_layer(false);
            p.linetype = Linetype::Center;
            l.props = p;
        }
        push_create_item(c.group, create_indexed(l), l);
    }
    redo_.clear();
    geom_dirty_ = true;
    report(c.lines ? "Center mark and center lines added." : "Center mark added.");
}

std::optional<std::uint16_t> GeometryEngine::layer_named(std::string_view name) const {
    const auto up = [](std::string_view s) {
        std::string u(s);
        std::transform(u.begin(), u.end(), u.begin(), [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
        return u;
    };
    const std::string want = up(name);
    const std::size_t n = store_.layers().size();
    for (std::size_t i = 0; i < n; ++i) {
        if (up(store_.layers()[i].name) == want) {
            return static_cast<std::uint16_t>(i);
        }
    }
    return std::nullopt;
}

void GeometryEngine::forget_layer(std::uint16_t removed) {
    const auto fix = [removed](EntityProps& p) {
        if (p.layer == removed) {
            p.layer = 0;
        } else if (p.layer > removed) {
            --p.layer;
        }
    };
    const auto fix_cmd = [&](Command& c) {
        std::visit(
            [&](auto& x) {
                if constexpr (requires { x.props.has_value(); }) {
                    if (x.props) {
                        fix(*x.props);
                    }
                } else if constexpr (requires { x.props.layer; }) {
                    fix(x.props);
                }
                if constexpr (requires { x.text.props.has_value(); }) {
                    if (x.text.props) {
                        fix(*x.text.props);
                    }
                }
                if constexpr (requires { x.frozen_layers; }) { // a viewport's VPLAYER list
                    std::erase(x.frozen_layers, removed);
                    for (std::uint16_t& i : x.frozen_layers) {
                        if (i > removed) {
                            --i;
                        }
                    }
                }
            },
            c);
    };
    for (std::vector<Group>* log : {&undo_, &redo_}) {
        for (Group& g : *log) {
            for (Item& it : g.items) {
                fix_cmd(it.data);
            }
        }
    }
    for (Command& c : oops_) { // what OOPS would bring back
        fix_cmd(c);
    }
    if (refedit_.active) { // the reference REFCLOSE puts back
        Command ins = refedit_.insert;
        fix_cmd(ins);
        refedit_.insert = std::get<AddInsertCommand>(ins);
    }
    const auto shift = [removed](std::uint16_t& i) {
        if (i > removed) {
            --i;
        }
    };
    if (dim_layer_) {
        if (*dim_layer_ == removed) {
            dim_layer_.reset();
        } else {
            shift(*dim_layer_);
        }
    }
    std::erase_if(layer_tool_undo_, [removed](const LayerToolStep& e) { return e.index == removed; });
    for (LayerToolStep& e : layer_tool_undo_) {
        shift(e.index);
    }
    std::erase(layiso_off_, removed);
    for (std::uint16_t& i : layiso_off_) {
        shift(i);
    }
}

EntityProps GeometryEngine::fresh_props() const {
    EntityProps p = current_props_;
    p.layer = store_.current_layer();
    p.set_space(store_.active_space());
    return p;
}

namespace {
// Defined further down in this file (the props visitor shared with the property edits).
std::uint32_t cmd_order(const Command& c);
void set_cmd_order(Command& c, std::uint32_t order);
void as_new_object(Command& c);
void modify_cmd_props(Command& c, const std::function<void(EntityProps&)>& fn);

/// A polyline run the other way: vertices backwards, each segment's bulge negated and
/// its taper turned round.
void reverse_polyline(AddPolylineCommand& p) {
    const std::size_t n = p.points.size();
    if (n < 2) {
        return;
    }
    std::vector<double> b = p.bulges;
    b.resize(n, 0.0);
    const bool per_vertex = p.widths.size() == 2 * n;
    std::vector<double> rb(n, 0.0);
    std::vector<double> rw(per_vertex ? 2 * n : 0, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t src = (n + n - 2 - i) % n; // the old segment, now run backwards
        if (p.closed || i + 1 < n) {
            rb[i] = -b[src];
            if (per_vertex) {
                rw[2 * i] = p.widths[2 * src + 1];
                rw[2 * i + 1] = p.widths[2 * src];
            }
        }
    }
    std::reverse(p.points.begin(), p.points.end());
    if (!p.bulges.empty()) {
        p.bulges = std::move(rb);
    }
    if (per_vertex) {
        p.widths = std::move(rw);
    } else if (p.widths.size() == 2) {
        std::swap(p.widths[0], p.widths[1]); // the one taper every segment has
    }
    // A fitted polyline's frame runs the other way too, its tangents turned round.
    std::reverse(p.frame.begin(), p.frame.end());
    std::reverse(p.tangents.begin(), p.tangents.end());
    for (double& t : p.tangents) {
        t = std::isnan(t) ? t : t + kPi;
    }
}

// A spline's fit data the other way round: the points from the last to the first (closed:
// still from the first, the rest backwards) and the end tangents swapped and turned round.
void reverse_fit(SplineFit& f) {
    if (f.points.size() < 2) {
        return;
    }
    if (f.closed) {
        std::reverse(f.points.begin() + 1, f.points.end());
    } else {
        std::reverse(f.points.begin(), f.points.end());
    }
    const std::optional<Vec2> start = f.start_tangent;
    f.start_tangent = f.end_tangent ? std::optional<Vec2>(*f.end_tangent * -1.0) : std::nullopt;
    f.end_tangent = start ? std::optional<Vec2>(*start * -1.0) : std::nullopt;
}

Vec2 rotated(Vec2 v, double a) {
    const double cs = std::cos(a);
    const double sn = std::sin(a);
    return {v.x * cs - v.y * sn, v.x * sn + v.y * cs};
}
} // namespace

void GeometryEngine::apply_reverse(const ReverseSelectionCommand& c) {
    const std::vector<EntityHandle> sel = selection_;
    std::vector<EntityHandle> out;
    int done = 0;
    for (const EntityHandle h : sel) {
        if (!store_.is_valid(h)) {
            continue;
        }
        Command original = capture_entity(h);
        Command changed = original;
        if (auto* l = std::get_if<AddLineCommand>(&changed)) {
            std::swap(l->a, l->b);
        } else if (auto* p = std::get_if<AddPolylineCommand>(&changed)) {
            reverse_polyline(*p);
        } else if (auto* s = std::get_if<AddSplineCommand>(&changed)) {
            std::reverse(s->control_points.begin(), s->control_points.end());
            s->knots = spline::reversed_knots(s->knots);
            reverse_fit(s->fit);
        } else {
            out.push_back(h);
            continue;
        }
        remove_indexed(h);
        push_erase_item(c.group, h, std::move(original));
        const EntityHandle nh = create_indexed(changed);
        push_create_item(c.group, nh, std::move(changed));
        out.push_back(nh);
        ++done;
    }
    selection_ = out;
    if (done > 0) {
        redo_.clear();
        geom_dirty_ = true;
    }
    report(done == 0 ? std::string("No lines, polylines or splines selected.")
                     : std::to_string(done) + (done == 1 ? " object reversed." : " objects reversed."));
}

void GeometryEngine::apply_copy_to_layer(const CopyToLayerCommand& c) {
    std::vector<EntityHandle> sel;
    for (const EntityHandle h : selection_) {
        if (store_.is_valid(h)) {
            sel.push_back(h);
        }
    }
    if (sel.empty()) {
        report("Nothing selected.");
        return;
    }
    std::optional<std::uint16_t> layer;
    bool made = false;
    if (c.pick) {
        const EntityHandle h = pick_nearest(*c.pick, c.radius);
        if (const EntityProps* p = h.is_null() ? nullptr : store_.props(h)) {
            layer = p->layer;
        } else {
            report("No object found.");
            return;
        }
    } else {
        layer = layer_named(c.name);
        if (!layer) {
            if (c.name.empty()) {
                report("No layer named.");
                return;
            }
            Layer l;
            l.name = c.name;
            layer = store_.add_layer(l);
            made = true;
        }
    }
    std::vector<EntityHandle> copies;
    for (const EntityHandle h : sel) {
        Command copy = capture_entity(h);
        translate_cmd(copy, c.offset);
        modify_cmd_props(copy, [&](EntityProps& p) { p.layer = *layer; });
        as_new_object(copy);
        const EntityHandle nh = create_indexed(copy);
        push_create_item(c.group, nh, std::move(copy));
        copies.push_back(nh);
    }
    selection_ = copies;
    redo_.clear();
    geom_dirty_ = true;
    const std::size_t n = copies.size();
    report(std::to_string(n) + (n == 1 ? " object copied" : " objects copied") + " to layer \"" +
           store_.layers()[*layer].name + "\"" + (made ? " (a new layer)." : "."));
}

void GeometryEngine::apply_change_props(const ChangePropsCommand& c) {
    std::size_t n = 0;
    for (const EntityHandle h : selection_) {
        n += store_.is_valid(h) ? 1U : 0U;
    }
    if (n == 0) {
        report("Nothing selected.");
        return;
    }
    std::optional<std::uint16_t> layer;
    if (!c.layer.empty()) {
        layer = layer_named(c.layer);
        if (!layer) {
            report("Layer \"" + c.layer + "\" not found.");
            return;
        }
    }
    if (c.color || layer || c.linetype || c.lineweight) {
        apply_props_change(
            [&](EntityProps& p) {
                if (c.color) {
                    p.set_color_by_layer(c.color->first);
                    if (!c.color->first) {
                        p.color = c.color->second;
                    }
                }
                if (layer) {
                    p.layer = *layer;
                }
                if (c.linetype) {
                    p.set_linetype_by_layer(c.linetype->first);
                    if (!c.linetype->first) {
                        p.linetype = c.linetype->second;
                    }
                }
                if (c.lineweight) {
                    p.set_lineweight_by_layer(c.lineweight->first);
                    if (!c.lineweight->first) {
                        p.lineweight = c.lineweight->second;
                    }
                }
            },
            c.group);
    }
    if (c.celtscale > 0.0) {
        PropertyValue v;
        v.num = c.celtscale;
        apply_set_property(PropertyId::Celtscale, v, c.group);
    }
    report("Properties changed on " + std::to_string(n) + (n == 1 ? " object." : " objects."));
}

void GeometryEngine::apply_overkill(const OverkillCommand& c) {
    // The tolerance is a distance: everything is compared as positions (an arc by its
    // ends, a bulge by how far its arc stands off the chord). Angles and the properties
    // that are not geometry (text style, widths) must match as they are.
    const double tol = std::max(c.tolerance, 1e-12);
    const auto near = [tol](Vec2 a, Vec2 b) { return distance(a, b) <= tol; };
    const auto near_d = [tol](double a, double b) { return std::abs(a - b) <= tol; };
    const auto same_angle = [](double a, double b) { return std::abs(std::remainder(a - b, kTwoPi)) <= 1e-9; };
    std::vector<EntityHandle> sel;
    for (const EntityHandle h : selection_) {
        if (store_.is_valid(h)) {
            sel.push_back(h);
        }
    }
    // The same geometry, kind by kind; kinds not listed are never duplicates here.
    const auto same = [&](EntityHandle a, EntityHandle b) -> bool {
        if (a.kind != b.kind || !(*store_.props(a) == *store_.props(b))) {
            return false;
        }
        switch (a.kind) {
        case EntityKind::Point:
            return near(store_.point(a)->p, store_.point(b)->p);
        case EntityKind::Line: {
            const LineData* x = store_.line(a);
            const LineData* y = store_.line(b);
            return (near(x->a, y->a) && near(x->b, y->b)) || (near(x->a, y->b) && near(x->b, y->a));
        }
        case EntityKind::Circle: {
            const CircleData* x = store_.circle(a);
            const CircleData* y = store_.circle(b);
            return near(x->center, y->center) && near_d(x->radius, y->radius);
        }
        case EntityKind::Arc: {
            const ArcData* x = store_.arc(a);
            const ArcData* y = store_.arc(b);
            const auto at = [](const ArcData* r, double t) {
                return r->center + Vec2{std::cos(t), std::sin(t)} * r->radius;
            };
            return near(x->center, y->center) && near_d(x->radius, y->radius) &&
                   near(at(x, x->start_angle), at(y, y->start_angle)) && near(at(x, x->end_angle), at(y, y->end_angle));
        }
        case EntityKind::Polyline: {
            const PolylineData* x = store_.polyline(a);
            const PolylineData* y = store_.polyline(b);
            const auto xv = store_.vertices_of(*x);
            const auto yv = store_.vertices_of(*y);
            if (xv.size() != yv.size() || x->closed != y->closed) {
                return false;
            }
            if (!near_d(x->elevation, y->elevation) || !near_d(x->thickness, y->thickness)) {
                return false;
            }
            const auto xb = store_.bulges_of(*x);
            const auto yb = store_.bulges_of(*y);
            const auto xw = store_.widths_of(*x);
            const auto yw = store_.widths_of(*y);
            const auto bulge = [](std::span<const double> bs, std::size_t i) { return i < bs.size() ? bs[i] : 0.0; };
            const auto width = [](std::span<const double> ws, std::size_t i) {
                return ws.empty() ? 0.0 : ws.size() == 2 ? ws[i % 2] : (i < ws.size() ? ws[i] : 0.0);
            };
            const std::size_t n = xv.size();
            // Two arcs on one chord: how far apart their middles stand (the sagittas).
            const auto same_bulge = [&](double b1, double b2, Vec2 p, Vec2 q) {
                return std::abs(b1 - b2) * distance(p, q) * 0.5 <= tol;
            };
            bool fwd = true;
            for (std::size_t i = 0; i < n && fwd; ++i) {
                fwd = near(xv[i], yv[i]) && same_bulge(bulge(xb, i), bulge(yb, i), xv[i], xv[(i + 1) % n]) &&
                      near_d(width(xw, 2 * i), width(yw, 2 * i)) && near_d(width(xw, 2 * i + 1), width(yw, 2 * i + 1));
            }
            if (fwd || x->closed) {
                return fwd;
            }
            for (std::size_t i = 0; i < n; ++i) {
                if (!near(xv[i], yv[n - 1 - i])) {
                    return false;
                }
                if (i + 1 < n) { // segment i runs backwards as the other's segment n - 2 - i
                    const std::size_t j = n - 2 - i;
                    if (!same_bulge(bulge(xb, i), -bulge(yb, j), xv[i], xv[i + 1]) ||
                        !near_d(width(xw, 2 * i), width(yw, 2 * j + 1)) ||
                        !near_d(width(xw, 2 * i + 1), width(yw, 2 * j))) {
                        return false;
                    }
                }
            }
            return true;
        }
        case EntityKind::Text: {
            const TextData* x = store_.text(a);
            const TextData* y = store_.text(b);
            return near(x->pos, y->pos) && near_d(x->height, y->height) && same_angle(x->rotation, y->rotation) &&
                   x->justify == y->justify && x->style == y->style && x->font == y->font &&
                   std::abs(x->width_factor - y->width_factor) <= 1e-9 && near(x->align, y->align) &&
                   store_.string_of(*x) == store_.string_of(*y);
        }
        default:
            return false;
        }
    };
    std::vector<bool> gone(sel.size(), false);
    std::size_t deleted = 0;
    const auto erase = [&](std::size_t i) {
        Command original = capture_entity(sel[i]);
        remove_indexed(sel[i]);
        push_erase_item(c.group, sel[i], std::move(original));
        gone[i] = true;
    };
    for (std::size_t i = 0; i < sel.size(); ++i) {
        for (std::size_t j = i + 1; j < sel.size() && !gone[i]; ++j) {
            if (!gone[j] && same(sel[i], sel[j])) {
                erase(j);
                ++deleted;
            }
        }
    }
    // Collinear lines that overlap (or meet) become one, spanning them all.
    std::size_t combined = 0;
    std::vector<EntityHandle> kept;
    if (c.combine) {
        std::vector<std::size_t> lines;
        for (std::size_t i = 0; i < sel.size(); ++i) {
            if (!gone[i] && sel[i].kind == EntityKind::Line) {
                lines.push_back(i);
            }
        }
        std::vector<bool> used(sel.size(), false);
        for (const std::size_t i : lines) {
            if (used[i] || gone[i]) {
                continue;
            }
            const LineData base = *store_.line(sel[i]);
            const double len = distance(base.a, base.b);
            if (len <= tol) {
                continue;
            }
            const Vec2 u = (base.b - base.a) / len;
            const auto t_of = [&](Vec2 p) { return dot(p - base.a, u); };
            const auto off = [&](Vec2 p) { return std::abs(cross(u, p - base.a)); };
            // Every collinear line with the same properties, as an interval along `u`.
            std::vector<std::pair<double, double>> iv;
            std::vector<std::size_t> members;
            for (const std::size_t j : lines) {
                if (used[j] || gone[j]) {
                    continue;
                }
                const LineData* l = store_.line(sel[j]);
                if (!(*store_.props(sel[j]) == *store_.props(sel[i])) || off(l->a) > tol || off(l->b) > tol) {
                    continue;
                }
                const double t0 = std::min(t_of(l->a), t_of(l->b));
                const double t1 = std::max(t_of(l->a), t_of(l->b));
                iv.emplace_back(t0, t1);
                members.push_back(j);
            }
            // Merge the intervals that overlap (or touch, end to end) into runs.
            std::vector<std::size_t> order(members.size());
            for (std::size_t k = 0; k < order.size(); ++k) {
                order[k] = k;
            }
            std::sort(order.begin(), order.end(), [&](std::size_t x, std::size_t y) { return iv[x].first < iv[y].first; });
            std::size_t k = 0;
            while (k < order.size()) {
                double lo = iv[order[k]].first;
                double hi = iv[order[k]].second;
                std::vector<std::size_t> run{members[order[k]]};
                std::size_t m = k + 1;
                while (m < order.size()) {
                    const double gap = iv[order[m]].first - hi;
                    if (gap < -tol || (c.end_to_end && gap <= tol)) {
                        hi = std::max(hi, iv[order[m]].second);
                        run.push_back(members[order[m]]);
                        ++m;
                    } else {
                        break;
                    }
                }
                for (const std::size_t r : run) {
                    used[r] = true;
                }
                if (run.size() > 1) {
                    AddLineCommand merged = std::get<AddLineCommand>(capture_entity(sel[run.front()]));
                    merged.a = base.a + u * lo;
                    merged.b = base.a + u * hi;
                    merged.group = c.group;
                    for (const std::size_t r : run) {
                        erase(r);
                    }
                    const EntityHandle nh = create_indexed(merged);
                    push_create_item(c.group, nh, merged);
                    kept.push_back(nh);
                    combined += run.size();
                }
                k = m;
            }
        }
    }
    for (std::size_t i = 0; i < sel.size(); ++i) {
        if (!gone[i]) {
            kept.push_back(sel[i]);
        }
    }
    selection_ = kept;
    if (deleted + combined > 0) {
        redo_.clear();
        geom_dirty_ = true;
    }
    report(std::to_string(deleted) + (deleted == 1 ? " duplicate deleted, " : " duplicates deleted, ") +
           std::to_string(combined) + (combined == 1 ? " overlapping object combined." : " overlapping objects combined."));
}

void GeometryEngine::apply_blend(const BlendCommand& c) {
    // The end of the object nearer the pick, and the way the object leaves through it.
    const auto end_of = [&](Vec2 pick, EntityHandle& h) -> std::optional<std::pair<Vec2, Vec2>> {
        h = pick_nearest(pick, c.radius);
        if (h.is_null()) {
            return std::nullopt;
        }
        const auto choose = [&](Vec2 s, Vec2 s_out, Vec2 e, Vec2 e_out) {
            return distance(pick, s) <= distance(pick, e) ? std::make_pair(s, s_out) : std::make_pair(e, e_out);
        };
        std::vector<Vec2> pts;
        switch (h.kind) {
        case EntityKind::Line: {
            const LineData* l = store_.line(h);
            if (distance(l->a, l->b) < 1e-12) {
                return std::nullopt;
            }
            return choose(l->a, normalized(l->a - l->b), l->b, normalized(l->b - l->a));
        }
        case EntityKind::Arc: {
            const ArcData* a = store_.arc(h);
            const Vec2 s = a->center + Vec2{std::cos(a->start_angle), std::sin(a->start_angle)} * a->radius;
            const Vec2 e = a->center + Vec2{std::cos(a->end_angle), std::sin(a->end_angle)} * a->radius;
            return choose(s, Vec2{std::sin(a->start_angle), -std::cos(a->start_angle)}, e,
                          Vec2{-std::sin(a->end_angle), std::cos(a->end_angle)});
        }
        case EntityKind::Polyline: {
            const PolylineData* pl = store_.polyline(h);
            const auto v = store_.vertices_of(*pl);
            const auto b = store_.bulges_of(*pl);
            const std::size_t n = v.size();
            if (pl->closed || n < 2 || distance(v[0], v[1]) < 1e-12 || distance(v[n - 2], v[n - 1]) < 1e-12) {
                return std::nullopt;
            }
            const double b0 = b.empty() ? 0.0 : b[0];
            const double b1 = n - 2 < b.size() ? b[n - 2] : 0.0;
            const Vec2 s_tan = rotated(normalized(v[1] - v[0]), -2.0 * std::atan(b0));
            const Vec2 e_tan = rotated(normalized(v[n - 1] - v[n - 2]), 2.0 * std::atan(b1));
            return choose(v[0], s_tan * -1.0, v[n - 1], e_tan);
        }
        case EntityKind::Spline: {
            const auto cp = store_.control_points_of(*store_.spline(h));
            const std::size_t n = cp.size();
            if (n >= 2 && distance(cp[0], cp[1]) > 1e-12 && distance(cp[n - 1], cp[n - 2]) > 1e-12) {
                return choose(cp[0], normalized(cp[0] - cp[1]), cp[n - 1], normalized(cp[n - 1] - cp[n - 2]));
            }
            break;
        }
        case EntityKind::Ellipse:
            if (ellipse::is_full(*store_.ellipse(h))) {
                return std::nullopt;
            }
            break;
        default:
            return std::nullopt;
        }
        kernel_.tessellate(store_, h, kDefaultTessTolerance, pts);
        if (pts.size() < 2) {
            return std::nullopt;
        }
        const std::size_t n = pts.size();
        return choose(pts[0], normalized(pts[0] - pts[1]), pts[n - 1], normalized(pts[n - 1] - pts[n - 2]));
    };
    EntityHandle h1;
    EntityHandle h2;
    const auto e1 = end_of(c.pick1, h1);
    const auto e2 = end_of(c.pick2, h2);
    if (!e1 || !e2) {
        report("Select lines, arcs, open polylines, splines or elliptical arcs.");
        return;
    }
    const double chord = distance(e1->first, e2->first);
    if (chord < 1e-9) {
        report("The two ends meet; there is nothing to blend.");
        return;
    }
    AddSplineCommand s;
    s.group = c.group;
    const Vec2 p0 = e1->first;
    const Vec2 p1 = e2->first;
    const Vec2 t0 = e1->second;
    const Vec2 t1 = e2->second;
    if (c.smooth) {
        const double k = chord / 5.0;
        s.degree = 5;
        s.control_points = {p0, p0 + t0 * k, p0 + t0 * (2.0 * k), p1 + t1 * (2.0 * k), p1 + t1 * k, p1};
    } else {
        const double k = chord / 3.0;
        s.degree = 3;
        s.control_points = {p0, p0 + t0 * k, p1 + t1 * k, p1};
    }
    const EntityHandle nh = create_indexed(s);
    push_create_item(c.group, nh, s);
    redo_.clear();
    geom_dirty_ = true;
    report("Blend created.");
}

void GeometryEngine::apply_boundary(const BoundaryCommand& c) {
    const auto loops = boundary_loops(c.point);
    if (!loops) {
        report("No closed boundary found round that point.");
        return;
    }
    std::size_t made = 0;
    for (std::size_t i = 0; i < loops->size() && (i == 0 || c.islands); ++i) {
        AddPolylineCommand p;
        p.points = (*loops)[i];
        if (p.points.size() > 3 && distance(p.points.front(), p.points.back()) < 1e-9) {
            p.points.pop_back();
        }
        p.closed = true;
        p.group = c.group;
        const EntityHandle nh = create_indexed(p);
        push_create_item(c.group, nh, std::move(p));
        ++made;
    }
    redo_.clear();
    geom_dirty_ = true;
    report("BOUNDARY created " + std::to_string(made) + (made == 1 ? " polyline." : " polylines."));
}

void GeometryEngine::apply_centerline(const CenterlineCommand& c) {
    const EntityHandle h1 = pick_nearest(c.pick1, c.radius);
    const EntityHandle h2 = pick_nearest(c.pick2, c.radius);
    const LineData* l1 = h1.kind == EntityKind::Line ? store_.line(h1) : nullptr;
    const LineData* l2 = h2.kind == EntityKind::Line ? store_.line(h2) : nullptr;
    if (l1 == nullptr || l2 == nullptr || h1 == h2) {
        report("Select two lines.");
        return;
    }
    Vec2 a2 = l2->a;
    Vec2 b2 = l2->b;
    if (dot(b2 - a2, l1->b - l1->a) < 0.0) {
        std::swap(a2, b2);
    }
    Vec2 s = (l1->a + a2) * 0.5;
    Vec2 e = (l1->b + b2) * 0.5;
    if (distance(s, e) < 1e-9) {
        report("Those lines leave no centre line between them.");
        return;
    }
    const Vec2 u = normalized(e - s);
    s = s - u * c.extension;
    e = e + u * c.extension;
    EntityProps p = fresh_props();
    p.set_linetype_by_layer(false);
    p.linetype = Linetype::Center;
    const AddLineCommand line{s, e, c.group, p};
    push_create_item(c.group, create_indexed(line), line);
    redo_.clear();
    geom_dirty_ = true;
    report("Center line created.");
}

void GeometryEngine::apply_layer_edit(const LayerEditCommand& c) {
    using Op = LayerEditCommand::Op;
    layer_edit_changed_ = false;
    // The names asked for, one by one, without the blanks round them.
    std::vector<std::string> asked;
    {
        std::string cur;
        for (const char ch : c.names + ",") {
            if (ch == ',') {
                const auto b = cur.find_first_not_of(" \t");
                const auto e = cur.find_last_not_of(" \t");
                if (b != std::string::npos) {
                    asked.push_back(cur.substr(b, e - b + 1));
                }
                cur.clear();
            } else {
                cur += ch;
            }
        }
    }
    const auto quoted = [this](std::uint16_t i) { return "\"" + store_.layers()[i].name + "\""; };
    const auto invalid_name = [](const std::string& n) {
        return n.empty() || n.find_first_of("<>/\\\":;?*|,=`") != std::string::npos;
    };
    // The layers the patterns match (the current layer when none were given).
    const auto matched = [&]() {
        std::vector<std::uint16_t> out;
        const std::size_t n = store_.layers().size();
        for (std::size_t i = 0; i < n; ++i) {
            const auto idx = static_cast<std::uint16_t>(i);
            bool hit = asked.empty() && idx == store_.current_layer();
            for (const std::string& pat : asked) {
                hit = hit || glob_match(pat, store_.layers()[i].name);
            }
            if (hit) {
                out.push_back(idx);
            }
        }
        return out;
    };
    const auto changed = [this]() {
        layer_edit_changed_ = true;
        geom_dirty_ = true;
        prune_selection();
    };
    switch (c.op) {
    case Op::List: {
        std::vector<std::uint16_t> which;
        const std::size_t n = store_.layers().size();
        for (std::size_t i = 0; i < n; ++i) {
            bool hit = asked.empty();
            for (const std::string& pat : asked) {
                hit = hit || glob_match(pat, store_.layers()[i].name);
            }
            if (hit) {
                which.push_back(static_cast<std::uint16_t>(i));
            }
        }
        std::string out = "Layer name  State  Color  Linetype  Lineweight";
        for (const std::uint16_t i : which) {
            const Layer& l = store_.layers()[i];
            char rgb[32];
            std::snprintf(rgb, sizeof(rgb), "%u,%u,%u", l.color.r, l.color.g, l.color.b);
            char lw[16];
            std::snprintf(lw, sizeof(lw), "%.2fmm", static_cast<double>(l.lineweight) / 100.0);
            out += "\n\"" + l.name + "\"  " + (l.on ? "On" : "Off") + (l.frozen ? " Frozen" : "") +
                   (l.locked ? " Locked" : "") + (l.plot ? "" : " No-plot") +
                   (i == store_.current_layer() ? " Current" : "") + "  " + rgb + "  " +
                   store_.linetype_name(l.linetype) + "  " + lw +
                   (l.description.empty() ? std::string() : "  " + l.description);
        }
        if (which.empty()) {
            out += "\nNo matching layers.";
        }
        report(out);
        return;
    }
    case Op::New:
    case Op::Make: {
        if (asked.empty() || (c.op == Op::Make && asked.size() != 1)) {
            report(c.op == Op::Make ? "Make takes one layer name." : "No layer names given.");
            return;
        }
        for (const std::string& name : asked) { // every name checked before any is added
            if (invalid_name(name)) {
                report("Invalid layer name: \"" + name + "\".");
                return;
            }
        }
        if (c.op == Op::Make) {
            if (const auto i = layer_named(asked.front()); i && store_.layers()[*i].frozen) {
                report("Cannot set a frozen layer current.");
                return;
            }
        }
        std::size_t made = 0;
        for (const std::string& name : asked) {
            if (!layer_named(name)) {
                Layer l;
                l.name = name;
                store_.add_layer(l);
                ++made;
            }
        }
        if (c.op == Op::Make) {
            store_.set_current_layer(*layer_named(asked.front()));
        }
        changed();
        report(c.op == Op::Make ? "Layer " + quoted(store_.current_layer()) + " is now the current layer."
                                : std::to_string(made) + (made == 1 ? " layer" : " layers") + " added.");
        return;
    }
    case Op::Set: {
        const std::optional<std::uint16_t> i = asked.size() == 1 ? layer_named(asked.front()) : std::nullopt;
        if (!i) {
            report(asked.size() == 1 ? "Cannot find layer \"" + asked.front() + "\"." : "Set takes one layer name.");
            return;
        }
        if (store_.layers()[*i].frozen) {
            report("Cannot set a frozen layer current.");
            return;
        }
        store_.set_current_layer(*i);
        changed();
        report("Layer " + quoted(*i) + " is now the current layer.");
        return;
    }
    case Op::Rename: {
        const std::optional<std::uint16_t> i = asked.size() == 1 ? layer_named(asked.front()) : std::nullopt;
        if (!i) {
            report(asked.size() == 1 ? "Cannot find layer \"" + asked.front() + "\"." : "Rename takes one layer name.");
            return;
        }
        if (*i == 0) {
            report("Layer 0 cannot be renamed.");
            return;
        }
        if (invalid_name(c.to)) {
            report("Invalid layer name: \"" + c.to + "\".");
            return;
        }
        if (const auto other = layer_named(c.to); other && *other != *i) {
            report("A layer named \"" + c.to + "\" already exists.");
            return;
        }
        Layer l = store_.layers()[*i];
        l.name = c.to;
        store_.set_layer(*i, l);
        changed();
        report("Layer renamed to " + quoted(*i) + ".");
        return;
    }
    default:
        break;
    }
    const std::vector<std::uint16_t> which = matched();
    if (which.empty()) {
        report("No matching layers.");
        return;
    }
    std::size_t n = 0;
    std::string skipped;
    for (const std::uint16_t i : which) {
        Layer l = store_.layers()[i];
        switch (c.op) {
        case Op::On:
            l.on = true;
            break;
        case Op::Off:
            l.on = false;
            break;
        case Op::Freeze:
            if (i == store_.current_layer()) {
                skipped = " Cannot freeze layer " + quoted(i) + ". It is the CURRENT layer.";
                continue;
            }
            l.frozen = true;
            break;
        case Op::Thaw:
            l.frozen = false;
            break;
        case Op::Lock:
            l.locked = true;
            break;
        case Op::Unlock:
            l.locked = false;
            break;
        case Op::Color:
            l.color = c.color;
            break;
        case Op::Ltype:
            l.linetype = c.linetype;
            break;
        case Op::LWeight:
            l.lineweight = c.lineweight;
            break;
        case Op::Plot:
            l.plot = c.plot;
            break;
        case Op::Description:
            l.description = c.description;
            break;
        case Op::Transparency:
            l.transparency = std::min<std::uint8_t>(c.transparency, 90);
            break;
        default:
            break;
        }
        store_.set_layer(i, l);
        ++n;
    }
    changed();
    report(std::to_string(n) + (n == 1 ? " layer changed." : " layers changed.") + skipped);
}

void GeometryEngine::apply_quick_dim(const QuickDimCommand& c) {
    using Mode = QuickDimCommand::Mode;
    std::vector<Vec2> pts;
    struct Round {
        Vec2 center;
        double radius;
    };
    std::vector<Round> rounds;
    for (const EntityHandle h : selection_) {
        if (!store_.is_valid(h)) {
            continue;
        }
        switch (h.kind) {
        case EntityKind::Point:
            pts.push_back(store_.point(h)->p);
            break;
        case EntityKind::Line:
            pts.push_back(store_.line(h)->a);
            pts.push_back(store_.line(h)->b);
            break;
        case EntityKind::Polyline:
            for (const Vec2& v : store_.vertices_of(*store_.polyline(h))) {
                pts.push_back(v);
            }
            break;
        case EntityKind::Arc: {
            const ArcData* a = store_.arc(h);
            pts.push_back(a->center + Vec2{std::cos(a->start_angle), std::sin(a->start_angle)} * a->radius);
            pts.push_back(a->center + Vec2{std::cos(a->end_angle), std::sin(a->end_angle)} * a->radius);
            rounds.push_back({a->center, a->radius});
            break;
        }
        case EntityKind::Circle:
            pts.push_back(store_.circle(h)->center);
            rounds.push_back({store_.circle(h)->center, store_.circle(h)->radius});
            break;
        default:
            break;
        }
    }
    // seTtings > Intersection: where the objects cross, too -- and first at that place.
    std::vector<Vec2> crossings;
    if (c.intersection_priority) {
        for (std::size_t i = 0; i < selection_.size(); ++i) {
            for (std::size_t j = i + 1; j < selection_.size(); ++j) {
                if (store_.is_valid(selection_[i]) && store_.is_valid(selection_[j])) {
                    kernel_.intersect(store_, selection_[i], selection_[j], crossings);
                }
            }
        }
        pts.insert(pts.end(), crossings.begin(), crossings.end());
    }
    // Edit: the points taken out, and those put in.
    const double take_r = c.pick_radius > 0.0 ? c.pick_radius : 1e-6;
    pts.erase(std::remove_if(pts.begin(), pts.end(),
                             [&](Vec2 p) {
                                 return std::any_of(c.removed.begin(), c.removed.end(),
                                                    [&](Vec2 r) { return distance(p, r) <= take_r; });
                             }),
              pts.end());
    pts.insert(pts.end(), c.added.begin(), c.added.end());
    const auto is_crossing = [&](Vec2 p) {
        return std::any_of(crossings.begin(), crossings.end(), [&](Vec2 q) { return distance(p, q) < 1e-9; });
    };
    const std::uint16_t style = store_.current_dimstyle();
    const DimStyle* st = store_.dimstyle(style);
    const double text_h = st != nullptr ? st->text_height : 2.5;
    const double spacing = c.spacing > 0.0 ? c.spacing : 1.5 * text_h;
    std::size_t made = 0;
    const auto add = [&](AddDimensionCommand d) {
        d.style = style;
        d.group = c.group;
        const EntityHandle nh = create_indexed(d);
        push_create_item(c.group, nh, std::move(d));
        ++made;
    };
    if (c.mode == Mode::Radius || c.mode == Mode::Diameter) {
        if (rounds.empty()) {
            report("QDIM: no circles or arcs selected.");
            return;
        }
        for (const Round& r : rounds) {
            const Vec2 v = c.at - r.center;
            const Vec2 dir = length_squared(v) > 1e-18 ? normalized(v) : Vec2{1.0, 0.0};
            AddDimensionCommand d;
            d.type = static_cast<std::uint8_t>(c.mode == Mode::Radius ? DimType::Radius : DimType::Diameter);
            d.a = r.center;
            d.b = r.center + dir * r.radius;
            d.line_pt = r.center + dir * (r.radius + 2.0 * text_h); // the text just outside, toward `at`
            add(std::move(d));
        }
    } else {
        if (pts.size() < (c.mode == Mode::Ordinate ? 1U : 2U)) {
            report("QDIM: select geometry with at least two points to dimension.");
            return;
        }
        Vec2 lo = pts.front();
        Vec2 hi = pts.front();
        for (const Vec2& p : pts) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
        }
        // Above or below the geometry: horizontal dimensions, measured along x.
        const bool horizontal = c.at.y > hi.y || c.at.y < lo.y || (c.at.x >= lo.x && c.at.x <= hi.x);
        const auto along = [&](Vec2 p) { return horizontal ? p.x : p.y; };
        const auto across = [&](Vec2 p) { return horizontal ? p.y : p.x; };
        const double out_sign = horizontal ? (c.at.y >= hi.y ? 1.0 : -1.0) : (c.at.x >= hi.x ? 1.0 : -1.0);
        // One point per position along the line: the one nearest the dimension line (an
        // intersection first, with Intersection priority).
        std::sort(pts.begin(), pts.end(), [&](Vec2 p, Vec2 q) { return along(p) < along(q); });
        std::vector<Vec2> u;
        for (const Vec2& p : pts) {
            if (!u.empty() && std::abs(along(p) - along(u.back())) < 1e-6) {
                const bool pc = is_crossing(p);
                const bool uc = is_crossing(u.back());
                if (pc != uc ? pc
                             : std::abs(across(p) - across(c.at)) < std::abs(across(u.back()) - across(c.at))) {
                    u.back() = p;
                }
                continue;
            }
            u.push_back(p);
        }
        const double aux = linear_dim_aux(horizontal ? 0.0 : kHalfPi);
        const auto line_at = [&](double offset) {
            return horizontal ? Vec2{c.at.x, c.at.y + out_sign * offset} : Vec2{c.at.x + out_sign * offset, c.at.y};
        };
        const auto linear = [&](Vec2 p, Vec2 q, double offset) {
            AddDimensionCommand d;
            d.type = static_cast<std::uint8_t>(DimType::Linear);
            d.a = p;
            d.b = q;
            d.line_pt = line_at(offset);
            d.aux = aux;
            add(std::move(d));
        };
        if (c.mode != Mode::Ordinate && u.size() < 2) {
            report("QDIM: the points are all in one place along that direction.");
            return;
        }
        switch (c.mode) {
        case Mode::Continuous:
            for (std::size_t i = 0; i + 1 < u.size(); ++i) {
                linear(u[i], u[i + 1], 0.0);
            }
            break;
        case Mode::Baseline:
            if (c.datum) {
                // datumPoint: every dimension starts there.
                std::size_t k = 0;
                for (const Vec2& p : u) {
                    if (std::abs(along(p) - along(*c.datum)) > 1e-6) {
                        linear(*c.datum, p, spacing * static_cast<double>(k++));
                    }
                }
                break;
            }
            for (std::size_t i = 1; i < u.size(); ++i) {
                linear(u.front(), u[i], spacing * static_cast<double>(i - 1));
            }
            break;
        case Mode::Staggered: {
            const std::size_t pairs = u.size() / 2;
            for (std::size_t i = 0; i < pairs; ++i) {
                linear(u[i], u[u.size() - 1 - i], spacing * static_cast<double>(pairs - 1 - i));
            }
            break;
        }
        case Mode::Ordinate:
            for (const Vec2& p : u) {
                AddDimensionCommand d;
                d.type = static_cast<std::uint8_t>(DimType::Ordinate);
                d.a = p;
                d.b = horizontal ? Vec2{p.x, c.at.y} : Vec2{c.at.x, p.y};
                d.line_pt = d.b;
                d.aux = horizontal ? 0.0 : 1.0; // the X datum along a horizontal row
                d.origin = c.datum.value_or(Vec2{}); // datumPoint: measured from there
                add(std::move(d));
            }
            break;
        default:
            break;
        }
    }
    redo_.clear();
    geom_dirty_ = true;
    report(std::to_string(made) + (made == 1 ? " dimension created." : " dimensions created."));
}

void GeometryEngine::apply_area_query(const AreaQueryCommand& c) {
    if (c.reset) {
        area_total_ = 0.0;
    }
    double area = 0.0;
    double length = 0.0;
    const char* length_word = "Perimeter";
    if (c.from_points) {
        area = c.points_area;
        length = c.points_perimeter;
    } else {
        const EntityHandle h = pick_nearest(c.at, c.pick_radius);
        if (!store_.is_valid(h)) {
            report("AREA: no object found at that point.");
            return;
        }
        // Circles have an exact closed form; everything else is measured from the SAME
        // tessellation the renderer draws, so the reported area matches what is on screen.
        if (h.kind == EntityKind::Circle) {
            const double r = store_.circle(h)->radius;
            area = kPi * r * r;
            length = kTwoPi * r;
            length_word = "Circumference";
        } else {
            std::vector<Vec2> pts;
            kernel_.tessellate(store_, h, kDefaultTessTolerance, pts);
            if (pts.size() < 2) {
                report("AREA: that object has no measurable extent.");
                return;
            }
            bool closed = distance(pts.front(), pts.back()) < 1e-9;
            if (h.kind == EntityKind::Polyline) {
                closed = closed || store_.polyline(h)->closed;
            }
            // An open object is measured as if closed by a line from its end to its
            // start (AutoCAD's rule), and its own length is reported as Length.
            area = std::abs(shoelace(pts));
            length = path_length(pts, closed);
            if (!closed) {
                length_word = "Length";
            }
        }
    }
    std::string msg = "Area = " + fmt_len(area) + ",  " + length_word + " = " + fmt_len(length);
    if (c.height > 0.0) {
        msg += "\nVolume = " + fmt_len(area * c.height);
    }
    if (c.mode != 0) {
        area_total_ += c.mode > 0 ? area : -area;
        msg += "\nTotal area = " + fmt_len(area_total_);
    }
    report(msg);
}

std::string GeometryEngine::list_geometry(EntityHandle h) const {
    std::string out;
    switch (h.kind) {
    case EntityKind::Ellipse: {
        const EllipseData* e = store_.ellipse(h);
        const double a = length(e->major);
        out += ",  center (" + fmt_len(e->center.x) + "," + fmt_len(e->center.y) + "),  major radius " +
               fmt_len(a) + ",  minor radius " + fmt_len(a * e->ratio) + ",  rotation " +
               fmt_ang(std::atan2(e->major.y, e->major.x));
        if (!ellipse::is_full(*e)) {
            out += ",  start parameter " + fmt_ang(e->start) + ",  end parameter " +
                   fmt_ang(e->end);
        }
        break;
    }
    case EntityKind::Xline: {
        const XlineData* x = store_.xline(h);
        out += std::string(x->ray ? ",  ray from (" : ",  construction line through (") +
               fmt_len(x->base.x) + "," + fmt_len(x->base.y) + "),  direction (" + fmt_len(x->dir.x) + "," +
               fmt_len(x->dir.y) + ")";
        break;
    }
    case EntityKind::Line: {
        const LineData* l = store_.line(h);
        out += ",  from (" + fmt_len(l->a.x) + "," + fmt_len(l->a.y) + ") to (" + fmt_len(l->b.x) + "," +
               fmt_len(l->b.y) + "),  length " + fmt_len(distance(l->a, l->b));
        break;
    }
    case EntityKind::Circle: {
        const CircleData* c = store_.circle(h);
        out += ",  center (" + fmt_len(c->center.x) + "," + fmt_len(c->center.y) + "),  radius " +
               fmt_len(c->radius);
        break;
    }
    case EntityKind::Arc: {
        const ArcData* a = store_.arc(h);
        out += ",  center (" + fmt_len(a->center.x) + "," + fmt_len(a->center.y) + "),  radius " +
               fmt_len(a->radius) + ",  from " + fmt_ang(a->start_angle) + " to " +
               fmt_ang(a->end_angle);
        break;
    }
    case EntityKind::Polyline: {
        const PolylineData* p = store_.polyline(h);
        out += ",  " + std::to_string(p->count) + " vertices,  " +
               (p->closed ? "closed" : "open");
        if (const auto w = store_.widths_of(*p); pline::has_width(w)) {
            if (const auto u = pline::uniform_width(w)) {
                out += ",  constant width " + fmt_len(*u);
            } else {
                out += ",  widths";
                const std::size_t nseg = p->closed ? p->count : p->count - 1;
                for (std::size_t i = 0; i < nseg && i < 8; ++i) {
                    out += " " + fmt_len(w[2 * i]) + "-" + fmt_len(w[2 * i + 1]);
                }
                if (nseg > 8) {
                    out += " ...";
                }
            }
        }
        if (p->elevation != 0.0) {
            out += ",  elevation " + fmt_len(p->elevation);
        }
        if (p->thickness != 0.0) {
            out += ",  thickness " + fmt_len(p->thickness);
        }
        break;
    }
    case EntityKind::Text: {
        const TextData* t = store_.text(h);
        out += ",  height " + fmt_len(t->height) + ",  \"" + std::string(store_.string_of(*t)) + "\"";
        break;
    }
    case EntityKind::AttDef: {
        const AttDefData* a = store_.attdef(h);
        out += ",  tag \"" + std::string(store_.string_of(a->text)) + "\",  prompt \"" +
               std::string(store_.attdef_prompt(*a)) + "\",  default \"" +
               std::string(store_.attdef_default(*a)) + "\"";
        if ((a->flags & kAttInvisible) != 0) {
            out += ",  invisible";
        }
        if ((a->flags & kAttConstant) != 0) {
            out += ",  constant";
        }
        if ((a->flags & kAttVerify) != 0) {
            out += ",  verify";
        }
        if ((a->flags & kAttPreset) != 0) {
            out += ",  preset";
        }
        break;
    }
    case EntityKind::Dimension: {
        const DimData* d = store_.dimension(h);
        // Report the MEASURED value -- the whole point of the entity is that this is
        // computed from the def points and cannot have been authored.
        out += ",  measures " + fmt_len(dim_measure(*d));
        if (!store_.dim_override(*d).empty()) {
            out += ",  text override \"" + std::string(store_.dim_override(*d)) + "\"";
        }
        break;
    }
    case EntityKind::Table: {
        const TableData* t = store_.table(h);
        out += ",  " + std::to_string(t->rows) + " rows x " + std::to_string(t->cols) +
               " columns";
        break;
    }
    case EntityKind::MLine: {
        const MLineData* m = store_.mline(h);
        const MLineStyle* st = store_.mline_style(m->style);
        static constexpr const char* kJust[] = {"Top", "Zero", "Bottom"};
        out += ",  style " + (st != nullptr ? st->name : std::string("?")) + ",  scale " + fmt_len(m->scale) +
               ",  justification " + kJust[std::min<std::size_t>(m->justification, 2)] + ",  " +
               std::to_string(m->vertices.size()) + " vertices" + (m->closed ? ",  closed" : "");
        break;
    }
    case EntityKind::Viewport: {
        const ViewportData* v = store_.viewport(h);
        out += ",  " + fmt_len(v->width) + " x " + fmt_len(v->height) + " mm at (" +
               fmt_len(v->center.x) + ", " + fmt_len(v->center.y) + "),  view centre (" +
               fmt_len(v->view_center.x) + ", " + fmt_len(v->view_center.y) + "),  scale " +
               fmt_len(v->scale) + " mm/unit" + (v->on ? "" : ",  off");
        if (!v->frozen_layers.empty()) {
            out += ",  frozen here:";
            for (const std::uint16_t li : v->frozen_layers) {
                const Layer* l = store_.layer(li);
                out += std::string(" ") + (l != nullptr ? l->name : std::string("?"));
            }
        }
        break;
    }
    default:
        break;
    }
    return out;
}

std::string GeometryEngine::list_block(EntityHandle h) const {
    // AutoCAD's LIST block: the kind and layer, the space, the handle, the properties,
    // then the geometry one item per line, and the area and perimeter of a closed shape.
    const EntityProps* pr = store_.props(h);
    const std::string layer =
        pr != nullptr && pr->layer < store_.layers().size() ? store_.layers()[pr->layer].name : "?";
    std::string kind = store_.is_wipeout(h) ? "Wipeout" : kind_name(h.kind);
    for (char& ch : kind) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    std::string out = "                  " + kind + "      Layer: \"" + layer + "\"";
    std::string space = "Model space";
    if (pr != nullptr && pr->space() != 0) {
        space = "Paper space";
        for (const Layout& l : store_.layouts()) {
            if (l.id == pr->space()) {
                space += " (" + l.name + ")";
            }
        }
    }
    out += "\n                            Space: " + space;
    char handle[32];
    std::snprintf(handle, sizeof(handle), "%x%x", static_cast<unsigned>(h.kind), static_cast<unsigned>(h.index));
    out += "\n                            Handle = " + std::string(handle);
    if (pr != nullptr) {
        const std::string color = pr->color_by_layer() ? "BYLAYER"
                                                       : std::to_string(pr->color.r) + "," + std::to_string(pr->color.g) + "," +
                                                             std::to_string(pr->color.b);
        const std::string ltype = pr->linetype_by_layer() ? std::string("BYLAYER") : store_.linetype_name(pr->linetype);
        char lw[32];
        std::snprintf(lw, sizeof(lw), "%.2f mm", pr->lineweight / 100.0);
        out += "\n                            Color: " + color + "    Linetype: " + ltype +
               "    Lineweight: " + (pr->lineweight_by_layer() ? std::string("BYLAYER") : std::string(lw));
        if (std::abs(store_.celtscale(h) - 1.0) > 1e-12) {
            out += "    Linetype scale: " + fmt_len(store_.celtscale(h));
        }
        if (pr->hidden()) {
            out += "    (hidden)";
        }
    }
    // The geometry, one item per line.
    const std::string geom = list_geometry(h);
    std::size_t pos = 0;
    while (pos < geom.size()) {
        const std::size_t next = geom.find(",  ", pos);
        const std::string item = geom.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
        if (!item.empty()) {
            out += "\n             " + item;
        }
        if (next == std::string::npos) {
            break;
        }
        pos = next + 3;
    }
    // Area and perimeter of what encloses something.
    if (h.kind == EntityKind::Circle) {
        const double r = store_.circle(h)->radius;
        out += "\n             area " + fmt_len(kPi * r * r) + ",  circumference " + fmt_len(kTwoPi * r);
    } else if (h.kind == EntityKind::Polyline || h.kind == EntityKind::Ellipse || h.kind == EntityKind::Spline ||
               h.kind == EntityKind::Hatch) {
        std::vector<Vec2> pts;
        kernel_.tessellate(store_, h, kDefaultTessTolerance, pts);
        if (pts.size() >= 2) {
            bool closed = distance(pts.front(), pts.back()) < 1e-9;
            if (h.kind == EntityKind::Polyline) {
                closed = closed || store_.polyline(h)->closed;
            }
            if (closed) {
                out += "\n             area " + fmt_len(std::abs(shoelace(pts))) + ",  perimeter " + fmt_len(path_length(pts, true));
            } else {
                out += "\n             length " + fmt_len(path_length(pts, false));
            }
        }
    } else if (h.kind == EntityKind::Line) {
        const LineData* l = store_.line(h);
        const Vec2 d = l->b - l->a;
        out += "\n             Length = " + fmt_len(length(d)) + ",  Angle in XY Plane = " + fmt_ang(std::atan2(d.y, d.x)) +
               "\n             Delta X = " + fmt_len(d.x) + ",  Delta Y = " + fmt_len(d.y) + ",  Delta Z = " + fmt_len(0.0);
    } else if (h.kind == EntityKind::Arc) {
        const ArcData* a = store_.arc(h);
        std::vector<Vec2> pts;
        kernel_.tessellate(store_, h, kDefaultTessTolerance, pts);
        out += "\n             length " + fmt_len(path_length(pts, false)) + ",  included angle " +
               fmt_ang(std::fmod(a->end_angle - a->start_angle + kTwoPi * 2.0, kTwoPi));
    }
    return out;
}

void GeometryEngine::apply_list_query(const ListQueryCommand& c) {
    std::vector<EntityHandle> targets;
    if (c.everything) {
        targets = all_live();
    } else if (c.selection) {
        prune_selection();
        targets = selection_;
    } else if (const EntityHandle h = pick_nearest(c.at, c.pick_radius); store_.is_valid(h)) {
        targets.push_back(h);
    }
    if (targets.empty()) {
        report(c.everything ? "DBLIST: the drawing is empty."
               : c.selection ? "LIST: nothing selected."
                             : "LIST: no object found at that point.");
        return;
    }
    std::string out;
    for (const EntityHandle h : targets) {
        if (!out.empty()) {
            out += "\n";
        }
        out += list_block(h);
    }
    report(out);
}

void GeometryEngine::apply_measure_query(const MeasureQueryCommand& c) {
    const EntityHandle h = pick_nearest(c.at, c.pick_radius);
    if (!store_.is_valid(h)) {
        report("MEASUREGEOM: no object found at that point.");
        return;
    }
    if (c.what == 0) {
        if (h.kind == EntityKind::Circle) {
            const double r = store_.circle(h)->radius;
            report("Radius = " + fmt_len(r) + "\nDiameter = " + fmt_len(2.0 * r));
        } else if (h.kind == EntityKind::Arc) {
            const double r = store_.arc(h)->radius;
            report("Radius = " + fmt_len(r) + "\nDiameter = " + fmt_len(2.0 * r));
        } else {
            report("Select an arc or circle.");
        }
        return;
    }
    if (c.what == 1) {
        if (h.kind == EntityKind::Arc) {
            const ArcData* a = store_.arc(h);
            report("Angle = " + fmt_ang(std::fmod(a->end_angle - a->start_angle + kTwoPi * 2.0, kTwoPi)));
            return;
        }
        if (h.kind != EntityKind::Line) {
            report("Select a line, arc, circle, or polyline segment.");
            return;
        }
        const EntityHandle h2 = pick_nearest(c.at2, c.pick_radius);
        if (!store_.is_valid(h2) || h2.kind != EntityKind::Line) {
            report("Select a second line.");
            return;
        }
        const LineData* l1 = store_.line(h);
        const LineData* l2 = store_.line(h2);
        const Vec2 d1 = l1->b - l1->a;
        const Vec2 d2 = l2->b - l2->a;
        const double len = length(d1) * length(d2);
        if (len < 1e-12) {
            report("The lines have no length.");
            return;
        }
        const double cosang = std::clamp((d1.x * d2.x + d1.y * d2.y) / len, -1.0, 1.0);
        report("Angle = " + fmt_ang(std::acos(cosang)));
        return;
    }
    // Quick: the object's own measurements.
    std::string out;
    switch (h.kind) {
    case EntityKind::Line: {
        const LineData* l = store_.line(h);
        const Vec2 d = l->b - l->a;
        out = "Length = " + fmt_len(length(d)) + ",  Angle = " + fmt_ang(std::atan2(d.y, d.x));
        break;
    }
    case EntityKind::Circle: {
        const double r = store_.circle(h)->radius;
        out = "Radius = " + fmt_len(r) + ",  Diameter = " + fmt_len(2.0 * r) + ",  Area = " + fmt_len(kPi * r * r) +
              ",  Circumference = " + fmt_len(kTwoPi * r);
        break;
    }
    case EntityKind::Arc: {
        const ArcData* a = store_.arc(h);
        std::vector<Vec2> pts;
        kernel_.tessellate(store_, h, kDefaultTessTolerance, pts);
        out = "Radius = " + fmt_len(a->radius) + ",  Length = " + fmt_len(path_length(pts, false)) + ",  Angle = " +
              fmt_ang(std::fmod(a->end_angle - a->start_angle + kTwoPi * 2.0, kTwoPi));
        break;
    }
    default: {
        std::vector<Vec2> pts;
        kernel_.tessellate(store_, h, kDefaultTessTolerance, pts);
        if (pts.size() < 2) {
            out = std::string(kind_name(h.kind)) + ": nothing to measure.";
            break;
        }
        bool closed = distance(pts.front(), pts.back()) < 1e-9;
        if (h.kind == EntityKind::Polyline) {
            closed = closed || store_.polyline(h)->closed;
        }
        out = closed ? "Area = " + fmt_len(std::abs(shoelace(pts))) + ",  Perimeter = " + fmt_len(path_length(pts, true))
                     : "Length = " + fmt_len(path_length(pts, false));
        break;
    }
    }
    report(out);
}

void GeometryEngine::apply_massprop() {
    // The area properties of every closed shape selected (circles, closed polylines,
    // ellipses, closed splines): AutoCAD's MASSPROP block for regions, from the polygon
    // integrals over the same tessellation the renderer draws.
    prune_selection();
    double A = 0.0;
    double per = 0.0;
    double Mx = 0.0;  // first moments
    double My = 0.0;
    double Ixx = 0.0; // second moments about the origin
    double Iyy = 0.0;
    double Ixy = 0.0;
    Vec2 lo{1e300, 1e300};
    Vec2 hi{-1e300, -1e300};
    int shapes = 0;
    std::vector<Vec2> pts;
    for (const EntityHandle h : selection_) {
        pts.clear();
        kernel_.tessellate(store_, h, kDefaultTessTolerance * 0.25, pts);
        if (pts.size() < 3) {
            continue;
        }
        bool closed = distance(pts.front(), pts.back()) < 1e-9 || h.kind == EntityKind::Circle;
        if (h.kind == EntityKind::Polyline) {
            closed = closed || store_.polyline(h)->closed;
        }
        if (!closed) {
            continue;
        }
        if (distance(pts.front(), pts.back()) < 1e-9) {
            pts.pop_back();
        }
        double a = 0.0;
        double mx = 0.0;
        double my = 0.0;
        double ixx = 0.0;
        double iyy = 0.0;
        double ixy = 0.0;
        for (std::size_t k = 0; k < pts.size(); ++k) {
            const Vec2 p = pts[k];
            const Vec2 q = pts[(k + 1) % pts.size()];
            const double cross = p.x * q.y - q.x * p.y;
            a += cross;
            mx += (p.x + q.x) * cross;
            my += (p.y + q.y) * cross;
            ixx += (p.y * p.y + p.y * q.y + q.y * q.y) * cross;
            iyy += (p.x * p.x + p.x * q.x + q.x * q.x) * cross;
            ixy += (p.x * q.y + 2.0 * p.x * p.y + 2.0 * q.x * q.y + q.x * p.y) * cross;
            lo.x = std::min(lo.x, p.x);
            lo.y = std::min(lo.y, p.y);
            hi.x = std::max(hi.x, p.x);
            hi.y = std::max(hi.y, p.y);
        }
        const double sign = a < 0.0 ? -1.0 : 1.0; // orientation-free
        A += sign * a / 2.0;
        Mx += sign * mx / 6.0;
        My += sign * my / 6.0;
        Ixx += sign * ixx / 12.0;
        Iyy += sign * iyy / 12.0;
        Ixy += sign * ixy / 24.0;
        per += path_length(pts, true);
        ++shapes;
    }
    if (shapes == 0 || A < 1e-12) {
        report("MASSPROP: select closed objects (circles, closed polylines, ellipses or closed splines).");
        return;
    }
    const double cx = Mx / A;
    const double cy = My / A;
    const double Ixx_c = Ixx - A * cy * cy;
    const double Iyy_c = Iyy - A * cx * cx;
    const double Ixy_c = Ixy - A * cx * cy;
    const double avg = (Ixx_c + Iyy_c) / 2.0;
    const double diff = (Ixx_c - Iyy_c) / 2.0;
    const double rad = std::sqrt(diff * diff + Ixy_c * Ixy_c);
    const double I1 = avg + rad;
    const double I2 = avg - rad;
    const double theta = 0.5 * std::atan2(-2.0 * Ixy_c, Ixx_c - Iyy_c);
    const auto f = [this](double v) { return fmt_len(v); };
    std::string out = "----------------   REGIONS   ----------------";
    out += "\nArea:                    " + f(A);
    out += "\nPerimeter:               " + f(per);
    out += "\nBounding box:         X: " + f(lo.x) + "  --  " + f(hi.x);
    out += "\n                      Y: " + f(lo.y) + "  --  " + f(hi.y);
    out += "\nCentroid:             X: " + f(cx);
    out += "\n                      Y: " + f(cy);
    out += "\nMoments of inertia:   X: " + f(Ixx);
    out += "\n                      Y: " + f(Iyy);
    out += "\nProduct of inertia:  XY: " + f(Ixy);
    out += "\nRadii of gyration:    X: " + f(std::sqrt(Ixx / A));
    out += "\n                      Y: " + f(std::sqrt(Iyy / A));
    out += "\nPrincipal moments and X-Y directions about centroid:";
    out += "\n                      I: " + f(I1) + " along [" + f(std::cos(theta)) + " " + f(std::sin(theta)) + "]";
    out += "\n                      J: " + f(I2) + " along [" + f(-std::sin(theta)) + " " + f(std::cos(theta)) + "]";
    report(out);
}

namespace {
std::string local_time_text(std::int64_t epoch) {
    if (epoch <= 0) {
        return "unknown";
    }
    const std::time_t t = static_cast<std::time_t>(epoch);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    char buf[96];
    std::strftime(buf, sizeof(buf), "%A, %B %d, %Y %I:%M:%S %p", &tmv);
    return buf;
}
std::string duration_text(double seconds) {
    const auto total = static_cast<long long>(std::max(0.0, seconds));
    const long long days = total / 86400;
    const long long h = (total % 86400) / 3600;
    const long long m = (total % 3600) / 60;
    const long long sec = total % 60;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%lld days %02lld:%02lld:%02lld", days, h, m, sec);
    return buf;
}
std::int64_t now_epoch() {
    return static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}
} // namespace

void GeometryEngine::tick_edit_time() {
    const auto now = std::chrono::steady_clock::now();
    DrawingTimes t = store_.times();
    t.edit_seconds += std::chrono::duration<double>(now - activated_at_).count();
    if (t.created == 0) {
        t.created = now_epoch();
    }
    store_.set_times(t);
    activated_at_ = now;
}

DrawingTimes GeometryEngine::current_times() const {
    DrawingTimes t = store_.times();
    t.edit_seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - activated_at_).count();
    if (t.created == 0) {
        t.created = now_epoch();
    }
    return t;
}

void GeometryEngine::apply_time(std::uint8_t op) {
    tick_edit_time();
    const auto now = std::chrono::steady_clock::now();
    const double timer = timer_base_ + (timer_on_ ? std::chrono::duration<double>(now - timer_started_at_).count() : 0.0);
    if (op == 1) {
        if (!timer_on_) {
            timer_on_ = true;
            timer_started_at_ = now;
        }
    } else if (op == 2) {
        if (timer_on_) {
            timer_base_ = timer;
            timer_on_ = false;
        }
    } else if (op == 3) {
        timer_base_ = 0.0;
        timer_started_at_ = now;
    }
    const double shown = op == 3 ? 0.0 : (op == 2 ? timer_base_ : timer);
    const DrawingTimes t = store_.times();
    std::string out = "Current time:             " + local_time_text(now_epoch());
    out += "\nTimes for this drawing:";
    out += "\n  Created:                " + local_time_text(t.created);
    out += "\n  Last updated:           " + (t.updated > 0 ? local_time_text(t.updated) : std::string("never saved"));
    out += "\n  Total editing time:     " + duration_text(t.edit_seconds);
    out += std::string("\n  Elapsed timer (") + (timer_on_ ? "on" : "off") + "):     " + duration_text(shown);
    out += "\n  Next automatic save in: <no automatic save>";
    report(out);
}

void GeometryEngine::apply_status(const std::string& modes) {
    const std::string name = active_idx_ < doc_metas_.size() ? doc_metas_[active_idx_].name : "Drawing";
    std::string out = std::to_string(store_.live_count()) + " objects in " + name;
    Vec2 lo{1e300, 1e300};
    Vec2 hi{-1e300, -1e300};
    bool any = false;
    for (const EntityHandle h : all_live()) {
        Vec2 a;
        Vec2 b;
        const EntityProps* p = store_.props(h);
        if (p == nullptr || p->space() != store_.active_space()) {
            continue;
        }
        if (entity_aabb(store_, h, a, b)) {
            lo.x = std::min(lo.x, a.x);
            lo.y = std::min(lo.y, a.y);
            hi.x = std::max(hi.x, b.x);
            hi.y = std::max(hi.y, b.y);
            any = true;
        }
    }
    const bool paper = store_.active_space() != 0;
    out += std::string("\n") + (paper ? "Paper" : "Model") + " space limits are    not set";
    if (any) {
        out += std::string("\n") + (paper ? "Paper" : "Model") + " space uses          X: " + fmt_len(lo.x) + "  Y: " + fmt_len(lo.y);
        out += "\n                          X: " + fmt_len(hi.x) + "  Y: " + fmt_len(hi.y);
    } else {
        out += std::string("\n") + (paper ? "Paper" : "Model") + " space uses          nothing yet";
    }
    out += "\nInsertion base is         X: " + fmt_len(0.0) + "  Y: " + fmt_len(0.0) + "  Z: " + fmt_len(0.0);
    if (!modes.empty()) {
        out += "\n" + modes;
    }
    std::string space = "Model space";
    if (paper) {
        space = "Paper space";
        for (const Layout& l : store_.layouts()) {
            if (l.id == store_.active_space()) {
                space += " (" + l.name + ")";
            }
        }
    }
    out += "\nCurrent space:            " + space;
    const Layer* cur = store_.layer(store_.current_layer());
    out += "\nCurrent layer:            \"" + (cur != nullptr ? cur->name : std::string("0")) + "\"";
    const EntityProps& cp = current_props_;
    out += "\nCurrent color:            " + (cp.color_by_layer() ? std::string("BYLAYER") : std::to_string(cp.color.r) + "," + std::to_string(cp.color.g) + "," + std::to_string(cp.color.b));
    out += "\nCurrent linetype:         " + (cp.linetype_by_layer() ? std::string("BYLAYER") : store_.linetype_name(cp.linetype));
    char lw[32];
    std::snprintf(lw, sizeof(lw), "%.2f mm", cp.lineweight / 100.0);
    out += "\nCurrent lineweight:       " + (cp.lineweight_by_layer() ? std::string("BYLAYER") : std::string(lw));
    out += "\nCurrent linetype scale:   " + fmt_len(store_.ltscale()) + "  (objects: " + fmt_len(current_celtscale_) + ")";
    out += "\nCurrent elevation:        " + fmt_len(0.0) + "  thickness:  " + fmt_len(0.0);
    out += "\nUnits:                    " + std::string(units::linear_name(store_.units().linear)) + ", " +
           units::angular_name(store_.units().angular) + ", insertion " + units::insunits_name(store_.units().insunits);
    out += std::string("\nDrawing changed since last save: ") + (dirty_ ? "yes" : "no");
    report(out);
}

std::vector<GeometryEngine::StretchEdit> GeometryEngine::stretched_commands(Vec2 delta) const {
    std::vector<StretchEdit> out;
    // The recorded crossing windows describe THIS selection only. If anything replaced
    // the selection since (an edit, a paste, a new document) they are meaningless, and
    // every selected object falls back to moving whole -- which is exactly what AutoCAD
    // does for objects that were not selected by a crossing window.
    const bool windows_valid =
        (!stretch_windows_.empty() || !stretch_polygons_.empty()) && stretch_windows_sel_ == selection_;
    // "Crossed by a recorded window" does not depend on the drag, so it is classified
    // once per (selection, windows, edit state) and reused for every preview frame.
    if (!(stretch_class_valid_ && stretch_class_serial_ == edit_serial_ &&
          stretch_class_handles_ == selection_ && stretch_class_windows_ == stretch_windows_ &&
          stretch_class_polygons_ == stretch_polygons_)) {
        stretch_class_crossed_.assign(selection_.size(), false);
        if (windows_valid) {
            for (std::size_t i = 0; i < selection_.size(); ++i) {
                const EntityHandle h = selection_[i];
                if (!store_.is_valid(h)) {
                    continue;
                }
                for (const auto& w : stretch_windows_) {
                    if (entity_hits_rect(h, w.first, w.second, /*crossing=*/true)) {
                        stretch_class_crossed_[i] = true;
                        break;
                    }
                }
                for (const auto& poly : stretch_polygons_) {
                    if (!stretch_class_crossed_[i] && entity_hits_polygon(h, poly, /*crossing=*/true)) {
                        stretch_class_crossed_[i] = true;
                    }
                }
            }
        }
        stretch_class_handles_ = selection_;
        stretch_class_windows_ = stretch_windows_;
        stretch_class_polygons_ = stretch_polygons_;
        stretch_class_serial_ = edit_serial_;
        stretch_class_valid_ = true;
    }
    for (std::size_t i = 0; i < selection_.size(); ++i) {
        const EntityHandle h = selection_[i];
        if (!store_.is_valid(h) || !selectable(h)) {
            continue;
        }
        const bool crossed = stretch_class_crossed_[i];
        Command edited = capture_entity(h);
        bool changed = false;
        if (crossed) {
            // Partly enclosed: only the caught vertices move. A line that merely passes
            // through the window with both ends outside is crossed but unchanged, and
            // AutoCAD leaves it alone too -- `changed` stays false and it is skipped.
            changed = stretch_cmd(edited, delta, stretch_windows_, stretch_polygons_);
        } else {
            translate_cmd(edited, delta); // enclosed or picked: moved whole
            changed = true;
        }
        if (changed) {
            out.push_back(StretchEdit{h, std::move(edited)});
        }
    }
    return out;
}

void GeometryEngine::apply_circle_tangent(const AddCircleTangentCommand& c) {
    // Each pick names an object; its tangency constraint is the line or circle it lies
    // on (an arc counts as its circle, a polyline the segment nearest the pick).
    std::vector<TangentObject> objs;
    for (const Vec2 pick : c.picks) {
        const EntityHandle h = pick_nearest(pick, c.pick_radius);
        if (h.is_null()) {
            report("No object at the pick point. Circle does not exist.");
            return;
        }
        if (const LineData* l = store_.line(h); l != nullptr) {
            objs.push_back(TangentObject::line(l->a, l->b));
        } else if (const CircleData* ci = store_.circle(h); ci != nullptr) {
            objs.push_back(TangentObject::circle(ci->center, ci->radius));
        } else if (const ArcData* ar = store_.arc(h); ar != nullptr) {
            objs.push_back(TangentObject::circle(ar->center, ar->radius));
        } else if (const XlineData* x = store_.xline(h); x != nullptr) {
            objs.push_back(TangentObject::line(x->base, x->base + x->dir));
        } else if (const PolylineData* pl = store_.polyline(h); pl != nullptr && pl->count >= 2) {
            const std::span<const Vec2> pts = store_.vertices_of(*pl);
            const std::span<const double> bulges = store_.bulges_of(*pl);
            const std::size_t segs = pl->closed ? pts.size() : pts.size() - 1;
            std::size_t best = 0;
            double best_d2 = std::numeric_limits<double>::infinity();
            for (std::size_t i = 0; i < segs; ++i) {
                const Vec2 a = pts[i];
                const Vec2 b = pts[(i + 1) % pts.size()];
                const Vec2 d = b - a;
                const double l2 = length_squared(d);
                const double t = l2 > 1e-24 ? std::clamp(dot(pick - a, d) / l2, 0.0, 1.0) : 0.0;
                const double d2 = length_squared(a + d * t - pick);
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best = i;
                }
            }
            const Vec2 a = pts[best];
            const Vec2 b = pts[(best + 1) % pts.size()];
            const double bulge = best < bulges.size() ? bulges[best] : 0.0;
            if (std::abs(bulge) > 1e-12) {
                const BulgeArc arc = arc_from_bulge(a, b, bulge);
                objs.push_back(TangentObject::circle(arc.center, arc.radius));
            } else {
                objs.push_back(TangentObject::line(a, b));
            }
        } else {
            report("The object must be a line, circle, arc, construction line or polyline. Circle does not exist.");
            return;
        }
    }
    std::optional<TangentCircle> result;
    if (objs.size() == 3) {
        result = circle_tan_tan_tan(objs[0], c.picks[0], objs[1], c.picks[1], objs[2], c.picks[2]);
    } else if (objs.size() == 2) {
        result = circle_tan_tan_radius(objs[0], c.picks[0], objs[1], c.picks[1], c.radius);
    }
    if (!result) {
        report("Circle does not exist.");
        return;
    }
    const AddCircleCommand add{result->center, result->radius, c.group};
    const Command cmd = add;
    const EntityHandle h = create_indexed(cmd);
    push_create_item(c.group, h, cmd);
    redo_.clear();
    geom_dirty_ = true;
    report("Circle: radius " + units::format_length(result->radius, store_.units())); // as the other methods say it
}

void GeometryEngine::apply_stretch(Vec2 delta, std::uint64_t group) {
    stretch_preview_active_ = false; // the rubber band ends with the commit
    prune_selection();
    if (selection_.empty()) {
        report("Nothing selected to stretch.");
        return;
    }
    const std::vector<StretchEdit> edits = stretched_commands(delta);
    if (edits.empty()) {
        report("Nothing to stretch: no vertex of the selection lies inside the crossing window.");
        return;
    }
    std::vector<EntityHandle> result;
    for (const StretchEdit& e : edits) {
        const Command original = capture_entity(e.handle);
        remove_indexed(e.handle);
        push_erase_item(group, e.handle, original);
        const EntityHandle nh = create_indexed(e.edited);
        push_create_item(group, nh, e.edited);
        result.push_back(nh);
    }
    selection_ = result;
    forget_stretch_windows(); // the caught vertices have moved out from under the windows
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Stretched " + std::to_string(edits.size()) +
           (edits.size() == 1 ? " object." : " objects."));
}

void GeometryEngine::publish_image_defs(RenderSnapshot& buf) {
    // Image definitions for the renderer's texture cache: embedded payloads by shared
    // pointer (re-made when the version changes), external ones by relative path.
    buf.image_defs.clear();
    const std::vector<ImageDef>& idefs = store_.image_defs();
    if (image_bytes_cache_.size() < idefs.size()) {
        image_bytes_cache_.resize(idefs.size());
    }
    for (std::size_t i = 0; i < idefs.size(); ++i) {
        const ImageDef& d = idefs[i];
        ImageDefView v;
        v.source = d.source;
        v.version = d.version;
        if (!d.bytes.empty()) {
            ImageBytesSlot& slot = image_bytes_cache_[i];
            if (!slot.ptr || slot.version != d.version) {
                slot.ptr = std::make_shared<const std::vector<std::uint8_t>>(d.bytes);
                slot.version = d.version;
            }
            v.bytes = slot.ptr;
        }
        buf.image_defs.push_back(std::move(v));
    }
    buf.image_dir = active_folder();
}

double GeometryEngine::paste_factor() const {
    return units::insunits_factor(clipboard_.src_insunits, store_.units().insunits);
}

void GeometryEngine::fill_store_from_clipboard(GeometryStore& out, Vec2 offset, double factor, Vec2 about) const {
    out.clear();
    out.set_font_engine(store_.font_engine());
    out.set_image_decoder(store_.image_decoder());
    out.set_layer_table(clipboard_.src_layers, 0);
    out.set_dimstyle_table(clipboard_.src_dimstyles);
    for (const BlockDef& b : clipboard_.src_blocks) {
        out.add_block(b);
    }
    for (const std::string& f : clipboard_.src_fonts) {
        out.add_font(f);
    }
    out.set_image_def_table(clipboard_.src_image_defs);
    out.set_linetypes(clipboard_.src_linetypes);
    for (Command cmd : clipboard_.items) {
        translate_cmd(cmd, offset);
        if (factor != 1.0) {
            scale_cmd(cmd, about, factor);
        }
        add_command_to_store(out, cmd, EntityProps{});
    }
}

void GeometryEngine::apply_copy_clipboard(std::optional<Vec2> base) {
    if (selection_.empty()) {
        report("Nothing selected to copy.");
        return;
    }
    Clipboard cb;
    // Snapshot the source document's named tables so paste can remap by name even after
    // the source document is switched away or closed.
    cb.src_layers.assign(store_.layers().begin(), store_.layers().end());
    cb.src_dimstyles.assign(store_.dimstyles().begin(), store_.dimstyles().end());
    cb.src_blocks.assign(store_.blocks().begin(), store_.blocks().end());
    cb.src_fonts.assign(store_.fonts().begin(), store_.fonts().end());
    cb.src_image_defs.assign(store_.image_defs().begin(), store_.image_defs().end());
    cb.src_linetypes = store_.linetypes();
    Vec2 lo{std::numeric_limits<double>::max(), std::numeric_limits<double>::max()};
    Vec2 hi{std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest()};
    bool any_bounds = false;
    for (const EntityHandle h : selection_) {
        if (!store_.is_valid(h)) {
            continue;
        }
        cb.items.push_back(capture_entity(h));
        Vec2 a;
        Vec2 b;
        if (entity_aabb(store_, h, a, b)) {
            lo = {std::min(lo.x, a.x), std::min(lo.y, a.y)};
            hi = {std::max(hi.x, b.x), std::max(hi.y, b.y)};
            any_bounds = true;
        }
    }
    if (cb.items.empty()) {
        report("Nothing selected to copy.");
        return;
    }
    cb.base = base ? *base : (any_bounds ? lo : Vec2{0.0, 0.0});
    cb.has = true;
    cb.src_insunits = store_.units().insunits;
    clipboard_ = std::move(cb);
    report(std::to_string(clipboard_.items.size()) + " copied to clipboard.");
    if (clipboard_listener_) {
        // The system clipboard's two faces: the objects themselves (a native drawing of
        // them alone) and their drawing, for a picture.
        static std::uint64_t serial = 0;
        GeometryStore scratch;
        fill_store_from_clipboard(scratch, Vec2{});
        ClipboardExport out;
        out.serial = ++serial;
        io::Document clip_doc = io::document_from_store(scratch);
        clip_doc.display_units = store_.units(); // so another window scales it to its own units
        out.native_text = io::serialize_native(clip_doc);
        // Curves fine enough for the picture (its longer side 1600 pixels).
        const double extent = any_bounds ? std::max(hi.x - lo.x, hi.y - lo.y) : 0.0;
        const double tol = extent > 0.0 ? std::min(tess_tolerance_, extent / 4000.0) : tess_tolerance_;
        build_render_snapshot(scratch, kernel_, out.drawing, tol, store_.ltscale());
        publish_image_defs(out.drawing); // the copied objects name them by the same numbers
        out.lo = any_bounds ? lo : Vec2{};
        out.hi = any_bounds ? hi : Vec2{};
        out.base = clipboard_.base;
        out.count = clipboard_.items.size();
        clipboard_listener_(out);
    }
}

void GeometryEngine::apply_cut_clipboard(std::uint64_t group, std::optional<Vec2> base) {
    apply_copy_clipboard(base);
    if (!clipboard_.has) {
        return; // nothing to cut
    }
    const std::vector<EntityHandle> sel = selection_;
    std::size_t erased = 0;
    for (const EntityHandle h : sel) {
        if (!store_.is_valid(h)) {
            continue;
        }
        const Command original = capture_entity(h);
        remove_indexed(h);
        push_erase_item(group, h, original);
        ++erased;
    }
    selection_.clear();
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(std::to_string(erased) + " cut to clipboard.");
}

void GeometryEngine::apply_paste_clipboard(Vec2 at, std::uint64_t group, bool at_cursor) {
    if (!clipboard_.has || clipboard_.items.empty()) {
        report("Clipboard is empty.");
        return;
    }
    // Paste-at-cursor lands the clip's reference point at `at`; otherwise keep the
    // original world coordinates (tab-to-tab drag).
    const Vec2 offset = at_cursor ? (at - clipboard_.base) : Vec2{0.0, 0.0};
    // From a drawing in other units: scaled into this one's, about the point it lands on.
    const double factor = paste_factor();
    const Vec2 about = at_cursor ? at : clipboard_.base;
    // Resolve a source table index -> a target index BY NAME (creating if missing), the
    // same get-or-add pattern DXF import uses. Memoised per paste.
    std::unordered_map<std::uint16_t, std::uint16_t> layer_map;
    std::unordered_map<std::uint16_t, std::uint16_t> dim_map;
    std::unordered_map<std::uint16_t, std::uint16_t> block_map;
    // A loaded linetype by its name: the one this drawing has loaded by that name, else it is
    // loaded here too. The built-in four are the same everywhere.
    const auto ensure_linetype = [&](Linetype lt) -> Linetype {
        const auto v = static_cast<std::size_t>(lt);
        if (v < kFirstLoadedLinetype) {
            return lt;
        }
        if (v - kFirstLoadedLinetype >= clipboard_.src_linetypes.size()) {
            return Linetype::Continuous;
        }
        const LinetypeDef& def = clipboard_.src_linetypes[v - kFirstLoadedLinetype];
        const auto lower = [](std::string s) {
            for (char& ch : s) {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            return s;
        };
        const std::vector<LinetypeDef>& mine = store_.linetypes();
        for (std::size_t k = 0; k < mine.size(); ++k) {
            if (lower(mine[k].name) == lower(def.name)) {
                return static_cast<Linetype>(kFirstLoadedLinetype + k);
            }
        }
        return store_.add_linetype(def).value_or(Linetype::Continuous);
    };
    const auto ensure_layer = [&](std::uint16_t i) -> std::uint16_t {
        const auto it = layer_map.find(i);
        if (it != layer_map.end()) {
            return it->second;
        }
        std::uint16_t out = 0;
        if (i < clipboard_.src_layers.size()) {
            Layer l = clipboard_.src_layers[i];
            l.linetype = ensure_linetype(l.linetype);
            out = store_.add_layer(l);
        }
        layer_map[i] = out;
        return out;
    };
    const auto ensure_dim = [&](std::uint16_t i) -> std::uint16_t {
        const auto it = dim_map.find(i);
        if (it != dim_map.end()) {
            return it->second;
        }
        const std::uint16_t out = i < clipboard_.src_dimstyles.size()
                                      ? store_.add_dimstyle(clipboard_.src_dimstyles[i])
                                      : 0;
        dim_map[i] = out;
        return out;
    };
    // Font references travel as a SOURCE font-table index; resolve to the source NAME, then
    // get-or-add it in the target. (Empty name = the built-in stroke font, index 0.)
    const auto ensure_font = [&](std::uint16_t i) -> std::uint16_t {
        return store_.add_font(i < clipboard_.src_fonts.size() ? std::string_view{clipboard_.src_fonts[i]}
                                                               : std::string_view{});
    };
    // Deep-copy a referenced block definition tree by name, remapping nested-insert block
    // indices AND block-internal entity layers/fonts so the pasted block resolves + renders.
    // `in_progress` breaks self-referential / cyclic block definitions (malformed input)
    // instead of recursing forever.
    std::unordered_set<std::uint16_t> in_progress;
    std::function<std::uint16_t(std::uint16_t)> ensure_block = [&](std::uint16_t i) -> std::uint16_t {
        const auto it = block_map.find(i);
        if (it != block_map.end()) {
            return it->second;
        }
        if (i >= clipboard_.src_blocks.size() || !in_progress.insert(i).second) {
            return 0; // out of range, or a cycle -> placeholder block 0 (no infinite loop)
        }
        BlockDef def = clipboard_.src_blocks[i];
        for (auto& e : def.content.lines) {
            e.props.layer = ensure_layer(e.props.layer);
            e.props.linetype = ensure_linetype(e.props.linetype);
        }
        for (auto& e : def.content.circles) {
            e.props.layer = ensure_layer(e.props.layer);
            e.props.linetype = ensure_linetype(e.props.linetype);
        }
        for (auto& e : def.content.arcs) {
            e.props.layer = ensure_layer(e.props.layer);
            e.props.linetype = ensure_linetype(e.props.linetype);
        }
        for (auto& e : def.content.polylines) {
            e.props.layer = ensure_layer(e.props.layer);
            e.props.linetype = ensure_linetype(e.props.linetype);
        }
        for (auto& e : def.content.texts) {
            e.props.layer = ensure_layer(e.props.layer);
            e.props.linetype = ensure_linetype(e.props.linetype);
        }
        for (auto& e : def.content.mtexts) {
            e.props.layer = ensure_layer(e.props.layer);
            e.props.linetype = ensure_linetype(e.props.linetype);
            e.block.font = ensure_font(e.block.font);
        }
        for (auto& e : def.content.hatches) {
            e.props.layer = ensure_layer(e.props.layer);
            e.props.linetype = ensure_linetype(e.props.linetype);
        }
        for (auto& e : def.content.mlines) {
            e.props.layer = ensure_layer(e.props.layer);
            e.props.linetype = ensure_linetype(e.props.linetype);
        }
        for (auto& ins : def.content.inserts) {
            ins.block = ensure_block(ins.block); // recursive closure (block tree)
            ins.props.layer = ensure_layer(ins.props.layer);
            ins.props.linetype = ensure_linetype(ins.props.linetype);
        }
        const std::uint16_t out = store_.add_block(def);
        block_map[i] = out;
        in_progress.erase(i);
        return out;
    };

    std::vector<EntityHandle> pasted;
    pasted.reserve(clipboard_.items.size());
    for (Command cmd : clipboard_.items) { // a working copy per item
        std::visit(
            [&](auto& c) {
                using T = std::decay_t<decltype(c)>;
                if constexpr (requires { c.props; }) {
                    if (c.props) {
                        c.props->layer = ensure_layer(c.props->layer);
                        c.props->linetype = ensure_linetype(c.props->linetype);
                    }
                }
                if constexpr (std::is_same_v<T, AddDimensionCommand> ||
                              std::is_same_v<T, AddLeaderCommand> ||
                              std::is_same_v<T, AddMLeaderCommand>) {
                    c.style = ensure_dim(c.style);
                }
                // MLeader's label font now travels as a NAME (c.font, like TEXT/MTEXT/LEADER)
                // and is resolved to the target document's font table on apply -- no index
                // remap needed.
                if constexpr (std::is_same_v<T, AddInsertCommand>) {
                    c.block = ensure_block(c.block);
                }
                if constexpr (std::is_same_v<T, AddImageCommand>) {
                    if (c.def < clipboard_.src_image_defs.size()) {
                        c.def = store_.add_image_def(clipboard_.src_image_defs[c.def]);
                    }
                }
            },
            cmd);
        translate_cmd(cmd, offset);
        if (factor != 1.0) {
            scale_cmd(cmd, about, factor);
        }
        as_new_object(cmd);
        const EntityHandle nh = create_indexed(cmd);
        push_create_item(group, nh, cmd);
        pasted.push_back(nh);
    }
    selection_ = pasted; // the pasted entities become the new selection
    paste_preview_active_ = false;
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(std::to_string(pasted.size()) + " pasted.");
}

void GeometryEngine::apply_paste_document(const PasteDocumentCommand& c) {
    // Musa CAD objects copied in another window: the drawing they came as, read into a
    // scratch store and taken from there as a clip of our own -- then pasted by the one
    // paste path, which remaps every table by name.
    io::Document doc;
    if (!io::parse_native(c.native_text, doc).ok) {
        report("The clipboard's drawing could not be read.");
        return;
    }
    GeometryStore scratch;
    scratch.set_font_engine(store_.font_engine());
    scratch.set_image_decoder(store_.image_decoder());
    io::populate_store(scratch, doc);
    Clipboard cb;
    cb.src_layers.assign(scratch.layers().begin(), scratch.layers().end());
    cb.src_dimstyles.assign(scratch.dimstyles().begin(), scratch.dimstyles().end());
    cb.src_blocks.assign(scratch.blocks().begin(), scratch.blocks().end());
    cb.src_fonts.assign(scratch.fonts().begin(), scratch.fonts().end());
    cb.src_image_defs.assign(scratch.image_defs().begin(), scratch.image_defs().end());
    cb.src_linetypes = scratch.linetypes();
    Vec2 lo{std::numeric_limits<double>::max(), std::numeric_limits<double>::max()};
    bool any = false;
    for (const EntityHandle h : all_live_in(scratch)) {
        cb.items.push_back(musacad::core::capture_entity(scratch, h)); // the free one, on the scratch store
        Vec2 a;
        Vec2 b;
        if (entity_aabb(scratch, h, a, b)) {
            lo = {std::min(lo.x, a.x), std::min(lo.y, a.y)};
            any = true;
        }
    }
    if (cb.items.empty()) {
        report("The clipboard's drawing is empty.");
        return;
    }
    cb.base = c.base ? *c.base : (any ? lo : Vec2{});
    cb.has = true;
    cb.src_insunits = doc.display_units.insunits;
    clipboard_ = std::move(cb);
    if (c.load_only) {
        const std::size_t n = clipboard_.items.size();
        report(std::to_string(n) + (n == 1 ? " object" : " objects") + " on the clipboard.");
        return;
    }
    apply_paste_clipboard(c.at, c.group, c.at_cursor);
}

void GeometryEngine::apply_mirror(Vec2 a, Vec2 b, bool erase_source, std::uint64_t group) {
    transform_preview_active_ = false; // the band ends with the commit
    const std::vector<EntityHandle> sel = selection_;
    const Followers follows = erase_source ? followers_on(sel) : Followers{};
    std::vector<EntityHandle> result_handles;
    for (const EntityHandle h : sel) {
        if (!store_.is_valid(h)) {
            continue;
        }
        const Command original = capture_entity(h);
        Command mirrored = original;
        mirror_cmd(mirrored, a, b, mirrtext_);
        if (erase_source) {
            remove_indexed(h);
            push_erase_item(group, h, original);
        } else {
            as_new_object(mirrored); // the mirror image is a new object
        }
        const EntityHandle nh = create_indexed(mirrored);
        push_create_item(group, nh, mirrored);
        result_handles.push_back(nh);
    }
    {
        const Vec2 u = b - a;
        const double L2 = length_squared(u);
        const auto refl = [&](Vec2 p) {
            if (L2 <= 0.0) {
                return p;
            }
            const Vec2 foot = a + u * (dot(p - a, u) / L2);
            return foot * 2.0 - p;
        };
        move_followers(follows, refl, [&](Command& c) { mirror_cmd(c, a, b, mirrtext_); }, group);
    }
    if (erase_source && !result_handles.empty()) {
        selection_ = result_handles;
    }
    redo_.clear();
    geom_dirty_ = true;
}

void GeometryEngine::apply_rotate(Vec2 base, double angle, std::uint64_t group, bool copy) {
    transform_preview_active_ = false; // the band ends with the commit
    const std::vector<EntityHandle> sel = selection_;
    const Followers follows = copy ? Followers{} : followers_on(sel);
    std::vector<EntityHandle> out;
    for (const EntityHandle h : sel) {
        if (!store_.is_valid(h)) {
            continue;
        }
        const Command original = capture_entity(h);
        Command result = original;
        rotate_cmd(result, base, angle);
        if (!copy) {
            remove_indexed(h);
            push_erase_item(group, h, original);
        } else {
            as_new_object(result); // a copy goes over the rest, as COPY's does
        }
        const EntityHandle nh = create_indexed(result);
        push_create_item(group, nh, result);
        out.push_back(nh);
    }
    {
        const double cs = std::cos(angle);
        const double sn = std::sin(angle);
        move_followers(
            follows,
            [&](Vec2 p) {
                const Vec2 d = p - base;
                return Vec2{base.x + d.x * cs - d.y * sn, base.y + d.x * sn + d.y * cs};
            },
            [&](Command& c) { rotate_cmd(c, base, angle); }, group);
    }
    if (!out.empty()) {
        selection_ = out;
    }
    redo_.clear();
    geom_dirty_ = true;
}

void GeometryEngine::apply_scale(Vec2 base, double factor, std::uint64_t group, bool copy) {
    transform_preview_active_ = false; // the band ends with the commit
    if (!(factor > 0.0)) {
        return;
    }
    const std::vector<EntityHandle> sel = selection_;
    const Followers follows = copy ? Followers{} : followers_on(sel);
    std::vector<EntityHandle> out;
    for (const EntityHandle h : sel) {
        if (!store_.is_valid(h)) {
            continue;
        }
        const Command original = capture_entity(h);
        Command result = original;
        scale_cmd(result, base, factor);
        if (!copy) {
            remove_indexed(h);
            push_erase_item(group, h, original);
        } else {
            as_new_object(result); // a copy goes over the rest, as COPY's does
        }
        const EntityHandle nh = create_indexed(result);
        push_create_item(group, nh, result);
        out.push_back(nh);
    }
    move_followers(
        follows, [&](Vec2 p) { return base + (p - base) * factor; },
        [&](Command& c) { scale_cmd(c, base, factor); }, group);
    if (!out.empty()) {
        selection_ = out;
    }
    redo_.clear();
    geom_dirty_ = true;
}

namespace {

/// A curve flattened to a polyline, with cumulative arc length: THE way a station and a
/// tangent are found along a path. Shared by ARRAYPATH, DIVIDE and MEASURE so the three
/// cannot disagree about where "40% along this arc" is.
struct PathSampler {
    std::vector<Vec2> pts;
    std::vector<double> cum;
    double total = 0.0;
    bool closed = false;

    [[nodiscard]] bool valid() const { return pts.size() >= 2 && total > 1e-12; }

    void build(std::vector<Vec2> polyline) {
        pts = std::move(polyline);
        cum.assign(pts.size(), 0.0);
        for (std::size_t i = 1; i < pts.size(); ++i) {
            cum[i] = cum[i - 1] + length(pts[i] - pts[i - 1]);
        }
        total = cum.empty() ? 0.0 : cum.back();
        closed = pts.size() >= 2 && length(pts.back() - pts.front()) <= 1e-9;
    }

    /// Position and tangent direction at arc length `s`.
    void at(double s, Vec2& p, double& ang) const {
        std::size_t i = 1;
        while (i + 1 < pts.size() && cum[i] < s) {
            ++i;
        }
        const double seg = cum[i] - cum[i - 1];
        const double t = seg > 1e-12 ? (s - cum[i - 1]) / seg : 0.0;
        const Vec2 d = pts[i] - pts[i - 1];
        p = pts[i - 1] + d * t;
        ang = std::atan2(d.y, d.x);
    }
};

} // namespace

void GeometryEngine::emit_copy(const Command& copy, std::uint64_t group) {
    if (array_sink_ != nullptr) {
        array_sink_->push_back(copy);
        return;
    }
    Command made = copy;
    as_new_object(made);
    const EntityHandle nh = create_indexed(made);
    push_create_item(group, nh, made);
}

void GeometryEngine::apply_array_preview(const ArrayPreviewCommand& c) {
    array_preview_.clear();
    if (c.type == 0) {
        return;
    }
    // Use the same limits and placement for previews and committed arrays.
    const std::string status = status_;
    const auto status_version = status_version_;
    array_sink_ = &array_preview_;
    bool valid = false;
    if (c.type == 1) {
        const Vec2 sp = c.rect.auto_spacing ? array_default_spacing() : Vec2{c.rect.dx, c.rect.dy};
        valid = apply_array_rect(c.rect.rows, c.rect.cols, sp.x, sp.y, c.rect.angle, 0);
    } else if (c.type == 2) {
        ArrayPolarCommand polar = c.polar;
        polar.group = 0;
        valid = apply_array_polar(polar);
    } else {
        valid = apply_array_path(c.path);
    }
    array_sink_ = nullptr;
    if (valid || status_ == status) {
        status_ = status;
        status_version_ = status_version;
    }
}

bool GeometryEngine::apply_array_rect(int rows, int cols, double dx, double dy, double angle,
                                      std::uint64_t group) {
    const std::vector<EntityHandle> sel = selection_;
    if (sel.empty()) {
        report("Nothing selected to array.");
        return false;
    }
    if (!array_fits(sel.size(), rows, cols)) {
        report(kArrayLimitMessage);
        return false;
    }
    if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(angle)) {
        report("Array spacing and angles must be finite numbers.");
        return false;
    }
    // AutoCAD's axis angle rotates the ROW/COLUMN DIRECTIONS, not the items: a rotated
    // rectangular array is a skewed lattice of upright copies.
    const double cs = std::cos(angle);
    const double sn = std::sin(angle);
    int made = 0;
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            if (r == 0 && c == 0) {
                continue; // the originals stay in place
            }
            const double ax = static_cast<double>(c) * dx;
            const double ay = static_cast<double>(r) * dy;
            const Vec2 d{ax * cs - ay * sn, ax * sn + ay * cs};
            for (const EntityHandle h : sel) {
                if (!store_.is_valid(h)) {
                    continue;
                }
                Command copy = capture_entity(h);
                translate_cmd(copy, d);
                emit_copy(copy, group);
                ++made;
            }
        }
    }
    if (array_sink_ != nullptr) {
        return true; // the preview's copies
    }
    if (made == 0) {
        report("Array: a 1x1 array adds nothing.");
        return false;
    }
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Array created: " + std::to_string(made) + " copies.");
    return true;
}

bool GeometryEngine::apply_array_path(const ArrayPathCommand& c) {
    const std::vector<EntityHandle> sel = selection_;
    if (sel.empty()) {
        report("Nothing selected to array.");
        return false;
    }
    if (!array_fits(sel.size(), c.rows, 1)) {
        report(kArrayLimitMessage);
        return false;
    }
    if (!std::isfinite(c.spacing) || c.spacing < 0 || !std::isfinite(c.row_spacing) ||
        (c.tangent && !std::isfinite(*c.tangent)) ||
        (c.has_base && (!std::isfinite(c.base.x) || !std::isfinite(c.base.y)))) {
        report("Array spacing and angles must be finite numbers; path spacing cannot be negative.");
        return false;
    }
    const std::size_t max_stations = kArrayObjectLimit / sel.size() / static_cast<std::size_t>(c.rows);
    const EntityHandle path = pick_nearest(c.pick, c.pick_radius);
    if (path.is_null()) {
        report("Path array: no curve under the pick.");
        return false;
    }
    // The path must not also be part of what is being arrayed, or each copy would drag
    // a copy of the path along with it.
    if (std::find(sel.begin(), sel.end(), path) != sel.end()) {
        report("Path array: the path curve is part of the selection. Deselect it first.");
        return false;
    }

    // One tessellation is THE path: stations and tangents both come from it, so the
    // items cannot land somewhere the curve does not go. Fine enough that the chord
    // error is far below what item placement can show.
    std::vector<Vec2> flat;
    kernel_.tessellate(store_, path, std::max(tess_tolerance_ * 0.25, 1e-6), flat);
    PathSampler sampler;
    sampler.build(std::move(flat));
    if (!sampler.valid() || !std::isfinite(sampler.total)) {
        report("Path array: that entity has no length to array along.");
        return false;
    }
    const double total = sampler.total;
    const bool closed = sampler.closed;

    // Where the items go. Divide (spacing 0) spreads `count` over the whole path;
    // Measure steps every `spacing`, with `count` capping how many (0 = as many as fit).
    std::vector<double> stations;
    const double spacing = c.auto_spacing ? array_default_spacing().x : c.spacing;
    if (!std::isfinite(spacing)) {
        report("Array spacing must be a finite number.");
        return false;
    }
    if (spacing > 0) {
        const int cap = c.count > 0 ? c.count : std::numeric_limits<int>::max();
        for (int i = 0; i < cap; ++i) {
            const double s = static_cast<double>(i) * spacing;
            if (s > total + 1e-9) {
                break;
            }
            if (stations.size() == max_stations) {
                report(kArrayLimitMessage);
                return false;
            }
            stations.push_back(std::min(s, total));
        }
    } else {
        const int n = std::max(c.count, 1);
        if (static_cast<std::size_t>(n) > max_stations) {
            report(kArrayLimitMessage);
            return false;
        }
        if (n == 1) {
            stations.push_back(0.0);
        } else {
            // A closed path has no distinct end station -- placing one there would sit
            // an item on top of the one at the start.
            const double denom = closed ? static_cast<double>(n) : static_cast<double>(n - 1);
            for (int i = 0; i < n; ++i) {
                stations.push_back(total * static_cast<double>(i) / denom);
            }
        }
    }
    if (stations.size() < 2) {
        report("Path array: need at least two items.");
        return false;
    }

    // The selection rides the path by ONE shared base point, so a multi-entity
    // selection keeps its internal arrangement instead of scattering entity by entity.
    // AutoCAD's default base point is the end of the path curve: the selection stays where
    // it is as the first item, and the others keep its offset from the path. A base point
    // of its own goes on the path, the selection moved to the first station with it.
    double ang0 = 0.0;
    Vec2 p0;
    sampler.at(stations[0], p0, ang0);
    Vec2 base = c.base;
    if (!c.has_base) {
        double a = 0.0;
        sampler.at(0.0, base, a);
    }
    std::vector<std::pair<EntityHandle, Command>> source;
    for (const EntityHandle h : sel) {
        if (store_.is_valid(h)) {
            source.emplace_back(h, capture_entity(h));
        }
    }
    if (source.empty()) {
        report("Nothing selected to array.");
        return false;
    }

    // Tangent direction: the selection's chosen direction set along the path at the first
    // item -- every item turned by as much, the first (the selection itself) too.
    const double turn = c.tangent ? ang0 - *c.tangent : 0.0;
    const int rows = std::max(c.rows, 1);
    int made = 0;
    std::vector<EntityHandle> moved;
    for (int r = 0; r < rows; ++r) {
        for (std::size_t i = 0; i < stations.size(); ++i) {
            const bool first = r == 0 && i == 0;
            if (first && !c.has_base && stations[0] < 1e-12 && turn == 0.0) {
                continue; // the selection itself is the first item, where it is
            }
            Vec2 p;
            double ang = 0.0;
            sampler.at(stations[i], p, ang);
            // A row is the path's offset: across it, to its left for a positive spacing.
            const Vec2 across{-std::sin(ang), std::cos(ang)};
            p = p + across * (static_cast<double>(r) * c.row_spacing);
            for (const auto& [h, original] : source) {
                Command copy = original;
                // Turn each copy by how far the tangent has swung since the FIRST station,
                // about the shared base, so item 0 keeps the orientation the user drew (or
                // the tangent direction asked for) and the rest follow the curve.
                const double rot = (c.align ? ang - ang0 : 0.0) + turn;
                if (rot != 0.0) {
                    rotate_cmd(copy, base, rot);
                }
                translate_cmd(copy, p - base);
                if (first && array_sink_ == nullptr) {
                    // The selection itself onto the path, an edit that keeps its place in the
                    // draw order.
                    remove_indexed(h);
                    push_erase_item(c.group, h, original);
                    const EntityHandle nh = create_indexed(copy);
                    push_create_item(c.group, nh, copy);
                    moved.push_back(nh);
                    continue;
                }
                emit_copy(copy, c.group);
                ++made;
            }
        }
    }
    if (!moved.empty()) {
        selection_ = moved;
    }
    if (array_sink_ != nullptr) {
        return true; // the preview's copies
    }
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Path array created: " + std::to_string(made) + " copies along the path.");
    return true;
}

void GeometryEngine::apply_divide_measure(const DividePathCommand& c) {
    const bool divide = c.segments > 0;
    const EntityHandle path = pick_nearest(c.pick, c.pick_radius);
    if (path.is_null()) {
        report(divide ? "Divide: no curve under the pick." : "Measure: no curve under the pick.");
        return;
    }
    std::vector<Vec2> flat;
    kernel_.tessellate(store_, path, std::max(tess_tolerance_ * 0.25, 1e-6), flat);
    PathSampler sampler;
    sampler.build(std::move(flat));
    if (!sampler.valid()) {
        report("That entity has no length to divide.");
        return;
    }

    // AutoCAD's placement rules differ between the two, and the difference is the whole
    // point of having both:
    //   DIVIDE  n segments -> n-1 points on an OPEN curve (the ends already divide it),
    //           but n points on a CLOSED one, where there is no free end.
    //   MEASURE d          -> a point every d from the start, never one AT the start.
    std::vector<double> stations;
    if (divide) {
        const int n = c.segments;
        const int first = sampler.closed ? 0 : 1;
        const int last = sampler.closed ? n - 1 : n - 1;
        for (int i = first; i <= last; ++i) {
            stations.push_back(sampler.total * static_cast<double>(i) / static_cast<double>(n));
        }
    } else {
        if (c.distance <= 1e-12) {
            report("Measure: the segment length must be positive.");
            return;
        }
        for (double d = c.distance; d <= sampler.total + 1e-9; d += c.distance) {
            stations.push_back(std::min(d, sampler.total));
        }
    }
    if (stations.empty()) {
        report(divide ? "Divide: that needs at least two segments."
                      : "Measure: the segment length is longer than the curve.");
        return;
    }

    // MEASURE goes from the end nearer the pick (on a closed curve, from its start).
    if (!divide && !sampler.closed) {
        Vec2 p0;
        Vec2 p1;
        double unused = 0.0;
        sampler.at(0.0, p0, unused);
        sampler.at(sampler.total, p1, unused);
        if (length_squared(c.pick - p1) < length_squared(c.pick - p0)) {
            for (double& st : stations) {
                st = sampler.total - st;
            }
        }
    }
    // [Block]: references of a block at the marks, turned to the curve when aligned.
    std::optional<std::uint16_t> block;
    if (!c.block.empty()) {
        const auto upper_of = [](std::string x) {
            std::transform(x.begin(), x.end(), x.begin(), [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
            return x;
        };
        const std::string want = upper_of(c.block);
        const auto& defs = store_.blocks();
        for (std::size_t i = 0; i < defs.size() && !block; ++i) {
            if (upper_of(defs[i].name) == want) {
                block = static_cast<std::uint16_t>(i);
            }
        }
        if (!block) {
            report("Block \"" + c.block + "\" not found.");
            return;
        }
    }
    // The marks are ordinary POINT entities, exactly as in AutoCAD: they snap with
    // Node, they select, they erase, and the curve itself is left alone. Props are left
    // unset so each mark lands on the CURRENT layer, like any other fresh draw.
    for (const double st : stations) {
        Vec2 p;
        double ang = 0.0;
        sampler.at(st, p, ang);
        Command mark = block ? Command{AddInsertCommand{*block, p, 1.0, 1.0, c.align ? ang : 0.0, c.group, {}, {}}}
                             : Command{AddPointCommand{p, c.group, {}}};
        const EntityHandle nh = create_indexed(mark);
        push_create_item(c.group, nh, mark);
    }
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report((divide ? "Divided: " : "Measured: ") + std::to_string(stations.size()) +
           (block ? " blocks placed." : " points placed."));
}

Vec2 GeometryEngine::array_default_spacing() const {
    bool any = false;
    Vec2 lo;
    Vec2 hi;
    for (const EntityHandle h : selection_) {
        Vec2 a;
        Vec2 b;
        if (store_.is_valid(h) && entity_aabb(store_, h, a, b)) {
            lo = any ? Vec2{std::min(lo.x, a.x), std::min(lo.y, a.y)} : a;
            hi = any ? Vec2{std::max(hi.x, b.x), std::max(hi.y, b.y)} : b;
            any = true;
        }
    }
    double w = any ? hi.x - lo.x : 0.0;
    double h = any ? hi.y - lo.y : 0.0;
    w = w > 1e-12 ? w : h;
    h = h > 1e-12 ? h : w;
    return w > 1e-12 ? Vec2{w * 1.5, h * 1.5} : Vec2{1.0, 1.0};
}

bool GeometryEngine::apply_array_polar(const ArrayPolarCommand& c) {
    const Vec2 center = c.center;
    const int count = c.count;
    const double total_angle = c.total_angle;
    const bool rotate_items = c.rotate_items;
    const std::uint64_t group = c.group;
    int rows = c.rows;
    const double row_spacing = c.row_spacing;
    const std::vector<EntityHandle> sel = selection_;
    if (sel.empty()) {
        report("Nothing selected to array.");
        return false;
    }
    if (count < 2) {
        report("Polar array: need at least two items.");
        return false;
    }
    if (!array_fits(sel.size(), rows, count)) {
        report(kArrayLimitMessage);
        return false;
    }
    if (!std::isfinite(total_angle) || !std::isfinite(row_spacing) ||
        !std::isfinite(center.x) || !std::isfinite(center.y) ||
        (c.has_base && (!std::isfinite(c.base.x) || !std::isfinite(c.base.y)))) {
        report("Array coordinates, spacing and angles must be finite numbers.");
        return false;
    }
    // One base point for the whole selection -- the one given, else the centre of its
    // extents -- so items that are not rotated, and the rows, keep the selection's
    // arrangement. -ARRAY without a base point keeps each object's own reference point.
    std::optional<Vec2> base;
    if (c.has_base) {
        base = c.base;
    } else if (!c.own_anchors) {
        Vec2 lo{0, 0};
        Vec2 hi{0, 0};
        bool any = false;
        for (const EntityHandle h : sel) {
            Vec2 l;
            Vec2 g;
            if (store_.is_valid(h) && entity_aabb(store_, h, l, g)) {
                lo = any ? Vec2{std::min(lo.x, l.x), std::min(lo.y, l.y)} : l;
                hi = any ? Vec2{std::max(hi.x, g.x), std::max(hi.y, g.y)} : g;
                any = true;
            }
        }
        if (any) {
            base = (lo + hi) * 0.5;
        }
    }
    // Full circle distributes count items evenly; a partial fill spans the angle
    // across (count-1) gaps (AutoCAD semantics).
    const bool full = std::abs(std::abs(total_angle) - kTwoPi) < 1e-6;
    const double step = full ? total_angle / static_cast<double>(count)
                             : total_angle / static_cast<double>(count - 1);
    int made = 0;
    rows = std::max(rows, 1);
    for (int k = 0; k < rows * count; ++k) {
        const int row = k / count;
        const int i = k % count;
        if (k == 0) {
            continue; // the originals stay in place
        }
        const double a = step * static_cast<double>(i);
        for (const EntityHandle h : sel) {
            if (!store_.is_valid(h)) {
                continue;
            }
            Command copy = capture_entity(h);
            Vec2 anchor = base.value_or(command_anchor(copy));
            if (row > 0) {
                // The next ring out: away from the centre, through the base point.
                const Vec2 out = anchor - center;
                const double len = length(out);
                if (len > 1e-12) {
                    const Vec2 outward = out * (row_spacing * static_cast<double>(row) / len);
                    translate_cmd(copy, outward);
                    anchor = anchor + outward;
                }
            }
            if (rotate_items) {
                rotate_cmd(copy, center, a);
            } else {
                // Move the copy around the circle without rotating the entity: its base
                // point goes round.
                const double cs = std::cos(a);
                const double sn = std::sin(a);
                const Vec2 d = anchor - center;
                const Vec2 moved{center.x + d.x * cs - d.y * sn, center.y + d.x * sn + d.y * cs};
                translate_cmd(copy, moved - anchor);
            }
            emit_copy(copy, group);
            ++made;
        }
    }
    if (array_sink_ != nullptr) {
        return true; // the preview's copies
    }
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Polar array created: " + std::to_string(made) + " copies.");
    return true;
}

// The nearest boundary hit strictly forward of the moving end `mov` along fix->mov.
// Boundaries can be anywhere, so scan live entities (EXTEND is interactive/infrequent).
namespace {
/// Where the infinite line through `base` along `dir` -- a ray when `ray`, from `base` on
/// -- crosses the chain `poly`.
void line_cross_poly(Vec2 base, Vec2 dir, bool ray, const std::vector<Vec2>& poly, std::vector<Vec2>& out) {
    for (std::size_t i = 1; i < poly.size(); ++i) {
        const Vec2 p0 = poly[i - 1];
        const Vec2 d = poly[i] - p0;
        const double den = dir.x * d.y - dir.y * d.x;
        if (std::abs(den) < 1e-18) {
            continue; // parallel
        }
        const Vec2 w = p0 - base;
        const double t = (w.x * d.y - w.y * d.x) / den;     // along the line
        const double u = (w.x * dir.y - w.y * dir.x) / den; // along the segment
        if (u >= -1e-9 && u <= 1.0 + 1e-9 && (!ray || t >= -1e-9)) {
            out.push_back(base + dir * t);
        }
    }
}
} // namespace

bool GeometryEngine::nearest_boundary_ahead(EntityHandle self, Vec2 fix, Vec2 mov,
                                            Vec2& target) const {
    const Vec2 dir = normalized(mov - fix);
    double best = std::numeric_limits<double>::infinity();
    bool found = false;
    const auto consider = [&](Vec2 p) {
        const double fwd = dot(p - mov, dir);
        if (fwd > 1e-6 && fwd < best) {
            best = fwd;
            target = p;
            found = true;
        }
    };
    for (const EntityHandle c : all_live()) {
        if (c == self || !is_trim_edge(c)) {
            continue;
        }
        if (c.kind == EntityKind::Line) {
            const LineData* m = store_.line(c);
            Vec2 p{};
            if (NativeKernel2D::line_line_intersection(fix, mov, m->a, m->b, p)) {
                const Vec2 md = m->b - m->a;
                const double u = dot(p - m->a, md) / std::max(length_squared(md), 1e-18);
                if (trim_edge_extend_ || (u >= -1e-9 && u <= 1.0 + 1e-9)) { // Edge=Extend: the whole line
                    consider(p);
                }
            }
        } else if (c.kind == EntityKind::Circle) {
            const CircleData* cc = store_.circle(c);
            Vec2 p0{};
            Vec2 p1{};
            const int n = NativeKernel2D::line_circle_intersection(fix, mov, cc->center, cc->radius,
                                                                   p0, p1);
            if (n >= 1) {
                consider(p0);
            }
            if (n == 2) {
                consider(p1);
            }
        } else if (c.kind == EntityKind::Arc) {
            const ArcData* arc = store_.arc(c);
            Vec2 p0{};
            Vec2 p1{};
            const int n =
                NativeKernel2D::line_circle_intersection(fix, mov, arc->center, arc->radius, p0, p1);
            if (n >= 1 && (trim_edge_extend_ || angle_on_arc(*arc, p0))) { // Edge=Extend: the whole circle
                consider(p0);
            }
            if (n == 2 && (trim_edge_extend_ || angle_on_arc(*arc, p1))) {
                consider(p1);
            }
        } else if (c.kind == EntityKind::Xline) {
            const XlineData* x = store_.xline(c);
            Vec2 p{};
            if (NativeKernel2D::line_line_intersection(fix, mov, x->base, x->base + x->dir, p) &&
                (!x->ray || dot(p - x->base, x->dir) >= -1e-9)) {
                consider(p);
            }
        } else if (c.kind == EntityKind::Ellipse || c.kind == EntityKind::Spline) {
            // Along their tessellation.
            std::vector<Vec2> poly;
            std::vector<Vec2> at;
            kernel_.tessellate(store_, c, std::max(tess_tolerance_, 1e-6), poly);
            line_cross_poly(mov, dir, true, poly, at);
            for (const Vec2& p : at) {
                consider(p);
            }
        } else if (c.kind == EntityKind::Polyline) {
            // Each segment of a polyline boundary: straight ones exactly, arc segments
            // round their circle (where the ray meets the arc).
            {
                const PolylineData* pa = store_.polyline(c);
                const std::span<const Vec2> av = store_.vertices_of(*pa);
                const std::span<const double> ab = store_.bulges_of(*pa);
                const std::size_t an = av.size();
                const std::size_t am = pa->closed ? an : (an > 0 ? an - 1 : 0);
                for (std::size_t i = 0; i < am && !ab.empty(); ++i) {
                    if (std::abs(ab[i]) <= 1e-12) {
                        continue;
                    }
                    const BulgeArc ba = arc_from_bulge(av[i], av[(i + 1) % an], ab[i]);
                    Vec2 p0{};
                    Vec2 p1{};
                    const int n = NativeKernel2D::line_circle_intersection(fix, mov, ba.center, ba.radius, p0, p1);
                    for (int k = 0; k < n; ++k) {
                        const Vec2 p = k == 0 ? p0 : p1;
                        double d = std::atan2(p.y - ba.center.y, p.x - ba.center.x) - ba.a0;
                        if (ba.sweep < 0.0) {
                            d = -d;
                        }
                        d = std::fmod(d, kTwoPi);
                        if (d < 0.0) {
                            d += kTwoPi;
                        }
                        if (d <= std::abs(ba.sweep) + 1e-9) {
                            consider(p);
                        }
                    }
                }
            }
            const PolylineData* pl = store_.polyline(c);
            const std::span<const Vec2> pv = store_.vertices_of(*pl);
            const std::span<const double> pb = store_.bulges_of(*pl);
            const std::size_t pn = pv.size();
            const std::size_t pm = pl->closed ? pn : (pn > 0 ? pn - 1 : 0);
            for (std::size_t i = 0; i < pm; ++i) {
                if (!pb.empty() && std::abs(pb[i]) > 1e-12) {
                    continue;
                }
                const Vec2 q0 = pv[i];
                const Vec2 q1 = pv[(i + 1) % pn];
                Vec2 p{};
                if (NativeKernel2D::line_line_intersection(fix, mov, q0, q1, p)) {
                    const Vec2 md = q1 - q0;
                    const double u = dot(p - q0, md) / std::max(length_squared(md), 1e-18);
                    if (u >= -1e-9 && u <= 1.0 + 1e-9) {
                        consider(p);
                    }
                }
            }
        }
    }
    return found;
}

namespace {
/// Where two circles cross (0, 1 or 2 points).
int circle_circle_intersection(Vec2 c0, double r0, Vec2 c1, double r1, Vec2& p0, Vec2& p1) {
    const Vec2 d = c1 - c0;
    const double dist = length(d);
    if (!(dist > 1e-12) || dist > r0 + r1 + 1e-12 || dist < std::abs(r0 - r1) - 1e-12) {
        return 0;
    }
    const double a = (r0 * r0 - r1 * r1 + dist * dist) / (2.0 * dist);
    const double h2 = r0 * r0 - a * a;
    const Vec2 u = d * (1.0 / dist);
    const Vec2 m = c0 + u * a;
    if (h2 <= 1e-18) {
        p0 = m;
        return 1;
    }
    const double h = std::sqrt(h2);
    const Vec2 perp{-u.y, u.x};
    p0 = m + perp * h;
    p1 = m - perp * h;
    return 2;
}
} // namespace

void GeometryEngine::apply_extend_arc(EntityHandle h, Vec2 pick, std::uint64_t group) {
    const ArcData* arc = store_.arc(h);
    const Vec2 centre = arc->center;
    const double r = arc->radius;
    const double start = arc->start_angle;
    const EntityProps props = arc->props;
    const double cts = store_.celtscale(h);
    double total = arc->end_angle - start;
    while (total <= 0.0) {
        total += kTwoPi;
    }
    // Which END grows: the one nearer the pick. Growing the end means sweeping FORWARD
    // past `total`; growing the start means sweeping BACKWARD past 0, which is the same
    // search run on the reversed arc.
    const Vec2 start_pt{centre.x + r * std::cos(start), centre.y + r * std::sin(start)};
    const Vec2 end_pt{centre.x + r * std::cos(arc->end_angle),
                      centre.y + r * std::sin(arc->end_angle)};
    const bool grow_end = length_squared(pick - end_pt) <= length_squared(pick - start_pt);

    // The nearest crossing strictly beyond the growing end, measured as extra sweep, on
    // the arc's FULL circle -- a boundary the arc does not reach yet is exactly what it is
    // being extended to, so its own sweep must not filter.
    std::vector<Vec2> hits;
    circle_boundary_hits(h, centre, r, hits);
    double best = 0.0;
    bool found = false;
    for (const Vec2& p : hits) {
        // Extra sweep beyond the growing end, always positive going the growth way.
        double extra = grow_end ? std::atan2(p.y - centre.y, p.x - centre.x) - arc->end_angle
                                : start - std::atan2(p.y - centre.y, p.x - centre.x);
        while (extra <= 1e-9) {
            extra += kTwoPi;
        }
        // Never wrap all the way round onto the arc itself.
        if (extra + total >= kTwoPi - 1e-9) {
            continue;
        }
        if (!found || extra < best) {
            best = extra;
            found = true;
        }
    }
    if (!found) {
        report("Extend: no boundary ahead of that end.");
        return;
    }
    const Command extended =
        grow_end ? AddArcCommand{centre, r, start, start + total + best, 0, props, cts}
                 : AddArcCommand{centre, r, start - best, start + total, 0, props, cts};
    const Command original = capture_entity(h);
    remove_indexed(h);
    push_erase_item(group, h, original);
    const EntityHandle nh = create_indexed(extended);
    push_create_item(group, nh, extended);
    note_trim_pieces(h, {nh});
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Extended.");
}

bool GeometryEngine::plan_extend_preview(Vec2 pick, double radius, std::vector<Vec2>& added) const {
    // The same choices as apply_extend (the end nearer the pick, the first boundary ahead),
    // drawn instead of made.
    const EntityHandle h = pick_nearest(pick, radius);
    if (h.is_null()) {
        return false;
    }
    const auto arc_band = [&](Vec2 c, double r, double from, double sweep) {
        for (int k = 0; k <= 32; ++k) {
            const double ang = from + sweep * static_cast<double>(k) / 32.0;
            added.push_back(Vec2{c.x + r * std::cos(ang), c.y + r * std::sin(ang)});
        }
    };
    if (h.kind == EntityKind::Line) {
        const LineData* l = store_.line(h);
        const bool at_b = length_squared(pick - l->b) < length_squared(pick - l->a);
        const Vec2 mov = at_b ? l->b : l->a;
        Vec2 target{};
        if (!nearest_boundary_ahead(h, at_b ? l->a : l->b, mov, target)) {
            return false;
        }
        added = {mov, target};
        return true;
    }
    if (h.kind == EntityKind::Arc) {
        const ArcData* arc = store_.arc(h);
        double total = arc->end_angle - arc->start_angle;
        while (total <= 0.0) {
            total += kTwoPi;
        }
        const Vec2 c = arc->center;
        const double r = arc->radius;
        const Vec2 sp{c.x + r * std::cos(arc->start_angle), c.y + r * std::sin(arc->start_angle)};
        const Vec2 ep{c.x + r * std::cos(arc->end_angle), c.y + r * std::sin(arc->end_angle)};
        const bool grow_end = length_squared(pick - ep) <= length_squared(pick - sp);
        std::vector<Vec2> hits;
        circle_boundary_hits(h, c, r, hits);
        double best = 0.0;
        bool found = false;
        for (const Vec2& p : hits) {
            double extra = grow_end ? std::atan2(p.y - c.y, p.x - c.x) - arc->end_angle
                                    : arc->start_angle - std::atan2(p.y - c.y, p.x - c.x);
            while (extra <= 1e-9) {
                extra += kTwoPi;
            }
            if (extra + total < kTwoPi - 1e-9 && (!found || extra < best)) {
                best = extra;
                found = true;
            }
        }
        if (!found) {
            return false;
        }
        arc_band(c, r, grow_end ? arc->end_angle : arc->start_angle, grow_end ? best : -best);
        return true;
    }
    if (h.kind == EntityKind::Polyline) {
        const PolylineData* pl = store_.polyline(h);
        const std::span<const Vec2> vs = store_.vertices_of(*pl);
        const std::span<const double> bs = store_.bulges_of(*pl);
        if (pl->closed || vs.size() < 2) {
            return false;
        }
        const bool at_end = length_squared(pick - vs.back()) <= length_squared(pick - vs.front());
        const std::size_t mov_i = at_end ? vs.size() - 1 : 0;
        const std::size_t fix_i = at_end ? vs.size() - 2 : 1;
        const std::size_t seg_i = at_end ? vs.size() - 2 : 0;
        const double bg = bs.empty() ? 0.0 : bs[seg_i];
        if (std::abs(bg) <= 1e-12) {
            Vec2 target{};
            if (!nearest_boundary_ahead(h, vs[fix_i], vs[mov_i], target)) {
                return false;
            }
            added = {vs[mov_i], target};
            return true;
        }
        const BulgeArc ba = arc_from_bulge(vs[seg_i], vs[seg_i + 1], bg);
        const double s = (at_end ? 1.0 : -1.0) * (ba.sweep >= 0.0 ? 1.0 : -1.0);
        const double am = std::atan2(vs[mov_i].y - ba.center.y, vs[mov_i].x - ba.center.x);
        std::vector<Vec2> hits;
        circle_boundary_hits(h, ba.center, ba.radius, hits);
        double best = 0.0;
        bool found = false;
        for (const Vec2& p : hits) {
            double extra = std::fmod((std::atan2(p.y - ba.center.y, p.x - ba.center.x) - am) * s, kTwoPi);
            if (extra < 0.0) {
                extra += kTwoPi;
            }
            if (extra > 1e-9 && extra + std::abs(ba.sweep) < kTwoPi - 1e-9 && (!found || extra < best)) {
                best = extra;
                found = true;
            }
        }
        if (!found) {
            return false;
        }
        arc_band(ba.center, ba.radius, am, s * best);
        return true;
    }
    if (h.kind == EntityKind::Ellipse) {
        const EllipseData e = *store_.ellipse(h);
        if (ellipse::is_full(e)) {
            return false;
        }
        const double total = ellipse::sweep_of(e);
        const bool grow_end = length_squared(pick - ellipse::point_at(e, e.start + total)) <=
                              length_squared(pick - ellipse::point_at(e, e.start));
        EllipseData whole = e;
        whole.start = 0.0;
        whole.end = kTwoPi;
        std::vector<Vec2> hits;
        ellipse_boundary_hits(h, whole, hits);
        double best = 0.0;
        bool found = false;
        for (const Vec2& p : hits) {
            const double t = ellipse::param_of(e, p);
            double extra = std::fmod(grow_end ? t - (e.start + total) : e.start - t, kTwoPi);
            if (extra < 0.0) {
                extra += kTwoPi;
            }
            if (extra > 1e-9 && extra + total < kTwoPi - 1e-9 && (!found || extra < best)) {
                best = extra;
                found = true;
            }
        }
        if (!found) {
            return false;
        }
        const double t0 = grow_end ? e.start + total : e.start;
        const double t1 = grow_end ? t0 + best : t0 - best;
        for (int k = 0; k <= 32; ++k) {
            added.push_back(ellipse::point_at(e, t0 + (t1 - t0) * static_cast<double>(k) / 32.0));
        }
        return true;
    }
    if (h.kind == EntityKind::Spline) {
        const SplineData* sd = store_.spline(h);
        const std::span<const Vec2> cps = store_.control_points_of(*sd);
        const spline::Curve curve(cps, static_cast<int>(sd->degree), store_.knots_of(*sd));
        if (!curve.valid() || distance(cps.front(), cps.back()) < 1e-9) {
            return false;
        }
        const bool at_end = length_squared(pick - cps.back()) <= length_squared(pick - cps.front());
        const std::optional<Vec2> dir = spline::end_direction(curve, at_end);
        const Vec2 e = at_end ? cps.back() : cps.front();
        Vec2 target{};
        if (!dir || !nearest_boundary_ahead(h, e - *dir, e, target)) {
            return false;
        }
        added = {e, target};
        return true;
    }
    return false;
}

void GeometryEngine::apply_extend(Vec2 pick, double radius, std::uint64_t group) {
    const EntityHandle h = pick_nearest(pick, radius);
    if (h.is_null()) {
        report("Extend: nothing under the pick.");
        return;
    }
    if (h.kind == EntityKind::Arc) {
        apply_extend_arc(h, pick, group);
        return;
    }
    if (h.kind == EntityKind::Polyline) {
        const PolylineData* pl = store_.polyline(h);
        if (pl->closed) {
            report("Extend: a closed polyline has no open end.");
            return;
        }
        const std::span<const Vec2> vs = store_.vertices_of(*pl);
        const std::span<const double> bs = store_.bulges_of(*pl);
        std::vector<Vec2> v(vs.begin(), vs.end());
        std::vector<double> b(v.size(), 0.0);
        if (!bs.empty()) {
            b.assign(bs.begin(), bs.end());
        }
        if (v.size() < 2) {
            return;
        }
        // The end nearer the pick grows, straight along its last segment.
        const bool at_end = length_squared(pick - v.back()) <= length_squared(pick - v.front());
        const std::size_t mov_i = at_end ? v.size() - 1 : 0;
        const std::size_t fix_i = at_end ? v.size() - 2 : 1;
        const std::size_t seg_i = at_end ? v.size() - 2 : 0;
        if (std::abs(b[seg_i]) > 1e-12) {
            // The end segment is an arc: it grows round its own circle to the first boundary.
            const BulgeArc ba = arc_from_bulge(v[seg_i], v[seg_i + 1], b[seg_i]);
            const double s = (at_end ? 1.0 : -1.0) * (ba.sweep >= 0.0 ? 1.0 : -1.0); // growth direction
            const double am = std::atan2(v[mov_i].y - ba.center.y, v[mov_i].x - ba.center.x);
            std::vector<Vec2> hits;
            circle_boundary_hits(h, ba.center, ba.radius, hits);
            double best = 0.0;
            bool found = false;
            for (const Vec2& p : hits) {
                double extra = std::fmod((std::atan2(p.y - ba.center.y, p.x - ba.center.x) - am) * s, kTwoPi);
                if (extra < 0.0) {
                    extra += kTwoPi;
                }
                if (extra <= 1e-9 || extra + std::abs(ba.sweep) >= kTwoPi - 1e-9) {
                    continue;
                }
                if (!found || extra < best) {
                    best = extra;
                    found = true;
                }
            }
            if (!found) {
                report("Extend: no boundary ahead of that end.");
                return;
            }
            const double a_new = am + s * best;
            v[mov_i] = Vec2{ba.center.x + ba.radius * std::cos(a_new), ba.center.y + ba.radius * std::sin(a_new)};
            const double sweep_new = ba.sweep + (ba.sweep >= 0.0 ? best : -best);
            b[seg_i] = std::tan(sweep_new / 4.0);
            const EntityProps aprops = pl->props;
            const double acts = store_.celtscale(h);
            const Command original = capture_entity(h);
            remove_indexed(h);
            push_erase_item(group, h, original);
            inherit_polyline(original);
            const Command extended = AddPolylineCommand{v, false, 0, aprops, b, acts};
            const EntityHandle nh = create_indexed(extended);
            push_create_item(group, nh, extended);
            note_trim_pieces(h, {nh});
            redo_.clear();
            geom_dirty_ = true;
            report("Extended.");
            return;
        }
        Vec2 target{};
        if (!nearest_boundary_ahead(h, v[fix_i], v[mov_i], target)) {
            report("Extend: no boundary ahead of that end.");
            return;
        }
        const EntityProps props = pl->props;
        const double cts = store_.celtscale(h);
        v[mov_i] = target;
        const Command original = capture_entity(h);
        remove_indexed(h);
        push_erase_item(group, h, original);
        inherit_polyline(original);
        const Command extended = AddPolylineCommand{v, false, 0, props, b, cts};
        const EntityHandle nh = create_indexed(extended);
        push_create_item(group, nh, extended);
        note_trim_pieces(h, {nh});
        redo_.clear();
        geom_dirty_ = true;
        report("Extended.");
        return;
    }
    if (h.kind == EntityKind::Ellipse) {
        // An elliptical arc grows round its ellipse, the end nearer the pick, to the first
        // boundary its whole ellipse meets beyond that end.
        const EllipseData e = *store_.ellipse(h);
        if (ellipse::is_full(e)) {
            report("Extend: a whole ellipse has no end to extend.");
            return;
        }
        const double total = ellipse::sweep_of(e);
        const bool grow_end = length_squared(pick - ellipse::point_at(e, e.start + total)) <=
                              length_squared(pick - ellipse::point_at(e, e.start));
        EllipseData whole = e;
        whole.start = 0.0;
        whole.end = kTwoPi;
        std::vector<Vec2> hits;
        ellipse_boundary_hits(h, whole, hits);
        double best = 0.0;
        bool found = false;
        for (const Vec2& p : hits) {
            const double t = ellipse::param_of(e, p);
            double extra = std::fmod(grow_end ? t - (e.start + total) : e.start - t, kTwoPi);
            if (extra < 0.0) {
                extra += kTwoPi;
            }
            if (extra <= 1e-9 || extra + total >= kTwoPi - 1e-9) {
                continue;
            }
            if (!found || extra < best) {
                best = extra;
                found = true;
            }
        }
        if (!found) {
            report("Extend: no boundary ahead of that end.");
            return;
        }
        const Command extended = grow_end ? Command{AddEllipseCommand{e.center, e.major, e.ratio, e.start,
                                                                      e.start + total + best, 0, e.props}}
                                          : Command{AddEllipseCommand{e.center, e.major, e.ratio, e.start - best,
                                                                      e.start + total, 0, e.props}};
        const Command original = capture_entity(h);
        remove_indexed(h);
        push_erase_item(group, h, original);
        const EntityHandle nh = create_indexed(extended);
        push_create_item(group, nh, extended);
        note_trim_pieces(h, {nh});
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
        report("Extended.");
        return;
    }
    if (h.kind == EntityKind::Spline) {
        // As AutoCAD extends a spline: the curve as it was, then straight on along the
        // direction it leaves by, to the first boundary ahead -- one spline.
        const SplineData* sd = store_.spline(h);
        const std::span<const Vec2> cps = store_.control_points_of(*sd);
        const spline::Curve curve(cps, static_cast<int>(sd->degree), store_.knots_of(*sd));
        if (!curve.valid() || distance(cps.front(), cps.back()) < 1e-9) {
            report("Extend: a closed spline has no open end.");
            return;
        }
        const bool at_end = length_squared(pick - cps.back()) <= length_squared(pick - cps.front());
        const std::optional<Vec2> dir = spline::end_direction(curve, at_end);
        if (!dir) {
            report("Extend: that spline's end cannot be extended.");
            return;
        }
        const Vec2 e = at_end ? cps.back() : cps.front();
        Vec2 target{};
        spline::Piece longer;
        if (!nearest_boundary_ahead(h, e - *dir, e, target)) {
            report("Extend: no boundary ahead of that end.");
            return;
        }
        if (!spline::extended_straight(curve, at_end, target, longer)) {
            report("Extend: that spline's end cannot be extended.");
            return;
        }
        const Command original = capture_entity(h);
        const Command extended =
            AddSplineCommand{longer.ctrl, static_cast<std::uint32_t>(curve.degree), 0, sd->props, longer.knots};
        remove_indexed(h);
        push_erase_item(group, h, original);
        const EntityHandle nh = create_indexed(extended);
        push_create_item(group, nh, extended);
        note_trim_pieces(h, {nh});
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
        report("Extended.");
        return;
    }
    if (h.kind != EntityKind::Line) {
        report("Extend: only lines, arcs, elliptical arcs, splines and open polylines can be extended.");
        return;
    }
    const LineData* l = store_.line(h);
    const Vec2 a = l->a;
    const Vec2 b = l->b;
    // The end nearer the pick is the one that moves; extend away from the fixed end.
    Vec2 mov = a;
    Vec2 fix = b;
    if (length_squared(pick - b) < length_squared(pick - a)) {
        mov = b;
        fix = a;
    }
    Vec2 target{};
    if (!nearest_boundary_ahead(h, fix, mov, target)) {
        report("Extend: no boundary ahead of that end.");
        return;
    }
    // Same object, longer: keep its properties rather than stamping the current layer.
    const EntityProps props = store_.line(h)->props;
    const double cts = store_.celtscale(h);
    const Command original = capture_entity(h);
    remove_indexed(h);
    push_erase_item(group, h, original);
    const Command extended = AddLineCommand{fix, target, 0, props, cts};
    const EntityHandle nh = create_indexed(extended);
    push_create_item(group, nh, extended);
    note_trim_pieces(h, {nh});
    redo_.clear();
    geom_dirty_ = true;
    report("Extended.");
}

namespace {
/// The endpoint of L on the same side of the corner P as the pick (the part the
/// user wants to keep). `dir` returns the unit direction from P toward that end.
Vec2 kept_endpoint(const LineData& L, Vec2 P, Vec2 pick, Vec2& dir) {
    const Vec2 d = L.b - L.a;
    const double len2 = std::max(length_squared(d), 1e-18);
    const double tP = dot(P - L.a, d) / len2;
    const double tpick = dot(pick - L.a, d) / len2;
    const Vec2 keep = (tpick < tP) ? L.a : L.b;
    dir = normalized(keep - P);
    return keep;
}

double dist_point_seg(Vec2 a, Vec2 b, Vec2 p) {
    const Vec2 ab = b - a;
    const double len2 = length_squared(ab);
    const double t = len2 > 1e-18 ? std::clamp(dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;
    return length((a + ab * t) - p);
}

/// Index of the polyline segment nearest p (seg i joins v[i], v[i+1]; the closing
/// segment n-1 joins v[n-1], v[0] when closed). -1 if too few vertices.
int nearest_pl_segment(std::span<const Vec2> v, bool closed, Vec2 p) {
    const std::size_t n = v.size();
    if (n < 2) {
        return -1;
    }
    const std::size_t segs = closed ? n : n - 1;
    int best = -1;
    double bestd = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < segs; ++i) {
        const double d = dist_point_seg(v[i], v[(i + 1) % n], p);
        if (d < bestd) {
            bestd = d;
            best = static_cast<int>(i);
        }
    }
    return best;
}

/// The vertex shared by two adjacent polyline segments, or -1 if not adjacent.
int shared_vertex(int s1, int s2, int n, bool closed) {
    if (s1 == s2) {
        return -1;
    }
    if (s2 == s1 + 1) {
        return s1 + 1;
    }
    if (s1 == s2 + 1) {
        return s2 + 1;
    }
    if (closed && ((s1 == 0 && s2 == n - 1) || (s2 == 0 && s1 == n - 1))) {
        return 0; // the wrap corner joins segment 0 and segment n-1 at vertex 0
    }
    return -1;
}



/// Endpoints of the line, or the polyline segment nearest `pick`, under `h`.
/// False for any other entity kind (or a degenerate polyline).
bool segment_endpoints(const GeometryStore& store, EntityHandle h, Vec2 pick, Vec2& a, Vec2& b) {
    if (h.kind == EntityKind::Line) {
        const LineData* l = store.line(h);
        a = l->a;
        b = l->b;
        return true;
    }
    if (h.kind == EntityKind::Polyline) {
        const PolylineData* pl = store.polyline(h);
        const std::span<const Vec2> v = store.vertices_of(*pl);
        const int s = nearest_pl_segment(v, pl->closed, pick);
        if (s < 0) {
            return false;
        }
        const std::size_t n = v.size();
        a = v[static_cast<std::size_t>(s)];
        b = v[(static_cast<std::size_t>(s) + 1) % n];
        return true;
    }
    return false;
}
} // namespace

bool GeometryEngine::resolve_dim_defs(std::uint8_t type, Vec2 pick1, Vec2 pick2, double radius,
                                      DimData& out, Vec2 pick3, Vec2 pick4) const {
    const auto dt = static_cast<DimType>(type);
    const EntityHandle h1 = pick_nearest(pick1, radius);
    if (h1.is_null()) {
        return false;
    }
    out.type = dt;
    out.style = 0;
    out.aux = 0.0;
    if (dt == DimType::ArcLength) {
        // An arc entity, or the bulged polyline segment nearest the pick: centre, start
        // point and end angle (counter-clockwise); placement at the second pick.
        Vec2 c{};
        double r = 0.0;
        double s0 = 0.0;
        double s1 = 0.0;
        if (h1.kind == EntityKind::Arc) {
            const ArcData* arc = store_.arc(h1);
            c = arc->center;
            r = arc->radius;
            s0 = arc->start_angle;
            s1 = arc->end_angle;
        } else if (h1.kind == EntityKind::Polyline) {
            const PolylineData* pl = store_.polyline(h1);
            const auto v = store_.vertices_of(*pl);
            const auto b = store_.bulges_of(*pl);
            if (b.empty() || v.empty()) {
                return false;
            }
            const std::size_t n = v.size();
            const std::size_t segs = (pl->closed && n >= 2) ? n : n - 1;
            double best = std::numeric_limits<double>::infinity();
            bool found = false;
            for (std::size_t i = 0; i < segs; ++i) {
                if (b[i] == 0.0) {
                    continue;
                }
                const BulgeArc a = arc_from_bulge(v[i], v[(i + 1) % n], b[i]);
                const double dd = std::abs(distance(pick1, a.center) - a.radius);
                if (dd < best) {
                    best = dd;
                    c = a.center;
                    r = a.radius;
                    const double a0 = std::atan2(v[i].y - c.y, v[i].x - c.x);
                    const double theta = 4.0 * std::atan(b[i]);
                    s0 = theta > 0.0 ? a0 : a0 + theta;
                    s1 = theta > 0.0 ? a0 + theta : a0;
                    found = true;
                }
            }
            if (!found) {
                return false;
            }
        } else {
            return false;
        }
        out.a = c;
        out.b = {c.x + r * std::cos(s0), c.y + r * std::sin(s0)};
        out.aux = s1;
        out.line_pt = pick2;
        return true;
    }
    if (dt == DimType::Radius || dt == DimType::Diameter || dt == DimType::Jogged) {
        Vec2 center{};
        double r = 0.0;
        if (h1.kind == EntityKind::Circle) {
            const CircleData* c = store_.circle(h1);
            center = c->center;
            r = c->radius;
        } else if (h1.kind == EntityKind::Arc) {
            const ArcData* arc = store_.arc(h1);
            center = arc->center;
            r = arc->radius;
        } else if (h1.kind == EntityKind::Polyline) {
            // Dimension a filleted (bulged) polyline segment: find the arc segment
            // nearest the pick and read its recovered centre + radius.
            const PolylineData* pl = store_.polyline(h1);
            const auto v = store_.vertices_of(*pl);
            const auto b = store_.bulges_of(*pl);
            if (b.empty() || v.empty()) {
                return false;
            }
            const std::size_t n = v.size();
            const std::size_t segs = (pl->closed && n >= 2) ? n : n - 1;
            double best = std::numeric_limits<double>::infinity();
            bool found = false;
            for (std::size_t i = 0; i < segs; ++i) {
                if (b[i] == 0.0) {
                    continue;
                }
                const BulgeArc a = arc_from_bulge(v[i], v[(i + 1) % n], b[i]);
                const double d = std::abs(distance(pick1, a.center) - a.radius);
                if (d < best) {
                    best = d;
                    center = a.center;
                    r = a.radius;
                    found = true;
                }
            }
            if (!found) {
                return false;
            }
        } else {
            return false;
        }
        Vec2 dir = pick2 - center;
        dir = length_squared(dir) > 1e-12 ? normalized(dir) : Vec2{1.0, 0.0};
        out.a = center;
        out.b = center + dir * r;
        out.line_pt = pick2;
        if (dt == DimType::Jogged) {
            // The dimension line runs from the CENTRE OVERRIDE (pick3) through the
            // dimension-line location (pick2) to the arc; the jog sits at pick4's
            // projection along it (half-way when no jog location was given).
            const bool has_override = pick3.x != 0.0 || pick3.y != 0.0;
            const Vec2 oc = has_override ? pick3 : center;
            Vec2 u = pick2 - oc;
            u = length_squared(u) > 1e-12 ? normalized(u) : dir;
            Vec2 p0{};
            Vec2 p1{};
            const int n = NativeKernel2D::line_circle_intersection(oc, oc + u, center, r, p0, p1);
            Vec2 edge = center + u * r;
            double best_t = std::numeric_limits<double>::infinity();
            for (int i = 0; i < n; ++i) {
                const Vec2 p = i == 0 ? p0 : p1;
                const double t = dot(p - oc, u);
                if (t > 1e-9 && t < best_t) {
                    best_t = t;
                    edge = p;
                }
            }
            out.b = edge;
            out.line_pt = oc;
            const double len = distance(oc, edge);
            double frac = 0.5;
            if (len > 1e-9 && (pick4.x != 0.0 || pick4.y != 0.0)) {
                frac = std::clamp(dot(pick4 - oc, u) / len, 0.1, 0.9);
            }
            out.aux = frac;
        }
        return true;
    }
    if (dt == DimType::Angular && h1.kind == EntityKind::Arc) {
        // An arc: its centre and its two ends, its own angle (aux -1 says so until it is
        // placed, see apply_object_dimension).
        const ArcData* arc = store_.arc(h1);
        out.a = arc->center;
        out.b = arc->center + Vec2{std::cos(arc->start_angle), std::sin(arc->start_angle)} * arc->radius;
        out.line_pt = arc->center + Vec2{std::cos(arc->end_angle), std::sin(arc->end_angle)} * arc->radius;
        out.aux = -1.0;
        return true;
    }
    if (dt == DimType::Angular && h1.kind == EntityKind::Circle) {
        // A circle: its centre, the picked point on it, and the second angle endpoint
        // (aux -2: the angle from the one to the other, or the rest of the turn).
        const CircleData* c = store_.circle(h1);
        const Vec2 u = length_squared(pick1 - c->center) > 1e-18 ? normalized(pick1 - c->center) : Vec2{1.0, 0.0};
        out.a = c->center;
        out.b = c->center + u * c->radius;
        out.line_pt = pick2;
        out.aux = -2.0;
        return true;
    }
    if (dt == DimType::Angular) {
        const EntityHandle h2 = pick_nearest(pick2, radius);
        if (h2.is_null()) {
            return false;
        }
        Vec2 a1{};
        Vec2 b1{};
        Vec2 a2{};
        Vec2 b2{};
        if (!segment_endpoints(store_, h1, pick1, a1, b1) ||
            !segment_endpoints(store_, h2, pick2, a2, b2)) {
            return false;
        }
        Vec2 v{};
        if (!NativeKernel2D::line_line_intersection(a1, b1, a2, b2, v)) {
            return false;
        }
        // A ray point on each line, on the picked side of the vertex; its distance
        // sizes the dimension arc (the measured angle is direction-only).
        const auto ray_pt = [&](Vec2 pa, Vec2 pb, Vec2 pick) -> Vec2 {
            Vec2 d = pb - pa;
            if (length_squared(d) < 1e-18) {
                return pb;
            }
            d = normalized(d);
            if (dot(pick - v, d) < 0.0) {
                d = d * -1.0;
            }
            double len = distance(v, pick);
            if (len < 1e-6) {
                len = 1.0;
            }
            return v + d * len;
        };
        out.a = v;
        out.b = ray_pt(a1, b1, pick1);
        out.line_pt = ray_pt(a2, b2, pick2);
        return true;
    }
    // Linear / Aligned: a line or a polyline segment, an arc's two ends, or (DIMLINEAR)
    // a circle's diameter -- the ends of its horizontal one, aux -1 saying so, turned to
    // the dimension's angle when it is placed (orient_linear_dim).
    out.line_pt = pick2;
    if (h1.kind == EntityKind::Arc) {
        const ArcData* arc = store_.arc(h1);
        out.a = arc->center + Vec2{std::cos(arc->start_angle), std::sin(arc->start_angle)} * arc->radius;
        out.b = arc->center + Vec2{std::cos(arc->end_angle), std::sin(arc->end_angle)} * arc->radius;
        return true;
    }
    if (h1.kind == EntityKind::Circle && dt == DimType::Linear) {
        const CircleData* circle = store_.circle(h1);
        out.a = circle->center - Vec2{circle->radius, 0.0};
        out.b = circle->center + Vec2{circle->radius, 0.0};
        out.aux = -1.0;
        return true;
    }
    Vec2 a{};
    Vec2 b{};
    if (!segment_endpoints(store_, h1, pick1, a, b)) {
        return false;
    }
    out.a = a;
    out.b = b;
    return true;
}

void GeometryEngine::apply_revcloud_object(const RevcloudObjectCommand& c) {
    if (c.modify) {
        apply_revcloud_modify(c);
        return;
    }
    const EntityHandle h = pick_nearest(c.pick, c.pick_radius);
    if (h.is_null()) {
        report("Revision cloud: no object under the pick.");
        return;
    }
    if (h.kind != EntityKind::Line && h.kind != EntityKind::Arc && h.kind != EntityKind::Circle &&
        h.kind != EntityKind::Polyline && h.kind != EntityKind::Spline) {
        report("Revision cloud: pick a line, arc, circle, polyline or spline to convert.");
        return;
    }
    std::vector<Vec2> flat;
    kernel_.tessellate(store_, h, std::max(tess_tolerance_, 1e-6), flat);
    if (flat.size() < 2) {
        report("Revision cloud: that object has no length.");
        return;
    }
    const bool closed = length(flat.back() - flat.front()) <= 1e-9;
    if (closed) {
        flat.pop_back(); // the loop closes itself; a repeated vertex would make a zero lobe
    }
    std::vector<Vec2> verts;
    std::vector<double> bulges;
    polyline_ops::revcloud_from_path(flat, closed, c.arc_len, false, verts, bulges);
    if (verts.size() < 2) {
        report("Revision cloud: arc length is too large for that object.");
        return;
    }
    const EntityProps* ep = store_.props(h);
    AddPolylineCommand cloud;
    cloud.points = std::move(verts);
    cloud.bulges = std::move(bulges);
    cloud.closed = closed;
    if (c.calligraphy) {
        cloud.widths = polyline_ops::calligraphy_widths(cloud.points, closed);
    }
    cloud.props = ep != nullptr ? *ep : EntityProps{store_.current_layer()};
    // AutoCAD converts the object: the cloud replaces it, as one undo group.
    const Command original = capture_entity(h);
    remove_indexed(h);
    push_erase_item(c.group, h, original);
    const Command cmd = cloud;
    const EntityHandle nh = create_indexed(cmd);
    push_create_item(c.group, nh, cmd);
    selection_ = {nh};
    forget_stretch_windows();
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Converted to a revision cloud of " + std::to_string(cloud.points.size()) + " arcs.");
}

void GeometryEngine::reattach_mtext(AddMTextCommand& m, std::uint8_t attach) const {
    text::reattach_in_box(m.block, attach, text::layout_mtext(m.block, m.content, font_engine_, m.font));
}

int GeometryEngine::match_in_place(Command& target, const MatchPropFilter& filter) const {
    const auto* before = std::get_if<AddMTextCommand>(&target);
    const std::uint8_t was = before != nullptr ? before->block.attach : std::uint8_t{0};
    const int applied = match_properties(*match_source_, target, filter);
    if (auto* m = std::get_if<AddMTextCommand>(&target); m != nullptr && m->block.attach != was) {
        const std::uint8_t now = m->block.attach;
        m->block.attach = was;
        reattach_mtext(*m, now);
    }
    return applied;
}

// JUSTIFYTEXT: the justification changes, the text stays where it is -- its insertion
// point goes to the place the new justification names on it.
void GeometryEngine::apply_justify_text(const JustifyTextCommand& c) {
    prune_selection();
    if (c.justify >= text::kTextJustifyCount) {
        report("JUSTIFYTEXT: no such justification.");
        return;
    }
    std::vector<EntityHandle> out;
    int changed = 0;
    for (const EntityHandle h : selection_) {
        if ((h.kind != EntityKind::Text && h.kind != EntityKind::AttDef && h.kind != EntityKind::MText) ||
            !editable_entity(h)) {
            out.push_back(h);
            continue;
        }
        if (h.kind == EntityKind::MText) {
            // Aligned and Fit do not apply to a paragraph. Left, Center and Right name the
            // baseline, which is the last line's: the bottom of the box.
            constexpr int kAttach[text::kTextJustifyCount] = {6, 7, 8, -1, 4, -1, 0, 1, 2, 3, 4, 5, 6, 7, 8};
            const int attach = kAttach[c.justify];
            const Command original = capture_entity(h);
            Command edited = original;
            auto* m = std::get_if<AddMTextCommand>(&edited);
            if (attach < 0 || m == nullptr) {
                out.push_back(h);
                continue;
            }
            reattach_mtext(*m, static_cast<std::uint8_t>(attach));
            remove_indexed(h);
            push_erase_item(c.group, h, original);
            const EntityHandle nh = create_indexed(edited);
            push_create_item(c.group, nh, edited);
            out.push_back(nh);
            ++changed;
            continue;
        }
        const text::TextFrame f = text::frame_of(store_, *store_.text_like(h));
        Command edited = capture_entity(h);
        const auto rejustify = [&](AddTextCommand& t) {
            text::justify_points(c.justify, f.justify_frame(), f.width(), t.pos, t.align);
            // What Aligned scaled and Fit squeezed is kept as the text's own.
            const TextStyle& style = store_.text_style_of(*store_.text_like(h));
            t.height = f.height;
            t.rotation = f.rotation;
            t.width_factor = c.justify == 5 || style.width_factor <= 0.0
                                 ? 1.0
                                 : f.width_factor / style.width_factor;
            t.justify = c.justify;
        };
        if (auto* t = std::get_if<AddTextCommand>(&edited)) {
            rejustify(*t);
        } else if (auto* a = std::get_if<AddAttDefCommand>(&edited)) {
            rejustify(a->text);
        }
        const Command original = capture_entity(h);
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        const EntityHandle nh = create_indexed(edited);
        push_create_item(c.group, nh, edited);
        out.push_back(nh);
        ++changed;
    }
    selection_ = out;
    if (changed == 0) {
        report("JUSTIFYTEXT: no text in the selection.");
        return;
    }
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(std::to_string(changed) + (changed == 1 ? " text" : " texts") + " justified " +
           text::kJustifyInfo[c.justify].name + ".");
}

// SCALETEXT: each text about a point of its own, so a drawing's texts change size where
// they stand.
void GeometryEngine::apply_scale_text(const ScaleTextCommand& c) {
    prune_selection();
    double match = 0.0;
    if (c.mode == 2) {
        const EntityHandle m = pick_nearest(c.match_pick, c.pick_radius);
        if (m.is_null() || (m.kind != EntityKind::Text && m.kind != EntityKind::AttDef)) {
            report("SCALETEXT: pick a text to match.");
            return;
        }
        match = text::frame_of(store_, *store_.text_like(m)).height;
    }
    if ((c.mode != 2 && !(c.value > 0.0)) || c.base > text::kTextJustifyCount) {
        report("SCALETEXT: the height and the scale factor must be greater than zero.");
        return;
    }
    std::vector<EntityHandle> out;
    int changed = 0;
    for (const EntityHandle h : selection_) {
        if ((h.kind != EntityKind::Text && h.kind != EntityKind::AttDef) || !editable_entity(h)) {
            out.push_back(h);
            continue;
        }
        const TextData& td = *store_.text_like(h);
        const text::TextFrame f = text::frame_of(store_, td);
        const double factor = c.mode == 1 ? c.value : (c.mode == 2 ? match : c.value) / f.height;
        if (!(factor > 0.0)) {
            out.push_back(h);
            continue;
        }
        // The point that stays: the insertion point as it is, or the one a justification
        // names on the text.
        Vec2 base = td.pos;
        if (c.base != 0) {
            Vec2 second{};
            text::justify_points(static_cast<std::uint8_t>(c.base - 1), f.justify_frame(), f.width(), base,
                                 second);
        }
        Command edited = capture_entity(h);
        scale_cmd(edited, base, factor);
        const Command original = capture_entity(h);
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        const EntityHandle nh = create_indexed(edited);
        push_create_item(c.group, nh, edited);
        out.push_back(nh);
        ++changed;
    }
    selection_ = out;
    if (changed == 0) {
        report("SCALETEXT: no text in the selection.");
        return;
    }
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(std::to_string(changed) + (changed == 1 ? " text scaled." : " texts scaled."));
}

// TXT2MTXT: the selected lines, top one first (left one first on a level), become the
// paragraphs of one multiline text standing where the top line stood.
void GeometryEngine::apply_text_to_mtext(const TextToMTextCommand& c) {
    prune_selection();
    struct Line {
        EntityHandle h;
        text::TextFrame f;
        std::string content;
    };
    std::vector<Line> lines;
    std::vector<EntityHandle> kept;
    for (const EntityHandle h : selection_) {
        if (h.kind == EntityKind::Text && editable_entity(h)) {
            const TextData* t = store_.text(h);
            lines.push_back(Line{h, text::frame_of(store_, *t), std::string(store_.string_of(*t))});
        } else {
            kept.push_back(h);
        }
    }
    if (lines.empty()) {
        report("TXT2MTXT: no single-line text in the selection.");
        return;
    }
    // Down the page in the first line's own frame.
    const double rot = lines.front().f.rotation;
    const Vec2 up{-std::sin(rot), std::cos(rot)};
    const Vec2 along{std::cos(rot), std::sin(rot)};
    std::stable_sort(lines.begin(), lines.end(), [&](const Line& a, const Line& b) {
        const double ya = dot(a.f.origin, up);
        const double yb = dot(b.f.origin, up);
        if (std::abs(ya - yb) > 1e-9) {
            return ya > yb;
        }
        return dot(a.f.origin, along) < dot(b.f.origin, along);
    });
    const Line& top = lines.front();
    const TextData top_data = *store_.text(top.h);
    AddMTextCommand m;
    double widest = 0.0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        m.content += (i == 0 ? "" : "\n") + lines[i].content;
        widest = std::max(widest, lines[i].f.width());
    }
    m.block.height = top.f.height;
    m.block.rotation = top.f.rotation;
    m.block.width_factor = top.f.width_factor;
    m.block.width = widest;
    m.block.attach = 0; // top left: the top of the first line
    m.block.pos = top.f.origin + up * top.f.height;
    m.props = top_data.props;
    m.font = std::string(store_.font_name(top_data.font));
    m.group = c.group;
    for (const Line& l : lines) {
        const Command original = capture_entity(l.h);
        remove_indexed(l.h);
        push_erase_item(c.group, l.h, original);
    }
    const Command add = m;
    const EntityHandle nh = create_indexed(add);
    push_create_item(c.group, nh, add);
    kept.push_back(nh);
    selection_ = kept;
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(std::to_string(lines.size()) + (lines.size() == 1 ? " text" : " texts") +
           " converted to 1 multiline text.");
}

void GeometryEngine::apply_fillmode(bool on) {
    if (store_.fillmode() != on) {
        store_.set_fillmode(on);
        dirty_ = true;
        geom_dirty_ = true;
        sel_cache_valid_ = false;
    }
    report(on ? "Fill mode on: wide polylines, solids and hatches are filled."
              : "Fill mode off: wide polylines are outlined and hatches are hidden.");
}

void GeometryEngine::apply_revcloud_reverse(std::uint64_t group) {
    prune_selection();
    std::vector<EntityHandle> out;
    int flipped = 0;
    for (const EntityHandle h : selection_) {
        if (h.kind != EntityKind::Polyline || !store_.is_valid(h)) {
            out.push_back(h);
            continue;
        }
        Command edited = capture_entity(h);
        auto& pc = std::get<AddPolylineCommand>(edited);
        if (pc.bulges.empty()) {
            out.push_back(h);
            continue;
        }
        for (double& b : pc.bulges) {
            b = -b;
        }
        const Command original = capture_entity(h);
        remove_indexed(h);
        push_erase_item(group, h, original);
        const EntityHandle nh = create_indexed(edited);
        push_create_item(group, nh, edited);
        out.push_back(nh);
        ++flipped;
    }
    selection_ = out;
    if (flipped == 0) {
        report("Reverse direction: no revision cloud is selected.");
        return;
    }
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Reversed the arc direction.");
}

void GeometryEngine::apply_explode(std::uint64_t group, bool burst, const NestedCopyCommand* ncopy) {
    prune_selection();
    if (selection_.empty()) {
        report("Nothing selected to explode.");
        return;
    }
    // Each kind contributes its components to `parts`; the shared tail swaps them in.
    std::vector<Command> parts;
    const auto line = [&](Vec2 a, Vec2 b, const EntityProps& pr) {
        if (length(b - a) > 1e-12) {
            parts.push_back(AddLineCommand{a, b, 0, pr});
        }
    };
    const auto lines_from_pairs = [&](const std::vector<Vec2>& segs, const EntityProps& pr) {
        for (std::size_t i = 0; i + 1 < segs.size(); i += 2) {
            line(segs[i], segs[i + 1], pr);
        }
    };
    // AutoCAD makes 2D SOLIDs of filled arrowheads; the nearest thing here is a SOLID
    // hatch per triangle, which renders and plots as the same filled shape.
    const auto solids_from_tris = [&](const std::vector<Vec2>& tris, const EntityProps& pr) {
        for (std::size_t i = 0; i + 2 < tris.size(); i += 3) {
            AddHatchCommand hc;
            hc.loops = {{tris[i], tris[i + 1], tris[i + 2]}};
            hc.pattern_name = "SOLID";
            hc.props = pr;
            parts.push_back(std::move(hc));
        }
    };
    const auto text = [&](std::string content, Vec2 pos, double h, double rot, std::uint8_t just,
                          std::string font, const EntityProps& pr, Vec2 align = {},
                          double width_factor = 1.0) {
        if (content.empty()) {
            return;
        }
        AddTextCommand tc;
        tc.pos = pos;
        tc.height = h;
        tc.rotation = rot;
        tc.justify = just;
        tc.content = std::move(content);
        tc.props = pr;
        tc.font = std::move(font);
        tc.align = align;
        tc.width_factor = width_factor;
        parts.push_back(std::move(tc));
    };
    // Polyline vertices + bulges -> lines and arcs along the centre line: the widths are
    // what AutoCAD discards here (and says so).
    const auto explode_polyline = [&](const std::vector<Vec2>& pts, const std::vector<double>& bulges,
                                      bool closed, const EntityProps& pr) {
        const std::size_t n = pts.size();
        const std::size_t segs = closed ? n : (n > 0 ? n - 1 : 0);
        for (std::size_t i = 0; i < segs; ++i) {
            const Vec2 a = pts[i];
            const Vec2 b = pts[(i + 1) % n];
            const double bulge = i < bulges.size() ? bulges[i] : 0.0;
            if (bulge == 0.0) {
                line(a, b, pr);
                continue;
            }
            const BulgeArc arc = arc_from_bulge(a, b, bulge);
            if (arc.radius <= 1e-12) {
                line(a, b, pr);
                continue;
            }
            // Arcs are stored CCW from start to end: a CW bulge runs from b back to a.
            if (arc.sweep > 0.0) {
                parts.push_back(AddArcCommand{arc.center, arc.radius, arc.a0, arc.a0 + arc.sweep, 0, pr});
            } else {
                parts.push_back(AddArcCommand{arc.center, arc.radius, arc.a0 + arc.sweep, arc.a0, 0, pr});
            }
        }
    };

    std::vector<EntityHandle> exploded;
    int skipped = 0;
    bool lost_width = false;
    for (const EntityHandle h : selection_) {
        if (!store_.is_valid(h) || !selectable(h)) {
            continue;
        }
        const std::size_t before = parts.size();
        switch (h.kind) {
        case EntityKind::MLine: {
            // Lines for the elements (each in its colour and linetype: ByLayer and ByBlock as
            // the multiline's own), lines and arcs for the caps and joints.
            const MLineData* m = store_.mline(h);
            static const MLineStyle kStandard{};
            const MLineStyle* st = store_.mline_style(m->style);
            const MLineStyle& style = st != nullptr ? *st : kStandard;
            const mline::Geometry g = mline::geometry(*m, style);
            for (const mline::Geometry::Piece& piece : g.pieces) {
                const MLineElement& el = style.elements[piece.element];
                EntityProps pr = m->props;
                if (el.color_mode == 0) {
                    pr.color = el.color;
                    pr.set_color_by_layer(false);
                } else if (el.color_mode == 1) {
                    pr.set_color_by_layer(true);
                }
                if (el.linetype_mode == 0) {
                    pr.linetype = el.linetype;
                    pr.set_linetype_by_layer(false);
                } else if (el.linetype_mode == 1) {
                    pr.set_linetype_by_layer(true);
                }
                line(piece.a, piece.b, pr);
            }
            lines_from_pairs(g.lines, m->props);
            for (const mline::Geometry::Arc& a : g.arcs) {
                parts.push_back(AddArcCommand{a.center, a.radius, a.start, a.end, 0, m->props});
            }
            break;
        }
        case EntityKind::Polyline: {
            const PolylineData* pl = store_.polyline(h);
            const std::span<const Vec2> v = store_.vertices_of(*pl);
            const std::span<const double> bg = store_.bulges_of(*pl);
            explode_polyline(std::vector<Vec2>(v.begin(), v.end()),
                             std::vector<double>(bg.begin(), bg.end()), pl->closed, pl->props);
            lost_width = lost_width || pline::has_width(store_.widths_of(*pl));
            break;
        }
        case EntityKind::Insert: {
            // One grouping level: the block's members come out as their own kinds, placed
            // by the insert's transform; a nested insert stays an insert, transformed.
            const InsertData* in = store_.insert(h);
            if (in->block >= store_.blocks().size()) {
                break;
            }
            const BlockDef& def = store_.blocks()[in->block];
            const double cs = std::cos(in->rotation);
            const double sn = std::sin(in->rotation);
            const auto xf = [&](Vec2 p) {
                const double lx = (p.x - def.base.x) * in->scale_x;
                const double ly = (p.y - def.base.y) * in->scale_y;
                return Vec2{in->pos.x + lx * cs - ly * sn, in->pos.y + lx * sn + ly * cs};
            };
            const bool uniform = std::abs(in->scale_x - in->scale_y) < 1e-12 && in->scale_x > 0.0;
            const double us = std::abs(in->scale_x);
            for (const LineData& l : def.content.lines) {
                line(xf(l.a), xf(l.b), l.props);
            }
            for (const CircleData& ci : def.content.circles) {
                if (uniform) {
                    parts.push_back(AddCircleCommand{xf(ci.center), ci.radius * us, 0, ci.props});
                } else {
                    std::vector<Vec2> ring; // a non-uniform scale makes it an ellipse: approximate
                    for (int k = 0; k < 64; ++k) {
                        const double a = kTwoPi * static_cast<double>(k) / 64.0;
                        ring.push_back(xf({ci.center.x + ci.radius * std::cos(a),
                                           ci.center.y + ci.radius * std::sin(a)}));
                    }
                    AddPolylineCommand pc;
                    pc.points = std::move(ring);
                    pc.closed = true;
                    pc.props = ci.props;
                    parts.push_back(std::move(pc));
                }
            }
            for (const ArcData& ar : def.content.arcs) {
                if (uniform) {
                    parts.push_back(AddArcCommand{xf(ar.center), ar.radius * us,
                                                  ar.start_angle + in->rotation,
                                                  ar.end_angle + in->rotation, 0, ar.props});
                } else {
                    double sweep = ar.end_angle - ar.start_angle;
                    while (sweep <= 0.0) {
                        sweep += kTwoPi;
                    }
                    std::vector<Vec2> run;
                    const int nseg = std::max(8, static_cast<int>(sweep / (kPi / 16.0)));
                    for (int k = 0; k <= nseg; ++k) {
                        const double a = ar.start_angle + sweep * static_cast<double>(k) / nseg;
                        run.push_back(xf({ar.center.x + ar.radius * std::cos(a),
                                          ar.center.y + ar.radius * std::sin(a)}));
                    }
                    AddPolylineCommand pc;
                    pc.points = std::move(run);
                    pc.props = ar.props;
                    parts.push_back(std::move(pc));
                }
            }
            for (const BlockPolyline& bp : def.content.polylines) {
                AddPolylineCommand pc;
                for (const Vec2& q : bp.verts) {
                    pc.points.push_back(xf(q));
                }
                pc.bulges = bp.bulges; // a bulge is scale-invariant under uniform scale
                if (!uniform && !pc.bulges.empty()) {
                    pc.bulges.clear(); // arcs do not survive a non-uniform scale exactly
                }
                pc.closed = bp.closed;
                pc.props = bp.props;
                pc.widths = bp.widths;
                for (double& w : pc.widths) {
                    w *= (std::abs(in->scale_x) + std::abs(in->scale_y)) * 0.5;
                }
                pc.elevation = bp.elevation;
                pc.thickness = bp.thickness;
                parts.push_back(std::move(pc));
            }
            for (const BlockText& bt : def.content.texts) {
                text(bt.content, xf(bt.pos), bt.height * us, bt.rotation + in->rotation, bt.justify,
                     std::string{}, bt.props, xf(bt.align), bt.width_factor);
            }
            const std::vector<std::string> values = burst ? store_.insert_attribs(*in) : std::vector<std::string>{};
            for (std::size_t ai = 0; ai < def.content.attdefs.size(); ++ai) {
                const BlockAttDef& ba = def.content.attdefs[ai];
                if (burst) {
                    // BURST: the attribute as text with this reference's value; a hidden one goes.
                    if ((ba.flags & 1u) == 0) {
                        text(ai < values.size() ? values[ai] : ba.def, xf(ba.text.pos), ba.text.height * us,
                             ba.text.rotation + in->rotation, ba.text.justify, std::string{}, ba.text.props,
                             xf(ba.text.align), ba.text.width_factor);
                    }
                    continue;
                }
                // As in AutoCAD, an exploded attribute is its definition again (the tag
                // shows; the value is dropped).
                AddAttDefCommand ac;
                ac.text = AddTextCommand{xf(ba.text.pos), ba.text.height * us,
                                         ba.text.rotation + in->rotation, ba.text.justify, ba.tag, 0,
                                         ba.text.props};
                ac.text.align = xf(ba.text.align);
                ac.text.width_factor = ba.text.width_factor;
                ac.prompt = ba.prompt;
                ac.def = ba.def;
                ac.flags = ba.flags;
                parts.push_back(std::move(ac));
            }
            for (const BlockMText& bm : def.content.mtexts) {
                AddMTextCommand mc;
                mc.block = bm.block;
                mc.block.pos = xf(bm.block.pos);
                mc.block.height *= us;
                mc.block.width *= us;
                mc.block.rotation += in->rotation;
                mc.content = bm.content;
                mc.props = bm.props;
                mc.font = std::string(store_.font_name(bm.block.font));
                parts.push_back(std::move(mc));
            }
            for (const InsertData& sub : def.content.inserts) {
                parts.push_back(AddInsertCommand{sub.block, xf(sub.pos), sub.scale_x * in->scale_x,
                                                 sub.scale_y * in->scale_y,
                                                 sub.rotation + in->rotation, 0, sub.props,
                                                 store_.insert_attribs(sub)});
            }
            for (const BlockHatch& bh : def.content.hatches) {
                AddHatchCommand hc;
                for (const std::vector<Vec2>& loop : bh.loops) {
                    std::vector<Vec2> placed;
                    placed.reserve(loop.size());
                    for (const Vec2& p : loop) {
                        placed.push_back(xf(p));
                    }
                    hc.loops.push_back(std::move(placed));
                }
                hc.pattern_name = bh.pattern_name;
                hc.pattern_scale = bh.pattern_scale * std::abs(in->scale_x);
                hc.pattern_angle = bh.pattern_angle + in->rotation;
                hc.pattern_origin = xf(bh.pattern_origin);
                hc.props = bh.props;
                hc.color2 = bh.color2;
                hc.iso = bh.iso;
                parts.push_back(std::move(hc));
            }
            for (const MLineData& bm : def.content.mlines) {
                AddMLineCommand mc;
                for (const Vec2& p : bm.vertices) {
                    mc.points.push_back(xf(p));
                }
                mc.closed = bm.closed;
                mc.style = bm.style;
                // Its offsets and gaps scale with the reference; a mirrored one turns its
                // sides over, as MIRROR does.
                mc.scale = bm.scale * us * (in->scale_x * in->scale_y < 0.0 ? -1.0 : 1.0);
                mc.justification = bm.justification;
                mc.props = bm.props;
                mc.breaks = bm.breaks;
                for (auto& seg : mc.breaks) {
                    for (auto& el : seg) {
                        for (double& d : el) {
                            d *= us;
                        }
                    }
                }
                mc.no_start_caps = bm.no_start_caps;
                mc.no_end_caps = bm.no_end_caps;
                parts.push_back(std::move(mc));
            }
            break;
        }
        case EntityKind::Dimension: {
            const DimData* d = store_.dimension(h);
            const DimStyle* st = store_.dimstyle(d->style);
            const DimGeometry g = compute_dim_geometry(*d, st != nullptr ? *st : DimStyle{}, Rgb{},
                                                       store_.dim_text_parts(*d));
            lines_from_pairs(g.ext_lines, d->props);
            lines_from_pairs(g.dim_lines, d->props);
            lines_from_pairs(g.arrow_lines, d->props);
            solids_from_tris(g.arrow_fills, d->props);
            if (!g.runs.empty()) {
                for (const DimGeometry::TextRun& r : g.runs) { // a DIMTFAC tolerance: each piece a text
                    text(r.text, r.pos, r.height, g.text_rotation, static_cast<std::uint8_t>(text::Justify::Left),
                         std::string{}, d->props);
                }
            } else {
                text(g.label, g.text_pos, g.text_height, g.text_rotation,
                     static_cast<std::uint8_t>(g.text_justify), std::string{}, d->props);
                text(g.label2, g.label2_pos, g.text_height, g.text_rotation,
                     static_cast<std::uint8_t>(g.text_justify), std::string{}, d->props);
            }
            break;
        }
        case EntityKind::Leader: {
            const LeaderData* l = store_.leader(h);
            const DimStyle* st = store_.dimstyle(l->style);
            const DimStyle s = apply_dim_overrides(st != nullptr ? *st : DimStyle{}, l->overrides);
            line(l->tip, l->knee, l->props);
            std::vector<Vec2> af;
            std::vector<Vec2> al;
            append_arrowhead(af, al, l->tip, l->knee - l->tip, s.arrow_size,
                             static_cast<ArrowType>(s.arrow_type));
            lines_from_pairs(al, l->props);
            solids_from_tris(af, l->props);
            text(std::string(store_.string_of(*l)), l->knee + Vec2{s.arrow_size * 0.4, 0.0},
                 l->text_height, 0.0, 0, std::string(store_.font_name(l->font)), l->props);
            break;
        }
        case EntityKind::MLeader: {
            const MLeaderData* m = store_.mleader(h);
            const DimStyle* st = store_.dimstyle(m->style);
            const DimStyle s = apply_dim_overrides(st != nullptr ? *st : DimStyle{}, m->overrides);
            const std::span<const Vec2> v = store_.vertices_of(*m);
            for (std::size_t i = 1; i < v.size(); ++i) {
                line(v[i - 1], v[i], m->props);
            }
            if (v.size() >= 2) {
                std::vector<Vec2> af;
                std::vector<Vec2> al;
                append_arrowhead(af, al, v[0], v[1] - v[0], s.arrow_size,
                                 static_cast<ArrowType>(s.arrow_type));
                lines_from_pairs(al, m->props);
                solids_from_tris(af, m->props);
            }
            const Vec2 attach = mleader_attach(v, m->leader_flags);
            for (const Vec2& tip : store_.extra_tips_of(*m)) { // MLEADEREDIT's added leaders
                line(tip, attach, m->props);
                std::vector<Vec2> af;
                std::vector<Vec2> al;
                append_arrowhead(af, al, tip, attach - tip, s.arrow_size, static_cast<ArrowType>(s.arrow_type));
                lines_from_pairs(al, m->props);
                solids_from_tris(af, m->props);
            }
            if (m->content == 1) {
                // Block content (#61): its blocks, references with their attribute values.
                for (const InsertData& item : mleader_block_items(store_, *m)) {
                    AddInsertCommand ic;
                    ic.block = item.block;
                    ic.pos = item.pos;
                    ic.scale_x = item.scale_x;
                    ic.scale_y = item.scale_y;
                    ic.rotation = item.rotation;
                    ic.props = m->props;
                    ic.attribs = store_.insert_attribs(item);
                    parts.push_back(std::move(ic));
                }
                break;
            }
            AddMTextCommand mc;
            mc.block = m->text;
            mc.content = std::string(store_.string_of(m->text));
            mc.props = m->props;
            mc.font = std::string(store_.font_name(m->text.font));
            parts.push_back(std::move(mc));
            break;
        }
        case EntityKind::Hatch: {
            const HatchData* hd = store_.hatch(h);
            const std::vector<std::vector<Vec2>> loops = store_.hatch_loops(*hd);
            const std::string_view pname = store_.string_of(*hd);
            if (const hatch::Pattern* pat = pname == "SOLID" ? nullptr : store_.pattern(pname)) {
                std::vector<hatch::Segment> segs;
                hatch::generate_pattern_segments(loops, *pat, store_.hatch_pattern_scale(*hd), hd->pattern_angle,
                                                 hd->pattern_origin, segs);
                for (const hatch::Segment& sg : segs) {
                    line(sg.a, sg.b, hd->props);
                }
            } else if (pname == "WIPEOUT") {
                // A wipeout: the lines of its frame, as AutoCAD leaves them.
                for (const std::vector<Vec2>& loop : loops) {
                    for (std::size_t i = 0; i < loop.size() && loop.size() >= 2; ++i) {
                        line(loop[i], loop[(i + 1) % loop.size()], hd->props);
                    }
                }
            } else {
                // A filled region has no lines to hand back; its boundary is what remains.
                for (const std::vector<Vec2>& loop : loops) {
                    if (loop.size() >= 2) {
                        AddPolylineCommand pc;
                        pc.points = loop;
                        pc.closed = true;
                        pc.props = hd->props;
                        parts.push_back(std::move(pc));
                    }
                }
            }
            break;
        }
        case EntityKind::MText: {
            const MTextData* m = store_.mtext(h);
            const std::string_view font = store_.font_name(m->text.font);
            const text::MTextLayout lay = text::layout_mtext(m->text, store_.string_of(m->text),
                                                             store_.font_engine(), font);
            for (const text::MTextLine& ln : lay.lines) {
                text(ln.text, ln.origin, m->text.height, m->text.rotation, 0, std::string(font),
                     m->props);
            }
            break;
        }
        case EntityKind::Table: {
            const TableData* td = store_.table(h);
            const TableStyle* st = store_.table_style(td->style);
            const TableStyle style = st != nullptr ? *st : TableStyle{};
            const TableGeometry g = compute_table_geometry(
                *td, store_.table_cell_views(*td), store_.table_col_widths(*td),
                store_.table_row_heights(*td), style, Rgb{});
            lines_from_pairs(g.lines, table_component_props(td->props, style, false));
            const EntityProps text_props = table_component_props(td->props, style, true);
            for (const TableTextLine& label : g.text_lines) {
                if (!label.text.empty()) {
                    text(label.text_source(), label.pos, label.height, g.rotation, 0, std::string{}, text_props);
                }
            }
            break;
        }
        case EntityKind::Point:
        case EntityKind::Line:
        case EntityKind::Circle:
        case EntityKind::Arc:
        case EntityKind::Spline:
        case EntityKind::Text:
        case EntityKind::Fcf:
        case EntityKind::Datum:
        case EntityKind::Image:
        case EntityKind::Viewport:
        case EntityKind::Xline:
        case EntityKind::Ellipse:
        case EntityKind::AttDef:
            break; // already simple, or nothing meaningful to break into
        }
        if (parts.size() > before) {
            exploded.push_back(h);
        } else {
            ++skipped;
        }
    }
    if (exploded.empty()) {
        report("Nothing to explode: the selection holds only simple objects.");
        return;
    }
    std::vector<EntityHandle> result;
    if (ncopy != nullptr) {
        // NCOPY: the part under the pick, found by placing each a moment and measuring.
        std::size_t best = parts.size();
        double best_d = 0.0;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            const EntityHandle th = create_indexed(parts[i]);
            Vec2 cp{};
            if (kernel_.closest_point(store_, th, ncopy->pick, cp)) {
                const double dd = length(cp - ncopy->pick);
                if (best == parts.size() || dd < best_d) {
                    best = i;
                    best_d = dd;
                }
            }
            remove_indexed(th);
        }
        if (best == parts.size() || best_d > std::max(ncopy->radius, 1e-9) * 4.0) {
            report("No object inside the block reference there.");
            return;
        }
        if (ncopy->list) {
            // XLIST: what the object is, and its properties as the block holds them.
            Command probe = parts[best];
            std::string kind = "Object";
            std::visit(
                [&](const auto& x) {
                    using P = std::decay_t<decltype(x)>;
                    if constexpr (std::is_same_v<P, AddLineCommand>) {
                        kind = "Line";
                    } else if constexpr (std::is_same_v<P, AddCircleCommand>) {
                        kind = "Circle";
                    } else if constexpr (std::is_same_v<P, AddArcCommand>) {
                        kind = "Arc";
                    } else if constexpr (std::is_same_v<P, AddPolylineCommand>) {
                        kind = "Polyline";
                    } else if constexpr (std::is_same_v<P, AddTextCommand>) {
                        kind = "Text";
                    } else if constexpr (std::is_same_v<P, AddMTextCommand>) {
                        kind = "MText";
                    } else if constexpr (std::is_same_v<P, AddInsertCommand>) {
                        kind = "Block Reference";
                    }
                },
                probe);
            EntityProps pr{};
            modify_cmd_props(probe, [&](EntityProps& p) { pr = p; });
            const InsertData* in = store_.insert(exploded.front());
            const BlockDef* bd = in != nullptr ? store_.block(in->block) : nullptr;
            const std::string layer = pr.layer < store_.layers().size() ? store_.layers()[pr.layer].name : "0";
            const std::string color = pr.color_by_layer() ? "BYLAYER"
                                                          : std::to_string(pr.color.r) + "," + std::to_string(pr.color.g) +
                                                                "," + std::to_string(pr.color.b);
            const std::string ltype =
                pr.linetype_by_layer() ? std::string("BYLAYER") : store_.linetype_name(pr.linetype);
            report("Object: " + kind + "  Block name: " + (bd != nullptr ? bd->name : std::string()) + "  Layer: " + layer +
                   "  Color: " + color + "  Linetype: " + ltype);
            return;
        }
        Command part = parts[best];
        translate_cmd(part, ncopy->offset);
        const EntityHandle nh = create_indexed(part);
        push_create_item(group, nh, part);
        selection_ = {nh};
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
        report("1 object copied out of the block reference.");
        return;
    }
    for (const EntityHandle h : exploded) {
        const Command original = capture_entity(h);
        remove_indexed(h);
        push_erase_item(group, h, original);
    }
    for (const Command& part : parts) {
        const EntityHandle nh = create_indexed(part);
        push_create_item(group, nh, part);
        result.push_back(nh);
    }
    selection_ = result;
    forget_stretch_windows();
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    std::string msg = "Exploded " + std::to_string(exploded.size()) +
                      (exploded.size() == 1 ? " object into " : " objects into ") +
                      std::to_string(parts.size()) + ".";
    if (skipped > 0) {
        msg += " " + std::to_string(skipped) + " could not be exploded.";
    }
    if (lost_width) {
        msg += " Exploding this polyline has lost width information. The UNDO command will restore it.";
    }
    report(msg);
}

std::string GeometryEngine::fmt_len(double v) const {
    return units::format_length(v, store_.units());
}

std::string GeometryEngine::fmt_ang(double radians) const {
    return units::format_angle(radians, store_.units());
}

void GeometryEngine::collect_purge_candidates(RenderSnapshot::PurgeCandidates& out) const {
    out = RenderSnapshot::PurgeCandidates{};
    for (std::size_t i = 1; i < store_.layer_count(); ++i) {
        if (!store_.layer_in_use(static_cast<std::uint16_t>(i))) {
            out.layers.push_back(store_.layers()[i].name);
        }
    }
    for (std::size_t i = 1; i < store_.dimstyles().size(); ++i) {
        if (!store_.dimstyle_in_use(static_cast<std::uint16_t>(i)) && i != store_.current_dimstyle()) {
            out.dimstyles.push_back(store_.dimstyles()[i].name);
        }
    }
    for (std::size_t i = 1; i < store_.table_styles().size(); ++i) {
        if (!store_.table_style_in_use(static_cast<std::uint16_t>(i)) && i != store_.current_table_style()) {
            out.tablestyles.push_back(store_.table_styles()[i].name);
        }
    }
    for (std::size_t i = 0; i < store_.block_count(); ++i) {
        if (!store_.block_in_use(static_cast<std::uint16_t>(i))) {
            out.blocks.push_back(store_.block(static_cast<std::uint16_t>(i))->name);
        }
    }
    for (std::size_t i = 0; i < store_.image_defs().size(); ++i) {
        if (!store_.image_def_in_use(static_cast<std::uint16_t>(i))) {
            const ImageDef& d = store_.image_defs()[i];
            out.images.push_back(d.source.empty() ? "image " + std::to_string(i) : d.source);
        }
    }
    for (std::size_t i = 1; i < store_.text_styles().size(); ++i) {
        if (!store_.text_style_in_use(static_cast<std::uint16_t>(i))) {
            out.textstyles.push_back(store_.text_styles()[i].name);
        }
    }
    for (const EntityGroup& g : store_.groups()) {
        bool alive = false;
        for (const EntityHandle m : g.members) {
            alive = alive || store_.is_valid(m);
        }
        if (!alive) {
            out.groups.push_back(g.name);
        }
    }
    std::vector<Vec2> pts;
    for (const EntityHandle h : all_live()) {
        switch (h.kind) {
        case EntityKind::Line:
        case EntityKind::Arc:
        case EntityKind::Circle:
        case EntityKind::Polyline:
        case EntityKind::Spline:
        case EntityKind::Ellipse:
            pts.clear();
            kernel_.tessellate(store_, h, kDefaultTessTolerance, pts);
            if (pts.size() < 2 || path_length(pts, false) < 1e-9) {
                ++out.zero_length;
            }
            break;
        case EntityKind::Text:
            if (blank(store_.string_of(*store_.text(h)))) {
                ++out.empty_text;
            }
            break;
        case EntityKind::MText:
            if (blank(store_.string_of(store_.mtext(h)->text))) {
                ++out.empty_text;
            }
            break;
        default:
            break;
        }
    }
}

void GeometryEngine::apply_purge(const PurgeCommand& c) {
    // Walk each table BACKWARDS: a removal reindexes every reference above the slot it
    // drops, so going down means the indices still to be examined never move under us.
    const bool all = c.what == 0;
    const bool any_name = c.name.empty() || c.name == "*";
    const auto wanted = [&](const std::string& n) { return any_name || glob_match(c.name, n); };
    if (c.list_only) {
        RenderSnapshot::PurgeCandidates cand;
        collect_purge_candidates(cand);
        std::string out;
        const auto section = [&](std::uint8_t what, const char* title, const std::vector<std::string>& names) {
            if (!all && c.what != what) {
                return;
            }
            std::string list;
            for (const std::string& n : names) {
                if (wanted(n)) {
                    list += (list.empty() ? "" : ", ") + n;
                }
            }
            if (!list.empty()) {
                out += std::string(out.empty() ? "" : "\n") + title + ": " + list;
            }
        };
        section(1, "Unused blocks", cand.blocks);
        section(2, "Unused dimension styles", cand.dimstyles);
        section(3, "Empty groups", cand.groups);
        section(4, "Unused layers", cand.layers);
        section(5, "Unused table styles", cand.tablestyles);
        section(6, "Unused images", cand.images);
        section(7, "Unused text styles", cand.textstyles);
        if ((all || c.what == 8) && cand.zero_length > 0) {
            out += std::string(out.empty() ? "" : "\n") + "Zero-length geometry: " + std::to_string(cand.zero_length);
        }
        if ((all || c.what == 9) && cand.empty_text > 0) {
            out += std::string(out.empty() ? "" : "\n") + "Empty text objects: " + std::to_string(cand.empty_text);
        }
        report(out.empty() ? "No unused objects found." : out);
        return;
    }
    int layers = 0;
    int dimstyles = 0;
    int tstyles = 0;
    int blocks = 0;
    int images = 0;
    int groups = 0;
    int tstyles_text = 0;
    int zero = 0;
    int empty = 0;
    if (all || c.what == 4) {
        for (std::size_t i = store_.layer_count(); i-- > 1;) {
            if (wanted(store_.layers()[i].name)) {
                if (store_.remove_layer(static_cast<std::uint16_t>(i))) {
                    forget_layer(static_cast<std::uint16_t>(i));
                    ++layers;
                }
            }
        }
    }
    if (all || c.what == 2) {
        for (std::size_t i = store_.dimstyles().size(); i-- > 1;) {
            if (wanted(store_.dimstyles()[i].name)) {
                dimstyles += store_.remove_dimstyle(static_cast<std::uint16_t>(i)) ? 1 : 0;
            }
        }
    }
    if (all || c.what == 5) {
        for (std::size_t i = store_.table_styles().size(); i-- > 1;) {
            if (wanted(store_.table_styles()[i].name)) {
                tstyles += store_.remove_table_style(static_cast<std::uint16_t>(i)) ? 1 : 0;
            }
        }
    }
    if (all || c.what == 1) {
        // Repeat until stable: a block only referenced from another unused block frees
        // up once that block is gone.
        for (bool again = true; again;) {
            again = false;
            for (std::size_t i = store_.block_count(); i-- > 0;) {
                if (wanted(store_.block(static_cast<std::uint16_t>(i))->name) &&
                    store_.remove_block(static_cast<std::uint16_t>(i))) {
                    ++blocks;
                    again = true;
                }
            }
        }
    }
    if (all || c.what == 6) {
        for (std::size_t i = store_.image_defs().size(); i-- > 0;) {
            const ImageDef& d = store_.image_defs()[i];
            if (wanted(d.source.empty() ? "image " + std::to_string(i) : d.source)) {
                images += store_.remove_image_def(static_cast<std::uint16_t>(i)) ? 1 : 0;
            }
        }
    }
    if (all || c.what == 7) {
        for (std::size_t i = store_.text_styles().size(); i-- > 1;) {
            if (wanted(store_.text_styles()[i].name)) {
                tstyles_text += store_.remove_text_style(static_cast<std::uint16_t>(i)) ? 1 : 0;
            }
        }
    }
    if (all || c.what == 3) {
        std::vector<EntityGroup> kept;
        for (const EntityGroup& g : store_.groups()) {
            bool alive = false;
            for (const EntityHandle m : g.members) {
                alive = alive || store_.is_valid(m);
            }
            if (alive || !wanted(g.name)) {
                kept.push_back(g);
            } else {
                ++groups;
            }
        }
        if (groups > 0) {
            store_.set_groups(std::move(kept));
        }
    }
    if (all || c.what == 8 || c.what == 9) {
        std::vector<Vec2> pts;
        std::vector<Command> gone;
        for (const EntityHandle h : all_live()) {
            bool drop = false;
            if (all || c.what == 8) {
                switch (h.kind) {
                case EntityKind::Line:
                case EntityKind::Arc:
                case EntityKind::Circle:
                case EntityKind::Polyline:
                case EntityKind::Spline:
                case EntityKind::Ellipse:
                    pts.clear();
                    kernel_.tessellate(store_, h, kDefaultTessTolerance, pts);
                    drop = pts.size() < 2 || path_length(pts, false) < 1e-9;
                    if (drop) {
                        ++zero;
                    }
                    break;
                default:
                    break;
                }
            }
            if (!drop && (all || c.what == 9)) {
                if (h.kind == EntityKind::Text) {
                    drop = blank(store_.string_of(*store_.text(h)));
                } else if (h.kind == EntityKind::MText) {
                    drop = blank(store_.string_of(store_.mtext(h)->text));
                }
                if (drop) {
                    ++empty;
                }
            }
            if (drop) {
                Command restore = capture_entity(h);
                sel_remove(h);
                remove_indexed(h);
                push_erase_item(c.group, h, std::move(restore));
            }
        }
        if (zero + empty > 0) {
            redo_.clear();
        }
    }
    const int total = layers + dimstyles + tstyles + blocks + images + groups + tstyles_text + zero + empty;
    if (total == 0) {
        report("Purge: nothing to purge.");
        return;
    }
    // Indices moved, so every cached AABB key is stale in the same way a layer change
    // is; a full re-publish is the cheapest correct answer.
    geom_dirty_ = true;
    dirty_ = true;
    std::string msg = "Purged";
    const auto part = [&](int n, const char* one, const char* many) {
        if (n > 0) {
            msg += " " + std::to_string(n) + " " + (n == 1 ? one : many) + ",";
        }
    };
    part(layers, "layer", "layers");
    part(dimstyles, "dimension style", "dimension styles");
    part(tstyles, "table style", "table styles");
    part(blocks, "block", "blocks");
    part(images, "image definition", "image definitions");
    part(groups, "group", "groups");
    part(tstyles_text, "text style", "text styles");
    part(zero, "zero-length object", "zero-length objects");
    part(empty, "empty text object", "empty text objects");
    msg.back() = '.';
    report(msg);
}

// AUDIT: every reference an entity carries must point inside its table; every entity
// must have the shape its kind requires. Findings are counted; with `fix`, a bad
// reference is reset to the default entry (a re-create, one undo group), a degenerate
// entity or one referencing a missing definition is erased, and dead group members
// are dropped. The report follows AutoCAD's AUDIT wording.
// BLOCK: the selection becomes a definition. Block content is kept in WORLD
// coordinates with the picked base point as the definition's base, so replacing the
// originals with one insert AT that base (scale 1, rotation 0) leaves every stroke where
// it was -- the insert transform is world = pos + R(S(local - base)). One undo group.
namespace {
void collect_block_content_from(const GeometryStore& st, const std::vector<EntityHandle>& handles,
                                BlockContent& content, std::vector<EntityHandle>& taken,
                                int& skipped) {
    for (const EntityHandle h : handles) {
        switch (h.kind) {
        case EntityKind::Line:
            content.lines.push_back(*st.line(h));
            break;
        case EntityKind::Circle:
            content.circles.push_back(*st.circle(h));
            break;
        case EntityKind::Arc:
            content.arcs.push_back(*st.arc(h));
            break;
        case EntityKind::Polyline: {
            const PolylineData* pl = st.polyline(h);
            const auto v = st.vertices_of(*pl);
            const auto b = st.bulges_of(*pl);
            const auto w = st.widths_of(*pl);
            content.polylines.push_back(BlockPolyline{std::vector<Vec2>(v.begin(), v.end()),
                                                          std::vector<double>(b.begin(), b.end()),
                                                          pl->closed, pl->props,
                                                          std::vector<double>(w.begin(), w.end()),
                                                          pl->elevation, pl->thickness});
            break;
        }
        case EntityKind::Hatch: {
            const HatchData* hd = st.hatch(h);
            content.hatches.push_back(BlockHatch{st.hatch_loops(*hd), std::string(st.string_of(*hd)),
                                                 hd->pattern_scale, hd->pattern_angle, hd->pattern_origin,
                                                 hd->props, hd->color2, hd->iso});
            break;
        }
        case EntityKind::Text: {
            const TextData* t = st.text(h);
            content.texts.push_back(BlockText{t->pos, t->height, t->rotation, t->justify,
                                                  std::string(st.string_of(*t)), t->props, t->align,
                                                  t->width_factor});
            break;
        }
        case EntityKind::AttDef: {
            // The definition joins the block as an attribute: INSERT will ask its prompt.
            const AttDefData* a = st.attdef(h);
            content.attdefs.push_back(
                BlockAttDef{BlockText{a->text.pos, a->text.height, a->text.rotation, a->text.justify,
                                      std::string(), a->text.props, a->text.align,
                                      a->text.width_factor},
                            std::string(st.string_of(a->text)),
                            std::string(st.attdef_prompt(*a)),
                            std::string(st.attdef_default(*a)), a->flags});
            break;
        }
        case EntityKind::MText: {
            const MTextData* m = st.mtext(h);
            content.mtexts.push_back(
                BlockMText{m->text, std::string(st.string_of(m->text)), m->props});
            break;
        }
        case EntityKind::Insert:
            content.inserts.push_back(*st.insert(h)); // nests
            break;
        case EntityKind::MLine:
            content.mlines.push_back(*st.mline(h));
            break;
        case EntityKind::Point:
        case EntityKind::Spline:
        case EntityKind::Dimension:
        case EntityKind::Leader:
        case EntityKind::MLeader:
        case EntityKind::Fcf:
        case EntityKind::Datum:
        case EntityKind::Image:
        case EntityKind::Viewport:
        case EntityKind::Table:
        case EntityKind::Xline:
        case EntityKind::Ellipse:
            ++skipped; // the block content cannot hold this kind yet: left in place
            continue;
        }
        taken.push_back(h);
    }
}

/// Every live model-space entity of the kinds a block can hold, in arena order.
std::vector<EntityHandle> block_material(const GeometryStore& st) {
    std::vector<EntityHandle> out;
    const auto collect = [&](const auto& arena, EntityKind kind) {
        for (std::uint32_t i = 0; i < arena.slot_count(); ++i) {
            if (arena.alive(i) && arena.data()[i].props.space() == 0) {
                out.push_back(EntityHandle{i, arena.generations()[i], kind});
            }
        }
    };
    collect(st.lines(), EntityKind::Line);
    collect(st.circles(), EntityKind::Circle);
    collect(st.arcs(), EntityKind::Arc);
    collect(st.polylines(), EntityKind::Polyline);
    collect(st.mtexts(), EntityKind::MText);
    collect(st.inserts(), EntityKind::Insert);
    collect(st.hatches(), EntityKind::Hatch);
    collect(st.mlines(), EntityKind::MLine);
    for (std::uint32_t i = 0; i < st.texts().slot_count(); ++i) {
        if (st.texts().alive(i) && st.texts().data()[i].props.space() == 0) {
            out.push_back(EntityHandle{i, st.texts().generations()[i], EntityKind::Text});
        }
    }
    for (std::uint32_t i = 0; i < st.attdefs().slot_count(); ++i) {
        if (st.attdefs().alive(i) && st.attdefs().data()[i].text.props.space() == 0) {
            out.push_back(EntityHandle{i, st.attdefs().generations()[i], EntityKind::AttDef});
        }
    }
    return out;
}

std::string lower_ext(const std::string& path) {
    const std::size_t dot = path.find_last_of('.');
    std::string e = dot == std::string::npos ? std::string() : path.substr(dot);
    for (char& ch : e) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return e;
}
} // namespace

void GeometryEngine::collect_block_content(const std::vector<EntityHandle>& handles,
                                           BlockContent& content, std::vector<EntityHandle>& taken,
                                           int& skipped) const {
    collect_block_content_from(store_, handles, content, taken, skipped);
}

void GeometryEngine::apply_define_block(const DefineBlockCommand& c) {
    prune_selection();
    if (c.name.empty()) {
        report("Block: a name is required.");
        return;
    }
    if (selection_.empty()) {
        report("Block: nothing selected.");
        return;
    }
    BlockDef def;
    def.name = c.name;
    def.base = c.base;
    def.units = store_.units().insunits; // the Block unit: the drawing's
    std::vector<EntityHandle> taken;
    int skipped = 0;
    collect_block_content(selection_, def.content, taken, skipped);
    if (taken.empty()) {
        report("Block: none of the selected objects can go into a block yet (lines, circles, "
               "arcs, polylines, text, mtext and inserts can).");
        return;
    }
    std::uint16_t bi = 0xFFFF;
    for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
        if (same_table_name(store_.block(i)->name, c.name)) {
            bi = i;
        }
    }
    if (c.attredef && bi == 0xFFFF) {
        report("Block \"" + c.name + "\" does not exist.");
        return;
    }
    if (c.attredef && def.content.attdefs.empty()) {
        report("New block has no attributes.");
        return;
    }
    const bool redefined = bi != 0xFFFF;
    if (redefined) {
        redefine_block_by_tags(bi, def);
    } else {
        bi = store_.add_block(def);
    }
    for (const EntityHandle h : taken) {
        const Command original = capture_entity(h);
        remove_indexed(h);
        push_erase_item(c.group, h, original);
    }
    if (c.attredef) {
        selection_.clear(); // ATTREDEF: the objects are the definition now; no reference in their place
    } else {
        const Command ins = AddInsertCommand{bi, c.base, 1.0, 1.0, 0.0, 0, {}, {}};
        const EntityHandle nh = create_indexed(ins);
        push_create_item(c.group, nh, ins);
        selection_ = {nh};
    }
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    std::string msg = std::string(redefined ? "Block \"" : "Block \"") + c.name +
                      (redefined ? "\" redefined with " : "\" defined with ") +
                      std::to_string(taken.size()) + (taken.size() == 1 ? " object" : " objects");
    if (skipped > 0) {
        msg += " (" + std::to_string(skipped) + " unsupported left in place)";
    }
    report(msg + ".");
}

// WBLOCK: a block's content as a drawing of its own (base point at the origin), or the
// whole drawing when no name is given.
void GeometryEngine::apply_refedit(const RefEditCommand& c) {
    if (refedit_.active) {
        report("A reference is already being edited; REFCLOSE it first.");
        return;
    }
    open_refedit(pick_nearest(c.pick, c.pick_radius), c.group);
}

bool GeometryEngine::open_refedit(EntityHandle h, std::uint64_t group) {
    const InsertData* in = store_.insert(h);
    const BlockDef* bd = in != nullptr ? store_.block(in->block) : nullptr;
    if (bd == nullptr) {
        report("REFEDIT: select a block reference.");
        return false;
    }
    // The working set is mapped back into the definition's frame on save, which
    // needs an invertible, shape-preserving transform: a positive uniform scale.
    if (!(in->scale_x > 0.0) || std::abs(in->scale_x - in->scale_y) > 1e-9) {
        report("REFEDIT needs a reference with a positive, uniform scale.");
        return false;
    }
    RefEditSession session;
    session.block = in->block;
    session.insert = std::get<AddInsertCommand>(capture_entity(h));
    session.insert.group = 0;
    // Its members become ordinary objects at the reference's place (EXPLODE's path, so
    // nested references stay references and attributes become their definitions).
    selection_ = {h};
    const std::string name = bd->name;
    const std::size_t before = undo_.size();
    apply_explode(group);
    if (!store_.is_valid(h) && (undo_.size() > before || (!undo_.empty() && undo_.back().id == group))) {
        session.working_set = selection_;
        session.active = true;
        refedit_ = std::move(session);
        report("Reference \"" + name + "\" open for editing: " + std::to_string(refedit_.working_set.size()) +
               " object(s) in the working set. REFSET adds or removes objects; REFCLOSE saves "
               "or discards.");
        return true;
    }
    report("REFEDIT: that reference has nothing to edit.");
    return false;
}

void GeometryEngine::apply_layer_merge(const LayerMergeCommand& c) {
    const auto& layers = store_.layers();
    const auto index_of = [&](const std::string& name) -> int {
        for (std::size_t i = 0; i < layers.size(); ++i) {
            const std::string& n = layers[i].name;
            if (n.size() == name.size() && std::equal(n.begin(), n.end(), name.begin(), [](char a, char b) {
                    return std::toupper(static_cast<unsigned char>(a)) == std::toupper(static_cast<unsigned char>(b));
                })) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    const auto layer_at = [&](Vec2 p) -> int {
        const EntityProps* pr = store_.props(pick_nearest(p, c.pick_radius));
        return pr != nullptr ? static_cast<int>(pr->layer) : -1;
    };
    std::vector<std::uint16_t> sources;
    const auto add_source = [&](int i) {
        if (i >= 0 && std::find(sources.begin(), sources.end(), static_cast<std::uint16_t>(i)) == sources.end()) {
            sources.push_back(static_cast<std::uint16_t>(i));
        }
    };
    for (const std::string& n : c.sources) {
        add_source(index_of(n));
    }
    for (const Vec2& p : c.source_picks) {
        add_source(layer_at(p));
    }
    const int target = c.erase ? -1 : (c.target_pick ? layer_at(*c.target_pick) : index_of(c.target));
    if (sources.empty()) {
        report("No layers found to " + std::string(c.erase ? "delete." : "merge."));
        return;
    }
    if (!c.erase && target < 0) {
        report("Target layer not found.");
        return;
    }
    for (const std::uint16_t s : sources) {
        if (s == 0 || s == store_.current_layer() || static_cast<int>(s) == target) {
            report(s == 0 ? "Layer \"0\" cannot be " + std::string(c.erase ? "deleted." : "merged.")
                   : s == store_.current_layer() ? "The current layer cannot be " + std::string(c.erase ? "deleted." : "merged.")
                                                  : "A layer cannot be merged into itself.");
            return;
        }
    }
    std::size_t n = 0;
    for (const EntityHandle h : all_live()) {
        const EntityProps* pr = store_.props(h);
        if (pr == nullptr || std::find(sources.begin(), sources.end(), pr->layer) == sources.end()) {
            continue;
        }
        const Command original = capture_entity(h);
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        if (!c.erase) {
            Command moved = original;
            modify_cmd_props(moved, [&](EntityProps& p) { p.layer = static_cast<std::uint16_t>(target); });
            push_create_item(c.group, create_indexed(moved), moved);
        }
        ++n;
    }
    if (n > 0) {
        prune_selection();
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
    }
    std::string names;
    for (const std::uint16_t s : sources) {
        names += (names.empty() ? "\"" : ", \"") + layers[s].name + "\"";
    }
    report(c.erase ? std::to_string(n) + (n == 1 ? " object" : " objects") + " deleted from " + names +
                         ". The empty layer stays until PURGE (so UNDO can bring the objects back)."
                   : std::to_string(n) + (n == 1 ? " object" : " objects") + " merged from " + names + " into \"" +
                         layers[static_cast<std::size_t>(target)].name +
                         "\". The empty layer stays until PURGE (so UNDO can bring the objects back).");
}

void GeometryEngine::apply_block_edit(const BlockEditCommand& c) {
    using Op = BlockEditCommand::Op;
    if (c.op == Op::CloseTest) {
        if (!block_test_editor_) {
            report("No block test is open (BTESTBLOCK first).");
            return;
        }
        load_active(*block_test_editor_);
        block_test_editor_.reset();
        report("Block test closed. Test changes discarded; the Block Editor is unchanged.");
        return;
    }
    if (block_test_editor_ && c.op == Op::Test) {
        // Start again from the unchanged editor, discarding the previous test.
        load_active(*block_test_editor_);
        block_test_editor_.reset();
    }
    if (block_test_editor_) {
        report("Close the block test (BCLOSETEST) before editing or saving the definition.");
        return;
    }
    if (c.op == Op::Test) {
        if (!refedit_.active || !refedit_.bedit) {
            report("The Block Editor is not open (BEDIT first).");
            return;
        }
        const BlockDef* original = store_.block(refedit_.block);
        if (original == nullptr) {
            report("The block definition is no longer available.");
            return;
        }
        BlockDef definition = *original;
        definition.content = {};
        std::vector<EntityHandle> shown;
        const auto live = all_live();
        for (const EntityHandle h : live) {
            const EntityProps* p = store_.props(h);
            if (p != nullptr && !p->hidden() && p->space() == store_.active_space()) {
                shown.push_back(h);
            }
        }
        std::vector<EntityHandle> taken;
        int skipped = 0;
        collect_block_content(shown, definition.content, taken, skipped);
        if (skipped != 0) {
            report("The block contains objects it cannot store. Remove or convert them before testing.");
            return;
        }
        if (taken.empty()) {
            report("Add objects to the block before testing it.");
            return;
        }
        // Keep tables, nested definitions and fonts, but none of the host drawing's
        // entities. The editor itself is moved aside with its original undo history.
        GeometryStore test_store = store_;
        for (const EntityHandle h : live) {
            test_store.remove(h);
        }
        const std::uint16_t block = refedit_.block;
        test_store.redefine_block(block, definition);
        EntityProps props{};
        props.set_space(test_store.active_space());
        const EntityHandle instance = test_store.add_insert(block, definition.base, 1.0, 1.0, 0.0, props);
        block_test_editor_ = std::make_unique<DocState>();
        park_active(*block_test_editor_);
        reset_active_state();
        store_ = std::move(test_store);
        Vec2 lo{}, hi{};
        if (entity_aabb(store_, instance, lo, hi)) {
            grid_.insert(instance, lo, hi);
        }
        selection_ = {instance};
        geom_dirty_ = true;
        report("Test Block: \"" + definition.name + "\". BCLOSETEST returns to the Block Editor.");
        return;
    }
    if (c.op == Op::Open) {
        if (refedit_.active) {
            report(refedit_.bedit ? "The Block Editor is open: BCLOSE it first." : "A reference is being edited: REFCLOSE it first.");
            return;
        }
        std::uint16_t bi = 0xFFFF;
        for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
            const std::string& n = store_.block(i)->name;
            if (n.size() == c.name.size() && std::equal(n.begin(), n.end(), c.name.begin(), [](char a, char b) {
                    return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
                })) {
                bi = i;
            }
        }
        if (bi == 0xFFFF) {
            report("Block \"" + c.name + "\" not found.");
            return;
        }
        if (!store_.block(bi)->xref_path.empty()) {
            report("\"" + c.name + "\" is an xref: edit its drawing, then XREF Reload.");
            return;
        }
        // A reference at the base point shows the objects at their own coordinates; REFEDIT
        // opens it, and everything else is hidden while the block is edited.
        const Command add = AddInsertCommand{bi, store_.block(bi)->base, 1.0, 1.0, 0.0, 0, {}, {}};
        const EntityHandle nh = create_indexed(add);
        push_create_item(c.group, nh, add);
        if (!open_refedit(nh, c.group)) {
            return;
        }
        refedit_.bedit = true;
        for (const EntityHandle h : all_live()) {
            const EntityProps* p = store_.props(h);
            if (p == nullptr || p->hidden() || p->space() != store_.active_space() ||
                std::find(refedit_.working_set.begin(), refedit_.working_set.end(), h) != refedit_.working_set.end()) {
                continue;
            }
            EntityProps np = *p;
            np.set_hidden(true);
            store_.set_props(h, np);
            refedit_.hidden.push_back(h);
        }
        selection_.clear();
        geom_dirty_ = true;
        report("Block Editor: \"" + store_.block(bi)->name + "\" is open. BCLOSE saves or discards it; BSAVE saves it.");
        return;
    }
    if (!refedit_.active || !refedit_.bedit) {
        report("The Block Editor is not open (BEDIT first).");
        return;
    }
    const std::string name = store_.block(refedit_.block) != nullptr ? store_.block(refedit_.block)->name : std::string();
    // What is shown is the block: the objects edited, moved or drawn while it was open.
    std::vector<EntityHandle> shown;
    for (const EntityHandle h : all_live()) {
        const EntityProps* p = store_.props(h);
        if (p != nullptr && !p->hidden() && p->space() == store_.active_space()) {
            shown.push_back(h);
        }
    }
    refedit_.working_set = shown;
    refedit_.added.clear();
    for (const EntityHandle h : refedit_.hidden) {
        if (const EntityProps* p = store_.props(h); p != nullptr && p->hidden()) {
            EntityProps np = *p;
            np.set_hidden(false);
            store_.set_props(h, np);
        }
    }
    const bool save = c.op == Op::Save || c.save;
    apply_refclose(RefCloseCommand{save, c.group});
    // REFCLOSE puts the reference back: BEDIT's own goes.
    if (!selection_.empty() && selection_.front().kind == EntityKind::Insert && store_.is_valid(selection_.front())) {
        const EntityHandle ref = selection_.front();
        const Command original = capture_entity(ref);
        remove_indexed(ref);
        push_erase_item(c.group, ref, original);
        selection_.clear();
    }
    report(save ? "Block \"" + name + "\" saved." : "Block \"" + name + "\": changes discarded.");
    if (c.op == Op::Save) {
        BlockEditCommand again;
        again.name = name;
        again.group = c.group;
        apply_block_edit(again); // BSAVE: the Block Editor stays open
    }
}

void GeometryEngine::apply_refset(const RefSetCommand& c) {
    (void)c.group;
    if (!refedit_.active) {
        report("No reference is being edited (REFEDIT first).");
        return;
    }
    prune_selection();
    if (selection_.empty()) {
        report("REFSET: nothing selected.");
        return;
    }
    const auto in_set = [&](EntityHandle h) {
        for (const EntityHandle w : refedit_.working_set) {
            if (w == h) {
                return true;
            }
        }
        return false;
    };
    std::size_t n = 0;
    if (c.add) {
        for (const EntityHandle h : selection_) {
            if (!in_set(h)) {
                refedit_.working_set.push_back(h);
                refedit_.added.push_back(h);
                ++n;
            }
        }
        report(std::to_string(n) + " object(s) added to the working set.");
    } else {
        for (const EntityHandle h : selection_) {
            const auto it = std::find(refedit_.working_set.begin(), refedit_.working_set.end(), h);
            if (it != refedit_.working_set.end()) {
                refedit_.working_set.erase(it);
                ++n;
            }
        }
        report(std::to_string(n) + " object(s) removed from the working set.");
    }
}

void GeometryEngine::apply_refclose(const RefCloseCommand& c) {
    if (!refedit_.active) {
        report("No reference is being edited (REFEDIT first).");
        return;
    }
    RefEditSession session = std::move(refedit_);
    refedit_ = RefEditSession{};
    const BlockDef* bd = store_.block(session.block);
    if (bd == nullptr) {
        report("REFCLOSE: the block definition is gone; the working set stays as it is.");
        return;
    }
    std::vector<EntityHandle> live;
    for (const EntityHandle h : session.working_set) {
        if (store_.is_valid(h)) {
            live.push_back(h);
        }
    }
    const auto was_added = [&](EntityHandle h) {
        return std::find(session.added.begin(), session.added.end(), h) != session.added.end();
    };
    std::size_t saved = 0;
    int skipped = 0;
    if (c.save) {
        // Map each working-set object into the definition's frame: the inverse of the
        // reference's transform, then the block's base point.
        const AddInsertCommand& ins = session.insert;
        const double s = ins.scale_x > 0.0 ? ins.scale_x : 1.0;
        std::vector<EntityHandle> temp;
        std::vector<EntityHandle> source;
        for (const EntityHandle h : live) {
            Command local = capture_entity(h);
            translate_cmd(local, Vec2{-ins.pos.x, -ins.pos.y});
            rotate_cmd(local, Vec2{0.0, 0.0}, -ins.rotation);
            scale_cmd(local, Vec2{0.0, 0.0}, 1.0 / s);
            translate_cmd(local, bd->base);
            temp.push_back(create_indexed(local));
            source.push_back(h);
        }
        BlockDef def = *bd;
        def.content = {};
        std::vector<EntityHandle> taken;
        collect_block_content(temp, def.content, taken, skipped);
        for (std::size_t i = 0; i < temp.size(); ++i) {
            const bool went_in =
                std::find(taken.begin(), taken.end(), temp[i]) != taken.end();
            remove_indexed(temp[i]); // the local copies served only the content build
            if (went_in) {
                const Command original = capture_entity(source[i]);
                remove_indexed(source[i]);
                push_erase_item(c.group, source[i], original);
                ++saved;
            }
        }
        redefine_block_by_tags(session.block, def);
    } else {
        for (const EntityHandle h : live) {
            if (was_added(h)) {
                continue; // REFSET-added objects go back to being ordinary objects
            }
            const Command original = capture_entity(h);
            remove_indexed(h);
            push_erase_item(c.group, h, original);
        }
    }
    const Command add = session.insert;
    const EntityHandle nh = create_indexed(add);
    push_create_item(c.group, nh, add);
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    if (c.save) {
        std::string msg = "Reference \"" + bd->name + "\" saved with " + std::to_string(saved) +
                          " object(s)";
        if (skipped > 0) {
            msg += " (" + std::to_string(skipped) + " unsupported left in place)";
        }
        report(msg + ".");
    } else {
        report("Reference \"" + bd->name + "\" changes discarded.");
    }
}

void GeometryEngine::apply_polyline_vertex(const PolylineVertexCommand& c) {
    using Op = PolylineVertexCommand::Op;
    if (!store_.is_valid(c.handle) || c.handle.kind != EntityKind::Polyline) {
        report("Not a polyline.");
        return;
    }
    const Command original = capture_entity(c.handle);
    AddPolylineCommand pl = std::get<AddPolylineCommand>(original);
    const std::size_t n = pl.points.size();
    const std::size_t nseg = n < 2 ? 0 : (pl.closed ? n : n - 1);
    if (pl.bulges.size() != n) {
        pl.bulges.assign(n, 0.0);
    }
    const bool is_seg = c.index >= kSegmentGripBase;
    const std::size_t seg = is_seg ? c.index - kSegmentGripBase : c.index; // vertex i starts segment i
    if ((is_seg && seg >= nseg) || (!is_seg && seg >= n)) {
        report("No such grip.");
        return;
    }
    std::string what;
    switch (c.op) {
    case Op::AddVertex: {
        // Insert after vertex `seg`, on the segment (its midpoint, on the arc if curved).
        if (seg >= nseg) {
            report("Add vertex: pick a segment or an inner vertex.");
            return;
        }
        const std::size_t j = (seg + 1) % n;
        const Vec2 a = pl.points[seg];
        const Vec2 b = pl.points[j];
        const double bulge = pl.bulges[seg];
        Vec2 mid{(a.x + b.x) * 0.5, (a.y + b.y) * 0.5};
        double half = 0.0;
        if (bulge != 0.0) {
            const Vec2 d = b - a;
            const double len = length(d);
            if (len > 1e-12) {
                mid = mid + Vec2{d.y / len, -d.x / len} * (bulge * len * 0.5);
            }
            half = std::tan(std::atan(bulge) / 2.0); // each half keeps the arc's curvature
        }
        pl.points.insert(pl.points.begin() + static_cast<std::ptrdiff_t>(seg) + 1, mid);
        pl.bulges[seg] = half;
        pl.bulges.insert(pl.bulges.begin() + static_cast<std::ptrdiff_t>(seg) + 1, half);
        if (pl.widths.size() == 2 * n) {
            // The split segment's taper carries on through the new vertex.
            const double w1 = pl.widths[2 * seg + 1];
            const double wm = (pl.widths[2 * seg] + w1) * 0.5;
            pl.widths[2 * seg + 1] = wm;
            const auto at = pl.widths.begin() + static_cast<std::ptrdiff_t>(2 * seg) + 2;
            pl.widths.insert(at, {wm, w1});
        }
        what = "Vertex added.";
        break;
    }
    case Op::RemoveVertex: {
        if (is_seg) {
            report("Remove vertex: pick a vertex grip.");
            return;
        }
        if (n <= 2) {
            report("A polyline keeps at least two vertices.");
            return;
        }
        pl.points.erase(pl.points.begin() + static_cast<std::ptrdiff_t>(seg));
        pl.bulges.erase(pl.bulges.begin() + static_cast<std::ptrdiff_t>(seg));
        if (pl.widths.size() == 2 * n) {
            // The segment bridging the gap ends with the width the removed one ended with.
            const double w1 = pl.widths[2 * seg + 1];
            const auto at = pl.widths.begin() + static_cast<std::ptrdiff_t>(2 * seg);
            pl.widths.erase(at, at + 2);
            if (seg > 0) {
                pl.widths[2 * (seg - 1) + 1] = w1;
            }
        }
        what = "Vertex removed.";
        break;
    }
    case Op::ToArc:
    case Op::ToLine: {
        if (seg >= nseg) {
            report("Pick a segment.");
            return;
        }
        // A new arc bows by a quarter circle; its midpoint grip then reshapes it.
        pl.bulges[seg] = c.op == Op::ToArc ? std::tan(kPi / 8.0) : 0.0;
        what = c.op == Op::ToArc ? "Segment converted to an arc." : "Segment converted to a line.";
        break;
    }
    }
    bool all_straight = true;
    for (const double b : pl.bulges) {
        all_straight = all_straight && b == 0.0;
    }
    if (all_straight) {
        pl.bulges.clear();
    }
    remove_indexed(c.handle);
    push_erase_item(c.group, c.handle, original);
    const Command add = pl;
    const EntityHandle nh = create_indexed(add);
    push_create_item(c.group, nh, add);
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(what);
}

void GeometryEngine::apply_attach_image(const AttachImageCommand& c) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (c.path.empty() || !fs::is_regular_file(fs::path(c.path), ec)) {
        report("IMAGEATTACH: cannot read \"" + c.path + "\".");
        return;
    }
    const IImageDecoder* dec = store_.image_decoder();
    if (dec == nullptr) {
        report("IMAGEATTACH: no image decoder is available in this build.");
        return;
    }
    // By path only when the file sits inside the drawing's folder (the reference is
    // stored relative to it, so the pair moves together); otherwise the bytes travel
    // in the drawing.
    bool embed = c.embed;
    std::string rel;
    if (!embed) {
        const std::string dir =
            active_folder();
        if (dir.empty()) {
            embed = true;
            report("The drawing is unsaved: the image is embedded so it stays with the drawing.");
        } else {
            const fs::path full = fs::weakly_canonical(fs::path(c.path), ec);
            const fs::path base = fs::weakly_canonical(fs::path(dir), ec);
            const fs::path r = ec ? fs::path() : full.lexically_relative(base);
            const std::string rs = r.generic_string();
            if (rs.empty() || rs == "." || rs.rfind("..", 0) == 0) {
                embed = true;
                report("The image is outside the drawing's folder: embedding it instead.");
            } else {
                rel = rs;
            }
        }
    }
    ImageDef def;
    DecodedImage img;
    if (embed) {
        const auto size = fs::file_size(fs::path(c.path), ec);
        if (ec || size > kMaxEmbeddedImageBytes) {
            report("IMAGEATTACH: \"" + c.path + "\" is too large to embed (the limit is " +
                   std::to_string(kMaxEmbeddedImageBytes >> 20) +
                   " MB); save the drawing and attach it from the drawing's folder instead.");
            return;
        }
        std::ifstream in(c.path, std::ios::binary);
        def.bytes.resize(static_cast<std::size_t>(size));
        if (!in.read(reinterpret_cast<char*>(def.bytes.data()), static_cast<std::streamsize>(size))) {
            report("IMAGEATTACH: cannot read \"" + c.path + "\".");
            return;
        }
        img = dec->decode_bytes(def.bytes);
    } else {
        def.source = rel;
        img = dec->decode_file(c.path);
    }
    if (!img.valid()) {
        report("IMAGEATTACH: \"" + c.path + "\" is not a readable image.");
        return;
    }
    def.pixel_w = img.width;
    def.pixel_h = img.height;
    // AutoCAD's size at scale 1: the true size when the drawing has a unit and the file says
    // its resolution, else one unit wide -- so the scale factor is the image's width.
    std::optional<Vec2> dpi;
    if (embed) {
        dpi = image_resolution(def.bytes);
    } else {
        std::ifstream head(c.path, std::ios::binary);
        std::vector<std::uint8_t> buf(512 * 1024);
        head.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        buf.resize(static_cast<std::size_t>(std::max<std::streamsize>(head.gcount(), 0)));
        dpi = image_resolution(buf);
    }
    const Vec2 base = image_base_size(img.width, img.height, dpi, store_.units().insunits);
    const std::uint16_t di = store_.add_image_def(def);
    const double scale = c.scale > 0.0 ? c.scale : 1.0;
    AddImageCommand add;
    add.def = di;
    add.pos = c.pos;
    add.width = base.x * scale;
    add.height = base.y * scale;
    add.rotation = c.rotation;
    const Command cmd = add;
    const EntityHandle nh = create_indexed(cmd);
    push_create_item(c.group, nh, cmd);
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Image attached: " + std::to_string(img.width) + " x " + std::to_string(img.height) +
           " pixels" + (embed ? ", embedded in the drawing." : ", referenced as \"" + rel + "\"."));
}

void GeometryEngine::apply_image_clip(const SetImageClipCommand& c) {
    using Mode = SetImageClipCommand::Mode;
    const EntityHandle h = pick_nearest(c.pick, c.pick_radius);
    const ImageData* im = store_.image(h);
    if (im == nullptr) {
        report("IMAGECLIP: select an image.");
        return;
    }
    const Command original = capture_entity(h);
    AddImageCommand edited = std::get<AddImageCommand>(original);
    std::string what;
    switch (c.mode) {
    case Mode::NewRect: {
        // World corners -> image fractions (u right, v down from the top-left), through
        // the inverse of the placement (un-rotate about the insertion point).
        const double cs = std::cos(im->rotation);
        const double sn = std::sin(im->rotation);
        const auto to_uv = [&](Vec2 p, double& u, double& v) {
            const Vec2 d = p - im->pos;
            const double lx = d.x * cs + d.y * sn;
            const double ly = -d.x * sn + d.y * cs;
            u = std::clamp(im->width > 0.0 ? lx / im->width : 0.0, 0.0, 1.0);
            v = std::clamp(im->height > 0.0 ? 1.0 - ly / im->height : 0.0, 0.0, 1.0);
        };
        double u0 = 0.0;
        double v0 = 0.0;
        double u1 = 1.0;
        double v1 = 1.0;
        to_uv(c.a, u0, v0);
        to_uv(c.b, u1, v1);
        if (u1 < u0) {
            std::swap(u0, u1);
        }
        if (v1 < v0) {
            std::swap(v0, v1);
        }
        if (u1 - u0 < 1e-9 || v1 - v0 < 1e-9) {
            report("IMAGECLIP: the boundary must lie on the image with a real width and height.");
            return;
        }
        edited.clipped = true;
        edited.clip_polygon.clear();
        edited.clip_u0 = u0;
        edited.clip_v0 = v0;
        edited.clip_u1 = u1;
        edited.clip_v1 = v1;
        what = "Image clipped.";
        break;
    }
    case Mode::Delete:
        edited.clipped = false;
        edited.clip_polygon.clear();
        edited.clip_u0 = 0.0;
        edited.clip_v0 = 0.0;
        edited.clip_u1 = 1.0;
        edited.clip_v1 = 1.0;
        what = "Clipping boundary deleted.";
        break;
    case Mode::On:
        edited.clipped = true;
        what = "Clipping on.";
        break;
    case Mode::Off:
        edited.clipped = false;
        what = "Clipping off (the boundary is kept).";
        break;
    }
    remove_indexed(h);
    push_erase_item(c.group, h, original);
    const Command add = edited;
    const EntityHandle nh = create_indexed(add);
    push_create_item(c.group, nh, add);
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(what);
}

namespace {
// Defined further down in this file (the props visitor shared with the property edits).
void modify_cmd_props(Command& c, const std::function<void(EntityProps&)>& fn);

std::string upper_ascii(std::string_view v) {
    std::string u(v);
    for (char& ch : u) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return u;
}
} // namespace

void GeometryEngine::apply_layout(const LayoutCommand& c) {
    using Op = LayoutCommand::Op;
    const auto find_layout = [&](const std::string& name) -> const Layout* {
        for (const Layout& l : store_.layouts()) {
            if (l.name == name) {
                return &l;
            }
        }
        return nullptr;
    };
    const auto name_ok = [&](const std::string& n) {
        return !n.empty() && n != "Model" && find_layout(n) == nullptr;
    };
    switch (c.op) {
    case Op::New: {
        if (!name_ok(c.name)) {
            report("LAYOUT: a new layout needs a name no other layout (or Model) has.");
            return;
        }
        const std::uint8_t id = store_.add_layout(c.name);
        if (id == 0) {
            report("LAYOUT: a drawing holds at most 15 layouts.");
            return;
        }
        dirty_ = true;
        geom_dirty_ = true;
        report("Layout \"" + c.name + "\" created.");
        return;
    }
    case Op::Copy: {
        const Layout* src = find_layout(c.name);
        if (src == nullptr) {
            report("LAYOUT: no layout named \"" + c.name + "\".");
            return;
        }
        if (!name_ok(c.new_name)) {
            report("LAYOUT: the copy needs a name no other layout (or Model) has.");
            return;
        }
        const std::uint8_t from = src->id;
        const PageSetup page = src->page;
        const std::uint8_t id = store_.add_layout(c.new_name, page);
        if (id == 0) {
            report("LAYOUT: a drawing holds at most 15 layouts.");
            return;
        }
        // The sheet's objects come along, as one undo group.
        std::size_t copied = 0;
        for (const EntityHandle h : all_live()) {
            const EntityProps* p = store_.props(h);
            if (p == nullptr || p->space() != from) {
                continue;
            }
            Command dup = capture_entity(h);
            modify_cmd_props(dup, [id](EntityProps& ep) { ep.set_space(id); });
            push_create_item(c.group, create_indexed(dup), dup);
            ++copied;
        }
        if (copied > 0) {
            redo_.clear();
        }
        dirty_ = true;
        geom_dirty_ = true;
        report("Layout \"" + c.new_name + "\" copied from \"" + c.name + "\" (" +
               std::to_string(copied) + " object(s)).");
        return;
    }
    case Op::Delete: {
        const Layout* l = find_layout(c.name);
        if (l == nullptr) {
            report("LAYOUT: no layout named \"" + c.name + "\".");
            return;
        }
        std::size_t objects = 0;
        for (const EntityHandle h : all_live()) {
            const EntityProps* p = store_.props(h);
            objects += (p != nullptr && p->space() == l->id) ? std::size_t{1} : std::size_t{0};
        }
        if (objects > 0) {
            report("LAYOUT: \"" + c.name + "\" holds " + std::to_string(objects) +
                   " object(s); erase them first.");
            return;
        }
        if (store_.layouts().size() <= 1) {
            report("LAYOUT: a drawing keeps at least one layout.");
            return;
        }
        const bool was_active = store_.active_space() == l->id;
        store_.remove_layout(l->id);
        if (was_active) {
            selection_.clear();
        }
        dirty_ = true;
        geom_dirty_ = true;
        report("Layout \"" + c.name + "\" deleted.");
        return;
    }
    case Op::Merge: {
        // LAYOUTMERGE: the layout's objects onto the destination's sheet, where they were,
        // and the layout gone. The layout table is not part of undo, so neither is this.
        const Layout* from = find_layout(c.name);
        const Layout* to = c.new_name.empty() ? store_.layout_by_id(store_.active_space()) : find_layout(c.new_name);
        if (from == nullptr || to == nullptr) {
            report("LAYOUTMERGE: no layout named \"" + (from == nullptr ? c.name : c.new_name) + "\".");
            return;
        }
        if (from->id == to->id) {
            report("LAYOUTMERGE: \"" + c.name + "\" is the layout merged into.");
            return;
        }
        const std::uint8_t from_id = from->id;
        const std::uint8_t to_id = to->id;
        const std::string to_name = to->name;
        std::size_t moved = 0;
        for (const EntityHandle h : all_live()) {
            const EntityProps* p = store_.props(h);
            if (p != nullptr && p->space() == from_id) {
                EntityProps q = *p;
                q.set_space(to_id);
                store_.set_props(h, q);
                ++moved;
            }
        }
        const bool was_active = store_.active_space() == from_id;
        store_.remove_layout(from_id);
        if (was_active) {
            store_.set_active_space(to_id);
            selection_.clear();
        }
        redo_.clear();
        dirty_ = true;
        geom_dirty_ = true;
        report("Layout \"" + c.name + "\" merged into \"" + to_name + "\" (" + std::to_string(moved) + " object(s)).");
        return;
    }
    case Op::Rename: {
        const Layout* l = find_layout(c.name);
        if (l == nullptr) {
            report("LAYOUT: no layout named \"" + c.name + "\".");
            return;
        }
        if (!name_ok(c.new_name)) {
            report("LAYOUT: that name is taken (or empty).");
            return;
        }
        Layout* m = store_.mutable_layout(l->id);
        m->name = c.new_name;
        dirty_ = true;
        geom_dirty_ = true;
        report("Layout \"" + c.name + "\" renamed to \"" + c.new_name + "\".");
        return;
    }
    }
}

void GeometryEngine::apply_create_viewport(const CreateViewportCommand& c) {
    if (store_.active_space() == 0) {
        report("MVIEW: viewports are made on a layout (switch with a layout tab or LAYOUT).");
        return;
    }
    const Layout* lay = store_.layout_by_id(store_.active_space());
    Vec2 lo = c.a;
    Vec2 hi = c.b;
    if (c.fit_sheet && lay != nullptr) {
        const bool land = lay->page.landscape;
        const double w = land ? std::max(lay->page.paper_w_mm, lay->page.paper_h_mm)
                              : std::min(lay->page.paper_w_mm, lay->page.paper_h_mm);
        const double h = land ? std::min(lay->page.paper_w_mm, lay->page.paper_h_mm)
                              : std::max(lay->page.paper_w_mm, lay->page.paper_h_mm);
        lo = {10.0, 10.0};
        hi = {w - 10.0, h - 10.0};
    }
    const double width = std::abs(hi.x - lo.x);
    const double height = std::abs(hi.y - lo.y);
    if (width < 1e-6 || height < 1e-6) {
        report("MVIEW: the viewport needs a real width and height.");
        return;
    }
    // Fit the whole model: its extents centred, the larger reduction winning.
    Vec2 mmin;
    Vec2 mmax;
    bool any = false;
    for (const EntityHandle h : all_live()) {
        const EntityProps* p = store_.props(h);
        if (p == nullptr || p->space() != 0 || h.kind == EntityKind::Xline) {
            continue;
        }
        Vec2 a;
        Vec2 b;
        if (!entity_aabb(store_, h, a, b)) {
            continue;
        }
        if (!any) {
            mmin = a;
            mmax = b;
            any = true;
        } else {
            mmin = {std::min(mmin.x, a.x), std::min(mmin.y, a.y)};
            mmax = {std::max(mmax.x, b.x), std::max(mmax.y, b.y)};
        }
    }
    AddViewportCommand vp;
    vp.center = {(lo.x + hi.x) * 0.5, (lo.y + hi.y) * 0.5};
    vp.width = width;
    vp.height = height;
    if (any) {
        const double mw = std::max(mmax.x - mmin.x, 1e-9);
        const double mh = std::max(mmax.y - mmin.y, 1e-9);
        vp.view_center = {(mmin.x + mmax.x) * 0.5, (mmin.y + mmax.y) * 0.5};
        vp.scale = std::min(width / mw, height / mh) * 0.95;
    } else {
        vp.view_center = {0.0, 0.0};
        vp.scale = 1.0;
    }
    for (std::uint16_t li = 0; li < static_cast<std::uint16_t>(store_.layer_count()); ++li) {
        if (store_.layer(li)->vp_freeze_new) {
            vp.frozen_layers.push_back(li); // VPLAYER Vpvisdflt / Newfrz
        }
    }
    const Command add = vp;
    const EntityHandle nh = create_indexed(add);
    push_create_item(c.group, nh, add);
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Viewport created" + std::string(any ? " showing the whole model at " + fmt_len(vp.scale) + " mm/unit."
                                                : " (the model is empty)."));
}

namespace {
Vec2 nearest_on_segment(Vec2 p, Vec2 a, Vec2 b); // below, with DIMBREAK
} // namespace

void GeometryEngine::apply_extrim(const ExtrimCommand& c) {
    const EntityHandle e = pick_nearest(c.edge, c.pick_radius);
    if (e.is_null() || (e.kind != EntityKind::Line && e.kind != EntityKind::Arc && e.kind != EntityKind::Circle &&
                        e.kind != EntityKind::Polyline && e.kind != EntityKind::Ellipse)) {
        report("Pick a polyline, line, circle, arc or ellipse for the cutting edge.");
        return;
    }
    std::vector<Vec2> edge_pts;
    kernel_.tessellate(store_, e, kDefaultTessTolerance, edge_pts);
    if (edge_pts.size() < 2) {
        return;
    }
    bool closed = e.kind == EntityKind::Circle;
    if (const PolylineData* pl = e.kind == EntityKind::Polyline ? store_.polyline(e) : nullptr; pl != nullptr) {
        closed = pl->closed;
    }
    if (e.kind == EntityKind::Ellipse) {
        closed = distance(edge_pts.front(), edge_pts.back()) < 1e-9;
    }
    // Which side of the edge a point is on: inside or outside a closed one; left or right
    // of an open one, where it passes nearest.
    const auto side_of = [&](Vec2 p) -> int {
        // Inside a circle or a whole ellipse by its own equation: the chords of its outline
        // would put a point just inside, near a crossing, on the wrong side.
        if (const CircleData* ci = e.kind == EntityKind::Circle ? store_.circle(e) : nullptr) {
            return distance(p, ci->center) < ci->radius ? 1 : -1;
        }
        if (const EllipseData* el = e.kind == EntityKind::Ellipse ? store_.ellipse(e) : nullptr;
            el != nullptr && closed && length(el->major) > 1e-12 && el->ratio > 1e-12) {
            const double ml = length(el->major);
            const Vec2 ax = el->major / ml;
            const Vec2 q = p - el->center;
            const double x = dot(q, ax) / ml;
            const double y = cross(ax, q) / (ml * el->ratio);
            return x * x + y * y < 1.0 ? 1 : -1;
        }
        if (closed) {
            bool in = false;
            for (std::size_t i = 0, j = edge_pts.size() - 1; i < edge_pts.size(); j = i++) {
                const Vec2 a = edge_pts[i];
                const Vec2 b = edge_pts[j];
                if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) {
                    in = !in;
                }
            }
            return in ? 1 : -1;
        }
        std::size_t best = 0;
        double best_d = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i + 1 < edge_pts.size(); ++i) {
            const double dd = distance(p, nearest_on_segment(p, edge_pts[i], edge_pts[i + 1]));
            if (dd < best_d) {
                best_d = dd;
                best = i;
            }
        }
        return cross(edge_pts[best + 1] - edge_pts[best], p - edge_pts[best]) >= 0.0 ? 1 : -1;
    };
    const int want = side_of(c.side);
    // A pick on each crossing object just past each crossing, on the side wanted.
    std::vector<Vec2> picks;
    std::vector<Vec2> hits;
    std::vector<Vec2> tess;
    for (const EntityHandle o : all_live()) {
        if (o == e || (o.kind != EntityKind::Line && o.kind != EntityKind::Arc && o.kind != EntityKind::Circle &&
                       o.kind != EntityKind::Polyline && o.kind != EntityKind::Ellipse)) {
            continue;
        }
        hits.clear();
        kernel_.intersect(store_, o, e, hits);
        if (hits.empty()) {
            continue;
        }
        tess.clear();
        kernel_.tessellate(store_, o, kDefaultTessTolerance, tess);
        Vec2 lo;
        Vec2 hi;
        const double size = entity_aabb(store_, o, lo, hi) ? distance(lo, hi) : 1.0;
        const double step = std::max(size * 1e-4, 1e-7);
        for (const Vec2& x : hits) {
            std::size_t seg = tess.size();
            double best_d = std::numeric_limits<double>::infinity();
            for (std::size_t i = 0; i + 1 < tess.size(); ++i) {
                const double dd = distance(x, nearest_on_segment(x, tess[i], tess[i + 1]));
                if (dd < best_d) {
                    best_d = dd;
                    seg = i;
                }
            }
            if (seg >= tess.size() || distance(tess[seg], tess[seg + 1]) < 1e-12) {
                continue;
            }
            const Vec2 t = (tess[seg + 1] - tess[seg]) / distance(tess[seg], tess[seg + 1]);
            for (const Vec2 p : {x + t * step, x - t * step}) {
                if (side_of(p) == want) {
                    picks.push_back(p);
                }
            }
        }
    }
    // TRIM's own planning, with this edge as the only cutting edge.
    const std::vector<EntityHandle> kept_edges = trim_edges_;
    const bool kept_set = trim_edges_set_;
    const bool kept_extend = trim_edge_extend_;
    trim_edges_ = {e};
    trim_edges_set_ = true;
    trim_edge_extend_ = false;
    int trimmed = 0;
    for (const Vec2& p : picks) {
        TrimPlan plan;
        const double r = std::max(c.pick_radius * 1e-3, 1e-6);
        if (!plan_trim(p, r, plan) || plan.h == e) {
            continue;
        }
        const Command original = capture_entity(plan.h);
        remove_indexed(plan.h);
        push_erase_item(c.group, plan.h, original);
        for (const Command& piece : plan.pieces) {
            push_create_item(c.group, create_indexed(piece), piece);
        }
        ++trimmed;
    }
    trim_edges_ = kept_edges;
    trim_edges_set_ = kept_set;
    trim_edge_extend_ = kept_extend;
    if (trimmed > 0) {
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
    }
    report(trimmed == 0 ? "Nothing crosses the cutting edge on that side."
                        : std::to_string(trimmed) + (trimmed == 1 ? " object trimmed." : " objects trimmed."));
}

void GeometryEngine::apply_vpsync(const VpSyncCommand& c) {
    const EntityHandle mh = pick_nearest(c.master, c.pick_radius);
    const ViewportData* m = store_.viewport(mh);
    if (m == nullptr) {
        report("Select a viewport for the master.");
        return;
    }
    const ViewportData master = *m;
    prune_selection();
    std::vector<EntityHandle> renewed;
    for (const EntityHandle h : std::vector<EntityHandle>(selection_)) {
        if (h == mh || store_.viewport(h) == nullptr) {
            continue;
        }
        const Command original = capture_entity(h);
        AddViewportCommand edited = std::get<AddViewportCommand>(original);
        // The master's scale, and the view centre where the master's model would be seen
        // through this viewport's place on the sheet.
        edited.scale = master.scale;
        edited.view_center = master.view_center + (edited.center - master.center) / master.scale;
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        const Command add = edited;
        const EntityHandle nh = create_indexed(add);
        push_create_item(c.group, nh, add);
        renewed.push_back(nh);
    }
    if (renewed.empty()) {
        report("Select the viewports to line up with the master.");
        return;
    }
    selection_ = renewed;
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(std::to_string(renewed.size()) + (renewed.size() == 1 ? " viewport" : " viewports") + " aligned to the master.");
}

namespace {
/// The parts of segment a-b inside `loops` (even-odd: islands are outside): cut where it
/// crosses a loop's side, each piece kept when its middle is inside.
void clip_segment_to_loops(Vec2 a, Vec2 b, const std::vector<std::vector<Vec2>>& loops,
                           std::vector<std::pair<Vec2, Vec2>>& out) {
    std::vector<double> ts{0.0, 1.0};
    const Vec2 d = b - a;
    for (const std::vector<Vec2>& loop : loops) {
        for (std::size_t i = 0; i < loop.size(); ++i) {
            const Vec2 p = loop[i];
            const Vec2 q = loop[(i + 1) % loop.size()];
            const Vec2 e = q - p;
            const double den = d.x * e.y - d.y * e.x;
            if (std::abs(den) < 1e-15) {
                continue;
            }
            const double t = ((p.x - a.x) * e.y - (p.y - a.y) * e.x) / den;
            const double u = ((p.x - a.x) * d.y - (p.y - a.y) * d.x) / den;
            if (t > 0.0 && t < 1.0 && u >= 0.0 && u <= 1.0) {
                ts.push_back(t);
            }
        }
    }
    std::sort(ts.begin(), ts.end());
    for (std::size_t i = 0; i + 1 < ts.size(); ++i) {
        if (ts[i + 1] - ts[i] < 1e-12) {
            continue;
        }
        const Vec2 mid = a + d * ((ts[i] + ts[i + 1]) * 0.5);
        if (hatch::point_in_loops(loops, mid)) {
            out.emplace_back(a + d * ts[i], a + d * ts[i + 1]);
        }
    }
}

/// The part of polygon `poly` inside the convex polygon `win` (Sutherland-Hodgman).
std::vector<Vec2> clip_to_convex(std::vector<Vec2> poly, const std::vector<Vec2>& win) {
    for (std::size_t i = 0; i < win.size() && !poly.empty(); ++i) {
        const Vec2 p = win[i];
        const Vec2 e = win[(i + 1) % win.size()] - p;
        const auto side = [&](Vec2 v) { return e.x * (v.y - p.y) - e.y * (v.x - p.x); }; // > 0: left, inside (CCW)
        std::vector<Vec2> out;
        for (std::size_t k = 0; k < poly.size(); ++k) {
            const Vec2 a = poly[k];
            const Vec2 b = poly[(k + 1) % poly.size()];
            const double sa = side(a);
            const double sb = side(b);
            if (sa >= 0.0) {
                out.push_back(a);
            }
            if ((sa >= 0.0) != (sb >= 0.0)) {
                out.push_back(a + (b - a) * (sa / (sa - sb)));
            }
        }
        poly = std::move(out);
    }
    return poly;
}
} // namespace

void GeometryEngine::apply_super_hatch(const SuperHatchCommand& c) {
    std::optional<std::vector<std::vector<Vec2>>> found = boundary_loops(c.at);
    if (!found || found->empty()) {
        report("Valid hatch boundary not found.");
        return;
    }
    const std::vector<std::vector<Vec2>>& loops = *found;
    std::vector<EntityHandle> made;
    const auto make = [&](const Command& add) {
        const EntityHandle h = create_indexed(add);
        push_create_item(c.group, h, add);
        made.push_back(h);
    };
    if (c.wipeout) {
        AddHatchCommand w;
        w.loops = loops;
        w.pattern_name = "WIPEOUT";
        w.group = c.group;
        make(w);
    } else {
        // The tile: a block (by name, or the reference picked) or the image picked.
        std::optional<std::uint16_t> block;
        double scale = c.scale > 0.0 ? c.scale : 1.0;
        double rotation = c.rotation;
        const ImageData* image = nullptr;
        if (c.tile_pick) {
            const EntityHandle t = pick_nearest(*c.tile_pick, c.pick_radius);
            if (const InsertData* in = t.kind == EntityKind::Insert ? store_.insert(t) : nullptr) {
                block = in->block;
                scale = std::abs(in->scale_x) > 0.0 ? std::abs(in->scale_x) : 1.0;
                rotation = in->rotation;
            } else if (t.kind == EntityKind::Image) {
                image = store_.image(t);
            }
            if (!block && image == nullptr) {
                report("Select a block reference or an image to fill with.");
                return;
            }
        } else {
            for (std::size_t i = 0; i < store_.block_count() && !block; ++i) {
                const BlockDef* d = store_.block(static_cast<std::uint16_t>(i));
                if (d != nullptr && same_table_name(d->name, c.block)) {
                    block = static_cast<std::uint16_t>(i);
                }
            }
            if (!block) {
                report("Block \"" + c.block + "\" not found.");
                return;
            }
        }
        // The tile's extents in its own (unturned) frame, from the insertion point.
        Vec2 lo{0.0, 0.0};
        Vec2 hi{1.0, 1.0};
        if (image != nullptr) {
            rotation = image->rotation;
            hi = {image->width, image->height};
        } else if (const auto ext = block_item_extents(store_, *block, scale)) {
            lo = ext->first;
            hi = ext->second;
        }
        const Vec2 size = hi - lo;
        if (size.x <= 1e-12 || size.y <= 1e-12) {
            report("The block has no size to fill with.");
            return;
        }
        const double cs = std::cos(rotation);
        const double sn = std::sin(rotation);
        const auto to_world = [&](Vec2 l) { return Vec2{l.x * cs - l.y * sn, l.x * sn + l.y * cs}; };
        const auto to_local = [&](Vec2 w) { return Vec2{w.x * cs + w.y * sn, -w.x * sn + w.y * cs}; };
        // The tiles that cover the area, side by side from its lower left (in the tile's frame).
        Vec2 a0{1e300, 1e300};
        Vec2 a1{-1e300, -1e300};
        for (const std::vector<Vec2>& loop : loops) {
            for (const Vec2 v : loop) {
                const Vec2 l = to_local(v);
                a0 = {std::min(a0.x, l.x), std::min(a0.y, l.y)};
                a1 = {std::max(a1.x, l.x), std::max(a1.y, l.y)};
            }
        }
        const auto nx = static_cast<long>(std::ceil((a1.x - a0.x) / size.x));
        const auto ny = static_cast<long>(std::ceil((a1.y - a0.y) / size.y));
        if (nx * ny > 20000) {
            report("That would take more than 20000 copies: use a larger scale.");
            return;
        }
        std::vector<std::pair<Vec2, Vec2>> pieces;
        std::vector<InsertSeg> segs;
        for (long j = 0; j < ny; ++j) {
            for (long i = 0; i < nx; ++i) {
                const Vec2 corner = a0 + Vec2{static_cast<double>(i) * size.x, static_cast<double>(j) * size.y};
                const std::vector<Vec2> rect{to_world(corner), to_world(corner + Vec2{size.x, 0.0}),
                                             to_world(corner + size), to_world(corner + Vec2{0.0, size.y})};
                // Whole inside: its corners inside and no side of the area crosses it.
                bool all_in = true;
                for (const Vec2 v : rect) {
                    all_in = all_in && hatch::point_in_loops(loops, v);
                }
                std::vector<std::pair<Vec2, Vec2>> edge_bits;
                for (std::size_t k = 0; k < 4 && all_in; ++k) {
                    edge_bits.clear();
                    clip_segment_to_loops(rect[k], rect[(k + 1) % 4], loops, edge_bits);
                    all_in = edge_bits.size() == 1 && distance(edge_bits[0].first, rect[k]) < 1e-9 &&
                             distance(edge_bits[0].second, rect[(k + 1) % 4]) < 1e-9;
                }
                const Vec2 pos = to_world(corner - lo); // the insertion point that puts it there
                if (image != nullptr) {
                    AddImageCommand im;
                    im.def = image->def;
                    im.pos = to_world(corner);
                    im.width = size.x;
                    im.height = size.y;
                    im.rotation = rotation;
                    im.group = c.group;
                    if (!all_in) {
                        // Clipped to the area's outer boundary, in the image's fractions.
                        std::vector<Vec2> part = clip_to_convex(loops.front(), rect);
                        if (part.size() < 3) {
                            continue;
                        }
                        for (Vec2& v : part) {
                            const Vec2 l = to_local(v) - corner;
                            v = {std::clamp(l.x / size.x, 0.0, 1.0), std::clamp(1.0 - l.y / size.y, 0.0, 1.0)};
                        }
                        im.clipped = true;
                        im.clip_polygon = std::move(part);
                    }
                    make(im);
                    continue;
                }
                AddInsertCommand ins;
                ins.block = *block;
                ins.pos = pos;
                ins.scale_x = scale;
                ins.scale_y = scale;
                ins.rotation = rotation;
                ins.group = c.group;
                if (all_in) {
                    make(ins);
                    continue;
                }
                // Cut by the boundary: the copy's lines, cut where they leave the area.
                InsertData probe;
                probe.block = *block;
                probe.pos = pos;
                probe.scale_x = scale;
                probe.scale_y = scale;
                probe.rotation = rotation;
                segs.clear();
                resolve_insert(store_, probe, tess_tolerance_, segs);
                for (const InsertSeg& sg : segs) {
                    pieces.clear();
                    clip_segment_to_loops(sg.a, sg.b, loops, pieces);
                    for (const auto& [p, q] : pieces) {
                        make(AddLineCommand{p, q, c.group});
                    }
                }
            }
        }
    }
    if (made.empty()) {
        report("Nothing fits the area.");
        return;
    }
    EntityGroup g;
    g.name = store_.next_group_name();
    g.description = "SUPERHATCH";
    g.members = made;
    store_.add_group(std::move(g));
    selection_ = made;
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Superhatch made: " + std::to_string(made.size()) + " object(s), grouped.");
}

void GeometryEngine::apply_arc_text(const ArcTextCommand& c) {
    const EntityHandle h = pick_nearest(c.pick, c.pick_radius);
    const ArcData* a = h.kind == EntityKind::Arc ? store_.arc(h) : nullptr;
    if (a == nullptr) {
        report("Select an arc.");
        return;
    }
    // The characters (UTF-8 sequences) and how wide each is.
    std::vector<std::string> chars;
    for (std::size_t i = 0; i < c.content.size();) {
        const auto b = static_cast<unsigned char>(c.content[i]);
        const std::size_t n = b < 0x80 ? 1 : (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : (b & 0xF8) == 0xF0 ? 4 : 1;
        chars.push_back(c.content.substr(i, n));
        i += n;
    }
    std::vector<double> widths;
    double total = 0.0;
    for (const std::string& ch : chars) {
        widths.push_back(text::text_width(ch, c.height));
        total += widths.back();
    }
    if (chars.empty() || total <= 0.0) {
        report("Enter some text to place along the arc.");
        return;
    }
    const double rb = c.inward ? a->radius - c.offset : a->radius + c.offset; // the baseline's radius
    if (rb <= 0.0) {
        report("The offset puts the text past the arc's centre.");
        return;
    }
    double sweep = std::fmod(a->end_angle - a->start_angle, 2.0 * kPi);
    if (sweep <= 0.0) {
        sweep += 2.0 * kPi;
    }
    const double room = rb * sweep; // along the baseline
    const double fit = room / static_cast<double>(chars.size());
    const double start = c.align == 1 ? 0.0 : c.align == 2 ? room - total : (room - total) * 0.5;
    std::vector<EntityHandle> made;
    double at = start;
    for (std::size_t i = 0; i < chars.size(); ++i) {
        // Where the character's middle is along the baseline from where the reading starts:
        // outside, from the arc's end going clockwise; inside, from its start going round.
        const double s = c.align == 0 ? (static_cast<double>(i) + 0.5) * fit : at + widths[i] * 0.5;
        at += widths[i];
        if (chars[i] == " ") {
            continue;
        }
        const double ang = c.inward ? a->start_angle + s / rb : a->end_angle - s / rb;
        AddTextCommand t;
        t.pos = a->center + Vec2{std::cos(ang), std::sin(ang)} * rb;
        t.height = c.height;
        t.rotation = c.inward ? ang + kPi * 0.5 : ang - kPi * 0.5;
        t.justify = 1; // centred on its baseline point
        t.content = chars[i];
        t.group = c.group;
        const Command add = t;
        const EntityHandle th = create_indexed(add);
        push_create_item(c.group, th, add);
        made.push_back(th);
    }
    if (made.empty()) {
        return;
    }
    EntityGroup g;
    g.name = store_.next_group_name();
    g.description = "ARCTEXT " + c.content;
    g.members = made;
    store_.add_group(std::move(g));
    selection_ = made;
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Text placed along the arc: " + std::to_string(made.size()) + " characters, grouped.");
}

void GeometryEngine::apply_align_space(const AlignSpaceCommand& c) {
    // The viewport whose frame holds the first point, on the layout shown.
    EntityHandle vh = EntityHandle::null();
    for (const EntityHandle h : all_live()) {
        const ViewportData* v = h.kind == EntityKind::Viewport ? store_.viewport(h) : nullptr;
        if (v != nullptr && v->props.space() == store_.active_space() && v->props.space() != 0 &&
            std::abs(c.model1.x - v->center.x) <= v->width * 0.5 && std::abs(c.model1.y - v->center.y) <= v->height * 0.5) {
            vh = h;
            break;
        }
    }
    if (vh.is_null()) {
        report("Pick the first alignment point inside a viewport, on a layout.");
        return;
    }
    const ViewportData v = *store_.viewport(vh);
    const auto to_model = [&](Vec2 p) { return v.view_center + (p - v.center) / v.scale; };
    const Vec2 m1 = to_model(c.model1);
    double scale = v.scale;
    std::string note;
    if (c.model2 && c.paper2) {
        const Vec2 dm = to_model(*c.model2) - m1;
        const Vec2 dp = *c.paper2 - c.paper1;
        if (length(dm) > 1e-12 && length(dp) > 1e-12) {
            scale = length(dp) / length(dm);
            double turn = std::atan2(dp.y, dp.x) - std::atan2(dm.y, dm.x);
            turn = std::remainder(turn, 2.0 * kPi);
            if (std::abs(turn) > 1e-6) {
                note = " Viewports do not turn here: the scale and the place are aligned, not the angle.";
            }
        }
    }
    const Command original = capture_entity(vh);
    AddViewportCommand edited = std::get<AddViewportCommand>(original);
    edited.scale = scale;
    edited.view_center = m1 - (c.paper1 - v.center) / scale;
    remove_indexed(vh);
    push_erase_item(c.group, vh, original);
    const Command add = edited;
    const EntityHandle nh = create_indexed(add);
    push_create_item(c.group, nh, add);
    selection_.clear();
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "Viewport aligned: scale %.6g.", scale);
    report(std::string(buf) + note);
}

void GeometryEngine::apply_viewport_view(const SetViewportViewCommand& c) {
    const EntityHandle h = pick_nearest(c.pick, c.pick_radius);
    if (store_.viewport(h) == nullptr) {
        report("Select a viewport.");
        return;
    }
    const Command original = capture_entity(h);
    AddViewportCommand edited = std::get<AddViewportCommand>(original);
    if (c.on >= 0) {
        edited.on = c.on != 0;
    }
    if (c.scale > 0.0) {
        edited.scale = c.scale;
    }
    if (c.view_center) {
        edited.view_center = *c.view_center;
    }
    remove_indexed(h);
    push_erase_item(c.group, h, original);
    const Command add = edited;
    const EntityHandle nh = create_indexed(add);
    push_create_item(c.group, nh, add);
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(c.on == 0 ? "Viewport off." : c.on == 1 ? "Viewport on." : "Viewport updated.");
}

void GeometryEngine::apply_insert_attribs(const SetInsertAttribsCommand& c) {
    const InsertData* in = store_.insert(c.handle);
    const BlockDef* bd = in != nullptr ? store_.block(in->block) : nullptr;
    if (bd == nullptr) {
        report("EATTEDIT: select a block reference.");
        return;
    }
    if (bd->content.attdefs.empty()) {
        report("That block has no attributes.");
        return;
    }
    std::vector<std::string> values = store_.insert_attribs(*in);
    for (std::size_t i = values.size(); i < bd->content.attdefs.size(); ++i) {
        values.push_back(bd->content.attdefs[i].def);
    }
    values.resize(bd->content.attdefs.size());
    bool changed = false;
    for (std::size_t i = 0; i < c.values.size() && i < values.size(); ++i) {
        if (values[i] != c.values[i]) {
            values[i] = c.values[i];
            changed = true;
        }
    }
    if (!changed) {
        report("Attributes unchanged.");
        return;
    }
    const Command original = capture_entity(c.handle);
    remove_indexed(c.handle);
    push_erase_item(c.group, c.handle, original);
    AddInsertCommand nc = std::get<AddInsertCommand>(original);
    nc.attribs = values;
    const Command add = nc;
    const EntityHandle nh = create_indexed(add);
    push_create_item(c.group, nh, add);
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Attributes updated.");
}

void GeometryEngine::apply_block_attdefs(const SetBlockAttDefsCommand& c) {
    std::uint16_t bi = 0;
    bool found = false;
    for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
        if (upper_ascii(store_.block(i)->name) == upper_ascii(c.name)) {
            bi = i;
            found = true;
        }
    }
    if (!found) {
        report("No block named \"" + c.name + "\".");
        return;
    }
    const BlockDef* old = store_.block(bi);
    for (const BlockAttDefInfo& a : c.attdefs) {
        if (a.tag.empty()) {
            report("BATTMAN: every attribute needs a tag.");
            return;
        }
    }
    // The new definitions: a matching tag keeps its old text placement and styling; a new
    // tag goes one line below the last definition (or at the base point).
    std::vector<BlockAttDef> defs;
    std::vector<int> from_old; // index into the old list, or -1 for a new attribute
    Vec2 next = old->base;
    double step = 2.5;
    if (!old->content.attdefs.empty()) {
        const BlockAttDef& last = old->content.attdefs.back();
        next = {last.text.pos.x, last.text.pos.y - last.text.height * 1.6};
        step = last.text.height * 1.6;
    }
    for (const BlockAttDefInfo& a : c.attdefs) {
        int oi = -1;
        for (std::size_t j = 0; j < old->content.attdefs.size(); ++j) {
            if (upper_ascii(old->content.attdefs[j].tag) == upper_ascii(a.tag)) {
                oi = static_cast<int>(j);
            }
        }
        BlockAttDef d;
        if (oi >= 0) {
            d = old->content.attdefs[static_cast<std::size_t>(oi)];
        } else {
            d.text.pos = next;
            next.y -= step;
        }
        d.tag = a.tag;
        d.prompt = a.prompt;
        d.def = a.def;
        d.flags = a.flags;
        if (a.height > 0.0) {
            d.text.height = a.height;
        }
        defs.push_back(std::move(d));
        from_old.push_back(oi);
    }
    // References first (their values are read against the OLD definitions), then the
    // definition itself. Each synced reference is an erase + create, so undo works.
    int synced = 0;
    if (c.sync) {
        std::vector<EntityHandle> refs;
        const auto& arena = store_.inserts();
        for (std::uint32_t i = 0; i < arena.slot_count(); ++i) {
            if (arena.alive(i) && arena.data()[i].block == bi) {
                refs.push_back(EntityHandle{i, arena.generations()[i], EntityKind::Insert});
            }
        }
        for (const EntityHandle h : refs) {
            const InsertData* in = store_.insert(h);
            std::vector<std::string> before = store_.insert_attribs(*in);
            for (std::size_t i = before.size(); i < old->content.attdefs.size(); ++i) {
                before.push_back(old->content.attdefs[i].def);
            }
            std::vector<std::string> after;
            for (std::size_t i = 0; i < defs.size(); ++i) {
                const int oi = from_old[i];
                after.push_back(oi >= 0 && static_cast<std::size_t>(oi) < before.size()
                                    ? before[static_cast<std::size_t>(oi)]
                                    : defs[i].def);
            }
            const Command original = capture_entity(h);
            remove_indexed(h);
            push_erase_item(c.group, h, original);
            AddInsertCommand nc = std::get<AddInsertCommand>(original);
            nc.attribs = after;
            const Command add = nc;
            push_create_item(c.group, create_indexed(add), add);
            ++synced;
        }
    }
    BlockDef def = *old;
    def.content.attdefs = std::move(defs);
    store_.redefine_block(bi, def);
    selection_.clear();
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Block \"" + def.name + "\": " + std::to_string(def.content.attdefs.size()) +
           " attribute(s)" + (c.sync ? ", " + std::to_string(synced) + " reference(s) synced." : "."));
}

EntityHandle GeometryEngine::viewport_at(Vec2 pick, double pick_radius) const {
    // The viewport under the point on the active layout (inside it), else the one whose
    // frame is within the aperture.
    EntityHandle target = EntityHandle::null();
    const auto& vps = store_.viewports();
    for (std::uint32_t i = 0; i < vps.slot_count(); ++i) {
        if (!vps.alive(i)) {
            continue;
        }
        const ViewportData& v = vps.data()[i];
        const std::uint8_t space = store_.mspace_viewport().is_null() ? store_.active_space()
                                                                      : store_.mspace_layout();
        if (v.props.space() == space && std::abs(pick.x - v.center.x) <= v.width * 0.5 &&
            std::abs(pick.y - v.center.y) <= v.height * 0.5) {
            target = EntityHandle{i, vps.generations()[i], EntityKind::Viewport};
        }
    }
    if (target.is_null()) {
        const EntityHandle near = pick_nearest(pick, pick_radius);
        if (near.kind == EntityKind::Viewport) {
            target = near;
        }
    }
    return target;
}

void GeometryEngine::apply_vplayer(const SetViewportLayerFreezeCommand& c) {
    using Op = SetViewportLayerFreezeCommand::Op;
    using Target = SetViewportLayerFreezeCommand::Target;
    const std::uint16_t nlayers = static_cast<std::uint16_t>(store_.layer_count());
    const auto layer_name = [&](std::uint16_t li) {
        const Layer* l = store_.layer(li);
        return l != nullptr ? l->name : std::string("?");
    };
    const auto viewport_label = [&](EntityHandle h) {
        const ViewportData* v = store_.viewport(h);
        const Layout* lay = v != nullptr ? store_.layout_by_id(v->props.space()) : nullptr;
        return "viewport " + std::to_string(h.index + 1) +
               (lay != nullptr ? " (" + lay->name + ")" : std::string());
    };

    // The layers: named (case-insensitive), plus the current selection's when asked.
    std::vector<std::uint16_t> layers;
    const auto add_layer_index = [&](std::uint16_t li) {
        if (std::find(layers.begin(), layers.end(), li) == layers.end()) {
            layers.push_back(li);
        }
    };
    std::string unknown;
    for (const std::string& name : c.layer_names) {
        if (name.empty()) {
            continue;
        }
        bool found = false;
        for (std::uint16_t li = 0; li < nlayers; ++li) {
            if (upper_ascii(store_.layer(li)->name) == upper_ascii(name)) {
                add_layer_index(li);
                found = true;
            }
        }
        if (!found) {
            unknown += (unknown.empty() ? "" : ", ") + name;
        }
    }
    if (c.from_selection) {
        for (const EntityHandle h : selection_) {
            if (const EntityProps* p = store_.props(h)) {
                add_layer_index(p->layer);
            }
        }
    }
    const std::string unknown_note = unknown.empty() ? "" : " (no layer named " + unknown + ")";

    if (c.op == Op::List) {
        std::string msg;
        const auto& vps = store_.viewports();
        for (std::uint32_t i = 0; i < vps.slot_count(); ++i) {
            if (!vps.alive(i)) {
                continue;
            }
            const EntityHandle h{i, vps.generations()[i], EntityKind::Viewport};
            std::string names;
            for (const std::uint16_t li : vps.data()[i].frozen_layers) {
                names += (names.empty() ? "" : ", ") + layer_name(li);
            }
            msg += (msg.empty() ? "" : "; ") + viewport_label(h) + ": " +
                   (names.empty() ? std::string("nothing frozen") : names);
        }
        report(msg.empty() ? "No viewports." : "Frozen per viewport -- " + msg + ".");
        return;
    }
    if (c.op == Op::VisDefault) {
        if (layers.empty()) {
            report("VPLAYER: no layers to change" + unknown_note + ".");
            return;
        }
        for (const std::uint16_t li : layers) {
            Layer l = *store_.layer(li);
            l.vp_freeze_new = c.value;
            store_.set_layer(li, l);
        }
        dirty_ = true;
        report(std::to_string(layers.size()) + " layer(s) " + (c.value ? "frozen" : "thawed") +
               " by default in new viewports" + unknown_note + ".");
        return;
    }
    if (c.op == Op::Newfrz) {
        int made = 0;
        std::string existing;
        for (const std::string& name : c.layer_names) {
            if (name.empty()) {
                continue;
            }
            bool taken = false;
            for (std::uint16_t li = 0; li < nlayers; ++li) {
                taken = taken || upper_ascii(store_.layer(li)->name) == upper_ascii(name);
            }
            if (taken) {
                existing += (existing.empty() ? "" : ", ") + name;
                continue;
            }
            Layer l;
            l.name = name;
            l.vp_freeze_new = true;
            const std::uint16_t li = store_.add_layer(l);
            const auto& vps = store_.viewports();
            for (std::uint32_t i = 0; i < vps.slot_count(); ++i) {
                if (vps.alive(i)) {
                    std::vector<std::uint16_t> list = vps.data()[i].frozen_layers;
                    list.push_back(li);
                    store_.set_viewport_frozen_layers(
                        EntityHandle{i, vps.generations()[i], EntityKind::Viewport}, std::move(list));
                }
            }
            ++made;
        }
        geom_dirty_ = true;
        dirty_ = true;
        report(std::to_string(made) + " new layer(s) frozen in all viewports" +
               (existing.empty() ? "" : " (already exists: " + existing + ")") + ".");
        return;
    }

    // Freeze / Thaw / Reset: which viewports.
    std::vector<EntityHandle> targets;
    switch (c.target) {
    case Target::Current:
        if (!store_.mspace_viewport().is_null()) {
            targets.push_back(store_.mspace_viewport());
        }
        break;
    case Target::All: {
        const auto& vps = store_.viewports();
        for (std::uint32_t i = 0; i < vps.slot_count(); ++i) {
            if (vps.alive(i)) {
                targets.push_back(EntityHandle{i, vps.generations()[i], EntityKind::Viewport});
            }
        }
        break;
    }
    case Target::Pick:
        if (const EntityHandle t = viewport_at(c.pick, c.pick_radius); !t.is_null()) {
            targets.push_back(t);
        }
        break;
    }
    if (targets.empty()) {
        report(c.target == Target::Current
                   ? "VPLAYER: no current viewport -- MSPACE into one, or answer All / Select."
                   : "VPLAYER: no viewport there.");
        return;
    }
    if (c.op != Op::Reset && layers.empty()) {
        report("VPLAYER: no layers to " + std::string(c.op == Op::Freeze ? "freeze" : "thaw") +
               unknown_note + ".");
        return;
    }
    int changed = 0;
    for (const EntityHandle h : targets) {
        const ViewportData* v = store_.viewport(h);
        std::vector<std::uint16_t> list = v->frozen_layers;
        if (c.op == Op::Reset) {
            list.clear();
            for (std::uint16_t li = 0; li < nlayers; ++li) {
                if (store_.layer(li)->vp_freeze_new) {
                    list.push_back(li);
                }
            }
        } else if (c.op == Op::Freeze) {
            for (const std::uint16_t li : layers) {
                if (std::find(list.begin(), list.end(), li) == list.end()) {
                    list.push_back(li);
                }
            }
        } else {
            for (const std::uint16_t li : layers) {
                std::erase(list, li);
            }
        }
        if (list != v->frozen_layers) {
            store_.set_viewport_frozen_layers(h, std::move(list));
            ++changed;
        }
    }
    if (changed > 0) {
        geom_dirty_ = true;
        dirty_ = true;
        prune_selection();
    }
    std::string what;
    if (c.op == Op::Reset) {
        what = "reset to the layer defaults";
    } else {
        std::string names;
        for (const std::uint16_t li : layers) {
            names += (names.empty() ? "" : ", ") + layer_name(li);
        }
        what = std::string(c.op == Op::Freeze ? "froze " : "thawed ") + names;
    }
    report("VPLAYER: " + what + " in " + std::to_string(targets.size()) + " viewport(s)" +
           (changed == 0 ? " (no change)" : "") + unknown_note + ".");
}

std::uint16_t GeometryEngine::load_xref_definition(const std::string& full_path,
                                                   const std::string& name,
                                                   const std::string& xref_path, std::string& err,
                                                   std::uint8_t* src_insunits, bool bind) {
    io::Document doc;
    const io::IoResult r = lower_ext(full_path) == ".dxf" ? io::load_dxf(full_path, doc)
                                                          : io::load_native(full_path, doc);
    if (!r.ok) {
        err = r.message;
        return 0xFFFF;
    }
    if (src_insunits != nullptr) {
        *src_insunits = doc.display_units.insunits;
    }
    GeometryStore tmp;
    tmp.set_font_engine(store_.font_engine());
    io::populate_store(tmp, doc);
    // The source's own blocks come along as "name|block" so its references keep
    // working; their indices are remapped from the source table to ours.
    std::vector<std::uint16_t> remap(tmp.block_count(), 0xFFFF);
    std::vector<bool> added(tmp.block_count(), true); // false: one of ours, kept as it is
    const auto find_block = [&](const std::string& n) -> std::uint16_t {
        for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
            if (same_table_name(store_.block(i)->name, n)) {
                return i;
            }
        }
        return 0xFFFF;
    };
    for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(tmp.block_count()); ++i) {
        BlockDef nested = *tmp.block(i);
        if (!bind) {
            nested.name = name + "|" + nested.name;
        }
        nested.xref_path.clear();
        const std::uint16_t existing = find_block(nested.name);
        if (existing != 0xFFFF && bind) {
            remap[i] = existing; // AutoCAD keeps the drawing's own definition
            added[i] = false;
        } else if (existing != 0xFFFF) {
            store_.redefine_block(existing, nested);
            remap[i] = existing;
        } else {
            remap[i] = store_.add_block(nested);
        }
    }
    const auto remap_inserts = [&](BlockContent& bc) {
        for (InsertData& in : bc.inserts) {
            in.block = in.block < remap.size() ? remap[in.block] : 0;
        }
    };
    for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(tmp.block_count()); ++i) {
        if (!added[i]) {
            continue;
        }
        BlockDef fixed = *store_.block(remap[i]);
        remap_inserts(fixed.content);
        store_.redefine_block(remap[i], fixed);
    }
    BlockDef def;
    def.name = name;
    def.base = doc.insbase; // the drawing's INSBASE (BASE), as AutoCAD inserts and attaches it
    def.xref_path = xref_path;
    if (bind) {
        // Inserted at this drawing's units (an xref is scaled as it is attached); a
        // unitless drawing counts as INSUNITSDEFSOURCE's.
        def.units = doc.display_units.insunits != 0 ? doc.display_units.insunits : insunits_def_source_;
    }
    std::vector<EntityHandle> taken;
    int skipped = 0;
    collect_block_content_from(tmp, block_material(tmp), def.content, taken, skipped);
    remap_inserts(def.content);
    const std::uint16_t existing = find_block(name);
    if (existing != 0xFFFF) {
        redefine_block_by_tags(existing, def);
        return existing;
    }
    return store_.add_block(def);
}

namespace {
/// A data link's cells: an Excel workbook's sheet (its first, or the one named), else a CSV
/// file's -- all of them, or the link's range.
bool read_grid(const DataLink& link, std::vector<std::vector<std::string>>& rows) {
    std::string ext = std::filesystem::path(link.path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    bool ok = false;
    if (ext == ".xlsx" || ext == ".xlsm") {
        std::string error;
        ok = io::read_xlsx(link.path, rows, error, link.sheet);
    } else {
        ok = io::load_csv(link.path, rows).ok;
    }
    return ok && (link.range.empty() || io::crop_to_range(rows, link.range));
}

bool table_grid_fits(const std::vector<std::vector<std::string>>& grid) {
    constexpr std::size_t limit = std::numeric_limits<std::uint16_t>::max();
    return grid.size() <= limit && std::all_of(grid.begin(), grid.end(), [](const auto& row) {
        return row.size() <= limit;
    });
}

/// Grow the table's stored row heights so every cell's text fits, as it is drawn (#162).
void fit_table_rows(AddTableCommand& t, const TableStyle* st) {
    if (t.cells.size() != t.texts.size()) {
        return;
    }
    TableData data;
    data.rows = t.rows;
    data.cols = t.cols;
    data.has_title = t.has_title;
    data.has_header = t.has_header;
    std::vector<TableCellView> views;
    views.reserve(t.cells.size());
    for (std::size_t i = 0; i < t.cells.size(); ++i) {
        views.push_back({t.texts[i], t.cells[i].span_cols, t.cells[i].span_rows, t.cells[i].align});
    }
    t.row_heights = table_fitted_row_heights(data, views, t.row_heights, st != nullptr ? *st : TableStyle{});
}

/// A table holding `grid` (rows of cells), sized for the style's data text.
/// Reject unrepresentable dimensions before allocating cells or narrowing their counts.
std::optional<AddTableCommand> table_from_grid(const std::vector<std::vector<std::string>>& grid, const TableStyle* st) {
    if (!table_grid_fits(grid)) return std::nullopt;
    std::size_t ncols = 1;
    for (const auto& line : grid) {
        ncols = std::max(ncols, line.size());
    }
    const double h = st != nullptr ? st->data_height : 2.5;
    const double margin = st != nullptr ? st->margin : 0.4;
    AddTableCommand t;
    t.rows = static_cast<std::uint16_t>(std::max<std::size_t>(grid.size(), 1));
    t.cols = static_cast<std::uint16_t>(ncols);
    for (std::size_t col = 0; col < t.cols; ++col) {
        std::size_t longest = 4;
        for (const auto& line : grid) {
            longest = std::max(longest, col < line.size() ? line[col].size() : std::size_t{0});
        }
        t.col_widths.push_back(h * 0.8 * static_cast<double>(longest) + 2.0 * margin * h + h);
    }
    t.row_heights.assign(t.rows, h * 3.6);
    for (std::size_t r = 0; r < t.rows; ++r) {
        for (std::size_t col = 0; col < t.cols; ++col) {
            t.cells.push_back(TableCell{});
            t.texts.push_back(r < grid.size() && col < grid[r].size() ? grid[r][col] : std::string());
        }
    }
    fit_table_rows(t, st); // a cell from the file can hold several lines
    return t;
}
} // namespace

namespace {
/// The point of segment ab nearest p.
Vec2 nearest_on_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double len2 = dot(ab, ab);
    if (len2 < 1e-24) {
        return a;
    }
    const double t = std::clamp(dot(p - a, ab) / len2, 0.0, 1.0);
    return a + ab * t;
}
} // namespace

void GeometryEngine::apply_dim_break(const DimBreakCommand& c) {
    using Mode = DimBreakCommand::Mode;
    std::vector<EntityHandle> dims;
    if (c.selection) {
        prune_selection();
        for (const EntityHandle h : selection_) {
            if (h.kind == EntityKind::Dimension) {
                dims.push_back(h);
            }
        }
    } else if (const EntityHandle h = pick_nearest(c.pick, c.pick_radius); h.kind == EntityKind::Dimension && !h.is_null()) {
        dims.push_back(h);
    }
    if (dims.empty()) {
        report("Select a dimension.");
        return;
    }
    EntityHandle breaker = EntityHandle::null();
    if (c.mode == Mode::Object) {
        breaker = pick_nearest(c.object, c.pick_radius);
        if (breaker.is_null() || breaker == dims.front()) {
            report("Select an object that crosses the dimension.");
            return;
        }
    }
    int changed = 0;
    std::vector<EntityHandle> renewed;
    for (const EntityHandle h : dims) {
        const Command original = capture_entity(h);
        const auto* was = std::get_if<AddDimensionCommand>(&original);
        const DimData* d = store_.dimension(h);
        if (was == nullptr || d == nullptr) {
            continue;
        }
        std::vector<Vec2> brk = c.mode == Mode::Remove ? std::vector<Vec2>{} : was->breaks;
        if (c.mode != Mode::Remove) {
            // The dimension's own lines, as they are with no breaks.
            const DimStyle* st = store_.dimstyle(d->style);
            DimTextParts parts = store_.dim_text_parts(*d);
            parts.breaks = {};
            const DimGeometry g = compute_dim_geometry(*d, st != nullptr ? *st : DimStyle{}, Rgb{}, parts);
            std::vector<Vec2> segs = g.dim_lines;
            segs.insert(segs.end(), g.ext_lines.begin(), g.ext_lines.end());
            if (c.mode == Mode::Manual) {
                // Both points onto the line nearest the first.
                std::size_t best = segs.size();
                double best_d = std::numeric_limits<double>::infinity();
                for (std::size_t i = 0; i + 1 < segs.size(); i += 2) {
                    const double dd = distance(c.p1, nearest_on_segment(c.p1, segs[i], segs[i + 1]));
                    if (dd < best_d) {
                        best_d = dd;
                        best = i;
                    }
                }
                if (best < segs.size()) {
                    brk.push_back(nearest_on_segment(c.p1, segs[best], segs[best + 1]));
                    brk.push_back(nearest_on_segment(c.p2, segs[best], segs[best + 1]));
                }
            } else {
                Vec2 lo{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
                Vec2 hi{-lo.x, -lo.y};
                for (const Vec2& p : segs) {
                    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
                    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
                }
                const std::vector<EntityHandle> others =
                    c.mode == Mode::Object ? std::vector<EntityHandle>{breaker} : all_live();
                std::vector<Vec2> tess;
                for (const EntityHandle o : others) {
                    if (o == h || o.kind == EntityKind::Text || o.kind == EntityKind::MText) {
                        continue;
                    }
                    Vec2 omin;
                    Vec2 omax;
                    if (entity_aabb(store_, o, omin, omax) &&
                        (omax.x < lo.x || omin.x > hi.x || omax.y < lo.y || omin.y > hi.y)) {
                        continue; // nowhere near
                    }
                    tess.clear();
                    kernel_.tessellate(store_, o, kDefaultTessTolerance, tess);
                    const bool pairs = o.kind == EntityKind::Insert || o.kind == EntityKind::Dimension;
                    const std::size_t step = pairs ? 2 : 1;
                    for (std::size_t j = 0; j + 1 < tess.size(); j += step) {
                        for (std::size_t i = 0; i + 1 < segs.size(); i += 2) {
                            Vec2 x;
                            if (!segment_intersection(segs[i], segs[i + 1], tess[j], tess[j + 1], x)) {
                                continue;
                            }
                            bool known = false;
                            for (std::size_t k = 0; k + 1 < brk.size(); k += 2) {
                                known = known || distance(brk[k], x) < 1e-6;
                            }
                            if (!known) {
                                brk.push_back(x); // a break centred on the crossing
                                brk.push_back(x);
                            }
                        }
                    }
                }
            }
        }
        if (brk == was->breaks) {
            continue;
        }
        AddDimensionCommand edited = *was;
        edited.breaks = std::move(brk);
        edited.group = c.group;
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        const Command add = edited;
        const EntityHandle nh = create_indexed(add);
        push_create_item(c.group, nh, add);
        renewed.push_back(nh);
        ++changed;
    }
    if (!renewed.empty()) {
        selection_ = renewed;
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
    }
    report(std::to_string(changed) + (changed == 1 ? " object modified." : " objects modified."));
}

namespace {
std::string handle_text(EntityHandle h) {
    return "'" + std::to_string(h.index) + ":" + std::to_string(h.generation);
}
std::optional<EntityHandle> handle_from_text(std::string_view t) {
    if (!t.empty() && t.front() == '\'') {
        t.remove_prefix(1);
    }
    const std::size_t colon = t.find(':');
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    try {
        const unsigned long index = std::stoul(std::string(t.substr(0, colon)));
        const unsigned long generation = std::stoul(std::string(t.substr(colon + 1)));
        return EntityHandle{static_cast<std::uint32_t>(index), static_cast<std::uint32_t>(generation), EntityKind::Insert};
    } catch (...) {
        return std::nullopt;
    }
}
std::vector<std::string> split_tabs(const std::string& line) {
    std::vector<std::string> out(1);
    for (const char ch : line) {
        if (ch == '\t') {
            out.emplace_back();
        } else if (ch != '\r') {
            out.back() += ch;
        }
    }
    return out;
}
} // namespace

void GeometryEngine::apply_attout(const AttOutCommand& c) {
    prune_selection();
    std::vector<EntityHandle> refs;
    std::vector<std::string> tags;
    for (const EntityHandle h : selection_) {
        const InsertData* in = h.kind == EntityKind::Insert ? store_.insert(h) : nullptr;
        const BlockDef* bd = in != nullptr ? store_.block(in->block) : nullptr;
        if (bd == nullptr || bd->content.attdefs.empty()) {
            continue;
        }
        refs.push_back(h);
        for (const BlockAttDef& a : bd->content.attdefs) {
            if (std::find(tags.begin(), tags.end(), a.tag) == tags.end()) {
                tags.push_back(a.tag);
            }
        }
    }
    if (refs.empty()) {
        report("No block references with attributes selected.");
        return;
    }
    const auto clean = [](std::string v) {
        std::replace(v.begin(), v.end(), '\t', ' ');
        std::replace(v.begin(), v.end(), '\n', ' ');
        return v;
    };
    std::ofstream f(c.path, std::ios::binary);
    f << "HANDLE\tBLOCKNAME";
    for (const std::string& t : tags) {
        f << '\t' << clean(t);
    }
    f << "\r\n";
    for (const EntityHandle h : refs) {
        const InsertData* in = store_.insert(h);
        const BlockDef* bd = store_.block(in->block);
        const std::vector<std::string> values = store_.insert_attribs(*in);
        f << handle_text(h) << '\t' << clean(bd->name);
        for (const std::string& t : tags) {
            std::string v = "<>";
            for (std::size_t i = 0; i < bd->content.attdefs.size(); ++i) {
                if (bd->content.attdefs[i].tag == t) {
                    v = i < values.size() ? values[i] : bd->content.attdefs[i].def;
                }
            }
            f << '\t' << clean(v);
        }
        f << "\r\n";
    }
    report(f.good() ? std::to_string(refs.size()) + (refs.size() == 1 ? " block reference" : " block references") +
                          " written to " + c.path + "."
                    : "ATTOUT: could not write " + c.path + ".");
}

void GeometryEngine::apply_attin(const AttInCommand& c) {
    std::ifstream f(c.path, std::ios::binary);
    if (!f) {
        report("ATTIN: cannot read " + c.path + ".");
        return;
    }
    std::string line;
    if (!std::getline(f, line)) {
        report("ATTIN: " + c.path + " is empty.");
        return;
    }
    const std::vector<std::string> head = split_tabs(line);
    if (head.size() < 2 || head[0] != "HANDLE") {
        report("ATTIN: " + c.path + " does not start with HANDLE and BLOCKNAME columns.");
        return;
    }
    int updated = 0;
    int missing = 0;
    std::vector<EntityHandle> renewed;
    while (std::getline(f, line)) {
        const std::vector<std::string> row = split_tabs(line);
        if (row.empty() || row[0].empty()) {
            continue;
        }
        const std::optional<EntityHandle> h = handle_from_text(row[0]);
        const InsertData* in = h ? store_.insert(*h) : nullptr;
        const BlockDef* bd = in != nullptr ? store_.block(in->block) : nullptr;
        if (bd == nullptr) {
            ++missing;
            continue;
        }
        std::vector<std::string> values = store_.insert_attribs(*in);
        for (std::size_t i = values.size(); i < bd->content.attdefs.size(); ++i) {
            values.push_back(bd->content.attdefs[i].def);
        }
        values.resize(bd->content.attdefs.size());
        bool changed = false;
        for (std::size_t col = 2; col < head.size() && col < row.size(); ++col) {
            if (row[col] == "<>") {
                continue;
            }
            for (std::size_t i = 0; i < bd->content.attdefs.size(); ++i) {
                if (bd->content.attdefs[i].tag == head[col] && values[i] != row[col]) {
                    values[i] = row[col];
                    changed = true;
                }
            }
        }
        if (!changed) {
            continue;
        }
        const Command original = capture_entity(*h);
        remove_indexed(*h);
        push_erase_item(c.group, *h, original);
        AddInsertCommand nc = std::get<AddInsertCommand>(original);
        nc.attribs = values;
        const Command add = nc;
        const EntityHandle nh = create_indexed(add);
        push_create_item(c.group, nh, add);
        renewed.push_back(nh);
        ++updated;
    }
    if (!renewed.empty()) {
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
    }
    std::string said = std::to_string(updated) + (updated == 1 ? " block reference updated" : " block references updated");
    if (missing > 0) {
        said += "; " + std::to_string(missing) + (missing == 1 ? " not found" : " not found (the file is from another session or drawing)");
    }
    report(said + ".");
}

void GeometryEngine::apply_set_data_link(const SetDataLinkCommand& c) {
    std::vector<DataLink> links = store_.data_links();
    const std::uint16_t i = store_.data_link_index(c.name);
    if (c.remove) {
        if (i == 0xFFFF) {
            report("Data link \"" + c.name + "\" not found.");
            return;
        }
        links[i] = DataLink{}; // the slot stays, so other tables' links keep their places
        report("Data link \"" + c.name + "\" deleted.");
    } else {
        if (c.name.empty()) {
            report("A data link needs a name.");
            return;
        }
        if (i != 0xFFFF) {
            links[i].path = c.path;
            links[i].sheet = c.sheet;
            links[i].range = c.range;
        } else {
            links.push_back(DataLink{c.name, c.path, c.sheet, c.range});
        }
        report("Data link \"" + c.name + "\": " + c.path + ".");
    }
    store_.set_data_links(std::move(links));
    geom_dirty_ = true;
    dirty_ = true;
}

bool GeometryEngine::apply_insert_linked_table(const InsertLinkedTableCommand& c) {
    const std::uint16_t li = store_.data_link_index(c.link);
    if (li == 0xFFFF) {
        report("Data link \"" + c.link + "\" not found.");
        return false;
    }
    const DataLink link = store_.data_links()[li];
    std::vector<std::vector<std::string>> grid;
    if (!read_grid(link, grid)) {
        report("Data link \"" + link.name + "\": cannot read " + link.path + ".");
        return false;
    }
    const std::uint16_t style = c.style < store_.table_styles().size() ? c.style : store_.current_table_style();
    auto table = table_from_grid(grid, store_.table_style(style));
    if (!table) {
        report("Data link \"" + link.name + "\": the table exceeds 65,535 rows or columns. Choose a smaller linked range.");
        return false;
    }
    AddTableCommand t = std::move(*table);
    t.pos = c.pos;
    t.style = style;
    t.group = c.group;
    t.link = li;
    const Command add = t;
    const EntityHandle nh = create_indexed(add);
    push_create_item(c.group, nh, add);
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Table from data link \"" + link.name + "\": " + std::to_string(t.rows) + " rows, " +
           std::to_string(t.cols) + " columns.");
    return true;
}

void GeometryEngine::apply_add_block_mleader(const AddBlockMLeaderCommand& c) {
    if (c.vertices.empty()) {
        return;
    }
    // The block: the drawing's, or one of AutoCAD's standard tag blocks, added now.
    std::optional<std::uint16_t> index;
    for (std::size_t i = 0; i < store_.block_count(); ++i) {
        const BlockDef* d = store_.block(static_cast<std::uint16_t>(i));
        if (d != nullptr && same_table_name(d->name, c.block)) {
            index = static_cast<std::uint16_t>(i);
            break;
        }
    }
    if (!index) {
        const std::optional<BlockContent> standard = standard_tag_block(c.block);
        if (!standard) {
            report("Block \"" + c.block + "\" not found.");
            return;
        }
        BlockDef def;
        def.name = std::string(standard_tag_block_name(c.block));
        def.content = *standard;
        index = store_.add_block(def);
    }
    const double scale = c.scale > 0.0 ? c.scale : 1.0;
    // Placed as AutoCAD attaches it: its extents touch the end of the landing, on the side
    // the landing points to, centred across it.
    const Vec2 end = c.vertices.back();
    const Vec2 dir = c.vertices.size() >= 2 ? end - c.vertices[c.vertices.size() - 2] : Vec2{1.0, 0.0};
    Vec2 pos = end;
    if (const auto ext = block_item_extents(store_, *index, scale)) {
        const auto [lo, hi] = *ext;
        if (std::abs(dir.x) >= std::abs(dir.y)) {
            pos = {dir.x >= 0.0 ? end.x - lo.x : end.x - hi.x, end.y - (lo.y + hi.y) * 0.5};
        } else {
            pos = {end.x - (lo.x + hi.x) * 0.5, dir.y >= 0.0 ? end.y - lo.y : end.y - hi.y};
        }
    }
    AddMLeaderCommand m;
    m.vertices = c.vertices;
    m.style = c.style;
    m.block.pos = pos;
    m.block.height = scale;
    for (std::size_t i = 0; i < c.values.size(); ++i) {
        m.content += (i == 0 ? "" : "\x1F") + c.values[i];
    }
    m.group = c.group;
    m.overrides = c.overrides;
    m.leader_flags = c.leader_flags;
    m.mlstyle = c.mlstyle;
    m.content_type = 1;
    m.block_index = *index;
    const EntityHandle h = create_indexed(m);
    push_create_item(c.group, h, m);
    selection_.clear();
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Multileader placed.");
}

void GeometryEngine::apply_collect_mleaders(const CollectMLeadersCommand& c) {
    prune_selection();
    // The multileaders with block content, in the order selected: the first gives the leader
    // and the block; the others' items join it.
    std::vector<EntityHandle> picked;
    for (const EntityHandle h : selection_) {
        const MLeaderData* m = h.kind == EntityKind::MLeader && selectable(h) ? store_.mleader(h) : nullptr;
        if (m != nullptr && m->content == 1) {
            picked.push_back(h);
        }
    }
    if (picked.size() < 2) {
        report("Select two or more multileaders with blocks to collect.");
        return;
    }
    const Command first_cmd = capture_entity(picked.front());
    AddMLeaderCommand x = std::get<AddMLeaderCommand>(first_cmd);
    std::string items(store_.string_of(store_.mleader(picked.front())->text));
    std::size_t skipped = 0;
    std::vector<EntityHandle> gone{picked.front()};
    for (std::size_t i = 1; i < picked.size(); ++i) {
        const MLeaderData* m = store_.mleader(picked[i]);
        if (m->block != x.block_index) {
            ++skipped; // a different block: left as it is
            continue;
        }
        items += "\x1E" + std::string(store_.string_of(m->text));
        gone.push_back(picked[i]);
    }
    if (gone.size() < 2) {
        report("The multileaders selected have different blocks.");
        return;
    }
    x.content = std::move(items);
    x.collect = c.collect;
    x.block.pos = c.at;
    x.group = c.group;
    // The leader goes from its arrowhead to the nearer side of the blocks, its landing (if it
    // has one) as long as before.
    Vec2 lo = c.at;
    Vec2 hi = c.at;
    if (const auto ext = block_item_extents(store_, x.block_index, x.block.height > 0.0 ? x.block.height : 1.0)) {
        const Vec2 size = ext->second - ext->first;
        const auto n = static_cast<std::size_t>(std::count(x.content.begin(), x.content.end(), '\x1E')) + 1;
        lo = c.at + ext->first;
        hi = c.at + ext->second;
        for (std::size_t i = 1; i < n; ++i) {
            const Vec2 off = collected_offset(i, c.collect, size);
            lo = {std::min(lo.x, c.at.x + off.x + ext->first.x), std::min(lo.y, c.at.y + off.y + ext->first.y)};
            hi = {std::max(hi.x, c.at.x + off.x + ext->second.x), std::max(hi.y, c.at.y + off.y + ext->second.y)};
        }
    }
    const Vec2 arrow = x.vertices.front();
    const bool left = arrow.x < (lo.x + hi.x) * 0.5;
    const Vec2 end{left ? lo.x : hi.x, (lo.y + hi.y) * 0.5};
    const bool landing = (x.leader_flags & LeaderForm::kLanding) != 0 && x.vertices.size() >= 2;
    const double landing_len = landing ? distance(x.vertices[x.vertices.size() - 2], x.vertices.back()) : 0.0;
    x.vertices = {arrow};
    if (landing) {
        x.vertices.push_back(end + Vec2{left ? -landing_len : landing_len, 0.0});
    }
    x.vertices.push_back(end);
    x.extra_tips.clear();
    for (const EntityHandle h : gone) {
        const Command before = capture_entity(h);
        remove_indexed(h);
        push_erase_item(c.group, h, before);
    }
    const EntityHandle nh = create_indexed(x);
    push_create_item(c.group, nh, x);
    selection_.clear();
    selection_.push_back(nh);
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(std::to_string(gone.size()) + " multileaders collected." +
           (skipped != 0 ? " " + std::to_string(skipped) + " with another block left as they were." : std::string()));
}

void GeometryEngine::apply_mleader_edit(const MLeaderEditCommand& c) {
    using Op = MLeaderEditCommand::Op;
    mleader_edit_changed_ = false;
    if (c.op == Op::Begin) {
        const EntityHandle h = pick_nearest(c.pick, c.radius);
        mleaderedit_ = h.kind == EntityKind::MLeader ? h : EntityHandle::null();
        if (mleaderedit_.is_null()) {
            report("Select a multileader.");
        }
        return;
    }
    if (c.op == Op::End || !store_.is_valid(mleaderedit_)) {
        if (c.op != Op::End) {
            report("Select a multileader.");
        }
        mleaderedit_ = EntityHandle::null();
        return;
    }
    const Command original = capture_entity(mleaderedit_);
    Command made = original;
    auto& m = std::get<AddMLeaderCommand>(made);
    if (m.vertices.empty()) {
        return;
    }
    if (c.op == Op::Add) {
        if (m.extra_tips.size() >= 255) {
            report("A multileader takes no more leaders.");
            return;
        }
        m.extra_tips.push_back(c.pick);
    } else {
        // The leader nearest the pick: the first one (its path up to the landing) or one added.
        const Vec2 attach = mleader_attach(m.vertices, m.leader_flags);
        const auto seg_dist = [](Vec2 a, Vec2 b, Vec2 p) {
            const Vec2 d = b - a;
            const double l2 = length_squared(d);
            const double t = l2 > 0.0 ? std::clamp(dot(p - a, d) / l2, 0.0, 1.0) : 0.0;
            return distance(a + d * t, p);
        };
        double best = c.radius;
        std::optional<std::size_t> which; // index into extra_tips; nullopt with `first` = the first leader
        bool first = false;
        for (std::size_t i = 1; i < m.vertices.size(); ++i) {
            if (m.vertices[i - 1] == attach) {
                break; // the landing is no leader
            }
            const double d = seg_dist(m.vertices[i - 1], m.vertices[i], c.pick);
            if (d <= best) {
                best = d;
                first = true;
            }
        }
        for (std::size_t k = 0; k < m.extra_tips.size(); ++k) {
            const double d = seg_dist(m.extra_tips[k], attach, c.pick);
            if (d <= best) {
                best = d;
                which = k;
                first = false;
            }
        }
        if (!first && !which) {
            report("No leader of the multileader there.");
            return;
        }
        if (first) {
            if (m.extra_tips.empty()) {
                report("A multileader keeps one leader.");
                return;
            }
            // The first added leader takes the first one's place, on to the landing.
            std::vector<Vec2> path{m.extra_tips.front()};
            const auto at = std::find(m.vertices.begin(), m.vertices.end(), attach);
            path.insert(path.end(), at, m.vertices.end());
            m.vertices = std::move(path);
            m.extra_tips.erase(m.extra_tips.begin());
        } else {
            m.extra_tips.erase(m.extra_tips.begin() + static_cast<std::ptrdiff_t>(*which));
        }
    }
    remove_indexed(mleaderedit_);
    push_erase_item(c.group, mleaderedit_, original);
    const EntityHandle nh = create_indexed(made);
    push_create_item(c.group, nh, made);
    mleaderedit_ = nh;
    mleader_edit_changed_ = true;
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
}

void GeometryEngine::apply_table_export(const TableExportCommand& c) {
    const EntityHandle h = pick_nearest(c.pick, c.radius);
    if (h.kind != EntityKind::Table) {
        report("That is not a table.");
        return;
    }
    const Command cmd = capture_entity(h);
    const auto* t = std::get_if<AddTableCommand>(&cmd);
    if (t == nullptr) {
        return;
    }
    std::vector<std::vector<std::string>> grid(t->rows);
    for (std::size_t r = 0; r < t->rows; ++r) {
        for (std::size_t col = 0; col < t->cols; ++col) {
            const std::size_t k = r * t->cols + col;
            grid[r].push_back(k < t->texts.size() ? t->texts[k] : std::string());
        }
    }
    report(io::save_csv(c.path, grid).ok ? "Table exported to " + c.path + "."
                                   : "Could not write " + c.path + ".");
}

bool GeometryEngine::apply_data_link_update(const DataLinkUpdateCommand& c) {
    const std::vector<DataLink>& links = store_.data_links();
    const auto linked = [&](EntityHandle h) -> const DataLink* {
        const TableData* td = h.kind == EntityKind::Table ? store_.table(h) : nullptr;
        return td != nullptr && td->link < links.size() && !links[td->link].name.empty() ? &links[td->link] : nullptr;
    };
    std::vector<EntityHandle> targets;
    if (c.selection) {
        prune_selection();
        for (const EntityHandle h : selection_) {
            if (linked(h) != nullptr) {
                targets.push_back(h);
            }
        }
    } else {
        const std::uint16_t want = c.link.empty() ? 0xFFFF : store_.data_link_index(c.link);
        if (!c.link.empty() && want == 0xFFFF) {
            report("Data link \"" + c.link + "\" not found.");
            return false;
        }
        for (const EntityHandle h : all_live()) {
            if (const DataLink* l = linked(h); l != nullptr && (want == 0xFFFF || store_.table(h)->link == want)) {
                targets.push_back(h);
            }
        }
    }
    if (targets.empty()) {
        report("No tables with a data link.");
        return false;
    }
    int done = 0;
    int failed = 0;
    int oversized = 0;
    std::vector<EntityHandle> renewed;
    for (const EntityHandle h : targets) {
        const DataLink* linked_to = linked(h);
        if (linked_to == nullptr) {
            continue;
        }
        const DataLink link = *linked_to;
        const Command original = capture_entity(h);
        const auto* was = std::get_if<AddTableCommand>(&original);
        if (was == nullptr) {
            continue;
        }
        if (c.write) {
            std::vector<std::vector<std::string>> grid(was->rows);
            for (std::size_t r = 0; r < was->rows; ++r) {
                for (std::size_t col = 0; col < was->cols; ++col) {
                    const std::size_t k = r * was->cols + col;
                    grid[r].push_back(k < was->texts.size() ? was->texts[k] : std::string());
                }
            }
            std::string ext = std::filesystem::path(link.path).extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (ext == ".xlsx" || ext == ".xlsm" || !link.range.empty()) {
                ++failed; // a workbook is never overwritten with plain text, nor a file with part of it
                continue;
            }
            if (io::save_csv(link.path, grid).ok) {
                ++done;
            } else {
                ++failed;
            }
            continue;
        }
        std::vector<std::vector<std::string>> grid;
        if (!read_grid(link, grid)) {
            ++failed;
            continue;
        }
        auto table = table_from_grid(grid, store_.table_style(was->style));
        if (!table) {
            ++oversized;
            continue;
        }
        AddTableCommand now = std::move(*table);
        if (now.rows == was->rows && now.cols == was->cols) {
            now = *was; // the same grid: only the contents change; sizes and merges stay
            for (std::size_t k = 0; k < now.texts.size(); ++k) {
                const std::size_t r = k / now.cols;
                const std::size_t col = k % now.cols;
                now.texts[k] = r < grid.size() && col < grid[r].size() ? grid[r][col] : std::string();
            }
            fit_table_rows(now, store_.table_style(now.style));
        } else {
            now.pos = was->pos;
            now.rotation = was->rotation;
            now.style = was->style;
            now.props = was->props;
            now.link = was->link;
        }
        now.group = c.group;
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        const Command add = now;
        const EntityHandle nh = create_indexed(add);
        push_create_item(c.group, nh, add);
        renewed.push_back(nh);
        ++done;
    }
    if (!renewed.empty()) {
        selection_ = renewed;
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
    }
    std::string said = std::to_string(done) + (c.write ? (done == 1 ? " data link written" : " data links written")
                                                       : (done == 1 ? " table updated" : " tables updated"));
    if (failed > 0) {
        said += "; " + std::to_string(failed) + (failed == 1 ? " file" : " files") + " could not be " +
                (c.write ? "written" : "read");
    }
    if (oversized > 0) {
        said += "; " + std::to_string(oversized) + (oversized == 1 ? " table exceeds" : " tables exceed") +
                " 65,535 rows or columns. Choose a smaller linked range";
    }
    report(said + ".");
    return !renewed.empty();
}

void GeometryEngine::apply_load_block_file(const LoadBlockFileCommand& c) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (c.path.empty() || !fs::is_regular_file(fs::path(c.path), ec)) {
        report("INSERT: cannot read \"" + c.path + "\".");
        return;
    }
    for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
        if (store_.block(i)->name != c.name) {
            continue;
        }
        if (!store_.block(i)->xref_path.empty()) {
            report("INSERT: \"" + c.name + "\" is an attached xref.");
            return;
        }
        if (!c.redefine) {
            return; // the block the drawing has is inserted
        }
    }
    std::string err;
    if (load_xref_definition(c.path, c.name, std::string(), err, nullptr, true) == 0xFFFF) {
        report("INSERT: " + err);
        return;
    }
    geom_dirty_ = true;
    dirty_ = true;
}

void GeometryEngine::apply_xref_attach(const XrefAttachCommand& c) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (c.path.empty() || !fs::is_regular_file(fs::path(c.path), ec)) {
        report("XREF: cannot read \"" + c.path + "\".");
        return;
    }
    const std::string name = fs::path(c.path).stem().string();
    for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
        if (same_table_name(store_.block(i)->name, name) && store_.block(i)->xref_path.empty()) {
            report("XREF: a block named \"" + name + "\" already exists in this drawing.");
            return;
        }
    }
    // Stored relative to the drawing's folder when the file lies inside it.
    std::string stored = fs::weakly_canonical(fs::path(c.path), ec).string();
    const std::string dir =
        active_folder();
    if (!dir.empty()) {
        const fs::path rel = fs::path(stored).lexically_relative(fs::weakly_canonical(fs::path(dir), ec));
        const std::string rs = rel.generic_string();
        if (!rs.empty() && rs != "." && rs.rfind("..", 0) != 0) {
            stored = rs;
        }
    }
    std::string err;
    std::uint8_t src_units = 0;
    const std::uint16_t bi = load_xref_definition(c.path, name, stored, err, &src_units);
    if (bi == 0xFFFF) {
        report("XREF: " + err);
        return;
    }
    // A drawing in other units comes in at this drawing's (INSUNITS): millimetres into
    // inches at 1/25.4.
    const double sc = (c.scale > 0.0 ? c.scale : 1.0) *
                      units::insunits_factor(src_units != 0 ? src_units : insunits_def_source_,
                                             store_.units().insunits != 0 ? store_.units().insunits : insunits_def_target_);
    AddInsertCommand ins{bi, c.pos, sc, sc, c.rotation, 0, {}, {}};
    const Command add = ins;
    const EntityHandle nh = create_indexed(add);
    push_create_item(c.group, nh, add);
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Xref \"" + name + "\" attached from \"" + stored + "\".");
}

void GeometryEngine::apply_xref_reload(const XrefReloadCommand& c) {
    namespace fs = std::filesystem;
    const std::string dir =
        active_folder();
    std::size_t done = 0;
    std::string failed;
    for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
        const BlockDef* b = store_.block(i);
        if (b->xref_path.empty() || (!c.name.empty() && b->name != c.name)) {
            continue;
        }
        const fs::path p(b->xref_path);
        const std::string full = p.is_absolute() || dir.empty() ? b->xref_path
                                                                  : (fs::path(dir) / p).string();
        std::string err;
        const std::string name = b->name;
        const std::string path = b->xref_path;
        if (load_xref_definition(full, name, path, err) == 0xFFFF) {
            failed += (failed.empty() ? "" : ", ") + name + " (" + err + ")";
        } else {
            ++done;
        }
    }
    geom_dirty_ = true;
    if (done == 0 && failed.empty()) {
        report(c.name.empty() ? "No xrefs to reload." : "No xref named \"" + c.name + "\".");
    } else {
        report(std::to_string(done) + " xref(s) reloaded" +
               (failed.empty() ? "." : "; could not read: " + failed + " (last read copy kept)."));
    }
}

void GeometryEngine::reload_all_xrefs() {
    bool any = false;
    for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
        any = any || !store_.block(i)->xref_path.empty();
    }
    if (any) {
        apply_xref_reload(XrefReloadCommand{});
    }
}

void GeometryEngine::apply_xref_detach(const XrefDetachCommand& c) {
    std::uint16_t bi = 0xFFFF;
    for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
        if (same_table_name(store_.block(i)->name, c.name) && !store_.block(i)->xref_path.empty()) {
            bi = i;
        }
    }
    if (bi == 0xFFFF) {
        report("XREF: no xref named \"" + c.name + "\".");
        return;
    }
    std::size_t erased = 0;
    for (const EntityHandle h : all_live()) {
        const InsertData* in = store_.insert(h);
        if (in != nullptr && in->block == bi) {
            const Command original = capture_entity(h);
            remove_indexed(h);
            push_erase_item(c.group, h, original);
            ++erased;
        }
    }
    if (erased > 0) {
        redo_.clear();
    }
    // Drop the definition and the nested ones nothing else uses (highest index first,
    // since removing renumbers those above it).
    const std::string prefix = c.name + "|";
    for (int i = static_cast<int>(store_.block_count()) - 1; i >= 0; --i) {
        const auto idx = static_cast<std::uint16_t>(i);
        const std::string& n = store_.block(idx)->name;
        if (n == c.name || n.rfind(prefix, 0) == 0) {
            store_.remove_block(idx); // refuses (keeps) a definition still in use
        }
    }
    geom_dirty_ = true;
    dirty_ = true;
    report("Xref \"" + c.name + "\" detached (" + std::to_string(erased) + " reference(s) erased).");
}

void GeometryEngine::apply_write_block(const WriteBlockCommand& c) {
    io::Document doc;
    std::size_t count = 0;
    if (c.name.empty()) {
        doc = io::document_from_store(store_);
        count = doc.entity_count();
    } else {
        const BlockDef* def = nullptr;
        for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
            if (same_table_name(store_.block(i)->name, c.name)) {
                def = store_.block(i);
            }
        }
        if (def == nullptr) {
            report("Block \"" + c.name + "\" not found.");
            return;
        }
        const Vec2 o = def->base;
        for (const LineData& l : def->content.lines) {
            doc.lines.push_back(io::DocLine{l.a - o, l.b - o, l.props});
        }
        for (const CircleData& ci : def->content.circles) {
            doc.circles.push_back(io::DocCircle{ci.center - o, ci.radius, ci.props});
        }
        for (const ArcData& a : def->content.arcs) {
            doc.arcs.push_back(io::DocArc{a.center - o, a.radius, a.start_angle, a.end_angle, a.props});
        }
        for (const BlockPolyline& p : def->content.polylines) {
            std::vector<Vec2> pts;
            for (const Vec2& v : p.verts) {
                pts.push_back(v - o);
            }
            doc.polylines.push_back(io::DocPolyline{pts, p.closed, p.props, p.bulges, 1.0, p.widths,
                                                    p.elevation, p.thickness});
        }
        for (const BlockText& t : def->content.texts) {
            doc.texts.push_back(
                io::DocText{t.pos - o, t.height, t.rotation, t.justify, t.content, t.props, {}, 0,
                            t.align - o, t.width_factor});
        }
        for (const BlockMText& m : def->content.mtexts) {
            io::DocMText dm{m.block, m.content, m.props};
            dm.block.pos = m.block.pos - o;
            doc.mtexts.push_back(std::move(dm));
        }
        for (const BlockHatch& bh : def->content.hatches) {
            io::DocHatch dh;
            for (const std::vector<Vec2>& loop : bh.loops) {
                std::vector<Vec2> moved;
                for (const Vec2& p : loop) {
                    moved.push_back(p - o);
                }
                dh.loops.push_back(std::move(moved));
            }
            dh.pattern_name = bh.pattern_name;
            dh.pattern_scale = bh.pattern_scale;
            dh.pattern_angle = bh.pattern_angle;
            dh.pattern_origin = bh.pattern_origin - o;
            dh.props = bh.props;
            dh.color2 = bh.color2;
            dh.iso = bh.iso;
            doc.hatches.push_back(std::move(dh));
        }
        for (const MLineData& bm : def->content.mlines) {
            io::DocMLine dm{bm.vertices, bm.breaks, bm.style, bm.scale, bm.justification, bm.closed,
                            bm.no_start_caps, bm.no_end_caps, bm.props};
            for (Vec2& p : dm.vertices) {
                p = p - o;
            }
            doc.mlines.push_back(std::move(dm));
        }
        if (!def->content.mlines.empty()) {
            doc.mline_styles = store_.mline_styles(); // the styles they are drawn in
        }
        if (!def->content.inserts.empty()) {
            // Nested inserts need their definitions: carry the whole block table.
            const io::Document whole = io::document_from_store(store_);
            doc.block_defs = whole.block_defs;
            for (const InsertData& ni : def->content.inserts) {
                const BlockDef* nd = store_.block(ni.block);
                doc.inserts.push_back(io::DocInsert{nd != nullptr ? nd->name : std::string{},
                                                    ni.pos - o, ni.scale_x, ni.scale_y, ni.rotation,
                                                    ni.props, {}});
            }
        }
        doc.layers = io::document_from_store(store_).layers;
        count = doc.entity_count();
    }
    const io::IoResult r = io::save_native(doc, c.path);
    if (!r.ok) {
        report("Wblock: could not write " + c.path + ": " + r.message);
        return;
    }
    report("Wrote " + std::to_string(count) + (count == 1 ? " object to " : " objects to ") + c.path + ".");
}

// FIELD values: the date, time, file name and login the text layout substitutes for
// %<Date>%, %<Time>%, %<Filename>% and %<Login>%. Refreshed on every rebuild, so a
// field is as current as the last edit or REGEN (AutoCAD's FIELDEVAL on regen).
text::FieldContext GeometryEngine::field_context_now() const {
    text::FieldContext fc = text::make_field_context(active_idx_ < doc_metas_.size() ? doc_metas_[active_idx_].path
                                                                                     : std::string());
    // The drawing's own: its properties (DWGPROPS) and when it was created and saved.
    const DrawingProps& dp = store_.drawing_props();
    fc.title = dp.title;
    fc.subject = dp.subject;
    fc.author = dp.author;
    fc.keywords = dp.keywords;
    fc.comments = dp.comments;
    fc.hyperlink_base = dp.hyperlink_base;
    fc.custom = dp.custom;
    fc.created = store_.times().created;
    fc.saved = store_.times().updated;
    return fc;
}

void GeometryEngine::apply_audit(bool fix) {
    int errors = 0;
    int fixed = 0;
    const std::uint64_t group = fix ? 0xA0D17ull : 0;
    std::vector<EntityHandle> to_erase;
    std::vector<std::pair<EntityHandle, Command>> to_replace;
    const std::size_t nlayers = store_.layer_count();
    const std::size_t nstyles = store_.dimstyles().size();
    const std::size_t nfonts = store_.fonts().size();
    const std::size_t ntstyles = store_.table_styles().size();
    const std::size_t nblocks = store_.block_count();
    const std::size_t nimages = store_.image_defs().size();

    for (const EntityHandle h : all_live()) {
        const EntityProps* pr = store_.props(h);
        bool bad_layer = pr != nullptr && pr->layer >= nlayers;
        bool bad_ref = false;   // fixable: style / font -> default
        bool erase = false;     // unfixable: missing definition or degenerate shape
        switch (h.kind) {
        case EntityKind::Dimension:
            bad_ref = store_.dimension(h)->style >= nstyles;
            break;
        case EntityKind::Leader:
            bad_ref = store_.leader(h)->style >= nstyles || store_.leader(h)->font >= nfonts;
            break;
        case EntityKind::MLeader:
            bad_ref = store_.mleader(h)->style >= nstyles;
            break;
        case EntityKind::Fcf:
            bad_ref = store_.fcf(h)->style >= nstyles;
            break;
        case EntityKind::Datum:
            bad_ref = store_.datum(h)->style >= nstyles;
            break;
        case EntityKind::Text:
            bad_ref = store_.text(h)->font >= nfonts ||
                      store_.text(h)->style >= store_.text_styles().size();
            break;
        case EntityKind::AttDef:
            bad_ref = store_.attdef(h)->text.font >= nfonts ||
                      store_.attdef(h)->text.style >= store_.text_styles().size();
            break;
        case EntityKind::Table:
            bad_ref = store_.table(h)->style >= ntstyles;
            break;
        case EntityKind::MLine:
            bad_ref = store_.mline(h)->style >= store_.mline_styles().size();
            break;
        case EntityKind::Insert:
            erase = store_.insert(h)->block >= nblocks;
            break;
        case EntityKind::Image:
            erase = store_.image(h)->def >= nimages;
            break;
        case EntityKind::Viewport:
            for (const std::uint16_t li : store_.viewport(h)->frozen_layers) {
                bad_ref = bad_ref || li >= nlayers; // VPLAYER list past the layer table
            }
            break;
        case EntityKind::Polyline:
            erase = store_.polyline(h)->count < 2;
            break;
        case EntityKind::Hatch: {
            const HatchData* hd = store_.hatch(h);
            for (const auto& loop : store_.hatch_loops(*hd)) {
                if (loop.size() < 3) {
                    erase = true;
                }
            }
            break;
        }
        case EntityKind::Point:
        case EntityKind::Line:
        case EntityKind::Circle:
        case EntityKind::Arc:
        case EntityKind::Spline:
        case EntityKind::MText:
        case EntityKind::Xline:
        case EntityKind::Ellipse:
            break;
        }
        if (bad_layer) {
            ++errors;
        }
        if (bad_ref) {
            ++errors;
        }
        if (erase) {
            ++errors;
        }
        if (!fix) {
            continue;
        }
        if (erase) {
            to_erase.push_back(h);
            fixed += (bad_layer ? 1 : 0) + (bad_ref ? 1 : 0) + 1;
            continue;
        }
        if (bad_layer && !bad_ref) {
            EntityProps fixed_props = *pr;
            fixed_props.layer = 0;
            store_.set_props(h, fixed_props);
            ++fixed;
            continue;
        }
        if (bad_ref) {
            Command c = capture_entity(h);
            std::visit(
                [&](auto& x) {
                    if constexpr (requires { x.style; }) {
                        if constexpr (std::is_same_v<std::decay_t<decltype(x.style)>, std::uint16_t>) {
                            x.style = 0;
                        }
                    }
                    if constexpr (requires { x.font; }) {
                        if constexpr (std::is_same_v<std::decay_t<decltype(x.font)>, std::string>) {
                            x.font.clear();
                        }
                    }
                    if constexpr (std::is_same_v<std::decay_t<decltype(x)>, AddTextCommand>) {
                        x.style.clear(); // back to Standard
                    }
                    if constexpr (std::is_same_v<std::decay_t<decltype(x)>, AddAttDefCommand>) {
                        x.text.style.clear();
                    }
                    if constexpr (std::is_same_v<std::decay_t<decltype(x)>, AddViewportCommand>) {
                        std::erase_if(x.frozen_layers,
                                      [&](std::uint16_t li) { return li >= nlayers; });
                    }
                    if constexpr (requires { x.props; }) {
                        if (bad_layer && x.props.has_value()) {
                            x.props->layer = 0;
                        }
                    }
                },
                c);
            to_replace.emplace_back(h, std::move(c));
            fixed += (bad_layer ? 1 : 0) + 1;
        }
    }
    // Groups: dead members.
    {
        std::vector<EntityGroup> gs = store_.groups();
        bool changed = false;
        for (EntityGroup& g : gs) {
            const std::size_t n = g.members.size();
            std::erase_if(g.members, [&](EntityHandle m) { return !store_.is_valid(m); });
            if (g.members.size() != n) {
                errors += static_cast<int>(n - g.members.size());
                if (fix) {
                    fixed += static_cast<int>(n - g.members.size());
                    changed = true;
                }
            }
        }
        if (fix && changed) {
            std::erase_if(gs, [](const EntityGroup& g) { return g.members.empty(); });
            store_.set_groups(std::move(gs));
        }
    }
    if (fix) {
        for (const EntityHandle h : to_erase) {
            const Command original = capture_entity(h);
            remove_indexed(h);
            push_erase_item(group, h, original);
        }
        for (auto& [h, c] : to_replace) {
            const Command original = capture_entity(h);
            remove_indexed(h);
            push_erase_item(group, h, original);
            push_create_item(group, create_indexed(c), c);
        }
        if (!to_erase.empty() || !to_replace.empty()) {
            redo_.clear();
        }
        prune_selection();
        geom_dirty_ = true;
        dirty_ = dirty_ || fixed > 0;
    }
    report("Auditing Header  Auditing Tables  Auditing Entities Pass 1  Total errors found " +
           std::to_string(errors) + " fixed " + std::to_string(fixed) + ".");
}

void GeometryEngine::apply_align(const AlignSelectionCommand& c) {
    const std::vector<EntityHandle> sel = selection_;
    if (sel.empty()) {
        report("Nothing selected to align.");
        return;
    }
    const Vec2 sv = c.src2 - c.src1;
    const Vec2 dv = c.dst2 - c.dst1;
    const double slen = length(sv);
    if (slen <= 1e-12 || length(dv) <= 1e-12) {
        report("Align: the two source points and the two destination points must differ.");
        return;
    }
    const double ang = std::atan2(dv.y, dv.x) - std::atan2(sv.y, sv.x);
    const double f = c.scale ? length(dv) / slen : 1.0;

    // p -> dst1 + f * R(ang) * (p - src1), composed from the existing per-kind
    // transforms so every entity kind is aligned by the code that already knows how to
    // rotate and scale it. Order matters: both pivot on src1 before the move.
    std::vector<EntityHandle> out;
    for (const EntityHandle h : sel) {
        if (!store_.is_valid(h)) {
            continue;
        }
        const Command original = capture_entity(h);
        Command result = original;
        rotate_cmd(result, c.src1, ang);
        if (c.scale) {
            scale_cmd(result, c.src1, f);
        }
        translate_cmd(result, c.dst1 - c.src1);
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        const EntityHandle nh = create_indexed(result);
        push_create_item(c.group, nh, result);
        out.push_back(nh);
    }
    if (!out.empty()) {
        selection_ = out;
    }
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Aligned " + std::to_string(out.size()) +
           (out.size() == 1 ? " object." : " objects."));
}

namespace {
/// The length of an ellipse between two parameters (t1 > t0), by Simpson's rule.
double ellipse_length(const EllipseData& e, double t0, double t1) {
    const int n = 256; // even
    const Vec2 nrm = ellipse::minor_axis(e);
    const auto speed = [&](double t) { return length(e.major * -std::sin(t) + nrm * std::cos(t)); };
    const double h = (t1 - t0) / n;
    double sum = speed(t0) + speed(t1);
    for (int i = 1; i < n; ++i) {
        sum += speed(t0 + h * i) * (i % 2 == 1 ? 4.0 : 2.0);
    }
    return sum * h / 3.0;
}
} // namespace

void GeometryEngine::apply_lengthen(const LengthenCommand& c) {
    using Mode = LengthenCommand::Mode;
    const EntityHandle h = pick_nearest(c.pick, c.pick_radius);
    if (h.is_null()) {
        report("Lengthen: no curve under the pick.");
        return;
    }
    // What the new length should be, given the current one.
    const auto resolve = [&](double current) {
        switch (c.mode) {
        case Mode::Delta:
            return current + c.value;
        case Mode::Percent:
            return current * c.value / 100.0;
        default:
            break;
        }
        return c.value;
    };
    const bool angle_mode = c.mode == Mode::DeltaAngle || c.mode == Mode::TotalAngle;
    const auto say_length = [&](double len, std::optional<double> angle) {
        std::string m = "Current length: " + units::format_length(len, store_.units());
        if (angle) {
            m += ", included angle: " + units::format_angle(*angle, store_.units());
        }
        report(m);
    };

    Command edited;
    double before = 0.0;
    double after = 0.0;
    switch (h.kind) {
    case EntityKind::Xline:
        report("Lengthen: a construction line is already infinite.");
        return;
    case EntityKind::Line: {
        const LineData* l = store_.line(h);
        before = length(l->b - l->a);
        if (c.mode == Mode::Measure) {
            say_length(before, std::nullopt);
            return;
        }
        if (angle_mode) {
            report("Lengthen: Angle is for arcs; a line has a length.");
            return;
        }
        if (before <= 1e-12) {
            report("Lengthen: that line has no length.");
            return;
        }
        // AutoCAD moves the end NEARER the pick and anchors the other.
        const bool move_b = length(c.pick - l->b) <= length(c.pick - l->a);
        const Vec2 anchor = move_b ? l->a : l->b;
        const Vec2 dir = (move_b ? l->b - l->a : l->a - l->b) / before;
        after = c.mode == Mode::Dynamic ? dot(c.to - anchor, dir) : resolve(before);
        if (after <= 1e-9) {
            report("Lengthen: that would leave nothing of the object.");
            return;
        }
        const Vec2 moved = anchor + dir * after;
        edited = AddLineCommand{move_b ? anchor : moved, move_b ? moved : anchor, 0, l->props};
        break;
    }
    case EntityKind::Arc: {
        const ArcData* a = store_.arc(h);
        double sweep = a->end_angle - a->start_angle;
        while (sweep <= 0.0) {
            sweep += kTwoPi;
        }
        before = sweep * a->radius; // arc LENGTH, so Delta/Total are in drawing units
        if (c.mode == Mode::Measure) {
            say_length(before, sweep);
            return;
        }
        if (before <= 1e-12 || a->radius <= 1e-12) {
            report("Lengthen: that arc has no length.");
            return;
        }
        const Vec2 start_pt{a->center.x + a->radius * std::cos(a->start_angle),
                            a->center.y + a->radius * std::sin(a->start_angle)};
        const Vec2 end_pt{a->center.x + a->radius * std::cos(a->end_angle),
                          a->center.y + a->radius * std::sin(a->end_angle)};
        const bool move_end = length(c.pick - end_pt) <= length(c.pick - start_pt);
        double new_sweep = 0.0;
        if (c.mode == Mode::DeltaAngle) {
            new_sweep = sweep + c.value;
        } else if (c.mode == Mode::TotalAngle) {
            new_sweep = c.value;
        } else if (c.mode == Mode::Dynamic) {
            const double at = std::atan2(c.to.y - a->center.y, c.to.x - a->center.x);
            new_sweep = std::fmod(move_end ? at - a->start_angle : a->end_angle - at, kTwoPi);
            if (new_sweep <= 1e-9) {
                new_sweep += kTwoPi;
            }
        } else {
            new_sweep = resolve(before) / a->radius;
        }
        if (new_sweep <= 1e-9) {
            report("Lengthen: that would leave nothing of the object.");
            return;
        }
        new_sweep = std::min(new_sweep, kTwoPi);
        after = new_sweep * a->radius;
        // Grow or shrink from whichever end the pick is nearer, keeping the other fixed.
        if (move_end) {
            edited = AddArcCommand{a->center, a->radius, a->start_angle, a->start_angle + new_sweep, 0, a->props};
        } else {
            edited = AddArcCommand{a->center, a->radius, a->end_angle - new_sweep, a->end_angle, 0, a->props};
        }
        break;
    }
    case EntityKind::Polyline: {
        // An open polyline's end segment, nearer the pick, takes up the change: straight
        // along itself, an arc round its circle.
        const PolylineData* pl = store_.polyline(h);
        const std::span<const Vec2> vs = store_.vertices_of(*pl);
        const std::span<const double> bs = store_.bulges_of(*pl);
        std::vector<Vec2> v(vs.begin(), vs.end());
        std::vector<double> bg(v.size(), 0.0);
        if (!bs.empty()) {
            std::copy(bs.begin(), bs.begin() + static_cast<std::ptrdiff_t>(std::min(bs.size(), v.size())), bg.begin());
        }
        const std::size_t n = v.size();
        for (std::size_t i = 0; i + 1 < n || (pl->closed && i < n); ++i) {
            const Vec2 p0 = v[i];
            const Vec2 p1 = v[(i + 1) % n];
            const BulgeArc ba = arc_from_bulge(p0, p1, bg[i]);
            before += std::abs(bg[i]) > 1e-12 ? ba.radius * std::abs(ba.sweep) : length(p1 - p0);
        }
        if (c.mode == Mode::Measure) {
            say_length(before, std::nullopt);
            return;
        }
        if (pl->closed || n < 2) {
            report("Lengthen: a closed polyline has no end to move.");
            return;
        }
        const bool at_end = length_squared(c.pick - v.back()) <= length_squared(c.pick - v.front());
        const std::size_t mov = at_end ? n - 1 : 0;
        const std::size_t fix = at_end ? n - 2 : 1;
        const std::size_t seg = at_end ? n - 2 : 0;
        if (std::abs(bg[seg]) <= 1e-12) {
            if (angle_mode) {
                report("Lengthen: Angle is for arcs; that end segment is straight.");
                return;
            }
            const double sl = length(v[mov] - v[fix]);
            if (sl <= 1e-12) {
                report("Lengthen: that end segment has no length.");
                return;
            }
            const Vec2 dir = (v[mov] - v[fix]) / sl;
            const double new_sl = c.mode == Mode::Dynamic ? dot(c.to - v[fix], dir) : sl + (resolve(before) - before);
            if (new_sl <= 1e-9) {
                report("Lengthen: that would leave nothing of the end segment.");
                return;
            }
            v[mov] = v[fix] + dir * new_sl;
            after = before - sl + new_sl;
        } else {
            const BulgeArc ba = arc_from_bulge(v[seg], v[seg + 1], bg[seg]);
            const double sw = std::abs(ba.sweep);
            const double sgn = ba.sweep >= 0.0 ? 1.0 : -1.0;
            double new_sw = 0.0;
            if (c.mode == Mode::DeltaAngle) {
                new_sw = sw + c.value;
            } else if (c.mode == Mode::TotalAngle) {
                new_sw = c.value;
            } else if (c.mode == Mode::Dynamic) {
                // Round the circle from the fixed end to where `to` is, the way the arc goes.
                const double af = std::atan2(v[fix].y - ba.center.y, v[fix].x - ba.center.x);
                const double at = std::atan2(c.to.y - ba.center.y, c.to.x - ba.center.x);
                const double dir = at_end ? sgn : -sgn;
                new_sw = std::fmod((at - af) * dir, kTwoPi);
                if (new_sw <= 1e-9) {
                    new_sw += kTwoPi;
                }
            } else {
                new_sw = sw + (resolve(before) - before) / ba.radius;
            }
            if (new_sw <= 1e-9 || new_sw >= kTwoPi - 1e-9) {
                report("Lengthen: that would leave nothing of the end segment, or close it on itself.");
                return;
            }
            const double af = std::atan2(v[fix].y - ba.center.y, v[fix].x - ba.center.x);
            const double dir = at_end ? sgn : -sgn;
            const double am = af + dir * new_sw;
            v[mov] = Vec2{ba.center.x + ba.radius * std::cos(am), ba.center.y + ba.radius * std::sin(am)};
            bg[seg] = std::tan(sgn * new_sw / 4.0);
            after = before + (new_sw - sw) * ba.radius;
        }
        edited = AddPolylineCommand{v, false, 0, pl->props, bg, store_.celtscale(h)};
        inherit_polyline(capture_entity(h));
        break;
    }
    case EntityKind::Ellipse: {
        const EllipseData e = *store_.ellipse(h);
        const double total = ellipse::sweep_of(e);
        before = ellipse_length(e, e.start, e.start + total);
        if (c.mode == Mode::Measure) {
            say_length(before, std::nullopt);
            return;
        }
        if (ellipse::is_full(e)) {
            report("Lengthen: a whole ellipse has no end to move.");
            return;
        }
        if (angle_mode) {
            report("Lengthen: Angle is for arcs; an elliptical arc has a length.");
            return;
        }
        const bool move_end = length_squared(c.pick - ellipse::point_at(e, e.start + total)) <=
                              length_squared(c.pick - ellipse::point_at(e, e.start));
        double new_total = 0.0;
        if (c.mode == Mode::Dynamic) {
            const double t = ellipse::param_of(e, c.to);
            new_total = std::fmod(move_end ? t - e.start : e.start + total - t, kTwoPi);
            if (new_total <= 1e-9) {
                new_total += kTwoPi;
            }
        } else {
            const double target = resolve(before);
            if (target <= 1e-9 || target >= ellipse_length(e, 0.0, kTwoPi)) {
                report("Lengthen: that length does not fit the ellipse.");
                return;
            }
            // The sweep whose length is the target, by bisection.
            double lo = 0.0;
            double hi = kTwoPi;
            for (int it = 0; it < 60; ++it) {
                const double mid = (lo + hi) * 0.5;
                const double len = move_end ? ellipse_length(e, e.start, e.start + mid)
                                            : ellipse_length(e, e.start + total - mid, e.start + total);
                (len < target ? lo : hi) = mid;
            }
            new_total = (lo + hi) * 0.5;
        }
        if (new_total <= 1e-9 || new_total >= kTwoPi - 1e-9) {
            report("Lengthen: that would leave nothing of the object.");
            return;
        }
        edited = move_end ? Command{AddEllipseCommand{e.center, e.major, e.ratio, e.start, e.start + new_total, 0, e.props}}
                          : Command{AddEllipseCommand{e.center, e.major, e.ratio, e.start + total - new_total,
                                                      e.start + total, 0, e.props}};
        after = move_end ? ellipse_length(e, e.start, e.start + new_total)
                         : ellipse_length(e, e.start + total - new_total, e.start + total);
        break;
    }
    case EntityKind::Spline: {
        const SplineData* sd = store_.spline(h);
        const std::span<const Vec2> cps = store_.control_points_of(*sd);
        const spline::Curve curve(cps, static_cast<int>(sd->degree), store_.knots_of(*sd));
        if (!curve.valid()) {
            report("Lengthen: that spline has no length.");
            return;
        }
        before = spline::length_between(curve, curve.lo(), curve.hi());
        if (c.mode == Mode::Measure) {
            say_length(before, std::nullopt);
            return;
        }
        if (distance(cps.front(), cps.back()) < 1e-9) {
            report("Lengthen: a closed spline has no end to move.");
            return;
        }
        if (angle_mode) {
            report("Lengthen: Angle is for arcs; a spline has a length.");
            return;
        }
        // The end nearer the pick moves: shorter, along the curve; longer, straight on along
        // the direction it leaves by (as EXTEND makes it).
        const bool move_end = length_squared(c.pick - cps.back()) <= length_squared(c.pick - cps.front());
        const std::optional<Vec2> dir = spline::end_direction(curve, move_end);
        const Vec2 e = move_end ? cps.back() : cps.front();
        double target = 0.0;
        if (c.mode == Mode::Dynamic) {
            const double u = spline::param_near(curve, c.to);
            const double beyond = dir ? dot(c.to - e, *dir) : 0.0;
            const bool past = move_end ? u >= curve.hi() - 1e-9 : u <= curve.lo() + 1e-9;
            target = past && beyond > 0.0 ? before + beyond
                     : move_end           ? spline::length_between(curve, curve.lo(), u)
                                          : spline::length_between(curve, u, curve.hi());
        } else {
            target = resolve(before);
        }
        if (target <= 1e-9) {
            report("Lengthen: that would leave nothing of the object.");
            return;
        }
        spline::Piece made;
        if (target < before - 1e-9) {
            spline::Piece head;
            spline::Piece tail;
            if (!spline::split(curve, spline::param_at_length(curve, target, move_end), head, tail)) {
                report("Lengthen: that would leave nothing of the object.");
                return;
            }
            made = move_end ? head : tail;
        } else if (target > before + 1e-9) {
            if (!dir || !spline::extended_straight(curve, move_end, e + *dir * (target - before), made)) {
                report("Lengthen: that spline's end cannot be moved.");
                return;
            }
        } else {
            made = spline::Piece{std::vector<Vec2>(cps.begin(), cps.end()), curve.knots};
        }
        edited = AddSplineCommand{made.ctrl, static_cast<std::uint32_t>(curve.degree), 0, sd->props, made.knots};
        after = target;
        break;
    }
    default:
        report("Lengthen: only lines, arcs, polylines, elliptical arcs and splines have an end to move.");
        return;
    }

    const Command original = capture_entity(h);
    remove_indexed(h);
    push_erase_item(c.group, h, original);
    const EntityHandle nh = create_indexed(edited);
    push_create_item(c.group, nh, edited);
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Length changed from " + units::format_length(before, store_.units()) + " to " +
           units::format_length(after, store_.units()) + ".");
}

void GeometryEngine::apply_break(const BreakCommand& c) {
    const EntityHandle h = pick_nearest(c.pick, c.pick_radius);
    if (h.is_null()) {
        report("Break: no curve under the pick.");
        return;
    }
    // BREAK AT POINT: the two points coincide, so nothing is removed and the curve is
    // simply split. A closed shape has no free end to split at, so it is refused.
    const bool at_point = length(c.p2 - c.p1) <= 1e-9;

    // Each case builds the REPLACEMENT pieces; the shared tail below swaps them in as
    // one undo group, so no case has to repeat the erase/create bookkeeping.
    std::vector<Command> pieces;
    const auto keep_line = [&](Vec2 a, Vec2 b) {
        if (length(b - a) > 1e-9) {
            pieces.push_back(AddLineCommand{a, b, 0, store_.line(h)->props});
        }
    };

    switch (h.kind) {
    case EntityKind::Xline:
        report("Break: a construction line cannot be broken.");
        return;
    case EntityKind::Ellipse: {
        const EllipseData e = *store_.ellipse(h);
        if (ellipse::is_full(e)) {
            if (at_point) {
                report("Break: an ellipse needs two different break points.");
                return;
            }
            // As a circle: the piece counter-clockwise from the first point to the second
            // goes, and what is left is the elliptical arc from the second round to the first.
            pieces.push_back(AddEllipseCommand{e.center, e.major, e.ratio, ellipse::param_of(e, c.p2),
                                               ellipse::param_of(e, c.p1), 0, e.props});
            break;
        }
        // As an arc: each point by its parameter along the sweep from the start.
        const double total = ellipse::sweep_of(e);
        const auto along = [&](Vec2 p) {
            double d = std::fmod(ellipse::param_of(e, p) - e.start, kTwoPi);
            if (d < 0.0) {
                d += kTwoPi;
            }
            return d > total ? ((d - total) < (kTwoPi - d) ? total : 0.0) : d;
        };
        double s1 = along(c.p1);
        double s2 = at_point ? s1 : along(c.p2);
        if (s1 > s2) {
            std::swap(s1, s2);
        }
        if (s1 > 1e-9) {
            pieces.push_back(AddEllipseCommand{e.center, e.major, e.ratio, e.start, e.start + s1, 0, e.props});
        }
        if (total - s2 > 1e-9) {
            pieces.push_back(AddEllipseCommand{e.center, e.major, e.ratio, e.start + s2, e.start + total, 0, e.props});
        }
        break;
    }
    case EntityKind::Spline: {
        // Along the spline's own parameter; each piece is the same curve over its part,
        // with knots of its own. A closed spline opens: what is left runs from the second
        // point round to the first.
        const SplineData* sd = store_.spline(h);
        const std::span<const Vec2> cps = store_.control_points_of(*sd);
        const spline::Curve curve(cps, static_cast<int>(sd->degree), store_.knots_of(*sd));
        if (!curve.valid()) {
            report("Break: that spline has no length.");
            return;
        }
        const auto deg = static_cast<std::uint32_t>(curve.degree);
        const double eps = 1e-9 * (curve.hi() - curve.lo());
        double u1 = spline::param_near(curve, c.p1);
        double u2 = at_point ? u1 : spline::param_near(curve, c.p2);
        if (u1 > u2) {
            std::swap(u1, u2);
        }
        const auto keep = [&](const spline::Piece& pc) {
            if (pc.ctrl.size() >= 2) {
                pieces.push_back(AddSplineCommand{pc.ctrl, deg, 0, sd->props, pc.knots});
            }
        };
        spline::Piece before;
        spline::Piece after;
        spline::Piece unused;
        const bool cut_lo = u1 > curve.lo() + eps && spline::split(curve, u1, before, unused);
        const bool cut_hi = u2 < curve.hi() - eps && spline::split(curve, u2, unused, after);
        if (distance(cps.front(), cps.back()) < 1e-9 && cut_lo && cut_hi) {
            keep(spline::joined(after, before, curve.degree));
        } else {
            if (cut_lo) {
                keep(before);
            }
            if (cut_hi) {
                keep(after);
            }
        }
        break;
    }
    case EntityKind::Line: {
        const LineData* l = store_.line(h);
        const Vec2 d = l->b - l->a;
        const double len2 = length_squared(d);
        if (len2 <= 1e-18) {
            report("Break: that line has no length.");
            return;
        }
        // Project both points onto the line and order them along it.
        double t1 = dot(c.p1 - l->a, d) / len2;
        double t2 = at_point ? t1 : dot(c.p2 - l->a, d) / len2;
        if (t1 > t2) {
            std::swap(t1, t2);
        }
        t1 = std::clamp(t1, 0.0, 1.0);
        t2 = std::clamp(t2, 0.0, 1.0);
        keep_line(l->a, l->a + d * t1);
        keep_line(l->a + d * t2, l->b);
        break;
    }
    case EntityKind::Arc: {
        const ArcData* a = store_.arc(h);
        // Sweep from start to end, always increasing, so a break point's position is a
        // single number and the two kept pieces are just the ends of that sweep.
        const auto sweep_to = [&](Vec2 p) {
            const double ang = std::atan2(p.y - a->center.y, p.x - a->center.x);
            double s = ang - a->start_angle;
            while (s < 0.0) {
                s += kTwoPi;
            }
            return s;
        };
        double total = a->end_angle - a->start_angle;
        while (total <= 0.0) {
            total += kTwoPi;
        }
        double s1 = sweep_to(c.p1);
        double s2 = at_point ? s1 : sweep_to(c.p2);
        if (s1 > s2) {
            std::swap(s1, s2);
        }
        s1 = std::clamp(s1, 0.0, total);
        s2 = std::clamp(s2, 0.0, total);
        const auto keep_arc = [&](double from, double to) {
            if (to - from > 1e-9) {
                pieces.push_back(AddArcCommand{a->center, a->radius, a->start_angle + from,
                                               a->start_angle + to, 0, a->props});
            }
        };
        keep_arc(0.0, s1);
        keep_arc(s2, total);
        break;
    }
    case EntityKind::Circle: {
        if (at_point) {
            report("Break: a circle needs two different break points.");
            return;
        }
        const CircleData* ci = store_.circle(h);
        // AutoCAD removes the piece running COUNTER-CLOCKWISE from the first point to
        // the second, so what survives is the arc from p2 round to p1.
        const double a1 = std::atan2(c.p1.y - ci->center.y, c.p1.x - ci->center.x);
        const double a2 = std::atan2(c.p2.y - ci->center.y, c.p2.x - ci->center.x);
        pieces.push_back(AddArcCommand{ci->center, ci->radius, a2, a1, 0, ci->props});
        break;
    }
    case EntityKind::Polyline: {
        const PolylineData* pl = store_.polyline(h);
        const std::span<const Vec2> v = store_.vertices_of(*pl);
        if (v.size() < 2) {
            report("Break: that polyline has no length.");
            return;
        }
        const std::size_t n = v.size();
        const std::size_t segs = pl->closed ? n : n - 1;
        const std::span<const double> bs = store_.bulges_of(*pl);
        const auto bulge = [&](std::size_t i) { return i < bs.size() ? bs[i] : 0.0; };
        // Position along the polyline as (segment index + fraction), which orders the
        // two break points even when they fall on different segments. On an arc segment
        // the fraction is of its sweep, so the point is on the arc.
        const auto locate = [&](Vec2 p) {
            double best_u = 0.0;
            double best_d = std::numeric_limits<double>::infinity();
            for (std::size_t i = 0; i < segs; ++i) {
                double t = 0.0;
                double d = 0.0;
                pline::detail::locate_on_segment(v[i], v[(i + 1) % n], bulge(i), p, t, d);
                if (d < best_d) {
                    best_d = d;
                    best_u = static_cast<double>(i) + t;
                }
            }
            return best_u;
        };
        const auto split = [&](double u, std::size_t& i, double& t) {
            i = std::min(static_cast<std::size_t>(std::floor(u)), segs - 1);
            t = std::clamp(u - static_cast<double>(i), 0.0, 1.0);
        };
        const auto point_at = [&](double u) {
            std::size_t i = 0;
            double t = 0.0;
            split(u, i, t);
            const Vec2 a = v[i];
            const Vec2 b = v[(i + 1) % n];
            if (std::abs(bulge(i)) <= 1e-12) {
                return a + (b - a) * t;
            }
            const pline::detail::ArcOf arc = pline::detail::arc_of(a, b, bulge(i));
            const double ang = arc.start + arc.sweep * t;
            return arc.center + Vec2{std::cos(ang), std::sin(ang)} * arc.radius;
        };
        // The bulge of the part of segment i between fractions t0 and t1.
        const auto part = [&](std::size_t i, double t0, double t1) {
            const double b = bulge(i);
            return std::abs(b) <= 1e-12 ? 0.0 : std::tan(4.0 * std::atan(b) * (t1 - t0) / 4.0);
        };
        double u1 = locate(c.p1);
        double u2 = at_point ? u1 : locate(c.p2);
        if (u1 > u2) {
            std::swap(u1, u2);
        }
        std::size_t i1 = 0;
        std::size_t i2 = 0;
        double t1 = 0.0;
        double t2 = 0.0;
        split(u1, i1, t1);
        split(u2, i2, t2);
        // One piece: its vertices and the bulge of the segment each one starts; a vertex
        // on top of the one before (a break at a vertex) is dropped with its empty segment.
        const auto emit = [&](const std::vector<Vec2>& pts, const std::vector<double>& bul) {
            std::vector<Vec2> out_pts;
            std::vector<double> out_bul;
            for (std::size_t k = 0; k < pts.size(); ++k) {
                if (!out_pts.empty() && length(pts[k] - out_pts.back()) <= 1e-9) {
                    out_bul.back() = bul[k];
                    continue;
                }
                out_pts.push_back(pts[k]);
                out_bul.push_back(bul[k]);
            }
            if (out_pts.size() >= 2) {
                AddPolylineCommand pc;
                pc.points = std::move(out_pts);
                pc.closed = false;
                pc.props = pl->props;
                if (std::any_of(out_bul.begin(), out_bul.end(), [](double b) { return std::abs(b) > 1e-12; })) {
                    pc.bulges = std::move(out_bul);
                }
                pieces.push_back(std::move(pc));
            }
        };
        if (pl->closed) {
            // A closed polyline breaks into ONE open run: the part that survives is the
            // stretch from the second point round to the first.
            std::vector<Vec2> run{point_at(u2)};
            std::vector<double> rb{part(i2, t2, 1.0)};
            for (std::size_t k = i2 + 1; k <= i1 + n; ++k) {
                run.push_back(v[k % n]);
                rb.push_back(k == i1 + n ? part(i1, 0.0, t1) : bulge(k % n));
            }
            run.push_back(point_at(u1));
            rb.push_back(0.0);
            emit(run, rb);
        } else {
            std::vector<Vec2> head(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(i1) + 1);
            std::vector<double> hb;
            for (std::size_t k = 0; k < i1; ++k) {
                hb.push_back(bulge(k));
            }
            hb.push_back(part(i1, 0.0, t1));
            head.push_back(point_at(u1));
            hb.push_back(0.0);
            emit(head, hb);

            std::vector<Vec2> tail{point_at(u2)};
            std::vector<double> tb{part(i2, t2, 1.0)};
            for (std::size_t k = i2 + 1; k < n; ++k) {
                tail.push_back(v[k]);
                tb.push_back(k + 1 < n ? bulge(k) : 0.0);
            }
            emit(tail, tb);
        }
        break;
    }
    default:
        report("Break: that entity kind cannot be broken.");
        return;
    }

    if (pieces.empty()) {
        report("Break: that would remove the whole object -- use ERASE.");
        return;
    }
    const Command original = capture_entity(h);
    remove_indexed(h);
    push_erase_item(c.group, h, original);
    inherit_polyline(original);
    std::vector<EntityHandle> made;
    for (const Command& piece : pieces) {
        const EntityHandle nh = create_indexed(piece);
        push_create_item(c.group, nh, piece);
        made.push_back(nh);
    }
    selection_ = made;
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(at_point ? "Split into " + std::to_string(pieces.size()) + " objects."
                    : "Broke 1 object into " + std::to_string(pieces.size()) + ".");
}

void GeometryEngine::apply_object_dimension(const AddObjectDimensionCommand& c) {
    DimData d;
    if (!resolve_dim_defs(c.type, c.pick1, c.pick2, c.pick_radius, d, c.pick3, c.pick4)) {
        // What this kind of dimension can be made from (resolve_dim_defs).
        const char* what = "select a line, polyline segment or arc";
        switch (static_cast<DimType>(c.type)) {
        case DimType::Linear: what = "select a line, polyline segment, arc or circle"; break;
        case DimType::Radius:
        case DimType::Diameter:
        case DimType::Jogged: what = "select a circle, arc or polyline arc segment"; break;
        case DimType::ArcLength: what = "select an arc or polyline arc segment"; break;
        case DimType::Angular: what = "select an arc, a circle, or two lines that are not parallel"; break;
        default: break;
        }
        report(std::string("Could not dimension that object -- ") + what + ".");
        return;
    }
    if (static_cast<DimType>(c.type) == DimType::Linear) {
        const bool circle = d.aux < 0.0;
        d.aux = 0.0;
        orient_linear_dim(d, c.line_angle, circle);
    }
    if (static_cast<DimType>(c.type) == DimType::Angular) {
        const AngularFrom from = d.aux == -1.0 ? AngularFrom::Arc : d.aux == -2.0 ? AngularFrom::Points : AngularFrom::Lines;
        d.aux = 0.0;
        if (c.arc_at) {
            place_angular_dim(d, *c.arc_at, from, c.quadrant);
        } else if (from != AngularFrom::Lines) {
            place_angular_dim(d, d.b, from); // no location: the arc at the arc / circle itself
        }
    }
    if (static_cast<DimType>(c.type) == DimType::ArcLength && c.partial_from && c.partial_to) {
        // DIMARC Partial: the part of the arc between the two points, each taken onto the
        // arc (a point beyond an end goes to the nearer end).
        const Vec2 ctr = d.a;
        const double r = distance(ctr, d.b);
        const double a0 = std::atan2(d.b.y - ctr.y, d.b.x - ctr.x);
        double sweep = std::fmod(d.aux - a0, kTwoPi);
        if (sweep < 0.0) {
            sweep += kTwoPi;
        }
        if (sweep <= 1e-12) {
            sweep = kTwoPi;
        }
        const auto along = [&](Vec2 q) {
            double t = std::fmod(std::atan2(q.y - ctr.y, q.x - ctr.x) - a0, kTwoPi);
            if (t < 0.0) {
                t += kTwoPi;
            }
            if (t > sweep) {
                t = (t - sweep) < (kTwoPi - t) ? sweep : 0.0;
            }
            return t;
        };
        double t1 = along(*c.partial_from);
        double t2 = along(*c.partial_to);
        if (t1 > t2) {
            std::swap(t1, t2);
        }
        if (t2 - t1 > 1e-9) {
            d.b = Vec2{ctr.x + r * std::cos(a0 + t1), ctr.y + r * std::sin(a0 + t1)};
            d.aux = a0 + t2;
        }
    }
    AddDimensionCommand dim;
    dim.type = c.type;
    dim.a = d.a;
    dim.b = d.b;
    dim.line_pt = d.line_pt;
    dim.aux = d.aux;
    dim.style = c.style;
    dim.group = c.group;
    dim.text_override = c.text_override;
    dim.text_angle = c.text_angle;
    dim.arc_leader = c.arc_leader && static_cast<DimType>(c.type) == DimType::ArcLength;
    const std::uint64_t group = c.group;
    const Command add = dim;
    const EntityHandle nh = create_indexed(add);
    push_create_item(group, nh, add);
    redo_.clear();
    geom_dirty_ = true;
    report("Dimension created from object.");
}

std::vector<std::pair<EntityHandle, Command>> GeometryEngine::grip_edits() const {
    std::vector<std::pair<EntityHandle, Command>> out;
    if (!store_.is_valid(grip_handle_)) {
        return out;
    }
    // The grips that move, by object (the dragged one's first): it, the selected objects'
    // grips at the same point, and the grips made hot with Shift -- all by the same delta.
    struct Moved {
        EntityHandle h;
        std::vector<std::pair<std::uint32_t, Vec2>> grips;
    };
    std::vector<Moved> objs{{grip_handle_, {{grip_index_, grip_pos_}}}};
    const Vec2 delta = grip_pos_ - grip_origin_;
    for (const GripPeer& p : grip_peers_) {
        if (!store_.is_valid(p.handle)) {
            continue;
        }
        auto it = std::find_if(objs.begin(), objs.end(), [&](const Moved& m) { return m.h == p.handle; });
        if (it == objs.end()) {
            objs.push_back({p.handle, {}});
            it = objs.end() - 1;
        }
        it->grips.emplace_back(p.index, p.origin + delta);
    }
    for (const Moved& m : objs) {
        if (m.grips.size() == 1) {
            const bool own = m.h == grip_handle_;
            out.emplace_back(m.h, edit_for_grip_drag(store_, m.h, m.grips[0].first, m.grips[0].second,
                                                     own ? grip_text_move_ : -1, own ? grip_variant_ : 0));
            continue;
        }
        // Several hot grips of one object: each edit made on the one before, on a scratch store.
        const EntityProps* ep = store_.props(m.h);
        const EntityProps props = ep != nullptr ? *ep : EntityProps{store_.current_layer()};
        GeometryStore scratch;
        Command c = capture_entity(m.h);
        for (const auto& [index, pos] : m.grips) {
            scratch.clear();
            scratch.set_layer_table(store_.layers(), store_.current_layer());
            scratch.set_dimstyle_table(store_.dimstyles());
            const EntityHandle sh = add_command_to_store(scratch, c, props);
            c = edit_for_grip_drag(scratch, sh, index, pos, m.h == grip_handle_ ? grip_text_move_ : -1);
        }
        out.emplace_back(m.h, std::move(c));
    }
    return out;
}

void GeometryEngine::begin_grip_drag(const GripDragCommand& c) {
    // Arm the drag only if the entity is selectable (layer on/unlocked).
    grip_active_ = store_.is_valid(c.handle) && selectable(c.handle);
    grip_handle_ = c.handle;
    grip_index_ = c.grip;
    grip_text_move_ = c.text_move;
    grip_variant_ = c.variant;
    grip_peers_.clear();
    if (!grip_active_) {
        return;
    }
    std::vector<Grip> gs;
    grips_of(store_, c.handle, gs);
    grip_origin_ = {};
    for (const Grip& g : gs) {
        if (g.index == c.grip) {
            grip_origin_ = g.pos;
        }
    }
    const auto add = [&](EntityHandle h, std::uint32_t index, Vec2 at) {
        const bool dup = (h == c.handle && index == c.grip) ||
                         std::any_of(grip_peers_.begin(), grip_peers_.end(),
                                     [&](const GripPeer& p) { return p.handle == h && p.index == index; });
        if (!dup) {
            grip_peers_.push_back({h, index, at});
        }
    };
    // Shift's hot grips.
    for (const auto& [h, index] : c.also) {
        if (!store_.is_valid(h) || !selectable(h)) {
            continue;
        }
        gs.clear();
        grips_of(store_, h, gs);
        for (const Grip& g : gs) {
            if (g.index == index) {
                add(h, index, g.pos);
            }
        }
    }
    if (c.variant != 0) {
        return; // Lengthen and Radius are the one object's
    }
    // The other selected objects with a grip where the dragged one is: they share it.
    const double tol = 1e-9 * (1.0 + std::max(std::abs(grip_origin_.x), std::abs(grip_origin_.y)));
    for (const EntityHandle h : selection_) {
        if (h == c.handle || !store_.is_valid(h) || !selectable(h)) {
            continue;
        }
        gs.clear();
        grips_of(store_, h, gs);
        for (const Grip& g : gs) {
            if (distance(g.pos, grip_origin_) <= tol) {
                add(h, g.index, g.pos);
                break;
            }
        }
    }
}

void GeometryEngine::apply_grip_commit(std::uint64_t group, bool copy) {
    if (!grip_active_ || !store_.is_valid(grip_handle_)) {
        return;
    }
    const std::vector<std::pair<EntityHandle, Command>> edits = grip_edits();
    if (copy) {
        // STRETCH's Copy: the originals stay (and keep their grips); the stretched ones are new.
        for (const auto& [h, edited] : edits) {
            const EntityHandle nh = create_indexed(edited);
            push_create_item(group, nh, edited);
        }
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
        report("Copied.");
        return;
    }
    // Erase each original and create its grip-edited one as ONE undo group -- exactly the
    // move/property-edit pattern. The edit is parametric (no baking).
    std::vector<EntityHandle> was;
    for (const auto& e : edits) {
        was.push_back(e.first);
    }
    const Followers follows = followers_on(was);
    std::vector<std::vector<Grip>> before(edits.size());
    std::vector<EntityHandle> made;
    for (std::size_t i = 0; i < edits.size(); ++i) {
        const EntityHandle h = edits[i].first;
        grips_of(store_, h, before[i]);
        const Command original = capture_entity(h);
        remove_indexed(h);
        push_erase_item(group, h, original);
        const EntityHandle nh = create_indexed(edits[i].second);
        push_create_item(group, nh, edits[i].second);
        made.push_back(nh);
    }
    if (!follows.empty()) {
        // The associative dimensions on them (#59): a point at one of their grips goes where
        // that grip now is; one elsewhere on them, to the nearest point of what they have
        // become. When every grip moved alike (dragged whole), they all just move along.
        std::vector<std::vector<Grip>> after(made.size());
        std::optional<Vec2> delta;
        bool same = true;
        for (std::size_t i = 0; i < made.size(); ++i) {
            grips_of(store_, made[i], after[i]);
            same = same && before[i].size() == after[i].size();
            for (std::size_t k = 0; same && k < before[i].size(); ++k) {
                const Vec2 dk = after[i][k].pos - before[i][k].pos;
                if (!delta) {
                    delta = dk;
                }
                same = distance(dk, *delta) <= assoc_tol(after[i][k].pos);
            }
        }
        if (same && delta) {
            const Vec2 dv = *delta;
            move_followers(
                follows, [&](Vec2 p) { return p + dv; }, [&](Command& c) { translate_cmd(c, dv); }, group);
        } else {
            move_followers(
                follows,
                [&](Vec2 p) {
                    for (std::size_t i = 0; i < made.size(); ++i) {
                        for (const Grip& g : before[i]) {
                            if (distance(g.pos, p) <= assoc_tol(p)) {
                                for (const Grip& n : after[i]) {
                                    if (n.index == g.index && n.kind == g.kind) {
                                        return n.pos;
                                    }
                                }
                            }
                        }
                    }
                    Vec2 best = p;
                    double best_d = std::numeric_limits<double>::infinity();
                    for (const EntityHandle nh : made) {
                        Vec2 q;
                        if (kernel_.closest_point(store_, nh, p, q) && distance(q, p) < best_d) {
                            best_d = distance(q, p);
                            best = q;
                        }
                    }
                    return best;
                },
                {}, group);
        }
    }
    selection_ = made; // the edited objects stay selected (their grips follow)
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Edited.");
}

void GeometryEngine::apply_text_edit(Vec2 at, double pick_radius, const std::string& content,
                                     std::uint64_t group, std::optional<std::uint8_t> attach) {
    // Find the nearest editable text-bearing entity whose AABB (grown by the pick
    // aperture) contains `at`. Reuses the entity AABB; respects selectable() so
    // locked/off/frozen text can't be edited.
    EntityHandle target;
    double best = 0.0;
    const auto consider = [&](EntityHandle h) {
        if (!store_.is_valid(h) || !selectable(h)) {
            return;
        }
        Vec2 lo;
        Vec2 hi;
        if (!entity_aabb(store_, h, lo, hi)) {
            return;
        }
        const double pad = std::max(pick_radius, 1e-9);
        if (at.x < lo.x - pad || at.x > hi.x + pad || at.y < lo.y - pad || at.y > hi.y + pad) {
            return;
        }
        const Vec2 c{(lo.x + hi.x) * 0.5, (lo.y + hi.y) * 0.5};
        const double d2 = length_squared(at - c);
        if (target.is_null() || d2 < best) {
            target = h;
            best = d2;
        }
    };
    const auto scan = [&](const auto& arena, EntityKind kind) {
        for (std::uint32_t i = 0; i < arena.slot_count(); ++i) {
            if (arena.alive(i)) {
                consider(EntityHandle{i, arena.generations()[i], kind});
            }
        }
    };
    scan(store_.texts(), EntityKind::Text);
    scan(store_.mtexts(), EntityKind::MText);
    scan(store_.mleaders(), EntityKind::MLeader);
    // A table is text-bearing too: the pick resolves to the CELL under the point, so
    // the same double-click / DDEDIT gesture that edits a text edits a cell. Scanned
    // last so a text sitting on top of a table still wins the pick.
    scan(store_.tables(), EntityKind::Table);
    if (target.is_null()) {
        report("No editable text there.");
        return;
    }
    // Which cell was picked? Resolved here, against the SAME derived geometry the
    // renderer and the picker use, so the cell that lights up is the cell that edits.
    int cell_index = -1;
    if (target.kind == EntityKind::Table) {
        const TableData* td = store_.table(target);
        const TableStyle* st = store_.table_style(td->style);
        const TableGeometry g = compute_table_geometry(
            *td, store_.table_cell_views(*td), store_.table_col_widths(*td),
            store_.table_row_heights(*td), st != nullptr ? *st : TableStyle{}, Rgb{});
        cell_index = table_cell_at(g, at);
        if (cell_index < 0) {
            // Inside the table's bounding box but not in any cell (the pick landed on
            // the border of a rotated table). Say so rather than editing a guess.
            report("Pick inside a cell to edit it.");
            return;
        }
    }
    // Capture the entity, change ONLY its content, recommit as one undo group --
    // layer/properties/position are preserved (not a delete+recreate).
    Command edited = capture_entity(target);
    if (auto* mt = std::get_if<AddMTextCommand>(&edited); mt != nullptr && attach && *attach < 9) {
        reattach_mtext(*mt, *attach); // in the box as it stands; new lines then grow from there
    }
    std::visit(
        [&](auto& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, AddTextCommand> ||
                          std::is_same_v<T, AddMTextCommand> ||
                          std::is_same_v<T, AddMLeaderCommand>) {
                x.content = content;
            } else if constexpr (std::is_same_v<T, AddTableCommand>) {
                // Only the picked cell changes (and a row it outgrows); every other cell,
                // the column widths and the style come through capture_entity untouched.
                const auto i = static_cast<std::size_t>(cell_index);
                if (i < x.texts.size()) {
                    x.texts[i] = content;
                    // More lines grow the row, in the same undo step; a taller row stays (#162).
                    fit_table_rows(x, store_.table_style(x.style));
                }
            }
        },
        edited);
    const Command original = capture_entity(target);
    remove_indexed(target);
    push_erase_item(group, target, original);
    const EntityHandle nh = create_indexed(edited);
    push_create_item(group, nh, edited);
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(target.kind == EntityKind::Table ? "Table cell edited." : "Text edited.");
}

namespace {

/// A bulged polyline segment as an arc: centre, radius, the angle of its first vertex,
/// and the SIGNED sweep (positive = counter-clockwise), from the AutoCAD bulge
/// convention (bulge = tan(sweep/4)).
struct SegArc {
    Vec2 center;
    double radius = 0.0;
    double a0 = 0.0;
    double theta = 0.0;
};

bool seg_arc(Vec2 p0, Vec2 p1, double bulge, SegArc& out) {
    const double theta = 4.0 * std::atan(bulge);
    const Vec2 d = p1 - p0;
    const double c = length(d);
    if (std::abs(theta) < 1e-12 || c < 1e-12) {
        return false;
    }
    const double r = c / (2.0 * std::sin(std::abs(theta) / 2.0));
    const double h = r * std::cos(theta / 2.0); // signed with theta via cos(|theta|/2)
    const Vec2 left{-d.y / c, d.x / c};
    // A positive (CCW) bulge sweeps to the RIGHT of the chord, so its centre lies to the
    // LEFT; a negative one mirrors that.
    out.center = (p0 + p1) * 0.5 + left * (bulge > 0.0 ? h : -h);
    out.radius = r;
    out.a0 = std::atan2(p0.y - out.center.y, p0.x - out.center.x);
    out.theta = theta;
    return true;
}

/// Point at polyline parameter q = segment index + fraction (bulged segments by sweep).
Vec2 poly_point_at(const std::vector<Vec2>& v, const std::vector<double>& b, double q) {
    const std::size_t n = v.size();
    const auto sidx = static_cast<std::size_t>(std::floor(q + 1e-12));
    const double f = std::clamp(q - static_cast<double>(sidx), 0.0, 1.0);
    const Vec2 p0 = v[sidx % n];
    const Vec2 p1 = v[(sidx + 1) % n];
    SegArc a;
    if (seg_arc(p0, p1, b[sidx % n], a)) {
        const double ang = a.a0 + a.theta * f;
        return {a.center.x + a.radius * std::cos(ang), a.center.y + a.radius * std::sin(ang)};
    }
    return p0 + (p1 - p0) * f;
}

/// The parameter of the point on the polyline nearest `p`, and that distance.
void polyline_param(const std::vector<Vec2>& v, const std::vector<double>& b, bool closed,
                    Vec2 p, double& q_out, double& dist_out) {
    const std::size_t n = v.size();
    const std::size_t m = closed ? n : n - 1;
    q_out = 0.0;
    dist_out = std::numeric_limits<double>::infinity();
    for (std::size_t s = 0; s < m; ++s) {
        const Vec2 p0 = v[s];
        const Vec2 p1 = v[(s + 1) % n];
        SegArc a;
        double f = 0.0;
        double dist = 0.0;
        if (seg_arc(p0, p1, b[s], a)) {
            double rel = std::atan2(p.y - a.center.y, p.x - a.center.x) - a.a0;
            if (a.theta < 0.0) {
                rel = -rel;
            }
            while (rel < 0.0) {
                rel += kTwoPi;
            }
            const double span = std::abs(a.theta);
            if (rel <= span) {
                f = rel / span;
                dist = std::abs(length(p - a.center) - a.radius);
            } else {
                const double d0 = length(p - p0);
                const double d1 = length(p - p1);
                f = d0 <= d1 ? 0.0 : 1.0;
                dist = std::min(d0, d1);
            }
        } else {
            const Vec2 d = p1 - p0;
            const double len2 = length_squared(d);
            f = len2 > 0.0 ? std::clamp(dot(p - p0, d) / len2, 0.0, 1.0) : 0.0;
            dist = length(p - (p0 + d * f));
        }
        if (dist < dist_out) {
            dist_out = dist;
            q_out = static_cast<double>(s) + f;
        }
    }
}

/// The piece of the polyline from parameter qa to qb (qb may exceed the segment count
/// on a closed polyline: it wraps), with each partial bulged segment re-bulged for its
/// sub-sweep so arcs stay exact.
void polyline_sub(const std::vector<Vec2>& v, const std::vector<double>& b, double qa, double qb,
                  std::vector<Vec2>& pts, std::vector<double>& bulges) {
    const std::size_t n = v.size();
    pts.clear();
    bulges.clear();
    pts.push_back(poly_point_at(v, b, qa));
    double q = qa;
    while (q < qb - 1e-9) {
        const auto sidx = static_cast<std::size_t>(std::floor(q + 1e-12));
        const double f0 = q - static_cast<double>(sidx);
        const double qn = std::min(qb, static_cast<double>(sidx + 1));
        const double f1 = qn - static_cast<double>(sidx);
        const double bulge = b[sidx % n];
        double sub = 0.0;
        if (std::abs(bulge) > 1e-12) {
            sub = std::tan(4.0 * std::atan(bulge) * (f1 - f0) / 4.0);
        }
        bulges.push_back(sub);
        pts.push_back(poly_point_at(v, b, qn));
        q = qn;
    }
    bulges.push_back(0.0);
}

/// A vertex chain with bulges as points, arc segments sampled (a preview's line).
void chain_points(const std::vector<Vec2>& pts, const std::vector<double>& bulges, std::vector<Vec2>& out) {
    for (std::size_t i = 0; i < pts.size(); ++i) {
        if (i == 0) {
            out.push_back(pts[0]);
            continue;
        }
        const double bg = i - 1 < bulges.size() ? bulges[i - 1] : 0.0;
        if (std::abs(bg) <= 1e-12) {
            out.push_back(pts[i]);
            continue;
        }
        const BulgeArc ba = arc_from_bulge(pts[i - 1], pts[i], bg);
        for (int k = 1; k <= 16; ++k) {
            const double ang = ba.a0 + ba.sweep * static_cast<double>(k) / 16.0;
            out.push_back(Vec2{ba.center.x + ba.radius * std::cos(ang), ba.center.y + ba.radius * std::sin(ang)});
        }
    }
}

/// The two intersections of two circles (0, 1 or 2).
int circle_circle_hits(Vec2 c0, double r0, Vec2 c1, double r1, Vec2& p0, Vec2& p1) {
    const Vec2 d = c1 - c0;
    const double dist = length(d);
    if (dist < 1e-12 || dist > r0 + r1 + 1e-9 || dist < std::abs(r0 - r1) - 1e-9) {
        return 0;
    }
    const double a = (r0 * r0 - r1 * r1 + dist * dist) / (2.0 * dist);
    const double h2 = r0 * r0 - a * a;
    const Vec2 u = d * (1.0 / dist);
    const Vec2 mid = c0 + u * a;
    if (h2 <= 1e-12) {
        p0 = mid;
        return 1;
    }
    const double h = std::sqrt(h2);
    const Vec2 perp{-u.y, u.x};
    p0 = mid + perp * h;
    p1 = mid - perp * h;
    return 2;
}

} // namespace

namespace {
// ---------------------------------------------------------------------------
// MLEDIT helpers: the elements as chains of points, where a point falls on one, and the gaps
// (MLineData::breaks: per segment and element, pairs of distances from where the element
// starts on the segment).
// ---------------------------------------------------------------------------
const MLineStyle& mline_style_or_standard(const GeometryStore& st, const MLineData& m) {
    static const MLineStyle kStandard{};
    const MLineStyle* s = st.mline_style(m.style);
    return s != nullptr ? *s : kStandard;
}

std::vector<Vec2> mline_chain(const MLineData& m, const MLineStyle& st, std::size_t e) {
    const std::vector<Vec2> w = mline::miters(m.vertices, m.closed, st.start_angle, st.end_angle);
    const std::vector<double> d = mline::offsets(st, m.scale, m.justification);
    std::vector<Vec2> out;
    for (std::size_t i = 0; i < m.vertices.size(); ++i) {
        out.push_back(m.vertices[i] + w[i] * (e < d.size() ? d[e] : 0.0));
    }
    if (m.closed && !out.empty()) {
        out.push_back(out.front());
    }
    return out;
}

std::vector<Vec2> mline_path(const MLineData& m) {
    std::vector<Vec2> out = m.vertices;
    if (m.closed && !out.empty()) {
        out.push_back(out.front());
    }
    return out;
}

struct ChainSpot {
    std::size_t seg = 0;
    double s = 0.0; ///< along the segment from its start
    double dist = std::numeric_limits<double>::infinity();
};

ChainSpot chain_spot(const std::vector<Vec2>& c, Vec2 p) {
    ChainSpot best;
    for (std::size_t i = 0; i + 1 < c.size(); ++i) {
        const Vec2 d = c[i + 1] - c[i];
        const double len = length(d);
        const double s = len > 1e-12 ? std::clamp(dot(p - c[i], d) / len, 0.0, len) : 0.0;
        const Vec2 q = len > 1e-12 ? c[i] + d * (s / len) : c[i];
        const double dist = length(p - q);
        if (dist < best.dist) {
            best = {i, s, dist};
        }
    }
    return best;
}

double seg_len(const std::vector<Vec2>& c, std::size_t i) {
    return i + 1 < c.size() ? length(c[i + 1] - c[i]) : 0.0;
}

// The gaps of one element on one segment, `[s0, s1]` added (or, `cut` false, taken away).
void edit_gap(MLineData& m, std::size_t seg, std::size_t e, std::size_t elements, double s0, double s1, bool cut) {
    if (s1 < s0) {
        std::swap(s0, s1);
    }
    if (s1 - s0 < 1e-9) {
        return;
    }
    const std::size_t segs = mline::segment_count(m);
    if (m.breaks.size() < segs) {
        m.breaks.resize(segs);
    }
    if (seg >= m.breaks.size()) {
        return;
    }
    if (m.breaks[seg].size() < elements) {
        m.breaks[seg].resize(elements);
    }
    std::vector<double>& g = m.breaks[seg][e];
    std::vector<std::pair<double, double>> spans;
    for (std::size_t k = 0; k + 1 < g.size(); k += 2) {
        spans.emplace_back(std::min(g[k], g[k + 1]), std::max(g[k], g[k + 1]));
    }
    std::vector<std::pair<double, double>> out;
    if (cut) {
        spans.emplace_back(s0, s1);
        std::sort(spans.begin(), spans.end());
        for (const auto& sp : spans) {
            if (!out.empty() && sp.first <= out.back().second + 1e-9) {
                out.back().second = std::max(out.back().second, sp.second);
            } else {
                out.push_back(sp);
            }
        }
    } else {
        for (const auto& sp : spans) {
            if (sp.second <= s0 || sp.first >= s1) {
                out.push_back(sp);
                continue;
            }
            if (sp.first < s0) {
                out.emplace_back(sp.first, s0);
            }
            if (sp.second > s1) {
                out.emplace_back(s1, sp.second);
            }
        }
    }
    g.clear();
    for (const auto& [a, b] : out) {
        g.push_back(a);
        g.push_back(b);
    }
}

// The element cut (or welded) along its chain from one spot to another.
void edit_gap_between(MLineData& m, const std::vector<Vec2>& chain, std::size_t e, std::size_t elements, ChainSpot a,
                      ChainSpot b, bool cut) {
    if (b.seg < a.seg || (b.seg == a.seg && b.s < a.s)) {
        std::swap(a, b);
    }
    if (a.seg == b.seg) {
        edit_gap(m, a.seg, e, elements, a.s, b.s, cut);
        return;
    }
    edit_gap(m, a.seg, e, elements, a.s, seg_len(chain, a.seg), cut);
    for (std::size_t s = a.seg + 1; s < b.seg; ++s) {
        edit_gap(m, s, e, elements, 0.0, seg_len(chain, s), cut);
    }
    edit_gap(m, b.seg, e, elements, 0.0, b.s, cut);
}

// Where the infinite line through `a0`, `a1` meets the one through `b0`, `b1`, as a distance
// along the first from `a0`; nullopt when they are parallel.
std::optional<double> along_to(Vec2 a0, Vec2 a1, Vec2 b0, Vec2 b1) {
    Vec2 hit{};
    if (!NativeKernel2D::line_line_intersection(a0, a1, b0, b1, hit)) {
        return std::nullopt;
    }
    const double len = length(a1 - a0);
    return len > 1e-12 ? std::optional<double>(dot(hit - a0, (a1 - a0) * (1.0 / len))) : std::nullopt;
}

// The elements with the largest and the smallest offset: the outer lines.
std::pair<std::size_t, std::size_t> mline_outer(const MLineData& m, const MLineStyle& st) {
    const std::vector<double> d = mline::offsets(st, m.scale, m.justification);
    std::size_t hi = 0;
    std::size_t lo = 0;
    for (std::size_t e = 1; e < d.size(); ++e) {
        hi = d[e] > d[hi] ? e : hi;
        lo = d[e] < d[lo] ? e : lo;
    }
    return {hi, lo};
}

// Element `e` of `cut` broken where it passes between the outer lines of `by` (on `by`'s
// segment `seg_by`), on `cut`'s segment `seg`.
void gap_inside(MLineData& cut, const MLineStyle& cs, std::size_t seg, std::size_t e, const MLineData& by,
                const MLineStyle& bs, std::size_t seg_by) {
    const auto [hi, lo] = mline_outer(by, bs);
    const std::vector<Vec2> top = mline_chain(by, bs, hi);
    const std::vector<Vec2> bottom = mline_chain(by, bs, lo);
    const std::vector<Vec2> ce = mline_chain(cut, cs, e);
    if (seg + 1 >= ce.size() || seg_by + 1 >= top.size()) {
        return;
    }
    const std::optional<double> s0 = along_to(ce[seg], ce[seg + 1], top[seg_by], top[seg_by + 1]);
    const std::optional<double> s1 = along_to(ce[seg], ce[seg + 1], bottom[seg_by], bottom[seg_by + 1]);
    if (s0 && s1) {
        const double len = seg_len(ce, seg);
        edit_gap(cut, seg, e, cs.elements.size(), std::clamp(*s0, 0.0, len), std::clamp(*s1, 0.0, len), true);
    }
}

// Is the style's set of offsets the same mirrored (so the multiline can run the other way)?
bool mline_symmetric(const MLineStyle& st) {
    std::vector<double> a;
    for (const MLineElement& e : st.elements) {
        a.push_back(e.offset);
    }
    std::sort(a.begin(), a.end());
    const double mid = a.empty() ? 0.0 : (a.front() + a.back()) * 0.5; // about the middle
    for (std::size_t k = 0; k < a.size(); ++k) {
        if (std::abs((a[k] - mid) + (a[a.size() - 1 - k] - mid)) > 1e-9) {
            return false;
        }
    }
    return true;
}

// The same multiline drawn the other way: Top and Bottom change places (exact for a style
// symmetric about its middle).
MLineData mline_reversed(const MLineData& m) {
    MLineData r = m;
    std::reverse(r.vertices.begin(), r.vertices.end());
    r.justification = m.justification == 0 ? 2 : m.justification == 2 ? 0 : 1;
    r.breaks.clear();
    std::swap(r.no_start_caps, r.no_end_caps);
    return r;
}

// The multiline's path cut at `x` on segment `seg`, the part with `keep` kept.
MLineData mline_cut_at(const MLineData& m, std::size_t seg, Vec2 x, Vec2 keep) {
    MLineData r = m;
    r.closed = false;
    const std::vector<Vec2>& v = m.vertices;
    const Vec2 p0 = v[seg];
    const Vec2 p1 = v[(seg + 1) % v.size()];
    const Vec2 u = p1 - p0;
    const double tx = dot(x - p0, u);
    const double tk = dot(keep - p0, u);
    if (tk <= tx) { // keep the start: up to x
        r.vertices.assign(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(seg) + 1);
        r.vertices.push_back(x);
        if (r.breaks.size() > seg + 1) {
            r.breaks.resize(seg + 1);
        }
    } else { // keep the end: from x
        r.vertices.assign(1, x);
        r.vertices.insert(r.vertices.end(), v.begin() + static_cast<std::ptrdiff_t>(seg) + 1, v.end());
        if (!m.breaks.empty()) {
            // The segment cut loses its gaps; those after it keep theirs, one place on.
            const std::size_t from = std::min(seg + 1, m.breaks.size());
            std::vector<std::vector<std::vector<double>>> rest(1 + (m.breaks.size() - from));
            std::copy(m.breaks.begin() + static_cast<std::ptrdiff_t>(from), m.breaks.end(), rest.begin() + 1);
            r.breaks = std::move(rest);
        }
    }
    return r;
}
} // namespace

EntityHandle GeometryEngine::pick_mline(Vec2 p, double radius) const {
    std::vector<EntityHandle> cands;
    grid_.query({p.x - radius, p.y - radius}, {p.x + radius, p.y + radius}, cands);
    EntityHandle best;
    double bd = std::numeric_limits<double>::infinity();
    for (const EntityHandle h : cands) {
        if (h.kind != EntityKind::MLine || !editable_entity(h)) {
            continue;
        }
        Vec2 q;
        if (kernel_.closest_point(store_, h, p, q)) {
            const double d = length(q - p);
            if (d <= radius && d < bd) {
                bd = d;
                best = h;
            }
        }
    }
    return best;
}

void GeometryEngine::apply_mline_style(const MLineStyleCommand& c) {
    using Op = MLineStyleCommand::Op;
    const std::string name = c.op == Op::Define ? c.style.name : c.name;
    const std::uint16_t i = store_.mline_style_index(name);
    const std::string quoted = "\"" + name + "\"";
    switch (c.op) {
    case Op::Define:
        if (c.style.name.empty()) {
            report("A multiline style needs a name.");
            return;
        }
        if (c.style.elements.empty()) {
            report("A multiline style needs at least one element.");
            return;
        }
        store_.define_mline_style(c.style);
        geom_dirty_ = true; // the multilines in it are drawn again
        report("Multiline style " + quoted + (i == 0xFFFF ? " added." : " changed."));
        return;
    case Op::Delete:
        if (i == 0xFFFF) {
            report("Multiline style " + quoted + " not found.");
        } else if (!store_.remove_mline_style(i)) {
            report("Multiline style " + quoted + " cannot be deleted: it is STANDARD, the current style or in use.");
        } else {
            report("Multiline style " + quoted + " deleted.");
        }
        return;
    case Op::Rename:
        if (i == 0xFFFF) {
            report("Multiline style " + quoted + " not found.");
        } else if (!store_.rename_mline_style(i, c.new_name)) {
            report("Multiline style " + quoted + " cannot be renamed to \"" + c.new_name + "\".");
        } else {
            report("Multiline style " + quoted + " renamed to \"" + c.new_name + "\".");
        }
        return;
    case Op::SetCurrent:
        if (i == 0xFFFF) {
            report("Multiline style " + quoted + " not found.");
        } else {
            store_.set_current_mline_style(i);
            report("\"" + store_.mline_styles()[i].name + "\" is now the current multiline style.");
        }
        return;
    case Op::Justification:
        store_.set_cmljust(c.justification);
        return;
    case Op::Scale:
        store_.set_cmlscale(c.scale);
        return;
    }
}

void GeometryEngine::apply_mline_edit(const MLineEditCommand& c) {
    using Op = MLineEditCommand::Op;
    const EntityHandle ha = pick_mline(c.pick, c.pick_radius);
    if (ha.is_null()) {
        report("MLEDIT: select a multiline.");
        return;
    }
    MLineData ma = *store_.mline(ha);
    const MLineStyle sa = mline_style_or_standard(store_, ma);
    const std::size_t na = sa.elements.size();
    const auto replace = [&](EntityHandle h, const MLineData& m) {
        const Command original = capture_entity(h);
        Command edited = original;
        auto& am = std::get<AddMLineCommand>(edited);
        am.points = m.vertices;
        am.breaks = m.breaks;
        am.closed = m.closed;
        am.justification = m.justification;
        am.no_start_caps = m.no_start_caps;
        am.no_end_caps = m.no_end_caps;
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        const EntityHandle nh = create_indexed(edited);
        push_create_item(c.group, nh, edited);
        return nh;
    };
    const auto done = [&](const std::string& message) {
        selection_.clear();
        redo_.clear();
        geom_dirty_ = true;
        report(message);
    };
    const std::vector<Vec2> path_a = mline_path(ma);

    if (c.op == Op::AddVertex) {
        const ChainSpot sp = chain_spot(path_a, c.pick);
        const double len = seg_len(path_a, sp.seg);
        if (len < 1e-12 || sp.s < len * 1e-6 || sp.s > len * (1.0 - 1e-6)) {
            report("MLEDIT: there is a vertex there already.");
            return;
        }
        const Vec2 u = (path_a[sp.seg + 1] - path_a[sp.seg]) * (1.0 / len);
        const Vec2 p = path_a[sp.seg] + u * sp.s;
        // Each element's gaps on the segment, split where the new vertex parts it.
        if (sp.seg < ma.breaks.size()) {
            const std::vector<double> d = mline::offsets(sa, ma.scale, ma.justification);
            std::vector<std::vector<double>> first(ma.breaks[sp.seg].size());
            std::vector<std::vector<double>> second(ma.breaks[sp.seg].size());
            for (std::size_t e = 0; e < ma.breaks[sp.seg].size() && e < d.size(); ++e) {
                const std::vector<Vec2> ch = mline_chain(ma, sa, e);
                const double split = dot(p + Vec2{-u.y, u.x} * d[e] - ch[sp.seg], u);
                const std::vector<double>& g = ma.breaks[sp.seg][e];
                for (std::size_t k = 0; k + 1 < g.size(); k += 2) {
                    const double s0 = std::min(g[k], g[k + 1]);
                    const double s1 = std::max(g[k], g[k + 1]);
                    if (s0 < split) {
                        first[e].push_back(s0);
                        first[e].push_back(std::min(s1, split));
                    }
                    if (s1 > split) {
                        second[e].push_back(std::max(s0, split) - split);
                        second[e].push_back(s1 - split);
                    }
                }
            }
            ma.breaks[sp.seg] = first;
            ma.breaks.insert(ma.breaks.begin() + static_cast<std::ptrdiff_t>(sp.seg) + 1, second);
        }
        ma.vertices.insert(ma.vertices.begin() + static_cast<std::ptrdiff_t>(sp.seg) + 1, p);
        replace(ha, ma);
        done("Vertex added.");
        return;
    }
    if (c.op == Op::DeleteVertex) {
        if (ma.vertices.size() <= (ma.closed ? 3u : 2u)) {
            report("MLEDIT: a multiline keeps two vertices at least (three when closed).");
            return;
        }
        std::size_t k = 0;
        for (std::size_t i = 1; i < ma.vertices.size(); ++i) {
            if (length(ma.vertices[i] - c.pick) < length(ma.vertices[k] - c.pick)) {
                k = i;
            }
        }
        ma.vertices.erase(ma.vertices.begin() + static_cast<std::ptrdiff_t>(k));
        if (ma.closed || k >= ma.breaks.size() + 1) {
            ma.breaks.clear();
        } else if (k == 0) {
            ma.breaks.erase(ma.breaks.begin());
        } else {
            // The two segments either side become one, without the gaps they had.
            ma.breaks.erase(ma.breaks.begin() + static_cast<std::ptrdiff_t>(k - 1),
                            ma.breaks.begin() + static_cast<std::ptrdiff_t>(std::min(k + 1, ma.breaks.size())));
            if (k - 1 <= ma.breaks.size()) {
                ma.breaks.insert(ma.breaks.begin() + static_cast<std::ptrdiff_t>(k - 1), std::vector<std::vector<double>>{});
            }
        }
        replace(ha, ma);
        done("Vertex deleted.");
        return;
    }
    if (c.op == Op::CutSingle || c.op == Op::CutAll || c.op == Op::WeldAll) {
        std::vector<std::size_t> elements;
        if (c.op == Op::CutSingle) {
            std::size_t best = 0;
            double bd = std::numeric_limits<double>::infinity();
            for (std::size_t e = 0; e < na; ++e) {
                const double dist = chain_spot(mline_chain(ma, sa, e), c.pick).dist;
                if (dist < bd) {
                    bd = dist;
                    best = e;
                }
            }
            elements.push_back(best);
        } else {
            for (std::size_t e = 0; e < na; ++e) {
                elements.push_back(e);
            }
        }
        for (const std::size_t e : elements) {
            const std::vector<Vec2> ch = mline_chain(ma, sa, e);
            edit_gap_between(ma, ch, e, na, chain_spot(ch, c.pick), chain_spot(ch, c.pick2), c.op != Op::WeldAll);
        }
        replace(ha, ma);
        done(c.op == Op::WeldAll ? "Multiline welded." : "Multiline cut.");
        return;
    }

    // The tools that take two multilines.
    const EntityHandle hb = pick_mline(c.pick2, c.pick_radius);
    if (hb.is_null() || hb == ha) {
        report("MLEDIT: select a second multiline.");
        return;
    }
    MLineData mb = *store_.mline(hb);
    const MLineStyle sb = mline_style_or_standard(store_, mb);
    const std::size_t nb = sb.elements.size();
    const std::vector<Vec2> path_b = mline_path(mb);

    if (c.op == Op::ClosedCross || c.op == Op::OpenCross || c.op == Op::MergedCross) {
        // Where the paths cross, nearest the first pick.
        std::size_t ia = 0;
        std::size_t ib = 0;
        double best = std::numeric_limits<double>::infinity();
        Vec2 hit{};
        for (std::size_t i = 0; i + 1 < path_a.size(); ++i) {
            for (std::size_t j = 0; j + 1 < path_b.size(); ++j) {
                if (segment_intersection(path_a[i], path_a[i + 1], path_b[j], path_b[j + 1], hit) &&
                    length(hit - c.pick) < best) {
                    best = length(hit - c.pick);
                    ia = i;
                    ib = j;
                }
            }
        }
        if (!std::isfinite(best)) {
            report("MLEDIT: the multilines do not cross.");
            return;
        }
        const auto [a_hi, a_lo] = mline_outer(ma, sa);
        const auto [b_hi, b_lo] = mline_outer(mb, sb);
        const MLineData a_before = ma;
        for (std::size_t e = 0; e < na; ++e) {
            if (c.op != Op::MergedCross || e == a_hi || e == a_lo) {
                gap_inside(ma, sa, ia, e, mb, sb, ib);
            }
        }
        if (c.op != Op::ClosedCross) {
            for (const std::size_t e : {b_hi, b_lo}) {
                gap_inside(mb, sb, ib, e, a_before, sa, ia);
            }
            replace(hb, mb);
        }
        replace(ha, ma);
        done(c.op == Op::ClosedCross ? "Closed cross made." : c.op == Op::OpenCross ? "Open cross made." : "Merged cross made.");
        return;
    }

    // Tees and the corner: the first multiline's segment under its pick, the second's under
    // its own.
    const ChainSpot spa = chain_spot(path_a, c.pick);
    const ChainSpot spb = chain_spot(path_b, c.pick2);
    if (spa.seg + 1 >= path_a.size() || spb.seg + 1 >= path_b.size()) {
        report("MLEDIT: select the multilines along their lines.");
        return;
    }
    if (c.op == Op::CornerJoint) {
        const std::optional<double> ta =
            along_to(path_a[spa.seg], path_a[spa.seg + 1], path_b[spb.seg], path_b[spb.seg + 1]);
        if (!ta) {
            report("MLEDIT: the multilines are parallel.");
            return;
        }
        const Vec2 ua = (path_a[spa.seg + 1] - path_a[spa.seg]) * (1.0 / std::max(seg_len(path_a, spa.seg), 1e-12));
        const Vec2 x = path_a[spa.seg] + ua * *ta;
        MLineData a2 = mline_cut_at(ma, spa.seg, x, c.pick);
        MLineData b2 = mline_cut_at(mb, spb.seg, x, c.pick2);
        // One multiline round the corner when they are drawn alike: the first running into x,
        // the second on from it.
        const bool a_ends = length(a2.vertices.back() - x) < 1e-9;
        const bool b_starts = length(b2.vertices.front() - x) < 1e-9;
        const bool alike = ma.style == mb.style && std::abs(ma.scale - mb.scale) < 1e-12;
        const bool turn_a = !a_ends && mline_symmetric(sa);
        const bool turn_b = !b_starts && mline_symmetric(sb);
        if (!a_ends && turn_a) {
            a2 = mline_reversed(a2);
        }
        if (!b_starts && turn_b) {
            b2 = mline_reversed(b2);
        }
        const bool joinable = alike && (a_ends || turn_a) && (b_starts || turn_b) && a2.justification == b2.justification;
        if (joinable) {
            MLineData joined = a2;
            joined.vertices.insert(joined.vertices.end(), b2.vertices.begin() + 1, b2.vertices.end());
            joined.breaks.clear();
            joined.no_end_caps = b2.no_end_caps;
            const Command gone = capture_entity(hb);
            remove_indexed(hb);
            push_erase_item(c.group, hb, gone);
            replace(ha, joined);
            done("Corner joint made.");
            return;
        }
        replace(ha, a2);
        replace(hb, b2);
        done("The multilines meet at the corner (they are drawn differently: not joined into one).");
        return;
    }
    // Tees: the first (the stem) trimmed or extended to the second's outer line on its side.
    const Vec2 ub = path_b[spb.seg + 1] - path_b[spb.seg];
    const bool left = cross(ub, c.pick - path_b[spb.seg]) > 0.0;
    const auto [b_hi, b_lo] = mline_outer(mb, sb);
    const std::size_t near = left ? b_hi : b_lo;
    const std::vector<Vec2> near_line = mline_chain(mb, sb, near);
    const std::optional<double> te =
        along_to(path_a[spa.seg], path_a[spa.seg + 1], near_line[spb.seg], near_line[spb.seg + 1]);
    if (!te) {
        report("MLEDIT: the multilines are parallel.");
        return;
    }
    const Vec2 ua = (path_a[spa.seg + 1] - path_a[spa.seg]) * (1.0 / std::max(seg_len(path_a, spa.seg), 1e-12));
    const Vec2 e_pt = path_a[spa.seg] + ua * *te;
    MLineData stem = mline_cut_at(ma, spa.seg, e_pt, c.pick);
    if (c.op == Op::OpenTee || c.op == Op::MergedTee) {
        // The second's near line opened where the stem's outer lines meet it.
        const auto [a_hi, a_lo] = mline_outer(stem, sa);
        const std::vector<Vec2> top = mline_chain(stem, sa, a_hi);
        const std::vector<Vec2> bottom = mline_chain(stem, sa, a_lo);
        const std::size_t end_seg = length(stem.vertices.back() - e_pt) < 1e-9 ? stem.vertices.size() - 2 : 0;
        const std::optional<double> s0 =
            along_to(near_line[spb.seg], near_line[spb.seg + 1], top[end_seg], top[end_seg + 1]);
        const std::optional<double> s1 =
            along_to(near_line[spb.seg], near_line[spb.seg + 1], bottom[end_seg], bottom[end_seg + 1]);
        if (s0 && s1) {
            const double len = seg_len(near_line, spb.seg);
            edit_gap(mb, spb.seg, near, nb, std::clamp(*s0, 0.0, len), std::clamp(*s1, 0.0, len), true);
            replace(hb, mb);
        }
    }
    replace(ha, stem);
    done(c.op == Op::ClosedTee ? "Closed tee made." : c.op == Op::OpenTee ? "Open tee made." : "Merged tee made.");
}

void GeometryEngine::apply_revcloud_modify(const RevcloudObjectCommand& c) {
    const EntityHandle h = pick_nearest(c.pick, c.pick_radius);
    const PolylineData* pl = h.kind == EntityKind::Polyline ? store_.polyline(h) : nullptr;
    if (pl == nullptr || !editable_entity(h)) {
        report("Revision cloud: select a polyline to modify.");
        return;
    }
    if (c.path.size() < 2) {
        report("Revision cloud: the new stretch needs two points or more.");
        return;
    }
    const std::span<const Vec2> vs = store_.vertices_of(*pl);
    const std::vector<Vec2> v(vs.begin(), vs.end());
    if (v.size() < 2) {
        report("Revision cloud: that polyline has no length.");
        return;
    }
    std::vector<double> b(v.size(), 0.0);
    if (const std::span<const double> bl = store_.bulges_of(*pl); bl.size() == v.size()) {
        b.assign(bl.begin(), bl.end());
    }
    const bool closed = pl->closed;
    const double m = static_cast<double>(closed ? v.size() : v.size() - 1);
    // Where the new stretch leaves the polyline and where it comes back to it: as AutoCAD has
    // it, the vertex nearest the pick and the vertex nearest the stretch's last point.
    const auto nearest_vertex = [&](Vec2 p) {
        std::size_t best = 0;
        for (std::size_t i = 1; i < v.size(); ++i) {
            if (length_squared(v[i] - p) < length_squared(v[best] - p)) {
                best = i;
            }
        }
        return static_cast<double>(best);
    };
    const double qs = nearest_vertex(c.path.front());
    const double qe = nearest_vertex(c.path.back());
    if (std::abs(qs - qe) < 1e-9) {
        report("Revision cloud: the new stretch starts and ends at the same vertex.");
        return;
    }
    // The stretch starts and ends on those vertices.
    std::vector<Vec2> stretch = c.path;
    stretch.front() = v[static_cast<std::size_t>(qs)];
    stretch.back() = v[static_cast<std::size_t>(qe)];
    // Chains of points with a bulge each (the last unused): the second runs on from the
    // first's last point.
    const auto join = [](std::vector<Vec2>& pts, std::vector<double>& bul, const std::vector<Vec2>& p2,
                         const std::vector<double>& b2) {
        if (!pts.empty()) {
            pts.pop_back();
            bul.pop_back();
        }
        pts.insert(pts.end(), p2.begin(), p2.end());
        bul.insert(bul.end(), b2.begin(), b2.end());
    };
    const auto cloud = [&](std::vector<Vec2> path, std::vector<Vec2>& cv, std::vector<double>& cb) {
        polyline_ops::revcloud_from_path(path, false, c.arc_len, false, cv, cb);
        return cv.size() >= 2;
    };
    std::vector<Vec2> pts;
    std::vector<double> bul;
    if (closed) {
        // The loop from the start to the end and from the end back to the start: the one on
        // the side picked goes, and the new stretch runs on from the other.
        std::vector<Vec2> fwd;
        std::vector<double> fwd_b;
        std::vector<Vec2> back;
        std::vector<double> back_b;
        polyline_sub(v, b, qs, qe >= qs ? qe : qe + m, fwd, fwd_b);  // start -> end
        polyline_sub(v, b, qe, qs >= qe ? qs : qs + m, back, back_b); // end -> start
        const auto away = [&](const std::vector<Vec2>& p, const std::vector<double>& pb) {
            std::vector<Vec2> sampled;
            chain_points(p, pb, sampled);
            double best = std::numeric_limits<double>::infinity();
            for (std::size_t i = 0; i + 1 < sampled.size(); ++i) {
                const Vec2 d = sampled[i + 1] - sampled[i];
                const double len2 = length_squared(d);
                const double f = len2 > 0.0 ? std::clamp(dot(c.side - sampled[i], d) / len2, 0.0, 1.0) : 0.0;
                best = std::min(best, length(c.side - (sampled[i] + d * f)));
            }
            return best;
        };
        const bool keep_back = away(fwd, fwd_b) <= away(back, back_b); // the side picked is near `fwd`
        std::vector<Vec2> path = stretch;
        if (!keep_back) {
            std::reverse(path.begin(), path.end()); // after start -> end, the stretch runs end -> start
        }
        std::vector<Vec2> cv;
        std::vector<double> cb;
        if (!cloud(path, cv, cb)) {
            report("Revision cloud: the arc length is too large for the new stretch.");
            return;
        }
        pts = keep_back ? back : fwd;
        bul = keep_back ? back_b : fwd_b;
        const std::size_t kept = pts.size() - 1; // the stretch's bulges start here
        join(pts, bul, cv, cb);
        pts.pop_back(); // the stretch ends where the kept piece starts: the loop closes there
        bul.pop_back();
        // The lobes face outward: away from the loop's inside, whichever way it runs.
        double area2 = 0.0;
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const Vec2& p0 = pts[i];
            const Vec2& p1 = pts[(i + 1) % pts.size()];
            area2 += p0.x * p1.y - p1.x * p0.y;
        }
        if (area2 < 0.0) {
            for (std::size_t i = kept; i < bul.size(); ++i) {
                bul[i] = -bul[i];
            }
        }
    } else {
        // Open: the polyline up to the first of the two points, the new stretch, and on from
        // the second -- the stretch between them goes.
        std::vector<Vec2> head;
        std::vector<double> head_b;
        std::vector<Vec2> tail;
        std::vector<double> tail_b;
        polyline_sub(v, b, 0.0, std::min(qs, qe), head, head_b);
        polyline_sub(v, b, std::max(qs, qe), m, tail, tail_b);
        std::vector<Vec2> path = stretch;
        if (qs > qe) {
            std::reverse(path.begin(), path.end());
        }
        std::vector<Vec2> cv;
        std::vector<double> cb;
        if (!cloud(path, cv, cb)) {
            report("Revision cloud: the arc length is too large for the new stretch.");
            return;
        }
        // The lobes face out of the bump the stretch makes: away from the polyline.
        double area2 = 0.0;
        for (std::size_t i = 0; i < path.size(); ++i) {
            const Vec2& p0 = path[i];
            const Vec2& p1 = path[(i + 1) % path.size()];
            area2 += p0.x * p1.y - p1.x * p0.y;
        }
        if (area2 < 0.0) {
            for (double& x : cb) {
                x = -x;
            }
        }
        pts = head;
        bul = head_b;
        join(pts, bul, cv, cb);
        join(pts, bul, tail, tail_b);
    }
    if (c.reverse) {
        // Reverse direction: every arc of the cloud turned the other way.
        for (double& x : bul) {
            x = -x;
        }
    }
    AddPolylineCommand edited = std::get<AddPolylineCommand>(capture_entity(h));
    edited.points = std::move(pts);
    edited.bulges = std::move(bul);
    edited.bulges.resize(edited.points.size(), 0.0);
    edited.widths.clear();
    if (c.calligraphy) {
        // The lobes drawn with the broad pen; the straight stretches kept as they were drawn.
        edited.widths = polyline_ops::calligraphy_widths(edited.points, edited.closed);
        for (std::size_t i = 0; i < edited.bulges.size() && 2 * i + 1 < edited.widths.size(); ++i) {
            if (edited.bulges[i] == 0.0) {
                edited.widths[2 * i] = 0.0;
                edited.widths[2 * i + 1] = 0.0;
            }
        }
    }
    if (std::all_of(edited.bulges.begin(), edited.bulges.end(), [](double x) { return x == 0.0; })) {
        edited.bulges.clear();
    }
    const Command original = capture_entity(h);
    remove_indexed(h);
    push_erase_item(c.group, h, original);
    const Command made = edited;
    const EntityHandle nh = create_indexed(made);
    push_create_item(c.group, nh, made);
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Revision cloud modified.");
}

namespace {
/// The properties a fillet arc or chamfer line takes: those of the objects when both
/// share a layer (AutoCAD), else the current layer's defaults.
EntityProps joining_props(const GeometryStore& store, EntityHandle h1, EntityHandle h2) {
    const EntityProps* p1 = store.props(h1);
    const EntityProps* p2 = store.props(h2);
    if (p1 != nullptr && p2 != nullptr && p1->layer == p2->layer) {
        return *p1;
    }
    return EntityProps{store.current_layer()};
}
} // namespace

void GeometryEngine::apply_fillet(Vec2 pick1, Vec2 pick2, double radius, double pick_radius,
                                  std::uint64_t group, bool trim) {
    const EntityHandle h1 = pick_nearest(pick1, pick_radius);
    const EntityHandle h2 = pick_nearest(pick2, pick_radius);
    if (h1.is_null() || h2.is_null()) {
        report("Fillet: pick two edges.");
        return;
    }

    // Case 1: two adjacent segments of the same polyline -> round that corner.
    if (h1 == h2 && h1.kind == EntityKind::Polyline) {
        const PolylineData* pl = store_.polyline(h1);
        const std::span<const Vec2> v = store_.vertices_of(*pl);
        const int s1 = nearest_pl_segment(v, pl->closed, pick1);
        const int s2 = nearest_pl_segment(v, pl->closed, pick2);
        const int sv = shared_vertex(s1, s2, static_cast<int>(v.size()), pl->closed);
        if (sv < 0) {
            report("Fillet: pick two adjacent edges of the polyline.");
            return;
        }
        std::vector<Vec2> pts(v.begin(), v.end());
        const auto bspan = store_.bulges_of(*pl);
        std::vector<double> bulges(bspan.begin(), bspan.end());
        if (!polyline_ops::fillet_corner(pts, bulges, pl->closed, sv, radius)) {
            report("Fillet: radius too large for that corner.");
            return;
        }
        const bool closed = pl->closed;
        const EntityProps props = pl->props;
        const double cel = store_.celtscale(h1);
        const Command orig = capture_entity(h1);
        remove_indexed(h1);
        push_erase_item(group, h1, orig);
        inherit_polyline(orig);
        const Command np = AddPolylineCommand{std::move(pts), closed, 0, props, std::move(bulges), cel};
        push_create_item(group, create_indexed(np), np);
        redo_.clear();
        geom_dirty_ = true;
        report("Filleted.");
        return;
    }

    // Case 2a: an ellipse or a spline with a line, arc, circle, ellipse or spline.
    const auto free_kind = [](EntityKind k) { return k == EntityKind::Ellipse || k == EntityKind::Spline; };
    const auto fillets_with = [&](EntityKind k) {
        return free_kind(k) || k == EntityKind::Line || k == EntityKind::Arc || k == EntityKind::Circle;
    };
    if (h1 != h2 && (free_kind(h1.kind) || free_kind(h2.kind)) && fillets_with(h1.kind) && fillets_with(h2.kind)) {
        apply_fillet_free(h1, h2, pick1, pick2, radius, group, trim);
        return;
    }

    // Case 2: a line with an arc/circle, or two arcs/circles.
    const auto curvy = [](EntityKind k) { return k == EntityKind::Arc || k == EntityKind::Circle; };
    const auto lineish = [&](EntityKind k) { return k == EntityKind::Line || curvy(k); };
    if (h1 != h2 && lineish(h1.kind) && lineish(h2.kind) && (curvy(h1.kind) || curvy(h2.kind))) {
        apply_fillet_curves(h1, h2, pick1, pick2, radius, group, trim);
        return;
    }

    // Case 2b: a line with an open polyline's end segment, or two open polylines' end
    // segments: one polyline afterwards, as AutoCAD makes it.
    const auto linear = [](EntityKind k) { return k == EntityKind::Line || k == EntityKind::Polyline; };
    if (h1 != h2 && linear(h1.kind) && linear(h2.kind) &&
        (h1.kind == EntityKind::Polyline || h2.kind == EntityKind::Polyline)) {
        apply_fillet_join(h1, h2, pick1, pick2, radius, group, trim);
        return;
    }

    // Case 3: two distinct lines -- construction lines and rays as the lines they run along.
    constexpr double kFar = 1e7; // a construction line's endless side
    const auto as_line = [&](EntityHandle h, LineData& out) {
        if (h.kind == EntityKind::Line) {
            out = *store_.line(h);
            return true;
        }
        if (h.kind == EntityKind::Xline) {
            const XlineData* x = store_.xline(h);
            out.a = x->ray ? x->base : x->base - x->dir * kFar;
            out.b = x->base + x->dir * kFar;
            out.props = x->props;
            return true;
        }
        return false;
    };
    LineData l1{};
    LineData l2{};
    if (h1 == h2 || !as_line(h1, l1) || !as_line(h2, l2)) {
        report("Fillet: pick two lines, arcs or circles, or two adjacent edges of one polyline.");
        return;
    }
    Vec2 P{};
    if (!NativeKernel2D::line_line_intersection(l1.a, l1.b, l2.a, l2.b, P)) {
        if (h1.kind != EntityKind::Line || h2.kind != EntityKind::Line) {
            report("Fillet: the two lines are parallel.");
            return;
        }
        // Parallel lines: AutoCAD joins them with a half circle as wide as the gap, at the
        // end of the first line nearer its pick; the second is trimmed or extended to meet
        // it. The fillet radius does not apply.
        const Vec2 d1 = l1.b - l1.a;
        const double len1 = length(d1);
        if (len1 < 1e-12) {
            report("Fillet: pick two lines.");
            return;
        }
        const Vec2 u = d1 * (1.0 / len1);
        const Vec2 nrm{-u.y, u.x};
        const double gap = dot(l2.a - l1.a, nrm);
        if (std::abs(gap) < 1e-9) {
            report("Fillet: the two lines are collinear.");
            return;
        }
        const bool at_b1 = length_squared(pick1 - l1.b) < length_squared(pick1 - l1.a);
        const Vec2 e1p = at_b1 ? l1.b : l1.a;
        const Vec2 out_dir = at_b1 ? u : u * -1.0; // the half circle bulges past the end
        const Vec2 e2p = e1p + nrm * gap;
        const Vec2 c = (e1p + e2p) * 0.5;
        const double r = std::abs(gap) * 0.5;
        const double a1 = std::atan2(e1p.y - c.y, e1p.x - c.x);
        double dm = std::fmod(std::atan2(out_dir.y, out_dir.x) - a1, kTwoPi);
        if (dm < 0.0) {
            dm += kTwoPi;
        }
        const double s0 = dm < kPi ? a1 : a1 + kPi;
        const Command half = AddArcCommand{c, r, s0, s0 + kPi, 0, joining_props(store_, h1, h2)};
        if (trim) {
            // The second line's end nearer the half circle moves onto it.
            const bool b_near = length_squared(l2.b - e2p) < length_squared(l2.a - e2p);
            const Command moved = b_near ? AddLineCommand{l2.a, e2p, 0, l2.props, store_.celtscale(h2)}
                                         : AddLineCommand{e2p, l2.b, 0, l2.props, store_.celtscale(h2)};
            const Command o2 = capture_entity(h2);
            remove_indexed(h2);
            push_erase_item(group, h2, o2);
            push_create_item(group, create_indexed(moved), moved);
        }
        push_create_item(group, create_indexed(half), half);
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
        report("Filleted.");
        return;
    }
    Vec2 u1{};
    Vec2 u2{};
    const Vec2 k1 = kept_endpoint(l1, P, pick1, u1);
    const Vec2 k2 = kept_endpoint(l2, P, pick2, u2);

    Vec2 t1 = P;
    Vec2 t2 = P;
    std::optional<Command> arc;
    if (radius > 0.0) {
        const double cosang = std::clamp(dot(u1, u2), -1.0, 1.0);
        const double alpha = std::acos(cosang);
        if (alpha < 1e-6 || alpha > kPi - 1e-6) {
            report("Fillet: the two lines are collinear.");
            return;
        }
        const double td = radius / std::tan(alpha / 2.0);
        if (td > length(k1 - P) + 1e-9 || td > length(k2 - P) + 1e-9) {
            report("Fillet: radius too large for these lines.");
            return;
        }
        const double cd = radius / std::sin(alpha / 2.0);
        t1 = P + u1 * td;
        t2 = P + u2 * td;
        const Vec2 center = P + normalized(u1 + u2) * cd;
        double a1 = std::atan2(t1.y - center.y, t1.x - center.x);
        double a2 = std::atan2(t2.y - center.y, t2.x - center.x);
        double ccw = a2 - a1;
        while (ccw < 0.0) {
            ccw += kTwoPi;
        }
        if (ccw > kPi) {
            std::swap(a1, a2); // keep the minor (rounding) arc
        }
        arc = AddArcCommand{center, radius, a1, a2, 0, joining_props(store_, h1, h2)};
    }

    if (!trim) {
        // No trim: the lines stay as they are; only the rounding arc is added.
        if (!arc) {
            report("Fillet: nothing to add with radius 0 in No trim mode.");
            return;
        }
        push_create_item(group, create_indexed(*arc), *arc);
        redo_.clear();
        geom_dirty_ = true;
        report("Filleted.");
        return;
    }
    // The trimmed lines keep their own properties (layer, colour, linetype, scale). What
    // stays of a construction line is a ray; of a ray, a ray or (kept from its base) a line.
    const auto piece_of = [&](EntityHandle h, const LineData& l, Vec2 k, Vec2 t) -> Command {
        if (h.kind == EntityKind::Xline) {
            const XlineData* x = store_.xline(h);
            if (x->ray && distance(k, x->base) < 1e-9) {
                return AddLineCommand{x->base, t, 0, l.props};
            }
            return AddXlineCommand{t, normalized(k - t), true, 0, l.props};
        }
        return AddLineCommand{k, t, 0, l.props, store_.celtscale(h)};
    };
    const Command e1 = piece_of(h1, l1, k1, t1);
    const Command e2 = piece_of(h2, l2, k2, t2);
    const Command o1 = capture_entity(h1);
    const Command o2 = capture_entity(h2);
    remove_indexed(h1);
    push_erase_item(group, h1, o1);
    remove_indexed(h2);
    push_erase_item(group, h2, o2);
    push_create_item(group, create_indexed(e1), e1);
    push_create_item(group, create_indexed(e2), e2);
    if (arc) {
        push_create_item(group, create_indexed(*arc), *arc);
    }
    redo_.clear();
    geom_dirty_ = true;
    report("Filleted.");
}

void GeometryEngine::apply_fillet_join(EntityHandle h1, EntityHandle h2, Vec2 pick1, Vec2 pick2, double radius,
                                       std::uint64_t group, bool trim) {
    // Each object's picked end segment as a line: a line itself, or an open polyline's
    // first or last segment (straight).
    struct Side {
        EntityHandle h;
        Vec2 pick;
        std::vector<Vec2> v;
        std::vector<double> b; // per vertex, segment i -> i+1
        Vec2 s0{};
        Vec2 s1{};
        int seg = 0;
    };
    Side sides[2] = {{h1, pick1, {}, {}}, {h2, pick2, {}, {}}};
    for (Side& sd : sides) {
        if (sd.h.kind == EntityKind::Line) {
            const LineData* l = store_.line(sd.h);
            sd.v = {l->a, l->b};
            sd.b = {0.0, 0.0};
        } else {
            const PolylineData* pl = store_.polyline(sd.h);
            if (pl->closed) {
                report("Fillet: pick an end segment of an open polyline.");
                return;
            }
            const std::span<const Vec2> vs = store_.vertices_of(*pl);
            const std::span<const double> bs = store_.bulges_of(*pl);
            sd.v.assign(vs.begin(), vs.end());
            sd.b.assign(sd.v.size(), 0.0);
            if (!bs.empty()) {
                std::copy(bs.begin(), bs.begin() + static_cast<std::ptrdiff_t>(std::min(bs.size(), sd.v.size())), sd.b.begin());
            }
        }
        const int n = static_cast<int>(sd.v.size());
        if (n < 2) {
            report("Fillet: pick an end segment of an open polyline.");
            return;
        }
        sd.seg = sd.h.kind == EntityKind::Line ? 0 : nearest_pl_segment(sd.v, false, sd.pick);
        if (sd.seg != 0 && sd.seg != n - 2) {
            report("Fillet: pick an end segment of the polyline.");
            return;
        }
        if (std::abs(sd.b[static_cast<std::size_t>(sd.seg)]) > 1e-12) {
            report("Fillet: the polyline's end segment is an arc; pick a straight one.");
            return;
        }
        sd.s0 = sd.v[static_cast<std::size_t>(sd.seg)];
        sd.s1 = sd.v[static_cast<std::size_t>(sd.seg) + 1];
    }
    Vec2 P{};
    if (!NativeKernel2D::line_line_intersection(sides[0].s0, sides[0].s1, sides[1].s0, sides[1].s1, P)) {
        report("Fillet: the two segments are parallel.");
        return;
    }
    // Each side as a chain that ends at the corner: the end of the picked segment on the
    // pick's side stays, the other runs to the corner.
    std::vector<Vec2> chain[2];
    std::vector<double> bul[2];
    for (int i = 0; i < 2; ++i) {
        Side& sd = sides[i];
        const int n = static_cast<int>(sd.v.size());
        const LineData seg{sd.s0, sd.s1};
        Vec2 u{};
        const Vec2 keep = kept_endpoint(seg, P, sd.pick, u);
        // The corner end is the segment's other end; it must be an end of the object.
        const bool corner_at_start = distance(keep, sd.s1) < 1e-12; // keep is the segment's far end
        std::vector<Vec2> pts;
        std::vector<double> bs;
        if (n == 2) {
            pts = {keep, P};
            bs = {0.0, 0.0};
        } else if (corner_at_start) {
            if (sd.seg != 0) {
                report("Fillet: pick the polyline's segment nearer the corner end.");
                return;
            }
            // Reversed: from the far end back to vertex 1, then the corner.
            for (int k = n - 1; k >= 1; --k) {
                pts.push_back(sd.v[static_cast<std::size_t>(k)]);
                // The last segment runs from vertex 1 to the corner and is straight.
                bs.push_back(k > 1 ? -sd.b[static_cast<std::size_t>(k - 1)] : 0.0);
            }
            pts.push_back(P);
            bs.push_back(0.0);
        } else {
            if (sd.seg != n - 2) {
                report("Fillet: pick the polyline's segment nearer the corner end.");
                return;
            }
            for (int k = 0; k <= n - 2; ++k) {
                pts.push_back(sd.v[static_cast<std::size_t>(k)]);
                bs.push_back(k == n - 2 ? 0.0 : sd.b[static_cast<std::size_t>(k)]);
            }
            pts.push_back(P);
            bs.push_back(0.0);
        }
        chain[i] = std::move(pts);
        bul[i] = std::move(bs);
    }
    // One chain: the first to the corner, then the second from the corner back out.
    std::vector<Vec2> pts = chain[0];
    std::vector<double> bs = bul[0];
    bs.pop_back(); // the corner's own (re-set below)
    const std::vector<Vec2>& c2 = chain[1];
    const std::vector<double>& b2 = bul[1];
    bs.push_back(-b2[c2.size() - 2]);
    for (std::size_t k = c2.size() - 1; k-- > 0;) {
        pts.push_back(c2[k]);
        bs.push_back(k >= 1 ? -b2[k - 1] : 0.0);
    }
    const int corner = static_cast<int>(chain[0].size()) - 1;
    if (radius > 0.0 && !polyline_ops::fillet_corner(pts, bs, false, corner, radius)) {
        report("Fillet: radius too large for these segments.");
        return;
    }
    const EntityHandle ph = h1.kind == EntityKind::Polyline ? h1 : h2; // the result takes the polyline's look
    const PolylineData* pl = store_.polyline(ph);
    const EntityProps props = pl->props;
    const double cts = store_.celtscale(ph);
    if (!trim) {
        // No trim: the objects stay; only the rounding arc is added.
        if (radius <= 0.0) {
            report("Fillet: nothing to add with radius 0 in No trim mode.");
            return;
        }
        const std::size_t c = static_cast<std::size_t>(corner);
        const BulgeArc ba = arc_from_bulge(pts[c], pts[c + 1], bs[c]);
        const double a0 = ba.sweep >= 0.0 ? ba.a0 : ba.a0 + ba.sweep;
        const Command arc = AddArcCommand{ba.center, ba.radius, a0, a0 + std::abs(ba.sweep), 0, joining_props(store_, h1, h2)};
        push_create_item(group, create_indexed(arc), arc);
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
        report("Filleted.");
        return;
    }
    // The widths of the polylines joined go with their segments; the fillet arc takes the
    // width of the segments either side of it (a line has none).
    std::vector<double> widths;
    for (const EntityHandle sh : {h1, h2}) {
        if (sh.kind != EntityKind::Polyline) {
            continue;
        }
        const PolylineData* sp = store_.polyline(sh);
        const std::span<const double> sw = store_.widths_of(*sp);
        if (!pline::has_width(sw)) {
            continue;
        }
        pline::inherit_widths(store_.vertices_of(*sp), store_.bulges_of(*sp), sw, sp->closed, pts, bs, false, widths,
                              1e-6);
    }
    if (radius > 0.0 && widths.size() == 2 * pts.size()) {
        const auto c = static_cast<std::size_t>(corner);
        if (c >= 1 && c + 2 < pts.size()) {
            // A line's side has no width: the arc then takes the polyline's on the other.
            double w_in = widths[2 * (c - 1) + 1];
            double w_out = widths[2 * (c + 1)];
            w_in = w_in > 0.0 ? w_in : w_out;
            w_out = w_out > 0.0 ? w_out : w_in;
            widths[2 * c] = w_in;
            widths[2 * c + 1] = w_out;
        }
    }
    AddPolylineCommand joined_cmd{pts, false, 0, props, bs, cts};
    joined_cmd.widths = std::move(widths);
    const Command joined = std::move(joined_cmd);
    const Command o1 = capture_entity(h1);
    const Command o2 = capture_entity(h2);
    remove_indexed(h1);
    push_erase_item(group, h1, o1);
    remove_indexed(h2);
    push_erase_item(group, h2, o2);
    push_create_item(group, create_indexed(joined), joined);
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Filleted.");
}

void GeometryEngine::apply_fillet_polyline(Vec2 pick, double radius, double pick_radius,
                                           std::uint64_t group) {
    const EntityHandle h = pick_nearest(pick, pick_radius);
    if (h.is_null() || h.kind != EntityKind::Polyline) {
        report("Fillet: select a 2D polyline.");
        return;
    }
    const PolylineData* pl = store_.polyline(h);
    const std::span<const Vec2> v = store_.vertices_of(*pl);
    std::vector<Vec2> pts(v.begin(), v.end());
    const auto bspan = store_.bulges_of(*pl);
    std::vector<double> bulges(bspan.begin(), bspan.end());
    const bool closed = pl->closed;
    const int n = static_cast<int>(pts.size());
    int done = 0;
    int skipped = 0;
    // Highest index first: an insert never shifts a corner still to be rounded.
    for (int i = n - 1; i >= 0; --i) {
        if (!closed && (i == 0 || i == n - 1)) {
            continue; // an open polyline's ends are not corners
        }
        if (radius > 0.0 && polyline_ops::fillet_corner(pts, bulges, closed, i, radius)) {
            ++done;
        } else {
            ++skipped;
        }
    }
    if (done == 0) {
        report(radius > 0.0 ? "Fillet: the radius fits none of the polyline's corners."
                            : "Fillet: a radius greater than 0 is needed for a polyline.");
        return;
    }
    const EntityProps props = pl->props;
    const double cel = store_.celtscale(h);
    const Command orig = capture_entity(h);
    remove_indexed(h);
    push_erase_item(group, h, orig);
    inherit_polyline(orig);
    const Command np = AddPolylineCommand{std::move(pts), closed, 0, props, std::move(bulges), cel};
    push_create_item(group, create_indexed(np), np);
    redo_.clear();
    geom_dirty_ = true;
    report(std::to_string(done) + (done == 1 ? " line was filleted" : " lines were filleted") +
           (skipped > 0 ? ", " + std::to_string(skipped) + (skipped == 1 ? " was too short." : " were too short.")
                        : "."));
}

namespace {
/// CHAMFER's Angle method at one corner: the bevel leaves the first edge (direction `u1`
/// from the corner) `d1` along it, at `angle` to it, and meets the second edge (`u2`)
/// d1 sin(angle) / sin(angle + corner) along that one, the corner being the angle between
/// the two edges. False when the bevel never meets the second edge.
bool angle_method_d2(double d1, double angle, Vec2 u1, Vec2 u2, double& d2) {
    const double corner = std::acos(std::clamp(dot(u1, u2), -1.0, 1.0));
    const double s = std::sin(angle + corner);
    if (s <= 1e-9) {
        return false;
    }
    d2 = d1 * std::sin(angle) / s;
    return true;
}
} // namespace

void GeometryEngine::apply_chamfer_polyline(Vec2 pick, double dist1, double dist2, double pick_radius,
                                            std::uint64_t group, double angle) {
    const EntityHandle h = pick_nearest(pick, pick_radius);
    if (h.is_null() || h.kind != EntityKind::Polyline) {
        report("Chamfer: select a 2D polyline.");
        return;
    }
    const PolylineData* pl = store_.polyline(h);
    const std::span<const Vec2> v = store_.vertices_of(*pl);
    std::vector<Vec2> pts(v.begin(), v.end());
    const auto bspan = store_.bulges_of(*pl);
    std::vector<double> bulges(bspan.begin(), bspan.end());
    const bool closed = pl->closed;
    const int n = static_cast<int>(pts.size());
    int done = 0;
    int skipped = 0;
    int arcs = 0;
    // Highest index first: an insert never shifts a corner still to be bevelled. A corner
    // beside an arc segment is left as it is, and the arcs keep their bulges.
    for (int i = n - 1; i >= 0; --i) {
        if (!closed && (i == 0 || i == n - 1)) {
            continue;
        }
        const std::size_t corner = static_cast<std::size_t>(i);
        const std::size_t before = (corner + static_cast<std::size_t>(n) - 1) % static_cast<std::size_t>(n);
        if ((bulges.size() > corner && std::abs(bulges[corner]) > 1e-12) ||
            (bulges.size() > before && std::abs(bulges[before]) > 1e-12)) {
            ++arcs;
            continue;
        }
        double d2 = dist2;
        if (angle >= 0.0) {
            // The first distance along the segment into the corner, the second from the
            // corner's own angle.
            const std::size_t m = pts.size();
            const std::size_t at = static_cast<std::size_t>(i);
            const Vec2 V = pts[at];
            if (!angle_method_d2(dist1, angle, normalized(pts[(at + m - 1) % m] - V), normalized(pts[(at + 1) % m] - V),
                                 d2)) {
                ++skipped;
                continue;
            }
        }
        if ((dist1 > 0.0 || d2 > 0.0) && polyline_ops::chamfer_corner(pts, bulges, closed, i, dist1, d2)) {
            ++done;
        } else {
            ++skipped;
        }
    }
    if (done == 0) {
        report("Chamfer: the distances fit none of the polyline's corners.");
        return;
    }
    const EntityProps props = pl->props;
    const double cel = store_.celtscale(h);
    const Command orig = capture_entity(h);
    remove_indexed(h);
    push_erase_item(group, h, orig);
    inherit_polyline(orig);
    const Command np = AddPolylineCommand{std::move(pts), closed, 0, props, std::move(bulges), cel};
    push_create_item(group, create_indexed(np), np);
    redo_.clear();
    geom_dirty_ = true;
    report(std::to_string(done) + (done == 1 ? " line was chamfered" : " lines were chamfered") +
           (skipped > 0 ? ", " + std::to_string(skipped) + (skipped == 1 ? " was too short" : " were too short") : "") +
           (arcs > 0 ? ", " + std::to_string(arcs) + (arcs == 1 ? " corner beside an arc was left" : " corners beside arcs were left")
                     : "") +
           ".");
}

// FILLET between a line and an arc/circle, or two arcs/circles. The fillet circle is
// tangent to both, so its centre lies on an OFFSET of each curve at the fillet radius:
// a parallel line (either side) or a concentric circle (radius R +/- r). Intersecting
// the offsets gives every candidate centre; AutoCAD's rule picks the one whose tangent
// points are nearest the two pick points. Each curve is then trimmed (or extended) to
// its tangent point on the side the pick chose -- a circle stays whole -- and the
// rounding arc is the minor arc between the tangent points.
void GeometryEngine::apply_fillet_curves(EntityHandle h1, EntityHandle h2, Vec2 pick1, Vec2 pick2,
                                         double radius, std::uint64_t group, bool trim) {
    if (radius <= 0.0) {
        report("Fillet: a radius greater than 0 is needed to fillet a curve.");
        return;
    }
    struct Curve {
        EntityKind kind;
        Vec2 a{};   // line ends
        Vec2 b{};
        Vec2 c{};   // circle/arc centre
        double r = 0.0;
    };
    const auto curve_of = [&](EntityHandle h) {
        Curve cv{h.kind};
        if (h.kind == EntityKind::Line) {
            cv.a = store_.line(h)->a;
            cv.b = store_.line(h)->b;
        } else if (h.kind == EntityKind::Circle) {
            cv.c = store_.circle(h)->center;
            cv.r = store_.circle(h)->radius;
        } else {
            cv.c = store_.arc(h)->center;
            cv.r = store_.arc(h)->radius;
        }
        return cv;
    };
    const Curve c1 = curve_of(h1);
    const Curve c2 = curve_of(h2);

    // Offsets of a curve at distance `radius`: lines as (point, point) pairs on the
    // parallel; circles as radii.
    struct OffLine {
        Vec2 a;
        Vec2 b;
    };
    const auto line_offsets = [&](const Curve& cv, std::vector<OffLine>& out) {
        const Vec2 d = normalized(cv.b - cv.a);
        const Vec2 nrm{-d.y, d.x};
        out.push_back({cv.a + nrm * radius, cv.b + nrm * radius});
        out.push_back({cv.a - nrm * radius, cv.b - nrm * radius});
    };
    const auto circle_offsets = [&](const Curve& cv, std::vector<double>& out) {
        out.push_back(cv.r + radius);
        if (cv.r - radius > 1e-9) {
            out.push_back(cv.r - radius);
        }
    };
    std::vector<Vec2> centers;
    const auto add = [&](Vec2 p) { centers.push_back(p); };
    if (c1.kind == EntityKind::Line) {
        std::vector<OffLine> l1;
        line_offsets(c1, l1);
        std::vector<double> r2;
        circle_offsets(c2, r2);
        for (const OffLine& ol : l1) {
            for (const double rr : r2) {
                Vec2 p0{};
                Vec2 p1{};
                const int n = NativeKernel2D::line_circle_intersection(ol.a, ol.b, c2.c, rr, p0, p1);
                if (n >= 1) {
                    add(p0);
                }
                if (n == 2) {
                    add(p1);
                }
            }
        }
    } else if (c2.kind == EntityKind::Line) {
        std::vector<OffLine> l2;
        line_offsets(c2, l2);
        std::vector<double> r1;
        circle_offsets(c1, r1);
        for (const OffLine& ol : l2) {
            for (const double rr : r1) {
                Vec2 p0{};
                Vec2 p1{};
                const int n = NativeKernel2D::line_circle_intersection(ol.a, ol.b, c1.c, rr, p0, p1);
                if (n >= 1) {
                    add(p0);
                }
                if (n == 2) {
                    add(p1);
                }
            }
        }
    } else {
        std::vector<double> r1;
        std::vector<double> r2;
        circle_offsets(c1, r1);
        circle_offsets(c2, r2);
        for (const double ra : r1) {
            for (const double rb : r2) {
                Vec2 p0{};
                Vec2 p1{};
                const int n = circle_circle_hits(c1.c, ra, c2.c, rb, p0, p1);
                if (n >= 1) {
                    add(p0);
                }
                if (n == 2) {
                    add(p1);
                }
            }
        }
    }
    if (centers.empty()) {
        report("Fillet: no arc of that radius is tangent to both objects.");
        return;
    }
    // Tangent point of a candidate centre on a curve.
    const auto tangent_on = [&](const Curve& cv, Vec2 center) {
        if (cv.kind == EntityKind::Line) {
            const Vec2 d = normalized(cv.b - cv.a);
            return cv.a + d * dot(center - cv.a, d);
        }
        const Vec2 dir = center - cv.c;
        const double len = length(dir);
        return len > 1e-12 ? cv.c + dir * (cv.r / len) : cv.c + Vec2{cv.r, 0.0};
    };
    Vec2 best_c{};
    Vec2 t1{};
    Vec2 t2{};
    double best_score = std::numeric_limits<double>::infinity();
    for (const Vec2& cc : centers) {
        const Vec2 ta = tangent_on(c1, cc);
        const Vec2 tb = tangent_on(c2, cc);
        const double score = length(ta - pick1) + length(tb - pick2);
        if (score < best_score) {
            best_score = score;
            best_c = cc;
            t1 = ta;
            t2 = tb;
        }
    }

    // The rounding arc: the minor arc between the tangent points about the centre.
    double a1 = std::atan2(t1.y - best_c.y, t1.x - best_c.x);
    double a2 = std::atan2(t2.y - best_c.y, t2.x - best_c.x);
    double ccw = a2 - a1;
    while (ccw < 0.0) {
        ccw += kTwoPi;
    }
    if (ccw > kPi) {
        std::swap(a1, a2);
    }
    const Command arc = AddArcCommand{best_c, radius, a1, a2, 0, joining_props(store_, h1, h2)};

    // Each curve trimmed/extended to its tangent point on the pick's side.
    const auto trimmed = [&](EntityHandle h, const Curve& cv, Vec2 t, Vec2 pick) -> std::optional<Command> {
        if (cv.kind == EntityKind::Line) {
            const LineData l = *store_.line(h);
            Vec2 u{};
            const Vec2 k = kept_endpoint(l, t, pick, u);
            return AddLineCommand{k, t, 0, l.props, store_.celtscale(h)};
        }
        if (cv.kind == EntityKind::Circle) {
            return std::nullopt; // a circle is left whole
        }
        const ArcData a = *store_.arc(h);
        double total = a.end_angle - a.start_angle;
        while (total <= 0.0) {
            total += kTwoPi;
        }
        const auto sweep_from_start = [&](Vec2 p) {
            double sw = std::atan2(p.y - a.center.y, p.x - a.center.x) - a.start_angle;
            while (sw < 0.0) {
                sw += kTwoPi;
            }
            return sw;
        };
        const double st = sweep_from_start(t);
        const double sp = sweep_from_start(pick);
        double ns = a.start_angle;
        double ne = a.end_angle;
        if (st <= total + 1e-9) {
            // The tangent point is on the arc: keep the side the pick is on.
            if (sp >= st) {
                ns = a.start_angle + st;
            } else {
                ne = a.start_angle + st;
            }
        } else {
            // Beyond the arc: extend whichever end is angularly nearer to it.
            const double past_end = st - total;
            const double before_start = kTwoPi - st;
            if (past_end <= before_start) {
                ne = a.start_angle + st;
            } else {
                ns = a.start_angle + st - kTwoPi;
            }
        }
        return AddArcCommand{a.center, a.radius, ns, ne, 0, a.props, store_.celtscale(h)};
    };
    const std::optional<Command> e1 = trim ? trimmed(h1, c1, t1, pick1) : std::nullopt;
    const std::optional<Command> e2 = trim ? trimmed(h2, c2, t2, pick2) : std::nullopt;

    if (e1) {
        const Command o1 = capture_entity(h1);
        remove_indexed(h1);
        push_erase_item(group, h1, o1);
        push_create_item(group, create_indexed(*e1), *e1);
    }
    if (e2) {
        const Command o2 = capture_entity(h2);
        remove_indexed(h2);
        push_erase_item(group, h2, o2);
        push_create_item(group, create_indexed(*e2), *e2);
    }
    push_create_item(group, create_indexed(arc), arc);
    redo_.clear();
    geom_dirty_ = true;
    report("Filleted.");
}

namespace {
/// A curve FILLET rounds by measure rather than by formula (an ellipse, a spline, or what it
/// meets): its point at a parameter, the parameter nearest a point, and its samples.
struct FreeCurve {
    EntityKind kind = EntityKind::Line;
    Vec2 a{}; // a line's ends
    Vec2 b{};
    Vec2 c{}; // a circle's or an arc's centre
    double r = 0.0;
    EllipseData e{};
    std::vector<Vec2> cps; // a spline's control points and knots
    std::vector<double> knots;
    int degree = 3;

    [[nodiscard]] spline::Curve spline_curve() const { return spline::Curve(cps, degree, knots); }
    [[nodiscard]] Vec2 at(double t) const {
        switch (kind) {
        case EntityKind::Line:
            return a + (b - a) * t;
        case EntityKind::Circle:
        case EntityKind::Arc:
            return {c.x + r * std::cos(t), c.y + r * std::sin(t)};
        case EntityKind::Ellipse:
            return ellipse::point_at(e, t);
        default:
            return spline_curve().at(t);
        }
    }
    /// The parameter range a tangent point may be found in: a line runs on both ways, a
    /// circle and an arc go all round (an arc grows to its point), an elliptical arc and a
    /// spline keep to themselves.
    void range(double reach, double& lo, double& hi) const {
        switch (kind) {
        case EntityKind::Line: {
            const double l = std::max(length(b - a), 1e-12);
            lo = -reach / l;
            hi = 1.0 + reach / l;
            return;
        }
        case EntityKind::Circle:
        case EntityKind::Arc:
            lo = 0.0;
            hi = kTwoPi;
            return;
        case EntityKind::Ellipse:
            lo = e.start;
            hi = e.start + ellipse::sweep_of(e);
            return;
        default: {
            const spline::Curve sc = spline_curve();
            lo = sc.lo();
            hi = sc.hi();
            return;
        }
        }
    }
    [[nodiscard]] double foot(Vec2 p, double lo, double hi) const {
        if (kind == EntityKind::Line) {
            const Vec2 d = b - a;
            return std::clamp(dot(p - a, d) / std::max(length_squared(d), 1e-18), lo, hi);
        }
        if (kind == EntityKind::Circle || kind == EntityKind::Arc) {
            const double t = std::atan2(p.y - c.y, p.x - c.x);
            return t < 0.0 ? t + kTwoPi : t;
        }
        if (kind == EntityKind::Spline) {
            return spline::param_near(spline_curve(), p);
        }
        const int n = 720;
        double best = lo;
        double bd = length_squared(at(lo) - p);
        for (int i = 1; i <= n; ++i) {
            const double t = lo + (hi - lo) * static_cast<double>(i) / n;
            const double d = length_squared(at(t) - p);
            if (d < bd) {
                bd = d;
                best = t;
            }
        }
        double l = std::max(lo, best - (hi - lo) / n);
        double h = std::min(hi, best + (hi - lo) / n);
        for (int it = 0; it < 60; ++it) {
            const double m1 = l + (h - l) * 0.381966;
            const double m2 = l + (h - l) * 0.618034;
            if (length_squared(at(m1) - p) < length_squared(at(m2) - p)) {
                h = m2;
            } else {
                l = m1;
            }
        }
        return 0.5 * (l + h);
    }
    [[nodiscard]] Vec2 tangent(double t, double lo, double hi) const {
        const double dt = std::max((hi - lo) * 1e-6, 1e-12);
        return normalized(at(std::min(t + dt, hi)) - at(std::max(t - dt, lo)));
    }
};

FreeCurve free_curve_of(const GeometryStore& store, EntityHandle h) {
    FreeCurve f;
    f.kind = h.kind;
    switch (h.kind) {
    case EntityKind::Line:
        f.a = store.line(h)->a;
        f.b = store.line(h)->b;
        break;
    case EntityKind::Circle:
        f.c = store.circle(h)->center;
        f.r = store.circle(h)->radius;
        break;
    case EntityKind::Arc:
        f.c = store.arc(h)->center;
        f.r = store.arc(h)->radius;
        break;
    case EntityKind::Ellipse:
        f.e = *store.ellipse(h);
        break;
    default: {
        const SplineData* sd = store.spline(h);
        const std::span<const Vec2> cp = store.control_points_of(*sd);
        const std::span<const double> k = store.knots_of(*sd);
        f.cps.assign(cp.begin(), cp.end());
        f.knots.assign(k.begin(), k.end());
        f.degree = static_cast<int>(sd->degree);
        break;
    }
    }
    return f;
}

bool segments_cross(Vec2 p1, Vec2 p2, Vec2 q1, Vec2 q2, Vec2& at) {
    const Vec2 r = p2 - p1;
    const Vec2 s = q2 - q1;
    const double den = cross(r, s);
    if (std::abs(den) < 1e-18) {
        return false;
    }
    const double t = cross(q1 - p1, s) / den;
    const double u = cross(q1 - p1, r) / den;
    if (t < 0.0 || t > 1.0 || u < 0.0 || u > 1.0) {
        return false;
    }
    at = p1 + r * t;
    return true;
}
} // namespace

// FILLET with an ellipse or a spline: the arc's centre is where the two curves' offsets at
// the radius cross -- found on their samples, then made exact by stepping to where the
// lines offset from the two tangents cross. Each curve is cut back (or a line or arc carried
// on) to its tangent point on the side picked; a circle and a whole ellipse stay whole.
void GeometryEngine::apply_fillet_free(EntityHandle h1, EntityHandle h2, Vec2 pick1, Vec2 pick2, double radius,
                                       std::uint64_t group, bool trim) {
    if (radius <= 0.0) {
        report("Fillet: a radius greater than 0 is needed to fillet a curve.");
        return;
    }
    const FreeCurve f1 = free_curve_of(store_, h1);
    const FreeCurve f2 = free_curve_of(store_, h2);
    Vec2 lo_box;
    Vec2 hi_box;
    Vec2 lo2;
    Vec2 hi2;
    double reach = 4.0 * radius;
    if (entity_aabb(store_, h1, lo_box, hi_box) && entity_aabb(store_, h2, lo2, hi2)) {
        reach += 2.0 * length(Vec2{std::max(hi_box.x, hi2.x), std::max(hi_box.y, hi2.y)} -
                              Vec2{std::min(lo_box.x, lo2.x), std::min(lo_box.y, lo2.y)});
    }
    double lo1 = 0.0;
    double hi1 = 0.0;
    double lo_2 = 0.0;
    double hi_2 = 0.0;
    f1.range(reach, lo1, hi1);
    f2.range(reach, lo_2, hi_2);
    // Both sides' offsets of each, as polylines.
    const auto offsets = [&](const FreeCurve& f, double lo, double hi) {
        const int n = f.kind == EntityKind::Line ? 1 : f.kind == EntityKind::Spline ? std::clamp(static_cast<int>(f.cps.size()) * 32, 128, 4096) : 256;
        std::array<std::vector<Vec2>, 2> out;
        for (int i = 0; i <= n; ++i) {
            const double t = lo + (hi - lo) * static_cast<double>(i) / n;
            const Vec2 tg = f.tangent(t, lo, hi);
            const Vec2 nrm{-tg.y, tg.x};
            out[0].push_back(f.at(t) + nrm * radius);
            out[1].push_back(f.at(t) - nrm * radius);
        }
        return out;
    };
    const std::array<std::vector<Vec2>, 2> o1 = offsets(f1, lo1, hi1);
    const std::array<std::vector<Vec2>, 2> o2 = offsets(f2, lo_2, hi_2);
    std::vector<Vec2> seeds;
    for (const std::vector<Vec2>& a : o1) {
        for (const std::vector<Vec2>& b : o2) {
            for (std::size_t i = 1; i < a.size(); ++i) {
                for (std::size_t j = 1; j < b.size(); ++j) {
                    Vec2 at{};
                    if (segments_cross(a[i - 1], a[i], b[j - 1], b[j], at)) {
                        seeds.push_back(at);
                    }
                }
            }
        }
    }
    struct Fit {
        Vec2 center{};
        double t1 = 0.0;
        double t2 = 0.0;
    };
    std::optional<Fit> best;
    double best_score = std::numeric_limits<double>::infinity();
    const double tol = 1e-7 * std::max(1.0, radius);
    for (Vec2 cc : seeds) {
        double t1 = 0.0;
        double t2 = 0.0;
        bool ok = false;
        for (int it = 0; it < 40; ++it) {
            t1 = f1.foot(cc, lo1, hi1);
            t2 = f2.foot(cc, lo_2, hi_2);
            const Vec2 q1 = f1.at(t1);
            const Vec2 q2 = f2.at(t2);
            const Vec2 n1 = normalized(cc - q1);
            const Vec2 n2 = normalized(cc - q2);
            if (std::abs(distance(cc, q1) - radius) < tol && std::abs(distance(cc, q2) - radius) < tol) {
                ok = true;
                break;
            }
            Vec2 next{};
            const Vec2 a1 = q1 + n1 * radius;
            const Vec2 a2 = q2 + n2 * radius;
            if (!NativeKernel2D::line_line_intersection(a1, a1 + f1.tangent(t1, lo1, hi1), a2,
                                                        a2 + f2.tangent(t2, lo_2, hi_2), next)) {
                break;
            }
            cc = next;
        }
        if (!ok) {
            continue;
        }
        const double score = distance(f1.at(t1), pick1) + distance(f2.at(t2), pick2);
        if (score < best_score) {
            best_score = score;
            best = Fit{cc, t1, t2};
        }
    }
    if (!best) {
        report("Fillet: no arc of that radius is tangent to both objects.");
        return;
    }
    const Vec2 p1 = f1.at(best->t1);
    const Vec2 p2 = f2.at(best->t2);
    // The rounding arc: the minor arc between the tangent points about the centre.
    double a1 = std::atan2(p1.y - best->center.y, p1.x - best->center.x);
    double a2 = std::atan2(p2.y - best->center.y, p2.x - best->center.x);
    double ccw = a2 - a1;
    while (ccw < 0.0) {
        ccw += kTwoPi;
    }
    if (ccw > kPi) {
        std::swap(a1, a2);
    }
    const Command arc = AddArcCommand{best->center, radius, a1, a2, 0, joining_props(store_, h1, h2)};

    // Each cut back to its tangent point, the side the pick is on kept.
    const auto cut = [&](EntityHandle h, const FreeCurve& f, double t, Vec2 pick) -> std::optional<Command> {
        const Vec2 tp = f.at(t);
        switch (h.kind) {
        case EntityKind::Line: {
            const LineData l = *store_.line(h);
            Vec2 u{};
            return AddLineCommand{kept_endpoint(l, tp, pick, u), tp, 0, l.props, store_.celtscale(h)};
        }
        case EntityKind::Arc: {
            const ArcData a = *store_.arc(h);
            double total = a.end_angle - a.start_angle;
            while (total <= 0.0) {
                total += kTwoPi;
            }
            const auto sweep_from_start = [&](Vec2 p) {
                double sw = std::atan2(p.y - a.center.y, p.x - a.center.x) - a.start_angle;
                while (sw < 0.0) {
                    sw += kTwoPi;
                }
                return sw;
            };
            const double st = sweep_from_start(tp);
            double ns = a.start_angle;
            double ne = a.end_angle;
            if (st <= total + 1e-9) {
                (sweep_from_start(pick) >= st ? ns : ne) = a.start_angle + st;
            } else if (st - total <= kTwoPi - st) {
                ne = a.start_angle + st;
            } else {
                ns = a.start_angle + st - kTwoPi;
            }
            return AddArcCommand{a.center, a.radius, ns, ne, 0, a.props, store_.celtscale(h)};
        }
        case EntityKind::Ellipse: {
            const EllipseData& e = f.e;
            if (ellipse::is_full(e)) {
                return std::nullopt; // left whole, as a circle is
            }
            const double total = ellipse::sweep_of(e);
            const double st = t - e.start;
            if (st <= 1e-9 || st >= total - 1e-9) {
                return std::nullopt;
            }
            const double sp = f.foot(pick, e.start, e.start + total) - e.start;
            return sp >= st ? AddEllipseCommand{e.center, e.major, e.ratio, t, e.start + total, 0, e.props}
                            : AddEllipseCommand{e.center, e.major, e.ratio, e.start, t, 0, e.props};
        }
        case EntityKind::Spline: {
            const spline::Curve sc = f.spline_curve();
            spline::Piece before;
            spline::Piece after;
            if (!spline::split(sc, t, before, after)) {
                return std::nullopt; // at an end already
            }
            const spline::Piece& kept = spline::param_near(sc, pick) >= t ? after : before;
            return AddSplineCommand{kept.ctrl, static_cast<std::uint32_t>(sc.degree), 0, store_.spline(h)->props,
                                    kept.knots};
        }
        default:
            return std::nullopt; // a circle is left whole
        }
    };
    const std::optional<Command> e1 = trim ? cut(h1, f1, best->t1, pick1) : std::nullopt;
    const std::optional<Command> e2 = trim ? cut(h2, f2, best->t2, pick2) : std::nullopt;
    if (e1) {
        const Command o1c = capture_entity(h1);
        remove_indexed(h1);
        push_erase_item(group, h1, o1c);
        push_create_item(group, create_indexed(*e1), *e1);
    }
    if (e2) {
        const Command o2c = capture_entity(h2);
        remove_indexed(h2);
        push_erase_item(group, h2, o2c);
        push_create_item(group, create_indexed(*e2), *e2);
    }
    push_create_item(group, create_indexed(arc), arc);
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Filleted.");
}

void GeometryEngine::apply_chamfer(Vec2 pick1, Vec2 pick2, double dist1, double dist2,
                                   double pick_radius, std::uint64_t group, bool trim, double angle) {
    const EntityHandle h1 = pick_nearest(pick1, pick_radius);
    const EntityHandle h2 = pick_nearest(pick2, pick_radius);
    if (h1.is_null() || h2.is_null()) {
        report("Chamfer: pick two edges.");
        return;
    }

    // Case 1: two adjacent segments of the same polyline -> bevel that corner.
    if (h1 == h2 && h1.kind == EntityKind::Polyline) {
        const PolylineData* pl = store_.polyline(h1);
        const std::span<const Vec2> v = store_.vertices_of(*pl);
        const int n = static_cast<int>(v.size());
        const int s1 = nearest_pl_segment(v, pl->closed, pick1);
        const int s2 = nearest_pl_segment(v, pl->closed, pick2);
        const int sv = shared_vertex(s1, s2, n, pl->closed);
        if (sv < 0) {
            report("Chamfer: pick two adjacent edges of the polyline.");
            return;
        }
        const int prevseg = (sv - 1 + n) % n; // segment joining prev vertex to sv
        double second = dist2;
        if (angle >= 0.0) {
            const std::size_t at = static_cast<std::size_t>(sv);
            const std::size_t m = v.size();
            const Vec2 to_prev = normalized(v[(at + m - 1) % m] - v[at]);
            const Vec2 to_next = normalized(v[(at + 1) % m] - v[at]);
            const bool first_is_prev = s1 == prevseg;
            if (!angle_method_d2(dist1, angle, first_is_prev ? to_prev : to_next, first_is_prev ? to_next : to_prev,
                                 second)) {
                report("Chamfer: the angle is too large for that corner.");
                return;
            }
        }
        double d_prev = second;
        double d_next = dist1;
        if (s1 == prevseg) {
            d_prev = dist1;
            d_next = second;
        }
        std::vector<Vec2> pts(v.begin(), v.end());
        const auto bspan = store_.bulges_of(*pl);
        std::vector<double> bulges(bspan.begin(), bspan.end());
        const std::size_t sv_at = static_cast<std::size_t>(sv);
        const std::size_t prev_at = static_cast<std::size_t>(prevseg);
        if ((bulges.size() > prev_at && std::abs(bulges[prev_at]) > 1e-12) ||
            (bulges.size() > sv_at && std::abs(bulges[sv_at]) > 1e-12)) {
            report("Chamfer: an arc segment cannot be chamfered."); // as AutoCAD says no
            return;
        }
        if (!polyline_ops::chamfer_corner(pts, bulges, pl->closed, sv, d_prev, d_next)) {
            report("Chamfer: distances too large for that corner.");
            return;
        }
        const bool closed = pl->closed;
        const EntityProps props = pl->props;
        const double cel = store_.celtscale(h1);
        const Command orig = capture_entity(h1);
        remove_indexed(h1);
        push_erase_item(group, h1, orig);
        inherit_polyline(orig);
        const Command np = AddPolylineCommand{std::move(pts), closed, 0, props, std::move(bulges), cel};
        push_create_item(group, create_indexed(np), np);
        redo_.clear();
        geom_dirty_ = true;
        report("Chamfered.");
        return;
    }

    // Case 2: two distinct lines.
    if (h1 == h2 || h1.kind != EntityKind::Line || h2.kind != EntityKind::Line) {
        report("Chamfer: pick two lines, or two adjacent edges of one polyline.");
        return;
    }
    const LineData l1 = *store_.line(h1);
    const LineData l2 = *store_.line(h2);
    Vec2 P{};
    if (!NativeKernel2D::line_line_intersection(l1.a, l1.b, l2.a, l2.b, P)) {
        report("Chamfer: the two lines are parallel.");
        return;
    }
    Vec2 u1{};
    Vec2 u2{};
    const Vec2 k1 = kept_endpoint(l1, P, pick1, u1);
    const Vec2 k2 = kept_endpoint(l2, P, pick2, u2);
    double second = dist2;
    if (angle >= 0.0 && !angle_method_d2(dist1, angle, u1, u2, second)) {
        report("Chamfer: the angle is too large for that corner.");
        return;
    }
    const Vec2 t1 = P + u1 * dist1;
    const Vec2 t2 = P + u2 * second;

    const bool bevelled = length_squared(t1 - t2) > 1e-12; // a clean corner has no connector
    if (!trim) {
        // No trim: the lines stay; only the bevel is added.
        if (!bevelled) {
            report("Chamfer: nothing to add with zero distances in No trim mode.");
            return;
        }
        const Command bevel = AddLineCommand{t1, t2, 0, joining_props(store_, h1, h2)};
        push_create_item(group, create_indexed(bevel), bevel);
        redo_.clear();
        geom_dirty_ = true;
        report("Chamfered.");
        return;
    }
    // The trimmed lines keep their own properties.
    const Command o1 = capture_entity(h1);
    const Command o2 = capture_entity(h2);
    remove_indexed(h1);
    push_erase_item(group, h1, o1);
    remove_indexed(h2);
    push_erase_item(group, h2, o2);
    const Command e1 = AddLineCommand{k1, t1, 0, l1.props, store_.celtscale(h1)};
    push_create_item(group, create_indexed(e1), e1);
    const Command e2 = AddLineCommand{k2, t2, 0, l2.props, store_.celtscale(h2)};
    push_create_item(group, create_indexed(e2), e2);
    if (bevelled) {
        const Command bevel = AddLineCommand{t1, t2, 0, joining_props(store_, h1, h2)};
        push_create_item(group, create_indexed(bevel), bevel);
    }
    redo_.clear();
    geom_dirty_ = true;
    report("Chamfered.");
}

namespace {
/// Applies `fn` to the EntityProps inside an Add* command (engaging the optional
/// if needed). No-op for non-Add commands.
// The draw order an Add* command carries, read or set (0: none yet, the store gives the next).
std::uint32_t cmd_order(const Command& c) {
    std::uint32_t out = 0;
    std::visit(
        [&](const auto& x) {
            if constexpr (requires { x.props->order; }) {
                out = x.props ? x.props->order : 0u;
            } else if constexpr (requires { x.props.order; }) {
                out = x.props.order;
            } else if constexpr (requires { x.text.props->order; }) {
                out = x.text.props ? x.text.props->order : 0u;
            }
        },
        c);
    return out;
}
void set_cmd_order(Command& c, std::uint32_t order) {
    std::visit(
        [&](auto& x) {
            if constexpr (requires { x.props->order; }) {
                if (x.props) {
                    x.props->order = order;
                }
            } else if constexpr (requires { x.props.order; }) {
                x.props.order = order;
            } else if constexpr (requires { x.text.props->order; }) {
                if (x.text.props) {
                    x.text.props->order = order;
                }
            }
        },
        c);
}
// A copy is a new object: drawn over the rest, not in its source's place in the draw order.
void as_new_object(Command& c) {
    set_cmd_order(c, 0);
}

void modify_cmd_props(Command& c, const std::function<void(EntityProps&)>& fn) {
    std::visit(
        [&](auto& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, AddPointCommand> ||
                          std::is_same_v<T, AddXlineCommand> ||
                          std::is_same_v<T, AddEllipseCommand> ||
                          std::is_same_v<T, AddSplineCommand> ||
                          std::is_same_v<T, AddLineCommand> ||
                          std::is_same_v<T, AddPolylineCommand> ||
                          std::is_same_v<T, AddCircleCommand> || std::is_same_v<T, AddArcCommand> ||
                          std::is_same_v<T, AddTextCommand> || std::is_same_v<T, AddDimensionCommand> ||
                          std::is_same_v<T, AddLeaderCommand> || std::is_same_v<T, AddMTextCommand> ||
                          std::is_same_v<T, AddMLeaderCommand> || std::is_same_v<T, AddViewportCommand> ||
                          std::is_same_v<T, AddInsertCommand> || std::is_same_v<T, AddMLineCommand>) {
                if (!x.props) {
                    x.props = EntityProps{};
                }
                fn(*x.props);
            } else if constexpr (std::is_same_v<T, AddAttDefCommand>) {
                if (!x.text.props) {
                    x.text.props = EntityProps{};
                }
                fn(*x.text.props);
            }
        },
        c);
}
} // namespace

void GeometryEngine::apply_props_change(const std::function<void(EntityProps&)>& modify,
                                        std::uint64_t group) {
    const std::vector<EntityHandle> sel = selection_;
    std::vector<EntityHandle> out;
    for (const EntityHandle h : sel) {
        if (!store_.is_valid(h)) {
            continue;
        }
        const Command original = capture_entity(h);
        Command modified = original; // carries the entity's exact props
        modify_cmd_props(modified, modify);
        remove_indexed(h);
        push_erase_item(group, h, original);
        const EntityHandle nh = create_indexed(modified);
        push_create_item(group, nh, modified);
        out.push_back(nh);
    }
    if (!out.empty()) {
        selection_ = out;
    }
    redo_.clear();
    geom_dirty_ = true;
}

void GeometryEngine::apply_set_property(PropertyId id, const PropertyValue& value,
                                       std::uint64_t group) {
    // The PR palette's single write path: change one property on every selected
    // entity it applies to, as one undo group (capture/erase/recreate -- the
    // apply_props_change pattern, so layer/other props/position are preserved).
    const std::vector<EntityHandle> sel = selection_;
    std::vector<EntityHandle> out;
    bool any = false;
    for (const EntityHandle h : sel) {
        if (!store_.is_valid(h)) {
            continue;
        }
        const Command original = capture_entity(h);
        if (!property_applies(id, h.kind)) {
            out.push_back(h); // unchanged, keep selected
            continue;
        }
        Command modified = original;
        if (auto* mt = std::get_if<AddMTextCommand>(&modified);
            mt != nullptr && id == PropertyId::MtAttach && value.choice >= 0 && value.choice < 9) {
            reattach_mtext(*mt, static_cast<std::uint8_t>(value.choice)); // justified inside its box
        } else {
            write_property(modified, id, value);
        }
        if (auto* hc = std::get_if<AddHatchCommand>(&modified);
            hc != nullptr && (id == PropertyId::HatchPattern || id == PropertyId::HatchScale || id == PropertyId::HatchAngle)) {
            hc->iso = store_.units().measurement == 1; // the pattern read again, as MEASUREMENT has it now
        }
        remove_indexed(h);
        push_erase_item(group, h, original);
        const EntityHandle nh = create_indexed(modified);
        push_create_item(group, nh, modified);
        out.push_back(nh);
        any = true;
    }
    if (any) {
        selection_ = out;
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
        report("Property changed.");
    }
}

void GeometryEngine::apply_match_pick_source(Vec2 point, double radius) {
    // Capture the source's property values once (snapshot as an Add*Command). The source
    // entity is never mutated; subsequent applies read from this snapshot.
    const EntityHandle h = pick_nearest(point, radius);
    if (h.is_null() || !store_.is_valid(h) || !selectable(h)) {
        match_source_.reset();
        report("MATCHPROP: no source object found.");
        return;
    }
    match_source_ = capture_entity(h);
    match_source_handle_ = h;
    report("MATCHPROP: source selected -- pick destination objects.");
}

void GeometryEngine::apply_match_source_from_selection() {
    // Noun-verb: MA was run with a selection active -> the first selected (selectable)
    // entity is the source. Reduce the selection to just it so the source is highlighted
    // while picking targets; no undo entry (this only records the source).
    EntityHandle src;
    for (const EntityHandle h : selection_) {
        if (store_.is_valid(h) && selectable(h)) {
            src = h;
            break;
        }
    }
    if (src.is_null()) {
        match_source_.reset();
        report("MATCHPROP: nothing selectable in the current selection.");
        return;
    }
    match_source_ = capture_entity(src);
    match_source_handle_ = src;
    selection_ = {src};
    report("MATCHPROP: source = selection -- pick destination objects.");
}

void GeometryEngine::apply_match_apply(Vec2 point, double radius, const MatchPropFilter& filter,
                                       std::uint64_t group) {
    if (!match_source_.has_value()) {
        report("MATCHPROP: select a source object first.");
        return;
    }
    const EntityHandle h = pick_nearest(point, radius);
    // Targets respect the same selectable() gate (off/frozen/locked layers excluded);
    // matching to the source itself is a no-op. Missing the geometry is silent (clean).
    if (h.is_null() || !store_.is_valid(h) || !selectable(h) || h == match_source_handle_) {
        return;
    }
    // ONE property-write path: registry copies the applicable properties into the captured
    // target command; then the standard capture/erase/recreate as one undo group (the same
    // pattern as apply_set_property). ByLayer/ByBlock travels as state, not resolved literal.
    const Command original = capture_entity(h);
    Command modified = original;
    const int applied = match_in_place(modified, filter);
    if (applied == 0) {
        return; // every category filtered off -> nothing to do, no undo entry
    }
    remove_indexed(h);
    push_erase_item(group, h, original);
    const EntityHandle nh = create_indexed(modified);
    push_create_item(group, nh, modified);
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Properties matched.");
}

void GeometryEngine::apply_entity_layer(std::uint16_t layer, std::uint64_t group) {
    apply_props_change([layer](EntityProps& p) { p.layer = layer; }, group);
    report("Moved selection to layer.");
}

void GeometryEngine::apply_entity_color(bool by_layer, Rgb color, std::uint64_t group) {
    apply_props_change(
        [by_layer, color](EntityProps& p) {
            p.set_color_by_layer(by_layer);
            if (!by_layer) {
                p.color = color;
            }
        },
        group);
    report(by_layer ? "Colour set to ByLayer." : "Colour override applied.");
}

bool GeometryEngine::straight_under_pick(Vec2 pick, double pick_radius, Vec2& a, Vec2& b) const {
    const EntityHandle h = pick_nearest(pick, pick_radius);
    if (h.is_null()) {
        return false;
    }
    if (const LineData* l = store_.line(h); l != nullptr) {
        a = l->a;
        b = l->b;
        return true;
    }
    if (const XlineData* x = store_.xline(h); x != nullptr) {
        a = x->base;
        b = x->base + x->dir;
        return true;
    }
    if (const PolylineData* pl = store_.polyline(h); pl != nullptr && pl->count >= 2) {
        const std::span<const Vec2> pts = store_.vertices_of(*pl);
        const std::size_t segs = pl->closed ? pts.size() : pts.size() - 1;
        std::size_t best = 0;
        double best_d2 = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < segs; ++i) {
            const Vec2 p0 = pts[i];
            const Vec2 p1 = pts[(i + 1) % pts.size()];
            const Vec2 d = p1 - p0;
            const double l2 = length_squared(d);
            const double t = l2 > 1e-24 ? std::clamp(dot(pick - p0, d) / l2, 0.0, 1.0) : 0.0;
            const double d2 = length_squared(p0 + d * t - pick);
            if (d2 < best_d2) {
                best_d2 = d2;
                best = i;
            }
        }
        a = pts[best];
        b = pts[(best + 1) % pts.size()];
        return length_squared(b - a) > 1e-24;
    }
    return false;
}

void GeometryEngine::apply_xline_offset(const XlineOffsetCommand& c) {
    Vec2 a;
    Vec2 b;
    if (!straight_under_pick(c.pick, c.pick_radius, a, b)) {
        report("Select a line object.");
        return;
    }
    const Vec2 dir = normalized(b - a);
    const Vec2 n{-dir.y, dir.x};
    Vec2 base;
    if (c.through) {
        base = c.side; // through the point itself
    } else {
        const double side = dot(c.side - a, n) >= 0.0 ? 1.0 : -1.0;
        base = a + n * (c.distance * side);
    }
    const Command add = AddXlineCommand{base, dir, false, c.group, EntityProps{store_.current_layer()}};
    const EntityHandle h = create_indexed(add);
    push_create_item(c.group, h, add);
    redo_.clear();
    geom_dirty_ = true;
}

void GeometryEngine::apply_xline_reference(const XlineReferenceCommand& c) {
    Vec2 a;
    Vec2 b;
    if (!straight_under_pick(c.ref_pick, c.pick_radius, a, b)) {
        report("Select a line object.");
        return;
    }
    const double ref = std::atan2(b.y - a.y, b.x - a.x) + c.angle;
    const Command add = AddXlineCommand{c.base, {std::cos(ref), std::sin(ref)}, false, c.group,
                                        EntityProps{store_.current_layer()}};
    const EntityHandle h = create_indexed(add);
    push_create_item(c.group, h, add);
    redo_.clear();
    geom_dirty_ = true;
}

void GeometryEngine::apply_offset(Vec2 pick, double radius, double distance, Vec2 side,
                                  std::uint64_t group) {
    OffsetPickCommand c;
    c.pick = pick;
    c.radius = radius;
    c.distance = distance;
    c.side = side;
    c.group = group;
    apply_offset_cmd(c);
}

bool GeometryEngine::offset_result(EntityHandle h, double distance, bool through, Vec2 side,
                                   int gap_type, bool to_current_layer, Command& out,
                                   std::string* why) const {
    const auto fail = [&](const char* message) {
        if (why != nullptr) {
            *why = message;
        }
        return false;
    };
    // [Through]: the distance is how far the through point is from the object, and the
    // point itself names the side.
    if (through) {
        Vec2 cp;
        if (!kernel_.closest_point(store_, h, side, cp)) {
            return fail("Offset: can't offset that entity.");
        }
        distance = length(side - cp);
        if (distance <= 1e-12) {
            return fail("Offset: the through point lies on the object.");
        }
    }
    if (!kernel_.offset(store_, h, distance, side, out, gap_type)) {
        switch (h.kind) {
        case EntityKind::Polyline:
            // A valid polyline only fails to offset when the distance collapses/folds it.
            return fail("Offset distance too large for this polyline.");
        case EntityKind::Circle:
        case EntityKind::Arc:
            // Circle/arc offset only fails when shrinking inward past radius 0.
            return fail("Offset distance too large (would collapse the curve).");
        case EntityKind::Ellipse:
        case EntityKind::Spline:
            return fail("Offset distance too large for this curve (the offset would cross itself).");
        default:
            return fail("Offset: can't offset that entity.");
        }
    }
    // The offset is the source's double: its layer, colour, linetype, lineweight and
    // linetype scale -- on the current layer instead with Layer = Current.
    if (const EntityProps* sp = store_.props(h)) {
        EntityProps src = *sp;
        if (to_current_layer) {
            src.layer = store_.current_layer();
        }
        modify_cmd_props(out, [src](EntityProps& p) { p = src; });
    }
    const double cts = store_.celtscale(h);
    std::visit(
        [cts](auto& x) {
            if constexpr (requires { x.celtscale; }) {
                x.celtscale = cts;
            }
        },
        out);
    return true;
}

void GeometryEngine::apply_offset_cmd(const OffsetPickCommand& c) {
    // [Multiple] offsets the newest offset again (AutoCAD steps outwards from it).
    EntityHandle h = (c.from_last && store_.is_valid(last_offset_)) ? last_offset_
                                                                     : pick_nearest(c.pick, c.radius);
    if (h.is_null()) {
        report("Offset: nothing under the pick.");
        return;
    }
    Command add;
    std::string why;
    if (!offset_result(h, c.distance, c.through, c.side, c.gap_type, c.to_current_layer, add, &why)) {
        report(why);
        return;
    }
    as_new_object(add);
    const EntityHandle nh = create_indexed(add);
    push_create_item(c.group, nh, add);
    if (c.erase_source) {
        const Command original = capture_entity(h);
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        if (sel_contains(h)) {
            prune_selection();
        }
    }
    last_offset_ = nh;
    redo_.clear();
    geom_dirty_ = true;
    report("Offset created.");
}

// PEDIT: every option is "capture the polyline, change the vertex list, re-create it"
// as one undo group, so undo, redo and the file see an ordinary polyline edit. A line
// or arc under the pick becomes a polyline first (AutoCAD's "turn it into one?").
void GeometryEngine::apply_spline_edit(const SplineEditCommand& c) {
    using Op = SplineEditCommand::Op;
    if (c.op == Op::Begin) {
        const EntityHandle h = pick_nearest(c.pick, c.radius);
        splinedit_ = h.kind == EntityKind::Spline ? h : EntityHandle::null();
        if (splinedit_.is_null()) {
            report("Select a spline.");
        }
        return;
    }
    if (c.op == Op::End || !store_.is_valid(splinedit_)) {
        splinedit_ = EntityHandle::null();
        return;
    }
    Command cmd = capture_entity(splinedit_);
    auto* sp = std::get_if<AddSplineCommand>(&cmd);
    if (sp == nullptr) {
        return;
    }
    std::vector<Vec2>& cp = sp->control_points;
    const auto nearest = [&](Vec2 p) {
        std::size_t best = 0;
        for (std::size_t i = 1; i < cp.size(); ++i) {
            if (length_squared(cp[i] - p) < length_squared(cp[best] - p)) {
                best = i;
            }
        }
        return best;
    };
    std::optional<Command> replacement;
    std::string what;
    if (c.op == Op::AddVertex || c.op == Op::DeleteVertex || c.op == Op::MoveVertex) {
        sp->fit = {}; // its control vertices edited: a spline by fit points no longer
    }
    switch (c.op) {
    case Op::AddVertex: {
        if (!sp->knots.empty()) {
            // A spline with knots of its own: a knot inserted where the curve passes nearest
            // the point -- one more control point, the curve as it was.
            const spline::Curve curve(cp, static_cast<int>(sp->degree), sp->knots);
            const double u = spline::param_near(curve, c.p1);
            if (curve.valid() && u > curve.lo() && u < curve.hi()) {
                std::vector<Vec2> pts(cp.begin(), cp.end());
                std::vector<double> knots = curve.knots;
                spline::insert_knot(pts, knots, curve.degree, u);
                cp = std::move(pts);
                sp->knots = std::move(knots);
                what = "Control point added.";
                break;
            }
        }
        // Into the leg of the control polygon nearest the point.
        std::size_t leg = 0;
        double best = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i + 1 < cp.size(); ++i) {
            const Vec2 d = cp[i + 1] - cp[i];
            const double l2 = std::max(length_squared(d), 1e-24);
            const double t = std::clamp(dot(c.p1 - cp[i], d) / l2, 0.0, 1.0);
            const double dist = length_squared(cp[i] + d * t - c.p1);
            if (dist < best) {
                best = dist;
                leg = i;
            }
        }
        cp.insert(cp.begin() + static_cast<std::ptrdiff_t>(leg + 1), c.p1);
        what = "Control point added.";
        break;
    }
    case Op::DeleteVertex:
        if (cp.size() <= sp->degree + 1) {
            report("A spline of degree " + std::to_string(sp->degree) + " keeps " + std::to_string(sp->degree + 1) +
                   " control points.");
            return;
        }
        {
            const std::size_t at = nearest(c.p1);
            if (!sp->knots.empty()) {
                const int deg = spline::effective_degree(static_cast<int>(cp.size()), static_cast<int>(sp->degree));
                sp->knots = spline::knots_without(sp->knots, deg, at);
            }
            cp.erase(cp.begin() + static_cast<std::ptrdiff_t>(at));
        }
        what = "Control point deleted.";
        break;
    case Op::MoveVertex:
        cp[nearest(c.p1)] = c.p2;
        what = "Control point moved.";
        break;
    case Op::Reverse:
        std::reverse(cp.begin(), cp.end());
        sp->knots = spline::reversed_knots(sp->knots);
        reverse_fit(sp->fit);
        what = "Spline reversed.";
        break;
    case Op::ToPolyline: {
        // `precision` segments a span of the control polygon, as a tessellation tolerance.
        Vec2 lo{std::numeric_limits<double>::max(), std::numeric_limits<double>::max()};
        Vec2 hi{-lo.x, -lo.y};
        for (const Vec2& p : cp) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
        }
        const double extent = std::max(length(hi - lo), 1e-9);
        const double spans = static_cast<double>(std::max<std::size_t>(cp.size() - 1, 1));
        const double tol = extent / (spans * std::clamp(c.precision, 1, 99) * 8.0);
        std::vector<Vec2> pts;
        kernel_.tessellate(store_, splinedit_, tol, pts);
        if (pts.size() < 2) {
            report("The spline could not be converted.");
            return;
        }
        replacement = AddPolylineCommand{pts, false, 0, sp->props};
        what = "Converted to a polyline.";
        break;
    }
    default:
        return;
    }
    const Command original = capture_entity(splinedit_);
    remove_indexed(splinedit_);
    push_erase_item(c.group, splinedit_, original);
    const Command made = replacement ? *replacement : cmd;
    const EntityHandle nh = create_indexed(made);
    push_create_item(c.group, nh, made);
    splinedit_ = replacement ? EntityHandle::null() : nh;
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(what);
}

void GeometryEngine::apply_pedit_vertex(const PeditCommand& c) {
    if (c.op == 11) {
        const EntityHandle h = pick_nearest(c.pick, c.pick_radius);
        if (h.is_null() || h.kind != EntityKind::Polyline) {
            report("PEDIT: the vertex editor works on a polyline.");
            pv_handle_ = EntityHandle::null();
            return;
        }
        pv_handle_ = h;
        pv_index_ = 0;
        pv_mark_.reset();
        geom_dirty_ = true;
        return;
    }
    if (c.op == 17 || !store_.is_valid(pv_handle_) || pv_handle_.kind != EntityKind::Polyline) {
        pv_handle_ = EntityHandle::null();
        pv_mark_.reset();
        geom_dirty_ = true;
        return;
    }
    const PolylineData* pl = store_.polyline(pv_handle_);
    // A fitted polyline is edited by the vertices placed (its frame), and fitted again.
    const std::span<const Vec2> placed = store_.frame_of(*pl);
    const bool fitted = !placed.empty();
    const std::uint8_t fit_kind = fitted ? pl->fit : std::uint8_t{0};
    const int fit_segs = fitted ? polyline_ops::fit_segments(pl->count, placed.size(), pl->closed) : 8;
    const double uniform_w = store_.widths_of(*pl).empty() ? 0.0 : store_.widths_of(*pl).front();
    std::vector<Vec2> v = fitted ? std::vector<Vec2>(placed.begin(), placed.end())
                                 : std::vector<Vec2>(store_.vertices_of(*pl).begin(), store_.vertices_of(*pl).end());
    const std::size_t n = v.size();
    std::vector<double> b(n, 0.0);
    if (const auto bs = store_.bulges_of(*pl); !bs.empty() && !fitted) {
        std::copy(bs.begin(), bs.begin() + static_cast<std::ptrdiff_t>(std::min(bs.size(), n)), b.begin());
    }
    std::vector<double> w = fitted ? std::vector<double>(2 * n, uniform_w)
                                   : std::vector<double>(store_.widths_of(*pl).begin(), store_.widths_of(*pl).end());
    w.resize(2 * n, 0.0);
    std::vector<double> tangents(store_.tangents_of(*pl).begin(), store_.tangents_of(*pl).end());
    if (!tangents.empty()) {
        tangents.resize(n, std::numeric_limits<double>::quiet_NaN());
    }
    bool refit_after = fitted; // the pieces fitted again (a width of a segment of the fit's own: not)
    const bool closed = pl->closed;
    if (n == 0) {
        return;
    }
    pv_index_ = std::min(pv_index_, n - 1);
    switch (c.op) {
    case 12:
        pv_index_ = pv_index_ + 1 < n ? pv_index_ + 1 : (closed ? 0 : pv_index_);
        geom_dirty_ = true;
        return;
    case 13:
        pv_index_ = pv_index_ > 0 ? pv_index_ - 1 : (closed ? n - 1 : 0);
        geom_dirty_ = true;
        return;
    case 14:
        pv_mark_ = pv_index_;
        return;
    case 21:
        pv_mark_.reset();
        return;
    default:
        break;
    }
    // The edits: the polyline made again, the session on the new one.
    std::vector<std::vector<Vec2>> pieces_v;
    std::vector<std::vector<double>> pieces_b;
    std::vector<std::vector<double>> pieces_w;
    bool piece_closed = closed;
    std::size_t next_index = pv_index_;
    const std::size_t i = pv_index_;
    switch (c.op) {
    case 23: { // Tangent: a direction for the current vertex, which a Fit then takes
        const double angle = c.p1.y != 0.0 ? std::atan2(c.p2.y - v[i].y, c.p2.x - v[i].x) : c.p1.x;
        tangents.resize(n, std::numeric_limits<double>::quiet_NaN());
        tangents[i] = angle; // a Fit already made follows it at once
        report("Tangent set.");
        break;
    }
    case 18: { // Insert after the current vertex
        if (!tangents.empty()) {
            tangents.insert(tangents.begin() + static_cast<std::ptrdiff_t>(i + 1), std::numeric_limits<double>::quiet_NaN());
        }
        v.insert(v.begin() + static_cast<std::ptrdiff_t>(i + 1), c.p1);
        b[i] = 0.0;
        b.insert(b.begin() + static_cast<std::ptrdiff_t>(i + 1), 0.0);
        const double w1 = w[2 * i + 1];
        const double wm = (w[2 * i] + w1) * 0.5;
        w[2 * i + 1] = wm;
        w.insert(w.begin() + static_cast<std::ptrdiff_t>(2 * (i + 1)), {wm, w1});
        next_index = i + 1;
        report("Vertex inserted.");
        break;
    }
    case 19:
        v[i] = c.p1;
        report("Vertex moved.");
        break;
    case 20:
        if (!(c.p2.x >= 0.0) || !(c.p2.y >= 0.0)) {
            report("PEDIT: a width cannot be negative.");
            return;
        }
        if (fitted) { // a segment of the fit's own: the fit is dropped, the drawn polyline kept
            v.assign(store_.vertices_of(*pl).begin(), store_.vertices_of(*pl).end());
            b.assign(v.size(), 0.0);
            if (const auto bs = store_.bulges_of(*pl); bs.size() == v.size()) {
                b.assign(bs.begin(), bs.end());
            }
            w.assign(store_.widths_of(*pl).begin(), store_.widths_of(*pl).end());
            w.resize(2 * v.size(), uniform_w);
            tangents.clear();
            refit_after = false;
            report("PEDIT: the width is set on the polyline as drawn; it is no longer fitted.");
            break;
        }
        w[2 * i] = c.p2.x;
        w[2 * i + 1] = c.p2.y;
        report("Segment width set.");
        break;
    case 15:
    case 16: {
        if (!pv_mark_) {
            report("PEDIT: no vertex is marked.");
            return;
        }
        std::size_t a = std::min(*pv_mark_, i);
        std::size_t z = std::max(*pv_mark_, i);
        if (c.op == 16) { // Straighten: the run from a to z becomes one straight segment
            if (z - a < 1) {
                report("PEDIT: mark another vertex to straighten to.");
                return;
            }
            v.erase(v.begin() + static_cast<std::ptrdiff_t>(a + 1), v.begin() + static_cast<std::ptrdiff_t>(z));
            b.erase(b.begin() + static_cast<std::ptrdiff_t>(a + 1), b.begin() + static_cast<std::ptrdiff_t>(z));
            if (tangents.size() >= z) {
                tangents.erase(tangents.begin() + static_cast<std::ptrdiff_t>(a + 1),
                               tangents.begin() + static_cast<std::ptrdiff_t>(z));
            }
            b[a] = 0.0;
            w.erase(w.begin() + static_cast<std::ptrdiff_t>(2 * (a + 1)), w.begin() + static_cast<std::ptrdiff_t>(2 * z));
            next_index = a;
            report("Straightened.");
            break;
        }
        // Break: what lies between the two vertices goes (at one vertex: split there).
        if (closed) {
            // Open from z round to a.
            std::vector<Vec2> ov;
            std::vector<double> ob;
            std::vector<double> ow;
            for (std::size_t k = 0; k < n; ++k) {
                const std::size_t at = (z + k) % n;
                ov.push_back(v[at]);
                ob.push_back(b[at]);
                ow.insert(ow.end(), {w[2 * at], w[2 * at + 1]});
                if (at == a && k > 0) {
                    break;
                }
            }
            if (a == z) {
                ov.push_back(v[a]); // round to itself: open at that vertex
                ob.push_back(0.0);
                ow.insert(ow.end(), {0.0, 0.0});
            }
            ob.back() = 0.0;
            pieces_v.push_back(std::move(ov));
            pieces_b.push_back(std::move(ob));
            pieces_w.push_back(std::move(ow));
            piece_closed = false;
        } else {
            if (a == 0 && z == n - 1) {
                report("PEDIT: breaking between the two ends would leave nothing.");
                return;
            }
            if (a > 0 || a == z) {
                pieces_v.emplace_back(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(a + 1));
                pieces_b.emplace_back(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(a + 1));
                pieces_w.emplace_back(w.begin(), w.begin() + static_cast<std::ptrdiff_t>(2 * (a + 1)));
                pieces_b.back().back() = 0.0;
            }
            if (z < n - 1 || a == z) {
                pieces_v.emplace_back(v.begin() + static_cast<std::ptrdiff_t>(z), v.end());
                pieces_b.emplace_back(b.begin() + static_cast<std::ptrdiff_t>(z), b.end());
                pieces_w.emplace_back(w.begin() + static_cast<std::ptrdiff_t>(2 * z), w.end());
            }
        }
        next_index = 0;
        report("Broken.");
        break;
    }
    default:
        report("PEDIT: unknown vertex option.");
        return;
    }
    if (pieces_v.empty()) {
        pieces_v.push_back(std::move(v));
        pieces_b.push_back(std::move(b));
        pieces_w.push_back(std::move(w));
    }
    const PolylineData keep = *pl;
    const double cts = store_.celtscale(pv_handle_);
    const Command original = capture_entity(pv_handle_);
    remove_indexed(pv_handle_);
    push_erase_item(c.group, pv_handle_, original);
    EntityHandle first;
    for (std::size_t k = 0; k < pieces_v.size(); ++k) {
        if (pieces_v[k].size() < 2) {
            continue;
        }
        bool any_bulge = false;
        for (const double bb : pieces_b[k]) {
            any_bulge = any_bulge || std::abs(bb) > 1e-12;
        }
        std::vector<Vec2> draw_v = pieces_v[k];
        std::vector<double> draw_b = any_bulge ? pieces_b[k] : std::vector<double>{};
        std::vector<double> draw_w = pline::has_width(pieces_w[k]) ? pieces_w[k] : std::vector<double>{};
        std::uint8_t piece_fit = 0;
        std::vector<Vec2> piece_frame;
        // One piece keeps the tangents (the vertices placed are the same ones).
        const std::vector<double> piece_tangents = pieces_v.size() == 1 ? tangents : std::vector<double>{};
        if (refit_after) {
            std::vector<double> fw(2 * pieces_v[k].size(), uniform_w);
            if (polyline_ops::refit(fit_kind, pieces_v[k], piece_closed, piece_tangents, fit_segs, draw_v, draw_b, fw)) {
                piece_fit = fit_kind;
                piece_frame = pieces_v[k];
                draw_w = pline::has_width(fw) ? fw : std::vector<double>{};
            } else {
                draw_v = pieces_v[k];
                draw_b.clear();
            }
        }
        const Command made = AddPolylineCommand{draw_v,
                                                piece_closed,
                                                0,
                                                keep.props,
                                                draw_b,
                                                cts,
                                                draw_w,
                                                keep.elevation,
                                                keep.thickness,
                                                keep.ltype_gen,
                                                piece_fit,
                                                piece_frame,
                                                piece_tangents};
        const EntityHandle nh = create_indexed(made);
        push_create_item(c.group, nh, made);
        if (first.is_null()) {
            first = nh;
        }
    }
    pv_handle_ = first;
    pv_index_ = next_index;
    pv_mark_.reset();
    selection_ = first.is_null() ? std::vector<EntityHandle>{} : std::vector<EntityHandle>{first};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
}

void GeometryEngine::apply_pedit(const PeditCommand& c) {
    if (((c.op >= 11 && c.op <= 21) || c.op == 23) && !c.selection) {
        apply_pedit_vertex(c);
        return;
    }
    if (!c.selection) {
        const EntityHandle h = pick_nearest(c.pick, c.pick_radius);
        if (h.is_null()) {
            report("PEDIT: nothing under the pick.");
            return;
        }
        const EntityHandle nh = pedit_one(h, c, false);
        if (!nh.is_null()) {
            selection_ = {nh};
        }
        return;
    }
    // Multiple: each selected polyline, line and arc; the rest stay as they are.
    const std::vector<EntityHandle> sel = selection_;
    std::vector<EntityHandle> out;
    std::size_t changed = 0;
    for (const EntityHandle h : sel) {
        if (!store_.is_valid(h)) {
            continue;
        }
        const bool fits = h.kind == EntityKind::Polyline || h.kind == EntityKind::Line || h.kind == EntityKind::Arc;
        const EntityHandle nh = fits ? pedit_one(h, c, true) : EntityHandle::null();
        out.push_back(nh.is_null() ? h : nh);
        changed += nh.is_null() ? 0U : 1U;
    }
    selection_ = out;
    report(changed == 0 ? std::string("PEDIT: no polylines, lines or arcs it applies to are selected.")
                        : std::to_string(changed) + (changed == 1 ? " object changed." : " objects changed."));
}

EntityHandle GeometryEngine::pedit_one(EntityHandle h, const PeditCommand& c, bool quiet) {
    const auto say = [&](const std::string& m) {
        if (!quiet) {
            report(m);
        }
    };
    std::vector<Vec2> v;
    std::vector<double> b;
    std::vector<double> w; // two per vertex, zeros for a plain polyline
    double elevation = 0.0;
    bool ltype_gen = true;
    double thickness = 0.0;
    bool closed = false;
    EntityProps props{};
    double cts = 1.0;
    bool converted = false;
    std::uint8_t fit = 0;        // PolylineData::fit
    std::vector<Vec2> frame;     // a fitted polyline's vertices placed
    std::vector<double> tangents; // PEDIT Edit vertex Tangent, per vertex placed
    if (h.kind == EntityKind::Polyline) {
        const PolylineData* pl = store_.polyline(h);
        const auto vs = store_.vertices_of(*pl);
        const auto bs = store_.bulges_of(*pl);
        const auto ws = store_.widths_of(*pl);
        const auto fr = store_.frame_of(*pl);
        const auto tg = store_.tangents_of(*pl);
        frame.assign(fr.begin(), fr.end());
        fit = frame.empty() ? std::uint8_t{0} : pl->fit;
        tangents.assign(tg.begin(), tg.end());
        v.assign(vs.begin(), vs.end());
        b.assign(v.size(), 0.0);
        if (!bs.empty()) {
            b.assign(bs.begin(), bs.end());
        }
        w.assign(ws.begin(), ws.end());
        ltype_gen = pl->ltype_gen;
        elevation = pl->elevation;
        thickness = pl->thickness;
        closed = pl->closed;
        props = pl->props;
        cts = store_.celtscale(h);
    } else if (h.kind == EntityKind::Line) {
        const LineData* l = store_.line(h);
        v = {l->a, l->b};
        b = {0.0, 0.0};
        props = l->props;
        cts = store_.celtscale(h);
        converted = true;
    } else if (h.kind == EntityKind::Arc) {
        const ArcData* a = store_.arc(h);
        double sweep = a->end_angle - a->start_angle;
        while (sweep <= 0.0) {
            sweep += kTwoPi;
        }
        v = {{a->center.x + a->radius * std::cos(a->start_angle),
              a->center.y + a->radius * std::sin(a->start_angle)},
             {a->center.x + a->radius * std::cos(a->end_angle),
              a->center.y + a->radius * std::sin(a->end_angle)}};
        b = {std::tan(sweep / 4.0), 0.0};
        props = a->props;
        cts = store_.celtscale(h);
        converted = true;
    } else {
        say("PEDIT: select a polyline (or a line or arc to convert).");
        return EntityHandle::null();
    }
    // A fitted polyline: Close, Open, Reverse and the vertex edits work on the vertices placed
    // (its frame), and it is fitted again after them, in as many pieces as before.
    const bool fitted = fit != 0 && !frame.empty();
    const int fit_segs = fitted ? polyline_ops::fit_segments(v.size(), frame.size(), closed) : 8;
    const double uniform_w = w.empty() ? 0.0 : w.front();
    const bool on_frame = fitted && (c.op <= 2 || (c.op >= 5 && c.op <= 7));
    if (on_frame) {
        v = frame;
        b.assign(v.size(), 0.0);
        w.assign(2 * v.size(), uniform_w);
    }
    const std::size_t n = v.size();
    w.resize(2 * n, 0.0);
    if (!tangents.empty()) {
        tangents.resize(fitted ? frame.size() : n, std::numeric_limits<double>::quiet_NaN());
    }
    std::optional<Command> replacement;
    std::string what;
    const auto nearest_vertex = [&](Vec2 p) {
        std::size_t best = 0;
        double bd = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < n; ++i) {
            const double d = length_squared(v[i] - p);
            if (d < bd) {
                bd = d;
                best = i;
            }
        }
        return best;
    };
    switch (c.op) {
    case 0: // Close
        if (n < 3) {
            say("PEDIT: a polyline needs three vertices to close.");
            return EntityHandle::null();
        }
        closed = true;
        what = "Closed.";
        break;
    case 1: // Open
        closed = false;
        what = "Opened.";
        break;
    case 2: { // Reverse: vertices backwards; each segment's bulge flips sign
        std::vector<Vec2> rv(v.rbegin(), v.rend());
        std::vector<double> rb(n, 0.0);
        std::vector<double> rw(2 * n, 0.0);
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t src = (n + n - 2 - i) % n; // old segment now traversed backwards
            if (closed || i + 1 < n) {
                rb[i] = -b[src];
                rw[2 * i] = w[2 * src + 1]; // and its taper runs the other way
                rw[2 * i + 1] = w[2 * src];
            }
        }
        v = std::move(rv);
        b = std::move(rb);
        w = std::move(rw);
        std::reverse(tangents.begin(), tangents.end()); // each the other way round
        for (double& a : tangents) {
            a = std::isnan(a) ? a : a + kPi;
        }
        what = "Reversed.";
        break;
    }
    case 3: // Decurve: a fitted polyline back to the vertices placed, the arcs straightened
        if (fitted) {
            v = frame;
            b.assign(v.size(), 0.0);
            w.assign(2 * v.size(), uniform_w);
            fit = 0;
            frame.clear();
        } else {
            std::fill(b.begin(), b.end(), 0.0);
        }
        what = "Decurved.";
        break;
    case 4: { // Spline: a spline-fit polyline on the vertices placed (SPLINETYPE, SPLINESEGS)
        std::vector<Vec2> base = fitted ? frame : v;
        const std::uint8_t kind = c.p1.x == 5.0 ? std::uint8_t{5} : std::uint8_t{6};
        const int segs = c.p1.y >= 1.0 ? static_cast<int>(c.p1.y) : 8;
        std::vector<Vec2> nv;
        std::vector<double> nb;
        std::vector<double> nw(2 * base.size(), uniform_w);
        if (!polyline_ops::refit(kind, base, closed, tangents, segs, nv, nb, nw)) {
            say("PEDIT: not enough vertices for a spline.");
            return EntityHandle::null();
        }
        fit = kind;
        frame = std::move(base);
        v = std::move(nv);
        b = std::move(nb);
        w = nw.empty() ? std::vector<double>(2 * v.size(), 0.0) : std::move(nw);
        what = "Spline fit.";
        break;
    }
    case 25: { // SPLINE Object: a spline in its place (a spline-fit one's frame its control points)
        AddSplineCommand sp;
        sp.props = props;
        if (fitted && (fit == 5 || fit == 6) && !closed) {
            // The same curve exactly: the frame is the B-spline's control polygon.
            sp.control_points = frame;
            sp.degree = fit == 5 ? 2 : 3;
        } else {
            std::vector<Vec2> through = v;
            if (closed && n >= 2) {
                through.push_back(v.front());
            }
            if (through.size() < 2) {
                say("PEDIT: not enough vertices for a spline.");
                return EntityHandle::null();
            }
            sp.control_points = spline::fit_or_fallback(through, 3, spline::FitParam::Chord);
            sp.degree = 3;
        }
        replacement = sp;
        what = "Converted to a spline.";
        break;
    }
    case 5: { // Insert a vertex at p1, into the nearest segment
        double q = 0.0;
        double dist = 0.0;
        polyline_param(v, b, closed, c.p1, q, dist);
        const auto seg = static_cast<std::size_t>(std::floor(q + 1e-12));
        const std::size_t at = std::min(seg + 1, n);
        v.insert(v.begin() + static_cast<std::ptrdiff_t>(at), c.p1);
        b.insert(b.begin() + static_cast<std::ptrdiff_t>(at), 0.0);
        if (!tangents.empty()) {
            tangents.insert(tangents.begin() + static_cast<std::ptrdiff_t>(std::min(at, tangents.size())),
                            std::numeric_limits<double>::quiet_NaN());
        }
        if (seg < b.size()) {
            b[seg] = 0.0; // the split segment becomes straight on both sides
        }
        if (seg < n) {
            const double w1 = w[2 * seg + 1];
            const double wm = (w[2 * seg] + w1) * 0.5;
            w[2 * seg + 1] = wm;
            w.insert(w.begin() + static_cast<std::ptrdiff_t>(2 * at), {wm, w1});
        } else {
            w.insert(w.end(), {0.0, 0.0});
        }
        what = "Vertex inserted.";
        break;
    }
    case 6: { // Delete the vertex nearest p1
        if ((closed && n <= 3) || (!closed && n <= 2)) {
            say("PEDIT: cannot delete -- too few vertices would remain.");
            return EntityHandle::null();
        }
        const std::size_t i = nearest_vertex(c.p1);
        v.erase(v.begin() + static_cast<std::ptrdiff_t>(i));
        b.erase(b.begin() + static_cast<std::ptrdiff_t>(i));
        if (i < tangents.size()) {
            tangents.erase(tangents.begin() + static_cast<std::ptrdiff_t>(i));
        }
        if (i > 0 && i - 1 < b.size()) {
            b[i - 1] = 0.0; // the segment bridging the gap is straight
        }
        {
            const double w1 = w[2 * i + 1];
            w.erase(w.begin() + static_cast<std::ptrdiff_t>(2 * i),
                    w.begin() + static_cast<std::ptrdiff_t>(2 * i) + 2);
            if (i > 0) {
                w[2 * (i - 1) + 1] = w1;
            }
        }
        what = "Vertex deleted.";
        break;
    }
    case 7: { // Move the vertex nearest p1 to p2
        const std::size_t i = nearest_vertex(c.p1);
        v[i] = c.p2;
        what = "Vertex moved.";
        break;
    }
    case 8: { // Width: one width for every segment
        if (!(c.p1.x >= 0.0)) {
            say("PEDIT: the width cannot be negative.");
            return EntityHandle::null();
        }
        std::fill(w.begin(), w.end(), c.p1.x);
        what = "Width set to " + fmt_len(c.p1.x) + ".";
        break;
    }
    case 9: { // the widths of the segment leaving the vertex nearest p1
        if (!(c.p2.x >= 0.0) || !(c.p2.y >= 0.0)) {
            say("PEDIT: a width cannot be negative.");
            return EntityHandle::null();
        }
        const std::size_t i = nearest_vertex(c.p1);
        w[2 * i] = c.p2.x;
        w[2 * i + 1] = c.p2.y;
        if (fitted) { // a segment of the fit's own: the polyline is no longer fitted
            fit = 0;
            frame.clear();
            tangents.clear();
        }
        what = "Segment width set.";
        break;
    }
    case 22: // Ltype gen: p1.x 1 on, 0 off
        ltype_gen = c.p1.x != 0.0;
        what = ltype_gen ? "Linetype generation on." : "Linetype generation off.";
        break;
    case 24: // Yes to "turn it into one?": the line or arc becomes a polyline, nothing more
        if (!converted) {
            return h.kind == EntityKind::Polyline ? h : EntityHandle::null();
        }
        break;
    case 10: { // Fit: arcs through the vertices placed, smooth at each (two per segment)
        std::vector<Vec2> base = fitted ? frame : v;
        std::vector<Vec2> nv;
        std::vector<double> nb;
        std::vector<double> nw = fitted ? std::vector<double>(2 * base.size(), uniform_w) : w;
        if (fitted) {
            if (!polyline_ops::refit(1, base, closed, tangents, 0, nv, nb, nw)) {
                say("PEDIT: Fit needs three vertices.");
                return EntityHandle::null();
            }
        } else {
            nv = base;
            nb = b;
            if (!polyline_ops::fit_arcs(nv, nb, nw, closed, tangents)) {
                say("PEDIT: Fit needs three vertices.");
                return EntityHandle::null();
            }
        }
        fit = 1;
        frame = std::move(base);
        v = std::move(nv);
        b = std::move(nb);
        w = nw.empty() ? std::vector<double>(2 * v.size(), 0.0) : std::move(nw);
        what = "Fit.";
        break;
    }
    default:
        say("PEDIT: unknown option.");
        return EntityHandle::null();
    }
    if (on_frame && !replacement) {
        frame = v;
        std::vector<double> fw(2 * frame.size(), uniform_w);
        if (!polyline_ops::refit(fit, frame, closed, tangents, fit_segs, v, b, fw)) {
            fit = 0; // too few vertices left to fit: the vertices placed, straight
            frame.clear();
            b.assign(v.size(), 0.0);
        }
        w = fw.empty() ? std::vector<double>(2 * v.size(), 0.0) : fw;
        w.resize(2 * v.size(), uniform_w);
    }
    if (!replacement) {
        bool any_bulge = false;
        for (const double bb : b) {
            any_bulge = any_bulge || std::abs(bb) > 1e-12;
        }
        replacement = AddPolylineCommand{v,
                                         closed,
                                         0,
                                         props,
                                         any_bulge ? b : std::vector<double>{},
                                         cts,
                                         pline::has_width(w) ? w : std::vector<double>{},
                                         elevation,
                                         thickness,
                                         ltype_gen,
                                         frame.empty() ? std::uint8_t{0} : fit,
                                         frame,
                                         tangents};
    }
    const Command original = capture_entity(h);
    remove_indexed(h);
    push_erase_item(c.group, h, original);
    const EntityHandle nh = create_indexed(*replacement);
    push_create_item(c.group, nh, *replacement);
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    say(converted ? (what.empty() ? std::string("Converted to a polyline.") : "Converted to a polyline. " + what) : what);
    return nh;
}

namespace {
/// A Crossing window walked clockwise from its first corner, closed: AutoCAD resolves an
/// ambiguous crossing trim by following the window that way to the first object met.
std::vector<Vec2> clockwise_window(Vec2 first, Vec2 opposite) {
    std::vector<Vec2> w{first, Vec2{first.x, opposite.y}, opposite, Vec2{opposite.x, first.y}, first};
    double area2 = 0.0;
    for (std::size_t i = 0; i + 1 < w.size(); ++i) {
        area2 += w[i].x * w[i + 1].y - w[i + 1].x * w[i].y;
    }
    if (area2 > 0.0) { // counter-clockwise: walk it the other way
        std::swap(w[1], w[3]);
    }
    return w;
}
} // namespace


void GeometryEngine::xline_crossings(EntityHandle h, std::vector<Vec2>& out) const {
    const auto& xl = store_.xlines();
    std::vector<Vec2> poly;
    const auto chain_of = [&](EntityHandle e, std::vector<Vec2>& pts) {
        pts.clear();
        kernel_.tessellate(store_, e, kDefaultTessTolerance, pts);
        if (e.kind == EntityKind::Polyline && store_.polyline(e)->closed && pts.size() > 2) {
            pts.push_back(pts.front());
        }
    };
    if (h.kind == EntityKind::Xline) {
        const XlineData* me = store_.xline(h);
        // Everything it crosses: other construction lines and rays exactly, the rest along
        // their tessellation.
        for (std::uint32_t i = 0; i < xl.slot_count(); ++i) {
            if (!xl.alive(i)) {
                continue;
            }
            const EntityHandle o{i, xl.generations()[i], EntityKind::Xline};
            if (o == h || !is_trim_edge(o)) {
                continue;
            }
            const XlineData* x = store_.xline(o);
            Vec2 p{};
            if (NativeKernel2D::line_line_intersection(me->base, me->base + me->dir, x->base, x->base + x->dir, p) &&
                (!me->ray || dot(p - me->base, me->dir) >= -1e-9) && (!x->ray || dot(p - x->base, x->dir) >= -1e-9)) {
                out.push_back(p);
            }
        }
        for (const EntityHandle c : all_live()) {
            if (c.kind == EntityKind::Xline || !is_trim_edge(c) || !selectable(c)) {
                continue;
            }
            chain_of(c, poly);
            line_cross_poly(me->base, me->dir, me->ray, poly, out);
        }
        return;
    }
    chain_of(h, poly);
    for (std::uint32_t i = 0; i < xl.slot_count(); ++i) {
        if (!xl.alive(i)) {
            continue;
        }
        const EntityHandle o{i, xl.generations()[i], EntityKind::Xline};
        if (!is_trim_edge(o) || !selectable(o)) {
            continue;
        }
        const XlineData* x = store_.xline(o);
        line_cross_poly(x->base, x->dir, x->ray, poly, out);
    }
}

namespace {
/// Where the segment a0-a1 crosses the circle (centre, r): the line's crossings that lie
/// on the segment.
void seg_circle(Vec2 a0, Vec2 a1, Vec2 centre, double r, std::vector<Vec2>& out) {
    Vec2 p0{};
    Vec2 p1{};
    const int n = NativeKernel2D::line_circle_intersection(a0, a1, centre, r, p0, p1);
    const Vec2 d = a1 - a0;
    const double len2 = std::max(length_squared(d), 1e-18);
    const auto on = [&](Vec2 p) {
        const double u = dot(p - a0, d) / len2;
        return u >= -1e-9 && u <= 1.0 + 1e-9;
    };
    if (n >= 1 && on(p0)) {
        out.push_back(p0);
    }
    if (n == 2 && on(p1)) {
        out.push_back(p1);
    }
}

/// Where the segments a0-a1 and b0-b1 cross.
bool seg_seg(Vec2 a0, Vec2 a1, Vec2 b0, Vec2 b1, Vec2& out) {
    const Vec2 d = a1 - a0;
    const Vec2 e = b1 - b0;
    const double den = d.x * e.y - d.y * e.x;
    if (std::abs(den) < 1e-18) {
        return false;
    }
    const Vec2 w = b0 - a0;
    const double t = (w.x * e.y - w.y * e.x) / den;
    const double u = (w.x * d.y - w.y * d.x) / den;
    if (t < -1e-9 || t > 1.0 + 1e-9 || u < -1e-9 || u > 1.0 + 1e-9) {
        return false;
    }
    out = a0 + d * t;
    return true;
}
} // namespace

void GeometryEngine::circle_boundary_hits(EntityHandle self, Vec2 centre, double r, std::vector<Vec2>& out) const {
    std::vector<EntityHandle> cand;
    if (trim_edge_extend_) {
        cand = trim_edge_list(); // Edge=Extend: an edge from anywhere may reach it
    } else {
        grid_.query(Vec2{centre.x - r, centre.y - r}, Vec2{centre.x + r, centre.y + r}, cand);
    }
    std::vector<Vec2> poly;
    for (const EntityHandle c : cand) {
        if (c == self || !is_trim_edge(c) || c.kind == EntityKind::Xline) {
            continue;
        }
        if (c.kind == EntityKind::Line) {
            const LineData* m = store_.line(c);
            if (trim_edge_extend_) {
                Vec2 p0{};
                Vec2 p1{};
                const int n = NativeKernel2D::line_circle_intersection(m->a, m->b, centre, r, p0, p1);
                if (n >= 1) {
                    out.push_back(p0);
                }
                if (n == 2) {
                    out.push_back(p1);
                }
            } else {
                seg_circle(m->a, m->b, centre, r, out); // on the boundary line itself
            }
            continue;
        }
        if (c.kind == EntityKind::Arc && trim_edge_extend_) {
            const ArcData* ba = store_.arc(c); // Edge=Extend: the boundary arc's whole circle
            Vec2 p0{};
            Vec2 p1{};
            const int n = circle_circle_intersection(centre, r, ba->center, ba->radius, p0, p1);
            if (n >= 1) {
                out.push_back(p0);
            }
            if (n == 2) {
                out.push_back(p1);
            }
            continue;
        }
        // Circles, arcs, ellipses, splines, polylines: along their tessellation (the same
        // guarantee the kernel's own curve-curve fallback gives).
        poly.clear();
        kernel_.tessellate(store_, c, std::max(tess_tolerance_, 1e-6), poly);
        if (c.kind == EntityKind::Polyline && store_.polyline(c)->closed && poly.size() > 2) {
            poly.push_back(poly.front());
        }
        for (std::size_t i = 1; i < poly.size(); ++i) {
            seg_circle(poly[i - 1], poly[i], centre, r, out);
        }
    }
    // Construction lines and rays.
    const auto& xl = store_.xlines();
    for (std::uint32_t i = 0; i < xl.slot_count(); ++i) {
        if (!xl.alive(i)) {
            continue;
        }
        const EntityHandle o{i, xl.generations()[i], EntityKind::Xline};
        if (o == self || !is_trim_edge(o) || !selectable(o)) {
            continue;
        }
        const XlineData* x = store_.xline(o);
        Vec2 p0{};
        Vec2 p1{};
        const int n = NativeKernel2D::line_circle_intersection(x->base, x->base + x->dir, centre, r, p0, p1);
        for (int k = 0; k < n; ++k) {
            const Vec2 p = k == 0 ? p0 : p1;
            if (!x->ray || dot(p - x->base, x->dir) >= -1e-9) {
                out.push_back(p);
            }
        }
    }
}

void GeometryEngine::ellipse_boundary_hits(EntityHandle self, const EllipseData& whole, std::vector<Vec2>& out) const {
    std::vector<Vec2> ring;
    ellipse::tessellate(whole, std::max(tess_tolerance_, 1e-6) * 0.25, ring);
    Vec2 lo;
    Vec2 hi;
    ellipse::bounds(whole, lo, hi);
    std::vector<EntityHandle> cand;
    if (trim_edge_extend_) {
        cand = trim_edge_list();
    } else {
        grid_.query(lo, hi, cand);
    }
    std::vector<Vec2> poly;
    Vec2 p{};
    for (const EntityHandle c : cand) {
        if (c == self || !is_trim_edge(c) || c.kind == EntityKind::Xline) {
            continue;
        }
        poly.clear();
        if (trim_edge_extend_ && c.kind == EntityKind::Line) {
            // Edge=Extend: the boundary line runs on both ways, as for circles and arcs.
            const LineData* m = store_.line(c);
            if (distance(m->a, m->b) > 1e-12) {
                line_cross_poly(m->a, m->b - m->a, false, ring, out);
            }
            continue;
        }
        if (trim_edge_extend_ && c.kind == EntityKind::Arc) {
            // ... and a boundary arc counts as its whole circle.
            const ArcData* ba = store_.arc(c);
            const double tol = std::max(tess_tolerance_, 1e-6) * 0.25;
            const double step = 2.0 * std::acos(std::clamp(1.0 - tol / std::max(ba->radius, 1e-12), -1.0, 1.0));
            const int n = std::clamp(static_cast<int>(std::ceil(kTwoPi / std::max(step, 1e-6))), 32, 4096);
            for (int k = 0; k <= n; ++k) {
                const double a = kTwoPi * k / n;
                poly.push_back(ba->center + Vec2{std::cos(a), std::sin(a)} * ba->radius);
            }
        } else {
            kernel_.tessellate(store_, c, std::max(tess_tolerance_, 1e-6), poly);
        }
        if (c.kind == EntityKind::Polyline && store_.polyline(c)->closed && poly.size() > 2) {
            poly.push_back(poly.front());
        }
        for (std::size_t i = 1; i < poly.size(); ++i) {
            for (std::size_t j = 1; j < ring.size(); ++j) {
                if (seg_seg(poly[i - 1], poly[i], ring[j - 1], ring[j], p)) {
                    out.push_back(p);
                }
            }
        }
    }
    const auto& xl = store_.xlines();
    for (std::uint32_t i = 0; i < xl.slot_count(); ++i) {
        if (!xl.alive(i)) {
            continue;
        }
        const EntityHandle o{i, xl.generations()[i], EntityKind::Xline};
        if (o == self || !is_trim_edge(o) || !selectable(o)) {
            continue;
        }
        const XlineData* x = store_.xline(o);
        line_cross_poly(x->base, x->dir, x->ray, ring, out);
    }
}

bool GeometryEngine::is_trim_edge(EntityHandle c) const {
    return !trim_edges_set_ || std::find(trim_edges_.begin(), trim_edges_.end(), c) != trim_edges_.end();
}

std::vector<EntityHandle> GeometryEngine::trim_edge_list() const {
    if (!trim_edges_set_) {
        return all_live();
    }
    std::vector<EntityHandle> out;
    for (const EntityHandle e : trim_edges_) {
        if (store_.is_valid(e)) {
            out.push_back(e);
        }
    }
    return out;
}

void GeometryEngine::note_trim_pieces(EntityHandle original, const std::vector<EntityHandle>& made) {
    if (trim_edges_set_ && std::find(trim_edges_.begin(), trim_edges_.end(), original) != trim_edges_.end()) {
        // The pieces keep the role; the original's handle stays for undo to remap.
        trim_edges_.insert(trim_edges_.end(), made.begin(), made.end());
    }
}

void GeometryEngine::implied_crossings(EntityHandle h, std::vector<Vec2>& out) const {
    // The target alone in a scratch store, beside one stand-in for each extended edge: a
    // line long enough to cross the whole target, or the arc's full circle.
    Vec2 lo;
    Vec2 hi;
    if (!entity_aabb(store_, h, lo, hi)) {
        return;
    }
    const Vec2 mid = (lo + hi) * 0.5;
    const double reach = length(hi - lo) + 1.0;
    std::vector<Vec2> hits;
    for (const EntityHandle e : trim_edge_list()) {
        if (e == h || (e.kind != EntityKind::Line && e.kind != EntityKind::Arc)) {
            continue;
        }
        Command stand_in;
        if (e.kind == EntityKind::Line) {
            const LineData* l = store_.line(e);
            const Vec2 d = l->b - l->a;
            const double len2 = length_squared(d);
            if (!(len2 > 1e-18)) {
                continue;
            }
            const Vec2 u = d * (1.0 / std::sqrt(len2));
            const Vec2 foot = l->a + u * dot(mid - l->a, u); // nearest the target on the line
            const double half = reach + length(mid - foot);
            stand_in = AddLineCommand{foot - u * half, foot + u * half, 0};
        } else {
            const ArcData* arc = store_.arc(e);
            stand_in = AddCircleCommand{arc->center, arc->radius, 0};
        }
        GeometryStore scratch;
        const EntityHandle t = add_command_to_store(scratch, musacad::core::capture_entity(store_, h), EntityProps{});
        const EntityHandle s = add_command_to_store(scratch, stand_in, EntityProps{});
        hits.clear();
        kernel_.intersect(scratch, t, s, hits);
        out.insert(out.end(), hits.begin(), hits.end());
    }
}

void GeometryEngine::apply_layer_tool(const LayerToolCommand& c) {
    using Op = LayerToolCommand::Op;
    layer_tool_changed_ = true; // unless it says otherwise below
    const auto quoted = [this](std::uint16_t i) { return "\"" + store_.layers()[i].name + "\""; };
    const auto put = [this](std::uint16_t i, const Layer& l) {
        store_.set_layer(i, l);
        geom_dirty_ = true;
        prune_selection();
    };
    // The layer of the object at the pick: any object drawn, a locked one too (LAYULK).
    const auto picked_layer = [&]() -> std::optional<std::uint16_t> {
        std::vector<EntityHandle> cand;
        grid_.query({c.pick.x - c.radius, c.pick.y - c.radius}, {c.pick.x + c.radius, c.pick.y + c.radius}, cand);
        double best = c.radius * c.radius;
        std::optional<std::uint16_t> layer;
        Vec2 cp;
        for (const EntityHandle h : cand) {
            const EntityProps* p = store_.props(h);
            const Layer* l = p != nullptr ? store_.layer(p->layer) : nullptr;
            if (l == nullptr || !l->on || l->frozen || p->hidden() || p->space() != store_.active_space()) {
                continue;
            }
            if (kernel_.closest_point(store_, h, c.pick, cp) && length_squared(cp - c.pick) <= best) {
                best = length_squared(cp - c.pick);
                layer = p->layer;
            }
        }
        if (!layer) {
            layer_tool_changed_ = false;
            report("No object found.");
        }
        return layer;
    };
    const std::uint16_t current = store_.current_layer();
    switch (c.op) {
    case Op::Off: {
        const auto i = picked_layer();
        if (!i) {
            return;
        }
        Layer l = store_.layers()[*i];
        layer_tool_undo_.push_back({*i, l, c.group});
        l.on = false;
        put(*i, l);
        report("Layer " + quoted(*i) + (*i == current ? " (the current layer)" : "") + " has been turned off.");
        return;
    }
    case Op::Freeze: {
        const auto i = picked_layer();
        if (!i) {
            return;
        }
        if (*i == current) {
            layer_tool_changed_ = false;
            report("Cannot freeze layer " + quoted(*i) + ". It is the current layer.");
            return;
        }
        Layer l = store_.layers()[*i];
        layer_tool_undo_.push_back({*i, l, c.group});
        l.frozen = true;
        put(*i, l);
        report("Layer " + quoted(*i) + " has been frozen.");
        return;
    }
    case Op::Lock:
    case Op::Unlock: {
        const auto i = picked_layer();
        if (!i) {
            return;
        }
        Layer l = store_.layers()[*i];
        l.locked = c.op == Op::Lock;
        put(*i, l);
        report("Layer " + quoted(*i) + (c.op == Op::Lock ? " has been locked." : " has been unlocked."));
        return;
    }
    case Op::MakeCurrent: {
        const auto i = picked_layer();
        if (!i) {
            return;
        }
        store_.set_current_layer(*i);
        geom_dirty_ = true;
        report(store_.layers()[*i].name + " is now the current layer.");
        return;
    }
    case Op::ToCurrent: {
        std::size_t n = 0;
        for (const EntityHandle h : selection_) {
            n += store_.is_valid(h) ? 1U : 0U;
        }
        if (n == 0) {
            layer_tool_changed_ = false;
            report("Nothing selected.");
            return;
        }
        apply_entity_layer(current, c.group);
        report(std::to_string(n) + (n == 1 ? " object" : " objects") + " changed to layer " + quoted(current) +
               " (the current layer).");
        return;
    }
    case Op::Isolate: {
        std::vector<std::uint16_t> keep;
        for (const EntityHandle h : selection_) {
            if (const EntityProps* p = store_.is_valid(h) ? store_.props(h) : nullptr;
                p != nullptr && std::find(keep.begin(), keep.end(), p->layer) == keep.end()) {
                keep.push_back(p->layer);
            }
        }
        if (keep.empty()) {
            layer_tool_changed_ = false;
            report("Nothing selected.");
            return;
        }
        // Every other layer off; the current layer moves to an isolated one if need be.
        if (std::find(keep.begin(), keep.end(), current) == keep.end()) {
            store_.set_current_layer(keep.front());
        }
        layiso_off_.clear();
        const std::size_t count = store_.layers().size();
        for (std::size_t k = 0; k < count; ++k) {
            const auto i = static_cast<std::uint16_t>(k);
            if (std::find(keep.begin(), keep.end(), i) == keep.end() && store_.layers()[i].on) {
                Layer l = store_.layers()[i];
                l.on = false;
                store_.set_layer(i, l);
                layiso_off_.push_back(i);
            }
        }
        selection_.clear();
        geom_dirty_ = true;
        report(keep.size() == 1 ? "Layer " + quoted(keep.front()) + " has been isolated."
                                : std::to_string(keep.size()) + " layers have been isolated.");
        return;
    }
    case Op::Unisolate: {
        if (layiso_off_.empty()) {
            layer_tool_changed_ = false;
            report("No layers were isolated by LAYISO.");
            return;
        }
        for (const std::uint16_t i : layiso_off_) {
            if (i < store_.layers().size()) {
                Layer l = store_.layers()[i];
                l.on = true;
                store_.set_layer(i, l);
            }
        }
        layiso_off_.clear();
        geom_dirty_ = true;
        report("Layers isolated by LAYISO have been restored.");
        return;
    }
    case Op::AllOn:
    case Op::AllThaw: {
        const std::size_t count = store_.layers().size();
        for (std::size_t k = 0; k < count; ++k) {
            const auto i = static_cast<std::uint16_t>(k);
            Layer l = store_.layers()[i];
            if (c.op == Op::AllOn) {
                l.on = true;
            } else {
                l.frozen = false;
            }
            store_.set_layer(i, l);
        }
        geom_dirty_ = true;
        report(c.op == Op::AllOn ? "All layers have been turned on." : "All layers have been thawed.");
        return;
    }
    case Op::Match: {
        std::size_t n = 0;
        for (const EntityHandle h : selection_) {
            n += store_.is_valid(h) ? 1U : 0U;
        }
        if (n == 0) {
            layer_tool_changed_ = false;
            report("Nothing selected.");
            return;
        }
        const auto i = picked_layer();
        if (!i) {
            return;
        }
        apply_entity_layer(*i, c.group);
        report(std::to_string(n) + (n == 1 ? " object" : " objects") + " changed to layer " + quoted(*i) + ".");
        return;
    }
    case Op::UndoLast: {
        // Only what this run of the command did: an earlier run's steps stay as they are.
        if (layer_tool_undo_.empty() || layer_tool_undo_.back().group != c.group) {
            layer_tool_changed_ = false;
            report("Nothing to undo.");
            return;
        }
        const std::uint16_t i = layer_tool_undo_.back().index;
        const Layer before = layer_tool_undo_.back().before;
        layer_tool_undo_.pop_back();
        if (i < store_.layers().size()) {
            Layer l = store_.layers()[i];
            l.on = before.on;
            l.frozen = before.frozen;
            put(i, l);
            report("Layer " + quoted(i) + " is back as it was.");
        }
        return;
    }
    }
}

void GeometryEngine::apply_trim_path(const TrimPathCommand& c) {
    if (c.path.size() < 2) {
        return;
    }
    // A Crossing window is walked as a closed path clockwise from its first corner.
    const std::vector<Vec2> path = c.window ? clockwise_window(c.path[0], c.path[1]) : c.path;
    // Every crossing of the path with a line, arc, circle or polyline, in order along it.
    Vec2 lo = path.front();
    Vec2 hi = path.front();
    for (const Vec2& p : path) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    std::vector<EntityHandle> cand;
    grid_.query(lo, hi, cand); // deduplicated
    struct Hit {
        double along;
        Vec2 at;
        EntityHandle of;
    };
    std::vector<Hit> hits;
    std::vector<Vec2> tess;
    double total = 0.0;
    for (std::size_t i = 1; i < path.size(); ++i) {
        total += length(path[i] - path[i - 1]);
    }
    for (const EntityHandle h : cand) {
        if (!store_.is_valid(h) || !selectable(h) ||
            (h.kind != EntityKind::Line && h.kind != EntityKind::Arc && h.kind != EntityKind::Circle &&
             h.kind != EntityKind::Polyline && h.kind != EntityKind::Ellipse)) {
            continue;
        }
        tess.clear();
        kernel_.tessellate(store_, h, kDefaultTessTolerance, tess);
        if (h.kind == EntityKind::Polyline && store_.polyline(h)->closed && tess.size() > 2 &&
            distance(tess.front(), tess.back()) > 1e-12) {
            tess.push_back(tess.front());
        }
        const std::size_t before = hits.size();
        double along = 0.0;
        for (std::size_t i = 1; i < path.size(); ++i) {
            const Vec2 p0 = path[i - 1];
            const Vec2 d = path[i] - p0;
            const double len = length(d);
            for (std::size_t j = 1; j < tess.size(); ++j) {
                const Vec2 q0 = tess[j - 1];
                const Vec2 e = tess[j] - q0;
                const double den = d.x * e.y - d.y * e.x;
                if (std::abs(den) < 1e-18) {
                    continue; // parallel
                }
                const Vec2 w = q0 - p0;
                const double t = (w.x * e.y - w.y * e.x) / den;
                const double u = (w.x * d.y - w.y * d.x) / den;
                if (t >= 0.0 && t <= 1.0 && u >= 0.0 && u <= 1.0) {
                    hits.push_back(Hit{along + t * len, p0 + d * t, h});
                }
            }
            along += len;
        }
        if (c.window && hits.size() == before && tess.size() >= 2) {
            // Wholly inside the window (it does not cross the edge): taken at its middle,
            // after everything the walk meets.
            Vec2 blo;
            Vec2 bhi;
            if (entity_aabb(store_, h, blo, bhi) && blo.x >= lo.x && blo.y >= lo.y && bhi.x <= hi.x &&
                bhi.y <= hi.y) {
                double run = 0.0;
                for (std::size_t j = 1; j < tess.size(); ++j) {
                    run += length(tess[j] - tess[j - 1]);
                }
                double half = run * 0.5;
                Vec2 at = tess.front();
                for (std::size_t j = 1; j < tess.size(); ++j) {
                    const double seg = length(tess[j] - tess[j - 1]);
                    if (seg >= half && seg > 0.0) {
                        at = tess[j - 1] + (tess[j] - tess[j - 1]) * (half / seg);
                        break;
                    }
                    half -= seg;
                }
                hits.push_back(Hit{total + 1.0, at, h});
            }
        }
    }
    // Construction lines and rays (not in the spatial index): where the path crosses them.
    {
        const auto& xl = store_.xlines();
        for (std::uint32_t i = 0; i < xl.slot_count(); ++i) {
            if (!xl.alive(i)) {
                continue;
            }
            const EntityHandle o{i, xl.generations()[i], EntityKind::Xline};
            if (!selectable(o)) {
                continue;
            }
            const XlineData* x = store_.xline(o);
            double along = 0.0;
            std::vector<Vec2> at;
            for (std::size_t k = 1; k < path.size(); ++k) {
                at.clear();
                line_cross_poly(x->base, x->dir, x->ray, {path[k - 1], path[k]}, at);
                for (const Vec2& p : at) {
                    hits.push_back(Hit{along + distance(path[k - 1], p), p, o});
                }
                along += distance(path[k - 1], path[k]);
            }
        }
    }
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.along < b.along; });
    // Each crossing is a pick there, on what is there NOW (an earlier one may have cut it):
    // a pick radius the size of the tessellation's error, so a neighbour is never taken.
    const double r = std::max(kDefaultTessTolerance * 4.0, 1e-9);
    int done = 0;
    int deleted = 0;
    Vec2 last{std::numeric_limits<double>::max(), 0.0};
    std::vector<EntityHandle> taken; // a window takes each object once
    for (const Hit& hit : hits) {
        if (distance(hit.at, last) < 1e-9) {
            continue;
        }
        if (c.window && std::find(taken.begin(), taken.end(), hit.of) != taken.end()) {
            continue;
        }
        last = hit.at;
        const EntityHandle target = pick_nearest(hit.at, r);
        if (target.is_null()) {
            continue; // already cut away by an earlier crossing
        }
        taken.push_back(hit.of);
        if (c.extend) {
            apply_extend(hit.at, r, c.group);
            done += status_ == "Extended." ? 1 : 0;
            continue;
        }
        apply_trim(hit.at, r, c.group);
        if (trim_outcome_ == TrimOutcome::Trimmed) {
            ++done;
        } else if (c.quick && (trim_outcome_ == TrimOutcome::NoEdge || trim_outcome_ == TrimOutcome::Whole) &&
                   store_.is_valid(target)) {
            const Command original = capture_entity(target);
            remove_indexed(target);
            push_erase_item(c.group, target, original);
            std::erase(selection_, target);
            ++deleted;
        }
    }
    redo_.clear();
    geom_dirty_ = true;
    if (deleted > 0) {
        dirty_ = true;
    }
    const char* what = c.window ? "window" : "path";
    if (c.extend) {
        report(done > 0 ? std::string("Extended ") + std::to_string(done) + (done == 1 ? " object." : " objects.")
                        : std::string("Extend: nothing along the ") + what + " reaches a boundary.");
    } else if (done + deleted == 0) {
        report(std::string("Trim: the ") + what + " crosses nothing to trim.");
    } else {
        report("Trimmed " + std::to_string(done) + (done == 1 ? " object" : " objects") +
               (deleted > 0 ? ", deleted " + std::to_string(deleted) + " with nothing to trim them to." : "."));
    }
}

bool GeometryEngine::plan_trim(Vec2 pick, double radius, TrimPlan& out) const {
    out = TrimPlan{};
    const auto fail = [&out](TrimOutcome o, std::string m) {
        out.outcome = o;
        out.message = std::move(m);
        return false;
    };
    const EntityHandle h = pick_nearest(pick, radius);
    if (h.is_null()) {
        return fail(TrimOutcome::None, "Trim: nothing under the pick.");
    }
    out.h = h;
    if (h.kind != EntityKind::Line && h.kind != EntityKind::Arc && h.kind != EntityKind::Circle &&
        h.kind != EntityKind::Polyline && h.kind != EntityKind::Ellipse && h.kind != EntityKind::Xline &&
        h.kind != EntityKind::Spline) {
        return fail(TrimOutcome::None, "Trim: only lines, arcs, circles, ellipses, splines, polylines, construction lines and rays can be trimmed.");
    }

    // Every crossing with a nearby entity, whatever both kinds are. The kernel already
    // resolves line-vs-curve exactly and falls back to tessellation for curve-vs-curve,
    // so the cutting side has never been the limitation -- only the trimmed side was.
    std::vector<Vec2> crossings;
    std::vector<Vec2> hits;
    Vec2 lo_box;
    Vec2 hi_box;
    if (h.kind != EntityKind::Xline && entity_aabb(store_, h, lo_box, hi_box)) {
        std::vector<EntityHandle> cand;
        grid_.query(lo_box, hi_box, cand);
        for (const EntityHandle c : cand) {
            if (c == h || !is_trim_edge(c)) {
                continue;
            }
            hits.clear();
            kernel_.intersect(store_, h, c, hits);
            crossings.insert(crossings.end(), hits.begin(), hits.end());
        }
    }
    xline_crossings(h, crossings); // construction lines and rays, which have no box
    if (trim_edge_extend_) {
        implied_crossings(h, crossings);
    }
    if (crossings.empty()) {
        return fail(TrimOutcome::NoEdge, "Trim: no crossing edge found.");
    }

    // The surviving pieces, built per kind; the shared tail commits them as one group.
    std::vector<Command>& pieces = out.pieces;
    // The part that goes, sampled along a parameter (for the preview).
    const auto sample = [&out](auto&& at, double t0, double t1) {
        const int n = 48;
        for (int k = 0; k <= n; ++k) {
            out.removed.push_back(at(t0 + (t1 - t0) * static_cast<double>(k) / n));
        }
    };

    if (h.kind == EntityKind::Line) {
        const LineData* l = store_.line(h);
        const Vec2 a = l->a;
        const Vec2 b = l->b;
        const Vec2 ab = b - a;
        const double len2 = length_squared(ab);
        if (len2 <= 0.0) {
            return fail(TrimOutcome::None, "");
        }
        const EntityProps props = l->props;
        const double cts = store_.celtscale(h);
        std::vector<double> ts;
        for (const Vec2& p : crossings) {
            const double t = dot(p - a, ab) / len2;
            if (t > 1e-6 && t < 1.0 - 1e-6) {
                ts.push_back(t);
            }
        }
        if (ts.empty()) {
            return fail(TrimOutcome::NoEdge, "Trim: no crossing edge found.");
        }
        std::sort(ts.begin(), ts.end());
        const double tp = std::clamp(dot(pick - a, ab) / len2, 0.0, 1.0);
        double lo_t = 0.0;
        double hi_t = 1.0;
        for (const double t : ts) {
            if (t <= tp) {
                lo_t = t;
            }
            if (t >= tp) {
                hi_t = t;
                break;
            }
        }
        // The pieces are the SAME object, shortened, so they keep its properties. Read
        // them BEFORE the store pointer is invalidated, and pass them explicitly --
        // leaving props empty stamps the CURRENT layer, silently moving the line off its own.
        if (lo_t > 1e-6) {
            pieces.push_back(AddLineCommand{a, a + ab * lo_t, 0, props, cts});
        }
        if (hi_t < 1.0 - 1e-6) {
            pieces.push_back(AddLineCommand{a + ab * hi_t, b, 0, props, cts});
        }
        out.removed = {a + ab * lo_t, a + ab * hi_t};
    } else if (h.kind == EntityKind::Arc) {
        const ArcData* arc = store_.arc(h);
        const Vec2 centre = arc->center;
        const double r = arc->radius;
        const double start = arc->start_angle;
        const EntityProps props = arc->props;
        const double cts = store_.celtscale(h);
        double total = arc->end_angle - start;
        while (total <= 0.0) {
            total += kTwoPi;
        }
        // Sweep from the arc's own start, so a crossing is one number and the surviving
        // pieces are just the two ends of that sweep -- the same shape as the line case.
        const auto sweep_of = [&](Vec2 p) {
            double sw = std::atan2(p.y - centre.y, p.x - centre.x) - start;
            while (sw < 0.0) {
                sw += kTwoPi;
            }
            return sw;
        };
        std::vector<double> ss;
        for (const Vec2& p : crossings) {
            const double sw = sweep_of(p);
            if (sw > 1e-6 && sw < total - 1e-6) {
                ss.push_back(sw);
            }
        }
        if (ss.empty()) {
            return fail(TrimOutcome::NoEdge, "Trim: no crossing edge found.");
        }
        std::sort(ss.begin(), ss.end());
        const double sp = std::clamp(sweep_of(pick), 0.0, total);
        double lo_s = 0.0;
        double hi_s = total;
        for (const double sw : ss) {
            if (sw <= sp) {
                lo_s = sw;
            }
            if (sw >= sp) {
                hi_s = sw;
                break;
            }
        }
        if (lo_s > 1e-6) {
            pieces.push_back(AddArcCommand{centre, r, start, start + lo_s, 0, props, cts});
        }
        if (hi_s < total - 1e-6) {
            pieces.push_back(AddArcCommand{centre, r, start + hi_s, start + total, 0, props, cts});
        }
        sample([&](double ang) { return Vec2{centre.x + r * std::cos(ang), centre.y + r * std::sin(ang)}; },
               start + lo_s, start + hi_s);
    } else if (h.kind == EntityKind::Polyline) {
        // The polyline in its own parameter space: segment index + fraction along it
        // (by sweep on a bulged segment). Crossings and the pick become numbers on one
        // axis, and the surviving pieces are sub-ranges -- the same shape as the line
        // case -- re-bulged exactly where a cut lands inside an arc segment.
        const PolylineData* pl = store_.polyline(h);
        const std::span<const Vec2> vs = store_.vertices_of(*pl);
        const std::span<const double> bs = store_.bulges_of(*pl);
        const std::vector<Vec2> v(vs.begin(), vs.end());
        std::vector<double> b(v.size(), 0.0);
        if (!bs.empty()) {
            b.assign(bs.begin(), bs.end());
        }
        const bool closed = pl->closed;
        const EntityProps props = pl->props;
        const double cts = store_.celtscale(h);
        const std::size_t n = v.size();
        if (n < 2) {
            return fail(TrimOutcome::None, "");
        }
        const double m = static_cast<double>(closed ? n : n - 1);
        std::vector<double> qs;
        for (const Vec2& p : crossings) {
            double q = 0.0;
            double dist = 0.0;
            polyline_param(v, b, closed, p, q, dist);
            if (dist > 0.05) {
                continue; // a crossing reported off the curve (tessellation slack)
            }
            if (!closed && (q < 1e-6 || q > m - 1e-6)) {
                continue; // an open polyline's own ends are not cuts
            }
            qs.push_back(q);
        }
        std::sort(qs.begin(), qs.end());
        qs.erase(std::unique(qs.begin(), qs.end(),
                             [](double x, double y) { return std::abs(x - y) < 1e-9; }),
                 qs.end());
        if (qs.empty()) {
            return fail(TrimOutcome::NoEdge, "Trim: no crossing edge found.");
        }
        double qp = 0.0;
        double dp = 0.0;
        polyline_param(v, b, closed, pick, qp, dp);
        std::vector<Vec2> pts;
        std::vector<double> bulges;
        if (!closed) {
            double lo = 0.0;
            double hi = m;
            for (const double q : qs) {
                if (q <= qp) {
                    lo = q;
                }
                if (q >= qp) {
                    hi = q;
                    break;
                }
            }
            if (lo > 1e-6) {
                polyline_sub(v, b, 0.0, lo, pts, bulges);
                pieces.push_back(AddPolylineCommand{pts, false, 0, props, bulges, cts});
            }
            if (hi < m - 1e-6) {
                polyline_sub(v, b, hi, m, pts, bulges);
                pieces.push_back(AddPolylineCommand{pts, false, 0, props, bulges, cts});
            }
            polyline_sub(v, b, lo, hi, pts, bulges);
            chain_points(pts, bulges, out.removed);
        } else {
            // Closed: the crossings bracket the removed span going round, and what is
            // kept is the rest -- one OPEN polyline (the circle rule, on a polyline).
            if (qs.size() < 2) {
                return fail(TrimOutcome::None, "Trim: a closed polyline needs two crossing edges to trim between.");
            }
            double from = qs.back();
            double to = qs.front() + m;
            for (std::size_t i = 0; i < qs.size(); ++i) {
                const double lo_q = qs[i];
                const double hi_q = (i + 1 < qs.size()) ? qs[i + 1] : qs.front() + m;
                const double p_adj = (qp >= lo_q) ? qp : qp + m;
                if (p_adj >= lo_q && p_adj <= hi_q) {
                    from = lo_q;
                    to = hi_q;
                    break;
                }
            }
            polyline_sub(v, b, to, from + m, pts, bulges);
            if (pts.size() >= 2) {
                pieces.push_back(AddPolylineCommand{pts, false, 0, props, bulges, cts});
            }
            polyline_sub(v, b, from, to, pts, bulges);
            chain_points(pts, bulges, out.removed);
        }
    } else if (h.kind == EntityKind::Ellipse) {
        // The ellipse in its own parameter, measured from its start: the same shape as the
        // arc case, and as the circle case when it is whole.
        const EllipseData e = *store_.ellipse(h);
        const EntityProps props = e.props;
        const bool full = ellipse::is_full(e);
        const double total = ellipse::sweep_of(e);
        const auto along = [&](Vec2 p) {
            double d = std::fmod(ellipse::param_of(e, p) - e.start, kTwoPi);
            if (d < 0.0) {
                d += kTwoPi;
            }
            return d;
        };
        std::vector<double> ss;
        for (const Vec2& p : crossings) {
            const double d = along(p);
            if (full || (d > 1e-6 && d < total - 1e-6)) {
                ss.push_back(d);
            }
        }
        std::sort(ss.begin(), ss.end());
        ss.erase(std::unique(ss.begin(), ss.end(), [](double x, double y) { return std::abs(x - y) < 1e-9; }), ss.end());
        if (ss.empty()) {
            return fail(TrimOutcome::NoEdge, "Trim: no crossing edge found.");
        }
        if (full && ss.size() < 2) { // as a circle: crossed once, there is nothing to cut out
            return fail(TrimOutcome::None, "Trim: an ellipse needs two crossing edges to trim between.");
        }
        const double sp = along(pick);
        if (full) {
            // The two crossings either side of the pick, going round; one elliptical arc stays.
            double from = ss.back();
            double to = ss.front() + kTwoPi;
            for (std::size_t i = 0; i + 1 < ss.size(); ++i) {
                if (sp >= ss[i] && sp <= ss[i + 1]) {
                    from = ss[i];
                    to = ss[i + 1];
                }
            }
            pieces.push_back(AddEllipseCommand{e.center, e.major, e.ratio, e.start + to, e.start + from + kTwoPi, 0, props});
            sample([&](double t) { return ellipse::point_at(e, t); }, e.start + from, e.start + to);
        } else {
            const double spc = std::clamp(sp, 0.0, total);
            double lo_s = 0.0;
            double hi_s = total;
            for (const double d : ss) {
                if (d <= spc) {
                    lo_s = d;
                }
                if (d >= spc) {
                    hi_s = d;
                    break;
                }
            }
            if (lo_s > 1e-6) {
                pieces.push_back(AddEllipseCommand{e.center, e.major, e.ratio, e.start, e.start + lo_s, 0, props});
            }
            if (hi_s < total - 1e-6) {
                pieces.push_back(AddEllipseCommand{e.center, e.major, e.ratio, e.start + hi_s, e.start + total, 0, props});
            }
            sample([&](double t) { return ellipse::point_at(e, t); }, e.start + lo_s, e.start + hi_s);
        }
    } else if (h.kind == EntityKind::Xline) {
        // A construction line runs both ways, a ray one way from its base. What goes is
        // the stretch between the crossings either side of the pick; a construction line
        // leaves two rays, a ray a line (to its base) and a ray.
        const XlineData x = *store_.xline(h);
        const EntityProps props = x.props;
        std::vector<double> ts;
        for (const Vec2& p : crossings) {
            const double t = dot(p - x.base, x.dir);
            if (!x.ray || t > 1e-6) {
                ts.push_back(t);
            }
        }
        if (ts.empty()) {
            return fail(TrimOutcome::NoEdge, "Trim: no crossing edge found.");
        }
        std::sort(ts.begin(), ts.end());
        const double tp = x.ray ? std::max(dot(pick - x.base, x.dir), 0.0) : dot(pick - x.base, x.dir);
        std::optional<double> lo_t;
        std::optional<double> hi_t;
        for (const double t : ts) {
            if (t <= tp) {
                lo_t = t;
            }
            if (t >= tp && !hi_t) {
                hi_t = t;
            }
        }
        if (lo_t) {
            const Vec2 at = x.base + x.dir * *lo_t;
            if (x.ray) {
                pieces.push_back(AddLineCommand{x.base, at, 0, props});
            } else {
                pieces.push_back(AddXlineCommand{at, x.dir * -1.0, true, 0, props});
            }
        }
        if (hi_t) {
            pieces.push_back(AddXlineCommand{x.base + x.dir * *hi_t, x.dir, true, 0, props});
        }
        const double far = 1e6; // a construction line's endless side, for the preview
        out.removed = {x.base + x.dir * lo_t.value_or(x.ray ? 0.0 : -far), x.base + x.dir * hi_t.value_or(far)};
    } else if (h.kind == EntityKind::Spline) {
        // Along the spline's own parameter. What stays is the same curve over its part,
        // cut where the edges cross it (knots inserted there, so nothing moves): each piece
        // a spline with knots of its own.
        const SplineData* sd = store_.spline(h);
        const std::span<const Vec2> cps = store_.control_points_of(*sd);
        const spline::Curve curve(cps, static_cast<int>(sd->degree), store_.knots_of(*sd));
        if (!curve.valid()) {
            return fail(TrimOutcome::None, "");
        }
        const EntityProps props = sd->props;
        const auto deg = static_cast<std::uint32_t>(curve.degree);
        const double u0 = curve.lo();
        const double u1 = curve.hi();
        const double eps = 1e-9 * (u1 - u0);
        const bool loop = distance(cps.front(), cps.back()) < 1e-9;
        // A crossing is found on the chords of the curves; it is made exact against the edge
        // through it -- a line, ray or construction line, a circle or an arc -- by bisecting
        // on which side of that edge the spline is. Another kind of edge keeps the chord's.
        const double step = (u1 - u0) / static_cast<double>(std::max<std::size_t>((cps.size() - 1) * 16, 2));
        const auto exact = [&](double u, Vec2 p) {
            const double reach = std::max(distance(curve.at(u - step), curve.at(u + step)), 1e-9);
            std::vector<std::function<double(Vec2)>> sides; // signed distance to each edge near p
            const auto line_side = [&](Vec2 a, Vec2 d) {
                const double l = length(d);
                if (l > 1e-12 && std::abs(cross(d, p - a)) / l <= reach) {
                    sides.emplace_back([a, d, l](Vec2 q) { return cross(d, q - a) / l; });
                }
            };
            const auto circle_side = [&](Vec2 c, double r) {
                if (std::abs(distance(p, c) - r) <= reach) {
                    sides.emplace_back([c, r](Vec2 q) { return distance(q, c) - r; });
                }
            };
            std::vector<EntityHandle> around;
            grid_.query(p - Vec2{reach, reach}, p + Vec2{reach, reach}, around);
            for (const EntityHandle c : around) {
                if (c == h || !is_trim_edge(c)) {
                    continue;
                }
                if (const LineData* l = c.kind == EntityKind::Line ? store_.line(c) : nullptr) {
                    line_side(l->a, l->b - l->a);
                } else if (const CircleData* ci = c.kind == EntityKind::Circle ? store_.circle(c) : nullptr) {
                    circle_side(ci->center, ci->radius);
                } else if (const ArcData* ar = c.kind == EntityKind::Arc ? store_.arc(c) : nullptr) {
                    circle_side(ar->center, ar->radius);
                }
            }
            const auto& xl = store_.xlines();
            for (std::uint32_t i = 0; i < xl.slot_count(); ++i) {
                if (xl.alive(i) && is_trim_edge(EntityHandle{i, xl.generations()[i], EntityKind::Xline})) {
                    line_side(xl.data()[i].base, xl.data()[i].dir);
                }
            }
            for (const auto& side : sides) {
                for (double w = step; w <= 8.0 * step; w *= 2.0) {
                    double lo_u = std::max(u - w, u0);
                    double hi_u = std::min(u + w, u1);
                    double f_lo = side(curve.at(lo_u));
                    if ((f_lo < 0.0) == (side(curve.at(hi_u)) < 0.0)) {
                        continue;
                    }
                    for (int it = 0; it < 60; ++it) {
                        const double mid = 0.5 * (lo_u + hi_u);
                        const double f_mid = side(curve.at(mid));
                        if ((f_mid < 0.0) == (f_lo < 0.0)) {
                            lo_u = mid;
                            f_lo = f_mid;
                        } else {
                            hi_u = mid;
                        }
                    }
                    return 0.5 * (lo_u + hi_u);
                }
            }
            return u;
        };
        std::vector<double> us;
        for (const Vec2& p : crossings) {
            const double u = exact(spline::param_near(curve, p), p);
            if (u > u0 + eps && u < u1 - eps) {
                us.push_back(u);
            }
        }
        std::sort(us.begin(), us.end());
        us.erase(std::unique(us.begin(), us.end(), [eps](double x, double y) { return std::abs(x - y) <= eps; }), us.end());
        if (us.empty()) {
            return fail(TrimOutcome::NoEdge, "Trim: no crossing edge found.");
        }
        if (loop && us.size() < 2) {
            return fail(TrimOutcome::None, "Trim: a closed spline needs two crossing edges to trim between.");
        }
        const auto keep = [&](const spline::Piece& pc) {
            if (pc.ctrl.size() >= 2) {
                pieces.push_back(AddSplineCommand{pc.ctrl, deg, 0, props, pc.knots});
            }
        };
        const double up = spline::param_near(curve, pick);
        spline::Piece before;
        spline::Piece after;
        spline::Piece unused;
        if (loop && (up < us.front() || up > us.back())) {
            // The part across the seam goes: what stays runs from the first crossing to the last.
            if (spline::split(curve, us.front(), unused, after)) {
                const spline::Curve rest(after.ctrl, curve.degree, after.knots);
                if (spline::split(rest, us.back(), before, unused)) {
                    keep(before);
                }
            }
            sample([&](double u) { return curve.at(u); }, us.back(), u1);
            sample([&](double u) { return curve.at(u); }, u0, us.front());
        } else {
            double lo_u = u0;
            double hi_u = u1;
            for (const double u : us) {
                if (u <= up) {
                    lo_u = u;
                }
                if (u >= up) {
                    hi_u = u;
                    break;
                }
            }
            const bool cut_lo = lo_u > u0 && spline::split(curve, lo_u, before, unused);
            const bool cut_hi = hi_u < u1 && spline::split(curve, hi_u, unused, after);
            if (loop && cut_lo && cut_hi) {
                keep(spline::joined(after, before, curve.degree)); // one spline, round through the seam
            } else {
                if (cut_lo) {
                    keep(before);
                }
                if (cut_hi) {
                    keep(after);
                }
            }
            sample([&](double u) { return curve.at(u); }, lo_u, hi_u);
        }
    } else { // Circle
        const CircleData* ci = store_.circle(h);
        const Vec2 centre = ci->center;
        const double r = ci->radius;
        const EntityProps props = ci->props;
        const double cts = store_.celtscale(h);
        // A circle has no ends, so the crossings themselves bound the piece to remove:
        // find the two that bracket the pick, going round, and keep the rest. That
        // leaves ONE arc -- a circle with a piece missing is an arc.
        std::vector<double> as;
        for (const Vec2& p : crossings) {
            double ang = std::atan2(p.y - centre.y, p.x - centre.x);
            while (ang < 0.0) {
                ang += kTwoPi;
            }
            as.push_back(ang);
        }
        std::sort(as.begin(), as.end());
        as.erase(std::unique(as.begin(), as.end(),
                             [](double x, double y) { return std::abs(x - y) < 1e-9; }),
                 as.end());
        if (as.size() < 2) {
            return fail(TrimOutcome::None, "Trim: a circle needs two crossing edges to trim between.");
        }
        double pa = std::atan2(pick.y - centre.y, pick.x - centre.x);
        while (pa < 0.0) {
            pa += kTwoPi;
        }
        // The bracketing pair, wrapping past 2*pi for a pick in the last gap.
        double from = as.back();
        double to = as.front();
        for (std::size_t i = 0; i < as.size(); ++i) {
            const double lo_a = as[i];
            const double hi_a = (i + 1 < as.size()) ? as[i + 1] : as.front() + kTwoPi;
            const double p_adj = (pa >= lo_a) ? pa : pa + kTwoPi;
            if (p_adj >= lo_a && p_adj <= hi_a) {
                from = lo_a;
                to = hi_a;
                break;
            }
        }
        // Keep the complement: from the end of the removed span round to its start.
        pieces.push_back(AddArcCommand{centre, r, to, from + kTwoPi, 0, props, cts});
        sample([&](double ang) { return Vec2{centre.x + r * std::cos(ang), centre.y + r * std::sin(ang)}; }, from, to);
    }

    if (pieces.empty()) {
        return fail(TrimOutcome::Whole, "Trim: that would remove the whole object -- use ERASE.");
    }
    out.outcome = TrimOutcome::Trimmed;
    return true;
}

void GeometryEngine::apply_trim(Vec2 pick, double radius, std::uint64_t group) {
    TrimPlan plan;
    if (!plan_trim(pick, radius, plan)) {
        trim_outcome_ = plan.outcome;
        if (!plan.message.empty()) {
            report(plan.message);
        }
        return;
    }
    trim_outcome_ = TrimOutcome::Trimmed;
    const EntityHandle h = plan.h;
    const std::vector<Command>& pieces = plan.pieces;
    const Command original = capture_entity(h);
    remove_indexed(h);
    push_erase_item(group, h, original);
    inherit_polyline(original);
    std::vector<EntityHandle> made;
    for (const Command& piece : pieces) {
        const EntityHandle nh = create_indexed(piece);
        push_create_item(group, nh, piece);
        made.push_back(nh);
    }
    note_trim_pieces(h, made);
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Trimmed.");
}

namespace {
// One entity's contribution to a joined polyline: an ordered vertex list with a bulge
// per segment (size == verts.size()-1). Lines -> 2 verts / 1 zero bulge; arcs -> 2 verts
// / 1 bulge (tan(sweep/4)); open polylines -> their own verts + bulges (closed ones have
// no free endpoints and can't be joined).
struct JoinSeg {
    std::vector<Vec2> verts;
    std::vector<double> bulges;
    EntityHandle handle{};
    EntityProps props{};
};

// Reverse a vertex+bulge chain: vertices flip order and each arc's sweep sign flips, so
// the new per-segment bulges are the reverse of the negated old ones.
void reverse_join(std::vector<Vec2>& verts, std::vector<double>& bulges) {
    std::reverse(verts.begin(), verts.end());
    const std::size_t m = bulges.size();
    std::vector<double> nb(m);
    for (std::size_t i = 0; i < m; ++i) {
        nb[i] = -bulges[m - 1 - i];
    }
    bulges = std::move(nb);
}

std::optional<JoinSeg> to_join_seg(const GeometryStore& store, EntityHandle h) {
    JoinSeg js;
    js.handle = h;
    switch (h.kind) {
    case EntityKind::Xline:
        return std::nullopt; // a construction line has no endpoints to join
    case EntityKind::Ellipse:
        return std::nullopt; // not joinable into a polyline
    case EntityKind::Line: {
        const LineData* l = store.line(h);
        if (l == nullptr) {
            return std::nullopt;
        }
        js.verts = {l->a, l->b};
        js.bulges = {0.0};
        js.props = l->props;
        return js;
    }
    case EntityKind::Arc: {
        const ArcData* a = store.arc(h);
        if (a == nullptr) {
            return std::nullopt;
        }
        double sweep = a->end_angle - a->start_angle;
        while (sweep <= 0.0) {
            sweep += kTwoPi; // arcs run CCW from start to end
        }
        js.verts = {{a->center.x + a->radius * std::cos(a->start_angle),
                     a->center.y + a->radius * std::sin(a->start_angle)},
                    {a->center.x + a->radius * std::cos(a->end_angle),
                     a->center.y + a->radius * std::sin(a->end_angle)}};
        js.bulges = {std::tan(sweep / 4.0)};
        js.props = a->props;
        return js;
    }
    case EntityKind::Polyline: {
        const PolylineData* p = store.polyline(h);
        if (p == nullptr || p->closed) {
            return std::nullopt; // a closed polyline has no free endpoints to join
        }
        const std::span<const Vec2> v = store.vertices_of(*p);
        if (v.size() < 2) {
            return std::nullopt;
        }
        const std::span<const double> bl = store.bulges_of(*p);
        js.verts.assign(v.begin(), v.end());
        js.bulges.assign(v.size() - 1, 0.0);
        for (std::size_t i = 0; i + 1 < v.size(); ++i) {
            js.bulges[i] = bl.empty() ? 0.0 : bl[i];
        }
        js.props = p->props;
        return js;
    }
    default:
        return std::nullopt;
    }
}
} // namespace

void GeometryEngine::apply_join(const std::vector<Vec2>& picks, double radius, std::uint64_t group,
                                bool polyline) {
    // Resolve picks -> unique entity handles, then join all that connect.
    std::vector<EntityHandle> ents;
    for (const Vec2 pk : picks) {
        const EntityHandle h = pick_nearest(pk, radius);
        if (h.is_null()) {
            continue;
        }
        if (std::find(ents.begin(), ents.end(), h) == ents.end()) {
            ents.push_back(h);
        }
    }
    // The radius finds what was picked; the ends join only where they meet (PEDIT Multiple's
    // fuzz distance is the one tolerance, as in AutoCAD).
    join_entities(ents, 0.0, group, polyline);
}

namespace {
/// The arc JOIN makes of arcs on one circle (or ellipse, in its parameter): the circle less
/// the largest gap between them, so the result does not depend on the order they come in;
/// on a tie, the one that starts at the source arc (AutoCAD joins counter-clockwise from
/// it). Each arc is (start, sweep); the source is the first. A sweep of 2pi: all the way
/// round.
std::pair<double, double> join_cover(std::vector<std::pair<double, double>> arcs) {
    constexpr double eps = 1e-9;
    const auto norm = [](double a) {
        a = std::fmod(a, kTwoPi);
        return a < 0.0 ? a + kTwoPi : a;
    };
    const double source = norm(arcs.front().first);
    for (auto& a : arcs) {
        a.first = norm(a.first);
    }
    std::sort(arcs.begin(), arcs.end());
    std::vector<std::pair<double, double>> m; // merged (start, end), the end maybe past 2pi
    for (const auto& [s, sw] : arcs) {
        if (!m.empty() && s <= m.back().second + eps) {
            m.back().second = std::max(m.back().second, s + sw);
        } else {
            m.emplace_back(s, s + sw);
        }
    }
    while (m.size() > 1 && m.front().first + kTwoPi <= m.back().second + eps) { // wraps over the first
        m.back().second = std::max(m.back().second, m.front().second + kTwoPi);
        m.erase(m.begin());
    }
    for (const auto& [s, e] : m) {
        if (e - s >= kTwoPi - eps) {
            return {0.0, kTwoPi};
        }
    }
    const std::size_t n = m.size();
    if (n == 1) {
        return {m[0].first, m[0].second - m[0].first};
    }
    // Gap i runs from the end of m[i] to the start of m[i + 1] (the last one round to m[0]).
    const auto gap = [&](std::size_t i) {
        return i + 1 < n ? m[i + 1].first - m[i].second : m[0].first + kTwoPi - m[i].second;
    };
    std::size_t best = n - 1;
    for (std::size_t k = 0; k < n; ++k) {
        if ((source >= m[k].first - eps && source <= m[k].second + eps) ||
            (source + kTwoPi >= m[k].first - eps && source + kTwoPi <= m[k].second + eps)) {
            best = (k + n - 1) % n; // the gap before the source's run
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (gap(i) > gap(best) + eps) {
            best = i;
        }
    }
    const std::size_t first = (best + 1) % n;
    const double end = best + 1 < n ? m[best].second + kTwoPi : m[best].second;
    return {m[first].first, end - m[first].first};
}
} // namespace

bool GeometryEngine::join_same_kind(const std::vector<EntityHandle>& ents, double tol, std::uint64_t group) {
    std::vector<EntityHandle> hs;
    for (const EntityHandle h : ents) {
        if (store_.is_valid(h) && std::find(hs.begin(), hs.end(), h) == hs.end()) {
            hs.push_back(h);
        }
    }
    if (hs.size() < 2) {
        return false;
    }
    const EntityKind kind = hs.front().kind;
    for (const EntityHandle h : hs) {
        if (h.kind != kind) {
            return false;
        }
    }
    Command joined;
    std::string what;
    if (kind == EntityKind::Line) {
        // Along one line: from the furthest end to the furthest end, gaps and all.
        const LineData* s = store_.line(hs.front());
        const Vec2 d = s->b - s->a;
        const double len = length(d);
        if (len <= 1e-12) {
            return false;
        }
        const Vec2 u = d * (1.0 / len);
        const Vec2 nrm{-u.y, u.x};
        double lo = 0.0;
        double hi = len;
        for (const EntityHandle h : hs) {
            const LineData* l = store_.line(h);
            for (const Vec2 p : {l->a, l->b}) {
                if (std::abs(dot(p - s->a, nrm)) > tol) {
                    return false; // not along the source's line: a polyline instead
                }
                lo = std::min(lo, dot(p - s->a, u));
                hi = std::max(hi, dot(p - s->a, u));
            }
        }
        joined = AddLineCommand{s->a + u * lo, s->a + u * hi, 0, s->props, store_.celtscale(hs.front())};
        what = "lines into one line";
    } else if (kind == EntityKind::Arc) {
        // On one circle: counter-clockwise from the source's start to the furthest end;
        // round the whole circle, a circle.
        const ArcData* s = store_.arc(hs.front());
        std::vector<std::pair<double, double>> arcs;
        for (const EntityHandle h : hs) {
            const ArcData* a = store_.arc(h);
            if (distance(a->center, s->center) > tol || std::abs(a->radius - s->radius) > tol) {
                return false;
            }
            double sw = a->end_angle - a->start_angle;
            while (sw <= 0.0) {
                sw += kTwoPi;
            }
            arcs.emplace_back(a->start_angle, sw);
        }
        const auto [from, sweep] = join_cover(std::move(arcs));
        if (sweep >= kTwoPi - 1e-9) {
            joined = AddCircleCommand{s->center, s->radius, 0, s->props, store_.celtscale(hs.front())};
            what = "arcs into a circle";
        } else {
            joined = AddArcCommand{s->center, s->radius, from, from + sweep, 0, s->props, store_.celtscale(hs.front())};
            what = "arcs into one arc";
        }
    } else if (kind == EntityKind::Ellipse) {
        const EllipseData s = *store_.ellipse(hs.front());
        std::vector<std::pair<double, double>> arcs;
        for (const EntityHandle h : hs) {
            const EllipseData* e = store_.ellipse(h);
            if (distance(e->center, s.center) > tol || length(e->major - s.major) > tol ||
                std::abs(e->ratio - s.ratio) > 1e-9) {
                return false;
            }
            arcs.emplace_back(e->start, ellipse::sweep_of(*e));
        }
        const auto [from, sweep] = join_cover(std::move(arcs));
        const bool whole = sweep >= kTwoPi - 1e-9;
        joined = AddEllipseCommand{s.center, s.major, s.ratio, whole ? 0.0 : from, whole ? kTwoPi : from + sweep, 0,
                                   s.props};
        what = whole ? "elliptical arcs into an ellipse" : "elliptical arcs into one";
    } else if (kind == EntityKind::Spline) {
        // Splines whose ends meet, of one degree, into one spline: each turned to run on from
        // the last, its knots following on.
        const SplineData* s = store_.spline(hs.front());
        const int p = static_cast<int>(s->degree);
        std::vector<spline::Piece> pieces;
        for (const EntityHandle h : hs) {
            const SplineData* sd = store_.spline(h);
            const std::span<const Vec2> cv = store_.control_points_of(*sd);
            const spline::Curve curve(cv, static_cast<int>(sd->degree), store_.knots_of(*sd));
            const std::vector<double>& k = curve.knots;
            const auto pp = static_cast<std::size_t>(curve.degree);
            const bool clamped = curve.degree == p && k.size() == cv.size() + pp + 1 &&
                                 std::all_of(k.begin(), k.begin() + static_cast<std::ptrdiff_t>(pp + 1),
                                             [&](double v) { return v == k.front(); }) &&
                                 std::all_of(k.end() - static_cast<std::ptrdiff_t>(pp + 1), k.end(),
                                             [&](double v) { return v == k.back(); });
            if (!clamped || cv.size() < 2 || distance(cv.front(), cv.back()) <= tol) {
                return false; // another degree, unclamped ends, or closed: not joined here
            }
            pieces.push_back(spline::Piece{std::vector<Vec2>(cv.begin(), cv.end()), k});
        }
        if (pieces.empty()) {
            return false;
        }
        spline::Piece chain = std::move(pieces.front());
        pieces.erase(pieces.begin());
        const auto reversed = [](spline::Piece q) {
            std::reverse(q.ctrl.begin(), q.ctrl.end());
            q.knots = spline::reversed_knots(q.knots);
            return q;
        };
        while (!pieces.empty()) {
            bool grew = false;
            for (std::size_t i = 0; i < pieces.size() && !grew; ++i) {
                const spline::Piece& q = pieces[i];
                if (distance(chain.ctrl.back(), q.ctrl.front()) <= tol) {
                    chain = spline::joined(chain, q, p);
                } else if (distance(chain.ctrl.back(), q.ctrl.back()) <= tol) {
                    chain = spline::joined(chain, reversed(q), p);
                } else if (distance(chain.ctrl.front(), q.ctrl.back()) <= tol) {
                    chain = spline::joined(q, chain, p);
                } else if (distance(chain.ctrl.front(), q.ctrl.front()) <= tol) {
                    chain = spline::joined(reversed(q), chain, p);
                } else {
                    continue;
                }
                pieces.erase(pieces.begin() + static_cast<std::ptrdiff_t>(i));
                grew = true;
            }
            if (!grew || chain.ctrl.size() < 2) {
                return false; // a spline whose ends meet none of the others
            }
        }
        joined = AddSplineCommand{std::move(chain.ctrl), s->degree, 0, s->props, std::move(chain.knots)};
        what = "splines into one spline";
    } else {
        return false;
    }
    for (const EntityHandle h : hs) {
        const Command o = capture_entity(h);
        remove_indexed(h);
        push_erase_item(group, h, o);
    }
    const EntityHandle nh = create_indexed(joined);
    push_create_item(group, nh, joined);
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report("Joined " + std::to_string(hs.size()) + " " + what + ".");
    return true;
}

void GeometryEngine::join_close(EntityHandle h, std::uint64_t group) {
    Command whole;
    if (h.kind == EntityKind::Arc) {
        const ArcData* a = store_.arc(h);
        whole = AddCircleCommand{a->center, a->radius, 0, a->props, store_.celtscale(h)};
    } else if (h.kind == EntityKind::Ellipse) {
        const EllipseData* e = store_.ellipse(h);
        whole = AddEllipseCommand{e->center, e->major, e->ratio, 0.0, kTwoPi, 0, e->props};
    } else {
        report("JOIN: cLose makes a circle of an arc, or an ellipse of an elliptical arc.");
        return;
    }
    const Command o = capture_entity(h);
    remove_indexed(h);
    push_erase_item(group, h, o);
    const EntityHandle nh = create_indexed(whole);
    push_create_item(group, nh, whole);
    selection_ = {nh};
    redo_.clear();
    geom_dirty_ = true;
    dirty_ = true;
    report(h.kind == EntityKind::Arc ? "Arc converted to a circle." : "Elliptical arc converted to an ellipse.");
}

void GeometryEngine::apply_join_selection(double radius, std::uint64_t group, bool polyline, std::uint8_t jointype) {
    const std::vector<EntityHandle> sel = selection_; // copy: join_entities reassigns selection_
    join_entities(sel, radius, group, polyline, jointype);
}

void GeometryEngine::apply_hatch_from_selection(const std::string& pattern, double scale,
                                                double angle, std::uint64_t group, Rgb color2) {
    // Each selected closed object contributes a boundary loop: a closed polyline (its arcs
    // followed), a circle, a whole ellipse, a closed spline. The even-odd fill makes separate
    // loops fill independently and nested loops (one inside another) read as holes -- no
    // nesting classification needed here.
    std::vector<std::vector<Vec2>> loops;
    const double tol = std::max(tess_tolerance_ * 0.25, 1e-6);
    for (const EntityHandle h : selection_) {
        if (!store_.is_valid(h)) {
            continue;
        }
        std::vector<Vec2> loop;
        if (h.kind == EntityKind::Polyline) {
            const PolylineData* p = store_.polyline(h);
            if (p == nullptr || !p->closed) {
                continue;
            }
            const std::span<const double> b = store_.bulges_of(*p);
            if (std::any_of(b.begin(), b.end(), [](double x) { return std::abs(x) > 1e-12; })) {
                kernel_.tessellate(store_, h, tol, loop); // its arcs, flattened finely
            } else {
                const std::span<const Vec2> v = store_.vertices_of(*p);
                loop.assign(v.begin(), v.end());
            }
        } else if (h.kind == EntityKind::Circle) {
            kernel_.tessellate(store_, h, tol, loop);
        } else if (h.kind == EntityKind::Ellipse) {
            const EllipseData* e = store_.ellipse(h);
            if (e == nullptr || std::abs(e->end - e->start) < kTwoPi - 1e-9) {
                continue; // an elliptical arc encloses nothing
            }
            kernel_.tessellate(store_, h, tol, loop);
        } else if (h.kind == EntityKind::Spline) {
            const SplineData* sp = store_.spline(h);
            const std::span<const Vec2> cv = sp != nullptr ? store_.control_points_of(*sp) : std::span<const Vec2>{};
            if (cv.size() < 3 || distance(cv.front(), cv.back()) > 1e-9) {
                continue; // open
            }
            kernel_.tessellate(store_, h, tol, loop);
        } else {
            continue;
        }
        if (loop.size() > 1 && distance(loop.front(), loop.back()) < 1e-9) {
            loop.pop_back(); // the loop closes itself
        }
        if (loop.size() >= 3) {
            loops.push_back(std::move(loop));
        }
    }
    if (loops.empty()) {
        report("Valid hatch boundary not found."); // AutoCAD's message
        return;
    }
    // HPSEPARATE 1: each area (an outer boundary with its islands) a hatch of its own;
    // otherwise one hatch of them all.
    std::vector<std::vector<std::vector<Vec2>>> areas;
    if (hatch_extras_.separate) {
        areas = hatch_areas(loops);
    }
    if (areas.size() < 2) {
        areas.assign(1, std::move(loops));
    }
    selection_.clear();
    for (std::vector<std::vector<Vec2>>& area : areas) {
        AddHatchCommand cmd;
        cmd.loops = std::move(area);
        cmd.pattern_name = pattern;
        cmd.pattern_scale = scale;
        cmd.pattern_angle = angle;
        cmd.color2 = color2;
        cmd.group = group; // props unset -> created on the current layer, ByLayer (AutoCAD default)
        apply_hatch_extras(cmd, hatch_extras_);
        const EntityHandle nh = create_indexed(cmd);
        push_create_item(group, nh, cmd);
        selection_.push_back(nh); // select the new hatches
    }
    redo_.clear();
    geom_dirty_ = true;
    report(pattern == "SOLID" ? "Solid hatch created." : "Hatch created.");
}

void GeometryEngine::apply_hatch_pick_point(Vec2 p, const std::string& pattern, double scale,
                                            double angle, std::uint64_t group, Rgb color2) {
    if (!hatch_extras_.merge) {
        pick_hatches_.clear(); // a HATCH's first pick: nothing of before to join
    }
    if (hatch_extras_.boundary_set == 2) {
        hatch_boundary_set_ = selection_; // Boundary set > New: what was selected for it
    }
    std::optional<std::vector<std::vector<Vec2>>> loops = boundary_loops(p);
    if (!loops) {
        report("Valid hatch boundary not found.");
        return;
    }
    if (hatch_extras_.island_style == 2) {
        loops->resize(1); // Ignore: through the islands
    } else if (hatch_extras_.island_style == 1 && loops->size() > 2) {
        // Outer: only the islands no other island holds.
        std::vector<std::vector<Vec2>> kept{loops->front()};
        for (std::size_t i = 1; i < loops->size(); ++i) {
            bool nested = false;
            for (std::size_t j = 1; j < loops->size() && !nested; ++j) {
                nested = j != i && !(*loops)[i].empty() && point_in_polygon((*loops)[j], (*loops)[i].front());
            }
            if (!nested) {
                kept.push_back((*loops)[i]);
            }
        }
        *loops = std::move(kept);
    }
    if (hatch_extras_.retain) {
        // Retain boundary: each loop kept as a closed polyline, in the same undo step.
        for (const std::vector<Vec2>& loop : *loops) {
            AddPolylineCommand edge;
            edge.points = loop;
            edge.closed = true;
            edge.group = group;
            const EntityHandle eh = create_indexed(edge);
            push_create_item(group, eh, edge);
        }
    }
    AddHatchCommand cmd;
    cmd.loops = std::move(*loops);
    // Not separate hatches: the areas picked in one HATCH are one hatch -- the one the pick
    // before made gives way to one with its areas and this one's (in this pick's undo step).
    if (const EntityHandle prev = last_pick_hatch(); hatch_extras_.merge && !prev.is_null()) {
        const Command before = capture_entity(prev);
        if (const auto* bh = std::get_if<AddHatchCommand>(&before)) {
            std::vector<std::vector<Vec2>> all = bh->loops;
            all.insert(all.end(), cmd.loops.begin(), cmd.loops.end());
            cmd.loops = std::move(all);
            remove_indexed(prev);
            push_erase_item(group, prev, before);
        }
    }
    cmd.pattern_name = pattern;
    cmd.pattern_scale = scale;
    cmd.pattern_angle = angle;
    cmd.color2 = color2;
    cmd.group = group;
    apply_hatch_extras(cmd, hatch_extras_);
    const EntityHandle nh = create_indexed(cmd);
    push_create_item(group, nh, cmd);
    pick_hatches_.push_back(nh);
    selection_.clear();
    selection_.push_back(nh);
    redo_.clear();
    geom_dirty_ = true;
    report(pattern == "SOLID" ? "Solid hatch created." : "Hatch created.");
}

void GeometryEngine::apply_hatch_extras(AddHatchCommand& cmd, const HatchExtras& x) const {
    if (x.origin) {
        cmd.pattern_origin = *x.origin;
    } else if (x.origin_corner != 0 && !cmd.loops.empty() && !cmd.loops.front().empty()) {
        Vec2 lo = cmd.loops.front().front();
        Vec2 hi = lo;
        for (const Vec2& p : cmd.loops.front()) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
        }
        switch (x.origin_corner) {
        case 2:
            cmd.pattern_origin = {hi.x, lo.y};
            break;
        case 3:
            cmd.pattern_origin = {lo.x, hi.y};
            break;
        case 4:
            cmd.pattern_origin = hi;
            break;
        case 5:
            cmd.pattern_origin = (lo + hi) * 0.5;
            break;
        default:
            cmd.pattern_origin = lo;
            break;
        }
    }
    if (!x.layer.empty() || x.color) {
        EntityProps p{};
        p.layer = store_.current_layer();
        for (std::size_t i = 0; i < store_.layers().size(); ++i) {
            if (store_.layers()[i].name == x.layer) {
                p.layer = static_cast<std::uint16_t>(i);
            }
        }
        if (x.color) {
            p.color = *x.color;
            p.set_color_by_layer(false);
        }
        p.set_space(store_.active_space());
        cmd.props = p;
    }
}

std::optional<std::vector<std::vector<Vec2>>> GeometryEngine::boundary_loops(Vec2 p) {
    // The objects that can bound it: every one, or -HATCH's boundary set.
    std::vector<EntityHandle> pool;
    if (hatch_extras_.boundary_set != 0) {
        for (const EntityHandle h : hatch_boundary_set_) {
            if (store_.is_valid(h)) {
                pool.push_back(h);
            }
        }
    } else {
        pool = all_live();
    }
    // Gather candidate boundary edges from every curve-like entity (tessellated, so arcs +
    // bulged polylines follow their true shape), closing the loop for closed shapes.
    std::vector<hatch::Segment> segs;
    std::vector<Vec2> tess;
    std::vector<Vec2> ends; // the ends of the open ones (for the gap tolerance)
    const auto gather = [&](EntityHandle h, bool closed) {
        tess.clear();
        kernel_.tessellate(store_, h, kDefaultTessTolerance, tess);
        for (std::size_t i = 1; i < tess.size(); ++i) {
            segs.push_back({tess[i - 1], tess[i]});
        }
        if (closed && tess.size() >= 3) {
            segs.push_back({tess.back(), tess.front()});
        } else if (tess.size() >= 2) {
            ends.push_back(tess.front());
            ends.push_back(tess.back());
        }
    };
    for (const EntityHandle h : pool) {
        switch (h.kind) {
        case EntityKind::Xline:
            break; // an infinite line is not a hatch boundary
        case EntityKind::Ellipse:
            gather(h, ellipse::is_full(*store_.ellipse(h)));
            break;
        case EntityKind::Line:
        case EntityKind::Arc:
        case EntityKind::Spline:
            gather(h, false);
            break;
        case EntityKind::Circle:
            gather(h, true);
            break;
        case EntityKind::Polyline: {
            const PolylineData* pl = store_.polyline(h);
            gather(h, pl != nullptr && pl->closed);
            break;
        }
        default:
            break; // text/dim/leader/insert/hatch are not boundaries
        }
    }
    // Gap tolerance: an end that meets nothing is joined to the nearest other such end within
    // the tolerance, so the boundary closes across the gap.
    if (hatch_extras_.gap_tolerance > 0.0) {
        const double tight = 1e-6;
        // An end meets something when an edge besides its own object's last one touches it:
        // another object's end or vertex, or a T on another's edge.
        const auto meets = [&](std::size_t i) {
            const Vec2 e = ends[i];
            int touching = 0;
            for (const hatch::Segment& s : segs) {
                if (e.x < std::min(s.a.x, s.b.x) - tight || e.x > std::max(s.a.x, s.b.x) + tight ||
                    e.y < std::min(s.a.y, s.b.y) - tight || e.y > std::max(s.a.y, s.b.y) + tight) {
                    continue;
                }
                const Vec2 d = s.b - s.a;
                const double l2 = length_squared(d);
                const double t = l2 > 0.0 ? std::clamp(dot(e - s.a, d) / l2, 0.0, 1.0) : 0.0;
                if (distance(s.a + d * t, e) <= tight && ++touching >= 2) {
                    return true;
                }
            }
            return false;
        };
        std::vector<std::size_t> loose;
        for (std::size_t i = 0; i < ends.size(); ++i) {
            if (!meets(i)) {
                loose.push_back(i);
            }
        }
        std::vector<bool> used(ends.size(), false);
        for (const std::size_t i : loose) {
            if (used[i]) {
                continue;
            }
            std::size_t best = ends.size();
            double bd = hatch_extras_.gap_tolerance;
            for (const std::size_t j : loose) {
                // Not the other end of the same object, and not one already joined.
                if (j == i || used[j] || (j ^ 1u) == i) {
                    continue;
                }
                const double dd = distance(ends[i], ends[j]);
                if (dd <= bd) {
                    bd = dd;
                    best = j;
                }
            }
            if (best < ends.size()) {
                segs.push_back({ends[i], ends[best]});
                used[i] = true;
                used[best] = true;
            }
        }
    }
    const double tol = 1e-6; // endpoints closer than this are the same point
    const std::optional<std::vector<Vec2>> outer = hatch::trace_boundary(segs, p, tol);
    if (!outer) {
        return std::nullopt;
    }
    std::vector<std::vector<Vec2>> loops;
    loops.push_back(*outer);
    // Islands: closed polylines / circles fully inside the outer loop, NOT containing the
    // pick (a loop containing the pick is the boundary, not a hole), become holes.
    std::vector<Vec2> verts;
    for (const EntityHandle h : pool) {
        if (h.kind == EntityKind::Polyline) {
            const PolylineData* pl = store_.polyline(h);
            if (pl == nullptr || !pl->closed) {
                continue;
            }
        } else if (h.kind != EntityKind::Circle) {
            continue;
        }
        kernel_.tessellate(store_, h, kDefaultTessTolerance, verts);
        if (verts.size() < 3 || hatch::point_in_loops({verts}, p)) {
            continue; // too small, or the pick is inside it (it's a boundary, not a hole)
        }
        bool all_in = true;
        for (const Vec2& v : verts) {
            if (!hatch::point_in_loops({*outer}, v)) {
                all_in = false;
                break;
            }
        }
        if (all_in) {
            loops.push_back(verts);
        }
    }
    return loops;
}

void GeometryEngine::join_entities(const std::vector<EntityHandle>& ents, double radius, std::uint64_t group,
                                   bool polyline, std::uint8_t jointype) {
    // JOIN makes lines along one line one line, arcs on one circle one arc; PEDIT's Join
    // makes a polyline of what touches, as it always has.
    if (!polyline && join_same_kind(ents, radius > 0.0 ? radius : 1e-6, group)) {
        return;
    }
    // Convert every joinable input to a uniform vertex+bulge segment. Closed polylines
    // (no free endpoints) and non-curves are not joinable -- left untouched.
    std::vector<JoinSeg> segs;
    for (const EntityHandle h : ents) {
        if (auto js = to_join_seg(store_, h)) {
            segs.push_back(std::move(*js));
        }
    }
    if (segs.size() < 2) {
        report("JOIN: select at least two joinable objects (lines, arcs, open polylines).");
        return;
    }

    const double tol = radius > 0.0 ? radius : 1e-6;
    const auto approx = [tol](Vec2 a, Vec2 b) { return length(a - b) <= tol; };
    const auto append_tail = [jointype](std::vector<Vec2>& cv, std::vector<double>& cb, const JoinSeg& seg) {
        // Ends apart (within the fuzz distance): PEDIT's Jointype closes the gap -- Extend
        // takes the straight segments either side to where their lines meet, Add puts a
        // straight segment across, Both extends where it can and adds where not.
        const Vec2 a = cv.back();
        const Vec2 b = seg.verts.front();
        if (length(b - a) > 1e-9 && seg.verts.size() >= 2) {
            Vec2 meet{};
            const bool straight = cv.size() >= 2 && !cb.empty() && cb.back() == 0.0 && seg.bulges.front() == 0.0;
            if (jointype != 1 && straight &&
                NativeKernel2D::line_line_intersection(cv[cv.size() - 2], a, b, seg.verts[1], meet)) {
                cv.back() = meet;
            } else if (jointype != 0) {
                cb.push_back(0.0);
                cv.push_back(b);
            }
        }
        for (std::size_t k = 1; k < seg.verts.size(); ++k) {
            cb.push_back(seg.bulges[k - 1]);
            cv.push_back(seg.verts[k]);
        }
    };
    // Splice candidate `e` onto either end of the chain (cv,cb), reversing as needed so
    // every splice is a tail-append. Returns false if `e` shares no endpoint with the chain.
    const auto try_connect = [&](std::vector<Vec2>& cv, std::vector<double>& cb, JoinSeg e) {
        if (approx(e.verts.front(), cv.back())) {
            append_tail(cv, cb, e);
        } else if (approx(e.verts.back(), cv.back())) {
            reverse_join(e.verts, e.bulges);
            append_tail(cv, cb, e);
        } else if (approx(e.verts.back(), cv.front())) {
            // At the chain's start: the chain turned round, its start is the tail, and `e`
            // runs on from there end first.
            reverse_join(cv, cb);
            reverse_join(e.verts, e.bulges);
            append_tail(cv, cb, e);
        } else if (approx(e.verts.front(), cv.front())) {
            reverse_join(cv, cb);
            append_tail(cv, cb, e);
        } else {
            return false;
        }
        return true;
    };

    std::vector<bool> used(segs.size(), false);
    std::vector<EntityHandle> new_sel;
    int polylines_made = 0;
    std::size_t entities_joined = 0;
    bool single_closed = false;

    // Each connected sub-chain among the inputs becomes its own polyline; an entity that
    // connects to nothing else selected stays a separate entity (chain of one).
    for (std::size_t seed = 0; seed < segs.size(); ++seed) {
        if (used[seed]) {
            continue;
        }
        std::vector<Vec2> cv = segs[seed].verts;
        std::vector<double> cb = segs[seed].bulges; // invariant: cb.size() == cv.size() - 1
        std::vector<EntityHandle> chain{segs[seed].handle};
        used[seed] = true;
        bool progress = true;
        while (progress) {
            progress = false;
            for (std::size_t i = 0; i < segs.size(); ++i) {
                if (!used[i] && try_connect(cv, cb, segs[i])) {
                    used[i] = true;
                    chain.push_back(segs[i].handle);
                    progress = true;
                }
            }
        }
        if (chain.size() < 2) {
            continue; // nothing connected -> leave this entity alone
        }

        // A chain whose ends meet closes into a closed polyline (which OFFSETs uniformly).
        bool closed = false;
        if (cv.size() >= 3 && approx(cv.front(), cv.back())) {
            closed = true;
            cv.pop_back(); // drop the duplicate closing vertex; cb already wraps it
        }
        // Bulges: empty when all straight; else sized to points (open pads the last vertex).
        std::vector<double> out_bulges;
        if (std::any_of(cb.begin(), cb.end(), [](double b) { return b != 0.0; })) {
            out_bulges = cb;
            if (!closed) {
                out_bulges.push_back(0.0);
            }
        }
        // Erase the chain's sources and add the merged polyline -- all in one undo group.
        // A wide source hands its widths to the segments it contributes; lines and arcs
        // come in with none.
        std::vector<double> out_widths;
        double elevation = 0.0;
        double thickness = 0.0;
        for (const EntityHandle h : chain) {
            if (!store_.is_valid(h)) {
                continue;
            }
            const Command original = capture_entity(h);
            if (const auto* pc = std::get_if<AddPolylineCommand>(&original)) {
                if (!pc->widths.empty()) {
                    out_widths.resize(2 * cv.size(), 0.0);
                    std::vector<double> got = out_widths;
                    pline::inherit_widths(pc->points, pc->bulges, pc->widths, pc->closed, cv, out_bulges,
                                          closed, got, std::max(tol, 1e-6));
                    if (got.size() == out_widths.size()) {
                        out_widths = std::move(got);
                    }
                }
                if (elevation == 0.0) {
                    elevation = pc->elevation;
                }
                if (thickness == 0.0) {
                    thickness = pc->thickness;
                }
            }
            remove_indexed(h);
            push_erase_item(group, h, original);
        }
        AddPolylineCommand cmd;
        cmd.points = cv;
        cmd.closed = closed;
        cmd.group = group;
        cmd.props = segs[seed].props; // result inherits the seed (source) entity's props
        cmd.bulges = out_bulges;
        cmd.widths = pline::has_width(out_widths) ? out_widths : std::vector<double>{};
        cmd.elevation = elevation;
        cmd.thickness = thickness;
        const EntityHandle nh = create_indexed(cmd);
        push_create_item(group, nh, cmd);
        new_sel.push_back(nh);
        ++polylines_made;
        entities_joined += chain.size();
        single_closed = closed;
    }

    if (polylines_made == 0) {
        report("JOIN: the selected objects don't share endpoints.");
        return;
    }
    selection_ = new_sel;
    redo_.clear();
    geom_dirty_ = true;

    std::string msg;
    if (polylines_made == 1) {
        msg = std::to_string(entities_joined) + " objects joined into a " +
              (single_closed ? "closed polyline." : "polyline.");
    } else {
        msg = "Joined " + std::to_string(entities_joined) + " objects into " +
              std::to_string(polylines_made) + " polylines.";
    }
    report(msg);
}

void GeometryEngine::restore_layer_settings(const std::vector<Layer>& saved, const std::string& current) {
    const auto index_of = [this](const std::string& name) -> std::optional<std::uint16_t> {
        for (std::size_t i = 0; i < store_.layers().size(); ++i) {
            if (store_.layers()[i].name == name) {
                return static_cast<std::uint16_t>(i);
            }
        }
        return std::nullopt;
    };
    if (const auto cur = index_of(current)) {
        Layer l = store_.layers()[*cur];
        l.frozen = false; // a current layer is thawed
        store_.set_layer(*cur, l);
        store_.set_current_layer(*cur);
    }
    for (const Layer& s : saved) {
        const auto i = index_of(s.name);
        if (!i) {
            continue;
        }
        Layer l = store_.layers()[*i];
        l.on = s.on;
        l.frozen = s.frozen && *i != store_.current_layer();
        l.locked = s.locked;
        l.color = s.color;
        l.linetype = s.linetype;
        l.lineweight = s.lineweight;
        l.plot = s.plot;
        l.vp_freeze_new = s.vp_freeze_new;
        store_.set_layer(*i, l);
    }
    geom_dirty_ = true;
    prune_selection();
}

void GeometryEngine::apply_layer_state(const LayerStateCommand& c) {
    using Op = LayerStateCommand::Op;
    layerp_changed_ = false;
    std::vector<LayerState> states = store_.layer_states();
    const auto lower = [](std::string s) {
        for (char& ch : s) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        return s;
    };
    const auto find = [&](const std::string& name) {
        return std::find_if(states.begin(), states.end(),
                            [&](const LayerState& s) { return lower(s.name) == lower(name); });
    };
    const auto quote = [](const std::string& n) { return "\"" + n + "\""; };
    switch (c.op) {
    case Op::List: {
        if (states.empty()) {
            report("No layer states saved.");
            return;
        }
        std::string out = "Layer states:";
        for (const LayerState& s : states) {
            out += "\n  " + s.name + "  (" + std::to_string(s.layers.size()) + " layers, current " + s.current + ")";
        }
        report(out);
        return;
    }
    case Op::Save: {
        if (c.name.empty()) {
            report("A layer state needs a name.");
            return;
        }
        LayerState st;
        st.name = c.name;
        st.current = store_.layers()[store_.current_layer()].name;
        st.layers = store_.layers();
        const auto it = find(c.name);
        const bool replaced = it != states.end();
        if (replaced) {
            st.name = it->name;
            *it = std::move(st);
        } else {
            states.push_back(std::move(st));
        }
        store_.set_layer_states(std::move(states));
        dirty_ = true;
        report("Layer state " + quote(replaced ? find(c.name)->name : c.name) + (replaced ? " replaced." : " saved."));
        return;
    }
    case Op::Restore: {
        const auto it = find(c.name);
        if (it == states.end()) {
            report("Cannot find layer state " + quote(c.name) + ".");
            return;
        }
        restore_layer_settings(it->layers, it->current);
        layerp_changed_ = true;
        report("Layer state " + quote(it->name) + " restored.");
        return;
    }
    case Op::Delete: {
        const auto it = find(c.name);
        if (it == states.end()) {
            report("Cannot find layer state " + quote(c.name) + ".");
            return;
        }
        const std::string name = it->name;
        states.erase(it);
        store_.set_layer_states(std::move(states));
        dirty_ = true;
        report("Layer state " + quote(name) + " deleted.");
        return;
    }
    case Op::Rename: {
        const auto it = find(c.name);
        if (it == states.end()) {
            report("Cannot find layer state " + quote(c.name) + ".");
            return;
        }
        if (c.to.empty()) {
            report("A layer state needs a name.");
            return;
        }
        if (const auto other = find(c.to); other != states.end() && other != it) {
            report("A layer state named " + quote(c.to) + " already exists.");
            return;
        }
        it->name = c.to;
        store_.set_layer_states(std::move(states));
        dirty_ = true;
        report("Layer state renamed to " + quote(c.to) + ".");
        return;
    }
    case Op::Export: {
        const auto it = find(c.name);
        if (it == states.end()) {
            report("Cannot find layer state " + quote(c.name) + ".");
            return;
        }
        const std::string body = io::serialize_las(*it);
        std::ofstream f(c.to, std::ios::binary);
        f.write(body.data(), static_cast<std::streamsize>(body.size()));
        report(f ? "Layer state " + quote(it->name) + " exported to " + c.to + "."
                 : "Cannot write " + c.to + ".");
        return;
    }
    case Op::Import: {
        std::ifstream f(c.to, std::ios::binary);
        if (!f) {
            report("Cannot open " + c.to + ".");
            return;
        }
        std::ostringstream buf;
        buf << f.rdbuf();
        LayerState st;
        std::string error;
        if (!io::parse_las(buf.str(), st, error)) {
            report("Cannot import " + c.to + ": " + error + ".");
            return;
        }
        const auto it = find(st.name);
        const bool replaced = it != states.end();
        const std::string name = st.name;
        if (replaced) {
            *it = std::move(st);
        } else {
            states.push_back(std::move(st));
        }
        store_.set_layer_states(std::move(states));
        dirty_ = true;
        report("Layer state " + quote(name) + (replaced ? " replaced from " : " imported from ") + c.to + ".");
        return;
    }
    }
}

std::size_t GeometryEngine::edit_texts(bool selection_only, std::uint64_t group, bool commit,
                                       const std::function<int(std::string&, EntityKind)>& edit, std::size_t& changes) {
    std::vector<EntityHandle> cand;
    if (selection_only) {
        prune_selection();
        cand = selection_;
    } else {
        for (const EntityHandle h : all_live()) {
            switch (h.kind) {
            case EntityKind::Text:
            case EntityKind::MText:
            case EntityKind::Leader:
            case EntityKind::MLeader:
            case EntityKind::Table:
            case EntityKind::Insert:
            case EntityKind::Dimension:
                cand.push_back(h);
                break;
            default:
                break;
            }
        }
    }
    const auto edit_attributes = [&](std::vector<std::string>& values, std::uint16_t block) {
        if (const BlockDef* def = store_.block(block)) {
            for (std::size_t i = values.size(); i < def->content.attdefs.size(); ++i) {
                values.push_back(def->content.attdefs[i].def);
            }
        }
        int count = 0;
        for (auto& value : values) {
            count += edit(value, EntityKind::Text);
        }
        return count;
    };
    changes = 0;
    std::vector<EntityHandle> touched;
    std::vector<EntityHandle> made;
    for (const EntityHandle h : cand) {
        if (!store_.is_valid(h) || !selectable(h)) {
            continue;
        }
        Command c = capture_entity(h);
        int n = 0;
        std::visit(
            [&](auto& x) {
                using T = std::decay_t<decltype(x)>;
                if constexpr (std::is_same_v<T, AddTextCommand> || std::is_same_v<T, AddMTextCommand> ||
                              std::is_same_v<T, AddLeaderCommand>) {
                    n += edit(x.content, h.kind);
                } else if constexpr (std::is_same_v<T, AddMLeaderCommand>) {
                    if (x.content_type == 1) {
                        // Each collected block label has its own plain attribute values.
                        // Missing values use the definition, just as INSERT does.
                        std::string edited;
                        std::size_t begin = 0;
                        for (;;) {
                            const auto end = x.content.find('\x1E', begin);
                            const std::string item = x.content.substr(begin, end == std::string::npos ? end : end - begin);
                            std::vector<std::string> values;
                            if (!item.empty()) {
                                std::size_t at = 0;
                                for (;;) {
                                    const auto sep = item.find('\x1F', at);
                                    values.push_back(item.substr(at, sep == std::string::npos ? sep : sep - at));
                                    if (sep == std::string::npos) {
                                        break;
                                    }
                                    at = sep + 1;
                                }
                            }
                            n += edit_attributes(values, x.block_index);
                            for (std::size_t i = 0; i < values.size(); ++i) {
                                if (i > 0) {
                                    edited += '\x1F';
                                }
                                edited += values[i];
                            }
                            if (end == std::string::npos) {
                                break;
                            }
                            edited += '\x1E';
                            begin = end + 1;
                        }
                        x.content = std::move(edited);
                    } else {
                        n += edit(x.content, h.kind);
                    }
                } else if constexpr (std::is_same_v<T, AddTableCommand>) {
                    for (std::string& t : x.texts) {
                        n += edit(t, h.kind);
                    }
                } else if constexpr (std::is_same_v<T, AddInsertCommand>) {
                    n += edit_attributes(x.attribs, x.block);
                } else if constexpr (std::is_same_v<T, AddDimensionCommand>) {
                    n += x.text_override.empty() ? 0 : edit(x.text_override, h.kind);
                }
            },
            c);
        if (n == 0) {
            continue;
        }
        changes += static_cast<std::size_t>(n);
        touched.push_back(h);
        if (commit) {
            const Command original = capture_entity(h);
            remove_indexed(h);
            push_erase_item(group, h, original);
            const EntityHandle nh = create_indexed(c);
            push_create_item(group, nh, c);
            made.push_back(nh);
        }
    }
    if (commit && !made.empty()) {
        selection_ = made;
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
    } else if (!commit) {
        selection_ = touched; // FIND: the objects found are selected
        geom_dirty_ = true;
    }
    return touched.size();
}

void GeometryEngine::apply(const Command& command) {
    if (block_test_editor_ &&
        (std::holds_alternative<SaveDocumentCommand>(command) ||
         std::holds_alternative<OpenDocumentCommand>(command) ||
         std::holds_alternative<NewDocumentCommand>(command) ||
         std::holds_alternative<CreateDocumentCommand>(command) ||
         std::holds_alternative<SwitchDocumentCommand>(command) ||
         std::holds_alternative<CloseDocumentCommand>(command))) {
        report("Close the block test (BCLOSETEST) before saving or changing drawings.");
        return;
    }
    // LAYERP: the layer settings as a command that may change them finds them.
    std::optional<LayerpState> layerp_before;
    if (layerp_mode_ && (std::holds_alternative<SetLayerCommand>(command) ||
                         std::holds_alternative<SetCurrentLayerCommand>(command) ||
                         std::holds_alternative<LayerEditCommand>(command) ||
                         std::holds_alternative<LayerToolCommand>(command) ||
                         std::holds_alternative<LayerStateCommand>(command))) {
        layerp_before = LayerpState{store_.layers(), store_.layers()[store_.current_layer()].name};
    }
    apply_one(command);
    if (dimassoc_ == 0 && !std::holds_alternative<UndoLastGroupCommand>(command) &&
        !std::holds_alternative<RedoLastGroupCommand>(command)) {
        explode_new_dimensions(); // DIMASSOC 0: dimensions are drawn exploded
    }
    if (layerp_before && (layerp_before->layers != store_.layers() ||
                          layerp_before->current != store_.layers()[store_.current_layer()].name)) {
        layerp_.push_back(std::move(*layerp_before));
        if (layerp_.size() > 200) {
            layerp_.erase(layerp_.begin());
        }
    }
}

void GeometryEngine::explode_new_dimensions() {
    if (undo_.empty()) {
        return;
    }
    // The dimensions just drawn (a fresh draw carries no props; an edit's capture does).
    std::vector<EntityHandle> fresh;
    for (const Item& it : undo_.back().items) {
        if (!it.is_create || it.handle.kind != EntityKind::Dimension || !store_.is_valid(it.handle)) {
            continue;
        }
        if (const auto* d = std::get_if<AddDimensionCommand>(&it.data); d != nullptr && !d->props) {
            fresh.push_back(it.handle);
        }
    }
    if (fresh.empty()) {
        return;
    }
    const std::vector<EntityHandle> sel = selection_;
    const std::string status = status_;
    const auto status_version = status_version_;
    selection_ = fresh;
    apply_explode(undo_.back().id, false, nullptr); // in the same undo step
    selection_.clear();
    for (const EntityHandle h : sel) {
        if (store_.is_valid(h)) {
            selection_.push_back(h);
        }
    }
    status_ = status;
    status_version_ = status_version;
}

void GeometryEngine::apply_one(const Command& command) {
    bool array_changed = false;
    bool page_setup_changed = false;
    bool table_changed = false;
    poly_inherit_.reset();
    // The selection as an edit finds it (cursor updates are too frequent to copy for).
    if (!std::holds_alternative<SetCursorCommand>(command)) {
        selection_before_apply_ = selection_;
    }
    std::visit(
        [this, &command, &array_changed, &page_setup_changed, &table_changed](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, AddPointCommand> ||
                          std::is_same_v<T, AddXlineCommand> ||
                          std::is_same_v<T, AddEllipseCommand> ||
                          std::is_same_v<T, AddSplineCommand> ||
                          std::is_same_v<T, AddLineCommand> ||
                          std::is_same_v<T, AddPolylineCommand> ||
                          std::is_same_v<T, AddCircleCommand> ||
                          std::is_same_v<T, AddArcCommand> || std::is_same_v<T, AddTextCommand> ||
                          std::is_same_v<T, AddAttDefCommand> ||
                          std::is_same_v<T, AddDimensionCommand> ||
                          std::is_same_v<T, AddLeaderCommand> || std::is_same_v<T, AddMTextCommand> ||
                          std::is_same_v<T, AddMLeaderCommand> ||
                          std::is_same_v<T, AddInsertCommand> ||
                          std::is_same_v<T, AddHatchCommand> || std::is_same_v<T, AddFcfCommand> ||
                          std::is_same_v<T, AddDatumCommand> ||
                          std::is_same_v<T, AddImageCommand> || std::is_same_v<T, AddViewportCommand> ||
                          std::is_same_v<T, AddTableCommand> || std::is_same_v<T, AddMLineCommand>) {
                const EntityHandle h = create_indexed(command);
                push_create_item(c.group, h, command);
                redo_.clear();
                geom_dirty_ = true;
            }
            if constexpr (std::is_same_v<T, EraseCommand>) {
                std::vector<EntityHandle> targets;
                if (c.scope == EraseScope::All) {
                    targets = all_live();
                } else if (const EntityHandle last = most_recent_live(); !last.is_null()) {
                    targets.push_back(last);
                }
                std::vector<Command> gone;
                for (const EntityHandle h : targets) {
                    Command restore = capture_entity(h);
                    gone.push_back(restore);
                    remove_indexed(h);
                    push_erase_item(c.group, h, std::move(restore));
                }
                if (!gone.empty()) {
                    oops_ = std::move(gone); // OOPS brings exactly this set back
                }
                redo_.clear();
                geom_dirty_ = true;
            }
            if constexpr (std::is_same_v<T, ErasePickCommand>) {
                const EntityHandle h = pick_nearest(c.world, c.pick_radius);
                if (!h.is_null()) {
                    Command restore = capture_entity(h);
                    oops_ = {restore};
                    remove_indexed(h);
                    push_erase_item(c.group, h, std::move(restore));
                    redo_.clear();
                    geom_dirty_ = true;
                }
            }
            if constexpr (std::is_same_v<T, UndoLastGroupCommand>) {
                if (c.since != 0 && (undo_.empty() || undo_.back().id < c.since)) {
                    report("Nothing to undo."); // the command's steps changed nothing
                } else {
                    do_undo_group();
                    if (c.reselect && !redo_.empty()) {
                        std::erase_if(selection_, [this](EntityHandle h) { return !store_.is_valid(h); });
                        for (const Item& i : redo_.back().items) {
                            if (!i.is_create && store_.is_valid(i.handle) &&
                                std::find(selection_.begin(), selection_.end(), i.handle) == selection_.end()) {
                                selection_.push_back(i.handle);
                            }
                        }
                    }
                    geom_dirty_ = true;
                }
            }
            if constexpr (std::is_same_v<T, RedoLastGroupCommand>) {
                for (std::uint32_t k = 0; k < std::max<std::uint32_t>(c.count, 1) && !redo_.empty(); ++k) {
                    do_redo_group();
                }
                geom_dirty_ = true;
            }
            if constexpr (std::is_same_v<T, UndoLastOpCommand>) {
                do_undo_op();
                geom_dirty_ = true;
            }
            if constexpr (std::is_same_v<T, SetCursorCommand>) {
                // A pick moves the command on: what was acquired for it is let go.
                const bool extending = c.osnap && (c.snap_mask & snap_bit(SnapType::Extension)) != 0;
                if (!extending || c.has_from != has_from_ ||
                    (c.has_from && length_squared(c.from - from_) > 1e-24)) {
                    ext_paths_.clear();
                }
                cursor_ = c.world;
                pick_radius_ = c.pick_radius;
                osnap_enabled_ = c.osnap;
                snap_mask_ = c.snap_mask;
                has_from_ = c.has_from;
                from_ = c.from;
                if (extending && c.pick_radius > 0.0) {
                    if (const auto path = extension_path_at(store_, grid_, c.world, c.pick_radius)) {
                        const bool known =
                            std::any_of(ext_paths_.begin(), ext_paths_.end(), [&](const ExtensionPath& e) {
                                return length_squared(e.from - path->from) < 1e-18 && e.arc == path->arc;
                            });
                        if (!known) {
                            ext_paths_.push_back(*path);
                            if (ext_paths_.size() > 7) {
                                ext_paths_.erase(ext_paths_.begin());
                            }
                        }
                    }
                }
            }
            if constexpr (std::is_same_v<T, EraseSelectionCommand>) {
                const std::vector<EntityHandle> sel = selection_;
                std::vector<Command> gone;
                for (const EntityHandle h : sel) {
                    if (!store_.is_valid(h)) {
                        continue;
                    }
                    Command restore = capture_entity(h);
                    gone.push_back(restore);
                    remove_indexed(h);
                    push_erase_item(c.group, h, std::move(restore));
                }
                if (!gone.empty()) {
                    oops_ = std::move(gone);
                }
                selection_.clear();
                redo_.clear();
                geom_dirty_ = true;
            }
            if constexpr (std::is_same_v<T, SelectPickCommand>) {
                if (c.announce) {
                    remember_selection_step();
                }
                const EntityHandle picked = pick_nearest(c.world, c.radius);
                // Shift + click takes a selected object out (PICKADD 2), else adds.
                const bool removing = c.remove || (c.toggle && !picked.is_null() && sel_contains(picked));
                if (!c.additive && !c.toggle && !c.remove) {
                    selection_.clear();
                    forget_stretch_windows();
                }
                const std::size_t before = selection_.size();
                // Selection cycling: everything under the aperture, for the UI's list.
                pick_candidates_.clear();
                if (c.cycle) {
                    for (const EntityHandle h : pick_all(c.world, c.radius)) {
                        const EntityProps* p = store_.props(h);
                        const std::string layer =
                            p != nullptr && p->layer < store_.layers().size() ? store_.layers()[p->layer].name : "";
                        pick_candidates_.push_back(
                            {h, std::string(store_.is_wipeout(h) ? "Wipeout" : kind_name(h.kind)) + " (" + layer + ")"});
                    }
                    if (pick_candidates_.size() < 2) {
                        pick_candidates_.clear(); // one object is no choice
                    }
                }
                ++pick_candidates_version_;
                std::vector<EntityHandle> set;
                if (!picked.is_null()) {
                    set.push_back(picked);
                }
                // GROUP: picking a member selects the whole group (PICKSTYLE on).
                if (pickstyle_group_ && !picked.is_null()) {
                    const std::size_t gi = store_.group_of(picked);
                    if (gi != static_cast<std::size_t>(-1) && store_.groups()[gi].selectable) {
                        for (const EntityHandle m : store_.groups()[gi].members) {
                            if (selectable(m) && m != picked) {
                                set.push_back(m);
                            }
                        }
                    }
                }
                for (const EntityHandle h : set) {
                    if (removing) {
                        sel_remove(h);
                    } else {
                        sel_add(h);
                    }
                }
                note_selection_for_windows(); // a picked object moves whole; windows stay
                announce_found(picked.is_null() ? 0 : 1, before, c.additive, removing, c.announce);
            }
            if constexpr (std::is_same_v<T, SelectWindowCommand>) {
                select_window(c.min, c.max, c.crossing, c.additive, c.announce, c.remove);
            }
            if constexpr (std::is_same_v<T, SelectAllCommand>) {
                if (c.announce) {
                    remember_selection_step();
                }
                selection_.clear();
                for (const EntityHandle h : all_live()) {
                    if (selectable(h)) {
                        selection_.push_back(h);
                    }
                }
                forget_stretch_windows(); // nothing was "caught": everything moves whole
                if (c.announce) {
                    report(std::to_string(selection_.size()) + " found.");
                }
            }
            if constexpr (std::is_same_v<T, SelectFenceCommand>) {
                select_where([&](EntityHandle h) { return entity_hits_fence(h, c.points); }, c.remove,
                             c.announce);
            }
            if constexpr (std::is_same_v<T, SelectPolygonCommand>) {
                select_where([&](EntityHandle h) { return entity_hits_polygon(h, c.points, c.crossing); },
                             c.remove, c.announce);
                // A crossing polygon or lasso is kept for STRETCH, as a crossing window is:
                // the vertices inside it are the ones caught.
                if (c.crossing && c.points.size() >= 3) {
                    stretch_polygons_.push_back(c.points);
                    note_selection_for_windows();
                }
            }
            if constexpr (std::is_same_v<T, SelectLastCommand>) {
                const EntityHandle last = most_recent_live();
                select_where([&](EntityHandle h) { return h == last; }, c.remove, c.announce);
            }
            if constexpr (std::is_same_v<T, SelectPreviousCommand>) {
                std::erase_if(previous_selection_, [this](EntityHandle h) { return !store_.is_valid(h); });
                const std::vector<EntityHandle> prev = previous_selection_;
                select_where(
                    [&](EntityHandle h) { return std::find(prev.begin(), prev.end(), h) != prev.end(); },
                    false, c.announce);
            }
            if constexpr (std::is_same_v<T, SelectGroupCommand>) {
                const std::size_t gi = store_.group_index(c.name);
                if (gi == static_cast<std::size_t>(-1)) {
                    report("No group named \"" + c.name + "\".");
                } else {
                    const std::vector<EntityHandle> members = store_.groups()[gi].members;
                    select_where(
                        [&](EntityHandle h) { return std::find(members.begin(), members.end(), h) != members.end(); },
                        c.remove, c.announce);
                }
            }
            if constexpr (std::is_same_v<T, SelectUndoCommand>) {
                if (selection_history_.empty()) {
                    report("Nothing to undo.");
                } else {
                    selection_ = std::move(selection_history_.back());
                    selection_history_.pop_back();
                    prune_selection();
                    note_selection_for_windows();
                    report(std::to_string(selection_.size()) + " total.");
                }
            }
            if constexpr (std::is_same_v<T, SelectHandleCommand>) {
                if (c.announce) {
                    remember_selection_step();
                }
                if (!c.additive) {
                    selection_.clear();
                    forget_stretch_windows();
                }
                const std::size_t before = selection_.size();
                const bool ok = store_.is_valid(c.handle) && selectable(c.handle);
                if (ok) {
                    sel_add(c.handle);
                }
                note_selection_for_windows();
                announce_found(ok ? 1 : 0, before, c.additive, false, c.announce);
            }
            if constexpr (std::is_same_v<T, SelectPreviewCommand>) {
                select_preview(c);
            }
            if constexpr (std::is_same_v<T, SelectSimilarCommand>) {
                select_similar(c.mode);
            }
            if constexpr (std::is_same_v<T, SelectFilterCommand>) {
                select_filter(c);
            }
            if constexpr (std::is_same_v<T, IsolateObjectsCommand>) {
                apply_isolate(c.mode);
            }
            if constexpr (std::is_same_v<T, OopsCommand>) {
                apply_oops(c.group);
            }
            if constexpr (std::is_same_v<T, GroupEditCommand>) {
                apply_group_edit(c);
            }
            if constexpr (std::is_same_v<T, ListGroupsCommand>) {
                list_groups();
            }
            if constexpr (std::is_same_v<T, SetCeltscaleCommand>) {
                current_celtscale_ = c.scale > 0.0 ? c.scale : current_celtscale_;
            }
            if constexpr (std::is_same_v<T, SetLtscaleModesCommand>) {
                store_.set_psltscale(c.psltscale);
                store_.set_msltscale(c.msltscale);
                geom_dirty_ = true; // viewport dashes follow PSLTSCALE at the rebuild
            }
            if constexpr (std::is_same_v<T, MatchPropApplySelectionCommand>) {
                if (!match_source_.has_value()) {
                    report("MATCHPROP: select a source object first.");
                } else {
                    prune_selection();
                    const std::vector<EntityHandle> sel = selection_;
                    std::size_t n = 0;
                    for (const EntityHandle h : sel) {
                        if (!selectable(h) || h == match_source_handle_) {
                            continue;
                        }
                        const Command original = capture_entity(h);
                        Command modified = original;
                        if (match_in_place(modified, c.filter) == 0) {
                            continue;
                        }
                        remove_indexed(h);
                        push_erase_item(c.group, h, original);
                        const EntityHandle nh = create_indexed(modified);
                        push_create_item(c.group, nh, modified);
                        ++n;
                    }
                    selection_.clear();
                    forget_stretch_windows();
                    if (n > 0) {
                        redo_.clear();
                        geom_dirty_ = true;
                        dirty_ = true;
                    }
                    report(n == 0 ? "Nothing to match." : "Properties matched to " + std::to_string(n) + " object(s).");
                }
            }
            if constexpr (std::is_same_v<T, ClearSelectionCommand>) {
                selection_.clear();
                forget_stretch_windows();
            }
            if constexpr (std::is_same_v<T, ChainDimensionCommand>) {
                apply_chain_dimension(c);
            }
            if constexpr (std::is_same_v<T, AreaQueryCommand>) {
                apply_area_query(c);
            }
            if constexpr (std::is_same_v<T, ListQueryCommand>) {
                apply_list_query(c);
            }
            if constexpr (std::is_same_v<T, MeasureQueryCommand>) {
                apply_measure_query(c);
            }
            if constexpr (std::is_same_v<T, MassPropQueryCommand>) {
                apply_massprop();
            }
            if constexpr (std::is_same_v<T, TimeCommand>) {
                apply_time(c.op);
            }
            if constexpr (std::is_same_v<T, StatusQueryCommand>) {
                apply_status(c.modes);
            }
            if constexpr (std::is_same_v<T, SetDrawingPropsCommand>) {
                store_.set_drawing_props(c.summary);
                dirty_ = true;
                geom_dirty_ = true; // republish so the dialog sees them
                report("Drawing properties updated.");
            }
            if constexpr (std::is_same_v<T, StretchSelectionCommand>) {
                apply_stretch(c.delta, c.group);
            }
            if constexpr (std::is_same_v<T, MoveSelectionCommand>) {
                apply_move(c.delta, false, c.group);
            }
            if constexpr (std::is_same_v<T, CopySelectionCommand>) {
                apply_move(c.delta, true, c.group);
            }
            if constexpr (std::is_same_v<T, MirrorSelectionCommand>) {
                apply_mirror(c.a, c.b, c.erase_source, c.group);
            }
            if constexpr (std::is_same_v<T, OffsetPickCommand>) {
                apply_offset_cmd(c);
            }
            if constexpr (std::is_same_v<T, SetMirrtextCommand>) {
                mirrtext_ = c.mirror_text;
            }
            if constexpr (std::is_same_v<T, DimAssocCommand>) {
                apply_dim_assoc(c);
            }
            if constexpr (std::is_same_v<T, DimGripMenuCommand>) {
                apply_dim_grip_menu(c);
            }
            if constexpr (std::is_same_v<T, HatchEditCommand>) {
                apply_hatch_edit(c);
            }
            if constexpr (std::is_same_v<T, ReplaceBlockCommand>) {
                apply_replace_block(c);
            }
            if constexpr (std::is_same_v<T, AttSyncCommand>) {
                apply_attsync(c);
            }
            if constexpr (std::is_same_v<T, DrawOrderCommand>) {
                apply_draw_order(c);
            }
            if constexpr (std::is_same_v<T, SetLayerFiltersCommand>) {
                store_.set_layer_filters(c.filters);
                dirty_ = true;
            }
            if constexpr (std::is_same_v<T, AddPatternCommand>) {
                if (!c.pattern.name.empty() && !c.pattern.lines.empty()) {
                    store_.add_custom_pattern(c.pattern);
                    geom_dirty_ = true; // hatches already named so draw with it now
                }
            }
            if constexpr (std::is_same_v<T, SetCurrentPropsCommand>) {
                current_props_ = c.current;
                current_props_.layer = 0; // the current layer applies at creation
            }
            if constexpr (std::is_same_v<T, XlineOffsetCommand>) {
                apply_xline_offset(c);
            }
            if constexpr (std::is_same_v<T, XlineReferenceCommand>) {
                apply_xline_reference(c);
            }
            if constexpr (std::is_same_v<T, TrimPickCommand>) {
                const EntityHandle target = pick_nearest(c.pick, c.radius);
                apply_trim(c.pick, c.radius, c.group);
                if (c.quick && (trim_outcome_ == TrimOutcome::NoEdge || trim_outcome_ == TrimOutcome::Whole) &&
                    store_.is_valid(target)) {
                    // Quick mode: what cannot be trimmed is deleted (AutoCAD's rule).
                    const Command original = capture_entity(target);
                    remove_indexed(target);
                    push_erase_item(c.group, target, original);
                    std::erase(selection_, target);
                    redo_.clear();
                    geom_dirty_ = true;
                    dirty_ = true;
                    report("Deleted: nothing to trim it to.");
                }
            }
            if constexpr (std::is_same_v<T, JoinPickCommand>) {
                if (c.close && !c.picks.empty()) {
                    join_close(pick_nearest(c.picks.front(), c.radius), c.group);
                } else {
                    apply_join(c.picks, c.radius, c.group, c.polyline);
                }
            }
            if constexpr (std::is_same_v<T, JoinSelectionCommand>) {
                apply_join_selection(c.radius, c.group, c.polyline, c.jointype);
            }
            if constexpr (std::is_same_v<T, HatchFromSelectionCommand>) {
                hatch_extras_ = c.extras;
                apply_hatch_from_selection(c.pattern_name, c.pattern_scale, c.pattern_angle,
                                           c.group, c.color2);
                hatch_extras_ = HatchExtras{};
            }
            if constexpr (std::is_same_v<T, HatchPickPointCommand>) {
                hatch_extras_ = c.extras;
                apply_hatch_pick_point(c.point, c.pattern_name, c.pattern_scale, c.pattern_angle,
                                       c.group, c.color2);
                hatch_extras_ = HatchExtras{};
            }
            if constexpr (std::is_same_v<T, RotateSelectionCommand>) {
                apply_rotate(c.base, c.angle, c.group, c.copy);
            }
            if constexpr (std::is_same_v<T, ScaleSelectionCommand>) {
                apply_scale(c.base, c.factor, c.group, c.copy);
            }
            if constexpr (std::is_same_v<T, ArrayRectCommand>) {
                array_preview_.clear();
                const Vec2 sp = c.auto_spacing ? array_default_spacing() : Vec2{c.dx, c.dy};
                array_changed = apply_array_rect(c.rows, c.cols, sp.x, sp.y, c.angle, c.group);
            }
            if constexpr (std::is_same_v<T, ArrayPathCommand>) {
                array_preview_.clear();
                array_changed = apply_array_path(c);
            }
            if constexpr (std::is_same_v<T, ArrayPreviewCommand>) {
                apply_array_preview(c);
            }
            if constexpr (std::is_same_v<T, DividePathCommand>) {
                apply_divide_measure(c);
            }
            if constexpr (std::is_same_v<T, BreakCommand>) {
                apply_break(c);
            }
            if constexpr (std::is_same_v<T, PurgeCommand>) {
                apply_purge(c);
            }
            if constexpr (std::is_same_v<T, RevcloudObjectCommand>) {
                apply_revcloud_object(c);
            }
            if constexpr (std::is_same_v<T, RevcloudReverseCommand>) {
                apply_revcloud_reverse(c.group);
            }
            if constexpr (std::is_same_v<T, ExplodeSelectionCommand>) {
                apply_explode(c.group, c.burst);
            }
            if constexpr (std::is_same_v<T, AddCircleTangentCommand>) {
                apply_circle_tangent(c);
            }
            if constexpr (std::is_same_v<T, StretchPreviewCommand>) {
                // Preview only: recomputed at the next publish on the scratch store.
                stretch_preview_active_ = c.active && !selection_.empty();
                stretch_preview_delta_ = c.delta;
            }
            if constexpr (std::is_same_v<T, TransformPreviewCommand>) {
                // Preview only: the selection under the transform, rebuilt at each publish.
                transform_preview_active_ =
                    c.active && !selection_.empty() &&
                    (c.kind != TransformPreviewCommand::Kind::Scale || c.param > 0.0);
                transform_preview_ = c;
            }
            if constexpr (std::is_same_v<T, AlignSelectionCommand>) {
                apply_align(c);
            }
            if constexpr (std::is_same_v<T, LengthenCommand>) {
                apply_lengthen(c);
            }
            if constexpr (std::is_same_v<T, ArrayPolarCommand>) {
                array_preview_.clear();
                array_changed = apply_array_polar(c);
            }
            if constexpr (std::is_same_v<T, ExtendPickCommand>) {
                apply_extend(c.pick, c.radius, c.group);
            }
            if constexpr (std::is_same_v<T, FilletPickCommand>) {
                apply_fillet(c.pick1, c.pick2, c.radius, c.pick_radius, c.group, c.trim);
            }
            if constexpr (std::is_same_v<T, ChamferPickCommand>) {
                apply_chamfer(c.pick1, c.pick2, c.dist1, c.dist2, c.pick_radius, c.group, c.trim, c.angle);
            }
            if constexpr (std::is_same_v<T, FilletPolylineCommand>) {
                apply_fillet_polyline(c.pick, c.radius, c.pick_radius, c.group);
            }
            if constexpr (std::is_same_v<T, ChamferPolylineCommand>) {
                apply_chamfer_polyline(c.pick, c.dist1, c.dist2, c.pick_radius, c.group, c.angle);
            }
            if constexpr (std::is_same_v<T, AddObjectDimensionCommand>) {
                apply_object_dimension(c);
            }
            if constexpr (std::is_same_v<T, ResolveDimObjectCommand>) {
                // Non-mutating: resolve def points for the UI placement preview.
                DimData d;
                has_pending_dim_ = resolve_dim_defs(c.type, c.pick1, c.pick2, c.pick_radius, d);
                if (has_pending_dim_) {
                    pending_dim_ = d;
                }
                ++pending_dim_version_;
            }
            if constexpr (std::is_same_v<T, SetViewScaleCommand>) {
                // Zoom-adaptive tessellation: re-tessellate only when the view scale
                // crosses a half-octave bucket (so panning never re-tessellates).
                view_world_per_px_ = c.world_per_px > 0.0 ? c.world_per_px : view_world_per_px_;
                const int bucket =
                    static_cast<int>(std::lround(std::log2(view_world_per_px_) * 2.0));
                if (bucket != tess_bucket_) {
                    tess_bucket_ = bucket;
                    constexpr double kChordPx = 0.3; // target screen-space chord error
                    tess_tolerance_ = std::max(1e-9, kChordPx * view_world_per_px_);
                    geom_dirty_ = true; // force re-tessellation at the new resolution
                }
            }
            if constexpr (std::is_same_v<T, BuildPlotSnapshotCommand>) {
                // Read-only: build a fine-tolerance snapshot into the plot buffer (smooth
                // arcs at any paper scale), then bump the version the UI waits on. The
                // store is never mutated; the live snapshot/triple-buffer is untouched.
                const double tol = c.tolerance > 0.0 ? c.tolerance : kDefaultTessTolerance;
                text::set_field_context(field_context_now());
                // Layers set not to plot, and wipeout frames shown but not plotted, are left
                // out: the plot is built from a copy with them off.
                bool all_plot = store_.wipeout_frames_plot();
                for (const Layer& l : store_.layers()) {
                    all_plot = all_plot && l.plot;
                }
                if (all_plot) {
                    build_render_snapshot(store_, kernel_, plot_snapshot_, tol, store_.ltscale());
                } else {
                    GeometryStore plotted = store_;
                    for (std::size_t li = 0; li < plotted.layers().size(); ++li) {
                        if (!plotted.layers()[li].plot) {
                            Layer l = plotted.layers()[li];
                            l.on = false;
                            plotted.set_layer(static_cast<std::uint16_t>(li), l);
                        }
                    }
                    if (!plotted.wipeout_frames_plot()) {
                        plotted.set_wipeout_frames(false);
                    }
                    build_render_snapshot(plotted, kernel_, plot_snapshot_, tol, store_.ltscale());
                }
                publish_image_defs(plot_snapshot_);
                plot_version_.fetch_add(1, std::memory_order_release);
            }
            if constexpr (std::is_same_v<T, GripDragCommand>) {
                using P = GripDragCommand::Phase;
                if (c.phase == P::Begin) {
                    begin_grip_drag(c);
                } else if (c.phase == P::Move) {
                    grip_pos_ = c.pos; // preview recomputed in rebuild_and_publish
                } else if (c.phase == P::Commit) {
                    grip_pos_ = c.pos;
                    apply_grip_commit(c.group, c.copy);
                    grip_active_ = false;
                } else { // Cancel
                    grip_active_ = false;
                }
            }
            if constexpr (std::is_same_v<T, EditTextContentCommand>) {
                apply_text_edit(c.at, c.pick_radius, c.content, c.group, c.attach);
            }
            if constexpr (std::is_same_v<T, SetPropertyCommand>) {
                apply_set_property(c.id, c.value, c.group);
            }
            if constexpr (std::is_same_v<T, MatchPropPickSourceCommand>) {
                apply_match_pick_source(c.point, c.radius);
            }
            if constexpr (std::is_same_v<T, MatchPropSourceFromSelectionCommand>) {
                apply_match_source_from_selection();
            }
            if constexpr (std::is_same_v<T, MatchPropApplyCommand>) {
                apply_match_apply(c.point, c.radius, c.filter, c.group);
            }
            if constexpr (std::is_same_v<T, SaveDocumentCommand>) {
                ++saves_handled_;
                if (refedit_.bedit) {
                    report("Close the Block Editor (BCLOSE) before saving: the drawing's other objects are hidden while it is open.");
                    return;
                }
                if (!c.dxf) {
                    tick_edit_time(); // TIME: the total editing time and the last-saved time go in the file
                    DrawingTimes t = store_.times();
                    t.updated = now_epoch();
                    store_.set_times(t);
                }
                io::Document doc = io::document_from_store(store_);
                if (c.dxf) {
                    doc.dim_refs = dim_refs_for_dxf();     // AutoCAD's DIMASSOC objects (#59)
                    doc.hatch_refs = hatch_refs_for_dxf(); // and its hatches' boundary objects (#41)
                }
                const io::IoResult r =
                    c.dxf ? io::save_dxf(doc, c.path) : io::save_native(doc, c.path);
                if (r.ok) {
                    if (!c.dxf) dirty_ = false;
                    ++document_version_;
                    // A native save (re)binds the active document's path + tab name; a DXF
                    // export does not change the document's identity.
                    if (!c.dxf && active_idx_ < doc_metas_.size()) {
                        doc_metas_[active_idx_].path = c.path;
                        doc_metas_[active_idx_].name = doc_basename(c.path);
                        doc_metas_[active_idx_].is_dxf_path = false;
                        doc_metas_[active_idx_].disk_stamp = io::file_stamp(c.path);
                        doc_metas_[active_idx_].folder.clear();
                        forget_autosave(doc_metas_[active_idx_]);
                    }
                }
                report(r.message);
            }
            if constexpr (std::is_same_v<T, AutosaveCommand>) {
                autosave(c.folder);
            }
            if constexpr (std::is_same_v<T, OpenDocumentCommand>) {
                if (c.new_tab) {
                    open_into_new_tab(command);
                } else {
                    load_document_replace(command);
                }
            }
            if constexpr (std::is_same_v<T, NewDocumentCommand>) {
                new_document();
            }
            if constexpr (std::is_same_v<T, CreateDocumentCommand>) {
                create_document(c.name);
            }
            if constexpr (std::is_same_v<T, SwitchDocumentCommand>) {
                switch_document(c.id);
            }
            if constexpr (std::is_same_v<T, CloseDocumentCommand>) {
                close_document(c.id);
            }
            if constexpr (std::is_same_v<T, CopyClipboardCommand>) {
                apply_copy_clipboard(c.base);
            }
            if constexpr (std::is_same_v<T, CutClipboardCommand>) {
                apply_cut_clipboard(c.group, c.base);
            }
            if constexpr (std::is_same_v<T, PasteDocumentCommand>) {
                apply_paste_document(c);
            }
            if constexpr (std::is_same_v<T, PastePreviewCommand>) {
                paste_preview_active_ = c.active;
                paste_preview_at_ = c.at;
                geom_dirty_ = true; // republish with (or without) the band
            }
            if constexpr (std::is_same_v<T, TrimPathCommand>) {
                apply_trim_path(c);
            }
            if constexpr (std::is_same_v<T, DimArrangeCommand>) {
                apply_dim_arrange(c);
            }
            if constexpr (std::is_same_v<T, DimEditCommand>) {
                apply_dim_edit(c);
            }
            if constexpr (std::is_same_v<T, SetDimOverrideCommand>) {
                apply_set_dim_override(c);
            }
            if constexpr (std::is_same_v<T, AddCenterMarkCommand>) {
                apply_center_mark(c);
            }
            if constexpr (std::is_same_v<T, ReverseSelectionCommand>) {
                apply_reverse(c);
            }
            if constexpr (std::is_same_v<T, CopyToLayerCommand>) {
                apply_copy_to_layer(c);
            }
            if constexpr (std::is_same_v<T, ChangePropsCommand>) {
                apply_change_props(c);
            }
            if constexpr (std::is_same_v<T, OverkillCommand>) {
                apply_overkill(c);
            }
            if constexpr (std::is_same_v<T, BlendCommand>) {
                apply_blend(c);
            }
            if constexpr (std::is_same_v<T, BoundaryCommand>) {
                apply_boundary(c);
            }
            if constexpr (std::is_same_v<T, CenterlineCommand>) {
                apply_centerline(c);
            }
            if constexpr (std::is_same_v<T, LayerEditCommand>) {
                apply_layer_edit(c);
            }
            if constexpr (std::is_same_v<T, QuickDimCommand>) {
                apply_quick_dim(c);
            }
            if constexpr (std::is_same_v<T, SetDimLayerCommand>) {
                std::optional<std::uint16_t> layer;
                bool ok = true;
                if (c.pick) {
                    const EntityHandle h = pick_nearest(*c.pick, c.radius);
                    const EntityProps* p = h.is_null() ? nullptr : store_.props(h);
                    if (p == nullptr) {
                        report("No object found.");
                        ok = false;
                    } else {
                        layer = p->layer;
                    }
                } else if (!c.name.empty() && c.name != ".") {
                    const std::size_t n = store_.layers().size();
                    for (std::size_t i = 0; i < n && !layer; ++i) {
                        std::string a = store_.layers()[i].name;
                        std::string b = c.name;
                        std::transform(a.begin(), a.end(), a.begin(), [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
                        std::transform(b.begin(), b.end(), b.begin(), [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
                        if (a == b) {
                            layer = static_cast<std::uint16_t>(i);
                        }
                    }
                    if (!layer) {
                        report("Layer \"" + c.name + "\" not found.");
                        ok = false;
                    }
                }
                if (ok) {
                    dim_layer_ = layer;
                    report(layer ? "New dimensions go on layer \"" + store_.layers()[*layer].name + "\"."
                                 : std::string("New dimensions go on the current layer."));
                }
            }
            if constexpr (std::is_same_v<T, FilletPreviewCommand>) {
                fillet_preview_active_ = c.active;
                fillet_preview_ = c;
                geom_dirty_ = true;
            }
            if constexpr (std::is_same_v<T, TrimPreviewCommand>) {
                trim_preview_active_ = c.active;
                trim_preview_ = c;
                geom_dirty_ = true; // republish with (or without) the band
            }
            if constexpr (std::is_same_v<T, HatchPreviewCommand>) {
                if (!c.active) {
                    if (hatch_preview_active_) {
                        hatch_preview_active_ = false;
                        hatch_preview_loops_.clear();
                        geom_dirty_ = true;
                    }
                } else {
                    // The area a pick here fills -- the one shown still, while the cursor is in it
                    // and nothing has changed (the republish below is the one change expected).
                    const bool same = hatch_preview_active_ && !hatch_preview_loops_.empty() &&
                                      hatch_preview_version_ == geom_version_ &&
                                      hatch::point_in_loops(hatch_preview_loops_, c.at);
                    if (!same) {
                        const std::optional<std::vector<std::vector<Vec2>>> loops = boundary_loops(c.at);
                        hatch_preview_loops_ = loops ? *loops : std::vector<std::vector<Vec2>>{};
                        hatch_preview_active_ = true;
                        hatch_preview_version_ = geom_version_ + 1;
                        geom_dirty_ = true;
                    }
                }
            }
            if constexpr (std::is_same_v<T, SetTrimEdgesCommand>) {
                trim_edge_extend_ = c.edge_extend;
                if (c.op == SetTrimEdgesCommand::Op::FromSelection && !selection_.empty()) {
                    trim_edges_ = selection_; // stays selected: the edges show
                    trim_edges_set_ = true;
                } else if (c.op != SetTrimEdgesCommand::Op::EdgeMode) {
                    if (trim_edges_set_) {
                        selection_.clear(); // the chosen edges were showing as the selection
                    }
                    trim_edges_.clear();
                    trim_edges_set_ = false;
                }
                geom_dirty_ = true;
            }
            if constexpr (std::is_same_v<T, PasteClipboardCommand>) {
                apply_paste_clipboard(c.at, c.group, c.at_cursor);
            }
            if constexpr (std::is_same_v<T, AddLayerCommand>) {
                store_.add_layer(c.layer);
                geom_dirty_ = true;
                report("Layer \"" + c.layer.name + "\" added.");
            }
            if constexpr (std::is_same_v<T, SetLayerCommand>) {
                // As -LAYER refuses them: a name another layer has (compared without case),
                // and freezing the current layer.
                Layer l = c.layer;
                if (const Layer* old = store_.layer(c.index); old != nullptr) {
                    if (l.name != old->name) {
                        for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.layers().size()); ++i) {
                            if (i != c.index && same_table_name(store_.layers()[i].name, l.name)) {
                                report("A layer named \"" + l.name + "\" already exists.");
                                l.name = old->name;
                                break;
                            }
                        }
                    }
                    if (l.frozen && !old->frozen && c.index == store_.current_layer()) {
                        report("Cannot freeze the current layer.");
                        l.frozen = false;
                    }
                }
                store_.set_layer(c.index, l);
                geom_dirty_ = true;
                prune_selection();
            }
            if constexpr (std::is_same_v<T, RemoveLayerCommand>) {
                if (store_.remove_layer(c.index)) {
                    forget_layer(c.index);
                    geom_dirty_ = true;
                    report("Layer removed.");
                } else {
                    report("Cannot delete layer 0, the current layer, or a layer with objects.");
                }
            }
            if constexpr (std::is_same_v<T, SetCurrentLayerCommand>) {
                store_.set_current_layer(c.index);
            }
            if constexpr (std::is_same_v<T, SetEntityLayerCommand>) {
                apply_entity_layer(c.index, c.group);
            }
            if constexpr (std::is_same_v<T, LayerToolCommand>) {
                apply_layer_tool(c);
            }
            if constexpr (std::is_same_v<T, SetEntityColorCommand>) {
                apply_entity_color(c.by_layer, c.color, c.group);
            }
            if constexpr (std::is_same_v<T, AddDimStyleCommand>) {
                if (store_.dimstyle_index(c.style.name) != 0xFFFF) {
                    report("Dimension style \"" + c.style.name + "\" already exists.");
                } else {
                    store_.add_dimstyle(c.style);
                    purge_cache_valid_ = false;
                    dirty_ = true;
                    geom_dirty_ = true;
                    report("Dimension style \"" + c.style.name + "\" added.");
                }
            }
            if constexpr (std::is_same_v<T, SetDimStyleCommand>) {
                if (store_.set_dimstyle(c.index, c.style)) {
                    dirty_ = true;
                }
                geom_dirty_ = true; // dims using this style recompute on rebuild
            }
            if constexpr (std::is_same_v<T, SetCurrentDimStyleCommand>) {
                std::uint16_t i = store_.dimstyle_index(c.name);
                if (c.save && !c.name.empty()) {
                    DimStyle st = store_.dimstyles()[store_.current_dimstyle()];
                    st.name = c.name;
                    if (i == 0xFFFF) {
                        i = store_.add_dimstyle(st);
                    } else {
                        store_.set_dimstyle(i, st);
                    }
                }
                if (i == 0xFFFF) {
                    report("Dimension style \"" + c.name + "\" not found.");
                } else {
                    store_.set_current_dimstyle(i);
                    purge_cache_valid_ = false; // the current style is never a purge candidate
                    dirty_ = true;
                    geom_dirty_ = true;
                    report("\"" + store_.dimstyles()[i].name + "\" is now the current dimension style.");
                }
            }
            if constexpr (std::is_same_v<T, RenameDimStyleCommand>) {
                const std::uint16_t i = store_.dimstyle_index(c.from);
                if (i == 0 || i == 0xFFFF) {
                    report(i == 0 ? std::string("Standard keeps its name.") : "Dimension style \"" + c.from + "\" not found.");
                } else if (c.to.empty() || store_.dimstyle_index(c.to) != 0xFFFF) {
                    report("There is already a dimension style called \"" + c.to + "\".");
                } else {
                    DimStyle st = store_.dimstyles()[i];
                    st.name = c.to;
                    store_.set_dimstyle(i, st);
                    purge_cache_valid_ = false;
                    dirty_ = true;
                    report("Dimension style \"" + c.from + "\" renamed to \"" + c.to + "\".");
                }
            }
            if constexpr (std::is_same_v<T, DeleteDimStyleCommand>) {
                const std::uint16_t i = store_.dimstyle_index(c.name);
                if (i != 0xFFFF && store_.remove_dimstyle(i)) {
                    purge_cache_valid_ = false;
                    dirty_ = true;
                    geom_dirty_ = true; // the indices of the styles after it moved
                    report("Dimension style \"" + c.name + "\" deleted.");
                } else {
                    report("Dimension style \"" + c.name + "\" was not deleted: Standard, the current style and a "
                           "style in use stay.");
                }
            }
            if constexpr (std::is_same_v<T, SetDimVarCommand>) {
                const std::uint16_t i = store_.current_dimstyle();
                DimStyle st = store_.dimstyles()[i];
                if (apply_dim_var(st, c.dimvar, c.setting)) {
                    store_.set_dimstyle(i, st);
                    dirty_ = true;
                    geom_dirty_ = true;
                    report(c.dimvar + " set in \"" + st.name + "\".");
                } else {
                    report(c.dimvar + ": that value is not valid.");
                }
            }
            if constexpr (std::is_same_v<T, SetLineweightDisplayCommand>) {
                lineweight_display_ = c.on;
            }
            if constexpr (std::is_same_v<T, SetLtscaleCommand>) {
                store_.set_ltscale(c.scale);
                geom_dirty_ = true; // re-dash all non-continuous entities at rebuild
            }
            if constexpr (std::is_same_v<T, AddPageSetupCommand>) {
                const auto& setup = c.setup;
                const auto& setups = store_.page_setups();
                const auto existing = std::find_if(setups.begin(), setups.end(), [&](const auto& p) { return p.name == setup.name; });
                if (!valid_page_setup(setup)) {
                    report("Page setup needs a name, valid paper size and finite plot settings.");
                } else if (existing != setups.end() && *existing == setup) {
                    report("Page setup \"" + setup.name + "\" is unchanged.");
                } else {
                    if (c.group == 0) undo_.push_back(Group{0, {}});
                    if (existing != setups.end()) {
                        push_erase_item(c.group, EntityHandle::null(), AddPageSetupCommand{*existing});
                    }
                    store_.add_page_setup(setup);
                    push_create_item(c.group, EntityHandle::null(), AddPageSetupCommand{setup});
                    redo_.clear();
                    dirty_ = true;
                    geom_dirty_ = true;
                    page_setup_changed = true;
                    report("Page setup \"" + setup.name + "\" saved.");
                }
            }
            if constexpr (std::is_same_v<T, RemovePageSetupCommand>) {
                const auto& setups = store_.page_setups();
                const auto existing = std::find_if(setups.begin(), setups.end(), [&](const auto& p) { return p.name == c.name; });
                if (existing != setups.end()) {
                    const PageSetup previous = *existing;
                    if (c.group == 0) undo_.push_back(Group{0, {}});
                    push_erase_item(c.group, EntityHandle::null(), AddPageSetupCommand{previous});
                    store_.remove_page_setup(c.name);
                    redo_.clear();
                    dirty_ = true;
                    geom_dirty_ = true;
                    page_setup_changed = true;
                    report("Page setup \"" + c.name + "\" deleted.");
                } else {
                    report("No page setup is called \"" + c.name + "\".");
                }
            }
            if constexpr (std::is_same_v<T, VportsCommand>) {
                using Op = VportsCommand::Op;
                if (c.op == Op::Set) {
                    store_.set_vports(c.tiles, c.active);
                    dirty_ = true;
                    geom_dirty_ = true; // republish the configuration
                    report(c.tiles.size() <= 1 ? "Single viewport."
                                               : std::to_string(c.tiles.size()) + " tiled viewports.");
                } else if (c.op == Op::Sync) {
                    store_.sync_vports(c.tiles, c.active);
                } else if (c.op == Op::Save) {
                    if (c.name.empty()) {
                        report("VPORTS: a configuration needs a name.");
                    } else {
                        store_.save_vports(c.name, c.tiles.empty() ? store_.vports() : c.tiles);
                        dirty_ = true;
                        geom_dirty_ = true;
                        report("Viewport configuration \"" + c.name + "\" saved.");
                    }
                } else if (c.op == Op::Restore) {
                    if (const VportConfig* cfg = store_.saved_vport(c.name)) {
                        store_.set_vports(cfg->tiles, 0);
                        dirty_ = true;
                        geom_dirty_ = true;
                        report("Viewport configuration \"" + c.name + "\" restored.");
                    } else {
                        report("No viewport configuration named \"" + c.name + "\".");
                    }
                } else if (c.op == Op::Delete) {
                    if (store_.remove_saved_vports(c.name)) {
                        dirty_ = true;
                        geom_dirty_ = true;
                        report("Viewport configuration \"" + c.name + "\" deleted.");
                    } else {
                        report("No viewport configuration named \"" + c.name + "\".");
                    }
                } else {
                    std::string names;
                    for (const VportConfig& cfg : store_.saved_vports()) {
                        names += (names.empty() ? "" : ", ") + cfg.name + " (" +
                                 std::to_string(cfg.tiles.size()) + ")";
                    }
                    report(names.empty() ? "No saved viewport configurations."
                                         : "Saved viewport configurations: " + names + ".");
                }
            }
            if constexpr (std::is_same_v<T, SaveNamedViewCommand>) {
                if (!c.view.layer_state.empty()) {
                    // The layer snapshot: the layers as they are now, under the view's own state.
                    apply_layer_state(LayerStateCommand{LayerStateCommand::Op::Save, c.view.layer_state, {}});
                }
                store_.add_named_view(c.view);
                dirty_ = true;
                geom_dirty_ = true; // republish the VIEW table
                report("View \"" + c.view.name + "\" saved.");
            }
            if constexpr (std::is_same_v<T, DeleteNamedViewCommand>) {
                std::string snapshot;
                for (const NamedView& v : store_.named_views()) {
                    snapshot = v.name == c.name ? v.layer_state : snapshot;
                }
                if (!snapshot.empty()) {
                    apply_layer_state(LayerStateCommand{LayerStateCommand::Op::Delete, snapshot, {}}); // its snapshot goes too
                }
                if (store_.remove_named_view(c.name)) {
                    dirty_ = true;
                    geom_dirty_ = true;
                    report("View \"" + c.name + "\" deleted.");
                } else {
                    report("View \"" + c.name + "\" not found.");
                }
            }
            if constexpr (std::is_same_v<T, CreateGroupCommand>) {
                prune_selection();
                if (selection_.empty()) {
                    report("Group: nothing selected.");
                } else {
                    EntityGroup g;
                    g.name = c.name.empty() ? store_.next_group_name() : c.name;
                    g.description = c.description;
                    g.members = selection_;
                    if (!c.name.empty() && store_.group_index(c.name) != static_cast<std::size_t>(-1)) {
                        report("Group \"" + c.name + "\" already exists.");
                    } else {
                        store_.add_group(std::move(g));
                        dirty_ = true;
                        geom_dirty_ = true;
                        report("Group \"" + (c.name.empty() ? store_.groups().back().name : c.name) +
                               "\" has been created.");
                    }
                }
            }
            if constexpr (std::is_same_v<T, UngroupCommand>) {
                std::size_t gi = static_cast<std::size_t>(-1);
                if (c.by_name) {
                    gi = store_.group_index(c.name);
                } else {
                    const EntityHandle h = pick_nearest(c.pick, c.pick_radius);
                    if (!h.is_null()) {
                        gi = store_.group_of(h);
                    }
                }
                if (gi == static_cast<std::size_t>(-1)) {
                    report(c.by_name ? "Ungroup: no group named \"" + c.name + "\"."
                                     : "Ungroup: that object is not in a group.");
                } else {
                    const std::string name = store_.groups()[gi].name;
                    store_.remove_group(gi);
                    dirty_ = true;
                    geom_dirty_ = true;
                    report("Group \"" + name + "\" exploded.");
                }
            }
            if constexpr (std::is_same_v<T, SetPickStyleCommand>) {
                pickstyle_group_ = c.group_select;
                pickstyle_hatch_ = c.hatch_assoc;
                report("PICKSTYLE = " + std::to_string((c.group_select ? 1 : 0) + (c.hatch_assoc ? 2 : 0)) + ".");
            }
            if constexpr (std::is_same_v<T, SetUnitsCommand>) {
                store_.set_units(c.units);
                dirty_ = true;
                geom_dirty_ = true; // republish: the readout and inquiry formats follow
                report(std::string("Units: ") + units::linear_name(c.units.linear) + ", precision " +
                       std::to_string(c.units.linear_precision) + "; angles " +
                       units::angular_name(c.units.angular) + ", precision " +
                       std::to_string(c.units.angular_precision) + ".");
            }
            if constexpr (std::is_same_v<T, AuditCommand>) {
                apply_audit(c.fix);
            }
            if constexpr (std::is_same_v<T, SetTextStyleCommand>) {
                const std::uint16_t i = store_.add_text_style(c.style);
                if (c.make_current) {
                    store_.set_current_text_style(i);
                }
                dirty_ = true;
                geom_dirty_ = true; // texts using the style re-lay-out; the table republishes
                report("\"" + c.style.name + "\" is now the current text style.");
            }
            if constexpr (std::is_same_v<T, DefineBlockCommand>) {
                apply_define_block(c);
            }
            if constexpr (std::is_same_v<T, InsertBlockCommand>) {
                std::uint16_t bi = 0xFFFF;
                for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
                    if (same_table_name(store_.block(i)->name, c.name)) {
                        bi = i;
                    }
                }
                if (bi == 0xFFFF) {
                    report("Block \"" + c.name + "\" not found.");
                } else {
                    // The block's units to the drawing's (a block in millimetres into a drawing in
                    // inches comes in at 1/25.4), as AutoCAD's Block unit scales it.
                    const double f = units::insunits_factor(
                        store_.block(bi)->units, store_.units().insunits != 0 ? store_.units().insunits : insunits_def_target_);
                    AddInsertCommand ins{bi, c.pos, c.scale_x * f, c.scale_y * f, c.rotation, 0, {}, {}};
                    ins.attribs = c.attribs;
                    const Command add = ins;
                    const EntityHandle nh = create_indexed(add);
                    push_create_item(c.group, nh, add);
                    redo_.clear();
                    geom_dirty_ = true;
                    dirty_ = true;
                    report("Inserted \"" + c.name + "\".");
                }
            }
            if constexpr (std::is_same_v<T, WriteBlockCommand>) {
                apply_write_block(c);
            }
            if constexpr (std::is_same_v<T, RegenCommand>) {
                geom_dirty_ = true;
                report("Regenerating model.");
            }
            if constexpr (std::is_same_v<T, PeditCommand>) {
                apply_pedit(c);
            }
            if constexpr (std::is_same_v<T, RefEditCommand>) {
                apply_refedit(c);
            }
            if constexpr (std::is_same_v<T, RefSetCommand>) {
                apply_refset(c);
            }
            if constexpr (std::is_same_v<T, RefCloseCommand>) {
                if (refedit_.bedit) {
                    report("The Block Editor is open: BCLOSE closes it.");
                } else {
                    apply_refclose(c);
                }
            }
            if constexpr (std::is_same_v<T, LayerMergeCommand>) {
                apply_layer_merge(c);
            }
            if constexpr (std::is_same_v<T, BlockEditCommand>) {
                apply_block_edit(c);
            }
            if constexpr (std::is_same_v<T, PolylineVertexCommand>) {
                apply_polyline_vertex(c);
            }
            if constexpr (std::is_same_v<T, AttachImageCommand>) {
                apply_attach_image(c);
            }
            if constexpr (std::is_same_v<T, SetImageClipCommand>) {
                apply_image_clip(c);
            }
            if constexpr (std::is_same_v<T, SetImagePolyClipCommand>) {
                const EntityHandle h = pick_nearest(c.pick, c.pick_radius);
                const ImageData* im = store_.image(h);
                if (im == nullptr) {
                    report("IMAGECLIP: select an image.");
                } else if (c.points.size() < 3) {
                    report("IMAGECLIP: a polygonal boundary needs at least three points.");
                } else {
                    const double cs = std::cos(im->rotation);
                    const double sn = std::sin(im->rotation);
                    std::vector<Vec2> uv;
                    for (const Vec2& p : c.points) {
                        const Vec2 d = p - im->pos;
                        const double lx = d.x * cs + d.y * sn;
                        const double ly = -d.x * sn + d.y * cs;
                        uv.push_back({std::clamp(im->width > 0.0 ? lx / im->width : 0.0, 0.0, 1.0),
                                      std::clamp(im->height > 0.0 ? 1.0 - ly / im->height : 0.0, 0.0, 1.0)});
                    }
                    const Command original = capture_entity(h);
                    AddImageCommand edited = std::get<AddImageCommand>(original);
                    edited.clipped = true;
                    edited.clip_polygon = std::move(uv);
                    remove_indexed(h);
                    push_erase_item(c.group, h, original);
                    const Command add = edited;
                    const EntityHandle nh = create_indexed(add);
                    push_create_item(c.group, nh, add);
                    selection_ = {nh};
                    redo_.clear();
                    geom_dirty_ = true;
                    dirty_ = true;
                    report("Image clipped to the polygon.");
                }
            }
            if constexpr (std::is_same_v<T, CreateViewportCommand>) {
                apply_create_viewport(c);
            }
            if constexpr (std::is_same_v<T, SetViewportViewCommand>) {
                apply_viewport_view(c);
            }
            if constexpr (std::is_same_v<T, SetViewportLayerFreezeCommand>) {
                apply_vplayer(c);
            }
            if constexpr (std::is_same_v<T, SetInsertAttribsCommand>) {
                apply_insert_attribs(c);
            }
            if constexpr (std::is_same_v<T, SetBlockAttDefsCommand>) {
                apply_block_attdefs(c);
            }
            if constexpr (std::is_same_v<T, XrefAttachCommand>) {
                apply_xref_attach(c);
            }
            if constexpr (std::is_same_v<T, XrefReloadCommand>) {
                apply_xref_reload(c);
            }
            if constexpr (std::is_same_v<T, XrefDetachCommand>) {
                apply_xref_detach(c);
            }
            if constexpr (std::is_same_v<T, XrefListCommand>) {
                std::string msg;
                for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
                    const BlockDef* b = store_.block(i);
                    if (!b->xref_path.empty()) {
                        msg += (msg.empty() ? "" : ", ") + b->name + " <- " + b->xref_path;
                    }
                }
                report(msg.empty() ? "No xrefs attached." : "Xrefs: " + msg);
            }
            if constexpr (std::is_same_v<T, EnterMspaceCommand>) {
                if (store_.active_space() == 0) {
                    report("MSPACE works on a layout with a viewport (double-click inside one).");
                } else if (!store_.mspace_viewport().is_null()) {
                    report("Already editing model space through a viewport; PSPACE returns to the sheet.");
                } else {
                    // The viewport under the point (inside it, else its frame within the aperture).
                    EntityHandle target = EntityHandle::null();
                    const auto& vps = store_.viewports();
                    for (std::uint32_t i = 0; i < vps.slot_count(); ++i) {
                        if (!vps.alive(i)) {
                            continue;
                        }
                        const ViewportData& v = vps.data()[i];
                        if (v.props.space() == store_.active_space() &&
                            std::abs(c.pick.x - v.center.x) <= v.width * 0.5 &&
                            std::abs(c.pick.y - v.center.y) <= v.height * 0.5) {
                            target = EntityHandle{i, vps.generations()[i], EntityKind::Viewport};
                        }
                    }
                    if (target.is_null()) {
                        const EntityHandle near = pick_nearest(c.pick, c.pick_radius);
                        if (near.kind == EntityKind::Viewport) {
                            target = near;
                        }
                    }
                    if (target.is_null()) {
                        report("MSPACE: no viewport there.");
                    } else {
                        store_.set_mspace(target, store_.active_space(),
                                          c.paper_px_per_mm > 0.0 ? c.paper_px_per_mm : 1.0);
                        store_.set_active_space(0);
                        selection_.clear();
                        geom_dirty_ = true;
                        report("Model space through the viewport: what you draw and edit is the model; PSPACE "
                               "returns to the sheet with the view you leave.");
                    }
                }
            }
            if constexpr (std::is_same_v<T, LeaveMspaceCommand>) {
                if (store_.mspace_viewport().is_null()) {
                    report("Not editing through a viewport.");
                } else {
                    const double ppm = store_.mspace_paper_px_per_mm();
                    const double scale_mm = (ppm > 0.0 && c.px_per_unit > 0.0) ? c.px_per_unit / ppm : 0.0;
                    if (store_.set_viewport_view(store_.mspace_viewport(), c.view_center, scale_mm)) {
                        dirty_ = true;
                    }
                    store_.set_active_space(store_.mspace_layout());
                    store_.clear_mspace();
                    selection_.clear();
                    geom_dirty_ = true;
                    report("Paper space.");
                }
            }
            if constexpr (std::is_same_v<T, SetActiveSpaceCommand>) {
                std::uint8_t target = c.space;
                if (!c.name.empty()) {
                    target = upper_ascii(c.name) == "MODEL" ? std::uint8_t{0} : std::uint8_t{0xFF};
                    for (const Layout& l : store_.layouts()) {
                        if (upper_ascii(l.name) == upper_ascii(c.name)) {
                            target = l.id;
                        }
                    }
                } else if (c.space == 0xFF) {
                    target = store_.layouts().empty() ? 0xFF : store_.layouts().front().id;
                }
                if (target != 0 && store_.layout_by_id(target) == nullptr) {
                    report("No such layout.");
                } else {
                    store_.clear_mspace(); // a tab switch leaves the viewport edit without a write-back
                    store_.set_active_space(target);
                    prune_selection();
                    selection_.clear();
                    geom_dirty_ = true;
                    const Layout* l = store_.layout_by_id(target);
                    report(target == 0 ? std::string("Model space.")
                                       : "Layout \"" + (l != nullptr ? l->name : std::string()) + "\".");
                }
            }
            if constexpr (std::is_same_v<T, LayoutCommand>) {
                apply_layout(c);
            }
            if constexpr (std::is_same_v<T, SetImageFrameCommand>) {
                store_.set_image_frame(c.mode);
                geom_dirty_ = true;
                dirty_ = true;
                report(c.mode == 0 ? "Image frames hidden."
                       : c.mode == 1 ? "Image frames shown and plotted."
                                     : "Image frames shown on screen only.");
            }
            if constexpr (std::is_same_v<T, SetAttDispCommand>) {
                store_.set_attdisp(c.mode);
                geom_dirty_ = true;
                dirty_ = true;
                report(c.mode == 1   ? "Attributes: all on."
                       : c.mode == 2 ? "Attributes: all off."
                                     : "Attributes: normal (each attribute's own visibility).");
            }
            if constexpr (std::is_same_v<T, SetInsertAttribCommand>) {
                const EntityHandle h = pick_nearest(c.pick, c.pick_radius);
                const InsertData* in = store_.insert(h);
                const BlockDef* bd = in != nullptr ? store_.block(in->block) : nullptr;
                if (bd == nullptr) {
                    report("Select a block reference.");
                } else if (bd->content.attdefs.empty()) {
                    report("That block has no attributes.");
                } else {
                    std::vector<std::string> values = store_.insert_attribs(*in);
                    for (std::size_t i = values.size(); i < bd->content.attdefs.size(); ++i) {
                        values.push_back(bd->content.attdefs[i].def); // still at the default
                    }
                    const auto same_tag = [](std::string_view a, std::string_view b) {
                        if (a.size() != b.size()) {
                            return false;
                        }
                        for (std::size_t i = 0; i < a.size(); ++i) {
                            if (std::toupper(static_cast<unsigned char>(a[i])) !=
                                std::toupper(static_cast<unsigned char>(b[i]))) {
                                return false;
                            }
                        }
                        return true;
                    };
                    bool any = false;
                    for (std::size_t i = 0; i < bd->content.attdefs.size(); ++i) {
                        if (c.tag.empty() || same_tag(bd->content.attdefs[i].tag, c.tag)) {
                            values[i] = c.value;
                            any = true;
                        }
                    }
                    if (!any) {
                        report("No attribute tagged \"" + c.tag + "\" on that block.");
                    } else {
                        // An edit is an erase + create of the reference, so it undoes as one.
                        const Command original = capture_entity(h);
                        remove_indexed(h);
                        push_erase_item(c.group, h, original);
                        AddInsertCommand nc = std::get<AddInsertCommand>(original);
                        nc.attribs = values;
                        const Command add = nc;
                        push_create_item(c.group, create_indexed(add), add);
                        redo_.clear();
                        geom_dirty_ = true;
                        dirty_ = true;
                        report("Attribute updated.");
                    }
                }
            }
            if constexpr (std::is_same_v<T, LayerPreviousCommand>) {
                layerp_changed_ = false;
                if (layerp_.empty()) {
                    report(layerp_mode_ ? "*No previous layer state*" : "LAYERP is not tracking layer changes (LAYERPMODE is off).");
                } else {
                    LayerpState s = std::move(layerp_.back());
                    layerp_.pop_back();
                    restore_layer_settings(s.layers, s.current);
                    layerp_changed_ = true;
                    report("Restored previous layer states.");
                }
            }
            if constexpr (std::is_same_v<T, SetLayerpModeCommand>) {
                if (c.on) {
                    layerp_mode_ = *c.on;
                    if (!layerp_mode_) {
                        layerp_.clear();
                    }
                }
                report(layerp_mode_ ? "LAYERPMODE is on: LAYERP takes back layer changes."
                                    : "LAYERPMODE is off: layer changes are not tracked.");
            }
            if constexpr (std::is_same_v<T, LayerStateCommand>) {
                apply_layer_state(c);
            }
            if constexpr (std::is_same_v<T, FindTextCommand>) {
                if (c.find.empty()) {
                    report("Nothing to find.");
                } else {
                    const auto edit = [&](std::string& s, EntityKind kind) {
                        return static_cast<int>(text::find_replace(s, text_edit_syntax(kind), c.find, c.replace,
                                                                   c.match_case, c.whole_word, c.do_replace));
                    };
                    std::size_t matches = 0;
                    const std::size_t objects = edit_texts(c.selection_only, c.group, c.do_replace, edit, matches);
                    const std::string where = std::to_string(objects) + (objects == 1 ? " object" : " objects");
                    if (objects == 0) {
                        report("No matches found for \"" + c.find + "\".");
                    } else if (c.do_replace) {
                        report("Replaced " + std::to_string(matches) + (matches == 1 ? " match" : " matches") + " in " +
                               where + ".");
                    } else {
                        report("Found " + std::to_string(matches) + (matches == 1 ? " match" : " matches") + " in " +
                               where + "; they are selected.");
                    }
                }
            }
            if constexpr (std::is_same_v<T, FlattenCommand> || std::is_same_v<T, ChangeCommand>) {
                // Each selected object captured, changed, made again; one undo group.
                prune_selection();
                const std::vector<EntityHandle> sel = selection_;
                std::vector<EntityHandle> out;
                std::size_t changed = 0;
                for (const EntityHandle h : sel) {
                    if (!store_.is_valid(h) || !selectable(h)) {
                        continue;
                    }
                    Command cmd = capture_entity(h);
                    bool did = false;
                    std::visit(
                        [&](auto& x) {
                            using X = std::decay_t<decltype(x)>;
                            if constexpr (std::is_same_v<T, FlattenCommand>) {
                                if constexpr (std::is_same_v<X, AddPolylineCommand>) {
                                    did = x.elevation != 0.0 || x.thickness != 0.0;
                                    x.elevation = 0.0;
                                    x.thickness = 0.0;
                                }
                            } else {
                                if constexpr (std::is_same_v<X, AddLineCommand>) {
                                    if (c.point) {
                                        (distance(x.a, *c.point) <= distance(x.b, *c.point) ? x.a : x.b) = *c.point;
                                        did = true;
                                    }
                                } else if constexpr (std::is_same_v<X, AddCircleCommand>) {
                                    if (c.point && distance(x.center, *c.point) > 1e-12) {
                                        x.radius = distance(x.center, *c.point);
                                        did = true;
                                    }
                                } else if constexpr (std::is_same_v<X, AddTextCommand>) {
                                    if (c.text_pos) {
                                        x.pos = *c.text_pos;
                                    }
                                    if (c.text_style) {
                                        x.style = *c.text_style;
                                    }
                                    if (c.text_height && *c.text_height > 0.0) {
                                        x.height = *c.text_height;
                                    }
                                    if (c.text_rotation) {
                                        x.rotation = *c.text_rotation;
                                    }
                                    if (c.text_content) {
                                        x.content = *c.text_content;
                                    }
                                    did = c.text_pos || c.text_style || c.text_height || c.text_rotation || c.text_content;
                                } else if constexpr (std::is_same_v<X, AddInsertCommand>) {
                                    if (c.block_pos) {
                                        x.pos = *c.block_pos;
                                    }
                                    if (c.block_rotation) {
                                        x.rotation = *c.block_rotation;
                                    }
                                    did = c.block_pos || c.block_rotation;
                                }
                            }
                        },
                        cmd);
                    if (!did) {
                        out.push_back(h);
                        continue;
                    }
                    const Command original = capture_entity(h);
                    remove_indexed(h);
                    push_erase_item(c.group, h, original);
                    const EntityHandle nh = create_indexed(cmd);
                    push_create_item(c.group, nh, cmd);
                    out.push_back(nh);
                    ++changed;
                }
                selection_ = out;
                if (changed > 0) {
                    redo_.clear();
                    geom_dirty_ = true;
                    dirty_ = true;
                }
                if constexpr (std::is_same_v<T, FlattenCommand>) {
                    report(std::to_string(changed) + (changed == 1 ? " object flattened." : " objects flattened."));
                } else {
                    report(std::to_string(changed) + (changed == 1 ? " object changed." : " objects changed."));
                }
            }
            if constexpr (std::is_same_v<T, SplineEditCommand>) {
                apply_spline_edit(c);
            }
            if constexpr (std::is_same_v<T, TextMaskCommand>) {
                prune_selection();
                std::size_t made = 0;
                for (const EntityHandle h : std::vector<EntityHandle>(selection_)) {
                    if (h.kind != EntityKind::Text && h.kind != EntityKind::MText && h.kind != EntityKind::AttDef) {
                        continue;
                    }
                    Vec2 lo;
                    Vec2 hi;
                    const EntityProps* p = store_.props(h);
                    if (p == nullptr || !entity_aabb(store_, h, lo, hi)) {
                        continue;
                    }
                    double height = 2.5;
                    if (h.kind == EntityKind::MText) {
                        height = store_.mtext(h)->text.height;
                    } else if (h.kind == EntityKind::Text) {
                        height = store_.text(h)->height;
                    }
                    const double m = std::max(c.offset, 0.0) * height;
                    AddHatchCommand mask;
                    mask.loops = {{{lo.x - m, lo.y - m}, {hi.x + m, lo.y - m}, {hi.x + m, hi.y + m}, {lo.x - m, hi.y + m}}};
                    mask.pattern_name = "WIPEOUT";
                    mask.group = c.group;
                    EntityProps mp = *p;
                    mp.order = p->order > 1 ? p->order - 1 : 0; // just under its text, as AutoCAD puts it
                    mask.props = mp;
                    const Command cmd = mask;
                    push_create_item(c.group, create_indexed(cmd), cmd);
                    ++made;
                }
                if (made > 0) {
                    redo_.clear();
                    geom_dirty_ = true;
                    dirty_ = true;
                }
                report(made == 0 ? std::string("No text selected.")
                                 : std::to_string(made) + (made == 1 ? " text masked." : " texts masked."));
            }
            if constexpr (std::is_same_v<T, DimJogCommand>) {
                const EntityHandle h = pick_nearest(c.pick, c.radius);
                const DimData* dd = h.kind == EntityKind::Dimension ? store_.dimension(h) : nullptr;
                Vec2 fa;
                Vec2 fb;
                if (dd == nullptr || !dim_line_feet(*dd, fa, fb)) {
                    report("Select a linear or aligned dimension.");
                } else if (c.remove && dd->jog < 0.0) {
                    report("That dimension has no jog.");
                } else {
                    const double span = distance(fa, fb);
                    // Enter: midway between the first extension line and the text when the
                    // text is on the line, else the middle of the line (AutoCAD's placement).
                    double t = 0.5;
                    if (c.at && span > 1e-12) {
                        t = std::clamp(dot(*c.at - fa, (fb - fa) / span) / span, 0.0, 1.0);
                    } else if (span > 1e-12) {
                        const DimStyle* st = store_.dimstyle(dd->style);
                        const DimGeometry g =
                            compute_dim_geometry(*dd, st != nullptr ? *st : DimStyle{}, Rgb{}, store_.dim_text_parts(*dd));
                        const double along = dot(g.text_pos - fa, (fb - fa) / span) / span;
                        const double half = (text::text_width(g.label, g.text_height) * 0.5 + g.text_height * 0.4) / span;
                        if (along > 0.0 && along < 1.0 && along - half > 0.0) {
                            t = (along - half) * 0.5;
                        }
                    }
                    Command cmd = capture_entity(h);
                    if (auto* x = std::get_if<AddDimensionCommand>(&cmd)) {
                        x->jog = c.remove ? -1.0 : t;
                        const Command original = capture_entity(h);
                        remove_indexed(h);
                        push_erase_item(c.group, h, original);
                        const EntityHandle nh = create_indexed(cmd);
                        push_create_item(c.group, nh, cmd);
                        redo_.clear();
                        geom_dirty_ = true;
                        dirty_ = true;
                        report(c.remove ? "Jog removed." : "Jog added.");
                    }
                }
            }
            if constexpr (std::is_same_v<T, TextCountCommand>) {
                prune_selection();
                struct Numbered {
                    EntityHandle h;
                    Vec2 at;
                };
                std::vector<Numbered> items;
                for (const EntityHandle h : selection_) {
                    if (h.kind == EntityKind::Text) {
                        items.push_back({h, store_.text(h)->pos});
                    } else if (h.kind == EntityKind::MText) {
                        items.push_back({h, store_.mtext(h)->text.pos});
                    }
                }
                if (c.sort == TextCountCommand::Sort::X) {
                    std::stable_sort(items.begin(), items.end(), [](const Numbered& a, const Numbered& b) { return a.at.x < b.at.x; });
                } else if (c.sort == TextCountCommand::Sort::Y) {
                    std::stable_sort(items.begin(), items.end(), [](const Numbered& a, const Numbered& b) { return a.at.y > b.at.y; });
                }
                std::int64_t n = c.start;
                std::size_t changed = 0;
                std::vector<EntityHandle> made;
                for (const Numbered& it : items) {
                    Command cmd = capture_entity(it.h);
                    std::string* s = nullptr;
                    if (auto* t = std::get_if<AddTextCommand>(&cmd)) {
                        s = &t->content;
                    } else if (auto* m = std::get_if<AddMTextCommand>(&cmd)) {
                        s = &m->content;
                    }
                    const std::string num = std::to_string(n);
                    n += c.step;
                    if (s == nullptr) {
                        continue;
                    }
                    std::string next = *s;
                    switch (c.place) {
                    case TextCountCommand::Place::Overwrite:
                        next = num;
                        break;
                    case TextCountCommand::Place::Prefix:
                        next = num + " " + *s;
                        break;
                    case TextCountCommand::Place::Suffix:
                        next = *s + " " + num;
                        break;
                    case TextCountCommand::Place::Replace:
                        if (!c.find.empty()) {
                            next.clear();
                            for (std::size_t i = 0; i < s->size();) {
                                if (s->compare(i, c.find.size(), c.find) == 0) {
                                    next += num;
                                    i += c.find.size();
                                } else {
                                    next += (*s)[i];
                                    ++i;
                                }
                            }
                        }
                        break;
                    }
                    if (next == *s) {
                        made.push_back(it.h);
                        continue;
                    }
                    *s = next;
                    const Command original = capture_entity(it.h);
                    remove_indexed(it.h);
                    push_erase_item(c.group, it.h, original);
                    const EntityHandle nh = create_indexed(cmd);
                    push_create_item(c.group, nh, cmd);
                    made.push_back(nh);
                    ++changed;
                }
                if (items.empty()) {
                    report("No text selected.");
                } else {
                    selection_ = made;
                    if (changed > 0) {
                        redo_.clear();
                        geom_dirty_ = true;
                        dirty_ = true;
                    }
                    report(std::to_string(changed) + (changed == 1 ? " text numbered." : " texts numbered."));
                }
            }
            if constexpr (std::is_same_v<T, TextFitCommand>) {
                const EntityHandle h = pick_nearest(c.pick, c.radius);
                const TextData* t = h.kind == EntityKind::Text ? store_.text(h) : nullptr;
                if (t == nullptr) {
                    report("Select a single-line text.");
                } else if (t->justify == 3 || t->justify == 5) {
                    // Aligned and Fit text runs between its own two points: those are what
                    // move -- the first to the start, the second to the end along the text.
                    Command cmd = capture_entity(h);
                    auto* x = std::get_if<AddTextCommand>(&cmd);
                    const Vec2 run = x != nullptr ? x->align - x->pos : Vec2{};
                    const double len = length(run);
                    const Vec2 dir = len > 1e-12 ? run / len : Vec2{std::cos(t->rotation), std::sin(t->rotation)};
                    const Vec2 s = x == nullptr ? Vec2{} : (c.start ? *c.start : x->pos);
                    const double w_new = dot(c.end - s, dir);
                    if (x == nullptr || w_new <= 1e-9) {
                        report("The end point must lie past the start of the text.");
                    } else {
                        x->pos = s;
                        x->align = s + dir * w_new;
                        const Command original = capture_entity(h);
                        remove_indexed(h);
                        push_erase_item(c.group, h, original);
                        const EntityHandle nh = create_indexed(cmd);
                        push_create_item(c.group, nh, cmd);
                        selection_.clear();
                        redo_.clear();
                        geom_dirty_ = true;
                        dirty_ = true;
                        report("Text fitted between its two points.");
                    }
                } else {
                    const text::TextFrame f = text::frame_of(store_, *t);
                    const Vec2 dir{std::cos(f.rotation), std::sin(f.rotation)};
                    const Vec2 s = c.start ? *c.start : f.origin;
                    const double w_old = f.width();
                    const double w_new = dot(c.end - s, dir);
                    Command cmd = capture_entity(h);
                    auto* x = std::get_if<AddTextCommand>(&cmd);
                    if (w_old <= 1e-12 || w_new <= 1e-9 || x == nullptr) {
                        report("The end point must lie past the start of the text.");
                    } else {
                        // The justification point keeps its place on the text: along the
                        // baseline in proportion to the new width, across it as it was.
                        const Vec2 delta = x->pos - f.origin;
                        const double along = dot(delta, dir);
                        const Vec2 across = delta - dir * along;
                        x->width_factor *= w_new / w_old;
                        x->pos = s + dir * (along * w_new / w_old) + across;
                        const Command original = capture_entity(h);
                        remove_indexed(h);
                        push_erase_item(c.group, h, original);
                        const EntityHandle nh = create_indexed(cmd);
                        push_create_item(c.group, nh, cmd);
                        selection_.clear();
                        redo_.clear();
                        geom_dirty_ = true;
                        dirty_ = true;
                        char buf[32];
                        std::snprintf(buf, sizeof buf, "%g", x->width_factor);
                        report("Text width factor " + std::string(buf) + ".");
                    }
                }
            }
            if constexpr (std::is_same_v<T, GlobalAttEditCommand>) {
                const auto same = [](std::string_view a, std::string_view b) {
                    return a.size() == b.size() &&
                           std::equal(a.begin(), a.end(), b.begin(), [](char p, char q) {
                               return std::toupper(static_cast<unsigned char>(p)) == std::toupper(static_cast<unsigned char>(q));
                           });
                };
                std::uint16_t block = 0xFFFF;
                EntityHandle picked = EntityHandle::null();
                if (c.pick) {
                    picked = pick_nearest(*c.pick, c.radius);
                    if (const InsertData* in = picked.kind == EntityKind::Insert ? store_.insert(picked) : nullptr) {
                        block = in->block;
                    }
                } else {
                    for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
                        if (same(store_.block(i)->name, c.block)) {
                            block = i;
                        }
                    }
                }
                const BlockDef* bd = block != 0xFFFF ? store_.block(block) : nullptr;
                std::size_t tag_at = 0;
                while (bd != nullptr && tag_at < bd->content.attdefs.size() && !same(bd->content.attdefs[tag_at].tag, c.tag)) {
                    ++tag_at;
                }
                if (bd == nullptr) {
                    report(c.pick ? "Select a block reference." : "Block \"" + c.block + "\" not found.");
                } else if (tag_at >= bd->content.attdefs.size()) {
                    report("Block \"" + bd->name + "\" has no attribute tagged \"" + c.tag + "\".");
                } else {
                    std::vector<EntityHandle> targets;
                    const auto& ins = store_.inserts();
                    for (std::uint32_t i = 0; i < ins.slot_count(); ++i) {
                        if (ins.alive(i) && ins.data()[i].block == block) {
                            const EntityHandle h{i, ins.generations()[i], EntityKind::Insert};
                            if (c.all || h == picked) {
                                targets.push_back(h);
                            }
                        }
                    }
                    std::size_t changed = 0;
                    for (const EntityHandle h : targets) {
                        const Command original = capture_entity(h);
                        AddInsertCommand nc = std::get<AddInsertCommand>(original);
                        for (std::size_t i = nc.attribs.size(); i < bd->content.attdefs.size(); ++i) {
                            nc.attribs.push_back(bd->content.attdefs[i].def); // still at the default
                        }
                        if (nc.attribs[tag_at] == c.value) {
                            continue;
                        }
                        nc.attribs[tag_at] = c.value;
                        remove_indexed(h);
                        push_erase_item(c.group, h, original);
                        const Command add = nc;
                        push_create_item(c.group, create_indexed(add), add);
                        ++changed;
                    }
                    if (changed > 0) {
                        prune_selection();
                        redo_.clear();
                        geom_dirty_ = true;
                        dirty_ = true;
                    }
                    report(std::to_string(changed) + (changed == 1 ? " attribute changed." : " attributes changed."));
                }
            }
            if constexpr (std::is_same_v<T, VpScaleQueryCommand>) {
                EntityHandle target = EntityHandle::null();
                const auto& vps = store_.viewports();
                for (std::uint32_t i = 0; i < vps.slot_count(); ++i) {
                    const ViewportData& v = vps.data()[i];
                    if (vps.alive(i) && v.props.space() == store_.active_space() &&
                        std::abs(c.pick.x - v.center.x) <= v.width * 0.5 && std::abs(c.pick.y - v.center.y) <= v.height * 0.5) {
                        target = EntityHandle{i, vps.generations()[i], EntityKind::Viewport};
                    }
                }
                if (target.is_null()) {
                    const EntityHandle near = pick_nearest(c.pick, c.radius);
                    if (near.kind == EntityKind::Viewport) {
                        target = near;
                    }
                }
                if (store_.active_space() == 0 && store_.mspace_viewport().is_null()) {
                    report("VPSCALE works on a layout: select a viewport there.");
                } else if (target.is_null()) {
                    report("Select a viewport.");
                } else {
                    const double s = vps.data()[target.index].scale;
                    char ratio[32];
                    char scale[32];
                    std::snprintf(ratio, sizeof ratio, "%g", s > 1e-12 ? 1.0 / s : 0.0);
                    std::snprintf(scale, sizeof scale, "%g", s);
                    report("PS:MS == 1:" + std::string(ratio) + "  Viewport Scale = " + std::string(scale));
                }
            }
            if constexpr (std::is_same_v<T, TableStyleCommand>) {
                using Op = TableStyleCommand::Op;
                const std::uint16_t i = store_.table_style_index(c.op == Op::Add ? c.style.name : c.name);
                const std::string quoted = "\"" + (c.op == Op::Add ? c.style.name : c.name) + "\"";
                table_style_changed_ = false;
                if (c.op == Op::Add) {
                    if (c.style.name.empty() || i != 0xFFFF) {
                        report(c.style.name.empty() ? "A table style needs a name." : "Table style " + quoted + " already exists.");
                    } else {
                        store_.add_table_style(c.style);
                        table_style_changed_ = true;
                        report("Table style " + quoted + " added.");
                    }
                } else if (i == 0xFFFF) {
                    report("Table style " + quoted + " not found.");
                } else if (c.op == Op::Modify) {
                    const std::uint16_t clash = store_.table_style_index(c.style.name);
                    if (c.style.name.empty() || (clash != 0xFFFF && clash != i)) {
                        report("Another table style is called \"" + c.style.name + "\".");
                    } else {
                        store_.set_table_style(i, c.style);
                        table_style_changed_ = true;
                        geom_dirty_ = true; // the tables drawn in it change
                        purge_cache_valid_ = false;
                        report("Table style \"" + store_.table_styles()[i].name + "\" changed.");
                    }
                } else if (c.op == Op::SetCurrent) {
                    store_.set_current_table_style(i);
                    table_style_changed_ = true;
                    purge_cache_valid_ = false; // the current style is never a purge candidate
                    report("\"" + store_.table_styles()[i].name + "\" is now the current table style.");
                } else if (store_.remove_table_style(i)) {
                    table_style_changed_ = true;
                    purge_cache_valid_ = false;
                    report("Table style " + quoted + " deleted.");
                } else {
                    report("Table style " + quoted + " cannot be deleted: it is Standard, the current style or in use.");
                }
            }
            if constexpr (std::is_same_v<T, TextExplodeCommand>) {
                prune_selection();
                std::vector<EntityHandle> made;
                std::size_t texts = 0;
                text::TextRunGeometry run;
                for (const EntityHandle h : std::vector<EntityHandle>(selection_)) {
                    const EntityProps* props = store_.props(h);
                    if (props == nullptr) {
                        continue;
                    }
                    std::vector<std::vector<Vec2>> paths; // open: the strokes, chained end to end
                    std::vector<std::vector<Vec2>> rings; // closed: an outline face's glyphs
                    const auto add_segments = [&](const std::vector<Vec2>& segs) {
                        for (std::size_t i = 0; i + 1 < segs.size(); i += 2) {
                            if (!paths.empty() && length_squared(paths.back().back() - segs[i]) < 1e-18) {
                                paths.back().push_back(segs[i + 1]);
                            } else {
                                paths.push_back({segs[i], segs[i + 1]});
                            }
                        }
                    };
                    if (h.kind == EntityKind::Text || h.kind == EntityKind::AttDef) {
                        const TextData& t = h.kind == EntityKind::Text ? *store_.text(h) : store_.attdef(h)->text;
                        const text::TextFrame frame = text::frame_of(store_, t);
                        TextStyle ts = store_.text_style_of(t);
                        ts.width_factor = frame.width_factor;
                        text::text_run_geometry(store_.string_of(t), frame.origin, frame.height, frame.rotation,
                                                text::Justify::Left, store_.font_name(t.font), font_engine_, &ts,
                                                /*outlines=*/true, run);
                        add_segments(run.segments);
                        add_segments(run.bars);
                        rings = std::move(run.rings);
                    } else if (h.kind == EntityKind::MText) {
                        const MTextData* m = store_.mtext(h);
                        const std::string_view fname = store_.font_name(m->text.font);
                        const text::MTextLayout lay =
                            text::layout_mtext(m->text, store_.string_of(m->text), font_engine_, fname);
                        add_segments(lay.segments);
                        if (font_engine_ != nullptr && font_engine_->is_outline_font(fname)) {
                            for (const text::MTextLine& line : lay.lines) {
                                font_engine_->glyph_outlines(fname, line.text, line.origin, m->text.height,
                                                             m->text.rotation, rings);
                            }
                        }
                    } else {
                        continue;
                    }
                    if (paths.empty() && rings.empty()) {
                        continue; // nothing drawn (blank text): left as it is
                    }
                    ++texts;
                    const EntityProps p = *props;
                    for (std::vector<Vec2>& pts : paths) {
                        const Command pl = AddPolylineCommand{std::move(pts), false, c.group, p};
                        const EntityHandle nh = create_indexed(pl);
                        push_create_item(c.group, nh, pl);
                        made.push_back(nh);
                    }
                    for (std::vector<Vec2>& ring : rings) {
                        if (ring.size() < 3) {
                            continue;
                        }
                        const Command pl = AddPolylineCommand{std::move(ring), true, c.group, p};
                        const EntityHandle nh = create_indexed(pl);
                        push_create_item(c.group, nh, pl);
                        made.push_back(nh);
                    }
                    const Command original = capture_entity(h);
                    remove_indexed(h);
                    push_erase_item(c.group, h, original);
                }
                if (texts == 0) {
                    report("No text selected.");
                } else {
                    selection_ = made;
                    redo_.clear();
                    geom_dirty_ = true;
                    dirty_ = true;
                    report(std::to_string(texts) + (texts == 1 ? " text" : " texts") + " exploded into " +
                           std::to_string(made.size()) + (made.size() == 1 ? " polyline." : " polylines."));
                }
            }
            if constexpr (std::is_same_v<T, DimInspectCommand>) {
                prune_selection();
                std::vector<EntityHandle> made;
                std::size_t dims = 0;
                for (const EntityHandle h : std::vector<EntityHandle>(selection_)) {
                    const DimData* dd = h.kind == EntityKind::Dimension ? store_.dimension(h) : nullptr;
                    if (dd == nullptr) {
                        continue;
                    }
                    ++dims;
                    if (c.remove && dd->inspect == 0) {
                        made.push_back(h);
                        continue;
                    }
                    Command cmd = capture_entity(h);
                    if (auto* x = std::get_if<AddDimensionCommand>(&cmd)) {
                        x->inspect = static_cast<std::uint8_t>(c.remove ? 0 : std::clamp<int>(c.shape, 1, 3));
                        x->inspect_label = c.remove ? std::string() : c.label;
                        x->inspect_rate = c.remove ? std::string() : c.rate;
                        const Command original = capture_entity(h);
                        remove_indexed(h);
                        push_erase_item(c.group, h, original);
                        const EntityHandle nh = create_indexed(cmd);
                        push_create_item(c.group, nh, cmd);
                        made.push_back(nh);
                    }
                }
                if (dims == 0) {
                    report("No dimensions selected.");
                } else {
                    selection_ = made;
                    redo_.clear();
                    geom_dirty_ = true;
                    dirty_ = true;
                    const std::string n = std::to_string(dims) + (dims == 1 ? " dimension." : " dimensions.");
                    report(c.remove ? "Inspection removed from " + n
                                    : std::to_string(dims) + (dims == 1 ? " inspection dimension." : " inspection dimensions."));
                }
            }
            if constexpr (std::is_same_v<T, HatchBoundaryCommand>) {
                prune_selection();
                std::size_t made = 0;
                for (const EntityHandle h : std::vector<EntityHandle>(selection_)) {
                    if (h.kind != EntityKind::Hatch || !store_.is_valid(h)) {
                        continue;
                    }
                    const HatchData* hd = store_.hatch(h);
                    for (const std::vector<Vec2>& loop : store_.hatch_loops(*hd)) {
                        if (loop.size() < 3) {
                            continue;
                        }
                        const Command pl = AddPolylineCommand{loop, true, c.group, hd->props};
                        push_create_item(c.group, create_indexed(pl), pl);
                        ++made;
                    }
                }
                if (made > 0) {
                    redo_.clear();
                    geom_dirty_ = true;
                    dirty_ = true;
                }
                report(made == 0 ? std::string("No hatch selected.")
                                 : std::to_string(made) + (made == 1 ? " boundary created." : " boundaries created."));
            }
            if constexpr (std::is_same_v<T, MLeaderAlignCommand>) {
                using Mode = MLeaderAlignCommand::Mode;
                // The text, and the landing (a level last segment) with it, moved by `delta`;
                // the arrowhead and the rest of the leader stay.
                const auto shift = [](AddMLeaderCommand& m, Vec2 delta) {
                    const std::size_t n = m.vertices.size();
                    const bool landing = n >= 3 && std::abs(m.vertices[n - 1].y - m.vertices[n - 2].y) < 1e-9;
                    m.vertices[n - 1] += delta;
                    if (landing) {
                        m.vertices[n - 2] += delta;
                    }
                    m.block.pos += delta;
                };
                // The last leader segment (before the landing, if any): where it starts and ends.
                const auto has_landing = [](const std::vector<Vec2>& v) {
                    const std::size_t n = v.size();
                    return n >= 3 && std::abs(v[n - 1].y - v[n - 2].y) < 1e-9;
                };
                const auto segment_start = [&](const std::vector<Vec2>& v) {
                    const std::size_t n = v.size();
                    return has_landing(v) ? v[n - 3] : (n >= 2 ? v[n - 2] : v[0]);
                };
                const auto segment_end = [&](const std::vector<Vec2>& v) {
                    return has_landing(v) ? v[v.size() - 2] : v.back();
                };
                // How far the text reaches along `d`.
                const auto extent = [this](const AddMLeaderCommand& m, Vec2 d) {
                    const text::MTextLayout lay =
                        text::layout_mtext(m.block, m.content, font_engine_, m.font);
                    return std::abs(d.x) * (lay.max.x - lay.min.x) + std::abs(d.y) * (lay.max.y - lay.min.y);
                };
                prune_selection();
                const EntityHandle base = c.mode == Mode::Distribute ? EntityHandle::null() : pick_nearest(c.base_pick, c.radius);
                std::vector<std::pair<EntityHandle, Command>> items;
                for (const EntityHandle h : selection_) {
                    if (h == base || h.kind != EntityKind::MLeader || !selectable(h)) {
                        continue;
                    }
                    Command cmd = capture_entity(h);
                    if (const auto* m = std::get_if<AddMLeaderCommand>(&cmd); m != nullptr && !m->vertices.empty()) {
                        items.emplace_back(h, std::move(cmd));
                    }
                }
                std::vector<Vec2> deltas(items.size(), Vec2{});
                const auto anchor_of = [&](std::size_t i) { return std::get<AddMLeaderCommand>(items[i].second).vertices.back(); };
                bool ok = true;
                if (c.mode == Mode::Distribute) {
                    const Vec2 span = c.to - c.from;
                    const double len = length(span);
                    if (len < 1e-12 || items.empty()) {
                        ok = false;
                        report("Specify two points apart, and select multileaders.");
                    } else {
                        const Vec2 d = span / len;
                        std::vector<std::size_t> order(items.size());
                        for (std::size_t i = 0; i < order.size(); ++i) {
                            order[i] = i;
                        }
                        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
                            return dot(anchor_of(a) - c.from, d) < dot(anchor_of(b) - c.from, d);
                        });
                        const double n = static_cast<double>(order.size());
                        for (std::size_t k = 0; k < order.size(); ++k) {
                            const double f = n > 1.0 ? static_cast<double>(k) / (n - 1.0) : 0.0;
                            deltas[order[k]] = c.from + span * f - anchor_of(order[k]);
                        }
                    }
                } else if (base.is_null() || base.kind != EntityKind::MLeader) {
                    ok = false;
                    report("Select a multileader to align to.");
                } else {
                    const Command base_cmd = capture_entity(base);
                    const auto& bm = std::get<AddMLeaderCommand>(base_cmd);
                    const Vec2 origin = bm.vertices.empty() ? c.base_pick : bm.vertices.back();
                    if (c.mode == Mode::Parallel) {
                        const Vec2 bd = normalized(segment_end(bm.vertices) - segment_start(bm.vertices));
                        for (std::size_t i = 0; i < items.size(); ++i) {
                            const auto& m = std::get<AddMLeaderCommand>(items[i].second);
                            const Vec2 s0 = segment_start(m.vertices);
                            const Vec2 s1 = segment_end(m.vertices);
                            deltas[i] = s0 + bd * length(s1 - s0) - s1;
                        }
                    } else if (length(c.toward - origin) <= 1e-12) {
                        ok = false;
                        report("Specify a direction away from the multileader.");
                    } else {
                        const Vec2 d = normalized(c.toward - origin);
                        if (c.mode == Mode::Spacing) {
                            // One after another along the line from the base, `spacing` apart.
                            std::vector<std::size_t> order(items.size());
                            for (std::size_t i = 0; i < order.size(); ++i) {
                                order[i] = i;
                            }
                            std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
                                return dot(anchor_of(a) - origin, d) < dot(anchor_of(b) - origin, d);
                            });
                            double at = 0.0;
                            double prev = extent(bm, d);
                            for (const std::size_t i : order) {
                                const auto& m = std::get<AddMLeaderCommand>(items[i].second);
                                at += prev + c.spacing;
                                prev = extent(m, d);
                                deltas[i] = origin + d * at - anchor_of(i);
                            }
                        } else {
                            for (std::size_t i = 0; i < items.size(); ++i) {
                                deltas[i] = origin + d * dot(anchor_of(i) - origin, d) - anchor_of(i);
                            }
                        }
                    }
                }
                std::size_t moved = 0;
                if (ok) {
                    std::vector<EntityHandle> made;
                    for (std::size_t i = 0; i < items.size(); ++i) {
                        if (length(deltas[i]) < 1e-12) {
                            made.push_back(items[i].first);
                            continue;
                        }
                        Command cmd = items[i].second;
                        shift(std::get<AddMLeaderCommand>(cmd), deltas[i]);
                        const EntityHandle h = items[i].first;
                        const Command original = capture_entity(h);
                        remove_indexed(h);
                        push_erase_item(c.group, h, original);
                        const EntityHandle nh = create_indexed(cmd);
                        push_create_item(c.group, nh, cmd);
                        made.push_back(nh);
                        ++moved;
                    }
                    if (moved > 0) {
                        selection_ = made;
                        redo_.clear();
                        geom_dirty_ = true;
                        dirty_ = true;
                    }
                    report(std::to_string(moved) + (moved == 1 ? " multileader aligned." : " multileaders aligned."));
                }
            }
            if constexpr (std::is_same_v<T, ScaleDrawingCommand>) {
                if (c.factor > 0.0 && std::isfinite(c.factor) && c.factor != 1.0) {
                    std::size_t n = 0;
                    for (const EntityHandle h : all_live()) {
                        const EntityProps* p = store_.props(h);
                        if (p == nullptr || p->space() != 0) {
                            continue; // model space only: a layout's sheet keeps its size
                        }
                        Command scaled = capture_entity(h);
                        scale_cmd(scaled, Vec2{}, c.factor);
                        const Command original = capture_entity(h);
                        remove_indexed(h);
                        push_erase_item(c.group, h, original);
                        const EntityHandle nh = create_indexed(scaled);
                        push_create_item(c.group, nh, scaled);
                        ++n;
                    }
                    store_.set_limits(store_.limits_min() * c.factor, store_.limits_max() * c.factor, store_.limits_on());
                    selection_.clear();
                    redo_.clear();
                    geom_dirty_ = true;
                    dirty_ = true;
                    char buf[96];
                    std::snprintf(buf, sizeof(buf), "%zu objects scaled by %g.", n, c.factor);
                    report(buf);
                }
            }
            if constexpr (std::is_same_v<T, PropsFromPickCommand>) {
                if (c.restore) {
                    if (props_saved_) {
                        current_props_ = props_saved_->first;
                        if (props_saved_->second < store_.layers().size()) {
                            store_.set_current_layer(props_saved_->second);
                        }
                        props_saved_.reset();
                    }
                } else if (const EntityHandle h = pick_nearest(c.pick, c.radius); !h.is_null()) {
                    if (const EntityProps* p = store_.props(h)) {
                        if (!props_saved_) {
                            props_saved_ = std::make_pair(current_props_, store_.current_layer());
                        }
                        current_props_ = *p;
                        current_props_.layer = 0; // the current layer applies at creation
                        if (p->layer < store_.layers().size() && !store_.layers()[p->layer].frozen) {
                            store_.set_current_layer(p->layer);
                        }
                        geom_dirty_ = true;
                    }
                } else {
                    report("Nothing under the pick.");
                }
            }
            if constexpr (std::is_same_v<T, TextCaseCommand>) {
                using M = TextCaseCommand::Mode;
                text::CaseChange mode = text::CaseChange::Upper;
                switch (c.mode) {
                case M::Sentence: mode = text::CaseChange::Sentence; break;
                case M::Lower: mode = text::CaseChange::Lower; break;
                case M::Upper: mode = text::CaseChange::Upper; break;
                case M::Title: mode = text::CaseChange::Title; break;
                case M::Toggle: mode = text::CaseChange::Toggle; break;
                }
                const auto edit = [mode](std::string& s, EntityKind kind) {
                    return text::change_case(s, text_edit_syntax(kind), mode) ? 1 : 0;
                };
                std::size_t changed = 0;
                const std::size_t objects = edit_texts(true, c.group, true, edit, changed);
                report(objects == 0 ? std::string("No text changed.")
                                    : std::to_string(objects) + (objects == 1 ? " text object changed." : " text objects changed."));
            }

            if constexpr (std::is_same_v<T, SetWipeoutFramesCommand>) {
                store_.set_wipeout_frames(c.on);
                store_.set_wipeout_frames_plot(c.plot);
                dirty_ = true;
                geom_dirty_ = true;
                report(!c.on ? "Wipeout frames off." : c.plot ? "Wipeout frames on." : "Wipeout frames shown, not plotted.");
            }
            if constexpr (std::is_same_v<T, SetFillModeCommand>) {
                apply_fillmode(c.on);
            }
            if constexpr (std::is_same_v<T, ExportDimStylesCommand>) {
                // The file's first style is a placeholder (a drawing's first is always read
                // as Standard); the styles exported follow it, each by its own name.
                io::Document doc;
                doc.dimstyles.assign(1, DimStyle{"Standard"});
                for (const DimStyle& ds : store_.dimstyles()) {
                    if (c.names.empty() || glob_match(c.names, ds.name)) {
                        doc.dimstyles.push_back(ds);
                    }
                }
                if (doc.dimstyles.size() == 1) {
                    report("No dimension style is called \"" + c.names + "\".");
                } else if (const io::IoResult r = io::save_native(doc, c.path); !r.ok) {
                    report("DIMEX: " + r.message);
                } else {
                    const std::size_t n = doc.dimstyles.size() - 1;
                    report(std::to_string(n) + (n == 1 ? " dimension style" : " dimension styles") + " exported to " +
                           c.path + ".");
                }
            }
            if constexpr (std::is_same_v<T, ImportDimStylesCommand>) {
                io::Document doc;
                if (const io::IoResult r = io::load_native(c.path, doc); !r.ok) {
                    report("DIMIM: " + r.message);
                } else {
                    std::size_t added = 0;
                    std::size_t replaced = 0;
                    std::size_t kept = 0;
                    for (std::size_t k = 1; k < doc.dimstyles.size(); ++k) { // [0]: DIMEX's placeholder
                        const DimStyle& ds = doc.dimstyles[k];
                        const std::uint16_t i = store_.dimstyle_index(ds.name);
                        if (i == 0xFFFF) {
                            store_.add_dimstyle(ds);
                            ++added;
                        } else if (c.overwrite) {
                            store_.set_dimstyle(i, ds);
                            ++replaced;
                        } else {
                            ++kept;
                        }
                    }
                    if (added + replaced > 0) {
                        purge_cache_valid_ = false;
                        geom_dirty_ = true; // dimensions in a replaced style are drawn again
                    }
                    report(std::to_string(added) + " added, " + std::to_string(replaced) + " overwritten, " +
                           std::to_string(kept) + " kept as they were.");
                }
            }
            if constexpr (std::is_same_v<T, NestedCopyCommand>) {
                const EntityHandle h = pick_nearest(c.pick, c.radius);
                if (h.kind != EntityKind::Insert) {
                    report("Select an object inside a block reference.");
                } else {
                    selection_ = {h};
                    apply_explode(c.group, false, &c);
                }
            }
            if constexpr (std::is_same_v<T, DataExtractCommand>) {
                // The rows: (name, the values in tag order) -> count, in first-seen order.
                std::vector<std::string> tags;
                std::unordered_set<std::string> seen_tags;
                using RowKey = std::pair<std::string, std::vector<std::pair<std::string, std::string>>>;
                std::vector<std::pair<RowKey, int>> rows;
                std::map<RowKey, std::size_t> row_index;
                std::vector<EntityHandle> refs;
                if (c.all) {
                    refs = all_live();
                } else {
                    prune_selection();
                    refs = selection_;
                }
                for (const EntityHandle h : refs) {
                    const InsertData* in = h.kind == EntityKind::Insert ? store_.insert(h) : nullptr;
                    const BlockDef* bd = in != nullptr ? store_.block(in->block) : nullptr;
                    if (bd == nullptr || bd->name.starts_with("*")) {
                        continue; // anonymous blocks (dimensions, hatches from DXF) are not parts
                    }
                    const std::vector<std::string> values = store_.insert_attribs(*in);
                    std::vector<std::pair<std::string, std::string>> attrs;
                    for (std::size_t i = 0; i < bd->content.attdefs.size(); ++i) {
                        const std::string& tag = bd->content.attdefs[i].tag;
                        attrs.emplace_back(tag, i < values.size() ? values[i] : bd->content.attdefs[i].def);
                        if (seen_tags.insert(tag).second) {
                            tags.push_back(tag);
                        }
                    }
                    auto key = std::make_pair(bd->name, std::move(attrs));
                    const auto [it, inserted] = row_index.try_emplace(key, rows.size());
                    if (inserted) {
                        rows.emplace_back(std::move(key), 1);
                    } else {
                        ++rows[it->second].second;
                    }
                }
                if (rows.empty()) {
                    report("No block references to extract.");
                } else {
                    // The table of cells: Count, Name, then each tag.
                    std::vector<std::vector<std::string>> grid;
                    std::vector<std::string> head{"Count", "Name"};
                    head.insert(head.end(), tags.begin(), tags.end());
                    grid.push_back(head);
                    for (const auto& [key, count] : rows) {
                        std::vector<std::string> line{std::to_string(count), key.first};
                        std::map<std::string, std::string> values;
                        for (const auto& [tag, value] : key.second) values.try_emplace(tag, value);
                        for (const std::string& tag : tags) {
                            const auto value = values.find(tag);
                            line.push_back(value != values.end() ? value->second : std::string());
                        }
                        grid.push_back(std::move(line));
                    }
                    std::string said = std::to_string(rows.size()) + (rows.size() == 1 ? " row" : " rows") + " extracted";
                    if (!c.path.empty()) {
                        const auto result = io::save_csv(c.path, grid);
                        said += result.ok ? " to " + c.path : " -- " + c.path + " could not be written";
                    }
                    if (c.table_at && !table_grid_fits(grid)) {
                        said += "; no table created because the result exceeds 65,535 rows or columns";
                        if (c.path.empty()) said += ". Choose File output or extract fewer objects";
                        report(said + ".");
                        return;
                    }
                    if (c.table_at) {
                        const std::size_t ncols = head.size();
                        AddTableCommand t;
                        t.rows = static_cast<std::uint16_t>(grid.size());
                        t.cols = static_cast<std::uint16_t>(ncols);
                        t.has_header = true;
                        t.pos = *c.table_at;
                        t.style = store_.current_table_style();
                        t.group = c.group;
                        for (std::size_t col = 0; col < ncols; ++col) {
                            std::size_t longest = 4;
                            for (const auto& line : grid) {
                                longest = std::max(longest, line[col].size());
                            }
                            t.col_widths.push_back(2.5 * 0.8 * static_cast<double>(longest) + 4.0);
                        }
                        t.row_heights.assign(grid.size(), 9.0);
                        for (const auto& line : grid) {
                            for (const std::string& v : line) {
                                t.cells.push_back(TableCell{});
                                t.texts.push_back(v);
                            }
                        }
                        const Command add = t;
                        push_create_item(c.group, create_indexed(add), add);
                        redo_.clear();
                        geom_dirty_ = true;
                        dirty_ = true;
                        table_changed = true;
                        said += c.path.empty() ? " into a table" : ", and into a table";
                    }
                    report(said + ".");
                }
            }
            if constexpr (std::is_same_v<T, RenameObjectCommand>) {
                using K = RenameObjectCommand::Kind;
                static constexpr const char* kWhat[6] = {"Block", "Dimension style", "Layer", "Text style",
                                                         "Table style", "View"};
                bool ok = false;
                if (!c.to.empty() && c.to != c.from) {
                    switch (c.kind) {
                    case K::Block:
                        ok = store_.rename_block(c.from, c.to);
                        break;
                    case K::TextStyle:
                        ok = store_.rename_text_style(c.from, c.to);
                        break;
                    case K::View:
                        ok = store_.rename_named_view(c.from, c.to);
                        break;
                    case K::Layer: {
                        const auto& ls = store_.layers();
                        std::size_t at = ls.size();
                        bool taken = false;
                        for (std::size_t i = 0; i < ls.size(); ++i) {
                            at = ls[i].name == c.from ? i : at;
                            taken = taken || ls[i].name == c.to;
                        }
                        if (at != 0 && at < ls.size() && !taken) {
                            Layer l = ls[at];
                            l.name = c.to;
                            store_.set_layer(static_cast<std::uint16_t>(at), l);
                            ok = true;
                        }
                        break;
                    }
                    case K::DimStyle: {
                        const std::uint16_t i = store_.dimstyle_index(c.from);
                        if (i != 0 && i != 0xFFFF && store_.dimstyle_index(c.to) == 0xFFFF) {
                            DimStyle st = store_.dimstyles()[i];
                            st.name = c.to;
                            ok = store_.set_dimstyle(i, st);
                        }
                        break;
                    }
                    case K::TableStyle: {
                        const std::uint16_t i = store_.table_style_index(c.from);
                        if (i != 0 && i != 0xFFFF && store_.table_style_index(c.to) == 0xFFFF) {
                            TableStyle st = store_.table_styles()[i];
                            st.name = c.to;
                            ok = store_.set_table_style(i, st);
                        }
                        break;
                    }
                    }
                }
                const std::string what = kWhat[static_cast<int>(c.kind)];
                if (ok) {
                    dirty_ = true;
                    geom_dirty_ = true;
                    purge_cache_valid_ = false;
                    report(what + " \"" + c.from + "\" renamed to \"" + c.to + "\".");
                } else {
                    report(what + " \"" + c.from + "\" was not renamed: there is none by that name, \"" + c.to +
                           "\" is taken, or it keeps its name.");
                }
            }
            if constexpr (std::is_same_v<T, UpdateFieldsCommand>) {
                prune_selection();
                std::size_t found = 0;
                const auto count = [&found](std::string_view s) {
                    for (std::size_t at = s.find("%<"); at != std::string_view::npos; at = s.find("%<", at + 2)) {
                        ++found;
                    }
                };
                for (const EntityHandle h : selection_) {
                    if (h.kind == EntityKind::Text) {
                        count(store_.string_of(*store_.text(h)));
                    } else if (h.kind == EntityKind::MText) {
                        count(store_.string_of(store_.mtext(h)->text));
                    } else if (h.kind == EntityKind::Insert) {
                        for (const std::string& v : store_.insert_attribs(*store_.insert(h))) {
                            count(v);
                        }
                    } else if (h.kind == EntityKind::Table) {
                        for (const TableCell& cell : store_.table_cells(*store_.table(h))) {
                            count(store_.string_of(cell));
                        }
                    }
                }
                geom_dirty_ = true; // worked out again as the drawing is drawn
                report(std::to_string(found) + " field(s) found. " + std::to_string(found) + " field(s) updated.");
            }
            if constexpr (std::is_same_v<T, ToggleFramesCommand>) {
                const bool on = !store_.wipeout_frames();
                store_.set_wipeout_frames(on);
                store_.set_image_frame(on ? 1 : 0);
                dirty_ = true;
                geom_dirty_ = true;
                report(on ? "IMAGE/WIPEOUT frames are toggled ON." : "IMAGE/WIPEOUT frames are toggled OFF.");
            }
            if constexpr (std::is_same_v<T, SetPointDisplayCommand>) {
                store_.set_point_display(c.mode, c.size);
                geom_dirty_ = true; // the points are drawn again
                char buf[96];
                std::snprintf(buf, sizeof(buf), "PDMODE=%u  PDSIZE=%.4f", static_cast<unsigned>(c.mode), c.size);
                report(buf);
            }
            if constexpr (std::is_same_v<T, SetInsBaseCommand>) {
                store_.set_insbase(c.base);
                geom_dirty_ = true; // the snapshot carries it
            }
            if constexpr (std::is_same_v<T, LoadBlockFileCommand>) {
                apply_load_block_file(c);
            }
            if constexpr (std::is_same_v<T, SetDataLinkCommand>) {
                apply_set_data_link(c);
            }
            if constexpr (std::is_same_v<T, DimBreakCommand>) {
                apply_dim_break(c);
            }
            if constexpr (std::is_same_v<T, SetLayoutPageCommand>) {
                const PageSetup* ps = nullptr;
                for (const PageSetup& p : store_.page_setups()) {
                    ps = p.name == c.setup ? &p : ps;
                }
                Layout* l = store_.active_space() != 0 ? store_.mutable_layout(store_.active_space()) : nullptr;
                if (ps == nullptr) {
                    report("No page setup is called \"" + c.setup + "\".");
                } else if (l == nullptr) {
                    report("A page setup is given to a layout: make a layout current first.");
                } else {
                    l->page = *ps;
                    geom_dirty_ = true; // the sheet takes the new paper
                    dirty_ = true;
                    report("Page setup \"" + c.setup + "\" is current for layout \"" + l->name + "\".");
                }
            }
            if constexpr (std::is_same_v<T, MLeaderStyleCommand>) {
                using Op = MLeaderStyleCommand::Op;
                std::vector<MLeaderStyle> styles = store_.mleader_styles();
                const std::uint16_t i = store_.mleader_style_index(c.op == Op::Add ? c.style.name : c.name);
                const std::string quoted = "\"" + (c.op == Op::Add ? c.style.name : c.name) + "\"";
                if (c.op == Op::Add) {
                    if (c.style.name.empty() || i != 0xFFFF) {
                        report(c.style.name.empty() ? "A multileader style needs a name."
                                                    : "Multileader style " + quoted + " already exists.");
                    } else {
                        styles.push_back(c.style);
                        store_.set_mleader_styles(std::move(styles));
                        dirty_ = true;
                        report("Multileader style " + quoted + " added.");
                    }
                } else if (i == 0xFFFF) {
                    report("Multileader style " + quoted + " not found.");
                } else if (c.op == Op::Modify) {
                    const std::uint16_t clash = store_.mleader_style_index(c.style.name);
                    if (c.style.name.empty() || (clash != 0xFFFF && clash != i)) {
                        report("Another multileader style is called \"" + c.style.name + "\".");
                    } else {
                        const std::string keep = styles[i].name;
                        styles[i] = c.style;
                        if (i == 0) {
                            styles[i].name = keep; // Standard stays Standard
                        }
                        store_.set_mleader_styles(std::move(styles));
                        dirty_ = true;
                        const int n = restyle_mleaders(i, c.group); // the multileaders drawn with it follow
                        report("Multileader style \"" + store_.mleader_styles()[i].name + "\" changed." +
                               (n > 0 ? " " + std::to_string(n) + (n == 1 ? " multileader" : " multileaders") + " updated." : ""));
                    }
                } else if (c.op == Op::SetCurrent) {
                    store_.set_current_mleader_style(i);
                    dirty_ = true;
                    report("\"" + store_.mleader_styles()[i].name + "\" is now the current multileader style.");
                } else if (i == 0 || i == store_.current_mleader_style()) {
                    report("Multileader style " + quoted + " cannot be deleted: it is Standard or the current style.");
                } else if (mleader_style_in_use(i)) {
                    report("Multileader style " + quoted + " cannot be deleted: multileaders are drawn with it.");
                } else {
                    const std::uint16_t cur = store_.current_mleader_style();
                    styles.erase(styles.begin() + i);
                    store_.set_mleader_styles(std::move(styles));
                    store_.set_current_mleader_style(cur > i ? static_cast<std::uint16_t>(cur - 1) : cur);
                    for (const EntityHandle h : all_live()) { // the styles after it move up one
                        const MLeaderData* m = h.kind == EntityKind::MLeader ? store_.mleader(h) : nullptr;
                        if (m != nullptr && m->mlstyle > i) {
                            store_.set_mleader_mlstyle(h, static_cast<std::uint16_t>(m->mlstyle - 1));
                        }
                    }
                    dirty_ = true;
                    report("Multileader style " + quoted + " deleted.");
                }
            }
            if constexpr (std::is_same_v<T, MLineStyleCommand>) {
                apply_mline_style(c);
            }
            if constexpr (std::is_same_v<T, MLineEditCommand>) {
                apply_mline_edit(c);
            }
            if constexpr (std::is_same_v<T, ExtrimCommand>) {
                apply_extrim(c);
            }
            if constexpr (std::is_same_v<T, VpSyncCommand>) {
                apply_vpsync(c);
            }
            if constexpr (std::is_same_v<T, AttOutCommand>) {
                apply_attout(c);
            }
            if constexpr (std::is_same_v<T, AttInCommand>) {
                apply_attin(c);
            }
            if constexpr (std::is_same_v<T, SetUnitsDefaultsCommand>) {
                insunits_def_source_ = c.source;
                insunits_def_target_ = c.target;
            }
            if constexpr (std::is_same_v<T, InsertLinkedTableCommand>) {
                table_changed = apply_insert_linked_table(c);
            }
            if constexpr (std::is_same_v<T, DataLinkUpdateCommand>) {
                table_changed = apply_data_link_update(c);
            }
            if constexpr (std::is_same_v<T, TableExportCommand>) {
                apply_table_export(c);
            }
            if constexpr (std::is_same_v<T, MLeaderEditCommand>) {
                apply_mleader_edit(c);
            }
            if constexpr (std::is_same_v<T, AddBlockMLeaderCommand>) {
                apply_add_block_mleader(c);
            }
            if constexpr (std::is_same_v<T, CollectMLeadersCommand>) {
                apply_collect_mleaders(c);
            }
            if constexpr (std::is_same_v<T, AlignSpaceCommand>) {
                apply_align_space(c);
            }
            if constexpr (std::is_same_v<T, ArcTextCommand>) {
                apply_arc_text(c);
            }
            if constexpr (std::is_same_v<T, SuperHatchCommand>) {
                apply_super_hatch(c);
            }
            if constexpr (std::is_same_v<T, HatchRemoveBoundaryCommand>) {
                // The nearest object under the pick other than a hatch, and the island loops of
                // the last picked hatch that lie on it (the same tessellation made them).
                EntityHandle obj = EntityHandle::null();
                std::vector<EntityHandle> cand;
                grid_.query(c.pick - Vec2{c.radius, c.radius}, c.pick + Vec2{c.radius, c.radius}, cand);
                double best = c.radius * c.radius;
                Vec2 cp{};
                for (const EntityHandle e : cand) {
                    if (e.kind != EntityKind::Hatch && selectable(e) && kernel_.closest_point(store_, e, c.pick, cp) &&
                        length_squared(cp - c.pick) <= best) {
                        best = length_squared(cp - c.pick);
                        obj = e;
                    }
                }
                const EntityHandle last = last_pick_hatch();
                const Command was = !last.is_null() ? capture_entity(last) : Command{};
                const auto* hc = std::get_if<AddHatchCommand>(&was);
                if (hc == nullptr) {
                    report("No hatch to remove boundaries from: pick an internal point first.");
                } else if (obj.is_null()) {
                    report("No object under the pick.");
                } else {
                    const auto on_edge = [&](Vec2 q) {
                        Vec2 near_pt{};
                        return kernel_.closest_point(store_, obj, q, near_pt) && distance(near_pt, q) <= 1e-6 * (1.0 + length(q));
                    };
                    AddHatchCommand now = *hc;
                    std::vector<std::vector<Vec2>> kept{now.loops.empty() ? std::vector<Vec2>{} : now.loops.front()};
                    std::size_t removed = 0;
                    for (std::size_t i = 1; i < now.loops.size(); ++i) {
                        const bool on = !now.loops[i].empty() && std::all_of(now.loops[i].begin(), now.loops[i].end(), on_edge);
                        removed += on ? 1u : 0u;
                        if (!on) {
                            kept.push_back(now.loops[i]);
                        }
                    }
                    if (removed == 0) {
                        report("That object is not one of the hatch's islands.");
                    } else {
                        now.loops = std::move(kept);
                        remove_indexed(last);
                        push_erase_item(c.group, last, was);
                        const Command made = now;
                        const EntityHandle nh = create_indexed(made);
                        pick_hatches_.push_back(nh);
                        push_create_item(c.group, nh, made);
                        redo_.clear();
                        geom_dirty_ = true;
                        report(removed == 1 ? std::string("1 boundary removed.") : std::to_string(removed) + " boundaries removed.");
                    }
                }
            }
            if constexpr (std::is_same_v<T, HatchDrawnCommand>) {
                // -HATCH draW boundary: the boundaries as drawn, kept as polylines when asked.
                std::vector<std::vector<Vec2>> loops;
                for (const std::vector<Vec2>& l : c.loops) {
                    if (l.size() >= 3) {
                        loops.push_back(l);
                    }
                }
                if (loops.empty()) {
                    report("A drawn boundary needs three points or more.");
                } else {
                    if (c.retain) {
                        for (const std::vector<Vec2>& l : loops) {
                            AddPolylineCommand edge;
                            edge.points = l;
                            edge.closed = true;
                            edge.group = c.group;
                            const Command ec = edge;
                            push_create_item(c.group, create_indexed(ec), ec);
                        }
                    }
                    AddHatchCommand hc;
                    hc.loops = std::move(loops);
                    hc.pattern_name = c.pattern_name;
                    hc.pattern_scale = c.pattern_scale;
                    hc.pattern_angle = c.pattern_angle;
                    hc.color2 = c.color2;
                    hc.group = c.group;
                    hc.unassoc = true; // drawn, it has no objects to follow
                    apply_hatch_extras(hc, c.extras);
                    const Command made = hc;
                    const EntityHandle nh = create_indexed(made);
                    push_create_item(c.group, nh, made);
                    selection_ = {nh};
                    redo_.clear();
                    geom_dirty_ = true;
                    report(c.pattern_name == "SOLID" ? "Solid hatch created." : "Hatch created.");
                }
            }
            if constexpr (std::is_same_v<T, LoadLinetypesCommand>) {
                std::size_t loaded = 0;
                for (const LinetypeDef& d : c.defs) {
                    if (store_.add_linetype(d)) {
                        ++loaded;
                        report("Linetype " + d.name + " loaded.");
                    } else {
                        report("Linetype " + d.name + " not loaded: a drawing loads at most " +
                               std::to_string(kMaxLoadedLinetypes) + ".");
                    }
                }
                if (loaded > 0) {
                    geom_dirty_ = true; // what is drawn in a linetype loaded again changes
                }
            }
            if constexpr (std::is_same_v<T, SetLimitsCommand>) {
                store_.set_limits(c.corners ? c.min : store_.limits_min(), c.corners ? c.max : store_.limits_max(),
                                  c.on);
                geom_dirty_ = true; // the snapshot carries the limits
                report(c.corners ? "Limits set." : (c.on ? "Limits checking on." : "Limits checking off."));
            }
            if constexpr (std::is_same_v<T, JustifyTextCommand>) {
                apply_justify_text(c);
            }
            if constexpr (std::is_same_v<T, ScaleTextCommand>) {
                apply_scale_text(c);
            }
            if constexpr (std::is_same_v<T, TextToMTextCommand>) {
                apply_text_to_mtext(c);
            }
            if constexpr (std::is_same_v<T, OffsetPreviewCommand>) {
                // Preview only: the object is found once, the side follows the cursor.
                offset_preview_ = c;
                offset_preview_active_ = c.active;
                offset_preview_handle_ = c.active ? pick_nearest(c.pick, c.radius) : EntityHandle::null();
            }
            if constexpr (std::is_same_v<T, WipeoutFromPolylineCommand>) {
                const EntityHandle h = pick_nearest(c.pick, c.pick_radius);
                if (h.is_null() || h.kind != EntityKind::Polyline || !store_.polyline(h)->closed) {
                    report("Wipeout: select a closed polyline.");
                } else {
                    std::vector<Vec2> ring;
                    kernel_.tessellate(store_, h, tess_tolerance_, ring); // arcs become chords
                    if (ring.size() >= 2 && length_squared(ring.front() - ring.back()) < 1e-18) {
                        ring.pop_back();
                    }
                    if (ring.size() < 3) {
                        report("Wipeout: that polyline has too few vertices.");
                    } else {
                        AddHatchCommand w;
                        w.loops = {ring};
                        w.pattern_name = "WIPEOUT";
                        w.props = store_.polyline(h)->props;
                        if (c.erase) {
                            const Command original = capture_entity(h);
                            remove_indexed(h);
                            push_erase_item(c.group, h, original);
                        }
                        const Command add = w;
                        push_create_item(c.group, create_indexed(add), add);
                        redo_.clear();
                        geom_dirty_ = true;
                        dirty_ = true;
                        report("Wipeout created.");
                    }
                }
            }
            if constexpr (std::is_same_v<T, TrimPickCommand> || std::is_same_v<T, TrimPathCommand> ||
                          std::is_same_v<T, ExtendPickCommand> || std::is_same_v<T, LengthenCommand> ||
                          std::is_same_v<T, BreakCommand> || std::is_same_v<T, FilletPickCommand> ||
                          std::is_same_v<T, FilletPolylineCommand> || std::is_same_v<T, ChamferPickCommand> ||
                          std::is_same_v<T, ChamferPolylineCommand>) {
                follow_replaced(c.group); // the associative dimensions and hatches on what changed
            }
            if constexpr (std::is_same_v<T, SetCurrentTextStyleCommand>) {
                const std::uint16_t i = store_.text_style_index(c.name);
                if (i == 0xFFFF) {
                    report("Text style \"" + c.name + "\" not found.");
                } else {
                    store_.set_current_text_style(i);
                    dirty_ = true;
                    geom_dirty_ = true;
                    report("\"" + c.name + "\" is now the current text style.");
                }
            }
        },
        command);

    // Any geometry-mutating command marks the drawing dirty. Persistence and pure
    // view/selection commands manage the flag themselves (or leave it alone).
    std::visit(
        [this, array_changed, page_setup_changed, table_changed](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            constexpr bool view_or_io =
                std::is_same_v<T, SetCursorCommand> || std::is_same_v<T, SelectPickCommand> ||
                std::is_same_v<T, SelectWindowCommand> || std::is_same_v<T, SelectAllCommand> ||
                std::is_same_v<T, ClearSelectionCommand> ||
                std::is_same_v<T, SaveDocumentCommand> || std::is_same_v<T, AutosaveCommand> ||
                std::is_same_v<T, OpenDocumentCommand> || std::is_same_v<T, NewDocumentCommand> ||
                std::is_same_v<T, CreateDocumentCommand> ||
                std::is_same_v<T, SwitchDocumentCommand> ||
                std::is_same_v<T, CloseDocumentCommand> ||
                std::is_same_v<T, CopyClipboardCommand> || // read-only (snapshots selection)
                std::is_same_v<T, PastePreviewCommand> ||   // rubber band only
                std::is_same_v<T, SetTrimEdgesCommand> ||   // a setting, not an edit
                std::is_same_v<T, TrimPreviewCommand> ||    // rubber band only
                std::is_same_v<T, HatchPreviewCommand> ||   // rubber band only
                std::is_same_v<T, FilletPreviewCommand> ||  // rubber band only
                std::is_same_v<T, SetDimLayerCommand> ||    // a setting, not an edit
                std::is_same_v<T, SetLineweightDisplayCommand> ||
                std::is_same_v<T, ResolveDimObjectCommand> ||
                std::is_same_v<T, SetViewScaleCommand> ||
                std::is_same_v<T, BuildPlotSnapshotCommand> || // read-only plot build
                std::is_same_v<T, StretchPreviewCommand> || // rubber band only
                std::is_same_v<T, TransformPreviewCommand> || // rubber band only
                std::is_same_v<T, ArrayPreviewCommand> ||     // rubber band only
                std::is_same_v<T, OffsetPreviewCommand> || // rubber band only
                std::is_same_v<T, SetMirrtextCommand> || // a setting, not an edit
                std::is_same_v<T, SetCurrentPropsCommand> ||
                std::is_same_v<T, SetCeltscaleCommand> ||
                std::is_same_v<T, SelectFenceCommand> || std::is_same_v<T, SelectPolygonCommand> ||
                std::is_same_v<T, SelectLastCommand> || std::is_same_v<T, SelectPreviousCommand> ||
                std::is_same_v<T, SelectGroupCommand> || std::is_same_v<T, SelectUndoCommand> ||
                std::is_same_v<T, SelectHandleCommand> || std::is_same_v<T, SelectPreviewCommand> ||
                std::is_same_v<T, SelectSimilarCommand> || std::is_same_v<T, SelectFilterCommand> ||
                std::is_same_v<T, ListGroupsCommand> || // read-only
                std::is_same_v<T, AreaQueryCommand> || std::is_same_v<T, ListQueryCommand> ||
                std::is_same_v<T, MeasureQueryCommand> || std::is_same_v<T, MassPropQueryCommand> ||
                std::is_same_v<T, TimeCommand> || std::is_same_v<T, StatusQueryCommand> ||
                std::is_same_v<T, AttOutCommand> ||           // writes a file, not the drawing
                std::is_same_v<T, TableExportCommand> ||      // writes a file, not the drawing
                std::is_same_v<T, SetUnitsDefaultsCommand> || // a setting, not an edit
                std::is_same_v<T, GripDragCommand>; // Commit sets dirty_ itself
            bool edit = !view_or_io;
            if constexpr (std::is_same_v<T, ArrayRectCommand> || std::is_same_v<T, ArrayPolarCommand> ||
                          std::is_same_v<T, ArrayPathCommand>) {
                edit = array_changed;
            }
            if constexpr (std::is_same_v<T, PasteDocumentCommand>) {
                edit = !c.load_only; // read in as the clip only: nothing pasted yet
            }
            if constexpr (std::is_same_v<T, LayerToolCommand>) {
                edit = layer_tool_changed_; // "No object found." changes nothing
            }
            if constexpr (std::is_same_v<T, NestedCopyCommand>) {
                edit = !c.list; // XLIST only says what is there
            }
            if constexpr (std::is_same_v<T, DataLinkUpdateCommand> ||
                          std::is_same_v<T, InsertLinkedTableCommand> || std::is_same_v<T, DataExtractCommand>) {
                edit = table_changed; // File output and rejected tables leave the drawing unchanged.
            }
            if constexpr (std::is_same_v<T, LayerEditCommand>) {
                edit = layer_edit_changed_; // ? lists; a name not found changes nothing
            }
            if constexpr (std::is_same_v<T, TableStyleCommand>) {
                edit = table_style_changed_;
            }
            if constexpr (std::is_same_v<T, VpScaleQueryCommand>) {
                edit = false; // a question
            }
            if constexpr (std::is_same_v<T, MLeaderEditCommand>) {
                edit = mleader_edit_changed_; // a pick that found no leader changes nothing
            }
            if constexpr (std::is_same_v<T, DimAssocCommand>) {
                edit = false; // a setting, or marks the drawing changed itself
            }
            if constexpr (std::is_same_v<T, SetLayerFiltersCommand>) {
                edit = false; // marks the drawing changed itself, with no geometry to rebuild
            }
            if constexpr (std::is_same_v<T, AddPageSetupCommand> || std::is_same_v<T, RemovePageSetupCommand>) {
                edit = page_setup_changed;
            }
            if constexpr (std::is_same_v<T, ExportDimStylesCommand>) {
                edit = false; // writes a file, changes nothing
            }
            if constexpr (std::is_same_v<T, UpdateFieldsCommand>) {
                edit = false; // the fields' values are not stored
            }
            if constexpr (std::is_same_v<T, LayerPreviousCommand>) {
                edit = layerp_changed_;
            }
            if constexpr (std::is_same_v<T, SetLayerpModeCommand>) {
                edit = false; // a setting of the session
            }
            if constexpr (std::is_same_v<T, LayerStateCommand>) {
                edit = c.op != LayerStateCommand::Op::List && c.op != LayerStateCommand::Op::Export &&
                       (c.op != LayerStateCommand::Op::Restore || layerp_changed_);
            }
            if constexpr (std::is_same_v<T, FindTextCommand>) {
                edit = c.do_replace; // finding only selects
            }
            if constexpr (std::is_same_v<T, PropsFromPickCommand>) {
                edit = false; // the current properties: a setting, not an edit
            }
            if constexpr (std::is_same_v<T, SplineEditCommand>) {
                edit = c.op != SplineEditCommand::Op::Begin && c.op != SplineEditCommand::Op::End;
            }
            if constexpr (std::is_same_v<T, ChainDimensionCommand>) {
                edit = c.op == ChainDimensionCommand::Op::Add; // Start, Select, Back: bookkeeping
            }
            if (edit) {
                dirty_ = true;
                ++edit_serial_;
                // Select objects: Previous is the set the last edit worked on -- as it is
                // afterwards (an edit re-creates its objects under new handles), else as it
                // was (an erase leaves nothing selected).
                if (!selection_.empty()) {
                    previous_selection_ = selection_;
                } else if (!selection_before_apply_.empty()) {
                    previous_selection_ = selection_before_apply_;
                }
            }
        },
        command);
}

void GeometryEngine::load_document_replace(const Command& command) {
    const auto* open = std::get_if<OpenDocumentCommand>(&command);
    if (open == nullptr) {
        return;
    }
    io::Document doc;
    const io::IoResult r =
        open->dxf ? io::load_dxf(open->path, doc) : io::load_native(open->path, doc);
    if (!r.ok) {
        report(r.message); // store left untouched
        return;
    }
    // One store operation: clear, repopulate, rebuild the index, reset history.
    store_.clear();
    grid_.clear();
    io::populate_store(store_, doc);
    activated_at_ = std::chrono::steady_clock::now(); // TIME counts from here
    if (store_.times().created == 0) {
        DrawingTimes t = store_.times();
        t.created = now_epoch();
        store_.set_times(t);
    }
    reload_all_xrefs(); // an XREF shows what its file holds now
    for (const EntityHandle h : all_live()) {
        Vec2 lo;
        Vec2 hi;
        if (entity_aabb(store_, h, lo, hi)) {
            grid_.insert(h, lo, hi);
        }
    }
    undo_.clear();
    redo_.clear();
    selection_.clear();
    oops_.clear(); // what ERASE took from the drawing that was here
    forget_document_state();
    geom_dirty_ = true;
    dirty_ = false;
    ++document_version_;
    report(r.message);
}

void GeometryEngine::apply_measureinit(std::uint8_t m) {
    // A drawing started from scratch, as AutoCAD starts one: metric in millimetres, imperial
    // in inches, with acadiso.lin's or acad.lin's linetypes.
    DrawingUnits u = store_.units();
    u.measurement = m;
    u.insunits = m == 1 ? 4 : 1;
    store_.set_units(u);
    store_.set_builtin_linetypes(standard_builtin_linetypes(m == 1));
    store_.set_cmlscale(m == 1 ? 20.0 : 1.0); // CMLSCALE: acadiso's 20, acad's 1
    geom_dirty_ = true;
}

void GeometryEngine::reset_active_state() {
    // Reset the live (active-document) heavy state to a fresh empty drawing.
    forget_document_state();
    store_.clear();
    if (measureinit_) {
        apply_measureinit(*measureinit_); // a new drawing, as MEASUREINIT starts one
    }
    store_.set_font_engine(font_engine_); // re-bind metrics (clear may drop the engine)
    store_.set_image_decoder(image_decoder_);
    image_bytes_cache_.clear();
    grid_.clear();
    undo_.clear();
    redo_.clear();
    selection_.clear();
    refedit_ = RefEditSession{};
    geom_cache_.clear();
    geom_dirty_ = true;
    geom_version_ = 0;
    dirty_ = false;
    document_version_ = 0;
    has_pending_dim_ = false;
    pending_dim_ = DimData{};
    grip_active_ = false;
    grip_handle_ = EntityHandle{};
    grip_index_ = 0;
    grip_peers_.clear();
    grip_text_move_ = -1;
    grip_variant_ = 0;
    array_preview_.clear();
    grip_preview_store_.clear();
    forget_stretch_windows();
    stretch_preview_active_ = false;
    transform_preview_active_ = false;
    current_props_ = EntityProps{};
    previous_selection_.clear();
    selection_history_.clear();
    oops_.clear();
    preview_lines_.clear();
    pick_candidates_.clear();
    purge_cache_valid_ = false;
    any_hidden_ = false;
    current_celtscale_ = 1.0;
    area_total_ = 0.0;
    activated_at_ = std::chrono::steady_clock::now();
    timer_on_ = true;
    timer_base_ = 0.0;
    timer_started_at_ = activated_at_;
}

void GeometryEngine::new_document() {
    reset_active_state();
    DrawingTimes t;
    t.created = now_epoch();
    store_.set_times(t);
    ++document_version_;
    report("New drawing.");
}

void GeometryEngine::forget_document_state() {
    trim_edges_.clear(); // handles of this document: never the next one's edges
    trim_edges_set_ = false;
    trim_edge_extend_ = false;
    chain_base_ = EntityHandle::null();
    chain_from_a_.reset();
    chain_stack_.clear();
    dim_layer_.reset(); // a layer index of this document
    layer_tool_undo_.clear(); // layer indices of this document
    layiso_off_.clear();
    layerp_.clear();
    pv_handle_ = EntityHandle::null(); // PEDIT's vertex editor
    pv_mark_.reset();
    splinedit_ = EntityHandle::null();
}

void GeometryEngine::park_active(DocState& d) {
    if (active_idx_ < doc_metas_.size()) {
        doc_metas_[active_idx_].autosave_current = false; // it may have changed while active
    }
    d.layiso_off = std::move(layiso_off_); // the drawing's own, back when it is active again
    d.dim_layer = dim_layer_;
    d.layerp = std::move(layerp_);
    forget_document_state();
    d.store = std::move(store_);
    d.grid = std::move(grid_);
    d.undo = std::move(undo_);
    d.redo = std::move(redo_);
    d.selection = std::move(selection_);
    d.refedit = std::move(refedit_);
    d.geom_cache = std::move(geom_cache_);
    d.geom_dirty = geom_dirty_;
    d.geom_version = geom_version_;
    d.dirty = dirty_;
    d.document_version = document_version_;
    d.has_pending_dim = has_pending_dim_;
    d.pending_dim = pending_dim_;
    d.pending_dim_version = pending_dim_version_;
    d.grip_active = grip_active_;
    d.grip_handle = grip_handle_;
    d.grip_index = grip_index_;
    d.grip_pos = grip_pos_;
    d.grip_preview_store = std::move(grip_preview_store_);
    d.stretch_windows = std::move(stretch_windows_);
    d.stretch_polygons = std::move(stretch_polygons_);
    d.stretch_windows_sel = std::move(stretch_windows_sel_);
    d.stretch_preview_active = stretch_preview_active_;
    d.stretch_preview_delta = stretch_preview_delta_;
    d.transform_preview_active = transform_preview_active_;
    d.transform_preview = transform_preview_;
    d.current_props = current_props_;
    d.previous_selection = std::move(previous_selection_);
    d.oops = std::move(oops_);
    d.pickstyle_hatch = pickstyle_hatch_;
    d.current_celtscale = current_celtscale_;
    tick_edit_time();
    const auto now = std::chrono::steady_clock::now();
    d.timer_on = timer_on_;
    d.timer_seconds = timer_base_ + (timer_on_ ? std::chrono::duration<double>(now - timer_started_at_).count() : 0.0);
    selection_history_.clear();
    preview_lines_.clear();
    pick_candidates_.clear();
    purge_cache_valid_ = false;
}

void GeometryEngine::load_active(DocState& d) {
    forget_document_state(); // closing a tab comes here without park_active
    layiso_off_ = std::move(d.layiso_off);
    dim_layer_ = d.dim_layer;
    layerp_ = std::move(d.layerp);
    store_ = std::move(d.store);
    store_.set_font_engine(font_engine_); // font engine is engine-global
    grid_ = std::move(d.grid);
    undo_ = std::move(d.undo);
    redo_ = std::move(d.redo);
    selection_ = std::move(d.selection);
    image_bytes_cache_.clear(); // per-document payload pointers
    store_.set_image_decoder(image_decoder_);
    refedit_ = std::move(d.refedit);
    geom_cache_ = std::move(d.geom_cache);
    geom_dirty_ = true; // force a rebuild at the current zoom for the new active document
    geom_version_ = d.geom_version;
    dirty_ = d.dirty;
    document_version_ = d.document_version;
    has_pending_dim_ = d.has_pending_dim;
    pending_dim_ = d.pending_dim;
    pending_dim_version_ = d.pending_dim_version;
    grip_active_ = d.grip_active;
    grip_handle_ = d.grip_handle;
    grip_index_ = d.grip_index;
    grip_pos_ = d.grip_pos;
    grip_peers_.clear(); // a drag left under way in the other drawing goes on with its own grip only
    grip_preview_store_ = std::move(d.grip_preview_store);
    stretch_windows_ = std::move(d.stretch_windows);
    stretch_polygons_ = std::move(d.stretch_polygons);
    stretch_windows_sel_ = std::move(d.stretch_windows_sel);
    stretch_preview_active_ = d.stretch_preview_active;
    stretch_preview_delta_ = d.stretch_preview_delta;
    transform_preview_active_ = d.transform_preview_active;
    transform_preview_ = d.transform_preview;
    current_props_ = d.current_props;
    previous_selection_ = std::move(d.previous_selection);
    oops_ = std::move(d.oops);
    pickstyle_hatch_ = d.pickstyle_hatch;
    current_celtscale_ = d.current_celtscale;
    activated_at_ = std::chrono::steady_clock::now();
    timer_on_ = d.timer_on;
    timer_base_ = d.timer_seconds;
    timer_started_at_ = activated_at_;
    area_total_ = 0.0;
    selection_history_.clear();
    preview_lines_.clear();
    pick_candidates_.clear();
    purge_cache_valid_ = false;
}

std::size_t GeometryEngine::doc_index(std::uint64_t id) const {
    for (std::size_t i = 0; i < doc_metas_.size(); ++i) {
        if (doc_metas_[i].id == id) {
            return i;
        }
    }
    return doc_metas_.size(); // not found
}

void GeometryEngine::create_document(const std::string& name) {
    DocState parked;
    park_active(parked);
    parked_[doc_metas_[active_idx_].id] = std::move(parked);
    reset_active_state();
    ++document_version_;
    DocMeta m;
    m.id = next_doc_id_++;
    m.name = name.empty() ? ("Drawing" + std::to_string(++doc_name_counter_)) : name;
    doc_metas_.push_back(std::move(m));
    active_idx_ = doc_metas_.size() - 1;
    report("New drawing.");
}

void GeometryEngine::switch_document(std::uint64_t id) {
    const std::size_t idx = doc_index(id);
    if (idx >= doc_metas_.size() || idx == active_idx_) {
        return;
    }
    DocState parked;
    park_active(parked);
    parked_[doc_metas_[active_idx_].id] = std::move(parked);
    auto it = parked_.find(id);
    if (it == parked_.end()) {
        return; // should not happen: every inactive doc is parked
    }
    load_active(it->second);
    parked_.erase(it);
    active_idx_ = idx;
}

void GeometryEngine::open_into_new_tab(const Command& command) {
    const auto* open = std::get_if<OpenDocumentCommand>(&command);
    if (open == nullptr) {
        return;
    }
    io::Document doc;
    const std::uint64_t stamp = io::file_stamp(open->path); // before reading: a change meanwhile shows
    const io::IoResult r =
        open->dxf ? io::load_dxf(open->path, doc) : io::load_native(open->path, doc);
    if (!r.ok) {
        report(r.message); // load failed -> no tab created, nothing disturbed
        return;
    }
    // Park the current active, make a fresh active document, populate it from the file.
    DocState parked;
    park_active(parked);
    parked_[doc_metas_[active_idx_].id] = std::move(parked);
    reset_active_state();
    io::populate_store(store_, doc);
    activated_at_ = std::chrono::steady_clock::now(); // TIME counts from here
    if (store_.times().created == 0) {
        DrawingTimes t = store_.times();
        t.created = now_epoch();
        store_.set_times(t);
    }
    reload_all_xrefs(); // an XREF shows what its file holds now
    for (const EntityHandle h : all_live()) {
        Vec2 lo;
        Vec2 hi;
        if (entity_aabb(store_, h, lo, hi)) {
            grid_.insert(h, lo, hi);
        }
    }
    geom_dirty_ = true;
    dirty_ = open->recovered; // it holds changes its own file does not
    ++document_version_;
    DocMeta m;
    m.id = next_doc_id_++;
    m.name = open->name.empty() ? doc_basename(open->path) : open->name;
    m.path = open->dxf || open->recovered ? std::string{} : open->path; // DXF import has no native path
    m.disk_stamp = m.path.empty() ? 0 : stamp;
    m.folder = doc_dir_of(open->original);
    m.is_dxf_path = open->dxf;
    doc_metas_.push_back(std::move(m));
    active_idx_ = doc_metas_.size() - 1;
    report(r.message);
}

std::string GeometryEngine::active_folder() const {
    if (active_idx_ >= doc_metas_.size()) {
        return {};
    }
    const DocMeta& m = doc_metas_[active_idx_];
    return m.path.empty() ? m.folder : doc_dir_of(m.path);
}

void GeometryEngine::autosave(const std::string& folder) {
    autosave_folder_ = folder;
    for (std::size_t i = 0; i < doc_metas_.size(); ++i) {
        DocMeta& meta = doc_metas_[i];
        if (i == active_idx_) {
            // The Block Editor hides the rest of the drawing: the copy from before it stays.
            if (!refedit_.bedit && !block_test_editor_) {
                autosave_one(meta, store_, dirty_);
            }
        } else if (const auto it = parked_.find(meta.id);
                   it != parked_.end() && !meta.autosave_current && !it->second.refedit.bedit) {
            autosave_one(meta, it->second.store, it->second.dirty);
            meta.autosave_current = true; // nothing changes a drawing while it is parked
        }
    }
}

void GeometryEngine::autosave_one(DocMeta& meta, const GeometryStore& store, bool dirty) {
    if (!dirty) {
        forget_autosave(meta);
        return;
    }
    const std::string text = io::serialize_native(io::document_from_store(store));
    const std::size_t hash = std::max<std::size_t>(std::hash<std::string>{}(text), 1);
    if (hash == meta.autosaved) {
        return;
    }
    io::AutosavedDrawing copy;
    copy.file = (std::filesystem::path(autosave_folder_) / (std::to_string(meta.id) + ".musa")).string();
    copy.name = meta.name;
    copy.path = meta.path;
    copy.saved = now_epoch();
    const io::IoResult r = io::write_file(copy.file, text);
    if (!r.ok || !io::write_autosave_note(copy)) {
        report("Automatic save failed. " + (r.ok ? "Cannot write file: " + copy.file : r.message));
        return;
    }
    meta.autosaved = hash;
}

void GeometryEngine::forget_autosave(DocMeta& meta) {
    if (meta.autosaved != 0) {
        io::remove_autosave((std::filesystem::path(autosave_folder_) / (std::to_string(meta.id) + ".musa")).string());
        meta.autosaved = 0;
    }
}

void GeometryEngine::close_document(std::uint64_t id) {
    const std::size_t idx = doc_index(id);
    if (idx >= doc_metas_.size()) {
        return;
    }
    forget_autosave(doc_metas_[idx]);
    if (doc_metas_.size() == 1) {
        // Never zero tabs: reset the sole document to a fresh empty drawing.
        reset_active_state();
        ++document_version_;
        doc_metas_[0].name = "Drawing" + std::to_string(++doc_name_counter_);
        doc_metas_[0].path.clear();
        doc_metas_[0].disk_stamp = 0;
        doc_metas_[0].folder.clear();
        doc_metas_[0].is_dxf_path = false;
        active_idx_ = 0;
        report("New drawing.");
        return;
    }
    if (idx == active_idx_) {
        // Activate a neighbour (next, else previous), then drop the closing doc.
        const std::size_t nb = (idx + 1 < doc_metas_.size()) ? idx + 1 : idx - 1;
        const std::uint64_t nb_id = doc_metas_[nb].id;
        auto it = parked_.find(nb_id);
        if (it != parked_.end()) {
            load_active(it->second); // the closing doc's live state is discarded
            parked_.erase(it);
        }
        doc_metas_.erase(doc_metas_.begin() + static_cast<std::ptrdiff_t>(idx));
        active_idx_ = doc_index(nb_id);
    } else {
        const std::uint64_t active_id = doc_metas_[active_idx_].id;
        parked_.erase(id);
        doc_metas_.erase(doc_metas_.begin() + static_cast<std::ptrdiff_t>(idx));
        active_idx_ = doc_index(active_id);
    }
    report("Drawing closed.");
}

void GeometryEngine::rebuild_and_publish() {
    if (geom_dirty_) {
        // Curves tessellate to the current zoom bucket's chord tolerance (Part A);
        // stored geometry stays parametric -- only this render payload is sampled.
        text::set_field_context(field_context_now());
        build_render_snapshot(store_, kernel_, geom_cache_, tess_tolerance_, store_.ltscale());
        // Which layers hold something (the Layer Properties Manager's All Used Layers).
        layer_used_.assign(store_.layer_count(), 0);
        for (const EntityHandle h : all_live()) {
            if (const EntityProps* p = store_.props(h); p != nullptr && p->layer < layer_used_.size()) {
                layer_used_[p->layer] = 1;
            }
        }
        geom_dirty_ = false;
        ++geom_version_;
        ++geom_cache_id_; // never reset, so a slot stamp cannot collide across documents
        ++edit_serial_;
    }
    prune_selection();

    RenderSnapshot& buf = snapshots_.write_buffer();
    // The scene arrays are copied into a slot only when that slot does not already hold
    // this build. After three publishes every slot has it, and from then on a cursor move
    // costs nothing proportional to the drawing.
    if (buf.copied_geometry_id != geom_cache_id_) {
        buf.points = geom_cache_.points;
        buf.line_vertices = geom_cache_.line_vertices;
        buf.construction_lines = geom_cache_.construction_lines;
        buf.wipeout_vertices = geom_cache_.wipeout_vertices;
        buf.line_depth = geom_cache_.line_depth; // draw order
        buf.point_depth = geom_cache_.point_depth;
        buf.fill_depth = geom_cache_.fill_depth;
        buf.wipeout_depth = geom_cache_.wipeout_depth;
        buf.images = geom_cache_.images; // placed rasters (transform + def; the renderer caches textures)
        buf.active_space = geom_cache_.active_space;
        buf.layouts = geom_cache_.layouts;
        buf.wipeout_frames = geom_cache_.wipeout_frames;
        buf.fillmode = geom_cache_.fillmode;
        buf.pdmode = geom_cache_.pdmode;
        buf.pdsize = geom_cache_.pdsize;
        buf.limits_min = geom_cache_.limits_min;
        buf.limits_max = geom_cache_.limits_max;
        buf.limits_on = geom_cache_.limits_on;
        buf.line_batches = geom_cache_.line_batches;
        buf.point_batches = geom_cache_.point_batches;
        buf.fill_vertices = geom_cache_.fill_vertices;
        buf.fill_batches = geom_cache_.fill_batches;
        buf.text_edit_targets = geom_cache_.text_edit_targets; // double-click-to-edit
        buf.attrib_edit_targets = geom_cache_.attrib_edit_targets; // EATTEDIT / BATTMAN
        buf.bounds_min = geom_cache_.bounds_min;
        buf.bounds_max = geom_cache_.bounds_max;
        buf.has_bounds = geom_cache_.has_bounds;
        buf.copied_geometry_id = geom_cache_id_;
    }
    // Layer table + current layer are cheap and may change without a geometry
    // rebuild (e.g. SetCurrentLayer), so publish them fresh from the store.
    buf.layers.assign(store_.layers().begin(), store_.layers().end());
    buf.current_layer = store_.current_layer();
    buf.current_props = current_props_;
    buf.current_props.layer = store_.current_layer();
    // Dimension styles for the UI placement preview (cheap; few entries).
    buf.dimstyles.assign(store_.dimstyles().begin(), store_.dimstyles().end());
    buf.named_views = store_.named_views(); // VIEW table (Restore / ?)
    buf.custom_patterns.clear();            // the drawing's own hatch patterns (HATCH's ?)
    for (const hatch::Pattern& p : store_.custom_patterns()) {
        buf.custom_patterns.push_back(p.name);
    }
    buf.layer_state_names.clear();
    for (const LayerState& st : store_.layer_states()) {
        buf.layer_state_names.push_back(st.name);
    }
    buf.layer_filters = store_.layer_filters(); // the Layer Properties Manager's group filters
    buf.linetypes = store_.linetypes();
    buf.vports = store_.vports();           // VPORTS: the UI follows vports_version
    buf.vports_active = store_.vports_active();
    buf.vports_version = store_.vports_version();
    buf.vport_config_names.clear();
    for (const VportConfig& cfg : store_.saved_vports()) {
        buf.vport_config_names.push_back(cfg.name);
    }
    buf.units = store_.units();
    buf.text_styles = store_.text_styles();
    buf.current_text_style = store_.current_text_style();
    buf.table_styles = store_.table_styles();
    buf.current_table_style = store_.current_table_style();
    buf.page_setups = store_.page_setups(); // PAGESETUP, the Plot window's saved setups
    buf.mleader_styles = store_.mleader_styles(); // MLEADERSTYLE
    buf.mline = MLineSettings{store_.mline_styles(), store_.current_mline_style(), store_.cmljust(), store_.cmlscale()};
    buf.current_mleader_style = store_.current_mleader_style();
    buf.insbase = store_.insbase();       // BASE
    buf.block_test = block_test_editor_ != nullptr;
    buf.block_editor = buf.block_test || (refedit_.active && refedit_.bedit);
    buf.data_links = store_.data_links(); // DATALINK
    buf.layer_used = layer_used_;
    buf.current_dimstyle = store_.current_dimstyle();
    buf.group_names.clear();
    for (const EntityGroup& g : store_.groups()) {
        buf.group_names.push_back(g.name); // GROUP names (feedback / ?)
    }
    buf.group_descriptions.clear();
    buf.group_sizes.clear();
    for (const EntityGroup& g : store_.groups()) {
        buf.group_descriptions.push_back(g.description);
        int live = 0;
        for (const EntityHandle m : g.members) {
            live += store_.is_valid(m) ? 1 : 0;
        }
        buf.group_sizes.push_back(live);
    }
    buf.psltscale = store_.psltscale();
    buf.msltscale = store_.msltscale();
    buf.ltscale = store_.ltscale();
    buf.current_celtscale = current_celtscale_;
    buf.drawing_props = store_.drawing_props();
    buf.times = current_times();
    buf.pickstyle = static_cast<std::uint8_t>((pickstyle_group_ ? 1 : 0) + (pickstyle_hatch_ ? 2 : 0));
    buf.preview_line_vertices = preview_lines_;
    buf.pick_candidates = pick_candidates_;
    buf.pick_candidates_version = pick_candidates_version_;
    // What PURGE could remove, and whether anything is hidden: a table walk, refreshed
    // only when an edit happened (publishes are far more frequent than edits).
    if (!purge_cache_valid_ || purge_cache_serial_ != edit_serial_) {
        collect_purge_candidates(purge_cache_);
        any_hidden_ = false;
        for (const EntityHandle h : all_live()) {
            const EntityProps* p = store_.props(h);
            if (p != nullptr && p->hidden()) {
                any_hidden_ = true;
                break;
            }
        }
        purge_cache_valid_ = true;
        purge_cache_serial_ = edit_serial_;
    }
    buf.purge = purge_cache_;
    buf.object_isolation = any_hidden_;
    buf.block_names.clear();
    for (std::uint16_t bi = 0; bi < static_cast<std::uint16_t>(store_.block_count()); ++bi) {
        buf.block_names.push_back(store_.block(bi)->name); // INSERT ? / prompt default
    }
    buf.block_attdefs.clear();
    for (std::uint16_t bi = 0; bi < static_cast<std::uint16_t>(store_.block_count()); ++bi) {
        std::vector<BlockAttDefInfo> infos;
        for (const BlockAttDef& a : store_.block(bi)->content.attdefs) {
            infos.push_back(BlockAttDefInfo{a.tag, a.prompt, a.def, a.flags, a.text.height});
        }
        buf.block_attdefs.push_back(std::move(infos)); // INSERT's attribute prompts
    }
    // The Insert gallery's pictures: each block's geometry about its base point, made again
    // only when the blocks (or the drawing in front) change.
    {
        const std::uint64_t doc = active_idx_ < doc_metas_.size() ? doc_metas_[active_idx_].id : 0;
        if (!block_previews_ || block_previews_serial_ != store_.blocks_serial() || block_previews_doc_ != doc ||
            block_previews_units_ != store_.units().insunits) {
            auto previews = std::make_shared<std::vector<std::vector<Vec2>>>();
            std::vector<InsertSeg> segs;
            const std::uint8_t target = store_.units().insunits != 0 ? store_.units().insunits : insunits_def_target_;
            for (std::uint16_t bi = 0; bi < static_cast<std::uint16_t>(store_.block_count()); ++bi) {
                InsertData ins{};
                ins.block = bi;
                // At the size INSERT puts it in at scale 1: the block's units to the drawing's.
                ins.scale_x = units::insunits_factor(store_.block(bi)->units, target);
                ins.scale_y = ins.scale_x;
                segs.clear();
                resolve_insert(store_, ins, kDefaultTessTolerance, segs);
                std::vector<Vec2> pairs;
                const std::size_t n = std::min<std::size_t>(segs.size(), 20000);
                pairs.reserve(n * 2);
                for (std::size_t i = 0; i < n; ++i) {
                    pairs.push_back(segs[i].a);
                    pairs.push_back(segs[i].b);
                }
                previews->push_back(std::move(pairs));
            }
            block_previews_ = std::move(previews);
            block_previews_serial_ = store_.blocks_serial();
            block_previews_doc_ = doc;
            block_previews_units_ = store_.units().insunits;
        }
        buf.block_previews = block_previews_;
    }
    // The ribbon's style galleries (#78): a dimension, a multileader and a table drawn with
    // each style on a scratch store, made again only when the styles change.
    {
        // A scratch store's drawing as segment pairs: its lines, and its fills' outlines.
        const auto pairs_of = [&](const GeometryStore& scratch) {
            RenderSnapshot tmp;
            build_render_snapshot(scratch, kernel_, tmp, kDefaultTessTolerance, 1.0);
            std::vector<Vec2> pairs = std::move(tmp.line_vertices);
            for (std::size_t i = 0; i + 2 < tmp.fill_vertices.size(); i += 3) {
                for (std::size_t k = 0; k < 3; ++k) {
                    pairs.push_back(tmp.fill_vertices[i + k]);
                    pairs.push_back(tmp.fill_vertices[i + (k + 1) % 3]);
                }
            }
            return pairs;
        };
        if (!dimstyle_previews_ || previewed_dimstyles_ != store_.dimstyles()) {
            auto previews = std::make_shared<std::vector<std::vector<Vec2>>>();
            for (std::size_t i = 0; i < store_.dimstyles().size(); ++i) {
                GeometryStore scratch;
                scratch.set_dimstyle_table(store_.dimstyles());
                const double h = std::max(store_.dimstyles()[i].text_height, 1e-6);
                scratch.add_dimension(DimType::Linear, {0.0, 0.0}, {8.0 * h, 0.0}, {4.0 * h, 3.0 * h},
                                      static_cast<std::uint16_t>(i));
                previews->push_back(pairs_of(scratch));
            }
            dimstyle_previews_ = std::move(previews);
            previewed_dimstyles_ = store_.dimstyles();
        }
        if (!mleaderstyle_previews_ || previewed_mleaderstyles_ != store_.mleader_styles()) {
            auto previews = std::make_shared<std::vector<std::vector<Vec2>>>();
            for (const MLeaderStyle& st : store_.mleader_styles()) {
                GeometryStore scratch;
                const double h = std::max(st.text_height, 1e-6);
                std::vector<Vec2> v{{0.0, 0.0}, {4.0 * h, 3.0 * h}};
                if (st.landing) {
                    v.push_back(v.back() + Vec2{std::max(st.landing_distance, h), 0.0});
                }
                MTextBlock b;
                b.height = h;
                b.attach = 3;
                b.pos = v.back() + Vec2{st.landing_gap, 0.0};
                DimOverrides o;
                o.arrow_type = st.arrow;
                o.arrow_size = st.arrow_size;
                o.set(DimOverrides::kArrowType, true);
                o.set(DimOverrides::kArrowSize, true);
                const EntityHandle mh = scratch.add_mleader(v, 0, b, st.text ? "Text" : "", EntityProps{}, o);
                if (!st.landing) {
                    scratch.set_mleader_flags(mh, 0);
                } else {
                    scratch.set_mleader_flags(mh, LeaderForm::kLanding);
                }
                previews->push_back(pairs_of(scratch));
            }
            mleaderstyle_previews_ = std::move(previews);
            previewed_mleaderstyles_ = store_.mleader_styles();
        }
        if (!tablestyle_previews_ || previewed_tablestyles_ != store_.table_styles()) {
            auto previews = std::make_shared<std::vector<std::vector<Vec2>>>();
            for (std::size_t i = 0; i < store_.table_styles().size(); ++i) {
                GeometryStore scratch;
                scratch.set_table_style_table(store_.table_styles());
                AddTableCommand t;
                t.rows = 4;
                t.cols = 3;
                t.cells.assign(12, TableCell{});
                t.cells[0].span_cols = 3;
                t.cells[1].span_cols = 0;
                t.cells[2].span_cols = 0;
                t.texts.assign(12, std::string("123"));
                t.texts[0] = "Title";
                t.texts[3] = t.texts[4] = t.texts[5] = "Header";
                t.col_widths = {20.0, 20.0, 20.0};
                t.row_heights = {8.0, 7.0, 7.0, 7.0};
                t.style = static_cast<std::uint16_t>(i);
                t.has_title = true;
                t.has_header = true;
                (void)add_command_to_store(scratch, t, EntityProps{});
                previews->push_back(pairs_of(scratch));
            }
            tablestyle_previews_ = std::move(previews);
            previewed_tablestyles_ = store_.table_styles();
        }
        buf.dimstyle_previews = dimstyle_previews_;
        buf.mleaderstyle_previews = mleaderstyle_previews_;
        buf.tablestyle_previews = tablestyle_previews_;
    }
    publish_image_defs(buf);
    buf.image_frame = store_.image_frame();
    buf.mspace = MspaceInfo{};
    if (const ViewportData* mv = store_.viewport(store_.mspace_viewport())) {
        buf.mspace.active = true;
        buf.mspace.layout = store_.mspace_layout();
        buf.mspace.viewport = store_.mspace_viewport();
        buf.mspace.view_center = mv->view_center;
        buf.mspace.scale = mv->scale;
        buf.mspace.paper_px_per_mm = store_.mspace_paper_px_per_mm();
        buf.mspace.frozen_layers = mv->frozen_layers;
    }
    buf.viewport_rects.clear();
    if (store_.active_space() != 0) {
        const auto& vps = store_.viewports();
        for (std::uint32_t i = 0; i < vps.slot_count(); ++i) {
            if (!vps.alive(i)) {
                continue;
            }
            const ViewportData& v = vps.data()[i];
            if (v.props.space() == store_.active_space()) {
                buf.viewport_rects.push_back(ViewportRect{
                    EntityHandle{i, vps.generations()[i], EntityKind::Viewport}, v.center, v.width, v.height});
            }
        }
    }

    // Pending object-dimension def points for the placement preview (Part C).
    buf.has_pending_dim = has_pending_dim_;
    buf.pending_dim_a = pending_dim_.a;
    buf.pending_dim_b = pending_dim_.b;
    buf.pending_dim_line_pt = pending_dim_.line_pt;
    buf.pending_dim_aux = pending_dim_.aux;
    buf.pending_dim_type = static_cast<std::uint8_t>(pending_dim_.type);
    buf.pending_dim_version = pending_dim_version_;

    // Publish the selection set (queryable API) and its segments (highlight/ghost).
    //
    // The highlight tessellation and the PR property summary depend only on WHICH
    // entities are selected and on the drawing's edit state -- not on the cursor. They
    // are rebuilt only when either changes, and a slot that already holds the current
    // build keeps it: selecting everything in a large drawing and then moving the mouse
    // must not re-tessellate the whole selection per move.
    if (!(sel_cache_valid_ && sel_cache_serial_ == edit_serial_ &&
          sel_cache_handles_ == selection_)) {
        std::vector<Command> captured;
        captured.reserve(selection_.size());
        for (const EntityHandle h : selection_) {
            if (store_.is_valid(h)) {
                captured.push_back(capture_entity(h));
            }
        }
        sel_cache_summary_ = summarize_selection(captured);
        sel_cache_lines_.clear();
        sel_cache_fills_.clear();
        std::vector<Vec2> tess;
        std::vector<Vec2> htris;
        for (const EntityHandle h : selection_) {
            kernel_.tessellate(store_, h, kDefaultTessTolerance, tess);
            // A block reference's and a dimension's lines come as disjoint pairs: joined up
            // they would draw phantom connectors (a radius dimension's centre mark to its
            // arrow, say).
            if (h.kind == EntityKind::Insert || h.kind == EntityKind::Dimension || h.kind == EntityKind::MLine) {
                for (std::size_t t = 0; t + 1 < tess.size(); t += 2) {
                    sel_cache_lines_.push_back(tess[t]);
                    sel_cache_lines_.push_back(tess[t + 1]);
                }
            } else {
                for (std::size_t t = 1; t < tess.size(); ++t) {
                    sel_cache_lines_.push_back(tess[t - 1]);
                    sel_cache_lines_.push_back(tess[t]);
                }
            }
            // A selected SOLID hatch also surfaces its fill triangles so the highlight
            // tints the whole filled region (the fill stays in the scene fill_* channels;
            // this is a derived overlay drawn render-side in the selection colour).
            if (h.kind == EntityKind::Hatch) {
                const HatchData* hd = store_.hatch(h);
                if (hd != nullptr && store_.string_of(*hd) == "SOLID") {
                    htris.clear();
                    hatch::triangulate_filled(store_.hatch_loops(*hd), htris);
                    sel_cache_fills_.insert(sel_cache_fills_.end(), htris.begin(), htris.end());
                }
            }
            // ... and a wide polyline its band (the outline of it with FILLMODE off).
            if (h.kind == EntityKind::Polyline) {
                const PolylineData* pl = store_.polyline(h);
                if (pl != nullptr && pline::has_width(store_.widths_of(*pl))) {
                    htris.clear();
                    if (store_.fillmode()) {
                        pline::band_triangles(store_.vertices_of(*pl), store_.bulges_of(*pl),
                                              store_.widths_of(*pl), pl->closed, kDefaultTessTolerance,
                                              htris);
                        sel_cache_fills_.insert(sel_cache_fills_.end(), htris.begin(), htris.end());
                    } else {
                        pline::band_outline(store_.vertices_of(*pl), store_.bulges_of(*pl),
                                            store_.widths_of(*pl), pl->closed, kDefaultTessTolerance,
                                            htris);
                        sel_cache_lines_.insert(sel_cache_lines_.end(), htris.begin(), htris.end());
                    }
                }
            }
        }
        sel_cache_handles_ = selection_;
        sel_cache_serial_ = edit_serial_;
        sel_cache_valid_ = true;
        ++sel_cache_build_;
    }
    if (buf.copied_selection_build != sel_cache_build_) {
        buf.selection = selection_;
        buf.selected_dims.clear();
        for (const EntityHandle h : selection_) {
            const DimData* d = h.kind == EntityKind::Dimension && store_.is_valid(h) ? store_.dimension(h) : nullptr;
            if (d == nullptr) {
                continue;
            }
            SelectedDim sd{h, d->type, {}};
            switch (d->type) {
            case DimType::Angular:
                sd.points = {d->a, d->b, d->line_pt};
                break;
            case DimType::Ordinate:
                sd.points = {d->a};
                break;
            default:
                sd.points = {d->a, d->b};
                break;
            }
            buf.selected_dims.push_back(std::move(sd));
        }
        // The selection's extents' size (the default spacing of a rectangular array).
        buf.selection_size = {};
        buf.has_selection_bounds = false;
        buf.selection_min = {};
        buf.selection_max = {};
        {
            bool any = false;
            Vec2 lo;
            Vec2 hi;
            for (const EntityHandle h : selection_) {
                Vec2 a;
                Vec2 b;
                if (store_.is_valid(h) && entity_aabb(store_, h, a, b)) {
                    lo = any ? Vec2{std::min(lo.x, a.x), std::min(lo.y, a.y)} : a;
                    hi = any ? Vec2{std::max(hi.x, b.x), std::max(hi.y, b.y)} : b;
                    any = true;
                }
            }
            if (any) {
                buf.selection_size = hi - lo;
                buf.selection_min = lo;
                buf.selection_max = hi;
                buf.has_selection_bounds = true;
            }
        }
        buf.selection_summary = sel_cache_summary_;
        buf.selected_line_vertices = sel_cache_lines_;
        buf.selected_fill_vertices = sel_cache_fills_;
        buf.copied_selection_build = sel_cache_build_;
    }

    // Grips of the selected set (display + hit-test) + the hot grip (grabbed during
    // a drag, else the one nearest the cursor within the pick aperture).
    buf.grips.clear();
    buf.hot_grip = -1;
    buf.hot_grip_hover = false;
    {
        std::vector<Grip> gs;
        for (const EntityHandle h : selection_) {
            if (!selectable(h)) {
                continue;
            }
            gs.clear();
            grips_of(store_, h, gs);
            for (const Grip& g : gs) {
                buf.grips.push_back(
                    GripInfo{g.pos, h, g.index, static_cast<std::uint8_t>(g.kind)});
            }
        }
        if (grip_active_) {
            for (std::size_t i = 0; i < buf.grips.size(); ++i) {
                if (buf.grips[i].handle == grip_handle_ && buf.grips[i].index == grip_index_) {
                    buf.hot_grip = static_cast<int>(i);
                    break;
                }
            }
        } else if (pick_radius_ > 0.0) {
            double best = pick_radius_ * pick_radius_;
            for (std::size_t i = 0; i < buf.grips.size(); ++i) {
                const double d2 = length_squared(buf.grips[i].pos - cursor_);
                if (d2 <= best) {
                    best = d2;
                    buf.hot_grip = static_cast<int>(i);
                }
            }
            buf.hot_grip_hover = buf.hot_grip >= 0;
        }
    }

    // Active grip drag: preview the edited entity on a TEMPORARY store (the real
    // store is untouched -- zero op-log churn) and publish its drawable geometry.
    buf.grip_preview_segments.clear();
    buf.grip_preview_fills.clear();
    if (grip_active_ && store_.is_valid(grip_handle_)) {
        grip_preview_store_.clear();
        grip_preview_store_.set_layer_table(store_.layers(), store_.current_layer());
        grip_preview_store_.set_dimstyle_table(store_.dimstyles());
        for (const auto& [h, edited] : grip_edits()) {
            const EntityProps* ep = store_.props(h);
            add_command_to_store(grip_preview_store_, edited,
                                 ep != nullptr ? *ep : EntityProps{store_.current_layer()});
        }
        RenderSnapshot tmp;
        build_render_snapshot(grip_preview_store_, kernel_, tmp, tess_tolerance_, store_.ltscale());
        buf.grip_preview_segments = std::move(tmp.line_vertices);
        buf.grip_preview_fills = std::move(tmp.fill_vertices);
    } else if (!array_preview_.empty()) {
        // The array being set up: its copies, as they would be made.
        grip_preview_store_.clear();
        grip_preview_store_.set_layer_table(store_.layers(), store_.current_layer());
        grip_preview_store_.set_dimstyle_table(store_.dimstyles());
        for (const Command& copy : array_preview_) {
            add_command_to_store(grip_preview_store_, copy, EntityProps{store_.current_layer()});
        }
        RenderSnapshot tmp;
        build_render_snapshot(grip_preview_store_, kernel_, tmp, tess_tolerance_, store_.ltscale());
        buf.grip_preview_segments = std::move(tmp.line_vertices);
        buf.grip_preview_fills = std::move(tmp.fill_vertices);
    } else if (stretch_preview_active_) {
        // Live STRETCH: the whole selection, stretched by the current cursor delta, on
        // the same scratch store and through the same publish channel as a grip drag --
        // so the renderer needs nothing new. Built by stretched_commands(), i.e. by the
        // code the commit will run, so the band shows exactly what the click will do.
        const std::vector<StretchEdit> edits = stretched_commands(stretch_preview_delta_);
        if (!edits.empty()) {
            grip_preview_store_.clear();
            grip_preview_store_.set_layer_table(store_.layers(), store_.current_layer());
            grip_preview_store_.set_dimstyle_table(store_.dimstyles());
            for (const StretchEdit& e : edits) {
                const EntityProps* ep = store_.props(e.handle);
                add_command_to_store(grip_preview_store_, e.edited,
                                     ep != nullptr ? *ep : EntityProps{store_.current_layer()});
            }
            RenderSnapshot tmp;
            build_render_snapshot(grip_preview_store_, kernel_, tmp, tess_tolerance_,
                                  store_.ltscale());
            buf.grip_preview_segments = std::move(tmp.line_vertices);
            buf.grip_preview_fills = std::move(tmp.fill_vertices);
        }
    } else if (offset_preview_active_) {
        // OFFSET's side prompt: what a click at the cursor would make, by the code the
        // click runs, on the scratch store.
        const OffsetPreviewCommand& o = offset_preview_;
        const EntityHandle h =
            (o.from_last && store_.is_valid(last_offset_)) ? last_offset_ : offset_preview_handle_;
        Command add;
        if (store_.is_valid(h) &&
            offset_result(h, o.distance, o.through, cursor_, o.gap_type, false, add)) {
            grip_preview_store_.clear();
            grip_preview_store_.set_layer_table(store_.layers(), store_.current_layer());
            grip_preview_store_.set_dimstyle_table(store_.dimstyles());
            const EntityProps* ep = store_.props(h);
            add_command_to_store(grip_preview_store_, add,
                                 ep != nullptr ? *ep : EntityProps{store_.current_layer()});
            RenderSnapshot tmp;
            build_render_snapshot(grip_preview_store_, kernel_, tmp, tess_tolerance_,
                                  store_.ltscale());
            buf.grip_preview_segments = std::move(tmp.line_vertices);
            buf.grip_preview_fills = std::move(tmp.fill_vertices);
        }
    } else if (fillet_preview_active_) {
        // FILLET / CHAMFER at the second object: what a pick at the cursor would make, made
        // by the very code the pick runs -- on copies of the two objects in an engine of
        // their own, so nothing here changes.
        const FilletPreviewCommand& fp = fillet_preview_;
        const EntityHandle h1 = pick_nearest(fp.first, fp.pick_radius);
        const EntityHandle h2 = pick_nearest(fp.at, fp.pick_radius);
        if (!h1.is_null() && !h2.is_null()) {
            GeometryEngine sim;
            sim.store_.set_layer_table(store_.layers(), store_.current_layer());
            (void)sim.create_indexed(capture_entity(h1));
            if (h2 != h1) {
                (void)sim.create_indexed(capture_entity(h2));
            }
            if (fp.chamfer) {
                sim.apply_chamfer(fp.first, fp.at, fp.d1, fp.d2, fp.pick_radius, 1, fp.trim, fp.chamfer_angle);
            } else {
                sim.apply_fillet(fp.first, fp.at, fp.radius, fp.pick_radius, 1, fp.trim);
            }
            if (sim.status_ == "Filleted." || sim.status_ == "Chamfered.") {
                RenderSnapshot tmp;
                build_render_snapshot(sim.store_, kernel_, tmp, tess_tolerance_, store_.ltscale());
                buf.grip_preview_segments = std::move(tmp.line_vertices);
                buf.grip_preview_fills = std::move(tmp.fill_vertices);
            }
        }
    } else if (hatch_preview_active_) {
        // HATCH's pick: the outline of the area a pick at the cursor fills.
        for (const std::vector<Vec2>& loop : hatch_preview_loops_) {
            for (std::size_t i = 0; i < loop.size(); ++i) {
                buf.grip_preview_segments.push_back(loop[i]);
                buf.grip_preview_segments.push_back(loop[(i + 1) % loop.size()]);
            }
        }
    } else if (trim_preview_active_) {
        // TRIM / EXTEND at the cursor: the part a pick there would trim away, or the
        // extension it would add (Quick mode: an object with nothing to trim it to whole).
        std::vector<Vec2> chain;
        const TrimPreviewCommand& tp = trim_preview_;
        if (tp.extend) {
            plan_extend_preview(tp.at, tp.radius, chain);
        } else {
            TrimPlan plan;
            if (plan_trim(tp.at, tp.radius, plan)) {
                chain = std::move(plan.removed);
            } else if (tp.quick && (plan.outcome == TrimOutcome::NoEdge || plan.outcome == TrimOutcome::Whole) &&
                       store_.is_valid(plan.h)) {
                if (plan.h.kind == EntityKind::Xline) {
                    const XlineData* x = store_.xline(plan.h);
                    chain = {x->ray ? x->base : x->base - x->dir * 1e6, x->base + x->dir * 1e6};
                } else {
                    kernel_.tessellate(store_, plan.h, tess_tolerance_, chain);
                }
            }
        }
        for (std::size_t i = 1; i < chain.size(); ++i) {
            buf.grip_preview_segments.push_back(chain[i - 1]);
            buf.grip_preview_segments.push_back(chain[i]);
        }
    } else if (paste_preview_active_ && clipboard_.has) {
        // PASTECLIP's placement: the clip at the cursor, by its base.
        fill_store_from_clipboard(grip_preview_store_, paste_preview_at_ - clipboard_.base, paste_factor(),
                                  paste_preview_at_);
        RenderSnapshot tmp;
        build_render_snapshot(grip_preview_store_, kernel_, tmp, tess_tolerance_, store_.ltscale());
        buf.grip_preview_segments = std::move(tmp.line_vertices);
        buf.grip_preview_fills = std::move(tmp.fill_vertices);
    } else if (transform_preview_active_) {
        // Live ROTATE / SCALE (or a client's MOVE / MIRROR band): every selected entity
        // under the transform, through the helpers the commit uses, on the scratch store
        // -- re-tessellated at the current zoom, with text, hatches and dimensions in
        // place, and the real store untouched.
        const TransformPreviewCommand& t = transform_preview_;
        grip_preview_store_.clear();
        grip_preview_store_.set_layer_table(store_.layers(), store_.current_layer());
        grip_preview_store_.set_dimstyle_table(store_.dimstyles());
        bool any = false;
        for (const EntityHandle h : selection_) {
            if (!store_.is_valid(h)) {
                continue;
            }
            Command edited = capture_entity(h);
            switch (t.kind) {
            case TransformPreviewCommand::Kind::Move:
                translate_cmd(edited, t.to - t.base);
                break;
            case TransformPreviewCommand::Kind::Rotate:
                rotate_cmd(edited, t.base, t.param);
                break;
            case TransformPreviewCommand::Kind::Scale:
                scale_cmd(edited, t.base, t.param);
                break;
            case TransformPreviewCommand::Kind::Mirror:
                mirror_cmd(edited, t.base, t.to, mirrtext_);
                break;
            }
            const EntityProps* ep = store_.props(h);
            add_command_to_store(grip_preview_store_, edited,
                                 ep != nullptr ? *ep : EntityProps{store_.current_layer()});
            any = true;
        }
        if (any) {
            RenderSnapshot tmp;
            build_render_snapshot(grip_preview_store_, kernel_, tmp, tess_tolerance_,
                                  store_.ltscale());
            buf.grip_preview_segments = std::move(tmp.line_vertices);
            buf.grip_preview_fills = std::move(tmp.fill_vertices);
        }
    }
    // PEDIT's vertex editor: an X on the current vertex, eight pixels across.
    if (store_.is_valid(pv_handle_) && pv_handle_.kind == EntityKind::Polyline) {
        // The vertices placed: a fitted polyline's frame.
        const PolylineData* pv_pl = store_.polyline(pv_handle_);
        const auto vs = store_.frame_of(*pv_pl).empty() ? store_.vertices_of(*pv_pl) : store_.frame_of(*pv_pl);
        if (!vs.empty()) {
            const Vec2 p = vs[std::min(pv_index_, vs.size() - 1)];
            const double r = 4.0 * view_world_per_px_;
            buf.grip_preview_segments.insert(buf.grip_preview_segments.end(),
                                             {p + Vec2{-r, -r}, p + Vec2{r, r}, p + Vec2{-r, r}, p + Vec2{r, -r}});
        }
    }

    // Rollover (hover) candidate: the entity under the cursor's pick-box. Same
    // pick query as a single click; render-side highlight, no extra handoff.
    buf.has_hover = false;
    buf.hover_closed = false;
    buf.hover_block = -1;
    buf.hover = EntityHandle{};
    buf.hover_line_vertices.clear();
    if (pick_radius_ > 0.0) {
        const EntityHandle hv = pick_nearest(cursor_, pick_radius_);
        if (!hv.is_null() && !sel_contains(hv)) { // don't hover-highlight selected entities
            buf.hover = hv;
            buf.has_hover = true;
            if (const PolylineData* pl = hv.kind == EntityKind::Polyline ? store_.polyline(hv) : nullptr) {
                buf.hover_closed = pl->closed;
            }
            if (const InsertData* in = hv.kind == EntityKind::Insert ? store_.insert(hv) : nullptr) {
                buf.hover_block = in->block;
            }
            std::vector<Vec2> tess;
            kernel_.tessellate(store_, hv, kDefaultTessTolerance, tess);
            if (hv.kind == EntityKind::Insert || hv.kind == EntityKind::Dimension ||
                hv.kind == EntityKind::MLine) { // disjoint pairs
                for (std::size_t s = 0; s + 1 < tess.size(); s += 2) {
                    buf.hover_line_vertices.push_back(tess[s]);
                    buf.hover_line_vertices.push_back(tess[s + 1]);
                }
            } else {
                for (std::size_t s = 1; s < tess.size(); ++s) {
                    buf.hover_line_vertices.push_back(tess[s - 1]);
                    buf.hover_line_vertices.push_back(tess[s]);
                }
            }
        }
    }

    buf.has_snap = false;
    buf.snap_type = SnapType::None;
    buf.snap_has_path = false;
    buf.snap_acquired.clear();
    if (osnap_enabled_ && pick_radius_ > 0.0) {
        const std::optional<Vec2> from = has_from_ ? std::optional<Vec2>(from_) : std::nullopt;
        const SnapResult s = compute_snap(store_, kernel_, grid_, cursor_, pick_radius_, snap_mask_,
                                          from, ext_paths_);
        if (s.found) {
            buf.has_snap = true;
            buf.snap_point = s.point;
            buf.snap_type = s.type;
            buf.snap_has_path = s.has_path;
            buf.snap_path_from = s.path_from;
        }
        for (const ExtensionPath& e : ext_paths_) {
            buf.snap_acquired.push_back(e.from);
        }
    }

    buf.status = status_;
    buf.status_version = status_version_;
    buf.dirty = block_test_editor_ ? block_test_editor_->dirty : dirty_;
    buf.document_version = document_version_;
    buf.lineweight_display = lineweight_display_;

    // Multi-document tab strip: every open document (active doc's dirty is the live flag;
    // inactive docs report their parked dirty). The UI renders the tabs purely from this.
    buf.documents.clear();
    buf.documents.reserve(doc_metas_.size());
    for (std::size_t i = 0; i < doc_metas_.size(); ++i) {
        DocumentInfo di;
        di.id = doc_metas_[i].id;
        di.name = doc_metas_[i].name;
        di.path = doc_metas_[i].path;
        di.disk_stamp = doc_metas_[i].disk_stamp;
        if (i == active_idx_) {
            di.dirty = buf.dirty;
        } else {
            const auto it = parked_.find(doc_metas_[i].id);
            di.dirty = it != parked_.end() && it->second.dirty;
        }
        buf.documents.push_back(std::move(di));
    }
    buf.saves_handled = saves_handled_;
    buf.active_document_id =
        active_idx_ < doc_metas_.size() ? doc_metas_[active_idx_].id : 0;

    buf.geometry_version = geom_version_;
    buf.version = version_.fetch_add(1, std::memory_order_acq_rel) + 1;
    buf.checksum = buf.compute_checksum();
    snapshots_.publish();
}

void GeometryEngine::report(std::string message) {
    status_ = std::move(message);
    ++status_version_;
}

} // namespace musacad::core
