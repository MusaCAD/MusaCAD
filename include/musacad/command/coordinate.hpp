// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "musacad/core/math/math.hpp"
#include "musacad/core/ucs.hpp"
#include "musacad/core/units.hpp"

namespace musacad::command {

/// Result of parsing a coordinate token.
struct CoordParse {
    bool ok = false;
    core::Vec2 point{};
    std::string interpretation; ///< human-readable echo of how it was understood
    std::string error;          ///< set when ok == false
};

/// Parses an AutoCAD-style coordinate:
///   * absolute        `x,y`
///   * relative        `@dx,dy`        (offset from `last`)
///   * polar relative  `@dist<angle`   (angle in degrees, CCW from +X)
/// Relative forms require `last`; otherwise an error is returned.
[[nodiscard]] CoordParse parse_coordinate(std::string_view text, std::optional<core::Vec2> last);
/// The same, with the cursor's bearing from `last` (radians) for direct distance entry: a
/// bare number is that far along it ("10" + Enter draws 10 units towards the cursor), and
/// a bare "@" is `last` itself. Coordinates and angles are read in `ucs`; `last` and the
/// point given are in the world's. A polar angle is typed as the drawing's units say: from
/// its base angle, clockwise if asked.
[[nodiscard]] CoordParse parse_coordinate(std::string_view text, std::optional<core::Vec2> last,
                                          std::optional<double> cursor_bearing, const core::Ucs& ucs = {},
                                          const core::DrawingUnits& units = {});

/// Parses a bare number (for radius, zoom factor, ...). Returns false if the
/// trimmed text is not a single valid number.
[[nodiscard]] bool parse_number(std::string_view text, double& out);

} // namespace musacad::command
