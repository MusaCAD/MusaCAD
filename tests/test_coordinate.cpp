#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/command/coordinate.hpp"

using namespace musacad::command;
using musacad::core::Vec2;
using Catch::Approx;

TEST_CASE("Coordinate: absolute") {
    const CoordParse p = parse_coordinate("10,20", std::nullopt);
    REQUIRE(p.ok);
    REQUIRE(p.point.x == Approx(10.0));
    REQUIRE(p.point.y == Approx(20.0));
}

TEST_CASE("Coordinate: relative cartesian") {
    const CoordParse p = parse_coordinate("@100,0", Vec2{5.0, 5.0});
    REQUIRE(p.ok);
    REQUIRE(p.point.x == Approx(105.0));
    REQUIRE(p.point.y == Approx(5.0));
}

TEST_CASE("Coordinate: polar relative") {
    const CoordParse p = parse_coordinate("@10<90", Vec2{0.0, 0.0});
    REQUIRE(p.ok);
    REQUIRE(p.point.x == Approx(0.0).margin(1e-9));
    REQUIRE(p.point.y == Approx(10.0));

    const CoordParse q = parse_coordinate("@10<0", Vec2{1.0, 2.0});
    REQUIRE(q.ok);
    REQUIRE(q.point.x == Approx(11.0));
    REQUIRE(q.point.y == Approx(2.0));
}

TEST_CASE("Coordinate: relative needs a previous point") {
    const CoordParse p = parse_coordinate("@1,1", std::nullopt);
    REQUIRE_FALSE(p.ok);
    REQUIRE_FALSE(p.error.empty());
}

TEST_CASE("Coordinate: malformed is rejected") {
    REQUIRE_FALSE(parse_coordinate("abc", std::nullopt).ok);
    REQUIRE_FALSE(parse_coordinate("10,", std::nullopt).ok);
    REQUIRE_FALSE(parse_coordinate("10 20", std::nullopt).ok);
    REQUIRE_FALSE(parse_coordinate("@5", Vec2{0, 0}).ok);
}

TEST_CASE("Coordinate: bare number") {
    double v = 0.0;
    REQUIRE(parse_number("42.5", v));
    REQUIRE(v == Approx(42.5));
    REQUIRE_FALSE(parse_number("4,2", v));
    REQUIRE_FALSE(parse_number("", v));
}

TEST_CASE("direct distance entry: a bare number goes along the cursor's bearing; @ is the last point") {
    using musacad::command::parse_coordinate;
    const musacad::core::Vec2 last{10.0, 10.0};
    const auto d = parse_coordinate("5", last, musacad::core::kHalfPi); // the cursor is straight up
    REQUIRE(d.ok);
    REQUIRE(d.point.x == Approx(10.0));
    REQUIRE(d.point.y == Approx(15.0));
    REQUIRE(d.interpretation.find("direct distance") != std::string::npos);
    const auto at = parse_coordinate("@", last, std::nullopt);
    REQUIRE(at.ok);
    REQUIRE(at.point.x == Approx(10.0));
    REQUIRE(at.point.y == Approx(10.0));
    // Without a cursor direction a bare number is not a point.
    REQUIRE(!parse_coordinate("5", last, std::nullopt).ok);
    REQUIRE(!parse_coordinate("5", std::nullopt, musacad::core::kHalfPi).ok);
    // The usual forms are untouched.
    REQUIRE(parse_coordinate("3,4", last, musacad::core::kHalfPi).point.x == Approx(3.0));
    REQUIRE(parse_coordinate("@3<0", last, musacad::core::kHalfPi).point.x == Approx(13.0));
}

TEST_CASE("Coordinate: a polar angle follows the base angle and direction of UNITS (#215)") {
    musacad::core::DrawingUnits u;
    u.base_angle = musacad::core::to_radians(90.0); // angle 0 is north
    const CoordParse p = parse_coordinate("@10<0", Vec2{0.0, 0.0}, std::nullopt, {}, u);
    REQUIRE(p.ok);
    REQUIRE(p.point.x == Approx(0.0).margin(1e-9));
    REQUIRE(p.point.y == Approx(10.0));

    u.clockwise = true; // 90 turns clockwise from north: east
    const CoordParse q = parse_coordinate("@10<90", Vec2{0.0, 0.0}, std::nullopt, {}, u);
    REQUIRE(q.ok);
    REQUIRE(q.point.x == Approx(10.0));
    REQUIRE(q.point.y == Approx(0.0).margin(1e-9));
}
