// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string_view>

namespace musacad::core {

/// Case-insensitive wild-card match: `*` any run of characters, `?` any one (AutoCAD's).
[[nodiscard]] bool glob_match(std::string_view pattern, std::string_view text);

/// The same with a comma list of patterns; the spaces around each are left out.
[[nodiscard]] bool list_match(std::string_view patterns, std::string_view text);

} // namespace musacad::core
