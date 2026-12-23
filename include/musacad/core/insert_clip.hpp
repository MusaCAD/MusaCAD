// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include "musacad/core/block_resolve.hpp"
#include "musacad/core/math/mat3.hpp"
#include "musacad/core/math/vec2.hpp"

#include <optional>
#include <vector>

namespace musacad::core {

/// XCLIP (#174): the part of a block reference that shows. The boundary is a closed polygon in
/// the block definition's own coordinates, so it moves, turns and scales with the reference.
struct InsertClip {
    std::vector<Vec2> boundary;
    bool on = true; ///< off keeps the boundary, but the whole block shows
    friend bool operator==(const InsertClip&, const InsertClip&) = default;
};

namespace clip {

/// The transform from a block's coordinates to where a reference puts them.
[[nodiscard]] Mat3 placement(Vec2 pos, double scale_x, double scale_y, double rotation, Vec2 base);
/// The transform back; nothing when a scale is 0.
[[nodiscard]] std::optional<Mat3> inverse_placement(Vec2 pos, double scale_x, double scale_y, double rotation,
                                                    Vec2 base);
/// Whether a boundary has an area and does not cross itself.
[[nodiscard]] bool valid_boundary(const std::vector<Vec2>& boundary);
/// Leave of the segments from `first` on only what is inside `boundary` (its edge included).
void clip_segments(const std::vector<Vec2>& boundary, std::vector<InsertSeg>& segs, std::size_t first);
/// The same for filled triangles.
void clip_fills(const std::vector<Vec2>& boundary, std::vector<InsertFill>& fills, std::size_t first);

} // namespace clip
} // namespace musacad::core
