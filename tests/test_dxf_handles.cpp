// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// Object handles in DXF files: written as group 5 and read back, and the numbers the file's own
// tables take never clash with them.

#include <algorithm>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "musacad/core/geometry_store.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"

using namespace musacad::core;

namespace {
std::vector<std::uint64_t> line_handles(const io::Document& doc) {
    std::vector<std::uint64_t> out;
    for (const io::DocLine& l : doc.lines) {
        out.push_back(l.props.handle);
    }
    return out;
}

/// Every object's handle in the document, model space and blocks.
std::vector<std::uint64_t> all_handles(const io::Document& doc) {
    std::vector<std::uint64_t> out;
    io::for_each_entity_props(doc, [&](const char*, std::size_t, const ObjectProps& p) { out.push_back(p.handle); });
    for (const io::DocBlockDef& b : doc.block_defs) {
        io::for_each_entity_props(b, [&](const char*, std::size_t, const ObjectProps& p) { out.push_back(p.handle); });
    }
    return out;
}

bool all_distinct_and_set(const std::vector<std::uint64_t>& v) {
    const std::set<std::uint64_t> seen(v.begin(), v.end());
    return seen.size() == v.size() && !seen.contains(0);
}

std::string hex(std::uint64_t h) {
    std::ostringstream o;
    o << std::uppercase << std::hex << h;
    return o.str();
}
} // namespace

TEST_CASE("DXF writes an object's handle as group 5 and reads it back") {
    GeometryStore store;
    store.add_line({0, 0}, {1, 0});
    store.add_circle({0, 0}, 2.0);
    store.add_line({0, 5}, {1, 5});
    io::Document doc = io::document_from_store(store);
    REQUIRE(all_distinct_and_set(all_handles(doc)));

    for (const io::DxfVersion version : {io::DxfVersion::R2000, io::DxfVersion::R2018}) {
        const std::string text = io::serialize_dxf(doc, version);
        // Group 5 values in the file: each once.
        std::vector<std::string> fives;
        {
            std::istringstream in(text);
            std::string code;
            std::string value;
            while (std::getline(in, code) && std::getline(in, value)) {
                if (code == "  5" || code == "5") {
                    fives.push_back(value);
                }
            }
        }
        CHECK(std::set<std::string>(fives.begin(), fives.end()).size() == fives.size());
        for (const io::DocLine& l : doc.lines) {
            CHECK(std::count(fives.begin(), fives.end(), hex(l.props.handle)) == 1);
        }
        CHECK(std::count(fives.begin(), fives.end(), hex(doc.circles[0].props.handle)) == 1);

        io::Document back;
        REQUIRE(io::parse_dxf(text, back).ok);
        REQUIRE(back.lines.size() == 2);
        REQUIRE(back.circles.size() == 1);
        CHECK(back.lines[0].props.handle == doc.lines[0].props.handle);
        CHECK(back.lines[1].props.handle == doc.lines[1].props.handle);
        CHECK(back.circles[0].props.handle == doc.circles[0].props.handle);
        CHECK(back.handle_seed >= store.handle_seed());
    }
}

TEST_CASE("DXF: no object keeps a number the file's own dictionaries use") {
    for (std::uint64_t wanted = 0x0F; wanted <= 0x20; ++wanted) {
        io::Document doc;
        ObjectProps p;
        p.handle = wanted;
        doc.lines.push_back(io::DocLine{{0, 0}, {1, 0}, p});
        doc.constraints.bars = false; // the drawing's constraints get an object of their own
        const std::string text = io::serialize_dxf(doc, io::DxfVersion::R2000);
        std::set<std::string> seen;
        std::istringstream in(text);
        std::string code;
        std::string value;
        while (std::getline(in, code) && std::getline(in, value)) {
            if (code == "  5" || code == "5") {
                INFO("handle " << value << ", the line asked for " << hex(wanted));
                CHECK(seen.insert(value).second);
            }
        }
        CHECK(text.find("MUSACAD_CONSTRAINTS") != std::string::npos);
    }
}

TEST_CASE("DXF: handles that are not ours are kept, and the ones that clash are made new") {
    io::Document doc;
    ObjectProps a;
    a.handle = 0x1F4A2;
    ObjectProps b;
    b.handle = 0x1F4A2; // the same twice
    ObjectProps c;
    c.handle = 0x11; // one of the dictionaries' numbers
    ObjectProps d; // none
    doc.lines.push_back(io::DocLine{{0, 0}, {1, 0}, a});
    doc.lines.push_back(io::DocLine{{0, 1}, {1, 1}, b});
    doc.lines.push_back(io::DocLine{{0, 2}, {1, 2}, c});
    doc.lines.push_back(io::DocLine{{0, 3}, {1, 3}, d});
    const std::string text = io::serialize_dxf(doc, io::DxfVersion::R2000);
    io::Document back;
    REQUIRE(io::parse_dxf(text, back).ok);
    REQUIRE(back.lines.size() == 4);
    std::vector<std::uint64_t> got = line_handles(back);
    CHECK(got[0] == 0x1F4A2);
    CHECK(all_distinct_and_set(got));
    CHECK(back.handle_seed > *std::max_element(got.begin(), got.end()));
    // Reading into a drawing: every object has one, and none is used twice.
    GeometryStore store;
    io::populate_store(store, back);
    CHECK(store.find_handle(0x1F4A2).kind == EntityKind::Line);
}

