// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <functional>
#include <string>
#include <vector>

#include <QByteArray>
#include <QString>

#include "musacad/command/form.hpp"
#include "musacad/modules/registry.hpp"

class QDialog;
class QObject;
class QWidget;

namespace musacad::ui {

/// Shows a module's form. True with the values in `form` when OK was chosen.
[[nodiscard]] bool run_form(QWidget* parent, command::Form& form);
/// The window run_form shows, for the self-test; the values go to `form` when it is accepted.
[[nodiscard]] QDialog* make_form(QWidget* parent, command::Form& form);

/// Where the Available tab gets its modules, and whose signature it takes.
struct ModuleSource {
    using Done = std::function<void(const QByteArray& bytes, const QString& error)>; ///< `error` empty when it came
    /// Gets `file`, no larger than `most`, and calls `done` unless `owner` is gone by then.
    std::function<void(QObject* owner, const QString& file, qint64 most, const Done& done)> fetch;
    std::vector<std::string> keys;
};
/// The repository MusaCAD/modules on GitHub.
[[nodiscard]] ModuleSource official_modules();

/// MODULES: what is installed, with Install from File and Remove, and what MusaCAD publishes.
QDialog* open_modules_window(QWidget* parent, ModuleSource source = official_modules());

// The window's parts.

/// What a module is and does, a line each.
[[nodiscard]] QString module_details(const modules::ModuleInfo& m);
/// The Available tab. It asks for the list when it is first shown; `installed` is called after an install.
[[nodiscard]] QWidget* make_available_tab(QWidget* parent, ModuleSource source, std::function<void(const std::string& id)> installed);

} // namespace musacad::ui
