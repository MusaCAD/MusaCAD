// Part A: the single-stroke vector font covers the required character set and
// lays text out (width, justification, rotation) as world-space segments.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <ios>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/core/text/stroke_font.hpp"

using namespace musacad::core;
using namespace musacad::core::text;
using Catch::Approx;

TEST_CASE("Every printable ASCII glyph produces strokes") {
    // The whole printable range, not a curated subset. The old list covered only
    // alphanumerics plus ".,-+/<>()", which hid that '%', '!', '?', '$', '&', '@',
    // '[', ']', '{', '}', '^', '_', '`', '|' and '~' had NO glyph at all: they drew
    // blank with an advance, so "50% FULL" plotted as "50 FULL".
    for (char c = 0x21; c <= 0x7E; ++c) { // 0x20 (space) is legitimately blank
        std::vector<Vec2> segs;
        append_text_segments(std::string(1, c), {0, 0}, 1.0, 0.0, Justify::Left, segs);
        INFO("glyph: " << c << " (0x" << std::hex << static_cast<int>(c) << ")");
        REQUIRE(segs.size() >= 2); // at least one segment
        REQUIRE(segs.size() % 2 == 0);
    }
    // Space is the one printable character that is deliberately blank, but it advances.
    std::vector<Vec2> sp;
    append_text_segments(" ", {0, 0}, 1.0, 0.0, Justify::Left, sp);
    REQUIRE(sp.empty());
    REQUIRE(text_width(" ", 1.0) > 0.0);
}

TEST_CASE("CAD symbols (degree, plus-minus, diameter) render") {
    for (const char* sym : {"°", "±", "⌀"}) {
        std::vector<Vec2> segs;
        append_text_segments(sym, {0, 0}, 1.0, 0.0, Justify::Left, segs);
        REQUIRE(segs.size() >= 2);
    }
}

namespace {

/// UTF-8 encodes one code point, so the tests below can name symbols by their
/// standard code point rather than by an unreadable byte string.
std::string utf8(char32_t cp) {
    std::string s;
    if (cp <= 0x7F) {
        s += static_cast<char>(cp);
    } else if (cp <= 0x7FF) {
        s += static_cast<char>(0xC0 | (cp >> 6));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp > 0xFFFF) {
        s += static_cast<char>(0xF0 | (cp >> 18));
        s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        s += static_cast<char>(0xE0 | (cp >> 12));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return s;
}

/// The drafting symbol set the font promises (stroke_font.hpp documents the same
/// list). Declared here independently so the test states the CONTRACT rather than
/// echoing whatever the implementation happens to contain.
constexpr char32_t kDraftingSymbols[] = {
    // Hole callouts.
    0x2334, 0x21A7, 0x2335,
    // GD&T characteristics.
    0x23E4, 0x23E5, 0x25CB, 0x232D, 0x2312, 0x2313, 0x2220, 0x27C2, 0x2225, 0x2316, 0x25CE,
    0x232F, 0x2197, 0x2330,
    // Material condition / modifiers.
    0x24C2, 0x24C1, 0x24C8, 0x24C5, 0x24BB, 0x24C9, 0x24CA,
    // Feature form.
    0x25A1, 0x2332, 0x2333,
};

} // namespace

TEST_CASE("Every declared drafting symbol renders real stroke geometry") {
    for (const char32_t cp : kDraftingSymbols) {
        std::vector<Vec2> segs;
        append_text_segments(utf8(cp), {0, 0}, 2.5, 0.0, Justify::Left, segs);
        INFO("code point: U+" << std::hex << static_cast<std::uint32_t>(cp));
        REQUIRE(segs.size() >= 2);      // not blank
        REQUIRE(segs.size() % 2 == 0);  // whole segments (pairs of endpoints)
    }
}

TEST_CASE("Drafting symbols honour the monospace advance and the 6x8 cell") {
    // THE invariant the font rests on: one shared advance drives text_width, layout,
    // bounds and pick. A symbol that measured differently would desynchronise all four.
    const double one = text_width("A", 2.5);
    REQUIRE(one > 0.0);
    for (const char32_t cp : kDraftingSymbols) {
        INFO("code point: U+" << std::hex << static_cast<std::uint32_t>(cp));
        REQUIRE(text_width(utf8(cp), 2.5) == Approx(one));
        // ... and in a run: N glyphs are exactly N advances, whatever they are.
        REQUIRE(text_width(utf8(cp) + "12", 2.5) == Approx(3.0 * one));
    }

    // Geometry stays inside the cell the letters use: x within one advance of the pen,
    // y between the descender and the cap. (Checked against 'A'/'g' rather than magic
    // numbers, so it tracks the font's own metrics.)
    std::vector<Vec2> ref;
    append_text_segments("Ag", {0, 0}, 2.5, 0.0, Justify::Left, ref);
    double ymin = 1e9;
    double ymax = -1e9;
    for (const Vec2& v : ref) {
        ymin = std::min(ymin, v.y);
        ymax = std::max(ymax, v.y);
    }
    for (const char32_t cp : kDraftingSymbols) {
        std::vector<Vec2> segs;
        append_text_segments(utf8(cp), {0, 0}, 2.5, 0.0, Justify::Left, segs);
        INFO("code point: U+" << std::hex << static_cast<std::uint32_t>(cp));
        for (const Vec2& v : segs) {
            REQUIRE(v.x >= -1e-9);
            REQUIRE(v.x <= one + 1e-9);
            REQUIRE(v.y >= ymin - 1e-9);
            REQUIRE(v.y <= ymax + 1e-9);
        }
    }
}

TEST_CASE("Units and typography: em dash, multiplication sign, omega, micro (#79)") {
    // "test_pcb — LED test board", "40 × 30 mm", "750 Ω", "35 µm": each one a glyph of
    // its own, at the one advance, inside the letters' cell.
    std::vector<Vec2> ref;
    append_text_segments("Ag", {0, 0}, 2.5, 0.0, Justify::Left, ref);
    double ymin = 1e9;
    double ymax = -1e9;
    for (const Vec2& v : ref) {
        ymin = std::min(ymin, v.y);
        ymax = std::max(ymax, v.y);
    }
    const double one = text_width("A", 2.5);
    for (const char32_t cp : {char32_t{0x2014}, char32_t{0x00D7}, char32_t{0x03A9}, char32_t{0x2126},
                              char32_t{0x00B5}, char32_t{0x03BC}}) {
        INFO("code point: U+" << std::hex << static_cast<std::uint32_t>(cp));
        REQUIRE(has_glyph(cp));
        std::vector<Vec2> segs;
        append_text_segments(utf8(cp), {0, 0}, 2.5, 0.0, Justify::Left, segs);
        REQUIRE(segs.size() >= 2);
        REQUIRE(segs.size() % 2 == 0);
        REQUIRE(text_width(utf8(cp), 2.5) == Approx(one));
        for (const Vec2& v : segs) {
            REQUIRE(v.x >= -1e-9);
            REQUIRE(v.x <= one + 1e-9);
            REQUIRE(v.y >= ymin - 1e-9);
            REQUIRE(v.y <= ymax + 1e-9);
        }
    }
    // The ohm sign is omega, and mu is the micro sign: the same strokes.
    const auto strokes = [](char32_t cp) {
        std::vector<Vec2> s;
        append_text_segments(utf8(cp), {0, 0}, 2.5, 0.0, Justify::Left, s);
        return s;
    };
    REQUIRE(strokes(0x2126).size() == strokes(0x03A9).size());
    REQUIRE(strokes(0x03BC).size() == strokes(0x00B5).size());
    // The multiplication sign is not the letter x: smaller, and off the baseline.
    double times_low = 1e9;
    for (const Vec2& v : strokes(0x00D7)) {
        times_low = std::min(times_low, v.y);
    }
    REQUIRE(times_low > 0.1);
    // The micro sign reaches below the baseline (its descender); the em dash is one
    // stroke wider than the hyphen.
    double micro_low = 1e9;
    for (const Vec2& v : strokes(0x00B5)) {
        micro_low = std::min(micro_low, v.y);
    }
    REQUIRE(micro_low < -0.5);
    const std::vector<Vec2> dash = strokes(0x2014);
    const std::vector<Vec2> hyphen = strokes('-');
    REQUIRE(std::abs(dash[1].x - dash[0].x) > std::abs(hyphen[1].x - hyphen[0].x));
}

TEST_CASE("The zero is not the diameter sign: unslashed, narrower than the O (#94)") {
    const auto strokes = [](char32_t cp) {
        std::vector<Vec2> s;
        append_text_segments(utf8(cp), {0, 0}, 2.5, 0.0, Justify::Left, s);
        return s;
    };
    // The ink's width, and how close any stroke comes to the middle of the ink: a slash
    // runs through it, an outline stays clear of it.
    const auto width = [](const std::vector<Vec2>& segs) {
        double lo = 1e9;
        double hi = -1e9;
        for (const Vec2& v : segs) {
            lo = std::min(lo, v.x);
            hi = std::max(hi, v.x);
        }
        return hi - lo;
    };
    const auto clearance = [](const std::vector<Vec2>& segs) {
        Vec2 lo{1e9, 1e9};
        Vec2 hi{-1e9, -1e9};
        for (const Vec2& v : segs) {
            lo = {std::min(lo.x, v.x), std::min(lo.y, v.y)};
            hi = {std::max(hi.x, v.x), std::max(hi.y, v.y)};
        }
        const Vec2 c{(lo.x + hi.x) / 2.0, (lo.y + hi.y) / 2.0};
        double best = 1e9;
        for (std::size_t i = 0; i + 1 < segs.size(); i += 2) {
            const Vec2 a = segs[i];
            const Vec2 d{segs[i + 1].x - a.x, segs[i + 1].y - a.y};
            const double len2 = d.x * d.x + d.y * d.y;
            const double t =
                len2 > 0.0 ? std::clamp(((c.x - a.x) * d.x + (c.y - a.y) * d.y) / len2, 0.0, 1.0) : 0.0;
            best = std::min(best, std::hypot(a.x + t * d.x - c.x, a.y + t * d.y - c.y));
        }
        return best;
    };
    const std::vector<Vec2> zero = strokes('0');
    const std::vector<Vec2> letter_o = strokes('O');
    const std::vector<Vec2> diameter = strokes(0x2300);
    REQUIRE(clearance(diameter) < 0.05); // the check sees a slash ...
    REQUIRE(clearance(zero) > 0.25);     // ... and the zero has none
    REQUIRE(width(zero) < 0.85 * width(letter_o));
    REQUIRE(text_width("0", 2.5) == Approx(text_width("O", 2.5))); // still monospace

    // Ø typed in, and AutoCAD's \U+2205, draw the diameter sign rather than nothing.
    REQUIRE(strokes(0x00D8) == diameter);
    REQUIRE(strokes(0x2205) == diameter);
    REQUIRE(has_glyph(0x00F8));
    REQUIRE(clearance(strokes(0x00F8)) < 0.05);
}

TEST_CASE("has_glyph: what the font draws, and what it would leave blank") {
    for (char c = 0x21; c <= 0x7E; ++c) {
        REQUIRE(has_glyph(static_cast<char32_t>(c)));
    }
    REQUIRE(has_glyph(U' '));
    REQUIRE(has_glyph(0x00B0));
    REQUIRE(has_glyph(0x2300));
    REQUIRE_FALSE(has_glyph(0x2603)); // a snowman
    REQUIRE_FALSE(has_glyph(0x4E2D)); // a CJK ideograph
}

TEST_CASE("A code point with no glyph is drawn as a box, never left out") {
    const double one = text_width("A", 2.5);
    for (const char32_t cp : {char32_t{0x2603}, char32_t{0x4E2D}, char32_t{0x1F600}}) { // snowman, ideograph, emoji
        std::vector<Vec2> segs;
        append_text_segments(utf8(cp), {0, 0}, 2.5, 0.0, Justify::Left, segs);
        INFO("code point: U+" << std::hex << static_cast<std::uint32_t>(cp));
        REQUIRE(segs.size() == 8); // the four sides of the box
        REQUIRE_FALSE(has_glyph(cp));
        // It advances like any glyph and stays inside its cell.
        REQUIRE(text_width(utf8(cp), 2.5) == Approx(one));
        for (const Vec2& v : segs) {
            REQUIRE(v.x >= 0.0);
            REQUIRE(v.x <= one);
            REQUIRE(v.y >= 0.0);
            REQUIRE(v.y <= 2.5 + 1e-9);
        }
    }
    // A run keeps its place: the box is one glyph, and the letters after it do not move.
    std::vector<Vec2> a;
    std::vector<Vec2> b;
    append_text_segments("AB", {0, 0}, 1.0, 0.0, Justify::Left, a);
    append_text_segments("A" + utf8(0x2603) + "B", {0, 0}, 1.0, 0.0, Justify::Left, b);
    REQUIRE(text_width("A" + utf8(0x2603) + "B", 1.0) == Approx(3.0 * text_width("A", 1.0)));
    REQUIRE(b.size() == a.size() + 8);
    // Control characters and zero-width characters are not missing characters.
    for (const char32_t cp : {char32_t{0x0A}, char32_t{0x200B}, char32_t{0xFEFF}, char32_t{0xAD}}) {
        std::vector<Vec2> segs;
        append_text_segments(utf8(cp), {0, 0}, 1.0, 0.0, Justify::Left, segs);
        REQUIRE(segs.empty());
    }
}

TEST_CASE("Width is monospace and scales with height; space advances") {
    REQUIRE(text_width("", 10.0) == Approx(0.0));
    const double one = text_width("A", 10.0);
    REQUIRE(one > 0.0);
    REQUIRE(text_width("AB", 10.0) == Approx(2.0 * one));
    REQUIRE(text_width("A", 20.0) == Approx(2.0 * one)); // scales with height
    REQUIRE(text_width(" ", 10.0) > 0.0);                // space advances
}

TEST_CASE("Justification shifts the run; rotation transforms it") {
    std::vector<Vec2> left;
    std::vector<Vec2> center;
    append_text_segments("123", {0, 0}, 1.0, 0.0, Justify::Left, left);
    append_text_segments("123", {0, 0}, 1.0, 0.0, Justify::Center, center);
    REQUIRE(left.size() == center.size());
    const double w = text_width("123", 1.0);
    // Center run is shifted left by half the width.
    REQUIRE(center[0].x == Approx(left[0].x - w / 2.0));

    std::vector<Vec2> rot;
    append_text_segments("1", {0, 0}, 1.0, 1.5707963267948966, Justify::Left, rot); // 90 deg
    std::vector<Vec2> flat;
    append_text_segments("1", {0, 0}, 1.0, 0.0, Justify::Left, flat);
    // 90-degree rotation maps local (x,y) -> (-y, x): x-extent becomes y-extent.
    double flat_max_x = 0.0;
    double rot_max_y = 0.0;
    for (const Vec2& p : flat) {
        flat_max_x = std::max(flat_max_x, p.x);
    }
    for (const Vec2& p : rot) {
        rot_max_y = std::max(rot_max_y, p.y);
    }
    REQUIRE(rot_max_y == Approx(flat_max_x).margin(1e-9));
}

namespace {

std::vector<char32_t> new_glyphs() {
    std::vector<char32_t> v;
    for (char32_t cp : {0x2070, 0x00B9, 0x00B2, 0x00B3, 0x207A, 0x207B, 0x207D, 0x207E, 0x207F}) {
        v.push_back(cp);
    }
    for (char32_t cp = 0x2074; cp <= 0x2079; ++cp) {
        v.push_back(cp);
    }
    for (char32_t cp = 0x2080; cp <= 0x2089; ++cp) {
        v.push_back(cp);
    }
    for (char32_t cp = 0x0391; cp <= 0x03A9; ++cp) {
        if (cp != 0x03A2) { // the gap in the Greek capitals
            v.push_back(cp);
        }
    }
    for (char32_t cp = 0x03B1; cp <= 0x03C9; ++cp) {
        v.push_back(cp);
    }
    for (char32_t cp : {0x03D1, 0x03D5, 0x00F7, 0x00B7, 0x2212, 0x2013, 0x221A, 0x221E, 0x2248, 0x2260,
                        0x2264, 0x2265, 0x2030, 0x2190, 0x2191, 0x2192, 0x2193}) {
        v.push_back(cp);
    }
    return v;
}

} // namespace

TEST_CASE("Superscripts, subscripts, Greek and signs are glyphs with the font's advance and cell") {
    const double one = text_width("A", 2.5);
    std::vector<Vec2> box;
    append_text_segments(utf8(0x2603), {0, 0}, 2.5, 0.0, Justify::Left, box);
    std::vector<Vec2> ref;
    append_text_segments("Ag", {0, 0}, 2.5, 0.0, Justify::Left, ref);
    double ymin = 1e9;
    double ymax = -1e9;
    for (const Vec2& v : ref) {
        ymin = std::min(ymin, v.y);
        ymax = std::max(ymax, v.y);
    }
    for (const char32_t cp : new_glyphs()) {
        INFO("code point: U+" << std::hex << static_cast<std::uint32_t>(cp));
        REQUIRE(has_glyph(cp));
        std::vector<Vec2> segs;
        append_text_segments(utf8(cp), {0, 0}, 2.5, 0.0, Justify::Left, segs);
        REQUIRE(segs.size() >= 2);
        REQUIRE(segs.size() % 2 == 0);
        REQUIRE(segs != box); // not the box of a missing character
        REQUIRE(text_width(utf8(cp), 2.5) == Approx(one));
        for (const Vec2& v : segs) {
            REQUIRE(v.x >= -1e-9);
            REQUIRE(v.x <= one + 1e-9);
            REQUIRE(v.y >= ymin - 1e-9);
            REQUIRE(v.y <= ymax + 1e-9);
        }
    }
}

TEST_CASE("Superscript digits sit in the upper half, subscripts in the lower") {
    const auto yrange = [](char32_t cp) {
        std::vector<Vec2> segs;
        append_text_segments(utf8(cp), {0, 0}, 1.0, 0.0, Justify::Left, segs);
        double lo = 1e9;
        double hi = -1e9;
        for (const Vec2& v : segs) {
            lo = std::min(lo, v.y);
            hi = std::max(hi, v.y);
        }
        return std::pair{lo, hi};
    };
    for (char32_t cp : {0x2070, 0x00B9, 0x00B2, 0x00B3, 0x2074, 0x2075, 0x2076, 0x2077, 0x2078, 0x2079}) {
        const auto [lo, hi] = yrange(cp);
        REQUIRE(hi == Approx(1.0).margin(0.01)); // reaches the cap line
        REQUIRE(lo > 0.4);                       // and stays well above the baseline
    }
    for (char32_t cp = 0x2080; cp <= 0x2089; ++cp) {
        const auto [lo, hi] = yrange(cp);
        REQUIRE(lo >= -0.4);
        REQUIRE(hi < 0.4);
    }
    // The digits differ from each other.
    std::vector<Vec2> two;
    std::vector<Vec2> three;
    append_text_segments(utf8(0x00B2), {0, 0}, 1.0, 0.0, Justify::Left, two);
    append_text_segments(utf8(0x00B3), {0, 0}, 1.0, 0.0, Justify::Left, three);
    REQUIRE(two != three);
}

TEST_CASE("Greek letters are told apart from each other and from the Latin ones that look like them") {
    // The letters engineering uses must each be their own shape.
    const std::vector<char32_t> used = {0x03A3, 0x0394, 0x03A9, 0x03A6, 0x03B1, 0x03B2, 0x03B3, 0x03B4,
                                        0x03B5, 0x03B8, 0x03BB, 0x03BC, 0x03C0, 0x03C1, 0x03C3, 0x03C4,
                                        0x03C6, 0x03C9};
    std::vector<std::vector<Vec2>> shapes;
    for (const char32_t cp : used) {
        std::vector<Vec2> segs;
        append_text_segments(utf8(cp), {0, 0}, 1.0, 0.0, Justify::Left, segs);
        for (const auto& other : shapes) {
            REQUIRE(segs != other);
        }
        shapes.push_back(segs);
    }
    // Capital Alpha is drawn as the Latin A: the same strokes.
    std::vector<Vec2> alpha;
    std::vector<Vec2> a;
    append_text_segments(utf8(0x0391), {0, 0}, 1.0, 0.0, Justify::Left, alpha);
    append_text_segments("A", {0, 0}, 1.0, 0.0, Justify::Left, a);
    REQUIRE(alpha == a);
}

TEST_CASE("N/mm² keeps its exponent: drawn, measured and inside the run") {
    const std::string unit = "N/mm" + utf8(0x00B2);
    REQUIRE(text_width(unit, 2.5) == Approx(5.0 * text_width("N", 2.5)));
    std::vector<Vec2> with;
    std::vector<Vec2> without;
    append_text_segments(unit, {0, 0}, 2.5, 0.0, Justify::Left, with);
    append_text_segments("N/mm", {0, 0}, 2.5, 0.0, Justify::Left, without);
    REQUIRE(with.size() > without.size()); // the exponent has strokes
    // Its strokes are in the fifth cell, on the right of the "N/mm".
    const double adv = text_width("N", 2.5);
    for (std::size_t i = without.size(); i < with.size(); ++i) {
        REQUIRE(with[i].x >= 4.0 * adv - 1e-9);
        REQUIRE(with[i].x <= 5.0 * adv + 1e-9);
    }
    // Right justified, the whole run ends at the insertion point, exponent included.
    std::vector<Vec2> right;
    append_text_segments(unit, {10, 0}, 2.5, 0.0, Justify::Right, right);
    double xmax = -1e9;
    for (const Vec2& v : right) {
        xmax = std::max(xmax, v.x);
    }
    REQUIRE(xmax <= 10.0 + 1e-9);
    REQUIRE(xmax > 10.0 - adv);
}
