// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <string>

#include "musacad/command/command.hpp"
#include "musacad/command/command_context.hpp"
#include "musacad/core/command.hpp"

/// COMPARE and the steps through its changes (#178).
namespace musacad::command {

/// COMPARE: `Enter drawing to compare with (~ for the file dialog):`, then
/// `Press Enter to compare or [Tolerance/tEXt/Hatches/Layers]:`.
class CompareUiCommand final : public ICommand {
public:
    std::string name() const override { return "COMPARE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return ask_ == Ask::Drawing || ask_ == Ask::Layers; }

private:
    enum class Ask : std::uint8_t { Drawing, Option, Tolerance, Text, Hatches, Layers };
    void ask(CommandContext& ctx, Ask what);
    Ask ask_ = Ask::Drawing;
    core::CompareCommand compare_;
    bool done_ = false;
};

/// COMPARENEXT, COMPAREPREV: the view of the change after or before the one in view.
class CompareStepUiCommand final : public ICommand {
public:
    explicit CompareStepUiCommand(bool next) : next_(next) {}
    std::string name() const override { return next_ ? "COMPARENEXT" : "COMPAREPREV"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext&, const std::string&) override {}
    void cancel(CommandContext&) override {}
    bool done() const override { return true; }

private:
    bool next_;
};

} // namespace musacad::command
