// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// Layout viewports that are not rectangles, and locked ones (#175): what shows through a round
// or L-shaped one, picking and grips, the file forms, MVIEW and VPCLIP.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/entity_bounds.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/grips.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/native_kernel_2d.hpp"
#include "musacad/core/render_snapshot.hpp"
#include "musacad/core/scene_snapshot.hpp"
#include "musacad/core/viewport_shape.hpp"

using namespace musacad::core;
using namespace musacad::core::io;

namespace {

struct Output : musacad::command::CommandOutput {
    void append_line(const std::string& l) override { lines.push_back(l); }
    void set_prompt(const std::string& p) override { prompts.push_back(p); }
    std::vector<std::string> lines;
    std::vector<std::string> prompts;
};
struct View : musacad::command::ViewControl {
    void zoom_extents() override {}
    void zoom_scale(double) override {}
};
template <class Pred>
bool wait_until(GeometryEngine& e, Pred pred) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        e.consume_snapshot();
        if (pred(e.snapshot())) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}
bool near(double a, double b, double tol = 1e-6) { return std::abs(a - b) <= tol; }
bool near(Vec2 a, Vec2 b, double tol = 1e-6) { return distance(a, b) <= tol; }
/// The length of what is drawn along the horizontal line at `y`.
double drawn_at(const RenderSnapshot& s, double y) {
    double sum = 0.0;
    for (std::size_t i = 0; i + 1 < s.line_vertices.size(); i += 2) {
        if (near(s.line_vertices[i].y, y) && near(s.line_vertices[i + 1].y, y)) {
            sum += std::abs(s.line_vertices[i].x - s.line_vertices[i + 1].x);
        }
    }
    return sum;
}
double filled(const RenderSnapshot& s) {
    double sum = 0.0;
    for (std::size_t i = 0; i + 2 < s.fill_vertices.size(); i += 3) {
        const Vec2 u = s.fill_vertices[i + 1] - s.fill_vertices[i];
        const Vec2 v = s.fill_vertices[i + 2] - s.fill_vertices[i];
        sum += std::abs(u.x * v.y - u.y * v.x) * 0.5;
    }
    return sum;
}
const ViewportShape kRound{{{20, 0}, {-20, 0}}, {1.0, 1.0}};

} // namespace

TEST_CASE("#175 a round viewport shows what is inside its circle, and is picked on it") {
    GeometryStore store;
    NativeKernel2D kernel;
    store.add_line({-1000, 0}, {1000, 0});
    store.add_line({-1000, 10}, {1000, 10});
    store.add_line({-1000, 19.9}, {-15, 19.9}); // inside the square round it only
    store.add_hatch({{{-100, -100}, {100, -100}, {100, 100}, {-100, 100}}}, "SOLID", 1.0, 0.0, {0, 0});
    EntityProps paper;
    paper.set_space(1);
    const EntityHandle vp = store.add_viewport({100, 100}, 40, 40, {0, 0}, 1.0, true, paper, {}, false, kRound);
    store.set_active_space(1);
    RenderSnapshot snap;
    build_render_snapshot(store, kernel, snap, 0.0005, 1.0);
    CHECK(near(drawn_at(snap, 100), 40.0, 1e-3));
    CHECK(near(drawn_at(snap, 110), 2.0 * std::sqrt(300.0), 1e-2));
    CHECK(near(drawn_at(snap, 119.9), 0.0));
    CHECK(near(filled(snap), 400.0 * std::numbers::pi, 0.2));

    Vec2 on;
    REQUIRE(kernel.closest_point(store, vp, {100, 125}, on));
    CHECK(near(on, {100, 120}, 1e-3));
    REQUIRE(kernel.closest_point(store, vp, {120, 120}, on)); // not the corner of the square
    CHECK(near(distance(on, {100, 100}), 20.0, 1e-3));
    CHECK(viewport::holds({100, 100}, 40, 40, kRound, {110, 110}));
    CHECK_FALSE(viewport::holds({100, 100}, 40, 40, kRound, {118, 118}));
    CHECK(viewport::holds({100, 100}, 40, 40, {}, {118, 118}));
}

TEST_CASE("#175 a boundary fits the viewport to it and leaves the view in its place") {
    DocViewport v;
    v.center = {100, 100};
    v.width = 60;
    v.height = 40;
    v.view_center = {5, 5};
    v.scale = 0.5;
    const auto seen_at = [&](Vec2 p) { return v.view_center + (p - v.center) / v.scale; };
    const Vec2 before = seen_at({90, 90});
    REQUIRE(viewport::set_boundary(v, {{80, 80}, {120, 80}, {120, 90}, {90, 90}, {90, 130}, {80, 130}}, {}));
    CHECK(near(v.center, {100, 105}));
    CHECK(near(v.width, 40.0));
    CHECK(near(v.height, 50.0));
    CHECK(near(seen_at({90, 90}), before));
    CHECK_FALSE(viewport::set_boundary(v, {{0, 0}, {10, 0}}, {})); // no area

    REQUIRE(viewport::set_boundary(v, {{120, 100}, {80, 100}}, {1.0, 1.0}));
    CHECK(near(v.width, 40.0, 1e-5));
    CHECK(near(v.height, 40.0, 1e-5));
}

TEST_CASE("#175 the boundary and the lock are kept in the drawing and in DXF") {
    Document doc;
    DocViewport v;
    v.center = {100, 100};
    v.width = 40;
    v.height = 40;
    v.view_center = {7, 8};
    v.scale = 0.25;
    v.locked = true;
    v.shape = kRound;
    v.props.set_space(1);
    doc.viewports.push_back(v);
    DocViewport plain = v;
    plain.locked = false;
    plain.shape = {};
    doc.viewports.push_back(plain);
    Document native;
    REQUIRE(parse_native(serialize_native(doc), native).ok);
    REQUIRE(native.viewports.size() == 2);
    CHECK(native.viewports[0] == v);
    CHECK(native.viewports[1] == plain);
    GeometryStore store;
    populate_store(store, native);
    CHECK(document_from_store(store).viewports[0] == v);

    Document dxf;
    REQUIRE(parse_dxf(serialize_dxf(doc), dxf).ok);
    CHECK(dxf.polylines.empty()); // the boundary is the viewport's, not another object
    REQUIRE(dxf.viewports.size() == 2);
    CHECK(dxf.viewports[0].locked);
    REQUIRE(dxf.viewports[0].shape.points.size() == 2);
    CHECK(near(dxf.viewports[0].shape.points[0], {20, 0}, 1e-5));
    CHECK(near(dxf.viewports[0].shape.bulges.at(0), 1.0));
    CHECK(near(dxf.viewports[0].view_center, {7, 8}, 1e-4));
    CHECK_FALSE(dxf.viewports[1].locked);
    CHECK(dxf.viewports[1].shape.empty());
}

TEST_CASE("#175 DXF viewports as other programs write them") {
    // The boundary is a circle, after the viewport that names it; another circle stays one.
    const std::string text = "0\nSECTION\n2\nENTITIES\n0\nVIEWPORT\n5\nB0\n67\n1\n8\n0\n10\n50\n20\n60\n40\n30\n41\n30\n"
                             "68\n2\n69\n2\n12\n1\n22\n2\n45\n60\n90\n81920\n340\nb1\n"
                             "0\nCIRCLE\n5\nB1\n67\n1\n8\n0\n10\n50\n20\n60\n40\n15\n"
                             "0\nCIRCLE\n5\nB2\n67\n1\n8\n0\n10\n0\n20\n0\n40\n3\n0\nENDSEC\n0\nEOF\n";
    Document d;
    REQUIRE(parse_dxf(text, d).ok);
    REQUIRE(d.viewports.size() == 1);
    CHECK(d.circles.size() == 1);
    CHECK(d.viewports[0].locked);
    CHECK(d.viewports[0].shape.points.size() == 2);
    CHECK(near(d.viewports[0].width, 30.0, 1e-5));
    CHECK(near(d.viewports[0].scale, 0.5));
}

TEST_CASE("#175 MVIEW Object and Lock, VPCLIP, and editing a boundary, each undone in one step") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{-1000, 0}, {1000, 0}, 1});
    engine.submit(SetActiveSpaceCommand{1, std::string()});
    engine.submit(AddCircleCommand{{100, 100}, 20.0, 2});
    ViewportBoundaryCommand c;
    c.object = Vec2{120, 100};
    c.pick_radius = 1.0;
    c.group = 3;
    engine.submit(c);
    const auto selected = [&](std::size_t grips) {
        return wait_until(engine, [&](const auto& s) { return s.selection.size() == 1 && s.grips.size() == grips; });
    };
    CHECK(selected(3)); // the centre and the circle's two points: the viewport took its place
    // The model fills 95 % of the width, as in every new viewport.
    CHECK(wait_until(engine, [](const auto& s) { return near(drawn_at(s, 100), 38.0, 0.05); }));
    engine.submit(UndoLastGroupCommand{});
    CHECK(wait_until(engine, [](const auto& s) { return near(drawn_at(s, 100), 0.0) && !s.line_vertices.empty(); }));
    engine.submit(RedoLastGroupCommand{});
    CHECK(wait_until(engine, [](const auto& s) { return near(drawn_at(s, 100), 38.0, 0.05); }));

    // Scale 1 with the line at the centre, then locked: it does not change until unlocked.
    engine.submit(SetViewportViewCommand{{120, 100}, 1.0, -1, 1.0, Vec2{0, -5}, 4});
    CHECK(wait_until(engine, [](const auto& s) { return near(drawn_at(s, 105), 2.0 * std::sqrt(375.0), 0.1); }));
    SetViewportViewCommand lock{{120, 100}, 1.0, -1, 0.0, std::nullopt, 5};
    lock.lock = 1;
    engine.submit(lock);
    engine.submit(SetViewportViewCommand{{120, 100}, 1.0, -1, 1.0, Vec2{0, 5}, 6});
    CHECK(wait_until(engine, [](const auto& s) { return s.status == "That viewport is locked (MVIEW Lock)."; }));
    engine.submit(EnterMspaceCommand{{100, 100}, 1.0, 1.0});
    engine.submit(LeaveMspaceCommand{{0, 50}, 7.0});
    CHECK(wait_until(engine, [](const auto& s) { return s.active_space == 1 && near(drawn_at(s, 105), 2.0 * std::sqrt(375.0), 0.1); }));

    // VPCLIP to a triangle, which leaves the line where it is; then back to a rectangle.
    ViewportBoundaryCommand tri;
    tri.viewport = Vec2{120, 100};
    tri.points = {{80, 95}, {120, 95}, {100, 115}};
    tri.pick_radius = 1.0;
    tri.group = 7;
    engine.submit(tri);
    CHECK(wait_until(engine, [](const auto& s) { return near(drawn_at(s, 105), 20.0); }));
    ViewportBoundaryCommand crossed = tri;
    crossed.viewport = Vec2{100, 95};
    crossed.points = {{80, 95}, {120, 115}, {120, 95}, {80, 115}};
    crossed.group = 8;
    engine.submit(crossed);
    CHECK(wait_until(engine, [](const auto& s) { return s.status == "The boundary must have an area and not cross itself."; }));
    ViewportBoundaryCommand gone;
    gone.viewport = Vec2{100, 95};
    gone.remove = true;
    gone.pick_radius = 1.0;
    gone.group = 9;
    engine.submit(gone);
    CHECK(wait_until(engine, [](const auto& s) { return near(drawn_at(s, 105), 40.0); }));
    engine.submit(UndoLastGroupCommand{});
    CHECK(wait_until(engine, [](const auto& s) { return near(drawn_at(s, 105), 20.0); }));
    engine.stop();
}

TEST_CASE("#175 a boundary's grips, and the viewport turned") {
    GeometryStore store;
    EntityProps paper;
    paper.set_space(1);
    const ViewportShape tri{{{-20, -10}, {20, -10}, {0, 10}}, {}};
    const EntityHandle h = store.add_viewport({100, 100}, 40, 20, {0, 0}, 1.0, true, paper, {}, false, tri);
    std::vector<Grip> grips;
    grips_of(store, h, grips);
    REQUIRE(grips.size() == 4);
    CHECK(near(grips[3].pos, {100, 110}));
    AddViewportCommand v;
    v.center = {100, 100};
    v.width = 40;
    v.height = 20;
    v.shape = tri;
    v.center = {-100, 100}; // turned a quarter about the origin
    viewport::transform_boundary(v, [](Vec2 p) { return Vec2{-p.y, p.x}; });
    CHECK(near(v.width, 20.0));
    CHECK(near(v.height, 40.0));
    CHECK(near(v.center + v.shape.points[2], {-110, 100}));
}

TEST_CASE("#175 prompts of MVIEW Polygonal, Object, Lock and VPCLIP") {
    std::vector<Command> cmds;
    Output out;
    View view;
    musacad::command::CommandProcessor proc{[&](Command c) { cmds.push_back(std::move(c)); }, &view, out};
    const auto run = [&](std::initializer_list<const char*> lines) -> const Command& {
        cmds.clear();
        for (const char* l : lines) {
            proc.submit_line(l);
        }
        CHECK_FALSE(proc.has_active_command());
        REQUIRE_FALSE(cmds.empty());
        return cmds.back();
    };
    proc.submit_line("VPCLIP"); // model space: refused
    CHECK(cmds.empty());
    proc.set_layouts({"Layout1"}, 1);

    const auto* poly = std::get_if<ViewportBoundaryCommand>(&run({"MVIEW", "P", "0,0", "10,0", "A", "10,10", "L", "5,20", "U", "0,10", "C"}));
    REQUIRE(poly != nullptr);
    CHECK_FALSE(poly->viewport.has_value());
    REQUIRE(poly->points.size() == 4);
    REQUIRE(poly->bulges.size() == 4);
    CHECK(near(poly->bulges[1], 1.0)); // half a circle, going on from the line before it
    CHECK(near(poly->bulges[2], 0.0));

    // A circle from two arcs, the first through a second point.
    const auto* round = std::get_if<ViewportBoundaryCommand>(&run({"MV", "P", "0,0", "A", "S", "5,-5", "10,0", "CL"}));
    REQUIRE(round != nullptr);
    CHECK(round->points.size() == 2);
    CHECK(near(round->bulges.at(0), 1.0));
    CHECK(near(round->bulges.at(1), 1.0));

    const auto* object = std::get_if<ViewportBoundaryCommand>(&run({"MV", "O", "3,4"}));
    REQUIRE(object != nullptr);
    CHECK(object->object == Vec2{3, 4});
    const auto* lock = std::get_if<SetViewportViewCommand>(&run({"MV", "L", "", "3,4"}));
    REQUIRE(lock != nullptr);
    CHECK(lock->lock == 1);
    CHECK(std::get<SetViewportViewCommand>(run({"MV", "L", "OFF", "3,4"})).lock == 0);

    const auto* clip = std::get_if<ViewportBoundaryCommand>(&run({"VPCLIP", "1,1", "", "0,0", "5,0", "5,5", ""}));
    REQUIRE(clip != nullptr);
    CHECK(clip->viewport == Vec2{1, 1});
    CHECK(clip->points.size() == 3);
    CHECK(clip->bulges.empty());
    CHECK(std::get<ViewportBoundaryCommand>(run({"VPCLIP", "1,1", "D"})).remove);
    CHECK(std::get<ViewportBoundaryCommand>(run({"VPCLIP", "1,1", "7,7"})).object == Vec2{7, 7});
}
