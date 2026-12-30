// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// AutoLISP at the command line: typed expressions, `command` and PAUSE, the get... functions,
// system variables, c: commands, APPLOAD, Esc and the undo step. A command processor with no
// window and no engine stands in for the program: what the commands send is kept in a list.

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/command/lisp_session.hpp"
#include "musacad/command/script.hpp"
#include "musacad/command/sysvars.hpp"
#include "musacad/core/command.hpp"

using namespace musacad::command;
namespace core = musacad::core;
namespace fs = std::filesystem;

namespace {

struct Output : CommandOutput {
    std::vector<std::string> lines;
    std::string prompt;
    std::function<void(const std::string&)> hear;
    void append_line(const std::string& l) override {
        lines.push_back(l);
        if (hear) {
            hear(l);
        }
    }
    void append_text(const std::string& l) override { lines.push_back(l); } // never a refusal
    void set_prompt(const std::string& p) override { prompt = p; }
    [[nodiscard]] bool has(const std::string& line) const {
        return std::find(lines.begin(), lines.end(), line) != lines.end();
    }
    [[nodiscard]] bool has_part(const std::string& part) const {
        return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
    }
    [[nodiscard]] std::string last() const { return lines.empty() ? std::string() : lines.back(); }
};

struct Bench {
    Output out;
    std::vector<core::Command> sent;
    CommandProcessor proc;
    LispSession lisp;
    Bench() : proc([this](core::Command c) { sent.push_back(std::move(c)); }, nullptr, out), lisp(proc) {}

    void type(const std::string& line) { proc.submit_line(line); }
    /// Lets a routine that works in time slices finish (or give up after some seconds).
    bool settle() {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (proc.busy() && std::chrono::steady_clock::now() < until) {
            proc.pump();
        }
        return !proc.busy();
    }
    [[nodiscard]] std::string value(const std::string& expression) {
        const std::size_t before = out.lines.size();
        type(expression);
        return out.lines.size() > before ? out.lines.back() : std::string();
    }
    template <class T> [[nodiscard]] std::vector<T> all() const {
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

TEST_CASE("A typed expression is evaluated and its value printed as AutoCAD prints it") {
    Bench b;
    CHECK(b.value("(+ 1 2)") == "3");
    CHECK(b.value("(setq a 5)") == "5");
    CHECK(b.value("!a") == "5");
    CHECK(b.value("(strcat \"a\" \"b\")") == "\"ab\"");
    CHECK(b.value("(list 1 2.5 \"x\")") == "(1 2.5 \"x\")");
    CHECK(b.value("(/ 1.0 3)") == "0.333333");
    CHECK_FALSE(b.proc.has_active_command()); // it is over: the Command prompt is back
    CHECK(b.out.prompt == "Command: ");
}

TEST_CASE("princ writes first and the value follows on the same line; (princ) alone prints nothing") {
    Bench b;
    CHECK(b.value("(princ \"hi\")") == "hi\"hi\"");
    const std::size_t before = b.out.lines.size();
    b.type("(princ)");
    CHECK(b.out.lines.size() == before);
    b.type("(princ \"one\\ntwo\\n\") (princ)");
    CHECK(b.out.has("one"));
    CHECK(b.out.has("two"));
    // A line end at the start of the line only ends the typed line: no blank line.
    b.type("(progn (princ \"\\nA\\nB\") (princ))");
    CHECK(b.out.lines.at(b.out.lines.size() - 2) == "A");
    CHECK(b.out.last() == "B");
}

TEST_CASE("An error shows as AutoCAD shows it, and a symbol that has no value prints nil") {
    Bench b;
    CHECK(b.value("(car 5)") == "; error: bad argument type: listp 5");
    CHECK(b.value("!nothing") == "nil");
    CHECK(b.value("(nosuchfunction 1)") == "; error: no function definition: NOSUCHFUNCTION");
    CHECK_FALSE(b.proc.has_active_command());
}

TEST_CASE("An expression typed in pieces goes on at a numbered prompt") {
    Bench b;
    b.type("(defun add2 (x)");
    REQUIRE(b.proc.has_active_command());
    CHECK(b.proc.current_prompt() == "1> ");
    b.type("  (+ x 2))");
    CHECK_FALSE(b.proc.has_active_command());
    CHECK(b.value("(add2 5)") == "7");
}

TEST_CASE("getvar and setvar reach CMDECHO, the units and the user variables") {
    Bench b;
    CHECK(b.value("(getvar \"CMDECHO\")") == "1");
    b.type("(setvar \"CMDECHO\" 0)");
    CHECK(cmdecho() == 0);
    CHECK(b.value("(getvar \"cmdecho\")") == "0");
    cmdecho() = 1;
    CHECK(b.value("(getvar \"LUPREC\")") == "4");
    CHECK(b.value("(rtos 3.14159265)") == "\"3.1416\"");
    b.type("(setvar \"LUPREC\" 2)");
    CHECK(b.value("(rtos 3.14159265)") == "\"3.14\"");
    CHECK(b.all<core::SetUnitsCommand>().size() == 1);
    CHECK(b.value("(setvar \"USERI1\" 42)") == "42");
    CHECK(b.value("(getvar \"USERI1\")") == "42");
    CHECK(b.value("(getvar \"USERS2\")") == "\"\"");
    CHECK(b.value("(getvar \"NOSUCHVARIABLE\")") == "nil");
    CHECK(b.value("(setvar \"NOSUCHVARIABLE\" 1)") == "; error: AutoCAD variable setting rejected: \"NOSUCHVARIABLE\" 1");
    CHECK(b.value("(getvar \"LASTPOINT\")") == "(0.0 0.0 0.0)");
}

TEST_CASE("getvar and setvar go through the commands the system variables are") {
    Bench b;
    b.proc.set_pick_radius(1.0);
    CHECK(b.value("(getvar \"TRIMMODE\")") == "1");
    b.type("(setvar \"TRIMMODE\" 0)");
    CHECK(b.value("(getvar \"TRIMMODE\")") == "0");
    // A value the variable does not take is refused, as SETVAR refuses it.
    CHECK(b.value("(setvar \"TRIMMODE\" 7)") == "; error: AutoCAD variable setting rejected: \"TRIMMODE\" 7");
    CHECK(b.value("(getvar \"TRIMMODE\")") == "0");
}

TEST_CASE("Every variable SETVAR names can be read without an error") {
    Bench b;
    for (const char* name : system_variable_names()) {
        INFO(name);
        const std::string shown = b.value(std::string("(getvar \"") + name + "\")");
        CHECK_FALSE(shown.starts_with("; error"));
        CHECK_FALSE(shown.empty());
    }
    CHECK(b.value("(getvar \"CECOLOR\")") == "\"BYLAYER\"");
}

TEST_CASE("command types its arguments into a command, as a script does") {
    Bench b;
    b.type("(command \"LINE\" '(0 0) '(10 0) \"\")");
    const auto lines = b.all<core::AddLineCommand>();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].a.x == 0.0);
    CHECK(lines[0].b.x == 10.0);
    CHECK_FALSE(b.proc.has_active_command());
    CHECK(b.out.last() == "nil");
}

TEST_CASE("A routine and the commands it runs are one undo step; the next command is another") {
    Bench b;
    b.type("(progn (command \"LINE\" \"0,0\" \"5,0\" \"\") (command \"LINE\" \"0,1\" \"5,1\" \"\") (princ))");
    b.type("LINE");
    b.type("0,2");
    b.type("5,2");
    b.type("");
    const auto lines = b.all<core::AddLineCommand>();
    REQUIRE(lines.size() == 3);
    CHECK(lines[0].group == lines[1].group);
    CHECK(lines[1].group != lines[2].group);
    CHECK(lines[0].group != 0);
}

TEST_CASE("command takes numbers and points as AutoCAD types them, and PAUSE waits for the user") {
    Bench b;
    b.type("(command \"CIRCLE\" '(1.5 2.5) 4)");
    CHECK(b.all<core::AddCircleCommand>().size() == 1);
    b.type("(command \"LINE\" '(0 0) PAUSE \"\")");
    REQUIRE(b.proc.has_active_command());
    CHECK(b.proc.current_prompt().find("next point") != std::string::npos);
    b.type("3,4"); // the user's answer
    CHECK_FALSE(b.proc.has_active_command());
    const auto lines = b.all<core::AddLineCommand>();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].b.x == 3.0);
    CHECK(lines[0].b.y == 4.0);
}

TEST_CASE("A bad answer at PAUSE is asked again; the pause goes on") {
    Bench b;
    b.type("(command \"CIRCLE\" '(0 0) PAUSE)");
    REQUIRE(b.proc.has_active_command());
    b.type("not a number");
    CHECK(b.proc.has_active_command());
    CHECK(b.all<core::AddCircleCommand>().empty());
    b.type("7");
    CHECK(b.all<core::AddCircleCommand>().size() == 1);
    CHECK_FALSE(b.proc.has_active_command());
}

TEST_CASE("A command the routine leaves open goes on with what the user types") {
    Bench b;
    b.type("(command \"LINE\" '(0 0))");
    REQUIRE(b.proc.has_active_command()); // as in AutoCAD: LINE waits for the next point
    b.type("2,2");
    b.type("");
    CHECK(b.all<core::AddLineCommand>().size() == 1);
    CHECK_FALSE(b.proc.has_active_command());
    // (command) alone is Esc for it.
    b.type("(progn (command \"LINE\" '(0 0)) (command) (princ))");
    CHECK_FALSE(b.proc.has_active_command());
}

TEST_CASE("An expression typed where a command asks gives its value as the answer") {
    Bench b;
    b.type("(setq w 4)");
    b.type("LINE");
    b.type("(list 1 2)");
    b.type("(list (+ 1 w) 2)");
    b.type("");
    const auto lines = b.all<core::AddLineCommand>();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].a.x == 1.0);
    CHECK(lines[0].b.x == 5.0);
    b.type("CIRCLE");
    b.type("0,0");
    b.type("(* w 2)");
    REQUIRE(b.all<core::AddCircleCommand>().size() == 1);
    CHECK(b.all<core::AddCircleCommand>()[0].radius == 8.0);
    // An error is shown and nothing is typed in its place: the command asks again.
    b.type("CIRCLE");
    b.type("(car 5)");
    CHECK(b.out.has("; error: bad argument type: listp 5"));
    CHECK(b.proc.has_active_command());
    b.proc.cancel();
}

TEST_CASE("command-s does not take PAUSE, and vl-cmdf answers T or nil") {
    Bench b;
    CHECK(b.value("(command-s \"LINE\" \"0,0\" PAUSE \"\")") == "; error: PAUSE is not allowed in command-s");
    CHECK_FALSE(b.proc.has_active_command());
    CHECK(b.value("(vl-cmdf \"LINE\" \"0,0\" \"4,0\" \"\")") == "T");
    CHECK(b.value("(vl-cmdf \"NOSUCHCOMMAND\")") == "nil");
    CHECK(b.value("(command-s \"LINE\" \"0,0\" \"4,0\")") == "nil"); // the open LINE is cancelled
    CHECK_FALSE(b.proc.has_active_command());
}

TEST_CASE("A command that does not exist stops the routine with AutoCAD's words") {
    Bench b;
    CHECK(b.value("(command \"NOSUCHCOMMAND\")") == "; error: Unknown command \"NOSUCHCOMMAND\".  Press F1 for help.");
    CHECK_FALSE(b.proc.has_active_command());
}

TEST_CASE("CMDECHO 0 keeps the commands' prompts off the command line") {
    Bench b;
    b.type("(command \"CIRCLE\" '(0 0) 4)");
    CHECK(b.out.has("Command: CIRCLE"));
    b.out.lines.clear();
    b.type("(progn (setvar \"CMDECHO\" 0) (command \"CIRCLE\" '(0 0) 4) (setvar \"CMDECHO\" 1) (princ))");
    CHECK_FALSE(b.out.has("Command: CIRCLE"));
    CHECK(b.all<core::AddCircleCommand>().size() == 2);
    cmdecho() = 1;
}

TEST_CASE("getpoint waits for the user, and the answer is a point") {
    Bench b;
    b.type("(setq p (getpoint \"Pick a point: \"))");
    REQUIRE(b.proc.has_active_command());
    CHECK(b.proc.current_prompt() == "Pick a point: ");
    b.type("3,4");
    CHECK_FALSE(b.proc.has_active_command());
    CHECK(b.value("!p") == "(3.0 4.0 0.0)");
    CHECK(b.value("(getvar \"LASTPOINT\")") == "(3.0 4.0 0.0)");
    // Enter with nothing typed is nil.
    b.type("(setq q (getpoint))");
    b.type("");
    CHECK(b.value("!q") == "nil");
}

TEST_CASE("getpoint with a base point draws a rubber band and takes a relative point") {
    Bench b;
    b.type("(setq p (getpoint '(1 1) \"To: \"))");
    REQUIRE(b.proc.has_active_command());
    CHECK(b.proc.preview().kind == PreviewKind::Segment);
    b.type("@2,3");
    CHECK(b.value("!p") == "(3.0 4.0 0.0)");
}

TEST_CASE("getint, getreal, getdist, getangle and getstring read what their names say") {
    Bench b;
    b.type("(setq n (getint \"Count: \"))");
    b.type("2.5");
    CHECK(b.proc.has_active_command()); // not an integer: asked again
    CHECK(b.out.has("Requires an integer value."));
    b.type("12");
    CHECK(b.value("!n") == "12");

    b.type("(setq r (getreal \"Radius: \"))");
    b.type("2.5");
    CHECK(b.value("!r") == "2.5");

    b.type("(setq d (getdist \"Distance: \"))");
    b.type("7");
    CHECK(b.value("!d") == "7.0");
    b.type("(setq d (getdist '(0 0) \"Distance: \"))");
    b.type("3,4");
    CHECK(b.value("!d") == "5.0");
    b.type("(setq d (getdist \"Distance: \"))");
    b.type("0,0");
    CHECK(b.proc.current_prompt() == "Specify second point: ");
    b.type("0,6");
    CHECK(b.value("!d") == "6.0");

    b.type("(setq a (getangle \"Angle: \"))");
    b.type("90");
    CHECK(b.value("(rtos a 2 4)") == "\"1.5708\"");
    b.type("(setq a (getangle '(0 0) \"Angle: \"))");
    b.type("0,5");
    CHECK(b.value("(rtos a 2 4)") == "\"1.5708\"");

    b.type("(setq s (getstring \"Name: \"))");
    b.type("Bob");
    CHECK(b.value("!s") == "\"Bob\"");
    b.type("(setq s (getstring T \"Text: \"))");
    CHECK(b.proc.wants_free_text()); // spaces stay in it
    b.type("two words");
    CHECK(b.value("!s") == "\"two words\"");
}

TEST_CASE("initget sets bits and keywords for the next get... call only") {
    Bench b;
    b.type("(initget 1 \"Yes No\")");
    b.type("(setq k (getkword \"Sure? [Yes/No]: \"))");
    b.type(""); // Enter: not allowed with bit 1
    CHECK(b.proc.has_active_command());
    b.type("zzz");
    CHECK(b.out.has("Invalid option keyword."));
    b.type("n");
    CHECK(b.value("!k") == "\"No\"");
    // A keyword in place of a number or point.
    b.type("(progn (initget \"Width Height\") (setq v (getreal \"Size or [Width/Height]: \")))");
    b.type("w");
    CHECK(b.value("!v") == "\"Width\"");
    // The call after it has no keywords left.
    b.type("(setq v (getreal \"Size: \"))");
    b.type("w");
    CHECK(b.proc.has_active_command());
    b.type("3");
    CHECK(b.value("!v") == "3.0");
    // Bits: 2 no zero, 4 no negative.
    b.type("(progn (initget (+ 2 4)) (setq v (getreal \"Positive: \")))");
    b.type("0");
    b.type("-3");
    CHECK(b.proc.has_active_command());
    b.type("5");
    CHECK(b.value("!v") == "5.0");
    // Capitals are the short form: LEngth takes LE, not L alone when LEft is there too.
    b.type("(progn (initget \"LEngth LEft\") (setq v (getkword \"[LEngth/LEft]: \")))");
    b.type("le");
    CHECK(b.proc.has_active_command()); // two keywords start with LE
    b.type("len");
    CHECK(b.value("!v") == "\"LEngth\"");
}

TEST_CASE("The keyword list can give the words to return after a lone underscore") {
    Bench b;
    b.type("(progn (initget \"Oui Non _ Yes No\") (setq v (getkword \"? \")))");
    b.type("o");
    CHECK(b.value("!v") == "\"Yes\"");
}

TEST_CASE("defun c:NAME makes NAME a command that can be typed") {
    Bench b;
    b.type("(defun c:SQ () (command \"RECTANG\" '(0 0) '(5 5)) (princ \"done\") (princ))");
    CHECK(b.proc.registry().contains("SQ"));
    b.out.lines.clear();
    b.type("sq");
    CHECK(b.out.has("done"));
    CHECK(b.all<core::AddPolylineCommand>().size() + b.all<core::AddLineCommand>().size() >= 1);
    // The value of a command is not printed, as AutoCAD does not print it.
    CHECK_FALSE(b.out.has("nil"));
    CHECK_FALSE(b.proc.has_active_command());
    // Defined again: the same command runs the new function.
    b.type("(defun c:SQ () (princ \"second\") (princ))");
    b.out.lines.clear();
    b.type("SQ");
    CHECK(b.out.has("second"));
    // A name the program has is left to it.
    b.type("(defun c:LINE () (princ))");
    CHECK(b.out.has_part("not made a command"));
    CHECK(b.proc.registry().find("SQ") != nullptr);
}

TEST_CASE("A c: command asks the user with getpoint and PAUSE like a command does") {
    Bench b;
    b.type("(defun c:TWO () (setq a (getpoint \"First: \")) (setq b (getpoint a \"Second: \")) (command \"LINE\" a b \"\") (princ))");
    b.type("TWO");
    REQUIRE(b.proc.has_active_command());
    CHECK(b.proc.current_prompt() == "First: ");
    b.type("1,1");
    CHECK(b.proc.current_prompt() == "Second: ");
    b.type("4,5");
    CHECK_FALSE(b.proc.has_active_command());
    const auto lines = b.all<core::AddLineCommand>();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].a.x == 1.0);
    CHECK(lines[0].b.y == 5.0);
}

TEST_CASE("Esc ends the routine with Function cancelled, and *error* runs") {
    Bench b;
    b.type("(defun *error* (msg) (setq seen msg) (princ))");
    b.type("(setq p (getpoint \"Pick: \"))");
    REQUIRE(b.proc.has_active_command());
    b.proc.cancel();
    CHECK_FALSE(b.proc.has_active_command());
    CHECK(b.value("!seen") == "\"Function cancelled\"");
    // Without *error*: the message AutoCAD shows.
    b.type("(setq *error* nil)");
    b.type("(setq p (getpoint \"Pick: \"))");
    b.out.lines.clear();
    b.proc.cancel();
    CHECK(b.out.has("; error: Function cancelled"));
    // At PAUSE: the command is cancelled as well.
    b.type("(command \"LINE\" '(0 0) PAUSE)");
    REQUIRE(b.proc.has_active_command());
    b.proc.cancel();
    CHECK_FALSE(b.proc.has_active_command());
    CHECK(b.all<core::AddLineCommand>().empty());
}

TEST_CASE("*error* can run commands while Esc ends the routine") {
    Bench b;
    b.type("(defun *error* (msg) (command \"CIRCLE\" '(0 0) 1) (princ))");
    b.type("(getpoint \"Pick: \")");
    b.proc.cancel();
    CHECK(b.all<core::AddCircleCommand>().size() == 1);
    CHECK_FALSE(b.proc.has_active_command());
}

TEST_CASE("A long loop works in slices and Esc ends it") {
    Bench b;
    b.type("(progn (setq i 0) (while (< i 2000000000) (setq i (1+ i))))");
    REQUIRE(b.proc.has_active_command());
    CHECK(b.proc.busy()); // the window's timer calls pump() while it is
    b.proc.pump();
    CHECK(b.proc.busy());
    b.proc.cancel();
    CHECK_FALSE(b.proc.has_active_command());
    CHECK(b.out.has("; error: Function cancelled"));
    // The variables stay.
    CHECK(b.value("(> i 0)") == "T");
}

TEST_CASE("A loop that ends on its own finishes through pump") {
    Bench b;
    b.type("(progn (setq n 0) (repeat 3000000 (setq n (1+ n))) n)");
    REQUIRE(b.settle());
    CHECK(b.out.last() == "3000000");
    CHECK_FALSE(b.proc.has_active_command());
}

TEST_CASE("The wake call and the engine sync are asked for") {
    Bench b;
    int woken = 0;
    b.proc.set_wake([&] { ++woken; });
    int requested = 0;
    bool reached = false;
    b.proc.set_engine_sync([&] { ++requested; reached = false; }, [&] { return reached; });
    b.type("(progn (setq n 0) (repeat 3000000 (setq n (1+ n))) (command \"LINE\" \"0,0\" \"5,0\" \"\") (setq done T) (princ))");
    CHECK(woken >= 1);
    for (int i = 0; i < 100000 && requested == 0; ++i) {
        b.proc.pump();
    }
    REQUIRE(requested == 1);
    CHECK(b.proc.busy()); // waits for the engine to take in the line
    reached = true;
    b.proc.pump();
    CHECK_FALSE(b.proc.busy());
    CHECK_FALSE(b.proc.has_active_command());
    CHECK(b.value("!done") == "T");
}

TEST_CASE("load reads a file from a folder the program allows, and only there") {
    const fs::path dir = fs::temp_directory_path() / "musacad_lisp_host_test";
    fs::create_directories(dir);
    {
        std::ofstream f(dir / "tool.lsp");
        f << "(defun c:HELLO () (princ \"hello from file\") (princ))\n(setq loaded-value 99)\n";
    }
    Bench b;
    b.type("(load \"tool\")");
    CHECK(b.out.last() == "; error: LOAD failed: \"tool\"");
    b.proc.set_support_paths({dir.string()});
    b.type("(load \"tool\")");
    CHECK(b.value("!loaded-value") == "99");
    CHECK(b.proc.registry().contains("HELLO"));
    // An absolute path outside the allowed folders is not read.
    b.proc.set_support_paths({});
    b.out.lines.clear();
    b.type("(load \"" + (dir / "tool.lsp").string() + "\")");
    CHECK(b.out.has_part("APPLOAD"));
    // Compiled files are refused, with the reason.
    b.type("(load \"thing.fas\")");
    CHECK(b.out.has_part("compiled"));
    fs::remove_all(dir);
}

TEST_CASE("load reads a file in the local code page") {
    const fs::path dir = fs::temp_directory_path() / "musacad_lisp_host_latin1";
    fs::create_directories(dir);
    {
        std::ofstream f(dir / "latin.lsp", std::ios::binary);
        f << "(setq word \"caf\xE9\")\n";
    }
    Bench b;
    b.proc.set_support_paths({dir.string()});
    b.type("(load \"latin\")");
    CHECK(b.value("(strlen word)") == "4");
    fs::remove_all(dir);
}

TEST_CASE("APPLOAD asks for a file at the command line when there is no window, then loads it") {
    const fs::path dir = fs::temp_directory_path() / "musacad_lisp_host_appload";
    fs::create_directories(dir);
    {
        std::ofstream f(dir / "x.lsp");
        f << "(defun c:XCMD () (princ \"x ran\") (princ))\n";
    }
    Bench b;
    b.type("APPLOAD");
    REQUIRE(b.proc.has_active_command());
    CHECK(b.proc.current_prompt() == "Enter file name to load: ");
    b.type((dir / "x.lsp").string());
    CHECK(b.out.has("x.lsp successfully loaded."));
    CHECK(b.proc.registry().contains("XCMD"));
    // The folder the user chose is open for what the file loads next to it.
    fs::create_directories(dir);
    {
        std::ofstream f(dir / "y.lsp");
        f << "(setq from-y 1)\n";
    }
    b.type("(load \"y\")");
    CHECK(b.value("!from-y") == "1");
    // An empty answer cancels.
    b.type("APPLOAD");
    b.type("");
    CHECK(b.out.has("*Cancel*"));
    CHECK_FALSE(b.proc.has_active_command());
    fs::remove_all(dir);
}

TEST_CASE("A processor with no AutoLISP session has no expression handler") {
    Output out;
    CommandProcessor plain([](core::Command) {}, nullptr, out);
    CHECK_FALSE(plain.has_expression_handler());
}

TEST_CASE("A second routine cannot start inside a running one, and a new command cancels the routine") {
    Bench b;
    b.type("(setq p (getpoint \"Pick: \"))");
    REQUIRE(b.proc.has_active_command());
    b.proc.start_command("CIRCLE"); // a ribbon click: the routine is cancelled first
    CHECK(b.out.has("; error: Function cancelled"));
    CHECK(b.proc.has_active_command());
    CHECK(b.proc.current_prompt().find("center") != std::string::npos);
}

TEST_CASE("The history keeps what the user typed, not what a routine typed") {
    Bench b;
    b.type("(command \"CIRCLE\" '(0 0) 3)");
    REQUIRE(b.proc.history().size() == 1);
    CHECK(b.proc.history()[0] == "(command \"CIRCLE\" '(0 0) 3)");
}

TEST_CASE("Script entries: an expression is one entry, spaces and line ends in it included") {
    ScriptReader r("(setq a (+ 1\n 2)) LINE\n(princ \"x y\") ; note\nREGEN\n");
    const auto e1 = r.next(false);
    REQUIRE(e1);
    CHECK(e1->text == "(setq a (+ 1\n 2))");
    CHECK(e1->line == 1);
    CHECK(r.next(false)->text == "LINE");
    const auto e3 = r.next(false);
    REQUIRE(e3);
    CHECK(e3->text == "(princ \"x y\")");
    CHECK(e3->line == 3);
    // A parenthesis inside a string or a comment does not count.
    ScriptReader q("(princ \"(\") ; )\nREGEN");
    CHECK(q.next(false)->text == "(princ \"(\")");
    // Where the command takes text, it is text.
    ScriptReader t("(not lisp) here");
    CHECK(t.next(true)->text == "(not lisp) here");
}

TEST_CASE("Scripts run expressions, commands that PAUSE take the next entries, and errors stop the script") {
    ScriptRunner runner;
    Output out;
    std::vector<core::Command> sent;
    out.hear = [&](const std::string& l) { runner.note(l); };
    CommandProcessor proc([&](core::Command c) { sent.push_back(std::move(c)); }, nullptr, out);
    LispSession lisp(proc);
    const auto go = [&](const std::string& text) {
        runner.start("t.scr", text);
        for (int i = 0; i < 100000 && runner.step(proc); ++i) {
            proc.pump();
        }
    };

    go("(setq a 5)\n(command \"LINE\" '(0 0) '(10 0) \"\")\n(defun c:SQ () (command \"LINE\" '(0 0) PAUSE \"\"))\nSQ\n7,7\n(princ (+ a 1))\n");
    CHECK(runner.state() != ScriptRunner::State::Failed);
    const std::vector<std::string> lines = out.lines;
    CHECK(std::find(lines.begin(), lines.end(), "66") != lines.end());
    std::size_t count = 0;
    for (const core::Command& c : sent) {
        count += std::holds_alternative<core::AddLineCommand>(c) ? 1 : 0;
    }
    CHECK(count == 2);

    go("(car 5)\nREGEN\n");
    CHECK(runner.state() == ScriptRunner::State::Failed);
    CHECK(runner.error() == "t.scr, line 1: ; error: bad argument type: listp 5");
    runner.stop();

    // What a routine prints is not taken for a refusal.
    go("(princ \"Invalid selection\")\n");
    CHECK(runner.state() != ScriptRunner::State::Failed);
}

TEST_CASE("Without AutoLISP a script line that starts with ( is still refused") {
    ScriptRunner runner;
    Output out;
    CommandProcessor proc([](core::Command) {}, nullptr, out);
    runner.start("t.scr", "(setq a 1)\n");
    CHECK_FALSE(runner.step(proc));
    CHECK(runner.error() == "t.scr, line 1: AutoLISP expressions are not supported.");
}
