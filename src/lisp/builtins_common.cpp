// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include <cstring>

#include "builtins.hpp"
#include "musacad/lisp/printer.hpp"

namespace musacad::lisp::detail {

void bad_type(const char* predicate, const Value& v) {
    // The numeric checks write "numberp: nil", the others "stringp nil". This is how AutoCAD's
    // messages read as far as I know them (from its documentation and users' reports); the
    // words of the check are the same either way.
    const bool colon = std::strcmp(predicate, "numberp") == 0 || std::strcmp(predicate, "fixnump") == 0 ||
                       std::strcmp(predicate, "2D/3D point") == 0;
    throw LispError(std::string("bad argument type: ") + predicate + (colon ? ": " : " ") + print_value(v, true));
}

void bad_value(const Value& v) { throw LispError("bad argument value: " + print_value(v, true)); }

std::int32_t int_arg(const Value& v) {
    if (!v.is_int()) {
        bad_type("fixnump", v);
    }
    return v.as_int();
}

double num_arg(const Value& v) {
    if (!v.is_number()) {
        bad_type("numberp", v);
    }
    return v.number();
}

const std::string& str_arg(const Value& v) {
    if (!v.is_string()) {
        bad_type("stringp", v);
    }
    return v.as_string();
}

const Value& list_arg(const Value& v) {
    if (!v.is_list()) {
        bad_type("listp", v);
    }
    return v;
}

Point point_arg(const Value& v) {
    Point p;
    std::size_t n = 0;
    const Value* cell = &v;
    double c[3] = {0, 0, 0};
    while (cell->is_cons() && n < 3) {
        if (!cell->car().is_number()) {
            bad_type("2D/3D point", v);
        }
        c[n++] = cell->car().number();
        cell = &cell->cdr();
    }
    if ((n != 2 && n != 3) || !cell->is_nil()) {
        bad_type("2D/3D point", v);
    }
    p.x = c[0];
    p.y = c[1];
    p.z = c[2];
    p.three_d = n == 3;
    return p;
}

Value make_point(const Point& p) {
    if (p.three_d) {
        return make_list({Value::real(p.x), Value::real(p.y), Value::real(p.z)});
    }
    return make_list({Value::real(p.x), Value::real(p.y)});
}

// ---- UTF-8 ----

bool is_ascii(std::string_view s) noexcept {
    for (const char c : s) {
        if (static_cast<unsigned char>(c) >= 0x80) {
            return false;
        }
    }
    return true;
}

namespace {

/// The length of the valid sequence at `pos`, or 1 for a byte that is not one.
std::size_t sequence_length(std::string_view s, std::size_t pos) noexcept {
    const auto b = static_cast<unsigned char>(s[pos]);
    std::size_t len = 1;
    if (b >= 0xC2 && b <= 0xDF) {
        len = 2;
    } else if (b >= 0xE0 && b <= 0xEF) {
        len = 3;
    } else if (b >= 0xF0 && b <= 0xF4) {
        len = 4;
    } else {
        return 1;
    }
    if (pos + len > s.size()) {
        return 1;
    }
    for (std::size_t k = 1; k < len; ++k) {
        if ((static_cast<unsigned char>(s[pos + k]) & 0xC0) != 0x80) {
            return 1;
        }
    }
    return len;
}

} // namespace

std::size_t char_count(std::string_view s) noexcept {
    std::size_t n = 0;
    for (std::size_t i = 0; i < s.size(); i += sequence_length(s, i)) {
        ++n;
    }
    return n;
}

std::size_t byte_offset(std::string_view s, std::size_t index) noexcept {
    std::size_t i = 0;
    while (index > 0 && i < s.size()) {
        i += sequence_length(s, i);
        --index;
    }
    return i;
}

std::size_t char_index(std::string_view s, std::size_t offset) noexcept {
    std::size_t n = 0;
    for (std::size_t i = 0; i < s.size() && i < offset; i += sequence_length(s, i)) {
        ++n;
    }
    return n;
}

void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

std::uint32_t next_code_point(std::string_view s, std::size_t& pos) noexcept {
    const std::size_t len = sequence_length(s, pos);
    const auto b0 = static_cast<std::uint32_t>(static_cast<unsigned char>(s[pos]));
    std::uint32_t cp = b0;
    if (len == 2) {
        cp = ((b0 & 0x1F) << 6) | (static_cast<unsigned char>(s[pos + 1]) & 0x3Fu);
    } else if (len == 3) {
        cp = ((b0 & 0x0F) << 12) | ((static_cast<unsigned char>(s[pos + 1]) & 0x3Fu) << 6) |
             (static_cast<unsigned char>(s[pos + 2]) & 0x3Fu);
    } else if (len == 4) {
        cp = ((b0 & 0x07) << 18) | ((static_cast<unsigned char>(s[pos + 1]) & 0x3Fu) << 12) |
             ((static_cast<unsigned char>(s[pos + 2]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[pos + 3]) & 0x3Fu);
    }
    pos += len;
    return cp;
}

} // namespace musacad::lisp::detail
