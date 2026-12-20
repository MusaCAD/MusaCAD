// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include "musacad/core/io/recovery.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <system_error>

#include "musacad/core/io/file_writer.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace musacad::core::io {

namespace {
namespace fs = std::filesystem;
constexpr const char* kLockName = "lock";

std::string note_path(const std::string& file) { return file + ".txt"; }

/// One line of the note: a name with a line break in it must not become two.
std::string one_line(std::string text) {
    std::replace(text.begin(), text.end(), '\n', ' ');
    return text;
}
} // namespace

bool write_autosave_note(const AutosavedDrawing& drawing) {
    return write_file(note_path(drawing.file), one_line(drawing.name) + '\n' + one_line(drawing.path) + '\n' +
                                                   std::to_string(drawing.saved) + '\n')
        .ok;
}

void remove_autosave(const std::string& file) {
    std::error_code ec;
    fs::remove(file, ec);
    fs::remove(note_path(file), ec);
}

std::unique_ptr<RecoveryFolder> RecoveryFolder::lock(const std::string& path) {
    const std::string file = (fs::path(path) / kLockName).string();
#ifdef _WIN32
    // Shared with nobody: a second open fails for as long as this one is held.
    const HANDLE handle = CreateFileA(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return nullptr;
    }
#else
    const int handle = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (handle < 0) {
        return nullptr;
    }
    if (::flock(handle, LOCK_EX | LOCK_NB) != 0) {
        ::close(handle);
        return nullptr;
    }
#endif
    std::unique_ptr<RecoveryFolder> folder(new RecoveryFolder);
    folder->path_ = path;
    folder->lock_ = handle;
    return folder;
}

void RecoveryFolder::release() {
#ifdef _WIN32
    if (lock_ != nullptr) {
        CloseHandle(lock_);
        lock_ = nullptr;
    }
#else
    if (lock_ >= 0) {
        ::close(lock_);
        lock_ = -1;
    }
#endif
}

RecoveryFolder::~RecoveryFolder() { release(); }

std::unique_ptr<RecoveryFolder> RecoveryFolder::create(const std::string& root) {
    std::error_code ec;
    fs::create_directories(root, ec);
    std::random_device random;
    for (int attempt = 0; attempt < 8; ++attempt) {
        const fs::path path = fs::path(root) / ("session-" + std::to_string(random()));
        if (!fs::create_directory(path, ec)) {
            continue;
        }
        fs::permissions(path, fs::perms::owner_all, ec); // drawings are nobody else's to read
        if (auto folder = lock(path.string())) {
            return folder;
        }
    }
    return nullptr;
}

std::vector<std::unique_ptr<RecoveryFolder>> RecoveryFolder::abandoned(const std::string& root) {
    std::vector<std::unique_ptr<RecoveryFolder>> found;
    std::error_code ec;
    std::vector<std::string> paths;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().filename().string().starts_with("session-")) {
            paths.push_back(it->path().string());
        }
    }
    for (const std::string& path : paths) {
        auto folder = lock(path);
        if (!folder) {
            continue; // its program is still running
        }
        if (folder->drawings().empty()) {
            folder->remove();
        } else {
            found.push_back(std::move(folder));
        }
    }
    return found;
}

std::vector<AutosavedDrawing> RecoveryFolder::drawings() const {
    std::vector<AutosavedDrawing> list;
    std::error_code ec;
    for (fs::directory_iterator it(path_, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != ".musa") {
            continue;
        }
        AutosavedDrawing d;
        d.file = it->path().string();
        std::ifstream note(note_path(d.file), std::ios::binary);
        std::string saved;
        std::getline(note, d.name);
        std::getline(note, d.path);
        std::getline(note, saved);
        d.saved = std::strtoll(saved.c_str(), nullptr, 10);
        if (d.name.empty()) {
            d.name = "Drawing"; // the program stopped before the note was written
        }
        list.push_back(std::move(d));
    }
    std::sort(list.begin(), list.end(), [](const AutosavedDrawing& a, const AutosavedDrawing& b) {
        return a.saved != b.saved ? a.saved > b.saved : a.file < b.file;
    });
    return list;
}

void RecoveryFolder::remove() {
    release(); // Windows does not delete an open file
    std::error_code ec;
    if (!path_.empty()) {
        fs::remove_all(path_, ec);
    }
    path_.clear();
}

} // namespace musacad::core::io
