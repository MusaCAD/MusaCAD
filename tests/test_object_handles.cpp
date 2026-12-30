// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// Object handles: a number of its own that an object keeps through edits, undo and redo, saving
// and opening (.musa and DXF), and that is never given to a second object.

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "musacad/core/command.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"

using namespace musacad::core;

namespace {
template <class Pred>
bool wait_until(GeometryEngine& e, Pred pred) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        e.consume_snapshot();
        if (pred(e.snapshot())) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

std::string temp_path(const char* what, const char* ext = ".musa") {
    return (std::filesystem::temp_directory_path() /
            (std::string("musacad-handles-") + what + "-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ext))
        .string();
}

/// The drawing as saved: what the file holds, read back (false when it is not there in time).
bool try_saved(GeometryEngine& e, io::Document& doc) {
    const std::string path = temp_path("save");
    e.submit(SaveDocumentCommand{path});
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        e.consume_snapshot();
        if (std::filesystem::exists(path) && !e.snapshot().dirty && io::load_native(path, doc).ok) {
            std::filesystem::remove(path);
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}
io::Document saved(GeometryEngine& e) {
    io::Document doc;
    REQUIRE(try_saved(e, doc));
    return doc;
}

/// Every object's handle in the document, model space and blocks.
std::vector<std::uint64_t> all_handles(const io::Document& doc) {
    std::vector<std::uint64_t> out;
    io::for_each_entity_props(doc, [&](const char*, std::size_t, const ObjectProps& p) { out.push_back(p.handle); });
    for (const io::DocBlockDef& b : doc.block_defs) {
        io::for_each_entity_props(b, [&](const char*, std::size_t, const ObjectProps& p) { out.push_back(p.handle); });
    }
    return out;
}

bool all_distinct_and_set(const std::vector<std::uint64_t>& v) {
    const std::set<std::uint64_t> seen(v.begin(), v.end());
    return seen.size() == v.size() && !seen.contains(0);
}

/// Waits until the drawing holds `n` objects in model space (at least that many with `more`).
bool wait_entities(GeometryEngine& e, std::size_t n, bool more = false) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
        io::Document doc;
        if (try_saved(e, doc) && (more ? doc.entity_count() >= n : doc.entity_count() == n)) {
            return true;
        }
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
}

std::string hex(std::uint64_t h) {
    std::ostringstream o;
    o << std::uppercase << std::hex << h;
    return o.str();
}
} // namespace

TEST_CASE("The store gives each new object a handle and never uses one twice") {
    GeometryStore store;
    const EntityHandle a = store.add_line({0, 0}, {1, 0});
    const EntityHandle b = store.add_circle({0, 0}, 1.0);
    const std::uint64_t ha = store.handle_of(a);
    const std::uint64_t hb = store.handle_of(b);
    CHECK(ha == GeometryStore::kFirstHandle);
    CHECK(hb == ha + 1);
    CHECK(store.handle_seed() == hb + 1);
    CHECK(store.find_handle(ha) == a);
    CHECK(store.find_handle(hb) == b);
    CHECK(store.find_handle(hb + 1).is_null());

    SECTION("an erased object's handle is not given again") {
        REQUIRE(store.remove(a));
        CHECK(store.find_handle(ha).is_null());
        CHECK(store.handle_of(a) == 0);
        const EntityHandle c = store.add_line({0, 0}, {2, 0});
        CHECK(store.handle_of(c) == hb + 1);
        CHECK(store.handle_seed() == hb + 2);
    }
    SECTION("an object made again with its handle keeps it, and the seed stays") {
        REQUIRE(store.remove(a));
        store.give_next_handle(ha);
        const EntityHandle again = store.add_line({5, 5}, {6, 5});
        CHECK(store.handle_of(again) == ha);
        CHECK(store.find_handle(ha) == again);
        CHECK(store.handle_seed() == hb + 1);
    }
    SECTION("a copy that was given its source's handle gets a new one") {
        store.give_next_handle(ha);
        const EntityHandle copy = store.add_line({0, 1}, {1, 1});
        CHECK(store.handle_of(copy) != ha);
        CHECK(store.find_handle(ha) == a);
        CHECK(store.find_handle(store.handle_of(copy)) == copy);
    }
    SECTION("properties do not change the handle") {
        REQUIRE(store.set_props(a, EntityProps{}));
        CHECK(store.handle_of(a) == ha);
    }
    SECTION("a handle from a file lifts the seed above it, however large") {
        store.give_next_handle(0x7FFF'FFFF'FFFFull);
        const EntityHandle far = store.add_point({3, 3});
        CHECK(store.handle_of(far) == 0x7FFF'FFFF'FFFFull);
        CHECK(store.find_handle(0x7FFF'FFFF'FFFFull) == far);
        CHECK(store.handle_seed() == 0x8000'0000'0000ull);
        REQUIRE(store.remove(far));
        CHECK(store.find_handle(0x7FFF'FFFF'FFFFull).is_null());
    }
    SECTION("clear starts the numbers again") {
        store.clear();
        CHECK(store.handle_seed() == GeometryStore::kFirstHandle);
        CHECK(store.find_handle(ha).is_null());
    }
}

TEST_CASE("Objects of a block definition have handles, found apart from model space") {
    GeometryStore store;
    BlockDef def;
    def.name = "B";
    def.content.lines.push_back(LineData{{0, 0}, {1, 0}, {}});
    def.content.circles.push_back(CircleData{{0, 0}, 1.0, {}});
    const std::uint16_t block = store.add_block(def);
    const BlockContent& c = store.block(block)->content;
    REQUIRE(c.handles.lines.size() == 1);
    REQUIRE(c.handles.circles.size() == 1);
    REQUIRE(c.handles.lines[0] != 0);
    REQUIRE(c.handles.circles[0] != 0);
    CHECK(c.handles.lines[0] != c.handles.circles[0]);
    const EntityHandle line = store.add_line({0, 0}, {1, 1});
    CHECK(store.handle_of(line) != c.handles.lines[0]);
    CHECK(store.find_handle(c.handles.lines[0]).is_null());
    const auto found = store.find_block_object(c.handles.circles[0]);
    REQUIRE(found.has_value());
    CHECK(found->block == block);
    CHECK(found->kind == EntityKind::Circle);
    CHECK(found->index == 0);
    CHECK_FALSE(store.find_block_object(0).has_value());
    GeometryStore::clear_handles(def.content);
    CHECK(def.content.handles.lines.empty());
}

TEST_CASE("Handles stay through edits and undo, and a copy has its own") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {10, 0}, 1});
    engine.submit(AddCircleCommand{{5, 5}, 2.0, 2});
    REQUIRE(wait_entities(engine, 2));
    const io::Document first = saved(engine);
    REQUIRE(first.lines.size() == 1);
    REQUIRE(first.circles.size() == 1);
    const std::uint64_t line = first.lines[0].props.handle;
    const std::uint64_t circle = first.circles[0].props.handle;
    CHECK(line != 0);
    CHECK(circle != 0);
    CHECK(line != circle);

    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 2; }));

    SECTION("MOVE, ROTATE and SCALE replace the object and keep its handle") {
        engine.submit(MoveSelectionCommand{{0, 5}, 3});
        engine.submit(RotateSelectionCommand{{0, 0}, 0.5, 4});
        engine.submit(ScaleSelectionCommand{{0, 0}, 2.0, 5});
        REQUIRE(wait_entities(engine, 2));
        const io::Document now = saved(engine);
        REQUIRE(now.lines.size() == 1);
        REQUIRE(now.circles.size() == 1);
        CHECK(now.lines[0].props.handle == line);
        CHECK(now.circles[0].props.handle == circle);
    }
    SECTION("undo and redo of an edit and of an erase give the handles back") {
        engine.submit(MoveSelectionCommand{{0, 5}, 3});
        engine.submit(EraseSelectionCommand{4});
        REQUIRE(wait_entities(engine, 0));
        engine.submit(UndoLastGroupCommand{});
        REQUIRE(wait_entities(engine, 2));
        io::Document now = saved(engine);
        CHECK(now.lines[0].props.handle == line);
        CHECK(now.circles[0].props.handle == circle);
        engine.submit(UndoLastGroupCommand{});
        engine.submit(RedoLastGroupCommand{});
        engine.submit(RedoLastGroupCommand{});
        REQUIRE(wait_entities(engine, 0));
        engine.submit(UndoLastGroupCommand{});
        REQUIRE(wait_entities(engine, 2));
        now = saved(engine);
        CHECK(now.lines[0].props.handle == line);
        CHECK(now.circles[0].props.handle == circle);
    }
    SECTION("undo and redo of a creation bring back the same handle") {
        engine.submit(ClearSelectionCommand{});
        engine.submit(AddLineCommand{{0, 20}, {10, 20}, 6});
        REQUIRE(wait_entities(engine, 3));
        const io::Document two = saved(engine);
        REQUIRE(two.lines.size() == 2);
        const std::uint64_t made = two.lines[1].props.handle;
        CHECK(made != line);
        engine.submit(UndoLastGroupCommand{});
        REQUIRE(wait_entities(engine, 2));
        engine.submit(RedoLastGroupCommand{});
        REQUIRE(wait_entities(engine, 3));
        const io::Document again = saved(engine);
        REQUIRE(again.lines.size() == 2);
        CHECK(again.lines[1].props.handle == made);
        // The next new object does not take the handle of the one undone and made again.
        engine.submit(AddLineCommand{{0, 30}, {10, 30}, 7});
        REQUIRE(wait_entities(engine, 4));
        CHECK(all_distinct_and_set(all_handles(saved(engine))));
    }
    SECTION("COPY, MIRROR with a copy and ROTATE with a copy give new handles") {
        engine.submit(CopySelectionCommand{{0, 20}, 3});
        engine.submit(MirrorSelectionCommand{{0, 0}, {1, 0}, false, 4});
        engine.submit(RotateSelectionCommand{{0, 0}, 1.0, 5, true});
        REQUIRE(wait_entities(engine, 4, true));
        const io::Document now = saved(engine);
        const std::vector<std::uint64_t> all = all_handles(now);
        CHECK(all.size() >= 8);
        CHECK(all_distinct_and_set(all));
        CHECK(std::count(all.begin(), all.end(), line) == 1);
        CHECK(std::count(all.begin(), all.end(), circle) == 1);
    }
    SECTION("paste gives new handles, in the same drawing and in another tab") {
        engine.submit(CopyClipboardCommand{});
        engine.submit(PasteClipboardCommand{{20, 0}, 3, true});
        REQUIRE(wait_entities(engine, 4));
        const io::Document now = saved(engine);
        const std::vector<std::uint64_t> all = all_handles(now);
        CHECK(all.size() == 4);
        CHECK(all_distinct_and_set(all));
        engine.submit(CreateDocumentCommand{"Other"});
        REQUIRE(wait_entities(engine, 0));
        engine.submit(AddLineCommand{{0, 0}, {1, 0}, 8});
        engine.submit(PasteClipboardCommand{{0, 0}, 9, false});
        REQUIRE(wait_entities(engine, 3));
        const std::vector<std::uint64_t> other = all_handles(saved(engine));
        CHECK(other.size() == 3);
        CHECK(all_distinct_and_set(other));
    }
    engine.stop();
}

TEST_CASE("LIST shows the handle") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {10, 0}, 1});
    REQUIRE(wait_entities(engine, 1));
    const std::uint64_t handle = saved(engine).lines[0].props.handle;
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
    ListQueryCommand list;
    list.selection = true;
    const auto version = engine.snapshot().status_version;
    engine.submit(list);
    REQUIRE(wait_until(engine, [&](const auto& s) { return s.status_version > version; }));
    CHECK(engine.snapshot().status.find("Handle = " + hex(handle) + "\n") != std::string::npos);
    engine.stop();
}

TEST_CASE("The .musa file keeps handles and the seed; an older file gets handles on opening") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {10, 0}, 1});
    engine.submit(AddCircleCommand{{5, 5}, 2.0, 2});
    engine.submit(AddLineCommand{{0, 3}, {10, 3}, 3});
    REQUIRE(wait_entities(engine, 3));
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 3; }));
    engine.submit(DefineBlockCommand{"BLK", {0, 0}, 4});
    engine.submit(InsertBlockCommand{"BLK", {50, 0}, 1, 1, 0, 5, {}});
    REQUIRE(wait_entities(engine, 2)); // the reference the block made, and the one inserted

    const std::string path = temp_path("file");
    engine.submit(SaveDocumentCommand{path});
    io::Document doc;
    for (int i = 0; i < 2500 && !(std::filesystem::exists(path) && !engine.snapshot().dirty && io::load_native(path, doc).ok); ++i) {
        engine.consume_snapshot();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    REQUIRE(io::load_native(path, doc).ok);
    REQUIRE(doc.block_defs.size() == 1);
    REQUIRE(doc.inserts.size() == 2);
    const std::vector<std::uint64_t> handles = all_handles(doc);
    CHECK(handles.size() == 5); // the two references and the three objects of the block
    CHECK(all_distinct_and_set(handles));
    CHECK(doc.handle_seed > *std::max_element(handles.begin(), handles.end()));

    SECTION("serialize and parse give the same drawing") {
        const std::string text = io::serialize_native(doc);
        CHECK(text.find("\nHANDSEED ") != std::string::npos);
        CHECK(text.find("\nHANDLES - INSERT 2 ") != std::string::npos);
        io::Document back;
        REQUIRE(io::parse_native(text, back).ok);
        CHECK(back == doc);
    }
    SECTION("opening again: the objects have the handles, new ones come after") {
        engine.submit(NewDocumentCommand{});
        REQUIRE(wait_entities(engine, 0));
        engine.submit(OpenDocumentCommand{path});
        REQUIRE(wait_entities(engine, 2));
        engine.submit(AddCircleCommand{{0, 0}, 1.0, 6});
        REQUIRE(wait_until(engine, [](const auto& s) { return s.dirty; }));
        const std::vector<std::uint64_t> now = all_handles(saved(engine));
        CHECK(now.size() == 6);
        CHECK(all_distinct_and_set(now));
        for (const std::uint64_t h : handles) {
            CHECK(std::count(now.begin(), now.end(), h) == 1);
        }
        CHECK(*std::max_element(now.begin(), now.end()) >= doc.handle_seed);
    }
    SECTION("a file before the handles: every object gets one when it is opened") {
        std::string text = io::serialize_native(doc);
        std::string old;
        std::istringstream in(text);
        for (std::string line; std::getline(in, line);) {
            if (line.rfind("HANDSEED", 0) == 0 || line.rfind("HANDLES", 0) == 0) {
                continue;
            }
            if (line.rfind("MUSACAD ", 0) == 0) {
                line = "MUSACAD 52";
            }
            old += line + "\n";
        }
        std::ofstream(path, std::ios::binary) << old;
        engine.submit(NewDocumentCommand{});
        REQUIRE(wait_entities(engine, 0));
        engine.submit(OpenDocumentCommand{path});
        REQUIRE(wait_entities(engine, 2));
        const std::vector<std::uint64_t> now = all_handles(saved(engine));
        CHECK(now.size() == 5);
        CHECK(all_distinct_and_set(now));
    }
    engine.stop();
    std::filesystem::remove(path);
}

TEST_CASE("A block made from objects has handles of its own; inserting and exploding") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {10, 0}, 1});
    engine.submit(AddCircleCommand{{5, 5}, 2.0, 2});
    REQUIRE(wait_entities(engine, 2));
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 2; }));
    const std::vector<std::uint64_t> before = all_handles(saved(engine));
    engine.submit(DefineBlockCommand{"BLK", {0, 0}, 3});
    REQUIRE(wait_entities(engine, 1));
    engine.submit(UndoLastGroupCommand{}); // the objects come back (with their handles)
    REQUIRE(wait_entities(engine, 2));
    const io::Document doc = saved(engine);
    const std::vector<std::uint64_t> all = all_handles(doc);
    CHECK(all_distinct_and_set(all)); // the block's objects are not the drawing's, though undone
    REQUIRE(doc.block_defs.size() == 1);
    for (const std::uint64_t h : before) {
        CHECK(std::count(all.begin(), all.end(), h) == 1);
    }

    SECTION("two references keep the definition's handles; EXPLODE makes new objects") {
        engine.submit(ClearSelectionCommand{});
        engine.submit(InsertBlockCommand{"BLK", {50, 0}, 1, 1, 0, 4, {}});
        engine.submit(InsertBlockCommand{"BLK", {80, 0}, 1, 1, 0, 5, {}});
        REQUIRE(wait_entities(engine, 4));
        io::Document two = saved(engine);
        REQUIRE(two.inserts.size() == 2);
        CHECK(two.inserts[0].props.handle != two.inserts[1].props.handle);
        CHECK(all_distinct_and_set(all_handles(two)));
        CHECK(two.block_defs[0].lines[0].props.handle == doc.block_defs[0].lines[0].props.handle);
        engine.submit(SelectAllCommand{});
        engine.submit(ExplodeSelectionCommand{6});
        REQUIRE(wait_entities(engine, 6, true));
        const io::Document done = saved(engine);
        const std::vector<std::uint64_t> now = all_handles(done);
        CHECK(all_distinct_and_set(now));
    }
    engine.stop();
}
