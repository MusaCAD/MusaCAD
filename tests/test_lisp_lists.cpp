// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// List functions. "reference" marks the examples of Autodesk's AutoLISP Reference.

#include <catch2/catch_test_macros.hpp>

#include "lisp_test_util.hpp"

using lisp_test::Session;

TEST_CASE("lists: car cdr and the cXXr family", "[lisp][lists]") {
    Session s;
    CHECK(s.eval("(car '(a b c))") == "A");          // reference
    CHECK(s.eval("(car '((a b) c))") == "(A B)");    // reference
    CHECK(s.eval("(car '())") == "nil");             // reference
    CHECK(s.eval("(car nil)") == "nil");
    CHECK(s.eval("(cdr '(a b c))") == "(B C)");      // reference
    CHECK(s.eval("(cdr '((a b) c))") == "(C)");      // reference
    CHECK(s.eval("(cdr '(a))") == "nil");
    CHECK(s.eval("(cdr '())") == "nil");             // reference
    CHECK(s.eval("(cdr '(1 . 2))") == "2");
    CHECK(s.eval("(car '(1 . 2))") == "1");
    CHECK(s.eval("(cadr '(a b c))") == "B");         // reference
    CHECK(s.eval("(cddr '(a b c))") == "(C)");
    CHECK(s.eval("(caar '((a b) c))") == "A");
    CHECK(s.eval("(cdar '((a b) c))") == "(B)");
    CHECK(s.eval("(caddr '(a b c d))") == "C");
    CHECK(s.eval("(cdddr '(a b c d))") == "(D)");
    CHECK(s.eval("(cadddr '(a b c d))") == "D");
    CHECK(s.eval("(cadar '((a b) c))") == "B");
    CHECK(s.eval("(caadr '(a (b c)))") == "B");
    CHECK(s.eval("(cddddr '(1 2 3 4 5))") == "(5)");
    CHECK(s.eval("(cadr '(1))") == "nil");
    CHECK(s.eval("(caddr '(1))") == "nil");
    CHECK(s.eval("(car 5)") == "ERROR: bad argument type: listp 5");
    CHECK(s.eval("(cdr \"a\")") == "ERROR: bad argument type: listp \"a\"");
    CHECK(s.eval("(cadr 5)") == "ERROR: bad argument type: listp 5");
    // a point from an entity list
    CHECK(s.eval("(cdr (assoc 10 '((0 . \"LINE\") (10 1.0 2.0 0.0))))") == "(1.0 2.0 0.0)");
}

TEST_CASE("lists: cons list append reverse", "[lisp][lists]") {
    Session s;
    CHECK(s.eval("(cons 'a '(b c d))") == "(A B C D)");      // reference
    CHECK(s.eval("(cons '(a) '(b c d))") == "((A) B C D)");  // reference
    CHECK(s.eval("(cons 'a 2)") == "(A . 2)");               // reference
    CHECK(s.eval("(cons 'a nil)") == "(A)");
    CHECK(s.eval("(list 'a 'b 'c)") == "(A B C)");           // reference
    CHECK(s.eval("(list 'a '(b c) 'd)") == "(A (B C) D)");   // reference
    CHECK(s.eval("(list 3.9 6.7)") == "(3.9 6.7)");          // reference
    CHECK(s.eval("(list)") == "nil");
    CHECK(s.eval("(append '(a b) '(c d))") == "(A B C D)");  // reference
    CHECK(s.eval("(append '((a)(b)) '((c)))") == "((A) (B) (C))"); // reference
    CHECK(s.eval("(append)") == "nil");
    CHECK(s.eval("(append '(1 2))") == "(1 2)");
    CHECK(s.eval("(append '(1) nil '(2) nil)") == "(1 2)");
    CHECK(s.eval("(append '(1) 2)") == "(1 . 2)");
    CHECK(s.eval("(append nil nil)") == "nil");
    CHECK(s.eval("(append 5 '(1))") == "ERROR: bad argument type: listp 5");
    CHECK(s.eval("(reverse '(a b c))") == "(C B A)");        // reference
    CHECK(s.eval("(reverse '(a (b c) d))") == "(D (B C) A)"); // reference
    CHECK(s.eval("(reverse nil)") == "nil");
    CHECK(s.eval("(reverse 5)") == "ERROR: bad argument type: listp 5");
}

TEST_CASE("lists: length nth last", "[lisp][lists]") {
    Session s;
    CHECK(s.eval("(length '(a b c d))") == "4");    // reference
    CHECK(s.eval("(length '(a b (c d)))") == "3");  // reference
    CHECK(s.eval("(length '())") == "0");           // reference
    CHECK(s.eval("(length 5)") == "ERROR: bad argument type: listp 5");
    CHECK(s.eval("(length '(1 . 2))") == "ERROR: bad argument type: listp (1 . 2)");
    CHECK(s.eval("(nth 3 '(a b c d e))") == "D");   // reference
    CHECK(s.eval("(nth 0 '(a b c))") == "A");       // reference
    CHECK(s.eval("(nth 5 '(a b c))") == "nil");     // reference
    CHECK(s.eval("(nth -1 '(a b c))") == "nil");
    CHECK(s.eval("(nth 0 nil)") == "nil");
    CHECK(s.eval("(nth 1.0 '(a b))") == "ERROR: bad argument type: fixnump: 1.0");
    CHECK(s.eval("(last '(a b c d e))") == "E");    // reference
    CHECK(s.eval("(last '(a b c (d e)))") == "(D E)"); // reference
    CHECK(s.eval("(last nil)") == "nil");
    CHECK(s.eval("(last '(1))") == "1");
}

TEST_CASE("lists: member assoc position remove", "[lisp][lists]") {
    Session s;
    CHECK(s.eval("(member 'c '(a b c d e))") == "(C D E)"); // reference
    CHECK(s.eval("(member 'q '(a b c d e))") == "nil");     // reference
    CHECK(s.eval("(member '(1 2) '((0) (1 2) (3)))") == "((1 2) (3))"); // by equal, not eq
    CHECK(s.eval("(member \"b\" '(\"a\" \"b\"))") == "(\"b\")");
    CHECK(s.eval("(member 1 nil)") == "nil");
    CHECK(s.eval("(assoc 'b '((a 1) (b 2) (c 3)))") == "(B 2)");
    CHECK(s.eval("(assoc 'd '((a 1) (b 2) (c 3)))") == "nil");
    CHECK(s.eval("(assoc 40 '((1 . \"x\") (40 . 2.5) (50 . 0.0)))") == "(40 . 2.5)");
    CHECK(s.eval("(cdr (assoc 8 '((0 . \"LINE\") (8 . \"WALLS\"))))") == "\"WALLS\"");
    CHECK(s.eval("(assoc \"k\" '((\"k\" . 1)))") == "(\"k\" . 1)");
    CHECK(s.eval("(assoc 'a '(5 (a 1)))") == "(A 1)"); // items that are not lists are skipped
    CHECK(s.eval("(vl-position 'c '(a b c d))") == "2");
    CHECK(s.eval("(vl-position 'z '(a b c d))") == "nil");
    CHECK(s.eval("(vl-position 5 '(5 5))") == "0");
    CHECK(s.eval("(vl-remove 'a '(a b c a))") == "(B C)");
    CHECK(s.eval("(vl-remove 'z '(a b))") == "(A B)");
    CHECK(s.eval("(vl-remove '(1) '((1) (2) (1)))") == "((2))");
}

TEST_CASE("lists: subst", "[lisp][lists]") {
    Session s;
    CHECK(s.eval("(subst 'x 'b '(a b c b))") == "(A X C X)");
    CHECK(s.eval("(subst 'x 'q '(a b c))") == "(A B C)");
    CHECK(s.eval("(subst 'qq '(c d) '(a b (c d)))") == "(A B QQ)");
    CHECK(s.eval("(subst 'new 'b '(a b (c b)))") == "(A NEW (C NEW))"); // in sublists too
    // changing one group of an entity list
    CHECK(s.eval("(setq e '((0 . \"LINE\") (8 . \"0\") (62 . 1)))"
                 "(subst (cons 8 \"WALLS\") (assoc 8 e) e)") == "((0 . \"LINE\") (8 . \"WALLS\") (62 . 1))");
    CHECK(s.eval("e") == "((0 . \"LINE\") (8 . \"0\") (62 . 1))"); // the old list is as it was
    CHECK(s.eval("(subst 1 2 nil)") == "nil");
    CHECK(s.eval("(subst 1 2 5)") == "ERROR: bad argument type: listp 5");
}

TEST_CASE("lists: type tests", "[lisp][lists]") {
    Session s;
    CHECK(s.eval("(atom 'a)") == "T");              // reference
    CHECK(s.eval("(atom '(a b c))") == "nil");      // reference
    CHECK(s.eval("(atom nil)") == "T");
    CHECK(s.eval("(atom '())") == "T");
    CHECK(s.eval("(atom \"s\")") == "T");
    CHECK(s.eval("(listp '(a b c))") == "T");       // reference
    CHECK(s.eval("(listp 'a)") == "nil");           // reference
    CHECK(s.eval("(listp 4.343)") == "nil");        // reference
    CHECK(s.eval("(listp nil)") == "T");            // reference
    CHECK(s.eval("(null 'a)") == "nil");            // reference
    CHECK(s.eval("(null '())") == "T");             // reference
    CHECK(s.eval("(null nil)") == "T");
    CHECK(s.eval("(vl-consp '(1))") == "T");
    CHECK(s.eval("(vl-consp nil)") == "nil");
    CHECK(s.eval("(vl-list-length '(1 2 3))") == "3");
    CHECK(s.eval("(vl-list-length '(1 . 2))") == "nil");
}

TEST_CASE("lists: eq and equal", "[lisp][lists]") {
    Session s;
    // reference
    CHECK(s.eval("(setq f1 '(a b c) f2 '(a b c) f3 f2)") == "(A B C)");
    CHECK(s.eval("(eq f1 f3)") == "nil");
    CHECK(s.eval("(eq f3 f2)") == "T");
    CHECK(s.eval("(equal f1 f2)") == "T");
    CHECK(s.eval("(eq 'a 'a)") == "T");
    CHECK(s.eval("(eq 5 5)") == "T");
    CHECK(s.eval("(eq nil nil)") == "T");
    CHECK(s.eval("(eq \"a\" \"a\")") == "nil");
    CHECK(s.eval("(setq str \"x\")(eq str str)") == "T");
    CHECK(s.eval("(equal \"a\" \"a\")") == "T");
    CHECK(s.eval("(equal \"a\" \"A\")") == "nil");
    CHECK(s.eval("(equal '(1 (2 3)) '(1 (2 3)))") == "T");
    CHECK(s.eval("(equal '(1 2) '(1 2 3))") == "nil");
    CHECK(s.eval("(equal 1 1.0)") == "T");
    // reference: fuzz
    CHECK(s.eval("(setq a 1.123456 b 1.123457)") == "1.12346");
    CHECK(s.eval("(equal a b)") == "nil");
    CHECK(s.eval("(equal a b 0.000001)") == "T");
    CHECK(s.eval("(equal '(1.0 2.0 3.0) '(1.0 2.0 3.0004) 0.001)") == "T");
    CHECK(s.eval("(equal '(1.0 2.0 3.0) '(1.0 2.0 3.01) 0.001)") == "nil");
    CHECK(s.eval("(equal '(1 . 2) '(1 . 2))") == "T");
}

TEST_CASE("lists: vl-list*", "[lisp][lists]") {
    Session s;
    CHECK(s.eval("(vl-list* 1 2 '(3 4))") == "(1 2 3 4)");
    CHECK(s.eval("(vl-list* 'a 'b 'c)") == "(A B . C)");
    CHECK(s.eval("(vl-list* '(1 2))") == "(1 2)");
    CHECK(s.eval("(vl-list* 1 nil)") == "(1)");
}

TEST_CASE("lists: sorting", "[lisp][lists]") {
    Session s;
    CHECK(s.eval("(vl-sort '(3 2 1 5 4) '<)") == "(1 2 3 4 5)");
    CHECK(s.eval("(vl-sort '(3 2 1 5 4) '>)") == "(5 4 3 2 1)");
    CHECK(s.eval("(vl-sort '(\"pear\" \"apple\" \"fig\") '<)") == "(\"apple\" \"fig\" \"pear\")");
    CHECK(s.eval("(vl-sort nil '<)") == "nil");
    CHECK(s.eval("(vl-sort '(1) '<)") == "(1)");
    CHECK(s.eval("(vl-sort '((b 2) (a 1) (c 3)) '(lambda (x y) (< (cadr x) (cadr y))))") == "((A 1) (B 2) (C 3))");
    CHECK(s.eval("(vl-sort '(2.5 1 3) '<)") == "(1 2.5 3)");
    // with < an item that is neither less nor greater than another is dropped; <= keeps it
    CHECK(s.eval("(vl-sort '(3 1 3 2 1) '<)") == "(1 2 3)");
    CHECK(s.eval("(vl-sort '(3 1 3 2 1) '<=)") == "(1 1 2 3 3)");
    CHECK(s.eval("(vl-sort-i '(30 10 20) '<)") == "(1 2 0)");
    CHECK(s.eval("(vl-sort 5 '<)") == "ERROR: bad argument type: listp 5");
    CHECK(s.eval("(acad_strlsort '(\"b\" \"a\" \"c\"))") == "(\"a\" \"b\" \"c\")");
    // a predicate that does not order consistently still ends
    CHECK(s.eval("(length (vl-sort '(5 3 8 1 9 2 7) '(lambda (a b) (> (rem a 3) (rem b 2)))))") != "nil");
    // an error in the predicate comes out
    CHECK(s.eval("(vl-sort (quote (1 2)) (quote (lambda (a b) (car a))))").starts_with("ERROR: bad argument type: listp "));
}

TEST_CASE("lists: the functions that take a function", "[lisp][lists]") {
    Session s;
    CHECK(s.eval("(vl-remove-if 'minusp '(1 -2 3 -4))") == "(1 3)");
    CHECK(s.eval("(vl-remove-if-not 'minusp '(1 -2 3 -4))") == "(-2 -4)");
    CHECK(s.eval("(vl-remove-if '(lambda (x) (> x 2)) '(1 2 3 4))") == "(1 2)");
    CHECK(s.eval("(vl-member-if 'minusp '(1 -2 3))") == "(-2 3)");
    CHECK(s.eval("(vl-member-if 'minusp '(1 2 3))") == "nil");
    CHECK(s.eval("(vl-some 'minusp '(1 -2 3))") == "T");
    CHECK(s.eval("(vl-some '(lambda (x) (if (> x 1) (* x 10))) '(1 2 3))") == "20"); // the first answer
    CHECK(s.eval("(vl-some 'minusp nil)") == "nil");
    CHECK(s.eval("(vl-every 'numberp '(1 2 3))") == "T");
    CHECK(s.eval("(vl-every 'numberp '(1 a 3))") == "nil");
    CHECK(s.eval("(vl-every 'numberp nil)") == "T");
    CHECK(s.eval("(vl-remove-if 'minusp 5)") == "ERROR: bad argument type: listp 5");
}
