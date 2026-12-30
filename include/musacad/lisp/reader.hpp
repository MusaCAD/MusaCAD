// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>
#include <string_view>

#include "musacad/lisp/value.hpp"

namespace musacad::lisp {

enum class ReadStatus {
    Ok,    ///< a form was read
    Eof,   ///< nothing but blanks and comments was left
    Error, ///< the text is wrong: Reader::error()
};

/// Reads AutoLISP text, one form at a time.
///
/// - Symbols are written in upper case, whatever case they have in the text.
/// - `nil` is the empty value, not a symbol.
/// - An integer outside the 32-bit range is a real, as in AutoLISP.
/// - Strings know \\ \" \e \n \r \t, \nnn (octal) and \U+XXXX; a backslash before any other
///   character is dropped.
/// - `'x` is `(quote x)`; `;` starts a comment to the end of the line, `;| ... |;` one that may
///   end inside a line.
/// - `(a . b)` is a dotted pair.
class Reader {
public:
    Reader(std::string_view text, SymbolTable& symbols) : text_(text), symbols_(symbols) {}

    /// Reads the next form into `out`. After an Error the reader stays at the error.
    ReadStatus next(Value& out);

    /// The message of the last Error, as AutoLISP says it ("malformed list on input").
    [[nodiscard]] const std::string& error() const noexcept { return error_; }
    /// How far into the text the reader is (bytes).
    [[nodiscard]] std::size_t offset() const noexcept { return pos_; }

private:
    enum class Item { Form, Close, Dot, Eof, Error };
    Item read_item(Value& out, int depth);
    bool skip_blanks();
    Item fail(const char* message);
    Item read_string(Value& out);
    Item read_list(Value& out, int depth);

    std::string_view text_;
    SymbolTable& symbols_;
    std::size_t pos_ = 0;
    std::string error_;
};

/// Turns a token such as "12", "-3.5", ".5" or "1e3" into a number; nothing when it is not one.
/// Makes the real the way AutoLISP does for an integer that does not fit in 32 bits.
[[nodiscard]] bool parse_lisp_number(std::string_view token, Value& out);

} // namespace musacad::lisp
