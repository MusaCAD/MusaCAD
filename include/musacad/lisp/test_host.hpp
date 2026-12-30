// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <deque>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "musacad/lisp/host.hpp"

namespace musacad::lisp {

/// A host that keeps everything in memory, for the tests and for trying the interpreter without a
/// drawing: output goes to a string, system variables to a map, `load` reads from a map of files.
/// The functions that ask the user answer from a queue, or make the interpreter wait when the
/// queue is empty. `command` is recorded and returns nil. The other drawing functions are
/// unsupported, as in a host that has not implemented them.
class TestHost : public Host {
public:
    std::string output;                           ///< all that was written
    std::map<std::string, Value> variables;       ///< system variables, by upper case name
    std::set<std::string> read_only_variables;    ///< setvar of these is refused
    std::map<std::string, std::string> files;     ///< path -> text, for `load`
    std::vector<std::string> defined_commands;    ///< from `(defun c:NAME ...)`
    std::deque<Value> answers;                    ///< what the next get... functions return
    /// Every call of a host function, in order: its name and its arguments.
    std::vector<std::pair<std::string, std::vector<Value>>> calls;

    void write(std::string_view text) override;
    std::optional<Value> getvar(std::string_view name) override;
    bool setvar(std::string_view name, const Value& value) override;
    HostResult call(std::string_view name, std::span<const Value> args) override;
    std::optional<std::string> find_file(std::string_view name) override;
    std::optional<std::string> read_file(std::string_view path) override;
    void command_defined(std::string_view name) override;
};

} // namespace musacad::lisp
