// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/viewport_shape.hpp"

#include "musacad/core/hatch.hpp"
#include "musacad/core/polyline_width.hpp"

#include <algorithm>
#include <cmath>

namespace musacad::core::viewport {

std::vector<Vec2> flatten(const std::vector<Vec2>& points, const std::vector<double>& bulges, bool closed,
                          double tolerance) {
    std::vector<Vec2> out;
    const std::size_t n = points.size();
    for (std::size_t i = 0; i < n; ++i) {
        out.push_back(points[i]);
        const double bulge = i < bulges.size() ? bulges[i] : 0.0;
        const Vec2 next = points[(i + 1) % n];
        if ((i + 1 == n && !closed) || std::abs(bulge) <= 1e-12 || distance(points[i], next) < 1e-12) {
            continue;
        }
        const pline::detail::ArcOf arc = pline::detail::arc_of(points[i], next, bulge);
        const double most = tolerance > 0.0 && tolerance < arc.radius ? 2.0 * std::acos(1.0 - tolerance / arc.radius) : 0.5;
        // An even number, so half way round -- where a half circle is widest -- is a point.
        const auto pieces = 2 * static_cast<std::size_t>(std::clamp(std::ceil(std::abs(arc.sweep) / (2.0 * most)), 2.0, 2048.0));
        for (std::size_t k = 1; k < pieces; ++k) {
            const double a = arc.start + arc.sweep * (static_cast<double>(k) / static_cast<double>(pieces));
            out.push_back(arc.center + Vec2{std::cos(a), std::sin(a)} * arc.radius);
        }
    }
    return out;
}

std::vector<Vec2> outline(Vec2 center, double width, double height, const ViewportShape& shape, double tolerance) {
    if (shape.empty()) {
        const double w = width * 0.5;
        const double h = height * 0.5;
        return {{center.x - w, center.y - h}, {center.x + w, center.y - h}, {center.x + w, center.y + h}, {center.x - w, center.y + h}};
    }
    std::vector<Vec2> out = flatten(shape.points, shape.bulges, true, tolerance);
    for (Vec2& p : out) {
        p += center;
    }
    return out;
}

bool holds(Vec2 center, double width, double height, const ViewportShape& shape, Vec2 p) {
    if (std::abs(p.x - center.x) > width * 0.5 || std::abs(p.y - center.y) > height * 0.5) {
        return false;
    }
    return shape.empty() ||
           hatch::point_in_loops({outline(center, width, height, shape, std::max(width, height) * 1e-4)}, p);
}

Extents extents(const std::vector<Vec2>& points, const std::vector<double>& bulges) {
    if (points.empty()) {
        return {};
    }
    Vec2 lo = points.front();
    Vec2 hi = lo;
    const auto add = [&](Vec2 p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    };
    for (const Vec2& p : points) {
        add(p);
    }
    const double size = std::max({hi.x - lo.x, hi.y - lo.y, 1e-6});
    for (const Vec2& p : flatten(points, bulges, true, size * 1e-7)) {
        add(p);
    }
    return {(lo + hi) * 0.5, hi.x - lo.x, hi.y - lo.y};
}

} // namespace musacad::core::viewport
