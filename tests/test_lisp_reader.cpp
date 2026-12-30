// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The AutoLISP reader: what text becomes.

#include <catch2/catch_test_macros.hpp>

#include "musacad/lisp/printer.hpp"
#include "musacad/lisp/reader.hpp"

using namespace musacad::lisp;

namespace {

/// The first form of `text`, written back with prin1; "EOF" or "ERROR: ..." when it is not a form.
std::string read_back(std::string_view text) {
    SymbolTable syms;
    Reader r(text, syms);
    Value v;
    switch (r.next(v)) {
    case ReadStatus::Ok:
        return print_value(v, true);
    case ReadStatus::Eof:
        return "EOF";
    case ReadStatus::Error:
        break;
    }
    return "ERROR: " + r.error();
}

} // namespace

TEST_CASE("reader: integers and reals", "[lisp][reader]") {
    SymbolTable syms;
    Value v;
    REQUIRE(parse_lisp_number("12", v));
    CHECK(v.is_int());
    CHECK(v.as_int() == 12);
    REQUIRE(parse_lisp_number("-7", v));
    CHECK(v.as_int() == -7);
    REQUIRE(parse_lisp_number("+7", v));
    CHECK(v.as_int() == 7);
    REQUIRE(parse_lisp_number("3.5", v));
    CHECK(v.is_real());
    CHECK(v.as_real() == 3.5);
    REQUIRE(parse_lisp_number(".5", v));
    CHECK(v.as_real() == 0.5);
    REQUIRE(parse_lisp_number("-.5", v));
    CHECK(v.as_real() == -0.5);
    REQUIRE(parse_lisp_number("5.", v));
    CHECK(v.is_real());
    CHECK(v.as_real() == 5.0);
    REQUIRE(parse_lisp_number("1e3", v));
    CHECK(v.is_real());
    CHECK(v.as_real() == 1000.0);
    REQUIRE(parse_lisp_number("2.5E-2", v));
    CHECK(v.as_real() == 0.025);
}

TEST_CASE("reader: integers have 32 bits, a bigger one is a real", "[lisp][reader]") {
    Value v;
    REQUIRE(parse_lisp_number("2147483647", v));
    CHECK(v.is_int());
    CHECK(v.as_int() == 2147483647);
    REQUIRE(parse_lisp_number("-2147483648", v));
    CHECK(v.is_int());
    CHECK(v.as_int() == -2147483647 - 1);
    REQUIRE(parse_lisp_number("2147483648", v));
    CHECK(v.is_real());
    CHECK(v.as_real() == 2147483648.0);
    REQUIRE(parse_lisp_number("99999999999999999999", v));
    CHECK(v.is_real());
}

TEST_CASE("reader: tokens that are not numbers are symbols", "[lisp][reader]") {
    Value v;
    CHECK_FALSE(parse_lisp_number("1+", v));
    CHECK_FALSE(parse_lisp_number("1-", v));
    CHECK_FALSE(parse_lisp_number("-", v));
    CHECK_FALSE(parse_lisp_number("+", v));
    CHECK_FALSE(parse_lisp_number("e3", v));
    CHECK_FALSE(parse_lisp_number("1e", v));
    CHECK_FALSE(parse_lisp_number("1/2", v));
    CHECK_FALSE(parse_lisp_number("12abc", v));
    CHECK_FALSE(parse_lisp_number(".", v));
    CHECK(read_back("1+") == "1+");
    CHECK(read_back("1-") == "1-");
    CHECK(read_back("c:foo") == "C:FOO");
}

TEST_CASE("reader: symbols are upper case, nil is nil", "[lisp][reader]") {
    CHECK(read_back("abc") == "ABC");
    CHECK(read_back("Hello-World") == "HELLO-WORLD");
    CHECK(read_back("nil") == "nil");
    CHECK(read_back("NIL") == "nil");
    CHECK(read_back("()") == "nil");
    CHECK(read_back("t") == "T");
    SymbolTable syms;
    Reader r("foo FOO Foo", syms);
    Value a, b, c;
    REQUIRE(r.next(a) == ReadStatus::Ok);
    REQUIRE(r.next(b) == ReadStatus::Ok);
    REQUIRE(r.next(c) == ReadStatus::Ok);
    CHECK(a.as_symbol() == b.as_symbol());
    CHECK(b.as_symbol() == c.as_symbol());
}

TEST_CASE("reader: lists and dotted pairs", "[lisp][reader]") {
    CHECK(read_back("(1 2 3)") == "(1 2 3)");
    CHECK(read_back("(a (b c) d)") == "(A (B C) D)");
    CHECK(read_back("(a . b)") == "(A . B)");
    CHECK(read_back("(1 2 . 3)") == "(1 2 . 3)");
    CHECK(read_back("(10 . (1.0 2.0 0.0))") == "(10 1.0 2.0 0.0)");
    CHECK(read_back("(  a   b  )") == "(A B)");
    CHECK(read_back("(a\n b\tc)") == "(A B C)");
    CHECK(read_back("(a(b)c)") == "(A (B) C)");
}

TEST_CASE("reader: quote", "[lisp][reader]") {
    CHECK(read_back("'a") == "(QUOTE A)");
    CHECK(read_back("'(1 2)") == "(QUOTE (1 2))");
    CHECK(read_back("''a") == "(QUOTE (QUOTE A))");
    CHECK(read_back("(f 'x 'y)") == "(F (QUOTE X) (QUOTE Y))");
}

TEST_CASE("reader: strings and their escapes", "[lisp][reader]") {
    SymbolTable syms;
    const auto str = [&](std::string_view text) {
        Reader r(text, syms);
        Value v;
        REQUIRE(r.next(v) == ReadStatus::Ok);
        REQUIRE(v.is_string());
        return v.as_string();
    };
    CHECK(str("\"abc\"") == "abc");
    CHECK(str("\"\"") == "");
    CHECK(str("\"a b\"") == "a b");
    CHECK(str("\"a\\nb\"") == "a\nb");
    CHECK(str("\"a\\tb\"") == "a\tb");
    CHECK(str("\"a\\rb\"") == "a\rb");
    CHECK(str("\"a\\eb\"") == "a\x1b" "b");
    CHECK(str("\"a\\\\b\"") == "a\\b");
    CHECK(str("\"say \\\"hi\\\"\"") == "say \"hi\"");
    CHECK(str("\"\\101\"") == "A");       // octal
    CHECK(str("\"\\0101\"") == "\x08" "1"); // three digits at most
    CHECK(str("\"\\U+00E9\"") == "\xC3\xA9"); // e acute, as UTF-8
    CHECK(str("\"\\U+0041\"") == "A");
    CHECK(str("\"a\\qb\"") == "aqb");      // a backslash before any other character is dropped
    CHECK(str("\"line1\nline2\"") == "line1\nline2"); // a string may run over lines
}

TEST_CASE("reader: comments", "[lisp][reader]") {
    CHECK(read_back("; just a comment") == "EOF");
    CHECK(read_back("; comment\n(a b)") == "(A B)");
    CHECK(read_back("(a ; inside\n b)") == "(A B)");
    CHECK(read_back(";| block |; (a b)") == "(A B)");
    CHECK(read_back("(a ;| in the middle |; b)") == "(A B)");
    CHECK(read_back(";| two\nlines |; x") == "X");
    CHECK(read_back("(a ;| unfinished") == "ERROR: malformed list on input");
    CHECK(read_back("x ;| unfinished") == "X");
    // a semicolon inside a string is text
    CHECK(read_back("\"a;b\"") == "\"a;b\"");
}

TEST_CASE("reader: several forms and the end of the text", "[lisp][reader]") {
    SymbolTable syms;
    Reader r("1 (2) \"three\" four", syms);
    Value v;
    std::string all;
    while (r.next(v) == ReadStatus::Ok) {
        all += print_value(v, true) + "|";
    }
    CHECK(all == "1|(2)|\"three\"|FOUR|");
    CHECK(r.next(v) == ReadStatus::Eof);
    CHECK(read_back("") == "EOF");
    CHECK(read_back("   \n\t ") == "EOF");
}

TEST_CASE("reader: the messages for bad text", "[lisp][reader]") {
    CHECK(read_back("(a b") == "ERROR: malformed list on input");
    CHECK(read_back("(a (b c)") == "ERROR: malformed list on input");
    CHECK(read_back("\"abc") == "ERROR: malformed string on input");
    CHECK(read_back(")") == "ERROR: extra right paren on input");
    CHECK(read_back("(. a)") == "ERROR: misplaced dot on input");
    CHECK(read_back("(a . b c)") == "ERROR: misplaced dot on input");
    CHECK(read_back("(a .)") == "ERROR: misplaced dot on input");
    CHECK(read_back(".") == "ERROR: misplaced dot on input");
    CHECK(read_back("'") == "ERROR: malformed list on input");
}

TEST_CASE("reader: after an error it stays at the error", "[lisp][reader]") {
    SymbolTable syms;
    Reader r("(a b", syms);
    Value v;
    CHECK(r.next(v) == ReadStatus::Error);
    CHECK(r.next(v) == ReadStatus::Error);
    CHECK(r.error() == "malformed list on input");
}

TEST_CASE("reader: very deep nesting is an error, not a crash", "[lisp][reader]") {
    const std::string deep = std::string(5000, '(') + std::string(5000, ')');
    CHECK(read_back(deep) == "ERROR: malformed list on input");
    const std::string fine = std::string(100, '(') + std::string(100, ')');
    CHECK(read_back(fine) != "EOF");
}

TEST_CASE("reader: a very long list is freed without recursion", "[lisp][reader]") {
    std::string text = "(";
    for (int i = 0; i < 300000; ++i) {
        text += "1 ";
    }
    text += ")";
    SymbolTable syms;
    Reader r(text, syms);
    {
        Value v;
        REQUIRE(r.next(v) == ReadStatus::Ok);
        std::size_t n = 0;
        REQUIRE(proper_length(v, n));
        CHECK(n == 300000);
    } // freed here
}

TEST_CASE("printer: reals, strings, nested lists", "[lisp][printer]") {
    CHECK(format_real(1.0) == "1.0");
    CHECK(format_real(-2.5) == "-2.5");
    CHECK(format_real(3.14159265358979) == "3.14159");
    CHECK(format_real(0.1) == "0.1");
    CHECK(format_real(1.0 / 3.0) == "0.333333");
    CHECK(format_real(123456.0) == "123456.0");
    CHECK(format_real(1234567.891) == "1.23457e+06");
    CHECK(format_real(100000000.0) == "1e+08");
    CHECK(format_real(-0.0) == "-0.0");
    CHECK(format_real(0.0) == "0.0");
    CHECK(format_real(1e-10) == "1e-10");
    CHECK(format_real(1e20) == "1e+20");
    CHECK(quote_string("a\"b\\c\n") == "\"a\\\"b\\\\c\\n\"");
    CHECK(quote_string("\x01") == "\"\\001\"");
    CHECK(read_back("(\"a\" (1 . \"b\"))") == "(\"a\" (1 . \"b\"))");
    SymbolTable syms;
    Reader r("(\"a\" b)", syms);
    Value v;
    REQUIRE(r.next(v) == ReadStatus::Ok);
    CHECK(print_value(v, false) == "(\"a\" B)"); // princ keeps the quotes of strings inside a list
    CHECK(print_value(v.car(), false) == "a");   // and only drops them at the top
    CHECK(print_value(v.car(), true) == "\"a\"");
}
