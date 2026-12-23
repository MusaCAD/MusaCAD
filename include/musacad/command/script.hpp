// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace musacad::command {

class CommandProcessor;

/// Reads a command script (.scr): what would be typed at the command line. A space or a line
/// end is Enter, except where the command takes text (the rest of the line is the text). A
/// line that starts with `;` is a comment. "Double quotes" keep a name with spaces together.
class ScriptReader {
public:
    struct Entry {
        std::string text; ///< "" is Enter alone
        int line = 0;     ///< the line it is on, from 1
    };

    explicit ScriptReader(std::string text);
    /// The next thing typed, or nothing at the end. `free_text`: the command takes text.
    [[nodiscard]] std::optional<Entry> next(bool free_text);
    void rewind() noexcept;
    [[nodiscard]] int line() const noexcept { return line_; }

private:
    std::string text_;
    std::size_t pos_ = 0;
    int line_ = 1;
    bool line_start_ = true;
};

/// True for a message by which a command turns down what was typed ("Invalid option
/// keyword.", "Requires ...", "Unknown command ..."): a script stops there.
[[nodiscard]] bool is_rejection(std::string_view message);

/// Runs a script through a CommandProcessor, one entry at a time. The host lets the engine
/// catch up between steps; DELAY, RSCRIPT, RESUME and SCRIPT reach it through the host.
class ScriptRunner {
public:
    enum class State { Idle, Running, Paused, Failed };

    void start(std::string name, std::string text);
    /// Types the next entry. False when there is no more to type now.
    bool step(CommandProcessor& processor);
    /// Escape, or an error: RESUME goes on from the next entry.
    void pause() noexcept;
    bool resume() noexcept;
    /// RSCRIPT: from the top. False when no script has run.
    bool restart() noexcept;
    void stop() noexcept { state_ = State::Idle; }
    /// Something said during the last step, by a command or the drawing engine.
    void note(std::string_view message);
    void fail(std::string message);

    [[nodiscard]] State state() const noexcept { return state_; }
    [[nodiscard]] bool running() const noexcept { return state_ == State::Running; }
    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    /// The line of the last entry typed.
    [[nodiscard]] int line() const noexcept { return last_line_; }
    /// "setup.scr, line 12: Unknown command "FOO"."
    [[nodiscard]] const std::string& error() const noexcept { return error_; }

private:
    std::string name_;
    std::optional<ScriptReader> reader_;
    State state_ = State::Idle;
    int last_line_ = 0;
    std::string error_;
};

} // namespace musacad::command
