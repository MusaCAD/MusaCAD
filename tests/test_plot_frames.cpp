// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The sheets SMARTPLOT finds in a drawing, their order and their paper.

#include <array>
#include <cmath>

#include <catch2/catch_test_macros.hpp>

#include "musacad/core/geometry_store.hpp"
#include "musacad/core/name_match.hpp"
#include "musacad/core/plot_frames.hpp"

using namespace musacad::core;
using By = PlotFrameSearch::By;
using Order = PlotFrameSearch::Order;

namespace {

void outline(GeometryStore& s, double x, double y, double w, double h, EntityProps p = {}) {
    const std::array<Vec2, 4> v{{{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}}};
    s.add_polyline(v, true, p);
}

void four_lines(GeometryStore& s, double x, double y, double w, double h) {
    s.add_line({x, y}, {x + w, y});
    s.add_line({x + w, y}, {x + w, y + h});
    s.add_line({x + w, y + h}, {x, y + h});
    s.add_line({x, y + h}, {x, y});
}

/// A title block of an A3 sheet: the edge, a border and two attributes.
std::uint16_t title_block(GeometryStore& s, const char* name = "TITLE_A3") {
    BlockDef def;
    def.name = name;
    BlockPolyline edge;
    edge.verts = {{0, 0}, {420, 0}, {420, 297}, {0, 297}};
    edge.closed = true;
    def.content.polylines.push_back(edge);
    edge.verts = {{20, 10}, {410, 10}, {410, 287}, {20, 287}};
    def.content.polylines.push_back(edge);
    for (const char* tag : {"DWG_NO", "SCALE"}) {
        BlockAttDef a;
        a.tag = tag;
        a.text.pos = {300, 20};
        a.text.height = 3;
        def.content.attdefs.push_back(a);
    }
    return s.add_block(def);
}

bool near(double a, double b) { return std::abs(a - b) < 1e-6; }

std::vector<PlotFrame> find(const GeometryStore& s, By by = By::Auto, const char* names = "", Order order = Order::Rows) {
    PlotFrameSearch q;
    q.by = by;
    q.names = names;
    q.order = order;
    return find_plot_frames(s, q);
}

} // namespace

TEST_CASE("Names match a comma list with wild cards", "[plotframes]") {
    CHECK(list_match("TITLE*, A?", "title_a3"));
    CHECK(list_match("TITLE*, A?", "a4"));
    CHECK_FALSE(list_match("TITLE*, A?", "frame"));
    CHECK_FALSE(list_match("", "frame"));
    CHECK_FALSE(list_match(" , ", ""));
}

TEST_CASE("Sheets drawn as rectangles are found in rows", "[plotframes]") {
    GeometryStore s;
    // Two rows of two A3 sheets at 1:50, the second of the top row a little lower.
    outline(s, 30000, 0, 21000, 14850);
    outline(s, 0, 0, 21000, 14850);
    outline(s, 0, 20000, 21000, 14850);
    outline(s, 30000, 19000, 21000, 14850);
    outline(s, 100, 100, 5000, 5000);     // a square inside a sheet
    outline(s, 200, 100, 2970 / 2.0, 1050); // an A4 shape inside a sheet
    outline(s, 90000, 0, 297, 210);       // a small one outside: not a sheet of this drawing
    const auto f = find(s);
    REQUIRE(f.size() == 4);
    CHECK((near(f[0].lo.x, 0) && near(f[0].lo.y, 20000)));
    CHECK((near(f[1].lo.x, 30000) && near(f[1].lo.y, 19000)));
    CHECK((near(f[2].lo.x, 0) && near(f[2].lo.y, 0)));
    CHECK((near(f[3].lo.x, 30000) && near(f[3].lo.y, 0)));
    const auto by_column = find(s, By::Auto, "", Order::Columns);
    REQUIRE(by_column.size() == 4);
    CHECK(near(by_column[1].lo.y, 0));
    CHECK(near(by_column[2].lo.y, 19000));
    const auto drawn = find(s, By::Auto, "", Order::Drawn);
    REQUIRE(drawn.size() == 4);
    CHECK((near(drawn[0].lo.x, 30000) && near(drawn[0].lo.y, 0)));

    PlotFrameSearch q;
    q.window = {{-1, 18000}, {60000, 40000}};
    q.reverse = true;
    const auto top = find_plot_frames(s, q);
    REQUIRE(top.size() == 2);
    CHECK(near(top[0].lo.x, 30000));
}

TEST_CASE("Sheets drawn with separate lines are found", "[plotframes]") {
    GeometryStore s;
    four_lines(s, 0, 0, 420, 297);
    four_lines(s, 500, 0, 420, 297);
    // A bottom edge in two pieces, and a table along it.
    s.add_line({1000, 0}, {1200, 0});
    s.add_line({1200, 0}, {1420, 0});
    s.add_line({1000, 0}, {1000, 297});
    s.add_line({1420, 0}, {1420, 297});
    s.add_line({1000, 297}, {1420, 297});
    s.add_line({1200, 0}, {1200, 50});
    s.add_line({1200, 50}, {1420, 50});
    const auto f = find(s);
    REQUIRE(f.size() == 3);
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(near(f[i].lo.x, 500.0 * static_cast<double>(i)));
        CHECK((near(f[i].width(), 420) && near(f[i].height(), 297)));
    }
}

TEST_CASE("Sheets that share their edges are found one by one", "[plotframes]") {
    GeometryStore s;
    SECTION("each drawn with its own lines") {
        for (int c = 0; c < 2; ++c) {
            for (int r = 0; r < 2; ++r) {
                four_lines(s, 420.0 * c, 297.0 * r, 420, 297);
            }
        }
    }
    SECTION("each a polyline") {
        for (int c = 0; c < 2; ++c) {
            for (int r = 0; r < 2; ++r) {
                outline(s, 420.0 * c, 297.0 * r, 420, 297);
            }
        }
        outline(s, 0, 0, 840, 594); // and a line around them all
    }
    const auto f = find(s);
    REQUIRE(f.size() == 4);
    CHECK((near(f[0].lo.x, 0) && near(f[0].lo.y, 297)));
    CHECK((near(f[3].lo.x, 420) && near(f[3].lo.y, 0)));
}

TEST_CASE("Sheets are found by the title block", "[plotframes]") {
    GeometryStore s;
    const std::uint16_t b = title_block(s);
    s.add_insert(b, {1000, 0}, 1, 1, 0, {}, {"D-02", "1:1"});
    s.add_insert(b, {0, 0}, 1, 1, 0, {}, {"D-01", "1:1"});
    s.add_insert(b, {3000, 0}, 1, 1, kHalfPi, {}, {"D-03", "1:1"}); // turned: a portrait sheet
    BlockDef other;
    other.name = "BOLT";
    other.content.circles.push_back({{0, 0}, 5000, {}});
    s.add_insert(s.add_block(other), {0, 0}, 1, 1, 0);

    const auto f = find(s, By::Block, "title*");
    REQUIRE(f.size() == 3);
    CHECK(frame_attribute(f[0], "dwg_no") == "D-01");
    CHECK(frame_attribute(f[1], "DWG_NO") == "D-02");
    CHECK(f[0].block == "TITLE_A3");
    CHECK((near(f[0].width(), 420) && near(f[0].height(), 297)));
    CHECK((near(f[2].width(), 297) && near(f[2].height(), 420)));
    CHECK(sheet_name_tag(f) == "DWG_NO");
    CHECK(find(s, By::Block, "NONE").empty());

    // Without a name, the same sheets.
    const auto any = find(s);
    REQUIRE(any.size() == 3);
    CHECK(frame_attribute(any[1], "DWG_NO") == "D-02");
}

TEST_CASE("A detail sheet at a much larger scale is not missed", "[plotframes]") {
    GeometryStore s;
    const std::uint16_t b = title_block(s);
    s.add_insert(b, {0, 0}, 100, 100, 0, {}, {"D-01", ""});
    s.add_insert(b, {50000, 0}, 2, 2, 0, {}, {"D-02", ""}); // 1:2 beside 1:100
    outline(s, 60000, 0, 4200, 2970);                       // 1:10, without a title block
    REQUIRE(find(s).size() == 3);
}

TEST_CASE("A title block inside another block is found", "[plotframes]") {
    GeometryStore s;
    const std::uint16_t b = title_block(s);
    BlockDef holder;
    holder.name = "SHEETS";
    holder.content.inserts.push_back(BlockInsert(InsertData(b, {100, 0}), {"X-1", ""}));
    s.add_insert(s.add_block(holder), {0, 50}, 2, 2, 0);
    const auto f = find(s, By::Block, "TITLE_A3");
    REQUIRE(f.size() == 1);
    CHECK((near(f[0].lo.x, 200) && near(f[0].lo.y, 50) && near(f[0].width(), 840)));
    CHECK(frame_attribute(f[0], "DWG_NO") == "X-1");
}

TEST_CASE("A title block without an outline is taken whole", "[plotframes]") {
    GeometryStore s;
    BlockDef def;
    def.name = "STRIP";
    def.base = {10, 10};
    def.content.lines.push_back({{10, 10}, {210, 10}, {}});
    def.content.lines.push_back({{10, 10}, {110, 60}, {}});
    s.add_insert(s.add_block(def), {500, 0}, 1, 1, 0);
    const auto f = find(s, By::Block, "STRIP");
    REQUIRE(f.size() == 1);
    CHECK((near(f[0].lo.x, 500) && near(f[0].lo.y, 0) && near(f[0].width(), 200) && near(f[0].height(), 50)));
}

TEST_CASE("Sheets are found by their layer, of any proportions", "[plotframes]") {
    GeometryStore s;
    Layer l;
    l.name = "Sheet Border";
    EntityProps p;
    p.layer = s.add_layer(l);
    outline(s, 0, 0, 500, 200, p);
    outline(s, 10, 10, 480, 180, p);
    outline(s, 600, 0, 500, 200, p);
    outline(s, 0, 1000, 420, 297); // on layer 0
    REQUIRE(find(s, By::Layer, "sheet*").size() == 2);
    EntityProps in_layout = p;
    in_layout.set_space(1);
    outline(s, 0, 0, 500, 200, in_layout);
    CHECK(find(s, By::Layer, "sheet*").size() == 2);
    PlotFrameSearch q;
    q.by = By::Layer;
    q.names = "sheet*";
    q.space = 1;
    CHECK(find_plot_frames(s, q).size() == 1);
    l.frozen = true;
    s.set_layer(p.layer, l);
    CHECK(find(s, By::Layer, "sheet*").empty());
}

TEST_CASE("A frame gives its paper and scale", "[plotframes]") {
    DrawingUnits mm;
    mm.insunits = 4;
    const auto match = [&](double w, double h, DrawingUnits u, const char* block = "") {
        return match_paper({{0, 0}, {w, h}, block, {}}, u);
    };
    auto m = match(420, 297, mm);
    REQUIRE(m);
    CHECK((m->paper.name == "ISO A3" && m->landscape && near(m->mm_per_unit, 1.0) && !m->border));
    m = match(59400, 84100, mm);
    REQUIRE(m);
    CHECK((m->paper.name == "ISO A1" && !m->landscape && near(m->mm_per_unit, 0.01)));
    // 594 x 420 is A2 at 1:1, also A4 at 1:2: the name decides, else full size.
    m = match(594, 420, mm);
    REQUIRE(m);
    CHECK(m->paper.name == "ISO A2");
    m = match(594, 420, mm, "Frame-A4");
    REQUIRE(m);
    CHECK((m->paper.name == "ISO A4" && near(m->mm_per_unit, 0.5)));
    // The border line of an A3 sheet: 20 mm at the filing side, 10 mm around.
    m = match(390, 277, mm);
    REQUIRE(m);
    CHECK((m->paper.name == "ISO A3" && m->border && near(m->shift_mm, 5.0)));
    DrawingUnits metres;
    metres.insunits = 6;
    m = match(84.1, 59.4, metres);
    REQUIRE(m);
    CHECK((m->paper.name == "ISO A1" && near(m->mm_per_unit, 10.0)));
    DrawingUnits inch;
    inch.insunits = 1;
    m = match(36 * 48, 24 * 48, inch); // ARCH D at 1/4" = 1'
    REQUIRE(m);
    CHECK((m->paper.name == "ARCH D" && near(m->mm_per_unit, 25.4 / 48)));
    m = match(17, 11, DrawingUnits{}); // no units: not millimetres, so inches
    REQUIRE(m);
    CHECK((m->paper.name == "ANSI B (Tabloid)" && near(m->mm_per_unit, 25.4)));
    CHECK_FALSE(match(500, 200, mm));
    CHECK_FALSE(match(0, 0, mm));
}

TEST_CASE("Paper is found by its short name", "[plotframes]") {
    const auto name = [](const char* n) {
        const PaperSize* p = find_paper(n, standard_papers());
        return p != nullptr ? p->name : std::string();
    };
    CHECK(name("a4") == "ISO A4");
    CHECK(name("ISO a0") == "ISO A0");
    CHECK(name("letter") == "ANSI A (Letter)");
    CHECK(name("ansi b") == "ANSI B (Tabloid)");
    CHECK(name("arch d") == "ARCH D");
    CHECK(name("legal") == "US Legal");
    CHECK(name("d").empty());
    CHECK(name("").empty());
}

TEST_CASE("A large drawing is searched quickly and gives its sheets", "[plotframes]") {
    GeometryStore s;
    for (int i = 0; i < 100000; ++i) {
        const double x = i % 400;
        const double y = (i / 400) % 290;
        s.add_line({x, y}, {x + 1, y});
        s.add_line({x, y}, {x, y + 1});
    }
    four_lines(s, -10, -2, 420, 297);
    const auto f = find(s);
    REQUIRE(f.size() == 1);
    CHECK(near(f[0].width(), 420));
}
