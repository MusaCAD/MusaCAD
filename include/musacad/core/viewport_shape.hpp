// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include "musacad/core/math/vec2.hpp"

#include <functional>
#include <vector>

namespace musacad::core {

/// The boundary of a layout viewport that is not a rectangle (#175): a closed polyline, arcs
/// as bulges, its points measured from the viewport's centre so they move with it. The
/// viewport's width and height are then the boundary's extents. Empty: a rectangle.
struct ViewportShape {
    std::vector<Vec2> points;
    std::vector<double> bulges; ///< empty, or one per point
    [[nodiscard]] bool empty() const noexcept { return points.empty(); }
    friend bool operator==(const ViewportShape&, const ViewportShape&) = default;
};

namespace viewport {

/// A polyline with its arcs as chords no further than `tolerance` from them. A closed one
/// does not repeat its first point.
[[nodiscard]] std::vector<Vec2> flatten(const std::vector<Vec2>& points, const std::vector<double>& bulges, bool closed,
                                        double tolerance);
/// The boundary where it is on the sheet, the rectangle's corners included.
[[nodiscard]] std::vector<Vec2> outline(Vec2 center, double width, double height, const ViewportShape& shape,
                                        double tolerance);
/// Whether a point of the sheet is inside the viewport.
[[nodiscard]] bool holds(Vec2 center, double width, double height, const ViewportShape& shape, Vec2 p);

struct Extents {
    Vec2 center;
    double width = 0.0;
    double height = 0.0;
};
[[nodiscard]] Extents extents(const std::vector<Vec2>& points, const std::vector<double>& bulges);

/// Give a viewport (its data, its command or its record in a document) a boundary, in the
/// sheet's coordinates. What it shows stays where it is. False when the boundary has no area.
template <class V>
bool set_boundary(V& v, const std::vector<Vec2>& points, std::vector<double> bulges) {
    const Extents e = extents(points, bulges);
    if (points.size() < 2 || !(e.width > 1e-6) || !(e.height > 1e-6)) {
        return false;
    }
    if (v.scale > 0.0) {
        v.view_center += (e.center - v.center) / v.scale;
    }
    v.center = e.center;
    v.width = e.width;
    v.height = e.height;
    v.shape.points.clear();
    for (const Vec2& p : points) {
        v.shape.points.push_back(p - e.center);
    }
    v.shape.bulges = std::move(bulges);
    return true;
}

/// Turn, scale or mirror a boundary with its viewport, whose centre has been moved already:
/// `turn` maps a point measured from the centre.
template <class V>
void transform_boundary(V& v, const std::function<Vec2(Vec2)>& turn, bool mirrored = false) {
    if (v.shape.empty()) {
        return;
    }
    std::vector<Vec2> points;
    for (const Vec2& p : v.shape.points) {
        points.push_back(v.center + turn(p));
    }
    std::vector<double> bulges = v.shape.bulges;
    if (mirrored) {
        for (double& b : bulges) {
            b = -b;
        }
    }
    (void)set_boundary(v, points, std::move(bulges));
}

} // namespace viewport
} // namespace musacad::core
