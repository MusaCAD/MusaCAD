// Phase 20: MTEXT (paragraph text) + QLEADER (editable leader with owned label).
//  - layout is COMPUTED from the stored fields (word-wrap), never baked;
//  - width grip re-wraps; QLEADER label moves with the leader (association);
//  - native + DXF round-trip; PR-readiness = discrete editable fields.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <tuple>
#include <utility>
#include <thread>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/core/command.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/grips.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/render_snapshot.hpp"
#include "musacad/core/text/mtext.hpp"

using namespace musacad::core;
using Catch::Approx;

TEST_CASE("MTEXT layout word-wraps within the defined width into multiple lines") {
    MTextBlock narrow;
    narrow.pos = {0, 0};
    narrow.height = 2.5;
    narrow.width = 12.0; // forces several lines
    const std::string content = "THE QUICK BROWN FOX JUMPS";
    const text::MTextLayout wrapped = text::layout_mtext(narrow, content);
    REQUIRE(wrapped.line_count >= 3);

    // Widen so it fits on fewer lines -> proves layout follows the field, not baked.
    MTextBlock wide = narrow;
    wide.width = 1000.0;
    const text::MTextLayout one = text::layout_mtext(wide, content);
    REQUIRE(one.line_count == 1);
    REQUIRE(one.line_count < wrapped.line_count);
}

TEST_CASE("MTEXT explicit newlines split paragraphs") {
    MTextBlock b;
    b.height = 2.5;
    b.width = 0.0; // no wrap; only explicit breaks
    const text::MTextLayout lay = text::layout_mtext(b, "LINE ONE\nLINE TWO\nLINE THREE");
    REQUIRE(lay.line_count == 3);
}

namespace {
template <class Pred>
bool wait_until(GeometryEngine& e, Pred pred) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        e.consume_snapshot();
        if (pred(e.snapshot())) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}
} // namespace

TEST_CASE("MTEXT width grip re-wraps live; insertion grip moves; undoable") {
    GeometryEngine engine;
    engine.start();
    MTextBlock b;
    b.pos = {0, 0};
    b.height = 2.5;
    b.width = 200.0; // wide: one line
    engine.submit(AddMTextCommand{b, "THE QUICK BROWN FOX JUMPS OVER", 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return !s.line_vertices.empty(); }));
    // One wide line: all glyphs sit in the first line band (y >= -height ~ -2.5).
    const auto has_second_line = [](const RenderSnapshot& s) {
        for (const Vec2& v : s.line_vertices) {
            if (v.y < -3.0) {
                return true; // a glyph on a wrapped second/third line
            }
        }
        return false;
    };
    REQUIRE_FALSE(has_second_line(engine.snapshot()));

    engine.submit(SelectPickCommand{{0, 0}, 3.0, false});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.grips.size() == 2; })); // insertion + width
    GripInfo wgrip{};
    for (const GripInfo& g : engine.snapshot().grips) {
        if (g.index == 1) {
            wgrip = g; // the width grip
        }
    }
    // Drag the width grip inward to ~12 units -> the paragraph re-wraps to >1 line.
    engine.submit(GripDragCommand{GripDragCommand::Phase::Begin, wgrip.handle, wgrip.index, {}, 0});
    engine.submit(GripDragCommand{GripDragCommand::Phase::Commit, {}, 0, {12, 0}, 7});
    REQUIRE(wait_until(engine, [&](const auto& s) { return has_second_line(s); }));
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_until(engine, [&](const auto& s) { return !has_second_line(s); }));
    engine.stop();
}

TEST_CASE("QLEADER: moving the leader moves the attached text (association)") {
    GeometryEngine engine;
    engine.start();
    MTextBlock b;
    b.pos = {20, 10}; // landing / text anchor
    b.height = 2.5;
    engine.submit(AddMLeaderCommand{{{0, 0}, {10, 10}, {20, 10}}, 0, b, "NOTE", 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return !s.line_vertices.empty(); }));

    // Select + move the whole leader; the owned label travels with it. Grips:
    // 3 vertices + 1 text grip = 4.
    engine.submit(SelectPickCommand{{5, 5}, 2.0, false});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.grips.size() == 4; }));
    // The text grip is the last one (index == vertex count == 3); it sits at the label.
    bool has_text_grip = false;
    for (const GripInfo& g : engine.snapshot().grips) {
        if (g.index == 3) {
            has_text_grip = (length_squared(g.pos - Vec2{20, 10}) < 1e-6);
        }
    }
    REQUIRE(has_text_grip);

    // Move the whole selection by (100,0): both the leader and its label shift.
    engine.submit(MoveSelectionCommand{{100, 0}, 8});
    REQUIRE(wait_until(engine, [](const auto& s) {
        for (const Vec2& v : s.line_vertices) {
            if (length_squared(v - Vec2{120, 10}) < 4.0) {
                return true; // label glyphs near the moved landing
            }
        }
        return false;
    }));
    engine.stop();
}

TEST_CASE("MTEXT + QLEADER round-trip native + DXF; stored as discrete fields") {
    using namespace musacad::core::io;
    Document doc;
    MTextBlock mb;
    mb.pos = {1, 2};
    mb.width = 50.0;
    mb.height = 3.0;
    mb.line_spacing = 1.5;
    mb.attach = 4; // middle-center
    doc.mtexts.push_back(DocMText{mb, "ALPHA BETA\nGAMMA", {}});
    MTextBlock lb;
    lb.pos = {20, 10};
    lb.height = 2.5;
    doc.mleaders.push_back(DocMLeader{{{0, 0}, {10, 10}, {20, 10}}, 0, lb, "SEE HERE", {}});

    // Native: lossless (discrete fields preserved -> PR-editable next phase).
    Document nb;
    REQUIRE(parse_native(serialize_native(doc), nb).ok);
    REQUIRE(nb.mtexts.size() == 1);
    REQUIRE(nb.mtexts[0].content == "ALPHA BETA\nGAMMA");
    REQUIRE(nb.mtexts[0].block.width == Approx(50.0));
    REQUIRE(nb.mtexts[0].block.line_spacing == Approx(1.5));
    REQUIRE(nb.mtexts[0].block.attach == 4);
    REQUIRE(nb.mleaders.size() == 1);
    REQUIRE(nb.mleaders[0].vertices.size() == 3);
    REQUIRE(nb.mleaders[0].content == "SEE HERE");

    // DXF: MTEXT comes back; the leader exports as LEADER + MTEXT (association is a
    // stated fidelity gap, so on import the count of MTEXTs is the standalone + the
    // leader's label).
    Document db;
    REQUIRE(parse_dxf(serialize_dxf(doc), db).ok);
    bool found_alpha = false;
    for (const DocMText& m : db.mtexts) {
        found_alpha = found_alpha || m.content == "ALPHA BETA\nGAMMA";
    }
    REQUIRE(found_alpha);
}

TEST_CASE("EditTextContentCommand changes content in place (one undo group)") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddTextCommand{{0, 0}, 2.5, 0.0, 0, "OLD", 1, {}});
    REQUIRE(wait_until(engine, [](const auto& s) { return !s.line_vertices.empty(); }));
    const std::size_t before = engine.snapshot().line_vertices.size();

    // Edit the content at a point inside the text box.
    engine.submit(EditTextContentCommand{{1, 1}, 5.0, "A MUCH LONGER STRING", 7});
    REQUIRE(wait_until(engine, [before](const auto& s) {
        return s.line_vertices.size() != before; // re-rendered with new glyphs
    }));
    // The edit target reflects new content + preserved layer (computed-not-baked).
    bool ok = false;
    for (const auto& t : engine.snapshot().text_edit_targets) {
        if (t.content == "A MUCH LONGER STRING") {
            ok = true;
        }
    }
    REQUIRE(ok);

    // Undo restores the prior string as one group.
    engine.submit(UndoLastGroupCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) {
        for (const auto& t : s.text_edit_targets) {
            if (t.content == "OLD") {
                return true;
            }
        }
        return false;
    }));
    engine.stop();
}

TEST_CASE("EditTextContentCommand edits MTEXT (re-wraps) and a QLEADER label") {
    GeometryEngine engine;
    engine.start();
    MTextBlock mb;
    mb.pos = {0, 0};
    mb.height = 2.5;
    mb.width = 30.0;
    engine.submit(AddMTextCommand{mb, "SHORT", 1});
    MTextBlock lb;
    lb.pos = {40, 0};
    lb.height = 2.5;
    engine.submit(AddMLeaderCommand{{{60, -10}, {50, 0}, {40, 0}}, 0, lb, "NOTE", 2});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.text_edit_targets.size() == 2; }));

    // Edit the MTEXT content to something that wraps to multiple lines.
    engine.submit(EditTextContentCommand{{0, -1}, 5.0, "NOW THIS IS A LONG PARAGRAPH THAT WRAPS", 7});
    REQUIRE(wait_until(engine, [](const auto& s) {
        for (const auto& t : s.text_edit_targets) {
            if (t.content.rfind("NOW THIS", 0) == 0) {
                return true;
            }
        }
        return false;
    }));
    // Edit the QLEADER label.
    engine.submit(EditTextContentCommand{{40, 0}, 5.0, "REVISED", 8});
    REQUIRE(wait_until(engine, [](const auto& s) {
        for (const auto& t : s.text_edit_targets) {
            if (t.content == "REVISED") {
                return true;
            }
        }
        return false;
    }));
    engine.stop();
}

namespace {
// The vertical extent of a layout's glyph strokes.
std::pair<double, double> stroke_y_range(const musacad::core::text::MTextLayout& l) {
    double lo = 1e300;
    double hi = -1e300;
    for (const musacad::core::Vec2& p : l.segments) {
        lo = std::min(lo, p.y);
        hi = std::max(hi, p.y);
    }
    return {lo, hi};
}
} // namespace

TEST_CASE("MTEXT Middle Center puts the text's middle on its point; bottom puts the last baseline there") {
    using musacad::core::MTextBlock;
    using musacad::core::text::layout_mtext;
    MTextBlock b;
    b.pos = {100.0, 50.0};
    b.height = 10.0;
    b.width = 200.0;
    b.attach = 4; // MC
    // One line of capitals: centred on the point, as TEXT's Middle Center does.
    auto [lo, hi] = stroke_y_range(layout_mtext(b, "HELLO"));
    REQUIRE((lo + hi) * 0.5 == Catch::Approx(50.0).margin(1e-6));
    REQUIRE(hi - lo == Catch::Approx(10.0).margin(1e-6));
    // Two lines: the block from the first cap top to the last baseline, centred.
    std::tie(lo, hi) = stroke_y_range(layout_mtext(b, "HELLO\nWORLD"));
    REQUIRE((lo + hi) * 0.5 == Catch::Approx(50.0).margin(1e-6));
    // The same with format codes (the other layout path).
    std::tie(lo, hi) = stroke_y_range(layout_mtext(b, "{\\H1x;HELLO}\\PWORLD"));
    REQUIRE((lo + hi) * 0.5 == Catch::Approx(50.0).margin(1e-6));
    // Bottom Left: the last line's baseline on the point.
    b.attach = 6;
    std::tie(lo, hi) = stroke_y_range(layout_mtext(b, "HELLO\nWORLD"));
    REQUIRE(lo == Catch::Approx(50.0).margin(1e-6));
    // Top Left (unchanged): the first cap top on the point.
    b.attach = 0;
    std::tie(lo, hi) = stroke_y_range(layout_mtext(b, "HELLO\nWORLD"));
    REQUIRE(hi == Catch::Approx(50.0).margin(1e-6));
}

TEST_CASE("MTEXT takes a new justification inside its box, which stays where it is") {
    using musacad::core::text::layout_mtext;
    musacad::core::MTextBlock b;
    b.pos = {10.0, 90.0};
    b.height = 5.0;
    b.width = 120.0;
    b.attach = 0; // TL
    for (const double rotation : {0.0, 0.7}) {
        for (const char* content : {"HELLO\nBIG WORLD", "{\\H2x;HELLO}\\PWORLD"}) {
            b.rotation = rotation;
            const auto before = layout_mtext(b, content);
            REQUIRE(before.box_w == Catch::Approx(120.0));
            for (const std::uint8_t attach : {1, 2, 3, 4, 5, 6, 7, 8, 0}) {
                musacad::core::MTextBlock moved = b;
                musacad::core::text::reattach_in_box(moved, attach, before);
                REQUIRE(moved.attach == attach);
                const auto after = layout_mtext(moved, content);
                CHECK(after.min.x == Catch::Approx(before.min.x).margin(1e-9));
                CHECK(after.min.y == Catch::Approx(before.min.y).margin(1e-9));
                CHECK(after.max.x == Catch::Approx(before.max.x).margin(1e-9));
                CHECK(after.max.y == Catch::Approx(before.max.y).margin(1e-9));
            }
        }
    }
    // Middle Center: the point is the middle of the box, and each line is centred in it.
    b.rotation = 0.0;
    const auto before = layout_mtext(b, "HELLO\nBIG WORLD");
    musacad::core::text::reattach_in_box(b, 4, before);
    CHECK(b.pos.x == Catch::Approx(70.0));
    CHECK(b.pos.y == Catch::Approx(90.0 - before.box_h * 0.5));
    const auto centred = layout_mtext(b, "HELLO\nBIG WORLD");
    double lo = 1e300;
    double hi = -1e300;
    for (const auto& p : layout_mtext(b, "HHH").segments) {
        lo = std::min(lo, p.x);
        hi = std::max(hi, p.x);
    }
    CHECK((lo + hi) * 0.5 == Catch::Approx(70.0).margin(b.height * 0.2)); // the last letter's side gap
    CHECK(centred.lines[0].origin.x > centred.lines[1].origin.x);
}

TEST_CASE("MTEXT paragraph codes: indents, tabs, alignment and line spacing") {
    MTextBlock b;
    b.height = 2.0;
    b.width = 60.0;
    const auto left_of = [](const text::MTextLine& l) { return l.origin.x; };
    const auto plain = text::layout_mtext(b, "First\nSecond");
    REQUIRE(plain.lines.size() == 2);

    // Left indent 2 text heights, the first line back out of it.
    const auto hung = text::layout_mtext(b, "\\pi-2,l2,t2;1.^IFirst one that goes on and on and on until it has to wrap to the next line");
    REQUIRE(hung.lines.size() >= 2);
    CHECK(left_of(hung.lines[1]) - left_of(hung.lines[0]) == Approx(4.0));

    // The setting goes on into the next paragraph until `*` puts the usual back.
    const auto on = text::layout_mtext(b, "\\pl3;A\\PB\\P\\pl*;C");
    REQUIRE(on.lines.size() == 3);
    CHECK(left_of(on.lines[1]) == Approx(left_of(on.lines[0])));
    CHECK(left_of(on.lines[0]) - left_of(on.lines[2]) == Approx(6.0));

    const auto aligned = text::layout_mtext(b, "\\pqr;Right\\P\\pql;Left\\P\\pqc;Mid");
    REQUIRE(aligned.lines.size() == 3);
    CHECK(left_of(aligned.lines[0]) > left_of(aligned.lines[2]));
    CHECK(left_of(aligned.lines[2]) > left_of(aligned.lines[1]));

    const auto spaced = text::layout_mtext(b, "\\psm2;A\\PB");
    REQUIRE(spaced.lines.size() == 2);
    CHECK(std::abs(spaced.lines[0].origin.y - spaced.lines[1].origin.y) ==
          Approx(2.0 * std::abs(plain.lines[0].origin.y - plain.lines[1].origin.y)));
}

TEST_CASE("MTEXT background mask: drawn behind the text, kept in both formats") {
    using namespace musacad::core::io;
    Document doc;
    MTextBlock b;
    b.pos = {10, 20};
    b.height = 2.0;
    b.attach = 0;
    b.mask = 1.5;
    b.mask_colored = true;
    b.mask_color = Rgb{10, 200, 30};
    doc.mtexts.push_back(DocMText{b, "MASKED", {}});
    b.mask_colored = false;
    b.mask_color = MTextBlock{}.mask_color;
    b.mask = 2.0;
    doc.mtexts.push_back(DocMText{b, "BACKGROUND", {}});

    for (const bool dxf : {false, true}) {
        CAPTURE(dxf);
        Document back;
        REQUIRE((dxf ? parse_dxf(serialize_dxf(doc, DxfVersion::R2004), back).ok : parse_native(serialize_native(doc), back).ok));
        REQUIRE(back.mtexts.size() == 2);
        CHECK(back.mtexts[0].block.mask == Approx(1.5));
        CHECK(back.mtexts[0].block.mask_colored);
        CHECK(back.mtexts[0].block.mask_color == Rgb{10, 200, 30});
        CHECK(back.mtexts[1].block.mask == Approx(2.0));
        CHECK_FALSE(back.mtexts[1].block.mask_colored);
    }

    const auto layout = text::layout_mtext(doc.mtexts[0].block, "MASKED");
    const auto corners = text::mtext_mask(doc.mtexts[0].block, layout);
    double lo = 1e9, hi = -1e9;
    for (const Vec2& c : corners) {
        lo = std::min(lo, c.x);
        hi = std::max(hi, c.x);
    }
    CHECK(lo == Approx(10.0 - 1.0)); // half a text height past the text
    CHECK(hi > 10.0 + 2.0);
}

namespace {
MTextBlock in_columns(MTextBlock::Columns kind) {
    MTextBlock b;
    b.pos = {100, 200};
    b.height = 2.0;
    b.width = 40.0;
    b.columns = kind;
    b.column_count = 3;
    b.column_gutter = 8.0;
    b.column_height = 12.0; // lines are 2 * 5/3 apart: four of them
    return b;
}
const char* const kTenLines = "L1\nL2\nL3\nL4\nL5\nL6\nL7\nL8\nL9\nL10";
} // namespace

TEST_CASE("MTEXT columns: full ones go on in the next, and \\N starts one") {
    const MTextBlock dynamic = in_columns(MTextBlock::Columns::Dynamic);
    const auto lay = text::layout_mtext(dynamic, kTenLines);
    REQUIRE(lay.lines.size() == 10);
    CHECK(lay.lines[3].origin.x == Approx(100.0));
    CHECK(lay.lines[4].origin.x == Approx(148.0)); // L5: the second column's first
    CHECK(lay.lines[4].origin.y == Approx(lay.lines[0].origin.y));
    CHECK(lay.lines[8].origin.x == Approx(196.0));
    CHECK(lay.box_w == Approx(3 * 40.0 + 2 * 8.0));

    MTextBlock two = in_columns(MTextBlock::Columns::Static);
    two.column_count = 2; // the last column takes what is left
    const auto rest = text::layout_mtext(two, kTenLines);
    CHECK(rest.lines[9].origin.x == Approx(148.0));
    CHECK(rest.box_w == Approx(88.0));
    CHECK(rest.box_h > 12.0);

    const auto broken = text::layout_mtext(dynamic, "A\\NB\nC:\\Temp {1}");
    REQUIRE(broken.lines.size() == 3);
    CHECK(broken.lines[1].origin.x == Approx(148.0));
    CHECK(broken.lines[2].text == "C:\\Temp {1}"); // no codes: what looks like one is text
    const auto coded = text::layout_mtext(dynamic, "{\\H3;A}\\NB");
    REQUIRE(coded.lines.size() == 2);
    CHECK(coded.lines[1].origin.x == Approx(148.0));
}

TEST_CASE("MTEXT columns: as texts of their own they look the same") {
    for (const std::uint8_t attach : {std::uint8_t{0}, std::uint8_t{4}, std::uint8_t{8}}) {
        CAPTURE(int{attach});
        MTextBlock b = in_columns(MTextBlock::Columns::Dynamic);
        b.attach = attach;
        b.rotation = 0.3;
        const std::string content = "\\pl2;One {\\H3;big} word and \\S1/2; more words to wrap around\\P\\pi0,l0;Two {\\C1;red \\{x\\}}\\NThree\\PFour";
        const auto whole = text::layout_mtext(b, content);
        const auto parts = text::mtext_columns(b, content);
        REQUIRE(parts.size() >= 2);
        std::vector<Vec2> segments;
        for (const text::MTextColumn& part : parts) {
            CHECK(part.next.empty() == (&part == &parts.back()));
            const bool codes = text::has_mtext_codes(part.content);
            const auto one = text::layout_mtext(part.block, codes ? part.content : text::mtext_plain(part.content, true));
            segments.insert(segments.end(), one.segments.begin(), one.segments.end());
        }
        REQUIRE(segments.size() == whole.segments.size());
        double off = 0.0;
        for (std::size_t i = 0; i < segments.size(); ++i) {
            off = std::max(off, distance(segments[i], whole.segments[i]));
        }
        CHECK(off < 1e-6);
    }
}

TEST_CASE("MTEXT columns are kept in the drawing file and in every version of DXF") {
    using namespace musacad::core::io;
    for (const auto kind : {MTextBlock::Columns::Static, MTextBlock::Columns::Dynamic}) {
        Document doc;
        doc.mtexts.push_back(DocMText{in_columns(kind), kTenLines, {}});
        doc.mtexts.push_back(DocMText{MTextBlock{}, "after", {}});
        const auto drawn = text::layout_mtext(doc.mtexts[0].block, kTenLines);
        for (const int version : {0, 2000, 2013, 2018}) {
            CAPTURE(version);
            Document back;
            REQUIRE((version == 0 ? parse_native(serialize_native(doc), back).ok
                                  : parse_dxf(serialize_dxf(doc, static_cast<DxfVersion>(version)), back).ok));
            REQUIRE(back.mtexts.size() == 2);
            const MTextBlock& b = back.mtexts[0].block;
            CHECK(b.columns == kind);
            CHECK(b.width == Approx(40.0));
            CHECK(b.column_gutter == Approx(8.0));
            CHECK(b.column_height == Approx(12.0));
            CHECK(back.mtexts[0].content == kTenLines);
            const auto again = text::layout_mtext(b, back.mtexts[0].content);
            REQUIRE(again.lines.size() == drawn.lines.size());
            CHECK(distance(again.lines[9].origin, drawn.lines[9].origin) < 1e-6);
            CHECK(back.mtexts[1].block.columns == MTextBlock::Columns::None);
        }
    }
}
