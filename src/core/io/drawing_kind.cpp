// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/io/drawing_kind.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <string_view>

namespace musacad::core::io {

DrawingKind drawing_kind(const std::string& path) {
    std::string tail = path.substr(path.size() - std::min<std::size_t>(path.size(), 5));
    std::transform(tail.begin(), tail.end(), tail.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (tail.ends_with(".musa")) {
        return DrawingKind::Musa;
    }
    if (tail.ends_with(".dxf")) {
        return DrawingKind::Dxf;
    }
    if (tail.ends_with(".dwg")) {
        return DrawingKind::Dwg;
    }
    char head[64] = {};
    std::ifstream file(path, std::ios::binary);
    file.read(head, sizeof head);
    std::string_view start(head, static_cast<std::size_t>(std::max<std::streamsize>(file.gcount(), 0)));
    if (start.starts_with("AC10") || start.starts_with("AC14") || start.starts_with("AC15")) {
        return DrawingKind::Dwg; // the version, AC1015 for AutoCAD 2000
    }
    if (start.starts_with("AutoCAD Binary DXF")) {
        return DrawingKind::Dxf;
    }
    // A text DXF starts with group 0 (SECTION) or 999 (a comment), alone on its line.
    if (start.starts_with("\xEF\xBB\xBF")) {
        start.remove_prefix(3);
    }
    start.remove_prefix(std::min(start.find_first_not_of(" \t"), start.size()));
    const std::string_view line = start.substr(0, start.find_first_of(" \t\r\n"));
    return (line == "0" || line == "999") && line.size() < start.size() ? DrawingKind::Dxf : DrawingKind::Musa;
}

} // namespace musacad::core::io
