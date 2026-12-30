// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Stepping and resuming: a program that waits for the user at getpoint or a command prompt, a
// time slice, the cancel flag, and the host calls.

#include <thread>

#include <catch2/catch_test_macros.hpp>

#include "lisp_test_util.hpp"

using lisp_test::Session;
using musacad::lisp::Status;
using musacad::lisp::Value;

namespace {

Value point(double x, double y, double z) { return musacad::lisp::make_list({Value::real(x), Value::real(y), Value::real(z)}); }

std::string shown(Session& s) { return musacad::lisp::print_value(s.interp.result(), true); }

} // namespace

TEST_CASE("resume: getpoint waits and the answer goes on", "[lisp][resume]") {
    Session s;
    REQUIRE(s.interp.eval_text("(setq p (getpoint \"First point: \")) (list 'got p)") == Status::Waiting);
    REQUIRE(s.interp.pending().has_value());
    CHECK(s.interp.pending()->name == "getpoint");
    REQUIRE(s.interp.pending()->args.size() == 1);
    CHECK(s.interp.pending()->args[0].as_string() == "First point: ");
    CHECK(s.interp.status() == Status::Waiting);
    // while it waits, more calls of run() change nothing
    CHECK(s.interp.run() == Status::Waiting);
    REQUIRE(s.interp.resume(point(1, 2, 0)) == Status::Done);
    CHECK(shown(s) == "(GOT (1.0 2.0 0.0))");
    CHECK_FALSE(s.interp.pending().has_value());
    CHECK(s.eval("p") == "(1.0 2.0 0.0)");
}

TEST_CASE("resume: several questions one after the other", "[lisp][resume]") {
    Session s;
    REQUIRE(s.interp.eval_text("(setq a (getpoint \"A: \") b (getpoint a \"B: \") d (distance a b))") ==
            Status::Waiting);
    CHECK(s.interp.pending()->args[0].as_string() == "A: ");
    REQUIRE(s.interp.resume(point(0, 0, 0)) == Status::Waiting);
    CHECK(s.interp.pending()->name == "getpoint");
    REQUIRE(s.interp.pending()->args.size() == 2);
    CHECK(musacad::lisp::print_value(s.interp.pending()->args[0], true) == "(0.0 0.0 0.0)"); // the base point
    CHECK(s.interp.pending()->args[1].as_string() == "B: ");
    REQUIRE(s.interp.resume(point(3, 4, 0)) == Status::Done);
    CHECK(shown(s) == "5.0");
}

TEST_CASE("resume: it can wait inside functions, loops and mapcar", "[lisp][resume]") {
    Session s;
    s.eval("(defun ask2 (/ loc) (setq loc (getint \"n: \")) (* loc 2))");
    REQUIRE(s.interp.eval_text("(mapcar '(lambda (x) (+ x (ask2))) '(100 200 300))") == Status::Waiting);
    REQUIRE(s.interp.resume(Value::integer(1)) == Status::Waiting);
    REQUIRE(s.interp.resume(Value::integer(2)) == Status::Waiting);
    REQUIRE(s.interp.resume(Value::integer(3)) == Status::Done);
    CHECK(shown(s) == "(102 204 306)");

    REQUIRE(s.interp.eval_text("(setq out nil)(foreach k '(a b) (setq out (cons (list k (getstring)) out)))(reverse out)") ==
            Status::Waiting);
    REQUIRE(s.interp.resume(Value::string("one")) == Status::Waiting);
    REQUIRE(s.interp.resume(Value::string("two")) == Status::Done);
    CHECK(shown(s) == "((A \"one\") (B \"two\"))");

    REQUIRE(s.interp.eval_text("(setq n 0)(while (< n 3) (setq n (+ n (getint))))n") == Status::Waiting);
    REQUIRE(s.interp.resume(Value::integer(1)) == Status::Waiting);
    REQUIRE(s.interp.resume(Value::integer(5)) == Status::Done);
    CHECK(shown(s) == "6");

    REQUIRE(s.interp.eval_text("(apply '+ (list (getint) 10))") == Status::Waiting);
    REQUIRE(s.interp.resume(Value::integer(5)) == Status::Done);
    CHECK(shown(s) == "15");

    REQUIRE(s.interp.eval_text("(vl-remove-if '(lambda (v) (= v (getint))) '(1 2 3))") == Status::Waiting);
    REQUIRE(s.interp.resume(Value::integer(9)) == Status::Waiting);
    REQUIRE(s.interp.resume(Value::integer(2)) == Status::Waiting);
    REQUIRE(s.interp.resume(Value::integer(9)) == Status::Done);
    CHECK(shown(s) == "(1 3)");

    REQUIRE(s.interp.eval_text("(eval '(+ 1 (getint)))") == Status::Waiting);
    REQUIRE(s.interp.resume(Value::integer(41)) == Status::Done);
    CHECK(shown(s) == "42");

    REQUIRE(s.interp.eval_text("(cond ((getint) 'yes) (t 'no))") == Status::Waiting);
    REQUIRE(s.interp.resume(Value{}) == Status::Done); // the user pressed Enter: nil
    CHECK(shown(s) == "NO");
}

TEST_CASE("resume: a waiting function keeps its local variables", "[lisp][resume]") {
    Session s;
    REQUIRE(s.interp.eval_text("(defun f (/ x) (setq x 5) (getint) x)(setq x 'global)(f)") == Status::Waiting);
    REQUIRE(s.interp.resume(Value::integer(0)) == Status::Done);
    CHECK(shown(s) == "5");
    CHECK(s.eval("x") == "GLOBAL");
}

TEST_CASE("resume: command with PAUSE waits", "[lisp][resume]") {
    Session s;
    REQUIRE(s.interp.eval_text("(command \"_.circle\" \"0,0\" \"\\\\\")(princ \"drawn\")") == Status::Waiting);
    CHECK(s.interp.pending()->name == "command");
    REQUIRE(s.interp.pending()->args.size() == 3);
    CHECK(s.interp.pending()->args[0].as_string() == "_.circle");
    REQUIRE(s.interp.resume(Value{}) == Status::Done);
    CHECK(s.host.output == "drawn");
    // a command without PAUSE does not wait, and is recorded
    CHECK(s.eval("(command \"_.line\" '(0 0) '(1 1) \"\")") == "nil");
    REQUIRE(s.host.calls.size() >= 2);
    CHECK(s.host.calls.back().first == "command");
    CHECK(s.host.calls.back().second.size() == 4);
}

TEST_CASE("resume: the host can answer at once", "[lisp][resume]") {
    Session s;
    s.host.answers.push_back(Value::integer(7));
    s.host.answers.push_back(Value::integer(8));
    CHECK(s.eval("(+ (getint) (getint))") == "15");
    CHECK(s.eval("(getint)") == "WAITING");
}

TEST_CASE("resume: an error for the waiting call", "[lisp][resume]") {
    Session s;
    REQUIRE(s.interp.eval_text("(setq p (getpoint)) (princ \"not reached\")") == Status::Waiting);
    CHECK(s.interp.resume_error("point refused") == Status::Error);
    CHECK(s.interp.error_message() == "point refused");
    CHECK(s.host.output == "; error: point refused\n");

    // vl-catch-all-apply catches it
    REQUIRE(s.interp.eval_text("(setq r (vl-catch-all-apply 'getpoint nil))(vl-catch-all-error-message r)") ==
            Status::Waiting);
    REQUIRE(s.interp.resume_error("oops") == Status::Done);
    CHECK(shown(s) == "\"oops\"");

    // Esc: the message AutoLISP gives, and *error* runs
    s.eval("(defun *error* (m) (setq esc m))");
    REQUIRE(s.interp.eval_text("(getpoint)") == Status::Waiting);
    CHECK(s.interp.resume_cancel() == Status::Error);
    CHECK(s.eval("esc") == "\"Function cancelled\"");
    // resuming when nothing waits does nothing
    CHECK(s.interp.resume(Value::integer(1)) == s.interp.status());
}

TEST_CASE("resume: a built-in that calls back cannot wait for the user", "[lisp][resume]") {
    Session s;
    // vl-sort's predicate runs inside the built-in, on the native stack
    CHECK(s.eval("(vl-sort '(3 1 2) '(lambda (a b) (getint) (< a b)))") == "ERROR: input is not allowed here");
    CHECK(s.eval("(+ 1 2)") == "3");
    // but mapcar, apply and vl-remove-if are run by the evaluator and do wait (see above)
}

TEST_CASE("resume: time slices", "[lisp][resume]") {
    Session s;
    s.interp.begin_text("(setq i 0)(while (< i 20000) (setq i (1+ i)))(princ \"done\")i");
    int slices = 0;
    Status st = Status::Running;
    while (st == Status::Running) {
        st = s.interp.run(1000);
        ++slices;
        REQUIRE(slices < 100000);
    }
    CHECK(st == Status::Done);
    CHECK(slices > 10); // it gave control back many times
    CHECK(shown(s) == "20000");
    CHECK(s.host.output == "done");
    // the interpreter's own steps are counted
    CHECK(s.interp.steps() > 20000);
}

TEST_CASE("resume: a slice that ends while waiting and after", "[lisp][resume]") {
    Session s;
    s.interp.begin_text("(setq a (getint))(setq i 0)(while (< i 500) (setq i (1+ i)))(list a i)");
    Status st = s.interp.run(50);
    CHECK(st == Status::Waiting);
    st = s.interp.resume(Value::integer(4));
    CHECK(st == Status::Done);
    CHECK(shown(s) == "(4 500)");
}

TEST_CASE("resume: the cancel flag stops a loop", "[lisp][resume]") {
    Session s;
    s.interp.begin_text("(while t (setq x 1))");
    CHECK(s.interp.run(10000) == Status::Running);
    s.interp.request_cancel();
    Status st = s.interp.run(10000);
    CHECK(st == Status::Error);
    CHECK(s.interp.error_message() == "Function cancelled");
    CHECK(s.host.output == "; error: Function cancelled\n");
    // it can be started again
    CHECK(s.eval("(+ 1 1)") == "2");
}

TEST_CASE("resume: the cancel flag runs *error* and can come from another thread", "[lisp][resume]") {
    Session s;
    s.eval("(defun *error* (m) (setq why m))");
    s.interp.begin_text("(while t)");
    std::thread other([&] { s.interp.request_cancel(); });
    other.join();
    CHECK(s.interp.run() == Status::Error);
    CHECK(s.eval("why") == "\"Function cancelled\"");
}

TEST_CASE("resume: starting again drops what was waiting", "[lisp][resume]") {
    Session s;
    REQUIRE(s.interp.eval_text("(setq keep 5)(defun f (/ keep) (getint))(f)") == Status::Waiting);
    CHECK(s.eval("keep") == "5"); // the local of the dropped call is given back
    CHECK_FALSE(s.interp.pending().has_value());
    s.interp.reset();
    CHECK(s.interp.status() == Status::Idle);
}

TEST_CASE("resume: an unsupported host function", "[lisp][resume]") {
    Session s;
    CHECK(s.eval("(handent \"2F\")") == "ERROR: no function definition: HANDENT");
    // every function of the list is a name in the interpreter
    for (const auto& f : musacad::lisp::host_functions()) {
        const std::string name(f.name);
        CHECK(s.eval("(type " + name + ")") == "SUBR");
    }
    CHECK(musacad::lisp::host_functions().size() > 50);
}
