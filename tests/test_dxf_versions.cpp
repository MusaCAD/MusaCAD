// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include <algorithm>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "musacad/core/geometry_store.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/dxf_encoding.hpp"

using namespace musacad::core;
using namespace musacad::core::io;

namespace {

Document sample() {
    Document d;
    d.layers = {Layer{"0"}, Layer{"Türen"}};
    DocText t;
    t.pos = {1.0, 2.0};
    t.height = 2.5;
    t.content = "Größe Ø20 — 門 \xF0\x9F\x94\xA9";
    t.props.layer = 1;
    d.texts.push_back(t);
    DocMText m;
    m.block.height = 2.5;
    for (int i = 0; i < 60; ++i) {
        m.content += "länge ";
    }
    d.mtexts.push_back(m);
    DocDim dim;
    dim.a = {0.0, 0.0};
    dim.b = {40.0, 0.0};
    dim.line_pt = {20.0, 10.0};
    d.dims.push_back(dim);
    dim.a = {100.0, 0.0};
    dim.b = {130.0, 0.0};
    dim.line_pt = {115.0, 10.0};
    dim.props.layer = 1;
    d.dims.push_back(dim);
    return d;
}

std::size_t count(const std::string& text, const std::string& what) {
    std::size_t n = 0;
    for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) {
        ++n;
    }
    return n;
}

} // namespace

TEST_CASE("DXF versions: each names itself and reads back the same") {
    const Document source = sample();
    const std::pair<DxfVersion, const char*> all[] = {
        {DxfVersion::R2000, "AC1015"}, {DxfVersion::R2004, "AC1018"}, {DxfVersion::R2007, "AC1021"},
        {DxfVersion::R2010, "AC1024"}, {DxfVersion::R2013, "AC1027"}, {DxfVersion::R2018, "AC1032"}};
    for (const auto& [version, name] : all) {
        INFO(name);
        const std::string out = serialize_dxf(source, version);
        REQUIRE(out.find(std::string("$ACADVER\n1\n") + name + "\n") != std::string::npos);
        const bool ascii = std::all_of(out.begin(), out.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
        REQUIRE(ascii == (version < DxfVersion::R2007)); // \U+ codes before 2007, UTF-8 from then on
        Document back;
        REQUIRE(parse_dxf(out, back).ok);
        REQUIRE(back.layers[1].name == "Türen");
        REQUIRE(back.texts.size() == 1);
        REQUIRE(back.texts[0].content == source.texts[0].content);
        REQUIRE(back.texts[0].props.layer == 1);
        REQUIRE(back.mtexts.at(0).content == source.mtexts[0].content);
        REQUIRE(back.dims.size() == 2);
        REQUIRE(back.dims[1].b == source.dims[1].b);
        REQUIRE(back.block_defs.empty()); // the dimensions' drawn blocks are not blocks to insert
    }
}

TEST_CASE("DXF versions: names as they are typed") {
    REQUIRE(dxf_version_named("R12") == DxfVersion::R12);
    REQUIRE(dxf_version_named("12") == DxfVersion::R12);
    REQUIRE(dxf_version_named("r2010") == DxfVersion::R2010);
    REQUIRE(dxf_version_named("2018") == DxfVersion::R2018);
    REQUIRE_FALSE(dxf_version_named("2011"));
    REQUIRE_FALSE(dxf_version_named("R"));
    REQUIRE_FALSE(dxf_version_named(""));
    for (const DxfVersion v : kDxfVersions) {
        REQUIRE(dxf_version_named(dxf_version_name(v)) == v);
    }
}

TEST_CASE("DXF: a dimension's block holds it as drawn") {
    Document d = sample();
    DocBlockDef taken;
    taken.name = "*D1"; // one of a drawing read before
    d.block_defs.push_back(taken);
    const std::string out = serialize_dxf(d);
    REQUIRE(count(out, "\n0\nBLOCK_RECORD\n5\n") == 5); // two spaces, *D1 and the two dimensions'
    const std::size_t at = out.find("AcDbBlockBegin\n2\n*D2\n");
    REQUIRE(at != std::string::npos);
    REQUIRE(out.find("AcDbBlockBegin\n2\n*D3\n") != std::string::npos);
    const std::string body = out.substr(at, out.find("\n0\nENDBLK", at) - at);
    REQUIRE(count(body, "\n0\nLINE\n") >= 3);
    REQUIRE(count(body, "\n0\nSOLID\n") == 2);
    REQUIRE(count(body, "\n0\nTEXT\n") == 1);
    REQUIRE(count(body, "\n62\n0\n") == count(body, "\n100\nAcDbEntity\n")); // all in the dimension's colour
    REQUIRE(body.find("\n1\n40") != std::string::npos);
    REQUIRE(out.find("AcDbDimension\n2\n*D2\n") != std::string::npos);
    REQUIRE(out.find("AcDbDimension\n2\n*D3\n") != std::string::npos);
}

TEST_CASE("DXF: long multiline text goes out in lines of 250 characters, no code cut") {
    const std::string out = serialize_dxf(sample());
    const std::size_t at = out.find("\n0\nMTEXT\n");
    const std::string body = out.substr(at, out.find("\n0\nDIMENSION\n", at) - at);
    REQUIRE(count(body, "\n3\n") >= 2);
    for (std::size_t i = body.find("\n3\n"); i != std::string::npos; i = body.find("\n3\n", i + 3)) {
        const std::string line = body.substr(i + 3, body.find('\n', i + 3) - i - 3);
        REQUIRE(line.size() <= 250);
        const std::size_t last = line.rfind("\\U+");
        REQUIRE((last == std::string::npos || last + 7 <= line.size()));
    }
}

TEST_CASE("DXF: text in the file's code page") {
    const auto file = [](const std::string& page, const std::string& text) {
        return "0\nSECTION\n2\nHEADER\n9\n$ACADVER\n1\nAC1015\n9\n$DWGCODEPAGE\n3\n" + page +
               "\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n0\nTEXT\n8\n0\n10\n0\n20\n0\n40\n2.5\n1\n" + text +
               "\n0\nENDSEC\n0\nEOF\n";
    };
    const auto read = [&](const std::string& page, const std::string& text) {
        Document d;
        REQUIRE(parse_dxf(file(page, text), d).ok);
        return d.texts.at(0).content;
    };
    REQUIRE(read("ANSI_1252", "Gr\xF6\xDF" "e \xD8" "20") == "Größe Ø20");
    REQUIRE(read("ANSI_1251", "\xC4\xE5\xF2\xE0\xEB\xFC") == "Деталь");
    REQUIRE(read("ANSI_1250", "\xA3\xF3" "d\x9F") == "Łódź");
    REQUIRE(read("ANSI_1252", "Größe") == "Größe"); // UTF-8 stays, whatever the header says
    REQUIRE(read("ANSI_1252", "\\U+00D820 \\U+D83D\\U+DD29") == "Ø20 \xF0\x9F\x94\xA9");
    REQUIRE(read("ANSI_1252", "\\U+0041 \\U+00G1 \\U+D83D") == "\\U+0041 \\U+00G1 \\U+D83D"); // left alone
}

TEST_CASE("DXF: ² and ± in a text and in an attribute survive every version") {
    // Before 2007 a DXF file is ASCII and has \U+00B2 for ²; from 2007 it is UTF-8. A reader gets ² back both ways.
    GeometryStore store;
    const std::string text = "10 m\xC2\xB2 \xC2\xB1" "5";
    store.add_text({0, 0}, 2.5, 0.0, 0, text);
    BlockDef def;
    def.name = "TAG";
    BlockAttDef attribute;
    attribute.tag = "VALUE";
    attribute.text.height = 2.5;
    def.content.attdefs.push_back(attribute);
    const EntityHandle tag = store.add_insert(store.add_block(def), {0, 0}, 1.0, 1.0, 0.0);
    REQUIRE(store.set_insert_attribs(tag, {"\xC2\xB1" "0.000 m\xC2\xB2"}));
    const Document d = document_from_store(store);
    for (const DxfVersion version : {DxfVersion::R2000, DxfVersion::R2004, DxfVersion::R2007, DxfVersion::R2018}) {
        const std::string out = serialize_dxf(d, version);
        const bool ascii = version < DxfVersion::R2007;
        REQUIRE((out.find("\\U+00B2") != std::string::npos) == ascii);
        REQUIRE((out.find("\xC2\xB2") != std::string::npos) == !ascii);
        Document back;
        REQUIRE(parse_dxf(out, back).ok);
        REQUIRE(back.texts.at(0).content == text);
        REQUIRE(back.inserts.at(0).attribs.at(0).value == "\xC2\xB1" "0.000 m\xC2\xB2");
    }
}
