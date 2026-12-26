// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// Plot style tables: AutoCAD's .ctb files, read and written, and what a style does to a colour.

#include <string>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/plot_style.hpp"

using namespace musacad::core;
using namespace musacad::core::io;

TEST_CASE("A plot style table comes back from its file as it was", "[plotstyle]") {
    PlotStyleTable t = PlotStyleTable::as_drawn();
    t.description = "Workshop drawings";
    t.styles[0].color = Rgb{0, 0, 0};
    t.styles[0].lineweight = 0.5;
    t.styles[1].grayscale = true;
    t.styles[1].screen = 40;
    t.styles[2].lineweight = 0.37; // not one of the usual widths
    t.styles[2].end_style = 0;
    t.styles[3].linetype = 3;
    t.styles[3].dithering = false;
    const std::string bytes = write_plot_styles(t);
    PlotStyleTable back;
    std::string error;
    REQUIRE(parse_plot_styles(bytes, back, error));
    CHECK(error.empty());
    CHECK(back == t);

    PlotStyleTable named;
    named.named = true;
    named.styles.resize(2);
    named.styles[0].name = "Normal";
    named.styles[1].name = "Thin";
    named.styles[1].color = Rgb{10, 200, 30};
    REQUIRE(parse_plot_styles(write_plot_styles(named), back, error));
    CHECK(back == named);
    CHECK(back.for_color({255, 0, 0}) == nullptr);
}

TEST_CASE("A damaged or foreign file is not a plot style table", "[plotstyle]") {
    PlotStyleTable t;
    std::string error;
    CHECK_FALSE(parse_plot_styles("", t, error));
    CHECK_FALSE(parse_plot_styles("0\nSECTION\n", t, error));
    CHECK_FALSE(error.empty());
    const std::string good = write_plot_styles(PlotStyleTable::as_drawn());
    for (const std::size_t n : {std::size_t{40}, std::size_t{60}, std::size_t{70}, good.size() / 2}) {
        CHECK_FALSE(parse_plot_styles(good.substr(0, n), t, error));
    }
}

TEST_CASE("A colour plots by the style of its index, a true colour as it is", "[plotstyle]") {
    PlotStyleTable t = PlotStyleTable::as_drawn();
    t.styles[0].screen = 50;
    CHECK(t.for_color(dxf_aci_to_rgb(1)) == &t.styles[0]);
    CHECK(t.for_color(dxf_aci_to_rgb(5)) == &t.styles[4]);
    CHECK(t.for_color(dxf_aci_to_rgb(7)) == &t.styles[6]);
    CHECK(t.for_color({12, 34, 57}) == nullptr);

    PlotStyle s;
    CHECK(plot_style_color(s, {10, 20, 30}) == Rgb{10, 20, 30});
    s.screen = 0;
    CHECK(plot_style_color(s, {10, 20, 30}) == Rgb{255, 255, 255});
    s.screen = 50;
    s.color = Rgb{0, 0, 0};
    CHECK(plot_style_color(s, {10, 20, 30}) == Rgb{128, 128, 128});
    PlotStyle gray;
    gray.grayscale = true;
    CHECK(plot_style_color(gray, {255, 0, 0}) == Rgb{76, 76, 76});
}

TEST_CASE("The standard tables", "[plotstyle]") {
    for (const StandardPlotStyles& s : standard_plot_styles()) {
        INFO(s.file);
        CHECK(s.table.styles.size() == 255);
        PlotStyleTable back;
        std::string error;
        REQUIRE(parse_plot_styles(write_plot_styles(s.table), back, error));
        CHECK(back == s.table);
    }
    CHECK(plot_style_color(standard_plot_styles()[1].table.styles[0], {255, 0, 0}) == Rgb{0, 0, 0});
}
