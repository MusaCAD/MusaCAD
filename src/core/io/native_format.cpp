// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/annotation.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/io/file_writer.hpp"

#include "musacad/core/text/parse_double.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <charconv>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace musacad::core::io {

namespace {

void append_double(std::string& s, double v) {
#if defined(MUSACAD_FORMAT_DOUBLE_FALLBACK)
    s += format_double_g(v, std::numeric_limits<double>::max_digits10);
#else
    char buf[40];
    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v);
    s.append(buf, ptr);
#endif
}
void append_vec(std::string& s, Vec2 v) {
    append_double(s, v.x);
    s += ' ';
    append_double(s, v.y);
}
void append_uint(std::string& s, std::uint64_t v) { s += std::to_string(v); }

// " layer flags cr cg cb linetype lineweight" -- the 7-int property tail (v2).
void append_props(std::string& s, const EntityProps& p) {
    const std::uint64_t fields[7] = {p.layer,           p.flags,
                                     p.color.r,         p.color.g,
                                     p.color.b,         static_cast<std::uint64_t>(p.linetype),
                                     p.lineweight};
    for (std::uint64_t f : fields) {
        s += ' ';
        append_uint(s, f);
    }
}

// The DimOverrides block (mask + all values => lossless). Appended to DIM and (v13+)
// LEADER/MLEADER records. Its PRESENCE is detected by token count; its WIDTH is keyed
// to the format version -- 15 fields through v15, 16 from v16 (text_fit). Widening the
// shared block rather than bolting text_fit onto the DIM record alone keeps
// append_overrides/parse_overrides the single definition of what an override block is.
void append_overrides(std::string& s, const DimOverrides& o) {
    s += ' ';
    append_uint(s, o.mask);
    s += ' ';
    append_uint(s, o.arrow_type);
    s += ' ';
    append_uint(s, o.precision);
    s += ' ';
    append_uint(s, o.text_vpos >= 2 ? o.text_vpos : (o.text_above ? 1 : 0)); // DIMTAD; 0 and 1 as before
    s += ' ';
    append_double(s, o.text_height);
    s += ' ';
    append_double(s, o.arrow_size);
    for (const Rgb& c : {o.dim_color, o.ext_color, o.text_color}) {
        s += ' ';
        append_uint(s, c.r);
        s += ' ';
        append_uint(s, c.g);
        s += ' ';
        append_uint(s, c.b);
    }
    s += ' ';
    append_uint(s, o.text_fit); // v16
}

// Base64, for the embedded-image payload. The format is line-oriented, so the encoded
// text is chunked across lines and reassembled on read.
constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64_encode(const std::vector<std::uint8_t>& in) {
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < in.size(); i += 3) {
        const unsigned b0 = in[i];
        const unsigned b1 = i + 1 < in.size() ? in[i + 1] : 0u;
        const unsigned b2 = i + 2 < in.size() ? in[i + 2] : 0u;
        const unsigned v = (b0 << 16) | (b1 << 8) | b2;
        out += kB64[(v >> 18) & 0x3F];
        out += kB64[(v >> 12) & 0x3F];
        out += i + 1 < in.size() ? kB64[(v >> 6) & 0x3F] : '=';
        out += i + 2 < in.size() ? kB64[v & 0x3F] : '=';
    }
    return out;
}

int b64_value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/// Decodes base64, rejecting any stray character rather than silently skipping it --
/// a corrupt payload must fail the load, not produce a garbled image.
bool base64_decode(std::string_view in, std::vector<std::uint8_t>& out) {
    unsigned acc = 0;
    int bits = 0;
    for (const char c : in) {
        if (c == '=') {
            break;
        }
        const int v = b64_value(c);
        if (v < 0) {
            return false;
        }
        acc = (acc << 6) | static_cast<unsigned>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((acc >> bits) & 0xFF));
        }
    }
    return true;
}

std::vector<std::string_view> tokenize(std::string_view line) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) {
            ++i;
        }
        const std::size_t start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') {
            ++i;
        }
        if (i > start) {
            out.push_back(line.substr(start, i - start));
        }
    }
    return out;
}

bool to_double(std::string_view t, double& out) {
    return parse_double_all(t, out);
}
bool to_uint(std::string_view t, std::uint64_t& out) {
    const auto [ptr, ec] = std::from_chars(t.data(), t.data() + t.size(), out);
    return ec == std::errc{} && ptr == t.data() + t.size();
}

bool to_hex(std::string_view t, std::uint64_t& out) {
    const auto [ptr, ec] = std::from_chars(t.data(), t.data() + t.size(), out, 16);
    return ec == std::errc{} && ptr == t.data() + t.size();
}
void append_hex(std::string& s, std::uint64_t v) {
    char buf[20];
    const auto end = std::to_chars(buf, buf + sizeof(buf), v, 16).ptr;
    s.append(buf, end);
}

// Content is stored on one physical line; preserve both line breaks and literal escapes.
std::string escape(std::string_view in, bool carriage_returns = false) {
    std::string out;
    for (const char c : in) {
        if (c == '\r' && carriage_returns) {
            out += "\\r";
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\\') {
            out += "\\\\";
        } else {
            out += c;
        }
    }
    return out;
}

// Reverse of the single-line content escaping (\n -> newline, \\ -> backslash).
std::string unescape(std::string_view in, bool carriage_returns = false) {
    std::string o;
    o.reserve(in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '\\' && i + 1 < in.size()) {
            const char c = in[i + 1];
            if (c == 'r' && carriage_returns) {
                o += '\r';
                ++i;
                continue;
            }
            if (c == 'n') {
                o += '\n';
                ++i;
                continue;
            }
            if (c == '\\') {
                o += '\\';
                ++i;
                continue;
            }
        }
        o += in[i];
    }
    return o;
}

bool parse_doubles(const std::vector<std::string_view>& tok, std::size_t start, std::size_t n,
                   std::vector<double>& out) {
    if (start + n > tok.size()) {
        return false;
    }
    for (std::size_t i = 0; i < n; ++i) {
        double d = 0.0;
        if (!to_double(tok[start + i], d)) {
            return false;
        }
        out.push_back(d);
    }
    return true;
}

// Parses the 7-int property tail at token `start`. Returns false on shortage.
bool parse_props(const std::vector<std::string_view>& tok, std::size_t start, EntityProps& out) {
    std::uint64_t v[7];
    if (start + 7 > tok.size()) {
        return false;
    }
    for (std::size_t i = 0; i < 7; ++i) {
        if (!to_uint(tok[start + i], v[i])) {
            return false;
        }
    }
    out.layer = static_cast<std::uint16_t>(v[0]);
    out.flags = static_cast<std::uint8_t>(v[1]);
    out.color = {static_cast<std::uint8_t>(v[2]), static_cast<std::uint8_t>(v[3]),
                 static_cast<std::uint8_t>(v[4])};
    out.linetype = static_cast<Linetype>(v[5]);
    out.lineweight = static_cast<std::uint8_t>(v[6]);
    return true;
}

// Parse the DimOverrides block written by append_overrides, starting at tok[base].
// `with_text_fit` selects the v16 16-field form; a v13-v15 file has 15 fields and its
// text_fit stays ByStyle (which is Auto -- so older drawings simply start fitting).
bool parse_overrides(const std::vector<std::string_view>& tok, std::size_t base, DimOverrides& ov,
                     bool with_text_fit) {
    const std::size_t width = with_text_fit ? 16u : 15u;
    if (base + width > tok.size()) {
        return false;
    }
    std::uint64_t mask = 0, atype = 0, prec = 0, above = 0;
    double th = 0.0, as = 0.0;
    std::array<std::uint64_t, 9> rgb{};
    bool ok = to_uint(tok[base], mask) && to_uint(tok[base + 1], atype) &&
              to_uint(tok[base + 2], prec) && to_uint(tok[base + 3], above) &&
              to_double(tok[base + 4], th) && to_double(tok[base + 5], as);
    for (int k = 0; ok && k < 9; ++k) {
        ok = to_uint(tok[base + 6 + static_cast<std::size_t>(k)], rgb[static_cast<std::size_t>(k)]);
    }
    if (!ok) {
        return false;
    }
    ov.mask = static_cast<std::uint16_t>(mask);
    ov.arrow_type = static_cast<std::uint8_t>(atype);
    ov.precision = static_cast<std::uint8_t>(prec);
    ov.text_above = above != 0 && above != 4;
    ov.text_vpos = above >= 2 && above <= 4 ? static_cast<std::uint8_t>(above) : std::uint8_t{0};
    ov.text_height = th;
    ov.arrow_size = as;
    const auto b = [&](int i) { return static_cast<std::uint8_t>(rgb[static_cast<std::size_t>(i)]); };
    ov.dim_color = {b(0), b(1), b(2)};
    ov.ext_color = {b(3), b(4), b(5)};
    ov.text_color = {b(6), b(7), b(8)};
    if (with_text_fit) {
        std::uint64_t tf = 0;
        if (!to_uint(tok[base + 15], tf)) {
            return false;
        }
        ov.text_fit = static_cast<std::uint8_t>(std::min<std::uint64_t>(tf, 2));
    }
    return true;
}

} // namespace

namespace {
// v38: a text's alignment point and own width factor -- three more tokens, written only
// when the text has them (Aligned, Fit, a width factor of its own, generation flags). From
// v54 a fourth token holds the generation flags; a file with three still reads.
bool has_text_placement(const DocText& t) {
    return t.justify == 3 || t.justify == 5 || t.width_factor != 1.0 || t.gen != 0;
}
void append_text_placement(std::string& s, const DocText& t) {
    if (!has_text_placement(t)) {
        return;
    }
    s += ' ';
    append_vec(s, t.align);
    s += ' ';
    append_double(s, t.width_factor);
    s += ' '; // v54: the text's own generation flags, 2 backward, 4 upside down
    append_uint(s, t.gen);
}

// v37: a polyline's widths ("W" and two per vertex) and its elevation and thickness
// ("Z" and the two values), written only when there is something to say.
void append_polyline_extras(std::string& s, const DocPolyline& p) {
    if (p.widths.size() == 2 * p.points.size() &&
        std::any_of(p.widths.begin(), p.widths.end(), [](double w) { return w > 0.0; })) {
        s += " W";
        for (const double w : p.widths) {
            s += ' ';
            append_double(s, w);
        }
    }
    if (p.elevation != 0.0 || p.thickness != 0.0) {
        s += " Z ";
        append_double(s, p.elevation);
        s += ' ';
        append_double(s, p.thickness);
    }
    if (!p.ltype_gen) {
        s += " L"; // v40: the dash pattern starts again at each vertex
    }
}
} // namespace

std::string serialize_native(const Document& doc) {
    std::string s;
    s.reserve(128 + doc.entity_count() * 40);
    s += "MUSACAD ";
    append_uint(s, kFormatVersion);
    s += '\n';
    s += "UNITS ";
    s += doc.units.empty() ? "unitless" : doc.units;
    s += '\n';
    s += "CURRENT ";
    append_uint(s, doc.current_layer);
    s += '\n';
    s += "LTSCALE ";
    append_double(s, doc.ltscale);
    s += '\n';
    // v52: CANNOSCALE factor name -- the annotation scale, when it is not 1:1.
    if (doc.annotation_factor != 1.0 || doc.annotation_scale != "1:1") {
        s += "CANNOSCALE ";
        append_double(s, doc.annotation_factor);
        s += ' ' + doc.annotation_scale + '\n';
    }
    // v52: CONSTRAINTBAR 0 -- the constraints' marks are hidden. PARAMETER name value expression.
    // CONSTRAINT kind mode dimension value name expression n (object part point)*n m fixed*m.
    // Spaces in an expression as 0x1f, "-" for none.
    const auto expression = [](std::string e) {
        std::replace_if(e.begin(), e.end(), [](char ch) { return static_cast<unsigned char>(ch) <= ' '; }, '\x1f');
        return e.empty() ? std::string("-") : e;
    };
    if (!doc.constraints.bars) {
        s += "CONSTRAINTBAR 0\n";
    }
    for (const Parameter& p : doc.constraints.parameters) {
        s += "PARAMETER " + p.name + ' ';
        append_double(s, p.value);
        s += ' ' + expression(p.expression) + '\n';
    }
    for (const Constraint& c : doc.constraints.constraints) {
        s += "CONSTRAINT ";
        append_uint(s, static_cast<std::uint64_t>(c.kind));
        s += ' ';
        append_uint(s, c.mode);
        s += ' ';
        append_uint(s, c.dimension);
        s += ' ';
        append_double(s, c.value);
        s += ' ' + (c.name.empty() ? std::string("-") : c.name) + ' ' + expression(c.expression) + ' ';
        append_uint(s, c.refs.size());
        for (const ConstraintRef& r : c.refs) {
            for (const std::uint64_t v : {std::uint64_t{r.object}, std::uint64_t{r.part}, std::uint64_t{r.point ? 1u : 0u}}) {
                s += ' ';
                append_uint(s, v);
            }
        }
        s += ' ';
        append_uint(s, c.fixed.size());
        for (const double v : c.fixed) {
            s += ' ';
            append_double(s, v);
        }
        s += '\n';
    }
    // v36: LTSCALEMODE psltscale msltscale
    s += "LTSCALEMODE ";
    append_uint(s, doc.psltscale ? 1 : 0);
    s += ' ';
    append_uint(s, doc.msltscale ? 1 : 0);
    s += '\n';
    // v36: TIMES created updated edit_seconds; DWGPROP key value (strings space-escaped
    // to 0x1f, "-" = empty). The summary fields use fixed keys; custom ones "c:<name>".
    s += "TIMES ";
    s += std::to_string(doc.times.created);
    s += ' ';
    s += std::to_string(doc.times.updated);
    s += ' ';
    append_double(s, doc.times.edit_seconds);
    s += '\n';
    {
        const auto esc = [](const std::string& in) -> std::string {
            std::string out = in.empty() ? std::string("-") : in;
            for (char& c : out) {
                if (c == ' ' || c == '\n' || c == '\t') {
                    c = '\x1f';
                }
            }
            return out;
        };
        const auto prop = [&](const char* key, const std::string& value) {
            if (!value.empty()) {
                s += "DWGPROP ";
                s += key;
                s += ' ';
                s += esc(value);
                s += '\n';
            }
        };
        prop("title", doc.props.title);
        prop("subject", doc.props.subject);
        prop("author", doc.props.author);
        prop("keywords", doc.props.keywords);
        prop("comments", doc.props.comments);
        prop("hyperlink", doc.props.hyperlink_base);
        for (const auto& [k, v] : doc.props.custom) {
            s += "DWGPROP c:";
            s += esc(k);
            s += ' ';
            s += esc(v);
            s += '\n';
        }
    }
    // LAYER <r> <g> <b> <linetype> <lineweight> <on> <frozen> <locked> <name...>
    for (const Layer& l : doc.layers) {
        s += "LAYER ";
        append_uint(s, l.color.r);
        s += ' ';
        append_uint(s, l.color.g);
        s += ' ';
        append_uint(s, l.color.b);
        s += ' ';
        append_uint(s, static_cast<std::uint64_t>(l.linetype));
        s += ' ';
        append_uint(s, l.lineweight);
        s += ' ';
        append_uint(s, l.on ? 1 : 0);
        s += ' ';
        append_uint(s, l.frozen ? 1 : 0);
        s += ' ';
        append_uint(s, l.locked ? 1 : 0);
        s += ' ';
        s += l.name;
        s += '\n';
    }
    // v34: VPFRZNEW idx -- the layer is frozen in every viewport created afterwards.
    // v40: NOPLOT idx -- the layer is not plotted; LAYERDESC idx text -- its description
    // (spaces, tabs and line breaks as 0x1f).
    for (std::size_t i = 0; i < doc.layers.size(); ++i) {
        if (doc.layers[i].vp_freeze_new) {
            s += "VPFRZNEW ";
            append_uint(s, i);
            s += '\n';
        }
        if (!doc.layers[i].plot) {
            s += "NOPLOT ";
            append_uint(s, i);
            s += '\n';
        }
        if (doc.layers[i].transparency != 0) { // v40: LAYERTPY idx percent
            s += "LAYERTPY ";
            append_uint(s, i);
            s += ' ';
            append_uint(s, doc.layers[i].transparency);
            s += '\n';
        }
        if (!doc.layers[i].description.empty()) {
            s += "LAYERDESC ";
            append_uint(s, i);
            s += ' ';
            for (const char ch : doc.layers[i].description) {
                s += (ch == ' ' || ch == '\n' || ch == '\t' || ch == '\r') ? '\x1f' : ch;
            }
            s += '\n';
        }
    }
    // v40: LTYPEDEF name description n e1..en (spaces as 0x1f): a loaded linetype, in the
    // table's order (an entity's linetype is its place there).
    for (const LinetypeDef& d : doc.linetypes) {
        const auto word = [](const std::string& in) {
            std::string out = in.empty() ? std::string("-") : in;
            for (char& ch : out) {
                if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
                    ch = '\x1f';
                }
            }
            return out;
        };
        s += "LTYPEDEF ";
        s += word(d.name);
        s += ' ';
        s += word(d.description);
        s += ' ';
        append_uint(s, d.pattern.size());
        for (const double e : d.pattern) {
            s += ' ';
            append_double(s, e);
        }
        s += '\n';
        // v48: LTTEXT after scale rotation flags x y style text -- the text the linetype just
        // defined draws (flags: 1 absolute, 2 upright, 4 a shape: v52).
        for (const LinetypeText& t : d.texts) {
            s += "LTTEXT ";
            append_uint(s, t.after);
            for (const double v : {t.scale, t.rotation}) {
                s += ' ';
                append_double(s, v);
            }
            s += ' ';
            append_uint(s, (t.absolute ? 1U : 0U) | (t.upright ? 2U : 0U) | (t.shape ? 4U : 0U));
            for (const double v : {t.x, t.y}) {
                s += ' ';
                append_double(s, v);
            }
            s += ' ';
            s += word(t.style);
            s += ' ';
            s += word(t.text);
            s += '\n';
        }
    }
    // v41: LTBUILTIN i n e1..en -- the drawing's own Dashed (0), Center (1) and Hidden (2).
    for (std::size_t i = 0; i < doc.builtin_linetypes.size(); ++i) {
        s += "LTBUILTIN ";
        append_uint(s, i);
        s += ' ';
        append_uint(s, doc.builtin_linetypes[i].size());
        for (const double e : doc.builtin_linetypes[i]) {
            s += ' ';
            append_double(s, e);
        }
        s += '\n';
    }
    // v40: LAYERFILTER name layer... (spaces as 0x1f): a layer group filter.
    for (const LayerGroupFilter& f : doc.layer_filters) {
        const auto word = [](const std::string& in) {
            std::string out = in.empty() ? std::string("-") : in;
            for (char& ch : out) {
                if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
                    ch = '\x1f';
                }
            }
            return out;
        };
        if (f.property) {
            // LAYERPFILTER name pattern on frozen locked plot: a property filter.
            s += "LAYERPFILTER ";
            s += word(f.name);
            s += ' ';
            s += word(f.pattern);
            for (const unsigned v : {unsigned{f.on}, unsigned{f.frozen}, unsigned{f.locked}, unsigned{f.plot}}) {
                s += ' ';
                append_uint(s, v);
            }
            s += '\n';
            continue;
        }
        s += "LAYERFILTER ";
        s += word(f.name);
        for (const std::string& l : f.layers) {
            s += ' ';
            s += word(l);
        }
        s += '\n';
    }
    // v40: LAYERSTATE name current (spaces as 0x1f, "-" = empty), then one LSLAYER per
    // layer: r g b linetype lineweight on frozen locked plot vpfreeze name...
    for (const LayerState& st : doc.layer_states) {
        const auto word = [](const std::string& in) {
            std::string out = in.empty() ? std::string("-") : in;
            for (char& ch : out) {
                if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
                    ch = '\x1f';
                }
            }
            return out;
        };
        s += "LAYERSTATE ";
        s += word(st.name);
        s += ' ';
        s += word(st.current);
        s += '\n';
        for (const Layer& l : st.layers) {
            s += "LSLAYER ";
            for (const unsigned v : {unsigned{l.color.r}, unsigned{l.color.g}, unsigned{l.color.b},
                                     static_cast<unsigned>(l.linetype), unsigned{l.lineweight}, unsigned{l.on},
                                     unsigned{l.frozen}, unsigned{l.locked}, unsigned{l.plot},
                                     unsigned{l.vp_freeze_new}}) {
                append_uint(s, v);
                s += ' ';
            }
            s += l.name;
            s += '\n';
        }
    }
    // DIMSTYLE th as at eo ee pr ta dlw  <4 element colours: by_layer r g b>  name...
    const auto append_ecolor = [](std::string& out, const ElementColor& ec) {
        append_uint(out, ec.by_layer ? 1 : 0);
        out += ' ';
        append_uint(out, ec.color.r);
        out += ' ';
        append_uint(out, ec.color.g);
        out += ' ';
        append_uint(out, ec.color.b);
        out += ' ';
    };
    for (const DimStyle& ds : doc.dimstyles) {
        s += "DIMSTYLE ";
        append_double(s, ds.text_height);
        s += ' ';
        append_double(s, ds.arrow_size);
        s += ' ';
        append_uint(s, ds.arrow_type);
        s += ' ';
        append_double(s, ds.ext_offset);
        s += ' ';
        append_double(s, ds.ext_extension);
        s += ' ';
        append_uint(s, ds.precision);
        s += ' ';
        append_uint(s, dim_text_vpos(ds)); // DIMTAD, 0..4 (v40; 0 or 1 before)
        s += ' ';
        append_uint(s, ds.dim_lineweight);
        s += ' ';
        append_ecolor(s, ds.dim_color);
        append_ecolor(s, ds.ext_color);
        append_ecolor(s, ds.text_color);
        append_ecolor(s, ds.arrow_color);
        // v16: text_fit sits BEFORE the name, and its presence is keyed to the file
        // version rather than to a token count -- the name absorbs every remaining
        // token (it may contain spaces), so a trailing field would be unreadable.
        append_uint(s, ds.text_fit);
        s += ' ';
        // v38: the decimal separator (its character code) and DIMZIN, before the name.
        append_uint(s, static_cast<unsigned char>(ds.decimal_separator));
        s += ' ';
        append_uint(s, ds.zero_suppression);
        s += ' ';
        append_uint(s, ds.text_move);
        s += ' ';
        s += ds.name;
        s += '\n';
    }
    // v41: DIMTFAC idx factor -- a style whose tolerance is not the value's height.
    for (std::size_t i = 0; i < doc.dimstyles.size(); ++i) {
        if (doc.dimstyles[i].tol_height != 1.0) {
            s += "DIMTFAC ";
            append_uint(s, i);
            s += ' ';
            append_double(s, doc.dimstyles[i].tol_height);
            s += '\n';
        }
    }
    // v41: DIMTXTDIR idx -- a style whose text reads right to left (View Direction).
    for (std::size_t i = 0; i < doc.dimstyles.size(); ++i) {
        if (doc.dimstyles[i].text_rtl) {
            s += "DIMTXTDIR ";
            append_uint(s, i);
            s += '\n';
        }
    }
    // v52: DIMANNO idx -- an annotative style.
    for (std::size_t i = 0; i < doc.dimstyles.size(); ++i) {
        if (doc.dimstyles[i].annotative) {
            s += "DIMANNO ";
            append_uint(s, i);
            s += '\n';
        }
    }
    // v40: DIMJUST idx just -- a style whose text is not centred along its line.
    for (std::size_t i = 0; i < doc.dimstyles.size(); ++i) {
        if (doc.dimstyles[i].text_just != 0) {
            s += "DIMJUST ";
            append_uint(s, i);
            s += ' ';
            append_uint(s, doc.dimstyles[i].text_just);
            s += '\n';
        }
    }
    // v40: DIMUNITS idx lunit frac rnd lfac aunit adec+1 alt altu altd altf altrnd post apost
    // (the two texts with spaces as 0x1f, "-" for none) -- for a style whose units differ
    // from the defaults.
    for (std::size_t i = 0; i < doc.dimstyles.size(); ++i) {
        const DimStyle& ds = doc.dimstyles[i];
        const DimStyle def{};
        if (ds.linear_unit == def.linear_unit && ds.fraction_format == def.fraction_format &&
            ds.round_off == def.round_off && ds.linear_factor == def.linear_factor &&
            ds.angular_unit == def.angular_unit && ds.angular_precision == def.angular_precision &&
            ds.alt == def.alt && ds.alt_unit == def.alt_unit && ds.alt_precision == def.alt_precision &&
            ds.alt_factor == def.alt_factor && ds.alt_round == def.alt_round && ds.post.empty() &&
            ds.alt_post.empty()) {
            continue;
        }
        const auto word = [](const std::string& in) {
            std::string out = in.empty() ? std::string("-") : in;
            for (char& c : out) {
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                    c = '\x1f';
                }
            }
            return out;
        };
        s += "DIMUNITS ";
        append_uint(s, i);
        s += ' ';
        append_uint(s, ds.linear_unit);
        s += ' ';
        append_uint(s, ds.fraction_format);
        s += ' ';
        append_double(s, ds.round_off);
        s += ' ';
        append_double(s, ds.linear_factor);
        s += ' ';
        append_uint(s, ds.angular_unit);
        s += ' ';
        append_uint(s, static_cast<std::uint64_t>(ds.angular_precision + 1));
        s += ' ';
        append_uint(s, ds.alt ? 1 : 0);
        s += ' ';
        append_uint(s, ds.alt_unit);
        s += ' ';
        append_uint(s, ds.alt_precision);
        s += ' ';
        append_double(s, ds.alt_factor);
        s += ' ';
        append_double(s, ds.alt_round);
        s += ' ';
        s += word(ds.post);
        s += ' ';
        s += word(ds.alt_post);
        s += '\n';
    }
    // v40: DIMTOL idx method upper lower precision+1 -- a style's Tolerances tab, when set.
    for (std::size_t i = 0; i < doc.dimstyles.size(); ++i) {
        const DimStyle& ds = doc.dimstyles[i];
        if (ds.tol_method == 0 && ds.tol_upper == 0.0 && ds.tol_lower == 0.0 && ds.tol_precision < 0) {
            continue;
        }
        s += "DIMTOL ";
        append_uint(s, i);
        s += ' ';
        append_uint(s, ds.tol_method);
        s += ' ';
        append_double(s, ds.tol_upper);
        s += ' ';
        append_double(s, ds.tol_lower);
        s += ' ';
        append_uint(s, static_cast<std::uint64_t>(ds.tol_precision + 1));
        s += '\n';
    }

    // PAGESETUP <name> <paper> <target> pw ph land area wminx wminy wmaxx wmaxy fit
    //           snum sden center offx offy plw style  -- the three strings have their
    //           spaces escaped to 0x1f so every field is one whitespace-free token.
    const auto enc = [](const std::string& in) -> std::string {
        std::string out = in.empty() ? std::string("-") : in;
        for (char& c : out) {
            if (c == ' ') {
                c = '\x1f';
            }
        }
        return out;
    };
    // v30: layouts -- id, then the same fields a PAGESETUP record carries.
    for (const Layout& l : doc.layouts) {
        const PageSetup& ps = l.page;
        s += "LAYOUT ";
        append_uint(s, l.id);
        s += ' ';
        s += enc(l.name);
        s += ' ';
        s += enc(ps.paper);
        s += ' ';
        s += enc(ps.target);
        s += ' ';
        append_double(s, ps.paper_w_mm);
        s += ' ';
        append_double(s, ps.paper_h_mm);
        s += ' ';
        append_uint(s, ps.landscape ? 1 : 0);
        s += ' ';
        append_uint(s, ps.area);
        s += ' ';
        append_double(s, ps.win_min.x);
        s += ' ';
        append_double(s, ps.win_min.y);
        s += ' ';
        append_double(s, ps.win_max.x);
        s += ' ';
        append_double(s, ps.win_max.y);
        s += ' ';
        append_uint(s, ps.fit ? 1 : 0);
        s += ' ';
        append_double(s, ps.scale_num);
        s += ' ';
        append_double(s, ps.scale_den);
        s += ' ';
        append_uint(s, ps.center ? 1 : 0);
        s += ' ';
        append_double(s, ps.off_x_mm);
        s += ' ';
        append_double(s, ps.off_y_mm);
        s += ' ';
        append_uint(s, ps.plot_lineweights ? 1 : 0);
        s += ' ';
        append_uint(s, ps.style);
        if (!ps.name.empty() || !ps.style_table.empty()) {
            s += ' ';
            s += enc(ps.name); // v40: the page setup the layout was given
        }
        if (!ps.style_table.empty()) {
            s += ' ';
            s += enc(ps.style_table); // v52: the plot style table
        }
        s += '\n';
    }
    s += "ACTIVESPACE ";
    append_uint(s, doc.active_space);
    s += '\n';
    for (const PageSetup& ps : doc.page_setups) {
        s += "PAGESETUP ";
        s += enc(ps.name);
        s += ' ';
        s += enc(ps.paper);
        s += ' ';
        s += enc(ps.target);
        s += ' ';
        append_double(s, ps.paper_w_mm);
        s += ' ';
        append_double(s, ps.paper_h_mm);
        s += ' ';
        append_uint(s, ps.landscape ? 1 : 0);
        s += ' ';
        append_uint(s, ps.area);
        s += ' ';
        append_double(s, ps.win_min.x);
        s += ' ';
        append_double(s, ps.win_min.y);
        s += ' ';
        append_double(s, ps.win_max.x);
        s += ' ';
        append_double(s, ps.win_max.y);
        s += ' ';
        append_uint(s, ps.fit ? 1 : 0);
        s += ' ';
        append_double(s, ps.scale_num);
        s += ' ';
        append_double(s, ps.scale_den);
        s += ' ';
        append_uint(s, ps.center ? 1 : 0);
        s += ' ';
        append_double(s, ps.off_x_mm);
        s += ' ';
        append_double(s, ps.off_y_mm);
        s += ' ';
        append_uint(s, ps.plot_lineweights ? 1 : 0);
        s += ' ';
        append_uint(s, ps.style);
        if (!ps.style_table.empty()) {
            s += ' ';
            s += enc(ps.style_table); // v52: the plot style table
        }
        s += '\n';
    }

    for (const DocPoint& p : doc.points) {
        s += "POINT ";
        append_vec(s, p.p);
        append_props(s, p.props);
        s += '\n';
    }
    for (const DocLine& l : doc.lines) {
        s += "LINE ";
        append_vec(s, l.a);
        s += ' ';
        append_vec(s, l.b);
        append_props(s, l.props);
        s += '\n';
    }
    // ELLIPSE cx cy mx my ratio start end <props7>  (v22).
    for (const DocEllipse& e : doc.ellipses) {
        s += "ELLIPSE ";
        append_vec(s, e.center);
        s += ' ';
        append_vec(s, e.major);
        s += ' ';
        append_double(s, e.ratio);
        s += ' ';
        append_double(s, e.start);
        s += ' ';
        append_double(s, e.end);
        append_props(s, e.props);
        s += '\n';
    }
    // XLINE basex basey dirx diry ray <props7>  (v21). Construction line / ray.
    for (const DocXline& x : doc.xlines) {
        s += "XLINE ";
        append_vec(s, x.base);
        s += ' ';
        append_vec(s, x.dir);
        s += ' ';
        append_uint(s, x.ray ? 1 : 0);
        append_props(s, x.props);
        s += '\n';
    }
    // A multiline, in model space or inside a block definition (v49).
    const auto emit_mline = [&](const DocMLine& m) {
        s += "MLINE ";
        append_uint(s, m.style);
        s += ' ';
        append_double(s, m.scale);
        s += ' ';
        append_uint(s, m.justification);
        s += ' ';
        append_uint(s, (m.closed ? 1u : 0u) | (m.no_start_caps ? 2u : 0u) | (m.no_end_caps ? 4u : 0u));
        s += ' ';
        append_uint(s, m.vertices.size());
        for (const Vec2& v : m.vertices) {
            s += ' ';
            append_vec(s, v);
        }
        append_props(s, m.props);
        s += '\n';
        for (std::size_t seg = 0; seg < m.breaks.size(); ++seg) {
            for (std::size_t el = 0; el < m.breaks[seg].size(); ++el) {
                if (m.breaks[seg][el].empty()) {
                    continue;
                }
                s += "MLBREAKS ";
                append_uint(s, seg);
                s += ' ';
                append_uint(s, el);
                s += ' ';
                append_uint(s, m.breaks[seg][el].size());
                for (const double d : m.breaks[seg][el]) {
                    s += ' ';
                    append_double(s, d);
                }
                s += '\n';
            }
        }
    };
    // v42: MLSTYLE flags start end fill_mode r g b n [offset color_mode r g b lt_mode lt]... name desc
    // -- the multiline styles (written when there is more than STANDARD as it starts), then
    // MLSETTINGS current just scale, then MLINE style scale just flags n x y ... <props7> and
    // MLBREAKS segment element n d... for the multiline just written.
    {
        const auto word = [](const std::string& in) -> std::string {
            std::string out = in.empty() ? std::string("-") : in;
            for (char& c : out) {
                c = c == ' ' ? '\x1f' : c;
            }
            return out;
        };
        if (!(doc.mline_styles.size() == 1 && doc.mline_styles[0] == MLineStyle{})) {
            for (const MLineStyle& ms : doc.mline_styles) {
                s += "MLSTYLE ";
                append_uint(s, ms.flags);
                s += ' ';
                append_double(s, ms.start_angle);
                s += ' ';
                append_double(s, ms.end_angle);
                s += ' ';
                append_uint(s, ms.fill_mode);
                for (const std::uint8_t c : {ms.fill_color.r, ms.fill_color.g, ms.fill_color.b}) {
                    s += ' ';
                    append_uint(s, c);
                }
                s += ' ';
                append_uint(s, ms.elements.size());
                for (const MLineElement& e : ms.elements) {
                    s += ' ';
                    append_double(s, e.offset);
                    for (const std::uint64_t v : {std::uint64_t{e.color_mode}, std::uint64_t{e.color.r},
                                                  std::uint64_t{e.color.g}, std::uint64_t{e.color.b},
                                                  std::uint64_t{e.linetype_mode},
                                                  static_cast<std::uint64_t>(e.linetype)}) {
                        s += ' ';
                        append_uint(s, v);
                    }
                }
                s += ' ';
                s += word(ms.name);
                s += ' ';
                s += word(ms.description);
                s += '\n';
            }
        }
        if (doc.current_mline_style != 0 || doc.cmljust != 0 || doc.cmlscale != 20.0) {
            s += "MLSETTINGS ";
            append_uint(s, doc.current_mline_style);
            s += ' ';
            append_uint(s, doc.cmljust);
            s += ' ';
            append_double(s, doc.cmlscale);
            s += '\n';
        }
        for (const DocMLine& m : doc.mlines) {
            emit_mline(m);
        }
    }
    for (const DocCircle& c : doc.circles) {
        s += "CIRCLE ";
        append_vec(s, c.center);
        s += ' ';
        append_double(s, c.radius);
        append_props(s, c.props);
        s += '\n';
    }
    for (const DocArc& a : doc.arcs) {
        s += "ARC ";
        append_vec(s, a.center);
        s += ' ';
        append_double(s, a.radius);
        s += ' ';
        append_double(s, a.start_angle);
        s += ' ';
        append_double(s, a.end_angle);
        append_props(s, a.props);
        s += '\n';
    }
    for (const DocPolyline& p : doc.polylines) {
        s += "POLYLINE ";
        s += p.closed ? '1' : '0';
        s += ' ';
        append_uint(s, p.points.size());
        for (const Vec2& v : p.points) {
            s += ' ';
            append_vec(s, v);
        }
        append_props(s, p.props);
        // v5: per-vertex arc bulges appended after props (only when any are present).
        if (p.bulges.size() == p.points.size()) {
            for (const double b : p.bulges) {
                s += ' ';
                append_double(s, b);
            }
        }
        append_polyline_extras(s, p);
        s += '\n';
        // v43: PLFIT fit n x y ... -- PEDIT Fit / Spline's vertices placed; PLTAN n t ... -- the
        // vertex tangents (radians, "-" for none), of the POLYLINE just written.
        if (p.fit != 0 && !p.frame.empty()) {
            s += "PLFIT ";
            append_uint(s, p.fit);
            s += ' ';
            append_uint(s, p.frame.size());
            for (const Vec2& v : p.frame) {
                s += ' ';
                append_vec(s, v);
            }
            s += '\n';
        }
        if (!p.tangents.empty()) {
            s += "PLTAN ";
            append_uint(s, p.tangents.size());
            for (const double a : p.tangents) {
                s += ' ';
                if (std::isnan(a)) {
                    s += '-';
                } else {
                    append_double(s, a);
                }
            }
            s += '\n';
        }
    }
    for (const DocSpline& sp : doc.splines) {
        s += "SPLINE ";
        append_uint(s, sp.degree);
        s += ' ';
        append_uint(s, sp.control_points.size());
        for (const Vec2& v : sp.control_points) {
            s += ' ';
            append_vec(s, v);
        }
        append_props(s, sp.props);
        // v40: its own knots after the properties, as a count and the values.
        if (!sp.knots.empty()) {
            s += ' ';
            append_uint(s, sp.knots.size());
            for (const double k : sp.knots) {
                s += ' ';
                append_double(s, k);
            }
        }
        s += '\n';
        if (!sp.fit.empty()) {
            // v44: a spline by fit points -- knots tolerance closed, the start and end tangents
            // (each 0, or 1 and its direction), then the points.
            const SplineFit& f = sp.fit;
            s += "SPLINEFIT ";
            append_uint(s, f.knots);
            s += ' ';
            append_double(s, f.tolerance);
            s += f.closed ? " 1" : " 0";
            for (const std::optional<Vec2>& t : {f.start_tangent, f.end_tangent}) {
                s += t ? " 1 " : " 0";
                if (t) {
                    append_vec(s, *t);
                }
            }
            s += ' ';
            append_uint(s, f.points.size());
            for (const Vec2& v : f.points) {
                s += ' ';
                append_vec(s, v);
            }
            s += '\n';
        }
    }
    // TEXT params then the content on its own (raw) line, preserving spaces.
    for (const DocText& t : doc.texts) {
        s += "TEXT ";
        append_vec(s, t.pos);
        s += ' ';
        append_double(s, t.height);
        s += ' ';
        append_double(s, t.rotation);
        s += ' ';
        append_uint(s, t.justify);
        append_props(s, t.props);
        s += ' ';
        append_uint(s, t.style); // v26: text style index (14th token)
        append_text_placement(s, t);
        s += '\n';
        s += t.content;
        s += '\n';
        s += t.font; // v10: font name on its own line (single-line; "" = stroke)
        s += '\n';
    }
    for (const DocAttDef& a : doc.attdefs) {
        // v28: ATTDEF = a TEXT record (+ modes as a 15th token) whose content line is the
        // tag, then the font line, then the prompt and default lines.
        s += "ATTDEF ";
        append_vec(s, a.text.pos);
        s += ' ';
        append_double(s, a.text.height);
        s += ' ';
        append_double(s, a.text.rotation);
        s += ' ';
        append_uint(s, a.text.justify);
        append_props(s, a.text.props);
        s += ' ';
        append_uint(s, a.text.style);
        s += ' ';
        append_uint(s, a.flags);
        append_text_placement(s, a.text);
        s += '\n';
        s += a.text.content;
        s += '\n';
        s += a.text.font;
        s += '\n';
        s += a.prompt;
        s += '\n';
        s += a.def;
        s += '\n';
    }
    for (const DocDim& d : doc.dims) {
        s += "DIM ";
        append_uint(s, d.type);
        s += ' ';
        append_vec(s, d.a);
        s += ' ';
        append_vec(s, d.b);
        s += ' ';
        append_vec(s, d.line_pt);
        s += ' ';
        append_uint(s, d.style);
        append_props(s, d.props);
        append_overrides(s, d.overrides); // per-dimension overrides (v8): full block => lossless
        // v15 decoration: mode + the two deviations inline, then the prefix/suffix
        // on their own lines (they may contain spaces, so they cannot be tokens).
        s += ' ';
        append_uint(s, static_cast<std::uint64_t>(d.tol.mode));
        s += ' ';
        append_double(s, d.tol.upper);
        s += ' ';
        append_double(s, d.tol.lower);
        // v19: the label displacement inline, the override on its own line (it may
        // contain spaces, so it cannot be a token -- the same reason prefix/suffix are lines).
        s += ' ';
        append_vec(s, d.text_offset);
        // v23: the extra datum (ordinate axis / jog position / arc end angle).
        s += ' ';
        append_double(s, d.aux);
        // v39: the label's angle and an arc-length dimension's leader.
        s += ' ';
        append_double(s, d.text_angle);
        s += d.arc_leader ? " 1" : " 0";
        s += ' ';
        append_double(s, d.oblique);
        s += ' '; // v40: DIMJOGLINE's place along the line
        append_double(s, d.jog);
        s += ' '; // v40: DIMINSPECT's frame; its label and rate follow the override line
        append_uint(s, d.inspect);
        s += '\n';
        s += escape(d.prefix);
        s += '\n';
        s += escape(d.suffix);
        s += '\n';
        s += escape(d.text_override);
        s += '\n';
        if (d.inspect != 0) {
            s += escape(d.inspect_label);
            s += '\n';
            s += escape(d.inspect_rate);
            s += '\n';
        }
        if (d.unassoc) {
            s += "DIMNOASSOC\n"; // v40: the DIM just written is not associative
        }
        if (d.flip != 0) {
            s += "DIMFLIP "; // v40: its flipped arrowheads
            append_uint(s, d.flip);
            s += '\n';
        }
        if (d.origin != Vec2{}) {
            s += "DIMORIGIN "; // v41: an ordinate dimension's origin
            append_vec(s, d.origin);
            s += '\n';
        }
        if (d.overrides.has(DimOverrides::kTextMove)) {
            s += "DIMTMOVE "; // v40: its own DIMTMOVE (outside the override block's fixed fields)
            append_uint(s, d.overrides.text_move);
            s += '\n';
        }
        if (!d.breaks.empty()) {
            // v40: DIMBREAKS n x y ... -- the breaks of the DIM just written.
            s += "DIMBREAKS ";
            append_uint(s, d.breaks.size());
            for (const Vec2& p : d.breaks) {
                s += ' ';
                append_vec(s, p);
            }
            s += '\n';
        }
    }
    // LEADER tipx tipy kneex kneey height style <props7>; content on next line.
    for (const DocLeader& l : doc.leaders) {
        s += "LEADER ";
        append_vec(s, l.tip);
        s += ' ';
        append_vec(s, l.knee);
        s += ' ';
        append_double(s, l.text_height);
        s += ' ';
        append_uint(s, l.style);
        append_props(s, l.props);
        append_overrides(s, l.overrides); // v13: per-leader arrow override block
        s += '\n';
        s += l.content;
        s += '\n';
        s += l.font; // v10
        s += '\n';
    }
    // v6: MTEXT and MLEADER. The MTextBlock numeric fields are written inline; the
    // content is on the following line (may contain spaces; \n stored as literal "\n").
    const auto append_block = [&](const MTextBlock& b) {
        append_vec(s, b.pos);
        s += ' ';
        append_double(s, b.width);
        s += ' ';
        append_double(s, b.height);
        s += ' ';
        append_double(s, b.rotation);
        s += ' ';
        append_double(s, b.width_factor);
        s += ' ';
        append_double(s, b.line_spacing);
        s += ' ';
        append_uint(s, b.attach);
    };
    // v52: MTMASK factor colored r g b -- the background mask of the MTEXT just written.
    const auto append_mask = [&](const MTextBlock& b) {
        if (b.columns != MTextBlock::Columns::None) { // MTCOLUMNS type count gutter height
            s += "MTCOLUMNS ";
            append_uint(s, static_cast<std::uint64_t>(b.columns));
            s += ' ';
            append_uint(s, b.column_count);
            s += ' ';
            append_double(s, b.column_gutter);
            s += ' ';
            append_double(s, b.column_height);
            s += '\n';
        }
        if (!(b.mask > 0.0)) {
            return;
        }
        s += "MTMASK ";
        append_double(s, b.mask);
        for (const unsigned v : {b.mask_colored ? 1U : 0U, unsigned{b.mask_color.r}, unsigned{b.mask_color.g}, unsigned{b.mask_color.b}}) {
            s += ' ';
            append_uint(s, v);
        }
        s += '\n';
    };
    for (const DocMText& m : doc.mtexts) {
        s += "MTEXT ";
        append_block(m.block);
        append_props(s, m.props);
        s += '\n';
        s += escape(m.content);
        s += '\n';
        s += m.font; // v10
        s += '\n';
        append_mask(m.block);
    }
    for (const DocMLeader& m : doc.mleaders) {
        s += "MLEADER ";
        append_uint(s, m.style);
        s += ' ';
        append_uint(s, m.vertices.size());
        for (const Vec2& v : m.vertices) {
            s += ' ';
            append_vec(s, v);
        }
        s += ' ';
        append_block(m.block);
        append_props(s, m.props);
        append_overrides(s, m.overrides); // v13: per-leader arrow override block
        s += '\n';
        s += escape(m.content);
        s += '\n';
        s += m.font; // v10
        s += '\n';
        if (m.leader_flags != 0) {
            s += "MLEADERFORM "; // v40: the leader's form (spline, no line, no arrowhead, landing)
            append_uint(s, m.leader_flags);
            s += '\n';
        }
        if (m.mlstyle != 0) {
            s += "MLEADERSTYLEOF "; // v44: the multileader style it follows
            append_uint(s, m.mlstyle);
            s += '\n';
        }
        if (!m.content_block.empty()) {
            s += "MLEADERBLOCK "; // v47: block content -- how collected blocks are laid out, the name
            append_uint(s, m.collect);
            s += '\n';
            s += escape(m.content_block); // own line: may contain spaces
            s += '\n';
        }
        if (!m.extra_tips.empty()) {
            s += "MLEADERTIPS "; // v40: MLEADEREDIT's added leaders, by their arrowheads
            append_uint(s, m.extra_tips.size());
            for (const Vec2& v : m.extra_tips) {
                s += ' ';
                append_vec(s, v);
            }
            s += '\n';
        }
    }
    // v14: HATCH. One line: loop count, then each loop (vertex count + x y pairs), then
    // scale, angle(radians), origin, props. The pattern name is on the next line.
    const auto emit_hatch = [&](const DocHatch& h) {
        s += "HATCH ";
        append_uint(s, h.loops.size());
        for (const std::vector<Vec2>& loop : h.loops) {
            s += ' ';
            append_uint(s, loop.size());
            for (const Vec2& v : loop) {
                s += ' ';
                append_vec(s, v);
            }
        }
        s += ' ';
        append_double(s, h.pattern_scale);
        s += ' ';
        append_double(s, h.pattern_angle);
        s += ' ';
        append_vec(s, h.pattern_origin);
        append_props(s, h.props);
        // v27: the GRADIENT second colour.
        s += ' ';
        append_uint(s, h.color2.r);
        s += ' ';
        append_uint(s, h.color2.g);
        s += ' ';
        append_uint(s, h.color2.b);
        s += '\n';
        s += escape(h.pattern_name);
        s += '\n';
        if (h.unassoc) {
            s += "HATCHNOASSOC\n"; // v40: the HATCH just written does not follow its boundary
        }
        if (h.iso) {
            s += "HATCHISO\n"; // v41: its standard pattern at acadiso.pat's size
        }
    };
    for (const DocHatch& h : doc.hatches) {
        emit_hatch(h);
    }
    // v31: paper-space viewports.
    for (const DocViewport& v : doc.viewports) {
        s += "VIEWPORT ";
        append_vec(s, v.center);
        s += ' ';
        append_double(s, v.width);
        s += ' ';
        append_double(s, v.height);
        s += ' ';
        append_vec(s, v.view_center);
        s += ' ';
        append_double(s, v.scale);
        s += ' ';
        append_uint(s, v.on ? 1 : 0);
        append_props(s, v.props);
        s += '\n';
        if (!v.frozen_layers.empty()) { // v34: VPFREEZE n idx... belongs to the record above
            s += "VPFREEZE ";
            append_uint(s, v.frozen_layers.size());
            for (const std::uint16_t li : v.frozen_layers) {
                s += ' ';
                append_uint(s, li);
            }
            s += '\n';
        }
        if (v.locked) { // v52
            s += "VPLOCKED\n";
        }
        if (!v.shape.empty()) { // v52: VPSHAPE n, then x y bulge for each point, from the centre
            s += "VPSHAPE ";
            append_uint(s, v.shape.points.size());
            for (std::size_t i = 0; i < v.shape.points.size(); ++i) {
                s += ' ';
                append_vec(s, v.shape.points[i]);
                s += ' ';
                append_double(s, i < v.shape.bulges.size() ? v.shape.bulges[i] : 0.0);
            }
            s += '\n';
        }
    }
    // v9: model-space block references, then the block-definition table. A block's
    // content reuses the same per-entity record formats, bracketed BLOCKDEF..ENDBLOCKDEF.
    const auto emit_insert_rec = [&](const DocInsert& ins) {
        s += "INSERT ";
        append_vec(s, ins.pos);
        s += ' ';
        append_double(s, ins.scale_x);
        s += ' ';
        append_double(s, ins.scale_y);
        s += ' ';
        append_double(s, ins.rotation);
        append_props(s, ins.props);
        s += ' ';
        append_uint(s, ins.attribs.size()); // v28: attribute lines that follow the name
        s += '\n';
        s += escape(ins.block_name); // own line: may contain spaces
        s += '\n';
        for (const DocAttrib& a : ins.attribs) {
            s += a.tag; // a tag has no spaces (AutoCAD forbids them); the value may
            s += ' ';
            s += a.value;
            s += '\n';
        }
        if (ins.clip) { // v52: XCLIP on|off n x y...
            s += "INSERTCLIP ";
            append_uint(s, ins.clip->on ? 1 : 0);
            s += ' ';
            append_uint(s, ins.clip->boundary.size());
            for (const Vec2& p : ins.clip->boundary) {
                s += ' ';
                append_vec(s, p);
            }
            s += '\n';
        }
    };
    const auto emit_block_content = [&](const DocBlockDef& b) {
        for (const DocLine& l : b.lines) {
            s += "LINE ";
            append_vec(s, l.a);
            s += ' ';
            append_vec(s, l.b);
            append_props(s, l.props);
            s += '\n';
        }
        for (const DocCircle& c : b.circles) {
            s += "CIRCLE ";
            append_vec(s, c.center);
            s += ' ';
            append_double(s, c.radius);
            append_props(s, c.props);
            s += '\n';
        }
        for (const DocArc& a : b.arcs) {
            s += "ARC ";
            append_vec(s, a.center);
            s += ' ';
            append_double(s, a.radius);
            s += ' ';
            append_double(s, a.start_angle);
            s += ' ';
            append_double(s, a.end_angle);
            append_props(s, a.props);
            s += '\n';
        }
        for (const DocPolyline& p : b.polylines) {
            s += "POLYLINE ";
            s += p.closed ? '1' : '0';
            s += ' ';
            append_uint(s, p.points.size());
            for (const Vec2& v : p.points) {
                s += ' ';
                append_vec(s, v);
            }
            append_props(s, p.props);
            if (p.bulges.size() == p.points.size()) {
                for (const double bg : p.bulges) {
                    s += ' ';
                    append_double(s, bg);
                }
            }
            append_polyline_extras(s, p);
            s += '\n';
        }
        for (const DocText& t : b.texts) {
            s += "TEXT ";
            append_vec(s, t.pos);
            s += ' ';
            append_double(s, t.height);
            s += ' ';
            append_double(s, t.rotation);
            s += ' ';
            append_uint(s, t.justify);
            append_props(s, t.props);
            if (has_text_placement(t)) {
                s += ' ';
                append_uint(s, t.style);
                append_text_placement(s, t);
            }
            s += '\n';
            s += t.content;
            s += '\n';
            s += t.font; // v10
            s += '\n';
        }
        for (const DocAttDef& a : b.attdefs) {
            // v28: ATTDEF = a TEXT record (+ modes as a 15th token) whose content line is the
            // tag, then the font line, then the prompt and default lines.
            s += "ATTDEF ";
            append_vec(s, a.text.pos);
            s += ' ';
            append_double(s, a.text.height);
            s += ' ';
            append_double(s, a.text.rotation);
            s += ' ';
            append_uint(s, a.text.justify);
            append_props(s, a.text.props);
            s += ' ';
            append_uint(s, a.text.style);
            s += ' ';
            append_uint(s, a.flags);
            append_text_placement(s, a.text);
            s += '\n';
            s += a.text.content;
            s += '\n';
            s += a.text.font;
            s += '\n';
            s += a.prompt;
            s += '\n';
            s += a.def;
            s += '\n';
        }
        for (const DocMText& m : b.mtexts) {
            s += "MTEXT ";
            append_block(m.block);
            append_props(s, m.props);
            s += '\n';
            s += escape(m.content);
            s += '\n';
            s += m.font; // v10
            s += '\n';
            append_mask(m.block);
        }
        for (const DocInsert& ni : b.inserts) {
            emit_insert_rec(ni);
        }
        for (const DocHatch& h : b.hatches) { // v46
            emit_hatch(h);
        }
        for (const DocMLine& m : b.mlines) { // v49
            emit_mline(m);
        }
    };
    for (const DocInsert& ins : doc.inserts) {
        emit_insert_rec(ins);
    }
    for (const DocBlockDef& b : doc.block_defs) {
        s += "BLOCKDEF ";
        append_vec(s, b.base);
        if (b.units != 0) {
            s += ' '; // v40: the block unit
            append_uint(s, b.units);
        }
        s += '\n';
        s += escape(b.name);
        s += '\n';
        if (!b.xref_path.empty()) {
            s += "XREFPATH ";
            s += enc(b.xref_path); // spaces travel as 0x1F, like PAGESETUP strings
            s += '\n';
            if (b.xref_flags != 0) { // v52
                s += "XREFFLAGS ";
                append_uint(s, b.xref_flags);
                s += '\n';
            }
        }
        // v52: a dynamic block. Names travel as XREFPATH's do; a list starts with its count.
        const auto number = [&](double v) {
            s += ' ';
            append_double(s, v);
        };
        const auto count = [&](std::uint64_t v) {
            s += ' ';
            append_uint(s, v);
        };
        if (b.region) {
            s += "BLOCKREGION\n"; // v52
        }
        if (b.center.kind != CenterObject::Kind::None) {
            const CenterObject& c = b.center;
            s += "BLOCKCENTER"; // v52
            count(static_cast<std::uint64_t>(c.kind));
            count(c.follows ? 1 : 0);
            for (const double v : {c.size, c.center.x, c.center.y, c.radius, c.a1.x, c.a1.y, c.b1.x, c.b1.y, c.a2.x, c.a2.y,
                                   c.b2.x, c.b2.y}) {
                number(v);
            }
            s += '\n';
        }
        if (b.dynamic.array.kind != BlockArray::Kind::None) {
            const BlockArray& a = b.dynamic.array;
            s += "DYNARRAY";
            count(static_cast<std::uint64_t>(a.kind));
            for (const double v : {a.base.x, a.base.y, a.center.x, a.center.y, a.angle}) {
                number(v);
            }
            count(a.path.size());
            for (const Vec2& p : a.path) {
                number(p.x);
                number(p.y);
            }
            s += '\n';
        }
        for (const BlockParameter& p : b.dynamic.parameters) {
            s += "DYNPARAMETER";
            count(static_cast<std::uint64_t>(p.kind));
            s += ' ' + enc(p.name);
            for (const double v : {p.a.x, p.a.y, p.b.x, p.b.y, p.step, p.min, p.max}) {
                number(v);
            }
            count(p.list.size());
            for (const double v : p.list) {
                number(v);
            }
            s += '\n';
            for (const BlockVisibilityState& state : p.states) {
                s += "DYNSTATE " + enc(state.name);
                count(state.hidden.size());
                for (const std::uint32_t id : state.hidden) {
                    count(id);
                }
                s += '\n';
            }
        }
        for (const BlockAction& a : b.dynamic.actions) {
            s += "DYNACTION";
            count(static_cast<std::uint64_t>(a.kind));
            count(a.parameter);
            count(a.whole ? 1 : 0);
            for (const double v : {a.lo.x, a.lo.y, a.hi.x, a.hi.y, a.spacing, a.multiplier, a.offset}) {
                number(v);
            }
            count(a.members.size());
            for (const std::uint32_t id : a.members) {
                count(id);
            }
            s += '\n';
        }
        if (!b.dynamic_of.empty()) {
            s += "DYNVALUES " + enc(b.dynamic_of);
            count(b.dynamic_values.size());
            for (const Vec2& v : b.dynamic_values) {
                number(v.x);
                number(v.y);
            }
            s += '\n';
        }
        emit_block_content(b);
        s += "ENDBLOCKDEF\n";
    }
    // v12: per-entity CELTSCALE (linetype scale) for the dashing kinds. Decoupled trailing
    // records (only non-default values), keyed by kindcode + ordinal into the doc vectors,
    // so the entity record formats are unchanged and older readers never see these.
    // kindcode: 0=line, 1=circle, 2=arc, 3=polyline, 4=ellipse.
    const auto emit_celt = [&](int kindcode, std::size_t i, double cs) {
        if (cs == 1.0) {
            return;
        }
        s += "CELTSCALE ";
        append_uint(s, static_cast<std::uint64_t>(kindcode));
        s += ' ';
        append_uint(s, i);
        s += ' ';
        append_double(s, cs);
        s += '\n';
    };
    for (std::size_t i = 0; i < doc.lines.size(); ++i) {
        emit_celt(0, i, doc.lines[i].celtscale);
    }
    for (std::size_t i = 0; i < doc.circles.size(); ++i) {
        emit_celt(1, i, doc.circles[i].celtscale);
    }
    for (std::size_t i = 0; i < doc.arcs.size(); ++i) {
        emit_celt(2, i, doc.arcs[i].celtscale);
    }
    for (std::size_t i = 0; i < doc.polylines.size(); ++i) {
        emit_celt(3, i, doc.polylines[i].celtscale);
    }
    for (std::size_t i = 0; i < doc.ellipses.size(); ++i) {
        emit_celt(4, i, doc.ellipses[i].celtscale);
    }
    // v26: TEXTSTYLE height width_factor oblique name font  (strings space-escaped), and
    // CURTEXTSTYLE index. Written before entities so TEXT can reference them.
    for (const TextStyle& ts : doc.text_styles) {
        s += "TEXTSTYLE ";
        append_double(s, ts.height);
        s += ' ';
        append_double(s, ts.width_factor);
        s += ' ';
        append_double(s, ts.oblique);
        s += ' ';
        s += enc(ts.name);
        s += ' ';
        s += enc(ts.font);
        s += ' '; // v40: the generation flags, 2 backwards, 4 upside down; 8 vertical
        append_uint(s, (ts.backwards ? 2u : 0u) | (ts.upside_down ? 4u : 0u) | (ts.vertical ? 8u : 0u) | (ts.annotative ? 16u : 0u));
        s += '\n';
    }
    s += "CURTEXTSTYLE ";
    append_uint(s, doc.current_text_style);
    s += '\n';
    s += "CURDIMSTYLE ";
    append_uint(s, doc.current_dimstyle);
    s += '\n';
    s += "WIPEOUTFRAME "; // 0 off, 1 on, 2 displayed but not plotted (v40)
    append_uint(s, doc.wipeout_frames ? (doc.wipeout_frames_plot ? 1 : 2) : 0);
    s += '\n';
    s += "FILLMODE ";
    append_uint(s, doc.fillmode ? 1 : 0);
    s += '\n';
    // v40: POINTMODE pdmode pdsize  and  LIMITS x0 y0 x1 y1 on
    s += "POINTMODE ";
    append_uint(s, doc.pdmode);
    s += ' ';
    append_double(s, doc.pdsize);
    s += '\n';
    s += "LIMITS ";
    append_vec(s, doc.limits_min);
    s += ' ';
    append_vec(s, doc.limits_max);
    s += ' ';
    append_uint(s, doc.limits_on ? 1 : 0);
    s += '\n';
    if (doc.insbase != Vec2{0.0, 0.0}) {
        s += "INSBASE "; // v40
        append_vec(s, doc.insbase);
        s += '\n';
    }
    s += "ATTDISP ";
    append_uint(s, doc.attdisp);
    s += '\n';
    s += "IMAGEFRAME ";
    append_uint(s, doc.image_frame);
    s += '\n';
    // v25: UNITSFMT linear precision angular aprecision clockwise base_angle
    s += "UNITSFMT ";
    append_uint(s, static_cast<std::uint64_t>(doc.display_units.linear));
    s += ' ';
    append_uint(s, doc.display_units.linear_precision);
    s += ' ';
    append_uint(s, static_cast<std::uint64_t>(doc.display_units.angular));
    s += ' ';
    append_uint(s, doc.display_units.angular_precision);
    s += ' ';
    append_uint(s, doc.display_units.clockwise ? 1 : 0);
    s += ' ';
    append_double(s, doc.display_units.base_angle);
    s += ' ';
    append_uint(s, doc.display_units.insunits); // v40: INSUNITS (older readers stop at 7)
    s += ' ';
    append_uint(s, doc.display_units.measurement); // v41: MEASUREMENT
    s += '\n';
    // v24: VIEW cx cy scale name  and  GROUP selectable n k1 i1 ... kn in name description
    // (names/descriptions space-escaped like PAGESETUP's strings; "-" = empty).
    // v52: UCS x y angle [name] -- the current one has no name.
    const auto ucs_line = [&](const Ucs& u, const std::string* name) {
        s += "UCS ";
        append_vec(s, u.origin);
        s += ' ';
        append_double(s, u.angle);
        if (name != nullptr) {
            s += ' ';
            s += enc(*name);
        }
        s += '\n';
    };
    if (!doc.ucs.is_world()) {
        ucs_line(doc.ucs, nullptr);
    }
    for (const NamedUcs& u : doc.named_ucs) {
        ucs_line(u.ucs, &u.name);
    }
    for (const NamedView& v : doc.views) {
        s += "VIEW ";
        append_vec(s, v.center);
        s += ' ';
        append_double(s, v.scale);
        s += ' ';
        s += enc(v.name);
        if (!v.layer_state.empty() || !v.category.empty()) {
            s += ' '; // v40: the layer snapshot
            s += enc(v.layer_state);
        }
        if (!v.category.empty()) {
            s += ' '; // v40: the view category
            s += enc(v.category);
        }
        s += '\n';
    }
    // v35: VPORTS -- the model window's tiles, then the saved configurations.
    const auto append_tile = [&](const char* key, const TiledViewport& t) {
        s += key;
        s += ' ';
        append_double(s, t.x0);
        s += ' ';
        append_double(s, t.y0);
        s += ' ';
        append_double(s, t.x1);
        s += ' ';
        append_double(s, t.y1);
        s += ' ';
        append_vec(s, t.center);
        s += ' ';
        append_double(s, t.height);
        s += '\n';
    };
    for (const TiledViewport& t : doc.vports) {
        append_tile("VPORT", t);
    }
    if (!doc.vports.empty()) {
        s += "VPORTACTIVE ";
        append_uint(s, static_cast<std::uint64_t>(std::max(0, doc.vports_active)));
        s += '\n';
    }
    for (const VportConfig& cfg : doc.saved_vports) {
        s += "VPORTSAVE ";
        append_uint(s, cfg.tiles.size());
        s += ' ';
        s += enc(cfg.name);
        s += '\n';
        for (const TiledViewport& t : cfg.tiles) {
            append_tile("VPORTCFG", t);
        }
    }
    for (const DocGroup& g : doc.groups) {
        s += "GROUP ";
        append_uint(s, g.selectable ? 1 : 0);
        s += ' ';
        append_uint(s, g.members.size());
        for (const auto& [k, i] : g.members) {
            s += ' ';
            append_uint(s, k);
            s += ' ';
            append_uint(s, i);
        }
        s += ' ';
        s += enc(g.name);
        s += ' ';
        s += enc(g.description);
        s += '\n';
    }
    // v20: TABLESTYLE + TABLE. The style table first, so a TABLE can reference it.
    // TABLESTYLE <title_h> <header_h> <data_h> <margin> <lw> <line ec4> <text ec4> name...
    for (const TableStyle& ts : doc.table_styles) {
        s += "TABLESTYLE ";
        append_double(s, ts.title_height);
        s += ' ';
        append_double(s, ts.header_height);
        s += ' ';
        append_double(s, ts.data_height);
        s += ' ';
        append_double(s, ts.margin);
        s += ' ';
        append_uint(s, ts.lineweight);
        s += ' ';
        append_ecolor(s, ts.line_color);
        append_ecolor(s, ts.text_color);
        s += ts.name; // absorbs the rest of the line, so it may contain spaces
        s += '\n';
    }
    if (doc.current_table_style != 0) { // v40: TABLESTYLE's current style
        s += "CURTABLESTYLE ";
        append_uint(s, doc.current_table_style);
        s += '\n';
    }
    // v40: MLEADERSTYLE arrow size landing distance text_height gap max_points text leader_type <name>
    // (written only when there is more than Standard as it starts).
    if (!(doc.mleader_styles.empty() || (doc.mleader_styles.size() == 1 && doc.mleader_styles[0] == MLeaderStyle{}))) {
        for (const MLeaderStyle& ms : doc.mleader_styles) {
            s += "MLEADERSTYLE ";
            append_uint(s, ms.arrow);
            s += ' ';
            append_double(s, ms.arrow_size);
            s += ' ';
            append_uint(s, ms.landing ? 1 : 0);
            s += ' ';
            append_double(s, ms.landing_distance);
            s += ' ';
            append_double(s, ms.text_height);
            s += ' ';
            append_double(s, ms.landing_gap);
            s += ' ';
            append_uint(s, ms.max_points);
            s += ' ';
            append_uint(s, ms.text ? 1 : 0);
            s += ' ';
            append_uint(s, ms.leader_type);
            s += ' ';
            s += ms.name; // absorbs the rest of the line
            s += '\n';
            if (!ms.block.empty()) {
                s += "MLEADERSTYLEBLOCK "; // v47: Multileader type Block, its source block
                s += ms.block;              // absorbs the rest of the line
                s += '\n';
            }
        }
        s += "CURMLEADERSTYLE ";
        append_uint(s, doc.current_mleader_style);
        s += '\n';
    }
    // TABLE rows cols has_title has_header px py rot style <props7>; then one line of
    // column widths, one of row heights, then per cell: "span_cols span_rows align" and
    // the raw text on the following line (it may contain spaces, so it cannot be a token).
    // v40: PATTERN <name>, then a PATLINE angle ox oy dx dy [dashes...] for each family --
    // the drawing's own hatch patterns.
    for (const hatch::Pattern& p : doc.patterns) {
        s += "PATTERN ";
        s += enc(p.name);
        s += '\n';
        for (const hatch::PatternLine& l : p.lines) {
            s += "PATLINE ";
            append_double(s, l.angle);
            s += ' ';
            append_vec(s, l.origin);
            s += ' ';
            append_vec(s, l.delta);
            for (const double d : l.dashes) {
                s += ' ';
                append_double(s, d);
            }
            s += '\n';
        }
    }
    // v40: DATALINK <name> <path> (spaces escaped as in PAGESETUP); a linked TABLE carries
    // the link's index as one more token.
    for (const DataLink& dl : doc.data_links) {
        s += "DATALINK ";
        s += enc(dl.name);
        s += ' ';
        s += enc(dl.path);
        if (!dl.sheet.empty() || !dl.range.empty()) { // v40: the sheet and the range
            s += ' ';
            s += enc(dl.sheet);
            s += ' ';
            s += enc(dl.range);
        }
        s += '\n';
    }
    for (const DocTable& t : doc.tables) {
        s += "TABLE ";
        append_uint(s, t.rows);
        s += ' ';
        append_uint(s, t.cols);
        s += ' ';
        append_uint(s, t.has_title ? 1 : 0);
        s += ' ';
        append_uint(s, t.has_header ? 1 : 0);
        s += ' ';
        append_vec(s, t.pos);
        s += ' ';
        append_double(s, t.rotation);
        s += ' ';
        append_uint(s, t.style);
        append_props(s, t.props);
        if (t.link != 0xFFFF) {
            s += ' ';
            append_uint(s, t.link);
        }
        s += '\n';
        for (std::size_t k = 0; k < t.col_widths.size(); ++k) {
            if (k != 0) {
                s += ' ';
            }
            append_double(s, t.col_widths[k]);
        }
        s += '\n';
        for (std::size_t k = 0; k < t.row_heights.size(); ++k) {
            if (k != 0) {
                s += ' ';
            }
            append_double(s, t.row_heights[k]);
        }
        s += '\n';
        for (const DocTableCell& c : t.cells) {
            append_uint(s, c.span_cols);
            s += ' ';
            append_uint(s, c.span_rows);
            s += ' ';
            append_uint(s, c.align);
            s += '\n';
            s += escape(c.text, true); // v51: table cells can contain line breaks and literal escapes.
            s += '\n';
        }
    }
    // v18: raster images. IMAGEDEF <pixel_w> <pixel_h> <b64chunks> <sourcelen>; then the
    // source line, then `b64chunks` lines of base64. Chunking is forced by the format
    // being line-oriented -- an embedded PNG is far too long for one record.
    for (const DocImageDef& d : doc.image_defs) {
        const std::string b64 = base64_encode(d.bytes);
        constexpr std::size_t kChunk = 76; // classic base64 line length
        const std::size_t chunks = (b64.size() + kChunk - 1) / kChunk;
        s += "IMAGEDEF ";
        append_uint(s, d.pixel_w);
        s += ' ';
        append_uint(s, d.pixel_h);
        s += ' ';
        append_uint(s, chunks);
        s += '\n';
        s += d.source; // may be empty (embedded-only) and may contain spaces
        s += '\n';
        for (std::size_t k = 0; k < chunks; ++k) {
            s += b64.substr(k * kChunk, kChunk);
            s += '\n';
        }
    }
    // IMAGE def px py w h rot clipped u0 v0 u1 v1 <props7>
    for (const DocImage& im : doc.images) {
        s += "IMAGE ";
        append_uint(s, im.def);
        s += ' ';
        append_vec(s, im.pos);
        s += ' ';
        append_double(s, im.width);
        s += ' ';
        append_double(s, im.height);
        s += ' ';
        append_double(s, im.rotation);
        s += ' ';
        append_uint(s, im.clipped ? 1 : 0);
        s += ' ';
        append_double(s, im.clip_u0);
        s += ' ';
        append_double(s, im.clip_v0);
        s += ' ';
        append_double(s, im.clip_u1);
        s += ' ';
        append_double(s, im.clip_v1);
        append_props(s, im.props);
        s += '\n';
        if (!im.clip_polygon.empty()) {
            // v33: the polygonal clip boundary, in image fractions, on the next line.
            s += "IMAGECLIP ";
            append_uint(s, im.clip_polygon.size());
            for (const Vec2& p : im.clip_polygon) {
                s += ' ';
                append_vec(s, p);
            }
            s += '\n';
        }
    }
    // v17: GD&T. FCF <cellcount> px py rot style <props7> <override16>; then one RAW cell
    // string per following line (cells may contain spaces, so they cannot be tokens --
    // the same reason TEXT puts its content on its own line).
    for (const DocFcf& f : doc.fcfs) {
        s += "FCF ";
        append_uint(s, f.cells.size());
        s += ' ';
        append_vec(s, f.pos);
        s += ' ';
        append_double(s, f.rotation);
        s += ' ';
        append_uint(s, f.style);
        append_props(s, f.props);
        append_overrides(s, f.overrides);
        s += '\n';
        for (const std::string& c : f.cells) {
            s += c;
            s += '\n';
        }
    }
    // DATUM tipx tipy px py rot style <props7> <override16>; the letter on the next line.
    for (const DocDatum& d : doc.datums) {
        s += "DATUM ";
        append_vec(s, d.tip);
        s += ' ';
        append_vec(s, d.pos);
        s += ' ';
        append_double(s, d.rotation);
        s += ' ';
        append_uint(s, d.style);
        append_props(s, d.props);
        append_overrides(s, d.overrides);
        s += '\n';
        s += d.letter;
        s += '\n';
    }
    // v45: the objects' own transparency and ByBlock properties, where they have any --
    // XPROPS <scope: - or a block's index> <list> <index> <transparency> <ByBlock bits> --
    // and the draw order, bottom first: DRAWORDER <count>, then <list> <index> per object.
    const auto xprops = [&](const std::string& scope, const auto& d) {
        for_each_entity_props(d, [&](const char* list, std::size_t i, const EntityProps& p) {
            if (p.transparency != EntityProps::kTransparencyByLayer || p.by_block != 0 || p.field_id != 0) {
                s += "XPROPS " + scope + ' ' + list + ' ';
                append_uint(s, i);
                s += ' ';
                append_uint(s, p.transparency);
                s += ' ';
                append_uint(s, p.by_block);
                if (p.field_id != 0) { // v52: the number fields name the object by
                    s += ' ';
                    append_uint(s, p.field_id);
                }
                s += '\n';
            }
        });
    };
    xprops("-", doc);
    for (std::size_t b = 0; b < doc.block_defs.size(); ++b) {
        xprops(std::to_string(b), doc.block_defs[b]);
    }
    // v55: the objects' handles. HANDSEED <hex>, then for each list that has them
    // HANDLES <scope> <list> <count> <first, hex> <+ or - the step from the one before, hex> ...
    // (a drawing made in order has steps of +1: about 3 bytes an object).
    if (doc.handle_seed != 0) {
        s += "HANDSEED ";
        append_hex(s, doc.handle_seed);
        s += '\n';
    }
    const auto handles = [&](const std::string& scope, const auto& d) {
        const char* open_list = nullptr;
        std::vector<std::uint64_t> values;
        const auto flush = [&]() {
            if (open_list != nullptr && std::any_of(values.begin(), values.end(), [](std::uint64_t v) { return v != 0; })) {
                s += "HANDLES " + scope + ' ' + open_list + ' ';
                append_uint(s, values.size());
                std::uint64_t before = 0;
                for (std::size_t i = 0; i < values.size(); ++i) {
                    s += ' ';
                    if (i == 0) {
                        append_hex(s, values[i]);
                    } else if (values[i] >= before) {
                        s += '+';
                        append_hex(s, values[i] - before);
                    } else {
                        s += '-';
                        append_hex(s, before - values[i]);
                    }
                    before = values[i];
                }
                s += '\n';
            }
            values.clear();
        };
        for_each_entity_props(d, [&](const char* list, std::size_t, const ObjectProps& p) {
            if (open_list == nullptr || std::string_view(open_list) != list) {
                flush();
                open_list = list;
            }
            values.push_back(p.handle);
        });
        flush();
    };
    handles("-", doc);
    for (std::size_t b = 0; b < doc.block_defs.size(); ++b) {
        handles(std::to_string(b), doc.block_defs[b]);
    }
    struct Drawn {
        std::uint32_t order;
        const char* list;
        std::size_t index;
    };
    std::vector<Drawn> drawn;
    bool ordered = false;
    for_each_entity_props(doc, [&](const char* list, std::size_t i, const EntityProps& p) {
        drawn.push_back(Drawn{p.order, list, i});
        ordered = ordered || p.order != 0;
    });
    if (ordered) {
        std::stable_sort(drawn.begin(), drawn.end(), [](const Drawn& a, const Drawn& b) { return a.order < b.order; });
        s += "DRAWORDER ";
        append_uint(s, drawn.size());
        for (const Drawn& d : drawn) {
            s += ' ';
            s += d.list;
            s += ' ';
            append_uint(s, d.index);
        }
        s += '\n';
    }

    s += "END\n";
    return s;
}

// An annotative dimension's or leader's sizes are its style's times the annotation scale's
// factor in model space, and as they are on a layout: not written with each of them.
static void set_annotation_overrides(Document& doc) {
    const auto each = [&](auto& list) {
        for (auto& d : list) {
            const bool on = d.props.annotative();
            d.overrides.set(DimOverrides::kScale, on);
            d.overrides.scale = on && d.props.space() == 0 ? doc.annotation_factor : 1.0;
        }
    };
    each(doc.dims);
    each(doc.leaders);
    each(doc.mleaders);
    each(doc.fcfs);
    each(doc.datums);
}

IoResult parse_native(std::string_view text, Document& out) {
    Document doc;
    struct XProps {
        std::string scope; ///< "-" the drawing, else a block's index
        std::string list;
        std::size_t index = 0;
        std::uint8_t transparency = EntityProps::kTransparencyByLayer;
        std::uint8_t by_block = 0;
        std::uint16_t field_id = 0;
    };
    std::vector<XProps> xprops;                               // v45
    struct HandleList {
        std::string scope;
        std::string list;
        std::vector<std::uint64_t> values;
    };
    std::vector<HandleList> handle_lists; // v55
    std::vector<std::pair<std::string, std::size_t>> drawn; // v45: bottom first
    doc.layers.clear();     // built from the file (or defaulted below for v1)
    doc.dimstyles.clear();  // built from DIMSTYLE records (defaulted below if none)
    bool header_seen = false;
    bool end_seen = false;
    std::uint32_t version = 0;
    std::size_t line_no = 0;

    // Entity records route to model space by default, or to the block currently being
    // read between BLOCKDEF and ENDBLOCKDEF (v9). The DocBlockDef is a stable local, so
    // the target pointers stay valid as it is filled then moved into the doc.
    DocBlockDef cur_block;
    bool in_block = false;
    std::vector<DocLine>* t_lines = &doc.lines;
    std::vector<DocCircle>* t_circles = &doc.circles;
    std::vector<DocArc>* t_arcs = &doc.arcs;
    std::vector<DocPolyline>* t_polylines = &doc.polylines;
    std::vector<DocText>* t_texts = &doc.texts;
    std::vector<DocAttDef>* t_attdefs = &doc.attdefs;
    std::vector<DocMText>* t_mtexts = &doc.mtexts;
    std::vector<DocInsert>* t_inserts = &doc.inserts;
    std::vector<DocHatch>* t_hatches = &doc.hatches;
    std::vector<DocMLine>* t_mlines = &doc.mlines;
    const auto target_model = [&] {
        t_lines = &doc.lines;
        t_circles = &doc.circles;
        t_arcs = &doc.arcs;
        t_polylines = &doc.polylines;
        t_texts = &doc.texts;
        t_attdefs = &doc.attdefs;
        t_mtexts = &doc.mtexts;
        t_inserts = &doc.inserts;
        t_hatches = &doc.hatches;
        t_mlines = &doc.mlines;
    };
    const auto target_block = [&] {
        t_lines = &cur_block.lines;
        t_circles = &cur_block.circles;
        t_arcs = &cur_block.arcs;
        t_polylines = &cur_block.polylines;
        t_texts = &cur_block.texts;
        t_attdefs = &cur_block.attdefs;
        t_mtexts = &cur_block.mtexts;
        t_inserts = &cur_block.inserts;
        t_hatches = &cur_block.hatches;
        t_mlines = &cur_block.mlines;
    };

    const auto fail = [&](const std::string& why) {
        return IoResult::failure("Line " + std::to_string(line_no) + ": " + why);
    };

    std::istringstream in{std::string(text)};
    // v10: a font-name line follows the content of TEXT/MTEXT/LEADER/MLEADER. Older files
    // have none -> the stroke font (""). Returns false only on a truncated v10 record.
    // Reads one raw following line (content that may be empty or contain spaces, so it
    // cannot be tokenised). Shared by the v15 DIM prefix/suffix.
    const auto read_line = [&](std::string& out_line) -> bool {
        out_line.clear();
        if (!std::getline(in, out_line)) {
            return false;
        }
        ++line_no;
        if (!out_line.empty() && out_line.back() == '\r') {
            out_line.pop_back();
        }
        return true;
    };
    const auto read_font = [&](std::string& font) -> bool {
        font.clear();
        if (version < 10) {
            return true;
        }
        if (!std::getline(in, font)) {
            return false;
        }
        ++line_no;
        if (!font.empty() && font.back() == '\r') {
            font.pop_back();
        }
        return true;
    };
    std::string raw;
    std::vector<double> vals;
    bool mline_styles_read = false;
    // Reads a fixed-geometry entity: `geom` doubles, then (v2) 7 prop ints.
    const auto read_fixed = [&](const std::vector<std::string_view>& tok, std::size_t geom,
                                EntityProps& props) -> bool {
        vals.clear();
        if (!parse_doubles(tok, 1, geom, vals)) {
            return false;
        }
        if (version >= 2) {
            if (!parse_props(tok, 1 + geom, props)) {
                return false;
            }
            return tok.size() == 1 + geom + 7;
        }
        return tok.size() == 1 + geom;
    };

    while (std::getline(in, raw)) {
        ++line_no;
        const std::vector<std::string_view> tok = tokenize(raw);
        if (tok.empty()) {
            continue;
        }
        const std::string_view key = tok[0];

        if (!header_seen) {
            std::uint64_t ver = 0;
            if (key != "MUSACAD" || tok.size() != 2 || !to_uint(tok[1], ver)) {
                return fail("expected MUSACAD header");
            }
            if (ver == 0 || ver > kFormatVersion) {
                return IoResult::failure("Unsupported file format version " + std::to_string(ver) +
                                         ".");
            }
            version = static_cast<std::uint32_t>(ver);
            doc.format_version = version;
            header_seen = true;
            continue;
        }

        if (key == "END") {
            end_seen = true;
            break;
        }
        if (key == "UNITS") {
            doc.units = tok.size() >= 2 ? std::string(tok[1]) : "unitless";
        } else if (key == "CURRENT") {
            std::uint64_t idx = 0;
            if (tok.size() != 2 || !to_uint(tok[1], idx)) {
                return fail("malformed CURRENT");
            }
            doc.current_layer = static_cast<std::uint16_t>(idx);
        } else if (key == "LTSCALE") {
            double ls = 1.0;
            if (tok.size() != 2 || !to_double(tok[1], ls)) {
                return fail("malformed LTSCALE");
            }
            doc.ltscale = ls;
        } else if (key == "TIMES") {
            double es = 0.0;
            if (tok.size() != 4 || !to_double(tok[3], es)) {
                return fail("malformed TIMES");
            }
            try {
                doc.times.created = std::stoll(std::string(tok[1]));
                doc.times.updated = std::stoll(std::string(tok[2]));
            } catch (const std::exception&) {
                return fail("malformed TIMES");
            }
            doc.times.edit_seconds = es;
        } else if (key == "DWGPROP") {
            if (tok.size() != 3) {
                return fail("malformed DWGPROP");
            }
            const auto dec = [](std::string_view t) -> std::string {
                std::string r(t);
                for (char& c : r) {
                    if (c == '\x1f') {
                        c = ' ';
                    }
                }
                return r == "-" ? std::string{} : r;
            };
            const std::string k(tok[1]);
            const std::string v = dec(tok[2]);
            if (k == "title") {
                doc.props.title = v;
            } else if (k == "subject") {
                doc.props.subject = v;
            } else if (k == "author") {
                doc.props.author = v;
            } else if (k == "keywords") {
                doc.props.keywords = v;
            } else if (k == "comments") {
                doc.props.comments = v;
            } else if (k == "hyperlink") {
                doc.props.hyperlink_base = v;
            } else if (k.rfind("c:", 0) == 0) {
                doc.props.custom.emplace_back(dec(std::string_view(k).substr(2)), v);
            } else {
                return fail("malformed DWGPROP key");
            }
        } else if (key == "CANNOSCALE") {
            double factor = 1.0;
            if (tok.size() < 2 || !to_double(tok[1], factor) || !(factor > 0.0) || !std::isfinite(factor)) {
                return fail("malformed CANNOSCALE");
            }
            doc.annotation_factor = factor;
            doc.annotation_scale = tok.size() > 2 ? std::string(tok[2]) : annotation_scale_name(factor);
            for (std::size_t k = 3; k < tok.size(); ++k) {
                doc.annotation_scale += ' ' + std::string(tok[k]);
            }
        } else if (key == "CONSTRAINTBAR") {
            doc.constraints.bars = tok.size() < 2 || tok[1] != "0";
        } else if (key == "PARAMETER" || key == "CONSTRAINT") {
            const auto text_of = [](std::string_view t) {
                std::string r(t == "-" ? std::string_view{} : t);
                std::replace(r.begin(), r.end(), '\x1f', ' ');
                return r;
            };
            if (key == "PARAMETER") {
                Parameter p;
                if (tok.size() != 4 || !parameter_name_ok(tok[1]) || !to_double(tok[2], p.value) || !std::isfinite(p.value)) {
                    return fail("malformed PARAMETER");
                }
                p.name = std::string(tok[1]);
                p.expression = text_of(tok[3]);
                doc.constraints.parameters.push_back(std::move(p));
                continue;
            }
            Constraint c;
            std::uint64_t kind = 0;
            std::uint64_t mode = 0;
            std::uint64_t dimension = 0;
            std::uint64_t n = 0;
            if (tok.size() < 9 || !to_uint(tok[1], kind) || kind > static_cast<std::uint64_t>(ConstraintKind::Smooth) ||
                !to_uint(tok[2], mode) || mode > 255 || !to_uint(tok[3], dimension) || dimension > 0xFFFF ||
                !to_double(tok[4], c.value) || !std::isfinite(c.value) || !to_uint(tok[7], n) || n == 0 || n > 3 ||
                tok.size() < 9 + 3 * n) {
                return fail("malformed CONSTRAINT");
            }
            c.kind = static_cast<ConstraintKind>(kind);
            c.mode = static_cast<std::uint8_t>(mode);
            c.dimension = static_cast<std::uint16_t>(dimension);
            c.name = text_of(tok[5]);
            c.expression = text_of(tok[6]);
            if (is_dimensional(c.kind) && !parameter_name_ok(c.name)) {
                return fail("malformed CONSTRAINT");
            }
            for (std::size_t i = 0; i < n; ++i) {
                std::uint64_t object = 0;
                std::uint64_t part = 0;
                std::uint64_t point = 0;
                if (!to_uint(tok[8 + 3 * i], object) || object == 0 || object > 0xFFFF || !to_uint(tok[9 + 3 * i], part) ||
                    part > 0xFFFF || !to_uint(tok[10 + 3 * i], point) || point > 1) {
                    return fail("malformed CONSTRAINT");
                }
                c.refs.push_back({static_cast<std::uint16_t>(object), static_cast<std::uint16_t>(part), point != 0});
            }
            std::uint64_t m = 0;
            const std::size_t at = 8 + 3 * n;
            if (!to_uint(tok[at], m) || tok.size() != at + 1 + m) {
                return fail("malformed CONSTRAINT");
            }
            for (std::size_t i = 0; i < m; ++i) {
                double v = 0.0;
                if (!to_double(tok[at + 1 + i], v) || !std::isfinite(v)) {
                    return fail("malformed CONSTRAINT");
                }
                c.fixed.push_back(v);
            }
            doc.constraints.constraints.push_back(std::move(c));
        } else if (key == "LTSCALEMODE") {
            std::uint64_t ps = 1;
            std::uint64_t ms = 1;
            if (tok.size() != 3 || !to_uint(tok[1], ps) || !to_uint(tok[2], ms)) {
                return fail("malformed LTSCALEMODE");
            }
            doc.psltscale = ps != 0;
            doc.msltscale = ms != 0;
        } else if (key == "TEXTSTYLE") {
            if (tok.size() != 6 && tok.size() != 7) {
                return fail("malformed TEXTSTYLE");
            }
            const auto dec = [](std::string_view t) -> std::string {
                std::string r(t);
                for (char& c : r) {
                    if (c == '\x1f') {
                        c = ' ';
                    }
                }
                return r == "-" ? std::string{} : r;
            };
            TextStyle ts;
            if (!to_double(tok[1], ts.height) || !to_double(tok[2], ts.width_factor) ||
                !to_double(tok[3], ts.oblique)) {
                return fail("malformed TEXTSTYLE");
            }
            ts.name = dec(tok[4]);
            ts.font = dec(tok[5]);
            if (tok.size() == 7) {
                std::uint64_t gen = 0;
                if (!to_uint(tok[6], gen)) {
                    return fail("malformed TEXTSTYLE flags");
                }
                ts.backwards = (gen & 2u) != 0;
                ts.upside_down = (gen & 4u) != 0;
                ts.vertical = (gen & 8u) != 0;
                ts.annotative = (gen & 16u) != 0;
            }
            doc.text_styles.push_back(std::move(ts));
        } else if (key == "IMAGEFRAME") {
            std::uint64_t mode = 1;
            if (tok.size() != 2 || !to_uint(tok[1], mode) || mode > 2) {
                return fail("malformed IMAGEFRAME");
            }
            doc.image_frame = static_cast<std::uint8_t>(mode);
        } else if (key == "ATTDISP") {
            std::uint64_t mode = 0;
            if (tok.size() != 2 || !to_uint(tok[1], mode) || mode > 2) {
                return fail("malformed ATTDISP");
            }
            doc.attdisp = static_cast<std::uint8_t>(mode);
        } else if (key == "FILLMODE") {
            std::uint64_t on = 1;
            if (tok.size() != 2 || !to_uint(tok[1], on)) {
                return fail("malformed FILLMODE");
            }
            doc.fillmode = on != 0;
        } else if (key == "POINTMODE") {
            std::uint64_t mode = 0;
            if (tok.size() != 3 || !to_uint(tok[1], mode) || !to_double(tok[2], doc.pdsize)) {
                return fail("malformed POINTMODE");
            }
            doc.pdmode = static_cast<std::uint8_t>(std::min<std::uint64_t>(mode, 100));
        } else if (key == "PATTERN") {
            if (tok.size() != 2) {
                return fail("malformed PATTERN");
            }
            hatch::Pattern p;
            p.name = std::string(tok[1]);
            for (char& ch : p.name) {
                ch = ch == '\x1f' ? ' ' : ch;
            }
            doc.patterns.push_back(std::move(p));
        } else if (key == "PATLINE") {
            vals.clear();
            if (doc.patterns.empty() || tok.size() < 6 || !parse_doubles(tok, 1, tok.size() - 1, vals)) {
                return fail("malformed PATLINE");
            }
            hatch::PatternLine l;
            l.angle = vals[0];
            l.origin = {vals[1], vals[2]};
            l.delta = {vals[3], vals[4]};
            l.dashes.assign(vals.begin() + 5, vals.end());
            doc.patterns.back().lines.push_back(std::move(l));
        } else if (key == "DATALINK") {
            if (tok.size() != 3 && tok.size() != 5) {
                return fail("malformed DATALINK");
            }
            const auto dec = [](std::string_view t) -> std::string {
                std::string r(t);
                for (char& c : r) {
                    if (c == '\x1f') {
                        c = ' ';
                    }
                }
                return r == "-" ? std::string{} : r;
            };
            doc.data_links.push_back(DataLink{dec(tok[1]), dec(tok[2]), tok.size() == 5 ? dec(tok[3]) : std::string(),
                                              tok.size() == 5 ? dec(tok[4]) : std::string()});
        } else if (key == "INSBASE") {
            vals.clear();
            if (tok.size() != 3 || !parse_doubles(tok, 1, 2, vals)) {
                return fail("malformed INSBASE");
            }
            doc.insbase = {vals[0], vals[1]};
        } else if (key == "LIMITS") {
            std::uint64_t on = 0;
            vals.clear();
            if (tok.size() != 6 || !parse_doubles(tok, 1, 4, vals) || !to_uint(tok[5], on)) {
                return fail("malformed LIMITS");
            }
            doc.limits_min = {vals[0], vals[1]};
            doc.limits_max = {vals[2], vals[3]};
            doc.limits_on = on != 0;
        } else if (key == "WIPEOUTFRAME") {
            std::uint64_t on = 1;
            if (tok.size() != 2 || !to_uint(tok[1], on)) {
                return fail("malformed WIPEOUTFRAME");
            }
            doc.wipeout_frames = on != 0;
            doc.wipeout_frames_plot = on != 2;
        } else if (key == "CURDIMSTYLE") {
            std::uint64_t i = 0;
            if (tok.size() != 2 || !to_uint(tok[1], i)) {
                return fail("malformed CURDIMSTYLE");
            }
            doc.current_dimstyle = static_cast<std::uint16_t>(i);
        } else if (key == "MLEADERSTYLE") {
            std::uint64_t arrow = 0, landing = 1, maxp = 2, txt = 1, ltype = 0;
            MLeaderStyle ms;
            if (tok.size() < 11 || !to_uint(tok[1], arrow) || !to_double(tok[2], ms.arrow_size) ||
                !to_uint(tok[3], landing) || !to_double(tok[4], ms.landing_distance) ||
                !to_double(tok[5], ms.text_height) || !to_double(tok[6], ms.landing_gap) || !to_uint(tok[7], maxp) ||
                !to_uint(tok[8], txt) || !to_uint(tok[9], ltype) || ltype > 2) {
                return fail("malformed MLEADERSTYLE");
            }
            ms.leader_type = static_cast<std::uint8_t>(ltype);
            ms.arrow = static_cast<std::uint8_t>(std::min<std::uint64_t>(arrow, 3));
            ms.landing = landing != 0;
            ms.max_points = static_cast<std::uint8_t>(std::min<std::uint64_t>(maxp, 99));
            ms.text = txt != 0;
            ms.name = std::string(tok[10]);
            for (std::size_t i = 11; i < tok.size(); ++i) {
                ms.name += ' ';
                ms.name += std::string(tok[i]);
            }
            doc.mleader_styles.push_back(std::move(ms));
        } else if (key == "MLEADERSTYLEBLOCK") {
            if (doc.mleader_styles.empty() || tok.size() < 2) {
                return fail("malformed MLEADERSTYLEBLOCK");
            }
            std::string name(tok[1]);
            for (std::size_t i = 2; i < tok.size(); ++i) {
                name += ' ';
                name += std::string(tok[i]);
            }
            doc.mleader_styles.back().block = std::move(name);
        } else if (key == "CURMLEADERSTYLE") {
            std::uint64_t i = 0;
            if (tok.size() != 2 || !to_uint(tok[1], i)) {
                return fail("malformed CURMLEADERSTYLE");
            }
            doc.current_mleader_style = static_cast<std::uint16_t>(i);
        } else if (key == "CURTABLESTYLE") {
            std::uint64_t i = 0;
            if (tok.size() != 2 || !to_uint(tok[1], i)) {
                return fail("malformed CURTABLESTYLE");
            }
            doc.current_table_style = static_cast<std::uint16_t>(i);
        } else if (key == "CURTEXTSTYLE") {
            std::uint64_t i = 0;
            if (tok.size() != 2 || !to_uint(tok[1], i)) {
                return fail("malformed CURTEXTSTYLE");
            }
            doc.current_text_style = static_cast<std::uint16_t>(i);
        } else if (key == "UNITSFMT") {
            std::uint64_t v[5] = {2, 4, 0, 0, 0};
            std::uint64_t ins = 0;
            std::uint64_t meas = 0;
            if (tok.size() < 7 || tok.size() > 9 || !to_uint(tok[1], v[0]) || !to_uint(tok[2], v[1]) ||
                !to_uint(tok[3], v[2]) || !to_uint(tok[4], v[3]) || !to_uint(tok[5], v[4]) ||
                !to_double(tok[6], doc.display_units.base_angle) ||
                (tok.size() >= 8 && !to_uint(tok[7], ins)) || (tok.size() == 9 && !to_uint(tok[8], meas))) {
                return fail("malformed UNITSFMT");
            }
            doc.display_units.insunits = static_cast<std::uint8_t>(std::min<std::uint64_t>(ins, 20));
            doc.display_units.measurement = meas != 0 ? 1 : 0;
            doc.display_units.linear = static_cast<LinearFormat>(std::clamp<std::uint64_t>(v[0], 1, 5));
            doc.display_units.linear_precision = static_cast<std::uint8_t>(std::min<std::uint64_t>(v[1], 8));
            doc.display_units.angular = static_cast<AngleFormat>(std::min<std::uint64_t>(v[2], 4));
            doc.display_units.angular_precision = static_cast<std::uint8_t>(std::min<std::uint64_t>(v[3], 8));
            doc.display_units.clockwise = v[4] != 0;
        } else if (key == "VPORT" || key == "VPORTCFG") {
            // VPORT x0 y0 x1 y1 cx cy height (v35); VPORTCFG belongs to the VPORTSAVE above.
            vals.clear();
            if (tok.size() != 8 || !parse_doubles(tok, 1, 7, vals)) {
                return fail("malformed " + std::string(key));
            }
            TiledViewport t;
            t.x0 = vals[0];
            t.y0 = vals[1];
            t.x1 = vals[2];
            t.y1 = vals[3];
            t.center = {vals[4], vals[5]};
            t.height = vals[6];
            if (key == "VPORT") {
                doc.vports.push_back(t);
            } else if (doc.saved_vports.empty()) {
                return fail("VPORTCFG without VPORTSAVE");
            } else {
                doc.saved_vports.back().tiles.push_back(t);
            }
        } else if (key == "VPORTACTIVE") {
            std::uint64_t a = 0;
            if (tok.size() != 2 || !to_uint(tok[1], a)) {
                return fail("malformed VPORTACTIVE");
            }
            doc.vports_active = static_cast<int>(a);
        } else if (key == "VPORTSAVE") {
            // VPORTSAVE n name... (spaces in the name are \x1f-escaped like VIEW's).
            std::uint64_t n = 0;
            if (tok.size() < 3 || !to_uint(tok[1], n)) {
                return fail("malformed VPORTSAVE");
            }
            std::string name(tok[2]);
            for (std::size_t i = 3; i < tok.size(); ++i) {
                name += ' ';
                name += std::string(tok[i]);
            }
            for (char& ch : name) {
                if (ch == '\x1f') {
                    ch = ' ';
                }
            }
            doc.saved_vports.push_back(VportConfig{name == "-" ? std::string() : name, {}});
        } else if (key == "VIEW") {
            if (tok.size() < 5 || tok.size() > 7) {
                return fail("malformed VIEW");
            }
            const auto dec = [](std::string_view t) -> std::string {
                std::string r(t);
                for (char& c : r) {
                    if (c == '\x1f') {
                        c = ' ';
                    }
                }
                return r == "-" ? std::string{} : r;
            };
            NamedView v;
            if (!to_double(tok[1], v.center.x) || !to_double(tok[2], v.center.y) ||
                !to_double(tok[3], v.scale)) {
                return fail("malformed VIEW");
            }
            v.name = dec(tok[4]);
            if (tok.size() >= 6) {
                v.layer_state = dec(tok[5]);
            }
            if (tok.size() == 7) {
                v.category = dec(tok[6]);
            }
            doc.views.push_back(std::move(v));
        } else if (key == "UCS") {
            Ucs u;
            if ((tok.size() != 4 && tok.size() != 5) || !to_double(tok[1], u.origin.x) ||
                !to_double(tok[2], u.origin.y) || !to_double(tok[3], u.angle)) {
                return fail("malformed UCS");
            }
            if (tok.size() == 4) {
                doc.ucs = u;
            } else {
                std::string name(tok[4]);
                std::replace(name.begin(), name.end(), '\x1f', ' ');
                doc.named_ucs.push_back({std::move(name), u});
            }
        } else if (key == "GROUP") {
            std::uint64_t sel = 0;
            std::uint64_t n = 0;
            if (tok.size() < 5 || !to_uint(tok[1], sel) || !to_uint(tok[2], n) ||
                tok.size() != 5 + 2 * n) {
                return fail("malformed GROUP");
            }
            const auto dec = [](std::string_view t) -> std::string {
                std::string r(t);
                for (char& c : r) {
                    if (c == '\x1f') {
                        c = ' ';
                    }
                }
                return r == "-" ? std::string{} : r;
            };
            DocGroup g;
            g.selectable = sel != 0;
            for (std::uint64_t i = 0; i < n; ++i) {
                std::uint64_t k = 0;
                std::uint64_t idx = 0;
                if (!to_uint(tok[3 + 2 * i], k) || !to_uint(tok[4 + 2 * i], idx)) {
                    return fail("malformed GROUP member");
                }
                g.members.emplace_back(static_cast<std::uint8_t>(k), static_cast<std::uint32_t>(idx));
            }
            g.name = dec(tok[3 + 2 * n]);
            g.description = dec(tok[4 + 2 * n]);
            doc.groups.push_back(std::move(g));
        } else if (key == "LAYOUT") {
            // LAYOUT id name paper target pw ph land area wminx wminy wmaxx wmaxy fit snum sden
            //        center offx offy plw style   (the PAGESETUP fields after the id)
            if (tok.size() < 21 || tok.size() > 23) {
                return fail("malformed LAYOUT");
            }
            const auto dec = [](std::string_view t) -> std::string {
                std::string r(t);
                for (char& c : r) {
                    if (c == '\x1f') {
                        c = ' ';
                    }
                }
                return r == "-" ? std::string{} : r;
            };
            Layout l;
            std::uint64_t id = 0;
            double d[8];
            std::uint64_t u[6];
            const bool ok = to_uint(tok[1], id) && to_double(tok[5], l.page.paper_w_mm) &&
                            to_double(tok[6], l.page.paper_h_mm) && to_uint(tok[7], u[0]) &&
                            to_uint(tok[8], u[1]) && to_double(tok[9], d[0]) &&
                            to_double(tok[10], d[1]) && to_double(tok[11], d[2]) &&
                            to_double(tok[12], d[3]) && to_uint(tok[13], u[2]) &&
                            to_double(tok[14], d[4]) && to_double(tok[15], d[5]) &&
                            to_uint(tok[16], u[3]) && to_double(tok[17], d[6]) &&
                            to_double(tok[18], d[7]) && to_uint(tok[19], u[4]) &&
                            to_uint(tok[20], u[5]);
            if (!ok || id == 0 || id > 15) {
                return fail("malformed LAYOUT");
            }
            l.page.center = u[3] != 0;
            l.page.off_x_mm = d[6];
            l.page.off_y_mm = d[7];
            l.page.plot_lineweights = u[4] != 0;
            l.page.style = static_cast<std::uint8_t>(u[5]);
            l.id = static_cast<std::uint8_t>(id);
            l.name = dec(tok[2]);
            l.page.paper = dec(tok[3]);
            l.page.target = dec(tok[4]);
            l.page.landscape = u[0] != 0;
            l.page.area = static_cast<std::uint8_t>(u[1]);
            l.page.win_min = {d[0], d[1]};
            l.page.win_max = {d[2], d[3]};
            l.page.fit = u[2] != 0;
            l.page.scale_num = d[4];
            l.page.scale_den = d[5];
            if (tok.size() >= 22) {
                l.page.name = dec(tok[21]);
            }
            if (tok.size() == 23) {
                l.page.style_table = dec(tok[22]);
            }
            doc.layouts.push_back(std::move(l));
        } else if (key == "ACTIVESPACE") {
            std::uint64_t sp = 0;
            if (tok.size() != 2 || !to_uint(tok[1], sp) || sp > 15) {
                return fail("malformed ACTIVESPACE");
            }
            doc.active_space = static_cast<std::uint8_t>(sp);
        } else if (key == "PAGESETUP") {
            // PAGESETUP name paper target pw ph land area wminx wminy wmaxx wmaxy fit
            //           snum sden center offx offy plw style  (3 strings space-escaped)
            if (tok.size() != 20 && tok.size() != 21) {
                return fail("malformed PAGESETUP");
            }
            const auto dec = [](std::string_view t) -> std::string {
                std::string r(t);
                for (char& c : r) {
                    if (c == '\x1f') {
                        c = ' ';
                    }
                }
                return r == "-" ? std::string{} : r;
            };
            PageSetup ps;
            ps.name = dec(tok[1]);
            ps.paper = dec(tok[2]);
            ps.target = dec(tok[3]);
            double d[8];
            std::uint64_t u[6];
            const bool ok = to_double(tok[4], ps.paper_w_mm) && to_double(tok[5], ps.paper_h_mm) &&
                            to_uint(tok[6], u[0]) && to_uint(tok[7], u[1]) &&
                            to_double(tok[8], d[0]) && to_double(tok[9], d[1]) &&
                            to_double(tok[10], d[2]) && to_double(tok[11], d[3]) &&
                            to_uint(tok[12], u[2]) && to_double(tok[13], d[4]) &&
                            to_double(tok[14], d[5]) && to_uint(tok[15], u[3]) &&
                            to_double(tok[16], d[6]) && to_double(tok[17], d[7]) &&
                            to_uint(tok[18], u[4]) && to_uint(tok[19], u[5]);
            if (!ok || u[1] > 2 || u[5] > 2) {
                return fail("malformed PAGESETUP");
            }
            ps.landscape = u[0] != 0;
            ps.area = static_cast<std::uint8_t>(u[1]);
            ps.win_min = {d[0], d[1]};
            ps.win_max = {d[2], d[3]};
            ps.fit = u[2] != 0;
            ps.scale_num = d[4];
            ps.scale_den = d[5];
            ps.center = u[3] != 0;
            ps.off_x_mm = d[6];
            ps.off_y_mm = d[7];
            ps.plot_lineweights = u[4] != 0;
            ps.style = static_cast<std::uint8_t>(u[5]);
            if (tok.size() == 21) {
                ps.style_table = dec(tok[20]);
            }
            if (!valid_page_setup(ps)) {
                return fail("invalid PAGESETUP settings");
            }
            doc.page_setups.push_back(std::move(ps));
        } else if (key == "LAYER") {
            // LAYER r g b linetype lineweight on frozen locked name...
            std::uint64_t f[8];
            if (tok.size() < 10) {
                return fail("malformed LAYER");
            }
            for (std::size_t i = 0; i < 8; ++i) {
                if (!to_uint(tok[1 + i], f[i])) {
                    return fail("malformed LAYER field");
                }
            }
            Layer l;
            l.color = {static_cast<std::uint8_t>(f[0]), static_cast<std::uint8_t>(f[1]),
                       static_cast<std::uint8_t>(f[2])};
            l.linetype = static_cast<Linetype>(f[3]);
            l.lineweight = static_cast<std::uint8_t>(f[4]);
            l.on = f[5] != 0;
            l.frozen = f[6] != 0;
            l.locked = f[7] != 0;
            // Name is the remainder of the line (may contain spaces).
            std::string name(tok[9]);
            for (std::size_t i = 10; i < tok.size(); ++i) {
                name += ' ';
                name += std::string(tok[i]);
            }
            l.name = name;
            doc.layers.push_back(std::move(l));
        } else if (key == "DIMSTYLE") {
            // DIMSTYLE th as at eo ee pr ta name...
            if (tok.size() < 9) {
                return fail("malformed DIMSTYLE");
            }
            double th = 0;
            double as = 0;
            double eo = 0;
            double ee = 0;
            std::uint64_t at = 0;
            std::uint64_t pr = 0;
            std::uint64_t ta = 0;
            if (!to_double(tok[1], th) || !to_double(tok[2], as) || !to_uint(tok[3], at) ||
                !to_double(tok[4], eo) || !to_double(tok[5], ee) || !to_uint(tok[6], pr) ||
                !to_uint(tok[7], ta)) {
                return fail("malformed DIMSTYLE field");
            }
            DimStyle ds;
            ds.text_height = th;
            ds.arrow_size = as;
            ds.arrow_type = static_cast<std::uint8_t>(at);
            ds.ext_offset = eo;
            ds.ext_extension = ee;
            ds.precision = static_cast<std::uint8_t>(pr);
            ds.text_above = ta != 0 && ta != 4;
            ds.text_vpos = ta >= 2 && ta <= 4 ? static_cast<std::uint8_t>(ta) : std::uint8_t{0};
            // v4 appends: dim_lineweight + 4 element colours (by_layer r g b) before name.
            std::size_t name_at = 8;
            if (version >= 4 && tok.size() >= 25) {
                std::uint64_t dlw = 0;
                to_uint(tok[8], dlw);
                ds.dim_lineweight = static_cast<std::uint8_t>(dlw);
                const auto read_ec = [&](std::size_t i, ElementColor& ec) {
                    std::uint64_t by = 1;
                    std::uint64_t r = 0;
                    std::uint64_t g = 0;
                    std::uint64_t b = 0;
                    to_uint(tok[i], by);
                    to_uint(tok[i + 1], r);
                    to_uint(tok[i + 2], g);
                    to_uint(tok[i + 3], b);
                    ec.by_layer = by != 0;
                    ec.color = {static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g),
                                static_cast<std::uint8_t>(b)};
                };
                read_ec(9, ds.dim_color);
                read_ec(13, ds.ext_color);
                read_ec(17, ds.text_color);
                read_ec(21, ds.arrow_color);
                name_at = 25;
                // v16 inserts text_fit before the name (see the writer: a trailing field
                // could not be told apart from the first word of a multi-word name).
                if (version >= 16 && tok.size() >= 27) {
                    std::uint64_t tf = 0;
                    to_uint(tok[25], tf);
                    ds.text_fit = static_cast<std::uint8_t>(std::min<std::uint64_t>(tf, 2));
                    name_at = 26;
                }
                // v38: the decimal separator, DIMZIN and DIMTMOVE.
                if (version >= 38 && tok.size() >= 30) {
                    std::uint64_t sep = '.';
                    std::uint64_t zin = 0;
                    std::uint64_t tmove = 0;
                    to_uint(tok[26], sep);
                    to_uint(tok[27], zin);
                    to_uint(tok[28], tmove);
                    ds.decimal_separator = sep == ',' ? ',' : '.';
                    ds.zero_suppression = static_cast<std::uint8_t>(zin & 0x0F);
                    ds.text_move = static_cast<std::uint8_t>(std::min<std::uint64_t>(tmove, 2));
                    name_at = 29;
                }
            }
            std::string name(tok[name_at]);
            for (std::size_t i = name_at + 1; i < tok.size(); ++i) {
                name += ' ';
                name += std::string(tok[i]);
            }
            ds.name = name;
            if (version < 40) {
                // Before v40 feet and inches always showed both (0'-6", 1'-0"): DIMZIN 1.
                ds.zero_suppression = static_cast<std::uint8_t>(
                    (static_cast<unsigned>(ds.zero_suppression) & ~static_cast<unsigned>(kDimZinFeetInches)) | 1u);
            }
            doc.dimstyles.push_back(std::move(ds));
        } else if (key == "TEXT") {
            // params: px py height rotation justify <props7>; content on next line.
            vals.clear();
            EntityProps props;
            if (!parse_doubles(tok, 1, 4, vals)) {
                return fail("TEXT params malformed");
            }
            std::uint64_t justify = 0;
            if (tok.size() < 13 || !to_uint(tok[5], justify) || !parse_props(tok, 6, props)) {
                return fail("TEXT params malformed");
            }
            std::uint64_t tstyle = 0;
            if (tok.size() >= 14 && !to_uint(tok[13], tstyle)) {
                return fail("TEXT style malformed");
            }
            // v38: the alignment point and the text's own width factor.
            std::vector<double> place;
            std::uint64_t tgen = 0;
            if (tok.size() != 13 && tok.size() != 14 &&
                ((tok.size() != 17 && tok.size() != 18) || !parse_doubles(tok, 14, 3, place) || !(place[2] > 0.0) ||
                 (tok.size() == 18 && !to_uint(tok[17], tgen)))) {
                return fail("TEXT placement malformed");
            }
            std::string content;
            if (!std::getline(in, content)) {
                return fail("TEXT missing content line");
            }
            ++line_no;
            if (!content.empty() && content.back() == '\r') {
                content.pop_back();
            }
            std::string tfont;
            if (!read_font(tfont)) {
                return fail("TEXT missing font line");
            }
            t_texts->push_back(DocText{{vals[0], vals[1]},
                                        vals[2],
                                        vals[3],
                                        static_cast<std::uint8_t>(justify),
                                        std::move(content),
                                        props,
                                        std::move(tfont),
                                        static_cast<std::uint16_t>(tstyle)});
            if (place.size() == 3) {
                t_texts->back().align = {place[0], place[1]};
                t_texts->back().width_factor = place[2];
                t_texts->back().gen = static_cast<std::uint8_t>(tgen & 6u);
            }
        } else if (key == "ATTDEF") {
            // ATTDEF px py height rot justify <props7> style flags; then the tag line, the
            // font line, the prompt line and the default line (v28).
            vals.clear();
            EntityProps props;
            std::uint64_t justify = 0;
            std::uint64_t astyle = 0;
            std::uint64_t aflags = 0;
            std::vector<double> place;
            std::uint64_t agen = 0;
            if ((tok.size() != 15 && tok.size() != 18 && tok.size() != 19) || !parse_doubles(tok, 1, 4, vals) ||
                !to_uint(tok[5], justify) || !parse_props(tok, 6, props) || !to_uint(tok[13], astyle) ||
                !to_uint(tok[14], aflags) ||
                (tok.size() >= 18 && (!parse_doubles(tok, 15, 3, place) || !(place[2] > 0.0))) ||
                (tok.size() == 19 && !to_uint(tok[18], agen))) {
                return fail("ATTDEF record malformed");
            }
            std::string lines[4];
            for (std::string& l : lines) {
                if (!std::getline(in, l)) {
                    return fail("ATTDEF missing a line (tag, font, prompt, default)");
                }
                ++line_no;
                if (!l.empty() && l.back() == '\r') {
                    l.pop_back();
                }
            }
            t_attdefs->push_back(DocAttDef{DocText{{vals[0], vals[1]},
                                                   vals[2],
                                                   vals[3],
                                                   static_cast<std::uint8_t>(justify),
                                                   std::move(lines[0]),
                                                   props,
                                                   std::move(lines[1]),
                                                   static_cast<std::uint16_t>(astyle)},
                                           std::move(lines[2]),
                                           std::move(lines[3]),
                                           static_cast<std::uint8_t>(aflags)});
            if (place.size() == 3) {
                t_attdefs->back().text.align = {place[0], place[1]};
                t_attdefs->back().text.width_factor = place[2];
                t_attdefs->back().text.gen = static_cast<std::uint8_t>(agen & 6u);
            }
        } else if (key == "DIM") {
            // DIM type ax ay bx by lx ly style <props7> [override] [tolmode up lo]
            // Token count is the version discriminator, as everywhere else in this
            // format:  16 = pre-v8 (no override block)
            //          31 = v8   override block (15 fields)
            //          34 = v15  + decoration (and a prefix + suffix line after the record)
            //          35 = v16  the override block gained text_fit (16 fields)
            std::uint64_t dtype = 0;
            vals.clear();
            // 37 = v19 (the override block's 16 fields + decoration + the 2-token offset)
            // 38 = v23 (+ the aux datum)
            // 40 = v39 (+ the text angle and the arc-length leader), 41 (+ the oblique angle)
            // 42 = v40 (+ the jog), 43 (+ the inspection frame, then its label and rate
            // lines after the override line when there is one)
            const bool has_inspect = tok.size() == 43;
            const bool has_jog = tok.size() == 42 || has_inspect;
            const bool has_oblique = tok.size() == 41 || has_jog;
            const bool has_text_angle = tok.size() == 40 || has_oblique;
            const bool has_aux = tok.size() == 38 || has_text_angle;
            const bool has_move = tok.size() == 37 || has_aux;
            const bool has_fit = tok.size() == 35 || has_move;
            const bool has_decor = tok.size() == 34 || has_fit;
            const bool has_ov = tok.size() == 31 || has_decor;
            if ((tok.size() != 16 && !has_ov) || !to_uint(tok[1], dtype) ||
                !parse_doubles(tok, 2, 6, vals)) {
                return fail("DIM record malformed");
            }
            std::uint64_t style = 0;
            EntityProps props;
            if (!to_uint(tok[8], style) || !parse_props(tok, 9, props)) {
                return fail("DIM record malformed");
            }
            DimOverrides ov{};
            if (has_ov && !parse_overrides(tok, 16, ov, has_fit)) {
                return fail("DIM override block malformed");
            }
            DimTolerance tol{};
            std::string dprefix;
            std::string dsuffix;
            std::string doverride;
            Vec2 dtext_offset{};
            double daux = 0.0;
            double dtext_angle = 0.0;
            std::uint64_t dleader = 0;
            double doblique = 0.0;
            double djog = -1.0;
            std::uint64_t dinspect = 0;
            std::string dinspect_label;
            std::string dinspect_rate;
            if (has_decor) {
                // The decoration follows the override block, which is one field wider
                // from v16 -- so its offset is keyed to the same discriminator.
                const std::size_t db = has_fit ? 32u : 31u;
                std::uint64_t mode = 0;
                if (!to_uint(tok[db], mode) || !to_double(tok[db + 1], tol.upper) ||
                    !to_double(tok[db + 2], tol.lower)) {
                    return fail("DIM decoration malformed");
                }
                tol.mode = static_cast<TolMode>(std::min<std::uint64_t>(mode, 5));
                // The two raw strings follow on their own lines (they may be empty and
                // may contain spaces, so they cannot be tokens).
                if (!read_line(dprefix) || !read_line(dsuffix)) {
                    return fail("DIM missing prefix/suffix line");
                }
                if (has_move) {
                    if (!to_double(tok[db + 3], dtext_offset.x) ||
                        !to_double(tok[db + 4], dtext_offset.y)) {
                        return fail("DIM text offset malformed");
                    }
                    if (!read_line(doverride)) {
                        return fail("DIM missing text-override line");
                    }
                    if (has_aux && !to_double(tok[db + 5], daux)) {
                        return fail("DIM aux datum malformed");
                    }
                    if (has_text_angle && (!to_double(tok[db + 6], dtext_angle) || !to_uint(tok[db + 7], dleader))) {
                        return fail("DIM text angle malformed");
                    }
                    if (has_oblique && !to_double(tok[db + 8], doblique)) {
                        return fail("DIM oblique angle malformed");
                    }
                    if (has_jog && !to_double(tok[db + 9], djog)) {
                        return fail("DIM jog malformed");
                    }
                    if (has_inspect && (!to_uint(tok[db + 10], dinspect) || dinspect > 3)) {
                        return fail("DIM inspection malformed");
                    }
                    if (dinspect != 0 && (!read_line(dinspect_label) || !read_line(dinspect_rate))) {
                        return fail("DIM missing inspection label/rate line");
                    }
                }
            }
            // v50 escapes these fields. Earlier files contain literal backslashes,
            // so interpreting escapes there would silently change existing labels.
            if (version >= 50) {
                dprefix = unescape(dprefix);
                dsuffix = unescape(dsuffix);
                doverride = unescape(doverride);
                dinspect_label = unescape(dinspect_label);
                dinspect_rate = unescape(dinspect_rate);
            }
            doc.dims.push_back(DocDim{static_cast<std::uint8_t>(dtype),
                                      {vals[0], vals[1]},
                                      {vals[2], vals[3]},
                                      {vals[4], vals[5]},
                                      static_cast<std::uint16_t>(style),
                                      props,
                                      ov,
                                      dprefix,
                                      dsuffix,
                                      tol,
                                      doverride,
                                      dtext_offset,
                                      daux,
                                      dtext_angle,
                                      dleader != 0,
                                      doblique,
                                      djog,
                                      static_cast<std::uint8_t>(dinspect),
                                      dinspect_label,
                                      dinspect_rate});
        } else if (key == "DIMORIGIN") {
            double ox = 0.0;
            double oy = 0.0;
            if (doc.dims.empty() || tok.size() != 3 || !to_double(tok[1], ox) || !to_double(tok[2], oy)) {
                return fail("malformed DIMORIGIN");
            }
            doc.dims.back().origin = {ox, oy};
        } else if (key == "DIMFLIP" || key == "DIMTMOVE") {
            std::uint64_t v = 0;
            if (doc.dims.empty() || tok.size() != 2 || !to_uint(tok[1], v) || v > 3 ||
                (key == "DIMTMOVE" && v > 2)) {
                return fail("malformed " + std::string(key));
            }
            if (key == "DIMFLIP") {
                doc.dims.back().flip = static_cast<std::uint8_t>(v);
            } else {
                doc.dims.back().overrides.text_move = static_cast<std::uint8_t>(v);
                doc.dims.back().overrides.set(DimOverrides::kTextMove, true);
            }
        } else if (key == "MLEADERTIPS") {
            std::uint64_t n = 0;
            vals.clear();
            if (doc.mleaders.empty() || tok.size() < 2 || !to_uint(tok[1], n) || n > 255 || tok.size() != 2 + n * 2 ||
                !parse_doubles(tok, 2, n * 2, vals)) {
                return fail("malformed MLEADERTIPS");
            }
            for (std::uint64_t i = 0; i < n; ++i) {
                doc.mleaders.back().extra_tips.push_back({vals[i * 2], vals[i * 2 + 1]});
            }
        } else if (key == "XPROPS") {
            std::uint64_t idx = 0;
            std::uint64_t tr = 0;
            std::uint64_t bb = 0;
            std::uint64_t id = 0;
            if ((tok.size() != 6 && tok.size() != 7) || (tok.size() == 7 && (!to_uint(tok[6], id) || id > 0xFFFFu)) || !to_uint(tok[3], idx) || !to_uint(tok[4], tr) || !to_uint(tok[5], bb) || tr > 255 ||
                bb > 15) {
                return fail("malformed XPROPS");
            }
            xprops.push_back(XProps{std::string(tok[1]), std::string(tok[2]), static_cast<std::size_t>(idx),
                                    static_cast<std::uint8_t>(tr), static_cast<std::uint8_t>(bb), static_cast<std::uint16_t>(id)});
        } else if (key == "HANDSEED") {
            if (tok.size() != 2 || !to_hex(tok[1], doc.handle_seed)) {
                return fail("malformed HANDSEED");
            }
        } else if (key == "HANDLES") {
            std::uint64_t n = 0;
            if (tok.size() < 4 || !to_uint(tok[3], n) || n == 0 || tok.size() != 4 + n) {
                return fail("malformed HANDLES");
            }
            HandleList hl{std::string(tok[1]), std::string(tok[2]), {}};
            hl.values.reserve(n);
            std::uint64_t before = 0;
            for (std::uint64_t i = 0; i < n; ++i) {
                const std::string_view t = tok[4 + i];
                std::uint64_t v = 0;
                if (i == 0 ? !to_hex(t, v)
                           : (t.size() < 2 || (t[0] != '+' && t[0] != '-') || !to_hex(t.substr(1), v))) {
                    return fail("malformed HANDLES");
                }
                if (i != 0) {
                    v = t[0] == '+' ? before + v : before - v;
                }
                hl.values.push_back(v);
                before = v;
            }
            handle_lists.push_back(std::move(hl));
        } else if (key == "DRAWORDER") {
            std::uint64_t n = 0;
            if (tok.size() < 2 || !to_uint(tok[1], n) || tok.size() != 2 + n * 2) {
                return fail("malformed DRAWORDER");
            }
            for (std::uint64_t i = 0; i < n; ++i) {
                std::uint64_t idx = 0;
                if (!to_uint(tok[3 + i * 2], idx)) {
                    return fail("malformed DRAWORDER");
                }
                drawn.emplace_back(std::string(tok[2 + i * 2]), static_cast<std::size_t>(idx));
            }
        } else if (key == "SPLINEFIT") {
            // knots tolerance closed (0 | 1 tx ty) (0 | 1 tx ty) n x y ...
            std::uint64_t knots = 0;
            vals.clear();
            if (doc.splines.empty() || tok.size() < 7 || !to_uint(tok[1], knots) || knots > 2 ||
                !parse_doubles(tok, 2, 1, vals) || (tok[3] != "0" && tok[3] != "1")) {
                return fail("malformed SPLINEFIT");
            }
            SplineFit f;
            f.knots = static_cast<std::uint8_t>(knots);
            f.tolerance = vals[0];
            f.closed = tok[3] == "1";
            std::size_t at = 4;
            for (std::optional<Vec2>* t : {&f.start_tangent, &f.end_tangent}) {
                if (at < tok.size() && tok[at] == "1") {
                    vals.clear();
                    if (!parse_doubles(tok, at + 1, 2, vals)) {
                        return fail("malformed SPLINEFIT tangent");
                    }
                    *t = Vec2{vals[0], vals[1]};
                    at += 3;
                } else if (at < tok.size() && tok[at] == "0") {
                    at += 1;
                } else {
                    return fail("malformed SPLINEFIT tangent");
                }
            }
            std::uint64_t n = 0;
            vals.clear();
            if (at >= tok.size() || !to_uint(tok[at], n) || tok.size() != at + 1 + n * 2 ||
                !parse_doubles(tok, at + 1, n * 2, vals)) {
                return fail("malformed SPLINEFIT points");
            }
            for (std::uint64_t i = 0; i < n; ++i) {
                f.points.push_back({vals[i * 2], vals[i * 2 + 1]});
            }
            doc.splines.back().fit = std::move(f);
        } else if (key == "MLEADERBLOCK") {
            std::uint64_t v = 0;
            if (doc.mleaders.empty() || tok.size() != 2 || !to_uint(tok[1], v) || v > 255) {
                return fail("malformed MLEADERBLOCK");
            }
            std::string name;
            if (!std::getline(in, name)) {
                return fail("MLEADERBLOCK missing block name");
            }
            ++line_no;
            if (!name.empty() && name.back() == '\r') {
                name.pop_back();
            }
            doc.mleaders.back().content_block = unescape(name);
            doc.mleaders.back().collect = static_cast<std::uint8_t>(v);
        } else if (key == "MLEADERSTYLEOF") {
            std::uint64_t v = 0;
            if (doc.mleaders.empty() || tok.size() != 2 || !to_uint(tok[1], v) || v > 0xFFFF) {
                return fail("malformed MLEADERSTYLEOF");
            }
            doc.mleaders.back().mlstyle = static_cast<std::uint16_t>(v);
        } else if (key == "MLEADERFORM") {
            std::uint64_t v = 0;
            if (doc.mleaders.empty() || tok.size() != 2 || !to_uint(tok[1], v) || v > 15) {
                return fail("malformed MLEADERFORM");
            }
            doc.mleaders.back().leader_flags = static_cast<std::uint8_t>(v);
        } else if (key == "HATCHNOASSOC") {
            if (t_hatches->empty()) {
                return fail("HATCHNOASSOC without a HATCH");
            }
            t_hatches->back().unassoc = true;
        } else if (key == "HATCHISO") {
            if (t_hatches->empty()) {
                return fail("HATCHISO without a HATCH");
            }
            t_hatches->back().iso = true;
        } else if (key == "DIMNOASSOC") {
            if (doc.dims.empty()) {
                return fail("DIMNOASSOC without a DIM");
            }
            doc.dims.back().unassoc = true;
        } else if (key == "DIMBREAKS") {
            std::uint64_t n = 0;
            vals.clear();
            if (doc.dims.empty() || tok.size() < 2 || !to_uint(tok[1], n) || n % 2 != 0 || tok.size() != 2 + 2 * n ||
                !parse_doubles(tok, 2, 2 * n, vals)) {
                return fail("malformed DIMBREAKS");
            }
            for (std::size_t k = 0; k + 1 < vals.size(); k += 2) {
                doc.dims.back().breaks.push_back({vals[k], vals[k + 1]});
            }
        } else if (key == "TABLESTYLE") {
            if (tok.size() < 15) {
                return fail("malformed TABLESTYLE");
            }
            TableStyle ts;
            std::uint64_t lw = 0;
            if (!to_double(tok[1], ts.title_height) || !to_double(tok[2], ts.header_height) ||
                !to_double(tok[3], ts.data_height) || !to_double(tok[4], ts.margin) ||
                !to_uint(tok[5], lw)) {
                return fail("malformed TABLESTYLE field");
            }
            ts.lineweight = static_cast<std::uint8_t>(lw);
            const auto read_ec = [&](std::size_t i2, ElementColor& ec) {
                std::uint64_t by = 1, r = 0, g2 = 0, b = 0;
                to_uint(tok[i2], by);
                to_uint(tok[i2 + 1], r);
                to_uint(tok[i2 + 2], g2);
                to_uint(tok[i2 + 3], b);
                ec.by_layer = by != 0;
                ec.color = {static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g2),
                            static_cast<std::uint8_t>(b)};
            };
            read_ec(6, ts.line_color);
            read_ec(10, ts.text_color);
            std::string name(tok[14]);
            for (std::size_t k = 15; k < tok.size(); ++k) {
                name += ' ';
                name += std::string(tok[k]);
            }
            ts.name = name;
            doc.table_styles.push_back(std::move(ts));
        } else if (key == "TABLE") {
            std::uint64_t rows = 0, cols = 0, title = 0, header = 0, style = 0;
            vals.clear();
            EntityProps props;
            std::uint64_t link = 0xFFFF;
            if ((tok.size() != 9 + 7 && tok.size() != 9 + 7 + 1) || !to_uint(tok[1], rows) || !to_uint(tok[2], cols) ||
                !to_uint(tok[3], title) || !to_uint(tok[4], header) ||
                !parse_doubles(tok, 5, 3, vals) || !to_uint(tok[8], style) ||
                !parse_props(tok, 9, props) || (tok.size() == 17 && !to_uint(tok[16], link))) {
                return fail("TABLE record malformed");
            }
            if (rows == 0 || cols == 0 || rows > 0xFFFF || cols > 0xFFFF) {
                return fail("TABLE dimensions must be between 1 and 65535.");
            }
            DocTable t;
            t.rows = static_cast<std::uint16_t>(rows);
            t.cols = static_cast<std::uint16_t>(cols);
            t.has_title = title != 0;
            t.has_header = header != 0;
            t.pos = {vals[0], vals[1]};
            t.rotation = vals[2];
            t.style = static_cast<std::uint16_t>(style);
            t.props = props;
            t.link = static_cast<std::uint16_t>(std::min<std::uint64_t>(link, 0xFFFF));
            const auto read_doubles = [&](std::size_t n, std::vector<double>& dest) {
                std::string line;
                if (!read_line(line)) {
                    return false;
                }
                const std::vector<std::string_view> dt = tokenize(line);
                if (dt.size() != n) {
                    return false;
                }
                dest.resize(n);
                for (std::size_t k = 0; k < n; ++k) {
                    if (!to_double(dt[k], dest[k])) {
                        return false;
                    }
                }
                return true;
            };
            if (!read_doubles(t.cols, t.col_widths) || !read_doubles(t.rows, t.row_heights)) {
                return fail("TABLE size line malformed");
            }
            const std::size_t n_cells = static_cast<std::size_t>(t.rows) * t.cols;
            // Each cell needs at least five metadata characters and two line breaks.
            // A short malformed file must not reserve storage for billions of cells.
            if (n_cells > text.size() / 7) return fail("TABLE cell count exceeds file contents.");
            t.cells.reserve(n_cells);
            for (std::size_t k = 0; k < n_cells; ++k) {
                std::string meta;
                if (!read_line(meta)) {
                    return fail("TABLE missing cell line");
                }
                const std::vector<std::string_view> mt = tokenize(meta);
                std::uint64_t sc = 1, sr = 1, al = 1;
                if (mt.size() != 3 || !to_uint(mt[0], sc) || !to_uint(mt[1], sr) ||
                    !to_uint(mt[2], al)) {
                    return fail("TABLE cell metadata malformed");
                }
                DocTableCell c;
                c.span_cols = static_cast<std::uint16_t>(sc);
                c.span_rows = static_cast<std::uint16_t>(sr);
                c.align = static_cast<std::uint8_t>(std::min<std::uint64_t>(al, 2));
                if (!read_line(c.text)) {
                    return fail("TABLE missing cell text line");
                }
                if (version >= 51) c.text = unescape(c.text, true);
                t.cells.push_back(std::move(c));
            }
            doc.tables.push_back(std::move(t));
        } else if (key == "IMAGEDEF") {
            std::uint64_t pw = 0;
            std::uint64_t ph = 0;
            std::uint64_t chunks = 0;
            if (tok.size() != 4 || !to_uint(tok[1], pw) || !to_uint(tok[2], ph) ||
                !to_uint(tok[3], chunks)) {
                return fail("IMAGEDEF record malformed");
            }
            DocImageDef d;
            d.pixel_w = static_cast<std::uint32_t>(pw);
            d.pixel_h = static_cast<std::uint32_t>(ph);
            if (!read_line(d.source)) {
                return fail("IMAGEDEF missing source line");
            }
            std::string b64;
            for (std::uint64_t k = 0; k < chunks; ++k) {
                std::string chunk;
                if (!read_line(chunk)) {
                    return fail("IMAGEDEF missing payload line");
                }
                b64 += chunk;
            }
            if (!base64_decode(b64, d.bytes)) {
                return fail("IMAGEDEF payload is not valid base64");
            }
            doc.image_defs.push_back(std::move(d));
        } else if (key == "VIEWPORT") {
            // VIEWPORT cx cy w h vx vy scale on <props7>
            std::uint64_t on = 1;
            vals.clear();
            EntityProps props;
            if (tok.size() != 9 + 7 || !parse_doubles(tok, 1, 7, vals) || !to_uint(tok[8], on) ||
                !parse_props(tok, 9, props)) {
                return fail("VIEWPORT record malformed");
            }
            doc.viewports.push_back(DocViewport{{vals[0], vals[1]}, vals[2], vals[3], {vals[4], vals[5]},
                                                vals[6], on != 0, props, {}});
        } else if (key == "VPFREEZE") {
            // VPFREEZE n idx... (v34): layers frozen in the VIEWPORT record just before it.
            std::uint64_t n = 0;
            if (doc.viewports.empty() || tok.size() < 2 || !to_uint(tok[1], n) || tok.size() != 2 + n) {
                return fail("VPFREEZE record malformed");
            }
            for (std::size_t i = 0; i < n; ++i) {
                std::uint64_t li = 0;
                if (!to_uint(tok[2 + i], li)) {
                    return fail("VPFREEZE record malformed");
                }
                doc.viewports.back().frozen_layers.push_back(static_cast<std::uint16_t>(li));
            }
        } else if (key == "VPLOCKED") {
            if (doc.viewports.empty()) {
                return fail("VPLOCKED record malformed");
            }
            doc.viewports.back().locked = true;
        } else if (key == "VPSHAPE") {
            std::uint64_t n = 0;
            vals.clear();
            if (doc.viewports.empty() || tok.size() < 2 || !to_uint(tok[1], n) || n < 2 || n > tok.size() ||
                tok.size() != 2 + 3 * n || !parse_doubles(tok, 2, static_cast<std::size_t>(3 * n), vals)) {
                return fail("VPSHAPE record malformed");
            }
            ViewportShape shape;
            for (std::size_t i = 0; i + 2 < vals.size(); i += 3) {
                shape.points.push_back({vals[i], vals[i + 1]});
                shape.bulges.push_back(vals[i + 2]);
            }
            if (std::all_of(shape.bulges.begin(), shape.bulges.end(), [](double b) { return b == 0.0; })) {
                shape.bulges.clear();
            }
            doc.viewports.back().shape = std::move(shape);
        } else if (key == "VPFRZNEW") {
            // VPFRZNEW idx (v34): the layer is frozen in every viewport created afterwards.
            std::uint64_t li = 0;
            if (tok.size() != 2 || !to_uint(tok[1], li) || li >= doc.layers.size()) {
                return fail("VPFRZNEW record malformed");
            }
            doc.layers[li].vp_freeze_new = true;
        } else if (key == "LAYERPFILTER") {
            std::uint64_t v[4] = {};
            if (tok.size() != 7 || !to_uint(tok[3], v[0]) || !to_uint(tok[4], v[1]) || !to_uint(tok[5], v[2]) ||
                !to_uint(tok[6], v[3]) || v[0] > 2 || v[1] > 2 || v[2] > 2 || v[3] > 2) {
                return fail("malformed LAYERPFILTER");
            }
            const auto word = [](std::string_view t) {
                std::string spelled(t);
                for (char& sp : spelled) {
                    sp = sp == '\x1f' ? ' ' : sp;
                }
                return spelled == "-" ? std::string{} : spelled;
            };
            LayerGroupFilter rule;
            rule.property = true;
            rule.name = word(tok[1]);
            rule.pattern = word(tok[2]);
            rule.on = static_cast<std::uint8_t>(v[0]);
            rule.frozen = static_cast<std::uint8_t>(v[1]);
            rule.locked = static_cast<std::uint8_t>(v[2]);
            rule.plot = static_cast<std::uint8_t>(v[3]);
            doc.layer_filters.push_back(std::move(rule));
        } else if (key == "LTBUILTIN") {
            std::uint64_t i = 0;
            std::uint64_t n = 0;
            vals.clear();
            if (tok.size() < 3 || !to_uint(tok[1], i) || i > 2 || !to_uint(tok[2], n) || tok.size() != 3 + n ||
                !parse_doubles(tok, 3, n, vals)) {
                return fail("malformed LTBUILTIN");
            }
            doc.builtin_linetypes[i] = vals;
        } else if (key == "LTYPEDEF") {
            std::uint64_t n = 0;
            vals.clear();
            if (tok.size() < 4 || !to_uint(tok[3], n) || tok.size() != 4 + n || !parse_doubles(tok, 4, n, vals)) {
                return fail("malformed LTYPEDEF");
            }
            const auto word = [](std::string_view t) {
                std::string spelled(t);
                for (char& sp : spelled) {
                    sp = sp == '\x1f' ? ' ' : sp;
                }
                return spelled == "-" ? std::string{} : spelled;
            };
            doc.linetypes.push_back(LinetypeDef{word(tok[1]), word(tok[2]), vals});
        } else if (key == "LTTEXT") {
            LinetypeText t;
            std::uint64_t after = 0;
            std::uint64_t flags = 0;
            if (doc.linetypes.empty() || tok.size() != 9 || !to_uint(tok[1], after) || !to_double(tok[2], t.scale) ||
                !to_double(tok[3], t.rotation) || !to_uint(tok[4], flags) || !to_double(tok[5], t.x) ||
                !to_double(tok[6], t.y)) {
                return fail("malformed LTTEXT");
            }
            const auto word = [](std::string_view w) {
                std::string spelled(w);
                for (char& sp : spelled) {
                    sp = sp == '\x1f' ? ' ' : sp;
                }
                return spelled == "-" ? std::string{} : spelled;
            };
            t.after = static_cast<std::uint32_t>(after);
            t.absolute = (flags & 1U) != 0;
            t.upright = (flags & 2U) != 0;
            t.shape = (flags & 4U) != 0;
            t.style = word(tok[7]);
            t.text = word(tok[8]);
            doc.linetypes.back().texts.push_back(std::move(t));
        } else if (key == "LAYERFILTER") {
            if (tok.size() < 2) {
                return fail("malformed LAYERFILTER");
            }
            const auto word = [](std::string_view t) {
                std::string spelled(t);
                for (char& sp : spelled) {
                    sp = sp == '\x1f' ? ' ' : sp;
                }
                return spelled == "-" ? std::string{} : spelled;
            };
            LayerGroupFilter group;
            group.name = word(tok[1]);
            for (std::size_t i = 2; i < tok.size(); ++i) {
                group.layers.push_back(word(tok[i]));
            }
            doc.layer_filters.push_back(std::move(group));
        } else if (key == "LAYERSTATE") {
            // LAYERSTATE name current (v40); its layers follow as LSLAYER records.
            if (tok.size() != 3) {
                return fail("malformed LAYERSTATE");
            }
            const auto word = [](std::string_view t) {
                std::string r(t);
                for (char& ch : r) {
                    if (ch == '\x1f') {
                        ch = ' ';
                    }
                }
                return r == "-" ? std::string{} : r;
            };
            LayerState st;
            st.name = word(tok[1]);
            st.current = word(tok[2]);
            doc.layer_states.push_back(std::move(st));
        } else if (key == "LSLAYER") {
            // LSLAYER r g b linetype lineweight on frozen locked plot vpfreeze name... (v40)
            if (tok.size() < 12 || doc.layer_states.empty()) {
                return fail("malformed LSLAYER");
            }
            std::uint64_t f[10];
            for (std::size_t k = 0; k < 10; ++k) {
                if (!to_uint(tok[1 + k], f[k])) {
                    return fail("malformed LSLAYER field");
                }
            }
            Layer l;
            l.color = {static_cast<std::uint8_t>(f[0]), static_cast<std::uint8_t>(f[1]), static_cast<std::uint8_t>(f[2])};
            l.linetype = static_cast<Linetype>(f[3]);
            l.lineweight = static_cast<std::uint8_t>(f[4]);
            l.on = f[5] != 0;
            l.frozen = f[6] != 0;
            l.locked = f[7] != 0;
            l.plot = f[8] != 0;
            l.vp_freeze_new = f[9] != 0;
            std::string name(tok[11]);
            for (std::size_t k = 12; k < tok.size(); ++k) {
                name += ' ';
                name += std::string(tok[k]);
            }
            l.name = std::move(name);
            doc.layer_states.back().layers.push_back(std::move(l));
        } else if (key == "DIMTOL") {
            // DIMTOL idx method upper lower precision+1 (v40): the Tolerances tab.
            std::uint64_t idx = 0;
            std::uint64_t method = 0;
            std::uint64_t prec = 0;
            double up = 0.0;
            double lo = 0.0;
            if (tok.size() != 6 || !to_uint(tok[1], idx) || idx >= doc.dimstyles.size() || !to_uint(tok[2], method) ||
                !to_double(tok[3], up) || !to_double(tok[4], lo) || !to_uint(tok[5], prec)) {
                return fail("malformed DIMTOL");
            }
            DimStyle& ds = doc.dimstyles[idx];
            ds.tol_method = static_cast<std::uint8_t>(std::min<std::uint64_t>(method, 4));
            ds.tol_upper = up;
            ds.tol_lower = lo;
            ds.tol_precision = static_cast<std::int8_t>(static_cast<int>(std::min<std::uint64_t>(prec, 9)) - 1);
        } else if (key == "DIMTFAC") {
            std::uint64_t idx = 0;
            double f = 1.0;
            if (tok.size() != 3 || !to_uint(tok[1], idx) || idx >= doc.dimstyles.size() || !to_double(tok[2], f) ||
                !(f > 0.0)) {
                return fail("malformed DIMTFAC");
            }
            doc.dimstyles[idx].tol_height = f;
        } else if (key == "DIMTXTDIR") {
            std::uint64_t idx = 0;
            if (tok.size() != 2 || !to_uint(tok[1], idx) || idx >= doc.dimstyles.size()) {
                return fail("malformed DIMTXTDIR");
            }
            doc.dimstyles[idx].text_rtl = true;
        } else if (key == "DIMANNO") {
            std::uint64_t idx = 0;
            if (tok.size() != 2 || !to_uint(tok[1], idx) || idx >= doc.dimstyles.size()) {
                return fail("malformed DIMANNO");
            }
            doc.dimstyles[idx].annotative = true;
        } else if (key == "DIMJUST") {
            std::uint64_t idx = 0;
            std::uint64_t v = 0;
            if (tok.size() != 3 || !to_uint(tok[1], idx) || idx >= doc.dimstyles.size() || !to_uint(tok[2], v) || v > 4) {
                return fail("malformed DIMJUST");
            }
            doc.dimstyles[idx].text_just = static_cast<std::uint8_t>(v);
        } else if (key == "DIMUNITS") {
            // DIMUNITS idx lunit frac rnd lfac aunit adec+1 alt altu altd altf altrnd post apost (v40)
            std::uint64_t idx = 0;
            std::uint64_t n[8] = {};
            double d[4] = {};
            if (tok.size() != 15 || !to_uint(tok[1], idx) || idx >= doc.dimstyles.size() || !to_uint(tok[2], n[0]) ||
                !to_uint(tok[3], n[1]) || !to_double(tok[4], d[0]) || !to_double(tok[5], d[1]) ||
                !to_uint(tok[6], n[2]) || !to_uint(tok[7], n[3]) || !to_uint(tok[8], n[4]) ||
                !to_uint(tok[9], n[5]) || !to_uint(tok[10], n[6]) || !to_double(tok[11], d[2]) ||
                !to_double(tok[12], d[3])) {
                return fail("malformed DIMUNITS");
            }
            const auto word = [](std::string_view t) {
                std::string r(t);
                for (char& c : r) {
                    if (c == '\x1f') {
                        c = ' ';
                    }
                }
                return r == "-" ? std::string{} : r;
            };
            DimStyle& ds = doc.dimstyles[idx];
            ds.linear_unit = static_cast<std::uint8_t>(std::clamp<std::uint64_t>(n[0], 1, 6));
            ds.fraction_format = static_cast<std::uint8_t>(std::min<std::uint64_t>(n[1], 2));
            ds.round_off = d[0] >= 0.0 ? d[0] : 0.0;
            ds.linear_factor = d[1] > 0.0 ? d[1] : 1.0;
            ds.angular_unit = static_cast<std::uint8_t>(std::min<std::uint64_t>(n[2], 3));
            ds.angular_precision = static_cast<std::int8_t>(static_cast<int>(std::min<std::uint64_t>(n[3], 9)) - 1);
            ds.alt = n[4] != 0;
            ds.alt_unit = static_cast<std::uint8_t>(std::clamp<std::uint64_t>(n[5], 1, 6));
            ds.alt_precision = static_cast<std::uint8_t>(std::min<std::uint64_t>(n[6], 8));
            ds.alt_factor = d[2] > 0.0 ? d[2] : 25.4;
            ds.alt_round = d[3] >= 0.0 ? d[3] : 0.0;
            ds.post = word(tok[13]);
            ds.alt_post = word(tok[14]);
        } else if (key == "NOPLOT") {
            // NOPLOT idx (v40): the layer is not plotted.
            std::uint64_t li = 0;
            if (tok.size() != 2 || !to_uint(tok[1], li) || li >= doc.layers.size()) {
                return fail("NOPLOT record malformed");
            }
            doc.layers[li].plot = false;
        } else if (key == "LAYERTPY") {
            // LAYERTPY idx percent (v40): the layer's transparency, 0..90.
            std::uint64_t li = 0;
            std::uint64_t pct = 0;
            if (tok.size() != 3 || !to_uint(tok[1], li) || li >= doc.layers.size() || !to_uint(tok[2], pct)) {
                return fail("LAYERTPY record malformed");
            }
            doc.layers[li].transparency = static_cast<std::uint8_t>(std::min<std::uint64_t>(pct, 90));
        } else if (key == "LAYERDESC") {
            // LAYERDESC idx text (v40): the layer's description, spaces as 0x1f.
            std::uint64_t li = 0;
            if (tok.size() != 3 || !to_uint(tok[1], li) || li >= doc.layers.size()) {
                return fail("LAYERDESC record malformed");
            }
            std::string d(tok[2]);
            for (char& ch : d) {
                if (ch == '\x1f') {
                    ch = ' ';
                }
            }
            doc.layers[li].description = std::move(d);
        } else if (key == "IMAGE") {
            // IMAGE def px py w h rot clipped u0 v0 u1 v1 <props7>
            std::uint64_t def = 0;
            std::uint64_t clipped = 0;
            vals.clear();
            EntityProps props;
            if (tok.size() != 12 + 7 || !to_uint(tok[1], def) || !parse_doubles(tok, 2, 5, vals) ||
                !to_uint(tok[7], clipped) || !parse_doubles(tok, 8, 4, vals) ||
                !parse_props(tok, 12, props)) {
                return fail("IMAGE record malformed");
            }
            DocImage im;
            im.def = static_cast<std::uint16_t>(def);
            im.pos = {vals[0], vals[1]};
            im.width = vals[2];
            im.height = vals[3];
            im.rotation = vals[4];
            im.clipped = clipped != 0;
            im.clip_u0 = vals[5];
            im.clip_v0 = vals[6];
            im.clip_u1 = vals[7];
            im.clip_v1 = vals[8];
            im.props = props;
            doc.images.push_back(im);
        } else if (key == "IMAGECLIP") {
            // IMAGECLIP n u v ... (v33): belongs to the IMAGE record just before it.
            std::uint64_t n = 0;
            vals.clear();
            if (doc.images.empty() || tok.size() < 2 || !to_uint(tok[1], n) || n < 3 ||
                tok.size() != 2 + 2 * n || !parse_doubles(tok, 2, 2 * n, vals)) {
                return fail("IMAGECLIP record malformed");
            }
            for (std::size_t i = 0; i < n; ++i) {
                doc.images.back().clip_polygon.push_back({vals[2 * i], vals[2 * i + 1]});
            }
        } else if (key == "FCF") {
            // FCF <cellcount> px py rot style <props7> <override16>; cells on the
            // following lines (raw, may contain spaces).
            std::uint64_t ncell = 0;
            vals.clear();
            EntityProps props;
            std::uint64_t style = 0;
            if (tok.size() != 6 + 7 + 16 || !to_uint(tok[1], ncell) ||
                !parse_doubles(tok, 2, 3, vals) || !to_uint(tok[5], style) ||
                !parse_props(tok, 6, props)) {
                return fail("FCF record malformed");
            }
            DimOverrides ov{};
            if (!parse_overrides(tok, 13, ov, /*with_text_fit=*/true)) {
                return fail("FCF override block malformed");
            }
            DocFcf f;
            f.pos = {vals[0], vals[1]};
            f.rotation = vals[2];
            f.style = static_cast<std::uint16_t>(style);
            f.props = props;
            f.overrides = ov;
            f.cells.reserve(ncell);
            for (std::uint64_t k = 0; k < ncell; ++k) {
                std::string cell;
                if (!read_line(cell)) {
                    return fail("FCF missing cell line");
                }
                f.cells.push_back(std::move(cell));
            }
            doc.fcfs.push_back(std::move(f));
        } else if (key == "DATUM") {
            // DATUM tipx tipy px py rot style <props7> <override16>; letter next line.
            vals.clear();
            EntityProps props;
            std::uint64_t style = 0;
            if (tok.size() != 7 + 7 + 16 || !parse_doubles(tok, 1, 5, vals) ||
                !to_uint(tok[6], style) || !parse_props(tok, 7, props)) {
                return fail("DATUM record malformed");
            }
            DimOverrides ov{};
            if (!parse_overrides(tok, 14, ov, /*with_text_fit=*/true)) {
                return fail("DATUM override block malformed");
            }
            DocDatum d;
            d.tip = {vals[0], vals[1]};
            d.pos = {vals[2], vals[3]};
            d.rotation = vals[4];
            d.style = static_cast<std::uint16_t>(style);
            d.props = props;
            d.overrides = ov;
            if (!read_line(d.letter)) {
                return fail("DATUM missing letter line");
            }
            doc.datums.push_back(std::move(d));
        } else if (key == "LEADER") {
            // LEADER tipx tipy kneex kneey height style <props7> [<override15>]; content next line.
            vals.clear();
            EntityProps props;
            std::uint64_t style = 0;
            // v13 appends the override block (15 fields); v16 widens it to 16 (text_fit).
            const bool l_fit = tok.size() == 30;
            const bool l_has_ov = tok.size() == 29 || l_fit;
            if ((tok.size() != 14 && !l_has_ov) || !parse_doubles(tok, 1, 5, vals) ||
                !to_uint(tok[6], style) || !parse_props(tok, 7, props)) {
                return fail("LEADER record malformed");
            }
            DimOverrides lov{};
            if (l_has_ov && !parse_overrides(tok, 14, lov, l_fit)) {
                return fail("LEADER override block malformed");
            }
            std::string content;
            if (!std::getline(in, content)) {
                return fail("LEADER missing content line");
            }
            ++line_no;
            if (!content.empty() && content.back() == '\r') {
                content.pop_back();
            }
            std::string lfont;
            if (!read_font(lfont)) {
                return fail("LEADER missing font line");
            }
            doc.leaders.push_back(DocLeader{{vals[0], vals[1]},
                                            {vals[2], vals[3]},
                                            vals[4],
                                            static_cast<std::uint16_t>(style),
                                            std::move(content),
                                            props,
                                            std::move(lfont),
                                            lov});
        } else if (key == "MTEXT") {
            // MTEXT px py width height rot wf ls attach <props7>; content next line.
            vals.clear();
            EntityProps props;
            std::uint64_t attach = 0;
            if (tok.size() != 16 || !parse_doubles(tok, 1, 7, vals) || !to_uint(tok[8], attach) ||
                !parse_props(tok, 9, props)) {
                return fail("MTEXT record malformed");
            }
            std::string content;
            if (!std::getline(in, content)) {
                return fail("MTEXT missing content line");
            }
            ++line_no;
            if (!content.empty() && content.back() == '\r') {
                content.pop_back();
            }
            MTextBlock b;
            b.pos = {vals[0], vals[1]};
            b.width = vals[2];
            b.height = vals[3];
            b.rotation = vals[4];
            b.width_factor = vals[5];
            b.line_spacing = vals[6];
            b.attach = static_cast<std::uint8_t>(attach);
            std::string mfont;
            if (!read_font(mfont)) {
                return fail("MTEXT missing font line");
            }
            t_mtexts->push_back(DocMText{b, unescape(content), props, std::move(mfont)});
        } else if (key == "MTCOLUMNS") {
            std::uint64_t type = 0;
            std::uint64_t count = 0;
            double gutter = 0.0;
            double height = 0.0;
            if (t_mtexts->empty() || tok.size() != 5 || !to_uint(tok[1], type) || type > 2 || !to_uint(tok[2], count) || count == 0 ||
                count > 1000 || !to_double(tok[3], gutter) || !to_double(tok[4], height) || !std::isfinite(gutter) || !std::isfinite(height)) {
                return fail("malformed MTCOLUMNS");
            }
            MTextBlock& b = t_mtexts->back().block;
            b.columns = static_cast<MTextBlock::Columns>(type);
            b.column_count = static_cast<std::uint16_t>(count);
            b.column_gutter = std::max(gutter, 0.0);
            b.column_height = std::max(height, 0.0);
        } else if (key == "MTMASK") {
            double factor = 0.0;
            std::uint64_t v[4];
            if (t_mtexts->empty() || tok.size() != 6 || !to_double(tok[1], factor) || !to_uint(tok[2], v[0]) ||
                !to_uint(tok[3], v[1]) || !to_uint(tok[4], v[2]) || !to_uint(tok[5], v[3]) || v[1] > 255 || v[2] > 255 || v[3] > 255) {
                return fail("malformed MTMASK");
            }
            MTextBlock& masked = t_mtexts->back().block;
            masked.mask = std::clamp(factor, 0.0, 5.0);
            masked.mask_colored = v[0] != 0;
            masked.mask_color = Rgb{static_cast<std::uint8_t>(v[1]), static_cast<std::uint8_t>(v[2]), static_cast<std::uint8_t>(v[3])};
        } else if (key == "MLEADER") {
            // MLEADER style nverts <x y...> px py width height rot wf ls attach <props7>.
            std::uint64_t style = 0;
            std::uint64_t nv = 0;
            if (tok.size() < 3 || !to_uint(tok[1], style) || !to_uint(tok[2], nv)) {
                return fail("MLEADER header malformed");
            }
            const std::size_t vbase = 3;
            const std::size_t bbase = vbase + nv * 2; // block fields start
            const std::size_t pbase = bbase + 7 + 1;  // props start (after 7 block + 1 attach)
            std::uint64_t attach = 0;
            vals.clear();
            std::vector<double> bvals;
            EntityProps props;
            const bool m_fit = tok.size() == pbase + 7 + 16; // v16 widened it (text_fit)
            const bool m_has_ov = tok.size() == pbase + 7 + 15 || m_fit;
            if ((tok.size() != pbase + 7 && !m_has_ov) || !parse_doubles(tok, vbase, nv * 2, vals) ||
                !parse_doubles(tok, bbase, 7, bvals) || !to_uint(tok[bbase + 7], attach) ||
                !parse_props(tok, pbase, props)) {
                return fail("MLEADER record malformed");
            }
            DimOverrides mov{};
            if (m_has_ov && !parse_overrides(tok, pbase + 7, mov, m_fit)) {
                return fail("MLEADER override block malformed");
            }
            std::string content;
            if (!std::getline(in, content)) {
                return fail("MLEADER missing content line");
            }
            ++line_no;
            if (!content.empty() && content.back() == '\r') {
                content.pop_back();
            }
            std::vector<Vec2> verts;
            verts.reserve(nv);
            for (std::uint64_t i = 0; i < nv; ++i) {
                verts.push_back({vals[i * 2], vals[i * 2 + 1]});
            }
            MTextBlock b;
            b.pos = {bvals[0], bvals[1]};
            b.width = bvals[2];
            b.height = bvals[3];
            b.rotation = bvals[4];
            b.width_factor = bvals[5];
            b.line_spacing = bvals[6];
            b.attach = static_cast<std::uint8_t>(attach);
            std::string mlfont;
            if (!read_font(mlfont)) {
                return fail("MLEADER missing font line");
            }
            doc.mleaders.push_back(DocMLeader{std::move(verts), static_cast<std::uint16_t>(style), b,
                                              unescape(content), props, std::move(mlfont), mov});
        } else if (key == "HATCH") {
            // HATCH nloops <loopN x y...>... scale angle ox oy <props7>; pattern on next line.
            std::uint64_t nloops = 0;
            if (tok.size() < 2 || !to_uint(tok[1], nloops)) {
                return fail("HATCH header malformed");
            }
            DocHatch h;
            h.loops.reserve(nloops);
            std::size_t ti = 2;
            for (std::uint64_t i = 0; i < nloops; ++i) {
                std::uint64_t nv = 0;
                if (ti >= tok.size() || !to_uint(tok[ti], nv)) {
                    return fail("HATCH loop count malformed");
                }
                ++ti;
                std::vector<Vec2> loop;
                loop.reserve(nv);
                for (std::uint64_t j = 0; j < nv; ++j) {
                    double x = 0.0;
                    double y = 0.0;
                    if (ti + 1 >= tok.size() || !to_double(tok[ti], x) || !to_double(tok[ti + 1], y)) {
                        return fail("HATCH vertex malformed");
                    }
                    loop.push_back({x, y});
                    ti += 2;
                }
                h.loops.push_back(std::move(loop));
            }
            if (ti + 11 > tok.size() || !to_double(tok[ti], h.pattern_scale) ||
                !to_double(tok[ti + 1], h.pattern_angle) ||
                !to_double(tok[ti + 2], h.pattern_origin.x) ||
                !to_double(tok[ti + 3], h.pattern_origin.y) || !parse_props(tok, ti + 4, h.props)) {
                return fail("HATCH fields malformed");
            }
            if (tok.size() >= ti + 14) { // v27: the GRADIENT second colour
                std::uint64_t cr = 0;
                std::uint64_t cg = 0;
                std::uint64_t cb = 0;
                if (!to_uint(tok[ti + 11], cr) || !to_uint(tok[ti + 12], cg) || !to_uint(tok[ti + 13], cb)) {
                    return fail("HATCH colour malformed");
                }
                h.color2 = Rgb{static_cast<std::uint8_t>(cr), static_cast<std::uint8_t>(cg),
                               static_cast<std::uint8_t>(cb)};
            }
            std::string pat;
            if (!std::getline(in, pat)) {
                return fail("HATCH missing pattern line");
            }
            ++line_no;
            if (!pat.empty() && pat.back() == '\r') {
                pat.pop_back();
            }
            h.pattern_name = unescape(pat);
            t_hatches->push_back(std::move(h));
        } else if (key == "POINT") {
            EntityProps p;
            if (!read_fixed(tok, 2, p)) {
                return fail("POINT record malformed");
            }
            doc.points.push_back(DocPoint{{vals[0], vals[1]}, p});
        } else if (key == "ELLIPSE") {
            EntityProps p;
            if (!read_fixed(tok, 7, p)) {
                return fail("ELLIPSE record malformed");
            }
            doc.ellipses.push_back(DocEllipse{
                {vals[0], vals[1]}, {vals[2], vals[3]}, vals[4], vals[5], vals[6], p});
        } else if (key == "MLSTYLE") {
            // flags start end fill_mode r g b n [offset color_mode r g b lt_mode lt]... name desc
            std::uint64_t flags = 0;
            std::uint64_t fill_mode = 0;
            std::uint64_t n = 0;
            MLineStyle ms;
            std::uint64_t rgb[3] = {0, 0, 0};
            if (tok.size() < 9 || !to_uint(tok[1], flags) || !to_double(tok[2], ms.start_angle) ||
                !to_double(tok[3], ms.end_angle) || !to_uint(tok[4], fill_mode) || !to_uint(tok[5], rgb[0]) ||
                !to_uint(tok[6], rgb[1]) || !to_uint(tok[7], rgb[2]) || !to_uint(tok[8], n) || tok.size() != 9 + 7 * n + 2) {
                return fail("malformed MLSTYLE");
            }
            ms.flags = static_cast<std::uint16_t>(flags);
            ms.fill_mode = static_cast<std::uint8_t>(fill_mode);
            ms.fill_color = {static_cast<std::uint8_t>(rgb[0]), static_cast<std::uint8_t>(rgb[1]),
                             static_cast<std::uint8_t>(rgb[2])};
            ms.elements.clear();
            for (std::size_t k = 0; k < n; ++k) {
                const std::size_t at = 9 + 7 * k;
                MLineElement e;
                std::uint64_t v[6] = {0, 0, 0, 0, 0, 0};
                if (!to_double(tok[at], e.offset)) {
                    return fail("malformed MLSTYLE element");
                }
                for (std::size_t q = 0; q < 6; ++q) {
                    if (!to_uint(tok[at + 1 + q], v[q])) {
                        return fail("malformed MLSTYLE element");
                    }
                }
                e.color_mode = static_cast<std::uint8_t>(v[0]);
                e.color = {static_cast<std::uint8_t>(v[1]), static_cast<std::uint8_t>(v[2]),
                           static_cast<std::uint8_t>(v[3])};
                e.linetype_mode = static_cast<std::uint8_t>(v[4]);
                e.linetype = static_cast<Linetype>(v[5]);
                ms.elements.push_back(e);
            }
            const auto word = [](std::string_view w) -> std::string {
                std::string r(w);
                for (char& c : r) {
                    c = c == '\x1f' ? ' ' : c;
                }
                return r == "-" ? std::string{} : r;
            };
            ms.name = word(tok[tok.size() - 2]);
            ms.description = word(tok[tok.size() - 1]);
            if (!mline_styles_read) {
                doc.mline_styles.clear(); // the file's own, STANDARD first
                mline_styles_read = true;
            }
            doc.mline_styles.push_back(std::move(ms));
        } else if (key == "MLSETTINGS") {
            std::uint64_t cur = 0;
            std::uint64_t just = 0;
            if (tok.size() != 4 || !to_uint(tok[1], cur) || !to_uint(tok[2], just) || !to_double(tok[3], doc.cmlscale)) {
                return fail("malformed MLSETTINGS");
            }
            doc.current_mline_style = static_cast<std::uint16_t>(cur);
            doc.cmljust = static_cast<std::uint8_t>(just);
        } else if (key == "MLINE") {
            // style scale just flags n x y ... <props7>
            std::uint64_t style = 0;
            std::uint64_t just = 0;
            std::uint64_t flags = 0;
            std::uint64_t n = 0;
            DocMLine m;
            vals.clear();
            if (tok.size() < 6 || !to_uint(tok[1], style) || !to_double(tok[2], m.scale) || !to_uint(tok[3], just) ||
                !to_uint(tok[4], flags) || !to_uint(tok[5], n) || tok.size() != 6 + 2 * n + 7 ||
                !parse_doubles(tok, 6, 2 * n, vals) || !parse_props(tok, 6 + 2 * n, m.props)) {
                return fail("malformed MLINE");
            }
            m.style = static_cast<std::uint16_t>(style);
            m.justification = static_cast<std::uint8_t>(just);
            m.closed = (flags & 1u) != 0;
            m.no_start_caps = (flags & 2u) != 0;
            m.no_end_caps = (flags & 4u) != 0;
            for (std::size_t k = 0; k + 1 < vals.size(); k += 2) {
                m.vertices.push_back({vals[k], vals[k + 1]});
            }
            t_mlines->push_back(std::move(m));
        } else if (key == "MLBREAKS") {
            std::uint64_t seg = 0;
            std::uint64_t el = 0;
            std::uint64_t n = 0;
            vals.clear();
            if (t_mlines->empty() || tok.size() < 4 || !to_uint(tok[1], seg) || !to_uint(tok[2], el) ||
                !to_uint(tok[3], n) || tok.size() != 4 + n || !parse_doubles(tok, 4, n, vals) || seg > 100000 ||
                el > 1000) {
                return fail("malformed MLBREAKS");
            }
            auto& br = t_mlines->back().breaks;
            if (br.size() <= seg) {
                br.resize(seg + 1);
            }
            if (br[seg].size() <= el) {
                br[seg].resize(el + 1);
            }
            br[seg][el] = vals;
        } else if (key == "XLINE") {
            EntityProps p;
            if (!read_fixed(tok, 5, p)) {
                return fail("XLINE record malformed");
            }
            doc.xlines.push_back(
                DocXline{{vals[0], vals[1]}, {vals[2], vals[3]}, vals[4] != 0.0, p});
        } else if (key == "LINE") {
            EntityProps p;
            if (!read_fixed(tok, 4, p)) {
                return fail("LINE record malformed");
            }
            t_lines->push_back(DocLine{{vals[0], vals[1]}, {vals[2], vals[3]}, p});
        } else if (key == "CIRCLE") {
            EntityProps p;
            if (!read_fixed(tok, 3, p)) {
                return fail("CIRCLE record malformed");
            }
            t_circles->push_back(DocCircle{{vals[0], vals[1]}, vals[2], p});
        } else if (key == "ARC") {
            EntityProps p;
            if (!read_fixed(tok, 5, p)) {
                return fail("ARC record malformed");
            }
            t_arcs->push_back(DocArc{{vals[0], vals[1]}, vals[2], vals[3], vals[4], p});
        } else if (key == "POLYLINE") {
            std::uint64_t closed = 0;
            std::uint64_t n = 0;
            if (tok.size() < 3 || !to_uint(tok[1], closed) || !to_uint(tok[2], n)) {
                return fail("malformed POLYLINE header");
            }
            vals.clear();
            if (!parse_doubles(tok, 3, n * 2, vals)) {
                return fail("POLYLINE vertex count mismatch");
            }
            DocPolyline pl;
            pl.closed = closed != 0;
            pl.points.reserve(n);
            for (std::uint64_t i = 0; i < n; ++i) {
                pl.points.push_back({vals[i * 2], vals[i * 2 + 1]});
            }
            if (version >= 2) {
                if (!parse_props(tok, 3 + n * 2, pl.props)) {
                    return fail("POLYLINE properties malformed");
                }
                const std::size_t after = 3 + n * 2 + 7;
                // v37: "W" and 2n widths, "Z" and elevation + thickness may end the record.
                std::size_t end = tok.size();
                for (std::size_t k = after; k < tok.size(); ++k) {
                    if (tok[k] == "W" || tok[k] == "Z" || tok[k] == "L") {
                        end = k;
                        break;
                    }
                }
                std::size_t k = end;
                if (k < tok.size() && tok[k] == "W") {
                    if (!parse_doubles(tok, k + 1, n * 2, pl.widths)) {
                        return fail("POLYLINE width count mismatch");
                    }
                    k += 1 + n * 2;
                }
                if (k < tok.size() && tok[k] == "Z") {
                    if (k + 3 > tok.size() || !to_double(tok[k + 1], pl.elevation) ||
                        !to_double(tok[k + 2], pl.thickness)) {
                        return fail("POLYLINE elevation malformed");
                    }
                    k += 3;
                }
                if (k < tok.size() && tok[k] == "L") {
                    pl.ltype_gen = false;
                    k += 1;
                }
                if (k != tok.size()) {
                    return fail("POLYLINE record malformed");
                }
                if (end == after + n) {
                    // v5: per-vertex bulges follow the properties.
                    std::vector<double> bv;
                    if (!parse_doubles(tok, after, n, bv)) {
                        return fail("POLYLINE bulge count mismatch");
                    }
                    pl.bulges = std::move(bv);
                } else if (end != after) {
                    return fail("POLYLINE properties malformed");
                }
            } else if (tok.size() != 3 + n * 2) {
                return fail("POLYLINE record malformed");
            }
            t_polylines->push_back(std::move(pl));
        } else if (key == "PLFIT") {
            std::uint64_t fit = 0;
            std::uint64_t n = 0;
            vals.clear();
            if (t_polylines->empty() || tok.size() < 3 || !to_uint(tok[1], fit) || !to_uint(tok[2], n) ||
                tok.size() != 3 + 2 * n || !parse_doubles(tok, 3, 2 * n, vals) || (fit != 1 && fit != 5 && fit != 6)) {
                return fail("malformed PLFIT");
            }
            DocPolyline& pl = t_polylines->back();
            pl.fit = static_cast<std::uint8_t>(fit);
            pl.frame.clear();
            for (std::size_t k = 0; k + 1 < vals.size(); k += 2) {
                pl.frame.push_back({vals[k], vals[k + 1]});
            }
        } else if (key == "PLTAN") {
            std::uint64_t n = 0;
            if (t_polylines->empty() || tok.size() < 2 || !to_uint(tok[1], n) || tok.size() != 2 + n) {
                return fail("malformed PLTAN");
            }
            DocPolyline& pl = t_polylines->back();
            pl.tangents.clear();
            for (std::size_t k = 0; k < n; ++k) {
                double a = std::numeric_limits<double>::quiet_NaN();
                if (tok[2 + k] != "-" && !to_double(tok[2 + k], a)) {
                    return fail("malformed PLTAN value");
                }
                pl.tangents.push_back(a);
            }
        } else if (key == "SPLINE") {
            std::uint64_t degree = 0;
            std::uint64_t n = 0;
            if (tok.size() < 3 || !to_uint(tok[1], degree) || !to_uint(tok[2], n)) {
                return fail("malformed SPLINE header");
            }
            vals.clear();
            if (!parse_doubles(tok, 3, n * 2, vals)) {
                return fail("SPLINE control-point count mismatch");
            }
            DocSpline sp;
            sp.degree = static_cast<std::uint32_t>(degree);
            sp.control_points.reserve(n);
            for (std::uint64_t i = 0; i < n; ++i) {
                sp.control_points.push_back({vals[i * 2], vals[i * 2 + 1]});
            }
            if (version >= 2) {
                if (!parse_props(tok, 3 + n * 2, sp.props) || tok.size() < 3 + n * 2 + 7) {
                    return fail("SPLINE properties malformed");
                }
                const std::size_t at = 3 + n * 2 + 7;
                std::uint64_t nk = 0;
                if (tok.size() > at) {
                    vals.clear();
                    if (!to_uint(tok[at], nk) || tok.size() != at + 1 + nk || !parse_doubles(tok, at + 1, nk, vals)) {
                        return fail("SPLINE knots malformed");
                    }
                    sp.knots = vals;
                }
            } else if (tok.size() != 3 + n * 2) {
                return fail("SPLINE record malformed");
            }
            doc.splines.push_back(std::move(sp));
        } else if (key == "INSERT") {
            // INSERT px py sx sy rot <props7>; block name on the next line (v9).
            vals.clear();
            EntityProps props;
            if ((tok.size() != 13 && tok.size() != 14) || !parse_doubles(tok, 1, 5, vals) ||
                !parse_props(tok, 6, props)) {
                return fail("INSERT record malformed");
            }
            std::uint64_t nattr = 0;
            if (tok.size() == 14 && !to_uint(tok[13], nattr)) { // v28
                return fail("INSERT attribute count malformed");
            }
            std::string name;
            if (!std::getline(in, name)) {
                return fail("INSERT missing block name");
            }
            ++line_no;
            if (!name.empty() && name.back() == '\r') {
                name.pop_back();
            }
            DocInsert di{unescape(name), {vals[0], vals[1]}, vals[2], vals[3], vals[4], props, {}};
            for (std::uint64_t k = 0; k < nattr; ++k) {
                std::string al;
                if (!std::getline(in, al)) {
                    return fail("INSERT missing attribute line");
                }
                ++line_no;
                if (!al.empty() && al.back() == '\r') {
                    al.pop_back();
                }
                const std::size_t sp = al.find(' ');
                di.attribs.push_back(DocAttrib{al.substr(0, sp),
                                               sp == std::string::npos ? std::string() : al.substr(sp + 1)});
            }
            t_inserts->push_back(std::move(di));
        } else if (key == "INSERTCLIP") { // the clip of the INSERT above
            std::uint64_t on = 0;
            std::uint64_t n = 0;
            vals.clear();
            if (t_inserts->empty() || tok.size() < 3 || !to_uint(tok[1], on) || on > 1 || !to_uint(tok[2], n) || n < 3 ||
                n > tok.size() || tok.size() != 3 + 2 * n ||
                !parse_doubles(tok, 3, static_cast<std::size_t>(2 * n), vals)) {
                return fail("INSERTCLIP record malformed");
            }
            InsertClip clip;
            clip.on = on != 0;
            for (std::size_t i = 0; i + 1 < vals.size(); i += 2) {
                clip.boundary.push_back({vals[i], vals[i + 1]});
            }
            t_inserts->back().clip = std::move(clip);
        } else if (key == "BLOCKDEF") {
            // BLOCKDEF basex basey; name on the next line; content until ENDBLOCKDEF (v9).
            vals.clear();
            if (!parse_doubles(tok, 1, 2, vals)) {
                return fail("BLOCKDEF header malformed");
            }
            std::string name;
            if (!std::getline(in, name)) {
                return fail("BLOCKDEF missing name");
            }
            ++line_no;
            if (!name.empty() && name.back() == '\r') {
                name.pop_back();
            }
            cur_block = DocBlockDef{};
            cur_block.name = unescape(name);
            cur_block.base = {vals[0], vals[1]};
            if (std::uint64_t units = 0; tok.size() >= 4 && to_uint(tok[3], units)) {
                cur_block.units = static_cast<std::uint8_t>(std::min<std::uint64_t>(units, 24));
            }
            in_block = true;
            target_block();
        } else if (key == "XREFPATH") {
            if (!in_block || tok.size() != 2) {
                return fail("XREFPATH outside a block");
            }
            std::string path(tok[1]);
            for (char& ch : path) {
                if (ch == '\x1f') {
                    ch = ' ';
                }
            }
            cur_block.xref_path = path;
        } else if (key == "XREFFLAGS") {
            std::uint64_t flags = 0;
            if (!in_block || tok.size() != 2 || !to_uint(tok[1], flags) || flags > 3) {
                return fail("malformed XREFFLAGS");
            }
            cur_block.xref_flags = static_cast<std::uint8_t>(flags);
        } else if (key == "BLOCKCENTER") {
            std::uint64_t kind = 0;
            std::uint64_t follows = 0;
            if (!in_block || tok.size() != 15 || !to_uint(tok[1], kind) || kind < 1 || kind > 2 || !to_uint(tok[2], follows)) {
                return fail("malformed BLOCKCENTER");
            }
            CenterObject& c = cur_block.center;
            c.kind = static_cast<CenterObject::Kind>(kind);
            c.follows = follows != 0;
            std::size_t at = 3;
            for (double* v : {&c.size, &c.center.x, &c.center.y, &c.radius, &c.a1.x, &c.a1.y, &c.b1.x, &c.b1.y, &c.a2.x, &c.a2.y,
                              &c.b2.x, &c.b2.y}) {
                if (!to_double(tok[at++], *v)) {
                    return fail("malformed BLOCKCENTER");
                }
            }
        } else if (key == "BLOCKREGION") {
            if (!in_block) {
                return fail("BLOCKREGION outside a block");
            }
            cur_block.region = true;
        } else if (key == "DYNARRAY" || key == "DYNPARAMETER" || key == "DYNSTATE" || key == "DYNACTION" || key == "DYNVALUES") {
            if (!in_block) {
                return fail(std::string(key) + " outside a block");
            }
            std::size_t at = 1;
            bool good = true;
            const auto number = [&] {
                double v = 0.0;
                good = good && at < tok.size() && to_double(tok[at++], v);
                return v;
            };
            const auto whole = [&]() -> std::uint64_t {
                std::uint64_t v = 0;
                good = good && at < tok.size() && to_uint(tok[at++], v);
                return v;
            };
            const auto words = [&] {
                std::string v;
                good = good && at < tok.size();
                if (good) {
                    v = std::string(tok[at++]);
                    std::replace(v.begin(), v.end(), '\x1f', ' ');
                }
                return v;
            };
            // A count the line cannot hold is refused before anything is made of it.
            const auto many = [&](std::size_t each) -> std::size_t {
                const std::uint64_t n = whole();
                good = good && n <= (tok.size() - std::min(at, tok.size())) / each;
                return good ? static_cast<std::size_t>(n) : 0;
            };
            const auto ids = [&](std::vector<std::uint32_t>& list) {
                for (std::size_t n = many(1); n > 0; --n) {
                    list.push_back(static_cast<std::uint32_t>(whole()));
                }
            };
            DynamicBlock& dyn = cur_block.dynamic;
            if (key == "DYNARRAY") {
                BlockArray a;
                const std::uint64_t kind = whole();
                good = good && kind >= 1 && kind <= static_cast<std::uint64_t>(BlockArray::Kind::Path);
                a.kind = static_cast<BlockArray::Kind>(kind);
                for (double* v : {&a.base.x, &a.base.y, &a.center.x, &a.center.y, &a.angle}) {
                    *v = number();
                }
                for (std::size_t n = many(2); n > 0; --n) {
                    const double x = number();
                    a.path.push_back({x, number()});
                }
                dyn.array = std::move(a);
            } else if (key == "DYNPARAMETER") {
                BlockParameter p;
                const std::uint64_t kind = whole();
                good = good && kind <= static_cast<std::uint64_t>(BlockParameter::Kind::Switch);
                p.kind = static_cast<BlockParameter::Kind>(kind);
                p.name = words();
                for (double* v : {&p.a.x, &p.a.y, &p.b.x, &p.b.y, &p.step, &p.min, &p.max}) {
                    *v = number();
                }
                for (std::size_t n = many(1); n > 0; --n) {
                    p.list.push_back(number());
                }
                dyn.parameters.push_back(std::move(p));
            } else if (key == "DYNSTATE") {
                BlockVisibilityState state;
                state.name = words();
                ids(state.hidden);
                good = good && !dyn.parameters.empty();
                if (good) {
                    dyn.parameters.back().states.push_back(std::move(state));
                }
            } else if (key == "DYNACTION") {
                BlockAction a;
                const std::uint64_t kind = whole();
                const std::uint64_t parameter = whole();
                good = good && kind <= static_cast<std::uint64_t>(BlockAction::Kind::Flip) &&
                       parameter < dyn.parameters.size();
                a.kind = static_cast<BlockAction::Kind>(kind);
                a.parameter = static_cast<std::uint32_t>(parameter);
                a.whole = whole() != 0;
                for (double* v : {&a.lo.x, &a.lo.y, &a.hi.x, &a.hi.y, &a.spacing, &a.multiplier, &a.offset}) {
                    *v = number();
                }
                ids(a.members);
                dyn.actions.push_back(std::move(a));
            } else {
                cur_block.dynamic_of = words();
                for (std::size_t n = many(2); n > 0; --n) {
                    const double x = number();
                    cur_block.dynamic_values.push_back({x, number()});
                }
            }
            if (!good) {
                return fail("malformed " + std::string(key));
            }
        } else if (key == "ENDBLOCKDEF") {
            if (in_block) {
                doc.block_defs.push_back(std::move(cur_block));
                cur_block = DocBlockDef{};
                in_block = false;
            }
            target_model();
        } else if (key == "CELTSCALE") {
            // v12: per-entity linetype scale; kindcode + ordinal into the top-level vectors.
            std::uint64_t kind = 0;
            std::uint64_t ord = 0;
            double cs = 1.0;
            if (tok.size() != 4 || !to_uint(tok[1], kind) || !to_uint(tok[2], ord) ||
                !to_double(tok[3], cs)) {
                return fail("malformed CELTSCALE");
            }
            if (kind == 0 && ord < doc.lines.size()) {
                doc.lines[ord].celtscale = cs;
            } else if (kind == 1 && ord < doc.circles.size()) {
                doc.circles[ord].celtscale = cs;
            } else if (kind == 2 && ord < doc.arcs.size()) {
                doc.arcs[ord].celtscale = cs;
            } else if (kind == 3 && ord < doc.polylines.size()) {
                doc.polylines[ord].celtscale = cs;
            } else if (kind == 4 && ord < doc.ellipses.size()) {
                doc.ellipses[ord].celtscale = cs;
            }
        } else {
            return fail("unknown record \"" + std::string(key) + "\"");
        }
    }

    if (!header_seen) {
        return IoResult::failure("Not a Musa CAD file (empty or missing header).");
    }
    if (!end_seen) {
        return IoResult::failure("Unexpected end of file (missing END).");
    }
    // v1 files (and any file without a layer table) load onto layer 0.
    if (doc.layers.empty()) {
        doc.layers.push_back(Layer{"0"});
    }
    doc.layers[0].name = "0";
    if (doc.current_layer >= doc.layers.size()) {
        doc.current_layer = 0;
    }
    if (doc.dimstyles.empty()) {
        doc.dimstyles.push_back(DimStyle{"Standard"});
    }
    doc.dimstyles[0].name = "Standard";
    // XPROPS and DRAWORDER, now that every object is read.
    for (const XProps& x : xprops) {
        const auto apply = [&](auto& d) {
            for_each_entity_props(d, [&](const char* list, std::size_t i, EntityProps& p) {
                if (i == x.index && x.list == list) {
                    p.transparency = x.transparency;
                    p.by_block = x.by_block;
                    p.field_id = x.field_id;
                }
            });
        };
        std::uint64_t b = 0;
        if (x.scope == "-") {
            apply(doc);
        } else if (to_uint(x.scope, b) && b < doc.block_defs.size()) {
            apply(doc.block_defs[b]);
        }
    }
    for (const HandleList& hl : handle_lists) {
        const auto apply = [&](auto& d) {
            for_each_entity_props(d, [&](const char* list, std::size_t i, ObjectProps& p) {
                if (hl.list == list && i < hl.values.size()) {
                    p.handle = hl.values[i];
                }
            });
        };
        std::uint64_t b = 0;
        if (hl.scope == "-") {
            apply(doc);
        } else if (to_uint(hl.scope, b) && b < doc.block_defs.size()) {
            apply(doc.block_defs[b]);
        }
    }
    set_annotation_overrides(doc);
    if (!drawn.empty()) {
        std::unordered_map<std::string, std::vector<EntityProps*>> lists;
        for_each_entity_props(doc, [&](const char* list, std::size_t, EntityProps& p) { lists[list].push_back(&p); });
        std::uint32_t order = EntityProps::kFirstOrder;
        for (const auto& [list, index] : drawn) {
            const auto it = lists.find(list);
            if (it != lists.end() && index < it->second.size()) {
                order += EntityProps::kOrderStep;
                it->second[index]->order = order;
            }
        }
    }
    out = std::move(doc);
    const std::size_t opened = out.entity_count();
    return IoResult::success("Opened " + std::to_string(opened) + (opened == 1 ? " object." : " objects."));
}

IoResult save_native(const Document& doc, const std::string& path) {
    if (const IoResult written = write_file(path, serialize_native(doc)); !written.ok) {
        return written;
    }
    const std::size_t saved = doc.entity_count();
    return IoResult::success("Saved " + std::to_string(saved) + (saved == 1 ? " object." : " objects."));
}

IoResult load_native(const std::string& path, Document& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return IoResult::failure("Cannot open file: " + path);
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return parse_native(ss.str(), out);
}

} // namespace musacad::core::io
