// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <optional>
#include <span>
#include <vector>

#include "musacad/core/math/vec2.hpp"

/// Areas bounded by lines and arcs (REGION), and UNION, SUBTRACT and INTERSECT of them. Arcs
/// stay arcs: nothing here is worked out on a polygon that stands in for a curve.
namespace musacad::core::region {

/// A closed run of segments, a polyline's way: `bulges[i]` is for the piece from `points[i]`
/// to the next (0 is a line). A region is a set of them; a point is inside when an odd number
/// of them go round it, so a loop within another is a hole.
struct Loop {
    std::vector<Vec2> points;
    std::vector<double> bulges;
};
using Loops = std::vector<Loop>;

enum class Operation { Union, Subtract, Intersect };

/// The area where `a` or `b`, `a` and not `b`, or `a` and `b` are. Outer loops go
/// counter-clockwise, holes clockwise. Nothing when no area is left.
[[nodiscard]] Loops combine(const Loops& a, const Loops& b, Operation operation);

/// Whether the loop crosses or touches itself: it bounds no single area then.
[[nodiscard]] bool crosses_itself(const Loop& loop);

[[nodiscard]] bool contains(const Loops& loops, Vec2 p);
/// Signed: positive for a counter-clockwise loop.
[[nodiscard]] double area(const Loop& loop);
[[nodiscard]] double area(const Loops& loops);
[[nodiscard]] double perimeter(const Loops& loops);

/// Open pieces, each from its first point to its last.
struct Path {
    std::vector<Vec2> points;
    std::vector<double> bulges; ///< one less than the points
};
/// The loops the pieces make where their ends meet. A piece that is in no loop, and one that
/// meets more than one other at an end, is left out. `loop_of` gets the number of the loop
/// each piece is in, or -1.
[[nodiscard]] Loops join(const std::vector<Path>& paths, std::vector<int>& loop_of);

} // namespace musacad::core::region
