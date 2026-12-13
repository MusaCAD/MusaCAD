// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include <algorithm>
#include <chrono>
#include <thread>
#include "musacad/core/geometry_engine.hpp"
#include <cmath>
#include <filesystem>
#include <tuple>
#include <vector>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/native_kernel_2d.hpp"
#include "musacad/core/scene_snapshot.hpp"
#include "musacad/core/table.hpp"
#include "musacad/core/text/text_codes.hpp"
using namespace musacad::core;
using namespace musacad::core::io;
using Catch::Approx;
namespace {
Document table_drawing() {
    Document doc;
    doc.layers = {Layer{"0"}, Layer{"Parts", {30, 140, 210}, Linetype::Dashed, 100}};
    TableStyle style;
    style.name = "Parts list";
    style.title_height = 4;
    style.header_height = 3;
    style.data_height = 2;
    style.lineweight = 50;
    style.line_color = {false, {210, 40, 20}};
    doc.table_styles = {TableStyle{"Standard"}, style};
    DocTable table;
    table.rows = 3;
    table.cols = 3;
    table.has_title = true;
    table.has_header = true;
    table.pos = {20, 30};
    table.rotation = 0.3;
    table.style = 1;
    table.col_widths = {40, 30, 20};
    table.row_heights = {12, 10, 14};
    table.props.layer = 1;
    table.cells = {{"Parts %%d", 3}, {"Hidden", 0}, {"Hidden", 0},
                   {"Description", 1, 1, 0}, {"Size"}, {"Qty", 1, 1, 2},
                   {"Bolt\r\nstainless", 1, 1, 0}, {"%%c8\\U+00B1.1"}, {"2", 1, 1, 2}};
    table.link = 0;
    doc.data_links = {{"Parts", "parts.csv"}};
    doc.tables.push_back(table);
    return doc;
}
using Vertex = std::tuple<long long, long long, unsigned, unsigned, unsigned, unsigned, bool>;
std::vector<Vertex> plotted_vertices(const Document& doc) {
    GeometryStore store;
    populate_store(store, doc);
    NativeKernel2D kernel;
    RenderSnapshot snapshot;
    build_render_snapshot(store, kernel, snapshot);
    std::vector<Vertex> out;
    for (const auto& batch : snapshot.line_batches) {
        for (std::size_t i = 2 * batch.first; i < 2 * (batch.first + batch.count); ++i) {
            const auto& p = snapshot.line_vertices[i];
            out.emplace_back(std::llround(p.x * 100000), std::llround(p.y * 100000),
                             batch.color.r, batch.color.g, batch.color.b, batch.lineweight, batch.is_text);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}
}
TEST_CASE("DXF exports table borders and cell text without changing the native table") {
    const Document source = table_drawing();
    const auto before = source;
    Document reopened;
    const auto result = parse_dxf(serialize_dxf(source), reopened);
    REQUIRE(result.ok);
    CHECK(source == before);
    CHECK(reopened.tables.empty());
    REQUIRE(reopened.texts.size() == 8);
    CHECK_FALSE(reopened.lines.empty());
    CHECK(text::substitute_text(reopened.texts[0].content) == "Parts °");
    CHECK(reopened.texts[4].content == "Bolt");
    CHECK(reopened.texts[5].content == "stainless");
    CHECK(text::substitute_text(reopened.texts[6].content) == "⌀8±.1");
    CHECK(plotted_vertices(reopened) == plotted_vertices(source));
    Document native;
    REQUIRE(parse_native(serialize_native(source), native).ok);
    CHECK(native.tables == source.tables);
    CHECK(native.data_links == source.data_links);
}
TEST_CASE("DXF table conversion retains layer, paper space and style overrides") {
    Document source = table_drawing();
    source.tables[0].props.set_space(1);
    source.tables[0].props.color = {20, 200, 30};
    source.tables[0].props.set_color_by_layer(false);
    source.tables[0].props.transparency = 30;
    source.table_styles[1].text_color = {false, {80, 20, 200}};
    Document reopened;
    REQUIRE(parse_dxf(serialize_dxf(source), reopened).ok);
    REQUIRE_FALSE(reopened.lines.empty());
    REQUIRE_FALSE(reopened.texts.empty());
    for (const auto& line : reopened.lines) {
        CHECK(reopened.layers[line.props.layer].name == "Parts");
        CHECK(line.props.space() == 1);
        CHECK(line.props.color == Rgb{210, 40, 20});
        CHECK_FALSE(line.props.color_by_layer());
        CHECK(line.props.lineweight == 50);
        CHECK_FALSE(line.props.lineweight_by_layer());
        CHECK(line.props.transparency == 30);
    }
    for (const auto& text : reopened.texts) {
        CHECK(reopened.layers[text.props.layer].name == "Parts");
        CHECK(text.props.space() == 1);
        CHECK(text.props.color == Rgb{80, 20, 200});
        CHECK(text.props.lineweight == 50);
        CHECK(text.rotation == Approx(0.3));
    }
}
TEST_CASE("DXF export reports when editable tables become ordinary geometry") {
    const auto path = std::filesystem::temp_directory_path() / "musacad_dxf_table_export.dxf";
    Document source = table_drawing();
    auto result = save_dxf(source, path.string());
    REQUIRE(result.ok);
    CHECK(result.message.find("1 table converted to lines and text") != std::string::npos);
    source.tables.push_back(source.tables[0]);
    result = save_dxf(source, path.string());
    REQUIRE(result.ok);
    CHECK(result.message.find("2 tables converted to lines and text") != std::string::npos);
    std::filesystem::remove(path);
}

TEST_CASE("DXF table text preserves literal percent signs and backslashes") {
    Document source = table_drawing();
    source.tables[0].cells[6].text = "%%037%%037d \\U+005CU+0041";
    Document reopened;
    REQUIRE(parse_dxf(serialize_dxf(source), reopened).ok);
    REQUIRE(reopened.texts.size() == 7);
    CHECK(text::substitute_text(reopened.texts[4].content) == "%%d \\U+0041");
    CHECK(plotted_vertices(reopened) == plotted_vertices(source));
}

TEST_CASE("Multiline table edits and EXPLODE preserve native content and plotted geometry") {
    const auto root = std::filesystem::temp_directory_path() /
        ("musacad_table_text_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code e; std::filesystem::remove_all(path, e); } } cleanup{root};
    const auto path = (root / "table.musa").string();
    Document source = table_drawing();
    source.tables[0].pos = {0, 0};
    source.tables[0].rotation = 0;
    REQUIRE(save_native(source, path).ok);
    GeometryEngine engine;
    engine.start();
    const auto pump = [&](auto condition) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            engine.consume_snapshot();
            if (condition(engine.snapshot())) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    const auto saved = [&] {
        engine.consume_snapshot();
        const auto version = engine.snapshot().document_version;
        engine.submit(SaveDocumentCommand{path, false});
        REQUIRE(pump([version](const auto& s) { return s.document_version > version; }));
        Document result;
        REQUIRE(load_native(path, result).ok);
        return result;
    };
    engine.submit(OpenDocumentCommand{path, false});
    REQUIRE(pump([](const auto& s) { return s.status.starts_with("Opened"); }));
    const std::string content = "First\r\n\r\nLast %%d";
    engine.submit(EditTextContentCommand{{10, -6}, 1, content, 1});
    REQUIRE(pump([](const auto& s) { return s.status == "Table cell edited."; }));
    const auto edited = saved();
    REQUIRE(edited.tables.size() == 1);
    CHECK(edited.tables[0].cells[0].text == content);
    engine.submit(UndoLastGroupCommand{});
    CHECK(saved().tables == source.tables);
    engine.submit(RedoLastGroupCommand{});
    CHECK(saved().tables == edited.tables);
    engine.submit(OpenDocumentCommand{path, false});
    REQUIRE(pump([](const auto& s) { return s.status.starts_with("Opened"); }));
    CHECK(saved().tables == edited.tables);
    engine.submit(SelectAllCommand{});
    REQUIRE(pump([](const auto& s) { return s.selection.size() == 1; }));
    engine.submit(ExplodeSelectionCommand{2});
    const auto exploded = saved();
    CHECK(exploded.tables.empty());
    CHECK_FALSE(exploded.texts.empty());
    CHECK(plotted_vertices(exploded) == plotted_vertices(edited));
    engine.submit(UndoLastGroupCommand{});
    CHECK(saved().tables == edited.tables);
    engine.submit(RedoLastGroupCommand{});
    CHECK(plotted_vertices(saved()) == plotted_vertices(exploded));
    engine.stop();
}
