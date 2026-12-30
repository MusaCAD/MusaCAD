// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/geometry_store.hpp"
#include "musacad/core/linetype.hpp"
#include "musacad/core/spline_eval.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <utility>
#include <cctype>

namespace musacad::core {

EntityHandle GeometryStore::add_ellipse(Vec2 center, Vec2 major, double ratio, double start,
                                        double end, EntityProps props) {
    props = stamped(props); // a new object: drawn over the rest
    ratio = std::clamp(ratio, 1e-6, 1.0);
    const auto slot = ellipses_.insert(EllipseData{center, major, ratio, start, end, props});
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Ellipse});
}

bool GeometryStore::set_dim_text(EntityHandle h, double text_angle, bool arc_leader) noexcept {
    if (h.kind != EntityKind::Dimension) {
        return false;
    }
    if (DimData* d = dims_.get(h.index, h.generation)) {
        d->text_angle = text_angle;
        d->arc_leader = arc_leader;
        return true;
    }
    return false;
}

bool GeometryStore::set_polyline_ltype_gen(EntityHandle h, bool on) noexcept {
    if (h.kind != EntityKind::Polyline) {
        return false;
    }
    if (PolylineData* p = polylines_.get(h.index, h.generation)) {
        p->ltype_gen = on;
        return true;
    }
    return false;
}

bool GeometryStore::set_polyline_fit(EntityHandle h, std::uint8_t fit, std::span<const Vec2> frame) {
    PolylineData* p = h.kind == EntityKind::Polyline ? polylines_.get(h.index, h.generation) : nullptr;
    if (p == nullptr) {
        return false;
    }
    if (fit == 0 || frame.size() < 2) {
        p->fit = 0;
        p->frame_offset = PolylineData::kNoFrame;
        p->frame_count = 0;
        return true;
    }
    p->fit = fit;
    p->frame_offset = static_cast<std::uint32_t>(polyline_pool_.size());
    p->frame_count = static_cast<std::uint32_t>(frame.size());
    polyline_pool_.insert(polyline_pool_.end(), frame.begin(), frame.end());
    return true;
}

bool GeometryStore::set_polyline_tangents(EntityHandle h, std::span<const double> tangents) {
    PolylineData* p = h.kind == EntityKind::Polyline ? polylines_.get(h.index, h.generation) : nullptr;
    if (p == nullptr) {
        return false;
    }
    const bool any = std::any_of(tangents.begin(), tangents.end(), [](double a) { return !std::isnan(a); });
    if (!any) {
        p->tangent_offset = PolylineData::kNoTangents;
        return true;
    }
    p->tangent_offset = static_cast<std::uint32_t>(tangent_pool_.size());
    const std::size_t want = p->fit != 0 ? p->frame_count : p->count;
    for (std::size_t i = 0; i < want; ++i) {
        tangent_pool_.push_back(i < tangents.size() ? tangents[i] : std::numeric_limits<double>::quiet_NaN());
    }
    return true;
}

bool GeometryStore::set_dim_jog(EntityHandle h, double jog) noexcept {
    if (h.kind != EntityKind::Dimension) {
        return false;
    }
    if (DimData* d = dims_.get(h.index, h.generation)) {
        d->jog = jog;
        return true;
    }
    return false;
}

bool GeometryStore::set_dim_unassoc(EntityHandle h, bool unassoc) noexcept {
    DimData* d = h.kind == EntityKind::Dimension ? dims_.get(h.index, h.generation) : nullptr;
    if (d == nullptr) {
        return false;
    }
    d->unassoc = unassoc;
    return true;
}

bool GeometryStore::set_mleader_flags(EntityHandle h, std::uint8_t flags) noexcept {
    MLeaderData* m = h.kind == EntityKind::MLeader ? mleaders_.get(h.index, h.generation) : nullptr;
    if (m == nullptr) {
        return false;
    }
    m->leader_flags = flags;
    return true;
}

bool GeometryStore::set_dim_flip(EntityHandle h, std::uint8_t flip) noexcept {
    DimData* d = h.kind == EntityKind::Dimension ? dims_.get(h.index, h.generation) : nullptr;
    if (d == nullptr) {
        return false;
    }
    d->flip = static_cast<std::uint8_t>(flip & 3u);
    return true;
}

bool GeometryStore::set_dim_origin(EntityHandle h, Vec2 origin) noexcept {
    DimData* d = h.kind == EntityKind::Dimension ? dims_.get(h.index, h.generation) : nullptr;
    if (d == nullptr) {
        return false;
    }
    d->origin = origin;
    return true;
}

bool GeometryStore::set_hatch_unassoc(EntityHandle h, bool unassoc) noexcept {
    HatchData* d = h.kind == EntityKind::Hatch ? hatches_.get(h.index, h.generation) : nullptr;
    if (d == nullptr) {
        return false;
    }
    d->unassoc = unassoc;
    return true;
}

bool GeometryStore::set_hatch_iso(EntityHandle h, bool iso) noexcept {
    HatchData* d = h.kind == EntityKind::Hatch ? hatches_.get(h.index, h.generation) : nullptr;
    if (d == nullptr) {
        return false;
    }
    d->iso = iso;
    return true;
}

bool GeometryStore::set_dim_breaks(EntityHandle h, std::span<const Vec2> pts) {
    DimData* d = h.kind == EntityKind::Dimension ? dims_.get(h.index, h.generation) : nullptr;
    if (d == nullptr) {
        return false;
    }
    const std::size_t n = std::min<std::size_t>(pts.size() / 2 * 2, 0xFFFE);
    d->brk_offset = static_cast<std::uint32_t>(dim_break_pool_.size());
    d->brk_count = static_cast<std::uint16_t>(n);
    dim_break_pool_.insert(dim_break_pool_.end(), pts.begin(), pts.begin() + static_cast<std::ptrdiff_t>(n));
    return true;
}

bool GeometryStore::set_dim_inspect(EntityHandle h, std::uint8_t shape, std::string_view label,
                                    std::string_view rate) {
    DimData* d = h.kind == EntityKind::Dimension ? dims_.get(h.index, h.generation) : nullptr;
    if (d == nullptr) {
        return false;
    }
    const auto loff = static_cast<std::uint32_t>(string_pool_.size());
    string_pool_.insert(string_pool_.end(), label.begin(), label.end());
    const auto roff = static_cast<std::uint32_t>(string_pool_.size());
    string_pool_.insert(string_pool_.end(), rate.begin(), rate.end());
    d->inspect = shape;
    d->inspect_label_offset = loff;
    d->inspect_label_len = static_cast<std::uint32_t>(label.size());
    d->inspect_rate_offset = roff;
    d->inspect_rate_len = static_cast<std::uint32_t>(rate.size());
    return true;
}

bool GeometryStore::set_dim_oblique(EntityHandle h, double oblique) noexcept {
    if (h.kind != EntityKind::Dimension) {
        return false;
    }
    if (DimData* d = dims_.get(h.index, h.generation)) {
        d->oblique = oblique;
        return true;
    }
    return false;
}

bool GeometryStore::set_dim_aux(EntityHandle h, double aux) noexcept {
    if (h.kind != EntityKind::Dimension) {
        return false;
    }
    if (DimData* d = dims_.get(h.index, h.generation)) {
        d->aux = aux;
        return true;
    }
    return false;
}

EntityHandle GeometryStore::add_mline(MLineData m) {
    m.props = stamped(m.props); // a new object: drawn over the rest
    if (m.style >= mline_styles_.size()) {
        m.style = 0;
    }
    const auto slot = mlines_.insert(std::move(m));
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::MLine});
}

const MLineData* GeometryStore::mline(EntityHandle h) const noexcept {
    return h.kind == EntityKind::MLine ? mlines_.get(h.index, h.generation) : nullptr;
}

MLineData* GeometryStore::mutable_mline(EntityHandle h) noexcept {
    return h.kind == EntityKind::MLine ? mlines_.get(h.index, h.generation) : nullptr;
}

std::uint16_t GeometryStore::define_mline_style(const MLineStyle& s) {
    const std::uint16_t i = mline_style_index(s.name);
    if (i != 0xFFFF) {
        const std::string name = i == 0 ? mline_styles_[0].name : mline_styles_[i].name;
        mline_styles_[i] = s;
        mline_styles_[i].name = name;
        return i;
    }
    mline_styles_.push_back(s);
    return static_cast<std::uint16_t>(mline_styles_.size() - 1);
}

void GeometryStore::set_mline_style_table(std::vector<MLineStyle> styles) {
    mline_styles_ = std::move(styles);
    if (mline_styles_.empty()) {
        mline_styles_.push_back(MLineStyle{});
    }
    if (current_mline_style_ >= mline_styles_.size()) {
        current_mline_style_ = 0;
    }
}

std::uint16_t GeometryStore::mline_style_index(std::string_view name) const noexcept {
    const auto lower = [](char ch) { return static_cast<char>(std::tolower(static_cast<unsigned char>(ch))); };
    for (std::size_t i = 0; i < mline_styles_.size(); ++i) {
        const std::string& n = mline_styles_[i].name;
        if (n.size() == name.size() &&
            std::equal(n.begin(), n.end(), name.begin(), [&](char a, char b) { return lower(a) == lower(b); })) {
            return static_cast<std::uint16_t>(i);
        }
    }
    return 0xFFFF;
}

bool GeometryStore::rename_mline_style(std::uint16_t index, const std::string& name) {
    if (index == 0 || index >= mline_styles_.size() || name.empty()) {
        return false;
    }
    const std::uint16_t clash = mline_style_index(name);
    if (clash != 0xFFFF && clash != index) {
        return false;
    }
    mline_styles_[index].name = name;
    return true;
}

EntityHandle GeometryStore::add_xline(Vec2 base, Vec2 dir, bool ray, EntityProps props) {
    props = stamped(props); // a new object: drawn over the rest
    const double len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
    const Vec2 unit = len > 1e-12 ? Vec2{dir.x / len, dir.y / len} : Vec2{1.0, 0.0};
    const auto slot = xlines_.insert(XlineData{base, unit, ray, props});
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Xline});
}

EntityHandle GeometryStore::add_point(Vec2 p, EntityProps props) {
    props = stamped(props); // a new object: drawn over the rest
    const auto slot = points_.insert(PointData{p, props});
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Point});
}

EntityHandle GeometryStore::add_line(Vec2 a, Vec2 b, EntityProps props) {
    props = stamped(props); // a new object: drawn over the rest
    const auto slot = lines_.insert(LineData{a, b, props});
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Line});
}

EntityHandle GeometryStore::add_circle(Vec2 center, double radius, EntityProps props) {
    props = stamped(props); // a new object: drawn over the rest
    const auto slot = circles_.insert(CircleData{center, radius, props});
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Circle});
}

EntityHandle GeometryStore::add_arc(Vec2 center, double radius, double start_angle,
                                    double end_angle, EntityProps props) {
    props = stamped(props); // a new object: drawn over the rest
    const auto slot = arcs_.insert(ArcData{center, radius, start_angle, end_angle, props});
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Arc});
}

EntityHandle GeometryStore::add_polyline(std::span<const Vec2> vertices, bool closed,
                                         EntityProps props) {
    props = stamped(props); // a new object: drawn over the rest
    return add_polyline(vertices, {}, closed, props);
}

EntityHandle GeometryStore::add_polyline(std::span<const Vec2> vertices,
                                         std::span<const double> bulges, bool closed,
                                         EntityProps props) {
    props = stamped(props); // a new object: drawn over the rest
    const auto offset = static_cast<std::uint32_t>(polyline_pool_.size());
    polyline_pool_.insert(polyline_pool_.end(), vertices.begin(), vertices.end());
    // Store bulges only if any are non-zero (keep straight polylines lean).
    std::uint32_t bulge_offset = PolylineData::kNoBulges;
    const bool any = !bulges.empty() &&
                     std::any_of(bulges.begin(), bulges.end(), [](double b) { return b != 0.0; });
    if (any && bulges.size() == vertices.size()) {
        bulge_offset = static_cast<std::uint32_t>(bulge_pool_.size());
        bulge_pool_.insert(bulge_pool_.end(), bulges.begin(), bulges.end());
    }
    const auto slot = polylines_.insert(PolylineData{
        offset, static_cast<std::uint32_t>(vertices.size()), bulge_offset, closed, props});
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Polyline});
}

EntityHandle GeometryStore::add_polyline(std::span<const Vec2> vertices,
                                         std::span<const double> bulges, bool closed,
                                         EntityProps props, std::span<const double> widths,
                                         double elevation, double thickness) {
    props = stamped(props); // a new object: drawn over the rest
    const EntityHandle h = add_polyline(vertices, bulges, closed, props);
    PolylineData* p = polylines_.get(h.index, h.generation);
    if (p == nullptr) {
        return h;
    }
    // Widths only when there are any (plain polylines stay lean), two per vertex.
    if (widths.size() == 2 * vertices.size() &&
        std::any_of(widths.begin(), widths.end(), [](double w) { return w > 0.0; })) {
        p->width_offset = static_cast<std::uint32_t>(width_pool_.size());
        width_pool_.insert(width_pool_.end(), widths.begin(), widths.end());
    }
    p->elevation = elevation;
    p->thickness = thickness;
    return h;
}

EntityHandle GeometryStore::add_spline(std::span<const Vec2> control_points, std::uint32_t degree,
                                       EntityProps props, std::span<const double> knots) {
    props = stamped(props); // a new object: drawn over the rest
    const auto offset = static_cast<std::uint32_t>(spline_pool_.size());
    spline_pool_.insert(spline_pool_.end(), control_points.begin(), control_points.end());
    SplineData d{offset, static_cast<std::uint32_t>(control_points.size()), degree, props};
    // Knots only when they fit the curve as it is drawn; anything else draws as the default.
    const int count = static_cast<int>(control_points.size());
    if (spline::usable_knots(knots, count, spline::effective_degree(count, static_cast<int>(degree)))) {
        d.knot_offset = static_cast<std::uint32_t>(spline_knot_pool_.size());
        spline_knot_pool_.insert(spline_knot_pool_.end(), knots.begin(), knots.end());
    }
    const auto slot = splines_.insert(d);
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Spline});
}

void GeometryStore::set_text_placement(EntityHandle h, Vec2 align, double width_factor, std::uint8_t gen) noexcept {
    TextData* t = nullptr;
    if (h.kind == EntityKind::Text) {
        t = texts_.get(h.index, h.generation);
    } else if (h.kind == EntityKind::AttDef) {
        if (AttDefData* a = attdefs_.get(h.index, h.generation)) {
            t = &a->text;
        }
    }
    if (t != nullptr) {
        t->align = align;
        t->width_factor = width_factor > 0.0 ? width_factor : 1.0;
        t->gen = gen & 6; // backward (2) and upside down (4)
    }
}

EntityHandle GeometryStore::add_text(Vec2 pos, double height, double rotation, std::uint8_t justify,
                                     std::string_view content, EntityProps props,
                                     std::uint16_t font, std::uint16_t style) {
    props = stamped(props); // a new object: drawn over the rest
    const auto offset = static_cast<std::uint32_t>(string_pool_.size());
    string_pool_.insert(string_pool_.end(), content.begin(), content.end());
    const auto slot =
        texts_.insert(TextData{pos, height, rotation, justify, std::uint8_t{0}, font, style, offset,
                               static_cast<std::uint32_t>(content.size()), props});
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Text});
}

EntityHandle GeometryStore::add_dimension(DimType type, Vec2 a, Vec2 b, Vec2 line_pt,
                                          std::uint16_t style, EntityProps props,
                                          DimOverrides overrides, std::string_view prefix,
                                          std::string_view suffix, DimTolerance tol,
                                          std::string_view text_override, Vec2 text_offset) {
    props = stamped(props); // a new object: drawn over the rest
    const auto poff = static_cast<std::uint32_t>(string_pool_.size());
    string_pool_.insert(string_pool_.end(), prefix.begin(), prefix.end());
    const auto soff = static_cast<std::uint32_t>(string_pool_.size());
    string_pool_.insert(string_pool_.end(), suffix.begin(), suffix.end());
    const auto ooff = static_cast<std::uint32_t>(string_pool_.size());
    string_pool_.insert(string_pool_.end(), text_override.begin(), text_override.end());
    const auto slot = dims_.insert(DimData{type, a, b, line_pt, style, props, overrides, tol, poff,
                                           static_cast<std::uint32_t>(prefix.size()), soff,
                                           static_cast<std::uint32_t>(suffix.size()), ooff,
                                           static_cast<std::uint32_t>(text_override.size()),
                                           text_offset});
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Dimension});
}

EntityHandle GeometryStore::add_leader(Vec2 tip, Vec2 knee, double text_height, std::uint16_t style,
                                       std::string_view content, EntityProps props,
                                       std::uint16_t font, DimOverrides overrides) {
    props = stamped(props); // a new object: drawn over the rest
    const auto offset = static_cast<std::uint32_t>(string_pool_.size());
    string_pool_.insert(string_pool_.end(), content.begin(), content.end());
    const auto slot = leaders_.insert(LeaderData{tip, knee, text_height, style, font, offset,
                                                 static_cast<std::uint32_t>(content.size()), props,
                                                 overrides});
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Leader});
}

EntityHandle GeometryStore::add_fcf(const std::vector<std::string>& cells, Vec2 pos,
                                    double rotation, std::uint16_t style, EntityProps props,
                                    DimOverrides overrides) {
    props = stamped(props); // a new object: drawn over the rest
    // Cells are variable-length, so they live in a shared pool as an (offset, count)
    // view -- the polyline/spline pattern -- and each cell's text goes in the shared
    // char pool like every other string in the store.
    const auto cell_offset = static_cast<std::uint32_t>(fcf_cell_pool_.size());
    for (const std::string& c : cells) {
        const auto off = static_cast<std::uint32_t>(string_pool_.size());
        string_pool_.insert(string_pool_.end(), c.begin(), c.end());
        fcf_cell_pool_.push_back(FcfCell{off, static_cast<std::uint32_t>(c.size())});
    }
    const auto slot = fcfs_.insert(FcfData{cell_offset, static_cast<std::uint32_t>(cells.size()),
                                           pos, rotation, style, props, overrides});
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Fcf});
}

EntityHandle GeometryStore::add_datum(std::string_view letter, Vec2 tip, Vec2 pos, double rotation,
                                      std::uint16_t style, EntityProps props,
                                      DimOverrides overrides) {
    props = stamped(props); // a new object: drawn over the rest
    const auto offset = static_cast<std::uint32_t>(string_pool_.size());
    string_pool_.insert(string_pool_.end(), letter.begin(), letter.end());
    const auto slot = datums_.insert(DatumData{tip, pos, rotation, style, offset,
                                               static_cast<std::uint32_t>(letter.size()), props,
                                               overrides});
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Datum});
}

EntityHandle GeometryStore::add_viewport(Vec2 center, double width, double height,
                                        Vec2 view_center, double scale, bool on,
                                        EntityProps props, std::vector<std::uint16_t> frozen_layers,
                                        bool locked, ViewportShape shape) {
    props = stamped(props); // a new object: drawn over the rest
    ViewportData d;
    d.center = center;
    d.width = width;
    d.height = height;
    d.view_center = view_center;
    d.scale = scale;
    d.on = on;
    d.props = props;
    d.frozen_layers = std::move(frozen_layers);
    d.locked = locked;
    d.shape = std::move(shape);
    const auto slot = viewports_.insert(d);
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Viewport});
}

EntityHandle GeometryStore::add_image(std::uint16_t def, Vec2 pos, double width, double height,
                                     double rotation, EntityProps props) {
    props = stamped(props); // a new object: drawn over the rest
    ImageData d;
    d.def = def;
    d.pos = pos;
    d.width = width;
    d.height = height;
    d.rotation = rotation;
    d.props = props;
    const auto slot = images_.insert(d);
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Image});
}

std::uint16_t GeometryStore::add_image_def(const ImageDef& def) {
    // Get-or-add by payload identity (the add_layer/add_dimstyle/add_block shape), so
    // placing one logo ten times holds ONE definition and one copy of the bytes.
    for (std::size_t i = 0; i < image_defs_.size(); ++i) {
        const ImageDef& e = image_defs_[i];
        if (e.source == def.source && e.bytes == def.bytes) {
            return static_cast<std::uint16_t>(i);
        }
    }
    image_defs_.push_back(def);
    return static_cast<std::uint16_t>(image_defs_.size() - 1);
}

void GeometryStore::set_image_def_table(std::vector<ImageDef> defs) {
    image_defs_ = std::move(defs);
}

EntityHandle GeometryStore::add_table(std::uint16_t rows, std::uint16_t cols,
                                     const std::vector<TableCell>& cells,
                                     const std::vector<double>& col_widths,
                                     const std::vector<double>& row_heights, Vec2 pos,
                                     double rotation, std::uint16_t style, bool has_title,
                                     bool has_header, EntityProps props, std::uint16_t link) {
    props = stamped(props); // a new object: drawn over the rest
    // Cells and sizes are variable-length, so they live in shared pools as (offset,count)
    // views -- the polyline/spline/FCF pattern. Cell TEXT is already in the char pool.
    const auto cell_offset = static_cast<std::uint32_t>(table_cell_pool_.size());
    table_cell_pool_.insert(table_cell_pool_.end(), cells.begin(), cells.end());
    const auto size_offset = static_cast<std::uint32_t>(table_size_pool_.size());
    table_size_pool_.insert(table_size_pool_.end(), col_widths.begin(), col_widths.end());
    table_size_pool_.insert(table_size_pool_.end(), row_heights.begin(), row_heights.end());
    TableData t;
    t.cell_offset = cell_offset;
    t.size_offset = size_offset;
    t.rows = rows;
    t.cols = cols;
    t.has_title = has_title;
    t.has_header = has_header;
    t.pos = pos;
    t.rotation = rotation;
    t.style = style;
    t.props = props;
    t.link = link;
    const auto slot = tables_.insert(t);
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Table});
}

namespace {
bool same_name(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::toupper(static_cast<unsigned char>(x)) == std::toupper(static_cast<unsigned char>(y));
           });
}
} // namespace

void GeometryStore::add_custom_pattern(hatch::Pattern p) {
    for (hatch::Pattern& q : custom_patterns_) {
        if (same_name(q.name, p.name)) {
            q = std::move(p);
            return;
        }
    }
    custom_patterns_.push_back(std::move(p));
}

const hatch::Pattern* GeometryStore::pattern(std::string_view name) const noexcept {
    for (const hatch::Pattern& q : custom_patterns_) {
        if (same_name(q.name, name)) {
            return &q;
        }
    }
    return hatch::builtin_pattern(name);
}

double GeometryStore::hatch_pattern_scale(const HatchData& d) const noexcept {
    if (!d.iso) {
        return d.pattern_scale;
    }
    const std::string_view name = string_of(d);
    const hatch::Pattern* own = pattern(name);
    return own != nullptr && own == hatch::builtin_pattern(name) && !same_name(name, "_USER") &&
                   !same_name(name, "_USERDOUBLE")
               ? d.pattern_scale * hatch::kIsoPatternFactor
               : d.pattern_scale;
}

std::uint16_t GeometryStore::mleader_style_index(std::string_view name) const noexcept {
    for (std::size_t i = 0; i < mleader_styles_.size(); ++i) {
        const std::string& n = mleader_styles_[i].name;
        if (n.size() == name.size() && std::equal(n.begin(), n.end(), name.begin(), [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
            })) {
            return static_cast<std::uint16_t>(i);
        }
    }
    return 0xFFFF;
}

std::uint16_t GeometryStore::data_link_index(std::string_view name) const noexcept {
    for (std::size_t i = 0; i < data_links_.size(); ++i) {
        const std::string& n = data_links_[i].name;
        if (!n.empty() && n.size() == name.size() &&
            std::equal(n.begin(), n.end(), name.begin(), [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
            })) {
            return static_cast<std::uint16_t>(i);
        }
    }
    return 0xFFFF;
}

std::uint16_t GeometryStore::add_table_style(const TableStyle& st) {
    for (std::size_t i = 0; i < table_styles_.size(); ++i) {
        if (table_styles_[i].name == st.name) {
            return static_cast<std::uint16_t>(i);
        }
    }
    table_styles_.push_back(st);
    return static_cast<std::uint16_t>(table_styles_.size() - 1);
}

void GeometryStore::set_table_style_table(std::vector<TableStyle> styles) {
    table_styles_ = std::move(styles);
    if (table_styles_.empty()) {
        table_styles_.push_back(TableStyle{"Standard"});
    }
    if (current_table_style_ >= table_styles_.size()) {
        current_table_style_ = 0;
    }
}

bool GeometryStore::set_table_style(std::uint16_t i, const TableStyle& s) {
    if (i >= table_styles_.size()) {
        return false;
    }
    const std::string name = i == 0 ? table_styles_[0].name : s.name;
    table_styles_[i] = s;
    table_styles_[i].name = name;
    return true;
}

std::uint16_t GeometryStore::table_style_index(std::string_view name) const noexcept {
    const auto lower = [](char ch) { return static_cast<char>(std::tolower(static_cast<unsigned char>(ch))); };
    for (std::size_t i = 0; i < table_styles_.size(); ++i) {
        const std::string& n = table_styles_[i].name;
        if (n.size() == name.size() && std::equal(n.begin(), n.end(), name.begin(),
                                                  [&](char a, char b) { return lower(a) == lower(b); })) {
            return static_cast<std::uint16_t>(i);
        }
    }
    return 0xFFFF;
}

std::span<const TableCell> GeometryStore::table_cells(const TableData& t) const noexcept {
    return {table_cell_pool_.data() + t.cell_offset,
            static_cast<std::size_t>(t.rows) * t.cols};
}

std::span<const double> GeometryStore::table_col_widths(const TableData& t) const noexcept {
    return {table_size_pool_.data() + t.size_offset, t.cols};
}

std::span<const double> GeometryStore::table_row_heights(const TableData& t) const noexcept {
    return {table_size_pool_.data() + t.size_offset + t.cols, t.rows};
}

std::uint32_t GeometryStore::intern_string(std::string_view s) {
    const auto off = static_cast<std::uint32_t>(string_pool_.size());
    string_pool_.insert(string_pool_.end(), s.begin(), s.end());
    return off;
}

std::string_view GeometryStore::string_of(const TableCell& c) const noexcept {
    return {string_pool_.data() + c.str_offset, c.str_len};
}

std::vector<TableCellView> GeometryStore::table_cell_views(const TableData& t) const {
    std::vector<TableCellView> out;
    const std::span<const TableCell> cells = table_cells(t);
    out.reserve(cells.size());
    for (const TableCell& c : cells) {
        out.push_back(TableCellView{string_of(c), c.span_cols, c.span_rows, c.align});
    }
    return out;
}

EntityHandle GeometryStore::add_mtext(const MTextBlock& block, std::string_view content,
                                      EntityProps props) {
    props = stamped(props); // a new object: drawn over the rest
    MTextBlock b = block;
    b.str_offset = static_cast<std::uint32_t>(string_pool_.size());
    b.str_len = static_cast<std::uint32_t>(content.size());
    string_pool_.insert(string_pool_.end(), content.begin(), content.end());
    const auto slot = mtexts_.insert(MTextData{b, props});
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::MText});
}

EntityHandle GeometryStore::add_mleader(std::span<const Vec2> vertices, std::uint16_t style,
                                        const MTextBlock& text, std::string_view content,
                                        EntityProps props, DimOverrides overrides) {
    props = stamped(props); // a new object: drawn over the rest
    const auto voff = static_cast<std::uint32_t>(polyline_pool_.size());
    polyline_pool_.insert(polyline_pool_.end(), vertices.begin(), vertices.end());
    MTextBlock b = text;
    b.str_offset = static_cast<std::uint32_t>(string_pool_.size());
    b.str_len = static_cast<std::uint32_t>(content.size());
    string_pool_.insert(string_pool_.end(), content.begin(), content.end());
    const auto slot = mleaders_.insert(MLeaderData{
        voff, static_cast<std::uint32_t>(vertices.size()), style, 0, 0, 0, b, props, overrides, 0});
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::MLeader});
}

bool GeometryStore::set_mleader_mlstyle(EntityHandle h, std::uint16_t style) noexcept {
    MLeaderData* m = h.kind == EntityKind::MLeader ? mleaders_.get(h.index, h.generation) : nullptr;
    if (m == nullptr) {
        return false;
    }
    m->mlstyle = style;
    return true;
}

bool GeometryStore::set_mleader_content(EntityHandle h, std::uint8_t content, std::uint16_t block,
                                        std::uint8_t collect) noexcept {
    MLeaderData* m = h.kind == EntityKind::MLeader ? mleaders_.get(h.index, h.generation) : nullptr;
    if (m == nullptr) {
        return false;
    }
    m->content = content;
    m->block = block;
    m->collect = collect;
    return true;
}

bool GeometryStore::set_mleader_extra(EntityHandle h, std::span<const Vec2> tips) {
    MLeaderData* m = h.kind == EntityKind::MLeader ? mleaders_.get(h.index, h.generation) : nullptr;
    if (m == nullptr) {
        return false;
    }
    const std::size_t n = std::min<std::size_t>(tips.size(), 255);
    m->extra_offset = static_cast<std::uint32_t>(polyline_pool_.size());
    m->extra_count = static_cast<std::uint8_t>(n);
    polyline_pool_.insert(polyline_pool_.end(), tips.begin(), tips.begin() + static_cast<std::ptrdiff_t>(n));
    return true;
}

namespace {
std::string pack_attribs(const std::vector<std::string>& values) {
    std::string packed;
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i > 0) {
            packed += '\x1F';
        }
        packed += values[i];
    }
    return packed;
}
} // namespace

EntityHandle GeometryStore::add_insert(std::uint16_t block, Vec2 pos, double scale_x,
                                       double scale_y, double rotation, EntityProps props,
                                       const std::vector<std::string>& attribs,
                                       std::shared_ptr<const InsertClip> clip) {
    props = stamped(props); // a new object: drawn over the rest
    InsertData d{block, pos, scale_x, scale_y, rotation, props};
    if (clip) {
        // The one it had before an edit is likely the last, or near it.
        const auto known = std::find(insert_clips_.rbegin(), insert_clips_.rend(), clip);
        d.clip = static_cast<std::uint32_t>(insert_clips_.rend() - known);
        if (known == insert_clips_.rend()) {
            insert_clips_.push_back(std::move(clip));
            d.clip = static_cast<std::uint32_t>(insert_clips_.size());
        }
    }
    if (!attribs.empty()) {
        const std::string packed = pack_attribs(attribs);
        d.attr_offset = static_cast<std::uint32_t>(string_pool_.size());
        d.attr_len = static_cast<std::uint32_t>(packed.size());
        string_pool_.insert(string_pool_.end(), packed.begin(), packed.end());
    }
    const auto slot = inserts_.insert(d);
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Insert});
}

std::shared_ptr<const InsertClip> GeometryStore::clip_of(const InsertData& in) const {
    return in.clip != 0 && in.clip <= insert_clips_.size() ? insert_clips_[in.clip - 1] : nullptr;
}

std::vector<std::string> GeometryStore::insert_attribs(const InsertData& in) const {
    std::vector<std::string> out;
    if (in.attr_len == 0) {
        return out;
    }
    const std::string_view packed(string_pool_.data() + in.attr_offset, in.attr_len);
    std::size_t start = 0;
    while (true) {
        const std::size_t sep = packed.find('\x1F', start);
        out.emplace_back(packed.substr(start, sep == std::string_view::npos ? std::string_view::npos
                                                                            : sep - start));
        if (sep == std::string_view::npos) {
            break;
        }
        start = sep + 1;
    }
    return out;
}

bool GeometryStore::set_insert_attribs(EntityHandle h, const std::vector<std::string>& values) {
    InsertData* d = h.kind == EntityKind::Insert ? inserts_.get(h.index, h.generation) : nullptr;
    if (d == nullptr) {
        return false;
    }
    const std::string packed = pack_attribs(values);
    d->attr_offset = static_cast<std::uint32_t>(string_pool_.size());
    d->attr_len = static_cast<std::uint32_t>(packed.size());
    string_pool_.insert(string_pool_.end(), packed.begin(), packed.end());
    return true;
}

EntityHandle GeometryStore::add_attdef(Vec2 pos, double height, double rotation,
                                       std::uint8_t justify, std::string_view tag,
                                       std::string_view prompt, std::string_view def,
                                       std::uint8_t flags, EntityProps props, std::uint16_t font,
                                       std::uint16_t style) {
    props = stamped(props); // a new object: drawn over the rest
    AttDefData a;
    const auto toff = static_cast<std::uint32_t>(string_pool_.size());
    string_pool_.insert(string_pool_.end(), tag.begin(), tag.end());
    a.text = TextData{pos, height, rotation, justify, std::uint8_t{0}, font, style, toff,
                      static_cast<std::uint32_t>(tag.size()), props};
    a.prompt_offset = static_cast<std::uint32_t>(string_pool_.size());
    string_pool_.insert(string_pool_.end(), prompt.begin(), prompt.end());
    a.prompt_len = static_cast<std::uint32_t>(prompt.size());
    a.def_offset = static_cast<std::uint32_t>(string_pool_.size());
    string_pool_.insert(string_pool_.end(), def.begin(), def.end());
    a.def_len = static_cast<std::uint32_t>(def.size());
    a.flags = flags;
    const auto slot = attdefs_.insert(a);
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::AttDef});
}

EntityHandle GeometryStore::add_hatch(const std::vector<std::vector<Vec2>>& loops,
                                      std::string_view pattern, double scale, double angle,
                                      Vec2 origin, EntityProps props, Rgb color2) {
    props = stamped(props); // a new object: drawn over the rest
    HatchData d;
    d.vtx_offset = static_cast<std::uint32_t>(hatch_vtx_pool_.size());
    d.loop_offset = static_cast<std::uint32_t>(hatch_loop_lens_.size());
    for (const std::vector<Vec2>& loop : loops) {
        hatch_loop_lens_.push_back(static_cast<std::uint32_t>(loop.size()));
        hatch_vtx_pool_.insert(hatch_vtx_pool_.end(), loop.begin(), loop.end());
        d.vtx_count += static_cast<std::uint32_t>(loop.size());
    }
    d.loop_count = static_cast<std::uint32_t>(loops.size());
    d.str_offset = static_cast<std::uint32_t>(string_pool_.size());
    d.str_len = static_cast<std::uint32_t>(pattern.size());
    string_pool_.insert(string_pool_.end(), pattern.begin(), pattern.end());
    d.pattern_scale = scale;
    d.pattern_angle = angle;
    d.pattern_origin = origin;
    d.props = props;
    d.color2 = color2;
    const auto slot = hatches_.insert(d);
    return entered(EntityHandle{slot.index, slot.generation, EntityKind::Hatch});
}

bool GeometryStore::remove(EntityHandle h) noexcept {
    forget_handle(h);
    celtscale_.erase(celtscale_key(h)); // drop any per-entity scale so a reused slot defaults
    switch (h.kind) {
    case EntityKind::Point:
        return points_.erase(h.index, h.generation);
    case EntityKind::Xline:
        return xlines_.erase(h.index, h.generation);
    case EntityKind::Ellipse:
        return ellipses_.erase(h.index, h.generation);
    case EntityKind::Line:
        return lines_.erase(h.index, h.generation);
    case EntityKind::Polyline:
        return polylines_.erase(h.index, h.generation);
    case EntityKind::Circle:
        return circles_.erase(h.index, h.generation);
    case EntityKind::Arc:
        return arcs_.erase(h.index, h.generation);
    case EntityKind::Spline:
        return splines_.erase(h.index, h.generation);
    case EntityKind::Text:
        return texts_.erase(h.index, h.generation);
    case EntityKind::AttDef:
        return attdefs_.erase(h.index, h.generation);
    case EntityKind::Dimension:
        return dims_.erase(h.index, h.generation);
    case EntityKind::Leader:
        return leaders_.erase(h.index, h.generation);
    case EntityKind::MText:
        return mtexts_.erase(h.index, h.generation);
    case EntityKind::MLeader:
        return mleaders_.erase(h.index, h.generation);
    case EntityKind::Insert:
        return inserts_.erase(h.index, h.generation);
    case EntityKind::Hatch:
        return hatches_.erase(h.index, h.generation);
    case EntityKind::Fcf:
        return fcfs_.erase(h.index, h.generation);
    case EntityKind::Datum:
        return datums_.erase(h.index, h.generation);
    case EntityKind::Image:
        return images_.erase(h.index, h.generation);
    case EntityKind::Viewport:
        return viewports_.erase(h.index, h.generation);
    case EntityKind::Table:
        return tables_.erase(h.index, h.generation);
    case EntityKind::MLine:
        return mlines_.erase(h.index, h.generation);
    }
    return false;
}

bool GeometryStore::is_valid(EntityHandle h) const noexcept {
    switch (h.kind) {
    case EntityKind::Point:
        return points_.is_valid(h.index, h.generation);
    case EntityKind::Xline:
        return xlines_.is_valid(h.index, h.generation);
    case EntityKind::Ellipse:
        return ellipses_.is_valid(h.index, h.generation);
    case EntityKind::Line:
        return lines_.is_valid(h.index, h.generation);
    case EntityKind::Polyline:
        return polylines_.is_valid(h.index, h.generation);
    case EntityKind::Circle:
        return circles_.is_valid(h.index, h.generation);
    case EntityKind::Arc:
        return arcs_.is_valid(h.index, h.generation);
    case EntityKind::Spline:
        return splines_.is_valid(h.index, h.generation);
    case EntityKind::Text:
        return texts_.is_valid(h.index, h.generation);
    case EntityKind::AttDef:
        return attdefs_.is_valid(h.index, h.generation);
    case EntityKind::Dimension:
        return dims_.is_valid(h.index, h.generation);
    case EntityKind::Leader:
        return leaders_.is_valid(h.index, h.generation);
    case EntityKind::MText:
        return mtexts_.is_valid(h.index, h.generation);
    case EntityKind::MLeader:
        return mleaders_.is_valid(h.index, h.generation);
    case EntityKind::Insert:
        return inserts_.is_valid(h.index, h.generation);
    case EntityKind::Hatch:
        return hatches_.is_valid(h.index, h.generation);
    case EntityKind::Fcf:
        return fcfs_.is_valid(h.index, h.generation);
    case EntityKind::Datum:
        return datums_.is_valid(h.index, h.generation);
    case EntityKind::Image:
        return images_.is_valid(h.index, h.generation);
    case EntityKind::Viewport:
        return viewports_.is_valid(h.index, h.generation);
    case EntityKind::Table:
        return tables_.is_valid(h.index, h.generation);
    case EntityKind::MLine:
        return mlines_.is_valid(h.index, h.generation);
    }
    return false;
}

std::size_t GeometryStore::live_count() const noexcept {
    return points_.live_count() + lines_.live_count() + polylines_.live_count() +
           circles_.live_count() + arcs_.live_count() + splines_.live_count() +
           texts_.live_count() + dims_.live_count() + leaders_.live_count() +
           mtexts_.live_count() + mleaders_.live_count() + inserts_.live_count() +
           hatches_.live_count() + fcfs_.live_count() + datums_.live_count() +
           images_.live_count() + tables_.live_count() + mlines_.live_count();
}

void GeometryStore::clear() noexcept {
    next_order_ = kFirstOrder;
    next_handle_ = kFirstHandle;
    pending_handle_ = 0;
    for (auto& v : handles_) {
        v.clear();
    }
    handle_slots_.clear();
    handle_far_.clear();
    points_.clear();
    xlines_.clear();
    mlines_.clear();
    mline_styles_.assign(1, MLineStyle{});
    current_mline_style_ = 0;
    cmljust_ = 0;
    cmlscale_ = 20.0;
    ellipses_.clear();
    lines_.clear();
    circles_.clear();
    arcs_.clear();
    polylines_.clear();
    splines_.clear();
    texts_.clear();
    attdefs_.clear();
    viewports_.clear();
    dims_.clear();
    leaders_.clear();
    mtexts_.clear();
    mleaders_.clear();
    inserts_.clear();
    hatches_.clear();
    fcfs_.clear();
    datums_.clear();
    images_.clear();
    image_defs_.clear();
    tables_.clear();
    table_cell_pool_.clear();
    table_size_pool_.clear();
    fcf_cell_pool_.clear();
    polyline_pool_.clear();
    bulge_pool_.clear();
    width_pool_.clear();
    tangent_pool_.clear();
    spline_pool_.clear();
    spline_knot_pool_.clear();
    spline_fits_.clear();
    string_pool_.clear();
    insert_clips_.clear();
    hatch_vtx_pool_.clear();
    hatch_loop_lens_.clear();
    celtscale_.clear();
    layers_.assign(1, Layer{"0"}); // reset to just layer 0
    current_layer_ = 0;
    dimstyles_.assign(1, DimStyle{"Standard"});
    current_dimstyle_ = 0;
    // Every table a fresh store starts with, restored here too: a store that was moved
    // out of (a document parked behind another tab) and then cleared must be a fresh
    // store again, Standard text style included.
    text_styles_.assign(1, TextStyle{}); // [0] = Standard
    current_text_style_ = 0;
    table_styles_.assign(1, TableStyle{"Standard"});
    current_table_style_ = 0;
    page_setups_.clear();
    named_views_.clear();
    layer_states_.clear();
    vports_.clear();
    vports_active_ = 0;
    ++vports_version_; // the UI drops its tiles for a fresh store
    saved_vports_.clear();
    groups_.clear();
    units_ = DrawingUnits{};
    wipeout_frames_ = true;
    wipeout_frames_plot_ = true;
    fillmode_ = true;
    pdmode_ = 0;
    pdsize_ = 0.0;
    limits_min_ = {0.0, 0.0};
    limits_max_ = {420.0, 297.0};
    limits_on_ = false;
    attdisp_ = 0;
    image_frame_ = 1;
    layouts_ = {Layout{1, "Layout1", {}}, Layout{2, "Layout2", {}}};
    active_space_ = 0;
    clear_mspace();
    ltscale_ = 1.0;
    builtin_linetypes_ = legacy_builtin_linetypes();
    psltscale_ = true;
    msltscale_ = true;
    drawing_props_ = DrawingProps{};
    times_ = DrawingTimes{};
    blocks_.clear();
    ++blocks_serial_;
    linetypes_.clear();
    fonts_.assign(1, std::string{}); // reset to just the stroke font
    annotation_scale_ = "1:1";
    annotation_factor_ = 1.0;
    constraints_ = ConstraintSet{};
    ucs_ = Ucs{};
    named_ucs_.clear();
    insbase_ = {0.0, 0.0};
    layer_filters_.clear();
    mleader_styles_.assign(1, MLeaderStyle{});
    current_mleader_style_ = 0;
    custom_patterns_.clear();
    data_links_.clear();
    dim_break_pool_.clear();
}

const EllipseData* GeometryStore::ellipse(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Ellipse ? ellipses_.get(h.index, h.generation) : nullptr;
}

const XlineData* GeometryStore::xline(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Xline ? xlines_.get(h.index, h.generation) : nullptr;
}

const PointData* GeometryStore::point(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Point ? points_.get(h.index, h.generation) : nullptr;
}
const LineData* GeometryStore::line(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Line ? lines_.get(h.index, h.generation) : nullptr;
}
const CircleData* GeometryStore::circle(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Circle ? circles_.get(h.index, h.generation) : nullptr;
}
const ArcData* GeometryStore::arc(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Arc ? arcs_.get(h.index, h.generation) : nullptr;
}
const PolylineData* GeometryStore::polyline(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Polyline ? polylines_.get(h.index, h.generation) : nullptr;
}
const SplineData* GeometryStore::spline(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Spline ? splines_.get(h.index, h.generation) : nullptr;
}
const TextData* GeometryStore::text(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Text ? texts_.get(h.index, h.generation) : nullptr;
}
const AttDefData* GeometryStore::attdef(EntityHandle h) const noexcept {
    return h.kind == EntityKind::AttDef ? attdefs_.get(h.index, h.generation) : nullptr;
}
const DimData* GeometryStore::dimension(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Dimension ? dims_.get(h.index, h.generation) : nullptr;
}
const LeaderData* GeometryStore::leader(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Leader ? leaders_.get(h.index, h.generation) : nullptr;
}
const MTextData* GeometryStore::mtext(EntityHandle h) const noexcept {
    return h.kind == EntityKind::MText ? mtexts_.get(h.index, h.generation) : nullptr;
}
const MLeaderData* GeometryStore::mleader(EntityHandle h) const noexcept {
    return h.kind == EntityKind::MLeader ? mleaders_.get(h.index, h.generation) : nullptr;
}
const InsertData* GeometryStore::insert(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Insert ? inserts_.get(h.index, h.generation) : nullptr;
}
const HatchData* GeometryStore::hatch(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Hatch ? hatches_.get(h.index, h.generation) : nullptr;
}

const FcfData* GeometryStore::fcf(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Fcf ? fcfs_.get(h.index, h.generation) : nullptr;
}

const DatumData* GeometryStore::datum(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Datum ? datums_.get(h.index, h.generation) : nullptr;
}

ImageData* GeometryStore::mutable_image(EntityHandle h) noexcept {
    return h.kind == EntityKind::Image ? images_.get(h.index, h.generation) : nullptr;
}

std::span<const Vec2> GeometryStore::image_clip_polygon(const ImageData& im) const noexcept {
    if (im.clip_count < 3 || im.clip_offset + im.clip_count > polyline_pool_.size()) {
        return {};
    }
    return std::span<const Vec2>(polyline_pool_.data() + im.clip_offset, im.clip_count);
}

bool GeometryStore::set_image_clip_polygon(EntityHandle h, const std::vector<Vec2>& uv) {
    ImageData* d = mutable_image(h);
    if (d == nullptr) {
        return false;
    }
    if (uv.size() < 3) {
        d->clip_offset = 0;
        d->clip_count = 0;
        return true;
    }
    d->clip_offset = static_cast<std::uint32_t>(polyline_pool_.size());
    d->clip_count = static_cast<std::uint32_t>(uv.size());
    polyline_pool_.insert(polyline_pool_.end(), uv.begin(), uv.end());
    double u0 = 1.0;
    double v0 = 1.0;
    double u1 = 0.0;
    double v1 = 0.0;
    for (const Vec2& p : uv) {
        u0 = std::min(u0, p.x);
        v0 = std::min(v0, p.y);
        u1 = std::max(u1, p.x);
        v1 = std::max(v1, p.y);
    }
    d->clipped = true;
    d->clip_u0 = u0;
    d->clip_v0 = v0;
    d->clip_u1 = u1;
    d->clip_v1 = v1;
    return true;
}

const ViewportData* GeometryStore::viewport(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Viewport ? viewports_.get(h.index, h.generation) : nullptr;
}
const ImageData* GeometryStore::image(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Image ? images_.get(h.index, h.generation) : nullptr;
}

const TableData* GeometryStore::table(EntityHandle h) const noexcept {
    return h.kind == EntityKind::Table ? tables_.get(h.index, h.generation) : nullptr;
}
std::string_view GeometryStore::string_of(const TextData& t) const noexcept {
    return std::string_view(string_pool_.data() + t.str_offset, t.str_len);
}
std::string_view GeometryStore::attdef_prompt(const AttDefData& a) const noexcept {
    return std::string_view(string_pool_.data() + a.prompt_offset, a.prompt_len);
}
std::string_view GeometryStore::attdef_default(const AttDefData& a) const noexcept {
    return std::string_view(string_pool_.data() + a.def_offset, a.def_len);
}
std::string_view GeometryStore::string_of(const LeaderData& l) const noexcept {
    return std::string_view(string_pool_.data() + l.str_offset, l.str_len);
}
std::string_view GeometryStore::dim_prefix(const DimData& d) const noexcept {
    return std::string_view(string_pool_.data() + d.prefix_offset, d.prefix_len);
}
std::string_view GeometryStore::dim_suffix(const DimData& d) const noexcept {
    return std::string_view(string_pool_.data() + d.suffix_offset, d.suffix_len);
}
std::string_view GeometryStore::string_of(const MTextBlock& b) const noexcept {
    return std::string_view(string_pool_.data() + b.str_offset, b.str_len);
}
std::span<const Vec2> GeometryStore::vertices_of(const MLeaderData& m) const noexcept {
    return std::span<const Vec2>(polyline_pool_).subspan(m.vtx_offset, m.vtx_count);
}
std::span<const Vec2> GeometryStore::extra_tips_of(const MLeaderData& m) const noexcept {
    if (m.extra_count == 0) {
        return {};
    }
    return std::span<const Vec2>(polyline_pool_).subspan(m.extra_offset, m.extra_count);
}
std::string_view GeometryStore::string_of(const HatchData& h) const noexcept {
    return std::string_view(string_pool_.data() + h.str_offset, h.str_len);
}

std::string_view GeometryStore::string_of(const FcfCell& c) const noexcept {
    return {string_pool_.data() + c.str_offset, c.str_len};
}

std::string_view GeometryStore::string_of(const DatumData& d) const noexcept {
    return {string_pool_.data() + d.str_offset, d.str_len};
}

std::span<const FcfCell> GeometryStore::fcf_cells(const FcfData& f) const noexcept {
    return {fcf_cell_pool_.data() + f.cell_offset, f.cell_count};
}

std::vector<std::string_view> GeometryStore::fcf_cell_text(const FcfData& f) const {
    std::vector<std::string_view> out;
    out.reserve(f.cell_count);
    for (const FcfCell& c : fcf_cells(f)) {
        out.push_back(string_of(c));
    }
    return out;
}
bool GeometryStore::is_wipeout(EntityHandle h) const noexcept {
    if (h.kind != EntityKind::Hatch || !is_valid(h)) {
        return false;
    }
    const HatchData* hd = hatch(h);
    return hd != nullptr && string_of(*hd) == "WIPEOUT";
}
std::vector<std::vector<Vec2>> GeometryStore::hatch_loops(const HatchData& h) const {
    std::vector<std::vector<Vec2>> loops;
    loops.reserve(h.loop_count);
    std::uint32_t v = h.vtx_offset;
    for (std::uint32_t i = 0; i < h.loop_count; ++i) {
        const std::uint32_t n = hatch_loop_lens_[h.loop_offset + i];
        loops.emplace_back(hatch_vtx_pool_.begin() + v, hatch_vtx_pool_.begin() + v + n);
        v += n;
    }
    return loops;
}
std::span<const Vec2> GeometryStore::hatch_verts(const HatchData& h) const noexcept {
    return std::span<const Vec2>(hatch_vtx_pool_).subspan(h.vtx_offset, h.vtx_count);
}

const DimStyle* GeometryStore::dimstyle(std::uint16_t index) const noexcept {
    return index < dimstyles_.size() ? &dimstyles_[index] : nullptr;
}
std::uint16_t GeometryStore::add_dimstyle(const DimStyle& style) {
    for (std::size_t i = 0; i < dimstyles_.size(); ++i) {
        if (dimstyles_[i].name == style.name) {
            return static_cast<std::uint16_t>(i);
        }
    }
    dimstyles_.push_back(style);
    return static_cast<std::uint16_t>(dimstyles_.size() - 1);
}
void GeometryStore::set_dimstyle_table(std::vector<DimStyle> styles) {
    dimstyles_ = std::move(styles);
    if (dimstyles_.empty()) {
        dimstyles_.push_back(DimStyle{"Standard"});
    }
    dimstyles_[0].name = "Standard";
    if (current_dimstyle_ >= dimstyles_.size()) {
        current_dimstyle_ = 0;
    }
}

bool GeometryStore::set_dimstyle(std::uint16_t index, const DimStyle& style) {
    if (index >= dimstyles_.size()) {
        return false;
    }
    DimStyle updated = style;
    if (index == 0) {
        updated.name = "Standard"; // index 0 is always "Standard"
    }
    dimstyles_[index] = updated;
    return true;
}

std::span<const Vec2> GeometryStore::vertices_of(const PolylineData& pl) const noexcept {
    return std::span<const Vec2>(polyline_pool_).subspan(pl.offset, pl.count);
}
std::span<const double> GeometryStore::bulges_of(const PolylineData& pl) const noexcept {
    if (pl.bulge_offset == PolylineData::kNoBulges) {
        return {};
    }
    return std::span<const double>(bulge_pool_).subspan(pl.bulge_offset, pl.count);
}
std::span<const Vec2> GeometryStore::frame_of(const PolylineData& pl) const noexcept {
    if (pl.fit == 0 || pl.frame_offset == PolylineData::kNoFrame) {
        return {};
    }
    return std::span<const Vec2>(polyline_pool_).subspan(pl.frame_offset, pl.frame_count);
}
std::span<const double> GeometryStore::tangents_of(const PolylineData& pl) const noexcept {
    if (pl.tangent_offset == PolylineData::kNoTangents) {
        return {};
    }
    return std::span<const double>(tangent_pool_).subspan(pl.tangent_offset, pl.fit != 0 ? pl.frame_count : pl.count);
}
std::span<const double> GeometryStore::widths_of(const PolylineData& pl) const noexcept {
    if (pl.width_offset == PolylineData::kNoWidths) {
        return {};
    }
    return std::span<const double>(width_pool_).subspan(pl.width_offset, 2u * pl.count);
}
std::span<const Vec2> GeometryStore::control_points_of(const SplineData& sp) const noexcept {
    return std::span<const Vec2>(spline_pool_).subspan(sp.offset, sp.count);
}
const SplineFit* GeometryStore::fit_of(const SplineData& sp) const noexcept {
    return sp.fit_index < spline_fits_.size() ? &spline_fits_[sp.fit_index] : nullptr;
}
bool GeometryStore::set_spline_fit(EntityHandle h, SplineFit fit) {
    SplineData* s = h.kind == EntityKind::Spline ? splines_.get(h.index, h.generation) : nullptr;
    if (s == nullptr) {
        return false;
    }
    if (fit.points.size() < 2) {
        s->fit_index = SplineData::kNoFit;
        return true;
    }
    s->fit_index = static_cast<std::uint32_t>(spline_fits_.size());
    spline_fits_.push_back(std::move(fit));
    return true;
}
std::span<const double> GeometryStore::knots_of(const SplineData& sp) const noexcept {
    if (sp.knot_offset == SplineData::kNoKnots) {
        return {};
    }
    const int count = static_cast<int>(sp.count);
    const auto n = static_cast<std::size_t>(count + spline::effective_degree(count, static_cast<int>(sp.degree)) + 1);
    return std::span<const double>(spline_knot_pool_).subspan(sp.knot_offset, n);
}

// --- handles ---------------------------------------------------------------

namespace {
constexpr std::uint64_t pack_slot(EntityHandle h) noexcept {
    return (static_cast<std::uint64_t>(h.kind) + 1) << 32 | h.index;
}
} // namespace

bool GeometryStore::handle_in_use(std::uint64_t handle) const noexcept {
    if (handle < handle_slots_.size()) {
        return handle_slots_[handle] != 0;
    }
    return !handle_far_.empty() && handle_far_.contains(handle);
}

std::uint64_t GeometryStore::handle_of(EntityHandle h) const noexcept {
    const auto kind = static_cast<std::size_t>(h.kind);
    if (kind >= kKindCount || h.index >= handles_[kind].size() || !is_valid(h)) {
        return 0;
    }
    return handles_[kind][h.index];
}

// An object was added: it has the handle it was meant to (give_next_handle) when no other object
// has it, else the next one.
EntityHandle GeometryStore::entered(EntityHandle h) {
    std::uint64_t handle = std::exchange(pending_handle_, 0);
    if (handle == 0 || handle_in_use(handle)) {
        handle = next_handle_++;
    } else if (handle >= next_handle_) {
        next_handle_ = handle + 1;
    }
    std::vector<std::uint64_t>& mine = handles_[static_cast<std::size_t>(h.kind)];
    if (h.index >= mine.size()) {
        mine.resize(h.index + 1, 0);
    }
    mine[h.index] = handle;
    // A table indexed by the handle while that costs about as much as the objects do.
    const std::uint64_t reach = std::max<std::uint64_t>(1u << 16, 8 * (live_count() + 1));
    if (handle < handle_slots_.size() || handle < reach) {
        if (handle >= handle_slots_.size()) {
            handle_slots_.resize(std::max<std::size_t>(handle + 1, handle_slots_.size() + handle_slots_.size() / 2), 0);
        }
        handle_slots_[handle] = pack_slot(h);
    } else {
        handle_far_[handle] = pack_slot(h);
    }
    return h;
}

void GeometryStore::forget_handle(EntityHandle h) noexcept {
    const std::uint64_t handle = handle_of(h);
    if (handle == 0) {
        return;
    }
    if (handle < handle_slots_.size()) {
        if (handle_slots_[handle] == pack_slot(h)) {
            handle_slots_[handle] = 0;
        }
    } else if (const auto it = handle_far_.find(handle); it != handle_far_.end() && it->second == pack_slot(h)) {
        handle_far_.erase(it);
    }
    handles_[static_cast<std::size_t>(h.kind)][h.index] = 0;
}

EntityHandle GeometryStore::find_handle(std::uint64_t handle) const noexcept {
    std::uint64_t slot = 0;
    if (handle < handle_slots_.size()) {
        slot = handle_slots_[handle];
    } else if (const auto it = handle_far_.find(handle); it != handle_far_.end()) {
        slot = it->second;
    }
    if (slot == 0) {
        return EntityHandle::null();
    }
    const auto kind = static_cast<EntityKind>((slot >> 32) - 1);
    const auto index = static_cast<std::uint32_t>(slot);
    const auto at = [&](const auto& arena) {
        return arena.alive(index) ? EntityHandle{index, arena.generations()[index], kind} : EntityHandle::null();
    };
    switch (kind) {
    case EntityKind::Point: return at(points_);
    case EntityKind::Xline: return at(xlines_);
    case EntityKind::Ellipse: return at(ellipses_);
    case EntityKind::Line: return at(lines_);
    case EntityKind::Polyline: return at(polylines_);
    case EntityKind::Circle: return at(circles_);
    case EntityKind::Arc: return at(arcs_);
    case EntityKind::Spline: return at(splines_);
    case EntityKind::Text: return at(texts_);
    case EntityKind::AttDef: return at(attdefs_);
    case EntityKind::Dimension: return at(dims_);
    case EntityKind::Leader: return at(leaders_);
    case EntityKind::MText: return at(mtexts_);
    case EntityKind::MLeader: return at(mleaders_);
    case EntityKind::Insert: return at(inserts_);
    case EntityKind::Hatch: return at(hatches_);
    case EntityKind::Fcf: return at(fcfs_);
    case EntityKind::Datum: return at(datums_);
    case EntityKind::Image: return at(images_);
    case EntityKind::Viewport: return at(viewports_);
    case EntityKind::Table: return at(tables_);
    case EntityKind::MLine: return at(mlines_);
    }
    return EntityHandle::null();
}

namespace {
/// Applies `fn(kind, list, handles)` to each list of a block definition's content and the
/// handles beside it.
template <class Content, class Fn>
void for_each_content_list(Content& c, Fn&& fn) {
    fn(EntityKind::Line, c.lines.size(), c.handles.lines);
    fn(EntityKind::Circle, c.circles.size(), c.handles.circles);
    fn(EntityKind::Arc, c.arcs.size(), c.handles.arcs);
    fn(EntityKind::Polyline, c.polylines.size(), c.handles.polylines);
    fn(EntityKind::Text, c.texts.size(), c.handles.texts);
    fn(EntityKind::MText, c.mtexts.size(), c.handles.mtexts);
    fn(EntityKind::AttDef, c.attdefs.size(), c.handles.attdefs);
    fn(EntityKind::Insert, c.inserts.size(), c.handles.inserts);
    fn(EntityKind::Hatch, c.hatches.size(), c.handles.hatches);
    fn(EntityKind::MLine, c.mlines.size(), c.handles.mlines);
}
} // namespace

void GeometryStore::clear_handles(BlockContent& c) noexcept {
    for_each_content_list(c, [](EntityKind, std::size_t, std::vector<std::uint64_t>& v) { v.clear(); });
}

void GeometryStore::give_handles(BlockContent& c) noexcept {
    std::set<std::uint64_t> seen;
    for_each_content_list(c, [&](EntityKind, std::size_t n, std::vector<std::uint64_t>& v) {
        v.resize(n, 0);
        for (std::uint64_t& h : v) {
            if (h == 0 || !seen.insert(h).second) {
                h = next_handle_++;
                seen.insert(h);
            } else if (h >= next_handle_) {
                next_handle_ = h + 1;
            }
        }
    });
}

std::optional<GeometryStore::BlockObject> GeometryStore::find_block_object(std::uint64_t handle) const noexcept {
    if (handle == 0) {
        return std::nullopt;
    }
    for (std::size_t b = 0; b < blocks_.size(); ++b) {
        std::optional<BlockObject> found;
        for_each_content_list(blocks_[b].content, [&](EntityKind kind, std::size_t, const std::vector<std::uint64_t>& v) {
            if (!found) {
                if (const auto at = std::find(v.begin(), v.end(), handle); at != v.end()) {
                    found = BlockObject{static_cast<std::uint16_t>(b), kind, static_cast<std::size_t>(at - v.begin())};
                }
            }
        });
        if (found) {
            return found;
        }
    }
    return std::nullopt;
}

// --- per-entity properties -------------------------------------------------

const EntityProps* GeometryStore::props(EntityHandle h) const noexcept {
    switch (h.kind) {
    case EntityKind::Point:
        if (const PointData* d = point(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Xline:
        if (const XlineData* d = xline(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Ellipse:
        if (const EllipseData* d = ellipse(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Line:
        if (const LineData* d = line(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Circle:
        if (const CircleData* d = circle(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Arc:
        if (const ArcData* d = arc(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Polyline:
        if (const PolylineData* d = polyline(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Spline:
        if (const SplineData* d = spline(h)) {
            return &d->props;
        }
        break;
    case EntityKind::AttDef:
        if (const AttDefData* d = attdef(h)) {
            return &d->text.props;
        }
        break;
    case EntityKind::Text:
        if (const TextData* d = text(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Dimension:
        if (const DimData* d = dimension(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Leader:
        if (const LeaderData* d = leader(h)) {
            return &d->props;
        }
        break;
    case EntityKind::MText:
        if (const MTextData* d = mtext(h)) {
            return &d->props;
        }
        break;
    case EntityKind::MLeader:
        if (const MLeaderData* d = mleader(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Insert:
        if (const InsertData* d = insert(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Hatch:
        if (const HatchData* d = hatch(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Fcf:
        if (const FcfData* d = fcf(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Datum:
        if (const DatumData* d = datum(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Image:
        if (const ImageData* d = image(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Viewport:
        if (const ViewportData* d = viewport(h)) {
            return &d->props;
        }
        break;
    case EntityKind::Table:
        if (const TableData* d = table(h)) {
            return &d->props;
        }
        break;
    case EntityKind::MLine:
        if (const MLineData* d = mline(h)) {
            return &d->props;
        }
        break;
    }
    return nullptr;
}

bool GeometryStore::set_props(EntityHandle h, const EntityProps& p) noexcept {
    switch (h.kind) {
    case EntityKind::Point:
        if (PointData* d = points_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Xline:
        if (XlineData* d = xlines_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Ellipse:
        if (EllipseData* d = ellipses_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Line:
        if (LineData* d = lines_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Circle:
        if (CircleData* d = circles_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Arc:
        if (ArcData* d = arcs_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Polyline:
        if (PolylineData* d = polylines_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Spline:
        if (SplineData* d = splines_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::AttDef:
        if (AttDefData* d = attdefs_.get(h.index, h.generation)) {
            d->text.props = p;
            return true;
        }
        break;
    case EntityKind::Text:
        if (TextData* d = texts_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Dimension:
        if (DimData* d = dims_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Leader:
        if (LeaderData* d = leaders_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::MText:
        if (MTextData* d = mtexts_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::MLeader:
        if (MLeaderData* d = mleaders_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Insert:
        if (InsertData* d = inserts_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Hatch:
        if (HatchData* d = hatches_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Fcf:
        if (FcfData* d = fcfs_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Datum:
        if (DatumData* d = datums_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Viewport:
        if (ViewportData* d = viewports_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Image:
        if (ImageData* d = images_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::Table:
        if (TableData* d = tables_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    case EntityKind::MLine:
        if (MLineData* d = mlines_.get(h.index, h.generation)) {
            d->props = p;
            return true;
        }
        break;
    }
    return false;
}

// --- linetypes (same_name: above) -------------------------------------------------

std::optional<Linetype> GeometryStore::add_linetype(const LinetypeDef& def) {
    // A built-in name, not one the drawing loaded as its own: AutoCAD's reload of it.
    for (const Linetype lt : {Linetype::Dashed, Linetype::Center, Linetype::Hidden}) {
        const bool own = std::any_of(linetypes_.begin(), linetypes_.end(),
                                     [&](const LinetypeDef& o) { return same_name(o.name, def.name); });
        if (!own && same_name(builtin_linetype_name(lt), def.name) && !def.pattern.empty()) {
            builtin_linetypes_[lt == Linetype::Dashed ? 0 : lt == Linetype::Center ? 1 : 2] = def.pattern;
            return lt;
        }
    }
    for (std::size_t i = 0; i < linetypes_.size(); ++i) {
        if (same_name(linetypes_[i].name, def.name)) {
            linetypes_[i] = def;
            return static_cast<Linetype>(kFirstLoadedLinetype + i);
        }
    }
    if (linetypes_.size() >= kMaxLoadedLinetypes) {
        return std::nullopt;
    }
    linetypes_.push_back(def);
    return static_cast<Linetype>(kFirstLoadedLinetype + linetypes_.size() - 1);
}

std::optional<Linetype> GeometryStore::linetype_by_name(std::string_view name) const {
    for (std::size_t i = 0; i < linetypes_.size(); ++i) {
        if (same_name(linetypes_[i].name, name)) {
            return static_cast<Linetype>(kFirstLoadedLinetype + i);
        }
    }
    for (const Linetype lt : {Linetype::Continuous, Linetype::Dashed, Linetype::Center, Linetype::Hidden}) {
        if (same_name(builtin_linetype_name(lt), name)) {
            return lt;
        }
    }
    return std::nullopt;
}

std::string GeometryStore::linetype_name(Linetype lt, bool dxf) const {
    const auto v = static_cast<std::size_t>(lt);
    if (v < kFirstLoadedLinetype) {
        return builtin_linetype_name(lt, dxf);
    }
    return v - kFirstLoadedLinetype < linetypes_.size() ? linetypes_[v - kFirstLoadedLinetype].name
                                                        : std::string("Continuous");
}

// --- block-definition table ------------------------------------------------

const BlockDef* GeometryStore::block(std::uint16_t index) const noexcept {
    return index < blocks_.size() ? &blocks_[index] : nullptr;
}
std::uint16_t GeometryStore::dynamic_source(std::uint16_t index) const noexcept {
    if (index < blocks_.size() && !blocks_[index].dynamic_of.empty()) {
        for (std::size_t i = 0; i < blocks_.size(); ++i) {
            if (same_table_name(blocks_[i].name, blocks_[index].dynamic_of)) {
                return static_cast<std::uint16_t>(i);
            }
        }
    }
    return index;
}
ParameterValues GeometryStore::dynamic_values_of(std::uint16_t index) const {
    const BlockDef* source = block(dynamic_source(index));
    if (source == nullptr) {
        return {};
    }
    ParameterValues values = default_values(source->dynamic);
    const ParameterValues& own = blocks_[index].dynamic_values;
    for (std::size_t i = 0; i < values.size() && i < own.size(); ++i) {
        values[i] = own[i];
    }
    return values;
}
const std::string& GeometryStore::block_name(std::uint16_t index) const noexcept {
    static const std::string none;
    const BlockDef* b = block(dynamic_source(index));
    return b != nullptr ? b->name : none;
}
std::optional<Vec2> GeometryStore::into_block(const InsertData& in, Vec2 p) const noexcept {
    const BlockDef* b = block(in.block);
    if (b == nullptr || in.scale_x == 0.0 || in.scale_y == 0.0) {
        return std::nullopt;
    }
    const Vec2 d = p - in.pos;
    const double cs = std::cos(in.rotation);
    const double sn = std::sin(in.rotation);
    return Vec2{b->base.x + (d.x * cs + d.y * sn) / in.scale_x, b->base.y + (d.y * cs - d.x * sn) / in.scale_y};
}
Vec2 GeometryStore::out_of_block(const InsertData& in, Vec2 p) const noexcept {
    const BlockDef* b = block(in.block);
    const Vec2 base = b != nullptr ? b->base : Vec2{};
    const Vec2 d{(p.x - base.x) * in.scale_x, (p.y - base.y) * in.scale_y};
    const double cs = std::cos(in.rotation);
    const double sn = std::sin(in.rotation);
    return Vec2{in.pos.x + d.x * cs - d.y * sn, in.pos.y + d.x * sn + d.y * cs};
}
std::uint16_t GeometryStore::add_block(const BlockDef& def) {
    for (std::size_t i = 0; i < blocks_.size(); ++i) {
        if (same_table_name(blocks_[i].name, def.name)) {
            return static_cast<std::uint16_t>(i);
        }
    }
    blocks_.push_back(def);
    give_handles(blocks_.back().content);
    ++blocks_serial_;
    return static_cast<std::uint16_t>(blocks_.size() - 1);
}
void GeometryStore::set_block_table(std::vector<BlockDef> blocks) {
    blocks_ = std::move(blocks);
    for (BlockDef& b : blocks_) {
        give_handles(b.content);
    }
    ++blocks_serial_;
}
bool GeometryStore::redefine_block(std::uint16_t index, const BlockDef& def) {
    if (index >= blocks_.size()) {
        return false;
    }
    blocks_[index] = def;
    give_handles(blocks_[index].content);
    ++blocks_serial_;
    return true;
}

// --- font table ------------------------------------------------------------

std::uint16_t GeometryStore::add_font(std::string_view name) {
    if (name.empty()) {
        return 0; // the built-in stroke font
    }
    for (std::size_t i = 0; i < fonts_.size(); ++i) {
        if (fonts_[i] == name) {
            return static_cast<std::uint16_t>(i);
        }
    }
    fonts_.emplace_back(name);
    return static_cast<std::uint16_t>(fonts_.size() - 1);
}
void GeometryStore::set_font_table(std::vector<std::string> fonts) {
    fonts_ = std::move(fonts);
    if (fonts_.empty()) {
        fonts_.emplace_back(); // index 0 is always the stroke font
    }
    fonts_[0].clear();
}

// --- layer table -----------------------------------------------------------

const Layer* GeometryStore::layer(std::uint16_t index) const noexcept {
    return index < layers_.size() ? &layers_[index] : nullptr;
}

void GeometryStore::set_current_layer(std::uint16_t index) noexcept {
    if (index < layers_.size()) {
        current_layer_ = index;
    }
}

void GeometryStore::set_layer_table(std::vector<Layer> layers, std::uint16_t current) {
    layers_ = std::move(layers);
    if (layers_.empty()) {
        layers_.push_back(Layer{"0"});
    }
    layers_[0].name = "0"; // index 0 is always layer "0"
    current_layer_ = current < layers_.size() ? current : 0;
}

std::uint16_t GeometryStore::add_layer(const Layer& layer) {
    for (std::size_t i = 0; i < layers_.size(); ++i) {
        if (layers_[i].name == layer.name) {
            return static_cast<std::uint16_t>(i); // names are unique
        }
    }
    layers_.push_back(layer);
    return static_cast<std::uint16_t>(layers_.size() - 1);
}

bool GeometryStore::set_layer(std::uint16_t index, const Layer& layer) {
    if (index >= layers_.size()) {
        return false;
    }
    Layer updated = layer;
    if (index == 0) {
        updated.name = "0"; // layer 0 cannot be renamed
    }
    layers_[index] = updated;
    return true;
}

namespace {
template <class Arena, class Fn>
void for_each_live_mut(Arena& arena, Fn&& fn) {
    for (std::uint32_t i = 0; i < arena.slot_count(); ++i) {
        if (arena.alive(i)) {
            if (auto* item = arena.get(i, arena.generations()[i]); item != nullptr) {
                fn(*item);
            }
        }
    }
}
template <class Arena, class Fn>
void for_each_live_const(const Arena& arena, Fn&& fn) {
    for (std::uint32_t i = 0; i < arena.slot_count(); ++i) {
        if (arena.alive(i)) {
            fn(arena.data()[i]);
        }
    }
}
} // namespace

bool GeometryStore::layer_in_use(std::uint16_t index) const noexcept {
    bool used = false;
    const auto check = [&](const auto& data) {
        if (data.props.layer == index) {
            used = true;
        }
    };
    for_each_live_const(points_, check);
    for_each_live_const(lines_, check);
    for_each_live_const(circles_, check);
    for_each_live_const(arcs_, check);
    for_each_live_const(polylines_, check);
    for_each_live_const(splines_, check);
    for_each_live_const(texts_, check);
    for_each_live_const(dims_, check);
    for_each_live_const(leaders_, check);
    for_each_live_const(mtexts_, check);
    for_each_live_const(mleaders_, check);
    for_each_live_const(hatches_, check);
    for_each_live_const(fcfs_, check);
    for_each_live_const(datums_, check);
    for_each_live_const(images_, check);
    for_each_live_const(tables_, check);
    for_each_live_const(inserts_, check);
    for_each_live_const(xlines_, check);
    for_each_live_const(mlines_, check);
    for_each_live_const(ellipses_, check);
    // An object inside a block definition uses its layer too.
    for (const BlockDef& b : blocks_) {
        const BlockContent& bc = b.content;
        for (const auto& v : bc.lines) check(v);
        for (const auto& v : bc.circles) check(v);
        for (const auto& v : bc.arcs) check(v);
        for (const auto& v : bc.polylines) check(v);
        for (const auto& v : bc.texts) check(v);
        for (const auto& v : bc.mtexts) check(v);
        for (const auto& v : bc.inserts) check(v);
        for (const auto& v : bc.attdefs) check(v.text);
        for (const auto& v : bc.hatches) check(v);
        for (const auto& v : bc.mlines) check(v);
    }
    return used;
}

void GeometryStore::shift_layer_refs_after_removal(std::uint16_t removed) noexcept {
    const auto fix = [&](auto& data) {
        if (data.props.layer > removed) {
            --data.props.layer;
        }
    };
    for_each_live_mut(points_, fix);
    for_each_live_mut(lines_, fix);
    for_each_live_mut(circles_, fix);
    for_each_live_mut(arcs_, fix);
    for_each_live_mut(polylines_, fix);
    for_each_live_mut(splines_, fix);
    for_each_live_mut(texts_, fix);
    for_each_live_mut(dims_, fix);
    for_each_live_mut(leaders_, fix);
    for_each_live_mut(mtexts_, fix);
    for_each_live_mut(mleaders_, fix);
    for_each_live_mut(hatches_, fix);
    for_each_live_mut(fcfs_, fix);
    for_each_live_mut(datums_, fix);
    for_each_live_mut(images_, fix);
    for_each_live_mut(tables_, fix);
    for_each_live_mut(inserts_, fix);
    for_each_live_mut(xlines_, fix);
    for_each_live_mut(mlines_, fix);
    for_each_live_mut(ellipses_, fix);
    for (BlockDef& b : blocks_) {
        BlockContent& bc = b.content;
        for (auto& v : bc.lines) fix(v);
        for (auto& v : bc.circles) fix(v);
        for (auto& v : bc.arcs) fix(v);
        for (auto& v : bc.polylines) fix(v);
        for (auto& v : bc.texts) fix(v);
        for (auto& v : bc.mtexts) fix(v);
        for (auto& v : bc.inserts) fix(v);
        for (auto& v : bc.attdefs) fix(v.text);
        for (auto& v : bc.hatches) fix(v);
        for (auto& v : bc.mlines) fix(v);
    }
    // Viewports: their own layer, and the list of layers frozen in them (VPLAYER).
    for_each_live_mut(viewports_, [&](ViewportData& v) {
        fix(v);
        std::erase(v.frozen_layers, removed);
        for (std::uint16_t& li : v.frozen_layers) {
            if (li > removed) {
                --li;
            }
        }
    });
}

bool GeometryStore::remove_layer(std::uint16_t index) {
    if (index == 0 || index >= layers_.size() || index == current_layer_ || layer_in_use(index)) {
        return false; // AutoCAD: can't delete layer 0, current, or a non-empty layer
    }
    layers_.erase(layers_.begin() + index);
    shift_layer_refs_after_removal(index);
    if (current_layer_ > index) {
        --current_layer_;
    }
    return true;
}


// --- PURGE support: remove an unused table entry and reindex every reference ----------

bool GeometryStore::dimstyle_in_use(std::uint16_t index) const noexcept {
    bool used = false;
    const auto check = [&](const auto& d) {
        if (d.style == index) {
            used = true;
        }
    };
    for_each_live_const(dims_, check);
    for_each_live_const(leaders_, check);
    for_each_live_const(mleaders_, check);
    for_each_live_const(fcfs_, check);
    for_each_live_const(datums_, check);
    return used;
}

bool GeometryStore::remove_dimstyle(std::uint16_t index) {
    if (index == 0 || index >= dimstyles_.size() || index == current_dimstyle_ || dimstyle_in_use(index)) {
        return false; // style 0 is the default and stays; a used or the current style stays
    }
    dimstyles_.erase(dimstyles_.begin() + index);
    if (current_dimstyle_ > index) {
        --current_dimstyle_;
    }
    const auto fix = [&](auto& d) {
        if (d.style > index) {
            --d.style;
        }
    };
    for_each_live_mut(dims_, fix);
    for_each_live_mut(leaders_, fix);
    for_each_live_mut(mleaders_, fix);
    for_each_live_mut(fcfs_, fix);
    for_each_live_mut(datums_, fix);
    return true;
}

bool GeometryStore::table_style_in_use(std::uint16_t index) const noexcept {
    bool used = false;
    for_each_live_const(tables_, [&](const TableData& t) {
        if (t.style == index) {
            used = true;
        }
    });
    return used;
}

bool GeometryStore::remove_table_style(std::uint16_t index) {
    if (index == 0 || index >= table_styles_.size() || index == current_table_style_ || table_style_in_use(index)) {
        return false;
    }
    table_styles_.erase(table_styles_.begin() + index);
    if (current_table_style_ > index) {
        --current_table_style_;
    }
    for_each_live_mut(tables_, [&](TableData& t) {
        if (t.style > index) {
            --t.style;
        }
    });
    return true;
}

bool GeometryStore::block_in_use(std::uint16_t index) const noexcept {
    bool used = false;
    for_each_live_const(inserts_, [&](const InsertData& i) {
        if (i.block == index) {
            used = true;
        }
    });
    for (const BlockDef& b : blocks_) {
        for (const InsertData& i : b.content.inserts) {
            if (i.block == index) {
                used = true; // referenced from inside another block
            }
        }
        if (index < blocks_.size() && !b.dynamic_of.empty() && same_table_name(b.dynamic_of, blocks_[index].name)) {
            used = true; // a dynamic block shown with other values
        }
    }
    return used;
}

bool GeometryStore::remove_block(std::uint16_t index) {
    if (index >= blocks_.size() || block_in_use(index)) {
        return false;
    }
    blocks_.erase(blocks_.begin() + index);
    ++blocks_serial_;
    for_each_live_mut(inserts_, [&](InsertData& i) {
        if (i.block > index) {
            --i.block;
        }
    });
    for (BlockDef& b : blocks_) {
        for (InsertData& i : b.content.inserts) {
            if (i.block > index) {
                --i.block;
            }
        }
    }
    return true;
}

bool GeometryStore::image_def_in_use(std::uint16_t index) const noexcept {
    bool used = false;
    for_each_live_const(images_, [&](const ImageData& im) {
        if (im.def == index) {
            used = true;
        }
    });
    return used;
}

bool GeometryStore::remove_image_def(std::uint16_t index) {
    if (index >= image_defs_.size() || image_def_in_use(index)) {
        return false;
    }
    image_defs_.erase(image_defs_.begin() + index);
    for_each_live_mut(images_, [&](ImageData& im) {
        if (im.def > index) {
            --im.def;
        }
    });
    return true;
}

bool GeometryStore::text_style_in_use(std::uint16_t index) const noexcept {
    bool used = false;
    for_each_live_const(texts_, [&](const TextData& t) {
        if (t.style == index) {
            used = true;
        }
    });
    return used;
}

bool GeometryStore::remove_text_style(std::uint16_t index) {
    if (index == 0 || index >= text_styles_.size() || index == current_text_style_ ||
        text_style_in_use(index)) {
        return false;
    }
    text_styles_.erase(text_styles_.begin() + index);
    for_each_live_mut(texts_, [&](TextData& t) {
        if (t.style > index) {
            --t.style;
        }
    });
    if (current_text_style_ > index) {
        --current_text_style_;
    }
    return true;
}

bool GeometryStore::mline_style_in_use(std::uint16_t index) const noexcept {
    bool used = false;
    for_each_live_const(mlines_, [&](const MLineData& m) {
        if (m.style == index) {
            used = true;
        }
    });
    for (const BlockDef& b : blocks_) { // and the multilines inside block definitions
        for (const MLineData& m : b.content.mlines) {
            used = used || m.style == index;
        }
    }
    return used;
}

bool GeometryStore::remove_mline_style(std::uint16_t index) {
    if (index == 0 || index >= mline_styles_.size() || index == current_mline_style_ || mline_style_in_use(index)) {
        return false;
    }
    mline_styles_.erase(mline_styles_.begin() + index);
    if (current_mline_style_ > index) {
        --current_mline_style_;
    }
    for_each_live_mut(mlines_, [&](MLineData& m) {
        if (m.style > index) {
            --m.style;
        }
    });
    for (BlockDef& b : blocks_) {
        for (MLineData& m : b.content.mlines) {
            if (m.style > index) {
                --m.style;
            }
        }
    }
    return true;
}

// --- UNDO of a purge: the entry goes back and the references above it move up again ----

void GeometryStore::insert_layer(std::uint16_t index, const Layer& layer) {
    index = std::min<std::uint16_t>(index, static_cast<std::uint16_t>(layers_.size()));
    layers_.insert(layers_.begin() + index, layer);
    const auto fix = [&](auto& data) {
        if (data.props.layer >= index) {
            ++data.props.layer;
        }
    };
    for_each_live_mut(points_, fix);
    for_each_live_mut(lines_, fix);
    for_each_live_mut(circles_, fix);
    for_each_live_mut(arcs_, fix);
    for_each_live_mut(polylines_, fix);
    for_each_live_mut(splines_, fix);
    for_each_live_mut(texts_, fix);
    for_each_live_mut(dims_, fix);
    for_each_live_mut(leaders_, fix);
    for_each_live_mut(mtexts_, fix);
    for_each_live_mut(mleaders_, fix);
    for_each_live_mut(hatches_, fix);
    for_each_live_mut(fcfs_, fix);
    for_each_live_mut(datums_, fix);
    for_each_live_mut(images_, fix);
    for_each_live_mut(tables_, fix);
    for_each_live_mut(inserts_, fix);
    for_each_live_mut(xlines_, fix);
    for_each_live_mut(mlines_, fix);
    for_each_live_mut(ellipses_, fix);
    for (BlockDef& b : blocks_) {
        BlockContent& bc = b.content;
        for (auto& v : bc.lines) fix(v);
        for (auto& v : bc.circles) fix(v);
        for (auto& v : bc.arcs) fix(v);
        for (auto& v : bc.polylines) fix(v);
        for (auto& v : bc.texts) fix(v);
        for (auto& v : bc.mtexts) fix(v);
        for (auto& v : bc.inserts) fix(v);
        for (auto& v : bc.attdefs) fix(v.text);
        for (auto& v : bc.hatches) fix(v);
        for (auto& v : bc.mlines) fix(v);
    }
    for_each_live_mut(viewports_, [&](ViewportData& v) {
        fix(v);
        for (std::uint16_t& li : v.frozen_layers) {
            if (li >= index) {
                ++li;
            }
        }
    });
    if (current_layer_ >= index) {
        ++current_layer_;
    }
}

void GeometryStore::insert_dimstyle(std::uint16_t index, const DimStyle& style) {
    index = std::min<std::uint16_t>(index, static_cast<std::uint16_t>(dimstyles_.size()));
    dimstyles_.insert(dimstyles_.begin() + index, style);
    if (current_dimstyle_ >= index) {
        ++current_dimstyle_;
    }
    const auto fix = [&](auto& d) {
        if (d.style >= index) {
            ++d.style;
        }
    };
    for_each_live_mut(dims_, fix);
    for_each_live_mut(leaders_, fix);
    for_each_live_mut(mleaders_, fix);
    for_each_live_mut(fcfs_, fix);
    for_each_live_mut(datums_, fix);
}

void GeometryStore::insert_table_style(std::uint16_t index, const TableStyle& style) {
    index = std::min<std::uint16_t>(index, static_cast<std::uint16_t>(table_styles_.size()));
    table_styles_.insert(table_styles_.begin() + index, style);
    if (current_table_style_ >= index) {
        ++current_table_style_;
    }
    for_each_live_mut(tables_, [&](TableData& t) {
        if (t.style >= index) {
            ++t.style;
        }
    });
}

void GeometryStore::insert_block(std::uint16_t index, const BlockDef& def) {
    index = std::min<std::uint16_t>(index, static_cast<std::uint16_t>(blocks_.size()));
    blocks_.insert(blocks_.begin() + index, def);
    give_handles(blocks_[index].content);
    ++blocks_serial_;
    for_each_live_mut(inserts_, [&](InsertData& i) {
        if (i.block >= index) {
            ++i.block;
        }
    });
    for (BlockDef& b : blocks_) {
        for (InsertData& i : b.content.inserts) {
            if (i.block >= index) {
                ++i.block;
            }
        }
    }
}

void GeometryStore::insert_image_def(std::uint16_t index, const ImageDef& def) {
    index = std::min<std::uint16_t>(index, static_cast<std::uint16_t>(image_defs_.size()));
    image_defs_.insert(image_defs_.begin() + index, def);
    for_each_live_mut(images_, [&](ImageData& im) {
        if (im.def >= index) {
            ++im.def;
        }
    });
}

void GeometryStore::insert_text_style(std::uint16_t index, const TextStyle& style) {
    index = std::min<std::uint16_t>(index, static_cast<std::uint16_t>(text_styles_.size()));
    text_styles_.insert(text_styles_.begin() + index, style);
    for_each_live_mut(texts_, [&](TextData& t) {
        if (t.style >= index) {
            ++t.style;
        }
    });
    if (current_text_style_ >= index) {
        ++current_text_style_;
    }
}

} // namespace musacad::core
