// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/compare.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <numeric>
#include <string_view>
#include <unordered_map>

#include "musacad/core/entity_bounds.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/geometry_kernel.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/object_fields.hpp"

namespace musacad::core {

namespace {

constexpr double kDrawnTolerance = 0.05; ///< how finely curves without a form of their own are compared
constexpr char kSeparator = '\x1f';

/// The texts in a block and in the blocks inside it.
void block_words(const GeometryStore& store, std::uint16_t block, int depth, std::string& out) {
    const BlockDef* def = store.block(block);
    if (def == nullptr || depth > 8) {
        return;
    }
    for (const BlockText& t : def->content.texts) {
        out += t.content;
        out += kSeparator;
    }
    for (const BlockMText& t : def->content.mtexts) {
        out += t.content;
        out += kSeparator;
    }
    for (const InsertData& in : def->content.inserts) {
        block_words(store, in.block, depth + 1, out);
    }
}

bool boxes_meet(const std::pair<Vec2, Vec2>& a, const std::pair<Vec2, Vec2>& b) {
    return a.first.x <= b.second.x && b.first.x <= a.second.x && a.first.y <= b.second.y && b.first.y <= a.second.y;
}

std::pair<Vec2, Vec2> joined(const std::pair<Vec2, Vec2>& a, const std::pair<Vec2, Vec2>& b) {
    return {{std::min(a.first.x, b.first.x), std::min(a.first.y, b.first.y)},
            {std::max(a.second.x, b.second.x), std::max(a.second.y, b.second.y)}};
}

/// Pairs each of `a` with one of `b` that `alike` accepts, looking in the cells of `cell` size
/// around `at(object)`. partner[i] is the index in `b`, or b.size().
template <class At, class Alike>
std::vector<std::size_t> pair_up(const std::vector<ComparedObject>& a, const std::vector<ComparedObject>& b, double cell,
                                 At at, Alike alike) {
    struct Cell {
        std::int64_t x;
        std::int64_t y;
        bool operator==(const Cell&) const = default;
    };
    struct Hash {
        std::size_t operator()(const Cell& c) const noexcept {
            return static_cast<std::size_t>(static_cast<std::uint64_t>(c.x) * 0x9E3779B97F4A7C15ull ^
                                            static_cast<std::uint64_t>(c.y) * 0xC2B2AE3D27D4EB4Full);
        }
    };
    const auto cell_of = [cell](Vec2 p) {
        const auto one = [cell](double v) {
            return static_cast<std::int64_t>(std::clamp(std::floor(v / cell), -9.0e18, 9.0e18));
        };
        return Cell{one(p.x), one(p.y)};
    };
    std::unordered_map<Cell, std::vector<std::size_t>, Hash> cells;
    for (std::size_t j = 0; j < b.size(); ++j) {
        cells[cell_of(at(b[j]))].push_back(j);
    }
    std::vector<std::size_t> partner(a.size(), b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        const Cell c = cell_of(at(a[i]));
        for (std::int64_t k = 0; k < 9 && partner[i] == b.size(); ++k) {
            const auto it = cells.find(Cell{c.x + k % 3 - 1, c.y + k / 3 - 1});
            if (it == cells.end()) {
                continue;
            }
            const auto found =
                std::find_if(it->second.begin(), it->second.end(), [&](std::size_t j) { return alike(a[i], b[j]); });
            if (found != it->second.end()) {
                partner[i] = *found;
                it->second.erase(found);
            }
        }
    }
    return partner;
}

} // namespace

std::vector<ComparedObject> compared_objects(const GeometryStore& store, const IGeometryKernel& kernel,
                                             const std::vector<EntityHandle>& objects, const CompareOptions& options) {
    std::vector<ComparedObject> out;
    std::vector<Vec2> drawn;
    for (const EntityHandle h : objects) {
        const EntityProps* p = store.props(h);
        if (p == nullptr || p->space() != 0 || (!options.text && (h.kind == EntityKind::Text || h.kind == EntityKind::MText)) ||
            (!options.hatches && h.kind == EntityKind::Hatch)) {
            continue;
        }
        const std::string layer = p->layer < store.layers().size() ? store.layers()[p->layer].name : std::string("0");
        if (std::any_of(options.ignored_layers.begin(), options.ignored_layers.end(),
                        [&](const std::string& l) { return same_table_name(l, layer); })) {
            continue;
        }
        ComparedObject o;
        o.handle = h;
        for (const text::ObjectProperty& property : text::object_properties(store, kernel, h)) {
            if (property.kind == text::ObjectProperty::Kind::Text) {
                o.what += property.text + kSeparator;
            }
        }
        o.what += p->color_by_layer()   ? std::string("ByLayer")
                  : p->color_by_block() ? std::string("ByBlock")
                                        : std::to_string(p->color.r) + ',' + std::to_string(p->color.g) + ',' +
                                              std::to_string(p->color.b);
        const auto number = [&](double v) { o.numbers.push_back(v); };
        const auto point = [&](Vec2 v) {
            number(v.x);
            number(v.y);
        };
        const auto as_drawn = [&] {
            kernel.tessellate(store, h, kDrawnTolerance, drawn);
            for (const Vec2 v : drawn) {
                point(v);
            }
        };
        switch (h.kind) {
        case EntityKind::Line:
            point(store.line(h)->a);
            point(store.line(h)->b);
            break;
        case EntityKind::Circle:
            point(store.circle(h)->center);
            number(store.circle(h)->radius);
            break;
        case EntityKind::Text: {
            const TextData* t = store.text(h);
            point(t->pos);
            number(t->height);
            number(t->rotation);
            break;
        }
        case EntityKind::MText: {
            const MTextData* m = store.mtext(h);
            point(m->text.pos);
            number(m->text.height);
            number(m->text.rotation);
            break;
        }
        case EntityKind::Insert:
            point(store.insert(h)->pos);
            block_words(store, store.insert(h)->block, 0, o.what);
            as_drawn();
            break;
        case EntityKind::Leader:
            o.what += store.string_of(*store.leader(h));
            as_drawn();
            break;
        case EntityKind::Table:
            for (const TableCellView& cell : store.table_cell_views(*store.table(h))) {
                o.what += cell.text;
                o.what += kSeparator;
            }
            as_drawn();
            break;
        default:
            as_drawn();
            break;
        }
        if (!entity_aabb(store, h, o.lo, o.hi)) {
            o.lo = o.hi = o.numbers.size() > 1 ? Vec2{o.numbers[0], o.numbers[1]} : Vec2{};
        }
        out.push_back(std::move(o));
    }
    return out;
}

DrawingComparison compare_objects(const std::vector<ComparedObject>& first, const std::vector<ComparedObject>& second,
                                  double tolerance) {
    tolerance = std::max(tolerance, 1e-12);
    DrawingComparison out;
    const auto start = [](const ComparedObject& o) {
        return o.numbers.size() > 1 ? Vec2{o.numbers[0], o.numbers[1]} : o.lo;
    };
    const auto near = [&](double a, double b) { return std::abs(a - b) <= tolerance; };
    const std::vector<std::size_t> same =
        pair_up(first, second, tolerance * 4.0, start, [&](const ComparedObject& a, const ComparedObject& b) {
            return a.numbers.size() == b.numbers.size() && a.what == b.what &&
                   std::equal(a.numbers.begin(), a.numbers.end(), b.numbers.begin(), near);
        });
    std::vector<bool> taken(second.size(), false);
    std::vector<ComparedObject> gone;
    std::vector<ComparedObject> come;
    for (std::size_t i = 0; i < first.size(); ++i) {
        if (same[i] < second.size()) {
            taken[same[i]] = true;
            out.same.push_back(first[i].handle);
        } else {
            out.only_first.push_back(first[i].handle);
            gone.push_back(first[i]);
        }
    }
    for (std::size_t j = 0; j < second.size(); ++j) {
        if (!taken[j]) {
            out.only_second.push_back(second[j].handle);
            come.push_back(second[j]);
        }
    }

    // One object that was moved or edited is one change: the nearest of the same kind and
    // size goes with it, then (edited in place) the nearest of the same kind that touches it.
    double span = 0.0;
    for (const std::vector<ComparedObject>* list : {&gone, &come}) {
        for (const ComparedObject& o : *list) {
            span = std::max({span, std::abs(o.lo.x), std::abs(o.lo.y), std::abs(o.hi.x), std::abs(o.hi.y)});
        }
    }
    std::vector<DrawingChange> found;
    std::vector<bool> paired(come.size(), false);
    // Beyond this many differences the drawings have little to do with each other.
    constexpr std::size_t kMostPairs = 4000;
    const bool pairs = gone.size() <= kMostPairs && come.size() <= kMostPairs;
    const auto size_of = [](const ComparedObject& o) { return o.hi - o.lo; };
    const auto between = [](const ComparedObject& a, const ComparedObject& b) {
        return length_squared((a.lo + a.hi) * 0.5 - (b.lo + b.hi) * 0.5);
    };
    std::vector<std::size_t> partner(gone.size(), come.size());
    for (const bool moved : {true, false}) {
        for (std::size_t i = 0; pairs && i < gone.size(); ++i) {
            if (partner[i] != come.size()) {
                continue;
            }
            double best = std::numeric_limits<double>::max();
            for (std::size_t j = 0; j < come.size(); ++j) {
                if (paired[j] || come[j].handle.kind != gone[i].handle.kind) {
                    continue;
                }
                const Vec2 d = size_of(come[j]) - size_of(gone[i]);
                const double room = std::max(tolerance * 4.0, span * 1e-9);
                const bool fits = moved ? come[j].what == gone[i].what && come[j].numbers.size() == gone[i].numbers.size() &&
                                              std::abs(d.x) <= room && std::abs(d.y) <= room
                                        : boxes_meet({gone[i].lo, gone[i].hi}, {come[j].lo, come[j].hi});
                if (const double away = between(gone[i], come[j]); fits && away < best) {
                    best = away;
                    partner[i] = j;
                }
            }
            if (partner[i] != come.size()) {
                paired[partner[i]] = true;
            }
        }
    }
    for (std::size_t i = 0; i < gone.size(); ++i) {
        DrawingChange c{{{gone[i].lo, gone[i].hi}}};
        if (partner[i] != come.size()) {
            c.boxes.emplace_back(come[partner[i]].lo, come[partner[i]].hi);
        }
        found.push_back(std::move(c));
    }
    for (std::size_t j = 0; j < come.size(); ++j) {
        if (!paired[j]) {
            found.push_back(DrawingChange{{{come[j].lo, come[j].hi}}});
        }
    }

    // Differences that touch are one change: sweep the boxes from left to right.
    struct Box {
        std::pair<Vec2, Vec2> at;
        std::size_t change;
    };
    std::vector<Box> boxes;
    for (std::size_t c = 0; c < found.size(); ++c) {
        for (const auto& b : found[c].boxes) {
            boxes.push_back({b, c});
        }
    }
    std::sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.at.first.x < b.at.first.x; });
    std::vector<std::size_t> root(found.size());
    std::iota(root.begin(), root.end(), std::size_t{0});
    const auto root_of = [&](std::size_t c) {
        while (root[c] != c) {
            root[c] = root[root[c]];
            c = root[c];
        }
        return c;
    };
    std::vector<std::size_t> open;
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        std::erase_if(open, [&](std::size_t o) { return boxes[o].at.second.x < boxes[i].at.first.x; });
        for (const std::size_t o : open) {
            if (boxes_meet(boxes[o].at, boxes[i].at)) {
                root[root_of(boxes[o].change)] = root_of(boxes[i].change);
            }
        }
        open.push_back(i);
    }
    std::vector<DrawingChange> merged(found.size());
    for (std::size_t c = 0; c < found.size(); ++c) {
        std::vector<std::pair<Vec2, Vec2>>& into = merged[root_of(c)].boxes;
        into.insert(into.end(), found[c].boxes.begin(), found[c].boxes.end());
    }
    for (DrawingChange& c : merged) {
        for (bool again = true; again;) { // the boxes of one change that meet are drawn as one
            again = false;
            for (std::size_t i = 0; i < c.boxes.size() && !again; ++i) {
                for (std::size_t j = i + 1; j < c.boxes.size() && !again; ++j) {
                    if (boxes_meet(c.boxes[i], c.boxes[j])) {
                        c.boxes[i] = joined(c.boxes[i], c.boxes[j]);
                        c.boxes.erase(c.boxes.begin() + static_cast<std::ptrdiff_t>(j));
                        again = true;
                    }
                }
            }
        }
        if (!c.boxes.empty()) {
            out.changes.push_back(std::move(c));
        }
    }
    std::sort(out.changes.begin(), out.changes.end(), [](const DrawingChange& a, const DrawingChange& b) {
        const Vec2 p = a.boxes.front().first;
        const Vec2 q = b.boxes.front().first;
        return p.y != q.y ? p.y > q.y : p.x < q.x;
    });
    return out;
}

namespace {

constexpr Rgb kSame{128, 128, 128};
constexpr Rgb kOnlyHere{0, 200, 80};
constexpr Rgb kOnlyThere{235, 60, 60};
constexpr Rgb kCloud{255, 190, 0};

/// Everything in the drawing's blocks takes the color of the reference, and the styles that
/// of the object: a comparison has three colors.
void take_colors_away(GeometryStore& store) {
    const auto by_block = [](auto& list) {
        for (auto& item : list) {
            if constexpr (requires { item.props; }) {
                item.props.set_color_by_block(true);
            } else {
                item.text.props.set_color_by_block(true);
            }
        }
    };
    for (std::size_t i = 0; i < store.block_count(); ++i) {
        const auto index = static_cast<std::uint16_t>(i);
        BlockDef def = *store.block(index);
        by_block(def.content.lines);
        by_block(def.content.circles);
        by_block(def.content.arcs);
        by_block(def.content.polylines);
        by_block(def.content.texts);
        by_block(def.content.mtexts);
        by_block(def.content.attdefs);
        by_block(def.content.inserts);
        by_block(def.content.hatches);
        by_block(def.content.mlines);
        def.xref_path.clear(); // as it was when compared, not as its file is later
        def.xref_flags = 0;
        store.redefine_block(index, def);
    }
    for (std::size_t i = 0; i < store.dimstyles().size(); ++i) {
        DimStyle s = store.dimstyles()[i];
        s.dim_color = s.ext_color = s.text_color = s.arrow_color = ElementColor{};
        store.set_dimstyle(static_cast<std::uint16_t>(i), s);
    }
}

void color_objects(GeometryStore& store, const std::vector<EntityHandle>& objects, Rgb color) {
    for (const EntityHandle h : objects) {
        EntityProps p = *store.props(h);
        p.set_color_by_layer(false);
        p.color = color;
        store.set_props(h, p);
    }
}

/// A revision cloud around `box`: arcs of about `arc` long.
AddPolylineCommand cloud_around(const std::pair<Vec2, Vec2>& box, double arc) {
    AddPolylineCommand c;
    c.closed = true;
    const Vec2 corners[4] = {box.first, {box.second.x, box.first.y}, box.second, {box.first.x, box.second.y}};
    for (int side = 0; side < 4; ++side) {
        const Vec2 a = corners[side];
        const Vec2 b = corners[(side + 1) % 4];
        const int n = std::clamp(static_cast<int>(std::lround(length(b - a) / arc)), 1, 60);
        for (int i = 0; i < n; ++i) {
            c.points.push_back(a + (b - a) * (static_cast<double>(i) / n));
            c.bulges.push_back(0.5);
        }
    }
    return c;
}

} // namespace

void GeometryEngine::apply_compare(const CompareCommand& c) {
    if (refedit_.bedit || block_test_editor_) {
        report("COMPARE: close the Block Editor first.");
        return;
    }
    // The other drawing: an open one by its name, else a file.
    io::Document other;
    std::string other_name;
    for (std::size_t i = 0; i < doc_metas_.size(); ++i) {
        if (i != active_idx_ && doc_metas_[i].name == c.other) {
            if (const auto it = parked_.find(doc_metas_[i].id); it != parked_.end()) {
                other = io::document_from_store(it->second.store);
                other_name = c.other;
            }
        }
    }
    if (other_name.empty()) {
        const std::filesystem::path path(in_drawing_folder(c.other));
        std::string ext = path.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        const io::IoResult r =
            ext == ".dxf" ? io::load_dxf(path.string(), other) : io::load_native(path.string(), other);
        if (!r.ok) {
            report("COMPARE: cannot read \"" + c.other + "\": " + r.message);
            return;
        }
        other_name = path.filename().string();
    }
    const auto fill = [&](GeometryStore& s, const io::Document& doc) {
        s.set_font_engine(store_.font_engine());
        s.set_image_decoder(store_.image_decoder());
        io::populate_store(s, doc);
    };
    GeometryStore here;
    GeometryStore there;
    fill(here, io::document_from_store(store_));
    fill(there, other);
    const DrawingComparison result =
        compare_objects(compared_objects(here, kernel_, all_live_in(here), c.options),
                        compared_objects(there, kernel_, all_live_in(there), c.options), c.options.tolerance);

    // The comparison: this drawing's compared objects in two colors, the other's in a third.
    color_objects(here, result.same, kSame);
    color_objects(here, result.only_first, kOnlyHere);
    color_objects(there, result.only_second, kOnlyThere);
    const auto keep = [](GeometryStore& s, std::vector<EntityHandle> kept) {
        const auto before = [](EntityHandle a, EntityHandle b) {
            return a.kind != b.kind ? a.kind < b.kind : a.index < b.index;
        };
        std::sort(kept.begin(), kept.end(), before);
        for (const EntityHandle h : all_live_in(s)) {
            if (!std::binary_search(kept.begin(), kept.end(), h, before)) {
                s.remove(h);
            }
        }
        take_colors_away(s);
    };
    std::vector<EntityHandle> mine = result.same;
    mine.insert(mine.end(), result.only_first.begin(), result.only_first.end());
    keep(here, std::move(mine));
    keep(there, result.only_second);
    for (std::size_t i = 0; i < there.block_count(); ++i) { // its own blocks, whatever this drawing's hold
        const auto index = static_cast<std::uint16_t>(i);
        BlockDef def = *there.block(index);
        def.name += " (" + other_name + ")";
        if (!def.dynamic_of.empty()) {
            def.dynamic_of += " (" + other_name + ")";
        }
        there.redefine_block(index, def);
    }
    const std::string name = "Compare " + doc_metas_[active_idx_].name + " - " + other_name;
    io::Document first = io::document_from_store(here);
    first.active_space = 0;
    first.layouts.clear();
    first.groups.clear();
    first.views.clear();
    io::Document second = io::document_from_store(there);
    second.active_space = 0;
    second.display_units = first.display_units; // compared as the numbers are: nothing is scaled

    const std::string folder = active_folder();
    create_document(name);
    doc_metas_[active_idx_].folder = folder;
    io::populate_store(store_, first);
    for (const EntityHandle h : all_live()) {
        Vec2 lo;
        Vec2 hi;
        if (entity_aabb(store_, h, lo, hi)) {
            grid_.insert(h, lo, hi);
        }
    }
    if (!result.only_second.empty()) {
        Clipboard kept = std::move(clipboard_);
        PasteDocumentCommand paste;
        paste.native_text = io::serialize_native(second);
        paste.base = Vec2{};
        paste.at_cursor = false;
        apply_paste_document(paste);
        clipboard_ = std::move(kept);
    }
    // A cloud around each change, and a view of it for COMPARENEXT.
    Layer clouds;
    clouds.name = kCompareLayer;
    clouds.color = kCloud;
    EntityProps props;
    props.layer = store_.add_layer(clouds);
    Vec2 lo{};
    Vec2 hi{};
    bool any = false;
    for (const EntityHandle h : all_live()) {
        Vec2 a;
        Vec2 b;
        if (entity_aabb(store_, h, a, b)) {
            lo = any ? Vec2{std::min(lo.x, a.x), std::min(lo.y, a.y)} : a;
            hi = any ? Vec2{std::max(hi.x, b.x), std::max(hi.y, b.y)} : b;
            any = true;
        }
    }
    const double size = std::max(length(hi - lo), 1e-6);
    std::vector<NamedView> views;
    for (std::size_t i = 0; i < result.changes.size(); ++i) {
        std::pair<Vec2, Vec2> all = result.changes[i].boxes.front();
        for (const auto& b : result.changes[i].boxes) {
            const double room = std::max(length(b.second - b.first) * 0.15, size * 0.004);
            const std::pair<Vec2, Vec2> around{b.first - Vec2{room, room}, b.second + Vec2{room, room}};
            AddPolylineCommand cloud = cloud_around(around, std::max(room, length(b.second - b.first) * 0.08));
            cloud.props = props;
            create_indexed(cloud);
            all = joined(all, around);
        }
        const Vec2 d = (all.second - all.first) * 1.6;
        views.push_back({"Change " + std::to_string(i + 1), (all.first + all.second) * 0.5,
                         std::min(kCompareViewSize.x / std::max(d.x, 1e-9), kCompareViewSize.y / std::max(d.y, 1e-9)),
                         {},
                         kCompareLayer});
    }
    store_.set_named_views(std::move(views));
    undo_.clear();
    redo_.clear();
    selection_.clear();
    geom_dirty_ = true;
    dirty_ = false; // a view of two drawings: nothing to save unless it is edited
    const auto count = [](std::size_t n, const char* one, const char* many) {
        return std::to_string(n) + ' ' + (n == 1 ? one : many);
    };
    report(result.changes.empty()
               ? "COMPARE: no differences; " + count(result.same.size(), "object is", "objects are") + " the same."
               : "COMPARE: " + count(result.changes.size(), "change", "changes") + "; " +
                     std::to_string(result.only_first.size()) + " only here (green), " +
                     std::to_string(result.only_second.size()) + " only in " + other_name + " (red), " +
                     std::to_string(result.same.size()) + " in both (gray).");
}

} // namespace musacad::core
