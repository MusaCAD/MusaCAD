// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The measurements of the selected objects for the Properties panel: lengths, areas, angles and
// sizes, and their totals over the selection.

#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/properties_registry.hpp"
#include "musacad/core/region.hpp"
#include "musacad/core/viewport_shape.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

namespace musacad::core {

namespace {

struct Row {
    PropertyId id;
    const char* label;
    double value;
    bool angle = false;
};

struct Measured {
    std::vector<Row> rows;
    std::optional<double> length; ///< for the totals
    std::optional<double> area;   ///< for the totals: only of what is closed
};

/// The turn from `from` to `to`, counter-clockwise: above 0, and a full one when they meet.
double turn(double from, double to) {
    const double t = std::fmod(to - from, kTwoPi);
    return t <= 1e-12 ? t + kTwoPi : t;
}

/// The longer and the shorter side when these are the four corners of a rectangle.
std::optional<std::array<double, 2>> rectangle_sides(const std::vector<Vec2>& p, const std::vector<double>& bulges) {
    if (p.size() != 4 || std::any_of(bulges.begin(), bulges.end(), [](double b) { return b != 0.0; })) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < 4; ++i) {
        const Vec2 a = p[(i + 1) % 4] - p[i];
        const Vec2 b = p[(i + 2) % 4] - p[(i + 1) % 4];
        const double sides = length(a) * length(b);
        if (!(sides > 0.0) || std::abs(a.x * b.x + a.y * b.y) > 1e-7 * sides) {
            return std::nullopt;
        }
    }
    const double a = distance(p[0], p[1]);
    const double b = distance(p[1], p[2]);
    return std::array{std::max(a, b), std::min(a, b)};
}

void add_length(Measured& m, double value, bool closed) {
    m.rows.push_back({PropertyId::MeasureLength, closed ? "Perimeter" : "Length", value});
    m.length = value;
}

void add_area(Measured& m, double value, bool closed) {
    m.rows.push_back({PropertyId::MeasureArea, "Area", value});
    if (closed) {
        m.area = value;
    }
}

void add_size(Measured& m, double x, double y) {
    m.rows.push_back({PropertyId::SizeX, "Size X", x});
    m.rows.push_back({PropertyId::SizeY, "Size Y", y});
}

Measured of_line(const LineData& l) {
    Measured m;
    const Vec2 d = l.b - l.a;
    const double angle = std::atan2(d.y, d.x);
    m.rows = {{PropertyId::MeasureAngle, "Angle", angle < 0.0 ? angle + kTwoPi : angle, true},
              {PropertyId::DeltaX, "Delta X", d.x},
              {PropertyId::DeltaY, "Delta Y", d.y}};
    m.length = length(d); // it has a Length row of its own
    return m;
}

Measured of_arc(const ArcData& a) {
    Measured m;
    const double total = turn(a.start_angle, a.end_angle);
    const auto from_east = [](double t) {
        const double r = std::fmod(t, kTwoPi);
        return r < 0.0 ? r + kTwoPi : r;
    };
    m.rows = {{PropertyId::GeomDiameter, "Diameter", 2.0 * a.radius},
              {PropertyId::StartAngle, "Start angle", from_east(a.start_angle), true},
              {PropertyId::EndAngle, "End angle", from_east(a.end_angle), true},
              {PropertyId::TotalAngle, "Total angle", total, true}};
    m.rows.push_back({PropertyId::MeasureLength, "Arc length", a.radius * total});
    m.length = a.radius * total;
    add_area(m, 0.5 * a.radius * a.radius * (total - std::sin(total)), false);
    return m;
}

Measured of_polyline(std::vector<Vec2> points, std::vector<double> bulges, bool closed) {
    Measured m;
    bulges.resize(points.size(), 0.0);
    if (points.size() > 2 && points.front() == points.back()) { // closed by its last vertex
        points.pop_back();
        bulges.pop_back();
        closed = true;
    }
    if (points.size() < 2) {
        return m;
    }
    double last = 0.0;
    if (!closed) { // the area is what a line from the end to the start would close
        bulges.back() = 0.0;
        last = distance(points.back(), points.front());
    }
    const region::Loops loops{{points, bulges}};
    const std::optional<std::array<double, 2>> sides =
        closed ? rectangle_sides(points, bulges) : std::nullopt;
    if (sides) {
        m.rows.push_back({PropertyId::RectangleLength, "Length", (*sides)[0]});
        m.rows.push_back({PropertyId::RectangleWidth, "Width", (*sides)[1]});
    }
    add_length(m, region::perimeter(loops) - last, closed);
    add_area(m, std::abs(region::area(loops[0])), closed);
    const viewport::Extents box = viewport::extents(points, bulges);
    add_size(m, box.width, box.height);
    m.rows.push_back({PropertyId::VertexCount, "Vertices", static_cast<double>(points.size())});
    return m;
}

Measured of_ellipse(const EllipseData& e) {
    Measured m;
    const double a = length(e.major);
    const double b = a * std::abs(e.ratio);
    const double total = turn(e.start, e.end);
    const bool closed = total >= kTwoPi - 1e-9;
    // Simpson's rule: exact to far more digits than the panel shows, also for a flat ellipse.
    constexpr int kSteps = 2048;
    const double step = total / kSteps;
    double sum = 0.0;
    for (int i = 0; i <= kSteps; ++i) {
        const double t = e.start + step * i;
        const double weight = i == 0 || i == kSteps ? 1.0 : i % 2 == 1 ? 4.0 : 2.0;
        sum += weight * std::hypot(a * std::sin(t), b * std::cos(t));
    }
    m.rows = {{PropertyId::MajorRadius, "Major radius", a}, {PropertyId::MinorRadius, "Minor radius", b}};
    add_length(m, sum * step / 3.0, closed);
    add_area(m, 0.5 * a * b * (total - std::sin(total)), closed);
    return m;
}

Measured of_curve(const std::vector<Vec2>& points) {
    Measured m;
    if (points.size() < 2) {
        return m;
    }
    double along = 0.0;
    Vec2 lo = points.front();
    Vec2 hi = lo;
    for (std::size_t i = 1; i < points.size(); ++i) {
        along += distance(points[i - 1], points[i]);
        lo = {std::min(lo.x, points[i].x), std::min(lo.y, points[i].y)};
        hi = {std::max(hi.x, points[i].x), std::max(hi.y, points[i].y)};
    }
    const bool closed = distance(points.front(), points.back()) <= 1e-9 * along;
    add_length(m, along, closed);
    add_area(m, std::abs(region::area(region::Loop{points, {}})), closed);
    add_size(m, hi.x - lo.x, hi.y - lo.y);
    return m;
}

PropertyField field_of(const char* group, const Row& row) {
    PropertyField f;
    f.id = row.id;
    f.group = group;
    f.label = row.label;
    f.value.num = row.value;
    f.value.text = row.angle ? property_number(row.value * 180.0 / std::numbers::pi) + "\u00B0" : property_number(row.value);
    return f;
}

} // namespace

void GeometryEngine::append_measurements(SelectionSummary& summary) const {
    // A long selection measures its splines on the lines they are drawn with.
    const double fine = selection_.size() <= 500 ? kDefaultTessTolerance * 0.01 : kDefaultTessTolerance;
    const auto measure = [&](EntityHandle h) -> Measured {
        Measured m;
        switch (h.kind) {
        case EntityKind::Line:
            return of_line(*store_.line(h));
        case EntityKind::Circle: { // its rows can be edited, so the registry has them
            const double r = store_.circle(h)->radius;
            m.length = kTwoPi * r;
            m.area = kPi * r * r;
            return m;
        }
        case EntityKind::Arc:
            return of_arc(*store_.arc(h));
        case EntityKind::Polyline: {
            const PolylineData& p = *store_.polyline(h);
            const auto v = store_.vertices_of(p);
            const auto b = store_.bulges_of(p);
            return of_polyline({v.begin(), v.end()}, {b.begin(), b.end()}, p.closed);
        }
        case EntityKind::Ellipse:
            return of_ellipse(*store_.ellipse(h));
        case EntityKind::Spline: {
            std::vector<Vec2> points;
            kernel_.tessellate(store_, h, fine, points);
            return of_curve(points);
        }
        case EntityKind::Hatch: {
            region::Loops loops;
            for (std::vector<Vec2>& points : store_.hatch_loops(*store_.hatch(h))) {
                loops.push_back({std::move(points), {}});
            }
            add_area(m, region::area(loops), true);
            return m;
        }
        case EntityKind::Insert:
            if (const std::optional<region::Loops> loops = region_of(h)) {
                add_area(m, region::area(*loops), true);
                add_length(m, region::perimeter(*loops), true);
            }
            return m;
        default:
            return m;
        }
    };

    std::vector<PropertyField> fields; // what every object has
    double total_length = 0.0;
    double total_area = 0.0;
    int lengths = 0;
    int areas = 0;
    bool first = true;
    for (const EntityHandle h : selection_) {
        if (!store_.is_valid(h)) {
            continue;
        }
        const Measured m = measure(h);
        if (m.length) {
            total_length += *m.length;
            ++lengths;
        }
        if (m.area) {
            total_area += *m.area;
            ++areas;
        }
        if (summary.mixed) {
            continue;
        }
        if (first) {
            for (const Row& row : m.rows) {
                fields.push_back(field_of("Geometry", row));
            }
            first = false;
            continue;
        }
        std::erase_if(fields, [&](PropertyField& f) {
            const auto row = std::find_if(m.rows.begin(), m.rows.end(), [&](const Row& r) { return r.id == f.id; });
            if (row == m.rows.end()) {
                return true;
            }
            const PropertyField other = field_of("Geometry", *row);
            f.varies = f.varies || other.value.text != f.value.text;
            if (other.label != f.label) {
                f.label = "Length"; // of closed and open ones together
            }
            return false;
        });
    }

    // With the other geometry, or after the general properties when there is none.
    auto at = std::find_if(summary.fields.rbegin(), summary.fields.rend(),
                           [](const PropertyField& f) { return f.group == "Geometry"; });
    if (at == summary.fields.rend()) {
        at = std::find_if(summary.fields.rbegin(), summary.fields.rend(),
                          [](const PropertyField& f) { return f.group == "General"; });
    }
    summary.fields.insert(at.base(), std::make_move_iterator(fields.begin()), std::make_move_iterator(fields.end()));
    if (lengths > 1) {
        summary.fields.push_back(field_of("Totals", {PropertyId::TotalLength, "Total length", total_length}));
    }
    if (areas > 1) {
        summary.fields.push_back(field_of("Totals", {PropertyId::TotalArea, "Total area", total_area}));
    }
}

} // namespace musacad::core
