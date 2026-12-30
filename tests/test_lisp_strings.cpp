// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// String, symbol and output functions. "reference" marks the examples of Autodesk's AutoLISP
// Reference.

#include <catch2/catch_test_macros.hpp>

#include "lisp_test_util.hpp"

using lisp_test::Session;

TEST_CASE("strings: strcat strlen substr", "[lisp][strings]") {
    Session s;
    CHECK(s.eval("(strcat \"a\" \"bcd\")") == "\"abcd\"");             // reference
    CHECK(s.eval("(strcat \"a\" \"\" \"bcd\")") == "\"abcd\"");
    CHECK(s.eval("(strcat)") == "\"\"");
    CHECK(s.eval("(strcat \"x\")") == "\"x\"");
    CHECK(s.eval("(strcat \"a\" 5)") == "ERROR: bad argument type: stringp 5");
    CHECK(s.eval("(strcat \"a\" nil)") == "ERROR: bad argument type: stringp nil");
    CHECK(s.eval("(strlen \"abcd\")") == "4");                          // reference
    CHECK(s.eval("(strlen \"ab\" \"cd\")") == "4");                     // reference
    CHECK(s.eval("(strlen \"\")") == "0");                              // reference
    CHECK(s.eval("(strlen)") == "0");
    CHECK(s.eval("(strlen 5)") == "ERROR: bad argument type: stringp 5");
    CHECK(s.eval("(substr \"abcde\" 2)") == "\"bcde\"");                // reference
    CHECK(s.eval("(substr \"abcde\" 2 1)") == "\"b\"");                 // reference
    CHECK(s.eval("(substr \"abcde\" 3 2)") == "\"cd\"");                // reference
    CHECK(s.eval("(substr \"abcde\" 1 99)") == "\"abcde\"");
    CHECK(s.eval("(substr \"abcde\" 6)") == "\"\"");
    CHECK(s.eval("(substr \"abcde\" 9 2)") == "\"\"");
    CHECK(s.eval("(substr \"abcde\" 2 0)") == "\"\"");
    CHECK(s.eval("(substr \"abcde\" 0)") == "ERROR: bad argument value: 0");
    CHECK(s.eval("(substr \"abcde\" 2 -1)") == "ERROR: bad argument value: -1");
}

TEST_CASE("strings: text is counted in characters", "[lisp][strings]") {
    Session s;
    CHECK(s.eval("(strlen \"\xC3\xA5\xC3\xA4\xC3\xB6\")") == "3"); // a-ring a-diaeresis o-diaeresis
    CHECK(s.eval("(substr \"\xC3\xA5\xC3\xA4\xC3\xB6x\" 2 2)") == "\"\xC3\xA4\xC3\xB6\"");
    CHECK(s.eval("(strcase \"\xC3\xA5\xC3\xA4\xC3\xB6\")") == "\"\xC3\x85\xC3\x84\xC3\x96\"");
    CHECK(s.eval("(strcase \"\xC3\x85\xC3\x84\" T)") == "\"\xC3\xA5\xC3\xA4\"");
    CHECK(s.eval("(ascii \"\xC3\xA5\")") == "229");
    CHECK(s.eval("(chr 229)") == "\"\xC3\xA5\"");
    CHECK(s.eval("(vl-string-search \"b\" \"\xC3\xA5\xC3\xA4" "b\")") == "2");
    CHECK(s.eval("(vl-string->list \"\xC3\xA5" "a\")") == "(229 97)");
    CHECK(s.eval("(vl-list->string '(229 97))") == "\"\xC3\xA5" "a\"");
}

TEST_CASE("strings: strcase", "[lisp][strings]") {
    Session s;
    CHECK(s.eval("(strcase \"Sample\")") == "\"SAMPLE\"");        // reference
    CHECK(s.eval("(strcase \"Sample\" T)") == "\"sample\"");      // reference
    CHECK(s.eval("(strcase \"Sample\" nil)") == "\"SAMPLE\"");
    CHECK(s.eval("(strcase \"a1-b2 C3\")") == "\"A1-B2 C3\"");
    CHECK(s.eval("(strcase 'a)") == "ERROR: bad argument type: stringp A");
}

TEST_CASE("strings: conversions", "[lisp][strings]") {
    Session s;
    CHECK(s.eval("(itoa 33)") == "\"33\"");           // reference
    CHECK(s.eval("(itoa -17)") == "\"-17\"");         // reference
    CHECK(s.eval("(itoa 0)") == "\"0\"");
    CHECK(s.eval("(itoa 1.5)") == "ERROR: bad argument type: fixnump: 1.5");
    CHECK(s.eval("(atoi \"97\")") == "97");           // reference
    CHECK(s.eval("(atoi \"3\")") == "3");             // reference
    CHECK(s.eval("(atoi \"3.9\")") == "3");           // reference
    CHECK(s.eval("(atoi \"12abc\")") == "12");
    CHECK(s.eval("(atoi \" 12\")") == "12");
    CHECK(s.eval("(atoi \"-12\")") == "-12");
    CHECK(s.eval("(atoi \"abc\")") == "0");
    CHECK(s.eval("(atoi \"\")") == "0");
    CHECK(s.eval("(atof \"97.1\")") == "97.1");       // reference
    CHECK(s.eval("(atof \"3\")") == "3.0");           // reference
    CHECK(s.eval("(atof \"3.9\")") == "3.9");         // reference
    CHECK(s.eval("(atof \"1.5abc\")") == "1.5");
    CHECK(s.eval("(atof \"-.5\")") == "-0.5");
    CHECK(s.eval("(atof \"1e3\")") == "1000.0");
    CHECK(s.eval("(atof \"abc\")") == "0.0");
    CHECK(s.eval("(atof \"\")") == "0.0");
    CHECK(s.eval("(atof \"nan\")") == "0.0");
    CHECK(s.eval("(chr 65)") == "\"A\"");             // reference
    CHECK(s.eval("(chr 66)") == "\"B\"");             // reference
    CHECK(s.eval("(chr 97)") == "\"a\"");             // reference
    CHECK(s.eval("(ascii \"A\")") == "65");           // reference
    CHECK(s.eval("(ascii \"a\")") == "97");           // reference
    CHECK(s.eval("(ascii \"BIG\")") == "66");         // reference: the first character
    CHECK(s.eval("(vl-string->list \"ABC\")") == "(65 66 67)");
    CHECK(s.eval("(vl-list->string '(72 105))") == "\"Hi\"");
    CHECK(s.eval("(vl-list->string nil)") == "\"\"");
}

TEST_CASE("strings: searching and replacing", "[lisp][strings]") {
    Session s;
    CHECK(s.eval("(vl-string-search \"B\" \"ABCDEFB\")") == "1");
    CHECK(s.eval("(vl-string-search \"B\" \"ABCDEFB\" 2)") == "6");
    CHECK(s.eval("(vl-string-search \"Z\" \"ABC\")") == "nil");
    CHECK(s.eval("(vl-string-search \"b\" \"ABC\")") == "nil"); // case matters
    CHECK(s.eval("(vl-string-search \"\" \"ABC\")") == "0");
    CHECK(s.eval("(vl-string-subst \"X\" \"B\" \"ABCB\")") == "\"AXCB\"");  // the first one only
    CHECK(s.eval("(vl-string-subst \"X\" \"B\" \"ABCB\" 2)") == "\"ABCX\"");
    CHECK(s.eval("(vl-string-subst \"X\" \"Z\" \"ABC\")") == "\"ABC\"");
    CHECK(s.eval("(vl-string-subst \"\" \"B\" \"ABC\")") == "\"AC\"");
    CHECK(s.eval("(vl-string-position 66 \"ABCB\")") == "1");
    CHECK(s.eval("(vl-string-position 66 \"ABCB\" nil T)") == "3");
    CHECK(s.eval("(vl-string-position 90 \"ABCB\")") == "nil");
    CHECK(s.eval("(vl-string-elt \"ABC\" 1)") == "66");
}

TEST_CASE("strings: trimming", "[lisp][strings]") {
    Session s;
    CHECK(s.eval("(vl-string-trim \" \" \"  abc  \")") == "\"abc\"");
    CHECK(s.eval("(vl-string-left-trim \" \" \"  abc  \")") == "\"abc  \"");
    CHECK(s.eval("(vl-string-right-trim \" \" \"  abc  \")") == "\"  abc\"");
    CHECK(s.eval("(vl-string-trim \"xy\" \"xyxabcyx\")") == "\"abc\"");
    CHECK(s.eval("(vl-string-trim \"\\n\\t \" \"\\t a b \\n\")") == "\"a b\"");
    CHECK(s.eval("(vl-string-trim \" \" \"   \")") == "\"\"");
    CHECK(s.eval("(vl-string-trim \" \" \"\")") == "\"\"");
    CHECK(s.eval("(vl-string-trim \"\" \" a \")") == "\" a \"");
}

TEST_CASE("strings: wcmatch", "[lisp][strings]") {
    Session s;
    CHECK(s.eval("(wcmatch \"Hello\" \"H*\")") == "T");
    CHECK(s.eval("(wcmatch \"Hello\" \"h*\")") == "nil");           // case matters
    CHECK(s.eval("(wcmatch \"Hello\" \"*llo\")") == "T");
    CHECK(s.eval("(wcmatch \"Hello\" \"H?llo\")") == "T");
    CHECK(s.eval("(wcmatch \"Hello\" \"H?lo\")") == "nil");
    CHECK(s.eval("(wcmatch \"Hello\" \"*\")") == "T");
    CHECK(s.eval("(wcmatch \"\" \"*\")") == "T");
    CHECK(s.eval("(wcmatch \"\" \"?\")") == "nil");
    CHECK(s.eval("(wcmatch \"abc\" \"abc\")") == "T");
    CHECK(s.eval("(wcmatch \"abc\" \"ab\")") == "nil");             // the whole string must match
    CHECK(s.eval("(wcmatch \"A12\" \"@##\")") == "T");              // @ a letter, # a digit
    CHECK(s.eval("(wcmatch \"A1B\" \"@##\")") == "nil");
    CHECK(s.eval("(wcmatch \"a-b\" \"a.b\")") == "T");              // . anything that is not a letter or digit
    CHECK(s.eval("(wcmatch \"axb\" \"a.b\")") == "nil");
    CHECK(s.eval("(wcmatch \"cat\" \"[bcr]at\")") == "T");          // one of these
    CHECK(s.eval("(wcmatch \"hat\" \"[bcr]at\")") == "nil");
    CHECK(s.eval("(wcmatch \"hat\" \"[~bcr]at\")") == "T");         // none of these
    CHECK(s.eval("(wcmatch \"m5\" \"[a-z]#\")") == "T");            // a range
    CHECK(s.eval("(wcmatch \"M5\" \"[a-z]#\")") == "nil");
    CHECK(s.eval("(wcmatch \"cat\" \"~dog\")") == "T");             // anything but
    CHECK(s.eval("(wcmatch \"dog\" \"~dog\")") == "nil");
    CHECK(s.eval("(wcmatch \"dog\" \"~d*\")") == "nil");
    CHECK(s.eval("(wcmatch \"LINE\" \"LINE,CIRCLE,ARC\")") == "T");  // alternatives
    CHECK(s.eval("(wcmatch \"ARC\" \"LINE,CIRCLE,ARC\")") == "T");
    CHECK(s.eval("(wcmatch \"TEXT\" \"LINE,CIRCLE,ARC\")") == "nil");
    CHECK(s.eval("(wcmatch \"a*b\" \"a`*b\")") == "T");             // a backquote makes the next one plain
    CHECK(s.eval("(wcmatch \"axb\" \"a`*b\")") == "nil");
    CHECK(s.eval("(wcmatch \"a,b\" \"a`,b\")") == "T");
    CHECK(s.eval("(wcmatch \"WALL-01-A\" \"WALL-##-*\")") == "T");
    CHECK(s.eval("(wcmatch \"abcabcX\" \"*abc*X\")") == "T");
    CHECK(s.eval("(wcmatch \"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaab\" "
                 "\"*a*a*a*a*a*a*a*a*a*a*a*a*c\")") == "nil"); // many stars on a long text end quickly
    CHECK(s.eval("(wcmatch 5 \"*\")") == "ERROR: bad argument type: stringp 5");
}

TEST_CASE("strings: read and printing to a string", "[lisp][strings]") {
    Session s;
    CHECK(s.eval("(read \"hello\")") == "HELLO");
    CHECK(s.eval("(read \"hello world\")") == "HELLO");
    CHECK(s.eval("(read \"(a b c)\")") == "(A B C)");
    CHECK(s.eval("(read \"(a . b)\")") == "(A . B)");
    CHECK(s.eval("(read \"12\")") == "12");
    CHECK(s.eval("(read \"1.50\")") == "1.5");
    CHECK(s.eval("(read \"\\\"text\\\"\")") == "\"text\"");
    CHECK(s.eval("(read \" 12 abc\")") == "12");
    CHECK(s.eval("(read \"\")") == "nil");
    CHECK(s.eval("(read \"   \")") == "nil");
    CHECK(s.eval("(read \"(a\")") == "ERROR: malformed list on input");
    CHECK(s.eval("(vl-princ-to-string \"abc\")") == "\"abc\"");
    CHECK(s.eval("(vl-prin1-to-string \"abc\")") == "\"\\\"abc\\\"\"");
    CHECK(s.eval("(vl-princ-to-string '(1 \"a\" b))") == "\"(1 \\\"a\\\" B)\"");
    CHECK(s.eval("(vl-princ-to-string 1.5)") == "\"1.5\"");
    CHECK(s.eval("(vl-princ-to-string nil)") == "\"nil\"");
    CHECK(s.eval("(vl-prin1-to-string 'abc)") == "\"ABC\"");
}

TEST_CASE("strings: symbols and type", "[lisp][strings]") {
    Session s;
    CHECK(s.eval("(type 1)") == "INT");
    CHECK(s.eval("(type 1.0)") == "REAL");
    CHECK(s.eval("(type \"a\")") == "STR");
    CHECK(s.eval("(type 'a)") == "SYM");
    CHECK(s.eval("(type '(1))") == "LIST");
    CHECK(s.eval("(type car)") == "SUBR");
    CHECK(s.eval("(type nil)") == "nil");
    CHECK(s.eval("(type '())") == "nil");
    CHECK(s.eval("(type (vl-catch-all-apply '/ '(1 0)))") == "VL-CATCH-ALL-APPLY-ERROR");
    CHECK(s.eval("(setq v 1)(boundp 'v)") == "T");
    CHECK(s.eval("(boundp 'never-set)") == "nil");
    CHECK(s.eval("(setq nl nil)(boundp 'nl)") == "nil"); // set to nil is the same as not set
    CHECK(s.eval("(vl-symbol-name 'abc)") == "\"ABC\"");
    CHECK(s.eval("(vl-symbolp 'a)") == "T");
    CHECK(s.eval("(vl-symbolp \"a\")") == "nil");
    CHECK(s.eval("(vl-symbol-name \"a\")") == "ERROR: bad argument type: symbolp \"a\"");
    CHECK(s.eval("(setq q1 1 q2 2)(atoms-family 1 '(\"q1\" \"nothere\" \"q2\"))") == "(\"Q1\" nil \"Q2\")");
}

TEST_CASE("output: princ prin1 print terpri prompt", "[lisp][strings]") {
    Session s;
    CHECK(s.eval("(princ \"Hello\")") == "\"Hello\"");
    CHECK(s.host.output == "Hello");
    s.host.output.clear();
    CHECK(s.eval("(prin1 \"Hello\")") == "\"Hello\"");
    CHECK(s.host.output == "\"Hello\"");
    s.host.output.clear();
    s.eval("(princ 3.14159265) (princ 7) (princ 'abc) (princ nil) (princ '(1 \"a\"))");
    CHECK(s.host.output == "3.141597ABCnil(1 \"a\")");
    s.host.output.clear();
    s.eval("(print \"x\")");
    CHECK(s.host.output == "\n\"x\" ");
    s.host.output.clear();
    s.eval("(terpri)");
    CHECK(s.host.output == "\n");
    s.host.output.clear();
    CHECK(s.eval("(prompt \"Pick: \")") == "nil");
    CHECK(s.host.output == "Pick: ");
    s.host.output.clear();
    CHECK(s.eval("(write-line \"abc\")") == "\"abc\"");
    CHECK(s.host.output == "abc\n");
    s.host.output.clear();
    CHECK(s.eval("(princ \"a\\nb\")") == "\"a\\nb\"");
    CHECK(s.host.output == "a\nb");
    s.host.output.clear();
    CHECK(s.eval("(type (princ))") == "SYM");
    CHECK(s.host.output.empty()); // (princ) with nothing to print writes nothing
}
