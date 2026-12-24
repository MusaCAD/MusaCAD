// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <QString>

/// Opening .musa, .dxf and .dwg files from the file manager. The Windows installer, the macOS
/// app and the Flatpak register them; an AppImage is only a file, so it does it when asked.
namespace musacad::ui::file_types {

/// What Options offers here.
enum class Offer {
    Nothing,        ///< the package has registered them, and the file manager has the choice
    AddToDesktop,   ///< AppImage: a menu entry, its icon and the file types for this user
    SystemSettings, ///< Windows: its own Default apps page is where the choice is made
};
[[nodiscard]] Offer offer();

/// AddToDesktop: write the entry, the icon and the .musa type below `data` (~/.local/share)
/// for the program at `program`, and tell the desktop. False with the reason in `error`.
[[nodiscard]] bool add_to_desktop(const QString& program, const QString& data, QString& error);
/// The same for the AppImage that is running.
[[nodiscard]] bool add_to_desktop(QString& error);

void open_system_settings();

} // namespace musacad::ui::file_types
