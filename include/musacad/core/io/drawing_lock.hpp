// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

/// Who has a drawing open (#169): a small file beside it, `.name.musa.lock`, for as long as it
/// is open.
namespace musacad::core::io {

struct DrawingHolder {
    std::string user;
    std::string computer;
    friend bool operator==(const DrawingHolder&, const DrawingHolder&) = default;
};

/// The file that says who has the drawing at `path` open.
[[nodiscard]] std::string drawing_lock_path(const std::string& path);

/// Whoever else has the drawing open. Nobody when its lock is left over: from a program that
/// is no longer running on this computer, or not refreshed for five minutes.
[[nodiscard]] std::optional<DrawingHolder> drawing_open_elsewhere(const std::string& path, const DrawingHolder& me);

/// The locks of the drawings this program has open.
class DrawingLocks {
public:
    explicit DrawingLocks(DrawingHolder me) : me_(std::move(me)) {}
    ~DrawingLocks() { keep({}); }
    DrawingLocks(const DrawingLocks&) = delete;
    DrawingLocks& operator=(const DrawingLocks&) = delete;

    /// Has a lock for each of `paths` and none for others. A drawing somebody else has open,
    /// or in a folder that cannot be written, goes without.
    void keep(const std::vector<std::string>& paths);
    /// Says that the drawings are still open. Call it about once a minute.
    void refresh();
    [[nodiscard]] const DrawingHolder& me() const { return me_; }

private:
    DrawingHolder me_;
    std::map<std::string, bool> held_; ///< by path; false: goes without a lock
};

} // namespace musacad::core::io
