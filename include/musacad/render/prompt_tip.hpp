// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "musacad/core/math/vec2.hpp"

namespace musacad::render {

/// How wide a text is, in the same unit as the widths it is fitted to.
using TextAdvance = std::function<double(const std::string&)>;

/// A prompt broken into lines for the tip beside the cursor.
struct WrappedPrompt {
    std::vector<std::string> lines;
    bool cut = false; ///< the text needed more lines than allowed; the last line ends in "..."
};

/// Breaks a prompt into lines no wider than `max_width`, at most `max_lines` of them. It breaks
/// after a space or a "/" (so an option list breaks between options), and only inside a word
/// when one word alone is wider than a line. Line ends carry no spaces. When the text does not
/// fit in `max_lines`, the last line is shortened to end in an ellipsis and `cut` is set.
[[nodiscard]] WrappedPrompt wrap_prompt(const std::string& text, double max_width, std::size_t max_lines,
                                        const TextAdvance& advance);

/// Where the tip's top-left corner goes.
struct TipPlacement {
    double x = 0.0;
    double y = 0.0;
    bool above = false; ///< it flipped to above the cursor, as it did not fit below
};

/// Puts a tip of `size` beside the cursor inside an area from (0,0) to `area`, `margin` from its
/// edges: right of the cursor by `dx`, below it by `dy`. Near the right edge it moves left. Near
/// the bottom edge it goes above the cursor instead, so it never lies over the cursor.
[[nodiscard]] TipPlacement place_tip(core::Vec2 cursor, core::Vec2 size, core::Vec2 area, double dx, double dy,
                                     double margin);

} // namespace musacad::render
