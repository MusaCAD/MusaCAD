// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/block_resolve.hpp"
#include "musacad/core/polyline_width.hpp"
#include "musacad/core/text/text_frame.hpp"

#include <algorithm>
#include <cmath>

#include "musacad/core/geometry_store.hpp"
#include "musacad/core/hatch.hpp"
#include "musacad/core/hatch_pattern.hpp"
#include "musacad/core/math/mat3.hpp"
#include "musacad/core/math/math.hpp"
#include "musacad/core/mline.hpp"
#include "musacad/core/text/mtext.hpp"
#include "musacad/core/text/stroke_font.hpp"
#include "musacad/core/text/text_codes.hpp"

namespace musacad::core {

namespace {

constexpr std::size_t kMaxCurveSegments = 4096;

Mat3 insert_matrix(const InsertData& ins, Vec2 base) {
    // Place the definition's base point at the reference's insertion point.
    return clip::placement(ins.pos, ins.scale_x, ins.scale_y, ins.rotation, base);
}

/// XCLIP: of what a reference drew (the segments and fills from these places on), only the
/// part inside its boundary stays.
void apply_clip(const InsertClip* clip, const Mat3& placed, std::vector<InsertSeg>& out, std::size_t segs,
                std::vector<InsertFill>* fills, std::size_t first_fill, std::vector<PlacedText>* texts,
                std::size_t first_text) {
    if (clip == nullptr || !clip->on || clip->boundary.size() < 3) {
        return;
    }
    std::vector<Vec2> boundary;
    boundary.reserve(clip->boundary.size());
    for (const Vec2& p : clip->boundary) {
        boundary.push_back(placed.transform_point(p));
    }
    clip::clip_segments(boundary, out, segs);
    if (fills != nullptr) {
        clip::clip_fills(boundary, *fills, first_fill);
    }
    if (texts != nullptr && texts->size() > first_text) {
        // A text is in or out by its middle.
        const clip::Region region(boundary);
        texts->erase(std::remove_if(texts->begin() + static_cast<std::ptrdiff_t>(first_text), texts->end(),
                                    [&](const PlacedText& t) { return !region.holds(t.middle()); }),
                     texts->end());
    }
}

std::size_t curve_segments(double radius, double sweep_abs, double tolerance) {
    sweep_abs = std::abs(sweep_abs);
    if (radius <= 0.0 || sweep_abs <= 0.0) {
        return 1;
    }
    double max_step = kHalfPi;
    if (tolerance > 0.0 && tolerance < radius) {
        max_step = 2.0 * std::acos(1.0 - tolerance / radius);
    }
    if (!(max_step > 0.0)) {
        max_step = kHalfPi;
    }
    const auto n = static_cast<std::size_t>(std::ceil(sweep_abs / max_step));
    return std::clamp(n, std::size_t{1}, kMaxCurveSegments);
}

/// Resolve a block member's effective props against the store: ByBlock takes the placing
/// reference's resolved props, as does ByLayer on layer 0 (AutoCAD's "draw on layer 0,
/// coloured by the reference"). Members with explicit layers/overrides keep their own.
ResolvedProps member_props(const GeometryStore& store, const EntityProps& mp,
                           const ResolvedProps& inherited) {
    const Layer* ml = store.layer(mp.layer);
    ResolvedProps r = resolve(mp, ml != nullptr ? *ml : Layer{});
    const bool on_zero = mp.layer == 0;
    if (mp.color_by_block() || (on_zero && mp.color_by_layer())) {
        r.color = inherited.color;
    }
    if (mp.lineweight_by_block() || (on_zero && mp.lineweight_by_layer())) {
        r.lineweight = inherited.lineweight;
    }
    if (mp.linetype_by_block() || (on_zero && mp.linetype_by_layer())) {
        r.linetype = inherited.linetype;
    }
    return r;
}

void emit_pairs_transformed(const Mat3& m, const std::vector<Vec2>& local_pairs,
                            const ResolvedProps& rp, std::vector<InsertSeg>& out) {
    // local_pairs holds 2 Vec2 per segment (stroke-font / dimension convention).
    for (std::size_t i = 0; i + 1 < local_pairs.size(); i += 2) {
        out.push_back(InsertSeg{m.transform_point(local_pairs[i]),
                                m.transform_point(local_pairs[i + 1]), rp.color, rp.lineweight,
                                rp.linetype});
    }
}

void emit_polyline_transformed(const Mat3& m, const std::vector<Vec2>& local_chain,
                               const ResolvedProps& rp, std::vector<InsertSeg>& out) {
    // local_chain is a connected run (consecutive points = segments); transform each
    // and emit as pairs so distinct primitives never join.
    for (std::size_t i = 1; i < local_chain.size(); ++i) {
        out.push_back(InsertSeg{m.transform_point(local_chain[i - 1]),
                                m.transform_point(local_chain[i]), rp.color, rp.lineweight,
                                rp.linetype});
    }
}

/// Whether a block member can be seen (a hatch boundary takes only what shows): not on a layer
/// that is off or frozen, and not hidden. A member on layer 0 shows with the reference.
bool member_shows(const GeometryStore& store, const EntityProps& mp) {
    if (mp.hidden()) {
        return false;
    }
    if (mp.layer == 0) {
        return true;
    }
    const Layer* l = store.layer(mp.layer);
    return l == nullptr || (l->on && !l->frozen);
}

void emit_block(const GeometryStore& store, const BlockContent& bc, const Mat3& xform,
                const ResolvedProps& inherited, double tol, int depth,
                const std::vector<std::string>* values, std::vector<InsertSeg>& out,
                std::vector<InsertFill>* fills, std::vector<PlacedText>* texts, bool boundary = false);

void emit_block(const GeometryStore& store, const BlockContent& bc, const Mat3& xform,
                const ResolvedProps& inherited, double tol, int depth,
                const std::vector<std::string>* values, std::vector<InsertSeg>& out,
                std::vector<InsertFill>* fills, std::vector<PlacedText>* texts, bool boundary) {
    for (const LineData& l : bc.lines) {
        if (boundary && !member_shows(store, l.props)) {
            continue;
        }
        const ResolvedProps rp = member_props(store, l.props, inherited);
        out.push_back(InsertSeg{xform.transform_point(l.a), xform.transform_point(l.b), rp.color,
                                rp.lineweight, rp.linetype});
    }
    std::vector<Vec2> chain;
    std::vector<Vec2> band;
    for (const CircleData& c : bc.circles) {
        if (boundary && !member_shows(store, c.props)) {
            continue;
        }
        const ResolvedProps rp = member_props(store, c.props, inherited);
        const std::size_t n = curve_segments(c.radius, kTwoPi, tol);
        chain.clear();
        for (std::size_t i = 0; i <= n; ++i) {
            const double a = static_cast<double>(i) / static_cast<double>(n) * kTwoPi;
            chain.push_back({c.center.x + c.radius * std::cos(a), c.center.y + c.radius * std::sin(a)});
        }
        emit_polyline_transformed(xform, chain, rp, out);
    }
    for (const ArcData& arc : bc.arcs) {
        if (boundary && !member_shows(store, arc.props)) {
            continue;
        }
        const ResolvedProps rp = member_props(store, arc.props, inherited);
        double sweep = arc.end_angle - arc.start_angle;
        while (sweep < 0.0) {
            sweep += kTwoPi;
        }
        if (sweep <= 0.0) {
            sweep = kTwoPi;
        }
        const std::size_t n = curve_segments(arc.radius, sweep, tol);
        chain.clear();
        for (std::size_t i = 0; i <= n; ++i) {
            const double a = arc.start_angle + sweep * (static_cast<double>(i) / static_cast<double>(n));
            chain.push_back(
                {arc.center.x + arc.radius * std::cos(a), arc.center.y + arc.radius * std::sin(a)});
        }
        emit_polyline_transformed(xform, chain, rp, out);
    }
    for (const BlockPolyline& pl : bc.polylines) {
        if (boundary && !member_shows(store, pl.props)) {
            continue;
        }
        const ResolvedProps rp = member_props(store, pl.props, inherited);
        if (pl.verts.empty()) {
            continue;
        }
        const std::size_t nv = pl.verts.size();
        const std::size_t segs = (pl.closed && nv >= 2) ? nv : nv - 1;
        chain.clear();
        chain.push_back(pl.verts[0]);
        for (std::size_t i = 0; i < segs; ++i) {
            const Vec2 p0 = pl.verts[i];
            const Vec2 p1 = pl.verts[(i + 1) % nv];
            const double b = pl.bulges.empty() ? 0.0 : pl.bulges[i];
            if (b == 0.0) {
                chain.push_back(p1);
                continue;
            }
            // Bulge arc: b = tan(theta/4). Sample it as a sub-chain.
            const double chord = distance(p0, p1);
            if (chord < 1e-12) {
                chain.push_back(p1);
                continue;
            }
            const double theta = 4.0 * std::atan(b);
            const double radius = chord / (2.0 * std::sin(std::abs(theta) / 2.0));
            const Vec2 mid = (p0 + p1) * 0.5;
            const Vec2 dir = (p1 - p0) / chord;
            const Vec2 nrm{-dir.y, dir.x};
            const double h = radius * std::cos(std::abs(theta) / 2.0);
            const Vec2 center = mid + nrm * (b > 0.0 ? h : -h);
            const double a0 = std::atan2(p0.y - center.y, p0.x - center.x);
            const std::size_t m = curve_segments(radius, theta, tol);
            for (std::size_t k = 1; k <= m; ++k) {
                const double a = a0 + theta * (static_cast<double>(k) / static_cast<double>(m));
                chain.push_back({center.x + radius * std::cos(a), center.y + radius * std::sin(a)});
            }
            chain.back() = p1; // land exactly
        }
        emit_polyline_transformed(xform, chain, rp, out);
        if (!boundary && pl.widths.size() == 2 * nv && pline::has_width(pl.widths)) {
            // The band, built in the block's own coordinates and placed like the rest.
            band.clear();
            if (fills != nullptr && store.fillmode()) {
                pline::band_triangles(pl.verts, pl.bulges, pl.widths, pl.closed, tol, band);
                for (std::size_t i = 0; i + 2 < band.size(); i += 3) {
                    fills->push_back(InsertFill{xform.transform_point(band[i]),
                                                xform.transform_point(band[i + 1]),
                                                xform.transform_point(band[i + 2]), rp.color});
                }
            } else {
                pline::band_outline(pl.verts, pl.bulges, pl.widths, pl.closed, tol, band);
                emit_pairs_transformed(xform, band, rp, out);
            }
        }
    }
    // Hatches: filled in the block's frame and placed like the rest; a line pattern's
    // segments are made in the block's frame too, so they turn and scale with the block.
    std::vector<Vec2> htris;
    std::vector<hatch::Segment> hsegs;
    for (const BlockHatch& bh : bc.hatches) {
        if (boundary) {
            break; // a fill is not an edge
        }
        const ResolvedProps rp = member_props(store, bh.props, inherited);
        if (bh.pattern_name == "WIPEOUT") {
            continue; // a mask has nothing of its own to draw
        }
        if (bh.pattern_name == "SOLID" || hatch::is_gradient(bh.pattern_name)) {
            if (fills == nullptr || !store.fillmode()) {
                continue;
            }
            htris.clear();
            hatch::triangulate_filled(bh.loops, htris);
            for (std::size_t i = 0; i + 2 < htris.size(); i += 3) {
                fills->push_back(InsertFill{xform.transform_point(htris[i]), xform.transform_point(htris[i + 1]),
                                            xform.transform_point(htris[i + 2]), rp.color});
            }
            continue;
        }
        const hatch::Pattern* pat = store.pattern(bh.pattern_name);
        if (pat == nullptr || !store.fillmode()) {
            continue;
        }
        const bool iso_size = bh.iso && pat == hatch::builtin_pattern(bh.pattern_name) &&
                              bh.pattern_name != "_USER" && bh.pattern_name != "_USERDOUBLE";
        hsegs.clear();
        hatch::generate_pattern_segments(bh.loops, *pat,
                                         iso_size ? bh.pattern_scale * hatch::kIsoPatternFactor : bh.pattern_scale,
                                         bh.pattern_angle, bh.pattern_origin, hsegs);
        for (const hatch::Segment& sg : hsegs) {
            out.push_back(InsertSeg{xform.transform_point(sg.a), xform.transform_point(sg.b), rp.color,
                                    rp.lineweight, Linetype::Continuous});
        }
    }
    // Multilines, as in model space: each element in its colour and linetype (ByLayer the
    // multiline's layer's, ByBlock the multiline's own), the caps and joints in the
    // multiline's, the fill under them -- worked out in the block's frame and placed.
    for (const MLineData& m : bc.mlines) {
        if (boundary) {
            break;
        }
        static const MLineStyle kStandard{};
        const MLineStyle* st = store.mline_style(m.style);
        const MLineStyle& style = st != nullptr ? *st : kStandard;
        const ResolvedProps rp = member_props(store, m.props, inherited);
        EntityProps layer_props = m.props;
        layer_props.flags |= EntityProps::kColorByLayer | EntityProps::kLinetypeByLayer;
        const ResolvedProps by_layer = member_props(store, layer_props, inherited);
        const auto color_of = [&](std::uint8_t mode, Rgb own) {
            return mode == 0 ? own : mode == 1 ? by_layer.color : rp.color;
        };
        const mline::Geometry g = mline::geometry(m, style);
        if (fills != nullptr && store.fillmode()) {
            const Rgb fc = color_of(style.fill_mode, style.fill_color);
            for (std::size_t i = 0; i + 2 < g.fill.size(); i += 3) {
                fills->push_back(InsertFill{xform.transform_point(g.fill[i]), xform.transform_point(g.fill[i + 1]),
                                            xform.transform_point(g.fill[i + 2]), fc});
            }
        }
        for (const mline::Geometry::Piece& p : g.pieces) {
            const MLineElement& el = style.elements[p.element];
            const Linetype lt = el.linetype_mode == 0   ? el.linetype
                                : el.linetype_mode == 1 ? by_layer.linetype
                                                        : rp.linetype;
            out.push_back(InsertSeg{xform.transform_point(p.a), xform.transform_point(p.b),
                                    color_of(el.color_mode, el.color), rp.lineweight, lt});
        }
        emit_pairs_transformed(xform, g.caps, rp, out);
    }
    // A text as a string, where it lands.
    const auto keep_text = [&](std::string s, Vec2 origin, double width, double height, double rotation,
                               const text::TextFrame* frame = nullptr) {
        PlacedText p = placed_text(std::move(s), origin, width, height, rotation);
        if (frame != nullptr && frame->gen != 0) {
            Vec2 box[3] = {p.origin, p.origin + p.along, p.origin + p.up}; // turned over like the letters
            frame->flip(box, 3);
            p.origin = box[0];
            p.along = box[1] - box[0];
            p.up = box[2] - box[0];
        }
        p.origin = xform.transform_point(p.origin);
        p.along = xform.transform_vector(p.along);
        p.up = xform.transform_vector(p.up);
        texts->push_back(std::move(p));
    };
    std::vector<Vec2> tseg;
    for (const BlockText& t : bc.texts) {
        if (boundary && !member_shows(store, t.props)) {
            continue;
        }
        const ResolvedProps rp = member_props(store, t.props, inherited);
        const text::TextFrame f = text::frame_of(t.content, t.justify, t.pos, t.align, t.height,
                                                 t.rotation, t.width_factor, t.gen);
        tseg.clear();
        // Expand control codes at render time, like the top-level TEXT path (block MTEXT goes
        // through layout_mtext, which already substitutes).
        const std::string drawn = text::substitute_text(t.content);
        text::append_text_segments(drawn, f.origin, f.height, f.rotation, text::Justify::Left, tseg);
        if (texts != nullptr) {
            keep_text(drawn, f.origin, text::text_width(drawn, f.height) * f.width_factor, f.height, f.rotation, &f);
        }
        if (!boundary) {
            text::apply_text_style(tseg, f.origin, f.rotation, f.width_factor, 0.0);
            f.flip(tseg.data(), tseg.size());
            emit_pairs_transformed(xform, tseg, rp, out);
        }
    }
    // Attributes: the insert's value (or the definition's default) drawn where the
    // ATTDEF sits. ATTDISP overrides every attribute's own Invisible mode.
    const std::uint8_t disp = store.attdisp();
    for (std::size_t i = 0; i < bc.attdefs.size(); ++i) {
        const BlockAttDef& a = bc.attdefs[i];
        const bool invisible = (a.flags & kAttInvisible) != 0;
        if (disp == 2 || (disp == 0 && invisible)) {
            continue;
        }
        const std::string_view value = (values != nullptr && i < values->size())
                                           ? std::string_view((*values)[i])
                                           : std::string_view(a.def);
        if (value.empty()) {
            continue;
        }
        if (boundary && !member_shows(store, a.text.props)) {
            continue;
        }
        const ResolvedProps rp = member_props(store, a.text.props, inherited);
        // The value is what is justified, where the definition's tag was.
        const text::TextFrame f = text::frame_of(value, a.text.justify, a.text.pos, a.text.align,
                                                 a.text.height, a.text.rotation, a.text.width_factor, a.text.gen);
        tseg.clear();
        const std::string drawn = text::substitute_text(value);
        text::append_text_segments(drawn, f.origin, f.height, f.rotation, text::Justify::Left, tseg);
        if (texts != nullptr) {
            keep_text(drawn, f.origin, text::text_width(drawn, f.height) * f.width_factor, f.height, f.rotation, &f);
        }
        if (!boundary) {
            text::apply_text_style(tseg, f.origin, f.rotation, f.width_factor, 0.0);
            f.flip(tseg.data(), tseg.size());
            emit_pairs_transformed(xform, tseg, rp, out);
        }
    }
    for (const BlockMText& mt : bc.mtexts) {
        if (boundary && !member_shows(store, mt.props)) {
            continue;
        }
        const ResolvedProps rp = member_props(store, mt.props, inherited);
        const text::MTextLayout lay = text::layout_mtext(mt.block, mt.content);
        if (texts != nullptr) {
            for (const text::MTextLine& line : lay.lines) {
                keep_text(line.text, line.origin, line.width, line.height, mt.block.rotation);
            }
        }
        if (boundary) {
            continue; // the lines' boxes are kept; the strokes are not edges
        }
        if (lay.colors.empty()) {
            emit_pairs_transformed(xform, lay.segments, rp, out);
            continue;
        }
        // The runs a format code colours, in their colours.
        std::size_t seg = 0;
        std::vector<Vec2> part;
        const auto emit = [&](std::size_t s0, std::size_t s1, const ResolvedProps& p) {
            if (s1 > s0) {
                part.assign(lay.segments.begin() + static_cast<std::ptrdiff_t>(s0),
                            lay.segments.begin() + static_cast<std::ptrdiff_t>(s1));
                emit_pairs_transformed(xform, part, p, out);
            }
        };
        for (const text::MTextColorSpan& span : lay.colors) {
            emit(seg, span.seg_begin, rp);
            ResolvedProps own = rp;
            own.color = span.color;
            emit(span.seg_begin, span.seg_end, own);
            seg = span.seg_end;
        }
        emit(seg, lay.segments.size(), rp);
    }
    if (depth + 1 >= kMaxBlockDepth) {
        return; // nesting guard: stop composing deeper
    }
    for (const BlockInsert& nested : bc.inserts) {
        const BlockDef* bd = store.block(nested.block);
        if (bd == nullptr || (boundary && !member_shows(store, nested.props))) {
            continue; // dangling nested reference -- skip, stay consistent
        }
        const ResolvedProps inh = member_props(store, nested.props, inherited);
        const Mat3 placed = xform * insert_matrix(nested, bd->base);
        const std::size_t segs = out.size();
        const std::size_t first_fill = fills != nullptr ? fills->size() : 0;
        const std::size_t first_text = texts != nullptr ? texts->size() : 0;
        emit_block(store, bd->content, placed, inh, tol, depth + 1, &nested.attribs, out, fills, texts, boundary);
        apply_clip(nested.clip.get(), placed, out, segs, fills, first_fill, texts, first_text);
    }
}

} // namespace

void resolve_insert(const GeometryStore& store, const InsertData& ins, double tolerance,
                    std::vector<InsertSeg>& out, std::vector<InsertFill>* fills, std::vector<PlacedText>* texts) {
    const BlockDef* bd = store.block(ins.block);
    if (bd == nullptr) {
        return; // dangling reference -- nothing to draw, store stays consistent
    }
    const Layer* il = store.layer(ins.props.layer);
    const ResolvedProps inherited = resolve(ins.props, il != nullptr ? *il : Layer{});
    const std::vector<std::string> values = store.insert_attribs(ins);
    const Mat3 placed = insert_matrix(ins, bd->base);
    const std::size_t segs = out.size();
    const std::size_t first_fill = fills != nullptr ? fills->size() : 0;
    const std::size_t first_text = texts != nullptr ? texts->size() : 0;
    emit_block(store, bd->content, placed, inherited, tolerance, 0, &values, out, fills, texts);
    apply_clip(store.clip_of(ins).get(), placed, out, segs, fills, first_fill, texts, first_text);
}

void resolve_block_shape(const GeometryStore& store, std::uint16_t block, double scale, double tolerance,
                         std::vector<InsertSeg>& out) {
    const BlockDef* bd = store.block(block);
    if (bd == nullptr) {
        return;
    }
    const std::vector<std::string> none(bd->content.attdefs.size()); // an empty value draws nothing
    const Mat3 transform = Mat3::scale({scale, scale}) * Mat3::translation({-bd->base.x, -bd->base.y});
    emit_block(store, bd->content, transform, ResolvedProps{}, tolerance, 0, &none, out, nullptr, nullptr);
}

void resolve_insert_boundary(const GeometryStore& store, const InsertData& ins, double tolerance,
                             std::vector<InsertSeg>& out, std::vector<PlacedText>& texts) {
    const BlockDef* bd = store.block(ins.block);
    if (bd == nullptr) {
        return;
    }
    const Layer* il = store.layer(ins.props.layer);
    const ResolvedProps inherited = resolve(ins.props, il != nullptr ? *il : Layer{});
    const std::vector<std::string> values = store.insert_attribs(ins);
    const Mat3 placed = insert_matrix(ins, bd->base);
    const std::size_t segs = out.size();
    const std::size_t first_text = texts.size();
    emit_block(store, bd->content, placed, inherited, tolerance, 0, &values, out, nullptr, &texts, true);
    apply_clip(store.clip_of(ins).get(), placed, out, segs, nullptr, 0, &texts, first_text);
}

void resolve_block_boundary(const GeometryStore& store, std::uint16_t block, double tolerance,
                            std::vector<InsertSeg>& out, std::vector<PlacedText>& texts) {
    const BlockDef* bd = store.block(block);
    if (bd == nullptr) {
        return;
    }
    emit_block(store, bd->content, Mat3::translation({-bd->base.x, -bd->base.y}), ResolvedProps{}, tolerance, 0,
               nullptr, out, nullptr, &texts, true);
}

} // namespace musacad::core
