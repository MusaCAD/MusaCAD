// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// #62: SPELL's dictionary and the texts it checks, vertical text, and the fields that show an
// object's properties or a formula.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "musacad/core/command.hpp"
#include "musacad/core/entity_bounds.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/native_kernel_2d.hpp"
#include "musacad/core/object_fields.hpp"
#include "musacad/core/text/spell.hpp"
#include "musacad/core/text/text_codes.hpp"
#include "musacad/core/text/text_frame.hpp"
#include "musacad/core/text/text_run.hpp"

using namespace musacad::core;
using Catch::Approx;

namespace {
constexpr const char* kAff = R"(SET UTF-8
TRY esianrtolcdugmphbyfvkwz
PFX U Y 1
PFX U 0 un .
SFX S Y 2
SFX S y ies [^aeiou]y
SFX S 0 s [^y]
SFX D Y 1
SFX D 0 ed [^ey]
REP 1
REP f ph
)";
constexpr const char* kDic = "8\nvalve/S\nassembly/S\nbolt/SUD\ndraw\nwall/S\nphase/S\nthe\nParis\n";

template <class Pred>
bool wait_until(GeometryEngine& e, Pred pred) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        e.consume_snapshot();
        if (pred(e.snapshot())) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}
std::vector<SpellText> texts_of(GeometryEngine& e, SpellTextsCommand c) {
    static std::uint64_t id = 0;
    c.id = ++id;
    e.submit(c);
    REQUIRE(wait_until(e, [&](const auto& s) { return s.spell_id == c.id; }));
    return *e.snapshot().spell_texts;
}
AddTextCommand text_at(Vec2 pos, std::string content, std::uint64_t group) {
    AddTextCommand t;
    t.pos = pos;
    t.height = 2.5;
    t.content = std::move(content);
    t.group = group;
    return t;
}
} // namespace

TEST_CASE("#62 SPELL: a dictionary knows its words, the forms its rules make, and words added") {
    text::SpellDictionary d;
    REQUIRE(d.load(kAff, kDic));
    for (const char* good : {"valve", "valves", "Valve", "VALVES", "assemblies", "bolted", "unbolted", "Paris"}) {
        INFO(good);
        CHECK(d.correct(good));
    }
    for (const char* bad : {"vavle", "assemblys", "drawed", "unwall", "paris"}) {
        INFO(bad);
        CHECK_FALSE(d.correct(bad));
    }
    const auto first = [&](const char* w) {
        const std::vector<std::string> s = d.suggest(w);
        return s.empty() ? std::string() : s.front();
    };
    CHECK(first("vavle") == "valve");
    CHECK(first("Vavle") == "Valve");
    CHECK(first("VAVLE") == "VALVE");
    CHECK(first("fase") == "phase");
    d.add("Musa");
    CHECK(d.correct("Musa"));
    CHECK_FALSE(text::SpellDictionary().load(kAff, ""));
}

TEST_CASE("#62 SPELL: format codes, fields and numbers are not words") {
    const auto words = [](std::string_view s, bool multiline) {
        std::vector<std::string> out;
        for (const text::TextWord& w : text::spell_words(s, multiline)) {
            out.emplace_back(s.substr(w.begin, w.length));
        }
        return out;
    };
    using V = std::vector<std::string>;
    CHECK(words("BOLT M6x20 the wall", false) == V{"BOLT", "the", "wall"});
    CHECK(words("{\\fArial|b0;Bolt}\\Pwall", true) == V{"Bolt", "wall"});
    CHECK(words("on %<\\AcVar Date \\f \"MMMM\">% done", false) == V{"on", "done"});
}

TEST_CASE("#62 SPELL: one word of one text is changed, in one undo step") {
    GeometryEngine engine;
    engine.start();
    engine.submit(text_at({0, 0}, "vavle and vavle", 1));
    engine.submit(text_at({0, 10}, "vavle and vavle", 2));
    AddMTextCommand m;
    m.block.pos = {0, 20};
    m.block.height = 2.5;
    m.content = "\\LBolt\\l wal";
    m.group = 3;
    engine.submit(m);
    std::vector<SpellText> t = texts_of(engine, {});
    REQUIRE(t.size() == 3);
    const auto at = [&](double y) {
        return *std::find_if(t.begin(), t.end(), [&](const SpellText& x) { return x.lo.y > y - 4.0 && x.lo.y < y + 1.0; });
    };
    const SpellText second = at(10);
    SpellTextsCommand c;
    c.change = true;
    c.order = second.order;
    c.part = second.part;
    c.nth = 2;
    c.find = "vavle";
    c.replace = "valve";
    c.group = 4;
    t = texts_of(engine, c);
    REQUIRE(t.size() == 3);
    CHECK(at(10).content == "vavle and valve");
    CHECK(at(10).order == second.order);
    CHECK(at(0).content == "vavle and vavle");
    const auto multi = std::find_if(t.begin(), t.end(), [](const SpellText& x) { return x.multiline; });
    REQUIRE(multi != t.end());
    CHECK(multi->content == "\\LBolt\\l wal");
    engine.submit(UndoLastGroupCommand{});
    t = texts_of(engine, {});
    CHECK(at(10).content == "vavle and vavle");
    engine.stop();
}

TEST_CASE("#62 vertical text: the letters stand one below the other, upright and centred") {
    GeometryStore store;
    TextStyle v;
    v.name = "Down";
    v.vertical = true;
    const std::uint16_t style = store.add_text_style(v);
    const double down = 1.5 * std::numbers::pi;
    const EntityHandle h = store.add_text({10, 50}, 2.0, down, 0, "HIH");
    TextData t = *store.text(h);
    t.style = style;
    const text::TextFrame f = text::frame_of(store, t);
    REQUIRE(f.vertical);
    CHECK(f.advance == Approx((2 * text::kVerticalPitch + 1) * 2.0));
    text::TextRunGeometry run;
    text::text_run_geometry("HIH", f.origin, f.height, f.rotation, text::Justify::Left, "", nullptr, &v, false, run);
    REQUIRE_FALSE(run.segments.empty());
    Vec2 lo = run.segments.front();
    Vec2 hi = lo;
    for (const Vec2& p : run.segments) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    CHECK(hi.y == Approx(50.0).margin(1e-6));
    CHECK(lo.y == Approx(50.0 - f.advance).margin(1e-6));
    CHECK((lo.x + hi.x) * 0.5 == Approx(10.0).margin(0.4));
    CHECK(hi.x - lo.x < 3.0); // one letter wide
    Vec2 box[4];
    f.corners(box);
    CHECK(box[2].y == Approx(50.0 - f.advance));
    // The style is kept in the drawing and in DXF.
    io::Document doc;
    doc.text_styles = {TextStyle{}, v};
    io::Document back;
    REQUIRE(io::parse_native(io::serialize_native(doc), back).ok);
    REQUIRE(back.text_styles.size() == 2);
    CHECK(back.text_styles[1].vertical);
    io::Document dxf;
    REQUIRE(io::parse_dxf(io::serialize_dxf(doc), dxf).ok);
    const auto same = std::find_if(dxf.text_styles.begin(), dxf.text_styles.end(),
                                   [](const TextStyle& s) { return s.name == "Down"; });
    REQUIRE(same != dxf.text_styles.end());
    CHECK(same->vertical);
}

TEST_CASE("#62 FIELD: formulas and number formats") {
    text::set_field_context({});
    CHECK(text::formula_value("(120+35)*2") == 310.0);
    CHECK(text::formula_value("-2^2") == -4.0);
    CHECK_FALSE(text::formula_value("2*(3").has_value());
    CHECK_FALSE(text::formula_value("1/0").has_value());
    CHECK(text::expand_fields("%<\\AcExpr (120+35)*2 \\f \"%lu2%pr1\">%") == "310.0");
    CHECK(text::expand_fields("%<\\AcExpr (1234567) \\f \"%lu2%pr2%th44\">%") == "1,234,567.00");
    CHECK(text::expand_fields("%<\\AcExpr (2500) \\f \"%lu2%pr2%ct8[0.001]%ps[, m]\">%") == "2.50 m");
    CHECK(text::expand_fields("%<\\AcExpr (2*) >%") == "####");
}

TEST_CASE("#62 FIELD: an object's property follows the object, and is kept in the drawing") {
    GeometryEngine engine;
    engine.start();
    engine.submit(AddLayerCommand{Layer{"Holes"}});
    engine.submit(SetCurrentLayerCommand{1});
    engine.submit(AddCircleCommand{{0, 0}, 10.0, 1});
    engine.submit(FieldObjectCommand{{10, 0}, 0.5});
    REQUIRE(wait_until(engine, [](const auto& s) { return s.field_object != nullptr; }));
    const std::shared_ptr<const FieldObject> object = engine.snapshot().field_object;
    CHECK(object->kind == "Circle");
    REQUIRE(object->id != 0);
    const std::string id = std::to_string(object->id);
    const std::string area = "%<\\AcObjProp Object(%<\\_ObjId " + id + ">%).Area \\f \"%lu2%pr2\">%";
    const std::string twice = "%<\\AcExpr (2*%<\\AcObjProp Object(%<\\_ObjId " + id + ">%).Radius>%) \\f \"%lu2%pr1\">%";
    engine.submit(text_at({30, 0}, area, 2));
    const auto shows = [&](const std::string& code, const std::string& want) {
        return wait_until(engine, [&](const auto&) { return text::expand_fields(code) == want; });
    };
    CHECK(shows(area, "314.16"));
    CHECK(shows(twice, "20.0"));
    // The circle made larger, then the change undone.
    engine.submit(SelectPickCommand{{10, 0}, 0.5});
    ScaleSelectionCommand s;
    s.base = {0, 0};
    s.factor = 2.0;
    s.group = 3;
    engine.submit(s);
    CHECK(shows(area, "1256.64"));
    engine.submit(UndoLastGroupCommand{});
    CHECK(shows(area, "314.16"));
    // Everything undone and redone: still the same circle to the field.
    engine.submit(UndoLastGroupCommand{});
    engine.submit(UndoLastGroupCommand{});
    CHECK(shows(area, "####"));
    engine.submit(SetCurrentLayerCommand{0});
    engine.submit(RedoLastGroupCommand{});
    CHECK(shows(area, "314.16"));
    CHECK(text::expand_fields("%<\\AcObjProp Object(%<\\_ObjId " + id + ">%).Layer>%") == "Holes");
    engine.stop();
}

TEST_CASE("#62 FIELD: the object's number is in the file, and a file without one is as before") {
    io::Document doc;
    io::DocCircle c;
    c.center = {0, 0};
    c.radius = 1.0;
    doc.circles.push_back(c);
    CHECK(io::serialize_native(doc).find("XPROPS") == std::string::npos);
    doc.circles[0].props.field_id = 77;
    io::Document back;
    REQUIRE(io::parse_native(io::serialize_native(doc), back).ok);
    REQUIRE(back.circles.size() == 1);
    CHECK(back.circles[0].props.field_id == 77);
}

TEST_CASE("#62 FIELD: an object is given a number nothing else has") {
    GeometryStore store;
    std::vector<EntityHandle> objects{store.add_line({0, 0}, {1, 0}), store.add_line({0, 1}, {1, 1})};
    EntityProps first = *store.props(objects[0]);
    first.field_id = 500;
    store.set_props(objects[0], first);
    BlockDef door;
    door.name = "DOOR";
    door.content.lines.emplace_back();
    door.content.lines.back().props.field_id = 600;
    store.add_block(door);
    // Every number was given but four: one the line has, one an object in the block has, and
    // one no object has any more but a text still names.
    objects.push_back(store.add_text({0, 0}, 1.0, 0.0, 0, "%<\\AcObjProp Object(%<\\_ObjId 700>%).Area>%"));
    std::set<std::uint16_t> given;
    for (std::uint32_t id = 1; id <= 0xFFFF; ++id) {
        if (id != 500 && id != 600 && id != 700 && id != 800) {
            given.insert(static_cast<std::uint16_t>(id));
        }
    }
    CHECK(text::free_object_number(store, objects, given) == 800);
    CHECK(given.contains(800));
    CHECK(text::free_object_number(store, objects, given) == 0);
}
