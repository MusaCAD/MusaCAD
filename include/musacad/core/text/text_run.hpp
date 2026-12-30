// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "musacad/core/math/math.hpp"
#include "musacad/core/text/stroke_font.hpp"

namespace musacad::core {
class IFontEngine;
struct TextStyle;
} // namespace musacad::core

namespace musacad::core::text {

/// The drawn geometry of one line of text, as the drawing shows it: control codes expanded,
/// justified along the baseline, the style's width factor and obliquing applied, mirrored
/// for Backwards and Upside down. An outline (TTF/OTF) face gives `tris` (three Vec2 each)
/// or, when asked, `rings` (its closed outlines); the stroke font gives `segments` (two Vec2
/// each). The over- and underline bars are `bars` (two Vec2 each) either way.
struct TextRunGeometry {
    bool outline = false;
    std::vector<Vec2> segments;
    std::vector<Vec2> tris;
    std::vector<std::vector<Vec2>> rings;
    std::vector<Vec2> bars;
};

/// Vertical text: from the top of one letter to the top of the next, in letter heights.
inline constexpr double kVerticalPitch = 1.5;
/// The letters of a text (UTF-8), one view each.
[[nodiscard]] std::vector<std::string_view> text_letters(std::string_view text);

/// Fills `out` (cleared first) for `raw` laid out from `origin` at cap `height`, `rotation`
/// radians, in the font `font_name` (`fonts` null or the name not an outline face: the
/// stroke font). `ts` gives the width factor, obliquing and the Backwards / Upside down
/// flags (null: none). `outlines` asks an outline face for `rings` instead of `tris`.
/// `own_gen` is the text's own generation flags (kTextBackward, kTextUpsideDown): they turn
/// the picture over once more for each flag the style has too, as the text's own and the
/// style's combine. The letters turn over about the point `pivot_along` along the baseline
/// and `pivot_up` above it, from where the run starts after `justify` (the text's
/// justification point when the caller has laid it out from the left end).
/// The one path for the drawing, the plot and TXTEXP.
void text_run_geometry(std::string_view raw, Vec2 origin, double height, double rotation, Justify justify,
                       std::string_view font_name, const IFontEngine* fonts, const TextStyle* ts, bool outlines,
                       TextRunGeometry& out, std::uint8_t own_gen = 0, double pivot_along = 0.0,
                       double pivot_up = 0.0);

} // namespace musacad::core::text
