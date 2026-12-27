// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cmath>
#include <string>
#include <utility>

#include "musacad/core/math/math.hpp"

namespace musacad::core {

/// A line of text as a string, and the box its letters take in the drawing: from `origin`,
/// `along` the baseline to its end and `up` to the top of the capitals. A PDF keeps its text
/// for searching and copying by it. Mirrored text has mirrored axes.
struct PlacedText {
    std::string text;
    Vec2 origin{};
    Vec2 along{};
    Vec2 up{};

    [[nodiscard]] Vec2 middle() const { return origin + (along + up) * 0.5; }
};

/// `text` from `origin`, `width` long and `height` tall, turned by `rotation`.
[[nodiscard]] inline PlacedText placed_text(std::string text, Vec2 origin, double width, double height,
                                            double rotation) {
    const Vec2 u{std::cos(rotation), std::sin(rotation)};
    return {std::move(text), origin, u * width, Vec2{-u.y, u.x} * height};
}

} // namespace musacad::core
