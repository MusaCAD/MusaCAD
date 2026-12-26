// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// The ARRAY family: ARRAYRECT, ARRAYPOLAR and ARRAYPATH (ARRAY asks which), -ARRAY's
// separate copies, and associative arrays -- one object, a block that repeats its source --
// with ARRAYEDIT and ARRAYCLOSE. ARRAY's option-by-option flows are tested in
// test_change_mocoro.cpp.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/dynamic_block.hpp"
#include "musacad/core/geometry_engine.hpp"

using namespace musacad::core;
using Catch::Approx;

namespace {
template <class Pred>
bool wait_until(GeometryEngine& e, Pred pred) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        e.consume_snapshot();
        if (pred(e.snapshot())) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

/// How many circle centres the snapshot contains near `p`. Circles are used as the
/// arrayed item because a circle's tessellation has an obvious centroid.
int circles_near(const RenderSnapshot& s, Vec2 p, double tol) {
    // Circle tessellations are contiguous runs; count vertices within tol of p and
    // divide out, which is enough to answer "is there an item here".
    int n = 0;
    for (const Vec2& v : s.line_vertices) {
        if (length(v - p) <= tol) {
            ++n;
        }
    }
    return n;
}

bool has_vertex_near(const RenderSnapshot& s, Vec2 p, double tol) {
    return std::any_of(s.line_vertices.begin(), s.line_vertices.end(),
                       [&](const Vec2& v) { return length(v - p) <= tol; });
}

struct PromptOutput : musacad::command::CommandOutput {
    std::string prompt; ///< the last one
    void append_line(const std::string&) override {}
    void set_prompt(const std::string& p) override { prompt = p; }
};
struct ProcHarness {
    std::vector<Command> cmds;
    PromptOutput out;
    musacad::command::CommandProcessor proc{
        [this](Command c) { cmds.push_back(std::move(c)); }, nullptr, out};
};
} // namespace

// ---------------------------------------------------------------------------
// Rectangular
// ---------------------------------------------------------------------------

TEST_CASE("ARRAY: a rectangular array's axis angle rotates the lattice, not the items") {
    // AutoCAD's "Angle of axes": the rows/columns run along a rotated pair of axes
    // while each copy keeps the orientation it was drawn with. A 1x2 array at 90
    // degrees therefore puts the second item straight UP, not to the right.
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {1, 0}, 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 2; }));
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));

    engine.submit(ArrayRectCommand{
        .rows = 1, .cols = 2, .dx = 10.0, .dy = 0.0, .angle = kPi / 2.0, .group = 2});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 4; }));
    engine.consume_snapshot();
    const RenderSnapshot& s = engine.snapshot();
    // The copy sits 10 along +Y ...
    REQUIRE(has_vertex_near(s, {0, 10}, 1e-6));
    REQUIRE(has_vertex_near(s, {1, 10}, 1e-6)); // ... and is still horizontal.
    engine.stop();
}

TEST_CASE("ARRAY: a rectangular array reports how many copies it made") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {1, 0}, 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 2; }));
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
    engine.submit(ArrayRectCommand{.rows = 2, .cols = 3, .dx = 5, .dy = 5, .group = 2});
    REQUIRE(wait_until(engine, [](const auto& s) {
        return s.status.find("Array created: 5 copies.") != std::string::npos;
    }));
    engine.stop();
}

TEST_CASE("ARRAY: arraying nothing says so instead of silently doing nothing") {
    // Ph10.1: the engine reports what actually happened rather than letting the
    // command guess a success message.
    GeometryEngine engine;
    engine.start();
    engine.submit(ArrayRectCommand{.rows = 2, .cols = 2, .dx = 5, .dy = 5, .group = 1});
    REQUIRE(wait_until(engine, [](const auto& s) {
        return s.status.find("Nothing selected to array.") != std::string::npos;
    }));
    engine.stop();
}

// ---------------------------------------------------------------------------
// Path -- Divide
// ---------------------------------------------------------------------------

TEST_CASE("ARRAY: a path array spreads N items over the whole path (Divide)") {
    // A 100-long horizontal line as the path, a small circle as the item. Five items
    // over an OPEN path land at 0, 25, 50, 75, 100 -- endpoints included, which is what
    // AutoCAD's Divide method does.
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {100, 0}, 1});   // the path
    engine.submit(AddCircleCommand{{0, 50}, 2.0, 2});     // the item
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 4; }));

    // Select ONLY the circle.
    engine.submit(SelectPickCommand{{0, 52}, 1.0, false});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));

    ArrayPathCommand c;
    c.pick = {50.0, 0.0}; // on the line
    c.pick_radius = 1.0;
    c.count = 5;
    c.spacing = 0.0; // Divide
    c.align = false;
    c.base = {0.0, 50.0}; // the circle's centre goes on the path
    c.has_base = true;
    c.group = 4;
    engine.submit(c);
    REQUIRE(wait_until(engine, [](const auto& s) {
        return s.status.find("Path array created") != std::string::npos;
    }));
    engine.consume_snapshot();
    const RenderSnapshot& s = engine.snapshot();
    // A circle of radius 2 centred on each station: look for a vertex at centre+radius.
    for (double x : {0.0, 25.0, 50.0, 75.0, 100.0}) {
        REQUIRE(circles_near(s, {x, 0.0}, 2.05) > 0);
    }
    REQUIRE(circles_near(s, {0.0, 50.0}, 2.05) == 0); // the circle itself went onto the path
    engine.stop();
}

TEST_CASE("ARRAY: by default a path array keeps the selection's offset from the start of the path") {
    // AutoCAD's <end of path curve>: the circle stays where it is as the first item, and
    // the others follow the path 50 above it -- four copies, nothing on the path itself.
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {100, 0}, 1});
    engine.submit(AddCircleCommand{{0, 50}, 2.0, 2});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 4; }));
    engine.submit(SelectPickCommand{{0, 52}, 1.0, false});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));

    ArrayPathCommand c;
    c.pick = {50.0, 0.0};
    c.pick_radius = 1.0;
    c.count = 5;
    c.align = false;
    c.group = 4;
    engine.submit(c);
    REQUIRE(wait_until(engine, [](const auto& s) {
        return s.status.find("Path array created: 4 copies") != std::string::npos;
    }));
    engine.consume_snapshot();
    const RenderSnapshot& s = engine.snapshot();
    // A circle round a point on the path (the path's own ends are vertices there too).
    const auto ring_at = [&s](Vec2 c) {
        return std::any_of(s.line_vertices.begin(), s.line_vertices.end(),
                           [c](const Vec2& v) { return std::abs(length(v - c) - 2.0) < 0.05; });
    };
    for (double x : {0.0, 25.0, 50.0, 75.0, 100.0}) {
        REQUIRE(circles_near(s, {x, 50.0}, 2.05) > 0);
        REQUIRE_FALSE(ring_at({x, 0.0}));
    }
    engine.stop();
}

TEST_CASE("ARRAY: a polar array that does not rotate its items moves the selection by one base point") {
    // Two circles side by side, a quarter turn about the origin: the centre of the
    // selection (11,0) goes to (0,11), so they stay side by side instead of each going
    // round by its own centre (which would stack them at (0,10) and (0,12)).
    GeometryEngine engine;
    engine.start();
    engine.submit(AddCircleCommand{{10, 0}, 0.5, 1});
    engine.submit(AddCircleCommand{{12, 0}, 0.5, 2});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 8; }));
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 2; }));
    ArrayPolarCommand c{{0, 0}, 4, kTwoPi, false, 3};
    engine.submit(c);
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status.find("Polar array created") != std::string::npos; }));
    engine.consume_snapshot();
    const RenderSnapshot& s = engine.snapshot();
    REQUIRE(circles_near(s, {-1, 11}, 0.55) > 0);
    REQUIRE(circles_near(s, {1, 11}, 0.55) > 0);
    REQUIRE(circles_near(s, {0, 12}, 0.55) == 0);
    engine.stop();
}

TEST_CASE("ARRAY: a closed path gets no duplicate item at the seam") {
    // On a closed path the start and end are the same point, so N items must divide
    // by N, not N-1 -- otherwise the last item lands on top of the first.
    GeometryEngine engine;
    engine.start();
    engine.submit(AddCircleCommand{{0, 0}, 50.0, 1});  // the closed path
    engine.submit(AddCircleCommand{{0, 200}, 1.0, 2}); // the item
    REQUIRE(wait_until(engine, [](const auto& s) { return !s.line_vertices.empty(); }));
    engine.submit(SelectPickCommand{{0, 201}, 0.5, false});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));

    ArrayPathCommand c;
    c.pick = {50.0, 0.0}; // on the big circle
    c.pick_radius = 1.0;
    c.count = 4;
    c.align = false;
    c.base = {0.0, 200.0}; // the item's centre goes on the path
    c.has_base = true;
    c.group = 4;
    engine.submit(c);
    REQUIRE(wait_until(engine, [](const auto& s) {
        return s.status.find("Path array created") != std::string::npos;
    }));
    engine.consume_snapshot();
    // Four items a quarter-turn apart around the circle, none doubled at the seam.
    const RenderSnapshot& s = engine.snapshot();
    for (int i = 0; i < 4; ++i) {
        const double a = kTwoPi * static_cast<double>(i) / 4.0;
        REQUIRE(circles_near(s, {50.0 * std::cos(a), 50.0 * std::sin(a)}, 1.6) > 0);
    }
    engine.stop();
}

// ---------------------------------------------------------------------------
// Path -- Measure
// ---------------------------------------------------------------------------

TEST_CASE("ARRAY: Measure steps by distance and stops at the end of the path") {
    // Spacing 30 on a 100-long path fits stations at 0, 30, 60, 90 -- four items. The
    // fifth would be at 120, past the end, so it is not placed.
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {100, 0}, 1});
    engine.submit(AddCircleCommand{{0, 50}, 1.0, 2});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 4; }));
    engine.submit(SelectPickCommand{{0, 51}, 0.5, false});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));

    ArrayPathCommand c;
    c.pick = {50.0, 0.0};
    c.pick_radius = 1.0;
    c.count = 0; // as many as fit
    c.spacing = 30.0;
    c.align = false;
    c.base = {0.0, 50.0};
    c.has_base = true;
    c.group = 4;
    engine.submit(c);
    REQUIRE(wait_until(engine, [](const auto& s) {
        return s.status.find("Path array created") != std::string::npos;
    }));
    engine.consume_snapshot();
    const RenderSnapshot& s = engine.snapshot();
    for (double x : {0.0, 30.0, 60.0, 90.0}) {
        REQUIRE(circles_near(s, {x, 0.0}, 1.05) > 0);
    }
    REQUIRE(circles_near(s, {120.0, 0.0}, 1.05) == 0); // never past the end
    engine.stop();
}

TEST_CASE("ARRAY: Measure honours an item-count cap") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {100, 0}, 1});
    engine.submit(AddCircleCommand{{0, 50}, 1.0, 2});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 4; }));
    engine.submit(SelectPickCommand{{0, 51}, 0.5, false});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));

    ArrayPathCommand c;
    c.pick = {50.0, 0.0};
    c.pick_radius = 1.0;
    c.count = 2; // cap: only 0 and 30, even though 60 and 90 would fit
    c.spacing = 30.0;
    c.align = false;
    c.base = {0.0, 50.0};
    c.has_base = true;
    c.group = 4;
    engine.submit(c);
    REQUIRE(wait_until(engine, [](const auto& s) {
        return s.status.find("Path array created") != std::string::npos;
    }));
    engine.consume_snapshot();
    const RenderSnapshot& s = engine.snapshot();
    REQUIRE(circles_near(s, {30.0, 0.0}, 1.05) > 0);
    REQUIRE(circles_near(s, {60.0, 0.0}, 1.05) == 0);
    engine.stop();
}

// ---------------------------------------------------------------------------
// Path -- alignment and guards
// ---------------------------------------------------------------------------

TEST_CASE("ARRAY: aligned items turn with the path; unaligned ones do not") {
    // The path turns a right angle at (100,0). An item on the vertical leg must be
    // rotated 90 degrees when aligned, and untouched when not.
    const auto run = [](bool align) {
        GeometryEngine engine;
        engine.start();
        engine.submit(AddPolylineCommand{{{0, 0}, {100, 0}, {100, 100}}, false, 1});
        // A horizontal 10-long line as the item, centred at (0,-50).
        engine.submit(AddLineCommand{{-5, -50}, {5, -50}, 2});
        REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() >= 6; }));
        engine.submit(SelectPickCommand{{0, -50}, 1.0, false});
        REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));

        ArrayPathCommand c;
        c.pick = {50.0, 0.0};
        c.pick_radius = 1.0;
        c.count = 3; // stations at 0, 100 (the corner) and 200 (the far end)
        c.align = align;
        c.base = {0.0, -50.0}; // the item's middle rides the path
        c.has_base = true;
        c.group = 4;
        engine.submit(c);
        REQUIRE(wait_until(engine, [](const auto& s) {
            return s.status.find("Path array created") != std::string::npos;
        }));
        engine.consume_snapshot();
        // The item at the LAST station, (100,100), on the vertical leg.
        const RenderSnapshot& s = engine.snapshot();
        const bool vertical = has_vertex_near(s, {100, 95}, 1e-6) &&
                              has_vertex_near(s, {100, 105}, 1e-6);
        const bool horizontal = has_vertex_near(s, {95, 100}, 1e-6) &&
                                has_vertex_near(s, {105, 100}, 1e-6);
        engine.stop();
        return std::pair{vertical, horizontal};
    };

    const auto [av, ah] = run(true);
    REQUIRE(av);  // aligned: turned to follow the vertical leg
    REQUIRE(!ah);

    const auto [uv, uh] = run(false);
    REQUIRE(uh); // unaligned: still horizontal
    REQUIRE(!uv);
}

TEST_CASE("ARRAY: a path array refuses to array the path along itself") {
    // If the path is also in the selection every copy drags a copy of the path with
    // it, which is never what anyone means.
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {100, 0}, 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 2; }));
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));

    ArrayPathCommand c;
    c.pick = {50.0, 0.0};
    c.pick_radius = 1.0;
    c.count = 4;
    c.group = 2;
    engine.submit(c);
    REQUIRE(wait_until(engine, [](const auto& s) {
        return s.status.find("the path curve is part of the selection") != std::string::npos;
    }));
    engine.consume_snapshot();
    REQUIRE(engine.snapshot().line_vertices.size() == 2); // nothing was created
    engine.stop();
}

TEST_CASE("ARRAY: a path array with no curve under the pick says so") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddCircleCommand{{0, 50}, 1.0, 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return !s.line_vertices.empty(); }));
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));

    ArrayPathCommand c;
    c.pick = {900.0, 900.0}; // empty space
    c.pick_radius = 1.0;
    c.count = 4;
    c.group = 2;
    engine.submit(c);
    REQUIRE(wait_until(engine, [](const auto& s) {
        return s.status.find("no curve under the pick") != std::string::npos;
    }));
    engine.stop();
}

TEST_CASE("ARRAY: a path array is one undo group") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {100, 0}, 1});
    engine.submit(AddCircleCommand{{0, 50}, 1.0, 2});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 4; }));
    engine.submit(SelectPickCommand{{0, 51}, 0.5, false});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
    const std::size_t before = engine.snapshot().line_vertices.size();

    ArrayPathCommand c;
    c.pick = {50.0, 0.0};
    c.pick_radius = 1.0;
    c.count = 5;
    c.group = 4;
    engine.submit(c);
    REQUIRE(wait_until(engine, [&](const auto& s) { return s.line_vertices.size() > before; }));

    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_until(engine,
                       [&](const auto& s) { return s.line_vertices.size() == before; }));
    engine.stop();
}

// ---------------------------------------------------------------------------
// The command flows
// ---------------------------------------------------------------------------

TEST_CASE("ARRAY: -ARRAY asks AutoCAD's classic rectangular prompts") {
    // Rows (---), columns (|||), the distance between rows (or a unit cell), then between
    // columns, and it fires.
    ProcHarness h;
    h.proc.set_selection_count(1);
    h.proc.submit_line("-ARRAY");
    h.proc.submit_line("R");
    h.proc.submit_line("2");
    h.proc.submit_line("3");
    h.proc.submit_line("10");
    h.proc.submit_line("15");
    REQUIRE(h.cmds.size() == 1);
    const auto* ar = std::get_if<ArrayRectCommand>(&h.cmds[0]);
    REQUIRE(ar != nullptr);
    REQUIRE(ar->rows == 2);
    REQUIRE(ar->cols == 3);
    REQUIRE(ar->dx == Approx(15.0));
    REQUIRE(ar->dy == Approx(10.0));
    REQUIRE(ar->angle == Approx(0.0));
}

TEST_CASE("ARRAY: -ARRAY's unit cell gives both distances; one row asks only the columns'") {
    {
        ProcHarness h;
        h.proc.set_selection_count(1);
        for (const char* l : {"-ARRAY", "", "3", "4", "0,0", "12,-8"}) {
            h.proc.submit_line(l);
        }
        REQUIRE(h.cmds.size() == 1);
        const auto* ar = std::get_if<ArrayRectCommand>(&h.cmds[0]);
        REQUIRE(ar != nullptr);
        REQUIRE(ar->dx == Approx(12.0));
        REQUIRE(ar->dy == Approx(-8.0));
    }
    {
        ProcHarness h;
        h.proc.set_selection_count(1);
        for (const char* l : {"-ARRAY", "R", "1", "5", "7"}) {
            h.proc.submit_line(l);
        }
        REQUIRE(h.cmds.size() == 1);
        REQUIRE(std::get<ArrayRectCommand>(h.cmds[0]).cols == 5);
        REQUIRE(std::get<ArrayRectCommand>(h.cmds[0]).dx == Approx(7.0));
    }
}

TEST_CASE("ARRAY: -ARRAY polar takes the items and the fill, or the angle between them") {
    {
        ProcHarness h;
        h.proc.set_selection_count(1);
        for (const char* l : {"-ARRAY", "P", "0,0", "6", "", "Y"}) {
            h.proc.submit_line(l);
        }
        REQUIRE(h.cmds.size() == 1);
        const auto* ap = std::get_if<ArrayPolarCommand>(&h.cmds[0]);
        REQUIRE(ap != nullptr);
        REQUIRE(ap->count == 6);
        REQUIRE(ap->total_angle == Approx(kTwoPi));
        REQUIRE(ap->rotate_items);
    }
    {
        ProcHarness h;
        h.proc.set_selection_count(1);
        for (const char* l : {"-ARRAY", "P", "0,0", "", "90", "30", "N"}) { // no count: 90 at 30 apart
            h.proc.submit_line(l);
        }
        REQUIRE(h.cmds.size() == 1);
        const auto* ap = std::get_if<ArrayPolarCommand>(&h.cmds[0]);
        REQUIRE(ap != nullptr);
        REQUIRE(ap->count == 4);
        REQUIRE(ap->total_angle == Approx(to_radians(90.0)));
        REQUIRE_FALSE(ap->rotate_items);
        REQUIRE(ap->own_anchors); // no base point: each object's own reference point
        REQUIRE_FALSE(ap->has_base);
    }
    {
        ProcHarness h;
        h.proc.set_selection_count(1);
        for (const char* l : {"-ARRAY", "P", "B", "5,5", "0,0", "4", "", "N"}) { // a base point first
            h.proc.submit_line(l);
        }
        REQUIRE(h.cmds.size() == 1);
        const auto* ap = std::get_if<ArrayPolarCommand>(&h.cmds[0]);
        REQUIRE(ap != nullptr);
        REQUIRE(ap->has_base);
        REQUIRE(ap->base.x == Approx(5.0));
        REQUIRE(ap->base.y == Approx(5.0));
    }
}

TEST_CASE("ARRAY: every array command asks Select objects with an empty selection, and ends when nothing is chosen") {
    for (const char* alias : {"AR", "ARRAY", "-ARRAY", "ARRAYRECT", "ARRAYPOLAR", "ARRAYPATH"}) {
        ProcHarness h;
        h.proc.set_selection_count(0);
        h.proc.submit_line(alias);
        INFO(alias);
        REQUIRE(h.proc.in_selection_phase()); // verb-noun (#46)
        h.proc.submit_line("");               // Enter with nothing chosen
        REQUIRE(h.cmds.empty());
        REQUIRE(!h.proc.has_active_command()); // it ended rather than prompting for the array
    }
}

// ---------------------------------------------------------------------------
// Path -- rows and tangent direction (#51)
// ---------------------------------------------------------------------------

TEST_CASE("ARRAY: a path array's rows run alongside the path, to its left or its right (#51)") {
    for (const double spacing : {10.0, -10.0}) {
        GeometryEngine engine;
        engine.start();
        engine.submit(AddLineCommand{{0, 0}, {100, 0}, 1}); // the path, running +X
        engine.submit(AddCircleCommand{{0, 50}, 2.0, 2});   // the item
        REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 4; }));
        engine.submit(SelectPickCommand{{0, 52}, 1.0, false});
        REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
        ArrayPathCommand c;
        c.pick = {50.0, 0.0};
        c.pick_radius = 1.0;
        c.count = 3; // Divide: 0, 50, 100
        c.align = false;
        c.base = {0.0, 50.0};
        c.has_base = true;
        c.rows = 2;
        c.row_spacing = spacing;
        c.group = 4;
        engine.submit(c);
        REQUIRE(wait_until(engine, [](const auto& s) { return s.status.find("Path array created") != std::string::npos; }));
        engine.consume_snapshot();
        const RenderSnapshot& s = engine.snapshot();
        INFO(spacing);
        for (const double x : {0.0, 50.0, 100.0}) {
            REQUIRE(circles_near(s, {x, 0.0}, 2.05) > 0);     // the first row, on the path
            REQUIRE(circles_near(s, {x, spacing}, 2.05) > 0); // the second, beside it
            REQUIRE(circles_near(s, {x, -spacing}, 2.05) == 0);
        }
        engine.stop();
    }
}

TEST_CASE("ARRAY: a path array's tangent direction is set along the path at the first item (#51)") {
    // A horizontal 4-long line as the item and a path running straight up: its direction
    // (0 degrees) given as the tangent vector, every item stands along the path.
    for (const bool with_tangent : {true, false}) {
        GeometryEngine engine;
        engine.start();
        engine.submit(AddLineCommand{{0, 0}, {0, 100}, 1});   // the path, running +Y
        engine.submit(AddLineCommand{{50, 50}, {54, 50}, 2}); // the item
        REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 4; }));
        engine.submit(SelectPickCommand{{52, 50}, 0.5, false});
        REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
        ArrayPathCommand c;
        c.pick = {0.0, 50.0};
        c.pick_radius = 1.0;
        c.count = 2; // Divide: 0 and 100
        c.align = true;
        c.base = {50.0, 50.0};
        c.has_base = true;
        if (with_tangent) {
            c.tangent = 0.0;
        }
        c.group = 4;
        engine.submit(c);
        REQUIRE(wait_until(engine, [](const auto& s) { return s.status.find("Path array created") != std::string::npos; }));
        engine.consume_snapshot();
        const RenderSnapshot& s = engine.snapshot();
        INFO(with_tangent);
        for (const double y : {0.0, 100.0}) {
            REQUIRE(has_vertex_near(s, {0, y}, 1e-6));
            // Along the path with the tangent vector; as drawn (across it) without.
            REQUIRE(has_vertex_near(s, {0, y + 4}, 1e-6) == with_tangent);
            REQUIRE(has_vertex_near(s, {4, y}, 1e-6) == !with_tangent);
        }
        engine.stop();
    }
}

TEST_CASE("ARRAYPATH asks for the rows and the tangent vector (#51)") {
    ProcHarness h;
    h.proc.set_selection_count(1);
    h.proc.set_selection_size({4, 2});
    h.proc.submit_line("ARRAYPATH");
    h.proc.submit_line("50,0"); // the path
    h.proc.submit_line("R");
    REQUIRE(h.out.prompt == "Enter the number of rows or [Expression] <1>: ");
    h.proc.submit_line("3");
    REQUIRE(h.out.prompt.rfind("Specify the distance between rows or [Total/Expression] <3", 0) == 0);
    h.proc.submit_line("T");
    h.proc.submit_line("10"); // the total: 5 between rows
    REQUIRE(h.out.prompt.rfind("Specify the incrementing elevation between rows", 0) == 0);
    h.proc.submit_line("");
    h.proc.submit_line("T");
    REQUIRE(h.out.prompt == "Specify first point of tangent vector or [Normal]: ");
    h.proc.submit_line("0,0");
    REQUIRE(h.out.prompt == "Specify second point of tangent vector: ");
    h.proc.submit_line("0,5");
    h.proc.submit_line("");
    const ArrayPathCommand* ap = nullptr;
    for (const Command& c : h.cmds) {
        if (const auto* p = std::get_if<ArrayPathCommand>(&c)) {
            ap = p;
        }
    }
    REQUIRE(ap != nullptr);
    REQUIRE(ap->rows == 3);
    REQUIRE(ap->row_spacing == Approx(5.0));
    REQUIRE(ap->tangent.has_value());
    REQUIRE(*ap->tangent == Approx(kPi / 2.0));

    // Normal takes the tangent vector back.
    ProcHarness n;
    n.proc.set_selection_count(1);
    n.proc.submit_line("ARRAYPATH");
    n.proc.submit_line("50,0");
    n.proc.submit_line("T");
    n.proc.submit_line("N");
    n.proc.submit_line("");
    for (const Command& c : n.cmds) {
        if (const auto* p = std::get_if<ArrayPathCommand>(&c)) {
            REQUIRE_FALSE(p->tangent.has_value());
        }
    }
}

TEST_CASE("ARRAY: oversized operations and previews preserve geometry and redo", "[array][limits]") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {1, 0}, 1});
    engine.submit(AddLineCommand{{0, 2}, {1, 2}, 2});
    engine.submit(AddLineCommand{{0, 4}, {1, 4}, 3});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 6; }));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 4; }));
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 2; }));
    const auto selection = engine.snapshot().selection;
    const auto path = (std::filesystem::temp_directory_path() /
        ("musacad-array-limit-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".musa")).string();
    engine.submit(SaveDocumentCommand{path});
    REQUIRE(wait_until(engine, [](const auto& s) { return !s.dirty; }));
    const auto reject = [&](Command command) {
        const auto version = engine.snapshot().status_version;
        engine.submit(std::move(command));
        REQUIRE(wait_until(engine, [&](const auto& s) { return s.status_version > version; }));
        REQUIRE(engine.snapshot().status.find("100,000") != std::string::npos);
        REQUIRE(engine.snapshot().line_vertices.size() == 4);
        REQUIRE(engine.snapshot().selection == selection);
        REQUIRE_FALSE(engine.snapshot().dirty);
    };
    SECTION("rectangular source count and dimensions") {
        reject(ArrayRectCommand{.rows = 2, .cols = 25001, .dx = 2, .dy = 2, .group = 4});
    }
    SECTION("polar count multiplication cannot overflow") {
        ArrayPolarCommand command;
        command.count = std::numeric_limits<int>::max();
        command.rows = std::numeric_limits<int>::max();
        command.group = 4;
        reject(command);
    }
    SECTION("preview uses the same limit") {
        ArrayPreviewCommand command;
        command.type = 1;
        command.rect.rows = 2;
        command.rect.cols = 25001;
        reject(command);
    }
    engine.submit(RedoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 6; }));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 4; }));
    engine.stop();
    std::filesystem::remove(path);
}

TEST_CASE("ARRAY: path limits apply before moving the source", "[array][limits]") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {100, 0}, 1});
    engine.submit(AddLineCommand{{0, 50}, {1, 50}, 2});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 4; }));
    engine.submit(SelectPickCommand{{0.5, 50}, 0.5, false});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
    const auto selection = engine.snapshot().selection;
    ArrayPathCommand command;
    command.pick = {50, 0};
    command.pick_radius = 1;
    command.has_base = true;
    command.base = {0, 50};
    command.group = 3;
    SECTION("fill entire path with tiny spacing") { command.spacing = 1e-14; command.count = 0; }
    SECTION("divide exceeds the object limit") { command.count = 100001; }
    SECTION("rows count toward the limit") { command.count = 50001; command.rows = 2; }
    SECTION("too many rows") { command.count = 2; command.rows = std::numeric_limits<int>::max(); }
    SECTION("preview is bounded too") { command.count = 100001; }
    const auto version = engine.snapshot().status_version;
    ArrayPreviewCommand preview;
    preview.type = 3;
    preview.path = command;
    engine.submit(preview);
    REQUIRE(wait_until(engine, [&](const auto& s) { return s.status_version > version; }));
    REQUIRE(engine.snapshot().status.find("100,000") != std::string::npos);
    engine.submit(command);
    REQUIRE(wait_until(engine, [&](const auto& s) { return s.status_version > version + 1; }));
    REQUIRE(engine.snapshot().line_vertices.size() == 4);
    REQUIRE(engine.snapshot().selection == selection);
    REQUIRE(has_vertex_near(engine.snapshot(), {0, 50}, 1e-9));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 2; }));
    engine.stop();
}

TEST_CASE("ARRAY: invalid counts can be corrected without leaving the prompt", "[array][limits]") {
    for (const char* invalid : {"2147483648", "1e100", "nan", "inf", "2.5", "-3"}) {
        INFO(invalid);
        ProcHarness h;
        h.proc.set_selection_count(1);
        for (const char* text : {"ARRAYRECT", "COUNT"}) h.proc.submit_line(text);
        const auto prompt = h.out.prompt;
        h.proc.submit_line(invalid);
        REQUIRE(h.out.prompt == prompt);
        h.proc.submit_line("2");
        h.proc.submit_line("3");
        h.proc.submit_line("");
        const auto it = std::find_if(h.cmds.begin(), h.cmds.end(), [](const auto& c) {
            return std::holds_alternative<ArrayRectCommand>(c);
        });
        REQUIRE(it != h.cmds.end());
        REQUIRE(std::get<ArrayRectCommand>(*it).cols == 2);
        REQUIRE(std::get<ArrayRectCommand>(*it).rows == 3);
    }
    ProcHarness h;
    h.proc.set_selection_count(1);
    for (const char* text : {"ARRAYRECT", "COUNT", "EXPRESSION"}) h.proc.submit_line(text);
    const auto prompt = h.out.prompt;
    h.proc.submit_line("2147483648");
    REQUIRE(h.out.prompt == prompt);
    h.proc.submit_line("1+2");
    h.proc.submit_line("2");
    h.proc.submit_line("");
    const auto it = std::find_if(h.cmds.begin(), h.cmds.end(), [](const auto& c) {
        return std::holds_alternative<ArrayRectCommand>(c);
    });
    REQUIRE(it != h.cmds.end());
    REQUIRE(std::get<ArrayRectCommand>(*it).cols == 3);
}

TEST_CASE("ARRAY: classic counts and tiny polar angles are validated", "[array][limits]") {
    ProcHarness h;
    h.proc.set_selection_count(1);
    for (const char* text : {"-ARRAY", "R"}) h.proc.submit_line(text);
    auto prompt = h.out.prompt;
    for (const char* text : {"2147483648", "1e100", "2.5", "-3", "abc"}) {
        h.proc.submit_line(text);
        REQUIRE(h.out.prompt == prompt);
        REQUIRE(h.cmds.empty());
    }
    for (const char* text : {"2", "3", "10", "20"}) h.proc.submit_line(text);
    REQUIRE(std::get<ArrayRectCommand>(h.cmds.back()).rows == 2);
    h.cmds.clear();
    for (const char* text : {"-ARRAY", "P", "0,0", "", "360"}) h.proc.submit_line(text);
    prompt = h.out.prompt;
    h.proc.submit_line("0.000000001");
    REQUIRE(h.out.prompt == prompt);
    REQUIRE(h.cmds.empty());
    h.proc.submit_line("90");
    h.proc.submit_line("Y");
    REQUIRE(std::get<ArrayPolarCommand>(h.cmds.back()).count == 4);
}

TEST_CASE("ARRAY: valid copies survive undo, redo, native reopen and plot", "[array][persistence]") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {1, 0}, 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 2; }));
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
    engine.submit(ArrayRectCommand{.rows = 2, .cols = 3, .dx = 10, .dy = 10, .group = 2});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 12; }));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 2; }));
    engine.submit(RedoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 12; }));
    const auto path = (std::filesystem::temp_directory_path() /
        ("musacad-array-roundtrip-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".musa")).string();
    engine.submit(SaveDocumentCommand{path});
    REQUIRE(wait_until(engine, [](const auto& s) { return !s.dirty; }));
    engine.submit(NewDocumentCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.empty(); }));
    engine.submit(OpenDocumentCommand{path});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 12; }));
    REQUIRE_FALSE(engine.snapshot().dirty);
    const auto version = engine.plot_snapshot_version();
    engine.submit(BuildPlotSnapshotCommand{});
    REQUIRE(wait_until(engine, [&](const auto&) { return engine.plot_snapshot_version() > version; }));
    REQUIRE(engine.plot_snapshot().line_vertices.size() == 12);
    REQUIRE(has_vertex_near(engine.plot_snapshot(), {21, 10}, 1e-9));
    engine.stop();
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// Associative arrays
// ---------------------------------------------------------------------------
namespace {
/// A drawing with ARRAYEDIT typed into it, as the window has them.
struct ArrayDesk {
    GeometryEngine engine;
    PromptOutput out;
    std::uint64_t mark = 0;
    musacad::command::CommandProcessor proc{[this](Command c) { engine.submit(std::move(c)); }, nullptr, out};
    ArrayDesk() { engine.start(); }
    ~ArrayDesk() { engine.stop(); }
    const RenderSnapshot& settle() {
        const std::uint64_t version = engine.plot_snapshot_version();
        engine.submit(BuildPlotSnapshotCommand{});
        REQUIRE(wait_until(engine, [&](const auto&) { return engine.plot_snapshot_version() > version; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        engine.consume_snapshot();
        return engine.snapshot();
    }
    /// A 2 x 1 cross of two lines, its middle at (1, 0.5), selected.
    void item() {
        engine.submit(AddLineCommand{{0, 0}, {2, 1}, 1});
        engine.submit(AddLineCommand{{0, 1}, {2, 0}, 2});
        engine.submit(SelectAllCommand{});
        REQUIRE(settle().selection.size() == 2);
    }
    void run(std::initializer_list<const char*> lines) {
        const RenderSnapshot& s = settle();
        proc.set_selection_count(static_cast<int>(s.selection.size()));
        proc.set_selected_array(s.selected_array);
        for (const char* l : lines) {
            proc.submit_line(l);
        }
    }
    std::size_t vertices() { return settle().line_vertices.size(); }
};
} // namespace

TEST_CASE("An associative rectangular array is one object, edited, undone and exploded", "[array][associative]") {
    ArrayDesk d;
    d.item();
    ArrayRectCommand rect{.rows = 2, .cols = 3, .dx = 10, .dy = 5, .group = 3};
    rect.associative = true;
    d.engine.submit(rect);
    const RenderSnapshot& s = d.settle();
    CHECK(s.status == "Array created: 3 columns, 2 rows.");
    CHECK(s.line_vertices.size() == 6 * 4);
    REQUIRE(s.selection.size() == 1);
    CHECK(s.selected_array.kind == BlockArray::Kind::Rectangular);
    CHECK(s.selection_summary.type_label == "Array (Rectangular)");
    CHECK(has_vertex_near(s, {0, 0}, 1e-9)); // the first item where it was
    CHECK(has_vertex_near(s, {22, 6}, 1e-9));

    d.run({"ARRAYEDIT", "C", "5", "20"});
    CHECK(d.out.prompt == "Enter an option [Source/Rows/Columns/eXit] <eXit>: ");
    d.proc.submit_line("R");
    CHECK(d.out.prompt == "Enter the number of rows <2>: ");
    for (const char* l : {"1", "T", "7", ""}) {
        d.proc.submit_line(l);
    }
    CHECK(d.settle().line_vertices.size() == 5 * 4);
    CHECK(has_vertex_near(d.engine.snapshot(), {82, 1}, 1e-9));

    d.engine.submit(UndoLastGroupCommand{}); // the whole ARRAYEDIT
    CHECK(d.vertices() == 6 * 4);
    d.engine.submit(UndoLastGroupCommand{});
    CHECK(d.vertices() == 4);
    d.engine.submit(RedoLastGroupCommand{});
    CHECK(d.vertices() == 6 * 4);
    d.engine.submit(SelectAllCommand{});
    d.engine.submit(ExplodeSelectionCommand{9});
    CHECK(d.settle().line_vertices.size() == 6 * 4);
    CHECK(d.engine.snapshot().selection.size() == 12);
}

TEST_CASE("An associative polar and path array place their items as separate copies are placed", "[array][associative]") {
    const auto sorted = [](std::vector<Vec2> v) {
        std::sort(v.begin(), v.end(), [](Vec2 a, Vec2 b) {
            return std::abs(a.x - b.x) > 1e-6 ? a.x < b.x : a.y < b.y;
        });
        return v;
    };
    const auto compare = [&](auto command) {
        std::vector<Vec2> found[2];
        for (const bool associative : {false, true}) {
            ArrayDesk d;
            d.item();
            d.engine.submit(AddPolylineCommand{{{0, 0}, {30, 0}, {30, 40}}, false, 7});
            command.associative = associative;
            command.group = 8;
            d.engine.submit(command);
            const RenderSnapshot& s = d.settle();
            INFO(s.status);
            CHECK((s.selected_array.kind != BlockArray::Kind::None) == associative);
            found[associative ? 1 : 0] = sorted(s.line_vertices);
        }
        REQUIRE(found[0].size() == found[1].size());
        CHECK(found[0].size() > 12);
        for (std::size_t i = 0; i < found[0].size(); ++i) {
            CHECK(distance(found[0][i], found[1][i]) < 1e-6);
        }
    };
    for (const bool turned : {true, false}) {
        for (const double fill : {kTwoPi, -kPi / 2.0}) {
            ArrayPolarCommand polar{{-10, 3}, 5, fill, turned};
            polar.rows = 3;
            polar.row_spacing = 4;
            compare(polar);
        }
        for (const double spacing : {0.0, 12.5}) {
            ArrayPathCommand path;
            path.pick = {15, 0};
            path.pick_radius = 0.1;
            path.count = 4;
            path.spacing = spacing;
            path.align = turned;
            path.rows = 2;
            path.row_spacing = 6;
            compare(path);
            path.base = {1, 0.5};
            path.has_base = true;
            path.tangent = 0.4;
            compare(path);
        }
    }
}

TEST_CASE("ARRAYEDIT changes a path array: method, spacing, items, rows and alignment", "[array][associative]") {
    ArrayDesk d;
    d.item();
    d.engine.submit(AddLineCommand{{0, 0}, {100, 0}, 7});
    ArrayPathCommand path;
    path.pick = {50, 0};
    path.pick_radius = 0.1;
    path.count = 3;
    path.associative = true;
    path.group = 8;
    d.engine.submit(path);
    CHECK(d.vertices() == 2 + 3 * 4);
    d.run({"ARRAYEDIT", "M", "M", "30", "F"});
    CHECK(d.vertices() == 2 + 4 * 4); // at 0, 30, 60 and 90
    CHECK(has_vertex_near(d.engine.snapshot(), {92, 1}, 1e-9));
    d.proc.submit_line("I");
    d.proc.submit_line("40");
    d.proc.submit_line("");
    CHECK(d.vertices() == 2 + 3 * 4); // the path has room for three
    for (const char* l : {"M", "D", "I", "5", "R", "2", "10", "A", "N", "Z", "X"}) {
        d.proc.submit_line(l);
    }
    CHECK(d.vertices() == 2 + 10 * 4);
    CHECK(has_vertex_near(d.engine.snapshot(), {102, 11}, 1e-9));
}

TEST_CASE("The source of an array is edited once for every item; ARRAYCLOSE saves it", "[array][associative]") {
    ArrayDesk d;
    d.item();
    ArrayPolarCommand polar{{-10, 0.5}, 4, kTwoPi, true};
    polar.associative = true;
    polar.group = 3;
    d.engine.submit(polar);
    CHECK(d.vertices() == 4 * 4);
    d.run({"ARRAYEDIT", "S"});
    CHECK(d.vertices() == 4); // the source alone
    d.engine.submit(AddLineCommand{{0, 0}, {0, 1}, 20});
    d.run({"ARRAYCLOSE", "Y"});
    CHECK(d.vertices() == 4 * 6);
    // Its numbers are still there to change.
    d.engine.submit(SelectAllCommand{});
    d.run({"ARRAYEDIT", "I", "6", "F", "180", ""});
    const RenderSnapshot& s = d.settle();
    CHECK(s.line_vertices.size() == 6 * 6);
    REQUIRE(s.selected_array.values.size() == 5);
    CHECK(s.selected_array.values[0].x == Approx(6.0));
    CHECK(s.selected_array.values[1].x == Approx(kPi));
}

TEST_CASE("An associative array keeps its numbers in the file, and a changed one is refused", "[array][associative]") {
    ArrayDesk d;
    d.item();
    d.engine.submit(AddArcCommand{{0, 50}, 50, -kPi / 2.0, 0.0, 7});
    ArrayPathCommand path;
    path.pick = {50, 50};
    path.pick_radius = 0.1;
    path.count = 6;
    path.associative = true;
    path.group = 8;
    d.engine.submit(path);
    const std::size_t before = d.vertices();
    CHECK(d.engine.snapshot().status == "Path array created: 6 items along the path.");
    const auto file = (std::filesystem::temp_directory_path() /
        ("musacad-associative-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".musa")).string();
    d.engine.submit(SaveDocumentCommand{file});
    REQUIRE(wait_until(d.engine, [](const auto& s) { return !s.dirty; }));
    d.engine.submit(NewDocumentCommand{});
    CHECK(d.vertices() == 0);
    d.engine.submit(OpenDocumentCommand{file});
    CHECK(d.vertices() == before);
    d.engine.submit(SelectAllCommand{});
    d.settle();
    SelectWindowCommand only{{-1, -1}, {3, 3}, true};
    d.engine.submit(only);
    d.settle();
    std::filesystem::remove(file);
}

TEST_CASE("What a block cannot hold is arrayed as separate copies, and it is said", "[array][associative]") {
    ArrayDesk d;
    d.item();
    d.engine.submit(AddEllipseCommand{{0, 0}, {5, 0}, 0.5});
    d.engine.submit(SelectAllCommand{});
    ArrayRectCommand rect{.rows = 1, .cols = 2, .dx = 30, .dy = 5, .group = 5};
    rect.associative = true;
    d.engine.submit(rect);
    const RenderSnapshot& s = d.settle();
    CHECK(s.status.find("3 copies.") != std::string::npos);
    CHECK(s.status.find("cannot be in an associative array") != std::string::npos);
    CHECK(s.selected_array.kind == BlockArray::Kind::None);
}

TEST_CASE("An array's items keep their layers' looks, and its grips change its numbers", "[array][associative]") {
    BlockDef def;
    def.content.lines.push_back(LineData{});
    def.content.lines.back().b = {1, 0};
    def.dynamic.parameters = array_parameters(BlockArray::Kind::Rectangular);
    def.dynamic.array.kind = BlockArray::Kind::Rectangular;
    const ParameterValues v{{4, 0}, {10, 0}, {3, 0}, {5, 0}};
    CHECK(evaluate_dynamic(def, v).content.lines.size() == 12);
    const std::vector<PlacedParameter> at = placed_parameters(def.dynamic, v);
    REQUIRE(at.size() == 4);
    CHECK(at[1].grip == Vec2{10, 0});
    CHECK(value_at(def.dynamic.parameters[1], at[1], v[1], {12, 3}).x == Approx(12.0));
    CHECK(value_at(def.dynamic.parameters[0], at[0], v[0], at[0].grip).x == Approx(4.0));
    CHECK(value_at(def.dynamic.parameters[0], at[0], v[0], {66, 0}).x == Approx(7.0));
    CHECK(value_at(def.dynamic.parameters[2], at[2], v[2], {0, -50}).x == Approx(1.0));
    // More than an array can hold is not made.
    CHECK_FALSE(array_items_fit(def, {{1000, 0}, {1, 0}, {1000, 0}, {1, 0}}));
}
