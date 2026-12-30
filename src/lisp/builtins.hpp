// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "musacad/lisp/interpreter.hpp"

// What the files with the built-in functions share. Not part of the public interface.

namespace musacad::lisp::detail {

/// "bad argument type: <predicate> <value>" as AutoLISP says it. The numeric predicates have a
/// colon after them ("numberp: nil"); the others do not ("stringp nil").
[[noreturn]] void bad_type(const char* predicate, const Value& v);
/// "bad argument value: <value>".
[[noreturn]] void bad_value(const Value& v);

[[nodiscard]] std::int32_t int_arg(const Value& v);
[[nodiscard]] double num_arg(const Value& v);
const std::string& str_arg(const Value& v);
/// `v` when it is nil or a list.
const Value& list_arg(const Value& v);

struct Point {
    double x = 0;
    double y = 0;
    double z = 0;
    bool three_d = false;
};
/// A list of two or three numbers; otherwise the error "bad argument type: 2D/3D point: ...".
[[nodiscard]] Point point_arg(const Value& v);
[[nodiscard]] Value make_point(const Point& p);

/// 32-bit arithmetic that wraps, as AutoLISP's integers do.
[[nodiscard]] inline std::int32_t wrap32(std::int64_t v) noexcept {
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(static_cast<std::uint64_t>(v)));
}

// Text as characters: AutoLISP strings here are UTF-8, and strlen, substr and the string search
// count characters. A byte that is not part of a valid sequence counts as one character.
[[nodiscard]] bool is_ascii(std::string_view s) noexcept;
[[nodiscard]] std::size_t char_count(std::string_view s) noexcept;
/// The byte offset of character number `index` (0 based); the size when `index` is past the end.
[[nodiscard]] std::size_t byte_offset(std::string_view s, std::size_t index) noexcept;
/// The character index of byte offset `offset`.
[[nodiscard]] std::size_t char_index(std::string_view s, std::size_t offset) noexcept;
void append_utf8(std::string& out, std::uint32_t cp);
/// The code point at `pos`; `pos` moves past it.
[[nodiscard]] std::uint32_t next_code_point(std::string_view s, std::size_t& pos) noexcept;

// What the units functions need from the host's system variables.
struct UnitSettings {
    int lunits = 2;
    int luprec = 4;
    int aunits = 0;
    int auprec = 0;
    int dimzin = 0;
    int unitmode = 0;
};
[[nodiscard]] UnitSettings read_unit_settings(Interpreter& interp);

void register_math(Interpreter& interp);
void register_lists(Interpreter& interp);
void register_strings(Interpreter& interp);
void register_symbols(Interpreter& interp);
void register_output(Interpreter& interp);
void register_geometry(Interpreter& interp);
void register_units(Interpreter& interp);
void register_host_functions(Interpreter& interp);

} // namespace musacad::lisp::detail
