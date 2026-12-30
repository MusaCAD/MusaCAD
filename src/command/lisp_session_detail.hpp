// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>

#include "musacad/command/command.hpp"
#include "musacad/command/lisp_session.hpp"

namespace musacad::command {

/// What the processor holds while AutoLISP runs: an ordinary command whose work is all in the
/// LispSession. Three kinds: a typed expression, a command made by `(defun c:NAME ...)`, and APPLOAD.
class LispRoutine final : public ICommand {
public:
    enum class Kind : std::uint8_t { Expression, Command, Load };

    LispRoutine(LispSession& session, Kind kind, std::string arg)
        : session_(&session), kind_(kind), arg_(std::move(arg)) {}
    ~LispRoutine() override;
    LispRoutine(const LispRoutine&) = delete;
    LispRoutine& operator=(const LispRoutine&) = delete;

    [[nodiscard]] std::string name() const override;
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    [[nodiscard]] bool done() const override { return done_; }
    [[nodiscard]] bool busy() const override;
    void pump(CommandContext& ctx) override;
    [[nodiscard]] bool free_text() const override;
    [[nodiscard]] bool wants_selection() const override;
    [[nodiscard]] bool wants_freehand() const override;
    [[nodiscard]] bool in_selection_phase() const override;
    [[nodiscard]] bool selection_removing() const override;
    void hover(CommandContext& ctx, std::optional<core::EntityKind> kind) override;
    void freehand(CommandContext& ctx, const std::vector<core::Vec2>& path) override;
    void selection_gesture(CommandContext& ctx) override;

private:
    friend class LispSession;
    [[nodiscard]] ICommand* open_command() const;
    LispSession* session_; ///< null when the session went first (the window closing)
    Kind kind_;
    std::string arg_; ///< the expression, the command's name
    bool done_ = false;
};

} // namespace musacad::command
