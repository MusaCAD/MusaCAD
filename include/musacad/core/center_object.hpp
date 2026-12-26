// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <cstdint>

#include "musacad/core/math/vec2.hpp"

namespace musacad::core {

/// What a centre mark (CENTERMARK) or centre line (CENTERLINE) is of. The object is a block
/// reference; its definition holds the lines and this, in the block's coordinates.
struct CenterObject {
    enum class Kind : std::uint8_t { None, Mark, Line };
    Kind kind = Kind::None;
    bool follows = true; ///< associative: made again when what it is of changes
    double size = 0.0;   ///< a mark's cross, from the centre; how far a centre line goes past the lines
    Vec2 center{};       ///< the circle or arc
    double radius = 0.0;
    Vec2 a1{}; ///< the two lines, the second taken the way the first runs
    Vec2 b1{};
    Vec2 a2{};
    Vec2 b2{};
    friend bool operator==(const CenterObject&, const CenterObject&) = default;
};

} // namespace musacad::core
