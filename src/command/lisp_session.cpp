// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// AutoLISP at the command line: the routine (an active command that runs the interpreter in time
// slices), what a typed expression prints, `defun c:NAME` and APPLOAD. The functions that need
// the drawing or the user are in lisp_commands.cpp, lisp_input.cpp, lisp_variables.cpp and
// lisp_files.cpp.

#include "musacad/command/lisp_session.hpp"

#include <algorithm>
#include <cctype>

#include "lisp_session_detail.hpp"
#include "musacad/command/command.hpp"
#include "musacad/core/text/parse_double.hpp"
#include "musacad/lisp/printer.hpp"
#include "musacad/lisp/reader.hpp"

namespace musacad::command {

using lisp::Status;

namespace {
constexpr std::uint64_t kSliceSteps = 4000; ///< evaluation steps between two looks at the clock
constexpr std::chrono::milliseconds kSliceTime{8};

std::string trimmed(const std::string& s) {
    std::size_t a = 0;
    std::size_t b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) {
        ++a;
    }
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) {
        --b;
    }
    return s.substr(a, b - a);
}
} // namespace

// ---------------------------------------------------------------------------
// The command the processor sees
// ---------------------------------------------------------------------------

LispRoutine::~LispRoutine() {
    if (session_ != nullptr) {
        session_->routine_gone(*this);
    }
}

std::string LispRoutine::name() const {
    switch (kind_) {
    case Kind::Command: return arg_;
    case Kind::Load: return "APPLOAD";
    case Kind::Expression: break;
    }
    return "LISP";
}

void LispRoutine::start(CommandContext& ctx) {
    if (session_ != nullptr) {
        session_->routine_start(*this, ctx);
    } else {
        done_ = true;
    }
}
void LispRoutine::input(CommandContext& ctx, const std::string& text) {
    if (session_ != nullptr) {
        session_->routine_input(*this, ctx, text);
    }
}
void LispRoutine::cancel(CommandContext& ctx) {
    if (session_ != nullptr) {
        session_->routine_cancel(*this, ctx);
    }
    done_ = true;
}
void LispRoutine::pump(CommandContext& ctx) {
    if (session_ != nullptr) {
        session_->routine_pump(*this, ctx);
    }
}
bool LispRoutine::busy() const { return !done_ && session_ != nullptr && session_->routine_ == this && session_->routine_busy(); }

/// The command the routine has open (`command` made it), if this routine is the one running.
ICommand* LispRoutine::open_command() const {
    return session_ != nullptr && session_->routine_ == this ? session_->sub_.get() : nullptr;
}

bool LispRoutine::free_text() const {
    if (session_ == nullptr || session_->routine_ != this) {
        return false;
    }
    if (session_->sub_) {
        return session_->sub_->free_text();
    }
    if (session_->mode_ == LispSession::Mode::More) {
        return true; // the lines of an expression typed in pieces: spaces are spaces
    }
    return session_->mode_ == LispSession::Mode::Ask && session_->ask_ && session_->ask_->cr &&
           session_->ask_->kind == LispSession::Ask::Kind::String;
}
bool LispRoutine::wants_selection() const {
    const ICommand* c = open_command();
    return c != nullptr && c->wants_selection();
}
bool LispRoutine::wants_freehand() const {
    const ICommand* c = open_command();
    return c != nullptr && c->wants_freehand();
}
bool LispRoutine::in_selection_phase() const {
    const ICommand* c = open_command();
    return c != nullptr && c->in_selection_phase();
}
bool LispRoutine::selection_removing() const {
    const ICommand* c = open_command();
    return c != nullptr && c->selection_removing();
}
void LispRoutine::hover(CommandContext& ctx, std::optional<core::EntityKind> kind) {
    if (ICommand* c = open_command()) {
        c->hover(ctx, kind);
    }
}
void LispRoutine::freehand(CommandContext& ctx, const std::vector<core::Vec2>& path) {
    if (ICommand* c = open_command()) {
        c->freehand(ctx, path);
        session_->after_sub_input();
    }
}
void LispRoutine::selection_gesture(CommandContext& ctx) {
    if (ICommand* c = open_command()) {
        c->selection_gesture(ctx);
        session_->after_sub_input();
    }
}

// ---------------------------------------------------------------------------
// The session
// ---------------------------------------------------------------------------

LispSession::LispSession(CommandProcessor& processor) : proc_(processor), interp_(*this) {
    // PAUSE is the string a command takes as "the user answers here".
    interp_.set("PAUSE", lisp::Value::string("\\"));
    proc_.set_expression_handler(this);
    // APPLOAD, as a command like the others (a ribbon button, the command search).
    (void)proc_.registry().register_external_command(
        CommandInfo{"APPLOAD", "", "", "Load an AutoLISP file."},
        [this] { return std::make_unique<LispRoutine>(*this, LispRoutine::Kind::Load, std::string()); });
}

LispSession::~LispSession() {
    proc_.set_expression_handler(nullptr);
    if (routine_ != nullptr) {
        routine_->session_ = nullptr; // the processor may still hold it: it is over
        routine_->done_ = true;
        routine_ = nullptr;
    }
}

bool LispSession::is_expression(const std::string& line) const {
    const std::string t = trimmed(line);
    return t.starts_with('(') || (t.size() > 1 && t.front() == '!' && !std::isspace(static_cast<unsigned char>(t[1])));
}

bool LispSession::is_open(const std::string& line) const { return lisp::open_lists(trimmed(line)) != 0; }

std::unique_ptr<ICommand> LispSession::expression_command(const std::string& line) {
    return std::make_unique<LispRoutine>(*this, LispRoutine::Kind::Expression, line);
}

std::optional<std::string> LispSession::expression_value(const std::string& line) {
    if (routine_ != nullptr) {
        proc_.echo("Cannot evaluate an expression while a routine waits for its answer.");
        return std::nullopt;
    }
    std::string text = line;
    if (text.starts_with('!')) {
        text.erase(0, 1);
    }
    ctx_ = &proc_; // for the variables, which are read through their commands
    const Status st = interp_.eval_text(text);
    ctx_ = nullptr;
    flush_output();
    if (st == Status::Waiting) {
        interp_.reset();
        proc_.echo("Cannot ask for input in an expression typed inside a command.");
        return std::nullopt;
    }
    if (st != Status::Done) {
        return std::nullopt; // the error is on the command line
    }
    const lisp::Value& v = interp_.result();
    if (v.is_int()) {
        return std::to_string(v.as_int());
    }
    if (v.is_real()) {
        return core::format_double_g(v.as_real(), 15);
    }
    if (v.is_string()) {
        return v.as_string();
    }
    bool ok = false;
    const std::string point = token_text(v, ok);
    if (ok && v.is_cons()) {
        return point;
    }
    if (!v.is_nil()) {
        proc_.echo("Cannot use " + lisp::echo_text(v) + " as an answer.");
    }
    return std::nullopt;
}

void LispSession::say(const std::string& line) { proc_.print(line); }

void LispSession::flush_output() {
    if (!output_.empty()) {
        say(output_);
        output_.clear();
    }
    fresh_ = true;
}

void LispSession::write(std::string_view text) {
    for (const char c : text) {
        if (c != '\n') {
            output_ += c;
            fresh_ = false;
        } else if (!output_.empty()) {
            say(output_);
            output_.clear();
            fresh_ = true;
        } else if (fresh_) {
            fresh_ = false; // the line the typed expression was on has ended already
        } else {
            say({});
        }
    }
}

void LispSession::command_defined(std::string_view name) {
    const std::string key(name);
    if (std::find(defined_.begin(), defined_.end(), key) != defined_.end()) {
        return; // typed again: the command already calls the new definition
    }
    const bool made = proc_.registry().register_external_command(
        CommandInfo{key, "", "", "AutoLISP command C:" + key + "."},
        [this, key] { return std::make_unique<LispRoutine>(*this, LispRoutine::Kind::Command, key); });
    if (made) {
        defined_.push_back(key);
    } else {
        // The name of a command Musa CAD has (or of a module's): the program's own stays.
        write("; C:" + key + " is not made a command: there is a command " + key + " already.\n");
    }
}

// ---------------------------------------------------------------------------
// A routine's life
// ---------------------------------------------------------------------------

void LispSession::routine_start(LispRoutine& r, CommandContext& ctx) {
    if (routine_ != nullptr && routine_ != &r) {
        ctx.echo("Cannot start an AutoLISP routine inside another one.");
        r.done_ = true;
        return;
    }
    routine_ = &r;
    ctx_ = &ctx;
    mode_ = Mode::Idle;
    sub_.reset();
    feed_.reset();
    ask_.reset();
    cancelling_ = false;
    fresh_ = true;
    ctx.hold_group(true);
    echo_result_ = r.kind_ == LispRoutine::Kind::Expression;
    is_load_ = r.kind_ == LispRoutine::Kind::Load;
    switch (r.kind_) {
    case LispRoutine::Kind::Expression: {
        std::string text = r.arg_;
        if (text.starts_with('!')) {
            text.erase(0, 1); // !name: the value of name
        }
        const int open = lisp::open_lists(text);
        if (open != 0) {
            pending_text_ = std::move(text);
            more_prompt(open);
            return;
        }
        run_text(text);
        return;
    }
    case LispRoutine::Kind::Command: run_text("(C:" + r.arg_ + ")"); return;
    case LispRoutine::Kind::Load: begin_load_prompt(); return;
    }
}

void LispSession::more_prompt(int open) {
    mode_ = Mode::More;
    ctx_->set_prompt((open > 0 ? std::to_string(open) : std::string()) + "> ");
}

void LispSession::run_text(const std::string& text) {
    interp_.begin_text(text);
    if (interp_.status() == Status::Error) {
        write("; error: " + interp_.error_message() + "\n");
        finish(false);
        return;
    }
    mode_ = Mode::Run;
    drive(run_slice());
}

Status LispSession::run_slice() {
    const auto until = std::chrono::steady_clock::now() + kSliceTime;
    Status st;
    do {
        st = interp_.run(kSliceSteps);
    } while (st == Status::Running && std::chrono::steady_clock::now() < until);
    return st;
}

Status LispSession::resume_with(const Answer& a) {
    if (a.cancel) {
        return interp_.resume_cancel(kSliceSteps);
    }
    if (a.error) {
        return interp_.resume_error(*a.error, kSliceSteps);
    }
    return interp_.resume(a.value, kSliceSteps);
}

void LispSession::proceed(const Next& n) {
    if (n) {
        drive(resume_with(*n));
    }
}

void LispSession::drive(Status st) {
    for (;;) {
        switch (st) {
        case Status::Running:
            mode_ = Mode::Run;
            ctx_->wake();
            return;
        case Status::Waiting: {
            flush_output();
            Next n;
            if (feed_) {
                n = feed_step();
            } else if (ask_) {
                n = ask_step();
            } else {
                n = Answer{{}, "input is not available here", false};
            }
            if (!n) {
                return; // parked: the user, the engine or the clock goes on
            }
            st = resume_with(*n);
            continue;
        }
        case Status::Done: finish(true); return;
        case Status::Error:
        case Status::Idle: finish(false); return;
        }
    }
}

void LispSession::finish(bool ok) {
    if (ok && echo_result_) {
        write(lisp::echo_text(interp_.result()));
    }
    flush_output();
    if (ok && is_load_) {
        say(std::filesystem::path(load_path_).filename().string() + " successfully loaded.");
    }
    ctx_->set_echo(true);
    ctx_->clear_preview();
    ask_.reset();
    feed_.reset();
    if (sub_ && !sub_->done() && !cancelling_) {
        mode_ = Mode::Tail; // a command the routine left open: what is typed goes on with it
        return;
    }
    end_routine();
}

void LispSession::end_routine() {
    sub_.reset();
    feed_.reset();
    ask_.reset();
    mode_ = Mode::Idle; // initget stays for the next get...: it can be a line of its own
    if (routine_ != nullptr) {
        routine_->done_ = true;
    }
}

void LispSession::routine_gone(LispRoutine& r) noexcept {
    if (routine_ != &r) {
        return;
    }
    routine_ = nullptr;
    ctx_ = nullptr;
    sub_.reset();
    feed_.reset();
    ask_.reset();
    mode_ = Mode::Idle;
    if (interp_.status() == Status::Running || interp_.status() == Status::Waiting) {
        interp_.reset();
    }
}

void LispSession::routine_input(LispRoutine& r, CommandContext& ctx, const std::string& text) {
    if (routine_ != &r) {
        return;
    }
    ctx_ = &ctx;
    switch (mode_) {
    case Mode::More: {
        pending_text_ += "\n" + text;
        const int open = lisp::open_lists(pending_text_);
        if (open != 0) {
            more_prompt(open); // an empty line does not end it, as in AutoCAD
        } else {
            run_text(pending_text_);
        }
        return;
    }
    case Mode::File: {
        const std::string name = trimmed(text);
        if (name.empty()) {
            ctx.echo("*Cancel*");
            end_routine();
            return;
        }
        ScriptHost* host = ctx.view() != nullptr ? ctx.view()->script_host() : nullptr;
        load_chosen(host != nullptr && host->scripted() ? host->script_path(name) : name);
        return;
    }
    case Mode::Ask: ask_input(text); return;
    case Mode::Pause: command_input(text); return;
    case Mode::Tail:
        if (sub_) {
            sub_->input(ctx, text);
            after_sub_input();
        }
        return;
    case Mode::Command:
        if (feeding_ && sub_) {
            sub_->input(ctx, text);
        }
        return;
    case Mode::Idle:
    case Mode::Run:
    case Mode::Sync: return; // typed ahead of the routine: dropped
    }
}

/// The user or a script gave the open command something; it may have ended.
void LispSession::after_sub_input() {
    if (mode_ == Mode::Tail) {
        if (sub_ && sub_->done()) {
            sub_.reset();
            end_routine();
        }
    } else if (mode_ == Mode::Pause) {
        command_finished_one();
    }
}

void LispSession::routine_pump(LispRoutine& r, CommandContext& ctx) {
    if (routine_ != &r) {
        return;
    }
    ctx_ = &ctx;
    if (mode_ == Mode::Run) {
        drive(run_slice());
    } else if (mode_ == Mode::Sync) {
        if (ctx.engine_current()) {
            mode_ = Mode::Command;
            proceed(feed_step());
        } else {
            ctx.wake();
        }
    }
}

void LispSession::routine_cancel(LispRoutine& r, CommandContext& ctx) {
    if (routine_ != &r || r.done_) {
        r.done_ = true;
        return;
    }
    ctx_ = &ctx;
    cancelling_ = true;
    const Mode was = mode_;
    drop_command();
    feed_.reset();
    ask_.reset();
    ctx.set_echo(true);
    ctx.clear_preview();
    output_.clear();
    if (was == Mode::Run || was == Mode::Ask || was == Mode::Command || was == Mode::Pause || was == Mode::Sync) {
        // The routine ends with "Function cancelled", and `*error*` runs. What it asks for in
        // there (a command, an answer) is not waited for.
        Status st = interp_.status();
        if (st == Status::Running) {
            interp_.request_cancel();
            st = interp_.run(0);
        } else if (st == Status::Waiting) {
            st = interp_.resume_cancel();
        }
        drive(st);
    } else if (was == Mode::More || was == Mode::File) {
        ctx.echo("*Cancel*");
    }
    cancelling_ = false;
    end_routine();
}

void LispSession::drop_command() {
    if (sub_) {
        if (!sub_->done() && ctx_ != nullptr) {
            sub_->cancel(*ctx_);
        }
        sub_.reset();
    }
}

// ---------------------------------------------------------------------------
// APPLOAD
// ---------------------------------------------------------------------------

void LispSession::begin_load_prompt() {
    ScriptHost* host = ctx_->view() != nullptr ? ctx_->view()->script_host() : nullptr;
    const bool window = ctx_->view() != nullptr && (host == nullptr || !host->scripted());
    if (window) {
        const std::string path = ctx_->view()->open_file_dialog("AutoLISP files (*.lsp *.mnl);;All files (*)");
        if (path.empty()) {
            ctx_->echo("*Cancel*");
            end_routine();
            return;
        }
        load_chosen(path);
        return;
    }
    mode_ = Mode::File;
    ctx_->set_prompt("Enter file name to load: ");
}

void LispSession::load_chosen(const std::string& path) {
    allow_folder(std::filesystem::path(path).parent_path()); // the user chose this file
    load_path_ = path;
    std::string quoted;
    for (const char c : path) {
        if (c == '\\' || c == '"') {
            quoted += '\\';
        }
        quoted += c;
    }
    run_text("(load \"" + quoted + "\")");
}

} // namespace musacad::command
