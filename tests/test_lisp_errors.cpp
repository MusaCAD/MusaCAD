// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Errors: the standard messages, *error*, and the vl-catch-all functions.

#include <catch2/catch_test_macros.hpp>

#include "lisp_test_util.hpp"

using lisp_test::Session;

TEST_CASE("errors: the standard messages", "[lisp][errors]") {
    Session s;
    CHECK(s.eval("(+ 1 nil)") == "ERROR: bad argument type: numberp: nil");
    CHECK(s.eval("(+ 1 \"2\")") == "ERROR: bad argument type: numberp: \"2\"");
    CHECK(s.eval("(* 'a 2)") == "ERROR: bad argument type: numberp: A");
    CHECK(s.eval("(strcat \"a\" 1)") == "ERROR: bad argument type: stringp 1");
    CHECK(s.eval("(strlen nil)") == "ERROR: bad argument type: stringp nil");
    CHECK(s.eval("(car 1.5)") == "ERROR: bad argument type: listp 1.5");
    CHECK(s.eval("(length 'a)") == "ERROR: bad argument type: listp A");
    CHECK(s.eval("(atoi 5)") == "ERROR: bad argument type: stringp 5");
    CHECK(s.eval("(itoa \"5\")") == "ERROR: bad argument type: fixnump: \"5\"");
    CHECK(s.eval("(set 5 1)") == "ERROR: bad argument type: symbolp 5");
    CHECK(s.eval("(< 1 'a)") == "ERROR: bad argument type: numberp: A");
    CHECK(s.eval("(nosuchfunction 1 2)") == "ERROR: no function definition: NOSUCHFUNCTION");
    CHECK(s.eval("(NoSuchFunction)") == "ERROR: no function definition: NOSUCHFUNCTION");
    CHECK(s.eval("(5 1)") == "ERROR: bad function: 5");
    CHECK(s.eval("(\"abc\" 1)") == "ERROR: bad function: \"abc\"");
    CHECK(s.eval("(setq v 5)(v)") == "ERROR: bad function: 5");
    CHECK(s.eval("(/ 1 0)") == "ERROR: divide by zero");
    CHECK(s.eval("(defun two (a b) a)(two 1)") == "ERROR: too few arguments");
    CHECK(s.eval("(two 1 2 3)") == "ERROR: too many arguments");
    CHECK(s.eval("(car)") == "ERROR: too few arguments");
    CHECK(s.eval("(car '(1) '(2))") == "ERROR: too many arguments");
    CHECK(s.eval("(strcat \"a\"") == "ERROR: malformed list on input");
    CHECK(s.eval("\"abc") == "ERROR: malformed string on input");
    CHECK(s.eval("(princ 1))") == "ERROR: extra right paren on input");
    CHECK(s.eval("(sqrt -4)") == "ERROR: bad argument type: numberp: -4");
    CHECK(s.eval("(log 0)") == "ERROR: bad argument type: numberp: 0");
}

TEST_CASE("errors: with no handler the error is written", "[lisp][errors]") {
    Session s;
    s.eval("(princ \"before \") (car 5) (princ \"after\")");
    CHECK(s.host.output == "before ; error: bad argument type: listp 5\n");
    s.host.output.clear();
    s.eval("(foo)");
    CHECK(s.host.output == "; error: no function definition: FOO\n");
    s.host.output.clear();
    s.eval("(entget 1)"); // a real AutoLISP function that the host has not implemented
    CHECK(s.host.output == "; error: no function definition: ENTGET\nMusa CAD does not have this AutoLISP function yet.\n");
}

TEST_CASE("errors: a function the host does not have is named", "[lisp][errors]") {
    Session s;
    CHECK(s.eval("(entget 1)") == "ERROR: no function definition: ENTGET");
    CHECK(s.interp.error_note() == "Musa CAD does not have this AutoLISP function yet.");
    CHECK(s.eval("(ssget \"X\")") == "ERROR: no function definition: SSGET");
    // and the message a routine can test is the plain one
    CHECK(s.eval("(vl-catch-all-error-message (vl-catch-all-apply 'entget '(1)))") ==
          "\"no function definition: ENTGET\"");
}

TEST_CASE("errors: vl-catch-all-apply", "[lisp][errors]") {
    Session s;
    CHECK(s.eval("(vl-catch-all-apply '+ '(1 2))") == "3");
    CHECK(s.eval("(vl-catch-all-error-p (vl-catch-all-apply '+ '(1 2)))") == "nil");
    CHECK(s.eval("(vl-catch-all-error-p (vl-catch-all-apply '/ '(1 0)))") == "T");
    CHECK(s.eval("(vl-catch-all-error-message (vl-catch-all-apply '/ '(1 0)))") == "\"divide by zero\"");
    CHECK(s.eval("(setq r (vl-catch-all-apply '+ '(1 nil)))(vl-catch-all-error-message r)") ==
          "\"bad argument type: numberp: nil\"");
    CHECK(s.eval("(vl-catch-all-error-message (vl-catch-all-apply 'nofunc '(1)))") ==
          "\"no function definition: NOFUNC\"");
    CHECK(s.eval("(vl-catch-all-error-p nil)") == "nil");
    CHECK(s.eval("(vl-catch-all-error-p 5)") == "nil");
    CHECK(s.eval("(vl-catch-all-error-message 5)") == "nil");
    // a lambda, and an error deep inside
    CHECK(s.eval("(defun deep (n) (if (= n 0) (car 5) (deep (1- n))))"
                 "(vl-catch-all-error-message (vl-catch-all-apply 'deep '(50)))") == "\"bad argument type: listp 5\"");
    CHECK(s.eval("(vl-catch-all-apply '(lambda (x) (* x 2)) '(21))") == "42");
    // nothing is printed by a caught error
    CHECK(s.host.output.empty());
    // the program goes on after it
    CHECK(s.eval("(vl-catch-all-apply '/ '(1 0))(+ 1 1)") == "2");
    // it can be nested
    CHECK(s.eval("(vl-catch-all-error-message (vl-catch-all-apply '(lambda () "
                 "(vl-catch-all-apply '/ '(1 0)) (car 7)) nil))") == "\"bad argument type: listp 7\"");
    // an error object printed
    CHECK(s.eval("(princ (vl-catch-all-apply '/ '(1 0)))") == "#<%catch-all-apply-error%>");
}

TEST_CASE("errors: variables of the failed function are given back", "[lisp][errors]") {
    Session s;
    CHECK(s.eval("(setq g 1)(defun f (g / h) (setq h 5) (car g))(vl-catch-all-error-p (vl-catch-all-apply 'f '(7)))") == "T");
    CHECK(s.eval("g") == "1");
    CHECK(s.eval("h") == "nil");
    CHECK(s.eval("(setq k 10)(foreach k '(1 2) (car k))") == "ERROR: bad argument type: listp 1");
    CHECK(s.eval("k") == "10"); // the foreach variable too
    CHECK(s.eval("(setq k 10)(vl-catch-all-apply '(lambda () (foreach k '(1 2) (car k))) nil)k") == "10");
}

TEST_CASE("errors: *error* is called with the message", "[lisp][errors]") {
    Session s;
    s.eval("(setq seen nil)(defun *error* (msg) (setq seen msg) (princ \"handled \"))");
    CHECK(s.eval("(+ 1 nil)") == "ERROR: bad argument type: numberp: nil");
    CHECK(s.eval("seen") == "\"bad argument type: numberp: nil\"");
    // the handler replaces the standard "; error:" line
    CHECK(s.host.output == "handled ");
    // the rest of the routine did not run
    s.host.output.clear();
    s.eval("(setq done nil)(car 5)(setq done t)");
    CHECK(s.eval("done") == "nil");
    // nothing set it again: it is still the handler
    CHECK(s.eval("(type *error*)") == "USUBR");
}

TEST_CASE("errors: the handler sees the variables of the failed function", "[lisp][errors]") {
    Session s;
    // the usual pattern: the handler is defined inside the routine and uses its local variables
    s.eval("(defun c:work (/ old *error*)"
           "  (setq old 123)"
           "  (setq *error* (lambda (msg) (setq report (list old msg))))"
           "  (car 'x))");
    CHECK(s.eval("(c:work)") == "ERROR: bad argument type: listp X");
    CHECK(s.eval("report") == "(123 \"bad argument type: listp X\")");
    // when the routine's own *error* ended with it, the old one is back
    CHECK(s.eval("*error*") == "nil");
    CHECK(s.eval("old") == "nil");
}

TEST_CASE("errors: an error in the handler ends the run", "[lisp][errors]") {
    Session s;
    s.eval("(defun *error* (msg) (car 5))");
    CHECK(s.eval("(+ 1 nil)") == "ERROR: bad argument type: listp 5");
    CHECK(s.host.output == "; error: bad argument type: listp 5\n");
}

TEST_CASE("errors: exit and quit", "[lisp][errors]") {
    Session s;
    CHECK(s.eval("(exit)") == "ERROR: quit / exit abort");
    CHECK(s.eval("(quit)") == "ERROR: quit / exit abort");
    CHECK(s.eval("(vl-catch-all-error-message (vl-catch-all-apply 'exit nil))") == "\"quit / exit abort\"");
    CHECK(s.eval("(vl-exit-with-error \"stop now\")") == "ERROR: stop now");
}

TEST_CASE("errors: setvar that is refused", "[lisp][errors]") {
    Session s;
    s.host.read_only_variables.insert("DWGNAME");
    CHECK(s.eval("(setvar \"dwgname\" \"x\")") == "ERROR: AutoCAD variable setting rejected: \"dwgname\" \"x\"");
    CHECK(s.eval("(setvar \"cmdecho\" 0)") == "0");
    CHECK(s.eval("(getvar \"CMDECHO\")") == "0");
    CHECK(s.eval("(getvar \"nosuchvar\")") == "nil");
    CHECK(s.eval("(getvar 5)") == "ERROR: bad argument type: stringp 5");
}

TEST_CASE("errors: stack overflow, step limit and memory limit", "[lisp][errors]") {
    {
        musacad::lisp::Limits limits;
        limits.max_frames = 500;
        Session s(limits);
        CHECK(s.eval("(defun r (n) (+ 1 (r n)))(r 1)") == "ERROR: stack overflow");
        // the interpreter is usable afterwards
        CHECK(s.eval("(+ 1 2)") == "3");
        CHECK(s.eval("(vl-catch-all-error-message (vl-catch-all-apply 'r '(1)))") == "\"stack overflow\"");
    }
    {
        musacad::lisp::Limits limits;
        limits.max_steps = 10000;
        Session s(limits);
        CHECK(s.eval("(while t)") == "ERROR: execution step limit exceeded");
        CHECK(s.eval("(+ 1 2)") == "3");
    }
    {
        musacad::lisp::Limits limits;
        limits.max_memory = 1 << 20;
        Session s(limits);
        CHECK(s.eval("(setq l nil)(repeat 1000000 (setq l (cons 1 l)))") == "ERROR: out of memory");
        CHECK(s.eval("(setq l nil)") == "nil"); // the list is freed: there is room again
        CHECK(s.eval("(length (vl-sort '(3 1 2) '<))") == "3");
    }
}

TEST_CASE("errors: mapcar and apply report the errors of what they call", "[lisp][errors]") {
    Session s;
    CHECK(s.eval("(mapcar 'car '(1 2))") == "ERROR: bad argument type: listp 1");
    CHECK(s.eval("(apply '/ '(1 0))") == "ERROR: divide by zero");
    CHECK(s.eval("(mapcar 'nofunc '(1))") == "ERROR: no function definition: NOFUNC");
    CHECK(s.eval("(apply 5 '(1))") == "ERROR: bad function: 5");
    CHECK(s.eval("(vl-catch-all-error-p (vl-catch-all-apply 'mapcar '(car (1 2))))") == "T");
}
