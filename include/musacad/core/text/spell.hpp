// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace musacad::core::text {

/// SPELL's dictionary: a Hunspell dictionary (an .aff file of endings and beginnings and a
/// .dic file of words), as LibreOffice, Firefox and most Linux systems have them, and the
/// words added to it.
class SpellDictionary {
public:
    /// Reads the two files' contents; false when `dic` has no words.
    bool load(std::string_view aff, std::string_view dic);
    /// Reads `path`.dic and `path`.aff.
    bool load_files(const std::string& path_without_extension);
    [[nodiscard]] bool empty() const noexcept { return words_.empty(); }

    void add(std::string_view word); ///< correct from now on, in any case it is written in

    /// Whether `word` is spelled right: in the dictionary, made from a word of it by its
    /// rules, or added. A capital first letter and all capitals are allowed for any word.
    [[nodiscard]] bool correct(std::string_view word) const;

    /// Words like `word`, the likeliest first, written as it is (capitalized, all capitals).
    [[nodiscard]] std::vector<std::string> suggest(std::string_view word, std::size_t most = 8) const;

private:
    struct Affix {
        std::uint32_t flag = 0;
        bool cross = false;
        std::u32string strip;
        std::u32string append;
        std::vector<std::u32string> condition; ///< per letter: "." any, "[...]" its letters, "^..." others
        std::vector<std::uint32_t> more;       ///< the flags of the form made
    };
    using Flags = std::vector<std::uint32_t>;

    [[nodiscard]] Flags flags_of(std::string_view text) const;
    [[nodiscard]] bool found(const std::u32string& word) const;
    [[nodiscard]] bool form(const std::u32string& word, bool compound_part) const;
    [[nodiscard]] bool stem_with(const std::u32string& stem, std::uint32_t flag, std::uint32_t other) const;
    [[nodiscard]] bool compound(const std::u32string& word, int parts) const;
    [[nodiscard]] static bool fits(const Affix& a, const std::u32string& stem, bool suffix);
    [[nodiscard]] std::u32string decode(std::string_view bytes) const;

    enum class FlagKind { Char, Long, Number, Utf8 } flag_kind_ = FlagKind::Char;
    bool latin1_ = false;
    std::vector<Flags> aliases_; ///< AF
    std::unordered_map<std::u32string, std::vector<Flags>> words_;
    std::unordered_map<char32_t, std::vector<Affix>> suffixes_; ///< by the last letter added (0: none)
    std::unordered_map<char32_t, std::vector<Affix>> prefixes_; ///< by the first letter added
    std::vector<std::pair<std::u32string, std::u32string>> replacements_; ///< REP
    std::u32string try_;
    std::uint32_t forbidden_ = 0;
    std::uint32_t need_affix_ = 0;
    std::uint32_t only_compound_ = 0;
    std::uint32_t no_suggest_ = 0;
    bool compounds_ = false;
    std::unordered_set<std::u32string> added_; ///< in lower case
};

/// A word of a drawing's text that SPELL looks up: where it is, in bytes.
struct TextWord {
    std::size_t begin = 0;
    std::size_t length = 0;
};
/// The words of a text as it is stored: what is not writing -- the format codes of multiline
/// text, %% and \U+ codes, fields, anything with a digit in it, single letters -- is passed over.
[[nodiscard]] std::vector<TextWord> spell_words(std::string_view content, bool multiline);

} // namespace musacad::core::text
