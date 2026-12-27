// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <optional>
#include <string>
#include <vector>

#include <QString>

#include "musacad/core/paper.hpp"

class QWidget;

namespace musacad::ui {

/// A plotter of the Plotter Manager: a printer, or PDF files, with paper sizes of its own and
/// a correction for a machine that plots a little long or short.
struct Plotter {
    std::string name;
    std::string device = "PDF";              ///< "PDF", or a printer of the system
    std::vector<core::PaperSize> papers;     ///< besides the standard sheets
    std::string paper;                       ///< what the Plot window starts with; "" as it was
    double scale_x = 1.0;                    ///< plotted for each millimetre across
    double scale_y = 1.0;                    ///< ... and up
    friend bool operator==(const Plotter&, const Plotter&) = default;
};

/// Where the plotters are kept, a file each.
[[nodiscard]] QString plotters_folder();
/// Another folder (the tests'); empty puts the usual one back.
void set_plotters_folder(const QString& folder);

/// "PDF" first, then the others in the order of the alphabet.
[[nodiscard]] std::vector<Plotter> plotters();
/// The plotter `name`; "PDF" is always there. Nothing when there is none.
[[nodiscard]] std::optional<Plotter> find_plotter(const std::string& name);
/// Writes the plotter's file, in place of the one it has.
bool save_plotter(const Plotter& plotter, QString& error);
/// Deletes the plotter's file; the sizes of "PDF" go with it, "PDF" itself stays.
bool remove_plotter(const std::string& name);

/// The standard sheets and the plotter's own.
[[nodiscard]] std::vector<core::PaperSize> papers_of(const std::string& target);

/// What the Plot window offers to plot to: "PDF", the plotters and the system's printers.
[[nodiscard]] std::vector<std::string> plot_targets();

/// PLOTTERMANAGER: the plotters, with New, Edit, Copy and Delete.
void open_plotter_manager(QWidget* parent);
/// The window of one plotter; true when it was saved.
bool edit_plotter(QWidget* parent, Plotter& plotter, bool is_new);

} // namespace musacad::ui
