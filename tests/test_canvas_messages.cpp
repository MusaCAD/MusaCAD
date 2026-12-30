// Canvas messages: the answers of commands, shown for a few seconds while Dynamic Input hides
// the command line.

#include <catch2/catch_test_macros.hpp>

#include "musacad/command/canvas_messages.hpp"

using namespace musacad::command;

TEST_CASE("An answer shows, then fades, then is gone") {
    CanvasMessages m;
    m.add("Distance = 5.0000", 100.0);
    const std::string text = "Distance = 5.0000";
    const double stay = 5.0 + static_cast<double>(text.size()) * 0.03;

    auto v = m.visible(101.0, 3, 5);
    REQUIRE(v.size() == 1);
    CHECK(v[0].text == text);
    CHECK(v[0].opacity == 1.0);

    v = m.visible(100.0 + stay - 0.5, 3, 5); // in the last second: fading
    REQUIRE(v.size() == 1);
    CHECK(v[0].opacity > 0.4);
    CHECK(v[0].opacity < 0.6);

    CHECK(m.visible(100.0 + stay + 0.01, 3, 5).empty());
}

TEST_CASE("A longer text stays longer, CLIPROMPTTIME sets the base") {
    CanvasMessages shorter;
    shorter.add("OK", 0.0);
    CHECK(shorter.visible(5.5, 3, 5).empty()); // a short one is gone after about 5 s
    CanvasMessages m;
    m.add(std::string(150, 'x'), 50.0);
    CHECK(m.visible(50.0 + 5.0 + 3.0, 3, 5).size() == 1); // 150 characters stay 4.5 s more
    CHECK_FALSE(m.visible(50.0 + 1.0 + 3.0, 3, 1).empty());
    CHECK(m.visible(50.0 + 1.0 + 5.0, 3, 1).empty());
}

TEST_CASE("Only the last CLIPROMPTLINES lines show; 0 shows none") {
    CanvasMessages m;
    m.add("one", 0.0);
    m.add("two", 1.0);
    m.add("three", 2.0);
    m.add("four", 3.0);
    auto v = m.visible(3.5, 3, 5);
    REQUIRE(v.size() == 3);
    CHECK(v[0].text == "two");
    CHECK(v[2].text == "four");
    CHECK(m.visible(3.5, 1, 5).size() == 1);
    CHECK(m.visible(3.5, 1, 5)[0].text == "four");
    CHECK(m.visible(3.5, 0, 5).empty());
}

TEST_CASE("Command echoes and empty lines are not kept; a text of several lines is several") {
    CanvasMessages m;
    m.add("Command: DIST", 0.0);
    m.add("  = 3, 4", 0.0); // the reading of a typed point
    m.add("", 0.0);
    CHECK(m.empty());
    m.add("Distance = 5\nDelta X = 3,  Delta Y = 4", 1.0);
    auto v = m.visible(1.5, 3, 5);
    REQUIRE(v.size() == 2);
    CHECK(v[1].text == "Delta X = 3,  Delta Y = 4");
}

TEST_CASE("A long answer shows its first lines and says F2 shows all") {
    CanvasMessages m;
    m.add("old answer", 0.0);
    for (int i = 1; i <= 10; ++i) {
        m.add("line " + std::to_string(i), 10.0 + i * 0.01); // LIST's lines come together
    }
    auto v = m.visible(10.5, 3, 5);
    REQUIRE(v.size() == 3);
    CHECK(v[0].text == "line 1");
    CHECK(v[1].text == "line 2");
    CHECK(v[2].note);
    CHECK(v[2].text.find("F2") != std::string::npos);
}

TEST_CASE("Errors are marked") {
    CHECK(looks_like_error("Invalid point."));
    CHECK(looks_like_error("Unknown command \"FOO\"."));
    CHECK(looks_like_error("No block reference with attributes there"));
    CHECK_FALSE(looks_like_error("Distance = 5.0000"));
    CHECK_FALSE(looks_like_error("Area = 12.5"));
    CanvasMessages m;
    m.add("Invalid point.", 0.0);
    CHECK(m.visible(1.0, 3, 5)[0].error);
}

TEST_CASE("The next change is when fading starts, then every frame, then nothing") {
    CanvasMessages m;
    CHECK(m.next_change(0.0, 5) < 0.0);
    m.add("Hello", 0.0);
    const double gone = 5.0 + 5 * 0.03;
    CHECK(m.next_change(1.0, 5) == gone - 1.0);
    CHECK(m.next_change(gone - 0.5, 5) < gone); // fading: soon again
    CHECK(m.next_change(gone + 1.0, 5) < 0.0);
}

TEST_CASE("CLIPROMPTLINES and CLIPROMPTTIME start at AutoCAD's 3 and 5 seconds") {
    CHECK(clipromptlines() == 3);
    CHECK(cliprompttime() == 5);
}
