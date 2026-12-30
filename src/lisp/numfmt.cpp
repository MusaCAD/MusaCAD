// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "numfmt.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cfloat>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <version>

namespace musacad::lisp::detail {

namespace {

#if defined(__APPLE__) || !(defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201911L)
#define MUSACAD_LISP_STREAM_FORMAT 1
#endif

std::string render(double v, char kind, int prec) {
    if (std::isnan(v)) {
        return "nan";
    }
    if (std::isinf(v)) {
        return v < 0 ? "-inf" : "inf";
    }
    prec = std::clamp(prec, 0, 40);
#if !defined(MUSACAD_LISP_STREAM_FORMAT)
    char buf[512];
    const std::chars_format fmt = kind == 'f' ? std::chars_format::fixed
                                  : kind == 'e' ? std::chars_format::scientific
                                                : std::chars_format::general;
    const auto r = std::to_chars(buf, buf + sizeof(buf), v, fmt, prec);
    return r.ec == std::errc{} ? std::string(buf, r.ptr) : std::string("0");
#else
    std::ostringstream os;
    os.imbue(std::locale::classic());
    if (kind == 'f') {
        os << std::fixed;
    } else if (kind == 'e') {
        os << std::scientific;
    }
    os << std::setprecision(prec) << v;
    return os.str();
#endif
}

bool all_zero_digits(const std::string& s) {
    return std::none_of(s.begin(), s.end(), [](char c) { return c >= '1' && c <= '9'; });
}

} // namespace

std::string format_fixed(double v, int prec) {
    // A value that is a tie in decimal (0.125) is a hair under or over it in binary. Nudging by a
    // few units of the last place makes the tie go away from zero whichever side it fell on.
    const double nudged = v * (1.0 + 4.0 * DBL_EPSILON);
    std::string s = render(nudged, 'f', prec);
    if (!s.empty() && s[0] == '-' && all_zero_digits(s)) {
        s.erase(0, 1);
    }
    return s;
}

std::string format_sci(double v, int prec) {
    const double nudged = v * (1.0 + 4.0 * DBL_EPSILON);
    std::string s = render(nudged, 'e', prec);
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    // Two digits of exponent at least ("E+01"); the stream form may write fewer on some systems.
    const auto e = s.find('E');
    if (e != std::string::npos && e + 2 <= s.size()) {
        const std::size_t digits = s.size() - (e + 2);
        if (digits < 2) {
            s.insert(e + 2, 2 - digits, '0');
        }
    }
    return s;
}

std::string format_general(double v, int prec) { return render(v, 'g', prec); }

} // namespace musacad::lisp::detail
