// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// String functions. Reference: Autodesk "AutoLISP Reference" (String-Handling Functions).
// A string is UTF-8 text; strlen, substr and the searches count characters, not bytes.

#include <algorithm>
#include <cctype>
#include <limits>

#include "builtins.hpp"
#include "musacad/core/text/parse_double.hpp"
#include "musacad/lisp/printer.hpp"
#include "musacad/lisp/reader.hpp"

namespace musacad::lisp::detail {

namespace {

Value fn_strcat(Interpreter&, Args a) {
    std::string out;
    for (const Value& v : a) {
        out += str_arg(v);
    }
    return Value::string(std::move(out));
}

Value fn_strlen(Interpreter&, Args a) {
    std::size_t n = 0;
    for (const Value& v : a) {
        n += char_count(str_arg(v));
    }
    return Value::integer(static_cast<std::int32_t>(n));
}

// (substr string start [length]): start counts from 1. A start past the end gives "".
Value fn_substr(Interpreter&, Args a) {
    const std::string& s = str_arg(a[0]);
    const std::int32_t start = int_arg(a[1]);
    if (start < 1) {
        bad_value(a[1]);
    }
    std::int32_t len = std::numeric_limits<std::int32_t>::max();
    if (a.size() > 2 && !a[2].is_nil()) {
        len = int_arg(a[2]);
        if (len < 0) {
            bad_value(a[2]);
        }
    }
    const std::size_t from = byte_offset(s, static_cast<std::size_t>(start - 1));
    if (from >= s.size()) {
        return Value::string("");
    }
    const std::string_view rest = std::string_view(s).substr(from);
    const std::size_t to = byte_offset(rest, static_cast<std::size_t>(len));
    return Value::string(std::string(rest.substr(0, to)));
}

std::uint32_t map_case(std::uint32_t cp, bool lower) {
    if (cp < 0x80) {
        if (lower && cp >= 'A' && cp <= 'Z') {
            return cp + 32;
        }
        if (!lower && cp >= 'a' && cp <= 'z') {
            return cp - 32;
        }
        return cp;
    }
    // Latin-1 letters, and Greek and Cyrillic in their plain blocks
    if (lower) {
        if ((cp >= 0xC0 && cp <= 0xDE && cp != 0xD7) || (cp >= 0x410 && cp <= 0x42F) || (cp >= 0x391 && cp <= 0x3A9)) {
            return cp + 32;
        }
    } else {
        if ((cp >= 0xE0 && cp <= 0xFE && cp != 0xF7) || (cp >= 0x430 && cp <= 0x44F) || (cp >= 0x3B1 && cp <= 0x3C9 && cp != 0x3C2)) {
            return cp - 32;
        }
    }
    return cp;
}

Value fn_strcase(Interpreter&, Args a) {
    const std::string& s = str_arg(a[0]);
    const bool lower = a.size() > 1 && !a[1].is_nil();
    std::string out;
    out.reserve(s.size());
    if (is_ascii(s)) {
        for (const char c : s) {
            append_utf8(out, map_case(static_cast<unsigned char>(c), lower));
        }
    } else {
        for (std::size_t pos = 0; pos < s.size();) {
            const std::size_t at = pos;
            const std::uint32_t cp = next_code_point(s, pos);
            if (cp >= 0x80 && cp <= 0xFF && pos - at == 1) {
                out += s[at]; // a stray byte: keep it as it was
            } else {
                append_utf8(out, map_case(cp, lower));
            }
        }
    }
    return Value::string(std::move(out));
}

Value fn_vl_string_search(Interpreter&, Args a) {
    const std::string& pat = str_arg(a[0]);
    const std::string& s = str_arg(a[1]);
    std::size_t from = 0;
    if (a.size() > 2 && !a[2].is_nil()) {
        const std::int32_t start = int_arg(a[2]);
        if (start < 0) {
            bad_value(a[2]);
        }
        from = byte_offset(s, static_cast<std::size_t>(start));
    }
    const auto at = s.find(pat, from);
    if (at == std::string::npos) {
        return Value{};
    }
    return Value::integer(static_cast<std::int32_t>(char_index(s, at)));
}

Value fn_vl_string_subst(Interpreter&, Args a) {
    const std::string& repl = str_arg(a[0]);
    const std::string& pat = str_arg(a[1]);
    const std::string& s = str_arg(a[2]);
    std::size_t from = 0;
    if (a.size() > 3 && !a[3].is_nil()) {
        const std::int32_t start = int_arg(a[3]);
        if (start < 0) {
            bad_value(a[3]);
        }
        from = byte_offset(s, static_cast<std::size_t>(start));
    }
    const auto at = s.find(pat, from);
    if (at == std::string::npos) {
        return a[2];
    }
    std::string out = s;
    out.replace(at, pat.size(), repl);
    return Value::string(std::move(out));
}

struct Chars {
    std::vector<std::size_t> starts; // byte offset of each character, and the size at the end
    explicit Chars(const std::string& s) {
        for (std::size_t pos = 0; pos < s.size();) {
            starts.push_back(pos);
            static_cast<void>(next_code_point(s, pos));
        }
        starts.push_back(s.size());
    }
};

Value trim(Args a, bool left, bool right) {
    const std::string& bag = str_arg(a[0]);
    const std::string& s = str_arg(a[1]);
    std::vector<std::uint32_t> members;
    for (std::size_t pos = 0; pos < bag.size();) {
        members.push_back(next_code_point(bag, pos));
    }
    const auto in_bag = [&](std::size_t at) {
        std::size_t pos = at;
        const std::uint32_t cp = next_code_point(s, pos);
        return std::find(members.begin(), members.end(), cp) != members.end();
    };
    const Chars chars(s);
    std::size_t lo = 0;
    std::size_t hi = chars.starts.size() - 1; // the number of characters
    while (left && lo < hi && in_bag(chars.starts[lo])) {
        ++lo;
    }
    while (right && hi > lo && in_bag(chars.starts[hi - 1])) {
        --hi;
    }
    return Value::string(s.substr(chars.starts[lo], chars.starts[hi] - chars.starts[lo]));
}

Value fn_vl_string_trim(Interpreter&, Args a) { return trim(a, true, true); }
Value fn_vl_string_left_trim(Interpreter&, Args a) { return trim(a, true, false); }
Value fn_vl_string_right_trim(Interpreter&, Args a) { return trim(a, false, true); }

Value fn_itoa(Interpreter&, Args a) { return Value::string(std::to_string(int_arg(a[0]))); }

std::size_t skip_space(const std::string& s) {
    std::size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) {
        ++i;
    }
    return i;
}

// The leading integer, as C's atoi reads it: blanks, a sign, digits, and the rest ignored.
Value fn_atoi(Interpreter&, Args a) {
    const std::string& s = str_arg(a[0]);
    std::size_t i = skip_space(s);
    bool neg = false;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
        neg = s[i] == '-';
        ++i;
    }
    std::int64_t acc = 0;
    for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i) {
        acc = (acc * 10 + (s[i] - '0')) & 0xFFFFFFFFFFLL;
    }
    return Value::integer(wrap32(neg ? -acc : acc));
}

// The leading real: "1.5abc" is 1.5, "abc" is 0.0.
Value fn_atof(Interpreter&, Args a) {
    const std::string& s = str_arg(a[0]);
    std::size_t i = skip_space(s);
    bool neg = false;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
        neg = s[i] == '-';
        ++i;
    }
    if (i >= s.size() || !((s[i] >= '0' && s[i] <= '9') || s[i] == '.')) {
        return Value::real(0.0);
    }
    double d = 0.0;
    const auto r = core::parse_double(s.data() + i, s.data() + s.size(), d);
    if (!r.ok) {
        return Value::real(0.0);
    }
    return Value::real(neg ? -d : d);
}

Value fn_chr(Interpreter&, Args a) {
    const std::int32_t n = int_arg(a[0]);
    if (n < 0 || n > 0x10FFFF) {
        bad_value(a[0]);
    }
    std::string out;
    if (n != 0) {
        append_utf8(out, static_cast<std::uint32_t>(n));
    }
    return Value::string(std::move(out));
}

Value fn_ascii(Interpreter&, Args a) {
    const std::string& s = str_arg(a[0]);
    if (s.empty()) {
        return Value::integer(0);
    }
    std::size_t pos = 0;
    return Value::integer(static_cast<std::int32_t>(next_code_point(s, pos)));
}

Value fn_vl_princ_to_string(Interpreter&, Args a) { return Value::string(print_value(a[0], false)); }
Value fn_vl_prin1_to_string(Interpreter&, Args a) { return Value::string(print_value(a[0], true)); }

// (read string): the first form in the string; nil for blank text.
Value fn_read(Interpreter& I, Args a) {
    Reader r(str_arg(a[0]), I.symbols());
    Value out;
    switch (r.next(out)) {
    case ReadStatus::Ok:
        return out;
    case ReadStatus::Eof:
        return Value{};
    case ReadStatus::Error:
        break;
    }
    throw LispError(r.error());
}

Value fn_vl_string_to_list(Interpreter&, Args a) {
    const std::string& s = str_arg(a[0]);
    ListBuilder b;
    for (std::size_t pos = 0; pos < s.size();) {
        b.push(Value::integer(static_cast<std::int32_t>(next_code_point(s, pos))));
    }
    return b.take();
}

Value fn_vl_list_to_string(Interpreter&, Args a) {
    list_arg(a[0]);
    std::string out;
    for (const Value* p = &a[0]; p->is_cons(); p = &p->cdr()) {
        const std::int32_t n = int_arg(p->car());
        if (n < 0 || n > 0x10FFFF) {
            bad_value(p->car());
        }
        append_utf8(out, static_cast<std::uint32_t>(n));
    }
    return Value::string(std::move(out));
}

// (vl-string-position char-code string [start [from-end]])
Value fn_vl_string_position(Interpreter&, Args a) {
    const std::int32_t code = int_arg(a[0]);
    const std::string& s = str_arg(a[1]);
    std::size_t start = 0;
    if (a.size() > 2 && !a[2].is_nil()) {
        const std::int32_t st = int_arg(a[2]);
        if (st < 0) {
            bad_value(a[2]);
        }
        start = static_cast<std::size_t>(st);
    }
    const bool from_end = a.size() > 3 && !a[3].is_nil();
    std::int32_t found = -1;
    std::int32_t index = 0;
    for (std::size_t pos = 0; pos < s.size(); ++index) {
        const std::uint32_t cp = next_code_point(s, pos);
        if (static_cast<std::size_t>(index) >= start && static_cast<std::int32_t>(cp) == code) {
            found = index;
            if (!from_end) {
                break;
            }
        }
    }
    return found < 0 ? Value{} : Value::integer(found);
}

Value fn_vl_string_elt(Interpreter&, Args a) {
    const std::string& s = str_arg(a[0]);
    const std::int32_t index = int_arg(a[1]);
    if (index < 0 || static_cast<std::size_t>(index) >= char_count(s)) {
        bad_value(a[1]);
    }
    std::size_t pos = byte_offset(s, static_cast<std::size_t>(index));
    return Value::integer(static_cast<std::int32_t>(next_code_point(s, pos)));
}

// ---- wcmatch ----

bool is_alpha_cp(std::uint32_t cp) { return cp >= 0x80 || std::isalpha(static_cast<int>(cp)) != 0; }
bool is_digit_cp(std::uint32_t cp) { return cp >= '0' && cp <= '9'; }

// Matches the pattern element at p[pi] against the character at s[si]. On success `si` and `pi`
// are moved past what matched.
bool match_element(const std::string& s, std::size_t& si, const std::string& p, std::size_t& pi) {
    std::size_t spos = si;
    const std::uint32_t sc = next_code_point(s, spos);
    const char c = p[pi];
    switch (c) {
    case '?':
        si = spos;
        ++pi;
        return true;
    case '#':
        if (!is_digit_cp(sc)) {
            return false;
        }
        si = spos;
        ++pi;
        return true;
    case '@':
        if (!is_alpha_cp(sc)) {
            return false;
        }
        si = spos;
        ++pi;
        return true;
    case '.':
        if (sc < 0x80 && std::isalnum(static_cast<int>(sc)) != 0) {
            return false;
        }
        if (sc >= 0x80) {
            return false;
        }
        si = spos;
        ++pi;
        return true;
    case '[': {
        const auto close = p.find(']', pi + 1);
        if (close != std::string::npos) {
            std::size_t k = pi + 1;
            bool negate = false;
            if (k < close && p[k] == '~') {
                negate = true;
                ++k;
            }
            bool hit = false;
            while (k < close) {
                const std::uint32_t lo = next_code_point(p, k);
                std::uint32_t hi = lo;
                if (k + 1 < close && p[k] == '-') {
                    ++k;
                    hi = next_code_point(p, k);
                }
                if (sc >= lo && sc <= hi) {
                    hit = true;
                }
            }
            if (hit == negate) {
                return false;
            }
            si = spos;
            pi = close + 1;
            return true;
        }
        break; // no closing bracket: a plain [
    }
    case '`':
        if (pi + 1 < p.size()) {
            ++pi;
        }
        break;
    default:
        break;
    }
    // a literal character
    std::size_t ppos = pi;
    const std::uint32_t pc = next_code_point(p, ppos);
    if (pc != sc) {
        return false;
    }
    si = spos;
    pi = ppos;
    return true;
}

bool match_pattern(const std::string& s, const std::string& p) {
    std::size_t si = 0;
    std::size_t pi = 0;
    std::size_t star_pi = std::string::npos;
    std::size_t star_si = 0;
    while (si < s.size()) {
        if (pi < p.size() && p[pi] == '*') {
            star_pi = pi++;
            star_si = si;
            continue;
        }
        if (pi < p.size()) {
            std::size_t s2 = si;
            std::size_t p2 = pi;
            if (match_element(s, s2, p, p2)) {
                si = s2;
                pi = p2;
                continue;
            }
        }
        if (star_pi == std::string::npos) {
            return false;
        }
        pi = star_pi + 1;
        std::size_t next = star_si;
        static_cast<void>(next_code_point(s, next));
        star_si = next;
        si = star_si;
    }
    while (pi < p.size() && p[pi] == '*') {
        ++pi;
    }
    return pi == p.size();
}

// (wcmatch string pattern): the pattern is case sensitive; a comma separates alternatives and a
// "~" in front of one means "anything but".
Value fn_wcmatch(Interpreter& I, Args a) {
    const std::string& s = str_arg(a[0]);
    const std::string& all = str_arg(a[1]);
    std::vector<std::string> patterns(1);
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i] == '`' && i + 1 < all.size()) {
            patterns.back() += all[i];
            patterns.back() += all[++i];
        } else if (all[i] == ',') {
            patterns.emplace_back();
        } else {
            patterns.back() += all[i];
        }
    }
    for (const std::string& pat : patterns) {
        if (!pat.empty() && pat[0] == '~') {
            if (!match_pattern(s, pat.substr(1))) {
                return I.truth(true);
            }
        } else if (match_pattern(s, pat)) {
            return I.truth(true);
        }
    }
    return Value{};
}

} // namespace

void register_strings(Interpreter& I) {
    I.def("strcat", fn_strcat, 0, -1);
    I.def("strlen", fn_strlen, 0, -1);
    I.def("substr", fn_substr, 2, 3);
    I.def("strcase", fn_strcase, 1, 2);
    I.def("vl-string-search", fn_vl_string_search, 2, 3);
    I.def("vl-string-subst", fn_vl_string_subst, 3, 4);
    I.def("vl-string-trim", fn_vl_string_trim, 2, 2);
    I.def("vl-string-left-trim", fn_vl_string_left_trim, 2, 2);
    I.def("vl-string-right-trim", fn_vl_string_right_trim, 2, 2);
    I.def("vl-string-position", fn_vl_string_position, 2, 4);
    I.def("vl-string-elt", fn_vl_string_elt, 2, 2);
    I.def("itoa", fn_itoa, 1, 1);
    I.def("atoi", fn_atoi, 1, 1);
    I.def("atof", fn_atof, 1, 1);
    I.def("chr", fn_chr, 1, 1);
    I.def("ascii", fn_ascii, 1, 1);
    I.def("vl-princ-to-string", fn_vl_princ_to_string, 1, 1);
    I.def("vl-prin1-to-string", fn_vl_prin1_to_string, 1, 1);
    I.def("read", fn_read, 1, 1);
    I.def("vl-string->list", fn_vl_string_to_list, 1, 1);
    I.def("vl-list->string", fn_vl_list_to_string, 1, 1);
    I.def("wcmatch", fn_wcmatch, 2, 2);
}

} // namespace musacad::lisp::detail
