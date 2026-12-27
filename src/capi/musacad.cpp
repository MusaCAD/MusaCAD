// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// The C API (musacad.h): plain functions over the store and the file readers and writers the
// program itself uses.

#include "musacad.h"
#include "mc_doc.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "musacad/core/block_content.hpp"
#include "musacad/core/block_resolve.hpp"
#include "musacad/core/command_edits.hpp"
#include "musacad/core/dimension.hpp"
#include "musacad/core/ellipse.hpp"
#include "musacad/core/entity_bounds.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/grips.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/math/math.hpp"
#include "musacad/core/native_kernel_2d.hpp"
#include "musacad/core/path_edit.hpp"
#include "musacad/core/text_check.hpp"
#include "musacad/core/version.hpp"

using namespace musacad::core;


namespace {

thread_local std::string last_error;

int fail(int code, std::string text) {
    last_error = std::move(text);
    return code;
}

/// Nothing thrown inside may reach a caller in another language.
template <class F, class R>
R guarded(R otherwise, F&& f) noexcept {
    try {
        last_error.clear();
        return f();
    } catch (const std::exception& e) {
        try {
            last_error = e.what();
        } catch (...) {
        }
    } catch (...) {
    }
    return otherwise;
}

// kind, generation and index in one number; index + 1, so that none is 0.
constexpr std::uint32_t kIndexBits = 32;
constexpr std::uint32_t kGenerationBits = 24;
mc_entity id_of(EntityHandle h) {
    return h.is_null() ? 0
                       : (static_cast<mc_entity>(h.kind) << (kIndexBits + kGenerationBits)) |
                             (static_cast<mc_entity>(h.generation & ((1U << kGenerationBits) - 1U)) << kIndexBits) |
                             static_cast<mc_entity>(h.index + 1U);
}
EntityHandle handle_of(mc_entity id) {
    if (id == 0) {
        return EntityHandle::null();
    }
    return {static_cast<std::uint32_t>(id & 0xFFFFFFFFU) - 1U,
            static_cast<std::uint32_t>(id >> kIndexBits) & ((1U << kGenerationBits) - 1U),
            static_cast<EntityKind>(id >> (kIndexBits + kGenerationBits))};
}

/// The object, or null with the error set.
EntityHandle object(const mc_doc* doc, mc_entity id) {
    if (doc == nullptr) {
        (void)fail(MC_ERROR_ARGUMENT, "The drawing is NULL.");
        return EntityHandle::null();
    }
    const EntityHandle h = handle_of(id);
    if (h.is_null() || (id >> 56U) > static_cast<mc_entity>(EntityKind::MLine) || !doc->store.is_valid(h)) {
        (void)fail(MC_ERROR_ENTITY, "There is no such object.");
        return EntityHandle::null();
    }
    return h;
}
int wrong_kind(const char* wanted) { return fail(MC_ERROR_ENTITY, std::string("The object is not ") + wanted + "."); }

bool finite(std::initializer_list<double> values) {
    return std::all_of(values.begin(), values.end(), [](double v) { return std::isfinite(v); });
}

size_t give(std::string_view text, char* buffer, size_t size) {
    if (buffer != nullptr && size > 0) {
        size_t n = std::min(text.size(), size - 1);
        while (n > 0 && n < text.size() && (static_cast<unsigned char>(text[n]) & 0xC0U) == 0x80U) {
            --n; // not in the middle of a character
        }
        std::memcpy(buffer, text.data(), n);
        buffer[n] = '\0';
    }
    return text.size();
}

bool same_name(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

std::optional<std::uint16_t> layer_named(const GeometryStore& s, std::string_view name) {
    for (std::size_t i = 0; i < s.layers().size(); ++i) {
        if (same_name(s.layers()[i].name, name)) {
            return static_cast<std::uint16_t>(i);
        }
    }
    return std::nullopt;
}
std::optional<std::uint16_t> block_named(const GeometryStore& s, std::string_view name) {
    for (std::size_t i = 0; i < s.block_count(); ++i) {
        if (same_name(s.blocks()[i].name, name)) {
            return static_cast<std::uint16_t>(i);
        }
    }
    return std::nullopt;
}
bool good_name(const char* name) {
    return name != nullptr && *name != '\0' && std::strpbrk(name, "<>/\\\":;?*|,=`") == nullptr;
}

Rgb rgb_of(std::int32_t color) {
    const auto part = [&](int shift) { return static_cast<std::uint8_t>((color >> shift) & 0xFF); };
    return {part(16), part(8), part(0)};
}

EntityProps fresh(const mc_doc* doc) {
    EntityProps p{};
    p.layer = doc->store.current_layer();
    return p;
}

/// Makes an object with `make(props)` when the numbers are numbers.
template <class F>
mc_entity add(mc_doc* doc, std::initializer_list<double> numbers, F&& make) {
    return guarded(mc_entity{0}, [&]() -> mc_entity {
        if (doc == nullptr || !finite(numbers)) {
            (void)fail(MC_ERROR_ARGUMENT, doc == nullptr ? "The drawing is NULL." : "A value is not a finite number.");
            return 0;
        }
        const EntityHandle h = make(fresh(doc));
        if (h.is_null()) {
            if (last_error.empty()) {
                (void)fail(MC_ERROR_ARGUMENT, "The object has no size.");
            }
            return 0;
        }
        doc->order_known = false;
        return id_of(h);
    });
}

const std::vector<EntityHandle>& in_order(mc_doc* doc) {
    if (doc->order_known) {
        return doc->order;
    }
    doc->order.clear();
    const GeometryStore& s = doc->store;
    const auto take = [&](const auto& arena, EntityKind kind) {
        for (std::uint32_t i = 0; i < arena.slot_count(); ++i) {
            if (arena.alive(i)) {
                doc->order.push_back({i, arena.generations()[i], kind});
            }
        }
    };
    take(s.points(), EntityKind::Point);
    take(s.lines(), EntityKind::Line);
    take(s.polylines(), EntityKind::Polyline);
    take(s.circles(), EntityKind::Circle);
    take(s.arcs(), EntityKind::Arc);
    take(s.splines(), EntityKind::Spline);
    take(s.ellipses(), EntityKind::Ellipse);
    take(s.xlines(), EntityKind::Xline);
    take(s.texts(), EntityKind::Text);
    take(s.attdefs(), EntityKind::AttDef);
    take(s.mtexts(), EntityKind::MText);
    take(s.dimensions(), EntityKind::Dimension);
    take(s.leaders(), EntityKind::Leader);
    take(s.mleaders(), EntityKind::MLeader);
    take(s.fcfs(), EntityKind::Fcf);
    take(s.datums(), EntityKind::Datum);
    take(s.inserts(), EntityKind::Insert);
    take(s.hatches(), EntityKind::Hatch);
    take(s.tables(), EntityKind::Table);
    take(s.images(), EntityKind::Image);
    take(s.mlines(), EntityKind::MLine);
    std::stable_sort(doc->order.begin(), doc->order.end(), [&](EntityHandle a, EntityHandle b) {
        return s.props(a)->order < s.props(b)->order;
    });
    doc->order_known = true;
    return doc->order;
}

/// A line, arc, circle or polyline as a path; no points for another object.
region::Path path_of(const GeometryStore& s, EntityHandle h, bool& closed) {
    closed = false;
    if (const LineData* l = s.line(h)) {
        return {{l->a, l->b}, {0.0}};
    }
    if (const CircleData* c = s.circle(h)) {
        closed = true;
        const Vec2 r{c->radius, 0.0};
        return {{c->center + r, c->center - r, c->center + r}, {1.0, 1.0}};
    }
    if (const ArcData* a = s.arc(h)) {
        double turn = a->end_angle - a->start_angle;
        turn -= kTwoPi * std::floor(turn / kTwoPi);
        const auto at = [&](double angle) { return a->center + Vec2{std::cos(angle), std::sin(angle)} * a->radius; };
        const double half = std::tan(turn / 8.0);
        return {{at(a->start_angle), at(a->start_angle + turn * 0.5), at(a->start_angle + turn)}, {half, half}};
    }
    if (const PolylineData* p = s.polyline(h)) {
        const auto v = s.vertices_of(*p);
        const auto b = s.bulges_of(*p);
        region::Path out{{v.begin(), v.end()}, {b.begin(), b.end()}};
        out.bulges.resize(out.points.size(), 0.0);
        closed = p->closed;
        if (closed) {
            out.points.push_back(out.points.front());
        } else {
            out.bulges.pop_back();
            closed = out.points.size() > 2 && distance(out.points.front(), out.points.back()) < 1e-9;
        }
        return out;
    }
    return {};
}

EntityHandle add_path(GeometryStore& s, region::Path p, bool closed, const EntityProps& props) {
    if (closed && p.points.size() > 2) {
        p.points.pop_back();
    } else {
        closed = false;
        p.bulges.push_back(0.0);
    }
    if (std::none_of(p.bulges.begin(), p.bulges.end(), [](double b) { return b != 0.0; })) {
        p.bulges.clear();
    }
    return s.add_polyline(p.points, p.bulges, closed, props);
}

/// The object as `edit` leaves it, in its place. Its groups keep it.
template <class F>
mc_entity replaced(mc_doc* doc, mc_entity id, std::initializer_list<double> numbers, F&& edit) {
    return guarded(mc_entity{0}, [&]() -> mc_entity {
        const EntityHandle h = object(doc, id);
        if (h.is_null()) {
            return 0;
        }
        if (!finite(numbers)) {
            (void)fail(MC_ERROR_ARGUMENT, "A value is not a finite number.");
            return 0;
        }
        Command c = capture_entity(doc->store, h);
        edit(c);
        const EntityHandle made = add_command_to_store(doc->store, c, *doc->store.props(h));
        if (made.is_null()) {
            (void)fail(MC_ERROR_GEOMETRY, "The object cannot be changed so.");
            return 0;
        }
        std::vector<EntityGroup> groups = doc->store.groups();
        for (EntityGroup& g : groups) {
            std::replace(g.members.begin(), g.members.end(), h, made);
        }
        doc->store.set_groups(std::move(groups));
        doc->store.remove(h);
        doc->order_known = false;
        return id_of(made);
    });
}

void remove(mc_doc* doc, EntityHandle h) {
    std::vector<EntityGroup> groups = doc->store.groups();
    for (EntityGroup& g : groups) {
        std::erase(g.members, h);
    }
    std::erase_if(groups, [](const EntityGroup& g) { return g.members.empty(); });
    doc->store.set_groups(std::move(groups));
    doc->store.remove(h);
    doc->order_known = false;
}

bool names_dxf(const char* path) {
    const std::string_view p = path;
    return p.size() > 4 && same_name(p.substr(p.size() - 4), ".dxf");
}

int save(mc_doc* doc, const char* path, std::optional<io::DxfVersion> dxf) {
    if (doc == nullptr || path == nullptr) {
        return fail(MC_ERROR_ARGUMENT, "The drawing or the path is NULL.");
    }
    const io::Document d = io::document_from_store(doc->store);
    const io::IoResult r = dxf ? io::save_dxf(d, path, *dxf) : io::save_native(d, path);
    if (!r.ok) {
        return fail(MC_ERROR_FILE, r.message);
    }
    doc->path = path;
    return MC_OK;
}

} // namespace

// ---- The library -------------------------------------------------------------------------

int mc_api_version(void) { return MC_API_VERSION; }
const char* mc_version(void) {
    static const std::string v(version_string());
    return v.c_str();
}
const char* mc_last_error(void) { return last_error.c_str(); }

// ---- Drawings ----------------------------------------------------------------------------

mc_doc* mc_new(void) {
    return guarded(static_cast<mc_doc*>(nullptr), [] { return new mc_doc; });
}

mc_doc* mc_open(const char* path) {
    return guarded(static_cast<mc_doc*>(nullptr), [&]() -> mc_doc* {
        if (path == nullptr) {
            (void)fail(MC_ERROR_ARGUMENT, "The path is NULL.");
            return nullptr;
        }
        io::Document d;
        const io::IoResult r = names_dxf(path) ? io::load_dxf(path, d) : io::load_native(path, d);
        if (!r.ok) {
            (void)fail(MC_ERROR_FILE, r.message);
            return nullptr;
        }
        auto doc = std::make_unique<mc_doc>();
        io::populate_store(doc->store, d);
        doc->path = path;
        return doc.release();
    });
}

int mc_save(mc_doc* doc, const char* path) {
    return guarded(int{MC_ERROR_INTERNAL}, [&] {
        return save(doc, path, path != nullptr && names_dxf(path) ? std::optional(io::DxfVersion::R2000) : std::nullopt);
    });
}

int mc_save_dxf(mc_doc* doc, const char* path, const char* name) {
    return guarded(int{MC_ERROR_INTERNAL}, [&] {
        const std::optional<io::DxfVersion> v = name != nullptr ? io::dxf_version_named(name) : std::nullopt;
        return v ? save(doc, path, v)
                 : fail(MC_ERROR_ARGUMENT, "The DXF versions are R12, 2000, 2004, 2007, 2010, 2013 and 2018.");
    });
}

void mc_close(mc_doc* doc) { delete doc; }

size_t mc_check(mc_doc* doc, int lines, int* problems, char* buffer, size_t size) {
    return guarded(size_t{0}, [&]() -> size_t {
        if (doc == nullptr) {
            (void)fail(MC_ERROR_ARGUMENT, "The drawing is NULL.");
            return 0;
        }
        TextCheckOptions options;
        options.lines = lines != 0;
        const TextCheckReport report = check_text(doc->store, NativeKernel2D{}, options);
        if (problems != nullptr) {
            *problems = static_cast<int>(report.problems.size());
        }
        return give(text_check_json(report, doc->path), buffer, size);
    });
}

// ---- Making objects ----------------------------------------------------------------------

mc_entity mc_add_point(mc_doc* doc, double x, double y) {
    return add(doc, {x, y}, [&](const EntityProps& p) { return doc->store.add_point({x, y}, p); });
}

mc_entity mc_add_line(mc_doc* doc, double x1, double y1, double x2, double y2) {
    return add(doc, {x1, y1, x2, y2}, [&](const EntityProps& p) {
        return x1 == x2 && y1 == y2 ? EntityHandle::null() : doc->store.add_line({x1, y1}, {x2, y2}, p);
    });
}

mc_entity mc_add_circle(mc_doc* doc, double x, double y, double radius) {
    return add(doc, {x, y, radius}, [&](const EntityProps& p) {
        return radius > 0.0 ? doc->store.add_circle({x, y}, radius, p) : EntityHandle::null();
    });
}

mc_entity mc_add_arc(mc_doc* doc, double x, double y, double radius, double start, double end) {
    return add(doc, {x, y, radius, start, end}, [&](const EntityProps& p) {
        return radius > 0.0 && start != end ? doc->store.add_arc({x, y}, radius, start, end, p) : EntityHandle::null();
    });
}

mc_entity mc_add_polyline(mc_doc* doc, const double* xy, const double* bulges, size_t points, int closed) {
    return add(doc, {}, [&](const EntityProps& p) {
        if (xy == nullptr || points < 2) {
            (void)fail(MC_ERROR_ARGUMENT, "A polyline needs two points or more.");
            return EntityHandle::null();
        }
        std::vector<Vec2> v;
        std::vector<double> b;
        for (size_t i = 0; i < points; ++i) {
            v.push_back({xy[2 * i], xy[2 * i + 1]});
            if (bulges != nullptr) {
                b.push_back(bulges[i]);
            }
            if (!finite({v.back().x, v.back().y, b.empty() ? 0.0 : b.back()})) {
                (void)fail(MC_ERROR_ARGUMENT, "A value is not a finite number.");
                return EntityHandle::null();
            }
        }
        return doc->store.add_polyline(v, b, closed != 0, p);
    });
}

mc_entity mc_add_ellipse(mc_doc* doc, double x, double y, double major_x, double major_y, double ratio, double start,
                         double end) {
    return add(doc, {x, y, major_x, major_y, ratio, start, end}, [&](const EntityProps& p) {
        return length(Vec2{major_x, major_y}) > 0.0 && ratio > 0.0 && ratio <= 1.0 && start != end
                   ? doc->store.add_ellipse({x, y}, {major_x, major_y}, ratio, start, end, p)
                   : EntityHandle::null();
    });
}

mc_entity mc_add_ellipse_arcs(mc_doc* doc, double x, double y, double major_x, double major_y, double ratio, double start,
                              double end, double tolerance) {
    return add(doc, {x, y, major_x, major_y, ratio, start, end, tolerance}, [&](const EntityProps& p) {
        if (length(Vec2{major_x, major_y}) <= 0.0 || ratio <= 0.0 || ratio > 1.0 || start == end || tolerance <= 0.0) {
            return EntityHandle::null();
        }
        EllipseData e{};
        e.center = {x, y};
        e.major = {major_x, major_y};
        e.ratio = ratio;
        double turn = end - start;
        turn -= kTwoPi * std::floor(turn / kTwoPi);
        turn = turn < 1e-9 ? kTwoPi : turn;
        const bool whole = turn > kTwoPi - 1e-9;
        // An arc through the start, middle and end of each piece; the piece is halved until its
        // quarters are near enough too.
        region::Path path;
        path.points.push_back(ellipse::point_at(e, start));
        const auto piece = [&](auto&& self, double from, double to, int depth) -> void {
            const Vec2 a = ellipse::point_at(e, from);
            const Vec2 b = ellipse::point_at(e, to);
            const Vec2 m = ellipse::point_at(e, (from + to) * 0.5);
            // The angle at `m` is half of what the arc does not turn.
            const double angle = std::atan2(cross(m - a, b - m), dot(m - a, b - m));
            const double bulge = std::tan(angle * 0.5);
            const region::Path arc{{a, b}, {bulge}};
            double off = 0.0;
            for (const double t : {0.125, 0.25, 0.375, 0.625, 0.75, 0.875}) {
                const Vec2 q = ellipse::point_at(e, from + (to - from) * t);
                off = std::max(off, distance(q, region::point_on(arc, region::nearest_place(arc, q))));
            }
            if (off > tolerance && depth < 16) {
                self(self, from, (from + to) * 0.5, depth + 1);
                self(self, (from + to) * 0.5, to, depth + 1);
                return;
            }
            path.points.push_back(b);
            path.bulges.push_back(bulge);
        };
        const int parts = std::max(1, static_cast<int>(std::ceil(turn / (kPi / 4.0) - 1e-9)));
        for (int i = 0; i < parts; ++i) {
            piece(piece, start + turn * i / parts, start + turn * (i + 1) / parts, 0);
        }
        return add_path(doc->store, std::move(path), whole, p);
    });
}

mc_entity mc_add_text(mc_doc* doc, double x, double y, double height, double angle, const char* text) {
    return add(doc, {x, y, height, angle}, [&](const EntityProps& p) {
        if (text == nullptr || *text == '\0' || height <= 0.0) {
            (void)fail(MC_ERROR_ARGUMENT, "A text needs a height and characters.");
            return EntityHandle::null();
        }
        return doc->store.add_text({x, y}, height, angle, 0, text, p, 0, doc->store.current_text_style());
    });
}

mc_entity mc_add_linear_dimension(mc_doc* doc, double x1, double y1, double x2, double y2, double line_x, double line_y) {
    return add(doc, {x1, y1, x2, y2, line_x, line_y}, [&](const EntityProps& p) {
        const EntityHandle h =
            doc->store.add_dimension(DimType::Linear, {x1, y1}, {x2, y2}, {line_x, line_y}, doc->store.current_dimstyle(), p);
        doc->store.set_dim_aux(h, linear_dim_aux(linear_dim_auto_angle({x1, y1}, {x2, y2}, {line_x, line_y})));
        return h;
    });
}

mc_entity mc_add_aligned_dimension(mc_doc* doc, double x1, double y1, double x2, double y2, double line_x, double line_y) {
    return add(doc, {x1, y1, x2, y2, line_x, line_y}, [&](const EntityProps& p) {
        return x1 == x2 && y1 == y2
                   ? EntityHandle::null()
                   : doc->store.add_dimension(DimType::Aligned, {x1, y1}, {x2, y2}, {line_x, line_y},
                                              doc->store.current_dimstyle(), p);
    });
}

// ---- Reading objects ---------------------------------------------------------------------

size_t mc_count(mc_doc* doc) {
    return guarded(size_t{0}, [&] { return doc != nullptr ? in_order(doc).size() : 0; });
}

mc_entity mc_entity_at(mc_doc* doc, size_t index) {
    return guarded(mc_entity{0}, [&]() -> mc_entity {
        if (doc == nullptr || index >= in_order(doc).size()) {
            (void)fail(MC_ERROR_ARGUMENT, "There are not so many objects.");
            return 0;
        }
        return id_of(doc->order[index]);
    });
}

int mc_type_of(mc_doc* doc, mc_entity entity) {
    return guarded(int{MC_NONE}, [&]() -> int {
        const EntityHandle h = object(doc, entity);
        if (h.is_null()) {
            return MC_NONE;
        }
        switch (h.kind) {
        case EntityKind::Point:
            return MC_POINT;
        case EntityKind::Line:
            return MC_LINE;
        case EntityKind::Polyline:
            return MC_POLYLINE;
        case EntityKind::Circle:
            return MC_CIRCLE;
        case EntityKind::Arc:
            return MC_ARC;
        case EntityKind::Spline:
            return MC_SPLINE;
        case EntityKind::Ellipse:
            return MC_ELLIPSE;
        case EntityKind::Text:
            return MC_TEXT;
        case EntityKind::MText:
            return MC_MTEXT;
        case EntityKind::Dimension:
            return MC_DIMENSION;
        case EntityKind::Insert:
            return MC_BLOCK_REFERENCE;
        case EntityKind::Hatch:
            return MC_HATCH;
        case EntityKind::AttDef:
            return MC_ATTRIBUTE_DEFINITION;
        case EntityKind::Leader:
        case EntityKind::MLeader:
        case EntityKind::Fcf:
        case EntityKind::Datum:
        case EntityKind::Image:
        case EntityKind::Viewport:
        case EntityKind::Table:
        case EntityKind::Xline:
        case EntityKind::MLine:
            break;
        }
        return MC_OTHER;
    });
}

namespace {
/// Fills `out` from the object `get(handle)` finds, when it is of the kind.
template <class Get, class Fill>
int read(mc_doc* doc, mc_entity entity, const double* out, const char* kind, Get&& get, Fill&& fill) {
    return guarded(int{MC_ERROR_INTERNAL}, [&]() -> int {
        const EntityHandle h = object(doc, entity);
        if (h.is_null()) {
            return doc == nullptr ? MC_ERROR_ARGUMENT : MC_ERROR_ENTITY;
        }
        if (out == nullptr) {
            return fail(MC_ERROR_ARGUMENT, "There is no place for the numbers.");
        }
        const auto* d = get(h);
        if (d == nullptr) {
            return wrong_kind(kind);
        }
        fill(*d);
        return MC_OK;
    });
}
void put(double* out, std::initializer_list<double> values) { std::copy(values.begin(), values.end(), out); }
} // namespace

int mc_get_point(mc_doc* doc, mc_entity entity, double* out) {
    return read(doc, entity, out, "a point", [&](EntityHandle h) { return doc->store.point(h); },
                [&](const PointData& d) { put(out, {d.p.x, d.p.y}); });
}
int mc_get_line(mc_doc* doc, mc_entity entity, double* out) {
    return read(doc, entity, out, "a line", [&](EntityHandle h) { return doc->store.line(h); },
                [&](const LineData& d) { put(out, {d.a.x, d.a.y, d.b.x, d.b.y}); });
}
int mc_get_circle(mc_doc* doc, mc_entity entity, double* out) {
    return read(doc, entity, out, "a circle", [&](EntityHandle h) { return doc->store.circle(h); },
                [&](const CircleData& d) { put(out, {d.center.x, d.center.y, d.radius}); });
}
int mc_get_arc(mc_doc* doc, mc_entity entity, double* out) {
    return read(doc, entity, out, "an arc", [&](EntityHandle h) { return doc->store.arc(h); },
                [&](const ArcData& d) { put(out, {d.center.x, d.center.y, d.radius, d.start_angle, d.end_angle}); });
}
int mc_get_ellipse(mc_doc* doc, mc_entity entity, double* out) {
    return read(doc, entity, out, "an ellipse", [&](EntityHandle h) { return doc->store.ellipse(h); },
                [&](const EllipseData& d) {
                    put(out, {d.center.x, d.center.y, d.major.x, d.major.y, d.ratio, d.start, d.end});
                });
}
int mc_get_block_reference(mc_doc* doc, mc_entity entity, double* out) {
    return read(doc, entity, out, "a block reference", [&](EntityHandle h) { return doc->store.insert(h); },
                [&](const InsertData& d) { put(out, {d.pos.x, d.pos.y, d.scale_x, d.scale_y, d.rotation}); });
}
int mc_get_dimension(mc_doc* doc, mc_entity entity, double* out) {
    return read(doc, entity, out, "a dimension", [&](EntityHandle h) { return doc->store.dimension(h); },
                [&](const DimData& d) { *out = dim_measure(d); });
}

size_t mc_get_polyline(mc_doc* doc, mc_entity entity, double* xy, double* bulges, size_t capacity, int* closed) {
    return guarded(size_t{0}, [&]() -> size_t {
        const EntityHandle h = object(doc, entity);
        const PolylineData* p = h.is_null() ? nullptr : doc->store.polyline(h);
        if (p == nullptr) {
            if (!h.is_null()) {
                (void)wrong_kind("a polyline");
            }
            return 0;
        }
        const auto v = doc->store.vertices_of(*p);
        const auto b = doc->store.bulges_of(*p);
        for (size_t i = 0; i < std::min(capacity, v.size()); ++i) {
            if (xy != nullptr) {
                xy[2 * i] = v[i].x;
                xy[2 * i + 1] = v[i].y;
            }
            if (bulges != nullptr) {
                bulges[i] = i < b.size() ? b[i] : 0.0;
            }
        }
        if (closed != nullptr) {
            *closed = p->closed ? 1 : 0;
        }
        return v.size();
    });
}

int mc_get_text_place(mc_doc* doc, mc_entity entity, double* out) {
    return guarded(int{MC_ERROR_INTERNAL}, [&]() -> int {
        const EntityHandle h = object(doc, entity);
        if (h.is_null() || out == nullptr) {
            return h.is_null() ? MC_ERROR_ENTITY : fail(MC_ERROR_ARGUMENT, "There is no place for the numbers.");
        }
        if (const TextData* t = doc->store.text_like(h)) {
            put(out, {t->pos.x, t->pos.y, t->height, t->rotation});
        } else if (const MTextData* m = doc->store.mtext(h)) {
            put(out, {m->text.pos.x, m->text.pos.y, m->text.height, m->text.rotation});
        } else {
            return wrong_kind("a text");
        }
        return MC_OK;
    });
}

size_t mc_get_text(mc_doc* doc, mc_entity entity, char* buffer, size_t size) {
    return guarded(size_t{0}, [&]() -> size_t {
        const EntityHandle h = object(doc, entity);
        if (h.is_null()) {
            return give({}, buffer, size);
        }
        if (const TextData* t = doc->store.text_like(h)) {
            return give(doc->store.string_of(*t), buffer, size);
        }
        if (const MTextData* m = doc->store.mtext(h)) {
            return give(doc->store.string_of(m->text), buffer, size);
        }
        if (const InsertData* i = doc->store.insert(h)) {
            return give(doc->store.block_name(i->block), buffer, size);
        }
        (void)wrong_kind("a text or a block reference");
        return give({}, buffer, size);
    });
}

int mc_get_bounds(mc_doc* doc, mc_entity entity, double* out) {
    return guarded(int{MC_ERROR_INTERNAL}, [&]() -> int {
        if (doc == nullptr || out == nullptr) {
            return fail(MC_ERROR_ARGUMENT, "The drawing or the box is NULL.");
        }
        std::vector<EntityHandle> which;
        if (entity == 0) {
            which = in_order(doc);
        } else {
            const EntityHandle h = object(doc, entity);
            if (h.is_null()) {
                return MC_ERROR_ENTITY;
            }
            which = {h};
        }
        bool any = false;
        Vec2 lo{};
        Vec2 hi{};
        for (const EntityHandle h : which) {
            Vec2 a;
            Vec2 b;
            if (entity_aabb(doc->store, h, a, b)) {
                lo = any ? Vec2{std::min(lo.x, a.x), std::min(lo.y, a.y)} : a;
                hi = any ? Vec2{std::max(hi.x, b.x), std::max(hi.y, b.y)} : b;
                any = true;
            }
        }
        if (!any) {
            return fail(MC_ERROR_GEOMETRY, "There is nothing with a size.");
        }
        put(out, {lo.x, lo.y, hi.x, hi.y});
        return MC_OK;
    });
}

int mc_is_closed(mc_doc* doc, mc_entity entity) {
    return guarded(0, [&]() -> int {
        const EntityHandle h = object(doc, entity);
        if (h.is_null()) {
            return 0;
        }
        if (const EllipseData* e = doc->store.ellipse(h)) {
            return ellipse::is_full(*e) ? 1 : 0;
        }
        if (h.kind == EntityKind::Spline) {
            std::vector<Vec2> pts;
            NativeKernel2D{}.tessellate(doc->store, h, 0.01, pts);
            return pts.size() > 2 && distance(pts.front(), pts.back()) < 1e-9 ? 1 : 0;
        }
        bool closed = false;
        (void)path_of(doc->store, h, closed);
        return closed ? 1 : 0;
    });
}

double mc_length(mc_doc* doc, mc_entity entity) {
    return guarded(-1.0, [&]() -> double {
        const EntityHandle h = object(doc, entity);
        if (h.is_null()) {
            return -1.0;
        }
        bool closed = false;
        const region::Path p = path_of(doc->store, h, closed);
        if (!p.points.empty()) {
            region::Loop l{p.points, p.bulges};
            l.bulges.push_back(0.0);
            double sum = region::perimeter({l});
            return sum - distance(p.points.back(), p.points.front()); // not the way back
        }
        if (h.kind != EntityKind::Ellipse && h.kind != EntityKind::Spline) {
            (void)wrong_kind("a curve");
            return -1.0;
        }
        std::vector<Vec2> pts;
        NativeKernel2D{}.tessellate(doc->store, h, 1e-5, pts);
        double sum = 0.0;
        for (std::size_t i = 1; i < pts.size(); ++i) {
            sum += distance(pts[i - 1], pts[i]);
        }
        return sum;
    });
}

// ---- Properties --------------------------------------------------------------------------

namespace {
template <class F>
int with_props(mc_doc* doc, mc_entity entity, F&& change) {
    return guarded(int{MC_ERROR_INTERNAL}, [&]() -> int {
        const EntityHandle h = object(doc, entity);
        if (h.is_null()) {
            return doc == nullptr ? MC_ERROR_ARGUMENT : MC_ERROR_ENTITY;
        }
        EntityProps p = *doc->store.props(h);
        const int r = change(p);
        if (r == MC_OK) {
            doc->store.set_props(h, p);
        }
        return r;
    });
}
} // namespace

int mc_set_layer(mc_doc* doc, mc_entity entity, const char* layer) {
    return with_props(doc, entity, [&](EntityProps& p) {
        const auto i = layer != nullptr ? layer_named(doc->store, layer) : std::nullopt;
        if (!i) {
            return fail(MC_ERROR_ARGUMENT, "There is no such layer. mc_add_layer() makes one.");
        }
        p.layer = *i;
        return int{MC_OK};
    });
}

size_t mc_get_layer(mc_doc* doc, mc_entity entity, char* buffer, size_t size) {
    return guarded(size_t{0}, [&]() -> size_t {
        const EntityHandle h = object(doc, entity);
        const Layer* l = h.is_null() ? nullptr : doc->store.layer(doc->store.props(h)->layer);
        return give(l != nullptr ? std::string_view(l->name) : std::string_view(), buffer, size);
    });
}

int mc_set_color(mc_doc* doc, mc_entity entity, int32_t color) {
    return with_props(doc, entity, [&](EntityProps& p) {
        if (color == MC_BY_LAYER) {
            p.set_color_by_layer(true);
        } else if (color == MC_BY_BLOCK) {
            p.set_color_by_block(true);
        } else if (color >= 0 && color <= 0xFFFFFF) {
            p.set_color_by_layer(false);
            p.color = rgb_of(color);
        } else {
            return fail(MC_ERROR_ARGUMENT, "A color is 0xRRGGBB, MC_BY_LAYER or MC_BY_BLOCK.");
        }
        return int{MC_OK};
    });
}

int32_t mc_get_color(mc_doc* doc, mc_entity entity) {
    return guarded(int32_t{MC_BY_LAYER}, [&]() -> int32_t {
        const EntityHandle h = object(doc, entity);
        if (h.is_null()) {
            return MC_BY_LAYER;
        }
        const EntityProps& p = *doc->store.props(h);
        return p.color_by_block()   ? MC_BY_BLOCK
               : p.color_by_layer() ? MC_BY_LAYER
                                    : (int32_t{p.color.r} << 16) | (int32_t{p.color.g} << 8) | int32_t{p.color.b};
    });
}

int mc_set_linetype(mc_doc* doc, mc_entity entity, const char* linetype) {
    return with_props(doc, entity, [&](EntityProps& p) {
        const std::string_view name = linetype != nullptr ? linetype : "";
        if (same_name(name, "ByLayer")) {
            p.set_linetype_by_layer(true);
        } else if (same_name(name, "ByBlock")) {
            p.set_linetype_by_block(true);
        } else if (const auto lt = doc->store.linetype_by_name(name)) {
            p.set_linetype_by_layer(false);
            p.linetype = *lt;
        } else {
            return fail(MC_ERROR_ARGUMENT, "The drawing has no such linetype.");
        }
        return int{MC_OK};
    });
}

size_t mc_get_linetype(mc_doc* doc, mc_entity entity, char* buffer, size_t size) {
    return guarded(size_t{0}, [&]() -> size_t {
        const EntityHandle h = object(doc, entity);
        if (h.is_null()) {
            return give({}, buffer, size);
        }
        const EntityProps& p = *doc->store.props(h);
        return give(p.linetype_by_block()   ? std::string("ByBlock")
                    : p.linetype_by_layer() ? std::string("ByLayer")
                                            : doc->store.linetype_name(p.linetype),
                    buffer, size);
    });
}

int mc_add_to_group(mc_doc* doc, const char* group, const mc_entity* entities, size_t count) {
    return guarded(int{MC_ERROR_INTERNAL}, [&]() -> int {
        if (doc == nullptr || !good_name(group) || entities == nullptr || count == 0) {
            return fail(MC_ERROR_ARGUMENT, "A group needs a name and objects.");
        }
        std::vector<EntityGroup> groups = doc->store.groups();
        auto it = std::find_if(groups.begin(), groups.end(), [&](const EntityGroup& g) { return same_name(g.name, group); });
        if (it == groups.end()) {
            groups.push_back({group, {}, {}, true});
            it = groups.end() - 1;
        }
        for (size_t i = 0; i < count; ++i) {
            const EntityHandle h = object(doc, entities[i]);
            if (h.is_null()) {
                return MC_ERROR_ENTITY;
            }
            if (std::find(it->members.begin(), it->members.end(), h) == it->members.end()) {
                it->members.push_back(h);
            }
        }
        doc->store.set_groups(std::move(groups));
        return MC_OK;
    });
}

// ---- Layers ------------------------------------------------------------------------------

size_t mc_layer_count(mc_doc* doc) { return doc != nullptr ? doc->store.layers().size() : 0; }

size_t mc_layer_name(mc_doc* doc, size_t index, char* buffer, size_t size) {
    return guarded(size_t{0}, [&]() -> size_t {
        if (doc == nullptr || index >= doc->store.layers().size()) {
            (void)fail(MC_ERROR_ARGUMENT, "There are not so many layers.");
            return give({}, buffer, size);
        }
        return give(doc->store.layers()[index].name, buffer, size);
    });
}

int mc_add_layer(mc_doc* doc, const char* name, int32_t color) {
    return guarded(int{MC_ERROR_INTERNAL}, [&]() -> int {
        if (doc == nullptr || !good_name(name) || color < 0 || color > 0xFFFFFF) {
            return fail(MC_ERROR_ARGUMENT, "A layer needs a name without < > / \\ \" : ; ? * | , = ` and a color 0xRRGGBB.");
        }
        if (const auto i = layer_named(doc->store, name)) {
            Layer l = *doc->store.layer(*i);
            l.color = rgb_of(color);
            doc->store.set_layer(*i, l);
            return MC_OK;
        }
        Layer l{name};
        l.color = rgb_of(color);
        doc->store.add_layer(l);
        return MC_OK;
    });
}

int mc_set_current_layer(mc_doc* doc, const char* name) {
    return guarded(int{MC_ERROR_INTERNAL}, [&]() -> int {
        const auto i = doc != nullptr && name != nullptr ? layer_named(doc->store, name) : std::nullopt;
        if (!i) {
            return fail(MC_ERROR_ARGUMENT, "There is no such layer.");
        }
        doc->store.set_current_layer(*i);
        return MC_OK;
    });
}

// ---- Blocks ------------------------------------------------------------------------------

int mc_define_block(mc_doc* doc, const char* name, double x, double y, const mc_entity* entities, size_t count) {
    return guarded(int{MC_ERROR_INTERNAL}, [&]() -> int {
        if (doc == nullptr || !good_name(name) || entities == nullptr || count == 0 || !finite({x, y})) {
            return fail(MC_ERROR_ARGUMENT, "A block needs a name, a base point and objects.");
        }
        if (block_named(doc->store, name)) {
            return fail(MC_ERROR_ARGUMENT, "There is a block of this name.");
        }
        std::vector<EntityHandle> handles;
        for (size_t i = 0; i < count; ++i) {
            handles.push_back(object(doc, entities[i]));
            if (handles.back().is_null()) {
                return MC_ERROR_ENTITY;
            }
        }
        BlockDef def;
        def.name = name;
        def.base = {x, y};
        def.units = doc->store.units().insunits;
        std::vector<EntityHandle> taken;
        int skipped = 0;
        collect_block_content_from(doc->store, handles, def.content, taken, skipped);
        if (skipped > 0) {
            return fail(MC_ERROR_ENTITY, "A block holds lines, arcs, circles, polylines, texts, hatches, multilines, "
                                         "attribute definitions and other blocks.");
        }
        doc->store.add_block(def);
        for (const EntityHandle h : taken) {
            if (doc->store.is_valid(h)) {
                remove(doc, h);
            }
        }
        return MC_OK;
    });
}

size_t mc_block_count(mc_doc* doc) { return doc != nullptr ? doc->store.block_count() : 0; }

size_t mc_block_name(mc_doc* doc, size_t index, char* buffer, size_t size) {
    return guarded(size_t{0}, [&]() -> size_t {
        if (doc == nullptr || index >= doc->store.block_count()) {
            (void)fail(MC_ERROR_ARGUMENT, "There are not so many blocks.");
            return give({}, buffer, size);
        }
        return give(doc->store.blocks()[index].name, buffer, size);
    });
}

mc_entity mc_add_block_reference(mc_doc* doc, const char* name, double x, double y, double scale_x, double scale_y,
                                 double angle) {
    return add(doc, {x, y, scale_x, scale_y, angle}, [&](const EntityProps& p) {
        const auto block = name != nullptr ? block_named(doc->store, name) : std::nullopt;
        if (!block || scale_x == 0.0 || scale_y == 0.0) {
            (void)fail(MC_ERROR_ARGUMENT, block ? "A scale cannot be 0." : "There is no such block.");
            return EntityHandle::null();
        }
        const EntityHandle h = doc->store.add_insert(*block, {x, y}, scale_x, scale_y, angle, p);
        std::vector<std::string> values;
        for (const BlockAttDef& a : doc->store.block(*block)->content.attdefs) {
            values.push_back(a.def);
        }
        if (!values.empty()) {
            doc->store.set_insert_attribs(h, values);
        }
        return h;
    });
}

mc_entity mc_add_attribute_definition(mc_doc* doc, double x, double y, double height, const char* tag, const char* prompt,
                                      const char* value) {
    return add(doc, {x, y, height}, [&](const EntityProps& p) {
        if (tag == nullptr || *tag == '\0' || std::strchr(tag, ' ') != nullptr || height <= 0.0) {
            (void)fail(MC_ERROR_ARGUMENT, "An attribute needs a height and a tag without spaces.");
            return EntityHandle::null();
        }
        std::string upper = tag;
        std::transform(upper.begin(), upper.end(), upper.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        return doc->store.add_attdef({x, y}, height, 0.0, 0, upper, prompt != nullptr ? prompt : "",
                                     value != nullptr ? value : "", 0, p, 0, doc->store.current_text_style());
    });
}

namespace {
/// The place of `tag` among the reference's attributes.
std::optional<std::size_t> attribute(mc_doc* doc, EntityHandle h, const char* tag) {
    const InsertData* in = doc->store.insert(h);
    if (in == nullptr) {
        (void)wrong_kind("a block reference");
        return std::nullopt;
    }
    const std::vector<BlockAttDef>& defs = doc->store.block(in->block)->content.attdefs;
    for (std::size_t i = 0; tag != nullptr && i < defs.size(); ++i) {
        if (same_name(defs[i].tag, tag)) {
            return i;
        }
    }
    (void)fail(MC_ERROR_ARGUMENT, "The block has no such attribute.");
    return std::nullopt;
}
} // namespace

int mc_set_attribute(mc_doc* doc, mc_entity reference, const char* tag, const char* value) {
    return guarded(int{MC_ERROR_INTERNAL}, [&]() -> int {
        const EntityHandle h = object(doc, reference);
        if (h.is_null()) {
            return MC_ERROR_ENTITY;
        }
        const auto i = attribute(doc, h, tag);
        if (!i) {
            return h.kind == EntityKind::Insert ? MC_ERROR_ARGUMENT : MC_ERROR_ENTITY;
        }
        std::vector<std::string> values = doc->store.insert_attribs(*doc->store.insert(h));
        values.resize(std::max(values.size(), *i + 1));
        values[*i] = value != nullptr ? value : "";
        return doc->store.set_insert_attribs(h, values) ? int{MC_OK} : fail(MC_ERROR_INTERNAL, "The value was not kept.");
    });
}

size_t mc_get_attribute(mc_doc* doc, mc_entity reference, const char* tag, char* buffer, size_t size) {
    return guarded(size_t{0}, [&]() -> size_t {
        const EntityHandle h = object(doc, reference);
        const auto i = h.is_null() ? std::nullopt : attribute(doc, h, tag);
        if (!i) {
            return give({}, buffer, size);
        }
        const std::vector<std::string> values = doc->store.insert_attribs(*doc->store.insert(h));
        return give(*i < values.size() ? std::string_view(values[*i]) : std::string_view(), buffer, size);
    });
}

// ---- Changing objects --------------------------------------------------------------------

int mc_delete(mc_doc* doc, mc_entity entity) {
    return guarded(int{MC_ERROR_INTERNAL}, [&]() -> int {
        const EntityHandle h = object(doc, entity);
        if (h.is_null()) {
            return doc == nullptr ? MC_ERROR_ARGUMENT : MC_ERROR_ENTITY;
        }
        remove(doc, h);
        return MC_OK;
    });
}

mc_entity mc_copy(mc_doc* doc, mc_entity entity, double dx, double dy) {
    return add(doc, {dx, dy}, [&](const EntityProps&) {
        const EntityHandle h = object(doc, entity);
        if (h.is_null()) {
            return h;
        }
        Command c = capture_entity(doc->store, h);
        edits::translate(c, {dx, dy});
        EntityProps p = *doc->store.props(h);
        const EntityHandle made = add_command_to_store(doc->store, c, p);
        if (const EntityProps* now = doc->store.props(made)) { // a new object: drawn last, no field's
            p = *now;
            p.order = 0;
            p.field_id = 0;
            doc->store.set_props(made, p);
        }
        return made;
    });
}

mc_entity mc_move(mc_doc* doc, mc_entity entity, double dx, double dy) {
    return replaced(doc, entity, {dx, dy}, [&](Command& c) { edits::translate(c, {dx, dy}); });
}
mc_entity mc_rotate(mc_doc* doc, mc_entity entity, double x, double y, double angle) {
    return replaced(doc, entity, {x, y, angle}, [&](Command& c) { edits::rotate(c, {x, y}, angle); });
}
mc_entity mc_scale(mc_doc* doc, mc_entity entity, double x, double y, double factor) {
    if (!(factor > 0.0)) {
        return guarded(mc_entity{0}, []() -> mc_entity {
            (void)fail(MC_ERROR_ARGUMENT, "The factor has to be more than 0.");
            return 0;
        });
    }
    return replaced(doc, entity, {x, y, factor}, [&](Command& c) { edits::scale(c, {x, y}, factor); });
}

mc_entity mc_reverse(mc_doc* doc, mc_entity entity) {
    const EntityHandle h = handle_of(entity);
    if (doc != nullptr && doc->store.is_valid(h) && h.kind != EntityKind::Line && h.kind != EntityKind::Polyline) {
        return guarded(mc_entity{0}, []() -> mc_entity {
            (void)wrong_kind("a line or a polyline");
            return 0;
        });
    }
    return replaced(doc, entity, {}, [](Command& c) {
        if (auto* l = std::get_if<AddLineCommand>(&c)) {
            std::swap(l->a, l->b);
            return;
        }
        auto& p = std::get<AddPolylineCommand>(c);
        const std::size_t n = p.points.size();
        std::reverse(p.points.begin(), p.points.end());
        // The bulge at a point is the segment after it: of a reversed one, the segment before.
        if (p.bulges.size() == n) {
            std::vector<double> b(n);
            for (std::size_t i = 0; i < n; ++i) {
                b[i] = -p.bulges[(2 * n - 2 - i) % n];
            }
            p.bulges = std::move(b);
        }
        if (p.widths.size() == 2 * n) {
            std::vector<double> w(2 * n);
            for (std::size_t i = 0; i < n; ++i) {
                const std::size_t from = (2 * n - 2 - i) % n;
                w[2 * i] = p.widths[2 * from + 1];
                w[2 * i + 1] = p.widths[2 * from];
            }
            p.widths = std::move(w);
        }
    });
}

mc_entity mc_offset(mc_doc* doc, mc_entity entity, double by) {
    return add(doc, {by}, [&](const EntityProps&) {
        const EntityHandle h = object(doc, entity);
        if (h.is_null()) {
            return h;
        }
        std::vector<Vec2> pts;
        const NativeKernel2D kernel;
        kernel.tessellate(doc->store, h, 1e-3, pts);
        std::size_t i = 1;
        while (i < pts.size() && distance(pts[i - 1], pts[i]) <= 0.0) {
            ++i;
        }
        if (i >= pts.size() || by == 0.0) {
            (void)fail(MC_ERROR_GEOMETRY, "Only curves can be offset, by a distance that is not 0.");
            return EntityHandle::null();
        }
        const Vec2 way = normalized(pts[i] - pts[i - 1]);
        const double step = std::min(std::abs(by), distance(pts[i], pts[i - 1])) * 0.01;
        const Vec2 side = (pts[i] + pts[i - 1]) * 0.5 + Vec2{-way.y, way.x} * (by > 0.0 ? step : -step);
        Command c;
        if (!kernel.offset(doc->store, h, std::abs(by), side, c)) {
            (void)fail(MC_ERROR_GEOMETRY, "Nothing is left at that distance.");
            return EntityHandle::null();
        }
        EntityProps p = *doc->store.props(h);
        p.order = 0;
        p.field_id = 0;
        std::visit([&](auto& x) {
            if constexpr (requires { x.props = p; }) {
                x.props = p;
            }
        }, c);
        return add_command_to_store(doc->store, c, p);
    });
}

mc_entity mc_join(mc_doc* doc, const mc_entity* entities, size_t count) {
    return add(doc, {}, [&](const EntityProps&) {
        if (entities == nullptr || count == 0) {
            (void)fail(MC_ERROR_ARGUMENT, "There is nothing to join.");
            return EntityHandle::null();
        }
        std::vector<region::Path> pieces;
        std::vector<EntityHandle> from;
        for (size_t i = 0; i < count; ++i) {
            const EntityHandle h = object(doc, entities[i]);
            bool closed = false;
            region::Path p = h.is_null() ? region::Path{} : path_of(doc->store, h, closed);
            if (h.is_null() || p.points.empty() || closed || std::find(from.begin(), from.end(), h) != from.end()) {
                if (!h.is_null()) {
                    (void)fail(MC_ERROR_ENTITY, "Only lines, arcs and open polylines are joined, each once.");
                }
                return EntityHandle::null();
            }
            pieces.push_back(std::move(p));
            from.push_back(h);
        }
        const region::Path path = region::chained(std::move(pieces));
        if (path.points.empty()) {
            (void)fail(MC_ERROR_GEOMETRY, "The ends of the objects do not meet.");
            return EntityHandle::null();
        }
        const double near = 1e-9 * std::max({1.0, std::abs(path.points[0].x), std::abs(path.points[0].y)});
        const bool closed = path.points.size() > 2 && distance(path.points.front(), path.points.back()) <= near;
        EntityProps p = *doc->store.props(from.front());
        p.field_id = 0;
        for (const EntityHandle h : from) {
            remove(doc, h);
        }
        return add_path(doc->store, path, closed, p);
    });
}

int mc_trim(mc_doc* doc, mc_entity entity, double x, double y, const mc_entity* edges, size_t count, mc_entity* left) {
    return guarded(int{MC_ERROR_INTERNAL}, [&]() -> int {
        const EntityHandle h = object(doc, entity);
        if (h.is_null()) {
            return doc == nullptr ? MC_ERROR_ARGUMENT : MC_ERROR_ENTITY;
        }
        if (edges == nullptr || count == 0 || !finite({x, y})) {
            return fail(MC_ERROR_ARGUMENT, "Trimming needs a point and edges to cut at.");
        }
        bool closed = false;
        const region::Path path = path_of(doc->store, h, closed);
        if (path.points.empty()) {
            return wrong_kind("a line, an arc, a circle or a polyline");
        }
        const auto end = static_cast<double>(path.bulges.size());
        std::vector<double> cuts;
        for (size_t i = 0; i < count; ++i) {
            const EntityHandle e = object(doc, edges[i]);
            if (e.is_null()) {
                return MC_ERROR_ENTITY;
            }
            bool unused = false;
            if (e == h) {
                continue;
            }
            for (const double at : region::places_met(path, path_of(doc->store, e, unused))) {
                if (closed || (at > 1e-9 && at < end - 1e-9)) {
                    cuts.push_back(at >= end - 1e-9 ? 0.0 : at);
                }
            }
        }
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end(), [](double a, double b) { return b - a < 1e-9; }), cuts.end());
        if (cuts.size() < (closed ? 2U : 1U)) {
            return fail(MC_ERROR_GEOMETRY, "No edge cuts the object there.");
        }
        const double at = region::nearest_place(path, {x, y});
        const auto next = std::upper_bound(cuts.begin(), cuts.end(), at);
        std::vector<region::Path> rest;
        if (closed) {
            // From the cut after the point, round to the one before it.
            const double to = next == cuts.begin() || next == cuts.end() ? cuts.back() : *(next - 1);
            const double from = next == cuts.end() ? cuts.front() : *next;
            if (from < to) {
                rest.push_back(region::part_of(path, from, to));
            } else {
                region::Path one = region::part_of(path, from, end);
                const region::Path two = region::part_of(path, 0.0, to);
                if (one.points.empty()) {
                    one = two;
                } else if (!two.points.empty()) {
                    one.points.insert(one.points.end(), two.points.begin() + 1, two.points.end());
                    one.bulges.insert(one.bulges.end(), two.bulges.begin(), two.bulges.end());
                }
                rest.push_back(std::move(one));
            }
        } else {
            if (next != cuts.begin()) {
                rest.push_back(region::part_of(path, 0.0, *(next - 1)));
            }
            if (next != cuts.end()) {
                rest.push_back(region::part_of(path, *next, end));
            }
        }
        // A line stays a line, and a piece of a circle or an arc is an arc.
        const EntityProps props = *doc->store.props(h);
        const std::optional<LineData> line = h.kind == EntityKind::Line ? std::optional(*doc->store.line(h)) : std::nullopt;
        std::optional<std::pair<Vec2, double>> round;
        if (const CircleData* c = doc->store.circle(h)) {
            round = {c->center, c->radius};
        } else if (const ArcData* a = doc->store.arc(h)) {
            round = {a->center, a->radius};
        }
        std::vector<EntityHandle> made;
        for (const region::Path& p : rest) {
            if (p.points.size() < 2) {
                continue;
            }
            if (line) {
                made.push_back(doc->store.add_line(p.points.front(), p.points.back(), props));
            } else if (round) {
                const Vec2 s = p.points.front() - round->first;
                const Vec2 e = p.points.back() - round->first;
                made.push_back(doc->store.add_arc(round->first, round->second, std::atan2(s.y, s.x), std::atan2(e.y, e.x), props));
            } else {
                made.push_back(add_path(doc->store, p, false, props));
            }
        }
        std::vector<EntityGroup> groups = doc->store.groups();
        for (EntityGroup& g : groups) {
            if (std::find(g.members.begin(), g.members.end(), h) != g.members.end()) {
                g.members.insert(g.members.end(), made.begin(), made.end());
            }
        }
        doc->store.set_groups(std::move(groups));
        remove(doc, h);
        if (left != nullptr) {
            left[0] = !made.empty() ? id_of(made[0]) : 0;
            left[1] = made.size() > 1 ? id_of(made[1]) : 0;
        }
        return MC_OK;
    });
}

std::uint64_t mc_entity_of(musacad::core::EntityHandle handle) { return id_of(handle); }
musacad::core::EntityHandle mc_handle_of(std::uint64_t entity) { return handle_of(entity); }
