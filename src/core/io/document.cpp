// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/io/document.hpp"

#include <algorithm>
#include <unordered_map>

#include "musacad/core/geometry_store.hpp"

namespace musacad::core::io {

namespace {
std::string block_name_of(const GeometryStore& store, std::uint16_t idx) {
    const BlockDef* b = store.block(idx);
    return b != nullptr ? b->name : std::string();
}
DocInsert insert_to_doc(const GeometryStore& store, const InsertData& d, const std::vector<std::string>& values,
                        const std::shared_ptr<const InsertClip>& clip) {
    DocInsert di{block_name_of(store, d.block), d.pos, d.scale_x, d.scale_y, d.rotation, d.props, {}};
    if (clip) {
        di.clip = *clip;
    }
    // Values pair with the definition's attdefs by position; stored by tag so a
    // re-ordered definition still finds them.
    if (const BlockDef* bd = store.block(d.block); bd != nullptr && !values.empty()) {
        for (std::size_t i = 0; i < values.size() && i < bd->content.attdefs.size(); ++i) {
            di.attribs.push_back(DocAttrib{bd->content.attdefs[i].tag, values[i]});
        }
    }
    return di;
}
} // namespace


namespace {
/// How many live slots of the same arena precede slot `index` -- the entity's position
/// among its kind in document order (the order the arenas are walked here and re-added
/// by populate_store).
template <class Arena>
std::uint32_t alive_before(const Arena& arena, std::uint32_t index) {
    std::uint32_t n = 0;
    for (std::uint32_t i = 0; i < index && i < arena.slot_count(); ++i) {
        if (arena.alive(i)) {
            ++n;
        }
    }
    return n;
}
std::uint32_t doc_index_of(const GeometryStore& store, EntityHandle h) {
    switch (h.kind) {
    case EntityKind::Point:
        return alive_before(store.points(), h.index);
    case EntityKind::Xline:
        return alive_before(store.xlines(), h.index);
    case EntityKind::Ellipse:
        return alive_before(store.ellipses(), h.index);
    case EntityKind::Line:
        return alive_before(store.lines(), h.index);
    case EntityKind::Circle:
        return alive_before(store.circles(), h.index);
    case EntityKind::Arc:
        return alive_before(store.arcs(), h.index);
    case EntityKind::Polyline:
        return alive_before(store.polylines(), h.index);
    case EntityKind::Spline:
        return alive_before(store.splines(), h.index);
    case EntityKind::Text:
        return alive_before(store.texts(), h.index);
    case EntityKind::AttDef:
        return alive_before(store.attdefs(), h.index);
    case EntityKind::Dimension:
        return alive_before(store.dimensions(), h.index);
    case EntityKind::Leader:
        return alive_before(store.leaders(), h.index);
    case EntityKind::MText:
        return alive_before(store.mtexts(), h.index);
    case EntityKind::MLeader:
        return alive_before(store.mleaders(), h.index);
    case EntityKind::Insert:
        return alive_before(store.inserts(), h.index);
    case EntityKind::Hatch:
        return alive_before(store.hatches(), h.index);
    case EntityKind::Fcf:
        return alive_before(store.fcfs(), h.index);
    case EntityKind::Datum:
        return alive_before(store.datums(), h.index);
    case EntityKind::Image:
        return alive_before(store.images(), h.index);
    case EntityKind::Viewport:
        return alive_before(store.viewports(), h.index);
    case EntityKind::Table:
        return alive_before(store.tables(), h.index);
    case EntityKind::MLine:
        return alive_before(store.mlines(), h.index);
    }
    return 0;
}
/// The live handles of one kind in document order.
std::vector<EntityHandle> handles_of_kind(const GeometryStore& store, EntityKind kind) {
    std::vector<EntityHandle> out;
    const auto collect = [&](const auto& arena, EntityKind k) {
        for (std::uint32_t i = 0; i < arena.slot_count(); ++i) {
            if (arena.alive(i)) {
                out.push_back(EntityHandle{i, arena.generations()[i], k});
            }
        }
    };
    switch (kind) {
    case EntityKind::Point:
        collect(store.points(), EntityKind::Point);
        break;
    case EntityKind::Xline:
        collect(store.xlines(), EntityKind::Xline);
        break;
    case EntityKind::Ellipse:
        collect(store.ellipses(), EntityKind::Ellipse);
        break;
    case EntityKind::Line:
        collect(store.lines(), EntityKind::Line);
        break;
    case EntityKind::Circle:
        collect(store.circles(), EntityKind::Circle);
        break;
    case EntityKind::Arc:
        collect(store.arcs(), EntityKind::Arc);
        break;
    case EntityKind::Polyline:
        collect(store.polylines(), EntityKind::Polyline);
        break;
    case EntityKind::Spline:
        collect(store.splines(), EntityKind::Spline);
        break;
    case EntityKind::Text:
        collect(store.texts(), EntityKind::Text);
        break;
    case EntityKind::AttDef:
        collect(store.attdefs(), EntityKind::AttDef);
        break;
    case EntityKind::Dimension:
        collect(store.dimensions(), EntityKind::Dimension);
        break;
    case EntityKind::Leader:
        collect(store.leaders(), EntityKind::Leader);
        break;
    case EntityKind::MText:
        collect(store.mtexts(), EntityKind::MText);
        break;
    case EntityKind::MLeader:
        collect(store.mleaders(), EntityKind::MLeader);
        break;
    case EntityKind::Insert:
        collect(store.inserts(), EntityKind::Insert);
        break;
    case EntityKind::Hatch:
        collect(store.hatches(), EntityKind::Hatch);
        break;
    case EntityKind::Fcf:
        collect(store.fcfs(), EntityKind::Fcf);
        break;
    case EntityKind::Datum:
        collect(store.datums(), EntityKind::Datum);
        break;
    case EntityKind::Image:
        collect(store.images(), EntityKind::Image);
        break;
    case EntityKind::Viewport:
        collect(store.viewports(), EntityKind::Viewport);
        break;
    case EntityKind::Table:
        collect(store.tables(), EntityKind::Table);
        break;
    case EntityKind::MLine:
        collect(store.mlines(), EntityKind::MLine);
        break;
    }
    return out;
}
} // namespace

std::uint32_t document_index(const GeometryStore& store, EntityHandle h) { return doc_index_of(store, h); }

Document document_from_store(const GeometryStore& store) {
    Document doc;
    doc.layers.assign(store.layers().begin(), store.layers().end());
    doc.current_layer = store.current_layer();
    doc.ltscale = store.ltscale();
    doc.annotation_scale = store.annotation_scale();
    doc.annotation_factor = store.annotation_factor();
    doc.constraints = store.constraints();
    doc.psltscale = store.psltscale();
    doc.msltscale = store.msltscale();
    doc.props = store.drawing_props();
    doc.times = store.times();
    doc.page_setups = store.page_setups();
    doc.views = store.named_views();
    doc.layer_states = store.layer_states();
    doc.layer_filters = store.layer_filters();
    doc.linetypes = store.linetypes();
    doc.builtin_linetypes = store.builtin_linetypes();
    doc.vports = store.vports();
    doc.vports_active = store.vports_active();
    doc.saved_vports = store.saved_vports();
    doc.display_units = store.units();
    doc.text_styles = store.text_styles();
    doc.current_text_style = store.current_text_style();
    doc.current_table_style = store.current_table_style();
    // A lone Standard as it starts is the empty list (what a file with no MLEADERSTYLE reads as).
    if (!(store.mleader_styles().size() == 1 && store.mleader_styles()[0] == MLeaderStyle{})) {
        doc.mleader_styles = store.mleader_styles();
    }
    doc.patterns = store.custom_patterns();
    doc.current_mleader_style = store.current_mleader_style();
    doc.current_dimstyle = store.current_dimstyle();
    doc.wipeout_frames = store.wipeout_frames();
    doc.wipeout_frames_plot = store.wipeout_frames_plot();
    doc.fillmode = store.fillmode();
    doc.pdmode = store.pdmode();
    doc.pdsize = store.pdsize();
    doc.limits_min = store.limits_min();
    doc.limits_max = store.limits_max();
    doc.limits_on = store.limits_on();
    doc.insbase = store.insbase();
    doc.ucs = store.ucs();
    doc.named_ucs = store.named_ucs();
    doc.attdisp = store.attdisp();
    doc.image_frame = store.image_frame();
    doc.layouts = store.layouts();
    doc.active_space = store.active_space();
    doc.handle_seed = store.handle_seed();
    for (const EntityGroup& g : store.groups()) {
        DocGroup dg;
        dg.name = g.name;
        dg.description = g.description;
        dg.selectable = g.selectable;
        for (const EntityHandle m : g.members) {
            if (store.is_valid(m)) {
                dg.members.emplace_back(static_cast<std::uint8_t>(m.kind), doc_index_of(store, m));
            }
        }
        if (!dg.members.empty()) {
            doc.groups.push_back(std::move(dg)); // an emptied group is not worth keeping
        }
    }

    const auto& pts = store.points();
    for (std::uint32_t i = 0; i < pts.slot_count(); ++i) {
        if (pts.alive(i)) {
            doc.points.push_back(DocPoint{pts.data()[i].p, pts.data()[i].props});
        }
    }
    const auto& xlines = store.xlines();
    for (std::uint32_t i = 0; i < xlines.slot_count(); ++i) {
        if (xlines.alive(i)) {
            const XlineData& x = xlines.data()[i];
            doc.xlines.push_back(DocXline{x.base, x.dir, x.ray, x.props});
        }
    }
    const auto& mlines = store.mlines();
    for (std::uint32_t i = 0; i < mlines.slot_count(); ++i) {
        if (mlines.alive(i)) {
            const MLineData& m = mlines.data()[i];
            doc.mlines.push_back(DocMLine{m.vertices, m.breaks, m.style, m.scale, m.justification, m.closed,
                                          m.no_start_caps, m.no_end_caps, m.props});
            mline::trim_breaks(doc.mlines.back().breaks);
        }
    }
    doc.mline_styles = store.mline_styles();
    doc.current_mline_style = store.current_mline_style();
    doc.cmljust = store.cmljust();
    doc.cmlscale = store.cmlscale();
    const auto& ellipses = store.ellipses();
    for (std::uint32_t i = 0; i < ellipses.slot_count(); ++i) {
        if (ellipses.alive(i)) {
            const EllipseData& e = ellipses.data()[i];
            doc.ellipses.push_back(DocEllipse{e.center, e.major, e.ratio, e.start, e.end, e.props,
                                              store.celtscale(EntityHandle{i, ellipses.generations()[i], EntityKind::Ellipse})});
        }
    }
    const auto& lines = store.lines();
    for (std::uint32_t i = 0; i < lines.slot_count(); ++i) {
        if (lines.alive(i)) {
            const LineData& l = lines.data()[i];
            doc.lines.push_back(DocLine{
                l.a, l.b, l.props,
                store.celtscale(EntityHandle{i, lines.generations()[i], EntityKind::Line})});
        }
    }
    const auto& circles = store.circles();
    for (std::uint32_t i = 0; i < circles.slot_count(); ++i) {
        if (circles.alive(i)) {
            const CircleData& c = circles.data()[i];
            doc.circles.push_back(DocCircle{
                c.center, c.radius, c.props,
                store.celtscale(EntityHandle{i, circles.generations()[i], EntityKind::Circle})});
        }
    }
    const auto& arcs = store.arcs();
    for (std::uint32_t i = 0; i < arcs.slot_count(); ++i) {
        if (arcs.alive(i)) {
            const ArcData& a = arcs.data()[i];
            doc.arcs.push_back(
                DocArc{a.center, a.radius, a.start_angle, a.end_angle, a.props,
                       store.celtscale(EntityHandle{i, arcs.generations()[i], EntityKind::Arc})});
        }
    }
    const auto& plines = store.polylines();
    for (std::uint32_t i = 0; i < plines.slot_count(); ++i) {
        if (plines.alive(i)) {
            const PolylineData& p = plines.data()[i];
            const std::span<const Vec2> v = store.vertices_of(p);
            const std::span<const double> b = store.bulges_of(p);
            const std::span<const double> w = store.widths_of(p);
            const std::span<const Vec2> fr = store.frame_of(p);
            const std::span<const double> tg = store.tangents_of(p);
            doc.polylines.push_back(DocPolyline{
                std::vector<Vec2>(v.begin(), v.end()), p.closed, p.props,
                std::vector<double>(b.begin(), b.end()),
                store.celtscale(EntityHandle{i, plines.generations()[i], EntityKind::Polyline}),
                std::vector<double>(w.begin(), w.end()), p.elevation, p.thickness, p.ltype_gen,
                fr.empty() ? std::uint8_t{0} : p.fit, std::vector<Vec2>(fr.begin(), fr.end()),
                std::vector<double>(tg.begin(), tg.end())});
        }
    }
    const auto& splines = store.splines();
    for (std::uint32_t i = 0; i < splines.slot_count(); ++i) {
        if (splines.alive(i)) {
            const SplineData& s = splines.data()[i];
            const std::span<const Vec2> cp = store.control_points_of(s);
            const std::span<const double> k = store.knots_of(s);
            const SplineFit* fit = store.fit_of(s);
            doc.splines.push_back(DocSpline{std::vector<Vec2>(cp.begin(), cp.end()), s.degree,
                                            s.props, std::vector<double>(k.begin(), k.end()),
                                            fit != nullptr ? *fit : SplineFit{}});
        }
    }
    doc.dimstyles.assign(store.dimstyles().begin(), store.dimstyles().end());
    const auto& texts = store.texts();
    for (std::uint32_t i = 0; i < texts.slot_count(); ++i) {
        if (texts.alive(i)) {
            const TextData& t = texts.data()[i];
            doc.texts.push_back(DocText{t.pos, t.height, t.rotation, t.justify,
                                        std::string(store.string_of(t)), t.props,
                                        std::string(store.font_name(t.font)), t.style, t.align,
                                        t.width_factor, t.gen});
        }
    }
    const auto& adefs = store.attdefs();
    for (std::uint32_t i = 0; i < adefs.slot_count(); ++i) {
        if (adefs.alive(i)) {
            const AttDefData& a = adefs.data()[i];
            doc.attdefs.push_back(DocAttDef{
                DocText{a.text.pos, a.text.height, a.text.rotation, a.text.justify,
                        std::string(store.string_of(a.text)), a.text.props,
                        std::string(store.font_name(a.text.font)), a.text.style, a.text.align,
                        a.text.width_factor, a.text.gen},
                std::string(store.attdef_prompt(a)), std::string(store.attdef_default(a)), a.flags});
        }
    }
    const auto& dims = store.dimensions();
    for (std::uint32_t i = 0; i < dims.slot_count(); ++i) {
        if (dims.alive(i)) {
            const DimData& dd = dims.data()[i];
            doc.dims.push_back(DocDim{static_cast<std::uint8_t>(dd.type), dd.a, dd.b, dd.line_pt,
                                      dd.style, dd.props, dd.overrides,
                                      std::string(store.dim_prefix(dd)),
                                      std::string(store.dim_suffix(dd)), dd.tol,
                                      std::string(store.dim_override(dd)), dd.text_offset,
                                      dd.aux, dd.text_angle, dd.arc_leader, dd.oblique, dd.jog,
                                      dd.inspect, std::string(store.dim_inspect_label(dd)),
                                      std::string(store.dim_inspect_rate(dd))});
            const std::span<const Vec2> brk = store.dim_breaks(dd);
            doc.dims.back().breaks.assign(brk.begin(), brk.end());
            doc.dims.back().unassoc = dd.unassoc;
            doc.dims.back().flip = dd.flip;
            doc.dims.back().origin = dd.origin;
        }
    }
    const auto& leaders = store.leaders();
    for (std::uint32_t i = 0; i < leaders.slot_count(); ++i) {
        if (leaders.alive(i)) {
            const LeaderData& ld = leaders.data()[i];
            doc.leaders.push_back(DocLeader{ld.tip, ld.knee, ld.text_height, ld.style,
                                            std::string(store.string_of(ld)), ld.props,
                                            std::string(store.font_name(ld.font)), ld.overrides});
        }
    }
    const auto& mtx = store.mtexts();
    for (std::uint32_t i = 0; i < mtx.slot_count(); ++i) {
        if (mtx.alive(i)) {
            const MTextData& m = mtx.data()[i];
            doc.mtexts.push_back(DocMText{m.text, std::string(store.string_of(m.text)), m.props,
                                          std::string(store.font_name(m.text.font))});
        }
    }
    const auto& mld = store.mleaders();
    for (std::uint32_t i = 0; i < mld.slot_count(); ++i) {
        if (mld.alive(i)) {
            const MLeaderData& m = mld.data()[i];
            const auto v = store.vertices_of(m);
            const auto tips = store.extra_tips_of(m);
            doc.mleaders.push_back(DocMLeader{std::vector<Vec2>(v.begin(), v.end()), m.style,
                                              m.text, std::string(store.string_of(m.text)), m.props,
                                              std::string(store.font_name(m.text.font)),
                                              m.overrides, m.leader_flags,
                                              std::vector<Vec2>(tips.begin(), tips.end()), m.mlstyle});
            if (const BlockDef* b = m.content == 1 ? store.block(m.block) : nullptr) {
                doc.mleaders.back().content_block = b->name;
                doc.mleaders.back().collect = m.collect;
            }
        }
    }
    const auto& hatch_arena = store.hatches();
    for (std::uint32_t i = 0; i < hatch_arena.slot_count(); ++i) {
        if (hatch_arena.alive(i)) {
            const HatchData& h = hatch_arena.data()[i];
            doc.hatches.push_back(DocHatch{store.hatch_loops(h), std::string(store.string_of(h)),
                                           h.pattern_scale, h.pattern_angle, h.pattern_origin,
                                           h.props,
                                           h.color2,
                                           h.unassoc,
                                           h.iso});
        }
    }
    const auto& fcf_arena = store.fcfs();
    for (std::uint32_t i = 0; i < fcf_arena.slot_count(); ++i) {
        if (fcf_arena.alive(i)) {
            const FcfData& f = fcf_arena.data()[i];
            std::vector<std::string> cells;
            cells.reserve(f.cell_count);
            for (const std::string_view c : store.fcf_cell_text(f)) {
                cells.emplace_back(c);
            }
            doc.fcfs.push_back(
                DocFcf{std::move(cells), f.pos, f.rotation, f.style, f.props, f.overrides});
        }
    }
    const auto& datum_arena = store.datums();
    for (std::uint32_t i = 0; i < datum_arena.slot_count(); ++i) {
        if (datum_arena.alive(i)) {
            const DatumData& d = datum_arena.data()[i];
            doc.datums.push_back(DocDatum{std::string(store.string_of(d)), d.tip, d.pos, d.rotation,
                                          d.style, d.props, d.overrides});
        }
    }
    for (const TableStyle& ts : store.table_styles()) {
        doc.table_styles.push_back(ts);
    }
    doc.data_links = store.data_links();
    const auto& table_arena = store.tables();
    for (std::uint32_t i = 0; i < table_arena.slot_count(); ++i) {
        if (table_arena.alive(i)) {
            const TableData& t = table_arena.data()[i];
            DocTable dt;
            dt.rows = t.rows;
            dt.cols = t.cols;
            dt.has_title = t.has_title;
            dt.has_header = t.has_header;
            dt.pos = t.pos;
            dt.rotation = t.rotation;
            dt.style = t.style;
            dt.props = t.props;
            dt.link = t.link;
            const std::span<const double> cw = store.table_col_widths(t);
            const std::span<const double> rh = store.table_row_heights(t);
            dt.col_widths.assign(cw.begin(), cw.end());
            dt.row_heights.assign(rh.begin(), rh.end());
            for (const TableCell& c : store.table_cells(t)) {
                dt.cells.push_back(DocTableCell{std::string(store.string_of(c)), c.span_cols,
                                                c.span_rows, c.align});
            }
            doc.tables.push_back(std::move(dt));
        }
    }
    for (const ImageDef& d : store.image_defs()) {
        doc.image_defs.push_back(DocImageDef{d.source, d.bytes, d.pixel_w, d.pixel_h});
    }
    const auto& image_arena = store.images();
    for (std::uint32_t i = 0; i < image_arena.slot_count(); ++i) {
        if (image_arena.alive(i)) {
            const ImageData& im = image_arena.data()[i];
            doc.images.push_back(DocImage{im.def, im.pos, im.width, im.height, im.rotation,
                                          im.clipped, im.clip_u0, im.clip_v0, im.clip_u1,
                                          im.clip_v1, im.props, {}});
            const std::span<const Vec2> poly = store.image_clip_polygon(im);
            doc.images.back().clip_polygon.assign(poly.begin(), poly.end());
        }
    }
    // Block definitions (by name) + their self-contained content.
    for (std::uint16_t bi = 0; bi < static_cast<std::uint16_t>(store.block_count()); ++bi) {
        const BlockDef* b = store.block(bi);
        DocBlockDef bd;
        bd.name = b->name;
        bd.base = b->base;
        bd.xref_path = b->xref_path;
        bd.xref_flags = b->xref_flags;
        bd.units = b->units;
        bd.dynamic = b->dynamic;
        bd.dynamic_of = b->dynamic_of;
        bd.dynamic_values = b->dynamic_values;
        bd.region = b->region;
        bd.center = b->center;
        for (const LineData& l : b->content.lines) {
            bd.lines.push_back(DocLine{l.a, l.b, l.props});
        }
        for (const CircleData& c : b->content.circles) {
            bd.circles.push_back(DocCircle{c.center, c.radius, c.props});
        }
        for (const ArcData& a : b->content.arcs) {
            bd.arcs.push_back(DocArc{a.center, a.radius, a.start_angle, a.end_angle, a.props});
        }
        for (const BlockPolyline& p : b->content.polylines) {
            bd.polylines.push_back(
                DocPolyline{p.verts, p.closed, p.props, p.bulges, 1.0, p.widths, p.elevation, p.thickness});
        }
        for (const BlockText& t : b->content.texts) {
            bd.texts.push_back(DocText{t.pos, t.height, t.rotation, t.justify, t.content, t.props, {},
                                       0, t.align, t.width_factor, t.gen});
        }
        for (const BlockHatch& h : b->content.hatches) {
            DocHatch dh;
            dh.loops = h.loops;
            dh.pattern_name = h.pattern_name;
            dh.pattern_scale = h.pattern_scale;
            dh.pattern_angle = h.pattern_angle;
            dh.pattern_origin = h.pattern_origin;
            dh.props = h.props;
            dh.color2 = h.color2;
            dh.iso = h.iso;
            bd.hatches.push_back(std::move(dh));
        }
        for (const MLineData& m : b->content.mlines) {
            bd.mlines.push_back(DocMLine{m.vertices, m.breaks, m.style, m.scale, m.justification, m.closed,
                                         m.no_start_caps, m.no_end_caps, m.props});
            mline::trim_breaks(bd.mlines.back().breaks);
        }
        for (const BlockAttDef& a : b->content.attdefs) {
            bd.attdefs.push_back(DocAttDef{DocText{a.text.pos, a.text.height, a.text.rotation,
                                                   a.text.justify, a.tag, a.text.props, {}, 0,
                                                   a.text.align, a.text.width_factor, a.text.gen},
                                           a.prompt, a.def, a.flags});
        }
        for (const BlockMText& m : b->content.mtexts) {
            bd.mtexts.push_back(DocMText{m.block, m.content, m.props});
        }
        for (const BlockInsert& ni : b->content.inserts) {
            bd.inserts.push_back(insert_to_doc(store, ni, ni.attribs, ni.clip));
        }
        const auto keep = [](auto& objects, const std::vector<std::uint64_t>& handles) {
            for (std::size_t i = 0; i < objects.size() && i < handles.size(); ++i) {
                if constexpr (requires { objects[i].text.props; }) {
                    objects[i].text.props.handle = handles[i];
                } else {
                    objects[i].props.handle = handles[i];
                }
            }
        };
        keep(bd.lines, b->content.handles.lines);
        keep(bd.circles, b->content.handles.circles);
        keep(bd.arcs, b->content.handles.arcs);
        keep(bd.polylines, b->content.handles.polylines);
        keep(bd.texts, b->content.handles.texts);
        keep(bd.mtexts, b->content.handles.mtexts);
        keep(bd.attdefs, b->content.handles.attdefs);
        keep(bd.inserts, b->content.handles.inserts);
        keep(bd.hatches, b->content.handles.hatches);
        keep(bd.mlines, b->content.handles.mlines);
        doc.block_defs.push_back(std::move(bd));
    }
    const auto& vports = store.viewports();
    for (std::uint32_t i = 0; i < vports.slot_count(); ++i) {
        if (vports.alive(i)) {
            const ViewportData& v = vports.data()[i];
            doc.viewports.push_back(DocViewport{v.center, v.width, v.height, v.view_center, v.scale,
                                                v.on, v.props, v.frozen_layers, v.locked, v.shape});
        }
    }
    const auto& ins = store.inserts();
    for (std::uint32_t i = 0; i < ins.slot_count(); ++i) {
        if (ins.alive(i)) {
            const InsertData& in = ins.data()[i];
            doc.inserts.push_back(insert_to_doc(store, in, store.insert_attribs(in), store.clip_of(in)));
        }
    }
    // Each object's handle: the lists above are the live objects of each arena in slot order.
    const auto handles = [&](auto& list, const auto& arena, EntityKind kind) {
        if (list.size() != arena.live_count()) {
            return; // a list that leaves some out: its objects are given handles when it is read
        }
        std::size_t at = 0;
        for (std::uint32_t i = 0; i < arena.slot_count(); ++i) {
            if (arena.alive(i)) {
                auto& o = list[at++];
                if constexpr (requires { o.text.props; }) {
                    o.text.props.handle = store.handle_of(EntityHandle{i, arena.generations()[i], kind});
                } else {
                    o.props.handle = store.handle_of(EntityHandle{i, arena.generations()[i], kind});
                }
            }
        }
    };
    handles(doc.points, store.points(), EntityKind::Point);
    handles(doc.xlines, store.xlines(), EntityKind::Xline);
    handles(doc.ellipses, store.ellipses(), EntityKind::Ellipse);
    handles(doc.lines, store.lines(), EntityKind::Line);
    handles(doc.circles, store.circles(), EntityKind::Circle);
    handles(doc.arcs, store.arcs(), EntityKind::Arc);
    handles(doc.polylines, store.polylines(), EntityKind::Polyline);
    handles(doc.splines, store.splines(), EntityKind::Spline);
    handles(doc.texts, store.texts(), EntityKind::Text);
    handles(doc.attdefs, store.attdefs(), EntityKind::AttDef);
    handles(doc.dims, store.dimensions(), EntityKind::Dimension);
    handles(doc.leaders, store.leaders(), EntityKind::Leader);
    handles(doc.mtexts, store.mtexts(), EntityKind::MText);
    handles(doc.mleaders, store.mleaders(), EntityKind::MLeader);
    handles(doc.hatches, store.hatches(), EntityKind::Hatch);
    handles(doc.fcfs, store.fcfs(), EntityKind::Fcf);
    handles(doc.datums, store.datums(), EntityKind::Datum);
    handles(doc.images, store.images(), EntityKind::Image);
    handles(doc.viewports, store.viewports(), EntityKind::Viewport);
    handles(doc.tables, store.tables(), EntityKind::Table);
    handles(doc.mlines, store.mlines(), EntityKind::MLine);
    handles(doc.inserts, store.inserts(), EntityKind::Insert);
    return doc;
}

void populate_store(GeometryStore& store, const Document& doc) {
    // The object's own handle goes to the add that follows in the same expression.
    const auto own = [&store](const ObjectProps& p) -> const EntityProps& {
        store.give_next_handle(p.handle);
        return p;
    };
    store.raise_handle_seed(doc.handle_seed); // before the objects, so those without a handle go above it
    if (!doc.text_styles.empty()) {
        store.set_text_styles(doc.text_styles);
    }
    store.set_current_text_style(doc.current_text_style);
    store.set_wipeout_frames(doc.wipeout_frames);
    store.set_wipeout_frames_plot(doc.wipeout_frames_plot);
    store.set_fillmode(doc.fillmode);
    store.set_point_display(doc.pdmode, doc.pdsize);
    store.set_limits(doc.limits_min, doc.limits_max, doc.limits_on);
    store.set_insbase(doc.insbase);
    store.set_ucs(doc.ucs);
    store.set_named_ucs(doc.named_ucs);
    store.set_attdisp(doc.attdisp);
    store.set_image_frame(doc.image_frame);
    if (!doc.layouts.empty()) {
        store.set_layouts(doc.layouts);
    }
    store.set_active_space(doc.active_space);
    store.set_layer_table(doc.layers, doc.current_layer);
    store.set_dimstyle_table(doc.dimstyles);
    store.set_current_dimstyle(doc.current_dimstyle);
    store.set_ltscale(doc.ltscale);
    store.set_annotation_scale(doc.annotation_scale, doc.annotation_factor);
    store.set_constraints(doc.constraints);
    store.set_psltscale(doc.psltscale);
    store.set_msltscale(doc.msltscale);
    store.set_drawing_props(doc.props);
    store.set_times(doc.times);
    store.set_page_setups(doc.page_setups);

    // Block definitions: name -> index (defs may reference each other; resolve all by
    // name against the full list). Then build the core block table and model inserts.
    std::unordered_map<std::string, std::uint16_t> block_index;
    for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(doc.block_defs.size()); ++i) {
        block_index.emplace(doc.block_defs[i].name, i);
    }
    const auto resolve_block = [&](const std::string& name) -> std::uint16_t {
        const auto it = block_index.find(name);
        return it != block_index.end() ? it->second : 0;
    };
    // Values by tag -> the definition's attdef order (unknown tags are dropped).
    const auto values_of = [&](const DocInsert& di) {
        std::vector<std::string> values;
        const auto def = block_index.find(di.block_name);
        if (def == block_index.end() || di.attribs.empty()) {
            return values;
        }
        for (const DocAttDef& a : doc.block_defs[def->second].attdefs) {
            const auto given = std::find_if(di.attribs.begin(), di.attribs.end(),
                                            [&](const DocAttrib& at) { return at.tag == a.text.content; });
            values.push_back(given != di.attribs.end() ? given->value : a.def);
        }
        return values;
    };
    const auto clip_of = [](const DocInsert& di) {
        return di.clip ? std::make_shared<const InsertClip>(*di.clip) : std::shared_ptr<const InsertClip>{};
    };
    const auto to_insert = [&](const DocInsert& di) {
        return BlockInsert{InsertData{resolve_block(di.block_name), di.pos,     di.scale_x,
                                      di.scale_y,                   di.rotation, di.props},
                           values_of(di), clip_of(di)};
    };
    if (!doc.block_defs.empty()) {
        std::vector<BlockDef> blocks;
        blocks.reserve(doc.block_defs.size());
        for (const DocBlockDef& bd : doc.block_defs) {
            BlockDef cb;
            cb.name = bd.name;
            cb.base = bd.base;
            cb.xref_path = bd.xref_path;
            cb.xref_flags = bd.xref_flags;
            cb.units = bd.units;
            cb.dynamic = bd.dynamic;
            cb.dynamic_of = bd.dynamic_of;
            cb.dynamic_values = bd.dynamic_values;
            cb.region = bd.region;
            cb.center = bd.center;
            for (const DocLine& l : bd.lines) {
                cb.content.lines.push_back(LineData{l.a, l.b, l.props});
            }
            for (const DocCircle& c : bd.circles) {
                cb.content.circles.push_back(CircleData{c.center, c.radius, c.props});
            }
            for (const DocArc& a : bd.arcs) {
                cb.content.arcs.push_back(
                    ArcData{a.center, a.radius, a.start_angle, a.end_angle, a.props});
            }
            for (const DocPolyline& p : bd.polylines) {
                cb.content.polylines.push_back(BlockPolyline{p.points, p.bulges, p.closed, p.props, p.widths,
                                                             p.elevation, p.thickness});
            }
            for (const DocText& t : bd.texts) {
                cb.content.texts.push_back(
                    BlockText{t.pos, t.height, t.rotation, t.justify, t.content, t.props, t.align,
                              t.width_factor, t.gen});
            }
            for (const DocHatch& h : bd.hatches) {
                cb.content.hatches.push_back(BlockHatch{h.loops, h.pattern_name, h.pattern_scale, h.pattern_angle,
                                                        h.pattern_origin, h.props, h.color2, h.iso});
            }
            for (const DocMLine& m : bd.mlines) {
                cb.content.mlines.push_back(MLineData{m.vertices, m.breaks, m.style, m.scale, m.justification,
                                                      m.closed, m.no_start_caps, m.no_end_caps, m.props});
            }
            for (const DocAttDef& a : bd.attdefs) {
                cb.content.attdefs.push_back(
                    BlockAttDef{BlockText{a.text.pos, a.text.height, a.text.rotation, a.text.justify,
                                          a.text.content, a.text.props, a.text.align,
                                          a.text.width_factor, a.text.gen},
                                a.text.content, a.prompt, a.def, a.flags});
            }
            for (const DocMText& m : bd.mtexts) {
                cb.content.mtexts.push_back(BlockMText{m.block, m.content, m.props});
            }
            for (const DocInsert& ni : bd.inserts) {
                cb.content.inserts.push_back(to_insert(ni));
            }
            for (const DocLine& e : bd.lines) { cb.content.handles.lines.push_back(e.props.handle); }
            for (const DocCircle& e : bd.circles) { cb.content.handles.circles.push_back(e.props.handle); }
            for (const DocArc& e : bd.arcs) { cb.content.handles.arcs.push_back(e.props.handle); }
            for (const DocPolyline& e : bd.polylines) { cb.content.handles.polylines.push_back(e.props.handle); }
            for (const DocText& e : bd.texts) { cb.content.handles.texts.push_back(e.props.handle); }
            for (const DocMText& e : bd.mtexts) { cb.content.handles.mtexts.push_back(e.props.handle); }
            for (const DocAttDef& e : bd.attdefs) { cb.content.handles.attdefs.push_back(e.text.props.handle); }
            for (const DocInsert& e : bd.inserts) { cb.content.handles.inserts.push_back(e.props.handle); }
            for (const DocHatch& e : bd.hatches) { cb.content.handles.hatches.push_back(e.props.handle); }
            for (const DocMLine& e : bd.mlines) { cb.content.handles.mlines.push_back(e.props.handle); }
            blocks.push_back(std::move(cb));
        }
        store.set_block_table(std::move(blocks));
    }
    for (const DocViewport& v : doc.viewports) {
        store.add_viewport(v.center, v.width, v.height, v.view_center, v.scale, v.on, own(v.props),
                           v.frozen_layers, v.locked, v.shape);
    }
    for (const DocInsert& di : doc.inserts) {
        const std::uint16_t bi = resolve_block(di.block_name);
        store.add_insert(bi, di.pos, di.scale_x, di.scale_y, di.rotation, own(di.props), values_of(di), clip_of(di));
    }
    for (const DocText& t : doc.texts) {
        const EntityHandle th = store.add_text(t.pos, t.height, t.rotation, t.justify, t.content, own(t.props),

                       store.add_font(t.font), t.style);
        store.set_text_placement(th, t.align, t.width_factor, t.gen);
    }
    for (const DocAttDef& a : doc.attdefs) {
        const EntityHandle ah = store.add_attdef(a.text.pos, a.text.height, a.text.rotation, a.text.justify, a.text.content,
                         a.prompt, a.def, a.flags, own(a.text.props), store.add_font(a.text.font),
                         a.text.style);
        store.set_text_placement(ah, a.text.align, a.text.width_factor, a.text.gen);
    }
    for (const DocDim& d : doc.dims) {
        const EntityHandle dh = store.add_dimension(static_cast<DimType>(d.type), d.a, d.b, d.line_pt, d.style, own(d.props),
                            d.overrides, d.prefix, d.suffix, d.tol, d.text_override,
                            d.text_offset);

        store.set_dim_aux(dh, d.aux);
        store.set_dim_text(dh, d.text_angle, d.arc_leader);
        store.set_dim_oblique(dh, d.oblique);
        store.set_dim_jog(dh, d.jog);
        if (d.inspect != 0) {
            store.set_dim_inspect(dh, d.inspect, d.inspect_label, d.inspect_rate);
        }
        if (!d.breaks.empty()) {
            store.set_dim_breaks(dh, d.breaks);
        }
        if (d.unassoc) {
            store.set_dim_unassoc(dh, true);
        }
        if (d.flip != 0) {
            store.set_dim_flip(dh, d.flip);
        }
        if (d.origin != Vec2{}) {
            store.set_dim_origin(dh, d.origin);
        }
    }
    for (const DocLeader& l : doc.leaders) {
        store.add_leader(l.tip, l.knee, l.text_height, l.style, l.content, own(l.props),
                         store.add_font(l.font), l.overrides);
    }
    for (const DocMText& m : doc.mtexts) {
        MTextBlock b = m.block;
        b.font = store.add_font(m.font);
        store.add_mtext(b, m.content, own(m.props));
    }
    for (const DocMLeader& m : doc.mleaders) {
        MTextBlock b = m.block;
        b.font = store.add_font(m.font);
        const EntityHandle mh = store.add_mleader(m.vertices, m.style, b, m.content, own(m.props), m.overrides);
        if (m.leader_flags != 0) {
            store.set_mleader_flags(mh, m.leader_flags);
        }
        if (!m.extra_tips.empty()) {
            store.set_mleader_extra(mh, m.extra_tips);
        }
        if (m.mlstyle != 0 && m.mlstyle < doc.mleader_styles.size()) {
            store.set_mleader_mlstyle(mh, m.mlstyle);
        }
        if (!m.content_block.empty()) {
            for (std::size_t i = 0; i < store.block_count(); ++i) {
                const BlockDef* def = store.block(static_cast<std::uint16_t>(i));
                if (def != nullptr && same_table_name(def->name, m.content_block)) {
                    store.set_mleader_content(mh, 1, static_cast<std::uint16_t>(i), m.collect);
                    break;
                }
            }
        }
    }
    for (const DocHatch& h : doc.hatches) {
        const EntityHandle hh = store.add_hatch(h.loops, h.pattern_name, h.pattern_scale, h.pattern_angle,
                                                h.pattern_origin, own(h.props), h.color2);
        if (h.unassoc) {
            store.set_hatch_unassoc(hh, true);
        }
        if (h.iso) {
            store.set_hatch_iso(hh, true);
        }
    }
    {
        std::vector<ImageDef> defs;
        defs.reserve(doc.image_defs.size());
        for (const DocImageDef& d : doc.image_defs) {
            defs.push_back(ImageDef{d.source, d.bytes, d.pixel_w, d.pixel_h, 1});
        }
        store.set_image_def_table(std::move(defs));
    }
    for (const DocImage& im : doc.images) {
        const EntityHandle h =
            store.add_image(im.def, im.pos, im.width, im.height, im.rotation, own(im.props));
        if (ImageData* d = store.mutable_image(h)) {
            d->clipped = im.clipped;
            d->clip_u0 = im.clip_u0;
            d->clip_v0 = im.clip_v0;
            d->clip_u1 = im.clip_u1;
            d->clip_v1 = im.clip_v1;
        }
        if (!im.clip_polygon.empty()) {
            store.set_image_clip_polygon(h, im.clip_polygon);
        }
    }
    if (!doc.table_styles.empty()) {
        store.set_table_style_table(doc.table_styles);
    }
    store.set_current_table_style(doc.current_table_style);
    store.set_mleader_styles(doc.mleader_styles);
    store.set_custom_patterns(doc.patterns);
    store.set_current_mleader_style(doc.current_mleader_style);
    store.set_data_links(doc.data_links);
    for (const DocTable& t : doc.tables) {
        std::vector<TableCell> cells;
        cells.reserve(t.cells.size());
        for (const DocTableCell& c : t.cells) {
            TableCell tc;
            tc.str_offset = store.intern_string(c.text);
            tc.str_len = static_cast<std::uint32_t>(c.text.size());
            tc.span_cols = c.span_cols;
            tc.span_rows = c.span_rows;
            tc.align = c.align;
            cells.push_back(tc);
        }
        store.add_table(t.rows, t.cols, cells, t.col_widths, t.row_heights, t.pos, t.rotation,
                        t.style, t.has_title, t.has_header, own(t.props),
                        t.link < doc.data_links.size() ? t.link : std::uint16_t{0xFFFF});
    }
    for (const DocFcf& f : doc.fcfs) {
        store.add_fcf(f.cells, f.pos, f.rotation, f.style, own(f.props), f.overrides);
    }
    for (const DocDatum& d : doc.datums) {
        store.add_datum(d.letter, d.tip, d.pos, d.rotation, d.style, own(d.props), d.overrides);
    }
    for (const DocPoint& p : doc.points) {
        store.add_point(p.p, own(p.props));
    }
    for (const DocXline& x : doc.xlines) {
        store.add_xline(x.base, x.dir, x.ray, own(x.props));
    }
    // The multiline styles before the multilines that use them.
    store.set_mline_style_table(doc.mline_styles);
    store.set_current_mline_style(doc.current_mline_style);
    store.set_cmljust(doc.cmljust);
    store.set_cmlscale(doc.cmlscale);
    for (const DocMLine& m : doc.mlines) {
        store.add_mline(MLineData{m.vertices, m.breaks, m.style, m.scale, m.justification, m.closed, m.no_start_caps,
                                  m.no_end_caps, own(m.props)});
    }
    for (const DocEllipse& e : doc.ellipses) {
        store.set_celtscale(store.add_ellipse(e.center, e.major, e.ratio, e.start, e.end, own(e.props)), e.celtscale);
    }
    for (const DocLine& l : doc.lines) {
        store.set_celtscale(store.add_line(l.a, l.b, own(l.props)), l.celtscale);
    }
    for (const DocCircle& c : doc.circles) {
        store.set_celtscale(store.add_circle(c.center, c.radius, own(c.props)), c.celtscale);
    }
    for (const DocArc& a : doc.arcs) {
        store.set_celtscale(store.add_arc(a.center, a.radius, a.start_angle, a.end_angle, own(a.props)),
                            a.celtscale);
    }
    for (const DocPolyline& p : doc.polylines) {
        const EntityHandle ph =
            store.add_polyline(p.points, p.bulges, p.closed, own(p.props), p.widths, p.elevation, p.thickness);
        store.set_celtscale(ph, p.celtscale);
        store.set_polyline_ltype_gen(ph, p.ltype_gen);
        store.set_polyline_fit(ph, p.fit, p.frame);
        store.set_polyline_tangents(ph, p.tangents);
    }
    for (const DocSpline& s : doc.splines) {
        const EntityHandle sh = store.add_spline(s.control_points, s.degree, own(s.props), s.knots);
        if (!s.fit.empty()) {
            store.set_spline_fit(sh, s.fit);
        }
    }
    store.set_named_views(doc.views);
    store.set_layer_states(doc.layer_states);
    store.set_layer_filters(doc.layer_filters);
    store.set_linetypes(doc.linetypes);
    store.set_builtin_linetypes(doc.builtin_linetypes);
    store.set_vports(doc.vports, doc.vports_active);
    store.set_saved_vports(doc.saved_vports);
    store.set_units(doc.display_units);
    std::vector<EntityGroup> groups;
    for (const DocGroup& dg : doc.groups) {
        EntityGroup g;
        g.name = dg.name;
        g.description = dg.description;
        g.selectable = dg.selectable;
        for (const auto& [kind_raw, idx] : dg.members) {
            const auto kind = static_cast<EntityKind>(kind_raw);
            const std::vector<EntityHandle> hs = handles_of_kind(store, kind);
            if (idx < hs.size()) {
                g.members.push_back(hs[idx]);
            }
        }
        if (!g.members.empty()) {
            groups.push_back(std::move(g));
        }
    }
    store.set_groups(std::move(groups));
}

} // namespace musacad::core::io
