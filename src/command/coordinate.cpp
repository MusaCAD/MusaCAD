// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/command/coordinate.hpp"

#include "musacad/core/units.hpp"

#include "musacad/core/text/parse_double.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>

namespace musacad::command {

namespace {

std::string_view trim(std::string_view s) {
    const auto is_space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && is_space(s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && is_space(s.back())) {
        s.remove_suffix(1);
    }
    return s;
}

bool to_double(std::string_view s, double& out) {
    s = trim(s);
    if (s.empty()) {
        return false;
    }
    return core::parse_double_all(s, out);
}

// To four decimals, without the rounding noise of a turned UCS or an exponent for a large one.
std::string fmt_point(core::Vec2 p) {
    const auto number = [](double v) {
        const double shown = std::round(v * 1e4) / 1e4;
        if (shown == 0.0) {
            return std::abs(v) < 1e-9 ? std::string("0") : core::format_double_g(v, 4);
        }
        return core::format_double_g(shown, 12);
    };
    return number(p.x) + ", " + number(p.y);
}

} // namespace

bool parse_number(std::string_view text, double& out) {
    if (to_double(text, out)) {
        return true;
    }
    // Feet and inches, or a fraction, as the Architectural and Fractional formats write.
    if (const std::optional<double> v = core::units::parse_length_text(text)) {
        out = *v;
        return true;
    }
    return false;
}

CoordParse parse_coordinate(std::string_view text, std::optional<core::Vec2> last) {
    return parse_coordinate(text, last, std::nullopt);
}

CoordParse parse_coordinate(std::string_view text, std::optional<core::Vec2> last,
                            std::optional<double> cursor_bearing, const core::Ucs& ucs,
                            const core::DrawingUnits& units) {
    const auto shown = [&](core::Vec2 p) { return fmt_point(ucs.to_ucs(p)); };
    CoordParse r;
    const std::string_view t = trim(text);
    if (t.empty()) {
        r.error = "Empty coordinate.";
        return r;
    }
    if (t == "@") {
        if (!last) {
            r.error = "No previous point for a relative coordinate.";
            return r;
        }
        r.point = *last;
        r.ok = true;
        r.interpretation = shown(r.point) + "  (the last point)";
        return r;
    }
    if (double dist = 0.0; t.front() != '@' && t.find(',') == std::string_view::npos &&
                           t.find('<') == std::string_view::npos && parse_number(t, dist)) {
        // Direct distance entry: along the cursor's bearing from the last point.
        if (!last || !cursor_bearing) {
            r.error = "Requires a point, or a distance with the cursor showing the direction.";
            return r;
        }
        r.point = *last + core::Vec2{dist * std::cos(*cursor_bearing), dist * std::sin(*cursor_bearing)};
        r.ok = true;
        r.interpretation = shown(r.point) + "  (direct distance " + std::to_string(dist) + ")";
        return r;
    }

    // `@` relative to the last point; `#` absolute (Dynamic Input's way of saying so).
    const bool relative = t.front() == '@';
    const std::string_view body = relative || t.front() == '#' ? trim(t.substr(1)) : t;

    if (const auto lt = body.find('<'); lt != std::string_view::npos) {
        // Polar: dist<angle -- from the last point (@), or from the origin.
        if (relative && !last) {
            r.error = "No previous point for a relative coordinate.";
            return r;
        }
        double dist = 0.0;
        double angle_deg = 0.0;
        if (!parse_number(body.substr(0, lt), dist) || !to_double(body.substr(lt + 1), angle_deg)) {
            r.error = "Malformed polar coordinate (expected @dist<angle).";
            return r;
        }
        const double a = (units.clockwise ? -1.0 : 1.0) * core::to_radians(angle_deg) + units.base_angle + ucs.angle;
        const core::Vec2 from = relative ? *last : ucs.origin;
        r.point = from + core::Vec2{dist * std::cos(a), dist * std::sin(a)};
        r.ok = true;
        r.interpretation = shown(r.point) + (relative ? "  (polar @" : "  (polar ") + std::to_string(dist) + "<" +
                           std::to_string(angle_deg) + ")";
        return r;
    }

    const auto comma = body.find(',');
    if (comma == std::string_view::npos) {
        r.error = "Malformed coordinate (expected x,y).";
        return r;
    }
    double a = 0.0;
    double b = 0.0;
    if (!parse_number(body.substr(0, comma), a) || !parse_number(body.substr(comma + 1), b)) {
        r.error = "Malformed coordinate (expected numeric x,y).";
        return r;
    }

    if (relative) {
        if (!last) {
            r.error = "No previous point for a relative coordinate.";
            return r;
        }
        r.point = *last + ucs.turn_to_world({a, b});
        r.interpretation = shown(r.point) + "  (relative @" + fmt_point({a, b}) + ")";
    } else {
        r.point = ucs.to_world({a, b});
        r.interpretation = shown(r.point);
    }
    r.ok = true;
    return r;
}

} // namespace musacad::command
