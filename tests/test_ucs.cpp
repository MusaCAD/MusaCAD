// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// UCS: points and angles typed in a moved and turned coordinate system, what follows its axes,
// and how it is saved.

#include "test_temp.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/command/coordinate.hpp"
#include "musacad/command/dyn_fields.hpp"
#include "musacad/core/dimension.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/ucs.hpp"
#include "musacad/render/grid.hpp"

using namespace musacad::core;
namespace command = musacad::command;
using Catch::Approx;

namespace {
bool near(Vec2 a, Vec2 b) { return distance(a, b) < 1e-7; }

struct Output : command::CommandOutput {
    std::string prompt;
    std::vector<std::string> lines;
    void append_line(const std::string& l) override { lines.push_back(l); }
    void set_prompt(const std::string& p) override { prompt = p; }
};
struct Desk {
    GeometryEngine engine;
    Output out;
    command::CommandProcessor proc{[this](Command c) { engine.submit(std::move(c)); }, nullptr, out};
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
        proc.drawing_ucs(engine.snapshot().ucs, engine.snapshot().named_ucs);
        return engine.snapshot();
    }
    void run(std::initializer_list<const char*> lines) {
        for (const char* l : lines) {
            proc.submit_line(l);
        }
    }
    bool said(const std::string& part) const {
        return std::any_of(out.lines.begin(), out.lines.end(),
                           [&](const std::string& l) { return l.find(part) != std::string::npos; });
    }
    io::Document saved(bool dxf = false) {
        const auto path =
            (test_temp::dir() /
             ("musacad-ucs-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + (dxf ? ".dxf" : ".musa")))
                .string();
        SaveDocumentCommand c{path};
        c.dxf = dxf;
        engine.submit(c);
        (void)settle();
        io::Document doc;
        CHECK((dxf ? io::load_dxf(path, doc) : io::load_native(path, doc)).ok);
        std::filesystem::remove(path);
        return doc;
    }
};
const double kTurn = to_radians(30.0);
} // namespace

TEST_CASE("A UCS takes points there and back", "[ucs]") {
    const Ucs u{{100, 50}, kTurn};
    CHECK(near(u.to_world({0, 0}), {100, 50}));
    CHECK(near(u.to_world({10, 0}), {100 + 10 * std::cos(kTurn), 55}));
    CHECK(near(u.to_ucs(u.to_world({-3, 7})), {-3, 7}));
    CHECK(Ucs{}.is_world());
}

TEST_CASE("Coordinates are read in the UCS", "[ucs]") {
    const Ucs u{{100, 50}, kHalfPi};
    const auto at = [&](const char* text) {
        const command::CoordParse p = command::parse_coordinate(text, Vec2{0, 0}, 0.0, u);
        REQUIRE(p.ok);
        return p.point;
    };
    CHECK(near(at("10,0"), {100, 60}));
    CHECK(near(at("#10,0"), {100, 60}));
    CHECK(near(at("@10,0"), {0, 10}));
    CHECK(near(at("@10<0"), {0, 10}));
    CHECK(near(at("10<90"), {90, 50}));
    CHECK(near(at("5"), {5, 0})); // a distance goes where the cursor points, whatever the UCS
    CHECK(command::parse_coordinate("10,0", std::nullopt, std::nullopt, u).interpretation.starts_with("10"));
    CHECK(command::parse_coordinate("100,0", std::nullopt, std::nullopt, Ucs{{50, 50}, 0.7853981633974483}).interpretation == "100, 0");
    CHECK(command::parse_coordinate("12345.5,0.0625", std::nullopt).interpretation == "12345.5, 0.0625");
    CHECK(command::parse_coordinate("0.00001,-3", std::nullopt).interpretation == "1e-05, -3");
}

TEST_CASE("A part turned by 30 degrees is drawn and dimensioned with plain X and Y", "[ucs]") {
    Desk d;
    d.run({"UCS"});
    CHECK(d.said("*WORLD*"));
    CHECK(d.out.prompt == "Specify origin of UCS or [NAmed/OBject/Previous/World/Z] <World>: ");
    d.run({"100,50", "@10<30"});
    REQUIRE_FALSE(d.proc.has_active_command());
    const Ucs u = d.proc.ucs();
    CHECK(near(u.origin, {100, 50}));
    CHECK(u.angle == Approx(kTurn));

    d.run({"RECTANG", "0,0", "40,20"});
    d.run({"DIMLINEAR", "0,0", "40,0", "20,-10"});
    d.run({"DIMLINEAR", "40,0", "40,20", "50,10"});
    d.run({"XLINE", "H", "0,10", ""});
    d.run({"POLYGON", "4", "100,0", "C", "5"});
    CHECK(d.settle().ucs == u);
    const io::Document doc = d.saved();
    CHECK(doc.ucs == u);
    REQUIRE(doc.polylines.size() == 2);
    const std::vector<Vec2> plain{{0, 0}, {40, 0}, {40, 20}, {0, 20}};
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(near(doc.polylines[0].points[i], u.to_world(plain[i])));
    }
    for (const Vec2 p : doc.polylines[1].points) { // square to the axes: 5 from the centre both ways
        const Vec2 q = u.to_ucs(p);
        CHECK(std::abs(q.x - 100) == Approx(5.0));
        CHECK(std::abs(q.y) == Approx(5.0));
    }
    REQUIRE(doc.dims.size() == 2);
    for (std::size_t i = 0; i < 2; ++i) {
        DimData dim;
        dim.type = DimType::Linear;
        dim.a = doc.dims[i].a;
        dim.b = doc.dims[i].b;
        dim.aux = doc.dims[i].aux;
        CHECK(dim_measure(dim) == Approx(i == 0 ? 40.0 : 20.0));
        const Vec2 along = u.turn_to_ucs(dim_line_direction(dim));
        CHECK(std::abs(i == 0 ? along.y : along.x) < 1e-9);
    }
    REQUIRE(doc.xlines.size() == 1);
    CHECK(std::abs(u.turn_to_ucs(doc.xlines[0].dir).y) < 1e-9);
}

TEST_CASE("Picked points stay where they are picked", "[ucs]") {
    Desk d;
    d.run({"UCS", "100,50", "@10<30", "LINE"});
    d.proc.pick_point({10, 20}, Vec2{10, 20});
    d.run({"@10,0", ""});
    const io::Document doc = d.saved();
    REQUIRE(doc.lines.size() == 1);
    CHECK(near(doc.lines[0].a, {10, 20}));
    CHECK(near(doc.lines[0].b, Vec2{10, 20} + Vec2{std::cos(kTurn), std::sin(kTurn)} * 10));
    // A point worked out by a filter too.
    d.run({"LINE", "M2P", "0,0", "10,0", "@0,5", ""});
    const Ucs u = d.proc.ucs();
    const io::Document more = d.saved();
    REQUIRE(more.lines.size() == 2);
    CHECK(near(more.lines[1].a, u.to_world({5, 0})));
    CHECK(near(more.lines[1].b, u.to_world({5, 5})));
}

TEST_CASE("ORTHO, SNAP and POLAR run along the axes of the UCS", "[ucs]") {
    Desk d;
    const Ucs u{{3, 4}, kTurn};
    d.proc.set_ucs(u);
    d.proc.set_grid_spacing(10.0);
    d.proc.set_grid_snap(true);
    CHECK(near(d.proc.resolve_pick(u.to_world({18, 31}), std::nullopt), u.to_world({20, 30})));
    d.proc.set_grid_snap(false);
    d.proc.set_last_point(u.to_world({5, 5}));
    d.proc.set_ortho_mode(true);
    CHECK(near(d.proc.resolve_pick(u.to_world({25, 8}), std::nullopt), u.to_world({25, 5})));
    CHECK(near(d.proc.resolve_pick(u.to_world({8, 25}), std::nullopt), u.to_world({5, 25})));
    d.proc.set_ortho_mode(false);
    d.proc.set_polar_tracking(true);
    d.proc.set_pick_radius(1.0);
    CHECK(near(d.proc.resolve_pick(u.to_world({25, 5.2}), std::nullopt), u.to_world({25, 5})));
    CHECK(d.proc.tracking_tooltip().find("< 0") != std::string::npos);
}

TEST_CASE("Texts and blocks stand along the UCS, and typed angles are from its X axis", "[ucs]") {
    Desk d;
    d.engine.submit(AddCircleCommand{{0, 0}, 1, 1});
    d.engine.submit(SelectAllCommand{});
    d.engine.submit(DefineBlockCommand{.name = "HOLE", .base = {0, 0}, .group = 2});
    (void)d.settle();
    d.proc.set_block_names(d.engine.snapshot().block_names);
    d.run({"UCS", "Z", "30"});
    CHECK(d.proc.ucs().angle == Approx(kTurn));
    d.run({"TEXT", "10,10", "2.5", "15", "Along", ""});
    d.run({"INSERT", "HOLE", "5,5", "1", "1", "0"});
    const io::Document doc = d.saved();
    REQUIRE(doc.texts.size() == 1);
    CHECK(doc.texts[0].rotation == Approx(to_radians(45.0)));
    REQUIRE(doc.inserts.size() >= 1);
    CHECK(doc.inserts.back().rotation == Approx(kTurn));
    CHECK(near(doc.inserts.back().pos, d.proc.ucs().to_world({5, 5})));
}

TEST_CASE("UCS Object, Previous and Named", "[ucs]") {
    Desk d;
    d.proc.set_pick_radius(1.0);
    d.engine.submit(AddLineCommand{{10, 10}, {10, 60}, 1});
    d.run({"UCS", "OB", "10,15"});
    (void)d.settle();
    const Ucs line = d.proc.ucs();
    CHECK(near(line.origin, {10, 10}));
    CHECK(line.angle == Approx(kHalfPi));
    d.run({"UCS", "NA", "S", "Side plate"});
    (void)d.settle();
    REQUIRE(d.proc.named_ucs().size() == 1);
    d.run({"UCS", "W"});
    CHECK(d.settle().ucs.is_world());
    d.run({"UCS", "P"});
    CHECK(d.settle().ucs == line);
    d.run({"UCS", ""}); // Enter: the world's
    CHECK(d.settle().ucs.is_world());
    d.run({"UCS", "NA", "R", "side PLATE"});
    CHECK(d.settle().ucs == line);
    d.run({"UCS", "NA", "?"});
    CHECK(d.said("\"Side plate\""));

    // Both files keep them.
    for (const bool dxf : {false, true}) {
        const io::Document doc = d.saved(dxf);
        INFO((dxf ? "dxf" : "native"));
        CHECK(near(doc.ucs.origin, line.origin));
        CHECK(doc.ucs.angle == Approx(line.angle));
        REQUIRE(doc.named_ucs.size() == 1);
        CHECK(doc.named_ucs[0].name == "Side plate");
        CHECK(doc.named_ucs[0].ucs.angle == Approx(line.angle));
    }
    d.run({"UCS", "NA", "D", "Side plate"});
    CHECK(d.settle().named_ucs.empty());
}

TEST_CASE("An ordinate dimension measures from the UCS origin along its axes", "[ucs]") {
    Desk d;
    d.run({"UCS", "100,50", "@10<30"});
    d.run({"DIMORDINATE", "40,20", "X", "40,30"});
    const Ucs u = d.proc.ucs();
    for (const bool dxf : {false, true}) {
        const io::Document doc = d.saved(dxf);
        REQUIRE(doc.dims.size() == 1);
        DimData dim;
        dim.type = DimType::Ordinate;
        dim.a = doc.dims[0].a;
        dim.b = doc.dims[0].b;
        dim.line_pt = dim.b;
        dim.aux = doc.dims[0].aux;
        dim.origin = doc.dims[0].origin;
        dim.oblique = doc.dims[0].oblique;
        INFO((dxf ? "dxf" : "native"));
        CHECK(dim_measure(dim) == Approx(40.0));
        const DimGeometry g = compute_dim_geometry(dim, DimStyle{"Standard"}, Rgb{}, {});
        REQUIRE(g.dim_lines.size() >= 2);
        for (const Vec2 p : g.dim_lines) { // a leader straight up the UCS's Y axis
            CHECK(u.to_ucs(p).x == Approx(40.0));
        }
    }
}

TEST_CASE("Dynamic Input's fields are in the UCS", "[ucs]") {
    const Ucs u{{100, 50}, kTurn};
    command::PreviewSpec pv;
    pv.kind = command::PreviewKind::Segment;
    pv.points = {u.to_world({0, 0})};
    const Vec2 cursor = u.to_world({10, 10});
    const auto fields = command::dyn_fields(pv, cursor, u);
    REQUIRE(fields.size() == 2);
    CHECK(fields[1].value == Approx(45.0));
    CHECK(near(fields[1].anchor, cursor));
    const std::string typed = command::compose_dyn_submit(pv, cursor, 20.0, 90.0, u);
    const command::CoordParse p = command::parse_coordinate(typed, pv.points[0], std::nullopt, u);
    REQUIRE(p.ok);
    CHECK(distance(p.point, u.to_world({0, 20})) < 1e-4);
}

TEST_CASE("The grid lies along the UCS and fills the window", "[ucs]") {
    musacad::render::Camera2D camera;
    camera.set_viewport(800, 600);
    camera.set_center({37, 12});
    camera.set_scale(4.0);
    GridSettings settings;
    settings.x = settings.y = 10.0;
    const Ucs u{{3, 4}, kTurn};
    const auto grid = musacad::render::build_grid(camera, settings, {0, 0}, {420, 297}, 4096, u);
    REQUIRE(grid.minor.size() > 20);
    const Vec2 lo = camera.visible_min();
    const Vec2 hi = camera.visible_max();
    for (std::size_t i = 0; i + 1 < grid.minor.size(); i += 2) {
        const Vec2 a = u.to_ucs(grid.minor[i]);
        const Vec2 b = u.to_ucs(grid.minor[i + 1]);
        const bool upright = std::abs(a.x - b.x) < 1e-6;
        CHECK((upright || std::abs(a.y - b.y) < 1e-6));
        const double step = (upright ? a.x : a.y) / grid.minor_spacing;
        CHECK(std::abs(step - std::round(step)) < 1e-6);
        for (const Vec2 p : {grid.minor[i], grid.minor[i + 1]}) {
            CHECK((p.x > lo.x - 1e-6 && p.x < hi.x + 1e-6 && p.y > lo.y - 1e-6 && p.y < hi.y + 1e-6));
        }
    }
}
