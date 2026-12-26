// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <vector>

#include "musacad/core/region.hpp"

/// Cutting a path of lines and arcs where others cross it. A place on a path is the number of
/// the piece it is on and how far along that it is: 2.5 is half way along the third.
namespace musacad::core::region {

/// The places where `path` meets `edge`, in order.
[[nodiscard]] std::vector<double> places_met(const Path& path, const Path& edge);
/// The place on the path nearest `p`.
[[nodiscard]] double nearest_place(const Path& path, Vec2 p);
[[nodiscard]] Vec2 point_on(const Path& path, double place);
/// From one place to a later one.
[[nodiscard]] Path part_of(const Path& path, double from, double to);
[[nodiscard]] Path reversed(const Path& path);
/// The pieces as one path, end to end in any order and direction; no points when they are not.
[[nodiscard]] Path chained(std::vector<Path> pieces);

} // namespace musacad::core::region
