// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// FIND (#62) and TCASE (#77).

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/command/commands.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/native_format.hpp"

using namespace musacad::core;
using musacad::command::CommandOutput;
using musacad::command::CommandProcessor;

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

io::Document dump(GeometryEngine& engine, const char* name) {
    const std::filesystem::path p = std::filesystem::temp_directory_path() / name;
    engine.consume_snapshot();
    const std::uint64_t before = engine.snapshot().document_version;
    engine.submit(SaveDocumentCommand{p.string(), false});
    REQUIRE(wait_until(engine, [before](const auto& s) { return s.document_version > before; }));
    io::Document doc;
    REQUIRE(io::load_native(p.string(), doc).ok);
    std::filesystem::remove(p);
    return doc;
}

AddTextCommand text_at(Vec2 p, const char* s, std::uint64_t group) {
    AddTextCommand t;
    t.pos = p;
    t.content = s;
    t.group = group;
    return t;
}

bool has_text(const io::Document& doc, const std::string& s) {
    for (const auto& t : doc.texts) {
        if (t.content == s) {
            return true;
        }
    }
    return false;
}

struct Out : CommandOutput {
    std::vector<std::string> lines;
    std::string prompt;
    void append_line(const std::string& l) override { lines.push_back(l); }
    void set_prompt(const std::string& p) override { prompt = p; }
};
} // namespace

TEST_CASE("FIND selects the objects whose text matches; Replace All changes them in one step") {
    GeometryEngine engine;
    engine.start();
    engine.submit(text_at({0, 0}, "Steel beam", 1));
    engine.submit(text_at({0, 10}, "STEEL column, steelwork", 2));
    AddMTextCommand m;
    m.block.pos = {0, 20};
    m.content = "No steel here?\nsteel";
    m.group = 3;
    engine.submit(m);
    AddDimensionCommand d{static_cast<std::uint8_t>(DimType::Linear), {0, 30}, {10, 30}, {5, 35}, 0, 4};
    d.text_override = "<> steel";
    engine.submit(d);
    engine.submit(FindTextCommand{"steel", {}, false, false, false, false, 5});
    REQUIRE(wait_until(engine, [](const auto& s) {
        return s.status == "Found 6 matches in 4 objects; they are selected." && s.selection.size() == 4;
    }));
    engine.submit(FindTextCommand{"steel", {}, false, true, true, false, 6}); // as typed, whole words
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "Found 3 matches in 2 objects; they are selected."; }));
    engine.submit(FindTextCommand{"steel", "timber", true, false, true, false, 7});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "Replaced 5 matches in 4 objects."; }));
    io::Document doc = dump(engine, "musacad_find_replace.musa");
    REQUIRE(has_text(doc, "timber beam"));
    REQUIRE(has_text(doc, "timber column, steelwork"));
    REQUIRE(doc.mtexts[0].content == "No timber here?\ntimber");
    REQUIRE(doc.dims[0].text_override == "<> timber");
    engine.submit(UndoLastGroupCommand{});
    doc = dump(engine, "musacad_find_replace_undo.musa");
    REQUIRE(has_text(doc, "Steel beam"));
    engine.submit(FindTextCommand{"nothing", {}, false, false, false, false, 8});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "No matches found for \"nothing\"."; }));
    engine.stop();
}

TEST_CASE("TCASE changes the case of the selected text") {
    using M = TextCaseCommand::Mode;
    GeometryEngine engine;
    engine.start();
    engine.submit(text_at({0, 0}, "second LINE here. and more", 1));
    engine.submit(text_at({0, 10}, "first line", 2));
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 2; }));
    engine.submit(TextCaseCommand{M::Sentence, 3});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "2 text objects changed."; }));
    io::Document doc = dump(engine, "musacad_tcase.musa");
    REQUIRE(has_text(doc, "Second line here. And more"));
    REQUIRE(has_text(doc, "First line"));
    engine.submit(SelectAllCommand{});
    engine.submit(TextCaseCommand{M::Title, 4});
    engine.submit(SelectAllCommand{});
    engine.submit(TextCaseCommand{M::Toggle, 5});
    doc = dump(engine, "musacad_tcase2.musa");
    REQUIRE(has_text(doc, "fIRST lINE"));
    REQUIRE(has_text(doc, "sECOND lINE hERE. aND mORE"));
    engine.stop();

    std::vector<Command> cmds;
    Out out;
    CommandProcessor proc{[&cmds](Command c) { cmds.push_back(std::move(c)); }, nullptr, out};
    proc.submit_line("FIND");
    REQUIRE(out.prompt == "Enter the text to find: ");
    REQUIRE(proc.wants_free_text());
    proc.submit_line("old name");
    REQUIRE(out.prompt == "Enter the replacement text, or Enter to find only: ");
    proc.submit_line("new name");
    proc.submit_line("Y");
    REQUIRE(out.prompt == "Find whole words only [Yes/No] <No>: ");
    proc.submit_line("");
    const auto* f = std::get_if<FindTextCommand>(&cmds.back());
    REQUIRE(f != nullptr);
    REQUIRE(f->find == "old name");
    REQUIRE(f->replace == "new name");
    REQUIRE(f->do_replace);
    REQUIRE(f->match_case);
    REQUIRE_FALSE(f->whole_word);
    proc.set_selection_count(2);
    proc.submit_line("TCASE");
    REQUIRE(out.prompt == "Enter case [Sentence/Lower/Upper/Title/tOggle] <Upper>: ");
    proc.submit_line("T");
    REQUIRE(std::get_if<TextCaseCommand>(&cmds.back())->mode == M::Title);
}

TEST_CASE("ADDSELECTED draws the kind of object picked, on its layer and in its colour") {
    GeometryEngine engine;
    engine.start();
    Layer walls;
    walls.name = "Walls";
    engine.submit(AddLayerCommand{walls});
    EntityProps red;
    red.layer = 1;
    red.color = Rgb{255, 0, 0};
    red.set_color_by_layer(false);
    engine.submit(AddLineCommand{{0, 0}, {10, 0}, 1, red});
    REQUIRE(wait_until(engine, [](const auto& s) { return !s.line_vertices.empty(); }));
    engine.submit(PropsFromPickCommand{{5, 0}, 0.5, false});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.current_layer == 1; }));
    engine.submit(AddLineCommand{{0, 5}, {10, 5}, 2});
    engine.submit(PropsFromPickCommand{{}, 0.0, true});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.current_layer == 0; }));
    const io::Document doc = dump(engine, "musacad_addselected.musa");
    REQUIRE(doc.lines.size() == 2);
    for (const io::DocLine& l : doc.lines) {
        REQUIRE(l.props.layer == 1);
        REQUIRE(l.props.color == Rgb{255, 0, 0});
    }
    engine.stop();

    std::vector<Command> cmds;
    Out out;
    CommandProcessor proc{[&cmds](Command c) { cmds.push_back(std::move(c)); }, nullptr, out};
    proc.submit_line("ADDSELECTED");
    REQUIRE(out.prompt == "Select object: ");
    proc.set_hovered_kind(EntityKind::Line);
    proc.submit_line("5,0");
    proc.set_hovered_kind(std::nullopt);
    REQUIRE(std::get_if<PropsFromPickCommand>(&cmds.back())->pick == Vec2{5, 0});
    REQUIRE(out.prompt.rfind("Specify first point", 0) == 0);
    proc.submit_line("0,5");
    proc.submit_line("10,5");
    proc.submit_line("");
    REQUIRE(std::get_if<PropsFromPickCommand>(&cmds.back())->restore);
    REQUIRE_FALSE(proc.has_active_command());
}

TEST_CASE("TCASE preserves MTEXT font settings and field expressions") {
    GeometryEngine engine;
    engine.start();
    AddMTextCommand m;
    m.content = R"({\fDejaVu Sans|b1|i0;FIRST LINE}\PSECOND LINE %<\AcVar Date \f "MMMM dd, yyyy">%)";
    m.group = 1;
    engine.submit(m);
    engine.submit(SelectAllCommand{});
    engine.submit(TextCaseCommand{TextCaseCommand::Mode::Lower, 2});
    const io::Document doc = dump(engine, "musacad_case_codes.musa");
    REQUIRE(doc.mtexts.size() == 1);
    CHECK(doc.mtexts[0].content ==
          R"({\fDejaVu Sans|b1|i0;first line}\Psecond line %<\AcVar Date \f "MMMM dd, yyyy">%)");
    engine.stop();
}

TEST_CASE("FIND ignores font names and finds words across MTEXT formatting") {
    GeometryEngine engine;
    engine.start();
    AddMTextCommand m;
    m.content = R"({\fArial;st{\C1;eel} beam})";
    m.group = 1;
    engine.submit(m);
    engine.submit(FindTextCommand{"Arial", "Changed", true, false, false, false, 2});
    auto doc = dump(engine, "musacad_find_font.musa");
    REQUIRE(doc.mtexts.size() == 1);
    CHECK(doc.mtexts[0].content == m.content);
    engine.submit(FindTextCommand{"steel", "timber", true, false, true, false, 3});
    doc = dump(engine, "musacad_find_formatted.musa");
    CHECK(doc.mtexts[0].content == R"({\fArial;timber{\C1;} beam})");
    engine.stop();
}

TEST_CASE("Formatted text edits keep fields across object types, undo, redo and native reopen") {
    const std::string field = R"(%<\AcVar Title \f "%tc1">%)";
    const std::string plain = "FIRST " + field;
    const std::string formatted = R"({\C1;FIRST} )" + field;
    GeometryEngine engine;
    engine.start();
    AddAttDefCommand att;
    att.text = text_at({0, 0}, "NOTE", 1);
    att.def = plain;
    att.group = 1;
    engine.submit(att);
    engine.submit(SelectAllCommand{});
    engine.submit(DefineBlockCommand{"NOTE", {}, 2});
    engine.submit(text_at({0, 10}, plain.c_str(), 3));
    AddMTextCommand mt;
    mt.block.pos = {0, 20};
    mt.content = formatted;
    mt.group = 3;
    engine.submit(mt);
    AddMLeaderCommand ml;
    ml.vertices = {{0, 30}, {10, 35}};
    ml.block.pos = {10, 35};
    ml.content = formatted;
    ml.group = 3;
    engine.submit(ml);
    AddBlockMLeaderCommand block_label;
    block_label.vertices = {{50, 30}, {60, 35}};
    block_label.block = "_TagCircle";
    block_label.values = {R"(C:\FONT; FIRST )" + field};
    block_label.group = 3;
    engine.submit(block_label);
    AddLeaderCommand leader;
    leader.tip = {0, 40};
    leader.knee = {10, 45};
    leader.content = plain;
    leader.group = 3;
    engine.submit(leader);
    AddTableCommand table;
    table.rows = 1;
    table.cols = 1;
    table.cells.resize(1);
    table.texts = {plain};
    table.col_widths = {50};
    table.row_heights = {10};
    table.pos = {0, 60};
    table.group = 3;
    engine.submit(table);
    AddDimensionCommand dim{static_cast<std::uint8_t>(DimType::Linear), {0, 70}, {10, 70}, {5, 75}, 0, 3};
    dim.text_override = "<> " + plain;
    engine.submit(dim);
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 8; }));
    engine.submit(TextCaseCommand{TextCaseCommand::Mode::Lower, 4});
    const bool changed = wait_until(engine, [](const auto& s) { return s.status == "8 text objects changed."; });
    CAPTURE(engine.snapshot().status);
    CHECK(changed);
    auto doc = dump(engine, "musacad_case_objects.musa");
    REQUIRE(doc.texts.at(0).content == "first " + field);
    REQUIRE(doc.mtexts.at(0).content == R"({\C1;first} )" + field);
    REQUIRE(doc.mleaders.at(0).content == R"({\C1;first} )" + field);
    REQUIRE(doc.mleaders.at(1).content == R"(c:\font; first )" + field);
    REQUIRE(doc.leaders.at(0).content == "first " + field);
    REQUIRE(doc.tables.at(0).cells.at(0).text == "first " + field);
    REQUIRE(doc.inserts.at(0).attribs.at(0).value == "first " + field);
    REQUIRE(doc.dims.at(0).text_override == "<> first " + field);
    engine.submit(FindTextCommand{"first", "second", true, true, true, false, 5});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "Replaced 8 matches in 8 objects."; }));
    doc = dump(engine, "musacad_find_objects.musa");
    const auto replaced_vertices = engine.snapshot().line_vertices;
    REQUIRE_FALSE(replaced_vertices.empty());
    REQUIRE(doc.texts.at(0).content == "second " + field);
    REQUIRE(doc.mtexts.at(0).content == R"({\C1;second} )" + field);
    REQUIRE(doc.mleaders.at(0).content == R"({\C1;second} )" + field);
    REQUIRE(doc.mleaders.at(1).content == R"(c:\font; second )" + field);
    REQUIRE(doc.leaders.at(0).content == "second " + field);
    REQUIRE(doc.tables.at(0).cells.at(0).text == "second " + field);
    REQUIRE(doc.inserts.at(0).attribs.at(0).value == "second " + field);
    REQUIRE(doc.dims.at(0).text_override == "<> second " + field);
    engine.submit(UndoLastGroupCommand{});
    auto undo = dump(engine, "musacad_find_objects_undo.musa");
    REQUIRE(undo.texts.at(0).content == "first " + field);
    REQUIRE(undo.mtexts.at(0).content == R"({\C1;first} )" + field);
    REQUIRE(undo.inserts.at(0).attribs.at(0).value == "first " + field);
    REQUIRE(engine.snapshot().line_vertices != replaced_vertices);
    engine.submit(RedoLastGroupCommand{});
    auto redo = dump(engine, "musacad_find_objects_redo.musa");
    REQUIRE(redo.texts == doc.texts);
    REQUIRE(redo.mtexts == doc.mtexts);
    REQUIRE(redo.mleaders == doc.mleaders);
    REQUIRE(redo.leaders == doc.leaders);
    REQUIRE(redo.tables == doc.tables);
    REQUIRE(redo.inserts == doc.inserts);
    REQUIRE(redo.dims == doc.dims);
    REQUIRE(engine.snapshot().line_vertices == replaced_vertices);
    const auto path = (std::filesystem::temp_directory_path() / "musacad_edited_text_reopen.musa").string();
    REQUIRE(io::save_native(doc, path).ok);
    const auto before = engine.snapshot().document_version;
    engine.submit(OpenDocumentCommand{path});
    REQUIRE(wait_until(engine, [before](const auto& s) { return s.document_version > before; }));
    auto reopened = dump(engine, "musacad_reopened_text.musa");
    REQUIRE(reopened.texts == doc.texts);
    REQUIRE(reopened.mtexts == doc.mtexts);
    REQUIRE(reopened.mleaders == doc.mleaders);
    REQUIRE(reopened.tables == doc.tables);
    REQUIRE(reopened.inserts == doc.inserts);
    REQUIRE(reopened.dims == doc.dims);
    REQUIRE(engine.snapshot().line_vertices == replaced_vertices);
    std::filesystem::remove(path);
    engine.stop();
}

TEST_CASE("FIND and TCASE edit inherited attributes on only the selected reference") {
    GeometryEngine engine;
    engine.start();
    AddAttDefCommand att;
    att.text = text_at({0, 0}, "NOTE", 1);
    att.def = "FIRST";
    att.group = 1;
    engine.submit(att);
    engine.submit(SelectAllCommand{});
    engine.submit(DefineBlockCommand{"NOTE", {}, 2});
    AddInsertCommand second;
    second.block = 0;
    second.pos = {100, 0};
    second.group = 3;
    engine.submit(second);
    engine.submit(FindTextCommand{"FIRST", {}, false, true, true, false, 4});
    REQUIRE(wait_until(engine, [](const auto& s) {
        return s.status == "Found 2 matches in 2 objects; they are selected." && s.selection.size() == 2;
    }));
    auto doc = dump(engine, "musacad_find_inherited.musa");
    REQUIRE(doc.inserts.size() == 2);
    REQUIRE(doc.inserts[0].attribs.empty());
    REQUIRE(doc.inserts[1].attribs.empty());
    engine.submit(SelectHandleCommand{engine.snapshot().selection.front()});
    engine.submit(FindTextCommand{"FIRST", "NEXT", true, true, true, true, 5});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "Replaced 1 match in 1 object."; }));
    doc = dump(engine, "musacad_replace_inherited.musa");
    const auto explicit_values = [](const io::Document& d, const std::string& value) {
        std::size_t found = 0;
        for (const auto& in : d.inserts) {
            if (in.attribs.size() == 1 && in.attribs[0].value == value) {
                ++found;
            }
        }
        return found;
    };
    REQUIRE(explicit_values(doc, "NEXT") == 1);
    REQUIRE(doc.inserts[0].attribs.empty() != doc.inserts[1].attribs.empty());
    REQUIRE(doc.block_defs.at(0).attdefs.at(0).def == "FIRST");
    engine.submit(UndoLastGroupCommand{});
    doc = dump(engine, "musacad_replace_inherited_undo.musa");
    REQUIRE(doc.inserts[0].attribs.empty());
    REQUIRE(doc.inserts[1].attribs.empty());
    engine.submit(FindTextCommand{"FIRST", {}, false, true, true, false, 6});
    REQUIRE(wait_until(engine, [](const auto& s) {
        return s.status == "Found 2 matches in 2 objects; they are selected." && s.selection.size() == 2;
    }));
    engine.submit(SelectHandleCommand{engine.snapshot().selection.front()});
    engine.submit(TextCaseCommand{TextCaseCommand::Mode::Lower, 7});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "1 text object changed."; }));
    doc = dump(engine, "musacad_case_inherited.musa");
    REQUIRE(explicit_values(doc, "first") == 1);
    REQUIRE(doc.block_defs.at(0).attdefs.at(0).def == "FIRST");
    engine.submit(UndoLastGroupCommand{});
    doc = dump(engine, "musacad_case_inherited_undo.musa");
    REQUIRE(doc.inserts[0].attribs.empty());
    REQUIRE(doc.inserts[1].attribs.empty());
    engine.submit(RedoLastGroupCommand{});
    doc = dump(engine, "musacad_case_inherited_redo.musa");
    REQUIRE(explicit_values(doc, "first") == 1);
    engine.stop();
}

TEST_CASE("Text edits preserve inherited and collected block multileader labels") {
    GeometryEngine engine;
    engine.start();
    AddBlockMLeaderCommand first;
    first.vertices = {{0, 0}, {10, 10}};
    first.block = "_TagCircle";
    first.group = 1;
    engine.submit(first);
    AddMLeaderCommand collected;
    collected.vertices = {{30, 0}, {40, 10}};
    collected.block.pos = {40, 10};
    collected.content_type = 1;
    collected.block_index = 0;
    collected.content = "\x1E"; // Two collected labels, both using the block default.
    collected.group = 2;
    engine.submit(collected);
    engine.submit(FindTextCommand{"TAGNUMBER", {}, false, true, true, false, 3});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "Found 3 matches in 2 objects; they are selected."; }));
    auto doc = dump(engine, "musacad_find_default_labels.musa");
    REQUIRE(doc.mleaders.size() == 2);
    REQUIRE(doc.mleaders[0].content.empty());
    REQUIRE(doc.mleaders[1].content == "\x1E");
    const auto before = engine.snapshot().line_vertices;
    engine.submit(FindTextCommand{"TAGNUMBER", "NOTE", true, true, true, false, 4});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "Replaced 3 matches in 2 objects."; }));
    doc = dump(engine, "musacad_replace_default_labels.musa");
    REQUIRE(doc.mleaders[0].content == "NOTE");
    REQUIRE(doc.mleaders[1].content == "NOTE\x1ENOTE");
    REQUIRE(doc.block_defs.at(0).attdefs.at(0).def == "TAGNUMBER");
    engine.submit(UndoLastGroupCommand{});
    doc = dump(engine, "musacad_replace_default_labels_undo.musa");
    REQUIRE(doc.mleaders[0].content.empty());
    REQUIRE(doc.mleaders[1].content == "\x1E");
    REQUIRE(engine.snapshot().line_vertices == before);
    engine.submit(SelectAllCommand{});
    engine.submit(TextCaseCommand{TextCaseCommand::Mode::Lower, 5});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.status == "2 text objects changed."; }));
    doc = dump(engine, "musacad_case_default_labels.musa");
    REQUIRE(doc.mleaders[0].content == "tagnumber");
    REQUIRE(doc.mleaders[1].content == "tagnumber\x1Etagnumber");
    engine.stop();
}
