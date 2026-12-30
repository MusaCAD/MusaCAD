// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// The lock beside an open drawing (#169): who has it open, a lock left over, and the drawing
// opened read-only.

#include "test_temp.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include <catch2/catch_test_macros.hpp>

#include "musacad/core/command.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/drawing_lock.hpp"
#include "musacad/core/io/native_format.hpp"

#ifndef _WIN32
#include <unistd.h>
#endif

using namespace musacad::core;
using namespace musacad::core::io;
namespace fs = std::filesystem;

namespace {
const DrawingHolder kMe{"asha", "desk"};

std::string drawing(const char* name) {
    const fs::path dir = test_temp::dir() / "musacad_lock_tests" / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string path = (dir / "plan one.musa").string();
    REQUIRE(save_native(Document{}, path).ok);
    return path;
}

/// The lock another program would have made.
void lock_of(const std::string& path, const DrawingHolder& who, long process, std::chrono::minutes age) {
    const std::string file = drawing_lock_path(path);
    std::ofstream(file) << who.user << '\n' << who.computer << "\nsomebody-else\n" << process << '\n';
    fs::last_write_time(file, fs::file_time_type::clock::now() - age);
}
} // namespace

TEST_CASE("#169 a drawing open on another computer is said to be, until its lock is left over") {
    const std::string path = drawing("other");
    CHECK_FALSE(drawing_open_elsewhere(path, kMe));
    lock_of(path, {"ravi", "laptop"}, 1, std::chrono::minutes(2));
    REQUIRE(drawing_open_elsewhere(path, kMe));
    CHECK(*drawing_open_elsewhere(path, kMe) == DrawingHolder{"ravi", "laptop"});
    {
        // Opened all the same: the other's lock stays theirs.
        DrawingLocks mine(kMe);
        mine.keep({path});
        mine.refresh();
        CHECK(drawing_open_elsewhere(path, kMe));
    }
    CHECK(fs::exists(drawing_lock_path(path)));
    lock_of(path, {"ravi", "laptop"}, 1, std::chrono::minutes(6));
    CHECK_FALSE(drawing_open_elsewhere(path, kMe));
    CHECK(std::distance(fs::directory_iterator(fs::path(path).parent_path()), fs::directory_iterator{}) == 2);
}

TEST_CASE("#169 a crash on this computer leaves no drawing locked") {
    const std::string path = drawing("crash");
    lock_of(path, kMe, 0x7FFFFFF0, std::chrono::minutes(0)); // no such process
    CHECK_FALSE(drawing_open_elsewhere(path, kMe));
#ifndef _WIN32
    lock_of(path, kMe, static_cast<long>(::getppid()), std::chrono::minutes(0)); // one that runs
    CHECK(drawing_open_elsewhere(path, kMe));
#endif
    std::ofstream(drawing_lock_path(path)) << "not a lock"; // cut short as it was written
    CHECK_FALSE(drawing_open_elsewhere(path, kMe));
}

TEST_CASE("#169 the program's own locks: made, refreshed and taken away") {
    const std::string one = drawing("one");
    const std::string two = drawing("two");
    {
        DrawingLocks locks(kMe);
        locks.keep({one, two, "", one});
        CHECK(fs::exists(drawing_lock_path(one)));
        CHECK(fs::exists(drawing_lock_path(two)));
        CHECK_FALSE(drawing_open_elsewhere(one, kMe)); // it is this program
        fs::last_write_time(drawing_lock_path(one), fs::file_time_type::clock::now() - std::chrono::minutes(10));
        locks.refresh();
        CHECK(fs::file_time_type::clock::now() - fs::last_write_time(drawing_lock_path(one)) < std::chrono::minutes(1));
        locks.keep({one});
        CHECK_FALSE(fs::exists(drawing_lock_path(two)));
        lock_of(two, kMe, 0x7FFFFFF0, std::chrono::minutes(0));
        locks.keep({one, two}); // in place of the one left over
        REQUIRE(fs::exists(drawing_lock_path(two)));
        locks.keep({"/no such folder/plan.musa"});
    }
    CHECK_FALSE(fs::exists(drawing_lock_path(one)));
    CHECK_FALSE(fs::exists(drawing_lock_path(two)));
}

TEST_CASE("#169 a drawing opened read-only says so until it is saved under another name") {
    const std::string path = drawing("readonly");
    GeometryEngine engine;
    engine.start();
    const auto until = [&](const auto& pred) {
        for (int i = 0; i < 5000; ++i) {
            engine.consume_snapshot();
            if (pred(engine.snapshot())) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    OpenDocumentCommand open;
    open.path = path;
    open.new_tab = true;
    open.read_only = true;
    engine.submit(open);
    REQUIRE(until([](const auto& s) { return s.documents.size() == 2 && s.documents.back().read_only; }));
    engine.submit(SaveDocumentCommand{path});
    engine.submit(SyncCommand{1});
    REQUIRE(until([](const auto& s) { return s.sync_id == 1; }));
    CHECK(engine.snapshot().documents.back().read_only); // refused
    engine.submit(SaveDocumentCommand{path + ".copy.musa"});
    CHECK(until([](const auto& s) { return !s.documents.back().read_only; }));
    engine.stop();
}
