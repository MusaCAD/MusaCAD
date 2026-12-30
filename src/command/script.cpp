// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/command/script.hpp"

#include <algorithm>
#include <array>
#include <utility>

#include "musacad/command/command_processor.hpp"
#include "musacad/lisp/reader.hpp"

namespace musacad::command {

ScriptReader::ScriptReader(std::string text) : text_(std::move(text)) {
    if (text_.starts_with("\xEF\xBB\xBF")) {
        text_.erase(0, 3); // a UTF-8 mark some editors put first
    }
    std::erase(text_, '\r');
}

void ScriptReader::rewind() noexcept {
    pos_ = 0;
    line_ = 1;
    line_start_ = true;
}

std::optional<ScriptReader::Entry> ScriptReader::next(bool free_text) {
    while (line_start_ && pos_ < text_.size() && text_[pos_] == ';') {
        const std::size_t end = text_.find('\n', pos_);
        pos_ = end == std::string::npos ? text_.size() : end + 1;
        ++line_;
    }
    if (pos_ >= text_.size()) {
        return std::nullopt;
    }
    Entry entry{{}, line_};
    if (!free_text && text_[pos_] == '(') {
        // An AutoLISP expression is one entry, spaces and line ends in it included.
        const std::string_view rest = std::string_view(text_).substr(pos_);
        const std::size_t length = std::min(lisp::list_extent(rest), rest.size());
        entry.text = std::string(rest.substr(0, length));
        line_ += static_cast<int>(std::count(entry.text.begin(), entry.text.end(), '\n'));
        const std::size_t end = pos_ + length;
        line_start_ = end >= text_.size() || text_[end] == '\n';
        if (line_start_) {
            ++line_;
        }
        pos_ = std::min(end + 1, text_.size());
        return entry;
    }
    if (!free_text && text_[pos_] == '"') {
        const std::size_t close = text_.find_first_of("\"\n", pos_ + 1);
        if (close != std::string::npos && text_[close] == '"') {
            entry.text = text_.substr(pos_ + 1, close - pos_ - 1);
            pos_ = close + 1;
        }
    }
    const std::size_t end = std::min(text_.find_first_of(free_text ? "\n" : " \t\n", pos_), text_.size());
    entry.text += text_.substr(pos_, end - pos_);
    line_start_ = end >= text_.size() || text_[end] == '\n';
    if (line_start_) {
        ++line_;
    }
    pos_ = std::min(end + 1, text_.size());
    return entry;
}

bool is_rejection(std::string_view m) {
    static constexpr auto kStarts = std::to_array<std::string_view>({
        "Invalid",      "*Invalid*",     "Unknown",           "Requires",          "Value must",
        "Value out",    "Cannot ",       "Can't ",            "Could not",         "could not",
        "Enter a ",     "Enter an ",     "Enter ON or OFF",   "Enter Yes or No",   "Enter Trim or No",
        "Need at least", "No layer ",    "No layout ",        "No block ",         "Nothing selected",
        "Expected ",    "Point or option", "Close the Block Editor", "Zero displacement",
        "Malformed ",   "No previous point", "**Outside limits",    "XREF: cannot read", "XREF: no ",
        "Enter Bind or Insert", "Enter ?, ",  "Enter Attachment or",  "Enter Full, ",      "XREF: save ",
        "XREF: not in ", "COMPARE: cannot ", "XCLIP: ", "VPCLIP: ", "MVIEW: ",
        "That viewport is", "The boundary must", "Select a closed ",
        "Enter ON, OFF", "Enter Select, ",   "A polygonal boundary", "; error: "});
    static constexpr std::array<std::string_view, 5> kEnds{" is required.", " is needed.", " needs the drawing window.",
                                                           " not found.", " does not exist."};
    return std::any_of(kStarts.begin(), kStarts.end(), [m](std::string_view s) { return m.starts_with(s); }) ||
           std::any_of(kEnds.begin(), kEnds.end(), [m](std::string_view s) { return m.ends_with(s); });
}

void ScriptRunner::start(std::string name, std::string text) {
    name_ = std::move(name);
    reader_.emplace(std::move(text));
    error_.clear();
    last_line_ = 0;
    state_ = State::Running;
}

bool ScriptRunner::step(CommandProcessor& processor) {
    if (state_ != State::Running) {
        return false;
    }
    if (processor.busy()) {
        return true; // a routine is still calculating: the next entry waits for it
    }
    const std::optional<ScriptReader::Entry> entry = reader_->next(processor.wants_free_text());
    if (!entry) {
        state_ = State::Idle;
        return false;
    }
    last_line_ = entry->line;
    if (entry->text.starts_with('(') && !processor.wants_free_text() && !processor.has_expression_handler()) {
        fail("AutoLISP expressions are not supported.");
        return false;
    }
    processor.submit_line(entry->text);
    return state_ == State::Running;
}

void ScriptRunner::pause() noexcept {
    if (state_ == State::Running) {
        state_ = State::Paused;
    }
}

bool ScriptRunner::resume() noexcept {
    if (state_ != State::Paused && state_ != State::Failed) {
        return false;
    }
    error_.clear();
    state_ = State::Running;
    return true;
}

bool ScriptRunner::restart() noexcept {
    if (!reader_) {
        return false;
    }
    reader_->rewind();
    error_.clear();
    state_ = State::Running;
    return true;
}

void ScriptRunner::note(std::string_view message) {
    if (state_ == State::Running && is_rejection(message)) {
        fail(std::string(message));
    }
}

void ScriptRunner::fail(std::string message) {
    error_ = name_ + ", line " + std::to_string(last_line_) + ": " + message;
    state_ = State::Failed;
}

} // namespace musacad::command
