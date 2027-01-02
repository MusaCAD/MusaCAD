// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <optional>

namespace musacad::app {

/// Windows only, for the installer: `musacad_app.exe --add-to-path` puts the bin folder below
/// the program on the machine's PATH, and `--remove-from-path` takes it out. Returns the exit
/// code, or nothing when the command line asks for neither.
#ifdef _WIN32
std::optional<int> run_path_option(int argc, char* argv[]);
#else
inline std::optional<int> run_path_option(int /*argc*/, char* /*argv*/[]) { return std::nullopt; }
#endif

} // namespace musacad::app
