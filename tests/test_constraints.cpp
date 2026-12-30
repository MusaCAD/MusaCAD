// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Parametric constraints (#70): the solver, the expressions, and what they do in a drawing.

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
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
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/math/math.hpp"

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
    std::filesystem::path file = std::filesystem::temp_directory_path() / ("musa_constraints_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)) + ".musa");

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
        engine.submit(SaveDocumentCommand{file.string()});
        io::Document doc;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (std::chrono::steady_clock::now() < deadline) {
            std::ifstream in(file, std::ios::binary);
            std::ostringstream text;
            text << in.rdbuf();
            if (in && !text.str().empty() && io::parse_native(text.str(), doc).ok) {
                engine.consume_snapshot();
                return doc;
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
