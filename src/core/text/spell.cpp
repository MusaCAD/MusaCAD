// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/text/spell.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "musacad/core/text/mtext.hpp"

namespace musacad::core::text {

namespace {

void encode(char32_t c, std::string& out) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}
std::string utf8(const std::u32string& s) {
    std::string out;
    for (const char32_t c : s) {
        encode(c, out);
    }
    return out;
}
/// The character at `i`, moved past it; a byte that is not UTF-8 stands for itself.
char32_t next(std::string_view s, std::size_t& i) {
    const auto b = static_cast<unsigned char>(s[i]);
    const std::size_t n = b < 0x80 ? 1 : b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC2 ? 2 : 1;
    if (n == 1 || i + n > s.size()) {
        ++i;
        return b;
    }
    char32_t c = b & (n == 2 ? 0x1Fu : n == 3 ? 0x0Fu : 0x07u);
    for (std::size_t k = 1; k < n; ++k) {
        const auto t = static_cast<unsigned char>(s[i + k]);
        if ((t & 0xC0) != 0x80) {
            ++i;
            return b;
        }
        c = (c << 6) | (t & 0x3Fu);
    }
    i += n;
    return c;
}

// The letters with a case: Latin, Greek and Cyrillic.
char32_t lower(char32_t c) {
    if (c < 0x80) {
        return c >= U'A' && c <= U'Z' ? c + 32 : c;
    }
    if ((c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9) || (c >= 0x410 && c <= 0x42F)) {
        return c + 32;
    }
    if (c >= 0x400 && c <= 0x40F) {
        return c + 80;
    }
    if (c == 0x178) {
        return 0xFF;
    }
    if (c == 0x130) {
        return U'i';
    }
    const bool even = (c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177) || (c >= 0x1E00 && c <= 0x1EFF) ||
                      (c >= 0x460 && c <= 0x4BF) || (c >= 0x4D0 && c <= 0x52F) || (c >= 0x218 && c <= 0x21B);
    if (even) {
        return c | 1u;
    }
    const bool odd = (c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E);
    return odd && (c & 1u) != 0 ? c + 1 : c;
}
char32_t upper(char32_t c) {
    if (c < 0x80) {
        return c >= U'a' && c <= U'z' ? c - 32 : c;
    }
    for (const char32_t u : {c - 32, c - 80, c - 1}) {
        if (lower(u) == c && u != c) {
            return u;
        }
    }
    return c == 0xFF ? char32_t{0x178} : c;
}
std::u32string lowered(std::u32string s) {
    std::transform(s.begin(), s.end(), s.begin(), lower);
    return s;
}
std::u32string raised(std::u32string s) {
    std::transform(s.begin(), s.end(), s.begin(), upper);
    return s;
}
std::u32string capital(std::u32string s) {
    if (!s.empty()) {
        s[0] = upper(s[0]);
    }
    return s;
}
bool all_capitals(const std::u32string& s) {
    return s.size() > 1 && s == raised(s) && s != lowered(s);
}

std::vector<std::string_view> fields(std::string_view line) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
        }
        const std::size_t b = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t') {
            ++i;
        }
        if (i > b) {
            out.push_back(line.substr(b, i - b));
        }
    }
    return out;
}

template <class Fn>
void each_line(std::string_view text, Fn&& fn) {
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    while (!text.empty()) {
        const std::size_t nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        fn(line);
    }
}

bool letter(char32_t c) {
    return (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z') || (c >= 0xC0 && c <= 0x24F && c != 0xD7 && c != 0xF7) ||
           (c >= 0x370 && c <= 0x3FF && c != 0x37E && c != 0x387) || (c >= 0x400 && c <= 0x52F) ||
           (c >= 0x1E00 && c <= 0x1FFF);
}

/// The distance between two words in letters put in, taken out, changed or swapped; more
/// than `most` counts as `most` + 1.
int distance(const std::u32string& a, const std::u32string& b, int most) {
    const int n = static_cast<int>(a.size());
    const int m = static_cast<int>(b.size());
    if (std::abs(n - m) > most || m > 60) {
        return most + 1;
    }
    std::array<std::array<int, 64>, 3> row{};
    for (int j = 0; j <= m; ++j) {
        row[1][static_cast<std::size_t>(j)] = j;
    }
    for (int i = 1; i <= n; ++i) {
        auto& cur = row[2];
        cur[0] = i;
        int least = i;
        for (int j = 1; j <= m; ++j) {
            const auto J = static_cast<std::size_t>(j);
            const auto I = static_cast<std::size_t>(i);
            int d = std::min({row[1][J] + 1, cur[J - 1] + 1, row[1][J - 1] + (a[I - 1] == b[J - 1] ? 0 : 1)});
            if (i > 1 && j > 1 && a[I - 1] == b[J - 2] && a[I - 2] == b[J - 1]) {
                d = std::min(d, row[0][J - 2] + 1);
            }
            cur[J] = d;
            least = std::min(least, d);
        }
        if (least > most) {
            return most + 1;
        }
        row[0] = row[1];
        row[1] = row[2];
    }
    return row[1][static_cast<std::size_t>(m)];
}

} // namespace

std::u32string SpellDictionary::decode(std::string_view bytes) const {
    std::u32string out;
    for (std::size_t i = 0; i < bytes.size();) {
        if (latin1_) {
            out += static_cast<char32_t>(static_cast<unsigned char>(bytes[i++]));
        } else {
            out += next(bytes, i);
        }
    }
    return out;
}

SpellDictionary::Flags SpellDictionary::flags_of(std::string_view text) const {
    Flags out;
    if (!aliases_.empty() && !text.empty() && text.find_first_not_of("0123456789") == std::string_view::npos) {
        const auto i = static_cast<std::size_t>(std::strtoul(std::string(text).c_str(), nullptr, 10));
        return i >= 1 && i <= aliases_.size() ? aliases_[i - 1] : out;
    }
    switch (flag_kind_) {
    case FlagKind::Char:
        for (const char c : text) {
            out.push_back(static_cast<unsigned char>(c));
        }
        break;
    case FlagKind::Long:
        for (std::size_t i = 0; i + 1 < text.size(); i += 2) {
            out.push_back((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i])) << 8) |
                          static_cast<unsigned char>(text[i + 1]));
        }
        break;
    case FlagKind::Number:
        for (std::size_t i = 0; i < text.size();) {
            const std::size_t comma = std::min(text.find(',', i), text.size());
            out.push_back(static_cast<std::uint32_t>(std::strtoul(std::string(text.substr(i, comma - i)).c_str(), nullptr, 10)));
            i = comma + 1;
        }
        break;
    case FlagKind::Utf8:
        for (std::size_t i = 0; i < text.size();) {
            out.push_back(static_cast<std::uint32_t>(next(text, i)));
        }
        break;
    }
    return out;
}

bool SpellDictionary::load(std::string_view aff, std::string_view dic) {
    *this = SpellDictionary{};
    // What says how to read the rest comes first, wherever it is in the file.
    each_line(aff, [&](std::string_view line) {
        const auto f = fields(line);
        if (f.size() < 2) {
            return;
        }
        if (f[0] == "SET") {
            latin1_ = f[1].starts_with("ISO8859-1") || f[1].starts_with("ISO-8859-1");
        } else if (f[0] == "FLAG") {
            flag_kind_ = f[1] == "long" ? FlagKind::Long : f[1] == "num" ? FlagKind::Number : FlagKind::Utf8;
        }
    });
    bool counted = false;
    std::unordered_map<std::string, bool> cross;
    each_line(aff, [&](std::string_view line) {
        const auto f = fields(line);
        if (f.size() < 2) {
            return;
        }
        const auto flag = [&] {
            const Flags one = flags_of(f[1]);
            return one.empty() ? 0u : one.front();
        };
        if (f[0] == "AF") {
            if (counted) {
                // The list is not used to read itself.
                std::vector<Flags> had;
                had.swap(aliases_);
                had.push_back(flags_of(f[1]));
                aliases_.swap(had);
            }
            counted = true;
        } else if (f[0] == "TRY") {
            try_ = decode(f[1]);
        } else if (f[0] == "REP" && f.size() >= 3) {
            auto from = decode(f[1]);
            auto to = decode(f[2]);
            std::replace(to.begin(), to.end(), U'_', U' ');
            replacements_.emplace_back(std::move(from), std::move(to));
        } else if (f[0] == "FORBIDDENWORD") {
            forbidden_ = flag();
        } else if (f[0] == "NEEDAFFIX" || f[0] == "PSEUDOROOT") {
            need_affix_ = flag();
        } else if (f[0] == "ONLYINCOMPOUND") {
            only_compound_ = flag();
        } else if (f[0] == "NOSUGGEST") {
            no_suggest_ = flag();
        } else if (f[0] == "COMPOUNDFLAG" || f[0] == "COMPOUNDBEGIN") {
            compounds_ = true;
        } else if (f[0] == "SFX" || f[0] == "PFX") {
            const std::string key = std::string(f[0]) + std::string(f[1]);
            const auto head = cross.find(key);
            if (head == cross.end()) { // SFX flag Y|N count
                cross[key] = f.size() > 2 && f[2] == "Y";
                return;
            }
            if (f.size() < 4) {
                return;
            }
            Affix a;
            a.flag = flag();
            a.cross = head->second;
            a.strip = f[2] == "0" ? std::u32string() : decode(f[2]);
            std::string_view add = f[3];
            if (const std::size_t slash = add.find('/'); slash != std::string_view::npos) {
                a.more = flags_of(add.substr(slash + 1));
                add = add.substr(0, slash);
            }
            a.append = add == "0" ? std::u32string() : decode(add);
            const std::u32string cond = f.size() > 4 ? decode(f[4]) : std::u32string(U".");
            if (cond != U"." && cond != U"0") {
                for (std::size_t i = 0; i < cond.size(); ++i) {
                    if (cond[i] == U'[') {
                        const std::size_t end = std::min(cond.find(U']', i), cond.size());
                        a.condition.push_back(U"[" + cond.substr(i + 1, end - i - 1));
                        i = end;
                    } else {
                        a.condition.emplace_back(1, cond[i]);
                    }
                }
            }
            const bool suffix = f[0] == "SFX";
            const char32_t at = a.append.empty() ? U'\0' : suffix ? a.append.back() : a.append.front();
            (suffix ? suffixes_ : prefixes_)[at].push_back(std::move(a));
        }
    });

    bool first = true;
    each_line(dic, [&](std::string_view line) {
        if (first) {
            first = false;
            if (line.find_first_not_of("0123456789 \t") == std::string_view::npos) {
                return; // the number of words
            }
        }
        line = line.substr(0, line.find('\t'));
        // word/flags, then morphological data; a slash in a word is \/.
        std::size_t slash = 0;
        while ((slash = line.find('/', slash)) != std::string_view::npos && slash > 0 && line[slash - 1] == '\\') {
            ++slash;
        }
        std::string_view flags;
        if (slash != std::string_view::npos && slash > 0) {
            flags = line.substr(slash + 1);
            flags = flags.substr(0, flags.find(' '));
            line = line.substr(0, slash);
        } else if (const std::size_t data = line.find(" po:"); data != std::string_view::npos) {
            line = line.substr(0, data);
        }
        while (!line.empty() && line.back() == ' ') {
            line.remove_suffix(1);
        }
        if (!line.empty()) {
            words_[decode(line)].push_back(flags_of(flags));
        }
    });
    return !words_.empty();
}

bool SpellDictionary::load_files(const std::string& path) {
    const auto read = [](const std::string& p) {
        std::ifstream f(std::filesystem::path(p), std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        return ss.str();
    };
    return load(read(path + ".aff"), read(path + ".dic"));
}

void SpellDictionary::add(std::string_view word) {
    std::u32string w;
    for (std::size_t i = 0; i < word.size();) {
        w += next(word, i);
    }
    if (!w.empty()) {
        added_.insert(lowered(std::move(w)));
    }
}

bool SpellDictionary::fits(const Affix& a, const std::u32string& stem, bool suffix) {
    const std::size_t n = a.condition.size();
    if (stem.size() < n) {
        return false;
    }
    const std::size_t from = suffix ? stem.size() - n : 0;
    for (std::size_t i = 0; i < n; ++i) {
        const std::u32string& c = a.condition[i];
        const char32_t at = stem[from + i];
        bool ok = false;
        if (c[0] == U'[') {
            const bool not_in = c.size() > 1 && c[1] == U'^';
            ok = (c.find(at, not_in ? 2 : 1) != std::u32string::npos) != not_in;
        } else {
            ok = c[0] == U'.' || c[0] == at;
        }
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool SpellDictionary::stem_with(const std::u32string& stem, std::uint32_t flag, std::uint32_t other) const {
    const auto it = words_.find(stem);
    if (it == words_.end()) {
        return false;
    }
    return std::any_of(it->second.begin(), it->second.end(), [&](const Flags& f) {
        const auto has = [&](std::uint32_t x) { return std::find(f.begin(), f.end(), x) != f.end(); };
        return has(flag) && (other == 0 || has(other)) && !(forbidden_ != 0 && has(forbidden_)) &&
               !(only_compound_ != 0 && has(only_compound_));
    });
}

bool SpellDictionary::form(const std::u32string& word, bool compound_part) const {
    // A word as it is listed.
    if (const auto it = words_.find(word); it != words_.end()) {
        for (const Flags& f : it->second) {
            const auto has = [&](std::uint32_t x) { return x != 0 && std::find(f.begin(), f.end(), x) != f.end(); };
            if (has(forbidden_)) {
                return false;
            }
            if (!has(need_affix_) && (compound_part || !has(only_compound_))) {
                return true;
            }
        }
    }
    const auto lists = [](const auto& map, char32_t at, auto&& fn) {
        for (const char32_t k : {at, char32_t{0}}) {
            if (const auto it = map.find(k); it != map.end()) {
                for (const Affix& a : it->second) {
                    if (fn(a)) {
                        return true;
                    }
                }
            }
        }
        return false;
    };
    const auto listed = [](const Affix& a, std::uint32_t flag) {
        return std::find(a.more.begin(), a.more.end(), flag) != a.more.end();
    };
    const auto without_suffix = [](const Affix& a, const std::u32string& w) {
        return w.substr(0, w.size() - a.append.size()) + a.strip;
    };
    // ... with an ending, or two (the second allowed by the first); or a beginning as well.
    const auto by_suffix = [&](const std::u32string& w, const Affix* prefix) {
        return !w.empty() && lists(suffixes_, w.back(), [&](const Affix& s) {
            if (!w.ends_with(s.append) || w.size() <= s.append.size() || (prefix != nullptr && !(s.cross && prefix->cross))) {
                return false;
            }
            if (only_compound_ != 0 && !compound_part && listed(s, only_compound_)) {
                return false;
            }
            const std::u32string stem = without_suffix(s, w);
            if (!fits(s, stem, true)) {
                return false;
            }
            const std::uint32_t both = prefix != nullptr && !listed(s, prefix->flag) ? prefix->flag : 0;
            if (!(need_affix_ != 0 && listed(s, need_affix_)) && stem_with(stem, s.flag, both)) {
                return true;
            }
            return !stem.empty() && lists(suffixes_, stem.back(), [&](const Affix& inner) {
                if (!listed(inner, s.flag) || !stem.ends_with(inner.append) || stem.size() <= inner.append.size()) {
                    return false;
                }
                const std::u32string root = without_suffix(inner, stem);
                return fits(inner, root, true) && stem_with(root, inner.flag, both);
            });
        });
    };
    if (by_suffix(word, nullptr)) {
        return true;
    }
    return !word.empty() && lists(prefixes_, word.front(), [&](const Affix& p) {
        if (!word.starts_with(p.append) || word.size() <= p.append.size()) {
            return false;
        }
        const std::u32string stem = p.strip + word.substr(p.append.size());
        return fits(p, stem, false) && (stem_with(stem, p.flag, 0) || by_suffix(stem, &p));
    });
}

bool SpellDictionary::compound(const std::u32string& word, int parts) const {
    if (parts == 0) {
        return false;
    }
    for (std::size_t i = 3; i + 4 <= word.size(); ++i) {
        const std::u32string head = word.substr(0, i);
        if (!form(head, true) && !form(capital(head), true)) {
            continue;
        }
        const std::u32string rest = word.substr(i);
        if (form(rest, true) || form(capital(rest), true) || compound(rest, parts - 1)) {
            return true;
        }
    }
    return false;
}

bool SpellDictionary::found(const std::u32string& word) const {
    if (word.empty() || added_.contains(lowered(word)) || form(word, false)) {
        return true;
    }
    const std::u32string low = lowered(word);
    const std::u32string first = capital(low);
    if ((word == first || all_capitals(word)) && form(low, false)) {
        return true;
    }
    if (all_capitals(word) && form(first, false)) {
        return true;
    }
    return compounds_ && word.size() >= 6 && word.size() <= 48 && compound(low, 3);
}

bool SpellDictionary::correct(std::string_view word) const {
    std::u32string w;
    for (std::size_t i = 0; i < word.size();) {
        const char32_t c = next(word, i);
        w += c == 0x2019 ? U'\'' : c; // a typographic apostrophe
    }
    if (found(w)) {
        return true;
    }
    if (w.find(U'-') != std::u32string::npos) { // each part of a hyphenated word
        std::size_t from = 0;
        while (from <= w.size()) {
            const std::size_t to = std::min(w.find(U'-', from), w.size());
            if (!found(w.substr(from, to - from))) {
                return false;
            }
            from = to + 1;
        }
        return true;
    }
    return false;
}

std::vector<std::string> SpellDictionary::suggest(std::string_view word, std::size_t most) const {
    std::u32string w;
    for (std::size_t i = 0; i < word.size();) {
        w += next(word, i);
    }
    const std::u32string low = lowered(w);
    const bool capitals = all_capitals(w);
    const bool first = !capitals && !w.empty() && w[0] != low[0];
    std::vector<std::string> out;
    const auto offer = [&](std::u32string s) {
        if (capitals) {
            s = raised(std::move(s));
        } else if (first) {
            s = capital(std::move(s));
        }
        std::string text = utf8(s);
        if (out.size() < most && text != word && std::find(out.begin(), out.end(), text) == out.end()) {
            out.push_back(std::move(text));
        }
    };
    const auto suggested = [&](const std::u32string& s) {
        for (const std::u32string& x : {s, capital(s)}) {
            if (const auto it = words_.find(x); it != words_.end() && no_suggest_ != 0) {
                for (const Flags& f : it->second) {
                    if (std::find(f.begin(), f.end(), no_suggest_) != f.end()) {
                        return false;
                    }
                }
            }
        }
        return true;
    };
    const auto test = [&](const std::u32string& s) {
        if (s.empty() || !suggested(s)) {
            return;
        }
        if (added_.contains(s) || form(s, false)) {
            offer(s);
        } else if (form(capital(s), false)) {
            offer(capital(s));
        }
    };
    // The mistakes the dictionary knows, then one letter wrong, then two words run together.
    for (const auto& [from, to] : replacements_) {
        if (from.empty()) {
            continue;
        }
        const bool begin = from[0] == U'^';
        const bool end = from.back() == U'$';
        const std::u32string what = from.substr(begin ? 1 : 0, from.size() - (begin ? 1 : 0) - (end ? 1 : 0));
        for (std::size_t at = low.find(what); at != std::u32string::npos && !what.empty(); at = low.find(what, at + 1)) {
            if ((begin && at != 0) || (end && at + what.size() != low.size())) {
                continue;
            }
            test(low.substr(0, at) + to + low.substr(at + what.size()));
        }
    }
    for (std::size_t i = 0; i + 1 < low.size(); ++i) {
        std::u32string s = low;
        std::swap(s[i], s[i + 1]);
        test(s);
    }
    std::u32string letters = lowered(try_);
    if (letters.empty()) {
        letters = U"etaoinsrhldcumfpgwybvkxjqz";
    }
    std::u32string once;
    for (const char32_t c : letters) {
        if (letter(c) && once.find(c) == std::u32string::npos) {
            once += c;
        }
    }
    for (std::size_t i = 0; i < low.size(); ++i) {
        test(low.substr(0, i) + low.substr(i + 1));
    }
    for (std::size_t i = 0; i <= low.size(); ++i) {
        for (const char32_t c : once) {
            test(low.substr(0, i) + c + low.substr(i));
            if (i < low.size() && low[i] != c) {
                std::u32string s = low;
                s[i] = c;
                test(s);
            }
        }
    }
    for (std::size_t i = 2; i + 2 <= low.size(); ++i) {
        if (form(low.substr(0, i), false) && form(low.substr(i), false)) {
            offer(low.substr(0, i) + U" " + low.substr(i));
        }
    }
    // Nothing that near: the words two letters away.
    if (out.size() < 3 && low.size() > 3) {
        std::vector<std::u32string> near;
        for (const auto& [listed, flags] : words_) {
            if (!listed.empty() && lower(listed[0]) == low[0] && distance(low, lowered(listed), 2) <= 2 && suggested(listed)) {
                near.push_back(listed);
            }
        }
        std::sort(near.begin(), near.end()); // the same list every time
        std::stable_sort(near.begin(), near.end(), [&](const auto& a, const auto& b) {
            return distance(low, lowered(a), 2) < distance(low, lowered(b), 2);
        });
        for (const std::u32string& s : near) {
            test(s);
        }
    }
    return out;
}

std::vector<TextWord> spell_words(std::string_view s, bool multiline) {
    const bool codes = multiline && has_mtext_codes(s);
    std::vector<TextWord> out;
    std::size_t begin = std::string_view::npos;
    std::size_t end = 0;
    std::size_t count = 0;
    bool digits = false;
    bool inside = false; ///< a format code after the last letter: a word that goes on past it is not looked up
    const auto close = [&] {
        if (begin != std::string_view::npos && count > 1 && !digits) {
            out.push_back({begin, end - begin});
        }
        begin = std::string_view::npos;
        count = 0;
        digits = false;
        inside = false;
    };
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] == '%' && i + 1 < s.size() && s[i + 1] == '<') { // a field, one in another too
            close();
            int depth = 0;
            while (i < s.size()) {
                if (s.substr(i, 2) == "%<") {
                    ++depth;
                    i += 2;
                } else if (s.substr(i, 2) == ">%") {
                    i += 2;
                    if (--depth == 0) {
                        break;
                    }
                } else {
                    ++i;
                }
            }
            continue;
        }
        if (s.substr(i, 2) == "%%" && i + 2 < s.size()) { // %%c, %%u, %%nnn
            close();
            i += 2;
            const bool number = s[i] >= '0' && s[i] <= '9';
            for (int k = 0; k < (number ? 3 : 1) && i < s.size(); ++k) {
                ++i;
            }
            continue;
        }
        if (s[i] == '\\' && i + 1 < s.size()) {
            if (s.substr(i, 3) == "\\U+") {
                digits = begin != std::string_view::npos; // a letter of the word is a code: not looked up
                i = std::min(i + 7, s.size());
                if (!digits) {
                    close();
                }
                continue;
            }
            if (codes) {
                const char c = s[i + 1];
                const bool toggle = c == 'L' || c == 'l' || c == 'O' || c == 'o' || c == 'K' || c == 'k';
                if (!toggle) {
                    close();
                }
                inside = begin != std::string_view::npos;
                i += 2;
                if (std::string_view("ACcFfHTQWpS").find(c) != std::string_view::npos) {
                    i = std::min(s.find(';', i), s.size() - 1) + 1; // up to its semicolon
                }
                continue;
            }
        }
        const std::size_t at = i;
        const char32_t c = next(s, i);
        const bool joins = (c == U'\'' || c == 0x2019 || c == U'-') && begin != std::string_view::npos;
        if (letter(c)) {
            begin = begin == std::string_view::npos ? at : begin;
            digits = digits || inside;
            ++count;
            end = i;
        } else if (c >= U'0' && c <= U'9') {
            begin = begin == std::string_view::npos ? at : begin;
            digits = true;
        } else if (joins && i < s.size()) {
            std::size_t peek = i;
            if (!letter(next(s, peek))) {
                close();
            }
        } else if (c != U'{' && c != U'}') {
            close();
        } else if (!codes) {
            close();
        }
    }
    close();
    return out;
}

} // namespace musacad::core::text
