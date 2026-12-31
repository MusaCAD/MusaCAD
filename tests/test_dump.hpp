#pragma once
// dump(engine, "name.musa"): saves the drawing the engine has open into this test
// process's temporary folder, reads the file back and returns what was saved.
//
// The save is done once a SyncCommand sent right after it has come back: the engine
// does its commands in order, so the file is complete by then. Waiting for the
// document version to rise is not enough, because an earlier command (a paste, say)
// can raise it before the save has finished.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <thread>

#include <catch2/catch_test_macros.hpp>

#include "test_temp.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/native_format.hpp"

namespace test_dump {

inline musacad::core::io::Document dump(musacad::core::GeometryEngine& engine, const char* name) {
    using namespace musacad::core;
    static std::atomic<std::uint64_t> next_sync{std::uint64_t{1} << 40};
    const std::filesystem::path p = test_temp::dir() / name;
    std::filesystem::remove(p);
    const std::uint64_t id = next_sync.fetch_add(1);
    engine.submit(SaveDocumentCommand{p.string(), false});
    engine.submit(SyncCommand{id});
    bool done = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (std::chrono::steady_clock::now() < deadline) {
        engine.consume_snapshot();
        if (engine.snapshot().sync_id == id) {
            done = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(done);
    io::Document doc;
    REQUIRE(io::load_native(p.string(), doc).ok);
    std::filesystem::remove(p);
    return doc;
}

}  // namespace test_dump
