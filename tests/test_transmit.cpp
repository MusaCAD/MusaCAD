// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// ETRANSMIT (#177): a drawing, its nested reference, an image and a data link come out of the
// package open and complete, wherever it is put; the originals are not touched.

#include "test_temp.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/io/transmit.hpp"
#include "musacad/core/io/xlsx.hpp"

using namespace musacad::core;
using namespace musacad::core::io;
namespace fs = std::filesystem;

namespace {

void put(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << bytes;
}
std::string get(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
DocBlockDef reference(const std::string& name, const std::string& path) {
    DocBlockDef b;
    b.name = name;
    b.xref_path = path;
    b.lines.push_back(DocLine{{0, 0}, {1, 1}});
    return b;
}
DocInsert placed(const std::string& name) {
    DocInsert in;
    in.block_name = name;
    return in;
}

/// project/plan.musa uses walls/base.musa (which uses ../shared/grid.dxf), pics/site.png and,
/// by its full path, data/doors.csv.
struct Project {
    fs::path root;
    fs::path plan;
    Project() {
        // A folder of its own: CTest runs the cases of this file side by side.
        static int made = 0;
        root = test_temp::dir() /
               ("musacad_transmit_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                "_" + std::to_string(++made));
        std::error_code ec;
        fs::remove_all(root, ec);
        const fs::path dir = root / "project";
        plan = dir / "plan.musa";
        put(dir / "pics" / "site.png", "\x89PNG picture");
        put(dir / "data" / "doors.csv", "Door,Width\nD1,900\n");
        fs::create_directories(root / "shared");
        fs::create_directories(dir / "walls");
        Document grid;
        grid.lines.push_back(DocLine{{0, 0}, {9, 0}});
        REQUIRE(save_dxf(grid, (root / "shared" / "grid.dxf").string()).ok);
        Document base;
        base.circles.push_back(DocCircle{{5, 5}, 2});
        base.block_defs.push_back(reference("grid", "../../shared/grid.dxf"));
        base.inserts.push_back(placed("grid"));
        REQUIRE(save_native(base, (dir / "walls" / "base.musa").string()).ok);
        Document d;
        d.lines.push_back(DocLine{{0, 0}, {10, 0}});
        d.block_defs.push_back(reference("base", "walls/base.musa"));
        d.block_defs.push_back(DocBlockDef{});
        d.block_defs.back().name = "base|grid";
        d.block_defs.back().lines.push_back(DocLine{{0, 0}, {9, 0}});
        d.block_defs[0].inserts.push_back(placed("base|grid"));
        d.inserts.push_back(placed("base"));
        DocImageDef pic;
        pic.source = "pics/site.png";
        pic.pixel_w = pic.pixel_h = 4;
        d.image_defs.push_back(pic);
        d.images.push_back({});
        d.data_links.push_back(DataLink{"Doors", (dir / "data" / "doors.csv").string()});
        TextStyle notes;
        notes.name = "Notes";
        notes.font = "DejaVu Sans";
        d.text_styles = {TextStyle{}, notes};
        REQUIRE(save_native(d, plan.string()).ok);
    }
    ~Project() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

const TransmitFile* named(const TransmitPackage& p, const std::string& name) {
    const auto it = std::find_if(p.files.begin(), p.files.end(), [&](const TransmitFile& f) { return f.name == name; });
    return it != p.files.end() ? &*it : nullptr;
}

} // namespace

TEST_CASE("ETRANSMIT lists every file, those of the references too") {
    const Project project;
    TransmitPackage p;
    REQUIRE(transmit_files(project.plan.string(), {}, p).ok);
    REQUIRE(p.files.size() == 5);
    REQUIRE(p.files[0].name == "plan.musa");
    REQUIRE(named(p, "base.musa") != nullptr);
    REQUIRE(named(p, "site.png")->kind == TransmitFile::Kind::Image);
    REQUIRE(named(p, "doors.csv")->kind == TransmitFile::Kind::Data);
    REQUIRE(named(p, "grid.dxf")->used_by == "base.musa");
    REQUIRE(p.missing() == 0);
    REQUIRE(p.fonts == std::vector<std::string>{"DejaVu Sans"});
}

TEST_CASE("ETRANSMIT: the package opens where it is put, and the originals stay") {
    const Project project;
    const std::string before = get(project.plan);
    const fs::path out = project.root / "sent" / "plan";
    const IoResult r = transmit(project.plan.string(), out.string(), {});
    INFO(r.message);
    REQUIRE(r.ok);
    REQUIRE(get(project.plan) == before);
    fs::rename(project.root / "project", project.root / "gone"); // another computer
    fs::rename(project.root / "shared", project.root / "gone2");
    Document d;
    REQUIRE(load_native((out / "plan.musa").string(), d).ok);
    REQUIRE(d.block_defs[0].xref_path == "base.musa");
    REQUIRE(d.image_defs[0].source == "site.png");
    REQUIRE(d.data_links[0].path == "doors.csv");
    REQUIRE(get(out / "site.png") == "\x89PNG picture");
    Document base;
    REQUIRE(load_native((out / "base.musa").string(), base).ok);
    REQUIRE(base.block_defs[0].xref_path == "grid.dxf");
    Document grid;
    REQUIRE(load_dxf((out / "grid.dxf").string(), grid).ok);
    REQUIRE(grid.lines.size() == 1);
    // The package is complete: packing it again misses nothing.
    TransmitPackage again;
    REQUIRE(transmit_files((out / "plan.musa").string(), {}, again).ok);
    REQUIRE(again.files.size() == 5);
    REQUIRE(again.missing() == 0);
    REQUIRE(get(out / "plan-files.txt").find("DejaVu Sans") != std::string::npos);
    // Not into a folder that has those files, and never over the drawing itself.
    REQUIRE_FALSE(transmit((out / "plan.musa").string(), out.string(), {}).ok);
    TransmitOptions over;
    over.overwrite = true;
    REQUIRE_FALSE(transmit((out / "plan.musa").string(), out.string(), over).ok);
}

TEST_CASE("ETRANSMIT as a ZIP file, the references bound, with a DXF copy") {
    const Project project;
    const fs::path zip = project.root / "plan.zip";
    TransmitOptions o;
    o.bind = true;
    o.dxf = true;
    o.dxf_version = DxfVersion::R12;
    REQUIRE(transmit(project.plan.string(), zip.string(), o).ok);
    const std::string bytes = get(zip);
    std::string text;
    REQUIRE(zip_entry(bytes, "plan.musa", text));
    Document d;
    REQUIRE(parse_native(text, d).ok);
    REQUIRE(std::all_of(d.block_defs.begin(), d.block_defs.end(), [](const DocBlockDef& b) { return b.xref_path.empty(); }));
    REQUIRE(d.block_defs[1].name == "base$0$grid");
    REQUIRE(d.block_defs[0].inserts[0].block_name == "base$0$grid");
    REQUIRE_FALSE(zip_entry(bytes, "base.musa", text));
    REQUIRE(zip_entry(bytes, "plan.dxf", text));
    REQUIRE(text.find("AC1009") != std::string::npos);
    REQUIRE(zip_entry(bytes, "doors.csv", text));
    REQUIRE(text == "Door,Width\nD1,900\n");
}

TEST_CASE("ETRANSMIT: missing files are marked, names that clash are kept apart") {
    const Project project;
    const fs::path dir = project.plan.parent_path();
    put(dir / "other" / "site.png", "another");
    Document d;
    REQUIRE(load_native(project.plan.string(), d).ok);
    DocImageDef pic = d.image_defs[0];
    pic.source = "other/site.png";
    d.image_defs.push_back(pic);
    pic.source = "../outside.png"; // outside the drawing's folder: never drawn, never packed
    put(project.root / "outside.png", "secret");
    d.image_defs.push_back(pic);
    d.data_links.push_back(DataLink{"Keys", "/etc/passwd"}); // not a data file
    d.block_defs.push_back(reference("lost", "C:\\jobs\\lost.musa"));
    REQUIRE(save_native(d, project.plan.string()).ok);
    TransmitPackage p;
    REQUIRE(transmit_files(project.plan.string(), {}, p).ok);
    REQUIRE(p.missing() == 3);
    REQUIRE(named(p, "lost.musa")->missing);
    REQUIRE(named(p, "passwd")->missing);
    REQUIRE(named(p, "site-2.png") != nullptr);
    const fs::path out = project.root / "sent";
    const IoResult r = transmit(project.plan.string(), out.string(), {});
    REQUIRE(r.ok);
    REQUIRE(r.message.find("3 files are missing") != std::string::npos);
    REQUIRE(get(out / "site-2.png") == "another");
    REQUIRE_FALSE(fs::exists(out / "passwd"));
    REQUIRE_FALSE(fs::exists(out / "outside.png"));
    Document back;
    REQUIRE(load_native((out / "plan.musa").string(), back).ok);
    REQUIRE(back.image_defs[1].source == "site-2.png");
    REQUIRE_FALSE(transmit_files((dir / "absent.musa").string(), {}, p).ok);
}

namespace {
/// A font file with nothing but its names and licence bits.
std::string font_file(const std::string& family, int fs_type) {
    const auto u16 = [](std::size_t v) { return std::string{static_cast<char>(v >> 8), static_cast<char>(v & 0xFF)}; };
    const auto u32 = [&](std::size_t v) { return u16(v >> 16) + u16(v & 0xFFFF); };
    std::string wide;
    for (const char c : family) {
        wide += std::string{'\0', c};
    }
    const std::string name = u16(0) + u16(1) + u16(18) + u16(3) + u16(1) + u16(0x409) + u16(1) + u16(wide.size()) + u16(0) + wide;
    const std::string os2 = std::string(8, '\0') + u16(static_cast<std::size_t>(fs_type));
    const std::size_t at = 12 + 2 * 16;
    return u32(0x00010000) + u16(2) + std::string(6, '\0') + "OS/2" + u32(0) + u32(at) + u32(os2.size()) + "name" + u32(0) +
           u32(at + os2.size()) + u32(name.size()) + os2 + name;
}
} // namespace

TEST_CASE("ETRANSMIT packs the font files their licence lets it") {
    const Project project;
    const fs::path fonts = project.root / "fonts";
    put(fonts / "a" / "DejaVuSans.ttf", font_file("DejaVu Sans", 0));
    put(fonts / "DejaVuSans-Bold.ttf", font_file("DejaVu Sans", 4));
    put(fonts / "Other.ttf", font_file("Other", 0));
    put(fonts / "Kept.otf", font_file("Kept", 2));
    put(fonts / "broken.ttf", "not a font");
    Document d;
    REQUIRE(load_native(project.plan.string(), d).ok);
    TextStyle s;
    s.name = "Kept";
    s.font = "KEPT";
    d.text_styles.push_back(s);
    s.name = "Gone";
    s.font = "Gone Sans";
    d.text_styles.push_back(s);
    REQUIRE(save_native(d, project.plan.string()).ok);
    TransmitOptions o;
    o.fonts = true;
    o.font_folders = {fonts.string(), (project.root / "none").string()};
    TransmitPackage p;
    REQUIRE(transmit_files(project.plan.string(), o, p).ok);
    REQUIRE(named(p, "DejaVuSans.ttf")->kind == TransmitFile::Kind::Font);
    REQUIRE(named(p, "DejaVuSans-Bold.ttf") != nullptr);
    REQUIRE(named(p, "Other.ttf") == nullptr);
    REQUIRE(named(p, "Kept.otf") == nullptr);
    REQUIRE(p.fonts_absent == std::vector<std::string>{"Gone Sans"});
    REQUIRE(p.fonts_restricted == std::vector<std::string>{"KEPT"});
    const fs::path out = project.root / "sent";
    REQUIRE(transmit(project.plan.string(), out.string(), o).ok);
    REQUIRE(get(out / "DejaVuSans.ttf") == get(fonts / "a" / "DejaVuSans.ttf"));
    const std::string list = get(out / "plan-files.txt");
    REQUIRE(list.find("DejaVuSans.ttf  (font") != std::string::npos);
    REQUIRE(list.find("not installed here:\r\nGone Sans") != std::string::npos);
    o.fonts = false;
    REQUIRE(transmit_files(project.plan.string(), o, p).ok);
    REQUIRE(named(p, "DejaVuSans.ttf") == nullptr);
}

TEST_CASE("ETRANSMIT of a DXF drawing changes only the names in it") {
    const Project project;
    const fs::path dir = project.root / "dxf";
    put(dir / "pics" / "site.png", "\x89PNG picture");
    Document d;
    d.block_defs.push_back(reference("grid", "../shared/grid.dxf"));
    d.inserts.push_back(placed("grid"));
    DocImageDef pic;
    pic.source = "pics/site.png";
    d.image_defs.push_back(pic);
    d.images.push_back({});
    REQUIRE(save_dxf(d, (dir / "plan.dxf").string()).ok);
    const fs::path out = project.root / "sent";
    REQUIRE(transmit((dir / "plan.dxf").string(), out.string(), {}).ok);
    std::string expected = get(dir / "plan.dxf");
    for (const auto& [from, to] : {std::pair<std::string, std::string>{"../shared/grid.dxf", "grid.dxf"},
                                   std::pair<std::string, std::string>{"\n1\npics/site.png\n", "\n1\nsite.png\n"}}) {
        for (std::size_t at = expected.find(from); at != std::string::npos; at = expected.find(from, at + to.size())) {
            expected.replace(at, from.size(), to);
        }
    }
    REQUIRE(get(out / "plan.dxf") == expected);
    REQUIRE(fs::exists(out / "grid.dxf"));
}
