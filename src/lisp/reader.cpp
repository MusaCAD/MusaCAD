// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/lisp/reader.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <limits>

#include "musacad/core/text/parse_double.hpp"

namespace musacad::lisp {

namespace {

constexpr int kMaxDepth = 1000;

bool is_blank(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v' || c == '\0'; }

bool ends_token(char c) { return is_blank(c) || c == '(' || c == ')' || c == '\'' || c == '"' || c == ';'; }

bool is_digit(char c) { return c >= '0' && c <= '9'; }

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

int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

} // namespace

namespace {

/// Walks `text`, calling `on_paren(+1 or -1, index)` for each parenthesis outside strings and
/// comments; stops when it returns false. False at the end when the text ends inside a string.
template <class F>
bool scan_parens(std::string_view text, F&& on_paren) {
    std::size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (c == '"') {
            ++i;
            while (i < text.size() && text[i] != '"') {
                i += text[i] == '\\' ? 2 : 1;
            }
            if (i >= text.size()) {
                return false;
            }
        } else if (c == ';') {
            if (i + 1 < text.size() && text[i + 1] == '|') {
                const auto end = text.find("|;", i + 2);
                i = end == std::string_view::npos ? text.size() : end + 1;
            } else {
                while (i < text.size() && text[i] != '\n') {
                    ++i;
                }
            }
        } else if (c == '(' || c == ')') {
            if (!on_paren(c == '(' ? 1 : -1, i)) {
                return true;
            }
        }
        ++i;
    }
    return true;
}

} // namespace

int open_lists(std::string_view text) {
    int depth = 0;
    const bool closed = scan_parens(text, [&](int d, std::size_t) {
        depth = std::max(0, depth + d); // a stray ")" is the reader's to report
        return true;
    });
    return closed ? depth : -1;
}

std::size_t list_extent(std::string_view text) {
    int depth = 0;
    std::size_t end = std::string_view::npos;
    scan_parens(text, [&](int d, std::size_t at) {
        depth += d;
        if (depth <= 0) {
            end = at + 1;
            return false;
        }
        return true;
    });
    return end;
}

bool parse_lisp_number(std::string_view t, Value& out) {
    std::size_t i = 0;
    const std::size_t n = t.size();
    if (i < n && (t[i] == '+' || t[i] == '-')) {
        ++i;
    }
    std::size_t int_digits = 0;
    while (i < n && is_digit(t[i])) {
        ++i;
        ++int_digits;
    }
    bool real = false;
    std::size_t frac_digits = 0;
    if (i < n && t[i] == '.') {
        real = true;
        ++i;
        while (i < n && is_digit(t[i])) {
            ++i;
            ++frac_digits;
        }
    }
    if (int_digits + frac_digits == 0) {
        return false;
    }
    if (i < n && (t[i] == 'e' || t[i] == 'E')) {
        real = true;
        ++i;
        if (i < n && (t[i] == '+' || t[i] == '-')) {
            ++i;
        }
        std::size_t exp_digits = 0;
        while (i < n && is_digit(t[i])) {
            ++i;
            ++exp_digits;
        }
        if (exp_digits == 0) {
            return false;
        }
    }
    if (i != n) {
        return false;
    }
    if (!real) {
        // An integer: 32 bits, otherwise a real.
        bool neg = false;
        std::size_t k = 0;
        if (t[0] == '+' || t[0] == '-') {
            neg = t[0] == '-';
            k = 1;
        }
        std::int64_t acc = 0;
        bool fits = true;
        for (; k < n; ++k) {
            acc = acc * 10 + (t[k] - '0');
            if (acc > std::int64_t{2147483648LL}) {
                fits = false;
                break;
            }
        }
        if (fits) {
            const std::int64_t v = neg ? -acc : acc;
            if (v >= std::numeric_limits<std::int32_t>::min() && v <= std::numeric_limits<std::int32_t>::max()) {
                out = Value::integer(static_cast<std::int32_t>(v));
                return true;
            }
        }
    }
    double d = 0.0;
    std::string_view body = t;
    if (!body.empty() && body[0] == '+') {
        body.remove_prefix(1); // from_chars does not take a plus sign
    }
    // "5." and ".5" are reals; from_chars wants digits on the side it reads first.
    std::string fixed;
    if (body.find('.') != std::string_view::npos) {
        fixed.reserve(body.size() + 2);
        for (std::size_t k = 0; k < body.size(); ++k) {
            const char c = body[k];
            const bool sign_before = k == 1 && (body[0] == '-');
            if (c == '.' && (k == 0 || sign_before)) {
                fixed += '0';
            }
            fixed += c;
            if (c == '.' && (k + 1 == body.size() || !is_digit(body[k + 1]))) {
                fixed += '0';
            }
        }
        body = fixed;
    }
    if (!core::parse_double_all(body, d)) {
        return false;
    }
    out = Value::real(d);
    return true;
}

bool Reader::skip_blanks() {
    for (;;) {
        while (pos_ < text_.size() && is_blank(text_[pos_])) {
            ++pos_;
        }
        if (pos_ >= text_.size()) {
            return true;
        }
        if (text_[pos_] != ';') {
            return true;
        }
        if (pos_ + 1 < text_.size() && text_[pos_ + 1] == '|') {
            // ;| ... |; : ends at the first |; (an unfinished one runs to the end of the text)
            const auto end = text_.find("|;", pos_ + 2);
            pos_ = end == std::string_view::npos ? text_.size() : end + 2;
        } else {
            while (pos_ < text_.size() && text_[pos_] != '\n') {
                ++pos_;
            }
        }
    }
}

Reader::Item Reader::fail(const char* message) {
    error_ = message;
    return Item::Error;
}

Reader::Item Reader::read_string(Value& out) {
    // text_[pos_] is the opening quote.
    ++pos_;
    std::string s;
    while (pos_ < text_.size()) {
        const char c = text_[pos_++];
        if (c == '"') {
            out = Value::string(std::move(s));
            return Item::Form;
        }
        if (c != '\\') {
            s += c;
            continue;
        }
        if (pos_ >= text_.size()) {
            break;
        }
        const char e = text_[pos_++];
        switch (e) {
        case 'n':
            s += '\n';
            break;
        case 'r':
            s += '\r';
            break;
        case 't':
            s += '\t';
            break;
        case 'e':
            s += '\x1b';
            break;
        case '0':
        case '1':
        case '2':
        case '3':
        case '4':
        case '5':
        case '6':
        case '7': {
            // \nnn: up to three octal digits
            unsigned v = static_cast<unsigned>(e - '0');
            for (int k = 0; k < 2 && pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '7'; ++k) {
                v = v * 8 + static_cast<unsigned>(text_[pos_++] - '0');
            }
            if (v > 255) {
                v &= 255;
            }
            s += static_cast<char>(v);
            break;
        }
        case 'U':
        case 'u':
            // \U+XXXX
            if (pos_ < text_.size() && text_[pos_] == '+') {
                std::uint32_t cp = 0;
                std::size_t k = pos_ + 1;
                int digits = 0;
                while (k < text_.size() && digits < 4 && hex_value(text_[k]) >= 0) {
                    cp = cp * 16 + static_cast<std::uint32_t>(hex_value(text_[k]));
                    ++k;
                    ++digits;
                }
                if (digits == 4) {
                    append_utf8(s, cp);
                    pos_ = k;
                    break;
                }
            }
            s += e;
            break;
        default:
            s += e; // \\ \" and any other: the character itself
        }
    }
    return fail("malformed string on input");
}

Reader::Item Reader::read_list(Value& out, int depth) {
    // text_[pos_] is just after the "(".
    if (depth > kMaxDepth) {
        return fail("malformed list on input");
    }
    ListBuilder items;
    for (;;) {
        Value v;
        const Item it = read_item(v, depth + 1);
        switch (it) {
        case Item::Form:
            items.push(std::move(v));
            break;
        case Item::Close:
            out = items.take();
            return Item::Form;
        case Item::Dot: {
            if (items.empty()) {
                return fail("misplaced dot on input");
            }
            Value tail;
            const Item t = read_item(tail, depth + 1);
            if (t == Item::Error) {
                return t;
            }
            if (t != Item::Form) {
                return t == Item::Eof ? fail("malformed list on input") : fail("misplaced dot on input");
            }
            Value close;
            const Item c = read_item(close, depth + 1);
            if (c == Item::Error) {
                return c;
            }
            if (c != Item::Close) {
                return c == Item::Eof ? fail("malformed list on input") : fail("misplaced dot on input");
            }
            out = items.take_with_tail(std::move(tail));
            return Item::Form;
        }
        case Item::Eof:
            return fail("malformed list on input");
        case Item::Error:
            return it;
        }
    }
}

Reader::Item Reader::read_item(Value& out, int depth) {
    skip_blanks();
    if (pos_ >= text_.size()) {
        return Item::Eof;
    }
    const char c = text_[pos_];
    if (c == '(') {
        ++pos_;
        return read_list(out, depth);
    }
    if (c == ')') {
        ++pos_;
        return Item::Close;
    }
    if (c == '\'') {
        ++pos_;
        Value quoted;
        const Item it = read_item(quoted, depth + 1);
        if (it == Item::Error) {
            return it;
        }
        if (it != Item::Form) {
            return it == Item::Eof ? fail("malformed list on input") : fail("misplaced dot on input");
        }
        out = Value::cons(Value::symbol(symbols_.intern("QUOTE")), Value::cons(std::move(quoted), Value{}));
        return Item::Form;
    }
    if (c == '"') {
        return read_string(out);
    }
    const std::size_t start = pos_;
    while (pos_ < text_.size() && !ends_token(text_[pos_])) {
        ++pos_;
    }
    const std::string_view token = text_.substr(start, pos_ - start);
    if (token == ".") {
        return Item::Dot;
    }
    if (parse_lisp_number(token, out)) {
        return Item::Form;
    }
    std::string up(token);
    for (char& ch : up) {
        if (ch >= 'a' && ch <= 'z') {
            ch = static_cast<char>(ch - 'a' + 'A');
        }
    }
    if (up == "NIL") {
        out = Value{};
    } else {
        out = Value::symbol(symbols_.intern(up));
    }
    return Item::Form;
}

ReadStatus Reader::next(Value& out) {
    if (!error_.empty()) {
        return ReadStatus::Error;
    }
    switch (read_item(out, 0)) {
    case Item::Form:
        return ReadStatus::Ok;
    case Item::Eof:
        return ReadStatus::Eof;
    case Item::Close:
        error_ = "extra right paren on input";
        return ReadStatus::Error;
    case Item::Dot:
        error_ = "misplaced dot on input";
        return ReadStatus::Error;
    case Item::Error:
        return ReadStatus::Error;
    }
    return ReadStatus::Error;
}

} // namespace musacad::lisp
