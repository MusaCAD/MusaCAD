// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The texts a plot keeps as strings, for the text of a PDF.

#include <algorithm>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/core/block_resolve.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/native_kernel_2d.hpp"
#include "musacad/core/render_snapshot.hpp"
#include "musacad/core/scene_snapshot.hpp"

using namespace musacad::core;
using Catch::Approx;

namespace {

RenderSnapshot plotted(const GeometryStore& s) {
    RenderSnapshot out;
    out.want_texts = true;
    build_render_snapshot(s, NativeKernel2D{}, out, 0.01, 1.0);
    return out;
}

const PlacedText* find(const RenderSnapshot& snap, const std::string& text) {
    const auto at = std::find_if(snap.texts.begin(), snap.texts.end(), [&](const PlacedText& t) { return t.text == text; });
    return at == snap.texts.end() ? nullptr : &*at;
}

} // namespace

TEST_CASE("A plot keeps its texts where they are drawn", "[plottexts]") {
    GeometryStore s;
    s.add_text({10, 20}, 2.5, 0.0, 0, "%%c50 HOLE");
    const RenderSnapshot snap = plotted(s);
    REQUIRE(snap.texts.size() == 1);
    const PlacedText& t = snap.texts[0];
    CHECK(t.text.find("%%") == std::string::npos); // as it is drawn
    CHECK(t.text.ends_with("50 HOLE"));
    CHECK(t.origin.x == Approx(10.0));
    CHECK(t.origin.y == Approx(20.0));
    CHECK(t.along.x > 5.0);
    CHECK(t.up.y == Approx(2.5));
    // The live drawing does not carry them.
    RenderSnapshot live;
    build_render_snapshot(s, NativeKernel2D{}, live, 0.01, 1.0);
    CHECK(live.texts.empty());
}

TEST_CASE("The texts of a block are kept where its reference puts them", "[plottexts]") {
    GeometryStore s;
    BlockDef def;
    def.name = "TAG";
    BlockText note;
    note.content = "NOTE";
    note.pos = {1, 0};
    note.height = 1.0;
    def.content.texts.push_back(note);
    BlockAttDef a;
    a.tag = "NO";
    a.def = "A-101";
    a.text.pos = {0, 5};
    a.text.height = 1.0;
    def.content.attdefs.push_back(a);
    const std::uint16_t block = s.add_block(def);
    InsertData in;
    in.block = block;
    in.pos = {100, 50};
    in.scale_x = 2.0;
    in.scale_y = 2.0;
    std::vector<InsertSeg> segs;
    std::vector<PlacedText> texts;
    resolve_insert(s, in, 0.01, segs, nullptr, &texts);
    REQUIRE(texts.size() == 2);
    CHECK(texts[0].text == "NOTE");
    CHECK(texts[0].origin.x == Approx(102.0));
    CHECK(texts[0].up.y == Approx(2.0));
    CHECK(texts[1].text == "A-101");
    CHECK(texts[1].origin.y == Approx(60.0));
}

TEST_CASE("A viewport keeps the texts it shows, at its scale", "[plottexts]") {
    GeometryStore s;
    s.add_text({0, 0}, 10.0, 0.0, 0, "IN");
    s.add_text({5000, 0}, 10.0, 0.0, 0, "OUT");
    const std::uint8_t sheet = s.add_layout("Sheet");
    REQUIRE(sheet != 0);
    s.set_active_space(sheet);
    EntityProps p;
    p.set_space(sheet);
    s.add_viewport({100, 100}, 80, 60, {0, 0}, 0.5, true, p);
    const RenderSnapshot snap = plotted(s);
    const PlacedText* in = find(snap, "IN");
    REQUIRE(in != nullptr);
    CHECK(in->origin.x == Approx(100.0));
    CHECK(in->up.y == Approx(5.0));
    CHECK(find(snap, "OUT") == nullptr);
}
