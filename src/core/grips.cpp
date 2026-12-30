// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/grips.hpp"
#include "musacad/core/text/justify.hpp"
#include "musacad/core/polyline_width.hpp"
#include "musacad/core/polyline_ops.hpp"
#include "musacad/core/spline_eval.hpp"

#include "musacad/core/ellipse.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <variant>

#include "musacad/core/dimension.hpp"
#include "musacad/core/image.hpp"
#include "musacad/core/table.hpp"
#include "musacad/core/text/mtext.hpp"

namespace musacad::core {

static Command capture_entity_props(const GeometryStore& store, EntityHandle h) {
    switch (h.kind) {
    case EntityKind::Line: {
        const LineData* l = store.line(h);
        return AddLineCommand{l->a, l->b, 0, l->props, store.celtscale(h)};
    }
    case EntityKind::Circle: {
        const CircleData* c = store.circle(h);
        return AddCircleCommand{c->center, c->radius, 0, c->props, store.celtscale(h)};
    }
    case EntityKind::Arc: {
        const ArcData* a = store.arc(h);
        return AddArcCommand{a->center,   a->radius, a->start_angle, a->end_angle, 0,
                             a->props,    store.celtscale(h)};
    }
    case EntityKind::Polyline: {
        const PolylineData* p = store.polyline(h);
        const auto verts = store.vertices_of(*p);
        const auto bulges = store.bulges_of(*p);
        const auto widths = store.widths_of(*p);
        const auto frame = store.frame_of(*p);
        const auto tangents = store.tangents_of(*p);
        return AddPolylineCommand{std::vector<Vec2>(verts.begin(), verts.end()),
                                  p->closed,
                                  0,
                                  p->props,
                                  std::vector<double>(bulges.begin(), bulges.end()),
                                  store.celtscale(h),
                                  std::vector<double>(widths.begin(), widths.end()),
                                  p->elevation,
                                  p->thickness,
                                  p->ltype_gen,
                                  frame.empty() ? std::uint8_t{0} : p->fit,
                                  std::vector<Vec2>(frame.begin(), frame.end()),
                                  std::vector<double>(tangents.begin(), tangents.end())};
    }
    case EntityKind::Text: {
        const TextData* t = store.text(h);
        const TextStyle& ts = store.text_style_of(*t);
        return AddTextCommand{t->pos,
                              t->height,
                              t->rotation,
                              t->justify,
                              std::string(store.string_of(*t)),
                              0,
                              t->props,
                              std::string(store.font_name(t->font)),
                              t->style == 0 ? std::string{} : ts.name,
                              t->align,
                              t->width_factor,
                              t->gen};
    }
    case EntityKind::AttDef: {
        const AttDefData* a = store.attdef(h);
        const TextStyle& ts = store.text_style_of(a->text);
        AddAttDefCommand c;
        c.text = AddTextCommand{a->text.pos,
                                a->text.height,
                                a->text.rotation,
                                a->text.justify,
                                std::string(store.string_of(a->text)),
                                0,
                                a->text.props,
                                std::string(store.font_name(a->text.font)),
                                a->text.style == 0 ? std::string{} : ts.name,
                                a->text.align,
                                a->text.width_factor,
                                a->text.gen};
        c.prompt = std::string(store.attdef_prompt(*a));
        c.def = std::string(store.attdef_default(*a));
        c.flags = a->flags;
        return c;
    }
    case EntityKind::Dimension: {
        const DimData* d = store.dimension(h);
        const DimStyle* st = store.dimstyle(d->style);
        AddDimensionCommand dc{static_cast<std::uint8_t>(d->type),
                              d->a,
                              d->b,
                              d->line_pt,
                              d->style,
                              0,
                              d->props,
                              d->overrides,
                              st != nullptr ? *st : DimStyle{},
                              std::string(store.dim_prefix(*d)),
                              std::string(store.dim_suffix(*d)),
                              d->tol,
                              std::string(store.dim_override(*d)),
                              d->text_offset,
                              d->aux,
                              d->text_angle,
                              d->arc_leader,
                              d->oblique,
                              d->jog,
                              d->inspect,
                              std::string(store.dim_inspect_label(*d)),
                              std::string(store.dim_inspect_rate(*d))};
        const std::span<const Vec2> brk = store.dim_breaks(*d);
        dc.breaks.assign(brk.begin(), brk.end());
        dc.unassoc = d->unassoc;
        dc.flip = d->flip;
        dc.origin = d->origin;
        return dc;
    }
    case EntityKind::Leader: {
        const LeaderData* l = store.leader(h);
        const DimStyle* lst = store.dimstyle(l->style);
        return AddLeaderCommand{l->tip,
                                l->knee,
                                l->text_height,
                                l->style,
                                std::string(store.string_of(*l)),
                                0,
                                l->props,
                                std::string(store.font_name(l->font)),
                                l->overrides,
                                lst != nullptr ? *lst : DimStyle{}};
    }
    case EntityKind::MText: {
        const MTextData* m = store.mtext(h);
        return AddMTextCommand{m->text, std::string(store.string_of(m->text)), 0, m->props,
                               std::string(store.font_name(m->text.font))};
    }
    case EntityKind::MLeader: {
        const MLeaderData* m = store.mleader(h);
        const auto v = store.vertices_of(*m);
        const DimStyle* mst = store.dimstyle(m->style);
        AddMLeaderCommand c{std::vector<Vec2>(v.begin(), v.end()),
                                 m->style,
                                 m->text,
                                 std::string(store.string_of(m->text)),
                                 0,
                                 m->props,
                                 std::string(store.font_name(m->text.font)),
                                 m->overrides,
                                 mst != nullptr ? *mst : DimStyle{},
                                 m->leader_flags,
                                 std::vector<Vec2>(store.extra_tips_of(*m).begin(), store.extra_tips_of(*m).end()),
                                 m->mlstyle};
        c.content_type = m->content;
        c.block_index = m->block;
        c.collect = m->collect;
        return c;
    }
    case EntityKind::Insert: {
        const InsertData* in = store.insert(h);
        AddInsertCommand c{in->block, in->pos, in->scale_x, in->scale_y, in->rotation, 0, in->props, {}};
        c.attribs = store.insert_attribs(*in);
        c.clip = store.clip_of(*in);
        return c;
    }
    case EntityKind::Hatch: {
        const HatchData* hd = store.hatch(h);
        return AddHatchCommand{store.hatch_loops(*hd),
                               std::string(store.string_of(*hd)),
                               hd->pattern_scale,
                               hd->pattern_angle,
                               hd->pattern_origin,
                               0,
                               hd->props,
                               hd->color2,
                               hd->unassoc,
                               hd->iso};
    }
    // GD&T: capture is authoritative for the overrides and carries a style SNAPSHOT for
    // PR's effective-value display (ignored on recreate) -- exactly AddDimensionCommand.
    case EntityKind::Fcf: {
        const FcfData* f = store.fcf(h);
        std::vector<std::string> cells;
        cells.reserve(f->cell_count);
        for (const std::string_view c : store.fcf_cell_text(*f)) {
            cells.emplace_back(c);
        }
        const DimStyle* st = store.dimstyle(f->style);
        return AddFcfCommand{std::move(cells), f->pos,      f->rotation,   f->style, 0,
                             f->props,         f->overrides, st != nullptr ? *st : DimStyle{}};
    }
    case EntityKind::Datum: {
        const DatumData* d = store.datum(h);
        const DimStyle* st = store.dimstyle(d->style);
        return AddDatumCommand{std::string(store.string_of(*d)),
                               d->tip,
                               d->pos,
                               d->rotation,
                               d->style,
                               0,
                               d->props,
                               d->overrides,
                               st != nullptr ? *st : DimStyle{}};
    }
    case EntityKind::Table: {
        const TableData* td = store.table(h);
        AddTableCommand c;
        c.rows = td->rows;
        c.cols = td->cols;
        for (const TableCell& cell : store.table_cells(*td)) {
            c.cells.push_back(cell);
            c.texts.emplace_back(store.string_of(cell));
        }
        const std::span<const double> cw = store.table_col_widths(*td);
        const std::span<const double> rh = store.table_row_heights(*td);
        c.col_widths.assign(cw.begin(), cw.end());
        c.row_heights.assign(rh.begin(), rh.end());
        c.pos = td->pos;
        c.rotation = td->rotation;
        c.style = td->style;
        c.has_title = td->has_title;
        c.has_header = td->has_header;
        c.props = td->props;
        c.link = td->link;
        return c;
    }
    case EntityKind::Viewport: {
        const ViewportData* v = store.viewport(h);
        return AddViewportCommand{v->center, v->width,  v->height, v->view_center, v->scale,
                                  v->on,     0,         v->props,  v->frozen_layers, v->locked, v->shape};
    }
    case EntityKind::Image: {
        const ImageData* im = store.image(h);
        AddImageCommand c{im->def,      im->pos,     im->width,   im->height,
                          im->rotation, im->clipped, im->clip_u0, im->clip_v0,
                          im->clip_u1,  im->clip_v1, 0,           im->props,
                          {}};
        const std::span<const Vec2> poly = store.image_clip_polygon(*im);
        c.clip_polygon.assign(poly.begin(), poly.end());
        return c;
    }
    case EntityKind::Point:
        return AddPointCommand{store.point(h)->p, 0, store.point(h)->props};
    case EntityKind::Xline: {
        const XlineData* x = store.xline(h);
        return AddXlineCommand{x->base, x->dir, x->ray, 0, x->props};
    }
    case EntityKind::MLine: {
        const MLineData* m = store.mline(h);
        AddMLineCommand c;
        c.points = m->vertices;
        c.closed = m->closed;
        c.style = m->style;
        c.scale = m->scale;
        c.justification = m->justification;
        c.props = m->props;
        c.breaks = m->breaks;
        c.no_start_caps = m->no_start_caps;
        c.no_end_caps = m->no_end_caps;
        return c;
    }
    case EntityKind::Ellipse: {
        const EllipseData* e = store.ellipse(h);
        return AddEllipseCommand{e->center, e->major, e->ratio, e->start, e->end, 0, e->props};
    }
    case EntityKind::Spline: {
        const SplineData* sp = store.spline(h);
        const std::span<const Vec2> cp = store.control_points_of(*sp);
        const std::span<const double> k = store.knots_of(*sp);
        const SplineFit* fit = store.fit_of(*sp);
        return AddSplineCommand{std::vector<Vec2>(cp.begin(), cp.end()), sp->degree, 0, sp->props,
                                std::vector<double>(k.begin(), k.end()), fit != nullptr ? *fit : SplineFit{}};
    }
    }
    return AddLineCommand{};
}

static EntityHandle add_command_props(GeometryStore& store, const Command& cmd, EntityProps fallback) {
    EntityHandle handle;
    const auto props_of = [&](const std::optional<ObjectProps>& p) { return p ? static_cast<const EntityProps&>(*p) : fallback; };
    std::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, AddPointCommand>) {
                handle = store.add_point(c.p, props_of(c.props));
            } else if constexpr (std::is_same_v<T, AddXlineCommand>) {
                handle = store.add_xline(c.base, c.dir, c.ray, props_of(c.props));
            } else if constexpr (std::is_same_v<T, AddMLineCommand>) {
                MLineData m;
                m.vertices = c.points;
                m.closed = c.closed;
                m.style = c.style;
                m.scale = c.scale;
                m.justification = c.justification;
                m.props = props_of(c.props);
                m.breaks = c.breaks;
                m.no_start_caps = c.no_start_caps;
                m.no_end_caps = c.no_end_caps;
                handle = store.add_mline(std::move(m));
            } else if constexpr (std::is_same_v<T, AddEllipseCommand>) {
                handle = store.add_ellipse(c.center, c.major, c.ratio, c.start, c.end,
                                           props_of(c.props));
            } else if constexpr (std::is_same_v<T, AddSplineCommand>) {
                handle = store.add_spline(c.control_points, c.degree, props_of(c.props), c.knots);
                if (!c.fit.empty()) {
                    store.set_spline_fit(handle, c.fit);
                }
            } else if constexpr (std::is_same_v<T, AddLineCommand>) {
                handle = store.add_line(c.a, c.b, props_of(c.props));
                store.set_celtscale(handle, c.celtscale);
            } else if constexpr (std::is_same_v<T, AddPolylineCommand>) {
                // An edit may have changed the vertex count: the widths follow (a uniform
                // width spreads over the new vertices; a taper that no longer fits goes).
                std::vector<double> widths = c.widths;
                pline::fit_widths(widths, c.points.size());
                handle = store.add_polyline(c.points, c.bulges, c.closed, props_of(c.props), widths,
                                            c.elevation, c.thickness);
                store.set_celtscale(handle, c.celtscale);
                store.set_polyline_ltype_gen(handle, c.ltype_gen);
                store.set_polyline_fit(handle, c.fit, c.frame);
                store.set_polyline_tangents(handle, c.tangents);
            } else if constexpr (std::is_same_v<T, AddCircleCommand>) {
                handle = store.add_circle(c.center, c.radius, props_of(c.props));
                store.set_celtscale(handle, c.celtscale);
            } else if constexpr (std::is_same_v<T, AddArcCommand>) {
                handle =
                    store.add_arc(c.center, c.radius, c.start_angle, c.end_angle, props_of(c.props));
                store.set_celtscale(handle, c.celtscale);
            } else if constexpr (std::is_same_v<T, AddTextCommand>) {
                {

                    // STYLE: resolve the style name; its font applies when the command has none.

                    std::uint16_t style = 0;

                    std::string font = c.font;

                    if (!c.style.empty()) {

                        const std::uint16_t si = store.text_style_index(c.style);

                        if (si != 0xFFFF) {

                            style = si;

                            if (font.empty()) {

                                font = store.text_styles()[si].font;

                            }

                        }

                    }

                    handle = store.add_text(c.pos, c.height, c.rotation, c.justify, c.content,

                                            props_of(c.props), store.add_font(font), style);
                    store.set_text_placement(handle, c.align, c.width_factor, c.gen);

                }
            } else if constexpr (std::is_same_v<T, AddAttDefCommand>) {
                std::uint16_t style = 0;
                std::string font = c.text.font;
                if (!c.text.style.empty()) {
                    const std::uint16_t si = store.text_style_index(c.text.style);
                    if (si != 0xFFFF) {
                        style = si;
                        if (font.empty()) {
                            font = store.text_styles()[si].font;
                        }
                    }
                }
                handle = store.add_attdef(c.text.pos, c.text.height, c.text.rotation, c.text.justify,
                                          c.text.content, c.prompt, c.def, c.flags,
                                          props_of(c.text.props), store.add_font(font), style);
                store.set_text_placement(handle, c.text.align, c.text.width_factor, c.text.gen);
            } else if constexpr (std::is_same_v<T, AddDimensionCommand>) {
                handle = store.add_dimension(static_cast<DimType>(c.type), c.a, c.b, c.line_pt,
                                             c.style, props_of(c.props), c.overrides, c.prefix,
                                             c.suffix, c.tol, c.text_override, c.text_offset);
                store.set_dim_aux(handle, c.aux);
                store.set_dim_text(handle, c.text_angle, c.arc_leader);
                store.set_dim_oblique(handle, c.oblique);
                store.set_dim_jog(handle, c.jog);
                if (c.inspect != 0) {
                    store.set_dim_inspect(handle, c.inspect, c.inspect_label, c.inspect_rate);
                }
                if (!c.breaks.empty()) {
                    store.set_dim_breaks(handle, c.breaks);
                }
                if (c.unassoc) {
                    store.set_dim_unassoc(handle, true);
                }
                if (c.flip != 0) {
                    store.set_dim_flip(handle, c.flip);
                }
                if (c.origin != Vec2{}) {
                    store.set_dim_origin(handle, c.origin);
                }
            } else if constexpr (std::is_same_v<T, AddLeaderCommand>) {
                handle = store.add_leader(c.tip, c.knee, c.text_height, c.style, c.content,
                                          props_of(c.props), store.add_font(c.font), c.overrides);
            } else if constexpr (std::is_same_v<T, AddMTextCommand>) {
                MTextBlock b = c.block;
                b.font = store.add_font(c.font);
                handle = store.add_mtext(b, c.content, props_of(c.props));
            } else if constexpr (std::is_same_v<T, AddMLeaderCommand>) {
                MTextBlock b = c.block;
                b.font = store.add_font(c.font); // label font travels as a name (like MTEXT)
                handle = store.add_mleader(c.vertices, c.style, b, c.content, props_of(c.props),
                                           c.overrides);
                if (c.leader_flags != 0) {
                    store.set_mleader_flags(handle, c.leader_flags);
                }
                if (!c.extra_tips.empty()) {
                    store.set_mleader_extra(handle, c.extra_tips);
                }
                if (c.mlstyle != 0) {
                    store.set_mleader_mlstyle(handle, c.mlstyle);
                }
                if (c.content_type != 0) {
                    store.set_mleader_content(handle, c.content_type, c.block_index, c.collect);
                }
            } else if constexpr (std::is_same_v<T, AddInsertCommand>) {
                handle = store.add_insert(c.block, c.pos, c.scale_x, c.scale_y, c.rotation,
                                          props_of(c.props), c.attribs, c.clip);
            } else if constexpr (std::is_same_v<T, AddHatchCommand>) {
                handle = store.add_hatch(c.loops, c.pattern_name, c.pattern_scale, c.pattern_angle,
                                         c.pattern_origin, props_of(c.props), c.color2);
                if (c.unassoc) {
                    store.set_hatch_unassoc(handle, true);
                }
                if (c.iso) {
                    store.set_hatch_iso(handle, true);
                }
            } else if constexpr (std::is_same_v<T, AddFcfCommand>) {
                handle = store.add_fcf(c.cells, c.pos, c.rotation, c.style, props_of(c.props),
                                       c.overrides);
            } else if constexpr (std::is_same_v<T, AddDatumCommand>) {
                handle = store.add_datum(c.letter, c.tip, c.pos, c.rotation, c.style,
                                         props_of(c.props), c.overrides);
            } else if constexpr (std::is_same_v<T, AddTableCommand>) {
                // The command carries cell TEXT; add_table takes cells whose text is
                // already pooled, so intern each string first -- the same shape every
                // other pooled-string command uses.
                std::vector<TableCell> cells = c.cells;
                for (std::size_t i = 0; i < cells.size() && i < c.texts.size(); ++i) {
                    cells[i].str_offset = store.intern_string(c.texts[i]);
                    cells[i].str_len = static_cast<std::uint32_t>(c.texts[i].size());
                }
                handle = store.add_table(c.rows, c.cols, cells, c.col_widths, c.row_heights,
                                         c.pos, c.rotation, c.style, c.has_title, c.has_header,
                                         props_of(c.props), c.link);
            } else if constexpr (std::is_same_v<T, AddViewportCommand>) {
                handle = store.add_viewport(c.center, c.width, c.height, c.view_center, c.scale, c.on,
                                            props_of(c.props), c.frozen_layers, c.locked, c.shape);
            } else if constexpr (std::is_same_v<T, AddImageCommand>) {
                handle = store.add_image(c.def, c.pos, c.width, c.height, c.rotation,
                                         props_of(c.props));
                if (ImageData* d = store.mutable_image(handle)) {
                    d->clipped = c.clipped;
                    d->clip_u0 = c.clip_u0;
                    d->clip_v0 = c.clip_v0;
                    d->clip_u1 = c.clip_u1;
                    d->clip_v1 = c.clip_v1;
                }
                if (!c.clip_polygon.empty()) {
                    store.set_image_clip_polygon(handle, c.clip_polygon);
                }
            }
        },
        cmd);
    return handle;
}

namespace {
void push(std::vector<Grip>& out, Vec2 p, GripKind k, std::uint32_t i) {
    out.push_back(Grip{p, k, i});
}
} // namespace

void grips_of(const GeometryStore& store, EntityHandle h, std::vector<Grip>& out) {
    switch (h.kind) {
    case EntityKind::Ellipse: {
        // Full ellipse: centre (move) + the four axis endpoints (major ends set the major
        // radius and rotation, minor ends set the ratio). Elliptical arc: centre, the two
        // ends (re-parameterise) and the midpoint (scales the ellipse through it) -- the
        // AutoCAD grip set.
        const EllipseData* e = store.ellipse(h);
        push(out, e->center, GripKind::Move, 0);
        if (ellipse::is_full(*e)) {
            push(out, ellipse::point_at(*e, 0.0), GripKind::Radius, 1);
            push(out, ellipse::point_at(*e, kPi), GripKind::Radius, 2);
            push(out, ellipse::point_at(*e, kHalfPi), GripKind::Radius, 3);
            push(out, ellipse::point_at(*e, kPi + kHalfPi), GripKind::Radius, 4);
        } else {
            const double sw = ellipse::sweep_of(*e);
            push(out, ellipse::point_at(*e, e->start), GripKind::Endpoint, 1);
            push(out, ellipse::point_at(*e, e->start + sw), GripKind::Endpoint, 2);
            push(out, ellipse::point_at(*e, e->start + sw * 0.5), GripKind::Radius, 3);
        }
        break;
    }
    case EntityKind::Xline: {
        // One grip at the root (base point): it moves the whole construction line. The
        // line is infinite, so there is no endpoint to grip; re-aiming is ROTATE's job.
        push(out, store.xline(h)->base, GripKind::Move, 0);
        break;
    }
    case EntityKind::MLine: {
        // A grip on each vertex of the path, as AutoCAD has them: dragged, the vertex moves.
        const MLineData* m = store.mline(h);
        for (std::uint32_t i = 0; i < m->vertices.size(); ++i) {
            push(out, m->vertices[i], GripKind::Vertex, i);
        }
        break;
    }
    case EntityKind::Line: {
        const LineData* l = store.line(h);
        push(out, l->a, GripKind::Endpoint, 0);
        push(out, l->b, GripKind::Endpoint, 1);
        push(out, (l->a + l->b) * 0.5, GripKind::Move, 2); // midpoint moves the line
        break;
    }
    case EntityKind::Circle: {
        const CircleData* c = store.circle(h);
        push(out, c->center, GripKind::Move, 0);
        const double r = c->radius;
        push(out, {c->center.x + r, c->center.y}, GripKind::Radius, 1); // E
        push(out, {c->center.x, c->center.y + r}, GripKind::Radius, 2); // N
        push(out, {c->center.x - r, c->center.y}, GripKind::Radius, 3); // W
        push(out, {c->center.x, c->center.y - r}, GripKind::Radius, 4); // S
        break;
    }
    case EntityKind::Arc: {
        const ArcData* a = store.arc(h);
        push(out, a->center, GripKind::Move, 0);
        push(out, {a->center.x + a->radius * std::cos(a->start_angle),
                   a->center.y + a->radius * std::sin(a->start_angle)},
             GripKind::Endpoint, 1);
        push(out, {a->center.x + a->radius * std::cos(a->end_angle),
                   a->center.y + a->radius * std::sin(a->end_angle)},
             GripKind::Endpoint, 2);
        double sweep = a->end_angle - a->start_angle;
        while (sweep < 0.0) {
            sweep += kTwoPi;
        }
        if (sweep <= 0.0) {
            sweep = kTwoPi;
        }
        const double mid = a->start_angle + sweep * 0.5;
        push(out, {a->center.x + a->radius * std::cos(mid), a->center.y + a->radius * std::sin(mid)},
             GripKind::Radius, 3);
        break;
    }
    case EntityKind::Polyline: {
        const PolylineData* p = store.polyline(h);
        // A fitted polyline (PEDIT Fit / Spline): a grip on each vertex placed, its frame, as
        // AutoCAD shows them; dragged, the curve is fitted again.
        if (const auto frame = store.frame_of(*p); !frame.empty()) {
            for (std::uint32_t i = 0; i < frame.size(); ++i) {
                push(out, frame[i], GripKind::Vertex, i);
            }
            break;
        }
        const auto verts = store.vertices_of(*p);
        const auto bulges = store.bulges_of(*p);
        for (std::uint32_t i = 0; i < verts.size(); ++i) {
            push(out, verts[i], GripKind::Vertex, i);
        }
        // AutoCAD's segment midpoint grips: on the arc itself for an arc segment.
        const std::uint32_t n = static_cast<std::uint32_t>(verts.size());
        const std::uint32_t nseg = n < 2 ? 0 : (p->closed ? n : n - 1);
        for (std::uint32_t s = 0; s < nseg; ++s) {
            const Vec2 a = verts[s];
            const Vec2 b = verts[(s + 1) % n];
            const double bulge = s < bulges.size() ? bulges[s] : 0.0;
            Vec2 mid{(a.x + b.x) * 0.5, (a.y + b.y) * 0.5};
            if (bulge != 0.0) {
                // Sagitta = bulge * half-chord, to the right of the chord for a positive
                // (counter-clockwise) bulge.
                const Vec2 d = b - a;
                const double len = length(d);
                if (len > 1e-12) {
                    const Vec2 right{d.y / len, -d.x / len};
                    mid = mid + right * (bulge * len * 0.5);
                }
            }
            push(out, mid, GripKind::Segment, kSegmentGripBase + s);
        }
        break;
    }
    case EntityKind::Text: {
        const TextData* t = store.text(h);
        push(out, t->pos, GripKind::Move, 0);
        if (text::two_point(t->justify)) {
            push(out, t->align, GripKind::Endpoint, 1); // the other end of the baseline
        }
        break;
    }
    case EntityKind::AttDef: {
        const TextData& t = store.attdef(h)->text;
        push(out, t.pos, GripKind::Move, 0);
        if (text::two_point(t.justify)) {
            push(out, t.align, GripKind::Endpoint, 1);
        }
        break;
    }
    case EntityKind::Dimension: {
        const DimData* d = store.dimension(h);
        const DimStyle* s = store.dimstyle(d->style);
        const DimGeometry g =
            compute_dim_geometry(*d, s != nullptr ? *s : DimStyle{}, Rgb{}, store.dim_text_parts(*d));
        const auto t = d->type;
        if (t == DimType::Radius || t == DimType::Diameter || t == DimType::Jogged ||
            t == DimType::ArcLength) {
            push(out, d->a, GripKind::Move, 0);    // centre -> moves the dim
            push(out, d->b, GripKind::DimDef, 1);  // edge / arc start -> re-measures
            push(out, d->line_pt, GripKind::DimLine, 2); // placement / centre override
        } else if (t == DimType::Ordinate) {
            push(out, d->a, GripKind::DimDef, 0);  // the feature (re-measures)
            push(out, d->b, GripKind::DimLine, 1); // the leader endpoint
        } else if (t == DimType::Angular) {
            push(out, d->a, GripKind::DimDef, 0);  // vertex
            push(out, d->b, GripKind::DimDef, 1);  // ray 1
            push(out, d->line_pt, GripKind::DimDef, 2); // ray 2
            if (d->aux > 0.0) { // the arc, at its middle: drags its radius
                const double am = std::atan2(d->b.y - d->a.y, d->b.x - d->a.x) + ccw_sweep(d->b - d->a, d->line_pt - d->a) * 0.5;
                push(out, d->a + Vec2{std::cos(am), std::sin(am)} * d->aux, GripKind::DimLine, 3);
            }
        } else { // Linear / Aligned
            // Full grip set: both extension-line origins (def points, re-measure),
            // both dim-line ends (feet), and the offset midpoint. Indices >= 2 all
            // slide the dim line to the cursor (edit_for_grip_drag maps them to
            // line_pt), so the dimension is grabbable anywhere and freely placeable.
            push(out, d->a, GripKind::DimDef, 0); // ext-line origin a
            push(out, d->b, GripKind::DimDef, 1); // ext-line origin b
            if (g.dim_lines.size() >= 2) {
                push(out, g.dim_lines[0], GripKind::DimLine, 2); // dim-line foot a
                push(out, g.dim_lines[1], GripKind::DimLine, 3); // dim-line foot b
                push(out, (g.dim_lines[0] + g.dim_lines[1]) * 0.5, GripKind::DimLine,
                     4); // offset / placement
            } else {
                push(out, d->line_pt, GripKind::DimLine, 2);
            }
        }
        // The TEXT grip (issue #21), on every dimension type. Its index is a sentinel
        // outside the contiguous range above, so the per-type grip sets can grow without
        // ever colliding with it. Sits at the label's baseline-left corner, i.e. on the
        // text the user is reaching for.
        {
            Vec2 q[4];
            if (dim_label_quad(g, /*second=*/false, q)) {
                push(out, (q[0] + q[2]) * 0.5, GripKind::Move, DimData::kTextGripIndex);
            }
        }
        break;
    }
    case EntityKind::Leader: {
        const LeaderData* l = store.leader(h);
        push(out, l->tip, GripKind::Endpoint, 0);
        push(out, l->knee, GripKind::Move, 1);
        break;
    }
    case EntityKind::MText: {
        const MTextData* m = store.mtext(h);
        push(out, m->text.pos, GripKind::Move, 0); // insertion / attachment
        const Vec2 xdir{std::cos(m->text.rotation), std::sin(m->text.rotation)};
        if (m->text.width > 0.0) {
            push(out, m->text.pos + xdir * m->text.width, GripKind::DimLine, 1); // width grip
        } else {
            const text::MTextLayout lay = text::layout_mtext(
                m->text, store.string_of(m->text), store.font_engine(),
                store.font_name(m->text.font));
            push(out, {lay.max.x, (lay.min.y + lay.max.y) * 0.5}, GripKind::DimLine, 1);
        }
        break;
    }
    case EntityKind::MLeader: {
        const MLeaderData* m = store.mleader(h);
        const auto v = store.vertices_of(*m);
        for (std::uint32_t i = 0; i < v.size(); ++i) {
            push(out, v[i], i == 0 ? GripKind::Endpoint : GripKind::Vertex, i);
        }
        push(out, m->text.pos, GripKind::Move, static_cast<std::uint32_t>(v.size())); // text
        std::uint32_t k = static_cast<std::uint32_t>(v.size()) + 1; // the added leaders' arrowheads
        for (const Vec2& tip : store.extra_tips_of(*m)) {
            push(out, tip, GripKind::Endpoint, k++);
        }
        break;
    }
    case EntityKind::Insert: {
        const InsertData* in = store.insert(h);
        push(out, in->pos, GripKind::Move, 0); // insertion point moves the instance
        // A dynamic block's parameters: grip i + 1 is parameter i's.
        if (const BlockDef* def = store.block(store.dynamic_source(in->block)); def != nullptr && !def->dynamic.empty()) {
            const auto placed = placed_parameters(def->dynamic, store.dynamic_values_of(in->block));
            for (std::size_t i = 0; i < placed.size(); ++i) {
                if (placed[i].no_grip) {
                    continue;
                }
                const BlockParameter::Kind kind = def->dynamic.parameters[i].kind;
                push(out, store.out_of_block(*in, placed[i].grip),
                     kind == BlockParameter::Kind::Flip         ? GripKind::Flip
                     : kind == BlockParameter::Kind::Visibility ? GripKind::Visibility
                                                                : GripKind::Parameter,
                     static_cast<std::uint32_t>(i + 1));
            }
        }
        break;
    }
    case EntityKind::Viewport: {
        // Centre moves; a corner resizes against the opposite corner.
        const ViewportData* v = store.viewport(h);
        const double hw = v->width * 0.5;
        const double hh = v->height * 0.5;
        push(out, v->center, GripKind::Move, 0);
        if (!v->shape.empty()) { // a grip on each corner of its boundary
            for (std::size_t i = 0; i < v->shape.points.size(); ++i) {
                push(out, v->center + v->shape.points[i], GripKind::Vertex, static_cast<std::uint32_t>(i + 1));
            }
            break;
        }
        push(out, {v->center.x - hw, v->center.y - hh}, GripKind::Vertex, 1);
        push(out, {v->center.x + hw, v->center.y - hh}, GripKind::Vertex, 2);
        push(out, {v->center.x + hw, v->center.y + hh}, GripKind::Vertex, 3);
        push(out, {v->center.x - hw, v->center.y + hh}, GripKind::Vertex, 4);
        break;
    }
    case EntityKind::Image: {
        // A grip on each corner, as AutoCAD has them: dragged, the image scales about the
        // opposite corner and keeps its proportions. The placement stays the parameters, so
        // the quad stays derived rather than becoming a stored polygon.
        const ImageData* im = store.image(h);
        const ImageQuad q = resolve_image_quad(*im);
        for (std::uint32_t k = 0; k < 4; ++k) {
            push(out, q[k], GripKind::Vertex, k);
        }
        break;
    }
    case EntityKind::Table: {
        // Insertion point (top-left) moves the table; a grip on each interior column
        // boundary resizes that column, and one on each interior row boundary resizes
        // that row. Both axes are stored per-table (col_widths / row_heights) and both
        // are what compute_table_geometry lays the grid out from, so both are draggable.
        const TableData* td = store.table(h);
        push(out, td->pos, GripKind::Move, 0);
        const std::span<const double> cw = store.table_col_widths(*td);
        // Rows as drawn: grown to fit their text (#162).
        const TableStyle* st = store.table_style(td->style);
        const std::vector<double> rh = table_fitted_row_heights(
            *td, store.table_cell_views(*td), store.table_row_heights(*td), st != nullptr ? *st : TableStyle{});
        const double cs = std::cos(td->rotation);
        const double sn = std::sin(td->rotation);
        double x = 0.0;
        for (std::size_t i = 0; i + 1 < cw.size(); ++i) {
            x += cw[i];
            push(out, Vec2{td->pos.x + x * cs, td->pos.y + x * sn}, GripKind::Vertex,
                 static_cast<std::uint32_t>(i + 1));
        }
        // Row boundaries sit on the table's LEFT edge. Local y runs DOWN from the
        // insertion point, which is the -cs/+sn diagonal in world space.
        double y = 0.0;
        for (std::size_t j = 0; j + 1 < rh.size(); ++j) {
            y += rh[j];
            push(out, Vec2{td->pos.x + y * sn, td->pos.y - y * cs}, GripKind::Vertex,
                 kTableRowGripBase + static_cast<std::uint32_t>(j));
        }
        break;
    }
    case EntityKind::Fcf: {
        // One grip: the insertion point moves the whole frame. The frame's SIZE is
        // derived from the text height, so there is nothing else to drag -- resizing it
        // would mean overriding the text height, which is the PR's job.
        push(out, store.fcf(h)->pos, GripKind::Move, 0);
        break;
    }
    case EntityKind::Datum: {
        const DatumData* d = store.datum(h);
        push(out, d->pos, GripKind::Move, 0); // the box
        push(out, d->tip, GripKind::Endpoint, 1); // the triangle on the feature
        break;
    }
    case EntityKind::Hatch: {
        // A grip at every boundary-loop vertex (flat index across all loops, in order),
        // so the user can drag the boundary to reshape the hatch.
        const HatchData* hd = store.hatch(h);
        std::uint32_t idx = 0;
        for (const std::vector<Vec2>& loop : store.hatch_loops(*hd)) {
            for (const Vec2& v : loop) {
                push(out, v, GripKind::Vertex, idx++);
            }
        }
        break;
    }
    case EntityKind::Point:
        break; // a point has no grips (as before)
    case EntityKind::Spline: {
        // A grip on every control point (the AutoCAD CV grips); dragging reshapes. A spline by
        // fit points has its grips on them, as AutoCAD shows a fitted spline.
        const SplineData* sp = store.spline(h);
        std::uint32_t idx = 0;
        if (const SplineFit* fit = store.fit_of(*sp)) {
            for (const Vec2& p : fit->points) {
                push(out, p, GripKind::Vertex, idx++);
            }
            break;
        }
        for (const Vec2& p : store.control_points_of(*sp)) {
            push(out, p, GripKind::Vertex, idx++);
        }
        break;
    }
    }
}

Command edit_for_grip_drag(const GeometryStore& store, EntityHandle h, std::uint32_t grip_index,
                           Vec2 newpos, int text_move, int variant) {
    Command c = capture_entity(store, h);
    if (auto* tb = std::get_if<AddTableCommand>(&c); tb != nullptr && h.kind == EntityKind::Table) {
        // A row grip sits where the row is drawn, which may be taller than stored when its
        // text grew it (#162): measure the drag from the drawn rows.
        const TableData* td = store.table(h);
        const TableStyle* st = store.table_style(td->style);
        tb->row_heights = table_fitted_row_heights(*td, store.table_cell_views(*td), tb->row_heights,
                                                   st != nullptr ? *st : TableStyle{});
    }
    if (auto* pl = std::get_if<AddPolylineCommand>(&c); pl != nullptr && pl->fit != 0 && !pl->frame.empty()) {
        // A frame vertex moves and the curve is fitted again, in as many pieces as before.
        if (grip_index < pl->frame.size()) {
            const int segs = polyline_ops::fit_segments(pl->points.size(), pl->frame.size(), pl->closed);
            pl->frame[grip_index] = newpos;
            polyline_ops::refit(pl->fit, pl->frame, pl->closed, pl->tangents, segs, pl->points, pl->bulges, pl->widths);
        }
        return c;
    }
    if (auto* ln = std::get_if<AddLineCommand>(&c); ln != nullptr && variant == 1 && grip_index <= 1) {
        // Lengthen: the end slides along the line (never past the other end).
        const Vec2 fixed = grip_index == 0 ? ln->b : ln->a;
        const Vec2 moving = grip_index == 0 ? ln->a : ln->b;
        const double len = distance(fixed, moving);
        if (len > 1e-12) {
            const Vec2 dir = (moving - fixed) / len;
            const Vec2 to = fixed + dir * std::max(dot(newpos - fixed, dir), len * 1e-6);
            (grip_index == 0 ? ln->a : ln->b) = to;
        }
        return c;
    }
    if (auto* arc = std::get_if<AddArcCommand>(&c); arc != nullptr && variant != 0) {
        const Vec2 v = newpos - arc->center;
        if (length_squared(v) <= 1e-24) {
            return c;
        }
        if (variant == 1 && (grip_index == 1 || grip_index == 2)) {
            // Lengthen: the end goes round the arc's circle to the cursor's angle.
            (grip_index == 1 ? arc->start_angle : arc->end_angle) = std::atan2(v.y, v.x);
        } else if (variant == 2 && grip_index == 3) {
            arc->radius = length(v); // Radius: the centre and the angles stay
        }
        return c;
    }
    if (auto* dc = std::get_if<AddDimensionCommand>(&c);
        dc != nullptr && text_move >= 0 && text_move <= 2 && grip_index == DimData::kTextGripIndex) {
        dc->overrides.text_move = static_cast<std::uint8_t>(text_move);
        dc->overrides.set(DimOverrides::kTextMove, true);
    }
    std::visit(
        [&](auto& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, AddXlineCommand>) {
                x.base = newpos; // the root grip moves the whole construction line
            } else if constexpr (std::is_same_v<T, AddMLineCommand>) {
                if (grip_index < x.points.size()) {
                    x.points[grip_index] = newpos;
                }
            } else if constexpr (std::is_same_v<T, AddSplineCommand>) {
                if (!x.fit.empty()) {
                    // A fit point moved: the spline fitted to them again.
                    if (grip_index < x.fit.points.size()) {
                        x.fit.points[grip_index] = newpos;
                        x.control_points = spline::fit_spline(x.fit.points, static_cast<int>(x.degree),
                                                              static_cast<spline::FitParam>(x.fit.knots), x.fit.tolerance,
                                                              x.fit.closed, x.fit.start_tangent, x.fit.end_tangent);
                        x.knots.clear();
                    }
                } else if (grip_index < x.control_points.size()) {
                    x.control_points[grip_index] = newpos;
                }
            } else if constexpr (std::is_same_v<T, AddEllipseCommand>) {
                const EllipseData e{x.center, x.major, x.ratio, x.start, x.end, {}};
                if (grip_index == 0) {
                    x.center = newpos;
                } else if (ellipse::is_full(e)) {
                    const Vec2 v = newpos - x.center;
                    if (grip_index == 1 || grip_index == 2) {
                        // Major end: new major radius AND rotation; the minor radius is
                        // kept, so the ratio is re-derived (clamped: minor <= major).
                        const double minor_r = length(x.major) * x.ratio;
                        const double ml = length(v);
                        if (ml > 1e-9) {
                            x.major = grip_index == 1 ? v : Vec2{-v.x, -v.y};
                            x.ratio = std::clamp(minor_r / ml, 1e-6, 1.0);
                        }
                    } else {
                        const double ml = length(x.major);
                        if (ml > 1e-9) {
                            x.ratio = std::clamp(length(v) / ml, 1e-6, 1.0);
                        }
                    }
                } else if (grip_index == 1) {
                    x.start = ellipse::param_of(e, newpos);
                } else if (grip_index == 2) {
                    x.end = ellipse::param_of(e, newpos);
                } else {
                    // Midpoint: scale the ellipse about its centre so the arc passes
                    // through the new point (ratio and rotation unchanged).
                    const Vec2 mid = ellipse::point_at(e, e.start + ellipse::sweep_of(e) * 0.5);
                    const double d0 = length(mid - x.center);
                    if (d0 > 1e-9) {
                        x.major = x.major * (length(newpos - x.center) / d0);
                    }
                }
            } else if constexpr (std::is_same_v<T, AddLineCommand>) {
                if (grip_index == 0) {
                    x.a = newpos;
                } else if (grip_index == 1) {
                    x.b = newpos;
                } else { // midpoint -> translate the whole line
                    const Vec2 d = newpos - (x.a + x.b) * 0.5;
                    x.a = x.a + d;
                    x.b = x.b + d;
                }
            } else if constexpr (std::is_same_v<T, AddCircleCommand>) {
                if (grip_index == 0) {
                    x.center = newpos; // move
                } else {
                    x.radius = distance(x.center, newpos); // quadrant -> radius
                }
            } else if constexpr (std::is_same_v<T, AddArcCommand>) {
                if (grip_index == 0) {
                    x.center = newpos;
                } else if (grip_index == 1) {
                    x.start_angle = std::atan2(newpos.y - x.center.y, newpos.x - x.center.x);
                } else if (grip_index == 2) {
                    x.end_angle = std::atan2(newpos.y - x.center.y, newpos.x - x.center.x);
                } else {
                    x.radius = distance(x.center, newpos); // mid -> radius
                }
            } else if constexpr (std::is_same_v<T, AddPolylineCommand>) {
                if (grip_index >= kSegmentGripBase) {
                    // A segment grip: a straight segment moves parallel to itself (both
                    // ends by the drag); an arc segment is reshaped to pass through the
                    // dragged point (its bulge follows), as in AutoCAD.
                    const std::size_t n = x.points.size();
                    const std::size_t seg = grip_index - kSegmentGripBase;
                    const std::size_t nseg = n < 2 ? 0 : (x.closed ? n : n - 1);
                    if (seg < nseg) {
                        const std::size_t j = (seg + 1) % n;
                        const double bulge = seg < x.bulges.size() ? x.bulges[seg] : 0.0;
                        const Vec2 a = x.points[seg];
                        const Vec2 b = x.points[j];
                        if (bulge == 0.0) {
                            const Vec2 mid{(a.x + b.x) * 0.5, (a.y + b.y) * 0.5};
                            const Vec2 d = newpos - mid;
                            x.points[seg] = a + d;
                            x.points[j] = b + d;
                        } else {
                            x.bulges[seg] = bulge_through(a, newpos, b);
                        }
                    }
                } else if (grip_index < x.points.size()) {
                    x.points[grip_index] = newpos;
                }
            } else if constexpr (std::is_same_v<T, AddAttDefCommand>) {
                // Grip 0 carries the text (both ends of an aligned one); grip 1 is the
                // second end alone.
                if (grip_index == 1) {
                    x.text.align = newpos;
                } else {
                    x.text.align = x.text.align + (newpos - x.text.pos);
                    x.text.pos = newpos;
                }
            } else if constexpr (std::is_same_v<T, AddTextCommand>) {
                if (grip_index == 1) {
                    x.align = newpos;
                } else {
                    x.align = x.align + (newpos - x.pos);
                    x.pos = newpos;
                }
            } else if constexpr (std::is_same_v<T, AddDimensionCommand>) {
                const auto t = static_cast<DimType>(x.type);
                const std::uint8_t move = apply_dim_overrides(x.dim_style, x.overrides).text_move;
                if ((t == DimType::Radius || t == DimType::Diameter) && move == 0 &&
                    (grip_index == DimData::kTextGripIndex || grip_index == 2)) {
                    // The text goes where it is dragged and the leader swings round to it:
                    // the arrow's point on the circle follows the drag's direction.
                    const double r = distance(x.a, x.b);
                    const Vec2 v = newpos - x.a;
                    if (length_squared(v) > 1e-18) {
                        x.b = x.a + normalized(v) * r;
                    }
                    x.line_pt = newpos;
                    x.text_offset = {};
                    return;
                }
                if (grip_index == DimData::kTextGripIndex && move == 0 &&
                    (t == DimType::Linear || t == DimType::Aligned || (t == DimType::Angular && x.aux > 0.0))) {
                    // DIMTMOVE 0: the dimension line moves with the text. Its offset from
                    // what it measures follows the drag across; along it, the text slides
                    // (between the extension lines or out beside them).
                    DimData probe;
                    probe.type = t;
                    probe.a = x.a;
                    probe.b = x.b;
                    probe.line_pt = x.line_pt;
                    probe.overrides = x.overrides;
                    probe.tol = x.tol;
                    probe.aux = x.aux;
                    probe.text_angle = x.text_angle; // where the label really is ...
                    probe.oblique = x.oblique;
                    probe.jog = x.jog;
                    probe.inspect = x.inspect;
                    if (t == DimType::Angular) {
                        const double r = std::max(distance(x.a, newpos), 1e-9);
                        const double a0 = std::atan2(x.b.y - x.a.y, x.b.x - x.a.x);
                        const double mid = a0 + ccw_sweep(x.b - x.a, x.line_pt - x.a) * 0.5;
                        double da = std::atan2(newpos.y - x.a.y, newpos.x - x.a.x) - mid;
                        while (da > kPi) {
                            da -= kTwoPi;
                        }
                        while (da <= -kPi) {
                            da += kTwoPi;
                        }
                        x.aux = r;
                        x.text_offset = {da * r, 0.0};
                        return;
                    }
                    const DimGeometry base = compute_dim_geometry(
                        probe, x.dim_style, Rgb{},
                        {x.prefix, x.suffix, x.text_override, x.inspect_label, x.inspect_rate});
                    Vec2 q[4];
                    const Vec2 anchor = dim_label_quad(base, false, q) ? (q[0] + q[2]) * 0.5 : base.text_pos;
                    const Vec2 dir = dim_line_direction(probe);
                    const Vec2 across{-dir.y, dir.x};
                    const Vec2 delta = newpos - anchor;
                    x.line_pt = x.line_pt + across * dot(delta, across);
                    // ... and the offset in the layout frame (DimGeometry::layout_rotation).
                    const Vec2 ax{std::cos(base.layout_rotation), std::sin(base.layout_rotation)};
                    x.text_offset = {dot(delta, ax), 0.0};
                    return;
                }
                if (grip_index == DimData::kTextGripIndex) {
                    // Displacement is stored in the label's layout frame, so a rotated
                    // (e.g. vertical) dimension's label moves along its own line rather
                    // than in world x -- and so the offset survives the whole dimension
                    // being rotated later, or its text being turned by the Angle option.
                    DimData probe;
                    probe.type = t;
                    probe.a = x.a;
                    probe.b = x.b;
                    probe.line_pt = x.line_pt;
                    probe.overrides = x.overrides;
                    probe.tol = x.tol;
                    probe.aux = x.aux; // a linear one's angle, an angular one's radius ...
                    probe.text_angle = x.text_angle;
                    probe.oblique = x.oblique;
                    probe.jog = x.jog;
                    probe.inspect = x.inspect;
                    const DimGeometry base = compute_dim_geometry(
                        probe, x.dim_style, Rgb{},
                        {x.prefix, x.suffix, x.text_override, x.inspect_label, x.inspect_rate});
                    Vec2 q[4];
                    const Vec2 anchor = dim_label_quad(base, false, q) ? (q[0] + q[2]) * 0.5
                                                                      : base.text_pos;
                    const Vec2 delta = newpos - anchor;
                    const double cs = std::cos(base.layout_rotation);
                    const double sn = std::sin(base.layout_rotation);
                    x.text_offset = {delta.x * cs + delta.y * sn, -delta.x * sn + delta.y * cs};
                    return;
                }
                if ((t == DimType::Radius || t == DimType::Diameter || t == DimType::Jogged ||
                     t == DimType::ArcLength) &&
                    grip_index == 0) {
                    const Vec2 d = newpos - x.a; // centre grip -> move the whole dim
                    x.a = x.a + d;
                    x.b = x.b + d;
                    x.line_pt = x.line_pt + d;
                } else if (t == DimType::Angular && grip_index == 3) {
                    x.aux = std::max(distance(x.a, newpos), 1e-9); // the arc's radius
                } else if (grip_index == 0) {
                    x.a = newpos;
                } else if (grip_index == 1) {
                    x.b = newpos;
                } else {
                    x.line_pt = newpos; // dim-line offset / placement
                }
            } else if constexpr (std::is_same_v<T, AddTableCommand>) {
                // Both axes measure the drag in the TABLE's own frame, so a rotated
                // table resizes along its own axes rather than the world ones.
                const double cs = std::cos(x.rotation);
                const double sn = std::sin(x.rotation);
                const Vec2 d = newpos - x.pos;
                if (grip_index == 0) {
                    x.pos = newpos;
                } else if (grip_index >= kTableRowGripBase) {
                    // Row-boundary grip: local y runs DOWN from the insertion point.
                    const std::size_t j = grip_index - kTableRowGripBase;
                    if (j < x.row_heights.size()) {
                        const double down = d.x * sn - d.y * cs;
                        double before = 0.0;
                        for (std::size_t i = 0; i < j; ++i) {
                            before += x.row_heights[i];
                        }
                        const double hgt = down - before;
                        if (hgt > 1e-6) {
                            x.row_heights[j] = hgt;
                        }
                    }
                } else if (grip_index <= x.col_widths.size()) {
                    // Column-boundary grip: set that column's width from the drag.
                    const double along = d.x * cs + d.y * sn;
                    double before = 0.0;
                    for (std::size_t i = 0; i + 1 < grip_index; ++i) {
                        before += x.col_widths[i];
                    }
                    const double w = along - before;
                    if (w > 1e-6) {
                        x.col_widths[grip_index - 1] = w;
                    }
                }
            } else if constexpr (std::is_same_v<T, AddViewportCommand>) {
                if (grip_index == 0) {
                    x.center = newpos;
                } else if (!x.shape.empty()) {
                    if (grip_index <= x.shape.points.size()) {
                        std::vector<Vec2> points;
                        for (const Vec2& p : x.shape.points) {
                            points.push_back(x.center + p);
                        }
                        points[grip_index - 1] = newpos;
                        (void)viewport::set_boundary(x, points, x.shape.bulges);
                    }
                } else if (grip_index <= 4) {
                    // The dragged corner moves; the opposite one stays.
                    const double hw = x.width * 0.5;
                    const double hh = x.height * 0.5;
                    const double sx = (grip_index == 2 || grip_index == 3) ? 1.0 : -1.0;
                    const double sy = (grip_index >= 3) ? 1.0 : -1.0;
                    const Vec2 fixed{x.center.x - sx * hw, x.center.y - sy * hh};
                    const double w = std::abs(newpos.x - fixed.x);
                    const double hgt = std::abs(newpos.y - fixed.y);
                    if (w > 1e-6 && hgt > 1e-6) {
                        x.width = w;
                        x.height = hgt;
                        x.center = {(newpos.x + fixed.x) * 0.5, (newpos.y + fixed.y) * 0.5};
                    }
                }
            } else if constexpr (std::is_same_v<T, AddImageCommand>) {
                // A corner dragged: the image scaled about the opposite corner, its
                // proportions kept (AutoCAD's image grips) -- by how far along the diagonal
                // the corner went.
                ImageData im{};
                im.pos = x.pos;
                im.width = x.width;
                im.height = x.height;
                im.rotation = x.rotation;
                im.clipped = x.clipped;
                im.clip_u0 = x.clip_u0;
                im.clip_v0 = x.clip_v0;
                im.clip_u1 = x.clip_u1;
                im.clip_v1 = x.clip_v1;
                const ImageQuad q = resolve_image_quad(im);
                const std::size_t k = grip_index % 4;
                const Vec2 o = q[(k + 2) % 4];
                const Vec2 diag = q[k] - o;
                const double len2 = dot(diag, diag);
                const double s = len2 > 1e-18 ? dot(newpos - o, diag) / len2 : 1.0;
                if (s > 1e-9) {
                    x.pos = o + (x.pos - o) * s;
                    x.width *= s;
                    x.height *= s;
                }
            } else if constexpr (std::is_same_v<T, AddFcfCommand>) {
                x.pos = newpos; // one grip: move the frame
            } else if constexpr (std::is_same_v<T, AddDatumCommand>) {
                if (grip_index == 0) {
                    x.pos = newpos; // the box
                } else {
                    x.tip = newpos; // the triangle on the feature
                }
            } else if constexpr (std::is_same_v<T, AddLeaderCommand>) {
                if (grip_index == 0) {
                    x.tip = newpos;
                } else {
                    x.knee = newpos;
                }
            } else if constexpr (std::is_same_v<T, AddMTextCommand>) {
                if (grip_index == 0) {
                    x.block.pos = newpos; // move insertion
                } else {
                    // Width grip: re-wrap to the cursor along the text x-axis.
                    const Vec2 xdir{std::cos(x.block.rotation), std::sin(x.block.rotation)};
                    x.block.width = std::max(x.block.height, dot(newpos - x.block.pos, xdir));
                }
            } else if constexpr (std::is_same_v<T, AddMLeaderCommand>) {
                const std::uint32_t n = static_cast<std::uint32_t>(x.vertices.size());
                if (grip_index < n) {
                    const Vec2 d = newpos - x.vertices[grip_index];
                    x.vertices[grip_index] = newpos;
                    if (grip_index == n - 1) {
                        x.block.pos = x.block.pos + d; // landing drags the label with it
                    }
                } else if (grip_index > n && grip_index - n - 1 < x.extra_tips.size()) {
                    x.extra_tips[grip_index - n - 1] = newpos; // an added leader's arrowhead
                } else {
                    x.block.pos = newpos; // text grip
                }
            } else if constexpr (std::is_same_v<T, AddInsertCommand>) {
                if (grip_index == 0) { // a dynamic block's parameters are the engine's to set
                    x.pos = newpos;    // insertion-point grip moves the whole instance
                }
            } else if constexpr (std::is_same_v<T, AddHatchCommand>) {
                // The grip index is the flat vertex index across all boundary loops.
                std::uint32_t idx = 0;
                for (std::vector<Vec2>& loop : x.loops) {
                    for (Vec2& v : loop) {
                        if (idx == grip_index) {
                            v = newpos;
                        }
                        ++idx;
                    }
                }
            }
        },
        c);
    return c;
}

double bulge_through(Vec2 a, Vec2 p, Vec2 b) {
    const Vec2 chord = b - a;
    const double len = length(chord);
    if (len < 1e-12) {
        return 0.0;
    }
    // Signed distance of p from the chord: positive to the right of a->b (the side a
    // positive, counter-clockwise bulge bows towards).
    const Vec2 right{chord.y / len, -chord.x / len};
    const double d = dot(p - a, right);
    if (std::abs(d) < 1e-12) {
        return 0.0;
    }
    // Circle through a, p, b: its centre lies on the chord's perpendicular bisector at a
    // distance found from |c - p| = |c - a|.
    const Vec2 mid{(a.x + b.x) * 0.5, (a.y + b.y) * 0.5};
    const double h = len * 0.5;
    const double t = dot(p - mid, chord) / len; // p's offset along the chord
    // With the centre at mid - right * k:  (t)^2 + (d + k)^2 = h^2 + k^2  ->  k.
    const double k = (h * h - t * t - d * d) / (2.0 * d);
    const double r = std::sqrt(h * h + k * k);
    // Included angle of the arc through p: the arc's midpoint sagitta is r - |k| when p's
    // side is the "short" side (|k| measured towards p), else r + |k|.
    const double sagitta = (d * k < 0.0) ? r + std::abs(k) : r - std::abs(k);
    const double bulge = sagitta / h;
    return d > 0.0 ? bulge : -bulge;
}

std::uint64_t command_handle(const Command& c) {
    std::uint64_t out = 0;
    std::visit(
        [&](const auto& x) {
            if constexpr (requires { x.props->handle; }) {
                out = x.props ? x.props->handle : 0u;
            } else if constexpr (requires { x.props.handle; }) {
                out = x.props.handle;
            } else if constexpr (requires { x.text.props.handle; }) {
                out = x.text.props.handle;
            }
        },
        c);
    return out;
}

bool set_command_handle(Command& c, std::uint64_t handle) {
    bool held = false;
    std::visit(
        [&](auto& x) {
            if constexpr (requires { x.props->handle; }) {
                if (x.props) {
                    x.props->handle = handle;
                    held = true;
                }
            } else if constexpr (requires { x.props.handle; }) {
                x.props.handle = handle;
                held = true;
            } else if constexpr (requires { x.text.props.handle; }) {
                x.text.props.handle = handle;
                held = true;
            }
        },
        c);
    return held;
}

Command capture_entity(const GeometryStore& store, EntityHandle h) {
    Command c = capture_entity_props(store, h);
    set_command_handle(c, store.handle_of(h));
    return c;
}

EntityHandle add_command_to_store(GeometryStore& store, const Command& cmd, EntityProps fallback) {
    if (const std::uint64_t handle = command_handle(cmd); handle != 0) {
        store.give_next_handle(handle); // an object made again, or read from a file: its own
    }
    const EntityHandle made = add_command_props(store, cmd, fallback);
    store.give_next_handle(0);
    return made;
}

} // namespace musacad::core
