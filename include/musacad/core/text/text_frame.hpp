// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "musacad/core/math/math.hpp"
#include "musacad/core/text/justify.hpp"

namespace musacad::core {
class GeometryStore;
struct TextData;
} // namespace musacad::core

namespace musacad::core::text {

/// A single-line text as it is laid out: the ONE place its justification, its style and
/// its font's measure come together, so drawing, bounds, picking, grips and the edit box
/// cannot disagree about where the text is.
struct TextFrame {
    Vec2 origin{};            ///< the left end of the baseline
    double height = 1.0;      ///< as drawn (Aligned scales it)
    double rotation = 0.0;    ///< as drawn (Aligned and Fit take it from their points)
    double width_factor = 1.0; ///< the style's, the text's own and Fit's, multiplied
    double oblique = 0.0;
    double advance = 0.0;     ///< the run's advance at `height`, before the width factor
    /// Vertical text: the run goes along `rotation` (270 degrees as a rule), its letters
    /// centred on it and turned a quarter back, so they stand upright. `origin` is the start
    /// of the run and `width_factor` the letters' own; `across` is the widest one's width.
    bool vertical = false;
    double across = 0.0;
    /// The generation flags the letters are drawn with: the text's own and its style's
    /// (kTextBackward, kTextUpsideDown), one turn of the picture for each that is set.
    std::uint8_t gen = 0;
    /// Only the text's own, which the drawing routine combines with the style's itself.
    std::uint8_t own_gen = 0;
    /// The justification point, from `origin` along the baseline and up from it: what
    /// Backward and Upside down turn the letters about, so a mirrored text stays on its point.
    double pivot_along = 0.0;
    double pivot_up = 0.0;
    /// `pts` (drawing points laid out from `origin`) turned over as `gen` says.
    void flip(Vec2* pts, std::size_t count) const noexcept;
    /// The corners of the text's box, in the drawing.
    void corners(Vec2 (&out)[4]) const noexcept;
    [[nodiscard]] double width() const noexcept { return vertical ? advance : advance * width_factor; }
    [[nodiscard]] JustifyFrame justify_frame() const noexcept {
        return {origin, height, rotation, vertical ? 1.0 : width_factor};
    }
};

/// The frame of a TEXT or of an ATTDEF's tag in the store.
[[nodiscard]] TextFrame frame_of(const GeometryStore& store, const TextData& t);

/// The same from values, measured with the stroke font: a block's member text, a text in
/// a file being written.
/// `gen` is the text's own generation flags.
[[nodiscard]] TextFrame frame_of(std::string_view content, std::uint8_t justify, Vec2 pos, Vec2 align,
                                 double height, double rotation, double width_factor, std::uint8_t gen = 0);

} // namespace musacad::core::text
