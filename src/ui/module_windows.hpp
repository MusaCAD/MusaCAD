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

/// Where the Modules window gets its modules, and whose signature it takes.
struct ModuleSource {
    using Done = std::function<void(const QByteArray& bytes, const QString& error)>; ///< `error` empty when it came
    /// Gets `file`, no larger than `most`, and calls `done` unless `owner` is gone by then.
    std::function<void(QObject* owner, const QString& file, qint64 most, const Done& done)> fetch;
    std::vector<std::string> keys;
};
/// The repository MusaCAD/modules on GitHub.
[[nodiscard]] ModuleSource official_modules();

/// What the Modules window asks of the program around it.
struct ModuleHost {
    std::function<void()> changed;        ///< a module was installed, updated or removed
    std::function<bool()> restart_needed; ///< the modules in use are not the ones installed
    std::function<void()> restart;        ///< closes the program and starts it again
};

/// MODULES: what is installed and what MusaCAD publishes, a card for each module. It reads the
/// list when it opens, to say which installed modules have an update.
QDialog* open_modules_window(QWidget* parent, ModuleHost host, ModuleSource source = official_modules());

/// What a module is and does, a line each.
[[nodiscard]] QString module_details(const modules::ModuleInfo& m);

} // namespace musacad::ui
