// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace musacad::core::io {

/// A drawing's automatic save: a native file, and beside it a note of what it is a copy of.
struct AutosavedDrawing {
    std::string file;       ///< the copy
    std::string name;       ///< the drawing's tab name
    std::string path;       ///< where the drawing itself is saved ("" = never saved)
    std::int64_t saved = 0; ///< when the copy was written, seconds since the epoch
};

/// Writes the note beside `drawing.file`; false when it cannot be written.
bool write_autosave_note(const AutosavedDrawing& drawing);
/// Removes a copy and its note.
void remove_autosave(const std::string& file);

/// The folder one running copy of Musa CAD keeps its automatic saves in. It is locked while
/// the program runs, so another one never takes its drawings for those of a crash; the system
/// releases the lock however the program ends.
class RecoveryFolder {
public:
    ~RecoveryFolder(); ///< releases the lock and leaves the files
    RecoveryFolder(const RecoveryFolder&) = delete;
    RecoveryFolder& operator=(const RecoveryFolder&) = delete;

    /// A new locked folder under `root`; null when it cannot be created.
    static std::unique_ptr<RecoveryFolder> create(const std::string& root);
    /// The folders under `root` that a program which is no longer running left drawings in,
    /// now locked by this one. Empty ones are removed on the way.
    static std::vector<std::unique_ptr<RecoveryFolder>> abandoned(const std::string& root);

    [[nodiscard]] const std::string& path() const { return path_; }
    /// The drawings saved in it, the latest first.
    [[nodiscard]] std::vector<AutosavedDrawing> drawings() const;
    /// Deletes the folder and everything in it.
    void remove();

private:
    RecoveryFolder() = default;
    static std::unique_ptr<RecoveryFolder> lock(const std::string& path);
    void release();

    std::string path_;
#ifdef _WIN32
    void* lock_ = nullptr;
#else
    int lock_ = -1;
#endif
};

} // namespace musacad::core::io
