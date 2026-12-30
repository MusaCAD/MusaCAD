// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/dimension.hpp"

#include "musacad/core/ucs.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "musacad/core/io/dxf.hpp"
#include "musacad/core/text/text_codes.hpp"
#include "musacad/core/units.hpp"

namespace musacad::core {

Vec2 dim_line_direction(const DimData& d);

namespace {

Vec2 dim_direction(const DimData& d) { return dim_line_direction(d); }
Vec2 foot(Vec2 p, Vec2 line_pt, Vec2 dir) { return line_pt + dir * dot(p - line_pt, dir); }
void seg(std::vector<Vec2>& out, Vec2 a, Vec2 b) {
    out.push_back(a);
    out.push_back(b);
}
void tri(std::vector<Vec2>& out, Vec2 a, Vec2 b, Vec2 c) {
    out.push_back(a);
    out.push_back(b);
    out.push_back(c);
}

} // namespace

void append_arrowhead(std::vector<Vec2>& fills, std::vector<Vec2>& lines, Vec2 tip, Vec2 along,
                      double size, ArrowType type) {
    const Vec2 u = length_squared(along) > 1e-18 ? normalized(along) : Vec2{1, 0};
    const Vec2 perp{-u.y, u.x};
    const Vec2 base = tip + u * size;
    switch (type) {
    case ArrowType::Filled: {
        tri(fills, tip, base + perp * (size * 0.18), base - perp * (size * 0.18));
        break;
    }
    case ArrowType::Dot: {
        const double r = size * 0.35;
        const Vec2 c = tip;
        const Vec2 a0 = c + perp * r;
        const Vec2 a1 = c + u * r;
        const Vec2 a2 = c - perp * r;
        const Vec2 a3 = c - u * r;
        tri(fills, a0, a1, a2); // a filled diamond approximates the dot
        tri(fills, a0, a2, a3);
        break;
    }
    case ArrowType::Tick: {
        const Vec2 d = (u + perp) * (size * 0.5);
        seg(lines, tip - d, tip + d);
        break;
    }
    case ArrowType::Open: {
        seg(lines, tip, base + perp * (size * 0.25));
        seg(lines, tip, base - perp * (size * 0.25));
        break;
    }
    }
}

Vec2 dim_line_direction(const DimData& d) {
    if (d.type == DimType::Aligned) {
        const Vec2 v = d.b - d.a;
        return length_squared(v) > 1e-18 ? normalized(v) : Vec2{1, 0};
    }
    if (d.aux == 0.0) { // a linear dimension from before v38
        return std::abs(d.b.x - d.a.x) >= std::abs(d.b.y - d.a.y) ? Vec2{1, 0} : Vec2{0, 1};
    }
    // Readable: left to right, or upwards for a vertical one.
    Vec2 u{std::cos(d.aux), std::sin(d.aux)};
    if (u.x < -1e-12 || (std::abs(u.x) <= 1e-12 && u.y < 0.0)) {
        u = u * -1.0;
    }
    if (std::abs(u.x) < 1e-15) {
        u = {0.0, 1.0};
    } else if (std::abs(u.y) < 1e-15) {
        u = {1.0, 0.0};
    }
    return u;
}

double ccw_sweep(Vec2 from, Vec2 to) {
    double s = std::atan2(to.y, to.x) - std::atan2(from.y, from.x);
    while (s <= 1e-12) {
        s += kTwoPi;
    }
    while (s > kTwoPi + 1e-12) {
        s -= kTwoPi;
    }
    return s;
}

void place_angular_dim(DimData& d, Vec2 at, AngularFrom from, std::optional<Vec2> quadrant) {
    const Vec2 v = d.a;
    const Vec2 q = quadrant.value_or(at) - v;
    const double r = distance(v, at);
    d.aux = r > 1e-12 ? r : std::max(distance(v, d.b), distance(v, d.line_pt)) * 0.8;
    if (from == AngularFrom::Arc) {
        return;
    }
    const auto inside = [&](Vec2 s, Vec2 e) { // q within the counter-clockwise turn s -> e
        return ccw_sweep(s, q) <= ccw_sweep(s, e) + 1e-12;
    };
    if (from == AngularFrom::Points) {
        if (!inside(d.b - v, d.line_pt - v)) {
            std::swap(d.b, d.line_pt);
        }
        return;
    }
    // Two lines: the rays both ways along each, around the vertex in turn; the one q
    // stands between, starting where the turn starts.
    const Vec2 p1 = d.b;
    const Vec2 p2 = d.line_pt;
    const Vec2 rays[4] = {p1 - v, p2 - v, v - p1, v - p2};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            if ((i % 2) == (j % 2)) {
                continue; // one ray of each line
            }
            // The turn i -> j must hold no other ray, and q.
            bool clear = true;
            for (int k = 0; k < 4 && clear; ++k) {
                if (k != i && k != j && ccw_sweep(rays[i], rays[k]) < ccw_sweep(rays[i], rays[j]) - 1e-12) {
                    clear = false;
                }
            }
            if (clear && inside(rays[i], rays[j])) {
                d.b = v + rays[i];
                d.line_pt = v + rays[j];
                return;
            }
        }
    }
}

double linear_dim_auto_angle(Vec2 a, Vec2 b, Vec2 line_pt, double axis) {
    if (axis != 0.0) {
        const Ucs turned{a, axis};
        return axis + linear_dim_auto_angle({}, turned.to_ucs(b), turned.to_ucs(line_pt));
    }
    const Vec2 lo{std::min(a.x, b.x), std::min(a.y, b.y)};
    const Vec2 hi{std::max(a.x, b.x), std::max(a.y, b.y)};
    const double out_x = line_pt.x < lo.x ? lo.x - line_pt.x : (line_pt.x > hi.x ? line_pt.x - hi.x : 0.0);
    const double out_y = line_pt.y < lo.y ? lo.y - line_pt.y : (line_pt.y > hi.y ? line_pt.y - hi.y : 0.0);
    if (out_x > out_y) {
        return kHalfPi; // to the left or right: the dimension stands up
    }
    if (out_y > out_x) {
        return 0.0; // above or below: it runs across
    }
    return hi.x - lo.x >= hi.y - lo.y ? 0.0 : kHalfPi;
}

double linear_dim_aux(double angle) {
    double a = std::fmod(angle, kPi);
    if (a <= 1e-12) {
        a += kPi;
    }
    return a > kPi ? a - kPi : a;
}

void orient_linear_dim(DimData& d, std::optional<double> fixed, bool circle, double axis) {
    if (circle) {
        const Vec2 c = (d.a + d.b) * 0.5;
        const double r = distance(d.a, d.b) * 0.5;
        const double angle = fixed ? *fixed : linear_dim_auto_angle(c - Ucs{{}, axis}.turn_to_world({r, r}),
                                                                            c + Ucs{{}, axis}.turn_to_world({r, r}),
                                                                            d.line_pt, axis);
        const Vec2 u{std::cos(angle), std::sin(angle)};
        d.a = c - u * r;
        d.b = c + u * r;
        d.aux = linear_dim_aux(angle);
        return;
    }
    d.aux = linear_dim_aux(fixed ? *fixed : linear_dim_auto_angle(d.a, d.b, d.line_pt, axis));
}

double dim_measure(const DimData& d) {
    switch (d.type) {
    case DimType::Aligned:
        return distance(d.a, d.b);
    case DimType::Radius:
        return distance(d.a, d.b); // a = centre, b = point on the circle/arc
    case DimType::Diameter:
        return 2.0 * distance(d.a, d.b);
    case DimType::Angular: {
        // a = vertex, b = point on ray 1, line_pt = point on ray 2.
        if (d.aux > 0.0) {
            return to_degrees(ccw_sweep(d.b - d.a, d.line_pt - d.a));
        }
        const Vec2 u1 = normalized(d.b - d.a);
        const Vec2 u2 = normalized(d.line_pt - d.a);
        const double c = std::clamp(dot(u1, u2), -1.0, 1.0);
        return to_degrees(std::acos(c));
    }
    case DimType::Ordinate:
        { // the feature's coordinate from its origin, along the axes it was drawn with
            const Vec2 at = Ucs{d.origin, d.oblique}.to_ucs(d.a);
            return d.aux < 0.5 ? at.x : at.y;
        }
    case DimType::Jogged:
        return distance(d.a, d.b); // the TRUE radius (a = true centre), never the override
    case DimType::ArcLength: {
        const double r = distance(d.a, d.b);
        double sweep = std::fmod(d.aux - std::atan2(d.b.y - d.a.y, d.b.x - d.a.x), kTwoPi);
        if (sweep < 0.0) {
            sweep += kTwoPi;
        }
        if (sweep <= 1e-12) {
            sweep = kTwoPi;
        }
        return r * sweep;
    }
    case DimType::Linear:
        break;
    }
    const Vec2 dir = dim_direction(d);
    return std::abs(dot(d.b - d.a, dir));
}

bool dim_line_feet(const DimData& d, Vec2& fa, Vec2& fb) {
    if (d.type != DimType::Linear && d.type != DimType::Aligned) {
        return false;
    }
    const Vec2 dir = dim_direction(d);
    fa = foot(d.a, d.line_pt, dir);
    fb = foot(d.b, d.line_pt, dir);
    return true;
}

std::string format_measurement(double value, std::uint8_t precision) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", static_cast<int>(precision), value);
    return std::string(buf);
}

namespace {
bool same_var(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        const char x = a[i] >= 'a' && a[i] <= 'z' ? static_cast<char>(a[i] - 32) : a[i];
        if (x != b[i]) {
            return false;
        }
    }
    return true;
}
ElementColor color_of_aci(double v) {
    const long aci = std::lround(v);
    if (aci <= 0 || aci >= 256) {
        return ElementColor{}; // ByLayer (ByBlock reads as ByLayer outside a block)
    }
    return ElementColor{false, io::dxf_aci_to_rgb(aci)};
}
double aci_of(const ElementColor& c) {
    if (c.by_layer) {
        return 256.0;
    }
    for (long i = 1; i < 256; ++i) {
        if (io::dxf_aci_to_rgb(i) == c.color) {
            return static_cast<double>(i);
        }
    }
    return -1.0;
}
} // namespace

bool apply_dim_var(DimStyle& s, std::string_view var, double v) {
    if (!std::isfinite(v)) {
        return false;
    }
    const auto whole = [&](double lo, double hi) { return v >= lo && v <= hi && v == std::floor(v); };
    if (same_var(var, "DIMTXT") && v > 0.0) {
        s.text_height = v;
    } else if (same_var(var, "DIMASZ") && v >= 0.0) {
        s.arrow_size = v;
    } else if (same_var(var, "DIMBLK") && whole(0, 3)) {
        s.arrow_type = static_cast<std::uint8_t>(v);
    } else if (same_var(var, "DIMDEC") && whole(0, 8)) {
        s.precision = static_cast<std::uint8_t>(v);
    } else if (same_var(var, "DIMDSEP") && (v == 46.0 || v == 44.0)) {
        s.decimal_separator = v == 44.0 ? ',' : '.';
    } else if (same_var(var, "DIMZIN") && whole(0, 15)) {
        s.zero_suppression = static_cast<std::uint8_t>(static_cast<int>(v) & (kDimZinLeading | kDimZinTrailing | kDimZinFeetInches));
    } else if (same_var(var, "DIMEXO") && v >= 0.0) {
        s.ext_offset = v;
    } else if (same_var(var, "DIMEXE") && v >= 0.0) {
        s.ext_extension = v;
    } else if (same_var(var, "DIMJUST") && whole(0, 4)) {
        s.text_just = static_cast<std::uint8_t>(v);
    } else if (same_var(var, "DIMTXTDIRECTION") && whole(0, 1)) {
        s.text_rtl = v != 0.0;
    } else if (same_var(var, "DIMTFAC") && v > 0.0) {
        s.tol_height = v;
    } else if (same_var(var, "DIMTAD") && whole(0, 4)) {
        s.text_above = v != 0.0 && v != 4.0;
        s.text_vpos = v >= 2.0 ? static_cast<std::uint8_t>(v) : std::uint8_t{0};
    } else if (same_var(var, "DIMATFIT") && whole(0, 2)) {
        s.text_fit = static_cast<std::uint8_t>(v);
    } else if (same_var(var, "DIMTMOVE") && whole(0, 2)) {
        s.text_move = static_cast<std::uint8_t>(v);
    } else if (same_var(var, "DIMLWD") && whole(0, 211)) {
        s.dim_lineweight = static_cast<std::uint8_t>(v);
    } else if (same_var(var, "DIMCLRD") && whole(0, 256)) {
        s.dim_color = color_of_aci(v);
        s.arrow_color = s.dim_color; // arrowheads take the dimension line's colour
    } else if (same_var(var, "DIMCLRE") && whole(0, 256)) {
        s.ext_color = color_of_aci(v);
    } else if (same_var(var, "DIMCLRT") && whole(0, 256)) {
        s.text_color = color_of_aci(v);
    } else if (same_var(var, "DIMLUNIT") && whole(1, 5)) {
        s.linear_unit = static_cast<std::uint8_t>(v);
    } else if (same_var(var, "DIMFRAC") && whole(0, 2)) {
        s.fraction_format = static_cast<std::uint8_t>(v);
    } else if (same_var(var, "DIMRND") && v >= 0.0) {
        s.round_off = v;
    } else if (same_var(var, "DIMLFAC") && v > 0.0) {
        s.linear_factor = v;
    } else if (same_var(var, "DIMAUNIT") && whole(0, 3)) {
        s.angular_unit = static_cast<std::uint8_t>(v);
    } else if (same_var(var, "DIMADEC") && whole(-1, 8)) {
        s.angular_precision = static_cast<std::int8_t>(v);
    } else if (same_var(var, "DIMALT") && whole(0, 1)) {
        s.alt = v != 0.0;
    } else if (same_var(var, "DIMALTU") && whole(1, 5)) {
        s.alt_unit = static_cast<std::uint8_t>(v);
    } else if (same_var(var, "DIMALTD") && whole(0, 8)) {
        s.alt_precision = static_cast<std::uint8_t>(v);
    } else if (same_var(var, "DIMALTF") && v > 0.0) {
        s.alt_factor = v;
    } else if (same_var(var, "DIMALTRND") && v >= 0.0) {
        s.alt_round = v;
    } else {
        return false;
    }
    return true;
}

bool apply_dim_override(DimOverrides& o, std::string_view var, double v) {
    DimStyle s; // the value checked as a style would take it
    if (!apply_dim_var(s, var, v)) {
        return false;
    }
    using B = DimOverrides;
    if (same_var(var, "DIMTXT")) {
        o.text_height = s.text_height;
        o.set(B::kTextHeight, true);
    } else if (same_var(var, "DIMASZ")) {
        o.arrow_size = s.arrow_size;
        o.set(B::kArrowSize, true);
    } else if (same_var(var, "DIMBLK")) {
        o.arrow_type = s.arrow_type;
        o.set(B::kArrowType, true);
    } else if (same_var(var, "DIMDEC")) {
        o.precision = s.precision;
        o.set(B::kPrecision, true);
    } else if (same_var(var, "DIMTAD")) {
        o.text_above = s.text_above;
        o.text_vpos = s.text_vpos;
        o.set(B::kTextAbove, true);
    } else if (same_var(var, "DIMATFIT")) {
        o.text_fit = s.text_fit;
        o.set(B::kTextFit, true);
    } else if (same_var(var, "DIMTMOVE")) {
        o.text_move = s.text_move;
        o.set(B::kTextMove, true);
    } else if (same_var(var, "DIMCLRD") && !s.dim_color.by_layer) {
        o.dim_color = s.dim_color.color;
        o.set(B::kDimColor, true);
    } else if (same_var(var, "DIMCLRE") && !s.ext_color.by_layer) {
        o.ext_color = s.ext_color.color;
        o.set(B::kExtColor, true);
    } else if (same_var(var, "DIMCLRT") && !s.text_color.by_layer) {
        o.text_color = s.text_color.color;
        o.set(B::kTextColor, true);
    } else {
        return false;
    }
    return true;
}

std::optional<double> dim_var_value(const DimStyle& s, std::string_view var) {
    if (same_var(var, "DIMTXT")) {
        return s.text_height;
    }
    if (same_var(var, "DIMASZ")) {
        return s.arrow_size;
    }
    if (same_var(var, "DIMBLK")) {
        return s.arrow_type;
    }
    if (same_var(var, "DIMDEC")) {
        return s.precision;
    }
    if (same_var(var, "DIMDSEP")) {
        return s.decimal_separator == ',' ? 44.0 : 46.0;
    }
    if (same_var(var, "DIMZIN")) {
        return s.zero_suppression;
    }
    if (same_var(var, "DIMEXO")) {
        return s.ext_offset;
    }
    if (same_var(var, "DIMEXE")) {
        return s.ext_extension;
    }
    if (same_var(var, "DIMTAD")) {
        return dim_text_vpos(s);
    }
    if (same_var(var, "DIMJUST")) {
        return s.text_just;
    }
    if (same_var(var, "DIMTXTDIRECTION")) {
        return s.text_rtl ? 1.0 : 0.0;
    }
    if (same_var(var, "DIMTFAC")) {
        return s.tol_height;
    }
    if (same_var(var, "DIMATFIT")) {
        return s.text_fit;
    }
    if (same_var(var, "DIMLWD")) {
        return s.dim_lineweight;
    }
    if (same_var(var, "DIMTMOVE")) {
        return s.text_move;
    }
    if (same_var(var, "DIMCLRD")) {
        return aci_of(s.dim_color);
    }
    if (same_var(var, "DIMCLRE")) {
        return aci_of(s.ext_color);
    }
    if (same_var(var, "DIMCLRT")) {
        return aci_of(s.text_color);
    }
    if (same_var(var, "DIMLUNIT")) {
        return s.linear_unit;
    }
    if (same_var(var, "DIMFRAC")) {
        return s.fraction_format;
    }
    if (same_var(var, "DIMRND")) {
        return s.round_off;
    }
    if (same_var(var, "DIMLFAC")) {
        return s.linear_factor;
    }
    if (same_var(var, "DIMAUNIT")) {
        return s.angular_unit;
    }
    if (same_var(var, "DIMADEC")) {
        return s.angular_precision;
    }
    if (same_var(var, "DIMALT")) {
        return s.alt ? 1.0 : 0.0;
    }
    if (same_var(var, "DIMALTU")) {
        return s.alt_unit;
    }
    if (same_var(var, "DIMALTD")) {
        return s.alt_precision;
    }
    if (same_var(var, "DIMALTF")) {
        return s.alt_factor;
    }
    if (same_var(var, "DIMALTRND")) {
        return s.alt_round;
    }
    return std::nullopt;
}

namespace {
/// A decimal value with `precision` places, DIMZIN and DIMDSEP.
std::string decimal_text(double value, int precision, const DimStyle& style) {
    std::string s = format_measurement(value, static_cast<std::uint8_t>(std::clamp(precision, 0, 8)));
    if (s.find_first_of("123456789") == std::string::npos && !s.empty() && s[0] == '-') {
        s.erase(0, 1); // a value that rounds to nothing is 0, not -0
    }
    const std::size_t dot = s.find('.');
    if ((style.zero_suppression & kDimZinTrailing) != 0 && dot != std::string::npos) {
        while (s.size() > dot + 1 && s.back() == '0') {
            s.pop_back();
        }
        if (s.size() == dot + 1) {
            s.pop_back();
        }
    }
    if ((style.zero_suppression & kDimZinLeading) != 0 && s.find('.') != std::string::npos) {
        const std::size_t at = s[0] == '-' ? 1 : 0;
        if (s.compare(at, 2, "0.") == 0) {
            s.erase(at, 1);
        }
    }
    if (style.decimal_separator != '.' && style.decimal_separator != '\0') {
        for (char& c : s) {
            if (c == '.') {
                c = style.decimal_separator;
            }
        }
    }
    return s;
}

double rounded_to(double v, double step) { return step > 0.0 ? std::round(v / step) * step : v; }

/// A length in the unit format `unit` (DIMLUNIT's codes) with `precision`.
std::string length_text(double value, std::uint8_t unit, int precision, const DimStyle& style) {
    if (unit == 1 || unit == 3 || unit == 4 || unit == 5) {
        DrawingUnits u;
        u.linear = static_cast<LinearFormat>(unit);
        u.linear_precision = static_cast<std::uint8_t>(std::clamp(precision, 0, 8));
        std::string s = units::format_length(value, u);
        if (unit == 3 || unit == 4) {
            // Feet and inches: DIMZIN's zero feet / zero inches, as AutoCAD drops them.
            const std::size_t tick = s.find("'-");
            if (tick != std::string::npos && !s.empty() && s.back() == '"') {
                const std::string sign = s.front() == '-' ? "-" : "";
                const std::string ft = s.substr(sign.size(), tick - sign.size());
                const std::string in = s.substr(tick + 2, s.size() - tick - 3);
                const bool zero_ft = ft == "0";
                const bool zero_in = in.find_first_not_of("0.,") == std::string::npos;
                const int mode = style.zero_suppression & kDimZinFeetInches;
                const bool drop_ft = zero_ft && !zero_in && (mode == 0 || mode == 3);
                const bool drop_in = zero_in && !zero_ft && (mode == 0 || mode == 2);
                if (drop_ft) {
                    s = sign + in + "\"";
                } else if (drop_in) {
                    s = sign + ft + "'";
                }
            }
        }
        if (style.decimal_separator == ',') {
            for (char& c : s) {
                c = c == '.' ? ',' : c;
            }
        }
        return s;
    }
    return decimal_text(value, precision, style);
}

/// An angle in degrees as DIMAUNIT and DIMADEC write it, with its unit mark.
std::string angle_text(double deg, const DimStyle& style) {
    const int p = std::clamp(style.angular_precision >= 0 ? static_cast<int>(style.angular_precision)
                                                           : static_cast<int>(style.precision),
                             0, 8);
    char buf[64];
    switch (style.angular_unit) {
    case 1: {
        // Degrees, minutes and seconds, rounded as a whole first (never 29'60"): precision 0
        // degrees, 1 and 2 minutes, 3 and up seconds with p - 3 decimals.
        const double a = std::abs(deg);
        const char* sign = deg < 0.0 ? "-" : "";
        if (p == 0) {
            std::snprintf(buf, sizeof(buf), "%s%.0f°", sign, std::round(a));
        } else if (p <= 2) {
            const long m = std::lround(a * 60.0);
            std::snprintf(buf, sizeof(buf), "%s%ld°%ld'", sign, m / 60, m % 60);
        } else {
            const int sp = p - 3;
            const double unit = std::pow(10.0, sp);
            const double total = std::round(a * 3600.0 * unit) / unit; // seconds
            const long d = static_cast<long>(std::floor(total / 3600.0 + 1e-9));
            const long m = static_cast<long>(std::floor((total - static_cast<double>(d) * 3600.0) / 60.0 + 1e-9));
            const double sec = std::max(0.0, total - static_cast<double>(d) * 3600.0 - static_cast<double>(m) * 60.0);
            std::snprintf(buf, sizeof(buf), "%s%ld°%ld'%.*f\"", sign, d, m, sp, sec);
        }
        return buf;
    }
    case 2:
        std::snprintf(buf, sizeof(buf), "%.*fg", p, deg * (200.0 / 180.0));
        return buf;
    case 3:
        std::snprintf(buf, sizeof(buf), "%.*fr", p, to_radians(deg));
        return buf;
    default:
        break;
    }
    return decimal_text(deg, p, style) + "°";
}

/// DIMPOST / DIMAPOST: the text before and after `mark` ("<>" or "[]"); without the mark,
/// all of it is a suffix.
void split_post(const std::string& post, const char* mark, std::string& pre, std::string& suf) {
    const std::size_t at = post.find(mark);
    if (at == std::string::npos) {
        pre.clear();
        suf = post;
        return;
    }
    pre = post.substr(0, at);
    suf = post.substr(at + 2);
}
} // namespace

namespace {
constexpr char kAltBelow = '\x1f'; ///< in a measured text: the alternate value goes on the line below
} // namespace

std::string format_dim_value(double value, const DimStyle& style) {
    return length_text(rounded_to(value, style.round_off), style.linear_unit, style.precision, style);
}

namespace {

/// The type-specific decoration the measured value always carries (R, the diameter
/// sign, the degree sign). Independent of the AUTHORED decoration below. `value` is
/// passed in rather than measured here so the Limits mode can format its two limits
/// through exactly the same per-type rule.
std::string measured_text_for(DimType type, const DimStyle& style, double value) {
    if (type == DimType::Angular) {
        return angle_text(value, style); // DIMAUNIT, DIMADEC; DIMLFAC and DIMALT are for lengths
    }
    const double length = value * style.linear_factor;
    std::string deco;
    if (type == DimType::Radius || type == DimType::Jogged) {
        deco = "R";
    } else if (type == DimType::Diameter) {
        deco = "⌀"; // U+2300
    }
    std::string pre;
    std::string suf;
    split_post(style.post, "<>", pre, suf);
    // DIMPOST is text like a dimension's own prefix and suffix: "%%p0.1" reads "±0.1" (#164).
    // The style keeps the raw text.
    pre = text::substitute_text(pre);
    suf = text::substitute_text(suf);
    std::string out = (pre.empty() ? deco : pre) + format_dim_value(length, style) + suf;
    if (style.alt) {
        const double a = rounded_to(length * style.alt_factor, style.alt_round);
        // "\X" at the start of DIMAPOST puts the alternate value below the primary one, as
        // AutoCAD's Placement: Below primary value writes it; marked here, split into the
        // label's second line by compose_dim_label.
        std::string apost = style.alt_post;
        const bool below = apost.rfind("\\X", 0) == 0;
        if (below) {
            apost.erase(0, 2);
        }
        std::string apre;
        std::string asuf;
        split_post(apost, "[]", apre, asuf);
        apre = text::substitute_text(apre);
        asuf = text::substitute_text(asuf);
        out += (below ? std::string(1, kAltBelow) : std::string(" ")) + "[" + apre +
               length_text(a, style.alt_unit, style.alt_precision, style) + asuf + "]";
    }
    return out;
}

std::string measured_text(const DimData& d, const DimStyle& style) {
    return measured_text_for(d.type, style, dim_measure(d));
}

} // namespace

bool dim_label_quad(const DimGeometry& g, bool second, Vec2 (&out)[4]) {
    const std::string& s = second ? g.label2 : g.label;
    if (s.empty()) {
        return false;
    }
    const Vec2 at = second ? g.label2_pos : g.text_pos;
    const double w = text::text_width(s, g.text_height);
    const double x0 = g.text_justify == text::Justify::Center  ? -w * 0.5
                      : g.text_justify == text::Justify::Right ? -w
                                                               : 0.0;
    const double cs = std::cos(g.text_rotation);
    const double sn = std::sin(g.text_rotation);
    const Vec2 ax{cs, sn};  // along the baseline
    const Vec2 ay{-sn, cs}; // baseline -> cap
    out[0] = at + ax * x0;
    out[1] = at + ax * (x0 + w);
    out[2] = at + ax * (x0 + w) + ay * g.text_height;
    out[3] = at + ax * x0 + ay * g.text_height;
    return true;
}

namespace {
/// The alternate value below the primary one: onto the label's second line when that is
/// free, else beside the value as usual (a stacked tolerance holds the line below).
void place_alt_below(DimLabel& out) {
    if (const std::size_t k = out.line1.find(kAltBelow); k != std::string::npos) {
        if (out.line2.empty()) {
            out.line2 = out.line1.substr(k + 1);
            out.line1.resize(k);
        } else {
            out.line1[k] = ' ';
        }
    }
    std::replace(out.line2.begin(), out.line2.end(), kAltBelow, ' ');
}
} // namespace

DimLabel compose_dim_label(const DimData& d, const DimStyle& style, DimTextParts parts) {
    // Prefix/suffix are ordinary text: run them through the ONE control-code pass, so
    // "%%c200" and "6X" work here exactly as they do in a TEXT entity, with no
    // dimension-specific symbol handling. Storage stays raw (derived-not-baked).
    const std::string pre = text::substitute_text(parts.prefix);
    const std::string suf = text::substitute_text(parts.suffix);
    const auto wrap = [&](const std::string& core) { return pre + core + suf; };

    DimLabel out;
    // The dimension's own tolerance, else the one its style's Tolerances tab sets.
    DimTolerance tol = d.tol;
    if (tol.mode == TolMode::None && style.tol_method != 0) {
        static constexpr TolMode kMethod[5] = {TolMode::None, TolMode::Symmetric, TolMode::Deviation, TolMode::Limits,
                                               TolMode::Basic};
        tol.mode = kMethod[std::min<int>(style.tol_method, 4)];
        tol.upper = style.tol_upper;
        tol.lower = -style.tol_lower; // entered positive: below the value
    }
    DimStyle tstyle = style; // the tolerance values' precision (DIMTDEC)
    if (style.tol_precision >= 0) {
        tstyle.precision = static_cast<std::uint8_t>(style.tol_precision);
    }

    // ---------------------------------------------------------------------------
    // Text override (issue #20). AutoCAD's Properties "Text override" field, where
    // `<>` stands in for the measurement -- so "<> H7" tracks the geometry while
    // "APPROX 50" does not, and both are the author's explicit choice.
    //
    // DECISION: an override produces the WHOLE label. The prefix/suffix and the
    // deviation-deriving tolerance modes (Symmetric, Limits) are not applied on top,
    // because an author writing the text themselves is not also asking for text to be
    // generated around it -- stacking them silently would produce strings nobody typed.
    // Basic (the box) and Reference (the parentheses) DO still apply: those frame the
    // label rather than saying anything, and a basic dimension stays basic whatever its
    // text reads. Rejected: applying every mode on top of the override, which makes
    // "<> H7" in Limits mode mean something no one can predict.
    //
    // The measurement is still computed regardless, so an override can always be
    // inspected, compared against the geometry, and removed.
    if (!parts.text_override.empty()) {
        const std::string raw(parts.text_override);
        const std::string measured = measured_text(d, style);
        std::string expanded;
        expanded.reserve(raw.size() + measured.size());
        for (std::size_t i = 0; i < raw.size();) {
            if (raw.compare(i, 2, "<>") == 0) {
                expanded += measured;
                i += 2;
            } else {
                expanded += raw[i];
                ++i;
            }
        }
        // Control codes expand through the SAME pass every other text uses, so an
        // override can carry %%c and \U+XXXX with no dimension-specific handling.
        out.line1 = text::substitute_text(expanded);
        // Two lines in the override (DXF's \P): the second goes under the first.
        if (const std::size_t nl = out.line1.find('\n'); nl != std::string::npos) {
            out.line2 = out.line1.substr(nl + 1);
            out.line1.resize(nl);
            std::replace(out.line2.begin(), out.line2.end(), '\n', ' ');
        }
        if (tol.mode == TolMode::Basic) {
            out.boxed = true;
        } else if (tol.mode == TolMode::Reference) {
            out.line1 = "(" + out.line1 + ")";
        }
        place_alt_below(out);
        return out;
    }

    switch (tol.mode) {
    case TolMode::Symmetric:
        // One line: the value, then the deviation. ISO 129-1 writes a single
        // deviation as value ± tol.
        out.line1 = wrap(measured_text(d, style) + " ±" + format_dim_value(std::abs(tol.upper), tstyle));
        out.tol_from = out.line1.find(" ±");
        break;
    case TolMode::Deviation: {
        // The value, then +upper with -lower stacked under it (AutoCAD's Deviation).
        const std::string value = wrap(measured_text(d, style));
        out.line1 = value + (tol.upper < 0.0 ? " -" : " +") + format_dim_value(std::abs(tol.upper), tstyle);
        out.line2 = (tol.lower > 0.0 ? "+" : "-") + format_dim_value(std::abs(tol.lower), tstyle);
        out.stack_at = value.size() + 1;
        out.tol_from = value.size();
        break;
    }
    case TolMode::Limits: {
        // Two lines: the actual limit VALUES, upper over lower -- not the deviations.
        // That is what a machinist reads off the drawing.
        const double v = dim_measure(d);
        const double hi = std::max(v + tol.upper, v + tol.lower);
        const double lo = std::min(v + tol.upper, v + tol.lower);
        out.line1 = wrap(measured_text_for(d.type, style, hi));
        out.line2 = wrap(measured_text_for(d.type, style, lo));
        out.tol_from = 0;
        break;
    }
    case TolMode::Basic:
        out.line1 = wrap(measured_text(d, style));
        out.boxed = true;
        break;
    case TolMode::Reference:
        out.line1 = "(" + wrap(measured_text(d, style)) + ")";
        break;
    case TolMode::None:
        out.line1 = wrap(measured_text(d, style));
        break;
    }
    place_alt_below(out);
    return out;
}

// Builds the geometry from an ALREADY-EFFECTIVE style (overrides applied).
static DimGeometry compute_dim_geometry_styled(const DimData& d, const DimStyle& style,
                                               Rgb base_color, DimTextParts parts);

// DIMBREAK: the gaps cut out of segment pairs `lines`. A break given as two equal points
// is centred where an object crosses (`gap` wide); two different points cut the stretch
// between them. A break applies to the segments it lies on.
static void cut_dim_breaks(std::vector<Vec2>& lines, std::span<const Vec2> breaks, double gap) {
    std::vector<Vec2> out;
    out.reserve(lines.size());
    for (std::size_t i = 0; i + 1 < lines.size(); i += 2) {
        const Vec2 p = lines[i];
        const Vec2 q = lines[i + 1];
        const Vec2 dir = q - p;
        const double len = length(dir);
        if (len < 1e-12) {
            continue;
        }
        const Vec2 u = dir / len;
        const double tol = std::max(1e-6, len * 1e-9);
        // Distance along the segment of a point on it, or nothing when it is off it.
        const auto along = [&](Vec2 x) -> std::optional<double> {
            const Vec2 r = x - p;
            const double t = dot(r, u);
            if (std::abs(cross(u, r)) > tol || t < -tol || t > len + tol) {
                return std::nullopt;
            }
            return t;
        };
        std::vector<std::pair<double, double>> cuts;
        for (std::size_t k = 0; k + 1 < breaks.size(); k += 2) {
            const auto ta = along(breaks[k]);
            const auto tb = along(breaks[k + 1]);
            if (!ta || !tb) {
                continue;
            }
            if (distance(breaks[k], breaks[k + 1]) < 1e-9) {
                cuts.emplace_back(*ta - gap * 0.5, *ta + gap * 0.5);
            } else {
                cuts.emplace_back(std::min(*ta, *tb), std::max(*ta, *tb));
            }
        }
        if (cuts.empty()) {
            out.push_back(p);
            out.push_back(q);
            continue;
        }
        std::sort(cuts.begin(), cuts.end());
        double from = 0.0;
        for (const auto& [lo, hi] : cuts) {
            if (lo > from + 1e-9) {
                out.push_back(p + u * from);
                out.push_back(p + u * std::min(lo, len));
            }
            from = std::max(from, hi);
            if (from >= len) {
                break;
            }
        }
        if (from < len - 1e-9) {
            out.push_back(p + u * from);
            out.push_back(q);
        }
    }
    lines = std::move(out);
}

DimGeometry compute_dim_geometry(const DimData& d, const DimStyle& style, Rgb base_color,
                                 DimTextParts parts) {
    if (d.type == DimType::Ordinate && d.oblique != 0.0) {
        // Drawn in a turned UCS: laid out along its axes, and turned to where it stands.
        const Ucs axes{d.a, d.oblique};
        DimData turned = d;
        for (Vec2* p : {&turned.a, &turned.b, &turned.line_pt, &turned.origin}) {
            *p = d.a + axes.to_ucs(*p);
        }
        turned.oblique = 0.0;
        if (d.text_angle != 0.0) {
            turned.text_angle = d.text_angle - d.oblique;
        }
        DimGeometry g = compute_dim_geometry(turned, style, base_color, parts);
        const auto back = [&](Vec2& p) { p = axes.to_world(p - d.a); };
        for (std::vector<Vec2>* points : {&g.ext_lines, &g.dim_lines, &g.arrow_lines, &g.arrow_fills}) {
            std::for_each(points->begin(), points->end(), back);
        }
        back(g.text_pos);
        back(g.label2_pos);
        back(g.derived_text_pos);
        for (DimGeometry::TextRun& run : g.runs) {
            back(run.pos);
        }
        g.text_rotation += d.oblique;
        g.layout_rotation += d.oblique;
        return g;
    }
    // The single resolution point: per-dimension overrides win over the style
    // (the Ph12 ByLayer/override shape), then the body reads the effective style.
    const DimStyle eff = apply_dim_overrides(style, d.overrides);
    DimGeometry g = compute_dim_geometry_styled(d, eff, base_color, parts);
    if (!parts.breaks.empty()) {
        // AutoCAD's break size: 3.75 for a 2.5 arrow, in proportion to it.
        const double gap = 1.5 * eff.arrow_size;
        cut_dim_breaks(g.dim_lines, parts.breaks, gap);
        cut_dim_breaks(g.ext_lines, parts.breaks, gap);
    }
    return g;
}

static DimGeometry compute_dim_geometry_styled(const DimData& d, const DimStyle& style,
                                               Rgb base_color, DimTextParts parts) {
    DimGeometry g;
    g.text_height = style.text_height;
    g.lineweight = style.dim_lineweight;
    g.dim_color = style.dim_color.resolve(base_color);
    g.ext_color = style.ext_color.resolve(base_color);
    g.arrow_color = style.arrow_color.resolve(base_color);
    g.text_color = style.text_color.resolve(base_color);
    const auto atype = static_cast<ArrowType>(style.arrow_type);
    // Flip Arrow (the grip menu): a radial or angular dimension's arrowhead turned round --
    // the first (at its measured point, or the first ray) by bit 1, the second by bit 2.
    const double flip_a = (d.flip & 1u) != 0 ? -1.0 : 1.0;
    const double flip_b = (d.flip & 2u) != 0 ? -1.0 : 1.0;
    // The label is composed ONCE, here, for every dimension type -- the measured value
    // (which is never authorable) plus its authored decoration. Placing it in the same
    // function that builds the geometry is what makes the text participate in layout,
    // bounds and selection instead of floating alongside them.
    const DimLabel label = compose_dim_label(d, style, parts);
    g.label = label.line1;
    g.label2 = label.line2;
    // View Direction right to left (DIMTXTDIRECTION 1): the characters in the other order --
    // a stacked deviation then reads from its other end, so it is not stacked under the value.
    std::size_t stack_at = label.stack_at;
    if (style.text_rtl) {
        const auto reversed = [](const std::string& s) {
            std::vector<std::string> cps;
            for (std::size_t i = 0; i < s.size();) {
                std::size_t n = 1;
                while (i + n < s.size() && (static_cast<unsigned char>(s[i + n]) & 0xC0) == 0x80) {
                    ++n; // the continuation bytes of one UTF-8 character
                }
                cps.push_back(s.substr(i, n));
                i += n;
            }
            std::string out;
            out.reserve(s.size());
            for (auto it = cps.rbegin(); it != cps.rend(); ++it) {
                out += *it;
            }
            return out;
        };
        g.label = reversed(g.label);
        g.label2 = reversed(g.label2);
        stack_at = std::string::npos;
    }
    // DIMINSPECT: the label, the value and the inspection rate side by side, two spaces
    // apart -- one line, so the layout below fits and centres them as one, and finish_label
    // frames them with a divider in each gap.
    std::size_t insp_value_begin = 0; // where the value starts in g.label
    std::size_t insp_value_end = 0;   // and ends
    if (d.inspect != 0) {
        const std::string ilabel = text::substitute_text(parts.inspect_label);
        const std::string irate = text::substitute_text(parts.inspect_rate);
        std::string s;
        if (!ilabel.empty()) {
            s = ilabel + "  ";
        }
        insp_value_begin = s.size();
        s += g.label;
        insp_value_end = s.size();
        if (!irate.empty()) {
            s += "  " + irate;
        }
        g.label = std::move(s);
    }
    const bool insp_framed = d.inspect == 1 || d.inspect == 2;
    bool arc_slid = false; // an angular label already slid along its arc (DIMTMOVE 0)

    /// Finishes the label once text_pos / rotation / justify are final: places the
    /// second line (Limits mode) and, for a basic dimension, draws the ASME Y14.5
    /// frame around exactly what will be drawn. The frame is dimension-line geometry,
    /// so it takes that colour and is picked and bounded with the dimension.
    const auto finish_label = [&]() {
        g.layout_rotation = g.text_rotation;
        if (d.text_angle != 0.0) {
            g.text_rotation = d.text_angle; // the Angle option: the text at its own angle
        }
        const double h = g.text_height;
        const double cs = std::cos(g.text_rotation);
        const double sn = std::sin(g.text_rotation);
        const Vec2 ax{cs, sn};  // along the baseline
        const Vec2 ay{-sn, cs}; // baseline -> cap
        const double line_gap = h * 1.5;
        // Author displacement (issue #21), applied HERE because finish_label is the one
        // place text_pos becomes final for every dimension type -- so all five get the
        // grip from a single edit, and the automatic ISO 129-1 fit (#12) still ran above
        // to choose the derived position this offset is measured from. It is measured in
        // the layout frame, not along a text turned by the Angle option.
        if (!arc_slid && (d.text_offset.x != 0.0 || d.text_offset.y != 0.0)) {
            const Vec2 lx{std::cos(g.layout_rotation), std::sin(g.layout_rotation)};
            const Vec2 ly{-lx.y, lx.x};
            g.derived_text_pos = g.text_pos; // remember where it would have sat
            g.text_moved = true;
            g.text_pos = g.text_pos + lx * d.text_offset.x + ly * d.text_offset.y;
        }
        const double pad = h * 0.4; // ASME draws the frame close around the text
        // A boxed label needs the FRAME, not the text, to clear the dimension line --
        // otherwise the box's lower edge lands exactly on it. Lift before placing the
        // second line so both stay inside the frame.
        if (label.boxed || insp_framed) {
            g.text_pos = g.text_pos + ay * pad;
        }
        if (!g.label2.empty()) {
            g.label2_pos = g.text_pos - ay * line_gap; // the lower limit sits under the upper
            if (stack_at != std::string::npos && stack_at <= g.label.size()) {
                // Deviation: the -lower value starts where the +upper one does.
                const double w1 = text::text_width(g.label, h);
                const double w2 = text::text_width(g.label2, h);
                const double x1 = g.text_justify == text::Justify::Center  ? -w1 * 0.5
                                  : g.text_justify == text::Justify::Right ? -w1
                                                                           : 0.0;
                const double xs = x1 + text::text_width(g.label.substr(0, stack_at), h);
                const double x2 = g.text_justify == text::Justify::Center  ? xs + w2 * 0.5
                                  : g.text_justify == text::Justify::Right ? xs + w2
                                                                           : xs;
                g.label2_pos = g.text_pos + ax * x2 - ay * line_gap;
            }
        }
        // DIMTFAC: the tolerance at its own height beside the value -- one line on the value's
        // middle, or the upper over the lower about it -- drawn as runs.
        if (const double th = h * style.tol_height;
            std::abs(style.tol_height - 1.0) > 1e-9 && th > 0.0 && label.tol_from != std::string::npos &&
            label.tol_from <= g.label.size() && !style.text_rtl && d.inspect == 0) {
            const std::string head = g.label.substr(0, label.tol_from);
            const std::string tail = g.label.substr(label.tol_from);
            const double wh = text::text_width(head, h);
            const double wt = std::max(text::text_width(tail, th), text::text_width(g.label2, th));
            const double total = wh + wt;
            const double x0 = g.text_justify == text::Justify::Center  ? -total * 0.5
                              : g.text_justify == text::Justify::Right ? -total
                                                                       : 0.0;
            if (!head.empty()) {
                g.runs.push_back({head, g.text_pos + ax * x0, h});
            }
            const Vec2 at = g.text_pos + ax * (x0 + wh);
            if (g.label2.empty()) {
                g.runs.push_back({tail, at + ay * ((h - th) * 0.5), th});
            } else {
                const double gap = th * 0.5;
                g.runs.push_back({tail, at + ay * (h * 0.5 + gap * 0.5), th});
                g.runs.push_back({g.label2, at + ay * (h * 0.5 - gap * 0.5 - th), th});
            }
        }
        // DIMFRAC: the fraction of an architectural or fractional value, stacked (0 over a bar,
        // 1 with a slash) as smaller numbers beside the whole part. 2 leaves it as it is typed.
        if (style.fraction_format != 2 && (style.linear_unit == 4 || style.linear_unit == 5) && g.runs.empty() &&
            g.label2.empty() && !label.boxed && !insp_framed && !style.text_rtl && d.inspect == 0) {
            const std::string& txt = g.label;
            const auto digit = [&](std::size_t i) { return i < txt.size() && txt[i] >= '0' && txt[i] <= '9'; };
            std::size_t slash = txt.find('/');
            while (slash != std::string::npos && !(slash > 0 && digit(slash - 1) && digit(slash + 1))) {
                slash = txt.find('/', slash + 1);
            }
            if (slash != std::string::npos) {
                std::size_t from = slash;
                while (from > 0 && digit(from - 1)) {
                    --from;
                }
                std::size_t to = slash + 1;
                while (digit(to)) {
                    ++to;
                }
                const std::string head = txt.substr(0, from);
                const std::string num = txt.substr(from, slash - from);
                const std::string den = txt.substr(slash + 1, to - slash - 1);
                const std::string tail = txt.substr(to);
                const double sh = h * 0.7; // a stacked fraction's numbers, of the text's height
                const double wh = text::text_width(head, h);
                const double wn = text::text_width(num, sh);
                const double wd = text::text_width(den, sh);
                const bool diagonal = style.fraction_format == 1;
                const double fw = diagonal ? wn + wd + 0.3 * h : std::max(wn, wd) + 0.1 * h;
                const double total = wh + fw + text::text_width(tail, h);
                const double x0 = g.text_justify == text::Justify::Center  ? -total * 0.5
                                  : g.text_justify == text::Justify::Right ? -total
                                                                           : 0.0;
                const auto at = [&](double x, double y) { return g.text_pos + ax * x + ay * y; };
                const double fx = x0 + wh;
                const double bar = 0.45 * h;
                if (!head.empty()) {
                    g.runs.push_back({head, at(x0, 0.0), h});
                }
                if (diagonal) {
                    g.runs.push_back({num, at(fx, bar + 0.1 * h), sh});
                    seg(g.dim_lines, at(fx + wn + 0.05 * h, -0.2 * h), at(fx + wn + 0.25 * h, h));
                    g.runs.push_back({den, at(fx + wn + 0.3 * h, -0.2 * h), sh});
                } else {
                    g.runs.push_back({num, at(fx + (fw - wn) * 0.5, bar + 0.15 * h), sh});
                    seg(g.dim_lines, at(fx, bar), at(fx + fw, bar));
                    g.runs.push_back({den, at(fx + (fw - wd) * 0.5, bar - 0.15 * h - sh), sh});
                }
                if (!tail.empty()) {
                    g.runs.push_back({tail, at(fx + fw, 0.0), h});
                }
            }
        }
        if (!label.boxed && !insp_framed) {
            return;
        }
        const double w = std::max(text::text_width(g.label, h), text::text_width(g.label2, h));
        const double x0 = g.text_justify == text::Justify::Center  ? -w * 0.5
                          : g.text_justify == text::Justify::Right ? -w
                                                                   : 0.0;
        const double y_bottom = g.label2.empty() ? 0.0 : -line_gap;
        if (insp_framed) {
            // The inspection frame: its ends half circles (Round) or right-angled points
            // (Angular), as far out as the frame is half high; a divider in the middle of
            // each two-space gap between the label, the value and the rate.
            const double lo = y_bottom - pad;
            const double hi = h + pad;
            const double mid = (lo + hi) * 0.5;
            const double rr = (hi - lo) * 0.5;
            const auto at = [&](double x, double y) { return g.text_pos + ax * x + ay * y; };
            seg(g.dim_lines, at(x0, hi), at(x0 + w, hi));
            seg(g.dim_lines, at(x0, lo), at(x0 + w, lo));
            if (d.inspect == 1) {
                constexpr int kSteps = 12;
                for (int i = 0; i < kSteps; ++i) {
                    const double t0 = kPi * (0.5 + static_cast<double>(i) / kSteps);
                    const double t1 = kPi * (0.5 + static_cast<double>(i + 1) / kSteps);
                    seg(g.dim_lines, at(x0 + rr * std::cos(t0), mid + rr * std::sin(t0)),
                        at(x0 + rr * std::cos(t1), mid + rr * std::sin(t1)));
                    seg(g.dim_lines, at(x0 + w - rr * std::cos(t0), mid + rr * std::sin(t0)),
                        at(x0 + w - rr * std::cos(t1), mid + rr * std::sin(t1)));
                }
            } else {
                seg(g.dim_lines, at(x0, hi), at(x0 - rr, mid));
                seg(g.dim_lines, at(x0 - rr, mid), at(x0, lo));
                seg(g.dim_lines, at(x0 + w, hi), at(x0 + w + rr, mid));
                seg(g.dim_lines, at(x0 + w + rr, mid), at(x0 + w, lo));
            }
            const auto divider = [&](std::size_t gap_begin) {
                const double xa = text::text_width(g.label.substr(0, gap_begin), h);
                const double xb = text::text_width(g.label.substr(0, gap_begin + 2), h);
                const double x = x0 + (xa + xb) * 0.5;
                seg(g.dim_lines, at(x, lo), at(x, hi));
            };
            if (insp_value_begin > 0) {
                divider(insp_value_begin - 2);
            }
            if (insp_value_end < g.label.size()) {
                divider(insp_value_end);
            }
            return;
        }
        const Vec2 c0 = g.text_pos + ax * (x0 - pad) + ay * (y_bottom - pad);
        const Vec2 c1 = g.text_pos + ax * (x0 + w + pad) + ay * (y_bottom - pad);
        const Vec2 c2 = g.text_pos + ax * (x0 + w + pad) + ay * (h + pad);
        const Vec2 c3 = g.text_pos + ax * (x0 - pad) + ay * (h + pad);
        seg(g.dim_lines, c0, c1);
        seg(g.dim_lines, c1, c2);
        seg(g.dim_lines, c2, c3);
        seg(g.dim_lines, c3, c0);
    };

    /// A displaced label that has left its dimension line gets a connector back to it,
    /// which is what ISO 129-1 expects when the value is not adjacent to what it
    /// measures -- otherwise a dragged value is visually orphaned. Drawn only once the
    /// text has actually cleared the line (a nudge of less than one text height is still
    /// "next to" it), so small tidying drags stay clean.
    const auto connect_moved_label = [&]() {
        // DIMTMOVE 2: moved text stands alone. 0: text moved with its dimension line
        // never leaves it -- only an offset off the line (from an older drawing, or one
        // made with another setting) still gets its connector.
        if (!g.text_moved || style.text_move == 2 || (style.text_move == 0 && std::abs(d.text_offset.y) < 1e-9)) {
            return;
        }
        const double h = g.text_height;
        if (length(g.text_pos - g.derived_text_pos) < h * 1.5) {
            return;
        }
        const double cs = std::cos(g.text_rotation);
        const double sn = std::sin(g.text_rotation);
        const Vec2 ax{cs, sn};
        const Vec2 ay{-sn, cs};
        // Land on the label's near baseline corner, so the connector meets the text
        // rather than stopping in space beside it.
        const double w = std::max(text::text_width(g.label, h), text::text_width(g.label2, h));
        const double x0 = g.text_justify == text::Justify::Center  ? -w * 0.5
                          : g.text_justify == text::Justify::Right ? -w
                                                                   : 0.0;
        const Vec2 left = g.text_pos + ax * x0;
        const Vec2 right = g.text_pos + ax * (x0 + w);
        const Vec2 land = distance(g.derived_text_pos, left) <= distance(g.derived_text_pos, right)
                              ? left
                              : right;
        seg(g.dim_lines, g.derived_text_pos, land);
        seg(g.dim_lines, land, land + (land.x >= g.derived_text_pos.x ? ax : ax * -1.0) * (h * 0.6));
    };

    /// DIMTAD 0, the text on its dimension line: the line (or arc) stops either side of the
    /// text, as AutoCAD draws it. Cuts the segments `from` to `to` of the dimension lines at
    /// the box of what is drawn (the label's lines, or its runs), `pad` clear all round.
    const auto break_for_text = [&](std::size_t from, std::size_t to, double pad) {
        const double cs = std::cos(g.text_rotation);
        const double sn = std::sin(g.text_rotation);
        const Vec2 ax{cs, sn};
        const Vec2 ay{-sn, cs};
        const Vec2 origin = g.text_pos;
        double x_lo = 1e300;
        double x_hi = -1e300;
        double y_lo = 1e300;
        double y_hi = -1e300;
        const auto take = [&](Vec2 at, double x_shift, double w, double height) {
            const double px = dot(at - origin, ax) + x_shift;
            const double py = dot(at - origin, ay);
            x_lo = std::min(x_lo, px);
            x_hi = std::max(x_hi, px + w);
            y_lo = std::min(y_lo, py);
            y_hi = std::max(y_hi, py + height);
        };
        if (!g.runs.empty()) {
            for (const DimGeometry::TextRun& run : g.runs) {
                take(run.pos, 0.0, text::text_width(run.text, run.height), run.height);
            }
        } else {
            const auto line = [&](const std::string& text, Vec2 at) {
                if (text.empty()) {
                    return;
                }
                const double w = text::text_width(text, g.text_height);
                take(at, g.text_justify == text::Justify::Center ? -w * 0.5 : g.text_justify == text::Justify::Right ? -w : 0.0,
                     w, g.text_height);
            };
            line(g.label, g.text_pos);
            line(g.label2, g.label2_pos);
        }
        if (x_lo > x_hi) {
            return;
        }
        x_lo -= pad;
        x_hi += pad;
        y_lo -= pad;
        y_hi += pad;
        std::vector<Vec2> kept(g.dim_lines.begin(), g.dim_lines.begin() + static_cast<std::ptrdiff_t>(from));
        for (std::size_t i = from; i + 1 < to; i += 2) {
            const Vec2 a = g.dim_lines[i];
            const Vec2 b = g.dim_lines[i + 1];
            // The part of a-b inside the box (Liang-Barsky, in the text's own frame).
            const Vec2 la{dot(a - origin, ax), dot(a - origin, ay)};
            const Vec2 lb{dot(b - origin, ax), dot(b - origin, ay)};
            double t0 = 0.0;
            double t1 = 1.0;
            bool inside = true;
            const double lo[2] = {x_lo, y_lo};
            const double hi[2] = {x_hi, y_hi};
            const double p0[2] = {la.x, la.y};
            const double dp[2] = {lb.x - la.x, lb.y - la.y};
            for (int axis = 0; axis < 2 && inside; ++axis) {
                if (std::abs(dp[axis]) < 1e-12) {
                    inside = p0[axis] >= lo[axis] && p0[axis] <= hi[axis];
                    continue;
                }
                double e0 = (lo[axis] - p0[axis]) / dp[axis];
                double e1 = (hi[axis] - p0[axis]) / dp[axis];
                if (e0 > e1) {
                    std::swap(e0, e1);
                }
                t0 = std::max(t0, e0);
                t1 = std::min(t1, e1);
                inside = t0 < t1;
            }
            if (!inside) {
                kept.push_back(a);
                kept.push_back(b);
                continue;
            }
            if (t0 > 1e-9) {
                kept.push_back(a);
                kept.push_back(a + (b - a) * t0);
            }
            if (t1 < 1.0 - 1e-9) {
                kept.push_back(a + (b - a) * t1);
                kept.push_back(b);
            }
        }
        kept.insert(kept.end(), g.dim_lines.begin() + static_cast<std::ptrdiff_t>(to), g.dim_lines.end());
        g.dim_lines = std::move(kept);
    };

    if ((d.type == DimType::Radius || d.type == DimType::Diameter) &&
        std::abs(distance(d.line_pt, d.a) - distance(d.b, d.a)) > style.text_height * 0.5) {
        // The text where the dimension was placed (line_pt). Outside the circle: the
        // arrow on it, a leader out to the text and a short horizontal landing, the text
        // reading away from the circle. Inside: the line from the centre (a diameter's
        // through it) to the arrow, broken around the horizontal text.
        const Vec2 c = d.a;
        const double r = distance(c, d.b);
        const Vec2 u = r > 1e-12 ? (d.b - c) / r : Vec2{1.0, 0.0};
        const Vec2 t = d.line_pt;
        const double h = style.text_height;
        const double gap = h * 0.4;
        const double w = std::max(text::text_width(g.label, h), text::text_width(g.label2, h));
        g.text_rotation = 0.0;
        if (distance(c, t) > r) {
            const double side = (t.x - c.x) >= 0.0 ? 1.0 : -1.0;
            const Vec2 land_end = t + Vec2{side * style.arrow_size, 0.0};
            seg(g.dim_lines, d.b, t);
            seg(g.dim_lines, t, land_end);
            append_arrowhead(g.arrow_fills, g.arrow_lines, d.b, u * flip_a, style.arrow_size, atype);
            // With the dimension line outside, the centre gets its mark (AutoCAD's DIMCEN
            // rule for DIMRADIUS / DIMDIAMETER), as large as an arrowhead.
            const double m = style.arrow_size * 0.5;
            for (const Vec2 arm : {Vec2{m, 0.0}, Vec2{-m, 0.0}, Vec2{0.0, m}, Vec2{0.0, -m}}) {
                seg(g.dim_lines, c, c + arm); // out from the centre, so the centre is a vertex
            }
            g.text_justify = side > 0.0 ? text::Justify::Left : text::Justify::Right;
            const std::uint8_t tad = dim_text_vpos(style);
            const double up = tad == 0 ? -h * 0.5 : tad == 4 ? -h - gap : gap;
            g.text_pos = land_end + Vec2{side * gap, up};
        } else {
            const Vec2 from = d.type == DimType::Diameter ? c - u * r : c;
            // The text box around t, padded; the line is drawn up to it from both sides.
            const Vec2 lo{t.x - w * 0.5 - gap, t.y - h * 0.5 - gap};
            const Vec2 hi{t.x + w * 0.5 + gap, t.y + h * 0.5 + gap};
            const Vec2 dv = d.b - from;
            double t0 = 0.0;
            double t1 = 1.0;
            bool hit = true;
            for (int axis = 0; axis < 2 && hit; ++axis) {
                const double p0 = axis == 0 ? from.x : from.y;
                const double dp = axis == 0 ? dv.x : dv.y;
                const double mn = axis == 0 ? lo.x : lo.y;
                const double mx = axis == 0 ? hi.x : hi.y;
                if (std::abs(dp) < 1e-15) {
                    hit = p0 >= mn && p0 <= mx;
                    continue;
                }
                double a0 = (mn - p0) / dp;
                double a1 = (mx - p0) / dp;
                if (a0 > a1) {
                    std::swap(a0, a1);
                }
                t0 = std::max(t0, a0);
                t1 = std::min(t1, a1);
                hit = t0 < t1;
            }
            if (hit) {
                if (t0 > 1e-9) {
                    seg(g.dim_lines, from, from + dv * t0);
                }
                if (t1 < 1.0 - 1e-9) {
                    seg(g.dim_lines, from + dv * t1, d.b);
                }
            } else {
                seg(g.dim_lines, from, d.b);
            }
            append_arrowhead(g.arrow_fills, g.arrow_lines, d.b, u * -flip_a, style.arrow_size, atype);
            if (d.type == DimType::Diameter) {
                append_arrowhead(g.arrow_fills, g.arrow_lines, c - u * r, u * flip_b, style.arrow_size, atype);
            }
            g.text_justify = text::Justify::Center;
            g.text_pos = t + Vec2{0.0, -h * 0.5};
        }
        finish_label();
        connect_moved_label();
        return g;
    }

    if (d.type == DimType::Radius || d.type == DimType::Diameter) {
        const Vec2 center = d.a;
        const Vec2 edge = d.b;
        const Vec2 u = normalized(edge - center);
        if (d.type == DimType::Radius) {
            seg(g.dim_lines, center, edge);
            append_arrowhead(g.arrow_fills, g.arrow_lines, edge, u * -flip_a, style.arrow_size, atype);
        } else {
            const Vec2 other = center - u * distance(center, edge);
            seg(g.dim_lines, other, edge);
            append_arrowhead(g.arrow_fills, g.arrow_lines, edge, u * -flip_a, style.arrow_size, atype);
            append_arrowhead(g.arrow_fills, g.arrow_lines, other, u * flip_b, style.arrow_size, atype);
        }
        g.text_pos = edge + u * (style.text_height * 0.4);
        g.text_rotation = 0.0;
        g.text_justify = text::Justify::Left;
        finish_label();
        connect_moved_label();
        return g;
    }

    if (d.type == DimType::Ordinate) {
        // AutoCAD DIMORDINATE: a leader from the feature along the datum axis to the
        // leader endpoint, with a dogleg when the endpoint is off that axis; the label
        // continues the leader: centred on the line of the leader just past its end by the
        // text gap, reading from the bottom or the right. An X datum's text is turned +90
        // and reads upward; the left and bottom sides mirror the right and top ones (the
        // text ends at the gap instead of starting there), so the leader never meets the
        // text. DIMTAD and DIMJUST do not apply to it, as in AutoCAD.
        const double gap = style.text_height * 0.4;
        const double half = style.text_height * 0.5;
        const bool xdatum = d.aux < 0.5;
        const Vec2 f = d.a;
        const Vec2 e = d.b;
        if (xdatum) {
            const double dy = e.y - f.y;
            const double sy = dy >= 0.0 ? 1.0 : -1.0;
            const Vec2 p0{f.x, f.y + sy * style.ext_offset};
            if (std::abs(e.x - f.x) < 1e-9) {
                seg(g.dim_lines, p0, e);
            } else {
                const double ky = f.y + dy * 0.6;
                seg(g.dim_lines, p0, Vec2{f.x, ky});
                seg(g.dim_lines, Vec2{f.x, ky}, Vec2{e.x, ky});
                seg(g.dim_lines, Vec2{e.x, ky}, e);
            }
            // Turned +90 the cap side of the baseline is to the left: half a height to the
            // right of the leader's line puts the text across it.
            g.text_pos = e + Vec2{half, sy * gap};
            g.text_rotation = kHalfPi;
            g.text_justify = sy > 0.0 ? text::Justify::Left : text::Justify::Right;
        } else {
            const double dx = e.x - f.x;
            const double sx = dx >= 0.0 ? 1.0 : -1.0;
            const Vec2 p0{f.x + sx * style.ext_offset, f.y};
            if (std::abs(e.y - f.y) < 1e-9) {
                seg(g.dim_lines, p0, e);
            } else {
                const double kx = f.x + dx * 0.6;
                seg(g.dim_lines, p0, Vec2{kx, f.y});
                seg(g.dim_lines, Vec2{kx, f.y}, Vec2{kx, e.y});
                seg(g.dim_lines, Vec2{kx, e.y}, e);
            }
            g.text_pos = e + Vec2{sx * gap, -half};
            g.text_rotation = 0.0;
            g.text_justify = sx > 0.0 ? text::Justify::Left : text::Justify::Right;
        }
        finish_label();
        connect_moved_label();
        return g;
    }

    if (d.type == DimType::Jogged) {
        // AutoCAD DIMJOGGED: the dimension line runs from the CENTRE OVERRIDE (line_pt)
        // to the arc with a zigzag jog at `aux` of its length; the value is the true
        // radius from the true centre (a), which the drawing never shows.
        const Vec2 oc = d.line_pt;
        const Vec2 edge = d.b;
        const double len = distance(oc, edge);
        const Vec2 u = len > 1e-9 ? (edge - oc) / len : Vec2{1.0, 0.0};
        const Vec2 n{-u.y, u.x};
        const double t = std::clamp(d.aux, 0.1, 0.9);
        const Vec2 P = oc + u * (len * t);
        const double h = style.text_height * 0.8;
        const Vec2 A = P - u * h;
        const Vec2 B = P - u * (h / 3.0) + n * (h * 0.6);
        const Vec2 C = P + u * (h / 3.0) - n * (h * 0.6);
        const Vec2 D = P + u * h;
        seg(g.dim_lines, oc, A);
        seg(g.dim_lines, A, B);
        seg(g.dim_lines, B, C);
        seg(g.dim_lines, C, D);
        seg(g.dim_lines, D, edge);
        append_arrowhead(g.arrow_fills, g.arrow_lines, edge, u * -1.0, style.arrow_size, atype);
        g.text_pos = P + n * (h * 0.6 + style.text_height * 0.5);
        g.text_rotation = 0.0;
        g.text_justify = text::Justify::Center;
        finish_label();
        connect_moved_label();
        return g;
    }

    if (d.type == DimType::ArcLength) {
        // AutoCAD DIMARC: radial extension lines from the arc's ends, a dimension ARC
        // concentric with it at the placement radius, arrowheads at both ends, and the
        // arc length as the value.
        const Vec2 c = d.a;
        const double r = distance(c, d.b);
        const double a0 = std::atan2(d.b.y - c.y, d.b.x - c.x);
        double sweep = std::fmod(d.aux - a0, kTwoPi);
        if (sweep < 0.0) {
            sweep += kTwoPi;
        }
        if (sweep <= 1e-12) {
            sweep = kTwoPi;
        }
        const double a1 = a0 + sweep;
        const double rd = std::max(distance(c, d.line_pt), r + style.ext_offset + style.arrow_size);
        const auto on = [&](double ang, double rad) {
            return Vec2{c.x + rad * std::cos(ang), c.y + rad * std::sin(ang)};
        };
        seg(g.ext_lines, on(a0, r + style.ext_offset), on(a0, rd + style.ext_extension));
        seg(g.ext_lines, on(a1, r + style.ext_offset), on(a1, rd + style.ext_extension));
        const int steps = std::max(24, static_cast<int>(std::ceil(sweep / 0.05)));
        Vec2 prev{};
        for (int i = 0; i <= steps; ++i) {
            const Vec2 p = on(a0 + sweep * (static_cast<double>(i) / steps), rd);
            if (i > 0) {
                seg(g.dim_lines, prev, p);
            }
            prev = p;
        }
        const Vec2 e0 = on(a0, rd);
        const Vec2 e1 = on(a1, rd);
        append_arrowhead(g.arrow_fills, g.arrow_lines, e0, Vec2{std::sin(a0), -std::cos(a0)},
                         style.arrow_size, atype);
        append_arrowhead(g.arrow_fills, g.arrow_lines, e1, Vec2{-std::sin(a1), std::cos(a1)},
                         style.arrow_size, atype);
        const double am = a0 + sweep * 0.5;
        if (d.arc_leader) {
            // DIMARC Leader: from the dimension arc under the text radially in to the arc
            // it measures, the arrowhead on that arc pointing at the centre.
            const Vec2 tip = on(am, r);
            seg(g.dim_lines, on(am, rd), tip);
            append_arrowhead(g.arrow_fills, g.arrow_lines, tip, Vec2{-std::cos(am), -std::sin(am)},
                             style.arrow_size, atype);
        }
        g.text_pos = on(am, rd + style.text_height * 0.7);
        g.text_rotation = 0.0;
        g.text_justify = text::Justify::Center;
        finish_label();
        connect_moved_label();
        return g;
    }

    /// The angular label by its arc (centre `v`, radius `r`, at angle `at`), by DIMTAD: on the
    /// arc (0, the arc is cut for it), outside it (1 to 3) or inside it (4), clear of the arc
    /// wherever on it the text stands.
    const auto place_arc_label = [&](Vec2 v, double r, double at) {
        const double h = style.text_height;
        const double w = std::max(text::text_width(g.label, h), text::text_width(g.label2, h));
        const std::uint8_t tad = dim_text_vpos(style);
        const Vec2 dir{std::cos(at), std::sin(at)};
        const double pad = h * 0.3;
        // The text box (centred, upright) round a baseline centre, as the nearest and the
        // farthest its corners and sides come to the vertex.
        const auto reach = [&](Vec2 pos, bool far) {
            const double x0 = pos.x - w * 0.5 - pad;
            const double x1 = pos.x + w * 0.5 + pad;
            const double y0 = pos.y - pad;
            const double y1 = pos.y + h + pad;
            if (far) {
                return std::hypot(std::max(std::abs(x0 - v.x), std::abs(x1 - v.x)),
                                  std::max(std::abs(y0 - v.y), std::abs(y1 - v.y)));
            }
            return std::hypot(std::max({x0 - v.x, 0.0, v.x - x1}), std::max({y0 - v.y, 0.0, v.y - y1}));
        };
        const auto on_ray = [&](double rad) { return Vec2{v.x + rad * dir.x, v.y + rad * dir.y}; };
        if (tad == 0) {
            g.text_pos = on_ray(r) + Vec2{0.0, -h * 0.5};
        } else if (tad == 4) {
            double rad = r - h * 0.6;
            g.text_pos = on_ray(rad) + Vec2{0.0, -h};
            for (int i = 0; i < 400 && reach(g.text_pos, true) > r && rad > 0.0; ++i) {
                rad -= h * 0.1;
                g.text_pos = on_ray(rad) + Vec2{0.0, -h};
            }
        } else {
            double rad = r + h * 0.6;
            g.text_pos = on_ray(rad);
            for (int i = 0; i < 400 && reach(g.text_pos, false) < r + h * 0.3 - 1e-9; ++i) {
                rad += h * 0.1;
                g.text_pos = on_ray(rad);
            }
        }
        g.text_rotation = 0.0;
        g.text_justify = text::Justify::Center;
    };

    if (d.type == DimType::Angular && d.aux > 0.0) {
        // The arc where it was placed, from ray 1 counter-clockwise to ray 2; extension
        // lines carry each ray out to it when its point stops short.
        const Vec2 v = d.a;
        const double r = d.aux;
        const double a0 = std::atan2(d.b.y - v.y, d.b.x - v.x);
        const double sweep = ccw_sweep(d.b - v, d.line_pt - v);
        const double a1 = a0 + sweep;
        const auto on = [&](double ang, double rad) { return Vec2{v.x + rad * std::cos(ang), v.y + rad * std::sin(ang)}; };
        for (const auto& [ang, p] : {std::pair<double, Vec2>{a0, d.b}, std::pair<double, Vec2>{a1, d.line_pt}}) {
            const double reach = distance(v, p);
            if (r > reach + style.ext_offset) {
                seg(g.ext_lines, on(ang, reach + style.ext_offset), on(ang, r + style.ext_extension));
            }
        }
        const std::size_t arc_from = g.dim_lines.size();
        const int steps = std::max(24, static_cast<int>(std::ceil(sweep / 0.05)));
        Vec2 prev{};
        for (int i = 0; i <= steps; ++i) {
            const Vec2 p = on(a0 + sweep * (static_cast<double>(i) / steps), r);
            if (i > 0) {
                seg(g.dim_lines, prev, p);
            }
            prev = p;
        }
        const std::size_t arc_to = g.dim_lines.size();
        // Arrowheads at both ends, lying along the arc inside it.
        append_arrowhead(g.arrow_fills, g.arrow_lines, on(a0, r), Vec2{-std::sin(a0), std::cos(a0)} * flip_a,
                         style.arrow_size, atype);
        append_arrowhead(g.arrow_fills, g.arrow_lines, on(a1, r), Vec2{std::sin(a1), -std::cos(a1)} * flip_b,
                         style.arrow_size, atype);
        // The text at the middle of the arc, or -- moved with the arc (DIMTMOVE 0) --
        // slid along it by text_offset.x (an arc length); past either ray the arc goes
        // on round to it.
        double at = a0 + sweep * 0.5;
        const bool slide = style.text_move == 0 && std::abs(d.text_offset.y) < 1e-9 && d.text_offset.x != 0.0;
        if (slide) {
            at += d.text_offset.x / r;
            const double over = at - a1;
            const double under = a0 - at;
            const double reach = style.text_height / r; // the arc runs on past the text's middle
            const auto extra = [&](double from, double to) {
                const int n = std::max(4, static_cast<int>(std::ceil(std::abs(to - from) / 0.05)));
                Vec2 q = on(from, r);
                for (int i = 1; i <= n; ++i) {
                    const Vec2 p = on(from + (to - from) * (static_cast<double>(i) / n), r);
                    seg(g.dim_lines, q, p);
                    q = p;
                }
            };
            if (over > 0.0) {
                extra(a1, at + reach);
            } else if (under > 0.0) {
                extra(a0, at - reach);
            }
        }
        if (slide) {
            g.text_pos = on(at, r + style.text_height * 0.6);
            g.text_rotation = 0.0;
            g.text_justify = text::Justify::Center;
            // Applied here, along the arc: finish_label must not move it a second time.
            g.derived_text_pos = on(a0 + sweep * 0.5, r + style.text_height * 0.6);
            g.text_moved = true;
            arc_slid = true;
        } else {
            place_arc_label(v, r, at);
        }
        finish_label();
        connect_moved_label();
        if (!slide && dim_text_vpos(style) == 0 && !g.text_moved) {
            break_for_text(arc_from, arc_to, style.text_height * 0.25);
        }
        return g;
    }

    if (d.type == DimType::Angular) {
        const Vec2 v = d.a;
        const Vec2 u1 = normalized(d.b - v);
        const Vec2 u2 = normalized(d.line_pt - v);
        const double r = std::max(distance(v, d.b), distance(v, d.line_pt)) * 0.8;
        double a0 = std::atan2(u1.y, u1.x);
        double a1 = std::atan2(u2.y, u2.x);
        double sweep = a1 - a0;
        while (sweep <= -kPi) {
            sweep += kTwoPi;
        }
        while (sweep > kPi) {
            sweep -= kTwoPi;
        }
        constexpr int kSteps = 24;
        const std::size_t arc_from = g.dim_lines.size();
        Vec2 prev{};
        for (int i = 0; i <= kSteps; ++i) {
            const double a = a0 + sweep * (static_cast<double>(i) / kSteps);
            const Vec2 p{v.x + r * std::cos(a), v.y + r * std::sin(a)};
            if (i > 0) {
                seg(g.dim_lines, prev, p);
            }
            prev = p;
        }
        // Arrowheads tangent to the arc at each end.
        const Vec2 e0{v.x + r * std::cos(a0), v.y + r * std::sin(a0)};
        const Vec2 e1{v.x + r * std::cos(a1), v.y + r * std::sin(a1)};
        const double s = sweep >= 0 ? 1.0 : -1.0;
        append_arrowhead(g.arrow_fills, g.arrow_lines, e0,
                         Vec2{std::sin(a0), -std::cos(a0)} * (s * flip_a), style.arrow_size, atype);
        append_arrowhead(g.arrow_fills, g.arrow_lines, e1,
                         Vec2{-std::sin(a1), std::cos(a1)} * (s * flip_b), style.arrow_size, atype);
        const std::size_t arc_to = g.dim_lines.size();
        const double am = a0 + sweep * 0.5;
        place_arc_label(v, r, am);
        finish_label();
        connect_moved_label();
        if (dim_text_vpos(style) == 0 && !g.text_moved) {
            break_for_text(arc_from, arc_to, style.text_height * 0.25);
        }
        return g;
    }

    // Linear / Aligned. With DIMEDIT Oblique the extension lines run at their own angle and
    // meet the dimension line there; the measurement is the same.
    const Vec2 dir = dim_direction(d);
    const auto foot_of = [&](Vec2 def) {
        const Vec2 o{std::cos(d.oblique), std::sin(d.oblique)};
        const double den = o.x * dir.y - o.y * dir.x;
        if (d.oblique == 0.0 || std::abs(den) < 1e-6) {
            return foot(def, d.line_pt, dir);
        }
        const Vec2 w = def - d.line_pt;
        return def + o * (-(w.x * dir.y - w.y * dir.x) / den);
    };
    const Vec2 fa = foot_of(d.a);
    const Vec2 fb = foot_of(d.b);
    const auto ext = [&](Vec2 def, Vec2 f) {
        const Vec2 v = f - def;
        const double len = length(v);
        if (len < 1e-9) {
            return;
        }
        const Vec2 n = v / len;
        seg(g.ext_lines, def + n * style.ext_offset, f + n * style.ext_extension);
    };
    ext(d.a, fa);
    ext(d.b, fb);

    // ---------------------------------------------------------------------------
    // ISO 129-1 narrow-dimension fit. This is a RENDERER decision because only the
    // renderer knows the glyph advance: a 15 mm feature at 1:5 leaves 3.0 mm between
    // the extension lines, and "15" at the ISO-recommended 2.5 mm text height is
    // exactly 2 x 1.5 = 3.0 mm wide with this font's 0.6h advance -- the text cell
    // exactly fills the gap and the first glyph renders in ink contact with the line.
    //
    // Text and arrows are tested SEPARATELY, giving the four states the standard
    // recognises (both inside / arrows out / text out / both out). One binary test
    // would push arrows outside on a dimension whose arrows fit perfectly well.
    // ---------------------------------------------------------------------------
    const double span = distance(fa, fb);
    const Vec2 u = span > 1e-9 ? (fb - fa) / span : Vec2{1, 0};
    const double gap = style.text_height * 0.4; // clear space text <-> extension line

    // Measure the FULLY DECORATED, code-substituted label with the same function that
    // emits it (text::text_width), using the widest line when Limits stacks two.
    const double label_w =
        std::max(text::text_width(g.label, style.text_height),
                 text::text_width(g.label2, style.text_height));
    const bool text_fits = label_w + 2.0 * gap <= span;
    // Arrows need room for both heads plus a minimum clear span between their bases.
    const bool arrows_fit = 2.0 * style.arrow_size + style.arrow_size * 0.6 <= span;

    const auto fit_mode = static_cast<TextFit>(style.text_fit);
    const bool text_inside = fit_mode == TextFit::Inside    ? true
                             : fit_mode == TextFit::Outside ? false
                                                            : text_fits;
    const bool arrows_inside = arrows_fit;

    // Arrows outside: the SAME append_arrowhead call with the direction reversed, so
    // each head sits beyond its extension line pointing back in. There is deliberately
    // no second arrowhead code path -- `along` was already the direction parameter.
    // Flip Arrow (the grip menu) turns one head to the other side of its extension line.
    const bool in_a = arrows_inside != ((d.flip & 1u) != 0);
    const bool in_b = arrows_inside != ((d.flip & 2u) != 0);
    if (span > 1e-9) {
        append_arrowhead(g.arrow_fills, g.arrow_lines, fa, u * (in_a ? 1.0 : -1.0), style.arrow_size, atype);
        append_arrowhead(g.arrow_fills, g.arrow_lines, fb, u * (in_b ? -1.0 : 1.0), style.arrow_size, atype);
    }

    // The dimension line runs foot to foot, extended past each extension line by the
    // arrow length plus a short stub when the arrows are outside, so each head has a
    // line to sit on (ISO 129-1 fig. 8).
    const double stub_a = in_a ? 0.0 : style.arrow_size * 1.6;
    const double stub_b = in_b ? 0.0 : style.arrow_size * 1.6;
    const double jh = style.text_height * 1.5; // DIMJOGLINE's jog: 1.5 text heights
    const std::size_t line_from = g.dim_lines.size();
    if (d.jog >= 0.0 && span > jh) {
        // The line with a zigzag across it at the jog's place, kept clear of the ends.
        const Vec2 n{-u.y, u.x};
        const Vec2 c = fa + u * std::clamp(span * std::min(d.jog, 1.0), jh * 0.5, span - jh * 0.5);
        const Vec2 z0 = c - u * (jh * 0.5);
        const Vec2 z1 = c - u * (jh / 6.0) + n * (jh * 0.5);
        const Vec2 z2 = c + u * (jh / 6.0) - n * (jh * 0.5);
        const Vec2 z3 = c + u * (jh * 0.5);
        seg(g.dim_lines, fa - u * stub_a, z0);
        seg(g.dim_lines, z0, z1);
        seg(g.dim_lines, z1, z2);
        seg(g.dim_lines, z2, z3);
        seg(g.dim_lines, z3, fb + u * stub_b);
    } else {
        seg(g.dim_lines, fa - u * stub_a, fb + u * stub_b);
    }
    const std::size_t line_to = g.dim_lines.size();

    const Vec2 mid = (fa + fb) * 0.5;
    g.text_rotation = std::atan2(dir.y, dir.x);
    if (g.text_rotation > 1.5708 || g.text_rotation < -1.5708) {
        g.text_rotation += kPi;
    }
    // Offset along the text's own baseline->cap direction ("up"), derived from the final
    // text rotation -- NOT the geometric perpendicular. The stroke font grows glyphs from
    // the baseline toward the cap; for a rotated (e.g. vertical) dimension that direction
    // is not the geometric perp, so anchoring to perp inverts Above/Centered. "Centered"
    // straddles the dim line (baseline half a glyph below it); "Above" clears it.
    const double cs = std::cos(g.text_rotation);
    const double sn = std::sin(g.text_rotation);
    const Vec2 text_up{-sn, cs};
    // DIMTAD: centred on the line (straddling it), above it (JIS too), below it, or Outside
    // -- on the side of the line away from the points measured.
    const std::uint8_t vpos = dim_text_vpos(style);
    bool above = vpos == 1 || vpos == 3;
    if (vpos == 2) {
        above = dot(text_up, d.a - fa) <= 0.0;
    }
    const double off = vpos == 0 ? -style.text_height * 0.5
                       : above   ? style.text_height * 0.4
                                 : -style.text_height * 1.4;
    if (text_inside) {
        // DIMJUST: centred, or along the line beside an extension line (clear of its
        // arrowhead), or over one -- the text along the extension line, past the dimension line.
        const double half = label_w * 0.5;
        Vec2 at = mid;
        if (style.text_just == 1 || style.text_just == 2) {
            const double in = style.arrow_size + gap + half;
            at = style.text_just == 1 ? fa + u * in : fb - u * in;
        }
        g.text_pos = at + text_up * off;
        if (style.text_just == 3 || style.text_just == 4) {
            const Vec2 foot = style.text_just == 3 ? fa : fb;
            Vec2 n = foot - (style.text_just == 3 ? d.a : d.b);
            const double nl = length(n);
            n = nl > 1e-12 ? n / nl : Vec2{-u.y, u.x};
            double rot = std::atan2(n.y, n.x);
            if (rot > 1.5708 || rot < -1.5708) {
                rot += kPi; // kept readable
            }
            g.text_rotation = rot;
            const Vec2 beside{-std::sin(rot), std::cos(rot)};
            g.text_pos = foot + n * (gap + half) + beside * (style.text_height * 0.4);
        }
    } else {
        // Outside: on the dimension line's own extension, past the second extension
        // line, clearing the outside arrowhead + stub when there is one, then the gap.
        // Left-justified from there, so the text reads away from the feature.
        g.text_pos = fb + u * (stub_b + gap) + text_up * off;
        g.text_justify = text::Justify::Left;
    }
    // A two-line label (Limits) stacks DOWNWARD from text_pos, so lift the block by one
    // line to keep it clear of the dimension line -- otherwise the lower limit lands on it.
    // Centred (DIMTAD 0), the two lines straddle the dimension line together: the block of
    // both is centred on it, and a tolerance beside the value (DIMTFAC) is centred about
    // the value's middle already.
    if (!g.label2.empty()) {
        const bool beside = std::abs(style.tol_height - 1.0) > 1e-9 && label.tol_from != std::string::npos &&
                            label.tol_from <= g.label.size() && !style.text_rtl && d.inspect == 0;
        const double lift = vpos != 0 ? 1.5 : beside ? 0.0 : 0.75;
        g.text_pos = g.text_pos + text_up * (g.text_height * lift);
    }
    finish_label();
    connect_moved_label();
    // Centred on the line (DIMTAD 0) between the extension lines: the line stops for the text.
    if (vpos == 0 && text_inside && !g.text_moved && style.text_just < 3 && span > 1e-9) {
        break_for_text(line_from, line_to, style.text_height * 0.25);
    }
    // Text slid along its dimension line (DIMTMOVE 0) past an extension line: the line
    // goes on to it -- under the text when the text stands above it, up to it when the
    // text is centred on it.
    if (g.text_moved && style.text_move == 0 && std::abs(d.text_offset.y) < 1e-9 && span > 1e-9) {
        Vec2 q[4];
        if (dim_label_quad(g, false, q)) {
            double s0 = 1e300;
            double s1 = -1e300;
            for (const Vec2& p : q) {
                const double sp = dot(p - fa, u);
                s0 = std::min(s0, sp);
                s1 = std::max(s1, sp);
            }
            const bool under = vpos != 0;
            if (s1 > span + stub_b) {
                seg(g.dim_lines, fb + u * stub_b, fa + u * (under ? s1 : s0 - gap));
            } else if (s0 < -stub_a) {
                seg(g.dim_lines, fa - u * stub_a, fa + u * (under ? s0 : s1 + gap));
            }
        }
    }
    return g;
}

void append_dim_label_segments(const DimGeometry& g, std::vector<Vec2>& out) {
    if (!g.runs.empty()) {
        for (const DimGeometry::TextRun& r : g.runs) {
            text::append_text_segments(r.text, r.pos, r.height, g.text_rotation, text::Justify::Left, out);
        }
        return;
    }
    text::append_text_segments(g.label, g.text_pos, g.text_height, g.text_rotation, g.text_justify, out);
    if (!g.label2.empty()) {
        text::append_text_segments(g.label2, g.label2_pos, g.text_height, g.text_rotation, g.text_justify, out);
    }
}

} // namespace musacad::core
