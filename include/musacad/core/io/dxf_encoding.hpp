// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>
#include <string_view>

namespace musacad::core::io {

// Text in a DXF file. AutoCAD 2007 and later write UTF-8; the versions before write the
// computer's code page ($DWGCODEPAGE), with any other character as \U+XXXX.

/// UTF-8 text as ASCII: every other character as \U+XXXX, two of them for one past U+FFFF.
[[nodiscard]] std::string dxf_escape_unicode(std::string_view text);

/// Such codes as the characters they name. One that names an ASCII character stays: it is
/// there so the character is not read as part of a code.
[[nodiscard]] std::string dxf_unescape_unicode(std::string_view text);

[[nodiscard]] bool is_utf8(std::string_view text);

/// Text in the code page `name` ("ANSI_1252" and the like) as UTF-8; Western European when
/// the page is not one of 1250 to 1254 and 1257.
[[nodiscard]] std::string from_code_page(std::string_view text, std::string_view name);

} // namespace musacad::core::io
