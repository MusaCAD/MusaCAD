// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// HATCH (pick an internal point) and BOUNDARY take the objects inside block references as
// boundaries and islands, nested references too (#300).

#include <chrono>
#include <filesystem>
#include <cmath>
#include <numbers>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/core/command.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/hatch.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/native_format.hpp"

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

using Loops = std::vector<std::vector<Vec2>>;

double filled(const Loops& loops) {
    std::vector<Vec2> tris;
    hatch::triangulate_filled(loops, tris);
    double a = 0.0;
    for (std::size_t i = 0; i + 2 < tris.size(); i += 3) {
        a += 0.5 * std::abs((tris[i + 1].x - tris[i].x) * (tris[i + 2].y - tris[i].y) -
                            (tris[i + 2].x - tris[i].x) * (tris[i + 1].y - tris[i].y));
    }
    return a;
}

void plate(GeometryStore& s, double x0, double y0, double x1, double y1, EntityProps p = {}) {
    const std::vector<Vec2> v{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    s.add_polyline(v, true, p);
}

BlockPolyline square_of(double r) {
    BlockPolyline sq;
    sq.verts = {{-r, -r}, {r, -r}, {r, r}, {-r, r}};
    sq.closed = true;
    return sq;
}

/// A screw seen from above: a circle with a cross in it, as a block of its own.
std::uint16_t screw(GeometryStore& s, const char* name = "SCREW") {
    BlockDef d;
    d.name = name;
    d.content.circles.push_back(CircleData{{0, 0}, 5.0});
    d.content.lines.push_back(LineData{{-3, 0}, {3, 0}});
    d.content.lines.push_back(LineData{{0, -3}, {0, 3}});
    return s.add_block(d);
}

const double kCircle = std::numbers::pi * 25.0; // the screw's head, a little less as a polygon

} // namespace

TEST_CASE("A block with a circle in it is an island of the area round it") {
    GeometryStore s;
    plate(s, 0, 0, 100, 100);
    s.add_insert(screw(s), {50, 50}, 1, 1, 0);
    // Left of the screw: the ray to the right meets the screw before the plate's edge.
    for (const Vec2 pick : {Vec2{10, 10}, Vec2{10, 50}}) {
        const auto loops = GeometryEngine::hatch_boundary(s, pick);
        REQUIRE(loops.has_value());
        REQUIRE(loops->size() == 2);
        CHECK(filled(*loops) == Approx(10000.0 - kCircle).epsilon(0.01));
    }
    // Inside the head: the head is the area (the cross is no island, being open).
    const auto head = GeometryEngine::hatch_boundary(s, {51, 52});
    REQUIRE(head.has_value());
    CHECK(filled(*head) == Approx(kCircle).epsilon(0.02));
}

TEST_CASE("The same block of lines and arcs, not one closed object, is an island too") {
    GeometryStore s;
    plate(s, 0, 0, 100, 100);
    BlockDef d;
    d.name = "PIN";
    d.content.lines = {LineData{{-5, -5}, {5, -5}}, LineData{{5, -5}, {5, 5}}, LineData{{5, 5}, {-5, 5}},
                       LineData{{-5, 5}, {-5, -5}}};
    s.add_insert(s.add_block(d), {30, 30}, 1, 1, 0);
    const auto loops = GeometryEngine::hatch_boundary(s, {5, 5});
    REQUIRE(loops.has_value());
    REQUIRE(loops->size() == 2);
    CHECK(filled(*loops) == Approx(10000.0 - 100.0));
}

TEST_CASE("References nested in a block count too, each where its parents put it") {
    GeometryStore s;
    plate(s, 0, 0, 200, 100);
    const std::uint16_t inner = screw(s, "INNER");
    BlockDef outer;
    outer.name = "PAIR";
    outer.content.polylines.push_back(square_of(12));
    outer.content.inserts.push_back(BlockInsert(InsertData(inner, {0, 0})));
    s.add_insert(s.add_block(outer), {100, 50}, 2, 2, 0); // a square of 48, the head of 10 in it
    const auto loops = GeometryEngine::hatch_boundary(s, {10, 10});
    REQUIRE(loops.has_value());
    // The square is an island; the head in it is one more, which the fill covers again (Normal).
    REQUIRE(loops->size() == 3);
    CHECK(filled(*loops) == Approx(20000.0 - 48.0 * 48.0 + kCircle * 4.0).epsilon(0.01));
}

TEST_CASE("A scaled and turned reference is an island where it is drawn") {
    GeometryStore s;
    plate(s, 0, 0, 100, 100);
    BlockDef d;
    d.name = "BAR";
    d.base = {5, 2}; // the base point is its middle
    BlockPolyline bar;
    bar.verts = {{0, 0}, {10, 0}, {10, 4}, {0, 4}};
    bar.closed = true;
    d.content.polylines.push_back(bar);
    // Twice as large, turned a quarter: 8 wide and 20 tall, round (50, 50).
    s.add_insert(s.add_block(d), {50, 50}, 2, 2, std::numbers::pi / 2);
    const auto loops = GeometryEngine::hatch_boundary(s, {5, 5});
    REQUIRE(loops.has_value());
    REQUIRE(loops->size() == 2);
    CHECK(filled(*loops) == Approx(10000.0 - 160.0));
    for (const Vec2& v : (*loops)[1]) {
        CHECK(v.x >= 46.0 - 1e-6);
        CHECK(v.x <= 54.0 + 1e-6);
        CHECK(v.y >= 40.0 - 1e-6);
        CHECK(v.y <= 60.0 + 1e-6);
    }
    // Mirrored, the same.
    GeometryStore m;
    plate(m, 0, 0, 100, 100);
    m.add_insert(m.add_block(d), {50, 50}, -1, 1, 0);
    const auto mirrored = GeometryEngine::hatch_boundary(m, {5, 5});
    REQUIRE(mirrored.has_value());
    CHECK(filled(*mirrored) == Approx(10000.0 - 40.0));
}

TEST_CASE("What is on a layer that is off or frozen is not seen") {
    GeometryStore s;
    Layer hidden_layer;
    hidden_layer.name = "HIDDEN";
    const std::uint16_t hidden = s.add_layer(hidden_layer);
    plate(s, 0, 0, 100, 100);
    const std::uint16_t block = screw(s);
    // A reference on a frozen layer.
    s.add_insert(block, {50, 50}, 1, 1, 0, EntityProps{hidden});
    // A member of a block on a frozen layer.
    BlockDef d;
    d.name = "GHOST";
    d.content.circles.push_back(CircleData{{0, 0}, 8.0, EntityProps{hidden}});
    s.add_insert(s.add_block(d), {20, 20}, 1, 1, 0);
    const auto count = [&] { return GeometryEngine::hatch_boundary(s, {5, 90})->size(); };
    CHECK(count() == 3); // both seen while the layer shows
    Layer off = s.layers()[hidden];
    off.frozen = true;
    auto table = s.layers();
    table[hidden] = off;
    s.set_layer_table(table, 0);
    CHECK(count() == 1); // frozen: neither is
    off.frozen = false;
    off.on = false;
    table[hidden] = off;
    s.set_layer_table(table, 0);
    CHECK(count() == 1); // off: neither is
}

TEST_CASE("Text in a block is an island with a box round it, as text is in AutoCAD") {
    GeometryStore s;
    plate(s, 0, 0, 100, 100);
    BlockDef d;
    d.name = "NOTE";
    BlockText t;
    t.pos = {0, 0};
    t.height = 5.0;
    t.content = "ABCD";
    d.content.texts.push_back(t);
    s.add_insert(s.add_block(d), {40, 40}, 1, 1, 0);
    const auto loops = GeometryEngine::hatch_boundary(s, {5, 5});
    REQUIRE(loops.has_value());
    REQUIRE(loops->size() == 2);
    const double box = filled({(*loops)[1]});
    CHECK(box > 20.0);
    CHECK(box < 80.0);
    CHECK(filled(*loops) == Approx(10000.0 - box));
    // A pick on the text itself fills the plate's area, not a hole.
    const auto on_text = GeometryEngine::hatch_boundary(s, {43, 42});
    REQUIRE(on_text.has_value());
    CHECK(on_text->size() == 1);
}

TEST_CASE("A block can close the area as well as be in it") {
    GeometryStore s;
    // A U of three lines in a block, the lid a plain line.
    BlockDef d;
    d.name = "U";
    d.content.lines = {LineData{{0, 0}, {0, 20}}, LineData{{0, 0}, {20, 0}}, LineData{{20, 0}, {20, 20}}};
    s.add_insert(s.add_block(d), {100, 100}, 1, 1, 0);
    CHECK_FALSE(GeometryEngine::hatch_boundary(s, {110, 110}).has_value());
    s.add_line({100, 120}, {120, 120});
    const auto closed = GeometryEngine::hatch_boundary(s, {110, 110});
    REQUIRE(closed.has_value());
    CHECK(filled(*closed) == Approx(400.0));
    // A block alone with a closed shape: the pick inside it.
    GeometryStore t;
    BlockDef box;
    box.name = "BOX";
    box.content.polylines.push_back(square_of(10));
    t.add_insert(t.add_block(box), {0, 0}, 1, 1, 0);
    const auto in_box = GeometryEngine::hatch_boundary(t, {1, 1});
    REQUIRE(in_box.has_value());
    CHECK(filled(*in_box) == Approx(400.0));
}

TEST_CASE("A hatch picked among blocks is not associative with what is inside them") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddPolylineCommand{{{0, 0}, {100, 0}, {100, 100}, {0, 100}}, true, 1});
    engine.submit(AddCircleCommand{{50, 50}, 8.0, 1});
    engine.submit(SelectPickCommand{{58, 50}, 0.5, false});
    engine.submit(DefineBlockCommand{"HEAD", {50, 50}, 2});
    engine.submit(HatchPickPointCommand{{10, 10}, "SOLID", 1.0, 0.0, 3});
    REQUIRE(wait_until(engine, [](const RenderSnapshot& s) { return !s.fill_batches.empty(); }));
    // Move the block: the hole stays where it was found, as in AutoCAD.
    engine.submit(ClearSelectionCommand{});
    engine.submit(SelectWindowCommand{{40, 40}, {60, 60}, false, false}); // the screw, not the plate's hatch
    engine.submit(MoveSelectionCommand{{10, 0}, 4, false});
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "musacad_hatch_blocks.musa";
    engine.consume_snapshot();
    const std::uint64_t before = engine.snapshot().document_version;
    engine.submit(SaveDocumentCommand{path.string(), false});
    REQUIRE(wait_until(engine, [before](const RenderSnapshot& s) { return s.document_version > before; }));
    io::Document doc;
    REQUIRE(io::load_native(path.string(), doc).ok);
    std::filesystem::remove(path);
    REQUIRE(doc.inserts.size() == 1);
    CHECK(doc.inserts[0].pos.x == Approx(60.0)); // it moved
    REQUIRE(doc.hatches.size() == 1);
    REQUIRE(doc.hatches[0].loops.size() == 2);
    for (const Vec2& v : doc.hatches[0].loops[1]) {
        CHECK(v.x <= 58.0 + 1e-6); // the hole did not
        CHECK(v.x >= 42.0 - 1e-6);
    }
    engine.stop();
}

TEST_CASE("Many block references do not slow the pick") {
    GeometryStore s;
    plate(s, 0, 0, 100, 100);
    const std::uint16_t block = screw(s);
    // 40 screws on the plate and 6000 elsewhere on the sheet.
    for (int i = 0; i < 40; ++i) {
        s.add_insert(block, {10.0 + 20.0 * (i % 5), 10.0 + 12.0 * (i / 5)}, 1, 1, 0);
    }
    for (int i = 0; i < 6000; ++i) {
        s.add_insert(block, {200.0 + 15.0 * (i % 100), 15.0 * (i / 100)}, 1, 1, 0);
    }
    const auto t0 = std::chrono::steady_clock::now();
    const auto loops = GeometryEngine::hatch_boundary(s, {1, 1});
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    REQUIRE(loops.has_value());
    CHECK(loops->size() > 30); // the plate and the screws on it
    CHECK(seconds < 1.0);
    INFO("pick took " << seconds << " s");
}

TEST_CASE("The area among many crossing lines is the cell the pick is in") {
    // A lattice of 120 + 120 lines (each cut into pieces by the others) and some slanted ones.
    std::vector<hatch::Segment> segs;
    for (int i = 0; i <= 120; ++i) {
        segs.push_back({{0.0, 2.0 * i}, {240.0, 2.0 * i}});
        segs.push_back({{2.0 * i, 0.0}, {2.0 * i, 240.0}});
    }
    segs.push_back({{-100.0, -100.0}, {400.0, 400.0}}); // a very long one beside the short ones
    const auto t0 = std::chrono::steady_clock::now();
    const auto area = hatch::trace_area(segs, {101.0, 53.0}, 1e-6);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    REQUIRE(area.has_value());
    CHECK(filled({area->outer}) == Approx(4.0));
    CHECK(area->islands.empty());
    CHECK(seconds < 10.0);
    // The long diagonal runs through the corners of a cell and cuts it in two.
    const auto cut = hatch::trace_area(segs, {101.4, 100.6}, 1e-6);
    REQUIRE(cut.has_value());
    CHECK(filled({cut->outer}) == Approx(2.0).margin(1e-6));
}

TEST_CASE("A dense boundary of overlapping shapes is cut in about the time it takes to read it") {
    // 1000 round shapes of 100 sides, of three sizes, over each other: 100000 edges.
    std::vector<hatch::Segment> segs;
    for (int c = 0; c < 1000; ++c) {
        const double r = 4.0 + 3.0 * (c % 3);
        const Vec2 mid{9.0 * (c % 30), 9.0 * (c / 30)};
        for (int k = 0; k < 100; ++k) {
            const double a0 = 2.0 * std::numbers::pi * k / 100.0;
            const double a1 = 2.0 * std::numbers::pi * (k + 1) / 100.0;
            segs.push_back({{mid.x + r * std::cos(a0), mid.y + r * std::sin(a0)}, {mid.x + r * std::cos(a1), mid.y + r * std::sin(a1)}});
        }
    }
    const auto t0 = std::chrono::steady_clock::now();
    const auto area = hatch::trace_area(segs, {0.0, 0.0}, 1e-6);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    REQUIRE(area.has_value());
    CHECK(filled({area->outer}) > 0.0);
    CHECK(seconds < 10.0); // well under a second here; the square of the count took half a minute
    INFO("trace took " << seconds << " s");
}
