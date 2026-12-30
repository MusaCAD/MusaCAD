// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The window self-test of AutoLISP: routines in the real window, with the real drawing engine
// on its own thread, the timer that moves a long loop on, and Esc.

#include <chrono>
#include <cstdio>
#include <thread>

#include <QCoreApplication>
#include <QTimer>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/ui/main_window.hpp"
#include "musacad/ui/viewport_window.hpp"

namespace musacad::ui {

bool MainWindow::selftest_lisp() {
    const auto pump = [](auto pred) {
        for (int i = 0; i < 2500; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    bool all = true;
    const auto check = [&](bool ok, const char* label) {
        std::printf("[selftest] lisp %s: %s\n", label, ok ? "PASS" : "FAIL");
        all = all && ok;
    };
    const auto idle = [this] { return !processor_->has_active_command() && !processor_->busy(); };

    processor_->cancel();
    engine_->submit(core::NewDocumentCommand{});
    pump([this] { return viewport_->line_vertex_count() == 0; });

    // A command typed by a routine reaches the engine, and what it made is there to be read.
    processor_->submit_line("(command \"LINE\" '(0 0) '(10 0) \"\")");
    check(pump([this] { return viewport_->line_vertex_count() == 2; }) && pump(idle), "command draws a line");

    // A command of its own that asks for a point, with the next input as the answer.
    processor_->submit_line("(defun c:TWOLINES (/ p) (setq p (getpoint \"Where? \")) "
                            "(command \"LINE\" p (list (+ (car p) 5) (cadr p)) \"\") "
                            "(command \"LINE\" p (list (car p) (+ (cadr p) 5)) \"\") (princ))");
    pump(idle);
    processor_->submit_line("TWOLINES");
    check(processor_->has_active_command() && processor_->current_prompt() == "Where? ", "c: command waits at getpoint");
    processor_->submit_line("20,20");
    check(pump([this] { return viewport_->line_vertex_count() == 6; }) && pump(idle), "and draws two lines after the answer");

    // The routine and what it ran are one step for U.
    processor_->undo();
    check(pump([this] { return viewport_->line_vertex_count() == 2; }), "one U takes both lines back");

    // PAUSE hands one answer to the command.
    processor_->submit_line("(command \"LINE\" '(0 5) PAUSE \"\")");
    check(processor_->has_active_command() && processor_->current_prompt().find("next point") != std::string::npos,
          "PAUSE waits for the user");
    processor_->submit_line("8,5");
    check(pump([this] { return viewport_->line_vertex_count() == 4; }) && pump(idle), "and the line ends at the answer");

    // A long loop leaves the window alive, and Esc ends it.
    int ticks = 0;
    QTimer alive;
    alive.setInterval(5);
    connect(&alive, &QTimer::timeout, this, [&ticks] { ++ticks; });
    alive.start();
    processor_->submit_line("(progn (setq i 0) (while (< i 2000000000) (setq i (1+ i))))");
    const bool busy = processor_->busy();
    pump([&ticks] { return ticks >= 10; });
    check(busy && ticks >= 10 && processor_->busy(), "a long loop keeps the window responding");
    processor_->cancel();
    alive.stop();
    check(idle(), "Esc ends the loop");

    processor_->submit_line("(setq done T)");
    check(pump(idle), "and the next expression runs");

    processor_->cancel();
    std::printf("[selftest] lisp overall: %s\n", all ? "PASS" : "FAIL");
    return all;
}

} // namespace musacad::ui
