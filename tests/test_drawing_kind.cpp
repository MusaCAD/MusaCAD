// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Opening a drawing whatever it is: .musa, .dxf or .dwg, by its name or by its contents.

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/io/drawing_kind.hpp"
#include "musacad/core/render_snapshot.hpp"

using namespace musacad::core;
using io::drawing_kind;
using io::DrawingKind;
namespace fs = std::filesystem;

namespace {
struct Folder {
    // A folder of its own: CTest runs the cases of this file side by side.
    fs::path path = fs::temp_directory_path() /
                    ("musacad_drawing_kind_" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Folder() {
        fs::remove_all(path);
        fs::create_directories(path / "job");
    }
    ~Folder() { fs::remove_all(path); }
    std::string put(const std::string& name, const std::string& text) const {
        std::ofstream(path / name, std::ios::binary) << text;
        return (path / name).string();
    }
};

const std::string kDxf = "0\nSECTION\n2\nENTITIES\n0\nLINE\n8\n0\n10\n0\n20\n0\n11\n5\n21\n5\n0\nENDSEC\n0\nEOF\n";
} // namespace

TEST_CASE("The kind of a drawing file: its extension first, then how it starts") {
    CHECK(drawing_kind("plan.musa") == DrawingKind::Musa);
    CHECK(drawing_kind("PLAN.DXF") == DrawingKind::Dxf);
    CHECK(drawing_kind("Plan.Dwg") == DrawingKind::Dwg);
    CHECK(drawing_kind("no/such/file") == DrawingKind::Musa);
    CHECK(drawing_kind("") == DrawingKind::Musa);

    const Folder f;
    CHECK(drawing_kind(f.put("a", "AC1032\0\0\0")) == DrawingKind::Dwg);
    CHECK(drawing_kind(f.put("b", kDxf)) == DrawingKind::Dxf);
    CHECK(drawing_kind(f.put("c", "  0\r\nSECTION\r\n")) == DrawingKind::Dxf);
    CHECK(drawing_kind(f.put("d", "999\nmade by a script\n0\nSECTION\n")) == DrawingKind::Dxf);
    CHECK(drawing_kind(f.put("e", "AutoCAD Binary DXF\r\n")) == DrawingKind::Dxf);
    CHECK(drawing_kind(f.put("f", "MUSACAD 52\n")) == DrawingKind::Musa);
    CHECK(drawing_kind(f.put("g", "05 apples\n")) == DrawingKind::Musa);
    CHECK(drawing_kind(f.put("h", "")) == DrawingKind::Musa);
}

TEST_CASE("A DXF opens unsaved and named, with its folder for images and for Save As") {
    const Folder f;
    const std::string dxf = f.put("plan.dxf", kDxf);
    GeometryEngine engine;
    engine.start();
    const auto opened = [&](std::size_t count) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            engine.consume_snapshot();
            if (engine.snapshot().documents.size() == count) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    OpenDocumentCommand open;
    open.path = dxf;
    open.dxf = true;
    open.new_tab = true;
    engine.submit(open);
    REQUIRE(opened(2));
    CHECK(engine.snapshot().documents.back().path.empty());
    CHECK(engine.snapshot().documents.back().folder == f.path.string());
    CHECK(engine.snapshot().image_dir == f.path.string());

    // Converted from a DWG in another folder: that is the folder that counts.
    open.original = (f.path / "job" / "site.dwg").string();
    open.name = "site.dwg";
    engine.submit(open);
    REQUIRE(opened(3));
    CHECK(engine.snapshot().documents.back().name == "site.dwg");
    CHECK(engine.snapshot().documents.back().folder == (f.path / "job").string());
    engine.stop();
}
