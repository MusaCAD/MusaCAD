// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include "musacad/core/io/drawing_lock.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace musacad::core::io {

namespace {
namespace fs = std::filesystem;
constexpr std::chrono::minutes kLeftOver{5}; ///< a lock not refreshed for so long

/// Tells this running program from every other one.
const std::string& own_mark() {
    static const std::string mark = [] {
        std::random_device random;
        return std::to_string(random()) + '-' + std::to_string(random());
    }();
    return mark;
}

long own_process() {
#ifdef _WIN32
    return static_cast<long>(GetCurrentProcessId());
#else
    return static_cast<long>(::getpid());
#endif
}

bool process_runs(long id) {
    if (id <= 0) {
        return false;
    }
#ifdef _WIN32
    const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(id));
    if (p == nullptr) {
        return GetLastError() == ERROR_ACCESS_DENIED;
    }
    DWORD code = 0;
    const bool runs = GetExitCodeProcess(p, &code) != 0 && code == STILL_ACTIVE;
    CloseHandle(p);
    return runs;
#else
    return ::kill(static_cast<pid_t>(id), 0) == 0 || errno == EPERM;
#endif
}

std::string one_line(std::string text) {
    std::replace_if(text.begin(), text.end(), [](char c) { return c == '\n' || c == '\r'; }, ' ');
    return text;
}

struct Lock {
    DrawingHolder holder;
    std::string mark;
    long process = 0;
};

std::optional<Lock> read_lock(const std::string& file) {
    std::ifstream in(file, std::ios::binary);
    Lock lock;
    std::string process;
    if (!std::getline(in, lock.holder.user) || !std::getline(in, lock.holder.computer) ||
        !std::getline(in, lock.mark) || !std::getline(in, process)) {
        return std::nullopt;
    }
    lock.process = std::strtol(process.c_str(), nullptr, 10);
    return lock;
}

std::string lock_text(const DrawingHolder& me) {
    return one_line(me.user) + '\n' + one_line(me.computer) + '\n' + own_mark() + '\n' +
           std::to_string(own_process()) + '\n';
}

/// Makes the file; false when there is one or the folder cannot be written. Of two programs
/// that try at once, one gets it.
bool create_new(const std::string& file, const std::string& text) {
#ifdef _WIN32
    const HANDLE h = CreateFileA(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_HIDDEN, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const bool ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) != 0 &&
                    written == text.size();
    CloseHandle(h);
#else
    const int h = ::open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (h < 0) {
        return false;
    }
    const bool ok = ::write(h, text.data(), text.size()) == static_cast<ssize_t>(text.size());
    ::close(h);
#endif
    if (!ok) {
        std::error_code ec;
        fs::remove(file, ec);
    }
    return ok;
}

/// The time now by the clock of the computer the folder is on, which a shared folder's need
/// not agree with ours about.
fs::file_time_type folder_time(const std::string& lock_file) {
    std::error_code ec;
    const std::string probe = lock_file + '-' + own_mark();
    if (create_new(probe, {})) {
        const fs::file_time_type now = fs::last_write_time(probe, ec);
        const bool known = !ec;
        fs::remove(probe, ec);
        if (known) {
            return now;
        }
    }
    return fs::file_time_type::clock::now();
}

bool left_over(const std::string& file, const Lock& lock, const DrawingHolder& me) {
    if (lock.holder.computer == me.computer && !process_runs(lock.process)) {
        return true;
    }
    std::error_code ec;
    const fs::file_time_type refreshed = fs::last_write_time(file, ec);
    return !ec && folder_time(file) - refreshed > kLeftOver;
}
} // namespace

std::string drawing_lock_path(const std::string& path) {
    const fs::path p(path);
    return (p.parent_path() / ("." + p.filename().string() + ".lock")).string();
}

std::optional<DrawingHolder> drawing_open_elsewhere(const std::string& path, const DrawingHolder& me) {
    const std::string file = drawing_lock_path(path);
    const std::optional<Lock> lock = read_lock(file);
    if (!lock || lock->mark == own_mark() || left_over(file, *lock, me)) {
        return std::nullopt;
    }
    return lock->holder;
}

void DrawingLocks::keep(const std::vector<std::string>& paths) {
    std::error_code ec;
    for (auto it = held_.begin(); it != held_.end();) {
        if (std::find(paths.begin(), paths.end(), it->first) != paths.end()) {
            ++it;
            continue;
        }
        const std::string file = drawing_lock_path(it->first);
        if (const auto lock = it->second ? read_lock(file) : std::nullopt; lock && lock->mark == own_mark()) {
            fs::remove(file, ec);
        }
        it = held_.erase(it);
    }
    for (const std::string& path : paths) {
        if (path.empty() || held_.contains(path)) {
            continue;
        }
        const std::string file = drawing_lock_path(path);
        if (const auto lock = read_lock(file); lock && left_over(file, *lock, me_)) {
            fs::remove(file, ec);
        }
        held_[path] = create_new(file, lock_text(me_));
    }
}

void DrawingLocks::refresh() {
    for (auto& [path, held] : held_) {
        if (!held) {
            continue;
        }
        const std::string file = drawing_lock_path(path);
        std::error_code ec;
        const std::optional<Lock> lock = read_lock(file);
        if (lock && lock->mark == own_mark()) {
            // Written again, not only its time set: the time is then the folder's own.
            std::ofstream out(file, std::ios::binary | std::ios::in | std::ios::out);
            out << lock_text(me_);
        } else if (!lock) {
            held = create_new(file, lock_text(me_)); // somebody tidied it away
        } else {
            held = false; // taken for left over while this computer slept
        }
    }
}

} // namespace musacad::core::io
