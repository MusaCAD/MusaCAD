// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>

// Numbers to text without the C locale: printf writes a comma in a locale with one, and the
// application's Qt sets the user's locale.

namespace musacad::lisp::detail {

/// printf's "%.<prec>f" with ties going away from zero (0.125 with 2 decimals is "0.13"), and no
/// minus sign in front of a result that is all zeros.
std::string format_fixed(double v, int prec);
/// printf's "%.<prec>E": "1.7500E+01".
std::string format_sci(double v, int prec);
/// printf's "%.<prec>g".
std::string format_general(double v, int prec);

} // namespace musacad::lisp::detail
