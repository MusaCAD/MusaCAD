// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// XREF (#25): an attached drawing is a block that follows its file -- attach with its own
// blocks carried along, reload after the file changes, detach, the file forms, the command.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"

using namespace musacad::core;
using namespace musacad::core::io;

namespace {
struct SilentOutput : musacad::command::CommandOutput {
    void append_line(const std::string& l) override { lines.push_back(l); }
    void set_prompt(const std::string& p) override { prompts.push_back(p); }
    std::vector<std::string> lines;
    std::vector<std::string> prompts;
};
struct StubView : musacad::command::ViewControl {
    void zoom_extents() override {}
    void zoom_scale(double) override {}
    std::string open_file_dialog(const std::string&) override { return "/tmp/picked.musa"; }
};
struct ProcHarness {
    std::vector<Command> cmds;
    SilentOutput out;
    StubView view;
    musacad::command::CommandProcessor proc{
        [this](Command c) { cmds.push_back(std::move(c)); }, &view, out};
    template <class T>
    const T* last() const {
        const T* found = nullptr;
        for (const Command& c : cmds) {
            if (const auto* p = std::get_if<T>(&c)) {
                found = p;
            }
        }
        return found;
    }
};
template <class Pred>
bool wait_until(GeometryEngine& e, Pred pred) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        e.consume_snapshot();
        if (pred(e.snapshot())) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    e.consume_snapshot();
    return pred(e.snapshot());
}
int segments_near(const RenderSnapshot& s, Vec2 a, Vec2 b, double tol = 1e-6) {
    int n = 0;
    for (std::size_t i = 0; i + 1 < s.line_vertices.size(); i += 2) {
        const Vec2 p = s.line_vertices[i];
        const Vec2 q = s.line_vertices[i + 1];
        const bool fwd = std::abs(p.x - a.x) < tol && std::abs(p.y - a.y) < tol && std::abs(q.x - b.x) < tol && std::abs(q.y - b.y) < tol;
        const bool rev = std::abs(p.x - b.x) < tol && std::abs(p.y - b.y) < tol && std::abs(q.x - a.x) < tol && std::abs(q.y - a.y) < tol;
        n += (fwd || rev) ? 1 : 0;
    }
    return n;
}
std::filesystem::path temp_dir() {
    const auto dir = std::filesystem::temp_directory_path() / "musacad_xref_tests";
    std::filesystem::create_directories(dir);
    return dir;
}
/// A source drawing, `part.musa` in the folder `case_dir` of its own (ctest runs the cases
/// side by side): a line of `len`, a block SUB (a 5-unit circle) inserted at (20, 0).
std::string write_source(double len, const char* case_dir) {
    Document doc;
    doc.lines.push_back(DocLine{{0, 0}, {len, 0}});
    DocBlockDef sub;
    sub.name = "SUB";
    sub.circles.push_back(DocCircle{{0, 0}, 5.0});
    doc.block_defs.push_back(sub);
    DocInsert in;
    in.block_name = "SUB";
    in.pos = {20, 0};
    doc.inserts.push_back(in);
    const auto dir = temp_dir() / case_dir;
    std::filesystem::create_directories(dir);
    const std::string path = (dir / "part.musa").string();
    std::ofstream(path) << serialize_native(doc);
    return path;
}
} // namespace

TEST_CASE("#25 XREF attach / reload / detach: a block that follows its file, nested blocks carried along") {
    const std::string src = write_source(10.0, "attach");
    GeometryEngine engine;
    engine.start();
    engine.submit(XrefAttachCommand{src, {100, 0}, 2.0, 0.0, 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.block_names.size() == 2; }));
    {
        const RenderSnapshot& s = engine.snapshot();
        bool part = false;
        bool sub = false;
        for (const std::string& n : s.block_names) {
            part = part || n == "part";
            sub = sub || n == "part|SUB";
        }
        CHECK(part);
        CHECK(sub);
    }
    // The reference draws the line at scale 2 and the nested circle around (140, 0).
    REQUIRE(wait_until(engine, [](const auto& s) { return segments_near(s, {100, 0}, {120, 0}) == 1; }));
    bool circle_near = false;
    for (const Vec2& v : engine.snapshot().line_vertices) {
        circle_near = circle_near || (std::abs(v.x - 150.0) < 0.5 && std::abs(v.y) < 0.5); // rightmost point
    }
    CHECK(circle_near);

    // The file changes; Reload picks it up.
    write_source(50.0, "attach");
    engine.submit(XrefReloadCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return segments_near(s, {100, 0}, {200, 0}) == 1; }));
    engine.submit(XrefListCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status.find("part <- ") != std::string::npos; }));

    // A block of the same name that is not an xref blocks a second attach.
    engine.submit(XrefDetachCommand{"nope", 2});
    engine.submit(XrefDetachCommand{"part", 3});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.block_names.empty() && s.line_vertices.empty(); }));
    engine.submit(UndoLastGroupCommand{}); // the reference comes back; its definition is gone
    engine.submit(AddLineCommand{{0, 50}, {10, 50}, 4});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() >= 2; }));
    engine.stop();
}

TEST_CASE("REFEDIT refuses an xref, as -BEDIT does") {
    const std::string src = write_source(10.0, "refedit");
    GeometryEngine engine;
    engine.start();
    engine.submit(XrefAttachCommand{src, {100, 0}, 2.0, 0.0, 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.block_names.size() == 2; }));
    engine.submit(RefEditCommand{{110, 0}, 1.0, 2});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "\"part\" is an xref: edit its drawing, then XREF Reload."; }));
    engine.stop();
}

TEST_CASE("#25 XREF: native v32 and DXF keep the source path; a drawing re-reads its xrefs on open") {
    const std::string src = write_source(30.0, "paths");
    Document doc;
    DocBlockDef b;
    b.name = "part";
    b.xref_path = src;
    b.lines.push_back(DocLine{{0, 0}, {1, 0}}); // a stale copy
    doc.block_defs.push_back(b);
    DocInsert in;
    in.block_name = "part";
    doc.inserts.push_back(in);
    Document rt;
    REQUIRE(parse_native(serialize_native(doc), rt).ok);
    REQUIRE(rt.block_defs.size() == 1);
    CHECK(rt.block_defs[0].xref_path == src);
    const std::string dxf = serialize_dxf(doc);
    CHECK(dxf.find("\n70\n4\n") != std::string::npos);
    Document from_dxf;
    REQUIRE(parse_dxf(dxf, from_dxf).ok);
    REQUIRE(from_dxf.block_defs.size() == 1);
    CHECK(from_dxf.block_defs[0].xref_path == src);

    // Opening a drawing with an xref re-reads it: the stale 1-unit line becomes 30.
    const std::string host = (temp_dir() / "paths" / "host.musa").string();
    std::filesystem::remove(host);
    std::ofstream(host) << serialize_native(doc);
    GeometryEngine engine;
    engine.start();
    engine.submit(OpenDocumentCommand{host, false, false});
    REQUIRE(wait_until(engine, [](const auto& s) { return segments_near(s, {0, 0}, {30, 0}) == 1; }));
    engine.stop();
}

TEST_CASE("#25 commands: XREF Attach (typed path and the dialog), Detach, Reload, ?") {
    ProcHarness h;
    h.proc.submit_line("XREF");
    h.proc.submit_line("");
    h.proc.submit_line("/tmp/part.musa");
    h.proc.submit_line("5,5");
    h.proc.submit_line("2");
    h.proc.submit_line("90");
    const auto* a = h.last<XrefAttachCommand>();
    REQUIRE(a != nullptr);
    CHECK(a->path == "/tmp/part.musa");
    CHECK(a->pos == Vec2{5, 5});
    CHECK(a->scale == 2.0);
    CHECK(std::abs(a->rotation - kPi / 2.0) < 1e-9);
    h.proc.submit_line("XR");
    h.proc.submit_line("A");
    h.proc.submit_line("~");
    h.proc.submit_line("");
    h.proc.submit_line("");
    h.proc.submit_line("");
    CHECK(h.last<XrefAttachCommand>()->path == "/tmp/picked.musa");
    h.proc.submit_line("XREF");
    h.proc.submit_line("D");
    h.proc.submit_line("part");
    CHECK(h.last<XrefDetachCommand>()->name == "part");
    h.proc.submit_line("XREF");
    h.proc.submit_line("R");
    h.proc.submit_line("");
    CHECK(h.last<XrefReloadCommand>()->name.empty());
    h.proc.submit_line("XREF");
    h.proc.submit_line("?");
    CHECK(h.last<XrefListCommand>() != nullptr);
}

TEST_CASE("#174 XREF Bind makes the reference part of the drawing, and undoes in one step") {
    const std::string src = write_source(10.0, "bind");
    GeometryEngine engine;
    engine.start();
    engine.submit(XrefAttachCommand{src, {0, 0}, 1.0, 0.0, 1});
    const auto has = [](const RenderSnapshot& s, const char* name) {
        return std::find(s.block_names.begin(), s.block_names.end(), name) != s.block_names.end();
    };
    REQUIRE(wait_until(engine, [&](const auto& s) { return has(s, "part|SUB"); }));
    engine.submit(XrefBindCommand{"PART", false, 2});
    REQUIRE(wait_until(engine, [&](const auto& s) { return has(s, "part$0$SUB") && !has(s, "part|SUB"); }));
    // Its file no longer matters: a reload finds no xref.
    write_source(50.0, "bind");
    engine.submit(XrefReloadCommand{});
    engine.submit(SyncCommand{7});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.sync_id == 7; }));
    CHECK(segments_near(engine.snapshot(), {0, 0}, {10, 0}) == 1);
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_until(engine, [&](const auto& s) { return has(s, "part|SUB") && !has(s, "part$0$SUB"); }));
    engine.submit(XrefReloadCommand{"part"});
    REQUIRE(wait_until(engine, [](const auto& s) { return segments_near(s, {0, 0}, {50, 0}) == 1; }));
    // Insert: the nested block goes by its own name.
    engine.submit(XrefBindCommand{"*", true, 3});
    REQUIRE(wait_until(engine, [&](const auto& s) { return has(s, "SUB"); }));
    engine.stop();
}

TEST_CASE("#174 XREF Path: read from another file, undone and redone") {
    const std::string one = write_source(10.0, "path1");
    const std::string two = write_source(33.0, "path2");
    GeometryEngine engine;
    engine.start();
    engine.submit(XrefAttachCommand{one, {0, 0}, 1.0, 0.0, 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return segments_near(s, {0, 0}, {10, 0}) == 1; }));
    engine.submit(XrefPathCommand{"part", two, 2});
    REQUIRE(wait_until(engine, [](const auto& s) { return segments_near(s, {0, 0}, {33, 0}) == 1; }));
    engine.submit(XrefPathCommand{"part", two + ".absent", 3}); // refused: nothing changes
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return segments_near(s, {0, 0}, {10, 0}) == 1; }));
    engine.submit(RedoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return segments_near(s, {0, 0}, {33, 0}) == 1; }));
    engine.stop();
}

TEST_CASE("#174 commands: XREF Bind and Path") {
    ProcHarness h;
    for (const char* line : {"XREF", "B", "part", "I"}) {
        h.proc.submit_line(line);
    }
    REQUIRE(h.last<XrefBindCommand>() != nullptr);
    CHECK(h.last<XrefBindCommand>()->name == "part");
    CHECK(h.last<XrefBindCommand>()->insert);
    for (const char* line : {"XREF", "P", "part", "~"}) {
        h.proc.submit_line(line);
    }
    REQUIRE(h.last<XrefPathCommand>() != nullptr);
    CHECK(h.last<XrefPathCommand>()->path == "/tmp/picked.musa");
}

TEST_CASE("#174 XREF Overlay: shown here, not passed on") {
    const std::string part = write_source(10.0, "overlay");
    const std::string host = (std::filesystem::path(part).parent_path() / "host.musa").string();
    GeometryEngine engine;
    engine.start();
    engine.submit(XrefAttachCommand{part, {0, 0}, 1.0, 0.0, 1, true});
    engine.submit(AddLineCommand{{0, 40}, {7, 40}, 2});
    REQUIRE(wait_until(engine, [](const auto& s) {
        return segments_near(s, {0, 0}, {10, 0}) == 1 && segments_near(s, {0, 40}, {7, 40}) == 1;
    }));
    engine.submit(SaveDocumentCommand{host});
    REQUIRE(wait_until(engine, [&](const auto&) {
        Document saved;
        return load_native(host, saved).ok && !saved.block_defs.empty();
    }));
    engine.stop();
    Document doc;
    REQUIRE(load_native(host, doc).ok);
    const auto overlay = [](const Document& d) {
        return std::count_if(d.block_defs.begin(), d.block_defs.end(),
                             [](const DocBlockDef& b) { return b.xref_flags == BlockDef::kXrefOverlay; });
    };
    CHECK(overlay(doc) == 1);
    Document dxf;
    REQUIRE(parse_dxf(serialize_dxf(doc), dxf).ok);
    CHECK(overlay(dxf) == 1);

    // The host attached to a third drawing: its line comes along, the overlay does not --
    // until it is an attachment.
    GeometryEngine third;
    third.start();
    third.submit(XrefAttachCommand{host, {0, 0}, 1.0, 0.0, 1});
    REQUIRE(wait_until(third, [](const auto& s) { return segments_near(s, {0, 40}, {7, 40}) == 1; }));
    CHECK(segments_near(third.snapshot(), {0, 0}, {10, 0}) == 0);
    for (DocBlockDef& b : doc.block_defs) {
        b.xref_flags = 0;
    }
    REQUIRE(save_native(doc, host).ok);
    third.submit(XrefReloadCommand{});
    CHECK(wait_until(third, [](const auto& s) { return segments_near(s, {0, 0}, {10, 0}) == 1; }));
    third.stop();
}

TEST_CASE("#174 XREF Unload keeps the reference, and undoes in one step") {
    const std::string part = write_source(10.0, "unload");
    GeometryEngine engine;
    engine.start();
    const auto shown = [&](std::size_t n) {
        return wait_until(engine, [&](const auto& s) { return static_cast<std::size_t>(segments_near(s, {0, 0}, {10, 0})) == n; });
    };
    engine.submit(XrefAttachCommand{part, {0, 0}, 1.0, 0.0, 1});
    REQUIRE(shown(1));
    engine.submit(XrefModeCommand{"part", XrefModeCommand::Mode::Unload, 2});
    REQUIRE(shown(0));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(shown(1));
    engine.submit(RedoLastGroupCommand{});
    REQUIRE(shown(0));
    // Reload without a name leaves it; with its name it is back, which undoes too.
    engine.submit(XrefReloadCommand{"", 3});
    engine.submit(SyncCommand{11});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.sync_id == 11; }));
    CHECK(segments_near(engine.snapshot(), {0, 0}, {10, 0}) == 0);
    engine.submit(XrefReloadCommand{"part", 4});
    REQUIRE(shown(1));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(shown(0));
    engine.stop();
}

TEST_CASE("#174 commands: XREF Overlay, Unload, Type and pAthtype") {
    ProcHarness h;
    const auto run = [&](std::initializer_list<const char*> lines) {
        for (const char* line : lines) {
            h.proc.submit_line(line);
        }
    };
    run({"XREF", "O", "a.musa", "0,0", "1", "0"});
    REQUIRE(h.last<XrefAttachCommand>() != nullptr);
    CHECK(h.last<XrefAttachCommand>()->overlay);
    run({"XREF", "A", "a.musa", "0,0", "1", "0"});
    CHECK_FALSE(h.last<XrefAttachCommand>()->overlay);
    using Mode = XrefModeCommand::Mode;
    run({"XREF", "U", "*"});
    REQUIRE(h.last<XrefModeCommand>() != nullptr);
    CHECK(h.last<XrefModeCommand>()->mode == Mode::Unload);
    CHECK(h.last<XrefModeCommand>()->name == "*");
    run({"XREF", "T", "part", "O"});
    CHECK(h.last<XrefModeCommand>()->mode == Mode::Overlay);
    run({"XREF", "AT", "part", "R"});
    CHECK(h.last<XrefModeCommand>()->mode == Mode::RelativePath);
}

TEST_CASE("attribute values of references inside blocks go with the block, to other drawings too") {
    // A title block with a value of its own, placed in the drawing and inside another block.
    Document part;
    DocBlockDef title;
    title.name = "TITLE";
    DocAttDef number;
    number.text.content = "NUMBER";
    number.text.height = 2.5;
    number.def = "none";
    title.attdefs.push_back(number);
    part.block_defs.push_back(title);
    DocInsert placed;
    placed.block_name = "TITLE";
    placed.attribs.push_back(DocAttrib{"NUMBER", "A-101"});
    DocBlockDef sheet;
    sheet.name = "SHEET";
    sheet.inserts.push_back(placed);
    part.block_defs.push_back(sheet);
    part.inserts.push_back(placed);
    const auto value_in = [](const Document& d, const std::string& block) {
        for (const DocBlockDef& b : d.block_defs) {
            if (b.name == block && b.inserts.size() == 1 && b.inserts[0].attribs.size() == 1) {
                return b.inserts[0].attribs[0].value;
            }
        }
        return std::string("?");
    };
    GeometryStore store;
    populate_store(store, part);
    CHECK(value_in(document_from_store(store), "SHEET") == "A-101");

    const std::string dir = (std::filesystem::temp_directory_path() / "musacad_nested_attributes").string();
    std::filesystem::create_directories(dir);
    REQUIRE(save_native(part, dir + "/part.musa").ok);
    GeometryEngine engine;
    engine.start();
    engine.submit(AddTextCommand{{0, 50}, 2.5, 0.0, 0, "words of this drawing, in its own pool"});
    engine.submit(XrefAttachCommand{dir + "/part.musa", {0, 0}, 1.0, 0.0, 1});
    engine.submit(XrefBindCommand{"part", false, 2});
    engine.submit(SaveDocumentCommand{dir + "/host.musa"});
    engine.submit(SyncCommand{21});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.sync_id == 21; }));
    engine.stop();
    Document host;
    REQUIRE(load_native(dir + "/host.musa", host).ok);
    CHECK(value_in(host, "part") == "A-101");
    CHECK(value_in(host, "part$0$SHEET") == "A-101");
    std::filesystem::remove_all(dir);
}
