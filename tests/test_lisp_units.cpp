// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// rtos, angtos, distof, angtof and how they follow LUNITS, LUPREC, AUNITS, AUPREC, DIMZIN and
// UNITMODE. "reference" marks the examples of Autodesk's AutoLISP Reference.

#include <catch2/catch_test_macros.hpp>

#include "lisp_test_util.hpp"

using lisp_test::Session;
using musacad::lisp::Value;

TEST_CASE("units: rtos in each mode", "[lisp][units]") {
    Session s;
    CHECK(s.eval("(rtos 17.5 1 4)") == "\"1.7500E+01\"");   // reference
    CHECK(s.eval("(rtos 17.5 2 2)") == "\"17.50\"");        // reference
    CHECK(s.eval("(rtos 17.5 3 2)") == "\"1'-5.50\\\"\"");  // reference
    CHECK(s.eval("(rtos 17.5 4 2)") == "\"1'-5 1/2\\\"\""); // reference
    CHECK(s.eval("(rtos 17.5 5 2)") == "\"17 1/2\"");       // reference
    CHECK(s.eval("(rtos 0.000123 1 2)") == "\"1.23E-04\"");
    CHECK(s.eval("(rtos 12345.678 1 3)") == "\"1.235E+04\"");
    CHECK(s.eval("(rtos 0 1 2)") == "\"0.00E+00\"");
}

TEST_CASE("units: rtos decimal rounding and signs", "[lisp][units]") {
    Session s;
    CHECK(s.eval("(rtos 3.14159265 2 4)") == "\"3.1416\"");
    CHECK(s.eval("(rtos 3.14159265 2 0)") == "\"3\"");
    CHECK(s.eval("(rtos 17.5 2 0)") == "\"18\"");          // a tie goes away from zero
    CHECK(s.eval("(rtos -17.5 2 0)") == "\"-18\"");
    CHECK(s.eval("(rtos 0.125 2 2)") == "\"0.13\"");
    CHECK(s.eval("(rtos 2.675 2 2)") == "\"2.68\"");
    CHECK(s.eval("(rtos -0.0004 2 2)") == "\"0.00\"");     // no minus sign in front of zero
    CHECK(s.eval("(rtos 5 2 2)") == "\"5.00\"");           // an integer is fine
    CHECK(s.eval("(rtos 1234567.891 2 3)") == "\"1234567.891\"");
    CHECK(s.eval("(rtos 100 2 8)") == "\"100.00000000\"");
}

TEST_CASE("units: rtos fractions and feet and inches", "[lisp][units]") {
    Session s;
    CHECK(s.eval("(rtos 17.25 5 3)") == "\"17 1/4\"");
    CHECK(s.eval("(rtos 17.5 5 0)") == "\"18\"");
    CHECK(s.eval("(rtos 0.5 5 2)") == "\"1/2\"");
    CHECK(s.eval("(rtos 0.0 5 2)") == "\"0\"");
    CHECK(s.eval("(rtos -3.75 5 2)") == "\"-3 3/4\"");
    CHECK(s.eval("(rtos 17.4999 5 2)") == "\"17 1/2\"");
    CHECK(s.eval("(rtos 17.9999 5 2)") == "\"18\"");       // the fraction rounds up into the whole
    CHECK(s.eval("(rtos 17.1875 5 4)") == "\"17 3/16\"");
    CHECK(s.eval("(rtos 24 4 2)") == "\"2'-0\\\"\"");
    CHECK(s.eval("(rtos 6 4 2)") == "\"0'-6\\\"\"");
    CHECK(s.eval("(rtos 6.5 4 2)") == "\"0'-6 1/2\\\"\"");
    CHECK(s.eval("(rtos 0.5 4 2)") == "\"0'-1/2\\\"\"");
    CHECK(s.eval("(rtos 143.9999 4 2)") == "\"12'-0\\\"\"");  // 11.9999 inches is a foot
    CHECK(s.eval("(rtos -17.5 4 2)") == "\"-1'-5 1/2\\\"\"");
    CHECK(s.eval("(rtos 100 3 1)") == "\"8'-4.0\\\"\"");
    CHECK(s.eval("(rtos 11.999 3 2)") == "\"1'-0.00\\\"\"");
}

TEST_CASE("units: rtos follows the drawing's settings", "[lisp][units]") {
    Session s;
    // with nothing set: decimal, 4 places (the AutoLISP defaults)
    CHECK(s.eval("(rtos 17.5)") == "\"17.5000\"");
    CHECK(s.eval("(rtos 17.5 2)") == "\"17.5000\"");
    s.host.variables["LUPREC"] = Value::integer(2);
    CHECK(s.eval("(rtos 17.5)") == "\"17.50\"");
    CHECK(s.eval("(rtos 17.5 1)") == "\"1.75E+01\"");
    s.host.variables["LUNITS"] = Value::integer(4);
    CHECK(s.eval("(rtos 17.5)") == "\"1'-5 1/2\\\"\"");
    s.host.variables["LUNITS"] = Value::integer(1);
    CHECK(s.eval("(rtos 17.5)") == "\"1.75E+01\"");
    CHECK(s.eval("(rtos 17.5 2)") == "\"17.50\""); // the mode given wins, the precision stays
    CHECK(s.eval("(rtos 17.5 2 0)") == "\"18\"");
}

TEST_CASE("units: rtos and DIMZIN", "[lisp][units]") {
    Session s;
    s.host.variables["DIMZIN"] = Value::integer(8); // no trailing zeros
    CHECK(s.eval("(rtos 17.5 2 4)") == "\"17.5\"");
    CHECK(s.eval("(rtos 17.0 2 4)") == "\"17\"");
    CHECK(s.eval("(rtos 17.5 1 4)") == "\"1.75E+01\"");
    s.host.variables["DIMZIN"] = Value::integer(4); // no leading zero
    CHECK(s.eval("(rtos 0.5 2 2)") == "\".50\"");
    CHECK(s.eval("(rtos -0.5 2 2)") == "\"-.50\"");
    CHECK(s.eval("(rtos 1.5 2 2)") == "\"1.50\"");
    s.host.variables["DIMZIN"] = Value::integer(3); // no 0 feet, no 0 inches
    s.host.variables["LUNITS"] = Value::integer(4);
    CHECK(s.eval("(rtos 24 4 2)") == "\"2'\"");
    CHECK(s.eval("(rtos 6 4 2)") == "\"6\\\"\"");
}

TEST_CASE("units: rtos errors", "[lisp][units]") {
    Session s;
    CHECK(s.eval("(rtos \"a\")") == "ERROR: bad argument type: numberp: \"a\"");
    CHECK(s.eval("(rtos 1.0 6)") == "ERROR: bad argument value: 6");
    CHECK(s.eval("(rtos 1.0 0)") == "ERROR: bad argument value: 0");
    CHECK(s.eval("(rtos 1.0 2 9)") == "ERROR: bad argument value: 9");
    CHECK(s.eval("(rtos 1.0 2 -1)") == "ERROR: bad argument value: -1");
}

TEST_CASE("units: angtos", "[lisp][units]") {
    Session s;
    CHECK(s.eval("(angtos pi 0 0)") == "\"180\"");
    CHECK(s.eval("(angtos pi 0 4)") == "\"180.0000\"");
    CHECK(s.eval("(angtos 3.14159 0 0)") == "\"180\"");         // reference
    CHECK(s.eval("(angtos 0.785398 0 2)") == "\"45.00\"");
    CHECK(s.eval("(angtos 0 0 2)") == "\"0.00\"");
    CHECK(s.eval("(angtos (* 2 pi) 0 2)") == "\"0.00\"");       // a full turn is 0
    CHECK(s.eval("(angtos -1.570796 0 0)") == "\"270\"");        // negative angles are turned positive
    CHECK(s.eval("(angtos (* 5 pi) 0 0)") == "\"180\"");        // and big ones taken round
    CHECK(s.eval("(angtos 6.283185 0 0)") == "\"0\"");          // rounds to 360, which is 0
    CHECK(s.eval("(angtos pi 2 0)") == "\"200g\"");
    CHECK(s.eval("(angtos pi 2 2)") == "\"200.00g\"");
    CHECK(s.eval("(angtos pi 3 4)") == "\"3.1416r\"");
    CHECK(s.eval("(angtos 1.0 3 2)") == "\"1.00r\"");
}

TEST_CASE("units: angtos degrees, minutes, seconds", "[lisp][units]") {
    Session s;
    CHECK(s.eval("(angtos (* pi 0.25) 1 0)") == "\"45d\"");
    CHECK(s.eval("(angtos (* pi 0.25) 1 1)") == "\"45d0'\"");
    CHECK(s.eval("(angtos (* pi 0.25) 1 2)") == "\"45d0'0\\\"\"");
    CHECK(s.eval("(angtos (* pi 0.25) 1 4)") == "\"45d0'0.00\\\"\"");
    CHECK(s.eval("(angtos (* (+ 45 (/ 30 60.0) (/ 15 3600.0)) (/ pi 180)) 1 2)") == "\"45d30'15\\\"\"");
    CHECK(s.eval("(angtos (* (+ 45 (/ 30 60.0) (/ 15.5 3600.0)) (/ pi 180)) 1 3)") == "\"45d30'15.5\\\"\"");
    CHECK(s.eval("(angtos (* (/ 59.9999 3600.0) (/ pi 180)) 1 2)") == "\"0d1'0\\\"\""); // 59.9999 seconds carry up
    CHECK(s.eval("(angtos (* (- 360 (/ 0.1 3600.0)) (/ pi 180)) 1 2)") == "\"0d0'0\\\"\"");
    CHECK(s.eval("(angtos pi 1 0)") == "\"180d\"");
}

TEST_CASE("units: angtos surveyor's units", "[lisp][units]") {
    Session s;
    CHECK(s.eval("(angtos (* pi 0.25) 4 0)") == "\"N 45d E\"");
    CHECK(s.eval("(angtos (* pi 0.75) 4 0)") == "\"N 45d W\"");
    CHECK(s.eval("(angtos (* pi 1.25) 4 0)") == "\"S 45d W\"");
    CHECK(s.eval("(angtos (* pi 1.75) 4 0)") == "\"S 45d E\"");
    CHECK(s.eval("(angtos 0 4 0)") == "\"E\"");
    CHECK(s.eval("(angtos (/ pi 2) 4 0)") == "\"N\"");
    CHECK(s.eval("(angtos pi 4 0)") == "\"W\"");
    CHECK(s.eval("(angtos (* pi 1.5) 4 0)") == "\"S\"");
    CHECK(s.eval("(angtos (* pi 0.25) 4 2)") == "\"N 45d0'0\\\" E\"");
    CHECK(s.eval("(angtos 0.0001 4 0)") == "\"E\"");  // closer than the precision shows
    s.host.variables["UNITMODE"] = Value::integer(1);
    CHECK(s.eval("(angtos (* pi 0.25) 4 2)") == "\"N45d0'0\\\"E\"");
}

TEST_CASE("units: angtos follows AUNITS and AUPREC", "[lisp][units]") {
    Session s;
    CHECK(s.eval("(angtos 0.785398)") == "\"45\"");        // degrees, no decimals
    s.host.variables["AUPREC"] = Value::integer(2);
    CHECK(s.eval("(angtos 0.785398)") == "\"45.00\"");
    s.host.variables["AUNITS"] = Value::integer(3);
    CHECK(s.eval("(angtos 0.785398)") == "\"0.79r\"");
    CHECK(s.eval("(angtos 0.785398 0)") == "\"45.00\"");
    CHECK(s.eval("(angtos 1 7)") == "ERROR: bad argument value: 7");
}

TEST_CASE("units: distof", "[lisp][units]") {
    Session s;
    CHECK(s.eval("(distof \"17.5\" 2)") == "17.5");
    CHECK(s.eval("(distof \"17.5\")") == "17.5");
    CHECK(s.eval("(distof \"-3\" 2)") == "-3.0");
    CHECK(s.eval("(distof \"1.75E+01\" 1)") == "17.5");
    CHECK(s.eval("(distof \"1.75e1\" 2)") == "17.5");
    CHECK(s.eval("(distof \"1'-5.50\\\"\" 3)") == "17.5");
    CHECK(s.eval("(distof \"1'-5 1/2\\\"\" 4)") == "17.5");
    CHECK(s.eval("(distof \"5'\" 4)") == "60.0");
    CHECK(s.eval("(distof \"6\\\"\" 4)") == "6.0");
    CHECK(s.eval("(distof \"-1'-6\\\"\" 4)") == "-18.0");
    CHECK(s.eval("(distof \"17.5\" 4)") == "17.5");             // plain inches
    CHECK(s.eval("(distof \"17 1/2\" 5)") == "17.5");
    CHECK(s.eval("(distof \"1/2\" 5)") == "0.5");
    CHECK(s.eval("(distof \"-3 3/4\" 5)") == "-3.75");
    CHECK(s.eval("(distof \"3\" 5)") == "3.0");
    CHECK(s.eval("(distof \"abc\" 2)") == "nil");
    CHECK(s.eval("(distof \"\" 2)") == "nil");
    CHECK(s.eval("(distof \"1.2.3\" 2)") == "nil");
    CHECK(s.eval("(distof \"12abc\" 2)") == "nil");
    CHECK(s.eval("(distof \"1/0\" 5)") == "nil");
    CHECK(s.eval("(distof \"5\" 9)") == "ERROR: bad argument value: 9");
    s.host.variables["LUNITS"] = Value::integer(5);
    CHECK(s.eval("(distof \"2 1/4\")") == "2.25");
}

TEST_CASE("units: angtof", "[lisp][units]") {
    Session s;
    CHECK(s.eval("(angtof \"45\" 0)") == "0.785398");
    CHECK(s.eval("(angtof \"45\")") == "0.785398");
    CHECK(s.eval("(angtof \"180\" 0)") == "3.14159");
    CHECK(s.eval("(angtof \"45d0'0\\\"\" 1)") == "0.785398");
    CHECK(s.eval("(angtof \"45d30'\" 1)") == "0.794125");
    CHECK(s.eval("(angtof \"45d30'15\\\"\" 1)") == "0.794198");
    CHECK(s.eval("(angtof \"50g\" 2)") == "0.785398");
    CHECK(s.eval("(angtof \"50\" 2)") == "0.785398");
    CHECK(s.eval("(angtof \"0.7854r\" 3)") == "0.7854");
    CHECK(s.eval("(angtof \"1.5\" 3)") == "1.5");
    CHECK(s.eval("(angtof \"N 45d E\" 4)") == "0.785398");
    CHECK(s.eval("(angtof \"N45dW\" 4)") == "2.35619");
    CHECK(s.eval("(angtof \"S 45d W\" 4)") == "3.92699");
    CHECK(s.eval("(angtof \"S 45d E\" 4)") == "5.49779");
    CHECK(s.eval("(angtof \"E\" 4)") == "0.0");
    CHECK(s.eval("(angtof \"N\" 4)") == "1.5708");
    CHECK(s.eval("(angtof \"W\" 4)") == "3.14159");
    CHECK(s.eval("(angtof \"S\" 4)") == "4.71239");
    CHECK(s.eval("(angtof \"abc\" 0)") == "nil");
    CHECK(s.eval("(angtof \"\" 0)") == "nil");
    CHECK(s.eval("(angtof \"45d30\" 1)") == "0.794125"); // the last part may have no mark
    CHECK(s.eval("(angtof \"N 95d E\" 4)") == "nil");
    CHECK(s.eval("(angtof \"45\" 7)") == "ERROR: bad argument value: 7");
}
