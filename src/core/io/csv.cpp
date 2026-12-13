// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include "musacad/core/io/csv.hpp"

#include <fstream>
#include <cstdint>
#include <limits>
#include <utility>

namespace musacad::core::io {
IoResult parse_csv(std::string_view text, CsvRows& rows) {
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    enum class State { Start, Unquoted, Quoted, Closed };
    State state = State::Start;
    CsvRows parsed;
    std::vector<std::string> row;
    std::string field;
    const auto finish_field = [&] {
        row.push_back(std::move(field));
        field.clear();
        state = State::Start;
    };
    const auto finish_row = [&] {
        finish_field();
        parsed.push_back(std::move(row));
        row.clear();
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (state == State::Quoted) {
            if (ch == '"') {
                if (i + 1 < text.size() && text[i + 1] == '"') {
                    field += '"';
                    ++i;
                } else {
                    state = State::Closed;
                }
            } else {
                field += ch;
            }
            continue;
        }
        if (ch == ',') {
            finish_field();
        } else if (ch == '\r' || ch == '\n') {
            finish_row();
            if (ch == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
        } else if (state == State::Closed) {
            return IoResult::failure("Unexpected text after a quoted CSV cell.");
        } else if (ch == '"') {
            if (state != State::Start) return IoResult::failure("A quote in a CSV cell must be inside a quoted cell.");
            state = State::Quoted;
        } else {
            field += ch;
            state = State::Unquoted;
        }
    }
    if (state == State::Quoted) return IoResult::failure("A quoted CSV cell is incomplete.");
    if (state != State::Start || !row.empty()) finish_row();
    rows = std::move(parsed);
    return IoResult::success("Read CSV cells.");
}

IoResult load_csv(const std::string& path, CsvRows& rows) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return IoResult::failure("Cannot open file: " + path);
    const std::streamoff size = file.tellg();
    if (size < 0 || static_cast<std::uintmax_t>(size) > std::numeric_limits<std::size_t>::max() ||
        size > std::numeric_limits<std::streamsize>::max()) {
        return IoResult::failure("Cannot read file: " + path);
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    file.seekg(0);
    file.read(text.data(), static_cast<std::streamsize>(size));
    if (!file) return IoResult::failure("Cannot read file: " + path);
    return parse_csv(text, rows);
}

IoResult save_csv(const std::string& path, const CsvRows& rows) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return IoResult::failure("Cannot write file: " + path);
    for (std::size_t r = 0; r < rows.size(); ++r) {
        const auto& row = rows[r];
        for (std::size_t i = 0; i < row.size(); ++i) {
            if (i != 0) file.put(',');
            const auto& field = row[i];
            const bool quoted = field.find_first_of(",\"\r\n") != std::string::npos ||
                                (r == 0 && i == 0 && field.starts_with("\xef\xbb\xbf"));
            if (quoted) file.put('"');
            for (const char ch : field) {
                if (ch == '"') file.put('"');
                file.put(ch);
            }
            if (quoted) file.put('"');
        }
        file << "\r\n";
    }
    file.close();
    if (!file) return IoResult::failure("Write failed: " + path);
    return IoResult::success("Saved CSV cells.");
}
} // namespace musacad::core::io
