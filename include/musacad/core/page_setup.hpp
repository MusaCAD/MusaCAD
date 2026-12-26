// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <cmath>
#include <string>

#include "musacad/core/math/math.hpp"

namespace musacad::core {

/// A saved PLOT configuration (AutoCAD "page setup"): paper, area, scale, orientation,
/// offset, plot style + target. Qt-free so it lives in the store + snapshot + native
/// format alike (the UI converts to/from its PlotSpec). Persisted in the native format
/// (v11); older files simply have none.
struct PageSetup {
    std::string name;
    std::string paper = "ISO A4";
    std::string target = "PDF";
    double paper_w_mm = 297.0;
    double paper_h_mm = 210.0;
    bool landscape = true;
    std::uint8_t area = 1; ///< 0 Display, 1 Extents, 2 Window
    Vec2 win_min{};
    Vec2 win_max{};
    bool fit = true;
    double scale_num = 1.0;
    double scale_den = 1.0;
    bool center = true;
    double off_x_mm = 0.0;
    double off_y_mm = 0.0;
    bool plot_lineweights = true;
    std::uint8_t style = 0; ///< 0 None, 1 Monochrome, 2 Grayscale
    std::string style_table{}; ///< a plot style table's file name ("acad.ctb"), used in place of `style`
    friend bool operator==(const PageSetup&, const PageSetup&) = default;
};

/// Valid named plot settings, shared by editing and import.
inline bool valid_page_setup(const PageSetup& setup) {
    return !setup.name.empty() &&
           std::isfinite(setup.paper_w_mm) && std::isfinite(setup.paper_h_mm) &&
           setup.paper_w_mm > 0 && setup.paper_h_mm > 0 &&
           std::isfinite(setup.scale_num) && std::isfinite(setup.scale_den) &&
           setup.scale_num > 0 && setup.scale_den > 0 &&
           std::isfinite(setup.off_x_mm) && std::isfinite(setup.off_y_mm) &&
           std::isfinite(setup.win_min.x) && std::isfinite(setup.win_min.y) &&
           std::isfinite(setup.win_max.x) && std::isfinite(setup.win_max.y) &&
           setup.area <= 2 && setup.style <= 2;
}

} // namespace musacad::core
