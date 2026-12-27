// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

class QDialog;
class QWidget;

#include "musacad/command/form.hpp"

namespace musacad::ui {

/// Shows a module's form. True with the values in `form` when OK was chosen.
[[nodiscard]] bool run_form(QWidget* parent, command::Form& form);
/// The window run_form shows, for the self-test; the values go to `form` when it is accepted.
[[nodiscard]] QDialog* make_form(QWidget* parent, command::Form& form);
/// MODULES: what is installed, with Install from File and Remove.
QDialog* open_modules_window(QWidget* parent);

} // namespace musacad::ui
