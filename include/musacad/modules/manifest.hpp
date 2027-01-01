// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace musacad::modules {

/// The version of the Module API: what scripts can call. A module names the lowest it needs, as
/// "1.0", and runs in every later 1.x. The version of Lua is not part of it.
inline constexpr int kApiMajor = 1;
inline constexpr int kApiMinor = 0;
[[nodiscard]] std::string api_version(); ///< "1.0"

/// What a module says it touches (module.json's "capabilities"). Nothing else is let through.
struct Capabilities {
    bool draw = false;  ///< adds objects to the open drawing
    bool read = false;  ///< looks at the open drawing's objects
    bool erase = false; ///< takes objects out of the open drawing
};

/// A command a module adds.
struct ModuleCommandInfo {
    std::string name;        ///< "SURFTEXTURE"
    std::string alias;       ///< "ST", or empty
    std::string description; ///< one sentence, for the tooltip and the suggestions
    std::string icon;        ///< the .svg's full path, or empty
    std::string label;       ///< its words on the ribbon; the name when module.json has none
};

/// An entry of a button's menu: a command, and the answers it starts with, or a menu of its own.
struct ModuleMenuItem {
    std::string label;
    std::string command;
    std::vector<std::string> answers;
    std::vector<ModuleMenuItem> menu;
};

/// A button on the ribbon.
struct ModuleButton {
    std::string command;
    std::string label;
    bool small = false; ///< beside its label, three in a column
    bool more = false;  ///< behind the arrow in the panel's title
    std::vector<ModuleMenuItem> menu;
};

/// A panel a module adds to the ribbon.
struct ModulePanel {
    std::string tab;
    std::string title;
    std::vector<ModuleButton> buttons;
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
    std::string icon; ///< its own picture: the .svg's full path, or empty
    int api_minor = 0; ///< of the Module API 1.x it was written for
    Capabilities can;
    std::string folder;
    std::vector<ModuleCommandInfo> commands;
    std::vector<ModulePanel> panels;
    std::string edit_command; ///< started by a double-click on a block with the attribute `edit_tag`
    std::string edit_tag;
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
