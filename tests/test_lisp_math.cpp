// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Arithmetic, comparison, math and bit functions. "reference" marks the examples of Autodesk's
// AutoLISP Reference.

#include <catch2/catch_test_macros.hpp>

#include "lisp_test_util.hpp"

using lisp_test::Session;

TEST_CASE("math: + - * /", "[lisp][math]") {
    Session s;
    CHECK(s.eval("(+ 1 2)") == "3");
    CHECK(s.eval("(+ 1 2 3 4.5)") == "10.5");
    CHECK(s.eval("(+ 1 2.0)") == "3.0");
    CHECK(s.eval("(+)") == "0");
    CHECK(s.eval("(+ 7)") == "7");
    CHECK(s.eval("(- 50 40)") == "10");        // reference
    CHECK(s.eval("(- 50 40.0)") == "10.0");    // reference
    CHECK(s.eval("(- 50 40.0 2.5)") == "7.5"); // reference
    CHECK(s.eval("(- 5)") == "-5");
    CHECK(s.eval("(- 5.5)") == "-5.5");
    CHECK(s.eval("(* 2 3)") == "6");           // reference
    CHECK(s.eval("(* 2 3.0)") == "6.0");       // reference
    CHECK(s.eval("(* 2 3 4.0)") == "24.0");
    CHECK(s.eval("(* -2 3)") == "-6");         // reference
    CHECK(s.eval("(/ 100 2)") == "50");        // reference
    CHECK(s.eval("(/ 100 2.0)") == "50.0");    // reference
    CHECK(s.eval("(/ 100 8.0)") == "12.5");    // reference
    CHECK(s.eval("(/ 100 8)") == "12");        // reference
    CHECK(s.eval("(/ 100 20 5)") == "1");      // reference
    CHECK(s.eval("(/ 100 20 5.0)") == "1.0");  // reference
    CHECK(s.eval("(/ 100 20.0 5)") == "1.0");  // reference
    CHECK(s.eval("(/ 5 2)") == "2");           // integer division drops the rest
    CHECK(s.eval("(/ -5 2)") == "-2");         // towards zero
    CHECK(s.eval("(/ 5 -2)") == "-2");
}

TEST_CASE("math: integers are 32 bits and wrap", "[lisp][math]") {
    Session s;
    CHECK(s.eval("(+ 2147483647 1)") == "-2147483648");
    CHECK(s.eval("(- -2147483647 2)") == "2147483647");
    CHECK(s.eval("(* 65536 65536)") == "0");
    CHECK(s.eval("(* 100000 100000)") == "1410065408");
    CHECK(s.eval("(abs -2147483648)") == "-2147483648");
    CHECK(s.eval("(- -2147483648)") == "-2147483648");
    CHECK(s.eval("(/ -2147483648 -1)") == "-2147483648");
    CHECK(s.eval("(1+ 2147483647)") == "-2147483648");
    CHECK(s.eval("(type 2147483648)") == "REAL"); // too big for an integer: a real
    CHECK(s.eval("(- 2147483648 2147483647)") == "1.0");
    CHECK(s.eval("(- (+ 2147483647.0 1) 2147483647)") == "1.0");
}

TEST_CASE("math: division by zero", "[lisp][math]") {
    Session s;
    CHECK(s.eval("(/ 5 0)") == "ERROR: divide by zero");
    CHECK(s.eval("(/ 5.0 0)") == "ERROR: divide by zero");
    CHECK(s.eval("(/ 5 0.0)") == "ERROR: divide by zero");
    CHECK(s.eval("(rem 5 0)") == "ERROR: divide by zero");
    CHECK(s.eval("(/ 0 5)") == "0");
}

TEST_CASE("math: 1+ 1- abs fix float", "[lisp][math]") {
    Session s;
    CHECK(s.eval("(1+ 5)") == "6");       // reference
    CHECK(s.eval("(1+ -17.5)") == "-16.5"); // reference
    CHECK(s.eval("(1- 5)") == "4");       // reference
    CHECK(s.eval("(1- -17.5)") == "-18.5"); // reference
    CHECK(s.eval("(abs 100)") == "100");  // reference
    CHECK(s.eval("(abs -100)") == "100"); // reference
    CHECK(s.eval("(abs -99.25)") == "99.25"); // reference
    CHECK(s.eval("(fix 3)") == "3");
    CHECK(s.eval("(fix 3.7)") == "3");
    CHECK(s.eval("(fix -3.7)") == "-3");
    CHECK(s.eval("(fix 0.99)") == "0");
    CHECK(s.eval("(type (fix 3000000000.0))") == "REAL"); // does not fit in an integer: stays real
    CHECK(s.eval("(float 3)") == "3.0");
    CHECK(s.eval("(float 3.75)") == "3.75");
    CHECK(s.eval("(float -2)") == "-2.0");
}

TEST_CASE("math: min and max", "[lisp][math]") {
    Session s;
    CHECK(s.eval("(max 4.07 -144)") == "4.07");     // reference
    CHECK(s.eval("(max -88 19.5 5 2)") == "19.5");  // reference
    CHECK(s.eval("(min 683 -10.0)") == "-10.0");    // reference
    CHECK(s.eval("(min 73 2 48 5)") == "2");        // reference
    CHECK(s.eval("(max 3 7 5)") == "7");
    CHECK(s.eval("(min 3 7 5)") == "3");
    CHECK(s.eval("(max 5)") == "5");
    CHECK(s.eval("(min 73 2.0 48 5)") == "2.0");    // one real makes the answer real
    CHECK(s.eval("(max 9 2.0)") == "9.0");
}

TEST_CASE("math: sqrt expt exp log", "[lisp][math]") {
    Session s;
    CHECK(s.eval("(sqrt 4)") == "2.0");
    CHECK(s.eval("(sqrt 2)") == "1.41421");
    CHECK(s.eval("(sqrt 0)") == "0.0");
    CHECK(s.eval("(expt 2 4)") == "16");      // reference
    CHECK(s.eval("(expt 3.0 2)") == "9.0");   // reference
    CHECK(s.eval("(expt 2 3.0)") == "8.0");
    CHECK(s.eval("(expt 2 0.5)") == "1.41421");
    CHECK(s.eval("(expt 2 -1)") == "0.5");
    CHECK(s.eval("(expt 10 9)") == "1000000000");
    CHECK(s.eval("(type (expt 10 10))") == "REAL"); // too big for an integer
    CHECK(s.eval("(exp 1.0)") == "2.71828");  // reference
    CHECK(s.eval("(exp 2.2)") == "9.02501");  // reference
    CHECK(s.eval("(exp -0.4)") == "0.67032"); // reference
    CHECK(s.eval("(log 4.5)") == "1.50408");  // reference
    CHECK(s.eval("(log 1.22)") == "0.198851"); // reference
    CHECK(s.eval("(log 1)") == "0.0");
}

TEST_CASE("math: sin cos atan", "[lisp][math]") {
    Session s;
    CHECK(s.eval("(sin 0)") == "0.0");
    CHECK(s.eval("(sin (/ pi 2))") == "1.0");
    CHECK(s.eval("(cos 0)") == "1.0");
    CHECK(s.eval("(cos pi)") == "-1.0");
    CHECK(s.eval("(sin 1.0)") == "0.841471");
    CHECK(s.eval("(atan 1)") == "0.785398");
    CHECK(s.eval("(atan 0.5)") == "0.463648");    // reference
    CHECK(s.eval("(atan 1.0)") == "0.785398");    // reference
    CHECK(s.eval("(atan 2.0 3.0)") == "0.588003"); // reference
    CHECK(s.eval("(atan 2.0 -3.0)") == "2.55359"); // reference
    CHECK(s.eval("(atan 1.0 0.0)") == "1.5708");   // reference
    CHECK(s.eval("(atan -1.0 0.0)") == "-1.5708");
}

TEST_CASE("math: gcd and rem", "[lisp][math]") {
    Session s;
    CHECK(s.eval("(gcd 12 20)") == "4");   // reference
    CHECK(s.eval("(gcd 150 28)") == "2");  // reference
    CHECK(s.eval("(gcd 0 5)") == "5");
    CHECK(s.eval("(gcd 12 18 27)") == "3");
    CHECK(s.eval("(rem 42 12)") == "6");     // reference
    CHECK(s.eval("(rem 12.0 16)") == "12.0"); // reference
    CHECK(s.eval("(rem 26 7.0)") == "5.0");
    CHECK(s.eval("(rem -7 3)") == "-1");     // the sign of the first number
    CHECK(s.eval("(rem 7 -3)") == "1");
    CHECK(s.eval("(rem 10 7 2)") == "1");
}

TEST_CASE("math: bit functions", "[lisp][math]") {
    Session s;
    CHECK(s.eval("(~ 3)") == "-4");       // reference
    CHECK(s.eval("(~ 100)") == "-101");   // reference
    CHECK(s.eval("(~ -4)") == "3");       // reference
    CHECK(s.eval("(logand 7 15 3)") == "3");   // reference
    CHECK(s.eval("(logand 2 3 15)") == "2");   // reference
    CHECK(s.eval("(logand 8 3 4)") == "0");    // reference
    CHECK(s.eval("(logior 1 2 4)") == "7");    // reference
    CHECK(s.eval("(logior 9 3)") == "11");     // reference
    CHECK(s.eval("(lsh 2 1)") == "4");         // reference
    CHECK(s.eval("(lsh 2 -1)") == "1");        // reference
    CHECK(s.eval("(lsh 40 2)") == "160");      // reference
    CHECK(s.eval("(lsh 1 31)") == "-2147483648");
    CHECK(s.eval("(lsh 1 32)") == "0");
    CHECK(s.eval("(lsh 40 -2)") == "10");
    CHECK(s.eval("(boole 1 12 5)") == "4");    // reference: AND
    CHECK(s.eval("(boole 6 12 5)") == "9");    // XOR
    CHECK(s.eval("(boole 7 12 5)") == "13");   // OR
    CHECK(s.eval("(boole 8 12 5)") == "-14");  // NOR: neither bit set
    CHECK(s.eval("(boole 2 12 5)") == "8");    // int1 and not int2
    CHECK(s.eval("(boole 4 12 5)") == "1");    // not int1 and int2
    CHECK(s.eval("(logand 1.5 2)") == "ERROR: bad argument type: fixnump: 1.5");
}

TEST_CASE("math: = /= < > <= >=", "[lisp][math]") {
    Session s;
    CHECK(s.eval("(= 4 4.0)") == "T");              // reference
    CHECK(s.eval("(= 20 388)") == "nil");           // reference
    CHECK(s.eval("(= 2.4 2.4 2.4)") == "T");        // reference
    CHECK(s.eval("(= 499 499 500)") == "nil");      // reference
    CHECK(s.eval("(= \"me\" \"me\")") == "T");      // reference
    CHECK(s.eval("(= \"me\" \"you\")") == "nil");   // reference
    CHECK(s.eval("(= 'a 'a)") == "T");
    CHECK(s.eval("(= nil nil)") == "T");
    CHECK(s.eval("(= 1 \"1\")") == "nil");
    CHECK(s.eval("(= '(1) '(1))") == "nil");        // two separate lists are not the same object
    CHECK(s.eval("(/= 10 20)") == "T");             // reference
    CHECK(s.eval("(/= \"you\" \"you\")") == "nil"); // reference
    CHECK(s.eval("(/= 5.43 5.43)") == "nil");       // reference
    CHECK(s.eval("(< 10 20)") == "T");              // reference
    CHECK(s.eval("(< \"b\" \"c\")") == "T");        // reference
    CHECK(s.eval("(< 357 33.2)") == "nil");         // reference
    CHECK(s.eval("(< 2 3 4 4)") == "nil");          // reference
    CHECK(s.eval("(< 2 3 4 14)") == "T");           // reference
    CHECK(s.eval("(<= 10 20)") == "T");
    CHECK(s.eval("(<= 5 5)") == "T");
    CHECK(s.eval("(<= 5 4)") == "nil");
    CHECK(s.eval("(> 120 17)") == "T");             // reference
    CHECK(s.eval("(> \"c\" \"b\")") == "T");
    CHECK(s.eval("(> 3 2 2)") == "nil");
    CHECK(s.eval("(>= 5 5)") == "T");
    CHECK(s.eval("(>= 5 6)") == "nil");
    CHECK(s.eval("(< \"Z\" \"a\")") == "T");        // by character code
    CHECK(s.eval("(= 5)") == "T");
}

TEST_CASE("math: minusp zerop numberp", "[lisp][math]") {
    Session s;
    CHECK(s.eval("(minusp -1)") == "T");       // reference
    CHECK(s.eval("(minusp -4.293)") == "T");   // reference
    CHECK(s.eval("(minusp 4)") == "nil");      // reference
    CHECK(s.eval("(minusp 0)") == "nil");
    CHECK(s.eval("(zerop 0)") == "T");         // reference
    CHECK(s.eval("(zerop 0.0)") == "T");       // reference
    CHECK(s.eval("(zerop 0.5)") == "nil");
    CHECK(s.eval("(zerop 1)") == "nil");
    CHECK(s.eval("(numberp 4)") == "T");       // reference
    CHECK(s.eval("(numberp 4.0)") == "T");
    CHECK(s.eval("(numberp \"4\")") == "nil");
    CHECK(s.eval("(numberp nil)") == "nil");
    CHECK(s.eval("(minusp \"a\")") == "ERROR: bad argument type: numberp: \"a\"");
}
