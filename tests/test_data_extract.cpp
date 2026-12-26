// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// DATAEXTRACTION's rows: objects counted by their properties, lengths and areas added up.

#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "musacad/core/data_extract.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/native_kernel_2d.hpp"

using namespace musacad::core;
using Grid = std::vector<std::vector<std::string>>;

TEST_CASE("Objects are counted by layer, their lengths added up", "[extract]") {
    GeometryStore store;
    NativeKernel2D kernel;
    DrawingUnits units;
    units.linear_precision = 2;
    store.set_units(units);
    const std::uint16_t pipes = store.add_layer(Layer{"Pipes"});
    EntityProps on_pipes;
    on_pipes.layer = pipes;
    EntityProps red = on_pipes;
    red.set_color_by_layer(false);
    red.color = Rgb{255, 0, 0};
    std::vector<EntityHandle> all;
    all.push_back(store.add_line({0, 0}, {10, 0}, on_pipes));
    all.push_back(store.add_line({0, 0}, {0, 25}, on_pipes));
    all.push_back(store.add_line({0, 0}, {5, 0}));
    all.push_back(store.add_line({0, 0}, {1, 0}, red));

    ExtractOptions what;
    what.all_objects = true;
    what.properties = {"Layer", "Length"};
    CHECK(extract_data(store, kernel, all, what) ==
          Grid{{"Count", "Name", "Layer", "Length"}, {"3", "Line", "Pipes", "36.00"}, {"1", "Line", "0", "5.00"}});
    what.properties = {"Layer", "Color", "Length"};
    CHECK(extract_data(store, kernel, all, what) == Grid{{"Count", "Name", "Layer", "Color", "Length"},
                                                         {"2", "Line", "Pipes", "ByLayer", "35.00"},
                                                         {"1", "Line", "0", "ByLayer", "5.00"},
                                                         {"1", "Line", "Pipes", "1", "1.00"}});
    // Each on its own row.
    what.combine = false;
    what.properties = {"Length", "Position X", "Radius"};
    all.push_back(store.add_circle({3, 4}, 2));
    const Grid single = extract_data(store, kernel, all, what);
    REQUIRE(single.size() == 6);
    CHECK(single[0] == std::vector<std::string>{"Name", "Length", "Position X", "Radius"});
    CHECK(single[1] == std::vector<std::string>{"Circle", "12.57", "3.00", "2.00"});
    CHECK(single[2] == std::vector<std::string>{"Line", "10.00", "0.00", ""});

    // Blocks only: there are none.
    CHECK(extract_data(store, kernel, all, {}) == Grid{{"Count", "Name"}});
    CHECK(extract_property_named(" position  x") == "Position X");
    CHECK(extract_property_named("LAYER") == "Layer");
    CHECK(extract_property_named("weight").empty());
}
