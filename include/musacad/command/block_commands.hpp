// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "musacad/command/command.hpp"
#include "musacad/command/command_context.hpp"
#include "musacad/command/commands.hpp"

/// The Block Editor's commands that make a block dynamic, and RESETBLOCK.
namespace musacad::command {

/// BPARAMETER: `Enter parameter type [pOint/Linear/Rotation/Flip/Visibility/Delete]:`, then the
/// parameter's points; Name and Value set before the first of them.
class BlockParameterUiCommand final : public ICommand {
public:
    std::string name() const override { return "BPARAMETER"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override {
        return ask_ == Ask::Name || ask_ == Ask::Values || ask_ == Ask::DeleteName;
    }

private:
    enum class Ask : std::uint8_t {
        Type,
        First,
        Second,
        Angle,
        Name,
        ValueSet,
        Values,
        Step,
        Smallest,
        Largest,
        DeleteName
    };
    void ask(CommandContext& ctx, Ask what);
    void finish(CommandContext& ctx);
    Ask ask_ = Ask::Type;
    core::BlockParameter p_;
    bool done_ = false;
};

/// BACTION: `Select parameter:`, the kind of action, the stretch frame, `Select objects:`.
class BlockActionUiCommand final : public ICommand {
public:
    std::string name() const override { return "BACTION"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return ask_ == Ask::Parameter; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    enum class Ask : std::uint8_t { Parameter, Type, Multiplier, Offset, Corner1, Corner2, Objects, Spacing };
    void ask(CommandContext& ctx, Ask what);
    void chosen(CommandContext& ctx, core::BlockAction::Kind kind);
    void picked(CommandContext& ctx);
    void finish(CommandContext& ctx);
    Ask ask_ = Ask::Parameter;
    core::BlockParameter parameter_;
    core::BlockAction action_;
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// BVSTATE / -BVSTATE: the visibility states, in their window or at the command line.
class BlockStateUiCommand final : public ICommand {
public:
    explicit BlockStateUiCommand(bool typed) : typed_(typed) {}
    std::string name() const override { return typed_ ? "-BVSTATE" : "BVSTATE"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return ask_ != Ask::Option && ask_ != Ask::Start; }

private:
    enum class Ask : std::uint8_t { Option, NewName, Start, SetName, From, To, DeleteName };
    void list(CommandContext& ctx) const;
    void option(CommandContext& ctx);
    bool typed_;
    Ask ask_ = Ask::Option;
    core::BlockParameterCommand cmd_;
    bool done_ = false;
};

/// BVHIDE / BVSHOW: objects hidden or shown in the current visibility state, or in them all.
/// BVSHOW shows the hidden objects while it asks for them.
class BlockVisibilityUiCommand final : public ICommand {
public:
    explicit BlockVisibilityUiCommand(bool hide) : hide_(hide) {}
    std::string name() const override { return hide_ ? "BVHIDE" : "BVSHOW"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void picked(CommandContext& ctx);
    void restore(CommandContext& ctx);
    bool hide_;
    bool asking_ = false;
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// RESETBLOCK: the selected references of dynamic blocks go back to the block's own values.
class ResetBlockUiCommand final : public ICommand {
public:
    std::string name() const override { return "RESETBLOCK"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void finish(CommandContext& ctx);
    SelectObjectsPhase select_;
    bool done_ = false;
};

} // namespace musacad::command
