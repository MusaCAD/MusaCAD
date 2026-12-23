// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>
#include <string_view>

#include "musacad/ui/plot.hpp"

namespace musacad::ui {

/// What Export > Image and Export > SVG write. The page comes from PlotSpec, as for a PDF.
enum class PictureFormat : std::uint8_t { Png, Jpeg, Svg };

/// The format a file name's extension asks for (.png, .jpg, .jpeg, .svg, any case).
/// False for any other name.
[[nodiscard]] bool picture_format_of(std::string_view path, PictureFormat& format);

/// The page's size in pixels at `dpi`.
struct PixelSize {
    int width = 0;
    int height = 0;
};
[[nodiscard]] PixelSize picture_pixels(double paper_w_mm, double paper_h_mm, double dpi);

/// Makes the page fit the area exactly: `width_mm` wide, as high as the area's shape needs.
void fit_page_to_area(PlotSpec& spec, core::Vec2 amin, core::Vec2 amax, double width_mm);

/// Writes `snap` as a picture of the page `spec` describes, through paint_plot, so it shows
/// what the PDF shows. `dpi` sets a bitmap's size (an SVG has none: it is in millimetres).
/// The file replaces an older one only once it is complete. False with a reason in `error`.
[[nodiscard]] bool write_plot_picture(const std::string& path, PictureFormat format, const core::RenderSnapshot& snap,
                                      const PlotSpec& spec, core::Vec2 amin, core::Vec2 amax, double dpi,
                                      std::string& error, const ImageSource* images = nullptr);

} // namespace musacad::ui
