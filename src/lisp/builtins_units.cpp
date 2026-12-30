// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// rtos, angtos, distof, angtof: numbers and angles to text and back, following the unit system
// the drawing is in (LUNITS, LUPREC, AUNITS, AUPREC, DIMZIN, UNITMODE; the host gives them).
// Reference: Autodesk "AutoLISP Reference" (rtos, angtos, distof, angtof) and the UNITS system
// variables.
//
// Where Autodesk does not say, these choices are mine:
//  - degrees/minutes/seconds precision 0 shows degrees, 1 minutes, 2 seconds, then decimals of
//    a second; the minutes and the whole seconds are not padded ("45d0'0\"");
//  - a drawing unit is one inch for the engineering and architectural modes, as AutoCAD has it.

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

#include "builtins.hpp"
#include "musacad/core/text/parse_double.hpp"
#include "numfmt.hpp"

namespace musacad::lisp::detail {

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kTwoPi = 2.0 * std::numbers::pi;

int int_var(Interpreter& I, std::string_view name, int fallback) {
    if (auto v = I.host().getvar(name)) {
        if (v->is_int()) {
            return v->as_int();
        }
        if (v->is_real()) {
            return static_cast<int>(v->as_real());
        }
    }
    return fallback;
}

std::int64_t round_away(double v) { return static_cast<std::int64_t>(std::llround(v * (1.0 + 4.0 * 2.220446049250313e-16))); }

std::int64_t gcd64(std::int64_t a, std::int64_t b) {
    while (b != 0) {
        const std::int64_t t = a % b;
        a = b;
        b = t;
    }
    return a;
}

// Zero suppression of DIMZIN for a decimal number: 4 leaves off the leading zero of 0.5, 8 the
// trailing zeros (and a point with nothing after it).
std::string suppress(std::string s, int dimzin) {
    if ((dimzin & 8) != 0 && s.find('.') != std::string::npos) {
        std::size_t e = s.find('E');
        const std::string tail = e == std::string::npos ? std::string() : s.substr(e);
        std::string head = e == std::string::npos ? s : s.substr(0, e);
        while (!head.empty() && head.back() == '0') {
            head.pop_back();
        }
        if (!head.empty() && head.back() == '.') {
            head.pop_back();
        }
        s = head + tail;
    }
    if ((dimzin & 4) != 0) {
        const std::size_t sign = !s.empty() && s[0] == '-' ? 1 : 0;
        if (s.compare(sign, 2, "0.") == 0) {
            s.erase(sign, 1);
        }
    }
    return s;
}

std::string fraction_text(std::int64_t num, std::int64_t den) {
    const std::int64_t g = gcd64(num, den);
    return std::to_string(num / g) + "/" + std::to_string(den / g);
}

std::string distance_text(double v, int mode, int prec, int dimzin) {
    const bool neg = v < 0.0;
    const double a = std::fabs(v);
    const std::string sign = neg ? "-" : "";
    switch (mode) {
    case 1:
        return suppress(format_sci(v, prec), dimzin);
    case 2:
        return suppress(format_fixed(v, prec), dimzin);
    case 3: {
        // feet and decimal inches: 1'-5.50"
        const double scale = std::pow(10.0, prec);
        const double inches_total = static_cast<double>(round_away(a * scale)) / scale;
        double feet = std::floor(inches_total / 12.0);
        double inches = inches_total - feet * 12.0;
        if (inches >= 12.0) {
            feet += 1.0;
            inches -= 12.0;
        }
        const bool no_inches = (dimzin & 2) != 0 && inches == 0.0;
        const bool no_feet = (dimzin & 1) != 0 && feet == 0.0;
        std::string out = sign;
        if (!no_feet) {
            out += format_fixed(feet, 0) + "'";
        }
        if (!no_inches) {
            if (!no_feet) {
                out += "-";
            }
            out += suppress(format_fixed(inches, prec), dimzin & ~4) + "\"";
        } else if (no_feet) {
            out += "0\"";
        }
        return out;
    }
    case 4:
    case 5: {
        const std::int64_t den = std::int64_t{1} << std::clamp(prec, 0, 8);
        const std::int64_t units = round_away(a * static_cast<double>(den));
        if (mode == 5) {
            const std::int64_t whole = units / den;
            const std::int64_t num = units % den;
            if (num == 0) {
                return sign + std::to_string(whole);
            }
            return sign + (whole == 0 ? std::string() : std::to_string(whole) + " ") + fraction_text(num, den);
        }
        const std::int64_t per_foot = 12 * den;
        const std::int64_t feet = units / per_foot;
        const std::int64_t rest = units % per_foot;
        const std::int64_t inches = rest / den;
        const std::int64_t num = rest % den;
        const bool no_feet = (dimzin & 1) != 0 && feet == 0;
        const bool no_inches = (dimzin & 2) != 0 && inches == 0 && num == 0;
        std::string out = sign;
        if (!no_feet) {
            out += std::to_string(feet) + "'";
        }
        if (!no_inches) {
            if (!no_feet) {
                out += "-";
            }
            if (num == 0) {
                out += std::to_string(inches);
            } else if (inches == 0) {
                out += fraction_text(num, den);
            } else {
                out += std::to_string(inches) + " " + fraction_text(num, den);
            }
            out += "\"";
        } else if (no_feet) {
            out += "0\"";
        }
        return out;
    }
    default:
        return {};
    }
}

double normalize(double rad) {
    double r = std::fmod(rad, kTwoPi);
    if (r < 0.0) {
        r += kTwoPi;
    }
    return r;
}

/// Degrees (0 up to, not including, 360) as D d M ' S ", to the precision of AUPREC.
std::string dms_text(double deg, int prec) {
    prec = std::clamp(prec, 0, 8);
    std::int64_t per_deg = 1;
    std::int64_t per_sec = 1;
    if (prec == 1) {
        per_deg = 60;
    } else if (prec >= 2) {
        per_sec = 1;
        for (int k = 2; k < prec; ++k) {
            per_sec *= 10;
        }
        per_deg = 3600 * per_sec;
    }
    std::int64_t total = round_away(deg * static_cast<double>(per_deg));
    if (total >= 360 * per_deg) {
        total -= 360 * per_deg;
    }
    const std::int64_t d = total / per_deg;
    std::string out = std::to_string(d) + "d";
    if (prec == 0) {
        return out;
    }
    const std::int64_t rest = total % per_deg;
    if (prec == 1) {
        return out + std::to_string(rest) + "'";
    }
    const std::int64_t per_min = 60 * per_sec;
    out += std::to_string(rest / per_min) + "'";
    const std::int64_t sec = rest % per_min;
    out += std::to_string(sec / per_sec);
    if (prec > 2) {
        std::string frac = std::to_string(sec % per_sec);
        frac.insert(0, static_cast<std::size_t>(prec - 2) - frac.size(), '0');
        out += "." + frac;
    }
    return out + "\"";
}

std::string angle_text(double rad, int mode, int prec, int unitmode) {
    prec = std::clamp(prec, 0, 8);
    const double a = normalize(rad);
    const double deg = a * 180.0 / kPi;
    switch (mode) {
    case 0: {
        const double scale = std::pow(10.0, prec);
        double r = static_cast<double>(round_away(deg * scale)) / scale;
        if (r >= 360.0) {
            r -= 360.0;
        }
        return format_fixed(r, prec);
    }
    case 1:
        return dms_text(deg, prec);
    case 2: {
        const double grad = a * 200.0 / kPi;
        const double scale = std::pow(10.0, prec);
        double r = static_cast<double>(round_away(grad * scale)) / scale;
        if (r >= 400.0) {
            r -= 400.0;
        }
        return format_fixed(r, prec) + "g";
    }
    case 3:
        return format_fixed(a, prec) + "r";
    case 4: {
        // Surveyor's units: a bearing from north or south towards east or west.
        std::string first;
        std::string last;
        double off = 0.0;
        if (deg < 90.0) {
            first = "N";
            last = "E";
            off = 90.0 - deg;
        } else if (deg < 180.0) {
            first = "N";
            last = "W";
            off = deg - 90.0;
        } else if (deg < 270.0) {
            first = "S";
            last = "W";
            off = 270.0 - deg;
        } else {
            first = "S";
            last = "E";
            off = deg - 270.0;
        }
        // Rounded to the precision shown, a bearing that is 0 or 90 is one of the four directions.
        const double unit = prec == 0 ? 1.0 : (prec == 1 ? 1.0 / 60.0 : 1.0 / (3600.0 * std::pow(10.0, prec - 2)));
        const double steps = std::round(off / unit);
        const double shown = steps * unit;
        if (shown < unit / 2.0) {
            return first;
        }
        if (shown > 90.0 - unit / 2.0) {
            return last;
        }
        const std::string gap = unitmode == 0 ? " " : "";
        return first + gap + dms_text(shown, prec) + gap + last;
    }
    default:
        return {};
    }
}

Value fn_rtos(Interpreter& I, Args a) {
    const double v = num_arg(a[0]);
    const UnitSettings u = read_unit_settings(I);
    const int mode = a.size() > 1 && !a[1].is_nil() ? int_arg(a[1]) : u.lunits;
    const int prec = a.size() > 2 && !a[2].is_nil() ? int_arg(a[2]) : u.luprec;
    if (mode < 1 || mode > 5) {
        bad_value(a[1]);
    }
    if (prec < 0 || prec > 8) {
        bad_value(a[2]);
    }
    return Value::string(distance_text(v, mode, prec, u.dimzin));
}

Value fn_angtos(Interpreter& I, Args a) {
    const double v = num_arg(a[0]);
    const UnitSettings u = read_unit_settings(I);
    const int mode = a.size() > 1 && !a[1].is_nil() ? int_arg(a[1]) : u.aunits;
    const int prec = a.size() > 2 && !a[2].is_nil() ? int_arg(a[2]) : u.auprec;
    if (mode < 0 || mode > 4) {
        bad_value(a[1]);
    }
    if (prec < 0 || prec > 8) {
        bad_value(a[2]);
    }
    return Value::string(angle_text(v, mode, prec, u.unitmode));
}

// ---- reading ----

std::string_view trim_blanks(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

/// A plain number: digits with an optional point, and an exponent when `allow_exp`.
std::optional<double> plain_number(std::string_view s, bool allow_exp) {
    s = trim_blanks(s);
    if (s.empty()) {
        return std::nullopt;
    }
    std::string text;
    std::size_t i = 0;
    bool neg = false;
    if (s[i] == '-' || s[i] == '+') {
        neg = s[i] == '-';
        ++i;
    }
    std::size_t digits = 0;
    bool seen_point = false;
    for (; i < s.size(); ++i) {
        const char c = s[i];
        if (c >= '0' && c <= '9') {
            text += c;
            ++digits;
        } else if (c == '.' && !seen_point) {
            text += c;
            seen_point = true;
        } else if ((c == 'e' || c == 'E') && allow_exp && digits > 0) {
            text += c;
            if (i + 1 < s.size() && (s[i + 1] == '+' || s[i + 1] == '-')) {
                text += s[++i];
            }
        } else {
            return std::nullopt;
        }
    }
    if (digits == 0) {
        return std::nullopt;
    }
    if (text.front() == '.') {
        text.insert(0, "0");
    }
    if (text.back() == '.') {
        text += '0';
    }
    double d = 0.0;
    if (!core::parse_double_all(text, d)) {
        return std::nullopt;
    }
    return neg ? -d : d;
}

/// "5", "5.5", "1/2", "5 1/2" or "5-1/2" (an unsigned amount).
std::optional<double> fraction_number(std::string_view s) {
    s = trim_blanks(s);
    const auto slash = s.find('/');
    if (slash == std::string_view::npos) {
        return plain_number(s, false);
    }
    const auto den = plain_number(s.substr(slash + 1), false);
    std::string_view before = trim_blanks(s.substr(0, slash));
    const auto cut = before.find_last_of(" -");
    double whole = 0.0;
    if (cut != std::string_view::npos) {
        const auto w = plain_number(before.substr(0, cut), false);
        if (!w) {
            return std::nullopt;
        }
        whole = *w;
        before = before.substr(cut + 1);
    }
    const auto num = plain_number(before, false);
    if (!num || !den || *den == 0.0 || *num < 0.0 || *den < 0.0) {
        return std::nullopt;
    }
    return whole + *num / *den;
}

/// Feet and inches: 1'-5 1/2", 5', 17.5, 5'-3.25". The result is in inches.
std::optional<double> feet_inches_number(std::string_view s) {
    s = trim_blanks(s);
    bool neg = false;
    if (!s.empty() && (s.front() == '-' || s.front() == '+')) {
        neg = s.front() == '-';
        s.remove_prefix(1);
    }
    double total = 0.0;
    const auto foot = s.find('\'');
    if (foot != std::string_view::npos) {
        const auto feet = plain_number(s.substr(0, foot), false);
        if (!feet) {
            return std::nullopt;
        }
        total += *feet * 12.0;
        s = trim_blanks(s.substr(foot + 1));
        if (!s.empty() && s.front() == '-') {
            s.remove_prefix(1);
        }
    }
    s = trim_blanks(s);
    if (!s.empty() && s.back() == '"') {
        s.remove_suffix(1);
    }
    s = trim_blanks(s);
    if (!s.empty()) {
        const auto inches = fraction_number(s);
        if (!inches) {
            return std::nullopt;
        }
        total += *inches;
    } else if (foot == std::string_view::npos) {
        return std::nullopt;
    }
    return neg ? -total : total;
}

Value fn_distof(Interpreter& I, Args a) {
    const std::string& text = str_arg(a[0]);
    const UnitSettings u = read_unit_settings(I);
    const int mode = a.size() > 1 && !a[1].is_nil() ? int_arg(a[1]) : u.lunits;
    if (mode < 1 || mode > 5) {
        bad_value(a[1]);
    }
    std::optional<double> r;
    switch (mode) {
    case 1:
    case 2:
        r = plain_number(text, true);
        break;
    case 3:
    case 4:
        r = feet_inches_number(text);
        break;
    default: {
        std::string_view s = trim_blanks(text);
        bool neg = false;
        if (!s.empty() && (s.front() == '-' || s.front() == '+')) {
            neg = s.front() == '-';
            s.remove_prefix(1);
        }
        r = fraction_number(s);
        if (r && neg) {
            r = -*r;
        }
        break;
    }
    }
    return r ? Value::real(*r) : Value{};
}

/// An angle with d, ' and " parts, or a plain number: degrees.
std::optional<double> degrees_number(std::string_view s) {
    s = trim_blanks(s);
    bool neg = false;
    if (!s.empty() && (s.front() == '-' || s.front() == '+')) {
        neg = s.front() == '-';
        s.remove_prefix(1);
    }
    double total = 0.0;
    double unit = 1.0; // degrees per unit of the next part
    bool any = false;
    std::size_t i = 0;
    while (i < s.size()) {
        std::size_t j = i;
        while (j < s.size() && ((s[j] >= '0' && s[j] <= '9') || s[j] == '.')) {
            ++j;
        }
        if (j == i) {
            return std::nullopt;
        }
        const auto n = plain_number(s.substr(i, j - i), false);
        if (!n) {
            return std::nullopt;
        }
        any = true;
        if (j >= s.size()) {
            total += *n * unit;
            break;
        }
        const char c = s[j];
        if (c == 'd' || c == 'D') {
            total += *n;
            unit = 1.0 / 60.0;
        } else if (c == '\'') {
            total += *n / 60.0;
            unit = 1.0 / 3600.0;
        } else if (c == '"') {
            total += *n / 3600.0;
        } else {
            return std::nullopt;
        }
        i = j + 1;
        while (i < s.size() && s[i] == ' ') {
            ++i;
        }
    }
    if (!any) {
        return std::nullopt;
    }
    return neg ? -total : total;
}

Value fn_angtof(Interpreter& I, Args a) {
    const std::string& text = str_arg(a[0]);
    const UnitSettings u = read_unit_settings(I);
    const int mode = a.size() > 1 && !a[1].is_nil() ? int_arg(a[1]) : u.aunits;
    if (mode < 0 || mode > 4) {
        bad_value(a[1]);
    }
    std::string_view s = trim_blanks(text);
    if (s.empty()) {
        return Value{};
    }
    // Surveyor's units: N 45d30' E. Understood in every mode.
    const char first = static_cast<char>(std::toupper(static_cast<unsigned char>(s.front())));
    if (first == 'N' || first == 'S' || first == 'E' || first == 'W') {
        const char last = static_cast<char>(std::toupper(static_cast<unsigned char>(s.back())));
        double deg = 0.0;
        if (s.size() == 1) {
            deg = first == 'E' ? 0.0 : (first == 'N' ? 90.0 : (first == 'W' ? 180.0 : 270.0));
        } else if ((first == 'N' || first == 'S') && (last == 'E' || last == 'W') && s.size() > 2) {
            const auto off = degrees_number(s.substr(1, s.size() - 2));
            if (!off || *off < 0.0 || *off > 90.0) {
                return Value{};
            }
            if (first == 'N') {
                deg = last == 'E' ? 90.0 - *off : 90.0 + *off;
            } else {
                deg = last == 'E' ? 270.0 + *off : 270.0 - *off;
            }
        } else {
            return Value{};
        }
        return Value::real(normalize(deg * kPi / 180.0));
    }
    const char suffix = static_cast<char>(std::tolower(static_cast<unsigned char>(s.back())));
    if (suffix == 'g') {
        const auto g = plain_number(s.substr(0, s.size() - 1), false);
        return g ? Value::real(*g * kPi / 200.0) : Value{};
    }
    if (suffix == 'r') {
        const auto r = plain_number(s.substr(0, s.size() - 1), true);
        return r ? Value::real(*r) : Value{};
    }
    if (mode == 2) {
        const auto g = plain_number(s, false);
        return g ? Value::real(*g * kPi / 200.0) : Value{};
    }
    if (mode == 3) {
        const auto r = plain_number(s, true);
        return r ? Value::real(*r) : Value{};
    }
    const auto deg = degrees_number(s);
    return deg ? Value::real(*deg * kPi / 180.0) : Value{};
}

} // namespace

UnitSettings read_unit_settings(Interpreter& I) {
    UnitSettings u;
    u.lunits = int_var(I, "LUNITS", 2);
    u.luprec = int_var(I, "LUPREC", 4);
    u.aunits = int_var(I, "AUNITS", 0);
    u.auprec = int_var(I, "AUPREC", 0);
    u.dimzin = int_var(I, "DIMZIN", 0);
    u.unitmode = int_var(I, "UNITMODE", 0);
    return u;
}

void register_units(Interpreter& I) {
    I.def("rtos", fn_rtos, 1, 3);
    I.def("angtos", fn_angtos, 1, 3);
    I.def("distof", fn_distof, 1, 2);
    I.def("angtof", fn_angtof, 1, 2);
}

} // namespace musacad::lisp::detail
