// The measurements in the Properties panel: lengths, areas, angles, sizes and totals of the
// selected objects.

#include <chrono>
#include <cmath>
#include <numbers>
#include <string>
#include <thread>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "musacad/core/geometry_engine.hpp"

using namespace musacad::core;
using Catch::Approx;

namespace {

constexpr double kPiHere = std::numbers::pi;

struct Desk {
    GeometryEngine engine;
    std::size_t objects = 0;
    Desk() { engine.start(); }
    ~Desk() { engine.stop(); }

    void add(Command c) {
        engine.submit(std::move(c));
        ++objects;
    }
    SelectionSummary select_all() {
        engine.submit(SelectAllCommand{});
        return wait([&](const SelectionSummary& s) { return s.count == static_cast<int>(objects); });
    }
    template <class Pred> SelectionSummary wait(Pred pred) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            engine.consume_snapshot();
            if (pred(engine.snapshot().selection_summary)) {
                return engine.snapshot().selection_summary;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        FAIL("the selection did not arrive");
        return {};
    }
};

const PropertyField* find(const SelectionSummary& s, PropertyId id) {
    for (const PropertyField& f : s.fields) {
        if (f.id == id) {
            return &f;
        }
    }
    return nullptr;
}
double number(const SelectionSummary& s, PropertyId id) {
    const PropertyField* f = find(s, id);
    REQUIRE(f != nullptr);
    CHECK_FALSE(f->varies);
    if (f->editor == PropEditor::ReadOnly) {
        CHECK_FALSE(f->value.text.empty()); // what the panel shows
    }
    return f->value.num;
}
std::string label(const SelectionSummary& s, PropertyId id) {
    const PropertyField* f = find(s, id);
    return f == nullptr ? std::string() : f->label;
}

} // namespace

TEST_CASE("Properties measure a rectangle, also a turned one") {
    Desk d;
    const double angle = GENERATE_COPY(0.0, 0.5);
    const auto at = [&](double x, double y) {
        return Vec2{1000.0 + x * std::cos(angle) - y * std::sin(angle), x * std::sin(angle) + y * std::cos(angle)};
    };
    d.add(AddPolylineCommand{{at(0, 0), at(20, 0), at(20, 50), at(0, 50)}, true, 1});
    const SelectionSummary s = d.select_all();
    CHECK(number(s, PropertyId::RectangleLength) == Approx(50.0));
    CHECK(number(s, PropertyId::RectangleWidth) == Approx(20.0));
    CHECK(number(s, PropertyId::MeasureLength) == Approx(140.0));
    CHECK(label(s, PropertyId::MeasureLength) == "Perimeter");
    CHECK(number(s, PropertyId::MeasureArea) == Approx(1000.0));
    CHECK(number(s, PropertyId::VertexCount) == 4.0);
    CHECK(find(s, PropertyId::TotalArea) == nullptr);
    if (angle == 0.0) {
        CHECK(number(s, PropertyId::SizeX) == Approx(20.0));
        CHECK(number(s, PropertyId::SizeY) == Approx(50.0));
    }
}

TEST_CASE("Properties measure polylines: arcs exactly, open ones by their own length") {
    SECTION("a slot with round ends") {
        Desk d;
        AddPolylineCommand slot{{{0, 0}, {40, 0}, {40, 10}, {0, 10}}, true, 1};
        slot.bulges = {0.0, 1.0, 0.0, 1.0};
        d.add(slot);
        const SelectionSummary s = d.select_all();
        CHECK(find(s, PropertyId::RectangleLength) == nullptr);
        CHECK(number(s, PropertyId::MeasureLength) == Approx(80.0 + 10.0 * kPiHere).epsilon(1e-12));
        CHECK(number(s, PropertyId::MeasureArea) == Approx(400.0 + 25.0 * kPiHere).epsilon(1e-12));
        CHECK(number(s, PropertyId::SizeX) == Approx(50.0));
    }
    SECTION("an open one") {
        Desk d;
        d.add(AddPolylineCommand{{{0, 0}, {30, 0}, {30, 40}}, false, 1});
        const SelectionSummary s = d.select_all();
        CHECK(number(s, PropertyId::MeasureLength) == Approx(70.0));
        CHECK(label(s, PropertyId::MeasureLength) == "Length");
        CHECK(number(s, PropertyId::MeasureArea) == Approx(600.0)); // as if closed, like AREA
    }
    SECTION("closed by its last vertex") {
        Desk d;
        d.add(AddPolylineCommand{{{0, 0}, {30, 0}, {30, 10}, {0, 10}, {0, 0}}, false, 1});
        const SelectionSummary s = d.select_all();
        CHECK(number(s, PropertyId::RectangleLength) == Approx(30.0));
        CHECK(number(s, PropertyId::MeasureLength) == Approx(80.0));
    }
}

TEST_CASE("Properties measure lines, arcs and ellipses") {
    SECTION("a line") {
        Desk d;
        d.add(AddLineCommand{{10, 10}, {7, 6}, 1});
        const SelectionSummary s = d.select_all();
        CHECK(find(s, PropertyId::GeomLength)->value.text == "5");
        CHECK(number(s, PropertyId::DeltaX) == Approx(-3.0));
        CHECK(number(s, PropertyId::DeltaY) == Approx(-4.0));
        CHECK(find(s, PropertyId::MeasureAngle)->value.text == "233.1301\u00B0");
    }
    SECTION("an arc across east") {
        Desk d;
        d.add(AddArcCommand{{0, 0}, 10.0, 1.5 * kPiHere, 0.5 * kPiHere, 1});
        const SelectionSummary s = d.select_all();
        CHECK(number(s, PropertyId::MeasureLength) == Approx(10.0 * kPiHere));
        CHECK(number(s, PropertyId::MeasureArea) == Approx(50.0 * kPiHere));
        CHECK(find(s, PropertyId::TotalAngle)->value.text == "180\u00B0");
        CHECK(find(s, PropertyId::StartAngle)->value.text == "270\u00B0");
    }
    SECTION("an ellipse") {
        Desk d;
        AddEllipseCommand e;
        e.center = {5, 5};
        e.major = {0, 10};
        e.ratio = 0.5;
        d.add(e);
        const SelectionSummary s = d.select_all();
        CHECK(number(s, PropertyId::MajorRadius) == Approx(10.0));
        CHECK(number(s, PropertyId::MinorRadius) == Approx(5.0));
        CHECK(number(s, PropertyId::MeasureArea) == Approx(50.0 * kPiHere));
        CHECK(number(s, PropertyId::MeasureLength) == Approx(48.44224110273838).epsilon(1e-10));
        CHECK(label(s, PropertyId::MeasureLength) == "Perimeter");
    }
}

TEST_CASE("A circle's diameter, circumference and area set its radius") {
    Desk d;
    d.add(AddCircleCommand{{0, 0}, 5.0, 1});
    const SelectionSummary s = d.select_all();
    CHECK(number(s, PropertyId::GeomDiameter) == Approx(10.0));
    CHECK(number(s, PropertyId::MeasureLength) == Approx(10.0 * kPiHere));
    CHECK(number(s, PropertyId::MeasureArea) == Approx(25.0 * kPiHere));
    std::uint64_t group = 10;
    for (const auto& [id, value] : {std::pair{PropertyId::GeomDiameter, 30.0}, std::pair{PropertyId::MeasureLength, 40.0 * kPiHere},
                                    std::pair{PropertyId::MeasureArea, 49.0 * kPiHere}}) {
        PropertyValue v;
        v.num = value;
        d.engine.submit(SetPropertyCommand{id, v, group++});
        const double radius = id == PropertyId::GeomDiameter ? 15.0 : id == PropertyId::MeasureLength ? 20.0 : 7.0;
        const SelectionSummary now = d.wait([&](const SelectionSummary& n) {
            const PropertyField* r = find(n, PropertyId::GeomRadius);
            return r != nullptr && std::abs(r->value.num - radius) < 1e-9;
        });
        CHECK(number(now, id) == Approx(value));
    }
}

TEST_CASE("Several objects: what they share, what varies, and the totals") {
    SECTION("rectangles of one width") {
        Desk d;
        d.add(AddPolylineCommand{{{0, 0}, {20, 0}, {20, 10}, {0, 10}}, true, 1});
        d.add(AddPolylineCommand{{{50, 0}, {80, 0}, {80, 10}, {50, 10}}, true, 1});
        const SelectionSummary s = d.select_all();
        CHECK(number(s, PropertyId::RectangleWidth) == Approx(10.0));
        CHECK(find(s, PropertyId::RectangleLength)->varies);
        CHECK(number(s, PropertyId::TotalArea) == Approx(500.0));
        CHECK(number(s, PropertyId::TotalLength) == Approx(140.0));
    }
    SECTION("an open and a closed polyline") {
        Desk d;
        d.add(AddPolylineCommand{{{0, 0}, {20, 0}, {20, 10}, {0, 10}}, true, 1});
        d.add(AddPolylineCommand{{{50, 0}, {80, 0}, {80, 10}}, false, 1});
        const SelectionSummary s = d.select_all();
        CHECK(find(s, PropertyId::RectangleWidth) == nullptr);
        CHECK(label(s, PropertyId::MeasureLength) == "Length");
        CHECK(find(s, PropertyId::TotalArea) == nullptr); // one area is no sum
        CHECK(number(s, PropertyId::TotalLength) == Approx(100.0));
    }
    SECTION("different kinds") {
        Desk d;
        d.add(AddLineCommand{{0, 0}, {10, 0}, 1});
        d.add(AddCircleCommand{{50, 0}, 1.0, 1});
        d.add(AddPolylineCommand{{{0, 20}, {4, 20}, {4, 23}}, true, 1});
        const SelectionSummary s = d.select_all();
        CHECK(find(s, PropertyId::MeasureArea) == nullptr);
        CHECK(number(s, PropertyId::TotalLength) == Approx(22.0 + 2.0 * kPiHere));
        CHECK(number(s, PropertyId::TotalArea) == Approx(6.0 + kPiHere));
    }
}
