// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The evaluator: special forms, scope, functions. Several expected values are the examples of
// Autodesk's AutoLISP Reference for the function (marked "reference").

#include <catch2/catch_test_macros.hpp>

#include "lisp_test_util.hpp"

using lisp_test::Session;

TEST_CASE("eval: atoms evaluate to themselves", "[lisp][eval]") {
    Session s;
    CHECK(s.eval("5") == "5");
    CHECK(s.eval("5.5") == "5.5");
    CHECK(s.eval("\"text\"") == "\"text\"");
    CHECK(s.eval("nil") == "nil");
    CHECK(s.eval("T") == "T");
    CHECK(s.eval("") == "nil");
    CHECK(s.eval("pi") == "3.14159");
}

TEST_CASE("eval: quote and function", "[lisp][eval]") {
    Session s;
    CHECK(s.eval("'a") == "A");
    CHECK(s.eval("'(a b c)") == "(A B C)");
    CHECK(s.eval("(quote (a . b))") == "(A . B)");
    CHECK(s.eval("''a") == "(QUOTE A)");
    CHECK(s.eval("(function car)") == "CAR");
    CHECK(s.eval("(type (function (lambda (x) x)))") == "USUBR");
}

TEST_CASE("eval: setq", "[lisp][eval]") {
    Session s;
    CHECK(s.eval("(setq a 1)") == "1");
    CHECK(s.eval("a") == "1");
    CHECK(s.eval("(setq b 2 c 3)") == "3"); // the last value
    CHECK(s.eval("(list a b c)") == "(1 2 3)");
    CHECK(s.eval("(setq x (+ 1 2) y (* x 2))") == "6"); // each value is known to the next
    CHECK(s.eval("(setq a nil)") == "nil");
    CHECK(s.eval("(setq)") == "nil");
    CHECK(s.eval("(setq 5 1)") == "ERROR: bad argument type: symbolp 5");
    CHECK(s.eval("(setq a)") == "ERROR: too few arguments");
    CHECK(s.eval("(SETQ Abc 4)") == "4"); // case does not matter
    CHECK(s.eval("abc") == "4");
}

TEST_CASE("eval: if", "[lisp][eval]") {
    Session s;
    CHECK(s.eval("(if (= 1 3) \"YES!!\" \"NO!!\")") == "\"NO!!\""); // reference
    CHECK(s.eval("(if (= 2 (+ 1 1)) \"YES!!\")") == "\"YES!!\"");   // reference
    CHECK(s.eval("(if (= 2 (+ 3 4)) \"YES!!\")") == "nil");         // reference
    CHECK(s.eval("(if nil 1 2)") == "2");
    CHECK(s.eval("(if '() 1 2)") == "2");
    CHECK(s.eval("(if 0 1 2)") == "1"); // zero is not false
    CHECK(s.eval("(if \"\" 1 2)") == "1");
    CHECK(s.eval("(if t 1)") == "1");
    CHECK(s.eval("(if)") == "ERROR: too few arguments");
}

TEST_CASE("eval: cond", "[lisp][eval]") {
    Session s;
    CHECK(s.eval("(cond ((= 1 2) 'a) ((= 1 1) 'b) (t 'c))") == "B");
    CHECK(s.eval("(cond (nil 1) (t 2))") == "2");
    CHECK(s.eval("(cond (nil 1))") == "nil");
    CHECK(s.eval("(cond)") == "nil");
    CHECK(s.eval("(cond ((+ 1 2)))") == "3"); // a clause with only a test gives the test's value
    CHECK(s.eval("(cond (t 1 2 3))") == "3"); // the last form of the clause
    CHECK(s.eval("(setq n 5)(cond ((< n 3) \"small\") ((< n 10) \"medium\") (t \"big\"))") == "\"medium\"");
}

TEST_CASE("eval: progn, while, repeat", "[lisp][eval]") {
    Session s;
    CHECK(s.eval("(progn 1 2 3)") == "3");
    CHECK(s.eval("(progn)") == "nil");
    // reference: while
    CHECK(s.eval("(setq test 1)(while (<= test 10) (setq test (1+ test)))") == "nil");
    CHECK(s.eval("test") == "11");
    CHECK(s.eval("(setq n 0)(while (< n 5) (setq n (1+ n)) (setq m (* n n)))") == "nil");
    CHECK(s.eval("m") == "25");
    // reference: repeat
    CHECK(s.eval("(setq a 10 b 100)(repeat 4 (setq a (+ 10 a)) (setq b (+ 100 b)))") == "500");
    CHECK(s.eval("(list a b)") == "(50 500)");
    CHECK(s.eval("(repeat 0 (setq z 1))") == "nil");
    CHECK(s.eval("(repeat -3 (setq z 1))") == "nil");
    CHECK(s.eval("z") == "nil");
    CHECK(s.eval("(repeat 3)") == "nil");
    CHECK(s.eval("(repeat 2.0 1)") == "ERROR: bad argument type: fixnump: 2.0");
}

TEST_CASE("eval: foreach", "[lisp][eval]") {
    Session s;
    // reference: foreach prints each item and gives the last value
    CHECK(s.eval("(foreach n '(a b c) (print n))") == "C");
    CHECK(s.host.output == "\nA \nB \nC ");
    CHECK(s.eval("(setq sum 0)(foreach n '(1 2 3) (setq sum (+ sum n)))") == "6");
    CHECK(s.eval("sum") == "6");
    CHECK(s.eval("(foreach n nil (princ n))") == "nil");
    CHECK(s.eval("(foreach n '(1 2))") == "nil");
    CHECK(s.eval("(foreach n 5 n)") == "ERROR: bad argument type: listp 5");
    // the loop variable is local to the loop: it has its old value afterwards
    CHECK(s.eval("(setq k 99)(foreach k '(1 2 3) k)(list k)") == "(99)");
    CHECK(s.eval("(foreach item '((1 2) (3 4)) (apply '+ item))") == "7");
}

TEST_CASE("eval: and, or, not give T or nil", "[lisp][eval]") {
    Session s;
    // reference: and
    CHECK(s.eval("(setq a 103 b nil c \"string\")(and 1.4 a c)") == "T");
    CHECK(s.eval("(and 1.4 a b c)") == "nil");
    CHECK(s.eval("(and)") == "T");
    CHECK(s.eval("(and 5)") == "T");
    // reference: or
    CHECK(s.eval("(or nil 45 '())") == "T");
    CHECK(s.eval("(or nil nil)") == "nil");
    CHECK(s.eval("(or)") == "nil");
    // they stop at the first answer
    CHECK(s.eval("(setq hit nil)(and nil (setq hit t))hit") == "nil");
    CHECK(s.eval("(or t (setq hit2 t))hit2") == "nil");
    CHECK(s.eval("(not nil)") == "T");
    CHECK(s.eval("(not 5)") == "nil");
    CHECK(s.eval("(not '())") == "T");
}

TEST_CASE("eval: defun, arguments and results", "[lisp][eval]") {
    Session s;
    CHECK(s.eval("(defun add2 (a b) (+ a b))") == "ADD2");
    CHECK(s.eval("(add2 3 4)") == "7");
    CHECK(s.eval("(defun noargs () 42)") == "NOARGS");
    CHECK(s.eval("(noargs)") == "42");
    CHECK(s.eval("(defun empty ())") == "EMPTY");
    CHECK(s.eval("(empty)") == "nil");
    CHECK(s.eval("(type add2)") == "USUBR");
    CHECK(s.eval("(type car)") == "SUBR");
    CHECK(s.eval("(defun fact (n) (if (<= n 1) 1 (* n (fact (1- n)))))") == "FACT");
    CHECK(s.eval("(fact 10)") == "3628800");
    CHECK(s.eval("(defun fib (n) (if (< n 2) n (+ (fib (- n 1)) (fib (- n 2)))))(fib 15)") == "610");
    CHECK(s.eval("(defun twice (f x) (apply f (list (apply f (list x)))))(twice '1+ 5)") == "7");
    CHECK(s.eval("(defun 5 ())") == "ERROR: bad argument type: symbolp 5");
}

TEST_CASE("eval: a function can be redefined and a built-in replaced", "[lisp][eval]") {
    Session s;
    CHECK(s.eval("(defun f () 1)(f)") == "1");
    CHECK(s.eval("(defun f () 2)(f)") == "2");
    // functions and variables share the name, as in AutoLISP
    CHECK(s.eval("(setq car 5)car") == "5");
    CHECK(s.eval("(car '(1 2))") == "ERROR: bad function: 5");
}

TEST_CASE("eval: local variables are set to nil and given back", "[lisp][eval]") {
    Session s;
    CHECK(s.eval("(setq y 1)(defun f (/ y) y)(f)") == "nil");
    CHECK(s.eval("y") == "1");
    CHECK(s.eval("(defun g (a / b c) (setq b (* a 2) c (+ b 1)) (list a b c))(g 5)") == "(5 10 11)");
    CHECK(s.eval("(list (boundp 'b) (boundp 'c))") == "(nil nil)");
    CHECK(s.eval("(setq a 1)(defun h (a) (setq a (+ a 1)) a)(list (h 10) a)") == "(11 1)");
    CHECK(s.eval("(defun k (/) 7)(k)") == "7");
}

TEST_CASE("eval: scope is dynamic", "[lisp][eval]") {
    Session s;
    // inner sees the local x of the function that called it
    CHECK(s.eval("(defun inner () x)(defun outer (/ x) (setq x 5) (inner))(outer)") == "5");
    CHECK(s.eval("x") == "nil");
    // and it may change it
    CHECK(s.eval("(defun bump () (setq n (1+ n)))(defun run (/ n) (setq n 0) (bump) (bump) n)(run)") == "2");
    // a global is restored after a call that took it as a parameter
    CHECK(s.eval("(setq g 1)(defun usesg (g) (inner2))(defun inner2 () g)(usesg 77)") == "77");
    CHECK(s.eval("g") == "1");
    // no closures: a lambda sees the variables that exist when it runs
    CHECK(s.eval("(defun mk (v) (function (lambda () v)))(setq fn (mk 10))(setq v 3)(fn)") == "3");
}

TEST_CASE("eval: lambda, mapcar, apply", "[lisp][eval]") {
    Session s;
    CHECK(s.eval("((lambda (x) (* x x)) 5)") == "25");
    CHECK(s.eval("(mapcar '1+ '(10 20 30))") == "(11 21 31)");
    CHECK(s.eval("(mapcar '+ '(10 20 30) '(4 5 6))") == "(14 25 36)");
    CHECK(s.eval("(mapcar '(lambda (x y) (* x y)) '(1 2 3) '(10 20 30))") == "(10 40 90)");
    CHECK(s.eval("(mapcar (function (lambda (x) (list x x))) '(a b))") == "((A A) (B B))");
    CHECK(s.eval("(mapcar 'list '(a b c) '(1 2))") == "((A 1) (B 2))"); // the shortest list decides
    CHECK(s.eval("(mapcar '1+ nil)") == "nil");
    CHECK(s.eval("(mapcar '1+ 5)") == "ERROR: bad argument type: listp 5");
    CHECK(s.eval("(apply '+ '(1 2 3))") == "6");  // reference
    CHECK(s.eval("(apply 'strcat '(\"a\" \"b\" \"c\"))") == "\"abc\"");
    CHECK(s.eval("(apply '(lambda (a b) (- a b)) '(10 3))") == "7");
    CHECK(s.eval("(apply '+ nil)") == "0");
    CHECK(s.eval("(apply '+ 5)") == "ERROR: bad argument type: listp 5");
    CHECK(s.eval("(apply 'nosuchfn '(1))") == "ERROR: no function definition: NOSUCHFN");
    CHECK(s.eval("(setq sq (lambda (x) (* x x)))(mapcar sq '(1 2 3))") == "(1 4 9)");
    CHECK(s.eval("(defun dbl (x) (* 2 x))(mapcar 'dbl '(1 2 3))") == "(2 4 6)");
}

TEST_CASE("eval: eval, set, read", "[lisp][eval]") {
    Session s;
    CHECK(s.eval("(eval '(+ 1 2))") == "3");
    CHECK(s.eval("(setq x '(* 2 3))(eval x)") == "6");
    CHECK(s.eval("(eval (read \"(+ 10 20)\"))") == "30");
    CHECK(s.eval("(set 'v 12)v") == "12");
    CHECK(s.eval("(set (read \"w\") 7)w") == "7");
    CHECK(s.eval("(setq name 'cnt)(set name 4)cnt") == "4");
    CHECK(s.eval("(eval 5)") == "5");
}

TEST_CASE("eval: results of defun and the echo of (princ)", "[lisp][eval]") {
    Session s;
    s.interp.eval_text("(princ)");
    CHECK(musacad::lisp::echo_text(s.interp.result()).empty());
    s.interp.eval_text("(princ \"x\")");
    CHECK(musacad::lisp::echo_text(s.interp.result()) == "\"x\"");
    CHECK(s.host.output == "x");
}

TEST_CASE("eval: command definitions are announced to the host", "[lisp][eval]") {
    Session s;
    s.eval("(defun c:hello () (princ \"hi\")) (defun notacommand ()) (defun c:Other2 (/ a) a)");
    REQUIRE(s.host.defined_commands.size() == 2);
    CHECK(s.host.defined_commands[0] == "HELLO");
    CHECK(s.host.defined_commands[1] == "OTHER2");
    CHECK(s.eval("(c:hello)") == "\"hi\"");
}

TEST_CASE("eval: load runs a file's forms", "[lisp][eval]") {
    Session s;
    s.host.files["tools.lsp"] = "(setq loaded 1)\n(defun tl () 'ok) ; comment\n(tl)";
    CHECK(s.eval("(load \"tools\")") == "OK"); // the value of the last form
    CHECK(s.eval("loaded") == "1");
    CHECK(s.eval("(tl)") == "OK");
    CHECK(s.eval("(load \"tools.lsp\")") == "OK");
    CHECK(s.eval("(load \"missing\")") == "ERROR: LOAD failed: \"missing\"");
    CHECK(s.eval("(load \"missing\" \"not found\")") == "\"not found\"");
    // a file with a bad end runs what it can first, then reports
    s.host.files["bad.lsp"] = "(setq before 1)\n(setq broken (";
    CHECK(s.eval("(load \"bad\")") == "ERROR: malformed list on input");
    CHECK(s.eval("before") == "1");
    CHECK(s.eval("(load 5)") == "ERROR: bad argument type: stringp 5");
}

TEST_CASE("eval: several forms in one text run in order", "[lisp][eval]") {
    Session s;
    CHECK(s.eval("(setq a 1) (setq b (+ a 1)) (list a b)") == "(1 2)");
    CHECK(s.eval("(setq a 1) (car 5) (setq a 2)") == "ERROR: bad argument type: listp 5");
    CHECK(s.eval("a") == "1"); // the form after the error did not run
    CHECK(s.eval("(setq a 1) (") == "ERROR: malformed list on input");
    CHECK(s.eval("a") == "1");
}

TEST_CASE("eval: deep recursion does not use the native stack", "[lisp][eval]") {
    musacad::lisp::Limits limits;
    limits.max_frames = 200000;
    Session s(limits);
    CHECK(s.eval("(defun count-down (n) (if (> n 0) (count-down (1- n)) 'done))(count-down 20000)") == "DONE");
    CHECK(s.eval("(defun sum-to (n) (if (= n 0) 0 (+ n (sum-to (1- n)))))(sum-to 20000)") == "200010000");
}

TEST_CASE("eval: a long list is built and dropped", "[lisp][eval]") {
    Session s;
    CHECK(s.eval("(setq l nil)(repeat 200000 (setq l (cons 1 l)))(length l)") == "200000");
    CHECK(s.eval("(setq l nil)(length (mapcar '1+ (vl-list* 1 2 '(3))))") == "3");
}

TEST_CASE("eval: data nested very deep is freed and printed without a crash", "[lisp][eval]") {
    Session s;
    CHECK(s.eval("(setq d nil)(repeat 100000 (setq d (list d)))(length d)") == "1");
    CHECK(s.eval("(setq text (vl-prin1-to-string d))") == "ERROR: stack overflow");
    CHECK(s.eval("(equal d d)") == "T"); // the same object
    CHECK(s.eval("(setq d nil)") == "nil"); // 100000 levels freed one after the other
}

TEST_CASE("eval: loops give the right sums", "[lisp][eval]") {
    // the same loops that tests/bench_lisp.cpp times, on a short run
    Session s;
    CHECK(s.eval("(setq i 0 sum 0)(while (< i 10000) (setq sum (+ sum i) i (1+ i)))sum") == "49995000");
    CHECK(s.eval("(setq sum 0)(repeat 10000 (setq sum (+ sum 2)))sum") == "20000");
    CHECK(s.eval("(defun fib (n) (if (< n 2) n (+ (fib (- n 1)) (fib (- n 2)))))(fib 15)") == "610");
    // integers wrap at 32 bits, as in AutoLISP: 499999500000 is
    CHECK(s.eval("(setq i 0 sum 0)(while (< i 1000000) (setq sum (+ sum i) i (1+ i)))sum") == "1783293664");
}
