// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// DXF of AutoCAD Release 12 (AC1009), for the CNC, laser and older CAD programs that read
// nothing newer. R12 knows LINE, CIRCLE, ARC, POINT, POLYLINE, TEXT, SOLID and blocks with
// attributes; what else a drawing holds is written as those, looking the same.

#include "musacad/core/ellipse.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/native_kernel_2d.hpp"
#include "musacad/core/scene_snapshot.hpp"
#include "musacad/core/spline_eval.hpp"
#include "musacad/core/table.hpp"
#include "musacad/core/text/mtext.hpp"
#include "musacad/core/text/parse_double.hpp"
#include "musacad/core/text/text_frame.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace musacad::core::io {

namespace {

void code(std::string& s, int c, std::string_view value) {
    s += std::to_string(c);
    s += '\n';
    s += value;
    s += '\n';
}
void code_i(std::string& s, int c, long v) { code(s, c, std::to_string(v)); }
void code_d(std::string& s, int c, double v) {
    // Plain decimals: some of the readers R12 is written for know no exponents.
    if (!std::isfinite(v)) {
        v = 0.0;
    }
#if defined(MUSACAD_FORMAT_DOUBLE_FALLBACK)
    std::string t = format_double_g(v, std::numeric_limits<double>::max_digits10);
#else
    char buf[400];
    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed);
    std::string t(buf, static_cast<std::size_t>(ptr - buf));
#endif
    if (t.find_first_of(".eE") == std::string::npos) {
        t += ".0";
    }
    code(s, c, t);
}
void point(std::string& s, int c, Vec2 p, double z = 0.0) {
    code_d(s, c, p.x);
    code_d(s, c + 10, p.y);
    code_d(s, c + 20, z);
}

std::string upper(std::string_view in) {
    std::string out(in);
    for (char& c : out) {
        c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
    }
    return out;
}

/// Text on one line of the file in ASCII: anything else as \U+XXXX, which readers show as
/// the character whatever code page the file is in.
std::string ascii(std::string_view in) {
    std::string out;
    for (std::size_t i = 0; i < in.size();) {
        const auto c = static_cast<unsigned char>(in[i]);
        if (c < 0x80) {
            out += c < 0x20 ? ' ' : in[i];
            ++i;
            continue;
        }
        const std::size_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
        std::uint32_t cp = c & (n == 4 ? 0x07u : n == 3 ? 0x0Fu : 0x1Fu);
        bool ok = c >= 0xC2 && i + n <= in.size();
        for (std::size_t k = 1; ok && k < n; ++k) {
            const auto t = static_cast<unsigned char>(in[i + k]);
            ok = (t & 0xC0) == 0x80;
            cp = (cp << 6) | (t & 0x3Fu);
        }
        if (!ok || cp > 0xFFFF) {
            out += '?'; // not UTF-8, or a character \U+ has no four digits for
            i += ok ? n : 1;
            continue;
        }
        char buf[12];
        std::snprintf(buf, sizeof(buf), "\\U+%04X", cp);
        out += buf;
        i += n;
    }
    return out;
}

/// R12's names: up to 31 capital letters, digits, $, - and _. Each name gets one of its own.
class Names {
public:
    explicit Names(std::initializer_list<const char*> kept) {
        for (const char* k : kept) {
            map_[k] = k;
            used_.insert(k);
        }
    }
    const std::string& of(const std::string& name) {
        const std::string key = upper(name);
        if (const auto it = map_.find(key); it != map_.end()) {
            return it->second;
        }
        std::string made;
        for (const char c : key) {
            const auto u = static_cast<unsigned char>(c);
            if (u >= 0x80 && u < 0xC0) {
                continue; // the rest of a character already replaced
            }
            made += (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '$' || c == '-' || c == '_' ? c : '_';
        }
        if (made.empty()) {
            made = "_";
        }
        std::string free = made.substr(0, 31);
        for (int n = 1; used_.contains(free); ++n) {
            const std::string tail = "_" + std::to_string(n);
            free = made.substr(0, 31 - tail.size()) + tail;
        }
        changed_ = changed_ || free != key;
        used_.insert(free);
        return map_[key] = free;
    }
    [[nodiscard]] bool changed() const noexcept { return changed_; }

private:
    std::map<std::string, std::string> map_;
    std::set<std::string> used_;
    bool changed_ = false;
};

/// The colour of R12's 255 nearest to `c`. Black is 7, which prints black.
int nearest_aci(Rgb c) {
    if (c == Rgb{0, 0, 0} || c == Rgb{255, 255, 255}) {
        return 7;
    }
    int best = 7;
    long least = std::numeric_limits<long>::max();
    for (int i = 1; i <= 255; ++i) {
        const Rgb p = dxf_aci_to_rgb(i);
        const long r = static_cast<long>(p.r) - c.r;
        const long g = static_cast<long>(p.g) - c.g;
        const long b = static_cast<long>(p.b) - c.b;
        if (const long d = r * r + g * g + b * b; d < least) {
            least = d;
            best = i;
        }
    }
    return best;
}

constexpr std::uint8_t kConstantAttribute = 2;

class Writer {
public:
    Writer(const Document& doc, const IFontEngine* fonts, R12Conversions& done)
        : doc_(doc), fonts_(fonts), done_(done) {}

    std::string write() {
        // The entities first: the tables list the names they use.
        for (const DocBlockDef& b : doc_.block_defs) {
            block(b);
        }
        std::string blocks;
        blocks.swap(s_);
        in_block_ = false;
        model();
        std::string entities;
        entities.swap(s_);

        header();
        tables();
        code(s_, 0, "SECTION");
        code(s_, 2, "BLOCKS");
        s_ += blocks;
        code(s_, 0, "ENDSEC");
        code(s_, 0, "SECTION");
        code(s_, 2, "ENTITIES");
        s_ += entities;
        code(s_, 0, "ENDSEC");
        code(s_, 0, "EOF");
        done_.renamed = layers_.changed() || blocks_.changed();
        return std::move(s_);
    }

private:
    // --- properties ---------------------------------------------------------
    const std::string& layer_name(std::uint16_t i) {
        static const std::string zero = "0";
        return i < doc_.layers.size() ? layers_.of(doc_.layers[i].name) : zero;
    }
    void head(const char* type, const EntityProps& p, bool linetype = true) {
        code(s_, 0, type);
        code(s_, 8, layer_name(p.layer));
        if (linetype) {
            if (p.linetype_by_block()) {
                code(s_, 6, "BYBLOCK");
            } else if (!p.linetype_by_layer()) {
                code(s_, 6, linetype_name(p.linetype));
            }
        } else {
            code(s_, 6, "CONTINUOUS"); // its dashes are drawn
        }
        if (p.color_by_block()) {
            code_i(s_, 62, 0);
        } else if (!p.color_by_layer()) {
            code_i(s_, 62, nearest_aci(p.color));
        }
        if (!in_block_ && p.space() != 0) {
            code_i(s_, 67, 1);
        }
    }
    std::string linetype_name(Linetype t) {
        switch (t) {
        case Linetype::Continuous:
            return "CONTINUOUS";
        case Linetype::Dashed:
            return "DASHED";
        case Linetype::Center:
            return "CENTER";
        case Linetype::Hidden:
            return "HIDDEN";
        default:
            break;
        }
        const auto v = static_cast<std::size_t>(t);
        return v >= kFirstLoadedLinetype && v - kFirstLoadedLinetype < doc_.linetypes.size()
                   ? linetypes_.of(doc_.linetypes[v - kFirstLoadedLinetype].name)
                   : "CONTINUOUS";
    }

    // --- what R12 has -------------------------------------------------------
    void line(Vec2 a, Vec2 b, const EntityProps& p, bool linetype = true) {
        head("LINE", p, linetype);
        point(s_, 10, a);
        point(s_, 11, b);
    }
    void polyline(const DocPolyline& p, bool linetype = true) {
        const std::size_t n = p.points.size();
        if (n == 0) {
            return;
        }
        head("POLYLINE", p.props, linetype);
        code_i(s_, 66, 1);
        point(s_, 10, {0.0, 0.0}, p.elevation);
        if (p.thickness != 0.0) {
            code_d(s_, 39, p.thickness);
        }
        code_i(s_, 70, (p.closed ? 1 : 0) | (p.ltype_gen ? 128 : 0));
        for (std::size_t i = 0; i < n; ++i) {
            code(s_, 0, "VERTEX");
            code(s_, 8, layer_name(p.props.layer));
            point(s_, 10, p.points[i], p.elevation);
            if (p.widths.size() == 2 * n && (p.widths[2 * i] != 0.0 || p.widths[2 * i + 1] != 0.0)) {
                code_d(s_, 40, p.widths[2 * i]);
                code_d(s_, 41, p.widths[2 * i + 1]);
            }
            if (p.bulges.size() == n && p.bulges[i] != 0.0) {
                code_d(s_, 42, p.bulges[i]);
            }
        }
        code(s_, 0, "SEQEND");
        code(s_, 8, layer_name(p.props.layer));
    }
    void polyline(std::vector<Vec2> points, bool closed, const EntityProps& p, bool linetype = true) {
        DocPolyline out;
        out.points = std::move(points);
        out.closed = closed;
        out.props = p;
        polyline(out, linetype);
    }

    /// TEXT, ATTDEF or ATTRIB: `value` where `t` is. `measured` is what justifies it.
    void text_entity(const char* type, const DocText& t, std::string_view value, std::string_view measured,
                     const DocAttDef* att = nullptr) {
        const TextStyle* style = t.style < doc_.text_styles.size() ? &doc_.text_styles[t.style] : nullptr;
        const text::TextFrame f = text::frame_of(measured, t.justify, t.pos, t.align, t.height, t.rotation,
                                                 (style != nullptr ? style->width_factor : 1.0) * t.width_factor);
        const bool two = text::two_point(t.justify);
        head(type, t.props);
        point(s_, 10, two ? t.pos : f.origin);
        code_d(s_, 40, f.height);
        code(s_, 1, ascii(value));
        if (att != nullptr) {
            if (std::string_view(type) == "ATTDEF") {
                code(s_, 3, ascii(att->prompt));
            }
            code(s_, 2, tag(att->text.content));
            code_i(s_, 70, att->flags);
        }
        code_d(s_, 50, to_degrees(f.rotation));
        code_d(s_, 41, f.width_factor);
        if (style != nullptr && style->oblique != 0.0) {
            code_d(s_, 51, to_degrees(style->oblique));
        }
        code(s_, 7, style != nullptr ? styles_.of(style->name) : std::string("STANDARD"));
        if (style != nullptr && (style->backwards || style->upside_down)) {
            code_i(s_, 71, (style->backwards ? 2 : 0) | (style->upside_down ? 4 : 0));
        }
        int horizontal = 0;
        int vertical = 0;
        text::justify_to_dxf(t.justify, horizontal, vertical);
        code_i(s_, 72, horizontal);
        if (t.justify != 0) {
            point(s_, 11, two ? t.align : t.pos);
            if (vertical != 0) {
                code_i(s_, att != nullptr ? 74 : 73, vertical);
            }
        }
    }
    void plain_text(const DocText& t) {
        if (!t.content.empty()) {
            text_entity("TEXT", t, t.content, t.content);
        }
    }
    static std::string tag(std::string_view name) {
        std::string t = ascii(upper(name));
        std::replace(t.begin(), t.end(), ' ', '_');
        return t.empty() ? "_" : t;
    }

    void insert(const DocInsert& in) {
        const auto def = std::find_if(doc_.block_defs.begin(), doc_.block_defs.end(),
                                      [&](const DocBlockDef& b) { return b.name == in.block_name; });
        if (def == doc_.block_defs.end()) {
            return;
        }
        // A constant attribute is the block's own; the others go with the reference.
        const bool with = std::any_of(def->attdefs.begin(), def->attdefs.end(),
                                      [](const DocAttDef& a) { return (a.flags & kConstantAttribute) == 0; });
        head("INSERT", in.props);
        if (with) {
            code_i(s_, 66, 1);
        }
        code(s_, 2, blocks_.of(in.block_name));
        point(s_, 10, in.pos);
        code_d(s_, 41, in.scale_x);
        code_d(s_, 42, in.scale_y);
        code_d(s_, 43, 1.0);
        code_d(s_, 50, to_degrees(in.rotation));
        if (!with) {
            return;
        }
        const double cs = std::cos(in.rotation);
        const double sn = std::sin(in.rotation);
        const auto placed = [&](Vec2 p) {
            const Vec2 l{(p.x - def->base.x) * in.scale_x, (p.y - def->base.y) * in.scale_y};
            return Vec2{in.pos.x + l.x * cs - l.y * sn, in.pos.y + l.x * sn + l.y * cs};
        };
        for (const DocAttDef& a : def->attdefs) {
            if ((a.flags & kConstantAttribute) != 0) {
                continue;
            }
            std::string value = a.def;
            for (const DocAttrib& at : in.attribs) {
                if (at.tag == a.text.content) {
                    value = at.value;
                    break;
                }
            }
            DocText t = a.text;
            t.pos = placed(t.pos);
            t.align = placed(t.align);
            t.height *= std::abs(in.scale_y);
            t.rotation += in.rotation;
            if (std::abs(in.scale_y) > 1e-12) {
                t.width_factor *= std::abs(in.scale_x / in.scale_y);
            }
            t.props.set_space(in.props.space());
            if (in_block_ == false && t.props.color_by_block() && !in.props.color_by_block()) {
                t.props.set_color_by_layer(in.props.color_by_layer());
                t.props.color = in.props.color;
            }
            text_entity("ATTRIB", t, value, value, &a);
        }
        code(s_, 0, "SEQEND");
        code(s_, 8, layer_name(in.props.layer));
    }

    // --- what it has not ----------------------------------------------------
    void mtext(const DocMText& m) {
        ++done_.mtexts;
        const text::MTextLayout lay = text::layout_mtext(m.block, m.content, fonts_, m.font);
        for (const text::MTextLine& l : lay.lines) {
            DocText t;
            t.pos = l.origin;
            t.height = m.block.height;
            t.rotation = m.block.rotation;
            t.width_factor = m.block.width_factor;
            t.content = l.text;
            t.props = m.props;
            plain_text(t);
        }
    }
    void table(const DocTable& t) {
        ++done_.tables;
        TableData data;
        data.rows = t.rows;
        data.cols = t.cols;
        data.has_title = t.has_title;
        data.has_header = t.has_header;
        data.pos = t.pos;
        data.rotation = t.rotation;
        std::vector<TableCellView> cells;
        cells.reserve(t.cells.size());
        for (const DocTableCell& c : t.cells) {
            cells.push_back({c.text, c.span_cols, c.span_rows, c.align});
        }
        const TableStyle style = t.style < doc_.table_styles.size() ? doc_.table_styles[t.style] : TableStyle{};
        const TableGeometry g = compute_table_geometry(data, cells, t.col_widths, t.row_heights, style, Rgb{});
        const EntityProps borders = table_component_props(t.props, style, false);
        for (std::size_t k = 0; k + 1 < g.lines.size(); k += 2) {
            line(g.lines[k], g.lines[k + 1], borders);
        }
        const EntityProps labels = table_component_props(t.props, style, true);
        for (const TableTextLine& l : g.text_lines) {
            DocText label;
            label.pos = l.pos;
            label.height = l.height;
            label.rotation = g.rotation;
            label.content = l.text.empty() ? std::string() : l.text_source();
            label.props = labels;
            plain_text(label);
        }
    }

    /// The objects `add` puts in a drawing of their own, written as they are drawn: lines,
    /// chains of lines as polylines, filled areas as SOLIDs.
    template <class List, class Add>
    void as_drawn(const List& list, std::size_t& count, Add&& add) {
        // Alike objects together: the picture tells colours apart, not objects.
        std::map<std::tuple<std::uint16_t, std::uint8_t, bool>, std::vector<std::size_t>> groups;
        for (std::size_t i = 0; i < list.size(); ++i) {
            const EntityProps& p = list[i].props;
            groups[{p.layer, p.space(), p.color_by_block()}].push_back(i);
        }
        count += list.size();
        for (const auto& [key, members] : groups) {
            Document part;
            part.layers = doc_.layers;
            for (Layer& l : part.layers) {
                l.on = true;
                l.frozen = false;
            }
            part.text_styles = doc_.text_styles;
            part.dimstyles = doc_.dimstyles;
            part.mleader_styles = doc_.mleader_styles;
            part.mline_styles = doc_.mline_styles;
            part.patterns = doc_.patterns;
            part.linetypes = doc_.linetypes;
            part.builtin_linetypes = doc_.builtin_linetypes;
            part.display_units = doc_.display_units;
            for (const std::size_t i : members) {
                auto e = list[i];
                e.props.set_space(0);
                e.props.set_hidden(false);
                add(part, std::move(e));
            }
            GeometryStore store;
            populate_store(store, part);
            RenderSnapshot snap;
            build_render_snapshot(store, NativeKernel2D{}, snap, kDefaultTessTolerance, doc_.ltscale);

            EntityProps props;
            props.layer = std::get<0>(key);
            props.set_space(std::get<1>(key));
            const Rgb own = props.layer < doc_.layers.size() ? doc_.layers[props.layer].color : Rgb{255, 255, 255};
            const auto colour = [&](Rgb c) {
                if (std::get<2>(key)) {
                    props.set_color_by_block(true);
                } else {
                    props.set_color_by_layer(c == own);
                    props.color = c;
                }
            };
            for (const ColorBatch& b : snap.fill_batches) {
                colour(b.color);
                for (std::uint32_t v = b.first; v + 2 < b.first + b.count; v += 3) {
                    head("SOLID", props, false);
                    point(s_, 10, snap.fill_vertices[v]);
                    point(s_, 11, snap.fill_vertices[v + 1]);
                    point(s_, 12, snap.fill_vertices[v + 2]);
                    point(s_, 13, snap.fill_vertices[v + 2]);
                }
            }
            for (const ColorBatch& b : snap.line_batches) {
                colour(b.color);
                std::vector<Vec2> chain;
                const auto flush = [&] {
                    if (chain.size() == 2) {
                        line(chain[0], chain[1], props, false);
                    } else if (chain.size() > 2) {
                        const bool closed = chain.front() == chain.back();
                        if (closed) {
                            chain.pop_back();
                        }
                        polyline(chain, closed, props, false);
                    }
                    chain.clear();
                };
                for (std::uint32_t i = b.first; i < b.first + b.count; ++i) {
                    const Vec2 p = snap.line_vertices[2 * i];
                    const Vec2 q = snap.line_vertices[2 * i + 1];
                    if (chain.empty() || !(chain.back() == p)) {
                        flush();
                        chain.push_back(p);
                    }
                    chain.push_back(q);
                }
                flush();
            }
        }
    }

    void hatches(const std::vector<DocHatch>& all) {
        std::vector<DocHatch> drawn;
        for (const DocHatch& h : all) {
            if (h.pattern_name == "WIPEOUT") {
                ++done_.wipeouts;
            } else {
                drawn.push_back(h);
            }
        }
        as_drawn(drawn, done_.hatches, [](Document& d, DocHatch h) { d.hatches.push_back(std::move(h)); });
    }

    /// The lists a block and a drawing both have.
    template <class Doc>
    void common(const Doc& d) {
        hatches(d.hatches); // under the lines, as they are mostly drawn
        for (const DocLine& l : d.lines) {
            line(l.a, l.b, l.props);
        }
        for (const DocCircle& c : d.circles) {
            head("CIRCLE", c.props);
            point(s_, 10, c.center);
            code_d(s_, 40, c.radius);
        }
        for (const DocArc& a : d.arcs) {
            head("ARC", a.props);
            point(s_, 10, a.center);
            code_d(s_, 40, a.radius);
            code_d(s_, 50, to_degrees(a.start_angle));
            code_d(s_, 51, to_degrees(a.end_angle));
        }
        for (const DocPolyline& p : d.polylines) {
            polyline(p);
        }
        as_drawn(d.mlines, done_.mlines, [](Document& x, DocMLine m) { x.mlines.push_back(std::move(m)); });
        for (const DocText& t : d.texts) {
            plain_text(t);
        }
        for (const DocMText& m : d.mtexts) {
            mtext(m);
        }
        for (const DocAttDef& a : d.attdefs) {
            text_entity("ATTDEF", a.text, a.def, a.text.content, &a);
        }
        std::vector<DocInsert> clipped; // R12 has no clipping: the part that shows, as drawn
        for (const DocInsert& in : d.inserts) {
            if (in.clip && in.clip->on) {
                clipped.push_back(in);
            } else {
                insert(in);
            }
        }
        as_drawn(clipped, done_.clipped, [this](Document& x, DocInsert in) {
            if (x.block_defs.empty()) {
                x.block_defs = doc_.block_defs;
                x.mline_styles = doc_.mline_styles;
            }
            x.inserts.push_back(std::move(in));
        });
    }

    void block(const DocBlockDef& b) {
        const std::string name = upper(b.name);
        if (name == "*MODEL_SPACE" || name == "*PAPER_SPACE") {
            return;
        }
        in_block_ = true;
        const bool attributes = std::any_of(b.attdefs.begin(), b.attdefs.end(), [](const DocAttDef& a) {
            return (a.flags & kConstantAttribute) == 0;
        });
        code(s_, 0, "BLOCK");
        code(s_, 8, "0");
        code(s_, 2, blocks_.of(b.name));
        code_i(s_, 70, attributes ? 2 : 0);
        point(s_, 10, b.base);
        code(s_, 3, blocks_.of(b.name));
        common(b);
        code(s_, 0, "ENDBLK");
        code(s_, 8, "0");
    }

    void model() {
        common(doc_);
        for (const DocPoint& p : doc_.points) {
            head("POINT", p.props);
            point(s_, 10, p.p);
        }
        for (const DocEllipse& e : doc_.ellipses) {
            ++done_.curves;
            EllipseData d;
            d.center = e.center;
            d.major = e.major;
            d.ratio = e.ratio;
            d.start = e.start;
            d.end = e.end;
            std::vector<Vec2> pts;
            ellipse::tessellate(d, length(e.major) * 1e-4, pts);
            const bool full = ellipse::is_full(d);
            if (full && pts.size() > 1) {
                pts.pop_back();
            }
            polyline(std::move(pts), full, e.props);
        }
        for (const DocSpline& sp : doc_.splines) {
            ++done_.curves;
            std::vector<Vec2> pts;
            spline::tessellate(sp.control_points, sp.degree, pts, sp.knots);
            const bool closed = pts.size() > 3 && length(pts.front() - pts.back()) <= 1e-9 * (1.0 + length(pts.front()));
            if (closed) {
                pts.pop_back();
            }
            polyline(std::move(pts), closed, sp.props);
        }
        for (const DocTable& t : doc_.tables) {
            table(t);
        }
        as_drawn(doc_.dims, done_.dims, [](Document& d, DocDim x) { d.dims.push_back(std::move(x)); });
        as_drawn(doc_.leaders, done_.leaders, [](Document& d, DocLeader x) { d.leaders.push_back(std::move(x)); });
        as_drawn(doc_.mleaders, done_.leaders, [this](Document& d, DocMLeader x) {
            if (!x.content_block.empty() && d.block_defs.empty()) {
                d.block_defs = doc_.block_defs; // the blocks it shows
            }
            d.mleaders.push_back(std::move(x));
        });
        as_drawn(doc_.fcfs, done_.tolerances, [](Document& d, DocFcf x) { d.fcfs.push_back(std::move(x)); });
        as_drawn(doc_.datums, done_.tolerances, [](Document& d, DocDatum x) { d.datums.push_back(std::move(x)); });
        construction_lines();
        done_.images += doc_.images.size();
        done_.viewports += doc_.viewports.size();
    }

    /// XLINE and RAY have no end: written as lines that run past the drawing on every side.
    void construction_lines() {
        if (doc_.xlines.empty()) {
            return;
        }
        Vec2 lo = doc_.xlines.front().base;
        Vec2 hi = lo;
        const auto grow = [&](Vec2 p) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
        };
        if (has_extents()) {
            grow(min_);
            grow(max_);
        }
        for (const DocXline& x : doc_.xlines) {
            grow(x.base);
        }
        const double reach = std::max(2.0 * length(hi - lo), 1000.0);
        for (const DocXline& x : doc_.xlines) {
            ++done_.xlines;
            line(x.ray ? x.base : x.base - x.dir * reach, x.base + x.dir * reach, x.props);
        }
    }

    bool has_extents() {
        if (!measured_) {
            measured_ = true;
            Document plain = doc_;
            plain.xlines.clear();
            plain.groups.clear(); // their members are counted by place
            plain.active_space = 0;
            GeometryStore store;
            populate_store(store, plain);
            RenderSnapshot snap;
            build_render_snapshot(store, NativeKernel2D{}, snap, kDefaultTessTolerance, doc_.ltscale);
            bool any = false;
            const auto add = [&](const std::vector<Vec2>& v) {
                for (const Vec2& p : v) {
                    min_ = any ? Vec2{std::min(min_.x, p.x), std::min(min_.y, p.y)} : p;
                    max_ = any ? Vec2{std::max(max_.x, p.x), std::max(max_.y, p.y)} : p;
                    any = true;
                }
            };
            add(snap.points);
            add(snap.line_vertices);
            add(snap.fill_vertices);
            extents_ = any;
        }
        return extents_;
    }

    // --- header and tables --------------------------------------------------
    void header() {
        code(s_, 0, "SECTION");
        code(s_, 2, "HEADER");
        code(s_, 9, "$ACADVER");
        code(s_, 1, "AC1009");
        const auto at = [&](const char* name, Vec2 p, bool z) {
            code(s_, 9, name);
            code_d(s_, 10, p.x);
            code_d(s_, 20, p.y);
            if (z) {
                code_d(s_, 30, 0.0);
            }
        };
        const auto number = [&](const char* name, long v) {
            code(s_, 9, name);
            code_i(s_, 70, v);
        };
        at("$INSBASE", doc_.insbase, true);
        if (has_extents()) {
            at("$EXTMIN", min_, true);
            at("$EXTMAX", max_, true);
        }
        at("$LIMMIN", doc_.limits_min, false);
        at("$LIMMAX", doc_.limits_max, false);
        number("$LIMCHECK", doc_.limits_on ? 1 : 0);
        number("$FILLMODE", doc_.fillmode ? 1 : 0);
        code(s_, 9, "$LTSCALE");
        code_d(s_, 40, doc_.ltscale);
        number("$ATTMODE", doc_.attdisp == 0 ? 1 : doc_.attdisp == 1 ? 2 : 0);
        number("$PDMODE", doc_.pdmode);
        code(s_, 9, "$PDSIZE");
        code_d(s_, 40, doc_.pdsize);
        number("$LUNITS", static_cast<long>(doc_.display_units.linear));
        number("$LUPREC", doc_.display_units.linear_precision);
        number("$AUNITS", static_cast<long>(doc_.display_units.angular));
        number("$AUPREC", doc_.display_units.angular_precision);
        code(s_, 0, "ENDSEC");
    }

    void linetype(const std::string& name, std::string_view description, std::span<const double> dashes) {
        code(s_, 0, "LTYPE");
        code(s_, 2, name);
        code_i(s_, 70, 0);
        code(s_, 3, ascii(description));
        code_i(s_, 72, 65);
        const auto n = std::min<std::size_t>(dashes.size(), 12); // R12's most
        code_i(s_, 73, static_cast<long>(n));
        double total = 0.0;
        for (const double d : dashes.first(n)) {
            total += std::abs(d);
        }
        code_d(s_, 40, total);
        for (const double d : dashes.first(n)) {
            code_d(s_, 49, d);
        }
    }

    void tables() {
        const auto open = [&](const char* name, std::size_t n) {
            code(s_, 0, "TABLE");
            code(s_, 2, name);
            code_i(s_, 70, static_cast<long>(n));
        };
        code(s_, 0, "SECTION");
        code(s_, 2, "TABLES");

        // The built-in ones, or the drawing's own of the same name.
        std::map<std::string, std::pair<std::string, std::vector<double>>> types;
        types["CONTINUOUS"] = {"Solid line", {}};
        types["DASHED"] = {"Dashed", doc_.builtin_linetypes[0]};
        types["CENTER"] = {"Center", doc_.builtin_linetypes[1]};
        types["HIDDEN"] = {"Hidden", doc_.builtin_linetypes[2]};
        for (const LinetypeDef& d : doc_.linetypes) {
            types[linetypes_.of(d.name)] = {d.description, d.pattern};
        }
        open("LTYPE", types.size());
        for (const auto& [name, def] : types) {
            linetype(name, def.first, def.second);
        }
        code(s_, 0, "ENDTAB");

        open("LAYER", std::max<std::size_t>(doc_.layers.size(), 1));
        for (const Layer& l : doc_.layers) {
            code(s_, 0, "LAYER");
            code(s_, 2, layers_.of(l.name));
            code_i(s_, 70, (l.frozen ? 1 : 0) | (l.locked ? 4 : 0));
            const int aci = nearest_aci(l.color);
            code_i(s_, 62, l.on ? aci : -aci);
            code(s_, 6, linetype_name(l.linetype));
        }
        code(s_, 0, "ENDTAB");

        open("STYLE", std::max<std::size_t>(doc_.text_styles.size(), 1));
        const std::vector<TextStyle> standard(1);
        for (const TextStyle& t : doc_.text_styles.empty() ? standard : doc_.text_styles) {
            code(s_, 0, "STYLE");
            code(s_, 2, styles_.of(t.name));
            code_i(s_, 70, t.vertical ? 4 : 0);
            code_d(s_, 40, t.height);
            code_d(s_, 41, t.width_factor);
            code_d(s_, 50, to_degrees(t.oblique));
            code_i(s_, 71, (t.backwards ? 2 : 0) | (t.upside_down ? 4 : 0));
            code_d(s_, 42, t.height > 0.0 ? t.height : 2.5);
            code(s_, 3, "txt"); // R12 has no TrueType fonts
            code(s_, 4, "");
        }
        code(s_, 0, "ENDTAB");
        for (const char* none : {"VIEW", "UCS"}) {
            open(none, 0);
            code(s_, 0, "ENDTAB");
        }
        code(s_, 0, "ENDSEC");
    }

    const Document& doc_;
    const IFontEngine* fonts_;
    R12Conversions& done_;
    std::string s_;
    Names layers_{"0"};
    Names blocks_{};
    Names styles_{"STANDARD"};
    Names linetypes_{"CONTINUOUS", "DASHED", "CENTER", "HIDDEN", "BYLAYER", "BYBLOCK"};
    bool in_block_ = false;
    bool measured_ = false;
    bool extents_ = false;
    Vec2 min_{};
    Vec2 max_{};
};

} // namespace

std::string R12Conversions::summary() const {
    std::string turned;
    std::string left;
    const auto add = [](std::string& to, std::size_t n, const char* one, const char* many) {
        if (n != 0) {
            to += (to.empty() ? "" : ", ") + std::to_string(n) + " " + (n == 1 ? one : many);
        }
    };
    add(turned, curves, "spline or ellipse", "splines and ellipses");
    add(turned, hatches, "hatch", "hatches");
    add(turned, mtexts, "multiline text", "multiline texts");
    add(turned, dims, "dimension", "dimensions");
    add(turned, leaders, "leader", "leaders");
    add(turned, tolerances, "tolerance or datum", "tolerances and datums");
    add(turned, tables, "table", "tables");
    add(turned, mlines, "multiline", "multilines");
    add(turned, xlines, "construction line", "construction lines");
    add(turned, clipped, "clipped block reference", "clipped block references");
    add(left, images, "image", "images");
    add(left, wipeouts, "wipeout", "wipeouts");
    add(left, viewports, "viewport", "viewports");
    std::string out;
    if (!turned.empty()) {
        out += "; converted to lines, polylines, solids and text: " + turned;
    }
    if (!left.empty()) {
        out += "; left out: " + left;
    }
    if (renamed) {
        out += "; some names were changed to ones R12 allows";
    }
    return out;
}

std::string serialize_dxf_r12(const Document& doc, R12Conversions& done, const IFontEngine* fonts) {
    return Writer(doc, fonts, done).write();
}

} // namespace musacad::core::io
