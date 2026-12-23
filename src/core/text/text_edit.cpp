// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/text/text_edit.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "musacad/core/text/mtext.hpp"
#include "musacad/core/text/text_codes.hpp"

namespace musacad::core::text {
namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }
char upper(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - ('a' - 'A')) : c; }
bool alpha(char c) { return (lower(c) >= 'a' && lower(c) <= 'z') || static_cast<unsigned char>(c) >= 0x80; }
bool word(char c) { return alpha(c) || (c >= '0' && c <= '9') || c == '_' || c == '\1'; }
bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

struct Unit {
    std::size_t begin;
    std::size_t end;
    std::size_t visible_begin;
    std::size_t visible_end;
    bool editable;
    bool stack;
};

struct Projection {
    std::string visible;
    std::vector<Unit> units;
};

std::size_t field_end(std::string_view raw, std::size_t at) {
    std::size_t depth = 1;
    at += 2;
    while (at < raw.size() && depth > 0) {
        if (raw.substr(at, 2) == "%<") {
            ++depth;
            at += 2;
        } else if (raw.substr(at, 2) == ">%") {
            --depth;
            at += 2;
        } else {
            ++at;
        }
    }
    return at;
}

bool formatted_text(std::string_view raw) {
    if (raw.find("%<") == std::string_view::npos) {
        return has_mtext_codes(raw);
    }
    std::string outside_fields;
    for (std::size_t i = 0; i < raw.size();) {
        if (raw.substr(i, 2) == "%<") {
            i = field_end(raw, i);
            outside_fields += '\1';
        } else {
            outside_fields += raw[i++];
        }
    }
    return has_mtext_codes(outside_fields);
}

// Keep source ranges for visible characters. Formatting between those ranges stays
// in place even when a search crosses a font, colour or decoration boundary.
Projection project(std::string_view raw, EditSyntax syntax) {
    Projection out;
    const bool formatted = syntax == EditSyntax::MText && formatted_text(raw);
    const auto add = [&](std::size_t begin, std::size_t end, std::string_view value,
                         bool editable = true, bool stack = false) {
        const auto at = out.visible.size();
        out.visible += value;
        out.units.push_back({begin, end, at, out.visible.size(), editable, stack});
    };
    bool stack = false;
    bool stack_divided = false;
    for (std::size_t i = 0; i < raw.size();) {
        const std::size_t begin = i;
        // Nested fields remain one protected value, including unknown expressions.
        if (raw.substr(i, 2) == "%<") {
            i = field_end(raw, i);
            add(begin, i, "\1", false);
            continue;
        }
        if (syntax == EditSyntax::Dimension && raw.substr(i, 2) == "<>") {
            i += 2;
            add(begin, i, "\1", false);
            continue;
        }
        if (stack && raw[i] == ';') {
            stack = false;
            ++i;
            continue;
        }
        if (stack && !stack_divided && std::string_view("/#^").find(raw[i]) != std::string_view::npos) {
            stack_divided = true;
            ++i;
            add(begin, i, "/", false, true);
            continue;
        }
        if (raw.substr(i, 2) == "%%" && i + 2 < raw.size()) {
            const char code = lower(raw[i + 2]);
            std::size_t end = i + 3;
            if (code >= '0' && code <= '9') {
                while (end < raw.size() && end < i + 5 && raw[end] >= '0' && raw[end] <= '9') {
                    ++end;
                }
            }
            const auto token = raw.substr(i, end - i);
            const auto value = substitute_text(token);
            if (value != token) {
                i = end;
                if (!value.empty()) {
                    add(begin, i, value, true, stack);
                }
                continue;
            }
        }
        if (raw[i] == '\\' && i + 1 < raw.size() && lower(raw[i + 1]) == 'u') {
            if (i + 6 < raw.size() && raw[i + 2] == '+') {
                const auto token = raw.substr(i, 7);
                const auto value = substitute_text(token);
                if (value != token) {
                    i += 7;
                    add(begin, i, value, true, stack);
                    continue;
                }
            }
            if (!stack) {
                // Malformed Unicode escapes remain literal outside stack arguments.
                ++i;
                add(begin, i, "\\");
                continue;
            }
        }
        if (formatted && !stack && (raw[i] == '{' || raw[i] == '}')) {
            ++i;
            continue;
        }
        if (formatted && !stack && raw[i] == '^' && i + 1 < raw.size() &&
            std::string_view("IJM").find(raw[i + 1]) != std::string_view::npos) {
            const char code = raw[i + 1];
            i += 2;
            if (code != 'M') {
                add(begin, i, code == 'I' ? "\t" : "\n");
            }
            continue;
        }
        if (formatted && raw[i] == '\\' && i + 1 < raw.size()) {
            const char code = raw[i + 1];
            i += 2;
            if (stack) {
                // MTEXT stack arguments quote the next character with a backslash.
                add(begin, i, std::string_view(&raw[i - 1], 1), true, true);
                continue;
            }
            if (std::string_view("LlOoKk").find(code) != std::string_view::npos) {
                continue;
            }
            if (std::string_view("HWTQCcFfAp").find(code) != std::string_view::npos) {
                while (i < raw.size()) {
                    if (raw[i] == ';') {
                        ++i;
                        break;
                    }
                    if (raw[i] == '\\' && i + 1 < raw.size()) {
                        ++i;
                    }
                    ++i;
                }
                continue;
            }
            if (code == 'S') {
                stack = true;
                stack_divided = false;
                continue;
            }
            const char visible = code == '~' ? ' ' :
                                 std::string_view("PNX").find(code) != std::string_view::npos ? '\n' : code;
            add(begin, i, std::string_view(&visible, 1));
            continue;
        }
        ++i;
        // UTF-8 characters stay whole when matching and replacing source ranges.
        while (i < raw.size() && (static_cast<unsigned char>(raw[i]) & 0xC0) == 0x80) {
            ++i;
        }
        add(begin, i, raw.substr(begin, i - begin), true, stack);
    }
    return out;
}

// Unicode escapes are literal characters after MTEXT layout parsing. They also
// prevent replacement text from becoming a field, a stack delimiter or a format code.
std::string literal(std::string_view value, EditSyntax syntax, bool stack) {
    std::string out;
    for (char c : value) {
        if (c == '%' || c == '\\' || c == '\x1E' || c == '\x1F' ||
            (syntax == EditSyntax::MText && std::string_view("{}^").find(c) != std::string_view::npos) ||
            (syntax == EditSyntax::Dimension && c == '<') ||
            (stack && std::string_view(";/#").find(c) != std::string_view::npos)) {
            const auto n = static_cast<unsigned char>(c);
            constexpr std::string_view hex = "0123456789ABCDEF";
            out += "\\U+00";
            out += hex[n / 16];
            out += hex[n % 16];
        } else {
            out += c;
        }
    }
    return out;
}

void store_edit(std::string& raw, std::string out, EditSyntax syntax) {
    if (syntax == EditSyntax::MText && formatted_text(raw) && !formatted_text(out)) {
        // A detector match inside an escaped literal may disappear when its visible
        // letters change. Keep the formatted layout path and its remaining groups.
        out = "{\\H1x;" + out + "}";
    }
    // A literal path such as C:\Projects; must not become a paragraph setting
    // after lowercasing P, or after FIND joins previously separated characters.
    if (syntax == EditSyntax::MText && !formatted_text(raw) && formatted_text(out)) {
        const auto p = project(out, EditSyntax::Plain);
        std::string escaped;
        std::size_t copied = 0;
        for (const auto& unit : p.units) {
            if (unit.editable && unit.end == unit.begin + 1 && out[unit.begin] == '\\') {
                escaped.append(out, copied, unit.begin - copied);
                escaped += "\\U+005C";
                copied = unit.end;
            }
        }
        escaped.append(out, copied);
        out = std::move(escaped);
    }
    raw = std::move(out);
}

} // namespace

bool change_case(std::string& raw, EditSyntax syntax, CaseChange mode) {
    const auto p = project(raw, syntax);
    bool sentence_start = true;
    bool word_start = true;
    std::string out;
    std::size_t copied = 0;
    for (const auto& unit : p.units) {
        if (!unit.editable) {
            sentence_start = false;
            word_start = false;
            continue;
        }
        const auto original = p.visible.substr(unit.visible_begin, unit.visible_end - unit.visible_begin);
        std::string value = original;
        for (char& c : value) {
            const char before = c;
            switch (mode) {
            case CaseChange::Lower: c = lower(c); break;
            case CaseChange::Upper: c = upper(c); break;
            case CaseChange::Toggle: c = c == upper(c) ? lower(c) : upper(c); break;
            case CaseChange::Title: c = word_start ? upper(c) : lower(c); break;
            case CaseChange::Sentence: c = sentence_start ? upper(c) : lower(c); break;
            }
            if (alpha(before)) {
                word_start = false;
                sentence_start = false;
            } else if (space(before)) {
                word_start = true;
            }
            if (before == '.' || before == '!' || before == '?' || before == '\n') {
                sentence_start = true;
            }
        }
        if (value != original) {
            out.append(raw, copied, unit.begin - copied);
            out += literal(value, syntax, unit.stack);
            copied = unit.end;
        }
    }
    if (copied == 0) {
        return false;
    }
    out.append(raw, copied);
    store_edit(raw, std::move(out), syntax);
    return true;
}

namespace {
/// `only`: the one match replaced (from 1), 0 for all of them.
std::size_t replace_matches(std::string& raw, EditSyntax syntax, std::string_view find, std::string_view replacement,
                            bool match_case, bool whole_word, bool replace, std::size_t only) {
    if (find.empty()) {
        return 0;
    }
    const auto p = project(raw, syntax);
    std::string hay = p.visible;
    std::string needle(find);
    if (!match_case) {
        std::transform(hay.begin(), hay.end(), hay.begin(), lower);
        std::transform(needle.begin(), needle.end(), needle.begin(), lower);
    }
    std::size_t count = 0;
    std::size_t at = 0;
    std::size_t unit_index = 0;
    std::size_t copied = 0;
    std::string out;
    while ((at = hay.find(needle, at)) != std::string::npos) {
        const auto end = at + needle.size();
        if (whole_word && ((at > 0 && word(hay[at - 1])) || (end < hay.size() && word(hay[end])))) {
            ++at;
            continue;
        }
        while (unit_index < p.units.size() && p.units[unit_index].visible_end <= at) {
            ++unit_index;
        }
        std::size_t last = unit_index;
        bool editable = unit_index < p.units.size() && p.units[unit_index].visible_begin == at;
        while (last < p.units.size() && p.units[last].visible_begin < end) {
            editable = editable && p.units[last].editable;
            ++last;
        }
        editable = editable && last > unit_index && p.units[last - 1].visible_end == end;
        if (!editable) {
            ++at;
            continue;
        }
        ++count;
        if (replace && (only == 0 || only == count)) {
            for (std::size_t k = unit_index; k < last; ++k) {
                const auto& unit = p.units[k];
                out.append(raw, copied, unit.begin - copied);
                if (k == unit_index) {
                    out += literal(replacement, syntax, unit.stack);
                }
                copied = unit.end;
            }
        }
        at = end;
        unit_index = last;
    }
    if (replace && count >= std::max<std::size_t>(only, 1)) {
        out.append(raw, copied);
        store_edit(raw, std::move(out), syntax);
    }
    return count;
}
} // namespace

std::size_t find_replace(std::string& raw, EditSyntax syntax, std::string_view find,
                         std::string_view replacement, bool match_case, bool whole_word, bool replace) {
    return replace_matches(raw, syntax, find, replacement, match_case, whole_word, replace, 0);
}

bool replace_word(std::string& raw, EditSyntax syntax, std::string_view word, std::string_view replacement, int nth) {
    const auto n = static_cast<std::size_t>(std::max(nth, 1));
    return replace_matches(raw, syntax, word, replacement, true, true, true, n) >= n;
}

} // namespace musacad::core::text
