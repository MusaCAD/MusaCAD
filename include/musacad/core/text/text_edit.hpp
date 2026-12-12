// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace musacad::core::text {

enum class EditSyntax { Plain, MText, Dimension };
enum class CaseChange { Sentence, Lower, Upper, Title, Toggle };

// Edit visible text while retaining formatting and generated values. Fields and
// dimension measurement placeholders are not editable text.
[[nodiscard]] bool change_case(std::string& raw, EditSyntax syntax, CaseChange mode);
[[nodiscard]] std::size_t find_replace(std::string& raw, EditSyntax syntax,
                                     std::string_view find, std::string_view replacement,
                                     bool match_case, bool whole_word, bool replace);

} // namespace musacad::core::text
