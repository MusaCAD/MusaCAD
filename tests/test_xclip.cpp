// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// XCLIP (#174): the part of a block reference that shows -- what is cut, how it follows the
// reference, the file forms, and the command.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/block_resolve.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/insert_clip.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"

using namespace musacad::core;
using namespace musacad::core::io;

namespace {

struct Output : musacad::command::CommandOutput {
    void append_line(const std::string& l) override { lines.push_back(l); }
    void set_prompt(const std::string& p) override { prompts.push_back(p); }
    std::vector<std::string> lines;
    std::vector<std::string> prompts;
};
struct View : musacad::command::ViewControl {
    void zoom_extents() override {}
    void zoom_scale(double) override {}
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
    return false;
}

/// A block of one line along x from -10 to 10, a filled square 10 by 10 and a base point off
/// its origin.
Document drawing(std::optional<InsertClip> clip, DocInsert at = {"PART", {0, 0}}) {
    Document d;
    DocBlockDef b;
    b.name = "PART";
    b.base = {1, 2};
    b.lines.push_back(DocLine{{-10, 0}, {10, 0}});
    DocHatch h;
    h.loops = {{{0, 0}, {10, 0}, {10, 10}, {0, 10}}};
    h.pattern_name = "SOLID";
    b.hatches.push_back(h);
    d.block_defs.push_back(b);
    at.block_name = "PART";
    at.clip = std::move(clip);
    d.inserts.push_back(at);
    return d;
}

struct Drawn {
    std::vector<InsertSeg> segs;
    std::vector<InsertFill> fills;
    double length = 0.0;
    double area = 0.0;
};
Drawn draw(const Document& d) {
    GeometryStore s;
    populate_store(s, d);
    Drawn out;
    const auto& ins = s.inserts();
    for (std::uint32_t i = 0; i < ins.slot_count(); ++i) {
        if (ins.alive(i)) {
            resolve_insert(s, ins.data()[i], 0.01, out.segs, &out.fills);
        }
    }
    for (const InsertSeg& g : out.segs) {
        out.length += distance(g.a, g.b);
    }
    for (const InsertFill& f : out.fills) {
        out.area += std::abs((f.b.x - f.a.x) * (f.c.y - f.a.y) - (f.b.y - f.a.y) * (f.c.x - f.a.x)) / 2.0;
    }
    return out;
}
bool near(double a, double b, double tol = 1e-6) { return std::abs(a - b) <= tol; }
bool near(Vec2 a, Vec2 b, double tol = 1e-6) { return distance(a, b) <= tol; }

const InsertClip kBox{{{-4, -1}, {5, -1}, {5, 4}, {-4, 4}}};

} // namespace

TEST_CASE("#174 XCLIP keeps what is inside, edges included") {
    std::vector<InsertSeg> s{{{-10, 0}, {10, 0}}, {{-10, 5}, {10, 5}}, {{0, 1}, {1, 1}}, {{20, 0}, {30, 0}}};
    // A U: the line at 0 crosses its floor, the one at 5 both arms.
    const std::vector<Vec2> u{{-6, -1}, {6, -1}, {6, 8}, {4, 8}, {4, 2}, {-4, 2}, {-4, 8}, {-6, 8}};
    clip::clip_segments(u, s, 0);
    REQUIRE(s.size() == 4);
    CHECK(near(s[0].a, {-6, 0}));
    CHECK(near(s[0].b, {6, 0}));
    CHECK(near(s[1].a, {-6, 5}));
    CHECK(near(s[1].b, {-4, 5}));
    CHECK(near(s[2].a, {4, 5}));
    CHECK(near(s[2].b, {6, 5}));
    CHECK(near(s[3].b, {1, 1}));

    // Along an edge, and past it; what came before `first` is not touched.
    s = {{{50, 50}, {60, 60}}, {{-10, 0}, {10, 0}}};
    clip::clip_segments({{0, 0}, {4, 0}, {4, 4}, {0, 4}}, s, 1);
    REQUIRE(s.size() == 2);
    CHECK(near(s[0].a, {50, 50}));
    CHECK(near(s[1].a, {0, 0}));
    CHECK(near(s[1].b, {4, 0}));

    // Far from the origin, where a coordinate's rounding is larger.
    const Vec2 far{5e6, 4e6};
    s = {{far + Vec2{-10, 0}, far + Vec2{10, 0}}};
    clip::clip_segments({far, far + Vec2{4, 0}, far + Vec2{4, 4}, far + Vec2{0, 4}}, s, 0);
    REQUIRE(s.size() == 1);
    CHECK(near(distance(s[0].a, s[0].b), 4.0, 1e-5));

    CHECK_FALSE(clip::valid_boundary({{0, 0}, {4, 4}, {4, 0}, {0, 4}})); // crosses itself
    CHECK_FALSE(clip::valid_boundary({{0, 0}, {4, 4}, {8, 8}}));
    CHECK(clip::valid_boundary(u));
}

TEST_CASE("#174 a clip follows its reference, nested ones too") {
    const Drawn whole = draw(drawing(std::nullopt));
    CHECK(near(whole.length, 20.0));
    CHECK(near(whole.area, 100.0));
    const Drawn part = draw(drawing(kBox));
    CHECK(near(part.length, 9.0));
    CHECK(near(part.area, 20.0)); // x 0..5, y 0..4
    InsertClip off = kBox;
    off.on = false;
    CHECK(near(draw(drawing(off)).length, 20.0));

    DocInsert placed;
    placed.pos = {100, 50};
    placed.scale_x = -2.0;
    placed.scale_y = 2.0;
    placed.rotation = 0.7;
    const Drawn turned = draw(drawing(kBox, placed));
    CHECK(near(turned.length, 18.0));
    CHECK(near(turned.area, 80.0));

    // Inside another block, with a clip of its own.
    Document d = drawing(kBox);
    DocBlockDef outer;
    outer.name = "OUTER";
    outer.inserts = d.inserts;
    d.block_defs.push_back(outer);
    d.inserts[0] = DocInsert{"OUTER", {7, 7}};
    CHECK(near(draw(d).length, 9.0));
    d.inserts[0].clip = InsertClip{{{-3, -10}, {0, -10}, {0, 10}, {-3, 10}}};
    CHECK(near(draw(d).length, 3.0));
}

TEST_CASE("#174 a clip is kept in the drawing and in DXF") {
    DocInsert placed;
    placed.pos = {100, 50};
    placed.scale_x = -2.0;
    placed.scale_y = 3.0;
    placed.rotation = 0.7;
    for (const bool on : {true, false}) {
        InsertClip c{{{-4, -1}, {5, -1}, {6, 4}, {0, 6}, {-4, 4}}};
        c.on = on;
        Document d = drawing(c, placed);
        DocBlockDef outer;
        outer.name = "OUTER";
        outer.inserts = d.inserts;
        d.block_defs.push_back(outer);
        const auto same = [&](const Document& back) {
            const auto alike = [&](const DocInsert& in) {
                REQUIRE(in.clip.has_value());
                CHECK(in.clip->on == on);
                REQUIRE(in.clip->boundary.size() == c.boundary.size());
                for (std::size_t i = 0; i < c.boundary.size(); ++i) {
                    CHECK(near(in.clip->boundary[i], c.boundary[i], 1e-9));
                }
            };
            REQUIRE(back.inserts.size() == 1);
            alike(back.inserts[0]);
            const auto o = std::find_if(back.block_defs.begin(), back.block_defs.end(),
                                        [](const DocBlockDef& b) { return b.name == "OUTER"; });
            REQUIRE(o != back.block_defs.end());
            REQUIRE(o->inserts.size() == 1);
            alike(o->inserts[0]);
        };
        Document native;
        REQUIRE(parse_native(serialize_native(d), native).ok);
        same(native);
        const std::string text = serialize_dxf(d);
        CHECK(text.find("AcDbSpatialFilter") != std::string::npos);
        Document dxf;
        REQUIRE(parse_dxf(text, dxf).ok);
        same(dxf);
    }
    CHECK(serialize_dxf(drawing(std::nullopt)).find("SPATIAL_FILTER") == std::string::npos);
    Document bad;
    CHECK_FALSE(parse_native([] {
                    std::string s = serialize_native(drawing(kBox));
                    s.replace(s.find("INSERTCLIP 1 4"), 14, "INSERTCLIP 1 9");
                    return s;
                }(), bad).ok);
}

TEST_CASE("#174 DXF clips as other programs write them") {
    // Two corners, in a frame of the boundary's own moved by (10, 20), on a reference that was
    // at (100, 0) when it was clipped and has moved since; and a 2 by 1 grid (MINSERT).
    const auto file = [](const std::string& grid) {
        return std::string("0\nSECTION\n2\nBLOCKS\n0\nBLOCK\n8\n0\n2\nP\n70\n0\n10\n0\n20\n0\n0\nLINE\n8\n0\n10\n-10\n20\n0\n"
                           "11\n10\n21\n0\n0\nENDBLK\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n0\nINSERT\n5\nA0\n"
                           "102\n{ACAD_XDICTIONARY\n360\na1\n102\n}\n8\n0\n2\nP\n10\n500\n20\n0\n") +
               grid +
               "0\nENDSEC\n0\nSECTION\n2\nOBJECTS\n0\nDICTIONARY\n5\nA1\n3\nACAD_FILTER\n360\nA2\n"
               "0\nDICTIONARY\n5\nA2\n3\nSPATIAL\n350\nA3\n0\nSPATIAL_FILTER\n5\nA3\n100\nAcDbFilter\n"
               "100\nAcDbSpatialFilter\n70\n2\n10\n107\n20\n15\n10\n112\n20\n25\n71\n1\n72\n1\n40\n9\n73\n0\n"
               "40\n1\n40\n0\n40\n0\n40\n-100\n40\n0\n40\n1\n40\n0\n40\n0\n40\n0\n40\n0\n40\n1\n40\n0\n"
               "40\n1\n40\n0\n40\n0\n40\n10\n40\n0\n40\n1\n40\n0\n40\n20\n40\n0\n40\n0\n40\n1\n40\n0\n"
               "0\nENDSEC\n0\nEOF\n";
    };
    Document one;
    REQUIRE(parse_dxf(file(""), one).ok);
    const Drawn d = draw(one);
    REQUIRE(d.segs.size() == 1);
    CHECK(near(d.segs[0].a, {497, 0}));
    CHECK(near(d.segs[0].b, {502, 0}));

    Document grid;
    REQUIRE(parse_dxf(file("70\n2\n71\n1\n44\n10\n45\n0\n"), grid).ok);
    REQUIRE(grid.inserts.size() == 2);
    const Drawn g = draw(grid); // the second copy, from 500 to 520, shows from 500 to 502
    REQUIRE(g.segs.size() == 2);
    CHECK(near(g.length, 7.0));
}

TEST_CASE("#174 R12 DXF gets the part of a clipped reference that shows") {
    R12Conversions done;
    const std::string text = serialize_dxf_r12(drawing(kBox), done);
    CHECK(done.clipped == 1);
    CHECK(done.summary().find("1 clipped block reference") != std::string::npos);
    Document back;
    REQUIRE(parse_dxf(text, back).ok);
    CHECK(back.inserts.empty());
    REQUIRE(back.lines.size() == 1);
    CHECK(near(distance(back.lines[0].a, back.lines[0].b), 9.0));
}

TEST_CASE("#174 XCLIP on, off, deleted, drawn, and undone in one step") {
    GeometryEngine engine;
    engine.start();
    const std::string path = "/tmp/musacad_xclip_" + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())) + ".musa";
    REQUIRE(save_native(drawing(std::nullopt), path).ok);
    engine.submit(OpenDocumentCommand{path});
    const auto shown = [&](double want) {
        return wait_until(engine, [&](const RenderSnapshot& s) {
            double len = 0.0;
            for (std::size_t i = 0; i + 1 < s.line_vertices.size(); i += 2) {
                len += distance(s.line_vertices[i], s.line_vertices[i + 1]);
            }
            return near(len, want, 1e-3);
        });
    };
    REQUIRE(shown(20.0));
    engine.submit(SelectAllCommand{});
    XclipCommand c;
    c.boundary = {{-3, -5}, {3, -5}, {3, 5}, {-3, 5}};
    c.group = 1;
    engine.submit(c);
    CHECK(shown(6.0));
    using Op = XclipCommand::Op;
    engine.submit(XclipCommand{Op::Off, {}, {}, 0.0, 2});
    CHECK(shown(20.0));
    engine.submit(XclipCommand{Op::On, {}, {}, 0.0, 3});
    CHECK(shown(6.0));
    engine.submit(XclipCommand{Op::Polyline, {}, {}, 0.0, 4});
    CHECK(shown(6.0 + 32.0));
    engine.submit(UndoLastGroupCommand{});
    CHECK(shown(6.0));
    // A boundary that crosses itself changes nothing.
    engine.submit(XclipCommand{Op::New, {{0, 0}, {4, 4}, {4, 0}, {0, 4}}, {}, 0.0, 5});
    engine.submit(XclipCommand{Op::Delete, {}, {}, 0.0, 6});
    CHECK(shown(20.0));
    engine.submit(UndoLastGroupCommand{});
    CHECK(shown(6.0));
    engine.submit(RedoLastGroupCommand{});
    CHECK(shown(20.0));
    engine.stop();
    std::remove(path.c_str());
}

TEST_CASE("#174 XCLIP prompts") {
    std::vector<Command> cmds;
    Output out;
    View view;
    musacad::command::CommandProcessor proc{[&](Command c) { cmds.push_back(std::move(c)); }, &view, out};
    proc.set_selection_count(1);
    const auto last = [&]() -> const XclipCommand* {
        for (auto it = cmds.rbegin(); it != cmds.rend(); ++it) {
            if (const auto* c = std::get_if<XclipCommand>(&*it)) {
                return c;
            }
        }
        return nullptr;
    };
    using Op = XclipCommand::Op;
    const auto run = [&](std::initializer_list<const char*> lines) {
        cmds.clear();
        proc.submit_line("XC");
        for (const char* l : lines) {
            proc.submit_line(l);
        }
        const XclipCommand* c = last();
        REQUIRE(c != nullptr);
        return *c;
    };
    const XclipCommand box = run({"", "", "1,1", "5,4"});
    CHECK(box.op == Op::New);
    REQUIRE(box.boundary.size() == 4);
    CHECK(near(box.boundary[2], {5, 4}));
    CHECK(run({"N", "P", "0,0", "5,0", "9,9", "U", "5,5", ""}).boundary.size() == 3);
    const XclipCommand from = run({"N", "S", "3,3"});
    CHECK(from.op == Op::FromPolyline);
    CHECK(near(from.pick, {3, 3}));
    CHECK(run({"ON"}).op == Op::On);
    CHECK(run({"OFF"}).op == Op::Off);
    CHECK(run({"D"}).op == Op::Delete);
    CHECK(run({"P"}).op == Op::Polyline);
}
