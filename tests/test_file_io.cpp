// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

#ifndef _WIN32
#include <sys/resource.h>
#include <unistd.h>
#endif

#include <catch2/catch_test_macros.hpp>
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/file_writer.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/io/dxf.hpp"

using namespace musacad::core;

TEST_CASE("Native and DXF writers finish the file before reporting success") {
    io::Document drawing;
    drawing.lines.push_back({{0, 0}, {10, 20}});
    for (const bool dxf : {false, true}) {
        CAPTURE(dxf);
        const auto path = std::filesystem::temp_directory_path() / (dxf ? "musacad_file_io.dxf" : "musacad_file_io.musa");
        const auto saved = dxf ? io::save_dxf(drawing, path.string()) : io::save_native(drawing, path.string());
        REQUIRE(saved.ok);
        io::Document reopened;
        const auto loaded = dxf ? io::load_dxf(path.string(), reopened) : io::load_native(path.string(), reopened);
        REQUIRE(loaded.ok);
        REQUIRE(reopened.lines == drawing.lines);
        std::filesystem::remove(path);
        const auto directory = std::filesystem::temp_directory_path().string();
        CHECK_FALSE((dxf ? io::save_dxf(drawing, directory) : io::save_native(drawing, directory)).ok);
    }
}

#ifdef __linux__
TEST_CASE("Native and DXF writers report buffered write failures") {
    if (!std::filesystem::is_character_file("/dev/full")) SKIP("The full-device test needs /dev/full.");
    for (const bool dxf : {false, true}) {
        CAPTURE(dxf);
        io::Document drawing;
        const auto result = dxf ? io::save_dxf(drawing, "/dev/full") : io::save_native(drawing, "/dev/full");
        CHECK_FALSE(result.ok);
        CHECK(result.message == "Write failed: /dev/full");
    }
}

TEST_CASE("A failed drawing save keeps its changes and file identity") {
    if (!std::filesystem::is_character_file("/dev/full")) SKIP("The full-device test needs /dev/full.");
    const auto pump = [](GeometryEngine& engine, auto condition) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            engine.consume_snapshot();
            if (condition(engine.snapshot())) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {10, 20}, 1});
    REQUIRE(pump(engine, [](const auto& snapshot) { return snapshot.dirty && !snapshot.documents.empty(); }));
    const auto version = engine.snapshot().document_version;
    const auto path = engine.snapshot().documents.front().path;
    const auto name = engine.snapshot().documents.front().name;
    engine.submit(SaveDocumentCommand{"/dev/full", false});
    REQUIRE(pump(engine, [](const auto& snapshot) { return snapshot.status == "Write failed: /dev/full"; }));
    CHECK(engine.snapshot().dirty);
    CHECK(engine.snapshot().document_version == version);
    CHECK(engine.snapshot().documents.front().path == path);
    CHECK(engine.snapshot().documents.front().name == name);
    engine.stop();
}
#endif

TEST_CASE("DXF export preserves unsaved changes in the native drawing") {
    const auto root = std::filesystem::temp_directory_path() /
        ("musacad_export_state_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code e; std::filesystem::remove_all(path, e); } } cleanup{root};
    const auto native = (root / "drawing.musa").string();
    const auto dxf = (root / "drawing.dxf").string();
    const auto pump = [](GeometryEngine& engine, auto condition) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            engine.consume_snapshot();
            if (condition(engine.snapshot())) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {10, 20}, 1});
    engine.submit(SaveDocumentCommand{native, false});
    REQUIRE(pump(engine, [](const auto& s) { return s.document_version == 1; }));
    REQUIRE_FALSE(engine.snapshot().dirty);
    REQUIRE(engine.snapshot().documents.front().path == native);
    engine.submit(AddLineCommand{{0, 10}, {10, 30}, 2});
    REQUIRE(pump(engine, [](const auto& s) { return s.dirty; }));
    engine.submit(SaveDocumentCommand{dxf, true});
    REQUIRE(pump(engine, [](const auto& s) { return s.document_version == 2; }));
    CHECK(engine.snapshot().dirty);
    CHECK(engine.snapshot().documents.front().dirty);
    CHECK(engine.snapshot().documents.front().path == native);
    io::Document saved;
    REQUIRE(io::load_native(native, saved).ok);
    CHECK(saved.lines.size() == 1);
    io::Document exported;
    REQUIRE(io::load_dxf(dxf, exported).ok);
    CHECK(exported.lines.size() == 2);
    engine.submit(SaveDocumentCommand{native, false});
    REQUIRE(pump(engine, [](const auto& s) { return s.document_version == 3; }));
    CHECK_FALSE(engine.snapshot().dirty);
    engine.submit(SaveDocumentCommand{dxf, true});
    REQUIRE(pump(engine, [](const auto& s) { return s.document_version == 4; }));
    CHECK_FALSE(engine.snapshot().dirty);
    engine.stop();
}

namespace {
std::string contents(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

struct Folder {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
        ("musacad_writer_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Folder() { std::filesystem::create_directory(path); }
    ~Folder() {
        std::error_code e;
        std::filesystem::permissions(path, std::filesystem::perms::owner_all, e);
        std::filesystem::remove_all(path, e);
    }
    [[nodiscard]] std::size_t files() const {
        return static_cast<std::size_t>(std::distance(std::filesystem::directory_iterator(path), {}));
    }
};
} // namespace

TEST_CASE("Saving replaces a drawing and leaves no temporary file (#167)") {
    const Folder folder;
    const auto path = folder.path / "plan.musa";
    REQUIRE(io::write_file(path.string(), "first, and longer").ok);
    CHECK(contents(path) == "first, and longer");
    REQUIRE(io::write_file(path.string(), "second").ok);
    CHECK(contents(path) == "second");
    CHECK(folder.files() == 1);
    CHECK_FALSE(io::write_file((folder.path / "missing" / "plan.musa").string(), "x").ok);

    // A relative path, and one that names no file: nothing is left in the current folder.
    const auto before = std::filesystem::current_path();
    std::filesystem::current_path(folder.path);
    const io::IoResult relative = io::write_file("plan.musa", "third");
    const io::IoResult nameless = io::write_file("", "x");
    std::filesystem::current_path(before);
    CHECK(relative.ok);
    CHECK(contents(path) == "third");
    CHECK(nameless.message == "Cannot write file: ");
    CHECK(folder.files() == 1);
}

TEST_CASE("A drawing carries its file's stamp, so a change by another program shows (#169)") {
    const Folder folder;
    const auto path = (folder.path / "plan.musa").string();
    CHECK(io::file_stamp(path) == 0);
    const auto pump = [](GeometryEngine& engine, auto condition) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            engine.consume_snapshot();
            if (condition(engine.snapshot())) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {10, 20}, 1});
    for (std::uint64_t save = 1; save <= 3; ++save) {
        engine.submit(SaveDocumentCommand{path, false});
        REQUIRE(pump(engine, [&](const auto& s) { return s.saves_handled == save; }));
        CHECK(engine.snapshot().documents.front().disk_stamp == io::file_stamp(path)); // its own saves are no change
    }
    engine.submit(OpenDocumentCommand{.path = path, .dxf = false, .new_tab = true, .name = {}, .recovered = false, .original = {}});
    REQUIRE(pump(engine, [](const auto& s) { return s.documents.size() == 2; }));
    CHECK(engine.snapshot().documents.back().disk_stamp == io::file_stamp(path));
    std::ofstream(path, std::ios::app) << "\n";
    CHECK(engine.snapshot().documents.back().disk_stamp != io::file_stamp(path));
    engine.submit(SaveDocumentCommand{(folder.path / "missing" / "plan.musa").string(), false});
    REQUIRE(pump(engine, [](const auto& s) { return s.saves_handled == 4; })); // a failed one counts too
    engine.stop();
}

#ifndef _WIN32
TEST_CASE("A save that runs out of space keeps the previous drawing (#167)") {
    const Folder folder;
    io::Document small;
    small.lines.push_back({{0, 0}, {10, 20}});
    io::Document large;
    for (int i = 0; i < 5000; ++i) large.lines.push_back({{0, 0}, {double(i), 20}});
    for (const bool dxf : {false, true}) {
        CAPTURE(dxf);
        const auto path = folder.path / (dxf ? "plan.dxf" : "plan.musa");
        const auto save = [&](const io::Document& doc) {
            return dxf ? io::save_dxf(doc, path.string()) : io::save_native(doc, path.string());
        };
        REQUIRE(save(small).ok);
        const std::string before = contents(path);
        const std::size_t files = folder.files();
        // The largest file this process may write stands in for a full disk.
        rlimit old{};
        REQUIRE(getrlimit(RLIMIT_FSIZE, &old) == 0);
        const auto old_handler = std::signal(SIGXFSZ, SIG_IGN);
        rlimit tight = old;
        tight.rlim_cur = before.size() + 1024;
        REQUIRE(setrlimit(RLIMIT_FSIZE, &tight) == 0);
        const io::IoResult result = save(large);
        setrlimit(RLIMIT_FSIZE, &old);
        std::signal(SIGXFSZ, old_handler);
        CHECK_FALSE(result.ok);
        CHECK(result.message == "Write failed: " + path.string());
        CHECK(contents(path) == before);
        CHECK(folder.files() == files);
    }
}

TEST_CASE("Saving keeps a drawing's permissions and links (#167)") {
    namespace fs = std::filesystem;
    const Folder folder;
    const auto path = folder.path / "plan.musa";
    REQUIRE(io::write_file(path.string(), "one").ok);
    const fs::perms mode = fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read;
    fs::permissions(path, mode);
    const auto link = folder.path / "link.musa";
    fs::create_symlink("plan.musa", link);
    REQUIRE(io::write_file(link.string(), "two").ok);
    CHECK(fs::is_symlink(link));
    CHECK(contents(path) == "two");
    CHECK(fs::status(path).permissions() == mode);
    const auto hard = folder.path / "hard.musa";
    fs::create_hard_link(path, hard);
    REQUIRE(io::write_file(path.string(), "three").ok);
    CHECK(contents(hard) == "three");
}

TEST_CASE("A read-only drawing is not replaced; a read-only folder still takes changes (#167)") {
    namespace fs = std::filesystem;
    if (geteuid() == 0) SKIP("Permissions do not bind root.");
    const Folder folder;
    const auto path = folder.path / "plan.musa";
    REQUIRE(io::write_file(path.string(), "one").ok);
    fs::permissions(path, fs::perms::owner_read);
    CHECK(io::write_file(path.string(), "two").message == "Cannot write file: " + path.string());
    CHECK(contents(path) == "one");
    fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write);
    fs::permissions(folder.path, fs::perms::owner_read | fs::perms::owner_exec);
    CHECK(io::write_file(path.string(), "three").ok);
    CHECK(contents(path) == "three");
}
#endif
