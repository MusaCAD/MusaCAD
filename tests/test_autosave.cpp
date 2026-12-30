// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
// SAVETIME's copies of unsaved drawings, and opening them again after a crash (#168).
#include "test_temp.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

#include <catch2/catch_test_macros.hpp>
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/io/recovery.hpp"

using namespace musacad::core;
namespace fs = std::filesystem;

namespace {
struct Root {
    fs::path path = test_temp::dir() /
        ("musacad_autosave_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Root() { fs::create_directory(path); }
    ~Root() { std::error_code e; fs::remove_all(path, e); }
};

bool pump(GeometryEngine& engine, const auto& condition) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        engine.consume_snapshot();
        if (condition(engine.snapshot())) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

/// Waits until everything submitted before it has run: a file that is not there is reported in
/// turn and changes nothing.
void settle(GeometryEngine& engine) {
    static int count = 0;
    const std::string missing = "/no/such/drawing-" + std::to_string(++count);
    engine.submit(OpenDocumentCommand{.path = missing, .dxf = false, .new_tab = true, .name = {}, .recovered = false, .original = {}});
    REQUIRE(pump(engine, [&](const auto& s) { return s.status == "Cannot open file: " + missing; }));
}

std::size_t lines_in(const std::string& file) {
    io::Document doc;
    REQUIRE(io::load_native(file, doc).ok);
    return doc.lines.size();
}
} // namespace

TEST_CASE("Automatic save copies every unsaved drawing and leaves it unsaved (#168)") {
    const Root root;
    const auto folder = io::RecoveryFolder::create((root.path / "recovery").string());
    REQUIRE(folder);
    GeometryEngine engine;
    engine.start();
    engine.submit(AutosaveCommand{folder->path()});
    settle(engine);
    CHECK(folder->drawings().empty()); // nothing changed yet

    engine.submit(AddLineCommand{{0, 0}, {10, 20}, 1});
    engine.submit(CreateDocumentCommand{"Second"});
    engine.submit(AddLineCommand{{0, 0}, {5, 5}, 2});
    engine.submit(AddLineCommand{{0, 0}, {6, 6}, 3});
    engine.submit(AutosaveCommand{folder->path()});
    settle(engine);
    auto copies = folder->drawings();
    REQUIRE(copies.size() == 2);
    CHECK(lines_in(copies[0].file) + lines_in(copies[1].file) == 3);
    for (const auto& d : engine.snapshot().documents) {
        CHECK(d.dirty);
        CHECK(d.path.empty());
    }

    // A drawing changed, left, and changed again is copied as it is now, parked or not.
    const auto first = engine.snapshot().documents.front().id;
    const auto second = engine.snapshot().documents.back().id;
    const std::string first_copy = (fs::path(folder->path()) / (std::to_string(first) + ".musa")).string();
    engine.submit(SwitchDocumentCommand{first});
    engine.submit(AddLineCommand{{1, 1}, {7, 7}, 4});
    engine.submit(SwitchDocumentCommand{second});
    engine.submit(AutosaveCommand{folder->path()});
    settle(engine);
    CHECK(lines_in(first_copy) == 2);

    // Saving one removes its copy; closing the other removes the last.
    engine.submit(SaveDocumentCommand{(root.path / "second.musa").string(), false});
    settle(engine);
    CHECK(folder->drawings().size() == 1);
    engine.submit(CloseDocumentCommand{first});
    REQUIRE(pump(engine, [](const auto& s) { return s.documents.size() == 1; }));
    CHECK(folder->drawings().empty());
    engine.stop();
}

TEST_CASE("The copy says which file it belongs to, and that file is left alone (#168)") {
    const Root root;
    const auto folder = io::RecoveryFolder::create(root.path.string());
    REQUIRE(folder);
    const std::string file = (root.path / "plan.musa").string();
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {10, 20}, 1});
    engine.submit(SaveDocumentCommand{file, false});
    engine.submit(AddLineCommand{{0, 0}, {3, 3}, 2});
    engine.submit(AutosaveCommand{folder->path()});
    settle(engine);
    const auto copies = folder->drawings();
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].name == "plan.musa");
    CHECK(copies[0].path == file);
    CHECK(copies[0].saved > 0);
    CHECK(lines_in(copies[0].file) == 2);
    CHECK(lines_in(file) == 1); // the drawing's own file is as it was saved
    engine.stop();
}

TEST_CASE("A recovered drawing opens unsaved, without the original's path (#168)") {
    const Root root;
    const std::string original = (root.path / "job" / "plan.musa").string();
    const std::string copy = (root.path / "1.musa").string();
    io::Document doc;
    doc.lines.push_back({{0, 0}, {10, 20}});
    REQUIRE(io::save_native(doc, copy).ok);
    GeometryEngine engine;
    engine.start();
    OpenDocumentCommand open;
    open.path = copy;
    open.new_tab = true;
    open.name = "plan (recovered)";
    open.recovered = true;
    open.original = original;
    engine.submit(open);
    REQUIRE(pump(engine, [](const auto& s) { return s.documents.size() == 2; }));
    const auto& d = engine.snapshot().documents.back();
    CHECK(d.name == "plan (recovered)");
    CHECK(d.path.empty());
    CHECK(d.dirty);
    CHECK(engine.snapshot().image_dir == (root.path / "job").string()); // relative images still load
    engine.stop();
}

TEST_CASE("Only the drawings of a program no longer running are offered (#168)") {
    const Root root;
    auto running = io::RecoveryFolder::create(root.path.string());
    auto crashed = io::RecoveryFolder::create(root.path.string());
    auto empty = io::RecoveryFolder::create(root.path.string());
    REQUIRE((running && crashed && empty));
    const auto put = [](const io::RecoveryFolder& f, const std::string& name, std::int64_t saved) {
        io::AutosavedDrawing d{(fs::path(f.path()) / (name + ".musa")).string(), name, "/jobs/" + name, saved};
        std::ofstream(d.file) << "x";
        REQUIRE(io::write_autosave_note(d));
    };
    put(*running, "open", 5);
    put(*crashed, "older", 10);
    put(*crashed, "newer", 20);
    const std::string empty_path = empty->path();
    const std::string crashed_path = crashed->path();
    crashed.reset(); // the program ended: the system releases its lock
    empty.reset();
    {
        const auto found = io::RecoveryFolder::abandoned(root.path.string());
        REQUIRE(found.size() == 1);
        const auto drawings = found[0]->drawings();
        REQUIRE(drawings.size() == 2);
        CHECK(drawings[0].name == "newer");
        CHECK(drawings[1].name == "older");
        CHECK(drawings[1].path == "/jobs/older");
        CHECK_FALSE(fs::exists(empty_path));
        CHECK(io::RecoveryFolder::abandoned(root.path.string()).empty()); // held by the first that asked
    }
    const auto again = io::RecoveryFolder::abandoned(root.path.string()); // "Ask Again Later"
    REQUIRE(again.size() == 1);
    again[0]->remove();
    CHECK_FALSE(fs::exists(crashed_path));
    CHECK(running->drawings().size() == 1);
}
