// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include "test_temp.hpp"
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
    std::filesystem::path root = test_temp::dir() /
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
bool wait_for(GeometryEngine& engine, Predicate condition, std::chrono::seconds timeout = std::chrono::seconds(5)) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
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
    saved(engine, files);
    CHECK_FALSE(engine.snapshot().dirty);
    engine.submit(DataExtractCommand{true, files.path("parts.csv"), Vec2{0, -50}, 5});
    REQUIRE(wait_for(engine, [](const auto& snapshot) { return snapshot.status.starts_with("1 row extracted"); }));
    io::CsvRows rows;
    REQUIRE(io::load_csv(files.path("parts.csv"), rows).ok);
    CHECK(rows == io::CsvRows{{"Count", "Name", "NOTE"}, {"1", "PART", insert.attribs[0]}});
    CHECK(engine.snapshot().dirty);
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

TEST_CASE("Oversized data links keep existing tables and can use a smaller range") {
    Files files;
    files.write("parts.csv", "Name,Count\nBolt,2\n");
    GeometryEngine engine;
    engine.start();
    engine.submit(SetDataLinkCommand{"Parts", files.path("parts.csv"), false});
    engine.submit(InsertLinkedTableCommand{"Parts", {0, 0}, 1});
    const auto original = saved(engine, files);
    REQUIRE(original.tables.size() == 1);
    files.write("parts.csv", "Name,Count\nBolt,3\n");
    DataLinkUpdateCommand update;
    update.group = 2;
    engine.submit(update);
    REQUIRE(wait_for(engine, [](const auto& snapshot) { return snapshot.status == "1 table updated."; }));
    CHECK(engine.snapshot().dirty);
    const auto changed = saved(engine, files);

    std::string tall;
    for (std::size_t i = 0; i < 65536; ++i) tall += "Part," + std::to_string(i) + "\n";
    for (const auto& oversized : {tall, std::string(65535, ',') + "\n"}) {
        files.write("parts.csv", oversized);
        update.group = 3;
        engine.submit(update);
        REQUIRE(wait_for(engine, [](const auto& snapshot) {
            return snapshot.status == "0 tables updated; 1 table exceeds 65,535 rows or columns. Choose a smaller linked range.";
        }));
        CHECK_FALSE(engine.snapshot().dirty);
        CHECK(saved(engine, files).tables == changed.tables);
        engine.submit(InsertLinkedTableCommand{"Parts", {100, 0}, 4});
        REQUIRE(wait_for(engine, [](const auto& snapshot) {
            return snapshot.status == "Data link \"Parts\": the table exceeds 65,535 rows or columns. Choose a smaller linked range.";
        }));
        CHECK_FALSE(engine.snapshot().dirty);
        CHECK(saved(engine, files).tables == changed.tables);
    }
    engine.submit(UndoLastGroupCommand{});
    CHECK(saved(engine, files).tables == original.tables);
    engine.submit(RedoLastGroupCommand{});
    CHECK(saved(engine, files).tables == changed.tables);

    files.write("parts.csv", tall);
    engine.submit(SetDataLinkCommand{"Parts", files.path("parts.csv"), false, {}, "A65534:B65536"});
    update.group = 5;
    engine.submit(update);
    REQUIRE(wait_for(engine, [](const auto& snapshot) { return snapshot.status == "1 table updated."; }));
    const auto cropped = saved(engine, files);
    REQUIRE(cropped.tables.size() == 1);
    CHECK(cropped.tables[0].rows == 3);
    CHECK(cropped.tables[0].cols == 2);
    CHECK(cropped.tables[0].cells.back().text == "65535");
    engine.submit(OpenDocumentCommand{files.path("drawing.musa"), false});
    REQUIRE(wait_for(engine, [](const auto& snapshot) { return snapshot.status.starts_with("Opened"); }));
    CHECK(saved(engine, files).tables == cropped.tables);
    engine.stop();
}

TEST_CASE("A data link can retain the final row at the table size limit") {
    Files files;
    files.write("limit.csv", std::string(65534, '\n') + "Last\n");
    GeometryEngine engine;
    engine.start();
    engine.submit(SetDataLinkCommand{"Limit", files.path("limit.csv"), false});
    engine.submit(InsertLinkedTableCommand{"Limit", {0, 0}, 1});
    REQUIRE(wait_for(engine, [](const auto& snapshot) {
        return snapshot.status == "Table from data link \"Limit\": 65535 rows, 1 columns.";
    }, std::chrono::seconds(30)));
    const auto drawing = saved(engine, files);
    REQUIRE(drawing.tables.size() == 1);
    CHECK(drawing.tables[0].rows == 65535);
    CHECK(drawing.tables[0].cells.size() == 65535);
    CHECK(drawing.tables[0].cells.back().text == "Last");
    engine.stop();
}

TEST_CASE("Oversized extraction results keep all CSV data without creating a wrapped table") {
    for (const bool wide : {false, true}) {
        CAPTURE(wide);
        Files files;
        io::Document source;
        io::DocBlockDef block;
        block.name = "PART";
        const std::size_t attributes = wide ? 65534 : 1;
        block.attdefs.reserve(attributes);
        for (std::size_t i = 0; i < attributes; ++i) {
            io::DocAttDef attribute;
            attribute.text.content = "TAG" + std::to_string(i);
            attribute.flags = 1; // Invisible attributes are still part of data extraction.
            block.attdefs.push_back(std::move(attribute));
        }
        source.block_defs.push_back(std::move(block));
        const std::size_t references = wide ? 1 : 65536;
        source.inserts.reserve(references);
        for (std::size_t i = 0; i < references; ++i) {
            io::DocInsert insert;
            insert.block_name = "PART";
            insert.pos = {static_cast<double>(i) * 10, 0};
            if (!wide) insert.attribs.push_back({"TAG0", std::to_string(i % 65535)});
            source.inserts.push_back(std::move(insert));
        }
        REQUIRE(io::save_native(source, files.path("source.musa")).ok);
        GeometryEngine engine;
        engine.start();
        engine.submit(OpenDocumentCommand{files.path("source.musa"), false});
        REQUIRE(wait_for(engine, [](const auto& snapshot) { return snapshot.status.starts_with("Opened"); }, std::chrono::seconds(30)));
        CHECK_FALSE(engine.snapshot().dirty);
        engine.submit(DataExtractCommand{true, files.path("all.csv"), Vec2{0, 0}, 1});
        REQUIRE(wait_for(engine, [](const auto& snapshot) {
            return snapshot.status.find("no table created because the result exceeds 65,535 rows or columns") != std::string::npos;
        }, std::chrono::seconds(30)));
        CHECK_FALSE(engine.snapshot().dirty);
        io::CsvRows rows;
        REQUIRE(io::load_csv(files.path("all.csv"), rows).ok);
        REQUIRE(rows.size() == (wide ? 2 : 65536));
        CHECK(rows[0].size() == (wide ? 65536 : 3));
        CHECK(rows.back().size() == rows[0].size());
        if (wide) {
            CHECK(rows.front().back() == "TAG65533");
            CHECK(rows[1][0] == "1");
        } else {
            CHECK(rows[1] == std::vector<std::string>{"2", "PART", "0"});
            CHECK(rows.back() == std::vector<std::string>{"1", "PART", "65534"});
        }
        engine.submit(SelectAllCommand{});
        REQUIRE(wait_for(engine, [references](const auto& snapshot) { return snapshot.selection.size() == references; }, std::chrono::seconds(30)));
        engine.submit(DataExtractCommand{true, files.path("file.csv"), {}, 2});
        REQUIRE(wait_for(engine, [](const auto& snapshot) {
            return snapshot.status.ends_with("file.csv.");
        }, std::chrono::seconds(30)));
        io::CsvRows file_only;
        REQUIRE(io::load_csv(files.path("file.csv"), file_only).ok);
        CHECK(file_only == rows);
        CHECK_FALSE(engine.snapshot().dirty);
        engine.submit(DataExtractCommand{true, {}, Vec2{0, 0}, 3});
        REQUIRE(wait_for(engine, [](const auto& snapshot) {
            return snapshot.status.ends_with("Choose File output or extract fewer objects.");
        }, std::chrono::seconds(30)));
        CHECK_FALSE(engine.snapshot().dirty);
        CHECK(engine.snapshot().selection.size() == references);
        engine.stop();
    }
}
