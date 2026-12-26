// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace musacad::core::io {

/// A TrueType or OpenType font file (.ttf, .otf, .ttc).
struct FontFile {
    std::string path;
    std::vector<std::string> families; ///< the names a drawing may know it by
    bool restricted = false;           ///< the font's own licence bits forbid passing it on
};

/// Reads a font file's names; false when it is not one.
[[nodiscard]] bool read_font_file(const std::string& path, FontFile& out);

/// The folders this computer keeps its fonts in.
[[nodiscard]] std::vector<std::string> font_folders();

/// The font files under `folders`, in the order of their paths.
[[nodiscard]] std::vector<FontFile> installed_fonts(const std::vector<std::string>& folders);

/// Whether the file is the font a drawing names, by family ("DejaVu Sans", an MTEXT's
/// "DejaVu Sans|b1|i0") or by file ("dejavusans.ttf").
[[nodiscard]] bool font_file_is(const FontFile& file, std::string_view named);

} // namespace musacad::core::io
