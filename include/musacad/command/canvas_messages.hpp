// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace musacad::command {

/// CLIPROMPTLINES: how many lines of a command's answers the canvas shows for a few seconds
/// while the command line is hidden (Dynamic Input on). AutoCAD's variable of that name keeps
/// the same count for its floating command line: 3 by default, 0 to 50; 0 shows none.
[[nodiscard]] int& clipromptlines() noexcept;

/// CLIPROMPTTIME: how many seconds a one-line answer stays before it fades (1 to 60, 5 by
/// default). A longer text stays longer. AutoCAD fades its floating command line on a fixed
/// time of its own; this variable is Musa CAD's.
[[nodiscard]] int& cliprompttime() noexcept;

/// One line the canvas shows: its text (in English, as the command gave it), whether it is an
/// error and how much of it is left to see (1 whole, 0 gone).
struct CanvasMessageLine {
    std::string text;
    bool error = false;
    bool note = false; ///< the "F2 shows all" line closing a long answer
    double opacity = 1.0;
};

/// True for an answer that tells of a problem ("Invalid point.", "No block reference with
/// attributes there", "Unknown command"): the canvas draws it in the error colour.
[[nodiscard]] bool looks_like_error(std::string_view line);

/// The answers of commands, kept for the few seconds the canvas shows them. The command line
/// scrollback stays the full history (F2); this holds only what is still worth showing. It
/// has no clock of its own: every call says what time it is (seconds), so it is tested exactly.
class CanvasMessages {
public:
    /// An answer arrives. A text of several lines is several lines; "Command: ..." echoes
    /// and empty lines are not kept. Lines that follow within a short while of each other are
    /// one answer (LIST's lines).
    void add(std::string_view text, double now);

    /// What to draw at `now`, oldest first, with at most `max_lines` lines (CLIPROMPTLINES).
    /// An answer longer than that shows its first lines and then a note that F2 shows all.
    [[nodiscard]] std::vector<CanvasMessageLine> visible(double now, int max_lines, int seconds,
                                                         double fade = 1.0) const;

    /// The time when the picture changes next (an answer fades or goes), or a negative number
    /// when nothing is shown: the window repaints until then and no longer.
    [[nodiscard]] double next_change(double now, int seconds, double fade = 1.0) const;

    void clear() { lines_.clear(); }
    [[nodiscard]] bool empty() const noexcept { return lines_.empty(); }

private:
    struct Entry {
        std::string text;
        bool error = false;
        double added = 0.0;
        int answer = 0; ///< lines of one answer share it
    };
    [[nodiscard]] static double stays(const std::string& text, int seconds);
    [[nodiscard]] double gone_at(std::size_t i, int seconds) const;

    std::vector<Entry> lines_;
    double last_add_ = -1e9;
    int answer_ = 0;
};

} // namespace musacad::command
