// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <QString>

/// The `musacad` command in a terminal. The Windows installer puts it on PATH and a Linux
/// package installs it; an AppImage and a macOS app have no installer, so the program writes a
/// small script that starts it. A Flatpak cannot write outside its sandbox: the user runs one line.
namespace musacad::ui::terminal_command {

enum class Offer {
    Nothing,  ///< the package has done it, or this is a build tree
    Write,    ///< AppImage and macOS: file() can be written and removed from here
    ShowLine, ///< Flatpak: flatpak_line() for the user to run
};
[[nodiscard]] Offer offer();

/// The program the command starts, and the script that is the command.
[[nodiscard]] QString program();
[[nodiscard]] QString file();
/// Whether `path` is a script written by add().
[[nodiscard]] bool is_ours(const QString& path);
/// Whether the folder of file() is on PATH now.
[[nodiscard]] bool on_path();

/// Write the script `path`, which starts `program`. A file there that is not ours is left alone.
/// With `ask`, macOS asks for an administrator's password where the folder needs one.
/// False with the reason in `error`; an empty reason means the user said no.
[[nodiscard]] bool add(const QString& program, const QString& path, bool ask, QString& error);
[[nodiscard]] bool remove(const QString& path, bool ask, QString& error);

[[nodiscard]] QString flatpak_line();

} // namespace musacad::ui::terminal_command
