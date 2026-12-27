// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "musacad/core/math/math.hpp"

namespace musacad::command {

/// One value of a form.
struct FormField {
    enum class Kind : std::uint8_t { Text, Number, Choice, Check };
    Kind kind = Kind::Text;
    std::string key;
    std::string label;
    std::vector<std::string> choices;
    std::string text; ///< Text, and the choice made
    double number = 0.0;
    bool checked = false;
};

/// A window of values a module asks for in one go, drawn by the program.
struct Form {
    std::string title;
    std::vector<FormField> fields;
    /// What the values give, as pairs of points, to look at while they change; may be empty.
    std::function<std::vector<core::Vec2>(const std::vector<FormField>&)> preview;
};

} // namespace musacad::command
