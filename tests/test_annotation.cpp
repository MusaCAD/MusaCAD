// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include <algorithm>
#include <chrono>
#include <thread>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/core/annotation.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/grips.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/native_kernel_2d.hpp"
#include "musacad/core/scene_snapshot.hpp"
#include "musacad/core/ucs.hpp"

using namespace musacad::core;
using Catch::Approx;

namespace {
template <class Pred>
bool wait_until(GeometryEngine& e, Pred pred) {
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

// The height of the text strokes between x0 and x1.
double drawn_height(const RenderSnapshot& s, double x0, double x1) {
    double lo = 1e18;
    double hi = -1e18;
    for (const ColorBatch& b : s.line_batches) {
        if (!b.is_text) {
            continue;
        }
        for (std::size_t i = 2 * b.first; i < 2 * static_cast<std::size_t>(b.first + b.count); ++i) {
            const Vec2 p = s.line_vertices[i];
            if (p.x >= x0 && p.x <= x1) {
                lo = std::min(lo, p.y);
                hi = std::max(hi, p.y);
            }
        }
    }
    return hi - lo;
}
} // namespace

TEST_CASE("Annotation scales are read and named") {
    REQUIRE(parse_annotation_scale("1:50"));
    CHECK(parse_annotation_scale("1:50")->factor == Approx(50.0));
    CHECK(parse_annotation_scale("2:1")->factor == Approx(0.5));
    CHECK(parse_annotation_scale(" 1/4\" = 1'-0\" ")->factor == Approx(48.0));
    CHECK(parse_annotation_scale("1 1/2\"=1'-0\"")->factor == Approx(8.0));
    for (const char* bad : {"", "50", "1:", ":50", "0:5", "1:0", "a:b", "1/0:2", "1:-"}) {
        CAPTURE(bad);
        CHECK_FALSE(parse_annotation_scale(bad));
    }
    CHECK(annotation_scale_name(50.0) == "1:50");
    CHECK(annotation_scale_name(0.2) == "5:1");
    CHECK(annotation_scale_name(75.0) == "1:75");
}

TEST_CASE("CANNOSCALE sizes the annotative objects, in one undo step") {
    GeometryEngine engine;
    engine.start();
    engine.submit(SetTextStyleCommand{TextStyle{.name = "Notes", .annotative = true}, true});
    AddTextCommand t{{0, 0}, 2.5, 0.0, 0, "H", 1};
    t.style = "Notes";
    engine.submit(t);
    engine.submit(AddTextCommand{{100, 0}, 2.5, 0.0, 0, "H", 2}); // Standard: as it is
    REQUIRE(wait_until(engine, [](const RenderSnapshot& s) { return drawn_height(s, 90, 200) > 0.0; }));
    const double one = drawn_height(engine.snapshot(), -10, 50);
    REQUIRE(one > 0.0);

    engine.submit(SetAnnotationScaleCommand{"1:10", 10.0, 3});
    REQUIRE(wait_until(engine, [](const RenderSnapshot& s) { return s.annotation_scale == "1:10"; }));
    CHECK(drawn_height(engine.snapshot(), -10, 50) == Approx(10.0 * one));
    CHECK(drawn_height(engine.snapshot(), 90, 200) == Approx(one));

    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const RenderSnapshot& s) { return s.annotation_scale == "1:1"; }));
    CHECK(drawn_height(engine.snapshot(), -10, 50) == Approx(one));
    engine.submit(RedoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const RenderSnapshot& s) { return s.annotation_scale == "1:10"; }));
    CHECK(drawn_height(engine.snapshot(), -10, 50) == Approx(10.0 * one));
    CHECK(engine.snapshot().annotation_factor == Approx(10.0));
}

TEST_CASE("Viewports of different scales show an annotative text at one size on the sheet") {
    for (const bool annotative : {true, false}) {
        CAPTURE(annotative);
        GeometryStore store;
        EntityProps props;
        props.set_annotative(annotative);
        add_command_to_store(store, AddTextCommand{{0, 0}, 25.0, 0.0, 0, "H"}, props);
        store.set_annotation_scale("1:10", 10.0);
        io::Document doc = io::document_from_store(store);
        for (const double scale : {0.1, 0.02}) { // 1:10 and 1:50
            io::DocViewport v;
            v.center = {scale == 0.1 ? 50.0 : 200.0, 50.0};
            v.width = 80.0;
            v.height = 80.0;
            v.view_center = {0.0, 0.0};
            v.scale = scale;
            v.props.set_space(1);
            doc.viewports.push_back(v);
        }
        GeometryStore sheet;
        io::populate_store(sheet, doc);
        sheet.set_active_space(1);
        NativeKernel2D kernel;
        RenderSnapshot snap;
        build_render_snapshot(sheet, kernel, snap, 0.01, 1.0);
        const double tenth = drawn_height(snap, 10, 95);
        const double fiftieth = drawn_height(snap, 155, 245);
        REQUIRE(tenth > 0.0);
        CHECK(fiftieth == Approx(annotative ? tenth : tenth / 5.0));
        CHECK(sheet.texts().data()[0].height == Approx(25.0)); // the drawing is as it was
    }
}

TEST_CASE("An annotative dimension has its style's sizes times the scale, in both formats") {
    GeometryStore store;
    store.set_annotation_scale("1:20", 20.0);
    Command dim{AddDimensionCommand{.type = 0, .a = {0, 0}, .b = {500, 0}, .line_pt = {250, 100}}};
    std::get<AddDimensionCommand>(dim).props = EntityProps{};
    set_annotative(dim, true, store.annotation_factor());
    CHECK(is_annotative(dim));
    const auto& d = std::get<AddDimensionCommand>(dim);
    CHECK(apply_dim_overrides(DimStyle{}, d.overrides).text_height == Approx(50.0));
    CHECK(apply_dim_overrides(DimStyle{}, d.overrides).arrow_size == Approx(50.0));
    add_command_to_store(store, dim, *d.props);
    AddDimensionCommand own{.type = 0, .a = {0, 0}, .b = {300, 0}, .line_pt = {150, 200}};
    own.overrides.text_height = 7.0;
    own.overrides.set(DimOverrides::kTextHeight, true);
    add_command_to_store(store, own, EntityProps{});

    const io::Document doc = io::document_from_store(store);
    for (const bool dxf : {false, true}) {
        CAPTURE(dxf);
        io::Document back;
        REQUIRE((dxf ? io::parse_dxf(io::serialize_dxf(doc), back).ok
                     : io::parse_native(io::serialize_native(doc), back).ok));
        CHECK(back.annotation_scale == "1:20");
        CHECK(back.annotation_factor == Approx(20.0));
        REQUIRE(back.dims.size() == 2);
        CHECK(back.dims[0].props.annotative());
        CHECK(apply_dim_overrides(back.dimstyles[0], back.dims[0].overrides).text_height == Approx(50.0));
        CHECK(apply_dim_overrides(back.dimstyles[0], back.dims[0].overrides).arrow_size == Approx(50.0));
        CHECK_FALSE(back.dims[1].props.annotative());
        CHECK(apply_dim_overrides(back.dimstyles[0], back.dims[1].overrides).text_height == Approx(7.0));
    }
}

TEST_CASE("Annotative in Properties, and styles that make annotative objects") {
    io::Document doc;
    doc.dimstyles.push_back(DimStyle{.name = "Anno", .annotative = true});
    doc.text_styles.push_back(TextStyle{});
    doc.text_styles.push_back(TextStyle{.name = "Notes", .annotative = true});
    io::Document back;
    REQUIRE(io::parse_native(io::serialize_native(doc), back).ok);
    REQUIRE(back.dimstyles.size() == 2);
    CHECK_FALSE(back.dimstyles[0].annotative);
    CHECK(back.dimstyles[1].annotative);
    REQUIRE(back.text_styles.size() == 2);
    CHECK(back.text_styles[1].annotative);
}

TEST_CASE("A new drawing beside another starts with nothing of it") {
    GeometryStore first;
    first.set_annotation_scale("1:10", 10.0);
    first.set_ucs(Ucs{{5, 6}, 0.5});
    first.set_named_ucs({NamedUcs{"Part", Ucs{{5, 6}, 0.5}}});
    first.set_insbase({7, 8});
    first.set_mleader_styles({MLeaderStyle{}, MLeaderStyle{}});
    first.set_current_mleader_style(1);
    ConstraintSet set;
    set.bars = false;
    set.parameters.push_back(Parameter{"width", "10", 10.0});
    first.set_constraints(set);

    // The engine puts a drawing aside this way when another tab is opened.
    const GeometryStore aside = std::move(first);
    CHECK(aside.annotation_scale() == "1:10");
    first.clear();
    const GeometryStore fresh;
    CHECK(first.annotation_scale() == "1:1");
    CHECK(first.annotation_factor() == 1.0);
    CHECK(first.ucs().angle == 0.0);
    CHECK(distance(first.ucs().origin, Vec2{}) == 0.0);
    CHECK(first.named_ucs().empty());
    CHECK(distance(first.insbase(), Vec2{}) == 0.0);
    CHECK(first.mleader_styles().size() == fresh.mleader_styles().size());
    CHECK(first.current_mleader_style() == 0);
    CHECK(first.constraints().bars);
    CHECK(first.constraints().parameters.empty());

    io::Document doc;
    REQUIRE(io::parse_native("MUSACAD 52\nCANNOSCALE 10\nEND\n", doc).ok); // a scale without its name
    CHECK(doc.annotation_scale == "1:10");
}
