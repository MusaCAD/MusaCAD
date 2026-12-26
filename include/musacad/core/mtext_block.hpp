// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>

#include "musacad/core/math/math.hpp"
#include "musacad/core/properties.hpp"

namespace musacad::core {

/// The discrete, queryable formatting fields of a paragraph text block (MTEXT and
/// the QLEADER label both use one). Layout/glyphs are COMPUTED from these at
/// snapshot time (text/mtext.cpp) -- never baked -- so the future Properties
/// palette can edit any field. Content lives in the shared string pool
/// (`str_offset`/`str_len`), as single-line TEXT does.
struct MTextBlock {
    Vec2 pos;                  ///< attachment/insertion point
    double width = 0.0;        ///< wrap width (0 = no wrap; only explicit \n breaks)
    double height = 2.5;       ///< cap height per line
    double rotation = 0.0;     ///< radians, CCW
    double width_factor = 1.0; ///< horizontal glyph scale
    double line_spacing = 1.0; ///< multiple of the single-line height
    std::uint8_t attach = 0;   ///< 0..8 = TL,TC,TR,ML,MC,MR,BL,BC,BR
    std::uint16_t font = 0;    ///< index into the store's font table (0 = Standard/stroke)
    std::uint32_t str_offset = 0;
    std::uint32_t str_len = 0;
    /// The background mask: 0 none, else how far it reaches past the text, as AutoCAD counts
    /// it (1 just the text, 1.5 half a text height more on every side). In the drawing's
    /// background colour, or its own.
    double mask = 0.0;
    bool mask_colored = false;
    Rgb mask_color{255, 255, 0};
    /// Columns, each `width` wide: how many there are is given (Static) or follows from the
    /// text (Dynamic). A column is full at `column_height`; 0: only \N starts the next.
    enum class Columns : std::uint8_t { None, Static, Dynamic } columns = Columns::None;
    std::uint16_t column_count = 1; ///< Static
    double column_gutter = 0.0;
    double column_height = 0.0;
    [[nodiscard]] bool in_columns() const noexcept { return columns != Columns::None && width > 0.0; }
    friend bool operator==(const MTextBlock&, const MTextBlock&) = default;
};

} // namespace musacad::core
