// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// COMPARE (#178): what two drawings share and where they differ, the drawing that shows it,
// and the commands.

#include "test_temp.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/compare.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/native_kernel_2d.hpp"

using namespace musacad::core;
using namespace musacad::core::io;

namespace {

/// A plate with two holes, a dimension well below it and a block.
Document plate(Vec2 hole = {30, 30}, Vec2 dim_to = {100, -200}) {
    Document d;
    d.layers.push_back(Layer{"Holes"});
    for (const auto& [a, b] : {std::pair{Vec2{0, 0}, Vec2{100, 0}}, std::pair{Vec2{100, 0}, Vec2{100, 60}},
                               std::pair{Vec2{100, 60}, Vec2{0, 60}}, std::pair{Vec2{0, 60}, Vec2{0, 0}}}) {
        d.lines.push_back(DocLine{a, b});
    }
    EntityProps on_holes;
    on_holes.layer = 1;
    d.circles.push_back(DocCircle{hole, 4.0, on_holes});
    d.circles.push_back(DocCircle{{80, 30}, 4.0, on_holes});
    d.arcs.push_back(DocArc{{50, 100}, 10.0, 0.0, 1.0});
    DocDim dim;
    dim.type = static_cast<std::uint8_t>(DimType::Linear);
    dim.a = {0, -200};
    dim.b = dim_to;
    dim.line_pt = {50, -220};
    d.dims.push_back(dim);
    DocBlockDef bolt;
    bolt.name = "BOLT";
    bolt.circles.push_back(DocCircle{{0, 0}, 2.0});
    d.block_defs.push_back(bolt);
    DocInsert in;
    in.block_name = "BOLT";
    in.pos = {300, 0};
    d.inserts.push_back(in);
    return d;
}

std::vector<EntityHandle> live(const GeometryStore& s) {
    std::vector<EntityHandle> out;
    const auto add = [&](const auto& arena, EntityKind kind) {
        for (std::uint32_t i = 0; i < arena.slot_count(); ++i) {
            if (arena.alive(i)) {
                out.push_back(EntityHandle{i, arena.generations()[i], kind});
            }
        }
    };
    add(s.lines(), EntityKind::Line);
    add(s.circles(), EntityKind::Circle);
    add(s.arcs(), EntityKind::Arc);
    add(s.dimensions(), EntityKind::Dimension);
    add(s.texts(), EntityKind::Text);
    add(s.inserts(), EntityKind::Insert);
    return out;
}

DrawingComparison compare(const Document& a, const Document& b, const CompareOptions& o = {}) {
    GeometryStore one;
    GeometryStore two;
    populate_store(one, a);
    populate_store(two, b);
    const NativeKernel2D kernel;
    return compare_objects(compared_objects(one, kernel, live(one), o), compared_objects(two, kernel, live(two), o),
                           o.tolerance);
}

} // namespace

TEST_CASE("#178 COMPARE: a moved hole and a changed dimension are two changes") {
    const DrawingComparison c = compare(plate(), plate({40, 30}, {120, -200}));
    REQUIRE(c.changes.size() == 2);
    CHECK(c.only_first.size() == 2);
    CHECK(c.only_second.size() == 2);
    CHECK(c.same.size() == 7);
    CHECK(c.changes[0].boxes.size() == 2); // where the hole was, and where it is
    CHECK(c.changes[1].boxes.size() == 1);
}

TEST_CASE("#178 COMPARE: a drawing and its own DXF are the same") {
    Document back;
    REQUIRE(parse_dxf(serialize_dxf(plate({100.0 / 3.0, 1e4 / 7.0})), back).ok);
    const DrawingComparison c = compare(plate({100.0 / 3.0, 1e4 / 7.0}), back);
    for (const auto* list : {&c.only_first, &c.only_second}) {
        for (const EntityHandle h : *list) {
            CHECK(h.kind != EntityKind::Line);
            CHECK(h.kind != EntityKind::Circle);
            CHECK(h.kind != EntityKind::Arc);
        }
    }
    CHECK(c.same.size() >= 7);
}

TEST_CASE("#178 COMPARE: the tolerance, the layers left out and the properties") {
    CompareOptions o;
    const Document near = plate({30.0005, 30});
    CHECK(compare(plate(), near, o).changes.size() == 1);
    o.tolerance = 0.001;
    CHECK(compare(plate(), near, o).changes.empty());
    o = {};
    o.ignored_layers = {"holes"};
    CHECK(compare(plate(), plate({40, 30}), o).changes.empty());
    // Another color is a change in the same place: one box.
    Document red = plate();
    red.circles[0].props.set_color_by_layer(false);
    red.circles[0].props.color = {255, 0, 0};
    const DrawingComparison c = compare(plate(), red);
    REQUIRE(c.changes.size() == 1);
    CHECK(c.changes[0].boxes.size() == 1);
    // A block whose content is another is a change at its reference.
    Document bolt = plate();
    bolt.block_defs[0].circles[0].radius = 3.0;
    CHECK(compare(plate(), bolt).changes.size() == 1);
    // Twice the same line, once in the other drawing: the second is a change.
    Document twice = plate();
    twice.lines.push_back(twice.lines[0]);
    CHECK(compare(twice, plate()).only_first.size() == 1);
}

namespace {
template <class Pred>
bool wait_until(GeometryEngine& e, Pred pred) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        e.consume_snapshot();
        if (pred(e.snapshot())) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}
} // namespace

TEST_CASE("#178 COMPARE: the result is a drawing of its own, and the two stay as they were") {
    const auto dir = test_temp::dir() / "musacad_compare_tests";
    std::filesystem::create_directories(dir);
    const std::string mine = (dir / "mine.musa").string();
    const std::string theirs = (dir / "theirs.musa").string();
    const std::string shown = (dir / "shown.musa").string();
    std::filesystem::remove(shown);
    REQUIRE(save_native(plate(), mine).ok);
    Document other = plate({40, 30}, {120, -200});
    other.block_defs[0].circles[0].radius = 3.0; // the same name, another content
    REQUIRE(save_native(other, theirs).ok);

    GeometryEngine engine;
    engine.start();
    OpenDocumentCommand open;
    open.path = mine;
    engine.submit(open);
    engine.submit(CompareCommand{(dir / "missing.musa").string(), {}});
    engine.submit(SyncCommand{1});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.sync_id == 1; }));
    CHECK(engine.snapshot().documents.size() == 1);
    engine.submit(CompareCommand{theirs, {}});
    engine.submit(SaveDocumentCommand{shown});
    engine.submit(SyncCommand{2});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.sync_id == 2; }));
    CHECK(engine.snapshot().documents.size() == 2);
    engine.stop();

    Document result;
    REQUIRE(load_native(shown, result).ok);
    REQUIRE(result.views.size() == 3); // the hole, the dimension and the block
    CHECK(result.views[0].category == kCompareLayer);
    CHECK(result.polylines.size() == 4); // the hole's change has a cloud at both places
    CHECK(result.lines.size() == 4);
    CHECK(result.circles.size() == 3);
    CHECK(result.dims.size() == 2);
    REQUIRE(result.inserts.size() == 2);
    CHECK(result.inserts[0].block_name != result.inserts[1].block_name);
    Document unchanged;
    REQUIRE(load_native(mine, unchanged).ok);
    CHECK(unchanged.circles.size() == 2);
}

namespace {
struct Output : musacad::command::CommandOutput {
    void append_line(const std::string& l) override { lines.push_back(l); }
    void set_prompt(const std::string&) override {}
    std::vector<std::string> lines;
};
struct View : musacad::command::ViewControl {
    void zoom_extents() override {}
    void zoom_scale(double) override {}
    bool current_view(Vec2& c, double& s) override {
        c = center;
        s = scale;
        return true;
    }
    void set_view(Vec2 c, double s) override {
        center = c;
        scale = s;
    }
    Vec2 center{-1000, -1000};
    double scale = 1.0;
};
} // namespace

TEST_CASE("#178 commands: COMPARE with its options, COMPARENEXT and COMPAREPREV") {
    std::vector<Command> cmds;
    Output out;
    View view;
    musacad::command::CommandProcessor proc{[&](Command c) { cmds.push_back(std::move(c)); }, &view, out};
    for (const char* line : {"COMPARE", "old drawing.musa", "T", "0.01", "H", "N", "L", "Notes, Frame", ""}) {
        proc.submit_line(line);
    }
    const auto it = std::find_if(cmds.begin(), cmds.end(),
                                 [](const Command& c) { return std::holds_alternative<CompareCommand>(c); });
    REQUIRE(it != cmds.end());
    const CompareCommand& c = std::get<CompareCommand>(*it);
    CHECK(c.other == "old drawing.musa");
    CHECK(c.options.tolerance == 0.01);
    CHECK(c.options.text);
    CHECK_FALSE(c.options.hatches);
    CHECK(c.options.ignored_layers == std::vector<std::string>{"Notes", "Frame"});

    proc.set_named_views({{"Mine", {5, 5}, 1.0, {}, {}},
                          {"Change 1", {10, 0}, 2.0, {}, kCompareLayer},
                          {"Change 2", {20, 0}, 2.0, {}, kCompareLayer}});
    proc.submit_line("COMPARENEXT");
    CHECK(view.center.x == 10);
    proc.submit_line("COMPARENEXT");
    CHECK(view.center.x == 20);
    proc.submit_line("COMPARENEXT");
    CHECK(view.center.x == 10);
    proc.submit_line("COMPAREPREV");
    CHECK(view.center.x == 20);
}
