// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// Regions: REGION, UNION, SUBTRACT and INTERSECT, with exact lines and arcs; and the centre
// marks and centrelines that follow what they are of.

#include "test_temp.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/math/math.hpp"
#include "musacad/core/region.hpp"

using namespace musacad::core;
using namespace musacad::core::region;
using Catch::Approx;

namespace {
Loops box(double x0, double y0, double x1, double y1) {
    return {{{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, {0, 0, 0, 0}}};
}
Loops circle(double x, double y, double r) { return {{{{x - r, y}, {x + r, y}}, {1, 1}}}; }
Loops turned(Loops l, double angle, Vec2 move) {
    for (Loop& loop : l) {
        for (Vec2& p : loop.points) {
            p = Vec2{p.x * std::cos(angle) - p.y * std::sin(angle), p.x * std::sin(angle) + p.y * std::cos(angle)} + move;
        }
    }
    return l;
}
} // namespace

TEST_CASE("Two boxes that overlap are united, subtracted and intersected", "[region]") {
    const Loops a = box(0, 0, 10, 10);
    const Loops b = box(5, 5, 15, 15);
    const Loops sum = combine(a, b, Operation::Union);
    REQUIRE(sum.size() == 1);
    CHECK(sum[0].points.size() == 8);
    CHECK(area(sum) == Approx(175.0));
    CHECK(perimeter(sum) == Approx(60.0));
    CHECK(area(sum[0]) > 0.0);
    CHECK(area(combine(a, b, Operation::Subtract)) == Approx(75.0));
    const Loops common = combine(a, b, Operation::Intersect);
    REQUIRE(common.size() == 1);
    CHECK(common[0].points.size() == 4);
    CHECK(area(common) == Approx(25.0));
}

TEST_CASE("Boxes that share an edge or an area join without a seam", "[region]") {
    const Loops sum = combine(box(0, 0, 10, 10), box(10, 0, 20, 10), Operation::Union);
    REQUIRE(sum.size() == 1);
    CHECK(sum[0].points.size() == 4); // the corners along the straight sides are gone
    CHECK(combine(box(0, 0, 10, 10), box(10, 0, 20, 10), Operation::Intersect).empty());
    CHECK(area(combine(box(0, 0, 10, 10), box(10, 2, 20, 6), Operation::Union)) == Approx(140.0));
    CHECK(area(combine(box(0, 0, 10, 10), box(0, 0, 10, 10), Operation::Union)) == Approx(100.0));
    CHECK(combine(box(0, 0, 10, 10), box(0, 0, 10, 10), Operation::Subtract).empty());
    CHECK(area(combine(box(0, 0, 10, 10), box(0, 0, 4, 10), Operation::Subtract)) == Approx(60.0));
    // Two that touch at a corner stay two loops.
    CHECK(combine(box(0, 0, 1, 1), box(1, 1, 2, 2), Operation::Union).size() == 2);
}

TEST_CASE("Circles keep exact arcs", "[region]") {
    const Loops hole = combine(box(0, 0, 10, 10), circle(5, 5, 2), Operation::Subtract);
    REQUIRE(hole.size() == 2);
    CHECK(area(hole) == Approx(100.0 - 4.0 * kPi).epsilon(1e-12));
    CHECK_FALSE(contains(hole, {5, 5}));
    CHECK(contains(hole, {1, 1}));
    CHECK(contains(circle(5, 5, 2), {5, 5})); // on the chord of both halves

    // A lens of two circles a radius apart.
    const double lens = 2.0 * kPi / 3.0 - std::sqrt(3.0) / 2.0;
    CHECK(area(combine(circle(0, 0, 1), circle(1, 0, 1), Operation::Intersect)) == Approx(lens).epsilon(1e-12));
    CHECK(area(combine(circle(0, 0, 1), circle(1, 0, 1), Operation::Union)) == Approx(2.0 * kPi - lens).epsilon(1e-12));
    // Outside each other and touching; one in the other and touching.
    CHECK(area(combine(circle(0, 0, 1), circle(3, 0, 2), Operation::Union)) == Approx(5.0 * kPi));
    CHECK(area(combine(circle(0, 0, 3), circle(1, 0, 2), Operation::Subtract)) == Approx(5.0 * kPi));
    // A slot of a box and two circles whose ends lie on it.
    Loops slot = combine(box(0, -1, 10, 1), circle(0, 0, 1), Operation::Union);
    slot = combine(slot, circle(10, 0, 1), Operation::Union);
    REQUIRE(slot.size() == 1);
    CHECK(slot[0].points.size() == 4);
    CHECK(area(slot) == Approx(20.0 + kPi).epsilon(1e-12));
}

TEST_CASE("The three areas agree for shapes turned and placed at random", "[region]") {
    std::mt19937 random(7);
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    for (int n = 0; n < 400; ++n) {
        const auto shape = [&]() -> Loops {
            const double w = 1.0 + 9.0 * unit(random);
            const double h = 1.0 + 9.0 * unit(random);
            Loops l = n % 3 == 0 ? circle(0, 0, w * 0.5) : box(0, 0, w, h);
            if (n % 5 == 0) {
                l = combine(l, circle(0.5, 0.5, 0.3), Operation::Subtract);
            }
            return turned(l, n % 2 == 0 ? unit(random) * kTwoPi : 0.0,
                          {1e4 + std::floor(unit(random) * 6.0), std::floor(unit(random) * 6.0)});
        };
        const Loops a = shape();
        const Loops b = shape();
        const double both = area(combine(a, b, Operation::Intersect));
        INFO("case " << n);
        CHECK(area(combine(a, b, Operation::Union)) == Approx(area(a) + area(b) - both).epsilon(1e-7));
        CHECK(area(combine(a, b, Operation::Subtract)) == Approx(area(a) - both).epsilon(1e-7).margin(1e-6));
        CHECK(area(combine(b, a, Operation::Subtract)) == Approx(area(b) - both).epsilon(1e-7).margin(1e-6));
    }
}

TEST_CASE("A loop that crosses itself is found, and pieces are joined into loops", "[region]") {
    CHECK_FALSE(crosses_itself(box(0, 0, 1, 1)[0]));
    CHECK_FALSE(crosses_itself(circle(0, 0, 1)[0]));
    CHECK(crosses_itself({{{0, 0}, {1, 1}, {1, 0}, {0, 1}}, {0, 0, 0, 0}}));
    CHECK(crosses_itself({{{0, 0}, {10, 0}, {10, 5}, {5, 0}, {0, 5}}, {0, 0, 0, 0, 0}})); // touches a side

    std::vector<int> loop_of;
    const Loops made = join({{{{0, 0}, {4, 0}}, {0}},
                             {{{4, 3}, {4, 0}}, {0}}, // the other way round
                             {{{4, 3}, {0, 0}}, {0.5}},
                             {{{9, 9}, {12, 9}}, {0}}},
                            loop_of);
    REQUIRE(made.size() == 1);
    CHECK(made[0].points.size() == 3);
    CHECK(loop_of == std::vector<int>{0, 0, 0, -1});
}

// ---------------------------------------------------------------------------
// The commands, on a drawing
// ---------------------------------------------------------------------------
namespace {
struct Output : musacad::command::CommandOutput {
    std::string prompt;
    void append_line(const std::string&) override {}
    void set_prompt(const std::string& p) override { prompt = p; }
};
struct Desk {
    GeometryEngine engine;
    Output out;
    musacad::command::CommandProcessor proc{[this](Command c) { engine.submit(std::move(c)); }, nullptr, out};
    Desk() { engine.start(); }
    ~Desk() { engine.stop(); }
    const RenderSnapshot& settle() {
        const std::uint64_t version = engine.plot_snapshot_version();
        engine.submit(BuildPlotSnapshotCommand{});
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (engine.plot_snapshot_version() <= version && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        engine.consume_snapshot();
        return engine.snapshot();
    }
    void window(Vec2 lo, Vec2 hi) { engine.submit(SelectWindowCommand{lo, hi, true}); }
    void run(std::initializer_list<const char*> lines) {
        proc.set_selection_count(static_cast<int>(settle().selection.size()));
        for (const char* l : lines) {
            proc.submit_line(l);
        }
    }
    double field(const char* label) {
        for (const PropertyField& f : settle().selection_summary.fields) {
            if (f.label == label) {
                return f.value.num;
            }
        }
        return -1.0;
    }
    std::string text(const char* label) {
        for (const PropertyField& f : settle().selection_summary.fields) {
            if (f.label == label) {
                return f.value.text;
            }
        }
        return {};
    }
    io::Document saved() {
        const auto path = (test_temp::dir() /
                           ("musacad-region-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".musa"))
                              .string();
        engine.submit(SaveDocumentCommand{path});
        (void)settle();
        io::Document doc;
        CHECK(io::load_native(path, doc).ok);
        std::filesystem::remove(path);
        return doc;
    }
};
} // namespace

TEST_CASE("REGION makes regions of shapes and joined ends; SUBTRACT, UNION and INTERSECT combine them", "[region]") {
    Desk d;
    // A 100 x 50 plate of loose lines, a hole in it, and a line of no loop.
    d.engine.submit(AddLineCommand{{0, 0}, {100, 0}, 1});
    d.engine.submit(AddLineCommand{{100, 50}, {100, 0}, 1});
    d.engine.submit(AddPolylineCommand{{{100, 50}, {0, 50}, {0, 0}}, false, 1});
    d.engine.submit(AddCircleCommand{{50, 25}, 10, 1});
    d.engine.submit(AddLineCommand{{200, 0}, {210, 0}, 1});
    d.engine.submit(SelectAllCommand{});
    d.run({"REGION"});
    const RenderSnapshot& s = d.settle();
    CHECK(s.status == "2 regions created. 1 object is not part of a closed loop.");
    REQUIRE(s.selection.size() == 2);

    d.engine.submit(ClearSelectionCommand{});
    d.window({-1, -1}, {1, 1});
    CHECK(d.settle().selection_summary.type_label == "Region");
    CHECK(d.field("Area") == Approx(5000.0));
    d.run({"SUBTRACT"});
    CHECK(d.out.prompt == "Select regions to subtract from: ");
    d.window({-1, -1}, {1, 1});
    d.run({""});
    CHECK(d.out.prompt == "Select regions to subtract: ");
    d.window({39, 24}, {41, 26});
    d.run({""});
    REQUIRE(d.settle().selection.size() == 1);
    CHECK(d.field("Area") == Approx(5000.0 - 100.0 * kPi).epsilon(1e-12));
    CHECK(d.field("Perimeter") == Approx(300.0 + 20.0 * kPi).epsilon(1e-12));

    d.engine.submit(MassPropQueryCommand{});
    CHECK(d.settle().status.find("Centroid:             X: 50") != std::string::npos);
    CHECK(d.engine.snapshot().status.find("Area:                    4685.84") != std::string::npos);

    // It is kept in the file, scales as one object, and gives its polylines back.
    const io::Document doc = d.saved();
    CHECK(std::count_if(doc.block_defs.begin(), doc.block_defs.end(), [](const auto& b) { return b.region; }) == 3);
    d.engine.submit(ScaleSelectionCommand{{0, 0}, 2.0, 30});
    CHECK(d.field("Area") == Approx(4.0 * (5000.0 - 100.0 * kPi)));
    d.engine.submit(UndoLastGroupCommand{});
    d.engine.submit(UndoLastGroupCommand{}); // SUBTRACT
    d.window({-1, -1}, {1, 1});
    CHECK(d.field("Area") == Approx(5000.0));
    d.engine.submit(ExplodeSelectionCommand{31});
    CHECK(d.saved().polylines.size() == 1);
}

TEST_CASE("Regions that share nothing intersect to nothing, and other objects are refused", "[region]") {
    Desk d;
    d.engine.submit(AddCircleCommand{{0, 0}, 10, 1});
    d.engine.submit(AddCircleCommand{{50, 0}, 10, 1});
    d.engine.submit(SelectAllCommand{});
    d.run({"UNION"});
    CHECK(d.settle().status.starts_with("At least 2 regions must be selected."));
    d.run({"REGION"});
    d.run({"UNION"});
    CHECK(d.field("Area") == Approx(200.0 * kPi)); // one region of two parts
    d.engine.submit(UndoLastGroupCommand{});
    d.engine.submit(SelectAllCommand{});
    d.run({"INTERSECT"});
    CHECK(d.settle().status.starts_with("Null region created"));
    CHECK(d.engine.snapshot().line_vertices.empty());
    // A figure of eight bounds no area of its own.
    d.engine.submit(AddPolylineCommand{{{0, 0}, {10, 10}, {10, 0}, {0, 10}}, true, 3});
    d.engine.submit(SelectAllCommand{});
    d.run({"REGION"});
    CHECK(d.settle().status == "0 regions created. 1 loop crosses itself.");
    CHECK(d.engine.snapshot().selection_summary.type_label == "Polyline");
}

TEST_CASE("A centre mark goes with its circle, and a centreline with its lines", "[center]") {
    Desk d;
    const auto reach = [&](Vec2 p) {
        const RenderSnapshot& s = d.settle();
        return std::any_of(s.line_vertices.begin(), s.line_vertices.end(), [&](Vec2 v) { return distance(v, p) < 1e-6; });
    };
    d.engine.submit(AddCircleCommand{{0, 0}, 20, 1});
    AddCenterMarkCommand mark{{20, 0}, 1.0, 2.0, true, 2, true};
    mark.associative = true;
    d.engine.submit(mark);
    CHECK(reach({22, 0}));
    d.engine.submit(ClearSelectionCommand{});
    d.window({13, 13}, {15, 15}); // the circle alone
    REQUIRE(d.settle().selection.size() == 1);
    d.engine.submit(MoveSelectionCommand{{100, 0}, 3});
    CHECK(reach({122, 0}));
    CHECK_FALSE(reach({22, 0}));
    d.engine.submit(ScaleSelectionCommand{{100, 0}, 2.0, 4});
    CHECK(reach({142, 0}));
    CHECK(reach({102, 0})); // the cross keeps its size
    d.engine.submit(UndoLastGroupCommand{}); // the circle and its mark together
    CHECK(reach({122, 0}));

    d.engine.submit(ClearSelectionCommand{});
    d.window({99, -1}, {101, 1});
    CHECK(d.settle().selection_summary.type_label == "Center Mark");
    CHECK(d.text("Associative") == "Yes");
    d.run({"CENTERDISASSOCIATE"});
    CHECK(d.settle().status == "1 object disassociated.");
    CHECK(d.text("Associative") == "No");
    d.engine.submit(ClearSelectionCommand{});
    d.window({113, 13}, {115, 15});
    d.engine.submit(MoveSelectionCommand{{0, 100}, 6});
    CHECK(reach({122, 0}));
    CenterObjectCommand again;
    again.op = CenterObjectCommand::Op::Reassociate;
    again.picks = {Vec2{100, 0}, Vec2{120, 100}, Vec2{}};
    again.radius = 1.0;
    again.group = 7;
    d.engine.submit(again);
    CHECK(d.settle().status == "1 object reassociated.");
    CHECK(reach({122, 100}));

    d.engine.submit(AddLineCommand{{0, 200}, {100, 200}, 8});
    d.engine.submit(AddLineCommand{{100, 210}, {0, 210}, 9});
    CenterlineCommand line{{50, 200}, {50, 210}, 1.0, 3.5, 10};
    line.associative = true;
    d.engine.submit(line);
    CHECK(reach({103.5, 205}));
    d.engine.submit(ClearSelectionCommand{});
    d.window({49, 209}, {51, 211});
    d.engine.submit(MoveSelectionCommand{{0, 10}, 11});
    CHECK(reach({103.5, 210}));
    const io::Document doc = d.saved();
    CHECK(std::any_of(doc.block_defs.begin(), doc.block_defs.end(), [](const auto& b) {
        return b.center.kind == CenterObject::Kind::Line && b.center.follows && b.center.size == 3.5;
    }));
}
