// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>
#include <string_view>

#include "musacad/lisp/value.hpp"

namespace musacad::lisp {

/// How `princ` shows a real: six significant digits, as printf's "%.6g" writes them, with ".0"
/// added to a whole number ("3.14159", "2.0", "1.23457e+06"). A routine that wants more digits
/// uses rtos.
[[nodiscard]] std::string format_real(double v);

/// `s` with quotes and the escapes the reader understands, as `prin1` shows a string.
[[nodiscard]] std::string quote_string(std::string_view s);

/// `v` as text. With `quoted` false (princ) a string at the top is shown as it is; strings inside
/// a list always have quotes, as in AutoLISP. Lists nested deeper than 2000 levels are an error.
[[nodiscard]] std::string print_value(const Value& v, bool quoted);

} // namespace musacad::lisp
