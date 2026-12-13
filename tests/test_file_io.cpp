// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include <chrono>
#include <filesystem>
#include <thread>

#include <catch2/catch_test_macros.hpp>
#include "musacad/core/geometry_engine.hpp"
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
