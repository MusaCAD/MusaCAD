// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include <chrono>
#include <limits>
#include <thread>
#include <catch2/catch_test_macros.hpp>
#include "musacad/core/geometry_engine.hpp"
using namespace musacad::core;
namespace {
template<class Pred> bool wait_for(GeometryEngine& engine, Pred pred) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        engine.consume_snapshot();
        if (pred(engine.snapshot())) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}
}
TEST_CASE("Page setups undo and redo in drawing order", "[pagesetup][undo]") {
    GeometryEngine engine; engine.start();
    engine.submit(AddLineCommand{{0,0},{10,0},1});
    REQUIRE(wait_for(engine, [](const auto& s){return s.line_vertices.size()==2;}));
    PageSetup setup; setup.name="Review";
    engine.submit(AddPageSetupCommand{setup});
    REQUIRE(wait_for(engine, [](const auto& s){return s.page_setups.size()==1;}));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_for(engine, [](const auto& s){return s.page_setups.empty();}));
    REQUIRE(engine.snapshot().line_vertices.size()==2);
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_for(engine, [](const auto& s){return s.line_vertices.empty();}));
    engine.submit(RedoLastGroupCommand{});
    REQUIRE(wait_for(engine, [](const auto& s){return s.line_vertices.size()==2;}));
    REQUIRE(engine.snapshot().page_setups.empty());
    engine.submit(RedoLastGroupCommand{});
    REQUIRE(wait_for(engine, [](const auto& s){return s.page_setups.size()==1;}));
    REQUIRE(engine.snapshot().page_setups.front()==setup);
    engine.stop();
}
TEST_CASE("Replacing and deleting a page setup restore its complete settings", "[pagesetup][undo]") {
    GeometryEngine engine; engine.start();
    PageSetup before; before.name="Review"; before.style=1; before.scale_den=20;
    engine.submit(AddPageSetupCommand{before});
    REQUIRE(wait_for(engine, [](const auto& s){return s.page_setups.size()==1;}));
    auto after=before; after.paper="ISO A3"; after.paper_w_mm=420; after.paper_h_mm=297; after.style=2;
    engine.submit(AddPageSetupCommand{after});
    REQUIRE(wait_for(engine, [&](const auto& s){return s.page_setups.front()==after;}));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_for(engine, [&](const auto& s){return s.page_setups.size()==1 && s.page_setups.front()==before;}));
    engine.submit(RedoLastGroupCommand{});
    REQUIRE(wait_for(engine, [&](const auto& s){return s.page_setups.size()==1 && s.page_setups.front()==after;}));
    engine.submit(RemovePageSetupCommand{"Review"});
    REQUIRE(wait_for(engine, [](const auto& s){return s.page_setups.empty();}));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_for(engine, [&](const auto& s){return s.page_setups.size()==1 && s.page_setups.front()==after;}));
    engine.submit(RedoLastGroupCommand{});
    REQUIRE(wait_for(engine, [](const auto& s){return s.page_setups.empty();}));
    engine.stop();
}

TEST_CASE("Importing several page setups is one undo step", "[pagesetup][undo]") {
    GeometryEngine engine;
    engine.start();
    PageSetup original;
    original.name = "Review";
    engine.submit(AddPageSetupCommand{original});
    REQUIRE(wait_for(engine, [](const auto& s) { return s.page_setups.size() == 1; }));
    auto replacement = original;
    replacement.scale_den = 25;
    replacement.fit = false;
    auto detail = replacement;
    detail.name = "Detail";
    engine.submit(AddPageSetupCommand{replacement, 10});
    engine.submit(AddPageSetupCommand{detail, 10});
    REQUIRE(wait_for(engine, [](const auto& s) { return s.page_setups.size() == 2; }));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_for(engine, [&](const auto& s) {
        return s.page_setups.size() == 1 && s.page_setups.front() == original;
    }));
    engine.submit(RedoLastGroupCommand{});
    REQUIRE(wait_for(engine, [](const auto& s) { return s.page_setups.size() == 2; }));
    REQUIRE(engine.snapshot().page_setups[0] == replacement);
    REQUIRE(engine.snapshot().page_setups[1] == detail);
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_for(engine, [](const auto& s) { return s.page_setups.size() == 1; }));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_for(engine, [](const auto& s) { return s.page_setups.empty(); }));
    engine.stop();
}

TEST_CASE("Page setup edits clear redo but unchanged and invalid edits preserve it", "[pagesetup][undo]") {
    GeometryEngine engine;
    engine.start();
    PageSetup original;
    original.name = "Review";
    engine.submit(AddPageSetupCommand{original});
    engine.submit(AddLineCommand{{0, 0}, {10, 0}, 10});
    REQUIRE(wait_for(engine, [](const auto& s) { return s.line_vertices.size() == 2; }));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_for(engine, [](const auto& s) { return s.line_vertices.empty(); }));
    SECTION("Unchanged setup") {
        engine.submit(AddPageSetupCommand{original});
    }
    SECTION("Invalid setup") {
        auto invalid = original;
        invalid.scale_den = 0;
        engine.submit(AddPageSetupCommand{invalid});
    }
    SECTION("Missing setup") {
        engine.submit(RemovePageSetupCommand{"Missing"});
    }
    SECTION("A replacement clears redo") {
        auto replacement = original;
        replacement.paper_w_mm = 420;
        engine.submit(AddPageSetupCommand{replacement});
        REQUIRE(wait_for(engine, [&](const auto& s) { return s.page_setups.front() == replacement; }));
        engine.submit(RedoLastGroupCommand{});
        engine.submit(AddPageSetupCommand{replacement});
        REQUIRE(wait_for(engine, [](const auto& s) { return s.status.find("unchanged") != std::string::npos; }));
        REQUIRE(engine.snapshot().line_vertices.empty());
        engine.stop();
        return;
    }
    engine.submit(RedoLastGroupCommand{});
    REQUIRE(wait_for(engine, [](const auto& s) { return s.line_vertices.size() == 2; }));
    REQUIRE(engine.snapshot().page_setups.front() == original);
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_for(engine, [](const auto& s) { return s.line_vertices.empty(); }));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_for(engine, [](const auto& s) { return s.page_setups.empty(); }));
    engine.stop();
}

TEST_CASE("Page setups reject non-finite and unsupported plot settings", "[pagesetup]") {
    PageSetup setup;
    REQUIRE_FALSE(valid_page_setup(setup));
    setup.name = "Review";
    REQUIRE(valid_page_setup(setup));
    SECTION("Paper width") { setup.paper_w_mm = std::numeric_limits<double>::infinity(); }
    SECTION("Paper height") { setup.paper_h_mm = -1; }
    SECTION("Scale") { setup.scale_num = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("Offset") { setup.off_x_mm = std::numeric_limits<double>::infinity(); }
    SECTION("Window") { setup.win_min.x = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("Area") { setup.area = 3; }
    SECTION("Style") { setup.style = 3; }
    REQUIRE_FALSE(valid_page_setup(setup));
}
