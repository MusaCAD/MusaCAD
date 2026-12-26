// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <QString>

#include "musacad/core/io/plot_style.hpp"

class QWidget;

namespace musacad::ui {

/// Where the plot style tables are kept. The standard ones are written there the first time.
[[nodiscard]] QString plot_styles_folder();
/// Another folder (the tests'); empty puts the usual one back.
void set_plot_styles_folder(const QString& folder);

/// The tables in the folder, by their file names, in the order of the alphabet.
[[nodiscard]] std::vector<std::string> plot_style_files();

/// The table a plot names: a file in the folder, a path, or one of the standard tables where
/// the file is missing. Null when there is none, or it cannot be read.
[[nodiscard]] std::shared_ptr<const core::io::PlotStyleTable> find_plot_style(const std::string& name);

/// Asks for one of the program's colours (Select Color); false when cancelled.
using ColorPicker = std::function<bool(QWidget* parent, core::Rgb& color)>;

/// STYLESMANAGER: the tables, with New, Edit, Copy, Import and Delete.
void open_plot_style_manager(QWidget* parent, const ColorPicker& pick);
/// The Plot Style Table Editor on one file; true when it was saved.
bool edit_plot_style(QWidget* parent, const QString& path, const ColorPicker& pick);

} // namespace musacad::ui
