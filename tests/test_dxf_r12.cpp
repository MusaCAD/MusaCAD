// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// DXF of AutoCAD Release 12: only the records, names and colours that release knows, the
// same picture for what it has no entity for, and the report of what was converted.

#include "test_temp.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"

using namespace musacad::core;
using namespace musacad::core::io;
using Catch::Approx;

namespace {

using Pairs = std::vector<std::pair<int, std::string>>;

Pairs pairs_of(const std::string& text) {
    Pairs out;
    std::istringstream in(text);
    std::string c;
    std::string v;
    while (std::getline(in, c) && std::getline(in, v)) {
        out.emplace_back(std::stoi(c), v);
    }
    return out;
}

std::string r12(const Document& doc, R12Conversions* done = nullptr) {
    R12Conversions own;
    return serialize_dxf_r12(doc, done != nullptr ? *done : own);
}

Document read(const std::string& text) {
    Document back;
    const IoResult r = parse_dxf(text, back);
    INFO(r.message);
    REQUIRE(r.ok);
    return back;
}

std::size_t count_of(const Pairs& p, const std::string& type) {
    return static_cast<std::size_t>(
        std::count_if(p.begin(), p.end(), [&](const auto& x) { return x.first == 0 && x.second == type; }));
}

/// A drawing with one of everything R12 has no entity for, and most of what it has.
Document everything() {
    Document d;
    d.layers.push_back(Layer{"Walls & doors, ground floor (north)", {200, 30, 30}});
    d.layers.push_back(Layer{"Walls & doors, ground floor (south)", {0, 255, 0}});
    d.lines.push_back(DocLine{{0, 0}, {100, 0}});
    d.lines.back().props.layer = 1;
    d.lines.push_back(DocLine{{0, 0}, {0, 50}});
    d.lines.back().props.layer = 2;
    d.circles.push_back(DocCircle{{20, 20}, 5});
    d.arcs.push_back(DocArc{{40, 20}, 5, 0.0, 1.5});
    d.points.push_back({{1, 2}});
    d.polylines.push_back(DocPolyline{{{0, 0}, {10, 0}, {10, 10}}, true, {}, {0.0, 1.0, 0.0}});
    d.ellipses.push_back(DocEllipse{{60, 20}, {8, 0}, 0.5});
    DocSpline s;
    s.control_points = {{0, 60}, {10, 80}, {20, 40}, {30, 60}};
    d.splines.push_back(s);
    DocText t;
    t.pos = {5, 90};
    t.content = "\xC3\x98 20 \xE2\x80\x94 bore";
    d.texts.push_back(t);
    DocMText m;
    m.block.pos = {50, 90};
    m.block.height = 3.0;
    m.content = "First\nSecond";
    d.mtexts.push_back(m);
    DocHatch solid;
    solid.loops = {{{70, 40}, {90, 40}, {90, 60}, {70, 60}}};
    d.hatches.push_back(solid);
    DocHatch lined = solid;
    lined.pattern_name = "ANSI31";
    d.hatches.push_back(lined);
    DocDim dim;
    dim.a = {0, 0};
    dim.b = {100, 0};
    dim.line_pt = {50, -15};
    d.dims.push_back(dim);
    d.xlines.push_back(DocXline{{0, 0}, {1, 0}});
    d.xlines.push_back(DocXline{{0, 0}, {0, 1}, true});
    DocLeader l;
    l.tip = {5, 5};
    l.knee = {15, 15};
    l.content = "NOTE";
    d.leaders.push_back(l);
    return d;
}

} // namespace

TEST_CASE("R12 DXF has only what R12 knows") {
    R12Conversions done;
    const Pairs p = pairs_of(r12(everything(), &done));
    REQUIRE(p.size() > 100);
    REQUIRE(p[2] == std::pair<int, std::string>{9, "$ACADVER"});
    REQUIRE(p[3] == std::pair<int, std::string>{1, "AC1009"});
    REQUIRE(p.back() == std::pair<int, std::string>{0, "EOF"});
    const std::set<std::string> known = {"SECTION", "ENDSEC", "TABLE",  "ENDTAB",   "LTYPE",  "LAYER", "STYLE",
                                         "BLOCK",   "ENDBLK", "LINE",   "CIRCLE",   "ARC",    "POINT", "POLYLINE",
                                         "VERTEX",  "SEQEND", "TEXT",   "SOLID",    "INSERT", "ATTRIB", "ATTDEF",
                                         "EOF"};
    for (const auto& [code, value] : p) {
        INFO(code << " " << value);
        // Subclass markers, handles of owners, true colours, lineweights, transparency: later.
        REQUIRE(code < 80);
        REQUIRE(std::all_of(value.begin(), value.end(), [](unsigned char c) { return c >= 0x20 && c < 0x7F; }));
        if (code == 0) {
            REQUIRE(known.contains(value));
        }
        if (code == 8) {
            REQUIRE(value.size() <= 31);
            REQUIRE(value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789$-_") == std::string::npos);
        }
        if (code >= 10 && code < 60) {
            REQUIRE(value.find_first_of("eEn") == std::string::npos); // no exponents, no nan
        }
    }
    REQUIRE(done.curves == 2);
    REQUIRE(done.hatches == 2);
    REQUIRE(done.mtexts == 1);
    REQUIRE(done.dims == 1);
    REQUIRE(done.leaders == 1);
    REQUIRE(done.xlines == 2);
    REQUIRE(done.renamed);
    const std::string said = done.summary();
    INFO(said);
    REQUIRE(said.find("2 hatches") != std::string::npos);
    REQUIRE(said.find("1 dimension,") != std::string::npos);
    REQUIRE(said.find("left out") == std::string::npos);
}

TEST_CASE("R12 DXF reads back with the same geometry") {
    const Document src = everything();
    const Document back = read(r12(src));
    // Two long layer names that begin alike stay two layers, and keep their entities.
    REQUIRE(back.layers.size() == 3);
    REQUIRE(back.layers[1].name != back.layers[2].name);
    const auto on = [&](std::uint16_t layer) {
        return std::count_if(back.lines.begin(), back.lines.end(), [&](const DocLine& l) { return l.props.layer == layer; });
    };
    REQUIRE(on(1) == 1);
    REQUIRE(on(2) == 1);
    REQUIRE(back.layers[2].color == Rgb{0, 255, 0});
    REQUIRE(back.circles.size() == 1);
    REQUIRE(back.circles[0].radius == Approx(5.0));
    REQUIRE(back.arcs.size() == 1);
    REQUIRE(back.arcs[0].end_angle == Approx(1.5));
    REQUIRE(back.points.size() == 1);
    // The bulged triangle, then the ellipse and the spline as polylines through the curve.
    const auto bulged = std::find_if(back.polylines.begin(), back.polylines.end(),
                                     [](const DocPolyline& p) { return p.points.size() == 3 && !p.bulges.empty(); });
    REQUIRE(bulged != back.polylines.end());
    REQUIRE(bulged->closed);
    REQUIRE(bulged->bulges[1] == Approx(1.0));
    const auto ellipse = std::find_if(back.polylines.begin(), back.polylines.end(), [](const DocPolyline& p) {
        return p.closed && p.points.size() > 50 && std::all_of(p.points.begin(), p.points.end(), [](Vec2 v) {
            return std::abs(std::pow((v.x - 60) / 8, 2) + std::pow((v.y - 20) / 4, 2) - 1.0) < 1e-9;
        });
    });
    REQUIRE(ellipse != back.polylines.end());
    REQUIRE(std::any_of(back.polylines.begin(), back.polylines.end(), [](const DocPolyline& p) {
        return !p.closed && p.points.front() == Vec2{0, 60} && length(p.points.back() - Vec2{30, 60}) < 1e-9;
    }));
    // A solid hatch covers what it covered.
    double area = 0.0;
    for (const DocHatch& h : back.hatches) {
        for (const auto& loop : h.loops) {
            double twice = 0.0;
            for (std::size_t i = 0; i < loop.size(); ++i) {
                const Vec2 a = loop[i];
                const Vec2 b = loop[(i + 1) % loop.size()];
                twice += a.x * b.y - b.x * a.y;
            }
            if (loop[0].x >= 70 && loop[0].y >= 40) {
                area += std::abs(twice) / 2;
            }
        }
    }
    REQUIRE(area == Approx(400.0));
    // A construction line runs past the drawing on both sides, a ray on one.
    const auto far = [&](double x) {
        return std::any_of(back.lines.begin(), back.lines.end(), [&](const DocLine& l) {
            return l.a.y == 0 && l.b.y == 0 && (x < 0 ? std::min(l.a.x, l.b.x) < x : std::max(l.a.x, l.b.x) > x);
        });
    };
    REQUIRE(far(-500));
    REQUIRE(far(500));
    REQUIRE(std::none_of(back.lines.begin(), back.lines.end(), [](const DocLine& l) { return std::min(l.a.y, l.b.y) < -100; }));
}

TEST_CASE("R12 DXF: text keeps its letters, paragraphs become a TEXT a line") {
    const std::string out = r12(everything());
    REQUIRE(out.find("\\U+00D8 20 \\U+2014 bore") != std::string::npos);
    const Document back = read(out);
    REQUIRE(back.mtexts.empty());
    const auto first = std::find_if(back.texts.begin(), back.texts.end(), [](const DocText& t) { return t.content == "First"; });
    const auto second = std::find_if(back.texts.begin(), back.texts.end(), [](const DocText& t) { return t.content == "Second"; });
    REQUIRE(first != back.texts.end());
    REQUIRE(second != back.texts.end());
    REQUIRE(first->pos.x == Approx(50.0));
    REQUIRE(first->pos.y == Approx(87.0));
    REQUIRE(second->pos.y < first->pos.y);
    REQUIRE(first->height == Approx(3.0));
}

TEST_CASE("R12 DXF: justified text is placed as it was") {
    Document d;
    for (std::uint8_t j = 0; j < 15; ++j) {
        DocText t;
        t.pos = {10.0 * j, 5.0};
        t.align = {10.0 * j + 8.0, 5.0};
        t.justify = j;
        t.content = "Ab";
        d.texts.push_back(t);
    }
    const Document back = read(r12(d));
    REQUIRE(back.texts.size() == d.texts.size());
    for (std::size_t i = 0; i < d.texts.size(); ++i) {
        INFO("justification " << i);
        CHECK(back.texts[i].justify == d.texts[i].justify);
        CHECK(length(back.texts[i].pos - d.texts[i].pos) < 1e-9);
        if (i != 3) { // Aligned: as high as its two points make it
            CHECK(back.texts[i].height == Approx(2.5));
        }
    }
}

TEST_CASE("R12 DXF: blocks, their attributes and what R12 has not inside them") {
    Document d;
    DocBlockDef b;
    b.name = "Door type A/1";
    b.base = {1, 1};
    b.lines.push_back(DocLine{{1, 1}, {11, 1}});
    b.lines.back().props.set_color_by_block(true);
    DocHatch h;
    h.loops = {{{1, 1}, {3, 1}, {3, 3}, {1, 3}}};
    b.hatches.push_back(h);
    DocAttDef number;
    number.text.pos = {2, 4};
    number.text.height = 2.0;
    number.text.content = "NUMBER";
    number.prompt = "Door number";
    number.def = "D0";
    b.attdefs.push_back(number);
    DocAttDef maker = number;
    maker.text.content = "MAKER";
    maker.def = "ACME";
    maker.flags = 2; // constant
    b.attdefs.push_back(maker);
    d.block_defs.push_back(b);
    DocInsert in;
    in.block_name = b.name;
    in.pos = {100, 200};
    in.scale_x = in.scale_y = 2.0;
    in.rotation = 1.5707963267948966;
    in.attribs = {{"NUMBER", "D7"}, {"MAKER", "ACME"}};
    d.inserts.push_back(in);

    const std::string out = r12(d);
    const Pairs p = pairs_of(out);
    REQUIRE(count_of(p, "ATTDEF") == 2);
    REQUIRE(count_of(p, "ATTRIB") == 1); // the constant one is the block's
    REQUIRE(count_of(p, "SOLID") == 2);
    const Document back = read(out);
    REQUIRE(back.block_defs.size() == 1);
    REQUIRE(back.block_defs[0].name == "DOOR_TYPE_A_1");
    REQUIRE(back.block_defs[0].base == Vec2{1, 1});
    REQUIRE(back.block_defs[0].lines.size() == 1);
    REQUIRE(back.block_defs[0].lines[0].props.color_by_block());
    REQUIRE(back.block_defs[0].attdefs.size() == 2);
    REQUIRE(back.inserts.size() == 1);
    REQUIRE(back.inserts[0].block_name == "DOOR_TYPE_A_1");
    REQUIRE(back.inserts[0].scale_x == Approx(2.0));
    REQUIRE(back.inserts[0].rotation == Approx(in.rotation));
    const auto& values = back.inserts[0].attribs;
    REQUIRE(std::any_of(values.begin(), values.end(), [](const DocAttrib& a) { return a.tag == "NUMBER" && a.value == "D7"; }));
    // The attribute stands where the block's text is: (2,4) from (1,1), twice as large, turned.
    const auto at = std::find(p.begin(), p.end(), std::pair<int, std::string>{0, "ATTRIB"});
    const auto x = std::find_if(at, p.end(), [](const auto& v) { return v.first == 10; });
    REQUIRE(std::stod(x->second) == Approx(94.0));
    REQUIRE(std::stod((x + 1)->second) == Approx(202.0));
}

TEST_CASE("R12 DXF: the nearest of the 255 colours, black as 7") {
    Document d;
    const auto line = [&](Rgb c) {
        d.lines.push_back(DocLine{{0, 0}, {1, 1}});
        d.lines.back().props.set_color_by_layer(false);
        d.lines.back().props.color = c;
    };
    line({255, 0, 0});
    line({250, 4, 2});
    line({0, 0, 0});
    line({134, 134, 134});
    std::vector<std::string> colours;
    bool in_line = false;
    for (const auto& [code, value] : pairs_of(r12(d))) {
        in_line = code == 0 ? value == "LINE" : in_line;
        if (in_line && code == 62) {
            colours.push_back(value);
        }
    }
    REQUIRE(colours == std::vector<std::string>{"1", "1", "7", "252"});
}

TEST_CASE("R12 DXF: layers off and frozen keep their entities, what has no place is named") {
    Document d;
    Layer off{"Hidden"};
    off.on = false;
    d.layers.push_back(off);
    DocHatch h;
    h.loops = {{{0, 0}, {5, 0}, {5, 5}, {0, 5}}};
    h.props.layer = 1;
    d.hatches.push_back(h);
    h.pattern_name = "WIPEOUT";
    d.hatches.push_back(h);
    d.image_defs.push_back({});
    d.images.push_back({});
    R12Conversions done;
    const Document back = read(r12(d, &done));
    REQUIRE_FALSE(back.layers[1].on);
    REQUIRE_FALSE(back.hatches.empty());
    REQUIRE(back.hatches[0].props.layer == 1);
    REQUIRE(done.summary().find("left out: 1 image, 1 wipeout") != std::string::npos);
}

TEST_CASE("save_dxf writes R12 when asked, and says what it converted") {
    const auto path = test_temp::dir() / "musacad_test_r12.dxf";
    const IoResult r = save_dxf(everything(), path.string(), DxfVersion::R12);
    INFO(r.message);
    REQUIRE(r.ok);
    REQUIRE(r.message.find("R12 DXF; converted to lines, polylines, solids and text: ") != std::string::npos);
    Document back;
    REQUIRE(load_dxf(path.string(), back).ok);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    // An empty drawing is a file too.
    REQUIRE(read(r12(Document{})).empty());
}
