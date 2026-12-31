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
    enum class Kind : std::uint8_t { Text, Number, Choice, Check, Combo }; ///< Combo: a list that can be typed into
    Kind kind = Kind::Text;
    std::string key;
    std::string label;
    std::vector<std::string> choices;
    std::string text; ///< Text, the choice made, or what a Combo holds
    double number = 0.0;
    bool checked = false;
    bool remakes = false; ///< another value of it can change the other fields: Form::remake
};

/// What a form's values give.
struct FormPicture {
    std::vector<core::Vec2> lines;     ///< pairs of points
    std::vector<std::uint8_t> weights; ///< of each pair, in hundredths of a millimetre
    std::vector<core::Vec2> fills;     ///< three points for each triangle
    std::string text;                  ///< what the values work out to, or why they cannot be drawn
    bool wrong = false;                ///< the text says what is wrong with the values
};

/// A window of values a module asks for in one go, drawn by the program.
struct Form {
    std::string title;
    std::vector<FormField> fields;
    /// What the values give, to look at while they change; may be empty.
    std::function<FormPicture(const std::vector<FormField>&)> preview;
    /// The fields that belong to the values, after the one with this key changed; may be empty.
    std::function<std::vector<FormField>(const std::vector<FormField>&, const std::string& key)> remake;
};

} // namespace musacad::command
