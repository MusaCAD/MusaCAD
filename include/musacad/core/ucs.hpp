// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <cmath>
#include <string>

#include "musacad/core/math/math.hpp"

namespace musacad::core {

/// A user coordinate system in the drawing's plane: where its origin is and which way its X
/// axis points, in world coordinates. Objects are kept in world coordinates; the UCS is how
/// points and angles are typed and shown, and what "horizontal" is.
struct Ucs {
    Vec2 origin{};
    double angle = 0.0; ///< of its X axis, radians

    [[nodiscard]] Vec2 x_axis() const noexcept {
        return angle == 0.0 ? Vec2{1.0, 0.0} : Vec2{std::cos(angle), std::sin(angle)};
    }
    /// A direction or an offset, without the origin.
    [[nodiscard]] Vec2 turn_to_world(Vec2 v) const noexcept {
        const Vec2 x = x_axis();
        return {v.x * x.x - v.y * x.y, v.x * x.y + v.y * x.x};
    }
    [[nodiscard]] Vec2 turn_to_ucs(Vec2 v) const noexcept {
        const Vec2 x = x_axis();
        return {v.x * x.x + v.y * x.y, v.y * x.x - v.x * x.y};
    }
    [[nodiscard]] Vec2 to_world(Vec2 p) const noexcept { return origin + turn_to_world(p); }
    [[nodiscard]] Vec2 to_ucs(Vec2 p) const noexcept { return turn_to_ucs(p - origin); }
    [[nodiscard]] bool is_world() const noexcept { return origin == Vec2{} && angle == 0.0; }

    friend bool operator==(const Ucs&, const Ucs&) = default;
};

/// UCS Named Save: the UCS table.
struct NamedUcs {
    std::string name;
    Ucs ucs;
    friend bool operator==(const NamedUcs&, const NamedUcs&) = default;
};

} // namespace musacad::core
