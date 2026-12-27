// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace musacad::modules {

/// The version of what scripts can call. A module names the lowest it needs.
inline constexpr int kApiVersion = 1;

/// A command a module adds.
struct ModuleCommandInfo {
    std::string name;        ///< "SURFTEXTURE"
    std::string alias;       ///< "ST", or empty
    std::string description; ///< one sentence, for the tooltip and the suggestions
    std::string icon;        ///< the .svg's full path, or empty
};

/// A panel a module adds to the ribbon: its commands by name.
struct ModulePanel {
    std::string tab;
    std::string title;
    std::vector<std::string> commands;
};

/// A module as its module.json describes it. The scripts are read only when a command starts.
struct ModuleInfo {
    std::string id; ///< "mechanical": small letters, digits and hyphens
    std::string name;
    std::string version;
    std::string license;
    std::string author;
    std::string description;
    std::string homepage;
    int api = kApiVersion;
    std::string folder;
    std::vector<ModuleCommandInfo> commands;
    std::vector<ModulePanel> panels;
};

/// Reads `folder`/module.json. False, with the reason, when it is not a module this version of
/// the program can use.
[[nodiscard]] bool read_module(const std::string& folder, ModuleInfo& out, std::string& error);

/// The modules in `folder`, one in each folder there, by id. What could not be read is in
/// `problems`, one line each.
[[nodiscard]] std::vector<ModuleInfo> find_modules(const std::string& folder, std::vector<std::string>* problems = nullptr);

/// `folder`/`name` when `name` is a relative path to a file that is inside it, links followed;
/// empty when not.
[[nodiscard]] std::string file_inside(const std::string& folder, std::string_view name);

} // namespace musacad::modules
