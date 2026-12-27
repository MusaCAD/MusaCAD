// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>
#include <vector>

#include "musacad/command/command_registry.hpp"
#include "musacad/modules/manifest.hpp"

namespace musacad::modules {

/// Adds the module's commands. A module whose command or alias is taken adds none, and the
/// reason is returned; empty when they were added. Its main.lua is read when one of them is
/// first started, and its scripts can only ask, draw and read the module's own files.
[[nodiscard]] std::string add_module(command::CommandRegistry& registry, const ModuleInfo& module);

/// How long a script can work before it asks something or ends, and how much memory it can take.
inline constexpr double kScriptSeconds = 5.0;
inline constexpr std::size_t kScriptMemory = std::size_t{256} << 20;

} // namespace musacad::modules
