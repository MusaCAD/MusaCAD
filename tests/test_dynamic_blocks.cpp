// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Dynamic blocks (#75): parameters and actions, visibility states, the references' own values,
// their grips and properties, and the commands of the Block Editor.

#include "test_temp.hpp"
#include <chrono>
#include <filesystem>
#include <cmath>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/dynamic_block.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/grips.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/native_format.hpp"

using namespace musacad::core;
using Catch::Approx;

namespace {

constexpr std::uint16_t kBody = 11;
constexpr std::uint16_t kCap = 12;
constexpr std::uint16_t kMark = 13;

LineData line(Vec2 a, Vec2 b, std::uint16_t id) {
    LineData l{a, b, {}};
    l.props.field_id = id;
    return l;
}

/// A bar 100 long: a body line, a cap at its far end, and a circle at its start.
BlockDef bar() {
    BlockDef b;
    b.name = "Bar";
    b.content.lines = {line({0, 0}, {100, 0}, kBody), line({100, -5}, {100, 5}, kCap)};
    CircleData c{{0, 0}, 3.0, {}};
    c.props.field_id = kMark;
    b.content.circles = {c};
    BlockParameter length;
    length.kind = BlockParameter::Kind::Linear;
    length.name = "Length";
    length.a = {0, 0};
    length.b = {100, 0};
    b.dynamic.parameters = {length};
    BlockAction stretch;
    stretch.kind = BlockAction::Kind::Stretch;
    stretch.members = {kBody, kCap};
    stretch.lo = {90, -10};
    stretch.hi = {110, 10};
    b.dynamic.actions = {stretch};
    return b;
}

BlockParameter parameter(BlockParameter::Kind kind, const char* name, Vec2 a, Vec2 b) {
    BlockParameter p;
    p.kind = kind;
    p.name = name;
    p.a = a;
    p.b = b;
    return p;
}
BlockAction action(BlockAction::Kind kind, std::uint32_t of, std::vector<std::uint32_t> members, bool whole = false) {
    BlockAction a;
    a.kind = kind;
    a.parameter = of;
    a.members = std::move(members);
    a.whole = whole;
    return a;
}

bool wait_until(GeometryEngine& e, const std::function<bool(const RenderSnapshot&)>& pred) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        e.consume_snapshot();
        if (pred(e.snapshot())) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

struct Output : musacad::command::CommandOutput {
    void append_line(const std::string& l) override { lines.push_back(l); }
    void set_prompt(const std::string&) override {}
    std::vector<std::string> lines;
};

/// The command line over a real engine, as the window has it.
struct Desk {
    GeometryEngine engine;
    Output out;
    musacad::command::CommandProcessor proc{[this](Command c) { engine.submit(std::move(c)); }, nullptr, out};
    Desk() { engine.start(); }
    ~Desk() { engine.stop(); }
    /// Waits for what was submitted so far, and gives the command line what the window would.
    const RenderSnapshot& settle() {
        const std::uint64_t mark = ++marks_;
        SpellTextsCommand c;
        c.id = mark;
        engine.submit(c);
        REQUIRE(wait_until(engine, [&](const RenderSnapshot& s) { return s.spell_id == mark; }));
        const RenderSnapshot& s = engine.snapshot();
        proc.set_block_names(s.block_names);
        proc.set_edited_block(s.edited_block);
        proc.set_selection_count(static_cast<int>(s.selection.size()));
        return s;
    }
    void type(const std::vector<std::string>& lines) {
        for (const std::string& l : lines) {
            settle();
            proc.submit_line(l);
        }
        settle();
    }
    void select_all() {
        engine.submit(SelectAllCommand{});
        settle();
    }
    [[nodiscard]] double right() { return settle().bounds_max.x; }
    std::uint64_t marks_ = 0;
};

const PropertyField* row(const RenderSnapshot& s, const std::string& label) {
    for (const PropertyField& f : s.selection_summary.fields) {
        if (f.label == label) {
            return &f;
        }
    }
    return nullptr;
}

/// A drawing with one line drawn as the block "Bar", stretched by its Length.
void make_bar(Desk& d) {
    d.type({"LINE", "0,0", "100,0", ""});
    d.select_all();
    d.type({"-BLOCK", "Bar", "0,0"});
    if (d.proc.has_active_command()) {
        d.type({""});
    }
    REQUIRE(d.settle().block_names == std::vector<std::string>{"Bar"});
    d.type({"-BEDIT", "Bar"});
    REQUIRE(d.settle().edited_block.open);
    d.type({"BPARAMETER", "L", "N", "Length", "0,0", "100,0"});
    REQUIRE(d.settle().edited_block.dynamic.parameters.size() == 1);
    d.type({"BACTION", "Length", "ST", "90,-10", "110,10", "ALL", ""});
    REQUIRE(d.settle().edited_block.dynamic.actions.size() == 1);
    d.type({"BCLOSE", "Y"});
    REQUIRE_FALSE(d.settle().edited_block.open);
}

} // namespace

TEST_CASE("A stretch moves what is in its frame, a multiplier part of the way", "[dynamic-block]") {
    BlockDef b = bar();
    BlockDef out = evaluate_dynamic(b, {{150, 0}});
    CHECK(out.content.lines[0].a.x == Approx(0.0));
    CHECK(out.content.lines[0].b.x == Approx(150.0));
    CHECK(out.content.lines[1].a.x == Approx(150.0));
    CHECK(out.content.circles[0].center.x == Approx(0.0));
    CHECK(out.dynamic.empty());

    BlockAction half = action(BlockAction::Kind::Move, 0, {kMark});
    half.multiplier = 0.5;
    b.dynamic.actions.push_back(half);
    CHECK(evaluate_dynamic(b, {{150, 0}}).content.circles[0].center.x == Approx(25.0));
    b.dynamic.actions.back().offset = kHalfPi;
    const BlockDef up = evaluate_dynamic(b, {{150, 0}});
    CHECK(up.content.circles[0].center.x == Approx(0.0).margin(1e-9));
    CHECK(up.content.circles[0].center.y == Approx(25.0));
    // Its own value changes nothing.
    CHECK(evaluate_dynamic(b, default_values(b.dynamic)).content.lines[0].b.x == Approx(100.0));
}

TEST_CASE("Two stretches go by where the block has its corners", "[dynamic-block]") {
    BlockDef b;
    b.name = "Panel";
    BlockPolyline p;
    p.verts = {{0, 0}, {100, 0}, {100, 50}, {0, 50}};
    p.closed = true;
    p.props.field_id = kBody;
    b.content.polylines = {p};
    b.dynamic.parameters = {parameter(BlockParameter::Kind::Linear, "Width", {0, 0}, {100, 0}),
                            parameter(BlockParameter::Kind::Linear, "Height", {0, 0}, {0, 50})};
    BlockAction w = action(BlockAction::Kind::Stretch, 0, {kBody});
    w.lo = {90, -10};
    w.hi = {110, 60};
    BlockAction h = action(BlockAction::Kind::Stretch, 1, {kBody});
    h.lo = {-10, 40};
    h.hi = {110, 60};
    b.dynamic.actions = {w, h};
    const std::vector<Vec2> v = evaluate_dynamic(b, {{300, 0}, {80, 0}}).content.polylines[0].verts;
    CHECK(v[1] == Vec2{300, 0});
    CHECK(v[2].x == Approx(300.0));
    CHECK(v[2].y == Approx(80.0));
    CHECK(v[3].x == Approx(0.0));
    CHECK(v[3].y == Approx(80.0));
}

TEST_CASE("Array, scale, rotate and flip actions", "[dynamic-block]") {
    BlockDef b = bar();
    BlockAction copies = action(BlockAction::Kind::Array, 0, {kMark});
    copies.spacing = 20.0;
    b.dynamic.actions = {copies};
    const BlockDef arrayed = evaluate_dynamic(b, {{145, 0}});
    REQUIRE(arrayed.content.circles.size() == 3); // two whole steps of 20 fit in the 45 more
    CHECK(arrayed.content.circles[2].center.x == Approx(40.0));
    CHECK(arrayed.content.circles[2].props.field_id == 0);

    b.dynamic.actions = {action(BlockAction::Kind::Scale, 0, {kMark, kBody})};
    const BlockDef scaled = evaluate_dynamic(b, {{200, 0}});
    CHECK(scaled.content.circles[0].radius == Approx(6.0));
    CHECK(scaled.content.lines[0].b.x == Approx(200.0));

    b.dynamic.parameters = {parameter(BlockParameter::Kind::Rotation, "Angle", {0, 0}, {100, 0}),
                            parameter(BlockParameter::Kind::Flip, "Flip", {0, 0}, {0, 10})};
    b.dynamic.actions = {action(BlockAction::Kind::Rotate, 0, {kBody}), action(BlockAction::Kind::Flip, 1, {kBody})};
    const BlockDef turned = evaluate_dynamic(b, {{kHalfPi / 3.0, 0}, {1, 0}});
    CHECK(turned.content.lines[0].b.x == Approx(-100.0 * std::cos(kPi / 6.0)));
    CHECK(turned.content.lines[0].b.y == Approx(50.0));
}

TEST_CASE("A visibility state hides objects, and an attribute keeps its place", "[dynamic-block]") {
    BlockDef b = bar();
    BlockAttDef a;
    a.tag = "NO";
    a.text.props.field_id = 20;
    BlockAttDef second;
    second.tag = "TYPE";
    second.text.props.field_id = 21;
    b.content.attdefs = {a, second};
    BlockParameter v = parameter(BlockParameter::Kind::Visibility, "View", {0, 0}, {1, 0});
    v.states = {{"All", {}}, {"Plain", {kCap, 20}}};
    b.dynamic = {{v}, {}};
    CHECK(evaluate_dynamic(b, {{0, 0}}).content.lines.size() == 2);
    const BlockDef plain = evaluate_dynamic(b, {{1, 0}});
    REQUIRE(plain.content.lines.size() == 1);
    CHECK(plain.content.lines[0].b.x == Approx(100.0));
    REQUIRE(plain.content.attdefs.size() == 2);
    CHECK((plain.content.attdefs[0].flags & kAttInvisible) != 0);
    CHECK((plain.content.attdefs[1].flags & kAttInvisible) == 0);
}

TEST_CASE("Values keep to the parameter's value set", "[dynamic-block]") {
    BlockParameter p = parameter(BlockParameter::Kind::Linear, "L", {0, 0}, {100, 0});
    CHECK(allowed_value(p, {-5, 0}).x > 0.0);
    CHECK(allowed_value(p, {std::nan(""), 0}).x == Approx(100.0));
    p.step = 25.0;
    p.min = 60.0;
    p.max = 190.0;
    CHECK(allowed_value(p, {140, 0}).x == Approx(150.0));
    CHECK(allowed_value(p, {5, 0}).x == Approx(75.0));
    CHECK(allowed_value(p, {900, 0}).x == Approx(175.0));
    p.step = p.min = p.max = 0.0;
    p.list = {50, 200};
    CHECK(allowed_value(p, {60, 0}).x == Approx(50.0));
    CHECK(allowed_value(p, {110, 0}).x == Approx(100.0)); // the block's own value is one of them
    CHECK(allowed_value(p, {1000, 0}).x == Approx(200.0));
}

TEST_CASE("Values follow their parameters and states by name when the block changes", "[dynamic-block]") {
    BlockParameter v = parameter(BlockParameter::Kind::Visibility, "View", {}, {});
    v.states = {{"A", {}}, {"B", {}}};
    const DynamicBlock before{{parameter(BlockParameter::Kind::Linear, "L", {0, 0}, {100, 0}), v}, {}};
    v.states = {{"B", {}}, {"A", {}}, {"C", {}}};
    const DynamicBlock after{{v, parameter(BlockParameter::Kind::Linear, "M", {0, 0}, {10, 0}),
                              parameter(BlockParameter::Kind::Linear, "L", {0, 0}, {120, 0})},
                             {}};
    const ParameterValues now = values_by_name(before, {{150, 0}, {1, 0}}, after);
    REQUIRE(now.size() == 3);
    CHECK(now[0].x == Approx(0.0));
    CHECK(now[1].x == Approx(10.0));
    CHECK(now[2].x == Approx(150.0));
    // One that was left at the block's own value takes the new one.
    CHECK(values_by_name(before, {{100, 0}, {0, 0}}, after)[2].x == Approx(120.0));
}

TEST_CASE("A parameter's grip gives back the value it stands at, in a turned and flipped block", "[dynamic-block]") {
    DynamicBlock d;
    d.parameters = {parameter(BlockParameter::Kind::Linear, "L", {10, 0}, {60, 0}),
                    parameter(BlockParameter::Kind::Point, "P", {5, 5}, {6, 5}),
                    parameter(BlockParameter::Kind::Rotation, "Door", {20, 0}, {30, 0}),
                    parameter(BlockParameter::Kind::Rotation, "All", {0, 0}, {40, 0}),
                    parameter(BlockParameter::Kind::Flip, "F", {0, 0}, {10, 10})};
    d.actions = {action(BlockAction::Kind::Rotate, 3, {1}, true), action(BlockAction::Kind::Flip, 4, {1}, true)};
    const ParameterValues values{{80, 0}, {3, -7}, {0.4, 0}, {1.1, 0}, {1, 0}};
    const std::vector<PlacedParameter> at = placed_parameters(d, values);
    for (std::size_t i = 0; i < 4; ++i) {
        INFO(d.parameters[i].name);
        const Vec2 v = value_at(d.parameters[i], at[i], values[i], at[i].grip);
        CHECK(v.x == Approx(values[i].x));
        CHECK(v.y == Approx(values[i].y).margin(1e-9));
    }
}

TEST_CASE("A dynamic block and a reference with its own value are saved and read back", "[dynamic-block]") {
    BlockDef b = bar();
    b.dynamic.parameters[0].name = "Overall length";
    b.dynamic.parameters[0].list = {80, 160};
    BlockParameter v = parameter(BlockParameter::Kind::Visibility, "View", {1, 2}, {2, 2});
    v.states = {{"All of it", {}}, {"Plain", {kCap}}};
    b.dynamic.parameters.push_back(v);
    GeometryStore store;
    store.add_block(b);
    BlockDef shown = evaluate_dynamic(b, {{160, 0}, {1, 0}});
    shown.name = "*U7";
    shown.dynamic_of = "Bar";
    shown.dynamic_values = {{160, 0}, {1, 0}};
    store.add_insert(store.add_block(shown), {0, 0}, 1.0, 1.0, 0.0, {});
    const std::string text = io::serialize_native(io::document_from_store(store));
    io::Document doc;
    REQUIRE(io::parse_native(text, doc).ok);
    GeometryStore back;
    io::populate_store(back, doc);
    REQUIRE(back.block_count() == 2);
    CHECK(back.block(0)->dynamic == b.dynamic);
    CHECK(back.block(0)->content.lines[1].props.field_id == kCap);
    CHECK(back.dynamic_source(1) == 0);
    CHECK(back.block_name(1) == "Bar");
    CHECK(back.dynamic_values_of(1) == ParameterValues{{160, 0}, {1, 0}});
    CHECK(io::serialize_native(io::document_from_store(back)) == text);
    // The dynamic block stays while a reference shows it with other values.
    CHECK(back.block_in_use(0));
    CHECK(back.rename_block("Bar", "Rail"));
    CHECK(back.block_name(1) == "Rail");

    for (const char* bad : {"DYNPARAMETER 9 X 0 0 0 0 0 0 0 0", "DYNPARAMETER 1 X 0 0 0 0 0 0 0 99999999999",
                            "DYNSTATE A 0", "DYNACTION 0 5 0 0 0 0 0 0 1 0 0", "DYNVALUES Bar 3 1 1"}) {
        INFO(bad);
        const std::size_t at = text.find("BLOCKDEF");
        std::string broken = text.substr(0, at) + "BLOCKDEF 0 0\nX\n" + bad + "\nENDBLOCKDEF\n" + text.substr(at);
        io::Document none;
        CHECK_FALSE(io::parse_native(broken, none).ok);
    }
}

TEST_CASE("A new reference shows the first visibility state", "[dynamic-block]") {
    namespace fs = std::filesystem;
    // A line, and a circle high above it that the first state hides.
    BlockDef b;
    b.name = "Gate";
    b.content.lines = {line({0, 0}, {10, 0}, kBody)};
    CircleData c{{0, 20}, 2.0, {}};
    c.props.field_id = kMark;
    b.content.circles = {c};
    BlockParameter v = parameter(BlockParameter::Kind::Visibility, "View", {0, 0}, {1, 0});
    v.states = {{"Plain", {kMark}}, {"All", {}}};
    b.dynamic.parameters = {v};
    GeometryStore store;
    store.add_block(b);
    const std::string path = (test_temp::dir() / "musacad_gate.musa").string();
    REQUIRE(io::save_native(io::document_from_store(store), path).ok);

    Desk d;
    d.engine.submit(OpenDocumentCommand{path});
    d.settle();
    InsertBlockCommand ins;
    ins.name = "Gate";
    d.engine.submit(ins);
    CHECK(d.settle().bounds_max.y == Approx(0.0).margin(1e-9)); // the circle is hidden
    // The second state shows it; choosing the first again hides it again.
    d.select_all();
    DynamicValueCommand pick;
    pick.parameter = 0;
    pick.value = {1, 0};
    d.engine.submit(pick);
    CHECK(d.settle().bounds_max.y == Approx(22.0));
    pick.value = {0, 0};
    d.engine.submit(pick);
    CHECK(d.settle().bounds_max.y == Approx(0.0).margin(1e-9));
    fs::remove(path);
}

TEST_CASE("A block is made dynamic in the Block Editor and stretched by its grip", "[dynamic-block]") {
    Desk d;
    make_bar(d);
    CHECK(d.right() == Approx(100.0));
    d.select_all();
    const RenderSnapshot& s = d.settle();
    REQUIRE(s.grips.size() == 2);
    const GripInfo end = s.grips[1];
    CHECK(end.pos.x == Approx(100.0));
    CHECK(end.kind == static_cast<std::uint8_t>(GripKind::Parameter));

    using P = GripDragCommand::Phase;
    d.engine.submit(GripDragCommand{P::Begin, end.handle, end.index, {}, 0});
    d.engine.submit(GripDragCommand{P::Move, {}, 0, {140, 30}, 0});
    double preview = 0.0;
    for (const Vec2& p : d.settle().grip_preview_segments) {
        preview = std::max(preview, p.x);
    }
    CHECK(preview == Approx(140.0)); // shown while it is dragged...
    CHECK(d.settle().block_names.size() == 1); // ...with nothing made yet
    d.engine.submit(GripDragCommand{P::Commit, {}, 0, {175, 5}, 90});
    CHECK(d.right() == Approx(175.0));

    // Properties has the length, and takes one.
    REQUIRE(row(d.settle(), "Length") != nullptr);
    CHECK(row(d.settle(), "Length")->value.num == Approx(175.0));
    PropertyValue v;
    v.num = 60.0;
    d.engine.submit(SetPropertyCommand{row(d.settle(), "Length")->id, v, 91});
    CHECK(d.right() == Approx(60.0));

    // Undo goes back over both, redo forward.
    d.engine.submit(UndoLastGroupCommand{});
    CHECK(d.right() == Approx(175.0));
    d.engine.submit(UndoLastGroupCommand{});
    CHECK(d.right() == Approx(100.0));
    d.engine.submit(RedoLastGroupCommand{});
    CHECK(d.right() == Approx(175.0));

    // Only the block is named to anyone; RESETBLOCK goes back to its own length.
    CHECK(d.proc.block_names() == std::vector<std::string>{"Bar"});
    d.select_all();
    d.type({"RESETBLOCK"});
    CHECK(d.right() == Approx(100.0));
}

TEST_CASE("References with their own values follow a change of the block", "[dynamic-block]") {
    Desk d;
    make_bar(d);
    d.select_all();
    const EntityHandle ref = d.settle().selection.front();
    DynamicValueCommand c;
    c.handle = ref;
    c.value = {150, 0};
    c.group = 50;
    d.engine.submit(c);
    CHECK(d.right() == Approx(150.0));
    // A second line in the block, across its end: it is drawn at the end of the longer one too.
    d.type({"-BEDIT", "Bar", "LINE", "100,-20", "100,20", ""});
    d.select_all();
    d.type({"BACTION", "Length", "D"});
    CHECK(d.settle().edited_block.dynamic.actions.empty());
    d.type({"BACTION", "Length", "M", "ALL", ""});
    d.type({"BCLOSE", "Y"});
    // Everything moves by the 50 more now.
    const RenderSnapshot& s = d.settle();
    CHECK(s.bounds_min.x == Approx(50.0));
    CHECK(s.bounds_max.x == Approx(150.0));
    CHECK(s.bounds_max.y == Approx(20.0));
}

TEST_CASE("RESETBLOCK leaves an associative array with its items", "[dynamic-block]") {
    // An array edited to 6 columns keeps all its items.
    Desk a;
    a.engine.submit(AddLineCommand{{0, 0}, {5, 0}, 1});
    a.select_all();
    ArrayRectCommand array;
    array.rows = 2;
    array.cols = 4;
    array.dx = 10;
    array.dy = 10;
    array.associative = true;
    array.has_base = true;
    a.engine.submit(array);
    a.settle();
    DynamicValueCommand more;
    more.parameter = 0;
    more.value = {6, 0};
    a.engine.submit(more);
    CHECK(a.settle().bounds_max.x == Approx(55.0));
    DynamicValueCommand reset;
    reset.reset = true;
    a.engine.submit(reset);
    CHECK(a.settle().bounds_max.x == Approx(55.0));
}

TEST_CASE("Visibility states are made, hidden in and shown in the Block Editor", "[dynamic-block]") {
    Desk d;
    d.type({"LINE", "0,0", "10,0", "", "CIRCLE", "50,0", "5"});
    d.select_all();
    d.type({"-BLOCK", "Valve", "0,0"});
    if (d.proc.has_active_command()) {
        d.type({""});
    }
    d.type({"BVHIDE"}); // not in the Block Editor: said so
    CHECK(d.out.lines.back().find("BEDIT") != std::string::npos);
    d.type({"-BEDIT", "Valve", "BVHIDE"});
    CHECK(d.out.lines.back().find("no visibility parameter") != std::string::npos);
    d.type({"BPARAMETER", "V", "0,20", "-BVSTATE", "N", "Short", "V"});
    CHECK(d.settle().edited_block.state == 1);
    d.engine.submit(SelectPickCommand{{55, 0}, 1.0});
    d.settle();
    d.type({"BVHIDE", "C"});
    const EditedBlock b = d.settle().edited_block;
    REQUIRE(b.dynamic.parameters.size() == 1);
    REQUIRE(b.dynamic.parameters[0].states.size() == 2);
    CHECK(b.dynamic.parameters[0].states[0].hidden.empty());
    CHECK(b.dynamic.parameters[0].states[1].hidden.size() == 1);
    // Saved from the state that hides it, the circle is still the block's.
    d.type({"BCLOSE", "Y"});
    CHECK(d.right() == Approx(55.0));

    d.select_all();
    REQUIRE(d.settle().visibility_menus.size() == 1);
    CHECK(d.settle().visibility_menus[0].states == std::vector<std::string>{"VisibilityState0", "Short"});
    const PropertyField* f = row(d.settle(), "Visibility1");
    REQUIRE(f != nullptr);
    CHECK(f->choices.size() == 2);
    PropertyValue v;
    v.choice = 1;
    d.engine.submit(SetPropertyCommand{f->id, v, 70});
    CHECK(d.right() == Approx(10.0));
    d.select_all();
    CHECK(d.settle().visibility_menus[0].current == 1);

    // BVSHOW shows it again, in every state.
    d.type({"-BEDIT", "Valve", "-BVSTATE", "S", "Short", "BVSHOW", "ALL", "", "A"});
    d.type({"BCLOSE", "Y"});
    CHECK(d.right() == Approx(55.0));
}

TEST_CASE("A flip turns over at a click, and an exploded reference is what it showed", "[dynamic-block]") {
    Desk d;
    d.type({"LINE", "0,0", "30,0", ""});
    d.select_all();
    d.type({"-BLOCK", "Door", "0,0"});
    if (d.proc.has_active_command()) {
        d.type({""});
    }
    d.type({"-BEDIT", "Door", "BPARAMETER", "F", "0,0", "0,10", "BACTION", "Flip state1", "", "ALL", "", "BCLOSE", "Y"});
    d.select_all();
    const RenderSnapshot& s = d.settle();
    REQUIRE(s.grips.size() == 2);
    CHECK(s.grips[1].kind == static_cast<std::uint8_t>(GripKind::Flip));
    DynamicValueCommand c;
    c.handle = s.grips[1].handle;
    c.toggle = true;
    c.group = 40;
    d.engine.submit(c);
    CHECK(d.settle().bounds_min.x == Approx(-30.0));
    // REFEDIT leaves such a reference to BEDIT; EXPLODE takes it apart as it is.
    d.select_all();
    d.type({"EXPLODE"});
    CHECK(d.settle().bounds_min.x == Approx(-30.0));
    CHECK(d.settle().bounds_max.x == Approx(0.0).margin(1e-9));
}

TEST_CASE("BPARAMETER Rotation takes a typed number as its radius", "[dynamic-block]") {
    Desk d;
    d.type({"LINE", "0,0", "10,0", ""});
    d.select_all();
    d.type({"-BLOCK", "Wheel", "0,0"});
    if (d.proc.has_active_command()) {
        d.type({""});
    }
    d.type({"-BEDIT", "Wheel", "BPARAMETER", "R", "0,0", "25", ""});
    const EditedBlock b = d.settle().edited_block;
    REQUIRE(b.dynamic.parameters.size() == 1);
    CHECK(b.dynamic.parameters[0].kind == BlockParameter::Kind::Rotation);
    CHECK(distance(b.dynamic.parameters[0].a, b.dynamic.parameters[0].b) == Approx(25.0));
}
