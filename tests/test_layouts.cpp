// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// Layouts / paper space (#26): the layout table, per-entity space, what the active space
// shows and lets you pick, LAYOUT's operations, and the native / DXF forms.

#include <chrono>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/native_kernel_2d.hpp"
#include "musacad/core/render_snapshot.hpp"
#include "musacad/core/scene_snapshot.hpp"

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
} // namespace

TEST_CASE("#26 EntityProps::space rides in the flags; the store's layout table has stable ids") {
    EntityProps p;
    CHECK(p.space() == 0);
    p.set_space(3);
    CHECK(p.space() == 3);
    CHECK(p.color_by_layer()); // the ByLayer bits are untouched
    p.set_color_by_layer(false);
    CHECK(p.space() == 3);

    GeometryStore s;
    REQUIRE(s.layouts().size() == 2); // Layout1, Layout2 as a new drawing has
    CHECK(s.layouts()[0].id == 1);
    CHECK(s.layouts()[1].name == "Layout2");
    CHECK(s.add_layout("Sheet A") == 3);
    CHECK(s.remove_layout(2));
    CHECK(s.add_layout("Sheet B") == 2); // the lowest free id
    CHECK(s.layout_by_id(2)->name == "Sheet B");
    s.set_active_space(3);
    CHECK(s.active_space() == 3);
    s.set_active_space(9); // unknown -> model
    CHECK(s.active_space() == 0);
    s.set_active_space(2);
    CHECK(s.remove_layout(2));
    CHECK(s.active_space() == 0); // deleting the active layout drops to model
}

TEST_CASE("#26 only the active space is drawn, picked and edited; a new object lands in the active space") {
    GeometryStore store;
    NativeKernel2D kernel;
    store.add_line({0, 0}, {10, 0});
    EntityProps paper;
    paper.set_space(1);
    store.add_line({0, 0}, {50, 0}, paper);
    RenderSnapshot snap;
    build_render_snapshot(store, kernel, snap, 0.01, 1.0);
    CHECK(snap.line_vertices.size() == 2);
    CHECK(snap.active_space == 0);
    CHECK(snap.layouts.size() == 2);
    store.set_active_space(1);
    RenderSnapshot paper_snap;
    build_render_snapshot(store, kernel, paper_snap, 0.01, 1.0);
    CHECK(paper_snap.line_vertices.size() == 2);
    CHECK(paper_snap.line_vertices[1].x == 50.0);
    CHECK(paper_snap.active_space == 1);

    GeometryEngine engine;
    engine.start();
    engine.submit(AddLineCommand{{0, 0}, {10, 0}, 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 2; }));
    engine.submit(SetActiveSpaceCommand{1, std::string()});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.active_space == 1 && s.line_vertices.empty(); }));
    engine.submit(AddLineCommand{{0, 0}, {100, 0}, 2}); // drawn in the layout
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 2; }));
    // The model-space line is not pickable from the layout.
    engine.submit(SelectPickCommand{{5, 0}, 1.0, false});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
    CHECK(engine.snapshot().line_vertices[1].x == 100.0);
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
    engine.submit(SetActiveSpaceCommand{0, "model"}); // by name too (case-insensitive)
    REQUIRE(wait_until(engine, [](const auto& s) {
        return s.active_space == 0 && s.line_vertices.size() == 2 && s.selection.empty();
    }));
    CHECK(engine.snapshot().line_vertices[1].x == 10.0);
    engine.submit(SetActiveSpaceCommand{0, "layout2"});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.active_space == 2; }));
    engine.submit(SetActiveSpaceCommand{0xFF, std::string()}); // PSPACE: the first layout
    REQUIRE(wait_until(engine, [](const auto& s) { return s.active_space == 1; }));
    engine.stop();
}

TEST_CASE("#26 LAYOUT New / Rename / Copy (objects included) / Delete (empty only)") {
    GeometryEngine engine;
    engine.start();
    engine.submit(LayoutCommand{LayoutCommand::Op::New, "Sheet 1", std::string(), 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.layouts.size() == 3; }));
    CHECK(engine.snapshot().layouts[2].name == "Sheet 1");
    CHECK(engine.snapshot().layouts[2].id == 3);
    engine.submit(LayoutCommand{LayoutCommand::Op::New, "Layout1", std::string(), 2}); // taken
    engine.submit(LayoutCommand{LayoutCommand::Op::Rename, "Sheet 1", "Cover", 3});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.layouts.size() == 3 && s.layouts[2].name == "Cover"; }));
    // Draw on Cover, copy it: the copy has the object too.
    engine.submit(SetActiveSpaceCommand{3, std::string()});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.active_space == 3; }));
    engine.submit(AddLineCommand{{0, 0}, {20, 0}, 4});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() == 2; }));
    engine.submit(LayoutCommand{LayoutCommand::Op::Copy, "Cover", "Cover (2)", 5});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.layouts.size() == 4; }));
    engine.submit(SetActiveSpaceCommand{0, "Cover (2)"});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.active_space == 4 && s.line_vertices.size() == 2; }));
    // Delete refuses a sheet with objects; the empty Layout2 goes.
    engine.submit(LayoutCommand{LayoutCommand::Op::Delete, "Cover", std::string(), 6});
    engine.submit(LayoutCommand{LayoutCommand::Op::Delete, "Layout2", std::string(), 7});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.layouts.size() == 3; }));
    bool has_cover = false;
    for (const LayoutInfo& l : engine.snapshot().layouts) {
        has_cover = has_cover || l.name == "Cover";
    }
    CHECK(has_cover);
    // Undo the copy's objects: the copied line goes, the layout stays.
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.empty(); }));
    CHECK(engine.snapshot().layouts.size() == 3);
    engine.stop();
}

TEST_CASE("#26 native v30 and DXF carry the layouts, the active space and each entity's space") {
    Document doc;
    Layout l;
    l.id = 4;
    l.name = "Sheet A";
    l.page.paper = "ISO A3";
    l.page.paper_w_mm = 420.0;
    l.page.paper_h_mm = 297.0;
    l.page.landscape = false;
    doc.layouts.push_back(l);
    doc.active_space = 4;
    DocLine model_line{{0, 0}, {10, 0}};
    doc.lines.push_back(model_line);
    DocLine paper_line{{0, 0}, {50, 0}};
    paper_line.props.set_space(4);
    doc.lines.push_back(paper_line);

    Document rt;
    REQUIRE(parse_native(serialize_native(doc), rt).ok);
    CHECK(rt.layouts == doc.layouts);
    CHECK(rt.active_space == 4);
    REQUIRE(rt.lines.size() == 2);
    CHECK(rt.lines[1].props.space() == 4);
    CHECK(rt.lines[0].props.space() == 0);

    GeometryStore store;
    populate_store(store, rt);
    CHECK(store.active_space() == 4);
    REQUIRE(store.layouts().size() == 1);
    CHECK(store.layouts()[0].name == "Sheet A");
    const Document again = document_from_store(store);
    CHECK(again.layouts == doc.layouts);
    CHECK(again.active_space == 4);

    // DXF: paper-space entities carry 67 = 1 and come back in the first layout.
    const std::string dxf = serialize_dxf(doc);
    CHECK(dxf.find("\n67\n1\n") != std::string::npos);
    Document from_dxf;
    REQUIRE(parse_dxf(dxf, from_dxf).ok);
    REQUIRE(from_dxf.lines.size() == 2);
    CHECK(from_dxf.lines[0].props.space() == 0);
    CHECK(from_dxf.lines[1].props.space() == 1);
}

TEST_CASE("#26 commands: LAYOUT options, MODEL, PSPACE") {
    ProcHarness h;
    h.proc.set_layouts({"Layout1", "Cover"}, 0);
    h.proc.submit_line("LAYOUT");
    h.proc.submit_line("?");
    CHECK(h.out.lines.back() == "Layouts: Model, Layout1, Cover");
    h.proc.submit_line("N");
    h.proc.submit_line("Sheet 3");
    const auto* n = h.last<LayoutCommand>();
    REQUIRE(n != nullptr);
    CHECK(n->op == LayoutCommand::Op::New);
    CHECK(n->name == "Sheet 3");

    h.proc.submit_line("LO");
    h.proc.submit_line("R");
    h.proc.submit_line("Cover");
    h.proc.submit_line("Title");
    const auto* r = h.last<LayoutCommand>();
    REQUIRE(r != nullptr);
    CHECK(r->op == LayoutCommand::Op::Rename);
    CHECK(r->name == "Cover");
    CHECK(r->new_name == "Title");

    h.proc.submit_line("LAYOUT");
    h.proc.submit_line("C");
    h.proc.submit_line("Layout1");
    h.proc.submit_line("Layout1 copy");
    CHECK(h.last<LayoutCommand>()->op == LayoutCommand::Op::Copy);
    h.proc.submit_line("LAYOUT");
    h.proc.submit_line("D");
    h.proc.submit_line("Title");
    CHECK(h.last<LayoutCommand>()->op == LayoutCommand::Op::Delete);

    h.proc.submit_line("LAYOUT");
    h.proc.submit_line(""); // Set
    h.proc.submit_line("cover");
    const auto* s = h.last<SetActiveSpaceCommand>();
    REQUIRE(s != nullptr);
    CHECK(s->name == "cover");
    h.proc.submit_line("LAYOUT");
    h.proc.submit_line("S");
    h.proc.submit_line("Model");
    CHECK(h.last<SetActiveSpaceCommand>()->space == 0);
    CHECK(h.last<SetActiveSpaceCommand>()->name.empty());

    h.proc.submit_line("PSPACE");
    CHECK(h.last<SetActiveSpaceCommand>()->space == 0xFF);
    h.proc.set_layouts({"Layout1"}, 1);
    h.proc.submit_line("MODEL");
    CHECK(h.last<SetActiveSpaceCommand>()->space == 0);
}

namespace {
Document two_sheets() {
    Document doc;
    doc.layers.push_back(Layer{});
    doc.layouts = {Layout{2, "Sheet A", {}}, Layout{5, "Details", {}}, Layout{3, "Empty", {}}};
    doc.layouts[1].page.paper = "ISO A1";
    doc.layouts[1].page.paper_w_mm = 594.0;
    doc.layouts[1].page.paper_h_mm = 841.0;
    doc.layouts[1].page.landscape = false;
    doc.layouts[1].page.name = "Office";
    doc.layouts[1].page.style_table = "acad.ctb";
    doc.layouts[1].page.plot_lineweights = false;
    const auto on = [](std::uint8_t space) {
        EntityProps p;
        p.set_space(space);
        return p;
    };
    doc.lines = {{{0, 0}, {1, 0}, {}}, {{0, 0}, {2, 0}, on(2)}, {{0, 0}, {3, 0}, on(5)}};
    DocBlockDef tag;
    tag.name = "TAG";
    tag.lines = {{{0, 0}, {1, 1}, {}}};
    DocAttDef att;
    att.text.content = "NO";
    att.text.height = 2.5;
    tag.attdefs = {att};
    doc.block_defs = {tag};
    DocInsert in;
    in.block_name = "TAG";
    in.pos = {10, 10};
    in.props = on(5);
    in.attribs = {{"NO", "A-101"}};
    doc.inserts = {in};
    DocViewport a;
    a.center = {50, 50};
    a.props = on(2);
    DocViewport b = a;
    b.props = on(5);
    b.shape = {{{-10, -10}, {10, -10}, {0, 10}}, {}};
    DocViewport off = b;
    off.on = false;
    off.shape = {};
    doc.viewports = {a, b, off};
    return doc;
}
} // namespace

TEST_CASE("DXF keeps each layout: its name, order, sheet and objects") {
    for (const std::uint8_t active : {std::uint8_t{0}, std::uint8_t{5}}) {
        for (const DxfVersion version : {DxfVersion::R2000, DxfVersion::R2018}) {
            Document doc = two_sheets();
            doc.active_space = active;
            Document back;
            REQUIRE(parse_dxf(serialize_dxf(doc, version), back).ok);
            REQUIRE(back.layouts.size() == 3);
            CHECK(back.layouts[0].name == "Sheet A");
            CHECK(back.layouts[1].name == "Details");
            CHECK(back.layouts[2].name == "Empty");
            const PageSetup& page = back.layouts[1].page;
            CHECK(page.paper == "ISO A1");
            CHECK(page.paper_w_mm == 594.0);
            CHECK(page.paper_h_mm == 841.0);
            CHECK_FALSE(page.landscape);
            CHECK(page.name == "Office");
            CHECK(page.style_table == "acad.ctb");
            CHECK_FALSE(page.plot_lineweights);
            CHECK(back.layouts[0].page.paper == "ISO A4");
            CHECK(back.layouts[0].page.landscape);
            // The line's length says which sheet it was on.
            REQUIRE(back.lines.size() == 3);
            for (const DocLine& l : back.lines) {
                CHECK(l.props.space() == static_cast<int>(l.b.x) - 1);
            }
            REQUIRE(back.inserts.size() == 1);
            CHECK(back.inserts[0].props.space() == 2);
            REQUIRE(back.inserts[0].attribs.size() == 1);
            CHECK(back.inserts[0].attribs[0].value == "A-101");
            REQUIRE(back.viewports.size() == 3);
            int shaped = 0;
            int hidden = 0;
            for (const DocViewport& v : back.viewports) {
                shaped += v.shape.points.size() == 3 ? 1 : 0;
                hidden += v.on ? 0 : 1;
                CHECK((v.on || v.props.space() == 2));
            }
            CHECK(shaped == 1);
            CHECK(hidden == 1);
            CHECK(back.polylines.empty());
            REQUIRE(back.block_defs.size() == 1); // no layout is a block to insert
            CHECK(back.block_defs[0].name == "TAG");
        }
    }
}

TEST_CASE("DXF of another program: layouts by tab order, the first viewport of each is its own") {
    // Two layouts, "Plan" in front (its objects in ENTITIES), "Section" in *Paper_Space0, on
    // sheets turned a quarter; the block records come in another order.
    const std::string dxf =
        "0\nSECTION\n2\nTABLES\n0\nTABLE\n2\nBLOCK_RECORD\n"
        "0\nBLOCK_RECORD\n5\n1F\n2\n*Model_Space\n0\nBLOCK_RECORD\n5\n58\n2\n*PAPER_SPACE\n"
        "0\nBLOCK_RECORD\n5\n5c\n2\n*Paper_Space0\n0\nENDTAB\n0\nENDSEC\n"
        "0\nSECTION\n2\nBLOCKS\n"
        "0\nBLOCK\n2\n*Paper_Space0\n10\n0\n20\n0\n0\nCIRCLE\n10\n5\n20\n5\n40\n2\n"
        "0\nVIEWPORT\n10\n100\n20\n100\n40\n200\n41\n200\n68\n0\n69\n0\n90\n32864\n"
        "0\nVIEWPORT\n10\n60\n20\n60\n40\n50\n41\n50\n68\n0\n69\n0\n90\n32864\n0\nENDBLK\n0\nENDSEC\n"
        "0\nSECTION\n2\nENTITIES\n0\nCIRCLE\n67\n1\n10\n1\n20\n1\n40\n1\n0\nCIRCLE\n10\n1\n20\n1\n40\n3\n0\nENDSEC\n"
        "0\nSECTION\n2\nOBJECTS\n"
        "0\nLAYOUT\n5\n59\n100\nAcDbPlotSettings\n1\n\n4\nISO_A3_(297.00_x_420.00_MM)\n44\n297\n45\n420\n73\n1\n"
        "100\nAcDbLayout\n1\nPlan\n71\n2\n330\n58\n"
        "0\nLAYOUT\n5\n5D\n100\nAcDbPlotSettings\n1\n\n4\nRoll_900\n44\n900\n45\n1500\n73\n0\n"
        "100\nAcDbLayout\n1\nSection\n71\n1\n330\n5C\n"
        "0\nLAYOUT\n5\n22\n100\nAcDbPlotSettings\n1\n\n70\n1712\n100\nAcDbLayout\n1\nModel\n71\n0\n330\n1F\n"
        "0\nENDSEC\n0\nEOF\n";
    Document doc;
    REQUIRE(parse_dxf(dxf, doc).ok);
    REQUIRE(doc.layouts.size() == 2);
    CHECK(doc.layouts[0].name == "Section");
    CHECK(doc.layouts[0].page.paper == "Roll 900");
    CHECK_FALSE(doc.layouts[0].page.landscape);
    CHECK(doc.layouts[1].name == "Plan");
    CHECK(doc.layouts[1].page.paper == "ISO A3");
    CHECK(doc.layouts[1].page.landscape);
    CHECK(doc.layouts[1].page.paper_w_mm == 420.0);
    REQUIRE(doc.circles.size() == 3);
    for (const DocCircle& c : doc.circles) { // radius 1 on Plan, 2 on Section, 3 in the model
        CHECK(c.props.space() == (c.radius == 1.0 ? 2 : c.radius == 2.0 ? 1 : 0));
    }
    REQUIRE(doc.viewports.size() == 1);
    CHECK(doc.viewports[0].width == 50.0);
    CHECK(doc.viewports[0].on);
    CHECK(doc.viewports[0].props.space() == 1);
    CHECK(doc.block_defs.empty());
}

TEST_CASE("DXF: a layout in inches, from its printable corner, comes in as millimetres on the sheet") {
    // An 11 x 8.5 sheet: once as it is, once a portrait medium turned. Margins of 0.25 inch,
    // but for the ones the turned sheet has at its left and bottom.
    const auto file = [](const char* paper) {
        return std::string("0\nSECTION\n2\nTABLES\n0\nTABLE\n2\nBLOCK_RECORD\n") +
               "0\nBLOCK_RECORD\n5\n58\n2\n*Paper_Space\n0\nENDTAB\n"
               "0\nTABLE\n2\nDIMSTYLE\n0\nDIMSTYLE\n2\nStandard\n140\n0.125\n0\nENDTAB\n0\nENDSEC\n"
               "0\nSECTION\n2\nENTITIES\n"
               "0\nLINE\n67\n1\n10\n0\n20\n0\n11\n10\n21\n8\n"
               "0\nLINE\n10\n1\n20\n1\n11\n2\n21\n2\n"
               "0\nTEXT\n67\n1\n10\n1\n20\n2\n40\n0.125\n1\nA\n"
               "0\nDIMENSION\n67\n1\n70\n1\n3\nStandard\n13\n0\n23\n0\n14\n4\n24\n0\n10\n4\n20\n1\n"
               "0\nVIEWPORT\n67\n1\n69\n2\n68\n1\n10\n5\n20\n4\n40\n8\n41\n6\n12\n0\n22\n0\n45\n72\n"
               "0\nENDSEC\n0\nSECTION\n2\nOBJECTS\n0\nLAYOUT\n5\n59\n100\nAcDbPlotSettings\n1\n\n" +
               paper + "72\n0\n142\n1\n143\n1\n100\nAcDbLayout\n1\nPlan\n71\n1\n330\n58\n0\nENDSEC\n0\nEOF\n";
    };
    for (const auto& [paper, x, y] :
         {std::tuple{"40\n6.35\n41\n6.35\n42\n6.35\n43\n6.35\n44\n279.4\n45\n215.9\n73\n0\n", 6.35, 6.35},
          std::tuple{"40\n1\n41\n12\n42\n7\n43\n2\n44\n215.9\n45\n279.4\n73\n1\n", 12.0, 7.0}}) {
        Document doc;
        REQUIRE(parse_dxf(file(paper), doc).ok);
        REQUIRE(doc.layouts.size() == 1);
        CHECK(doc.layouts[0].page.paper_w_mm == Catch::Approx(279.4));
        CHECK(doc.layouts[0].page.landscape);
        REQUIRE(doc.lines.size() == 2);
        CHECK(doc.lines[0].a.x == Catch::Approx(x));
        CHECK(doc.lines[0].a.y == Catch::Approx(y));
        CHECK(doc.lines[0].b.x == Catch::Approx(254.0 + x));
        CHECK(doc.lines[1].b.x == 2.0); // the model stays as it is
        REQUIRE(doc.texts.size() == 1);
        CHECK(doc.texts[0].height == Catch::Approx(3.175));
        REQUIRE(doc.viewports.size() == 1);
        CHECK(doc.viewports[0].width == Catch::Approx(203.2));
        CHECK(doc.viewports[0].scale == Catch::Approx(25.4 / 12.0)); // 1 inch to 12 units
        REQUIRE(doc.dims.size() == 1);
        // Four units long, and still says 4; its text is as high on the sheet as it was.
        const DocDim& d = doc.dims[0];
        CHECK((d.b.x - d.a.x) * doc.dimstyles[d.style].linear_factor == Catch::Approx(4.0));
        CHECK(apply_dim_overrides(doc.dimstyles[d.style], d.overrides).text_height == Catch::Approx(3.175));
        // Written and read again, everything is where it was.
        Document back;
        REQUIRE(parse_dxf(serialize_dxf(doc), back).ok);
        CHECK(back.lines[0].b.x == Catch::Approx(254.0 + x));
        CHECK(back.viewports[0].scale == Catch::Approx(25.4 / 12.0));
        CHECK(back.dims[0].b.x == Catch::Approx(d.b.x));
    }
}
