// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>

#include "musacad/modules/manifest.hpp"

namespace musacad::modules {

/// The user's own modules, a folder each: Modules in the application's data folder, or the
/// folder MUSACAD_MODULES names. The application's name must be set.
[[nodiscard]] std::string modules_folder();

/// What the module in `source` (its .zip, or its folder) says it is and does, before it is installed.
[[nodiscard]] bool inspect_module(const std::string& source, ModuleInfo& out, std::string& error);

/// "adds objects, reads objects", or "nothing": what the module does to the open drawing.
[[nodiscard]] std::string capabilities_text(const Capabilities& can);

/// Puts the module in `source` (its .zip, or its folder) into `folder`, in place of the one
/// with its id. `out` is the module as installed and `before` the version that was there,
/// empty when none. False, with the reason and nothing changed, when it cannot.
[[nodiscard]] bool install_module(const std::string& source, const std::string& folder, ModuleInfo& out,
                                  std::string& before, std::string& error);

/// Takes the module `id` out of `folder`.
[[nodiscard]] bool remove_module(const std::string& id, const std::string& folder, std::string& error);

/// `musacad --module list`, `install <zip or folder>` or `remove <id>`: does it and says so in
/// `message`. False when it failed.
[[nodiscard]] bool module_command_line(const std::string& action, const std::string& argument, std::string& message);

} // namespace musacad::modules
