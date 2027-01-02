// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Parametric constraints (#70): the solver, the expressions, and what they do in a drawing.

#include "test_temp.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/constraints.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/math/math.hpp"
#include "musacad/core/spline_eval.hpp"

using namespace musacad::core;
namespace {
ConstrainedShape line(double ax, double ay, double bx, double by) {
    return {ConstrainedShape::Kind::Line, {ax, ay, bx, by}, {}, false};
}
ConstrainedShape circle(double x, double y, double r) { return {ConstrainedShape::Kind::Circle, {x, y, r}, {}, false}; }
Constraint with(ConstraintKind kind, std::vector<ConstraintRef> refs, const ConstrainedShapes& shapes, double value = 0.0) {
    Constraint c;
    c.kind = kind;
    c.refs = std::move(refs);
    REQUIRE(constraint_fits(c, shapes));
    begin_constraint(c, shapes);
    if (is_dimensional(kind)) {
        c.value = value;
    }
    return c;
}
void check_holds(const std::vector<Constraint>& all, const ConstrainedShapes& shapes) {
    for (const Constraint& c : all) {
        CAPTURE(constraint_name(c.kind));
        CHECK(constraint_error(c, shapes) < 1e-10);
    }
}
} // namespace

TEST_CASE("Constraints: each kind is satisfied, the first object staying where it is") {
    const ConstrainedShapes start{{1, line(0, 0, 100, 10)}, {2, line(5, 40, 80, 90)}, {3, circle(150, 60, 20)}, {4, circle(60, -40, 12)}};
    const ConstraintRef l1{1, 0, false}, l2{2, 0, false}, c1{3, 0, false}, c2{4, 0, false};
    const std::vector<std::pair<ConstraintKind, std::vector<ConstraintRef>>> cases{
        {ConstraintKind::Coincident, {{1, 1, true}, {2, 0, true}}},
        {ConstraintKind::PointOnCurve, {{2, 0, true}, l1}},
        {ConstraintKind::PointOnCurve, {{2, 1, true}, c1}},
        {ConstraintKind::Collinear, {l1, l2}},
        {ConstraintKind::Concentric, {c1, c2}},
        {ConstraintKind::Parallel, {l1, l2}},
        {ConstraintKind::Perpendicular, {l1, l2}},
        {ConstraintKind::Horizontal, {l1}},
        {ConstraintKind::Vertical, {l2}},
        {ConstraintKind::Vertical, {{1, 0, true}, {2, 0, true}}},
        {ConstraintKind::Tangent, {l1, c1}},
        {ConstraintKind::Tangent, {c1, c2}},
        {ConstraintKind::Equal, {l1, l2}},
        {ConstraintKind::Equal, {c1, c2}},
        {ConstraintKind::Symmetric, {c1, c2, l1}},
        {ConstraintKind::Symmetric, {{2, 0, true}, {4, 0, true}, l1}},
    };
    for (const auto& [kind, refs] : cases) {
        CAPTURE(constraint_name(kind));
        ConstrainedShapes shapes = start;
        const std::vector<Constraint> all{with(kind, refs, shapes)};
        REQUIRE(solve_constraints(all, shapes, {refs[0]}));
        check_holds(all, shapes);
        if (refs.size() > 1 && refs[0].object == 1) {
            for (std::size_t i = 0; i < 4; ++i) {
                CHECK(shapes.at(1).v[i] == Catch::Approx(start.at(1).v[i]).margin(0.05));
            }
        }
    }
}

TEST_CASE("Constraints: a dimension drives a rectangle and keeps it square") {
    // Four lines, joined at the corners.
    ConstrainedShapes s{{1, line(0, 0, 50, 0)}, {2, line(50, 0, 50, 30)}, {3, line(50, 30, 0, 30)}, {4, line(0, 30, 0, 0)}};
    std::vector<Constraint> all = infer_constraints(s, 1e-6);
    REQUIRE(all.size() == 8); // four corners, two level, two upright
    Constraint d = with(ConstraintKind::Distance, {{1, 0, true}, {1, 1, true}}, s, 80.0);
    all.push_back(d);
    all.push_back(with(ConstraintKind::Fix, {{1, 0, true}}, s));
    REQUIRE(solve_constraints(all, s, {{1, 0, true}}));
    check_holds(all, s);
    CHECK(s.at(1).v[0] == Catch::Approx(0.0).margin(1e-6));
    CHECK(s.at(1).v[2] == Catch::Approx(80.0));
    CHECK(s.at(2).v[0] == Catch::Approx(80.0));
    CHECK(s.at(3).v[0] == Catch::Approx(80.0));
    CHECK(s.at(2).v[3] == Catch::Approx(30.0)); // the height is as it was

    // Something that cannot be: the shapes stay as they were.
    const ConstrainedShapes was = s;
    all.push_back(with(ConstraintKind::Distance, {{3, 0, true}, {3, 1, true}}, s, 20.0));
    CHECK_FALSE(solve_constraints(all, s, {}));
    CHECK(s.at(1).v == was.at(1).v);
    CHECK(s.at(3).v == was.at(3).v);
}

TEST_CASE("Constraints: angles, radii, arcs and polylines") {
    ConstrainedShapes s{{1, line(0, 0, 100, 0)}, {2, line(0, 0, 60, 60)}};
    std::vector<Constraint> all{with(ConstraintKind::Coincident, {{1, 0, true}, {2, 0, true}}, s)};
    Constraint angle = with(ConstraintKind::Angle, {{1, 0, false}, {2, 0, false}}, s, 45.0);
    CHECK(constraint_error(angle, s) < 1e-9); // it measures what is there
    CHECK(measured(angle, s) == Catch::Approx(45.0));
    for (const double degrees : {30.0, 60.0, 120.0, 5.0}) {
        CAPTURE(degrees);
        angle.value = degrees;
        std::vector<Constraint> now = all;
        now.push_back(angle);
        REQUIRE(solve_constraints(now, s, {{1, 0, false}}));
        CHECK(measured(angle, s) == Catch::Approx(degrees));
    }

    // A slot: two arcs and two lines, tangent all round; its radius drives it.
    ConstrainedShapes slot{{1, line(0, 10, 100, 10)},
                           {2, {ConstrainedShape::Kind::Arc, {100, 0, 10, -kPi / 2, kPi / 2}, {}, false}},
                           {3, line(100, -10, 0, -10)},
                           {4, {ConstrainedShape::Kind::Arc, {0, 0, 10, kPi / 2, 3 * kPi / 2}, {}, false}}};
    std::vector<Constraint> tangent = infer_constraints(slot, 1e-6);
    CHECK(std::count_if(tangent.begin(), tangent.end(), [](const Constraint& c) { return c.kind == ConstraintKind::Tangent; }) == 4);
    tangent.push_back(with(ConstraintKind::Radius, {{2, 0, false}}, slot, 25.0));
    REQUIRE(solve_constraints(tangent, slot, {}));
    check_holds(tangent, slot);
    CHECK(slot.at(4).v[2] == Catch::Approx(25.0));

    ConstrainedShapes box{{7, {ConstrainedShape::Kind::Polyline, {0, 0, 40, 1, 41, 20, 0, 21}, {}, true}}};
    std::vector<Constraint> square{with(ConstraintKind::Horizontal, {{7, 0, false}}, box), with(ConstraintKind::Vertical, {{7, 1, false}}, box),
                                   with(ConstraintKind::Parallel, {{7, 0, false}, {7, 2, false}}, box),
                                   with(ConstraintKind::Perpendicular, {{7, 0, false}, {7, 3, false}}, box),
                                   with(ConstraintKind::DistanceX, {{7, 0, true}, {7, 1, true}}, box, 64.0)};
    REQUIRE(solve_constraints(square, box, {{7, 0, true}}));
    check_holds(square, box);
    CHECK(box.at(7).v[0] == Catch::Approx(0.0).margin(1e-3));
}

TEST_CASE("Constraints: a long chain is solved in reasonable time") {
    ConstrainedShapes s;
    std::vector<Constraint> all;
    for (std::uint16_t i = 1; i <= 60; ++i) {
        s[i] = line(10.0 * i, (i % 2) * 5.0, 10.0 * (i + 1), ((i + 1) % 2) * 5.0);
    }
    for (std::uint16_t i = 1; i < 60; ++i) {
        all.push_back(with(ConstraintKind::Coincident, {{i, 1, true}, {static_cast<std::uint16_t>(i + 1), 0, true}}, s));
    }
    s[1].v[2] += 3.0;
    REQUIRE(solve_constraints(all, s, {{1, 1, true}}));
    check_holds(all, s);
    CHECK(s.at(1).v[2] == Catch::Approx(23.0).margin(1e-3));
    CHECK(s.at(3).v[2] == Catch::Approx(40.0).margin(1e-3)); // what is not touched stays
}

TEST_CASE("Parameters: expressions, names, and what cannot be worked out") {
    ConstraintSet set;
    set.parameters = {{"width", "120", 0}, {"half", "width / 2 + 1", 0}, {"tilt", "sin(30) * 10", 0}, {"m", "max(1, 2^3, half)", 0}};
    Constraint c;
    c.kind = ConstraintKind::Distance;
    c.name = "d1";
    c.expression = "Half * 2";
    set.constraints.push_back(c);
    REQUIRE(evaluate_parameters(set).empty());
    CHECK(set.parameters[1].value == Catch::Approx(61.0));
    CHECK(set.parameters[2].value == Catch::Approx(5.0));
    CHECK(set.parameters[3].value == Catch::Approx(61.0));
    CHECK(set.constraints[0].value == Catch::Approx(122.0));
    CHECK(rename_in_expression("half*2 + halfway - Half", "half", "h") == "h*2 + halfway - h");
    CHECK(rename_in_expression("1e5 + e5", "e5", "x") == "1e5 + x");
    CHECK(free_parameter_name(set, "d") == "d2");
    CHECK(parameter_name_ok("d_1"));
    for (const char* bad : {"", "1d", "a b", "sin", "PI", "a-b"}) {
        CAPTURE(bad);
        CHECK_FALSE(parameter_name_ok(bad));
    }
    for (const char* bad : {"", "2 +", "nothing", "d1", "(3", "1/0", "0", "-5", "3 4", "sin 30"}) {
        CAPTURE(bad);
        ConstraintSet wrong = set;
        wrong.constraints[0].expression = bad;
        CHECK_FALSE(evaluate_parameters(wrong).empty());
    }
}

namespace {
struct Lines : musacad::command::CommandOutput {
    std::vector<std::string> lines;
    std::string prompt;
    void append_line(const std::string& l) override { lines.push_back(l); }
    void set_prompt(const std::string& p) override { prompt = p; }
};

/// A drawing worked on through its commands, read back as it would be saved.
struct Drawing {
    GeometryEngine engine;
    Lines out;
    musacad::command::CommandProcessor proc{[this](Command c) { engine.submit(std::move(c)); }, nullptr, out};
    std::filesystem::path file = test_temp::dir() / ("musa_constraints_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)) + ".musa");

    Drawing() {
        engine.start();
        proc.set_pick_radius(1.0);
    }
    ~Drawing() {
        engine.stop();
        std::error_code ignored;
        std::filesystem::remove(file, ignored);
    }
    void run(std::initializer_list<const char*> lines) {
        for (const char* l : lines) {
            proc.submit_line(l);
        }
    }
    io::Document read() {
        std::error_code ignored;
        std::filesystem::remove(file, ignored);
        static std::uint64_t next_sync = std::uint64_t{1} << 41;
        const std::uint64_t id = next_sync++;
        engine.submit(SaveDocumentCommand{file.string()});
        engine.submit(SyncCommand{id});
        io::Document doc;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (std::chrono::steady_clock::now() < deadline) {
            // The engine does its commands in order: once the sync has come back, the save
            // is done and the snapshot shows the drawing as it was saved.
            engine.consume_snapshot();
            if (engine.snapshot().sync_id == id) {
                std::ifstream in(file, std::ios::binary);
                std::ostringstream text;
                text << in.rdbuf();
                if (in && io::parse_native(text.str(), doc).ok) return doc;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        FAIL("the drawing was not saved");
        return doc;
    }
};
double length_of(const io::DocLine& l) { return distance(l.a, l.b); }
} // namespace

TEST_CASE("Commands: two lines made parallel stay so through an edit, undo and redo") {
    Drawing d;
    d.run({"LINE", "0,0", "100,0", ""});
    d.run({"LINE", "0,30", "100,45", ""});
    d.run({"GCPARALLEL", "50,0", "50,37.5"});
    io::Document doc = d.read();
    REQUIRE(doc.lines.size() == 2);
    REQUIRE(doc.constraints.constraints.size() == 1);
    const auto parallel = [](const io::Document& x) {
        return std::abs(cross(normalized(x.lines[0].b - x.lines[0].a), normalized(x.lines[1].b - x.lines[1].a)));
    };
    CHECK(parallel(doc) < 1e-7);
    CHECK(distance(doc.lines[0].a, Vec2{0, 0}) + distance(doc.lines[0].b, Vec2{100, 0}) < 1e-6); // the first stayed

    // Turn the first: the second follows.
    d.engine.submit(SelectPickCommand{{50, 0}, 1.0});
    d.engine.submit(RotateSelectionCommand{{0, 0}, 0.5, 900});
    doc = d.read();
    CHECK(parallel(doc) < 1e-7);
    const auto turned = [](const io::Document& x) {
        double most = 0.0;
        for (const io::DocLine& l : x.lines) {
            most = std::max(most, std::abs((l.b - l.a).y / distance(l.a, l.b)));
        }
        return most;
    };
    CHECK(turned(doc) == Catch::Approx(std::sin(0.5)));

    d.engine.submit(UndoLastGroupCommand{});
    CHECK(turned(d.read()) < 1e-7);
    d.engine.submit(UndoLastGroupCommand{});
    doc = d.read();
    CHECK(doc.constraints.constraints.empty());
    CHECK(parallel(doc) > 0.1); // as it was drawn
    d.engine.submit(RedoLastGroupCommand{});
    doc = d.read();
    CHECK(doc.constraints.constraints.size() == 1);
    CHECK(parallel(doc) < 1e-7);
}

TEST_CASE("Commands: a line held parallel turns with the first through a quarter turn, keeping its length") {
    for (const double turn : {1.5707963267948966, 1.5533430342749532, 3.0}) { // 90, 89 and about 172 degrees
        CAPTURE(turn);
        Drawing d;
        d.run({"LINE", "0,0", "100,0", ""});
        d.run({"LINE", "0,30", "100,45", ""});
        d.run({"GCPARALLEL", "50,0", "50,37.5"});
        io::Document doc = d.read();
        REQUIRE(doc.lines.size() == 2);
        std::vector<double> lengths{length_of(doc.lines[0]), length_of(doc.lines[1])};
        std::sort(lengths.begin(), lengths.end());
        d.engine.submit(SelectPickCommand{{50, 0}, 1.0});
        d.engine.submit(RotateSelectionCommand{{0, 0}, turn, 900});
        doc = d.read();
        REQUIRE(doc.lines.size() == 2);
        CHECK(std::abs(cross(normalized(doc.lines[0].b - doc.lines[0].a), normalized(doc.lines[1].b - doc.lines[1].a))) < 1e-7);
        std::vector<double> after{length_of(doc.lines[0]), length_of(doc.lines[1])};
        std::sort(after.begin(), after.end());
        CHECK(after[0] == Catch::Approx(lengths[0]));
        CHECK(after[1] == Catch::Approx(lengths[1]));
    }
}

TEST_CASE("Commands: a dimension drives a line, by its value, a parameter and its text") {
    Drawing d;
    d.run({"LINE", "0,0", "80,0", ""});
    d.run({"-PARAMETERS", "N", "width", "120"});
    d.run({"DCALIGNED", "0,0", "80,0", "40,-10", "len=width/2"});
    io::Document doc = d.read();
    REQUIRE(doc.lines.size() == 1);
    CHECK(length_of(doc.lines[0]) == Catch::Approx(60.0));
    CHECK(distance(doc.lines[0].a, Vec2{0, 0}) < 1e-6);
    REQUIRE(doc.dims.size() == 1);
    CHECK(doc.dims[0].text_override == "fx: len=<>");
    CHECK(distance(doc.dims[0].a, doc.dims[0].b) == Catch::Approx(60.0));

    d.run({"-PARAMETERS", "E", "width", "200"});
    doc = d.read();
    CHECK(length_of(doc.lines[0]) == Catch::Approx(100.0));
    CHECK(distance(doc.dims[0].a, doc.dims[0].b) == Catch::Approx(100.0));

    d.run({"-PARAMETERS", "R", "width", "W"});
    doc = d.read();
    REQUIRE(doc.constraints.constraints.size() == 1);
    CHECK(doc.constraints.constraints[0].expression == "W/2");

    // Its text typed over.
    d.engine.submit(EditTextContentCommand{(doc.dims[0].a + doc.dims[0].b) * 0.5 + Vec2{0, -10}, 3.0, "len=W/4", 901});
    doc = d.read();
    CHECK(length_of(doc.lines[0]) == Catch::Approx(50.0));

    // What cannot be is refused.
    d.run({"-PARAMETERS", "E", "W", "len*2"});
    d.run({"-PARAMETERS", "E", "W", "0"});
    doc = d.read();
    CHECK(length_of(doc.lines[0]) == Catch::Approx(50.0));

    // The dimension erased: the line is free, the parameter stays.
    d.engine.submit(SelectPickCommand{(doc.dims[0].a + doc.dims[0].b) * 0.5 + Vec2{0, -10}, 1.0});
    d.engine.submit(EraseSelectionCommand{902});
    doc = d.read();
    CHECK(doc.dims.empty());
    CHECK(doc.constraints.constraints.empty());
    CHECK(doc.constraints.parameters.size() == 1);
    CHECK(doc.lines.size() == 1);
}

TEST_CASE("Commands: -PARAMETERS Delete says what still uses the parameter") {
    Drawing d;
    d.run({"-PARAMETERS", "N", "width", "120"});
    d.run({"-PARAMETERS", "N", "d1", "width"});
    d.run({"-PARAMETERS", "D", "width"});
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    d.engine.consume_snapshot();
    CHECK(d.engine.snapshot().status == "\"width\" is used by d1 = width, so it is not deleted.");
    io::Document doc = d.read();
    CHECK(doc.constraints.parameters.size() == 2); // kept
    d.run({"-PARAMETERS", "D", "d1"});
    d.run({"-PARAMETERS", "D", "width"});
    doc = d.read();
    CHECK(doc.constraints.parameters.empty());
}

TEST_CASE("Commands: DCLINEAR goes by the side, DCANGULAR and DCRADIUS measure what they drive") {
    Drawing d;
    d.run({"LINE", "0,0", "30,40", ""});
    d.run({"DCLINEAR", "0,0", "30,40", "15,60", "50"});  // above: horizontal
    d.run({"DCLINEAR", "0,0", "50,40", "-20,20", "20"}); // beside: vertical
    io::Document doc = d.read();
    REQUIRE(doc.lines.size() == 1);
    CHECK(doc.lines[0].b.x - doc.lines[0].a.x == Catch::Approx(50.0));
    CHECK(doc.lines[0].b.y - doc.lines[0].a.y == Catch::Approx(20.0));

    Drawing a;
    a.run({"LINE", "0,0", "100,0", ""});
    a.run({"LINE", "0,0", "60,60", ""});
    a.run({"DCANGULAR", "50,0", "30,30", "30,12", "60"});
    a.run({"CIRCLE", "200,0", "10"});
    a.run({"DCDIAMETER", "210,0", "230,0", ""});
    doc = a.read();
    REQUIRE(doc.dims.size() == 2);
    REQUIRE(doc.lines.size() == 2);
    const Vec2 u = doc.lines[0].b - doc.lines[0].a;
    const Vec2 w = doc.lines[1].b - doc.lines[1].a;
    CHECK(std::acos(dot(u, w) / (length(u) * length(w))) == Catch::Approx(to_radians(60.0)));
    CHECK(doc.constraints.constraints[1].value == Catch::Approx(20.0));
    CHECK(doc.constraints.constraints[1].name == "dia1");
}

TEST_CASE("Commands: AUTOCONSTRAIN keeps a rectangle of lines together, DELCONSTRAINT frees it") {
    Drawing d;
    d.run({"LINE", "0,0", "100,0", "100,50", "0,50", "0,0", ""});
    d.engine.submit(SelectAllCommand{});
    d.engine.submit(ConstraintToolCommand{ConstraintToolCommand::Op::Auto, 0.05, 700});
    io::Document doc = d.read();
    REQUIRE(doc.lines.size() == 4);
    CHECK(doc.constraints.constraints.size() >= 7);
    CHECK_FALSE(d.engine.snapshot().constraint_marks.empty());
    d.run({"CONSTRAINTBAR", "H"});
    (void)d.read();
    CHECK(d.engine.snapshot().constraint_marks.empty());

    d.run({"DCHORIZONTAL", "0,0", "100,0", "50,-10", "150"});
    doc = d.read();
    double right = 0.0;
    for (const io::DocLine& l : doc.lines) {
        right = std::max({right, l.a.x, l.b.x});
        CHECK((std::abs(l.a.x - l.b.x) < 1e-6 || std::abs(l.a.y - l.b.y) < 1e-6));
    }
    CHECK(right == Catch::Approx(150.0));

    d.engine.submit(SelectAllCommand{});
    d.engine.submit(ConstraintToolCommand{ConstraintToolCommand::Op::DeleteOfSelected, 0.05, 701});
    doc = d.read();
    CHECK(doc.constraints.constraints.empty());
    CHECK(doc.dims.empty()); // the dimension went with the constraint it showed
}

TEST_CASE("Commands: a constraint goes with a circle trimmed to an arc") {
    Drawing d;
    d.run({"CIRCLE", "0,0", "20"});
    d.run({"LINE", "0,0", "0,60", ""});
    d.run({"GCCOINCIDENT", "0,0", "0,0"});
    d.run({"LINE", "-40,5", "40,5", ""});
    io::Document doc = d.read();
    if (doc.constraints.constraints.size() == 1) { // the two points at the centre
        d.engine.submit(TrimPathCommand{{{0, -25}, {0, -15}}, false, 0.5, 702});
        doc = d.read();
        REQUIRE(doc.arcs.size() == 1);
        REQUIRE(doc.constraints.constraints.size() == 1);
        for (const ConstraintRef& r : doc.constraints.constraints[0].refs) {
            CHECK((r.part == 0 || r.part == 2));
        }
        CHECK(distance(doc.arcs[0].center, Vec2{0, 0}) < 1e-6);
    }
}

TEST_CASE("Constraints and parameters are kept in the drawing file; a broken record is refused") {
    io::Document doc;
    Constraint c;
    c.kind = ConstraintKind::Distance;
    c.refs = {{7, 0, true}, {7, 1, true}};
    c.name = "d1";
    c.expression = "w * 2 + 1";
    c.value = 21.0;
    c.dimension = 9;
    Constraint f;
    f.kind = ConstraintKind::Fix;
    f.refs = {{7, 2, true}};
    f.fixed = {1.5, -2.25};
    doc.constraints.constraints = {c, f};
    doc.constraints.parameters = {{"w", "10", 10.0}};
    doc.constraints.bars = false;
    const std::string text = io::serialize_native(doc);
    io::Document back;
    REQUIRE(io::parse_native(text, back).ok);
    CHECK(back.constraints == doc.constraints);
    for (const auto& [good, bad] : {std::pair<std::string, std::string>{"CONSTRAINT 12 ", "CONSTRAINT 99 "},
                                    {"PARAMETER w ", "PARAMETER 9w "}, {" 2 7 0 1 7 1 1 0", " 4 7 0 1 7 1 1 0"},
                                    {" 2 7 0 1 7 1 1 0", " 2 7 0 1 7 1 1 3"}, {" 2 7 0 1 7 1 1 0", " 2 0 0 1 7 1 1 0"}}) {
        std::string broken = text;
        const std::size_t at = broken.find(good);
        CAPTURE(good);
        REQUIRE(at != std::string::npos);
        broken.replace(at, good.size(), bad);
        io::Document none;
        CHECK_FALSE(io::parse_native(broken, none).ok);
    }
}

TEST_CASE("Commands: MOVE says an object held with GCFIX did not move", "[constraints]") {
    Drawing d;
    d.run({"LINE", "0,0", "100,0", ""});
    d.run({"GCFIX", "O", "50,0"});
    REQUIRE(d.read().constraints.constraints.size() == 1);
    d.engine.submit(SelectPickCommand{{50, 0}, 1.0});
    MoveSelectionCommand move{{10, 10}, 900};
    move.say = true;
    d.engine.submit(move);
    const auto said = [&](const std::string& what) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            d.engine.consume_snapshot();
            if (d.engine.snapshot().status == what) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    REQUIRE(said("The object is fixed (GCFIX) and was not moved."));
    const io::Document doc = d.read();
    CHECK(distance(doc.lines[0].a, Vec2{0, 0}) + distance(doc.lines[0].b, Vec2{100, 0}) < 1e-9);
}


// --- Smooth (GCSMOOTH): curvature continuity at the joint of a spline and another curve ---------

namespace {
ConstrainedShape spline_shape(const std::vector<Vec2>& ctrl, int degree = 3) {
    ConstrainedShape s{ConstrainedShape::Kind::Spline, {}, {}, false};
    s.degree = degree;
    s.knots = spline::clamped_knots(static_cast<int>(ctrl.size()), degree);
    for (const Vec2& p : ctrl) {
        s.v.insert(s.v.end(), {p.x, p.y});
    }
    return s;
}
std::vector<Vec2> controls_of(const ConstrainedShape& s) {
    std::vector<Vec2> out;
    for (std::size_t i = 0; i + 1 < s.v.size(); i += 2) {
        out.push_back({s.v[i], s.v[i + 1]});
    }
    return out;
}
/// A spline's direction and curvature leaving one end, worked out from points on the drawn curve
/// by finite differences, so that it does not rest on the solver's own formulas.
struct Leaving {
    Vec2 dir;
    double curvature;
};
Leaving leaving(const std::vector<Vec2>& ctrl, int degree, bool from_end) {
    const double h = 2e-3;
    Vec2 q[4];
    for (int i = 0; i < 4; ++i) {
        const double t = from_end ? 1.0 - h * i : h * i;
        q[i] = spline::evaluate(ctrl, degree, t);
    }
    const Vec2 d1 = (q[0] * -11.0 + q[1] * 18.0 - q[2] * 9.0 + q[3] * 2.0) / (6.0 * h);
    const Vec2 d2 = (q[0] * 2.0 - q[1] * 5.0 + q[2] * 4.0 - q[3]) / (h * h);
    return {d1 / length(d1), cross(d1, d2) / (length(d1) * length(d1) * length(d1))};
}
} // namespace

TEST_CASE("Smooth: a spline joins a line, an arc, a polyline and a spline with the same curvature") {
    const std::vector<Vec2> ctrl{{50, 3}, {62, 20}, {80, 25}, {95, 8}, {110, 14}};
    struct Case {
        const char* name;
        ConstrainedShape other;
        std::uint16_t part;
        std::uint16_t held; ///< the part of it kept where it is
        Vec2 dir;          ///< how the other curve leaves the joint at (50, 0)
        double curvature;  ///< and its curvature there, left positive
    };
    const double lean = 2.0 * std::atan(0.5);
    const std::vector<Case> cases{
        {"line", line(0, 0, 50, 0), 1, 0, {-1, 0}, 0.0},
        // An arc about (50, 40) that ends at (50, 0) going from left to right, so it leaves the joint to the left, turning right.
        {"arc", {ConstrainedShape::Kind::Arc, {50, 40, 40, -kPi / 2 - 0.6, -kPi / 2}, {}, false}, 1, 0, {-1, 0}, -1.0 / 40.0},
        {"polyline", {ConstrainedShape::Kind::Polyline, {0, 0, 20, 5, 50, 0}, {0.0, 0.0, 0.0}, false}, 2, 1, normalized(Vec2{-30, 5}), 0.0},
        // A bulge of 0.5 over a chord of 40: radius 25, and the end leans by half the sweep.
        {"arc segment of a polyline", {ConstrainedShape::Kind::Polyline, {10, 0, 50, 0}, {0.5, 0.0}, false}, 1, 0,
         Vec2{-std::cos(lean), -std::sin(lean)}, -1.0 / 25.0},
    };
    for (const Case& k : cases) {
        CAPTURE(k.name);
        ConstrainedShapes shapes{{1, k.other}, {2, spline_shape(ctrl)}};
        const Constraint smooth = with(ConstraintKind::Smooth, {{1, k.part, true}, {2, 0, true}}, shapes);
        REQUIRE(solve_constraints({smooth}, shapes, {{1, k.held, false}}));
        CHECK(constraint_error(smooth, shapes) < 1e-9);
        CHECK(shapes.at(1).v == k.other.v); // the first object stayed where it was
        const std::vector<Vec2> now = controls_of(shapes.at(2));
        CHECK(distance(now.front(), Vec2{50, 0}) < 1e-7); // joined
        // The tangent and the curvature of the curve as drawn, found by finite differences.
        const Leaving s = leaving(now, 3, false);
        CHECK(distance(s.dir, k.dir * -1.0) < 1e-5);
        CHECK(s.curvature == Catch::Approx(-k.curvature).margin(2e-4));
    }
    // Two splines: each leaves the joint the opposite way, and they bend opposite ways from it.
    ConstrainedShapes two{{1, spline_shape({{0, 5}, {15, -10}, {30, -3}, {50, 0}})}, {2, spline_shape(ctrl)}};
    const Constraint smooth = with(ConstraintKind::Smooth, {{1, 1, true}, {2, 0, true}}, two);
    REQUIRE(solve_constraints({smooth}, two, {{1, 0, false}}));
    const Leaving first = leaving(controls_of(two.at(1)), 3, true);
    const Leaving second = leaving(controls_of(two.at(2)), 3, false);
    CHECK(distance(first.dir, second.dir * -1.0) < 1e-5);
    CHECK(first.curvature + second.curvature == Catch::Approx(0.0).margin(2e-4));
    CHECK(std::abs(second.curvature) > 1e-4); // not just flat
}

TEST_CASE("Smooth: which curves and which ends it fits") {
    const ConstrainedShapes shapes{{1, line(0, 0, 10, 0)},
                                   {2, line(10, 0, 20, 5)},
                                   {3, spline_shape({{10, 0}, {14, 4}, {18, 4}, {22, 0}})},
                                   {4, spline_shape({{22, 0}, {26, -4}, {30, 4}})},
                                   {5, {ConstrainedShape::Kind::Polyline, {0, 0, 10, 0, 10, 10, 0, 10}, {}, true}},
                                   {6, {ConstrainedShape::Kind::Polyline, {0, 0, 10, 0, 10, 10}, {}, false}}};
    const auto fits = [&](std::uint16_t a, std::uint16_t pa, std::uint16_t b, std::uint16_t pb) {
        Constraint c;
        c.kind = ConstraintKind::Smooth;
        c.refs = {{a, pa, true}, {b, pb, true}};
        return constraint_fits(c, shapes);
    };
    CHECK(fits(1, 1, 3, 0));
    CHECK(fits(3, 1, 4, 0));
    CHECK(fits(6, 2, 4, 1));
    CHECK_FALSE(fits(1, 1, 2, 0));  // two lines: no spline
    CHECK_FALSE(fits(3, 0, 3, 1));  // one object
    CHECK_FALSE(fits(1, 2, 3, 0));  // the middle of a line is not an end
    CHECK_FALSE(fits(5, 0, 3, 0));  // a closed polyline has no ends
    CHECK_FALSE(fits(6, 1, 3, 0));  // a vertex inside a polyline
    Constraint c;
    c.kind = ConstraintKind::Smooth;
    c.refs = {{1, 0, false}, {3, 0, true}};
    CHECK_FALSE(constraint_fits(c, shapes)); // a curve, not an end
    CHECK_FALSE(is_dimensional(ConstraintKind::Smooth));
    CHECK(std::string(constraint_name(ConstraintKind::Smooth)) == "Smooth");
}

TEST_CASE("Smooth: it keeps the joint smooth while the first curve is moved, and with other constraints") {
    ConstrainedShapes shapes{{1, line(0, 0, 50, 0)}, {2, spline_shape({{50, 0}, {62, 6}, {80, 20}, {95, 8}, {110, 14}})}};
    const std::vector<Constraint> all{with(ConstraintKind::Smooth, {{1, 1, true}, {2, 0, true}}, shapes),
                                      with(ConstraintKind::Horizontal, {{1, 0, false}}, shapes)};
    REQUIRE(solve_constraints(all, shapes, {{1, 0, false}}));
    // The line is dragged up and turned: the spline follows, and stays smooth.
    shapes.at(1).v = {0, 10, 50, 22};
    REQUIRE(solve_constraints(all, shapes, {{1, 0, false}}));
    check_holds(all, shapes);
    CHECK(shapes.at(1).v[3] == Catch::Approx(shapes.at(1).v[1]).margin(1e-7));
    CHECK(distance(controls_of(shapes.at(2)).front(), shapes.at(1).point(1)) < 1e-7);
}

TEST_CASE("Commands: GCSMOOTH joins a spline to a line, and the spline follows the line") {
    Drawing d;
    d.run({"LINE", "0,0", "50,0", ""});
    d.engine.submit(AddSplineCommand{{{52, 4}, {64, 20}, {82, 26}, {96, 8}, {110, 14}}, 3, 900});
    d.run({"GCSMOOTH", "20,0", "110,14"});
    io::Document doc = d.read();
    REQUIRE(doc.constraints.constraints.size() == 1);
    CHECK(doc.constraints.constraints[0].kind == ConstraintKind::Smooth);
    REQUIRE(doc.splines.size() == 1);
    const auto joined = [](const io::Document& x) {
        const std::vector<Vec2>& c = x.splines[0].control_points;
        const Leaving s = leaving(c, 3, false);
        // Joined to the line's end, along the line, and as flat as it.
        return distance(c.front(), x.lines[0].b) + distance(s.dir, normalized(x.lines[0].b - x.lines[0].a)) + std::abs(s.curvature);
    };
    CHECK(joined(doc) < 1e-3);
    CHECK(distance(doc.lines[0].a, Vec2{0, 0}) + distance(doc.lines[0].b, Vec2{50, 0}) < 1e-6); // the first stayed

    // Move the line: the spline follows.
    d.engine.submit(SelectPickCommand{{20, 0}, 1.0});
    d.engine.submit(MoveSelectionCommand{{5, 12}, 901});
    doc = d.read();
    CHECK(doc.lines[0].b.y == Catch::Approx(12.0));
    CHECK(joined(doc) < 1e-3);

    d.engine.submit(UndoLastGroupCommand{});
    CHECK(distance(d.read().lines[0].b, Vec2{50, 0}) < 1e-6);
    d.engine.submit(UndoLastGroupCommand{});
    CHECK(d.read().constraints.constraints.empty());
    d.engine.submit(RedoLastGroupCommand{});
    CHECK(d.read().constraints.constraints.size() == 1);
}

TEST_CASE("Commands: GCSMOOTH with the spline picked first does not shrink the line or the arc to nothing") {
    // A line is straight and the spline's end is not, so the line cannot follow: the spline gives way.
    Drawing d;
    d.engine.submit(AddSplineCommand{{{0, 0}, {3, 6}, {7, 6}, {10, 0}}, 3, 940});
    d.run({"LINE", "10,0", "20,-10", ""});
    d.run({"GCSMOOTH", "0,0", "19,-9"});
    io::Document doc = d.read();
    REQUIRE(doc.constraints.constraints.size() == 1);
    REQUIRE(doc.lines.size() == 1);
    CHECK(distance(doc.lines[0].a, Vec2{10, 0}) + distance(doc.lines[0].b, Vec2{20, -10}) < 1e-6);
    const Leaving s = leaving(doc.splines[0].control_points, 3, true);
    CHECK(distance(doc.splines[0].control_points.back(), doc.lines[0].a) < 1e-4);
    CHECK(distance(s.dir, normalized(doc.lines[0].a - doc.lines[0].b)) < 1e-3);
    CHECK(std::abs(s.curvature) < 2e-3);

    // An arc that bends the other way.
    Drawing e;
    e.engine.submit(AddSplineCommand{{{0, 0}, {3, 6}, {7, 6}, {10, 0}}, 3, 941});
    e.run({"ARC", "10,0", "15,-3", "20,0"});
    const auto before = e.read().arcs.at(0);
    e.run({"GCSMOOTH", "0,0", "15,-3"});
    doc = e.read();
    REQUIRE(doc.constraints.constraints.size() == 1);
    REQUIRE(doc.arcs.size() == 1);
    CHECK(doc.arcs[0].radius == Catch::Approx(before.radius));
    CHECK(distance(doc.arcs[0].center, before.center) < 1e-6);
    const Vec2 start = before.center + Vec2{std::cos(before.start_angle), std::sin(before.start_angle)} * before.radius;
    CHECK(distance(doc.splines[0].control_points.back(), start) < 1e-4);
    CHECK(std::abs(leaving(doc.splines[0].control_points, 3, true).curvature) == Catch::Approx(1.0 / before.radius).epsilon(0.03));
}

TEST_CASE("Commands: GEOMCONSTRAINT SMooth joins a spline to an arc at the ends nearest each other") {
    Drawing d;
    d.engine.submit(AddArcCommand{{50, 40}, 40.0, -kPi / 2 - 0.6, -kPi / 2, 920});
    const Vec2 end{50, 0};
    d.engine.submit(AddSplineCommand{{end + Vec2{8, 3}, end + Vec2{30, 25}, end + Vec2{60, 20}, end + Vec2{80, 5}}, 3, 921});
    const Vec2 on_arc = Vec2{50, 40} + Vec2{std::cos(-kPi / 2 - 0.3), std::sin(-kPi / 2 - 0.3)} * 40.0;
    char arc_pick[64];
    std::snprintf(arc_pick, sizeof arc_pick, "%.6f,%.6f", on_arc.x, on_arc.y);
    d.run({"GEOMCONSTRAINT", "SM", arc_pick, "130,5"});
    const io::Document doc = d.read();
    REQUIRE(doc.constraints.constraints.size() == 1);
    const Constraint& c = doc.constraints.constraints[0];
    CHECK(c.kind == ConstraintKind::Smooth);
    REQUIRE(c.refs.size() == 2);
    CHECK(c.refs[0].point);
    CHECK(c.refs[1].point);
    CHECK(c.refs[0].part == 1); // the arc's end
    CHECK(c.refs[1].part == 0); // the spline's start
    REQUIRE(doc.splines.size() == 1);
    const Leaving s = leaving(doc.splines[0].control_points, 3, false);
    CHECK(distance(doc.splines[0].control_points.front(), end) < 1e-6);
    CHECK(s.curvature == Catch::Approx(1.0 / 40.0).margin(2e-4)); // bends away from the arc as it leaves
    CHECK(distance(doc.arcs[0].center, Vec2{50, 40}) < 1e-9);       // the arc, picked first, stayed
}

TEST_CASE("Smooth is kept in the drawing file") {
    io::Document doc;
    Constraint c;
    c.kind = ConstraintKind::Smooth;
    c.refs = {{3, 1, true}, {4, 0, true}};
    doc.constraints.constraints = {c};
    io::Document back;
    REQUIRE(io::parse_native(io::serialize_native(doc), back).ok);
    CHECK(back.constraints == doc.constraints);
    CHECK(back.format_version == io::kFormatVersion);
}


// --- Constraints in DXF: our own XDATA and XRECORD (MUSACAD); other programs leave them be --------

namespace {
io::Document two_lines_with_constraints() {
    io::Document doc;
    for (const std::uint16_t id : {7, 9}) {
        io::DocLine l;
        l.a = {0, id * 3.0};
        l.b = {50, id * 3.0 + 5};
        l.props.field_id = id;
        doc.lines.push_back(l);
    }
    Constraint par;
    par.kind = ConstraintKind::Parallel;
    par.refs = {{7, 0, false}, {9, 0, false}};
    Constraint len;
    len.kind = ConstraintKind::Distance;
    len.refs = {{7, 0, true}, {7, 1, true}};
    len.name = "d1";
    len.expression = "w * 2 + 1";
    len.value = 21.0;
    len.dimension = 9;
    Constraint fix;
    fix.kind = ConstraintKind::Fix;
    fix.refs = {{9, 1, true}};
    fix.fixed = {50.125, -2.5e-3};
    Constraint smooth;
    smooth.kind = ConstraintKind::Smooth;
    smooth.refs = {{7, 1, true}, {9, 0, true}};
    doc.constraints.constraints = {par, len, fix, smooth};
    doc.constraints.parameters = {{"w", "10", 10.0}};
    doc.constraints.bars = false;
    return doc;
}
} // namespace

TEST_CASE("DXF: constraints, parameters and the numbers of their objects come back") {
    const io::Document doc = two_lines_with_constraints();
    for (const io::DxfVersion version : {io::DxfVersion::R2000, io::DxfVersion::R2007, io::DxfVersion::R2018}) {
        CAPTURE(static_cast<int>(version));
        const std::string text = io::serialize_dxf(doc, version);
        CHECK(text.find("MUSACAD_CONSTRAINTS") != std::string::npos);
        io::Document back;
        REQUIRE(io::parse_dxf(text, back).ok);
        CHECK(back.constraints == doc.constraints);
        REQUIRE(back.lines.size() == 2);
        CHECK(back.lines[0].props.field_id == 7);
        CHECK(back.lines[1].props.field_id == 9);
    }
}

TEST_CASE("DXF: a drawing with no constraints has none of it") {
    io::Document doc;
    io::DocLine l;
    l.b = {10, 0};
    l.props.field_id = 5;
    doc.lines.push_back(l);
    const std::string text = io::serialize_dxf(doc);
    CHECK(text.find("XRECORD") == std::string::npos);
    CHECK(text.find("\nOBJECT\n") == std::string::npos);
    io::Document back;
    REQUIRE(io::parse_dxf(text, back).ok);
    CHECK(back.constraints.empty());
    CHECK(back.lines[0].props.field_id == 0);
}

TEST_CASE("DXF: constraints that name what is not there, or a kind not known, are left out; a copied number is kept once") {
    io::Document doc = two_lines_with_constraints();
    Constraint lost;
    lost.kind = ConstraintKind::Horizontal;
    lost.refs = {{33, 0, false}};
    doc.constraints.constraints.push_back(lost);
    std::string text = io::serialize_dxf(doc);
    // A kind from a later version.
    const std::size_t at = text.find("MUSACAD_CONSTRAINTS");
    REQUIRE(at != std::string::npos);
    const std::size_t first = text.find("CONSTRAINT\n", at + 20);
    REQUIRE(first != std::string::npos);
    const std::size_t kind = text.find("\n70\n", first);
    text.replace(kind + 4, text.find('\n', kind + 4) - kind - 4, "77");
    io::Document back;
    REQUIRE(io::parse_dxf(text, back).ok);
    CHECK(back.constraints.constraints.size() == 3); // the parallel one, then those that remain
    for (const Constraint& c : back.constraints.constraints) {
        CHECK(c.kind != ConstraintKind::Parallel);
        CHECK(c.refs[0].object != 33);
    }
    // The same number on two objects, as a copy in another program has it.
    io::Document copy = two_lines_with_constraints();
    copy.lines[1].props.field_id = 7;
    io::Document twice;
    REQUIRE(io::parse_dxf(io::serialize_dxf(copy), twice).ok);
    CHECK(twice.lines[0].props.field_id == 7);
    CHECK(twice.lines[1].props.field_id == 0);
}

TEST_CASE("DXF: the file is well formed for other programs: every handle once, every reference to one") {
    const std::string text = io::serialize_dxf(two_lines_with_constraints());
    std::vector<std::pair<int, std::string>> pairs;
    std::istringstream in(text);
    std::string a, b;
    while (std::getline(in, a) && std::getline(in, b)) {
        if (!b.empty() && b.back() == '\r') {
            b.pop_back();
        }
        pairs.emplace_back(std::stoi(a), b);
    }
    std::set<std::string> handles;
    for (const auto& [c, v] : pairs) {
        if (c == 5) {
            CHECK(handles.insert(v).second);
        }
    }
    bool seen = false;
    for (std::size_t i = 0; i + 1 < pairs.size(); ++i) {
        if (pairs[i].first == 3 && pairs[i].second == "MUSACAD_CONSTRAINTS") {
            seen = true;
            CHECK(pairs[i + 1].first == 350);
            CHECK(handles.contains(pairs[i + 1].second)); // the XRECORD is there
        }
        if (pairs[i].first == 0 && pairs[i].second == "XRECORD") {
            CHECK(pairs[i + 1].first == 5);
            CHECK(pairs[i + 2].first == 330);
            CHECK(handles.contains(pairs[i + 2].second)); // owned by a dictionary that is there
            CHECK(pairs[i + 3].second == "AcDbXrecord");
        }
        if (pairs[i].first == 1001 && pairs[i].second == "MUSACAD") {
            CHECK(pairs[i + 1].second == "OBJECT");
        }
    }
    CHECK(seen);
}

TEST_CASE("DXF: constraints made here still keep a drawing after it goes through a DXF file") {
    const std::filesystem::path file = test_temp::dir() / "musa_constraints_roundtrip.dxf";
    {
        Drawing d;
        d.run({"LINE", "0,0", "100,0", ""});
        d.run({"LINE", "0,30", "100,45", ""});
        d.run({"GCPARALLEL", "50,0", "50,37.5"});
        d.engine.submit(AddSplineCommand{{{102, 3}, {120, 20}, {140, 24}, {170, 10}}, 3, 950});
        d.run({"GCSMOOTH", "20,0", "170,10"});
        REQUIRE(d.read().constraints.constraints.size() == 2);
        d.engine.submit(SaveDocumentCommand{file.string(), true, 2018});
        (void)d.read(); // after the save
    }
    Drawing d;
    d.engine.submit(OpenDocumentCommand{file.string(), true});
    io::Document doc = d.read();
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
    REQUIRE(doc.constraints.constraints.size() == 2);
    CHECK(doc.constraints.constraints[0].kind == ConstraintKind::Parallel);
    CHECK(doc.constraints.constraints[1].kind == ConstraintKind::Smooth);
    // And they work: turn the first line, and the second follows.
    d.engine.submit(SelectPickCommand{{50, 0}, 1.0});
    d.engine.submit(RotateSelectionCommand{{0, 0}, 0.4, 960});
    doc = d.read();
    REQUIRE(doc.lines.size() == 2);
    CHECK(std::abs(cross(normalized(doc.lines[0].b - doc.lines[0].a), normalized(doc.lines[1].b - doc.lines[1].a))) < 1e-7);
}
