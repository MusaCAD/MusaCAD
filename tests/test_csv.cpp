// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/csv.hpp"
#include "musacad/core/io/native_format.hpp"

using namespace musacad::core;

namespace {
struct Files {
    std::filesystem::path root = std::filesystem::temp_directory_path() /
        ("musacad_csv_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Files() { std::filesystem::create_directory(root); }
    ~Files() { std::error_code error; std::filesystem::remove_all(root, error); }
    std::string path(const char* name) const { return (root / name).string(); }
    void write(const char* name, const std::string& text) const {
        std::ofstream file(path(name), std::ios::binary);
        file << text;
        file.close();
        REQUIRE(file.good());
    }
};
template<class Predicate>
bool wait_for(GeometryEngine& engine, Predicate condition) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        engine.consume_snapshot();
        if (condition(engine.snapshot())) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}
io::Document saved(GeometryEngine& engine, const Files& files) {
    engine.consume_snapshot();
    const auto version = engine.snapshot().document_version;
    engine.submit(SaveDocumentCommand{files.path("drawing.musa"), false});
    REQUIRE(wait_for(engine, [version](const auto& snapshot) { return snapshot.document_version > version; }));
    io::Document drawing;
    REQUIRE(io::load_native(files.path("drawing.musa"), drawing).ok);
    return drawing;
}
}

TEST_CASE("CSV keeps empty rows, quoted cells and spreadsheet line endings") {
    const std::vector<std::pair<std::string, io::CsvRows>> examples{
        {"", {}}, {"\n", {{""}}}, {"\r\n\r\n", {{""}, {""}}},
        {"a\n\nb\n", {{"a"}, {""}, {"b"}}},
        {",,\r\n", {{"", "", ""}}}, {"a,b,", {{"a", "b", ""}}},
        {"a\rb\nc\r\n", {{"a"}, {"b"}, {"c"}}},
        {"\"a,b\",\"he said \"\"hi\"\"\",\"line1\r\nline2\"\r\n", {{"a,b", "he said \"hi\"", "line1\r\nline2"}}},
        {"\xef\xbb\xbf" "Name,Count\nBolt,2\n", {{"Name", "Count"}, {"Bolt", "2"}}},
        {"\"\xef\xbb\xbf" "Name\",Count", {{"\xef\xbb\xbf" "Name", "Count"}}},
        {"\"\",  spaced  ,\"\"", {{"", "  spaced  ", ""}}}
    };
    for (const auto& [input, expected] : examples) {
        CAPTURE(input);
        io::CsvRows actual{{"old"}};
        REQUIRE(io::parse_csv(input, actual).ok);
        CHECK(actual == expected);
    }
}

TEST_CASE("Malformed CSV leaves existing cells unchanged") {
    for (const std::string input : {"abc\"def", "\"unterminated", "\"done\"x,next", "\"done\" \"also\"", "a,\"incomplete"}) {
        CAPTURE(input);
        io::CsvRows actual{{"keep", "these"}, {"cells"}};
        const auto before = actual;
        const auto result = io::parse_csv(input, actual);
        CHECK_FALSE(result.ok);
        CHECK_FALSE(result.message.empty());
        CHECK(actual == before);
    }
}

TEST_CASE("CSV files round trip quotes, carriage returns, empty rows and UTF-8") {
    Files files;
    const io::CsvRows original{{"\xef\xbb\xbf" "literal", "Name", ""}, {""},
                              {"front\rback", "a,\"b\"\nΩ", "  keep spaces  "}};
    REQUIRE(io::save_csv(files.path("data.csv"), original).ok);
    io::CsvRows reopened;
    REQUIRE(io::load_csv(files.path("data.csv"), reopened).ok);
    CHECK(reopened == original);
    std::ifstream file(files.path("data.csv"), std::ios::binary);
    const std::string raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    CHECK(raw == "\"\xef\xbb\xbf" "literal\",Name,\r\n\r\n\"front\rback\",\"a,\"\"b\"\"\nΩ\",  keep spaces  \r\n");
    CHECK_FALSE(io::load_csv(files.path("missing.csv"), reopened).ok);
    CHECK(reopened == original);
    CHECK_FALSE(io::save_csv(files.root.string(), original).ok);
#ifdef __linux__
    if (std::filesystem::is_character_file("/dev/full")) {
        CHECK_FALSE(io::save_csv("/dev/full", {{"small buffered output"}}).ok);
    }
#endif
}

TEST_CASE("CSV data links keep row positions and reject incomplete updates without changing undo") {
    Files files;
    files.write("parts.csv", "\xef\xbb\xbf" "Name,Count\r\n\r\nBolt,2\r\n");
    GeometryEngine engine;
    engine.start();
    engine.submit(SetDataLinkCommand{"Parts", files.path("parts.csv"), false});
    engine.submit(InsertLinkedTableCommand{"Parts", {0, 0}, 1});
    const auto original = saved(engine, files);
    REQUIRE(original.tables.size() == 1);
    REQUIRE(original.tables[0].rows == 3);
    REQUIRE(original.tables[0].cols == 2);
    CHECK(original.tables[0].cells[0].text == "Name");
    CHECK(original.tables[0].cells[2].text.empty());
    CHECK(original.tables[0].cells[3].text.empty());
    CHECK(original.tables[0].cells[4].text == "Bolt");

    files.write("parts.csv", "Name,Count\r\n\r\n\"Longer\r\nbolt\",3\r\n");
    DataLinkUpdateCommand update;
    update.group = 2;
    engine.submit(update);
    REQUIRE(wait_for(engine, [](const auto& snapshot) { return snapshot.status == "1 table updated."; }));
    const auto updated = saved(engine, files);
    CHECK(updated.tables[0].cells[4].text == "Longer\r\nbolt");
    CHECK(updated.tables[0].col_widths == original.tables[0].col_widths);
    CHECK(updated.tables[0].row_heights == original.tables[0].row_heights);

    files.write("parts.csv", "Name,Count\n\"unfinished,7\n");
    update.group = 3;
    engine.submit(update);
    REQUIRE(wait_for(engine, [](const auto& snapshot) { return snapshot.status == "0 tables updated; 1 file could not be read."; }));
    CHECK(saved(engine, files).tables == updated.tables);
    engine.submit(InsertLinkedTableCommand{"Parts", {100, 0}, 4});
    REQUIRE(wait_for(engine, [](const auto& snapshot) { return snapshot.status.find("cannot read") != std::string::npos; }));
    CHECK(saved(engine, files).tables == updated.tables);
    engine.submit(UndoLastGroupCommand{});
    CHECK(saved(engine, files).tables == original.tables);
    engine.submit(RedoLastGroupCommand{});
    CHECK(saved(engine, files).tables == updated.tables);

    update.write = true;
    engine.submit(update);
    REQUIRE(wait_for(engine, [](const auto& snapshot) { return snapshot.status == "1 data link written."; }));
    io::CsvRows written;
    REQUIRE(io::load_csv(files.path("parts.csv"), written).ok);
    CHECK(written == io::CsvRows{{"Name", "Count"}, {"", ""}, {"Longer\r\nbolt", "3"}});
    const auto vertices = engine.snapshot().line_vertices;
    engine.submit(OpenDocumentCommand{files.path("drawing.musa"), false});
    REQUIRE(wait_for(engine, [](const auto& snapshot) { return snapshot.status.starts_with("Opened"); }));
    CHECK(saved(engine, files).tables == updated.tables);
    CHECK(engine.snapshot().line_vertices == vertices);
    engine.stop();
}

TEST_CASE("DATAEXTRACTION quotes attribute line breaks without adding CSV rows") {
    Files files;
    GeometryEngine engine;
    engine.start();
    AddAttDefCommand attribute;
    attribute.text.height = 2.5;
    attribute.text.content = "NOTE";
    attribute.def = "Default";
    attribute.group = 1;
    engine.submit(attribute);
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_for(engine, [](const auto& snapshot) { return snapshot.selection.size() == 1; }));
    engine.submit(DefineBlockCommand{"PART", {0, 0}, 2});
    REQUIRE(wait_for(engine, [](const auto& snapshot) { return snapshot.block_names.size() == 1; }));
    engine.submit(SelectAllCommand{});
    engine.submit(EraseSelectionCommand{3});
    InsertBlockCommand insert;
    insert.name = "PART";
    insert.attribs = {"front\rback,\"Ω\"\r"};
    insert.group = 4;
    engine.submit(insert);
    engine.submit(DataExtractCommand{true, files.path("parts.csv"), Vec2{0, -50}, 5});
    REQUIRE(wait_for(engine, [](const auto& snapshot) { return snapshot.status.starts_with("1 row extracted"); }));
    io::CsvRows rows;
    REQUIRE(io::load_csv(files.path("parts.csv"), rows).ok);
    CHECK(rows == io::CsvRows{{"Count", "Name", "NOTE"}, {"1", "PART", insert.attribs[0]}});
    const auto drawing = saved(engine, files);
    REQUIRE(drawing.tables.size() == 1);
    CHECK(drawing.tables[0].cells[5].text == insert.attribs[0]);
    engine.submit(TableExportCommand{{1, -51}, 1, files.path("table.csv")});
    REQUIRE(wait_for(engine, [](const auto& snapshot) { return snapshot.status.starts_with("Table exported"); }));
    io::CsvRows table;
    REQUIRE(io::load_csv(files.path("table.csv"), table).ok);
    CHECK(table == rows);
    engine.stop();
}
