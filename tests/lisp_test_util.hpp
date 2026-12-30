// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>
#include <string_view>

#include "musacad/lisp/interpreter.hpp"
#include "musacad/lisp/printer.hpp"
#include "musacad/lisp/test_host.hpp"

// A test host and an interpreter together, and a way to write "this text gives that result".

namespace lisp_test {

struct Session {
    musacad::lisp::TestHost host;
    musacad::lisp::Interpreter interp;

    explicit Session(musacad::lisp::Limits limits = {}) : interp(host, limits) {}

    /// Runs `source` and writes the last value as `prin1` does ("nil" for nothing), or
    /// "ERROR: <message>" when it stopped with an error, or "WAITING" when it wants the user.
    std::string eval(std::string_view source) {
        using musacad::lisp::Status;
        switch (interp.eval_text(source)) {
        case Status::Done:
            return musacad::lisp::print_value(interp.result(), true);
        case Status::Error:
            return "ERROR: " + interp.error_message();
        case Status::Waiting:
            return "WAITING";
        case Status::Running:
            return "RUNNING";
        case Status::Idle:
            break;
        }
        return "IDLE";
    }
};

} // namespace lisp_test
