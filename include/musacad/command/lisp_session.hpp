// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "musacad/command/command_processor.hpp"
#include "musacad/lisp/interpreter.hpp"

namespace musacad::command {

class LispRoutine;

/// AutoLISP in the command line: the interpreter of src/lisp joined to a CommandProcessor.
///
/// A typed expression, a command made with `(defun c:NAME ...)` and APPLOAD each run as a
/// LispRoutine, which is an ordinary active command to the processor. That keeps the window,
/// Esc, the prompt and the undo group working as they do for any command. The routine owns the
/// interpreter's run: it goes on in time slices (ICommand::pump), stops at `getpoint` and
/// friends and at PAUSE (the user's next input is the answer), and runs the commands that
/// `command` names as commands of its own (the way MULTIPLE does), so they take what the user
/// or a script types. The whole run is one undo step.
///
/// The session is the interpreter's Host: system variables, output, files and the functions
/// that need the user. One session belongs to one processor.
class LispSession final : public lisp::Host, public ExpressionHandler {
public:
    explicit LispSession(CommandProcessor& processor);
    ~LispSession() override;
    LispSession(const LispSession&) = delete;
    LispSession& operator=(const LispSession&) = delete;

    // ---- ExpressionHandler ----
    [[nodiscard]] bool is_expression(const std::string& line) const override;
    [[nodiscard]] bool is_open(const std::string& line) const override;
    [[nodiscard]] std::unique_ptr<ICommand> expression_command(const std::string& line) override;
    [[nodiscard]] std::optional<std::string> expression_value(const std::string& line) override;

    [[nodiscard]] lisp::Interpreter& interpreter() noexcept { return interp_; }

    /// A folder whose AutoLISP files a routine may read: where APPLOAD loaded from, or where the
    /// script in hand lives.
    void allow_folder(const std::filesystem::path& folder);

    // ---- lisp::Host ----
    void write(std::string_view text) override;
    [[nodiscard]] std::optional<lisp::Value> getvar(std::string_view name) override;
    bool setvar(std::string_view name, const lisp::Value& value) override;
    lisp::HostResult call(std::string_view name, std::span<const lisp::Value> args) override;
    [[nodiscard]] std::optional<std::string> find_file(std::string_view name) override;
    [[nodiscard]] std::optional<std::string> read_file(std::string_view path) override;
    [[nodiscard]] bool allow_file(std::string_view path, lisp::FileMode mode) override;
    void command_defined(std::string_view name) override;

private:
    friend class LispRoutine;

    /// What the routine is doing.
    enum class Mode : std::uint8_t {
        Idle,    ///< no routine
        More,    ///< a typed expression with open parentheses: the next line goes on with it
        File,    ///< APPLOAD asks which file
        Run,     ///< the interpreter has more to do: pump() goes on
        Ask,     ///< a get... function waits for the user
        Command, ///< `command` is feeding a command: it has more to feed
        Pause,   ///< `command` stands at PAUSE: the user's next input goes to the command
        Sync,    ///< waiting for the drawing engine to take in what a command did
        Tail,    ///< the routine is over and the command it started is still open
    };

    /// One call of `command`, `command-s` or `vl-cmdf`.
    struct Feed {
        std::vector<lisp::Value> tokens;
        std::size_t next = 0;
        bool strict = false;  ///< command-s: no PAUSE, an unfinished command is cancelled
        bool answer_t = false; ///< vl-cmdf answers T when it all went in
    };

    /// One call of a get... function.
    struct Ask {
        enum class Kind : std::uint8_t { Point, Corner, Dist, Angle, Orient, Real, Int, String, Kword };
        Kind kind = Kind::Point;
        std::string prompt;
        std::optional<core::Vec2> base;
        std::optional<core::Vec2> first; ///< getdist, getangle: the first of two points
        bool cr = false;                 ///< getstring: spaces are allowed
        int bits = 0;                    ///< initget
        std::vector<std::pair<std::string, std::string>> keywords; ///< as typed, and as returned
        std::vector<std::size_t> required; ///< how much of each keyword has to be typed
    };

    /// The answer a host function waits for, once it has one.
    struct Answer {
        lisp::Value value;
        std::optional<std::string> error;
        bool cancel = false;
    };
    /// Nothing: the routine waits for the user, the engine or the clock.
    using Next = std::optional<Answer>;

    // The routine's life (lisp_session.cpp).
    void routine_start(LispRoutine& r, CommandContext& ctx);
    void routine_input(LispRoutine& r, CommandContext& ctx, const std::string& text);
    void routine_cancel(LispRoutine& r, CommandContext& ctx);
    void routine_pump(LispRoutine& r, CommandContext& ctx);
    void routine_gone(LispRoutine& r) noexcept;
    [[nodiscard]] bool routine_busy() const noexcept { return mode_ == Mode::Run || mode_ == Mode::Sync; }
    void run_text(const std::string& text);
    void more_prompt(int open);
    void drive(lisp::Status st);
    void proceed(const Next& n);
    lisp::Status resume_with(const Answer& a);
    lisp::Status run_slice();
    void after_sub_input();
    void finish(bool ok);
    void end_routine();
    void flush_output();
    void say(const std::string& line);
    void begin_load_prompt();
    void load_chosen(const std::string& path);

    // `command` (lisp_commands.cpp).
    lisp::HostResult start_feed(std::span<const lisp::Value> args, bool strict, bool answer_t);
    Next feed_step();
    void command_input(const std::string& text);
    void command_finished_one();
    bool open_command(const std::string& name, std::string& problem);
    void drop_command();
    [[nodiscard]] static std::string token_text(const lisp::Value& v, bool& ok);

    // get... and initget (lisp_input.cpp).
    lisp::HostResult start_ask(std::string_view name, std::span<const lisp::Value> args);
    lisp::HostResult init_get(std::span<const lisp::Value> args);
    Next ask_step();
    void ask_input(const std::string& text);
    void ask_again(const std::string& complaint);
    [[nodiscard]] std::optional<std::string> keyword_for(const std::string& typed) const;

    // System variables (lisp_variables.cpp).
    [[nodiscard]] std::optional<lisp::Value> generic_getvar(const std::string& name);
    bool generic_setvar(const std::string& name, const lisp::Value& value);
    [[nodiscard]] std::optional<lisp::Value> units_getvar(const std::string& name) const;
    bool units_setvar(const std::string& name, const lisp::Value& value);

    // Files (lisp_files.cpp).
    [[nodiscard]] bool under_allowed_folder(const std::filesystem::path& path) const;
    [[nodiscard]] std::vector<std::filesystem::path> roots() const;

    CommandProcessor& proc_;
    lisp::Interpreter interp_;
    std::vector<std::filesystem::path> allowed_;
    std::vector<std::string> defined_;

    LispRoutine* routine_ = nullptr;
    CommandContext* ctx_ = nullptr;
    Mode mode_ = Mode::Idle;
    std::string output_; ///< what princ wrote since the last line end
    bool fresh_ = true;  ///< the line is empty and nothing has been asked of it yet
    std::string pending_text_; ///< a typed expression still open
    bool echo_result_ = false;
    bool is_load_ = false;
    std::string load_path_;

    std::unique_ptr<ICommand> sub_; ///< the command `command` started
    std::optional<Feed> feed_;
    bool feeding_ = false; ///< the session itself types: not the user
    bool cancelling_ = false;

    std::optional<Ask> ask_;
    int init_bits_ = 0;
    std::string init_keywords_;

    std::map<std::string, lisp::Value> user_vars_; ///< USERI1, USERR3, USERS5 ...
    std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
};

} // namespace musacad::command
