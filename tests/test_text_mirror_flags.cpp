// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// Issue #244: with MIRRTEXT 1 MIRROR makes a text the true mirror image of itself. As in
// AutoCAD it gets the Backward or Upside down generation flag (DXF 71); drawing, bounds
// and the files follow the flags. MTEXT is never mirrored.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/core/command.hpp"
#include "musacad/core/constraints.hpp"
#include "musacad/core/entity_bounds.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/text/text_frame.hpp"
#include "musacad/core/text_mirror.hpp"

using namespace musacad::core;
using Catch::Approx;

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

Vec2 reflect(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 d = normalized(b - a);
    return (a + d * dot(p - a, d)) * 2.0 - p;
}
bool near(Vec2 p, Vec2 q, double eps = 1e-6) { return std::abs(p.x - q.x) < eps && std::abs(p.y - q.y) < eps; }

// Every stroke of `before` reflected is a stroke of `after` (the picture is the mirror image).
bool is_mirror_image(const std::vector<Vec2>& before, const std::vector<Vec2>& after, Vec2 a, Vec2 b) {
    for (std::size_t i = 0; i + 1 < before.size(); i += 2) {
        const Vec2 p = reflect(before[i], a, b);
        const Vec2 q = reflect(before[i + 1], a, b);
        bool found = false;
        for (std::size_t j = 0; j + 1 < after.size() && !found; j += 2) {
            found = (near(after[j], p) && near(after[j + 1], q)) || (near(after[j], q) && near(after[j + 1], p));
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

io::Document saved(GeometryEngine& engine, const char* name) {
    const std::filesystem::path p = std::filesystem::temp_directory_path() / name;
    engine.consume_snapshot();
    const std::uint64_t before = engine.snapshot().document_version;
    engine.submit(SaveDocumentCommand{p.string(), false});
    REQUIRE(wait_until(engine, [before](const auto& s) { return s.document_version > before; }));
    io::Document doc;
    REQUIRE(io::load_native(p.string(), doc).ok);
    std::filesystem::remove(p);
    return doc;
}

struct Case {
    const char* what;
    double rotation;
    std::uint8_t justify;
    Vec2 a, b; // the mirror line
    std::uint8_t gen; // expected flags
    double expect_rotation;
};
} // namespace

TEST_CASE("#244 the rule: a vertical mirror line makes text Backward, a horizontal one Upside down") {
    std::uint8_t g = 0;
    CHECK(std::cos(mirrored_text_rotation_flags(0.0, kHalfPi, false, g)) == Approx(1.0));
    CHECK(g == 2);
    g = 0;
    CHECK(std::cos(mirrored_text_rotation_flags(0.0, 0.0, false, g)) == Approx(1.0));
    CHECK(g == 4);
    // Mirrored twice, the flags cancel and it reads as before.
    CHECK(std::cos(mirrored_text_rotation_flags(0.0, kHalfPi, false, g)) == Approx(1.0));
    CHECK(g == 6);
    // Aligned and Fit always take Upside down, so the two points keep their order.
    g = 0;
    (void)mirrored_text_rotation_flags(0.0, kHalfPi, true, g);
    CHECK(g == 4);
}

TEST_CASE("#244 MIRRTEXT 1 mirrors a text into its mirror image; MIRRTEXT 0 keeps it readable") {
    const Case cases[] = {
        {"vertical line", 0.0, 0, {20, 0}, {20, 1}, 2, 0.0},
        {"horizontal line", 0.0, 0, {0, 20}, {1, 20}, 4, 0.0},
        {"vertical line, centred", 0.0, 1, {20, 0}, {20, 1}, 2, 0.0},
        {"vertical line, right", 0.0, 2, {20, 0}, {20, 1}, 2, 0.0},
        {"horizontal line, middle centre", 0.0, 10, {0, 20}, {1, 20}, 4, 0.0},
        {"vertical line, top left", 0.0, 6, {20, 0}, {20, 1}, 2, 0.0},
        {"rotated text, line square to it", kPi / 6.0, 0, {20, 0}, {20 - std::sin(kPi / 6.0), std::cos(kPi / 6.0)}, 2, kPi / 6.0},
        {"rotated text, line along it", kPi / 6.0, 0, {20, 0}, {20 + std::cos(kPi / 6.0), std::sin(kPi / 6.0)}, 4, kPi / 6.0},
        {"line slanted across it", 0.0, 0, {20, 0}, {21, 3}, 2, 2.0 * std::atan2(3.0, 1.0) + kPi},
    };
    for (const Case& c : cases) {
        CAPTURE(c.what);
        GeometryEngine engine;
        engine.start();
        engine.submit(SetMirrtextCommand{true});
        AddTextCommand t{{3, 4}, 2.0, c.rotation, c.justify, "Fab", 1};
        engine.submit(t);
        REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 4; }));
        const std::vector<Vec2> before = engine.snapshot().line_vertices;
        engine.submit(SelectAllCommand{});
        REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
        engine.submit(MirrorSelectionCommand{c.a, c.b, false, 2});
        REQUIRE(wait_until(engine, [&](const auto& s) { return s.line_vertices.size() == 2 * before.size(); }));
        const std::vector<Vec2> all = engine.snapshot().line_vertices;
        // The new text is the second half: the mirror image of the first, stroke by stroke.
        const std::vector<Vec2> after(all.begin() + static_cast<std::ptrdiff_t>(before.size()), all.end());
        CHECK(is_mirror_image(before, after, c.a, c.b));

        const io::Document doc = saved(engine, "musacad_mirrtext_flags.musa");
        REQUIRE(doc.texts.size() == 2);
        const io::DocText& m = doc.texts[0].gen != 0 ? doc.texts[0] : doc.texts[1];
        CHECK(m.gen == c.gen);
        CHECK(m.justify == c.justify); // the justification is kept
        CHECK(std::cos(m.rotation) == Approx(std::cos(c.expect_rotation)));
        engine.stop();
    }
    // MIRRTEXT 0: no flags, still readable.
    GeometryEngine engine;
    engine.start();
    engine.submit(AddTextCommand{{3, 4}, 2.0, 0.0, 0, "Fab", 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 4; }));
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
    engine.submit(MirrorSelectionCommand{{20, 0}, {20, 1}, false, 2});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 40; }));
    const io::Document doc = saved(engine, "musacad_mirrtext_off.musa");
    for (const io::DocText& t : doc.texts) {
        CHECK(t.gen == 0);
    }
    engine.stop();
}

TEST_CASE("#244 MIRRTEXT never mirrors an MTEXT") {
    io::Document results[2];
    for (const bool on : {false, true}) {
        GeometryEngine engine;
        engine.start();
        engine.submit(SetMirrtextCommand{on});
        AddMTextCommand m;
        m.block.pos = {3, 4};
        m.block.height = 2.0;
        m.content = "Words";
        engine.submit(m);
        REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 4; }));
        engine.submit(SelectAllCommand{});
        REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
        engine.submit(MirrorSelectionCommand{{20, 0}, {20, 1}, true, 2});
        REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 4; }));
        results[on ? 1 : 0] = saved(engine, "musacad_mirrtext_mtext.musa");
        engine.stop();
    }
    REQUIRE(results[0].mtexts.size() == 1);
    REQUIRE(results[1].mtexts.size() == 1);
    CHECK(results[0].mtexts[0].block.rotation == Approx(results[1].mtexts[0].block.rotation));
    CHECK(results[0].mtexts[0].block.attach == results[1].mtexts[0].block.attach);
    CHECK(near(results[0].mtexts[0].block.pos, results[1].mtexts[0].block.pos));
}

TEST_CASE("#244 a text's own flags combine with its style's; extents follow the flags") {
    GeometryStore store;
    TextStyle back;
    back.name = "Back";
    back.backwards = true;
    const std::uint16_t style = store.add_text_style(back);
    const EntityHandle plain = store.add_text({0, 0}, 2.0, 0.0, 0, "abc", {}, 0, 0);
    const EntityHandle own = store.add_text({0, 0}, 2.0, 0.0, 0, "abc", {}, 0, 0);
    store.set_text_placement(own, {}, 1.0, 2);
    const EntityHandle styled = store.add_text({0, 0}, 2.0, 0.0, 0, "abc", {}, 0, style);
    const EntityHandle both = store.add_text({0, 0}, 2.0, 0.0, 0, "abc", {}, 0, style);
    store.set_text_placement(both, {}, 1.0, 2);

    const auto frame = [&](EntityHandle h) { return text::frame_of(store, *store.text(h)); };
    CHECK(frame(plain).gen == 0);
    CHECK(frame(own).gen == 2);
    CHECK(frame(styled).gen == 2);
    CHECK(frame(both).gen == 0); // turned over twice

    // A backward left-justified text lies to the left of its insertion point.
    Vec2 lo, hi;
    REQUIRE(entity_aabb(store, own, lo, hi));
    CHECK(hi.x == Approx(0.0).margin(1e-9));
    CHECK(lo.x < -1.0);
    REQUIRE(entity_aabb(store, plain, lo, hi));
    CHECK(lo.x == Approx(0.0).margin(1e-9));
    CHECK(hi.x > 1.0);

    // Upside down about the baseline of a Left text: below it.
    const EntityHandle down = store.add_text({0, 0}, 2.0, 0.0, 0, "abc", {}, 0, 0);
    store.set_text_placement(down, {}, 1.0, 4);
    REQUIRE(entity_aabb(store, down, lo, hi));
    CHECK(hi.y == Approx(0.0).margin(1e-9));
    CHECK(lo.y == Approx(-2.0));
}

TEST_CASE("#244 the flags are saved in .musa and DXF, for TEXT and attribute definitions") {
    io::Document doc;
    io::DocText a;
    a.pos = {1, 2};
    a.content = "back";
    a.gen = 2;
    doc.texts.push_back(a);
    io::DocText b = a;
    b.content = "both";
    b.gen = 6;
    b.justify = 3; // Aligned
    b.align = {11, 2};
    doc.texts.push_back(b);
    io::DocText c;
    c.content = "plain";
    doc.texts.push_back(c);
    io::DocAttDef d;
    d.text.content = "TAG";
    d.text.gen = 4;
    d.prompt = "Tag?";
    doc.attdefs.push_back(d);
    io::DocBlockDef block;
    block.name = "B";
    io::DocText inside = a;
    inside.gen = 4;
    block.texts.push_back(inside);
    doc.block_defs.push_back(block);

    io::Document native;
    REQUIRE(io::parse_native(io::serialize_native(doc), native).ok);
    CHECK(native.texts == doc.texts);
    CHECK(native.attdefs == doc.attdefs);
    CHECK(native.block_defs[0].texts == block.texts);

    const std::string dxf = io::serialize_dxf(doc);
    CHECK(dxf.find("\n71\n2\n") != std::string::npos);
    CHECK(dxf.find("\n71\n6\n") != std::string::npos);
    io::Document back;
    REQUIRE(io::parse_dxf(dxf, back).ok);
    REQUIRE(back.texts.size() == 3);
    CHECK(back.texts[0].gen == 2);
    CHECK(back.texts[1].gen == 6);
    CHECK(back.texts[2].gen == 0);
    REQUIRE(back.attdefs.size() == 1);
    CHECK(back.attdefs[0].text.gen == 4);
}

TEST_CASE("#244 a drawing written before the flags still loads") {
    // A v53 file (what the Smooth constraint release wrote): a TEXT record with three
    // numbers after the style, no flags, and a constraint of kind 18.
    io::Document doc;
    Constraint smooth;
    smooth.kind = ConstraintKind::Smooth;
    smooth.refs = {{3, 1, true}, {4, 0, true}};
    doc.constraints.constraints = {smooth};
    io::DocText a;
    a.content = "old";
    a.width_factor = 0.8;
    doc.texts.push_back(a);
    std::string s = io::serialize_native(doc);
    const std::string head = "MUSACAD " + std::to_string(io::kFormatVersion);
    REQUIRE(s.rfind(head, 0) == 0);
    s.replace(0, head.size(), "MUSACAD 53");
    // v53 had no handles: drop the records that name them.
    for (const char* key : {"\nHANDSEED ", "\nHANDLES "}) {
        for (std::size_t h = s.find(key); h != std::string::npos; h = s.find(key)) {
            s.erase(h + 1, s.find('\n', h + 1) - h);
        }
    }
    // Drop the fourth number the new format adds.
    const std::size_t t = s.find("\nTEXT ");
    const std::size_t eol = s.find('\n', t + 1);
    std::string line = s.substr(t + 1, eol - t - 1);
    line.erase(line.find_last_of(' '));
    s.replace(t + 1, eol - t - 1, line);
    io::Document back;
    REQUIRE(io::parse_native(s, back).ok);
    REQUIRE(back.texts.size() == 1);
    CHECK(back.texts[0].gen == 0);
    CHECK(back.texts[0].width_factor == Approx(0.8));
    CHECK(back.constraints == doc.constraints);
    CHECK(back.format_version == 53);
}

TEST_CASE("#244 Properties shows a text's Backward and Upside down, and sets them") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddTextCommand{{0, 0}, 2.0, 0.0, 0, "Fab", 1});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.line_vertices.size() > 4; }));
    engine.submit(SelectAllCommand{});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.selection.size() == 1; }));
    const auto flag = [&](PropertyId id) {
        engine.consume_snapshot();
        for (const PropertyField& f : engine.snapshot().selection_summary.fields) {
            if (f.id == id) {
                return f.value.flag ? 1 : 0;
            }
        }
        return -1; // not listed
    };
    REQUIRE(flag(PropertyId::TextBackward) == 0);
    REQUIRE(flag(PropertyId::TextUpsideDown) == 0);
    SetPropertyCommand set;
    set.id = PropertyId::TextBackward;
    set.value.flag = true;
    set.group = 2;
    engine.submit(set);
    REQUIRE(wait_until(engine, [&](const auto&) { return flag(PropertyId::TextBackward) == 1; }));
    CHECK(flag(PropertyId::TextUpsideDown) == 0);
    // The drawn text follows: it now lies to the left of its insertion point.
    CHECK(wait_until(engine, [](const auto& s) {
        for (const Vec2& v : s.line_vertices) {
            if (v.x > 1e-6) {
                return false;
            }
        }
        return !s.line_vertices.empty();
    }));
    set.value.flag = false;
    set.group = 3;
    engine.submit(set);
    REQUIRE(wait_until(engine, [&](const auto&) { return flag(PropertyId::TextBackward) == 0; }));
    engine.stop();
}
