// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "musacad/core/properties.hpp"

namespace musacad::core::io {

/// How the objects of one colour plot (a row of a plot style table). Everything AutoCAD
/// keeps for a style is held, so a table edited here still has the rest; the colour, the
/// screening, the grayscale, the lineweight and the line ends and joins are what plots.
struct PlotStyle {
    static constexpr int kObjectLinetype = 31;
    static constexpr int kObjectEnd = 4;
    static constexpr int kObjectJoin = 5;
    static constexpr int kObjectFill = 73;

    std::string name;        ///< Color_1 ... Color_255, or a named style's name
    std::string description;
    std::optional<Rgb> color; ///< none: the object's
    bool dithering = true;
    bool grayscale = false;
    int pen = 0;             ///< 0: automatic
    int virtual_pen = 0;
    int screen = 100;        ///< how much of the ink is put down, in percent
    double pattern_size = 0.5;
    int linetype = kObjectLinetype;
    bool adaptive = true;
    double lineweight = 0.0; ///< millimetres; 0: the object's
    int end_style = kObjectEnd;   ///< 0 butt, 1 square, 2 round, 3 diamond, 4 the object's
    int join_style = kObjectJoin; ///< 0 miter, 1 bevel, 2 round, 3 diamond, 5 the object's
    int fill_style = kObjectFill;
    friend bool operator==(const PlotStyle&, const PlotStyle&) = default;
};

/// A plot style table: AutoCAD's .ctb (a style for each of the 255 colours, `styles[0]` for
/// colour 1) or .stb (styles by name).
struct PlotStyleTable {
    std::string description;
    bool named = false;
    double scale_factor = 1.0;
    bool apply_factor = false;
    bool inches = false; ///< the editor shows lineweights in inches (they are kept in mm)
    std::vector<PlotStyle> styles;

    /// A colour table in which every colour plots as it is.
    [[nodiscard]] static PlotStyleTable as_drawn();
    /// The style the objects of this colour plot with, or null: a true colour is not one of
    /// the 255 and plots as it is, as in AutoCAD. Null in a table of named styles.
    [[nodiscard]] const PlotStyle* for_color(Rgb color) const;
    friend bool operator==(const PlotStyleTable&, const PlotStyleTable&) = default;
};

/// The colour a style plots `object` in.
[[nodiscard]] Rgb plot_style_color(const PlotStyle& style, Rgb object);

/// The tables a new installation starts with: acad, monochrome, grayscale and Screening 25%,
/// 50% and 75%, by AutoCAD's names.
struct StandardPlotStyles {
    const char* file;
    PlotStyleTable table;
};
[[nodiscard]] const std::vector<StandardPlotStyles>& standard_plot_styles();

/// Reads a .ctb or .stb file's bytes; false, with `error` set, when it is not one.
[[nodiscard]] bool parse_plot_styles(std::string_view bytes, PlotStyleTable& out, std::string& error);
/// The table as a .ctb (or, for named styles, .stb) file.
[[nodiscard]] std::string write_plot_styles(const PlotStyleTable& table);

} // namespace musacad::core::io
