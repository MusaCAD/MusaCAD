// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// Issue #25 (BLOCK / INSERT / WBLOCK / REGEN) and issue #32 (editable geometry in the
// properties palette). The pre-existing block import/resolution tests live in
// test_blocks.cpp.

#include "test_temp.hpp"
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/properties_registry.hpp"

using namespace musacad::core;
using Catch::Approx;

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
struct SilentOutput : musacad::command::CommandOutput {
    void append_line(const std::string& l) override { lines.push_back(l); }
    void set_prompt(const std::string&) override {}
    std::vector<std::string> lines;
};
struct ProcHarness {
    std::vector<Command> cmds;
    SilentOutput out;
    musacad::command::CommandProcessor proc{
        [this](Command c) { cmds.push_back(std::move(c)); }, nullptr, out};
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
PropertyValue numv(double n) {
    PropertyValue v;
    v.num = n;
    return v;
}
} // namespace

TEST_CASE("#25 BLOCK from a selection keeps the geometry in place, replaces it with an insert; INSERT places copies; WBLOCK writes it") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {10, 0}, 1});
    engine.submit(AddCircleCommand{{5, 5}, 2.0, 2});
    engine.submit(AddPointCommand{{50, 50}, 3, {}}); // a kind a block cannot hold yet
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 10 && s.points.size() == 1; }));
    engine.consume_snapshot();
    const Vec2 bmax = engine.snapshot().bounds_max;
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 3; }));
    engine.submit(DefineBlockCommand{"SYM", {0, 0}, 4});
    REQUIRE(wait_until(engine, [](const auto& s) {
        return s.status.find("Block \"SYM\" defined with 2 objects (1 unsupported left in place).") != std::string::npos;
    }));
    engine.consume_snapshot();
    const RenderSnapshot& s = engine.snapshot();
    REQUIRE(s.block_names.size() == 1);
    REQUIRE(s.block_names[0] == "SYM");
    // The insert draws the same strokes where they were: same extents.
    REQUIRE(s.bounds_max.x == Approx(bmax.x).margin(1e-6));
    REQUIRE(s.bounds_max.y == Approx(bmax.y).margin(1e-6));
    // ...and the selection is now the one insert.
    REQUIRE(s.selection.size() == 1);
    REQUIRE(s.selection[0].kind == EntityKind::Insert);

    // Undo restores the originals (one group).
    engine.submit(UndoLastGroupCommand{});
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s2) {
        return s2.selection.size() == 3 && s2.selection[0].kind != EntityKind::Insert;
    }));
    engine.submit(RedoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const auto& s2) { return s2.block_names.size() == 1; }));

    // INSERT by name at (100, 0), scale 2: the line's copy ends at x = 100 + 10*2.
    engine.submit(InsertBlockCommand{"SYM", {100, 0}, 2.0, 2.0, 0.0, 5});
    REQUIRE(wait_until(engine, [](const auto& s2) { return s2.bounds_max.x > 119.9; }));
    REQUIRE(engine.snapshot().bounds_max.x == Approx(120.0).margin(0.05));
    engine.submit(InsertBlockCommand{"NOPE", {0, 0}, 1.0, 1.0, 0.0, 6});
    REQUIRE(wait_until(engine, [](const auto& s2) { return s2.status.find("not found") != std::string::npos; }));

    // WBLOCK: the block as its own drawing, base point at the origin.
    const std::filesystem::path p = test_temp::dir() / "musacad_wblock.musa";
    engine.submit(WriteBlockCommand{"SYM", p.string()});
    REQUIRE(wait_until(engine, [](const auto& s2) { return s2.status.rfind("Wrote 2 objects", 0) == 0; }));
    io::Document doc;
    REQUIRE(io::load_native(p.string(), doc).ok);
    REQUIRE(doc.lines.size() == 1);
    REQUIRE(doc.circles.size() == 1);
    REQUIRE(doc.circles[0].center == Vec2{5, 5});
    std::filesystem::remove(p);

    engine.submit(RegenCommand{});
    REQUIRE(wait_until(engine, [](const auto& s2) { return s2.status == "Regenerating model."; }));
    engine.stop();
}

TEST_CASE("#25 BLOCK / INSERT / WBLOCK command flows") {
    {
        ProcHarness h;
        h.proc.set_selection_count(2);
        h.proc.submit_line("-BLOCK");
        h.proc.submit_line("TITLE");
        h.proc.submit_line("10,20");
        h.proc.submit_line("");
        const auto* d = h.last<DefineBlockCommand>();
        REQUIRE(d != nullptr);
        REQUIRE(d->name == "TITLE");
        REQUIRE(d->base == Vec2{10, 20});
    }
    {
        ProcHarness h;
        h.proc.set_block_names({"TITLE", "BOLT"});
        h.proc.submit_line("I");
        h.proc.submit_line("BOLT");
        h.proc.submit_line("5,5");
        h.proc.submit_line("2");
        h.proc.submit_line("");
        h.proc.submit_line("90");
        const auto* i = h.last<InsertBlockCommand>();
        REQUIRE(i != nullptr);
        REQUIRE(i->name == "BOLT");
        REQUIRE(i->pos == Vec2{5, 5});
        REQUIRE(i->scale_x == Approx(2.0));
        REQUIRE(i->scale_y == Approx(2.0)); // "use X scale factor"
        REQUIRE(i->rotation == Approx(kHalfPi));
        // An unknown name is refused at the prompt.
        h.proc.submit_line("INSERT");
        h.proc.submit_line("NOPE");
        REQUIRE(h.proc.has_active_command());
    }
    {
        ProcHarness h;
        h.proc.submit_line("WBLOCK");
        h.proc.submit_line("TITLE");
        h.proc.submit_line("/tmp/x.musa");
        const auto* w = h.last<WriteBlockCommand>();
        REQUIRE(w != nullptr);
        REQUIRE(w->name == "TITLE");
        REQUIRE(w->path == "/tmp/x.musa");
        h.proc.submit_line("W");
        h.proc.submit_line("");
        h.proc.submit_line("/tmp/all.musa");
        REQUIRE(h.last<WriteBlockCommand>()->name.empty()); // the whole drawing
    }
}

TEST_CASE("#32 properties palette: Center X/Y, Radius and End X/Y are editable and re-create the entity") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddCircleCommand{{0, 0}, 5.0, 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 10; }));
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
    engine.submit(SetPropertyCommand{PropertyId::GeomCenterX, numv(50.0), 2});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.bounds_max.x > 54.9; }));
    engine.submit(SetPropertyCommand{PropertyId::GeomRadius, numv(10.0), 3});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.bounds_max.x > 59.9; }));
    REQUIRE(engine.snapshot().bounds_min.x == Approx(40.0).margin(0.05));
    engine.submit(SetPropertyCommand{PropertyId::GeomRadius, numv(-1.0), 4}); // refused: unchanged
    engine.submit(RegenCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "Regenerating model."; }));
    REQUIRE(engine.snapshot().bounds_max.x == Approx(60.0).margin(0.05));

    engine.submit(NewDocumentCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.empty(); }));
    engine.submit(AddLineCommand{{0, 0}, {10, 0}, 5});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 2; }));
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
    engine.submit(SetPropertyCommand{PropertyId::GeomEndX, numv(30.0), 6});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.bounds_max.x > 29.9; }));
    engine.submit(SetPropertyCommand{PropertyId::GeomStartY, numv(-7.0), 7});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.bounds_min.y < -6.9; }));
    // The summary reports the edited numbers.
    bool saw = false;
    for (const auto& f : engine.snapshot().selection_summary.fields) {
        if (f.id == PropertyId::GeomEndX) {
            saw = f.value.num == Approx(30.0);
        }
    }
    REQUIRE(saw);
    engine.stop();
}

TEST_CASE("BTESTBLOCK isolates unsaved editor content and restores selection and undo history", "[block-test]") {
    namespace fs = std::filesystem;
    const fs::path input = test_temp::dir() / "musacad_block_test_input.musa";
    const fs::path output = test_temp::dir() / "musacad_block_test_output.musa";
    const fs::path forbidden = test_temp::dir() / "musacad_block_test_forbidden.musa";
    fs::remove(forbidden);
    io::Document doc;
    io::DocBlockDef block;
    block.name = "BOX";
    block.base = {5, 5};
    block.units = 4;
    block.lines.push_back(io::DocLine{{0, 0}, {10, 0}, {}});
    doc.block_defs.push_back(block);
    io::DocInsert reference;
    reference.block_name = "BOX";
    reference.pos = {100, 100};
    doc.inserts.push_back(reference);
    doc.circles.push_back(io::DocCircle{{50, 50}, 3, {}});
    REQUIRE(io::save_native(doc, input.string()).ok);

    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {9999, 9999}, 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.has_bounds; }));
    const auto other_doc = engine.snapshot().active_document_id;
    engine.submit(CreateDocumentCommand{});
    engine.submit(OpenDocumentCommand{input.string()});
    engine.submit(BlockEditCommand{BlockEditCommand::Op::Open, "BOX", true, 10});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.block_editor; }));
    engine.submit(AddLineCommand{{0, 10}, {20, 10}, 11});
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 2; }));
    const auto selected = engine.snapshot().selection;
    const auto doc_id = engine.snapshot().active_document_id;
    const auto editor_dirty = engine.snapshot().dirty;
    const auto editor_line_count = engine.snapshot().line_vertices.size();

    engine.submit(BlockEditCommand{BlockEditCommand::Op::Test, {}, true, 12});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.block_test; }));
    REQUIRE(engine.snapshot().block_editor);
    REQUIRE(engine.snapshot().selection.size() == 1);
    REQUIRE(engine.snapshot().selection[0].kind == EntityKind::Insert);
    REQUIRE(engine.snapshot().bounds_max.x == Approx(20.0)); // includes the unsaved line
    REQUIRE(engine.snapshot().bounds_max.y == Approx(10.0)); // no host circle or distant reference
    REQUIRE(engine.snapshot().dirty == editor_dirty);

    engine.submit(MoveSelectionCommand{{200, 0}, 13});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.bounds_max.x > 200; }));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.bounds_max.x < 21; }));
    engine.submit(RedoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.bounds_max.x > 200; }));

    engine.submit(SaveDocumentCommand{forbidden.string()});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status.find("before saving or changing drawings") != std::string::npos; }));
    REQUIRE_FALSE(fs::exists(forbidden));
    engine.submit(CreateDocumentCommand{});
    engine.submit(SwitchDocumentCommand{other_doc});
    engine.submit(CloseDocumentCommand{other_doc});
    engine.submit(BlockEditCommand{BlockEditCommand::Op::Save, {}, true, 14});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status.find("before editing or saving the definition") != std::string::npos; }));
    engine.submit(BlockEditCommand{BlockEditCommand::Op::Test, {}, true, 14});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.block_test && s.bounds_max.x < 21; }));
    REQUIRE(engine.snapshot().documents.size() == 2);
    REQUIRE(engine.snapshot().active_document_id == doc_id);

    engine.submit(BlockEditCommand{BlockEditCommand::Op::CloseTest, {}, true, 15});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.block_editor && !s.block_test; }));
    REQUIRE(engine.snapshot().selection == selected);
    REQUIRE(engine.snapshot().line_vertices.size() == editor_line_count);
    REQUIRE(engine.snapshot().dirty == editor_dirty);
    REQUIRE(engine.snapshot().active_document_id == doc_id);
    // Undo belongs to the editor again: it removes the line drawn before the test.
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.bounds_max.y < 1; }));
    engine.submit(BlockEditCommand{BlockEditCommand::Op::Close, {}, true, 16});
    REQUIRE(wait_until(engine, [](const auto& s) { return !s.block_editor; }));
    REQUIRE(engine.snapshot().bounds_max == Vec2{105, 95});
    engine.submit(SaveDocumentCommand{output.string()});
    REQUIRE(wait_until(engine, [](const auto& s) { return !s.dirty; }));
    io::Document result;
    REQUIRE(io::load_native(output.string(), result).ok);
    REQUIRE(result.block_defs.size() == 1);
    REQUIRE(result.block_defs[0].lines.size() == 1);
    REQUIRE(result.block_defs[0].base == Vec2{5, 5});
    REQUIRE(result.block_defs[0].units == 4);
    REQUIRE(result.inserts.size() == 1);
    REQUIRE(result.inserts[0].pos == Vec2{100, 100});
    REQUIRE(result.circles.size() == 1);
    REQUIRE(result.lines.empty());
    engine.submit(SwitchDocumentCommand{other_doc});
    REQUIRE(wait_until(engine, [&](const auto& s) { return s.active_document_id == other_doc; }));
    REQUIRE(engine.snapshot().bounds_max == Vec2{9999, 9999});
    REQUIRE(engine.snapshot().dirty);
    engine.stop();
    fs::remove(input);
    fs::remove(output);
}

TEST_CASE("Block test commands require an editor and an active test respectively", "[block-test]") {
    GeometryEngine engine;
    engine.start();
    engine.submit(BlockEditCommand{BlockEditCommand::Op::Test});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "The Block Editor is not open (BEDIT first)."; }));
    REQUIRE_FALSE(engine.snapshot().block_test);
    engine.submit(BlockEditCommand{BlockEditCommand::Op::CloseTest});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "No block test is open (BTESTBLOCK first)."; }));
    REQUIRE_FALSE(engine.snapshot().block_test);
    engine.stop();

    ProcHarness h;
    h.proc.submit_line("BTESTBLOCK");
    REQUIRE(h.last<BlockEditCommand>() != nullptr);
    REQUIRE(h.last<BlockEditCommand>()->op == BlockEditCommand::Op::Test);
    h.proc.submit_line("BCLOSETEST");
    REQUIRE(h.last<BlockEditCommand>()->op == BlockEditCommand::Op::CloseTest);
}

TEST_CASE("Block tests reject empty or unsupported content without leaving the editor", "[block-test]") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {10, 0}, 1});
    engine.submit(SelectAllCommand{});
    engine.submit(DefineBlockCommand{"BOX", {}, 2});
    engine.submit(BlockEditCommand{BlockEditCommand::Op::Open, "BOX", true, 3});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.block_editor; }));

    SECTION("unsupported objects remain available for correction") {
        engine.submit(AddPointCommand{{25, 25}, 4, {}});
        engine.submit(BlockEditCommand{BlockEditCommand::Op::Test});
        REQUIRE(wait_until(engine, [](const auto& s) { return s.status.find("Remove or convert") != std::string::npos; }));
        REQUIRE(engine.snapshot().points.size() == 1);
    }
    SECTION("an empty block cannot be tested") {
        engine.submit(SelectAllCommand{});
        engine.submit(EraseSelectionCommand{4});
        engine.submit(BlockEditCommand{BlockEditCommand::Op::Test});
        REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "Add objects to the block before testing it."; }));
    }
    REQUIRE(engine.snapshot().block_editor);
    REQUIRE_FALSE(engine.snapshot().block_test);
    engine.stop();
}

TEST_CASE("BTESTBLOCK does not interrupt in-place reference editing", "[block-test]") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {10, 0}, 1});
    engine.submit(SelectAllCommand{});
    engine.submit(DefineBlockCommand{"BOX", {}, 2});
    engine.submit(RefEditCommand{{5, 0}, 1.0, 3});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status.find("REFCLOSE") != std::string::npos; }));
    engine.submit(BlockEditCommand{BlockEditCommand::Op::Test});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "The Block Editor is not open (BEDIT first)."; }));
    REQUIRE_FALSE(engine.snapshot().block_test);
    engine.submit(RefCloseCommand{false, 4});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1 && s.selection[0].kind == EntityKind::Insert; }));
    engine.stop();
}

TEST_CASE("Block tests retain nested definitions for display and plotting", "[block-test]") {
    const auto input = test_temp::dir() / "musacad_nested_block_test.musa";
    io::Document doc;
    io::DocBlockDef child;
    child.name = "CHILD";
    child.lines.push_back(io::DocLine{{0, 0}, {10, 0}, {}});
    doc.block_defs.push_back(child);
    io::DocBlockDef parent;
    parent.name = "PARENT";
    parent.lines.push_back(io::DocLine{{0, 0}, {10, 0}, {}});
    io::DocInsert nested;
    nested.block_name = "CHILD";
    nested.pos = {100, 10};
    parent.inserts.push_back(nested);
    doc.block_defs.push_back(parent);
    io::DocInsert reference;
    reference.block_name = "PARENT";
    reference.pos = {1000, 1000};
    doc.inserts.push_back(reference);
    REQUIRE(io::save_native(doc, input.string()).ok);
    GeometryEngine engine;
    engine.start();
    engine.submit(OpenDocumentCommand{input.string()});
    engine.submit(BlockEditCommand{BlockEditCommand::Op::Open, "PARENT", true, 1});
    engine.submit(BlockEditCommand{BlockEditCommand::Op::Test});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.block_test; }));
    REQUIRE(engine.snapshot().bounds_max == Vec2{110, 10});
    REQUIRE(engine.snapshot().line_vertices.size() == 4);
    const auto before = engine.plot_snapshot_version();
    engine.submit(BuildPlotSnapshotCommand{0.01});
    REQUIRE(wait_until(engine, [&](const auto&) { return engine.plot_snapshot_version() != before; }));
    REQUIRE(engine.plot_snapshot().line_vertices.size() == 4);
    engine.submit(BlockEditCommand{BlockEditCommand::Op::CloseTest});
    engine.submit(BlockEditCommand{BlockEditCommand::Op::Close, {}, false, 2});
    REQUIRE(wait_until(engine, [](const auto& s) { return !s.block_editor; }));
    REQUIRE(engine.snapshot().bounds_max == Vec2{1110, 1010});
    engine.stop();
    std::filesystem::remove(input);
}

TEST_CASE("WBLOCK writes the attribute definitions, and .musa when the name has no extension") {
    namespace fs = std::filesystem;
    GeometryEngine e;
    e.start();
    AddAttDefCommand att{};
    att.text.content = "TAG1";
    att.text.height = 1.0;
    att.text.pos = {0, 2};
    att.prompt = "Tag";
    att.def = "x";
    e.submit(AddLineCommand{{0, 0}, {10, 0}, 1});
    e.submit(att);
    e.submit(SelectAllCommand{});
    e.submit(DefineBlockCommand{"TAG", {0, 0}, 2});
    const fs::path base = test_temp::dir() / "musacad_wblock_att";
    fs::remove(base);
    fs::remove(fs::path(base).concat(".musa"));
    e.submit(WriteBlockCommand{"TAG", base.string()});
    REQUIRE(wait_until(e, [](const auto& s) { return s.status.rfind("Wrote 2 objects to ", 0) == 0; }));
    REQUIRE_FALSE(fs::exists(base));
    io::Document d;
    REQUIRE(io::load_native(fs::path(base).concat(".musa").string(), d).ok);
    REQUIRE(d.attdefs.size() == 1);
    REQUIRE(d.attdefs[0].text.content == "TAG1");
    REQUIRE(d.attdefs[0].prompt == "Tag");
    fs::remove(fs::path(base).concat(".musa"));
    e.stop();
}

TEST_CASE("WBLOCK takes the linetypes along") {
    namespace fs = std::filesystem;
    GeometryEngine e;
    e.start();
    e.submit(LoadLinetypesCommand{{LinetypeDef{"DOTTED", "dots", {0.0, -1.0}}, LinetypeDef{"MYDASH", "", {3.0, -1.0}}}});
    EntityProps dashed;
    dashed.linetype = static_cast<Linetype>(kFirstLoadedLinetype + 1);
    dashed.flags = static_cast<std::uint8_t>(dashed.flags & ~EntityProps::kLinetypeByLayer);
    e.submit(SetCurrentPropsCommand{dashed});
    e.submit(AddLineCommand{{0, 0}, {10, 0}, 1});
    e.submit(SelectAllCommand{});
    e.submit(DefineBlockCommand{"DASHED", {0, 0}, 2});
    const fs::path file = test_temp::dir() / "musacad_wblock_linetype.musa";
    fs::remove(file);
    e.submit(WriteBlockCommand{"DASHED", file.string()});
    REQUIRE(wait_until(e, [](const auto& s) { return s.status.rfind("Wrote 1 object to ", 0) == 0; }));
    io::Document d;
    REQUIRE(io::load_native(file.string(), d).ok);
    REQUIRE(d.lines.size() == 1);
    REQUIRE(d.linetypes.size() == 2);
    REQUIRE(d.lines[0].props.linetype == dashed.linetype);
    REQUIRE(d.linetypes[1].name == "MYDASH");
    REQUIRE(d.linetypes[1].pattern == std::vector<double>{3.0, -1.0});
    fs::remove(file);
    e.stop();
}

TEST_CASE("BSAVE says the block is saved, and the editor stays open", "[block-test]") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {10, 0}, 1});
    engine.submit(SelectAllCommand{});
    engine.submit(DefineBlockCommand{"BOX", {}, 2});
    engine.submit(BlockEditCommand{BlockEditCommand::Op::Open, "BOX", true, 3});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.block_editor; }));
    engine.submit(BlockEditCommand{BlockEditCommand::Op::Save, {}, true, 4});
    std::this_thread::sleep_for(std::chrono::milliseconds(300)); engine.consume_snapshot();
    INFO(engine.snapshot().status);
    REQUIRE(engine.snapshot().status == "Block \"BOX\" saved.");
    REQUIRE(engine.snapshot().block_editor);
    engine.stop();
}

TEST_CASE("PASTEBLOCK with nothing on the clipboard says the clipboard is empty") {
    GeometryEngine engine;
    engine.start();
    DefineBlockCommand define{"CLIP", {}, 1};
    define.pasted = true;
    engine.submit(PasteClipboardCommand{{0, 0}, 1, true});
    engine.submit(define);
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "Clipboard is empty."; }));
    engine.stop();
}
