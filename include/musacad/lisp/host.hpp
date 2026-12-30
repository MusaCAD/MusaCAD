// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "musacad/lisp/value.hpp"

namespace musacad::lisp {

// The door between the interpreter and everything outside it. The interpreter has no Qt and no
// drawing in it: whatever a routine does to the world (print, ask the user, read a system
// variable, change an object, open a file) goes through a Host. The drawing side implements one
// later; the tests use TestHost.

/// What a host function gave back.
struct HostResult {
    enum class Type {
        Done,        ///< `value` is the result
        Wait,        ///< the host needs the user: the interpreter stops and `resume` carries on
        Error,       ///< the routine gets an error with `message`
        Unsupported, ///< this host has no such function: "no function definition: NAME"
    };
    Type type = Type::Done;
    Value value;
    std::string message;

    [[nodiscard]] static HostResult done(Value v = {}) { return {Type::Done, std::move(v), {}}; }
    [[nodiscard]] static HostResult wait() { return {Type::Wait, {}, {}}; }
    [[nodiscard]] static HostResult error(std::string m) { return {Type::Error, {}, std::move(m)}; }
    [[nodiscard]] static HostResult unsupported() { return {Type::Unsupported, {}, {}}; }
};

enum class FileMode { Read, Write, Delete };

/// The groups of the AutoLISP functions that need the drawing or the user.
enum class HostGroup {
    Command,   ///< command, command-s, vl-cmdf
    Objects,   ///< entget, entmod, entmake, ...
    Selection, ///< ssget and the selection set functions
    Input,     ///< getpoint and the other get... functions, initget
    Tables,    ///< tblsearch, tblnext, trans, osnap
    Files,     ///< open, read-line, findfile, getfiled, vl-file-...
    System,    ///< getenv, startapp, alert, ...
};

/// One AutoLISP function the interpreter hands to the host. All of them exist as names in the
/// interpreter. Until a host implements one, calling it is the error
/// "no function definition: NAME", with a note that Musa CAD does not have it yet.
struct HostFunction {
    std::string_view name;
    HostGroup group;
    std::string_view signature; ///< as the AutoLISP reference writes it
};

/// All of them, in the order of the groups above.
[[nodiscard]] std::span<const HostFunction> host_functions();

class Host {
public:
    virtual ~Host() = default;

    /// Text for the command line: princ, prin1, print, prompt, terpri, and the "; error: ..."
    /// line of an error nobody handled.
    virtual void write(std::string_view text) = 0;

    /// The value of a system variable, or nothing when there is no such variable. The interpreter
    /// itself reads LUNITS, LUPREC, AUNITS, AUPREC, DIMZIN and UNITMODE to write numbers, and
    /// uses the AutoLISP defaults for those that are missing.
    [[nodiscard]] virtual std::optional<Value> getvar(std::string_view name);
    /// False when there is no such variable or the value does not fit it.
    virtual bool setvar(std::string_view name, const Value& value);

    /// A function of host_functions(), with its arguments already evaluated. The default is
    /// HostResult::unsupported().
    virtual HostResult call(std::string_view name, std::span<const Value> args);

    /// For `load`: the path of the file the support path finds for `name` (`.lsp` is tried when
    /// there is no extension), and its text. Nothing when there is none or it may not be read.
    [[nodiscard]] virtual std::optional<std::string> find_file(std::string_view name);
    [[nodiscard]] virtual std::optional<std::string> read_file(std::string_view path);
    /// The file policy: may a routine read, write or delete this path? The default says no to all.
    [[nodiscard]] virtual bool allow_file(std::string_view path, FileMode mode);

    /// `(defun c:NAME ...)` was run: NAME is a command now. `name` is upper case, without "C:".
    virtual void command_defined(std::string_view name);
};

} // namespace musacad::lisp
