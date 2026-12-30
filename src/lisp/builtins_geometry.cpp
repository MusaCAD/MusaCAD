// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Geometry helpers that need no drawing. Reference: Autodesk "AutoLISP Reference"
// (Geometric Functions): polar, angle, distance, inters.

#include <cmath>
#include <numbers>

#include "builtins.hpp"

namespace musacad::lisp::detail {

namespace {

constexpr double kTwoPi = 2.0 * std::numbers::pi;

// (distance p1 p2): in 3D when both points are 3D, otherwise in the plane.
Value fn_distance(Interpreter&, Args a) {
    const Point p = point_arg(a[0]);
    const Point q = point_arg(a[1]);
    double dz = 0.0;
    if (p.three_d && q.three_d) {
        dz = p.z - q.z;
    }
    return Value::real(std::sqrt((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y) + dz * dz));
}

// (angle p1 p2): of the line from p1 to p2 in the XY plane, 0 to 2 pi, counter-clockwise from east.
Value fn_angle(Interpreter&, Args a) {
    const Point p = point_arg(a[0]);
    const Point q = point_arg(a[1]);
    double r = std::atan2(q.y - p.y, q.x - p.x);
    if (r < 0.0) {
        r += kTwoPi;
    }
    return Value::real(r);
}

// (polar pt angle distance): the point is as 2D as `pt` is; a 3D point keeps its Z.
Value fn_polar(Interpreter&, Args a) {
    Point p = point_arg(a[0]);
    const double ang = num_arg(a[1]);
    const double dist = num_arg(a[2]);
    p.x += dist * std::cos(ang);
    p.y += dist * std::sin(ang);
    return make_point(p);
}

// (inters p1 p2 p3 p4 [onseg]): the point where line p1-p2 meets line p3-p4, nil when they are
// parallel. The lines are segments unless `onseg` is given and is nil. When all four points are
// 3D the lines must really meet in 3D, and the answer is 3D.
Value fn_inters(Interpreter&, Args a) {
    const Point p1 = point_arg(a[0]);
    const Point p2 = point_arg(a[1]);
    const Point p3 = point_arg(a[2]);
    const Point p4 = point_arg(a[3]);
    const bool segments = a.size() < 5 || !a[4].is_nil();

    const double d1x = p2.x - p1.x;
    const double d1y = p2.y - p1.y;
    const double d2x = p4.x - p3.x;
    const double d2y = p4.y - p3.y;
    const double denom = d1x * d2y - d1y * d2x;
    const double scale = std::hypot(d1x, d1y) * std::hypot(d2x, d2y);
    if (std::fabs(denom) <= 1e-12 * scale || scale == 0.0) {
        return Value{};
    }
    const double ex = p3.x - p1.x;
    const double ey = p3.y - p1.y;
    const double t = (ex * d2y - ey * d2x) / denom;
    const double u = (ex * d1y - ey * d1x) / denom;
    constexpr double kEnd = 1e-10;
    if (segments && (t < -kEnd || t > 1.0 + kEnd || u < -kEnd || u > 1.0 + kEnd)) {
        return Value{};
    }
    Point r;
    r.x = p1.x + t * d1x;
    r.y = p1.y + t * d1y;
    if (p1.three_d && p2.three_d && p3.three_d && p4.three_d) {
        const double z1 = p1.z + t * (p2.z - p1.z);
        const double z2 = p3.z + u * (p4.z - p3.z);
        const double size = 1.0 + std::fabs(z1) + std::fabs(z2);
        if (std::fabs(z1 - z2) > 1e-8 * size) {
            return Value{};
        }
        r.z = z1;
        r.three_d = true;
    }
    return make_point(r);
}

} // namespace

void register_geometry(Interpreter& I) {
    I.def("distance", fn_distance, 2, 2);
    I.def("angle", fn_angle, 2, 2);
    I.def("polar", fn_polar, 3, 3);
    I.def("inters", fn_inters, 4, 5);
}

} // namespace musacad::lisp::detail
