// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// `command`, `command-s` and `vl-cmdf`: the arguments are typed into a command, one entry each, as
// a script types them. The command is an ordinary one of the registry, held by the session (as
// MULTIPLE holds the one it repeats), so a click, a typed line, Esc and the prompt all work as
// they do for a command started by hand.

#include <algorithm>
#include <cctype>

#include "lisp_session_detail.hpp"
#include "musacad/command/sysvars.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/text/parse_double.hpp"
#include "musacad/lisp/printer.hpp"

namespace musacad::command {

using lisp::HostResult;
using lisp::Value;

namespace {
bool is_pause(const Value& v) { return v.is_string() && v.as_string() == "\\"; }

std::string upper(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

/// Gives echo and RAII-style restores: the prompts of the commands the routine runs are hidden
/// while CMDECHO is 0 and shown while the user is to answer.
struct EchoScope {
    CommandContext& ctx;
    explicit EchoScope(CommandContext& c) : ctx(c) { ctx.set_echo(cmdecho() != 0); }
    ~EchoScope() { ctx.set_echo(true); }
};

struct FeedingScope {
    bool& flag;
    explicit FeedingScope(bool& f) : flag(f) { flag = true; }
    ~FeedingScope() { flag = false; }
};
} // namespace

HostResult LispSession::call(std::string_view name, std::span<const Value> args) {
    if (routine_ == nullptr) {
        return HostResult::unsupported(); // nobody is there to type to or ask
    }
    if (name == "command" || name == "command-s" || name == "vl-cmdf") {
        return start_feed(args, name == "command-s", name == "vl-cmdf");
    }
    if (name == "initget") {
        return init_get(args);
    }
    if (name == "getpoint" || name == "getcorner" || name == "getdist" || name == "getangle" ||
        name == "getorient" || name == "getreal" || name == "getint" || name == "getstring" || name == "getkword") {
        return start_ask(name, args);
    }
    if (name == "alert") {
        if (args.size() != 1) {
            return HostResult::error(args.empty() ? "too few arguments" : "too many arguments");
        }
        flush_output();
        say(args[0].is_string() ? args[0].as_string() : lisp::print_value(args[0], false));
        return HostResult::done();
    }
    return HostResult::unsupported();
}

std::string LispSession::token_text(const Value& v, bool& ok) {
    ok = true;
    if (v.is_string()) {
        return v.as_string();
    }
    if (v.is_int()) {
        return std::to_string(v.as_int());
    }
    if (v.is_real()) {
        return core::format_double_g(v.as_real(), 15);
    }
    if (v.is_cons()) {
        std::vector<Value> items;
        if (lisp::list_to_vector(v, items) && (items.size() == 2 || items.size() == 3) &&
            std::all_of(items.begin(), items.end(), [](const Value& n) { return n.is_number(); })) {
            return core::format_double_g(items[0].number(), 15) + "," + core::format_double_g(items[1].number(), 15);
        }
    }
    ok = false;
    return {};
}

HostResult LispSession::start_feed(std::span<const Value> args, bool strict, bool answer_t) {
    feed_.reset();
    if (args.empty()) {
        // (command) alone is Esc for the command that is open.
        drop_command();
        return HostResult::done();
    }
    Feed f;
    f.strict = strict;
    f.answer_t = answer_t;
    for (const Value& v : args) {
        if (v.is_nil()) {
            continue; // nothing to type
        }
        bool ok = false;
        (void)token_text(v, ok);
        if (!ok && !is_pause(v)) {
            return HostResult::error("bad argument type: " + std::string(strict ? "command-s" : "command") + ": " +
                                     lisp::print_value(v, true));
        }
        f.tokens.push_back(v);
    }
    feed_ = std::move(f);
    return HostResult::wait();
}

bool LispSession::open_command(const std::string& name, std::string& problem) {
    std::unique_ptr<ICommand> cmd = ctx_->make_command(name);
    if (!cmd) {
        problem = "Unknown command \"" + upper(name) + "\".  Press F1 for help.";
        return false;
    }
    ctx_->echo("Command: " + cmd->name());
    sub_ = std::move(cmd);
    sub_->start(*ctx_);
    return true;
}

LispSession::Next LispSession::feed_step() {
    EchoScope echo(*ctx_);
    FeedingScope feeding(feeding_);
    mode_ = Mode::Command;
    Feed& f = *feed_;
    while (f.next < f.tokens.size()) {
        const Value& token = f.tokens[f.next];
        if (is_pause(token)) {
            ++f.next;
            if (f.strict) {
                drop_command();
                return Answer{{}, "PAUSE is not allowed in command-s", false};
            }
            if (!sub_ || cancelling_) {
                continue; // nothing stands there to answer
            }
            flush_output();
            mode_ = Mode::Pause;
            ctx_->set_echo(true); // the user is to read the prompt
            return std::nullopt;
        }
        bool ok = false;
        const std::string text = token_text(token, ok);
        ++f.next;
        if (!sub_) {
            if (text.empty()) {
                continue; // Enter with no command open
            }
            std::string problem;
            if (!open_command(text, problem)) {
                if (f.answer_t) {
                    return Answer{};
                }
                return Answer{{}, problem, false};
            }
        } else {
            proc_.feed_line(text); // typed into the command the way the user types it
        }
        if (sub_ && sub_->done()) {
            sub_.reset();
            // As in a script: each command asks for its own objects, and the drawing has to take
            // in what the last one did before the next one reads it.
            ctx_->submit(core::ClearSelectionCommand{true});
            ctx_->sync_engine();
            if (!cancelling_ && !ctx_->engine_current()) {
                mode_ = Mode::Sync;
                ctx_->wake();
                return std::nullopt;
            }
        }
    }
    if (f.strict && sub_) {
        drop_command(); // command-s does not leave a command open
    }
    const bool answer_t = f.answer_t;
    feed_.reset();
    return Answer{answer_t ? Value::symbol(interp_.symbols().t()) : Value{}, {}, false};
}

/// The user answered the command that PAUSE waits at.
void LispSession::command_input(const std::string& text) {
    if (!sub_) {
        mode_ = Mode::Command;
        proceed(feed_step());
        return;
    }
    const std::uint64_t refused = proc_.refusals();
    sub_->input(*ctx_, text);
    if (proc_.refusals() != refused) {
        return; // turned down: the command asks again, and the pause goes on
    }
    command_finished_one();
}

/// After input at PAUSE: stay if the command is still taking a selection, else go on with the
/// arguments that follow.
void LispSession::command_finished_one() {
    if (sub_ && !sub_->done() && sub_->in_selection_phase()) {
        return; // a pick adds to the selection; Enter ends the phase and the pause with it
    }
    if (sub_ && sub_->done()) {
        sub_.reset();
        ctx_->submit(core::ClearSelectionCommand{true});
        ctx_->sync_engine();
        if (!ctx_->engine_current()) {
            mode_ = Mode::Sync;
            ctx_->wake();
            return;
        }
    }
    mode_ = Mode::Command;
    proceed(feed_step());
}

} // namespace musacad::command
