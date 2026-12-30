// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// A small timing of the AutoLISP interpreter: loops of additions, a recursive function, and a
// long list. It prints the seconds each takes. Build it with the developer tools and run it
// from a release build for numbers that mean something.

#include <chrono>
#include <cstdio>
#include <string>

#include "musacad/lisp/interpreter.hpp"
#include "musacad/lisp/printer.hpp"
#include "musacad/lisp/test_host.hpp"

namespace {

int run(const char* title, const char* source, const char* expected) {
    musacad::lisp::TestHost host;
    musacad::lisp::Interpreter interp(host);
    const auto t0 = std::chrono::steady_clock::now();
    const musacad::lisp::Status st = interp.eval_text(source);
    const auto t1 = std::chrono::steady_clock::now();
    const std::string got = st == musacad::lisp::Status::Done ? musacad::lisp::print_value(interp.result(), true)
                                                              : "error: " + interp.error_message();
    std::printf("%-52s %8.3f s  %s\n", title, std::chrono::duration<double>(t1 - t0).count(),
                got == expected ? "ok" : ("WRONG: " + got).c_str());
    return got == expected ? 0 : 1;
}

} // namespace

int main() {
    int bad = 0;
    // 499999500000 does not fit in 32 bits: AutoLISP integers wrap, so the sum is this
    bad += run("while loop: 1e6 rounds of (+) (1+) and (<)",
               "(setq i 0 sum 0)(while (< i 1000000) (setq sum (+ sum i) i (1+ i)))sum", "1783293664");
    bad += run("repeat loop: 1e6 additions", "(setq sum 0)(repeat 1000000 (setq sum (+ sum 1)))sum", "1000000");
    bad += run("(fib 27): about 830000 calls",
               "(defun fib (n) (if (< n 2) n (+ (fib (- n 1)) (fib (- n 2)))))(fib 27)", "196418");
    bad += run("a list of 3e5 items, then mapcar over it",
               "(setq l nil)(repeat 300000 (setq l (cons 1 l)))(length (mapcar '1+ l))", "300000");
    bad += run("1e5 strcat and itoa", "(setq s \"\")(repeat 100000 (setq s (strcat \"n\" (itoa 12))))(strlen s)", "3");
    return bad;
}
