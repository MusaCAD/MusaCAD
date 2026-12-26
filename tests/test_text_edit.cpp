// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include <string>

#include <catch2/catch_test_macros.hpp>

#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/text/mtext.hpp"
#include "musacad/core/text/text_codes.hpp"
#include "musacad/core/text/text_edit.hpp"

using namespace musacad::core::text;

TEST_CASE("Case changes skip font and paragraph settings and keep field expressions") {
    const std::string raw = R"({\fDejaVu Sans|b1|i0;FIRST} {\H2x;LINE}\PSECOND %<\AcVar Date \f "MMMM dd, yyyy">%)";
    std::string value = raw;
    REQUIRE(change_case(value, EditSyntax::MText, CaseChange::Lower));
    REQUIRE(value == R"({\fDejaVu Sans|b1|i0;first} {\H2x;line}\Psecond %<\AcVar Date \f "MMMM dd, yyyy">%)");
    REQUIRE(change_case(value, EditSyntax::MText, CaseChange::Title));
    REQUIRE(value == R"({\fDejaVu Sans|b1|i0;First} {\H2x;Line}\PSecond %<\AcVar Date \f "MMMM dd, yyyy">%)");
    REQUIRE(change_case(value, EditSyntax::MText, CaseChange::Upper));
    REQUIRE(value == raw);
    value = R"({\fFont.ttf;FIRST WORD}. SECOND WORD\PTHIRD WORD)";
    REQUIRE(change_case(value, EditSyntax::MText, CaseChange::Sentence));
    REQUIRE(value == R"({\fFont.ttf;First word}. Second word\PThird word)");
    value = R"(FIRST %<\AcExpr (%<\AcVar Date \f "yyyy">% + 1)>% LAST)";
    REQUIRE(change_case(value, EditSyntax::Plain, CaseChange::Lower));
    REQUIRE(value == R"(first %<\AcExpr (%<\AcVar Date \f "yyyy">% + 1)>% last)");
    value = R"(%<\AcVar Date \f "MMMM dd, yyyy">%)";
    REQUIRE_FALSE(change_case(value, EditSyntax::Plain, CaseChange::Toggle));
}

TEST_CASE("Case changes follow visible letters and keep literal paths and symbols") {
    std::string value = R"(C:\Program Files\Lib {WORD} %%uUNDER%%u %%d \U+2300)";
    REQUIRE(change_case(value, EditSyntax::Plain, CaseChange::Lower));
    REQUIRE(value == R"(c:\program files\lib {word} %%uunder%%u %%d \U+2300)");
    value = R"({\C1;FIRST\~WORD \SAb/Cd; \U+0065}ND)";
    REQUIRE(change_case(value, EditSyntax::MText, CaseChange::Title));
    REQUIRE(value == R"({\C1;First\~Word \SAb/cd; E}nd)");
    value = R"({\C1;\n}EXT)"; // Unknown MTEXT code displays n; uppercase must not turn it into \N.
    REQUIRE(change_case(value, EditSyntax::MText, CaseChange::Upper));
    REQUIRE(value == R"({\C1;N}EXT)");
    value = "éCLAIR\nCAFÉ";
    REQUIRE(change_case(value, EditSyntax::Plain, CaseChange::Sentence));
    REQUIRE(value == "éclair\nCafÉ"); // Non-ASCII case is unchanged; UTF-8 is kept intact.
}

TEST_CASE("FIND searches visible words across inline formatting") {
    std::string value = R"({\fArial;st{\C1;eel} %%usteel%%u steelwork})";
    const auto raw = value;
    REQUIRE(find_replace(value, EditSyntax::MText, "Arial", "changed", false, false, true) == 0);
    REQUIRE(value == raw);
    REQUIRE(find_replace(value, EditSyntax::MText, "steel", "wood", false, true, false) == 2);
    REQUIRE(value == raw);
    REQUIRE(find_replace(value, EditSyntax::MText, "STEEL", "wood", true, true, true) == 0);
    REQUIRE(find_replace(value, EditSyntax::MText, "STEEL", "wood", false, true, true) == 2);
    REQUIRE(value == R"({\fArial;wood{\C1;} %%uwood%%u steelwork})");
    REQUIRE(mtext_plain(value) == "wood %%uwood%%u steelwork");
    REQUIRE(find_replace(value, EditSyntax::MText, "wood", "", true, true, true) == 2);
    REQUIRE(value == R"({\fArial;{\C1;} %%u%%u steelwork})");
}

TEST_CASE("FIND protects fields and dimension measurements") {
    std::string value = R"(Date %<\AcVar Date \f "MMMM dd, yyyy">% Date)";
    REQUIRE(find_replace(value, EditSyntax::Plain, "Date", "Day", true, false, true) == 2);
    REQUIRE(value == R"(Day %<\AcVar Date \f "MMMM dd, yyyy">% Day)");
    REQUIRE(find_replace(value, EditSyntax::Plain, "AcVar", "bad", false, false, true) == 0);
    value = R"(ab%<Filename>%cd)";
    REQUIRE(find_replace(value, EditSyntax::Plain, "abcd", "bad", false, false, true) == 0);
    value = "<> NOMINAL";
    REQUIRE(find_replace(value, EditSyntax::Dimension, "<>", "bad", false, false, true) == 0);
    REQUIRE(find_replace(value, EditSyntax::Dimension, "NOMINAL", "<>", false, false, true) == 1);
    REQUIRE(value == R"(<> \U+003C>)");
    value = "<literal>";
    REQUIRE(find_replace(value, EditSyntax::Plain, "<", "(", true, false, true) == 1);
    REQUIRE(value == "(literal>");
    value = "before %<unfinished Date";
    REQUIRE(find_replace(value, EditSyntax::Plain, "Date", "bad", true, false, true) == 0);
}

TEST_CASE("FIND reads symbol escapes and inserts literal replacement text") {
    std::string value = R"(%%c50 \U+00B0 %%065 Ω)";
    REQUIRE(find_replace(value, EditSyntax::Plain, "⌀", "diameter", true, false, true) == 1);
    REQUIRE(find_replace(value, EditSyntax::Plain, "°", "degrees", true, false, true) == 1);
    REQUIRE(find_replace(value, EditSyntax::Plain, "A", "alpha", true, true, true) == 1);
    REQUIRE(find_replace(value, EditSyntax::Plain, "Ω", "ohm", true, false, true) == 1);
    REQUIRE(value == "diameter50 degrees alpha ohm");
    const std::string literal = R"({C:\Notes} %<Date>% %%d ^I)";
    value = R"({\C1;note})";
    REQUIRE(find_replace(value, EditSyntax::MText, "note", literal, true, true, true) == 1);
    const auto layout = layout_mtext({}, value);
    REQUIRE(layout.lines.size() == 1);
    REQUIRE(layout.lines[0].text == literal);
    REQUIRE_FALSE(layout.colors.empty());
    for (const auto& span : layout.colors) {
        REQUIRE(span.color == musacad::core::Rgb{255, 0, 0});
    }
    value = R"(plain note)";
    REQUIRE(find_replace(value, EditSyntax::MText, "note", literal, true, true, true) == 1);
    REQUIRE(layout_mtext({}, value).lines[0].text == "plain " + literal);
}

TEST_CASE("FIND edits stacked text without replacing its separators") {
    std::string value = R"(\Supper/lower;)";
    REQUIRE(find_replace(value, EditSyntax::MText, "upper/lower", "bad", true, false, true) == 0);
    REQUIRE(find_replace(value, EditSyntax::MText, "lower", "a/b;c#d", true, false, true) == 1);
    const auto layout = layout_mtext({}, value);
    REQUIRE(layout.lines.size() == 1);
    REQUIRE(substitute_text(layout.lines[0].text) == "upper/a/b;c#d");
}

TEST_CASE("Field formats cannot turn literal MTEXT into inline formatting") {
    std::string value = R"(C:\Program Files {FIRST} %<\AcVar Date \f "MMMM; yyyy">%)";
    REQUIRE(change_case(value, EditSyntax::MText, CaseChange::Lower));
    REQUIRE(value == R"(c:\program files {first} %<\AcVar Date \f "MMMM; yyyy">%)");
    REQUIRE(find_replace(value, EditSyntax::MText, "{first}", "second", true, true, true) == 1);
    value = R"(prefix%<Filename>%suffix)";
    REQUIRE(find_replace(value, EditSyntax::Plain, "prefix", "bad", true, true, true) == 0);
    REQUIRE(find_replace(value, EditSyntax::Plain, "suffix", "bad", true, true, true) == 0);
}

TEST_CASE("Editing plain MTEXT cannot turn a literal path into formatting") {
    std::string value = R"(C:\Projects; NOTE)";
    REQUIRE_FALSE(has_mtext_codes(value));
    REQUIRE(change_case(value, EditSyntax::MText, CaseChange::Lower));
    REQUIRE(layout_mtext({}, value).lines.at(0).text == R"(c:\projects; note)");
    value = R"(Path \ H2x; NOTE)";
    REQUIRE_FALSE(has_mtext_codes(value));
    REQUIRE(find_replace(value, EditSyntax::MText, "\\ H", "\\H", true, false, true) == 1);
    REQUIRE(layout_mtext({}, value).lines.at(0).text == R"(Path \H2x; NOTE)");
    value = R"(Path \ H2x; NOTE)";
    REQUIRE(find_replace(value, EditSyntax::MText, " H", "H", true, false, true) == 1);
    REQUIRE(layout_mtext({}, value).lines.at(0).text == R"(Path \H2x; NOTE)");
}

TEST_CASE("FIND handles repeated, empty and nonmatching searches") {
    std::string value = "aaaa ΩΩ";
    REQUIRE(find_replace(value, EditSyntax::Plain, "aa", "long", false, false, true) == 2);
    REQUIRE(value == "longlong ΩΩ");
    REQUIRE(find_replace(value, EditSyntax::Plain, "Ω", "", false, false, true) == 2);
    REQUIRE(value == "longlong ");
    REQUIRE(find_replace(value, EditSyntax::Plain, "", "bad", false, false, true) == 0);
    REQUIRE(find_replace(value, EditSyntax::Plain, "none", "bad", false, false, true) == 0);
    REQUIRE(value == "longlong ");
}

TEST_CASE("Malformed escapes and stack arguments follow the displayed text") {
    std::string value = R"({\C1;\U+BAD})";
    REQUIRE(find_replace(value, EditSyntax::MText, R"(\U+BAD)", "plain", true, false, true) == 1);
    REQUIRE(layout_mtext({}, value).lines.at(0).text == "plain");
    value = R"(\S\U+0041/B;)";
    REQUIRE(find_replace(value, EditSyntax::MText, "U+0041", "bad", true, false, true) == 0);
    REQUIRE(find_replace(value, EditSyntax::MText, "A", "top", true, false, true) == 1);
    REQUIRE(layout_mtext({}, value).lines.at(0).text == "top/B");
}

TEST_CASE("Changing escaped letters keeps the formatted layout path") {
    std::string value = R"(\\H2; {HELLO})";
    REQUIRE(layout_mtext({}, value).lines.at(0).text == R"(\H2; HELLO)");
    REQUIRE(change_case(value, EditSyntax::MText, CaseChange::Lower));
    REQUIRE(layout_mtext({}, value).lines.at(0).text == R"(\h2; hello)");
    REQUIRE_FALSE(change_case(value, EditSyntax::MText, CaseChange::Lower));
}

TEST_CASE("Literal replacements cannot insert attribute or collection separators") {
    std::string value = "note";
    const std::string replacement = std::string("A") + '\x1E' + "B" + '\x1F' + "C";
    REQUIRE(find_replace(value, EditSyntax::Plain, "note", replacement, true, false, true) == 1);
    REQUIRE(value == R"(A\U+001EB\U+001FC)");
    REQUIRE(substitute_text(value) == replacement);
}

TEST_CASE("Unicode symbols survive stacked MTEXT layout and text edits") {
    std::string value = R"(\S\U+00B0/\u+00B1;)";
    const auto coded = layout_mtext({}, value);
    const auto unicode = layout_mtext({}, R"(\S°/±;)");
    REQUIRE(coded.segments == unicode.segments);
    REQUIRE(coded.min == unicode.min);
    REQUIRE(coded.max == unicode.max);
    REQUIRE(substitute_text(coded.lines.at(0).text) == "°/±");
    REQUIRE(find_replace(value, EditSyntax::MText, "°", "a/b", true, false, true) == 1);
    REQUIRE(value == R"(\Sa\U+002Fb/\u+00B1;)");
    REQUIRE(substitute_text(layout_mtext({}, value).lines.at(0).text) == "a/b/±");
}

TEST_CASE("Edited Unicode stacks keep their source and geometry through native and DXF files") {
    namespace io = musacad::core::io;
    io::Document doc;
    doc.layers.emplace_back();
    doc.layers.back().name = "0";
    io::DocMText note;
    note.content = R"({\C1;\SA/\U+00B0;})";
    REQUIRE(find_replace(note.content, EditSyntax::MText, "A", "a/b;c", true, false, true) == 1);
    doc.mtexts.push_back(note);
    const auto before = layout_mtext(note.block, note.content);
    io::Document native;
    REQUIRE(io::parse_native(io::serialize_native(doc), native).ok);
    REQUIRE(native.mtexts.at(0).content == note.content);
    REQUIRE(layout_mtext(native.mtexts[0].block, native.mtexts[0].content).segments == before.segments);
    io::Document dxf;
    REQUIRE(io::parse_dxf(io::serialize_dxf(doc), dxf).ok);
    // The degree sign itself comes back; the codes that keep / and ; out of the stack stay.
    REQUIRE(dxf.mtexts.at(0).content == R"({\C1;\Sa\U+002Fb\U+003Bc/°;})");
    REQUIRE(layout_mtext(dxf.mtexts[0].block, dxf.mtexts[0].content).segments == before.segments);
}
