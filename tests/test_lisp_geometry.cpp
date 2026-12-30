// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// polar, angle, distance, inters. "reference" marks the examples of Autodesk's AutoLISP
// Reference.

#include <catch2/catch_test_macros.hpp>

#include "lisp_test_util.hpp"

using lisp_test::Session;

TEST_CASE("geometry: distance", "[lisp][geometry]") {
    Session s;
    CHECK(s.eval("(distance '(1.0 2.5 3.0) '(7.7 2.5 3.0))") == "6.7");  // reference
    CHECK(s.eval("(distance '(0 0) '(3 4))") == "5.0");
    CHECK(s.eval("(distance '(1 2 3) '(4 6 15))") == "13.0");           // in 3D
    CHECK(s.eval("(distance '(0 0 0) '(3 4 100))") == "100.125");
    CHECK(s.eval("(distance '(0 0) '(3 4 100))") == "5.0");             // one point is 2D: in the plane
    CHECK(s.eval("(distance '(1 1) '(1 1))") == "0.0");
    CHECK(s.eval("(distance nil '(1 1))") == "ERROR: bad argument type: 2D/3D point: nil");
    CHECK(s.eval("(distance '(1) '(1 1))") == "ERROR: bad argument type: 2D/3D point: (1)");
    CHECK(s.eval("(distance '(1 2 3 4) '(1 1))") == "ERROR: bad argument type: 2D/3D point: (1 2 3 4)");
    CHECK(s.eval("(distance '(1 \"a\") '(1 1))") == "ERROR: bad argument type: 2D/3D point: (1 \"a\")");
}

TEST_CASE("geometry: angle", "[lisp][geometry]") {
    Session s;
    CHECK(s.eval("(angle '(1.0 1.0) '(1.0 4.0))") == "1.5708");   // reference
    CHECK(s.eval("(angle '(5.0 1.33) '(2.4 1.33))") == "3.14159"); // reference
    CHECK(s.eval("(angle '(0 0) '(1 0))") == "0.0");
    CHECK(s.eval("(angle '(0 0) '(1 1))") == "0.785398");
    CHECK(s.eval("(angle '(0 0) '(0 -1))") == "4.71239");          // 0 to 2 pi, never negative
    CHECK(s.eval("(angle '(0 0) '(-1 -1))") == "3.92699");
    CHECK(s.eval("(angle '(0 0) '(0 0))") == "0.0");
    CHECK(s.eval("(angle '(0 0 5) '(1 1 9))") == "0.785398");       // the Z is ignored
    CHECK(s.eval("(angle 5 '(1 1))") == "ERROR: bad argument type: 2D/3D point: 5");
}

TEST_CASE("geometry: polar", "[lisp][geometry]") {
    Session s;
    CHECK(s.eval("(polar '(1.0 1.0 3.5) 0.785398 1.414214)") == "(2.0 2.0 3.5)"); // reference
    CHECK(s.eval("(polar '(0 0) 0 5)") == "(5.0 0.0)");              // a 2D point stays 2D
    CHECK(s.eval("(polar '(1 2) (/ pi 2) 3)") == "(1.0 5.0)");
    CHECK(s.eval("(polar '(1 2 7) pi 1)") == "(0.0 2.0 7.0)");
    CHECK(s.eval("(polar '(0 0) 0 -2)") == "(-2.0 0.0)");
    CHECK(s.eval("(polar nil 0 1)") == "ERROR: bad argument type: 2D/3D point: nil");
    CHECK(s.eval("(polar '(0 0) \"a\" 1)") == "ERROR: bad argument type: numberp: \"a\"");
}

TEST_CASE("geometry: inters", "[lisp][geometry]") {
    Session s;
    s.eval("(setq a '(1.0 1.0) b '(9.0 9.0) c '(4.0 1.0) d '(4.0 2.0))");
    CHECK(s.eval("(inters a b c d)") == "nil");        // reference: the segments do not meet
    CHECK(s.eval("(inters a b c d T)") == "nil");      // reference
    CHECK(s.eval("(inters a b c d nil)") == "(4.0 4.0)"); // reference: the lines do
    CHECK(s.eval("(inters '(0 0) '(10 10) '(0 10) '(10 0))") == "(5.0 5.0)");
    CHECK(s.eval("(inters '(0 0) '(10 0) '(5 -5) '(5 5))") == "(5.0 0.0)");
    CHECK(s.eval("(inters '(0 0) '(10 0) '(0 5) '(10 5))") == "nil");           // parallel
    CHECK(s.eval("(inters '(0 0) '(10 0) '(0 5) '(10 5) nil)") == "nil");
    CHECK(s.eval("(inters '(0 0) '(10 0) '(20 0) '(30 0) nil)") == "nil");      // on one line
    CHECK(s.eval("(inters '(0 0) '(10 0) '(10 0) '(10 5))") == "(10.0 0.0)");   // they touch at an end
    CHECK(s.eval("(inters '(0 0) '(10 0) '(10.001 -1) '(10.001 1))") == "nil");
    CHECK(s.eval("(inters '(0 0) '(0 0) '(0 1) '(1 1))") == "nil");             // a point is not a line
    // 3D: all four points 3D and the lines really meet
    CHECK(s.eval("(inters '(0 0 0) '(10 10 10) '(0 10 0) '(10 0 10))") == "(5.0 5.0 5.0)");
    CHECK(s.eval("(inters '(0 0 0) '(10 10 0) '(0 10 5) '(10 0 5))") == "nil");  // they pass above each other
    CHECK(s.eval("(inters '(0 0 0) '(10 10 0) '(0 10) '(10 0))") == "(5.0 5.0)"); // one is 2D: in the plane
}
