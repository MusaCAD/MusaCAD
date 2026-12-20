// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include "musacad/core/io/file_writer.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <system_error>

#ifdef _WIN32
#include <io.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace musacad::core::io {

namespace {

namespace fs = std::filesystem;

/// A path the Flatpak document portal hands out for one file.
bool is_portal_path(const std::string& path) {
    return path.starts_with("/run/flatpak/doc/") ||
           (path.starts_with("/run/user/") && path.find("/doc/") != std::string::npos);
}

/// Whether a new file renamed over `target` would lose something of the old one.
bool must_write_in_place(const fs::path& target, const fs::file_status& status) {
    if (is_portal_path(target.string())) {
        return true;
    }
    if (!fs::exists(status)) {
        return false;
    }
    if (!fs::is_regular_file(status)) {
        return true;
    }
    std::error_code ec;
    if (fs::hard_link_count(target, ec) > 1 && !ec) {
        return true;
    }
#ifndef _WIN32
    struct stat info {};
    if (::stat(target.c_str(), &info) != 0 || info.st_uid != ::geteuid()) {
        return true;
    }
#endif
    return false;
}

/// `emptied`, when given, tells whether the old contents are gone.
IoResult write_in_place(const std::string& path, std::string_view bytes, bool* emptied = nullptr) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (emptied != nullptr) {
        *emptied = f.is_open();
    }
    if (!f) {
        return IoResult::failure("Cannot write file: " + path);
    }
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    f.close(); // Buffered writes can fail only when the file is flushed and closed.
    if (!f) {
        return IoResult::failure("Write failed: " + path);
    }
    return IoResult::success("");
}

/// A new file in `folder`, opened for writing; null when the folder takes none.
std::FILE* create_temporary(const fs::path& folder, fs::path& temporary) {
    std::random_device random;
    for (int attempt = 0; attempt < 8; ++attempt) {
        temporary = folder / (".musacad-" + std::to_string(random()) + ".tmp");
        // "x": never an existing file, nor a link somebody else left under that name.
        if (std::FILE* f = std::fopen(temporary.string().c_str(), "wbx"); f != nullptr) {
            return f;
        }
    }
    return nullptr;
}

/// Writes everything and waits until it is on the disk, then closes the file.
bool write_and_close(std::FILE* f, std::string_view bytes) {
    bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    ok = std::fflush(f) == 0 && ok;
#ifdef _WIN32
    ok = ok && _commit(_fileno(f)) == 0;
#else
    ok = ok && ::fsync(::fileno(f)) == 0;
#endif
    return std::fclose(f) == 0 && ok;
}

} // namespace

IoResult write_file(const std::string& path, std::string_view bytes) {
    std::error_code ec;
    fs::path target(path);
    if (fs::is_symlink(target, ec)) {
        target = fs::canonical(target, ec);
        if (ec) {
            return write_in_place(path, bytes); // a link to a file not there yet
        }
    }
    const fs::file_status status = fs::status(target, ec);
    if (must_write_in_place(target, status)) {
        return write_in_place(path, bytes);
    }
    const bool replaces = fs::exists(status);
    if (replaces && !std::ofstream(target, std::ios::binary | std::ios::in | std::ios::out)) {
        return IoResult::failure("Cannot write file: " + path); // read-only: not to be replaced either
    }
    fs::path temporary;
    std::FILE* f = create_temporary(target.parent_path(), temporary);
    if (f == nullptr) {
        return write_in_place(path, bytes);
    }
    if (replaces) {
        fs::permissions(temporary, status.permissions(), ec);
    }
    if (!write_and_close(f, bytes)) {
        fs::remove(temporary, ec);
        return IoResult::failure("Write failed: " + path);
    }
    fs::rename(temporary, target, ec);
    if (!ec) {
        return IoResult::success("");
    }
    // Something holds the old file (a sync or antivirus program on Windows): write it in place.
    // Should that fail halfway, the temporary file is the one complete copy, so it stays.
    bool emptied = false;
    const IoResult direct = write_in_place(path, bytes, &emptied);
    if (!direct.ok && emptied) {
        return IoResult::failure(direct.message + " (the drawing is complete in " + temporary.string() + ")");
    }
    fs::remove(temporary, ec);
    return direct;
}

std::uint64_t file_stamp(const std::string& path) {
    std::error_code ec;
    const fs::file_time_type changed = fs::last_write_time(path, ec);
    if (ec) {
        return 0;
    }
    const std::uintmax_t size = fs::file_size(path, ec);
    if (ec) {
        return 0;
    }
    const auto ticks = static_cast<std::uint64_t>(changed.time_since_epoch().count());
    const std::uint64_t stamp = (ticks * 0x9E3779B97F4A7C15ULL) ^ static_cast<std::uint64_t>(size);
    return stamp == 0 ? 1 : stamp;
}

} // namespace musacad::core::io
