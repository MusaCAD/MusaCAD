// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Command scripts (SCRIPT, `musacad --script`, #172): how a .scr file is read, and when it stops.

#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/command/script.hpp"
#include "musacad/core/geometry_engine.hpp"

using namespace musacad::command;
namespace core = musacad::core;

namespace {
std::vector<std::string> entries(const std::string& text, bool free_text = false) {
    ScriptReader r(text);
    std::vector<std::string> out;
    while (const auto e = r.next(free_text)) {
        out.push_back(e->text);
    }
    return out;
}
using V = std::vector<std::string>;

struct Output : CommandOutput {
    ScriptRunner* runner = nullptr;
    std::vector<std::string> lines;
    void append_line(const std::string& l) override {
        lines.push_back(l);
        runner->note(l);
    }
    void set_prompt(const std::string&) override {}
};

struct Bench {
    ScriptRunner runner;
    Output out;
    std::vector<core::Command> sent;
    CommandProcessor proc;
    Bench() : out(), proc([this](core::Command c) { sent.push_back(std::move(c)); }, nullptr, with(out, runner)) {}
    static Output& with(Output& o, ScriptRunner& r) {
        o.runner = &r;
        return o;
    }
    void run(const std::string& text) {
        runner.start("test.scr", text);
        go();
    }
    void go() {
        while (runner.step(proc)) {
        }
    }
    template <class T> std::vector<T> all() const {
        std::vector<T> v;
        for (const core::Command& c : sent) {
            if (const T* p = std::get_if<T>(&c)) {
                v.push_back(*p);
            }
        }
        return v;
    }
};
} // namespace

TEST_CASE("A script's spaces and line ends are Enter, and comments are left out") {
    CHECK(entries("LINE 0,0 10,0\n") == V{"LINE", "0,0", "10,0"});
    CHECK(entries("LINE\n0,0\n10,0\n\n") == V{"LINE", "0,0", "10,0", ""});
    CHECK(entries("LINE 0,0 10,0 \n") == V{"LINE", "0,0", "10,0", ""}); // a space, then the line end
    CHECK(entries("; a note\nREGEN\n;another\n") == V{"REGEN"});
    CHECK(entries("CIRCLE 0,0 5") == V{"CIRCLE", "0,0", "5"}); // no line end after the last
    CHECK(entries("REGEN\r\nU\r\n") == V{"REGEN", "U"});
    CHECK(entries("\xEF\xBB\xBFREGEN\n") == V{"REGEN"});
    CHECK(entries("").empty());
}

TEST_CASE("Quotes keep a file name with spaces together, and text keeps its spaces") {
    CHECK(entries("SAVEAS \"site plan.musa\"\nREGEN\n") == V{"SAVEAS", "site plan.musa", "REGEN"});
    CHECK(entries("\"no end quote\n") == V{"\"no", "end", "quote"});
    CHECK(entries("two words; \"quoted\"\nnext\n", true) == V{"two words; \"quoted\"", "next"});
}

TEST_CASE("Each entry knows its line") {
    ScriptReader r("; first\nLINE 0,0\n\nREGEN\n");
    CHECK(r.next(false)->line == 2);
    CHECK(r.next(false)->line == 2);
    CHECK(r.next(false)->line == 3);
    CHECK(r.next(false)->line == 4);
    CHECK_FALSE(r.next(false));
    r.rewind();
    CHECK(r.next(false)->line == 2);
}

TEST_CASE("A script draws what the same typing draws") {
    Bench b;
    b.run("; a corner\nLINE 0,0 10,0 @0,5\n\nCIRCLE 5,5 2\n");
    CHECK(b.runner.state() == ScriptRunner::State::Idle);
    CHECK_FALSE(b.proc.has_active_command());
    const auto lines = b.all<core::AddLineCommand>();
    REQUIRE(lines.size() == 2);
    CHECK(lines[1].b == core::Vec2{10, 5});
    REQUIRE(b.all<core::AddCircleCommand>().size() == 1);
    CHECK(b.all<core::AddCircleCommand>()[0].radius == 2.0);
}

TEST_CASE("A script stops at the line that fails, and RESUME goes on after it") {
    Bench b;
    b.run("LINE 0,0 10,0\n\nNOSUCHCOMMAND\nCIRCLE 5,5 2\n");
    REQUIRE(b.runner.state() == ScriptRunner::State::Failed);
    CHECK(b.runner.line() == 3);
    CHECK(b.runner.error() == "test.scr, line 3: Unknown command \"NOSUCHCOMMAND\".");
    CHECK(b.all<core::AddCircleCommand>().empty());
    REQUIRE(b.runner.resume());
    b.go();
    CHECK(b.runner.state() == ScriptRunner::State::Idle);
    CHECK(b.all<core::AddCircleCommand>().size() == 1);
}

TEST_CASE("A point that cannot be read and AutoLISP stop a script too") {
    Bench b;
    b.run("LINE 0,0 abc\n\n");
    CHECK(b.runner.state() == ScriptRunner::State::Failed);
    CHECK(b.runner.line() == 1);
    b.proc.cancel();
    b.run("(setq a 1)\n");
    CHECK(b.runner.state() == ScriptRunner::State::Failed);
}

TEST_CASE("Escape pauses a script, and RSCRIPT runs it again") {
    Bench b;
    CHECK_FALSE(b.runner.resume());
    CHECK_FALSE(b.runner.restart());
    b.runner.start("t.scr", "CIRCLE 0,0 1\nCIRCLE 0,0 2\n");
    CHECK(b.runner.step(b.proc));
    b.runner.pause();
    CHECK_FALSE(b.runner.step(b.proc));
    CHECK(b.runner.resume());
    b.go();
    CHECK(b.all<core::AddCircleCommand>().size() == 2);
    CHECK(b.runner.restart());
    b.go();
    CHECK(b.all<core::AddCircleCommand>().size() == 4);
}

TEST_CASE("What a command says is only a failure when it turns the input down") {
    CHECK(is_rejection("Invalid option keyword."));
    CHECK(is_rejection("Requires numeric distance or second point."));
    CHECK(is_rejection("A file name is required."));
    CHECK_FALSE(is_rejection("Command: LINE"));
    CHECK_FALSE(is_rejection("Enter attribute values"));
    CHECK_FALSE(is_rejection("Circle created."));
    CHECK_FALSE(is_rejection("Saved 12 objects."));
}

TEST_CASE("A sync tells that everything before it is done, and leaves the drawing unchanged") {
    core::GeometryEngine engine;
    engine.start();
    const auto wait_for = [&](std::uint64_t id) {
        for (int i = 0; i < 5000; ++i) {
            engine.consume_snapshot();
            if (engine.snapshot().sync_id == id) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    engine.submit(core::SyncCommand{1});
    REQUIRE(wait_for(1));
    CHECK_FALSE(engine.snapshot().dirty);
    engine.submit(core::AddLineCommand{{0, 0}, {10, 0}, 1});
    engine.submit(core::SyncCommand{2});
    REQUIRE(wait_for(2));
    CHECK(engine.snapshot().line_vertices.size() == 2);
    CHECK(engine.snapshot().file_errors == 0);
    engine.submit(core::SaveDocumentCommand{"/no/such/folder/x.musa", false});
    engine.submit(core::SyncCommand{3});
    REQUIRE(wait_for(3));
    CHECK(engine.snapshot().file_errors == 1);
}

TEST_CASE("A command with a file asks for its name in a script, and opens no window") {
    struct Window : ViewControl, ScriptHost {
        int windows = 0;
        bool typing = true;
        void zoom_extents() override {}
        void zoom_scale(double) override {}
        ScriptHost* script_host() override { return this; }
        std::string open_file_dialog(const std::string&) override {
            ++windows;
            return {};
        }
        std::string save_file_dialog(const std::string&, const std::string&) override {
            ++windows;
            return {};
        }
        bool scripted() const override { return typing; }
        std::string script_path(const std::string& path) const override { return "/scripts/" + path; }
        bool drawing_changed() const override { return false; }
        std::string script_action(const std::string&, const std::string&) override { return {}; }
        std::string start_script(const std::string&) override { return {}; }
        std::string delay_script(int) override { return {}; }
        std::string plot_to_file(const std::string&, const std::string&, const std::string&) override { return {}; }
    } window;
    ScriptRunner runner;
    Output out;
    std::vector<core::Command> sent;
    CommandProcessor proc([&](core::Command c) { sent.push_back(std::move(c)); }, &window, Bench::with(out, runner));
    const auto run = [&](const std::string& text) {
        runner.start("test.scr", text);
        while (runner.step(proc)) {
        }
    };
    run("TABLEEXPORT 1,1 parts.csv\n");
    run("ATTIN values.txt\n");
    run("-LINETYPE Load GAS_LINE\n\n\n"); // Enter: Musa CAD's own linetypes
    CHECK(window.windows == 0);
    std::string table;
    std::string values;
    bool loaded = false;
    for (const core::Command& c : sent) {
        if (const auto* t = std::get_if<core::TableExportCommand>(&c)) table = t->path;
        if (const auto* a = std::get_if<core::AttInCommand>(&c)) values = a->path;
        loaded = loaded || std::holds_alternative<core::LoadLinetypesCommand>(c);
    }
    CHECK(table == "/scripts/parts.csv");
    CHECK(values == "/scripts/values.txt");
    CHECK(loaded);

    window.typing = false; // typed by hand: the window
    run("TABLEEXPORT 1,1\n");
    CHECK(window.windows == 1);
}

TEST_CASE("CLOSEALL in a script asks about every drawing with changes") {
    struct Window : ViewControl, ScriptHost {
        std::vector<std::string> actions;
        void zoom_extents() override {}
        void zoom_scale(double) override {}
        ScriptHost* script_host() override { return this; }
        bool scripted() const override { return true; }
        bool drawing_changed() const override { return false; } // the one in front is clean
        int changed_drawings() const override { return 2; }     // two others are not
        std::string script_action(const std::string& a, const std::string&) override {
            actions.push_back(a);
            return {};
        }
        std::string start_script(const std::string&) override { return {}; }
        std::string delay_script(int) override { return {}; }
        std::string plot_to_file(const std::string&, const std::string&, const std::string&) override { return {}; }
    } window;
    ScriptRunner runner;
    Output out;
    CommandProcessor proc([](core::Command) {}, &window, Bench::with(out, runner));
    const auto run = [&](const std::string& text) {
        runner.start("test.scr", text);
        while (runner.step(proc)) {
        }
    };
    run("CLOSEALL\nN\n");
    REQUIRE(window.actions.size() == 1);
    CHECK(window.actions[0] == "CLOSEALL KEEP");
    run("CLOSEALL\nY\n");
    REQUIRE(window.actions.size() == 2);
    CHECK(window.actions[1] == "CLOSEALL");
}

TEST_CASE("Command line: -PLOT in a script says an unknown layout or page setup at its own prompt") {
    struct Window : ViewControl, ScriptHost {
        std::string plotted;
        void zoom_extents() override {}
        void zoom_scale(double) override {}
        ScriptHost* script_host() override { return this; }
        bool scripted() const override { return true; }
        bool drawing_changed() const override { return false; }
        std::string script_action(const std::string&, const std::string&) override { return {}; }
        std::string start_script(const std::string&) override { return {}; }
        std::string delay_script(int) override { return {}; }
        std::string plot_to_file(const std::string& layout, const std::string& setup, const std::string&) override {
            plotted = layout + "|" + setup;
            return {};
        }
        std::string plot_name_problem(const std::string& layout, const std::string& setup) override {
            if (!layout.empty() && layout != "Model" && layout != "Sheet1") {
                return "there is no layout named " + layout + ".";
            }
            return setup.empty() || setup == "A4" ? std::string() : "there is no page setup named " + setup + ".";
        }
    } window;
    ScriptRunner runner;
    Output out;
    std::vector<core::Command> sent;
    CommandProcessor proc([&](core::Command c) { sent.push_back(std::move(c)); }, &window, Bench::with(out, runner));
    // The wrong layout stops the script at its own line, before the other prompts.
    runner.start("test.scr", "-PLOT\nNoSuchLayout\nSheet1\nA4\nout.pdf\n");
    while (runner.step(proc)) {
    }
    CHECK(runner.state() == ScriptRunner::State::Failed);
    CHECK(runner.error().find("line 2") != std::string::npos);
    CHECK(runner.error().find("there is no layout named NoSuchLayout") != std::string::npos);
    proc.cancel(); // the command asks again; leave it
    runner.start("test.scr", "-PLOT\nSheet1\nNoSuchSetup\nout.pdf\n");
    while (runner.step(proc)) {
    }
    CHECK(runner.state() == ScriptRunner::State::Failed);
    CHECK(runner.error().find("line 3") != std::string::npos);
    CHECK(runner.error().find("there is no page setup named NoSuchSetup") != std::string::npos);
    proc.cancel();
    runner.start("test.scr", "-PLOT\nSheet1\nA4\nout.pdf\n");
    while (runner.step(proc)) {
    }
    CHECK(window.plotted == "Sheet1|A4");
}
