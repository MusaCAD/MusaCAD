// The tip beside the cursor: a long prompt wraps, and the tip stays off the cursor.

#include <catch2/catch_test_macros.hpp>

#include "musacad/render/prompt_tip.hpp"

using namespace musacad;
using namespace musacad::render;

namespace {
/// Every character is 10 wide; "…" counts as one.
double ten_each(const std::string& s) {
    double n = 0;
    for (const unsigned char c : s) {
        if ((c & 0xC0U) != 0x80U) {
            n += 10.0;
        }
    }
    return n;
}
} // namespace

TEST_CASE("A prompt that fits stays on one line") {
    const WrappedPrompt w = wrap_prompt("Specify next point: ", 400.0, 3, ten_each);
    REQUIRE(w.lines.size() == 1);
    CHECK(w.lines[0] == "Specify next point:");
    CHECK_FALSE(w.cut);
}

TEST_CASE("A long prompt wraps at spaces and keeps all its words") {
    const std::string text = "Specify the second point of the arc or [Center/End] <Radius>: ";
    const WrappedPrompt w = wrap_prompt(text, 300.0, 3, ten_each);
    REQUIRE(w.lines.size() == 3);
    CHECK_FALSE(w.cut);
    std::string joined;
    for (const std::string& l : w.lines) {
        CHECK(ten_each(l) <= 300.0);
        joined += (joined.empty() ? "" : " ") + l;
    }
    CHECK(joined == "Specify the second point of the arc or [Center/End] <Radius>:");
}

TEST_CASE("An option list breaks between options, not inside a keyword") {
    const WrappedPrompt w = wrap_prompt("Select objects or [Window/Last/Crossing/Box/All/Fence]: ", 250.0, 3, ten_each);
    REQUIRE(w.lines.size() >= 2);
    std::string joined;
    for (const std::string& l : w.lines) {
        CHECK(ten_each(l) <= 250.0);
        joined += l;
    }
    CHECK(joined.find("Window/Last/Crossing/Box/All/Fence") != std::string::npos);
    for (std::size_t i = 0; i + 1 < w.lines.size(); ++i) {
        const char last = w.lines[i].back();
        CHECK((last == '/' || w.lines[i + 1].front() != '/')); // a break after "/", never before it
    }
}

TEST_CASE("A word wider than the line is cut where the line is full") {
    const WrappedPrompt w = wrap_prompt("Averyveryverylongwordwithoutanyspace", 100.0, 5, ten_each);
    REQUIRE(w.lines.size() == 4);
    CHECK(w.lines[0] == "Averyveryv");
    std::string joined;
    for (const std::string& l : w.lines) {
        joined += l;
    }
    CHECK(joined == "Averyveryverylongwordwithoutanyspace");
}

TEST_CASE("More text than lines: the last line ends in an ellipsis") {
    const std::string text = "one two three four five six seven eight nine ten eleven twelve thirteen fourteen";
    const WrappedPrompt w = wrap_prompt(text, 120.0, 2, ten_each);
    REQUIRE(w.lines.size() == 2);
    CHECK(w.cut);
    CHECK(ten_each(w.lines[1]) <= 120.0);
    CHECK(w.lines[1].ends_with("…"));
}

TEST_CASE("Text in other scripts is never cut inside a character") {
    const WrappedPrompt w = wrap_prompt("ÄÄÄÄÄÄÄÄÄÄÄÄÄÄÄÄÄÄÄÄ", 100.0, 3, ten_each);
    REQUIRE(w.lines.size() == 2);
    CHECK(w.lines[0] == "ÄÄÄÄÄÄÄÄÄÄ");
    CHECK(w.lines[1] == "ÄÄÄÄÄÄÄÄÄÄ");
}

TEST_CASE("An empty prompt has no lines") {
    CHECK(wrap_prompt("", 100.0, 3, ten_each).lines.empty());
    CHECK(wrap_prompt("   ", 100.0, 3, ten_each).lines.empty());
}

TEST_CASE("The tip sits right of and below the cursor when there is room") {
    const TipPlacement p = place_tip({100, 100}, {200, 40}, {800, 600}, 18, 18, 4);
    CHECK(p.x == 118);
    CHECK(p.y == 118);
    CHECK_FALSE(p.above);
}

TEST_CASE("Near the right edge the tip moves left and stays inside") {
    const TipPlacement p = place_tip({790, 100}, {200, 40}, {800, 600}, 18, 18, 4);
    CHECK(p.x == 596);
    CHECK(p.y == 118);
}

TEST_CASE("Near the bottom the tip goes above the cursor, never over it") {
    const TipPlacement p = place_tip({400, 590}, {200, 80}, {800, 600}, 18, 18, 4);
    CHECK(p.above);
    CHECK(p.y + 80 <= 590 - 18 + 1e-9);
    CHECK(p.y >= 4);
}

TEST_CASE("The tip is inside the area at every corner and for every size, at both scales") {
    for (const double dpr : {1.0, 2.0}) {
        const core::Vec2 area{800 * dpr, 600 * dpr};
        for (const core::Vec2 cursor : {core::Vec2{0, 0}, {area.x, 0}, {0, area.y}, {area.x, area.y}, {area.x / 2, area.y / 2}}) {
            for (const double lines : {1.0, 2.0, 3.0}) {
                const core::Vec2 size{440 * dpr, (26 * lines + 20) * dpr};
                const TipPlacement p = place_tip(cursor, size, area, 18 * dpr, 18 * dpr, 4 * dpr);
                CHECK(p.x >= 4 * dpr);
                CHECK(p.y >= 4 * dpr);
                CHECK(p.x + size.x <= area.x - 4 * dpr + 1e-9);
                CHECK(p.y + size.y <= area.y - 4 * dpr + 1e-9);
                const bool over = cursor.x >= p.x && cursor.x <= p.x + size.x && cursor.y >= p.y && cursor.y <= p.y + size.y;
                CHECK_FALSE(over);
            }
        }
    }
}
