// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <string>
#include <utility>

#include "musacad/command/command.hpp"
#include "musacad/command/command_context.hpp"
#include "musacad/command/commands.hpp"
#include "musacad/core/command.hpp"

/// The parametric commands: constraints between objects, dimensions that drive them and the
/// parameters behind their values (#70).
namespace musacad::command {

/// GEOMCONSTRAINT, GCPARALLEL and the others: the objects or points of one constraint.
/// DIMCONSTRAINT, DCLINEAR and the others: what it measures, where its dimension goes and its
/// value.
class ConstraintUiCommand final : public ICommand {
public:
    enum class Start : std::uint8_t { Constraint, AskGeometric, AskDimensional };
    ConstraintUiCommand(std::string name, core::ConstraintKind kind, bool either = false)
        : name_(std::move(name)), kind_(kind), either_(either) {}
    ConstraintUiCommand(std::string name, Start start) : name_(std::move(name)), start_(start) {}
    std::string name() const override { return name_; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return ask_ == Ask::Value; }

private:
    enum class Ask : std::uint8_t { Kind, Pick, Place, Value };
    void next(CommandContext& ctx);
    void submit(CommandContext& ctx, const std::string& value);
    [[nodiscard]] std::size_t wanted() const;
    std::string name_;
    core::ConstraintKind kind_ = core::ConstraintKind::Coincident;
    bool either_ = false;
    Start start_ = Start::Constraint;
    Ask ask_ = Ask::Pick;
    bool points_ = false; ///< picking points, not objects
    core::AddConstraintCommand made_;
    bool done_ = false;
};

/// AUTOCONSTRAIN and DELCONSTRAINT: `Select objects:`, then done.
class ConstraintSelectionCommand final : public ICommand {
public:
    explicit ConstraintSelectionCommand(bool remove) : remove_(remove) {}
    std::string name() const override { return remove_ ? "DELCONSTRAINT" : "AUTOCONSTRAIN"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool in_selection_phase() const override { return !done_ && select_.active(); }
    bool selection_removing() const override { return select_.removing(); }
    void selection_gesture(CommandContext& ctx) override;

private:
    void finish(CommandContext& ctx);
    bool remove_;
    SelectObjectsPhase select_;
    bool done_ = false;
};

/// CONSTRAINTBAR: the marks of the geometric constraints, shown or hidden.
class ConstraintBarCommand final : public ICommand {
public:
    std::string name() const override { return "CONSTRAINTBAR"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }

private:
    bool done_ = false;
};

/// -PARAMETERS: the parameters at the command line.
class ParametersUiCommand final : public ICommand {
public:
    std::string name() const override { return "-PARAMETERS"; }
    void start(CommandContext& ctx) override;
    void input(CommandContext& ctx, const std::string& text) override;
    void cancel(CommandContext& ctx) override;
    bool done() const override { return done_; }
    bool free_text() const override { return ask_ != Ask::Option; }

private:
    enum class Ask : std::uint8_t { Option, Name, Text };
    enum class Op : std::uint8_t { New, Edit, Rename, Delete };
    Ask ask_ = Ask::Option;
    Op op_ = Op::New;
    std::string parameter_;
    bool done_ = false;
};

} // namespace musacad::command
