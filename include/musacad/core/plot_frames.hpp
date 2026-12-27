// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "musacad/core/math/vec2.hpp"
#include "musacad/core/paper.hpp"
#include "musacad/core/units.hpp"

namespace musacad::core {

class GeometryStore;

/// How SMARTPLOT looks for the sheets drawn in a space.
struct PlotFrameSearch {
    enum class By : std::uint8_t {
        Auto,  ///< rectangles in the proportions of a sheet of paper, drawn loose or in a block
        Block, ///< the references of the blocks named
        Layer, ///< the outermost rectangles on the layers named
    };
    enum class Order : std::uint8_t {
        Rows,    ///< from left to right, then the next row down
        Columns, ///< from top to bottom, then the next column to the right
        Drawn,   ///< as they were drawn
    };
    By by = By::Auto;
    std::string names; ///< the blocks or layers: a comma list, with * and ?
    Order order = Order::Rows;
    bool reverse = false;
    std::uint8_t space = 0;                       ///< 0 the model, else a layout's id
    std::optional<std::pair<Vec2, Vec2>> window;  ///< only the frames inside it
    friend bool operator==(const PlotFrameSearch&, const PlotFrameSearch&) = default;
};

/// One sheet found.
struct PlotFrame {
    Vec2 lo{};
    Vec2 hi{};
    std::string block; ///< the title block, when the frame is or holds one
    /// The title block's attributes, a tag and its value each.
    std::vector<std::pair<std::string, std::string>> attributes;
    [[nodiscard]] double width() const noexcept { return hi.x - lo.x; }
    [[nodiscard]] double height() const noexcept { return hi.y - lo.y; }
    friend bool operator==(const PlotFrame&, const PlotFrame&) = default;
};

/// The frames in the order they plot. Objects hidden or on a layer that is off or frozen are
/// left out.
[[nodiscard]] std::vector<PlotFrame> find_plot_frames(const GeometryStore& store, const PlotFrameSearch& search,
                                                      std::span<const PaperSize> papers = standard_papers());

/// The paper a frame was drawn for.
struct PaperMatch {
    PaperSize paper;
    bool landscape = true;
    double mm_per_unit = 1.0; ///< plotted millimetres for one drawing unit
    bool border = false;      ///< the frame is the border line inside the sheet's edge
    double shift_mm = 0.0;    ///< the border's centre, right of the sheet's (a wider filing margin)
    [[nodiscard]] double width_mm() const noexcept { return landscape ? paper.long_mm : paper.short_mm; }
    [[nodiscard]] double height_mm() const noexcept { return landscape ? paper.short_mm : paper.long_mm; }
};

/// The sheet and the usual drawing scale (1:1, 1:50, 1/4" = 1'...) at which the frame is a
/// sheet's edge, or its border line with the usual margins. `insunits` is the drawing's
/// (0: millimetres, or else inches). A paper named in the title block's name is
/// taken first. Empty when no sheet fits.
[[nodiscard]] std::optional<PaperMatch> match_paper(const PlotFrame& frame, const DrawingUnits& units,
                                                    std::span<const PaperSize> papers = standard_papers());

/// The value of the attribute `tag` (any case), or "".
[[nodiscard]] std::string frame_attribute(const PlotFrame& frame, std::string_view tag);

/// The attribute that most likely holds the sheet's number or name among `frames`' tags
/// (SHEET, DWG_NO, DRAWING NUMBER...) and differs from frame to frame; "" when none does.
[[nodiscard]] std::string sheet_name_tag(std::span<const PlotFrame> frames);

} // namespace musacad::core
