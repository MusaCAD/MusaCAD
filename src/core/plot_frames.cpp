// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// SMARTPLOT's search: the sheets drawn in a space, found by their frames, put in order and
// matched to the paper they were drawn for.

#include "musacad/core/plot_frames.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <set>

#include "musacad/core/block_resolve.hpp"
#include "musacad/core/entity_bounds.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/insert_clip.hpp"
#include "musacad/core/math/mat3.hpp"
#include "musacad/core/name_match.hpp"

namespace musacad::core {

namespace {

struct Box {
    Vec2 lo{std::numeric_limits<double>::max(), std::numeric_limits<double>::max()};
    Vec2 hi{std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest()};
    [[nodiscard]] bool empty() const { return !(hi.x > lo.x && hi.y > lo.y); }
    [[nodiscard]] double w() const { return hi.x - lo.x; }
    [[nodiscard]] double h() const { return hi.y - lo.y; }
    [[nodiscard]] double area() const { return empty() ? 0.0 : w() * h(); }
    [[nodiscard]] double longer() const { return std::max(w(), h()); }
    void add(Vec2 p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    /// `o` is inside this one, or the same.
    [[nodiscard]] bool holds(const Box& o, double tol) const {
        return o.lo.x >= lo.x - tol && o.lo.y >= lo.y - tol && o.hi.x <= hi.x + tol && o.hi.y <= hi.y + tol;
    }
    [[nodiscard]] bool same(const Box& o, double tol) const { return holds(o, tol) && o.holds(*this, tol); }
    [[nodiscard]] bool holds(Vec2 p) const { return p.x >= lo.x && p.x <= hi.x && p.y >= lo.y && p.y <= hi.y; }
};

/// A level or upright line: `at` across, from `a` to `b` along.
struct Span {
    double at = 0.0;
    double a = 0.0;
    double b = 0.0;
};

struct Lines {
    std::vector<Span> level;
    std::vector<Span> upright;

    void add(Vec2 p, Vec2 q) {
        const double dx = std::abs(q.x - p.x);
        const double dy = std::abs(q.y - p.y);
        if (dx > 0.0 && dy <= 1e-6 * dx) {
            level.push_back({(p.y + q.y) * 0.5, std::min(p.x, q.x), std::max(p.x, q.x)});
        } else if (dy > 0.0 && dx <= 1e-6 * dy) {
            upright.push_back({(p.x + q.x) * 0.5, std::min(p.y, q.y), std::max(p.y, q.y)});
        }
    }
};

/// The longest lines are the ones a frame is made of; a drawing of a million short ones is
/// still searched at once.
constexpr std::size_t kMostLines = 3000;
/// A rectangle without a title block is at least this much of the longest sheet found: one that
/// only happens to have the proportions of paper is mostly much smaller. A detail sheet can be
/// at 1:5 beside sheets at 1:50, so not more: a sheet too many is seen, one missing is not.
constexpr double kSmallestSheet = 0.04;

void keep_longest(std::vector<Span>& v) {
    if (v.size() > kMostLines) {
        std::nth_element(v.begin(), v.begin() + kMostLines, v.end(),
                         [](const Span& x, const Span& y) { return x.b - x.a > y.b - y.a; });
        v.resize(kMostLines);
    }
}

/// The lines that lie on one another or meet end to end, as one.
std::vector<Span> joined(std::vector<Span> v, double tol) {
    std::sort(v.begin(), v.end(), [](const Span& x, const Span& y) { return x.at < y.at; });
    std::vector<Span> out;
    for (std::size_t i = 0; i < v.size();) {
        std::size_t j = i + 1;
        while (j < v.size() && v[j].at - v[i].at <= tol) {
            ++j;
        }
        std::sort(v.begin() + static_cast<std::ptrdiff_t>(i), v.begin() + static_cast<std::ptrdiff_t>(j),
                  [](const Span& x, const Span& y) { return x.a < y.a; });
        Span run = v[i];
        for (std::size_t k = i + 1; k < j; ++k) {
            if (v[k].a <= run.b + tol) {
                run.b = std::max(run.b, v[k].b);
            } else {
                out.push_back(run);
                run = v[k];
            }
        }
        out.push_back(run);
        i = j;
    }
    return out;
}

/// The rectangles these lines bound: every level line that is a bottom edge, between the
/// upright lines at its two ends, up to each level line that closes it.
void rectangles_of(Lines lines, std::vector<Box>& out) {
    keep_longest(lines.level);
    keep_longest(lines.upright);
    if (lines.level.size() < 2 || lines.upright.size() < 2) {
        return;
    }
    double reach = 0.0;
    double longest = 0.0;
    for (const auto* v : {&lines.level, &lines.upright}) {
        for (const Span& s : *v) {
            reach = std::max({reach, std::abs(s.at), std::abs(s.a), std::abs(s.b)});
            longest = std::max(longest, s.b - s.a);
        }
    }
    const double tol = std::max(1e-9 * reach, 1e-5 * longest);
    const std::vector<Span> level = joined(lines.level, tol);
    const std::vector<Span> upright = joined(lines.upright, tol);
    // Sheets side by side can share an edge: the lines as drawn are bottom edges too.
    std::vector<Span> bottoms = level;
    bottoms.insert(bottoms.end(), lines.level.begin(), lines.level.end());
    const auto rises = [&](double x, double y) -> const Span* {
        auto it = std::lower_bound(upright.begin(), upright.end(), x - tol,
                                   [](const Span& s, double v) { return s.at < v; });
        for (; it != upright.end() && it->at <= x + tol; ++it) {
            if (it->a <= y + tol && it->b > y + tol) {
                return &*it;
            }
        }
        return nullptr;
    };
    for (const Span& s : bottoms) {
        const Span* left = rises(s.a, s.at);
        const Span* right = left != nullptr ? rises(s.b, s.at) : nullptr;
        if (right == nullptr) {
            continue;
        }
        const double top = std::min(left->b, right->b);
        auto it = std::upper_bound(level.begin(), level.end(), s.at + tol,
                                   [](double v, const Span& t) { return v < t.at; });
        for (; it != level.end() && it->at <= top + tol; ++it) {
            if (it->a <= s.a + tol && it->b >= s.b - tol) {
                out.push_back({{left->at, s.at}, {right->at, it->at}});
            }
        }
    }
}

/// The boxes no other one is inside of, each once. A tolerance of a ten-thousandth of the
/// larger box: two outlines drawn over each other are one.
std::vector<Box> outermost(std::vector<Box> boxes) {
    std::erase_if(boxes, [](const Box& b) { return b.empty(); });
    std::sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.area() > b.area(); });
    std::vector<Box> out;
    for (const Box& b : boxes) {
        if (std::none_of(out.begin(), out.end(), [&](const Box& o) { return o.holds(b, 1e-4 * o.longer()); })) {
            out.push_back(b);
        }
    }
    return out;
}

/// Sheets in a grid that touch make larger rectangles, which can have the proportions of a
/// sheet as well: four A3 are an A1, two an A2. Where four or more of one size fill a
/// rectangle, that size is the sheet, and what two or more of them fill goes.
void drop_grids(std::vector<Box>& boxes) {
    std::sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.area() > b.area(); });
    std::vector<Box> once;
    for (const Box& b : boxes) {
        if (std::none_of(once.begin(), once.end(), [&](const Box& o) { return o.same(b, 1e-4 * o.longer()); })) {
            once.push_back(b);
        }
    }
    // How many boxes of `cell`'s size fill `b`; 0 when they do not.
    const auto filled_by = [&](const Box& b, const Box& cell) -> std::ptrdiff_t {
        const double tol = 1e-3 * cell.longer();
        if (cell.area() > 0.51 * b.area() || cell.area() < 0.01 * b.area() || !b.holds(cell, tol)) {
            return 0;
        }
        const auto cells = std::count_if(once.begin(), once.end(), [&](const Box& o) {
            return b.holds(o, tol) && std::abs(o.w() - cell.w()) <= tol && std::abs(o.h() - cell.h()) <= tol;
        });
        return static_cast<double>(cells) * cell.area() >= 0.98 * b.area() ? cells : 0;
    };
    std::vector<Box> sheets; // the sizes that fill a grid
    for (const Box& cell : once) {
        if (std::any_of(once.begin(), once.end(), [&](const Box& b) { return filled_by(b, cell) >= 4; })) {
            sheets.push_back(cell);
        }
    }
    boxes.clear();
    std::copy_if(once.begin(), once.end(), std::back_inserter(boxes), [&](const Box& b) {
        return std::none_of(sheets.begin(), sheets.end(), [&](const Box& cell) { return filled_by(b, cell) >= 2; });
    });
}

struct Search {
    const GeometryStore& store;
    const PlotFrameSearch& what;

    [[nodiscard]] bool shown(const EntityProps& p) const {
        const Layer* l = store.layer(p.layer);
        return !p.hidden() && (l == nullptr || (l->on && !l->frozen));
    }
    [[nodiscard]] bool named_layer(std::uint16_t layer) const {
        const Layer* l = store.layer(layer);
        return l != nullptr && list_match(what.names, l->name);
    }

    /// The straight edges of a block and of those in it. With `layers`, only the ones on the
    /// layers named; layer 0 in a block is the layer of its reference.
    void block_lines(const InsertData& in, const Mat3& outer, std::uint16_t layer, bool layers, int depth,
                     Lines& out) const {
        if (in.block >= store.blocks().size() || depth >= kMaxBlockDepth) {
            return;
        }
        const BlockDef& def = store.blocks()[in.block];
        const Mat3 m = outer * clip::placement(in.pos, in.scale_x, in.scale_y, in.rotation, def.base);
        const auto of = [&](const EntityProps& p) { return p.layer == 0 ? layer : p.layer; };
        const auto wanted = [&](const EntityProps& p) {
            const Layer* l = store.layer(of(p));
            return (l == nullptr || (l->on && !l->frozen)) && (!layers || named_layer(of(p)));
        };
        for (const LineData& l : def.content.lines) {
            if (wanted(l.props)) {
                out.add(m.transform_point(l.a), m.transform_point(l.b));
            }
        }
        for (const BlockPolyline& pl : def.content.polylines) {
            if (wanted(pl.props)) {
                chain(pl.verts, pl.bulges, pl.closed, m, out);
            }
        }
        for (const BlockInsert& nested : def.content.inserts) {
            block_lines(nested, m, of(nested.props), layers, depth + 1, out);
        }
    }

    static void chain(std::span<const Vec2> v, std::span<const double> bulges, bool closed, const Mat3& m, Lines& out) {
        const std::size_t n = v.size();
        for (std::size_t i = 0; i + (closed ? 0 : 1) < n; ++i) {
            if (i >= bulges.size() || bulges[i] == 0.0) {
                out.add(m.transform_point(v[i]), m.transform_point(v[(i + 1) % n]));
            }
        }
    }

    [[nodiscard]] const std::string& block_name(const BlockDef& def) const {
        return def.dynamic_of.empty() ? def.name : def.dynamic_of;
    }

    [[nodiscard]] std::vector<std::pair<std::string, std::string>> attributes(const BlockDef& def,
                                                                              const std::vector<std::string>& values) const {
        std::vector<std::pair<std::string, std::string>> out;
        for (std::size_t i = 0; i < def.content.attdefs.size(); ++i) {
            const BlockAttDef& a = def.content.attdefs[i];
            const bool own = i < values.size() && (a.flags & kAttConstant) == 0;
            out.emplace_back(a.tag, own ? values[i] : a.def);
        }
        return out;
    }

    /// The references of the blocks named, also inside other blocks and external references.
    void named_blocks(const InsertData& in, const std::vector<std::string>& values, const Mat3& outer, int depth,
                      std::uint32_t order, std::vector<std::pair<PlotFrame, std::uint32_t>>& out) const {
        if (in.block >= store.blocks().size() || depth >= kMaxBlockDepth) {
            return;
        }
        const BlockDef& def = store.blocks()[in.block];
        const Mat3 m = outer * clip::placement(in.pos, in.scale_x, in.scale_y, in.rotation, def.base);
        if (!list_match(what.names, block_name(def))) {
            for (const BlockInsert& nested : def.content.inserts) {
                named_blocks(nested, nested.attribs, m, depth + 1, order, out);
            }
            return;
        }
        Lines lines;
        block_lines(in, outer, in.props.layer, false, depth, lines);
        std::vector<Box> boxes;
        rectangles_of(lines, boxes);
        Box all;
        std::vector<InsertSeg> shape;
        resolve_block_shape(store, in.block, 1.0, 1e9, shape);
        const Mat3 placed = m * clip::placement({0.0, 0.0}, 1.0, 1.0, 0.0, {-def.base.x, -def.base.y});
        for (const InsertSeg& s : shape) {
            all.add(placed.transform_point(s.a));
            all.add(placed.transform_point(s.b));
        }
        Box frame;
        for (const Box& b : boxes) {
            if (b.area() > frame.area()) {
                frame = b;
            }
        }
        if (frame.area() < 0.5 * all.area()) {
            frame = all; // no outline of its own: all of the block
        }
        if (!frame.empty()) {
            out.push_back({PlotFrame{frame.lo, frame.hi, block_name(def), attributes(def, values)}, order});
        }
    }
};

/// The title block of a frame that has none yet: the reference inside it with the most
/// attributes.
void find_title_block(const Search& s, std::uint8_t space, PlotFrame& f) {
    const double tol = 1e-3 * std::max(f.width(), f.height());
    const Box frame{{f.lo.x - tol, f.lo.y - tol}, {f.hi.x + tol, f.hi.y + tol}};
    std::size_t most = 0;
    const auto& inserts = s.store.inserts();
    for (std::uint32_t i = 0; i < inserts.slot_count(); ++i) {
        const InsertData& in = inserts.data()[i];
        if (!inserts.alive(i) || in.props.space() != space || in.block >= s.store.blocks().size() || !s.shown(in.props)) {
            continue;
        }
        const BlockDef& def = s.store.blocks()[in.block];
        if (def.content.attdefs.size() <= most) {
            continue;
        }
        Vec2 lo;
        Vec2 hi;
        const EntityHandle h{i, inserts.generations()[i], EntityKind::Insert};
        if (entity_aabb(s.store, h, lo, hi) && frame.holds((lo + hi) * 0.5)) {
            most = def.content.attdefs.size();
            f.block = s.block_name(def);
            f.attributes = s.attributes(def, s.store.insert_attribs(in));
        }
    }
}

/// Into rows from the top down, each from left to right -- or into columns from the left, each
/// from the top down. Frames whose middles are within half a sheet are in one row.
void put_in_order(std::vector<PlotFrame>& frames, bool rows) {
    const auto across = [&](const PlotFrame& f) { return rows ? -(f.lo.y + f.hi.y) * 0.5 : (f.lo.x + f.hi.x) * 0.5; };
    const auto along = [&](const PlotFrame& f) { return rows ? (f.lo.x + f.hi.x) * 0.5 : -(f.lo.y + f.hi.y) * 0.5; };
    const auto size = [&](const PlotFrame& f) { return rows ? f.height() : f.width(); };
    std::stable_sort(frames.begin(), frames.end(),
                     [&](const PlotFrame& a, const PlotFrame& b) { return across(a) < across(b); });
    for (std::size_t i = 0; i < frames.size();) {
        std::size_t j = i + 1;
        while (j < frames.size() && across(frames[j]) - across(frames[i]) < 0.5 * std::max(size(frames[i]), size(frames[j]))) {
            ++j;
        }
        std::stable_sort(frames.begin() + static_cast<std::ptrdiff_t>(i), frames.begin() + static_cast<std::ptrdiff_t>(j),
                         [&](const PlotFrame& a, const PlotFrame& b) { return along(a) < along(b); });
        i = j;
    }
}

std::string upper(std::string_view s) {
    std::string r(s);
    for (char& c : r) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return r;
}

/// The words of a name: "A1_Title-Block" is A1, TITLE and BLOCK.
std::vector<std::string> words(std::string_view s) {
    std::vector<std::string> out(1);
    for (const char c : upper(s)) {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0) {
            out.back() += c;
        } else if (!out.back().empty()) {
            out.emplace_back();
        }
    }
    if (out.back().empty()) {
        out.pop_back();
    }
    return out;
}

/// Sheets whose sides are 1 to the square root of 2: no other rectangle is likely to be.
bool iso_shape(const Box& b) {
    return std::abs(b.longer() / std::min(b.w(), b.h()) - std::sqrt(2.0)) < 0.004;
}

} // namespace

std::vector<PlotFrame> find_plot_frames(const GeometryStore& store, const PlotFrameSearch& search,
                                        std::span<const PaperSize> papers) {
    const Search s{store, search};
    std::vector<std::pair<PlotFrame, std::uint32_t>> found; // and where it is in the drawing order
    const auto& inserts = store.inserts();
    if (search.by == PlotFrameSearch::By::Block) {
        for (std::uint32_t i = 0; i < inserts.slot_count(); ++i) {
            const InsertData& in = inserts.data()[i];
            if (inserts.alive(i) && in.props.space() == search.space && s.shown(in.props)) {
                s.named_blocks(in, store.insert_attribs(in), Mat3::identity(), 0, in.props.order, found);
            }
        }
    } else {
        const bool layers = search.by == PlotFrameSearch::By::Layer;
        const auto wanted = [&](const EntityProps& p) {
            return p.space() == search.space && s.shown(p) && (!layers || s.named_layer(p.layer));
        };
        std::vector<std::pair<Box, std::uint32_t>> boxes;
        std::vector<Box> some;
        const auto take = [&](const Lines& lines, std::uint32_t order) {
            some.clear();
            rectangles_of(lines, some);
            for (const Box& b : some) {
                boxes.emplace_back(b, order);
            }
        };
        // A closed polyline and a block are frames of their own; loose lines are searched
        // together, with the edges of the polylines that are not closed.
        Lines loose;
        for (std::uint32_t i = 0; i < store.lines().slot_count(); ++i) {
            const LineData& l = store.lines().data()[i];
            if (store.lines().alive(i) && wanted(l.props)) {
                loose.add(l.a, l.b);
            }
        }
        for (std::uint32_t i = 0; i < store.polylines().slot_count(); ++i) {
            const PolylineData& pl = store.polylines().data()[i];
            if (!store.polylines().alive(i) || !wanted(pl.props) || pl.count < 2) {
                continue;
            }
            Lines own;
            Search::chain(store.polyline_vertices().subspan(pl.offset, pl.count), store.bulges_of(pl), pl.closed,
                          Mat3::identity(), own);
            if (own.level.size() >= 2 && own.upright.size() >= 2) {
                take(own, pl.props.order);
            } else {
                loose.level.insert(loose.level.end(), own.level.begin(), own.level.end());
                loose.upright.insert(loose.upright.end(), own.upright.begin(), own.upright.end());
            }
        }
        for (std::uint32_t i = 0; i < inserts.slot_count(); ++i) {
            const InsertData& in = inserts.data()[i];
            if (inserts.alive(i) && in.props.space() == search.space && s.shown(in.props)) {
                Lines own;
                s.block_lines(in, Mat3::identity(), in.props.layer, layers, 0, own);
                take(own, in.props.order);
            }
        }
        take(loose, 0);

        std::vector<Box> sheets;
        for (const auto& b : boxes) {
            sheets.push_back(b.first);
        }
        if (!layers) {
            // Only what has a sheet's proportions. The border line inside a sheet's edge
            // counts where no edges are drawn.
            std::vector<Box> edges;
            std::vector<Box> borders;
            for (const Box& b : sheets) {
                if (b.empty()) {
                    continue;
                }
                const auto m = match_paper({b.lo, b.hi, {}, {}}, store.units(), papers);
                if ((m && !m->border) || iso_shape(b)) {
                    edges.push_back(b);
                } else if (m) {
                    borders.push_back(b);
                }
            }
            sheets = edges.empty() ? std::move(borders) : std::move(edges);
        }
        drop_grids(sheets);
        sheets = outermost(std::move(sheets));
        const double longest = sheets.empty() ? 0.0 : std::max_element(sheets.begin(), sheets.end(), [](const Box& a, const Box& b) {
            return a.longer() < b.longer();
        })->longer();
        for (const Box& b : sheets) {
            std::uint32_t order = 0;
            for (const auto& [box, at] : boxes) {
                if (box.same(b, 1e-4 * b.longer())) {
                    order = std::max(order, at);
                }
            }
            PlotFrame f{b.lo, b.hi, {}, {}};
            find_title_block(s, search.space, f);
            if (f.attributes.empty() && b.longer() < kSmallestSheet * longest) {
                continue;
            }
            found.emplace_back(std::move(f), order);
        }
    }
    if (search.window) {
        Box w;
        w.add(search.window->first);
        w.add(search.window->second);
        std::erase_if(found, [&](const auto& f) { return !w.holds(Box{f.first.lo, f.first.hi}, 1e-6 * w.longer()); });
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    std::vector<PlotFrame> frames;
    for (auto& f : found) {
        frames.push_back(std::move(f.first));
    }
    if (search.order != PlotFrameSearch::Order::Drawn) {
        put_in_order(frames, search.order == PlotFrameSearch::Order::Rows);
    }
    if (search.reverse) {
        std::reverse(frames.begin(), frames.end());
    }
    return frames;
}

std::optional<PaperMatch> match_paper(const PlotFrame& frame, const DrawingUnits& units,
                                      std::span<const PaperSize> papers) {
    static constexpr std::array kMetric{1.0,   2.0,   2.5,   5.0,   10.0,   15.0,   20.0,   25.0,   30.0,   40.0,   50.0,  75.0,
                                        100.0, 125.0, 150.0, 200.0, 250.0,  300.0,  400.0,  500.0,  750.0,  1000.0, 1250.0,
                                        1500.0, 2000.0, 2500.0, 5000.0, 10000.0, 20000.0, 25000.0, 50000.0,
                                        0.5,   0.2,   0.1};
    static constexpr std::array kImperial{1.0,  2.0,  4.0,   8.0,   12.0,  16.0,  24.0,  32.0,  48.0,   64.0,  96.0,
                                          128.0, 192.0, 384.0, 120.0, 240.0, 360.0, 480.0, 600.0, 1200.0, 0.5,   0.25};
    // The filing margin and the other three, of the borders in common use (ISO 5457 first).
    static constexpr std::array<std::array<double, 2>, 7> kMargins{
        {{20.0, 10.0}, {10.0, 10.0}, {5.0, 5.0}, {20.0, 5.0}, {25.0, 10.0}, {25.0, 5.0}, {20.0, 20.0}}};
    const double w = frame.width();
    const double h = frame.height();
    if (!(w > 0.0 && h > 0.0)) {
        return std::nullopt;
    }
    std::vector<std::string> named = words(frame.block);
    for (const auto& [tag, value] : frame.attributes) {
        const std::string t = upper(tag);
        if (t.find("SIZE") != std::string::npos || t.find("PAPER") != std::string::npos ||
            t.find("FORMAT") != std::string::npos) {
            const std::vector<std::string> more = words(value);
            named.insert(named.end(), more.begin(), more.end());
        }
    }
    std::optional<PaperMatch> best;
    std::array<double, 6> best_cost{};
    const auto look = [&](double unit_mm, bool imperial) {
        const std::span<const double> scales = imperial ? std::span<const double>(kImperial) : std::span<const double>(kMetric);
        const bool landscape = w >= h;
        for (const PaperSize& p : papers) {
            const double pw = landscape ? p.long_mm : p.short_mm;
            const double ph = landscape ? p.short_mm : p.long_mm;
            bool by_name = false;
            for (const std::string& n : named) {
                const PaperSize* q = n.size() > 1 ? find_paper(n, papers) : nullptr;
                by_name = by_name || (q != nullptr && *q == p);
            }
            for (const double scale : scales) {
                const double fw = w * unit_mm / scale;
                const double fh = h * unit_mm / scale;
                if (fw > pw * 1.01 || fw < pw * 0.7) {
                    continue;
                }
                const auto consider = [&](double off, double most, bool border, double shift) {
                    if (off > most) {
                        return;
                    }
                    const std::array<double, 6> cost{by_name ? 0.0 : 1.0,
                                                     border ? 1.0 : 0.0,
                                                     std::floor(off / most * 5.0),
                                                     scale == 1.0 ? 0.0 : 1.0,
                                                     scale < 1.0 ? 1.0 : 0.0,
                                                     -p.long_mm};
                    if (!best || cost < best_cost) {
                        best_cost = cost;
                        best = PaperMatch{p, landscape, unit_mm / scale, border, shift};
                    }
                };
                consider(std::max(std::abs(fw - pw), std::abs(fh - ph)), 0.0015 * p.long_mm, false, 0.0);
                for (const auto& [filing, other] : kMargins) {
                    consider(std::max(std::abs(fw - (pw - filing - other)), std::abs(fh - (ph - 2.0 * other))), 0.3, true,
                             (filing - other) * 0.5);
                }
            }
        }
    };
    const std::uint8_t u = units.insunits;
    if (u != 0) {
        const bool imperial = u == 1 || u == 2 || u == 3 || u == 8 || u == 9 || u == 10;
        look(units::insunits_factor(u, 4), imperial);
    } else {
        look(1.0, false);
        if (!best || best->border) {
            look(25.4, true);
        }
    }
    return best;
}

std::string frame_attribute(const PlotFrame& frame, std::string_view tag) {
    for (const auto& [t, value] : frame.attributes) {
        if (same_table_name(t, tag)) {
            return value;
        }
    }
    return {};
}

std::string sheet_name_tag(std::span<const PlotFrame> frames) {
    std::map<std::string, std::set<std::string>> values;
    std::vector<std::string> tags;
    for (const PlotFrame& f : frames) {
        for (const auto& [tag, value] : f.attributes) {
            if (!value.empty() && values[tag].insert(value).second && values[tag].size() == 1) {
                tags.push_back(tag);
            }
        }
    }
    std::string best;
    int best_score = 0;
    for (const std::string& tag : tags) {
        const std::string t = upper(tag);
        const auto has = [&](const char* part) { return t.find(part) != std::string::npos; };
        const bool number = has("NO") || has("NUM") || has("NR") || has("#");
        int score = 0;
        if (has("SCALE") || has("SIZE") || has("DATE") || has("TOTAL") || has("REV")) {
            continue;
        }
        if (has("DWG") || has("DRG") || has("DRAWING")) {
            score = number ? 5 : 3;
        } else if (has("SHEET") || has("SHT")) {
            score = number ? 4 : 3;
        } else if (has("TITLE") || has("NAME")) {
            score = 2;
        }
        // Worth more when it tells the sheets apart.
        if (score > 0 && values[tag].size() == frames.size()) {
            score += 10;
        }
        if (score > best_score) {
            best_score = score;
            best = tag;
        }
    }
    return best;
}

} // namespace musacad::core
