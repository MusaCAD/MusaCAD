// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The connection's methods, over a drawing file: what a program on the open drawing is told, and
// that an edit is all of it or none.

#include <filesystem>
#include <string>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStringList>
#include <catch2/catch_test_macros.hpp>

#include "../src/capi/mc_doc.hpp"
#include "musacad.h"
#include "musacad/core/command.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/live/service.hpp"

using namespace musacad::live;
namespace fs = std::filesystem;
namespace core = musacad::core;

namespace {

QJsonObject object_of(const char* json) { return QJsonDocument::fromJson(json).object(); }

QJsonObject run(Service& s, const char* method, const char* params = "{}") {
    return s.call(QString::fromLatin1(method), object_of(params)).toObject();
}
QJsonObject run(Service& s, const char* method, const QJsonObject& params) {
    return s.call(QString::fromLatin1(method), params).toObject();
}

RpcError failure(Service& s, const char* method, const char* params = "{}") {
    try {
        (void)s.call(QString::fromLatin1(method), object_of(params));
    } catch (const RpcError& e) {
        return e;
    }
    FAIL("it was expected to fail: " << method);
    return {};
}

} // namespace

TEST_CASE("hello says what the connection is") {
    FileBackend backend("");
    Service s(backend, true);
    const QJsonObject hello = run(s, "hello", R"({"api":"1.0"})");
    CHECK(hello["api"].toString() == "1.0");
    CHECK(hello["mode"].toString() == "file");
    CHECK(hello["can_change"].toBool());
    CHECK(failure(s, "hello", R"({"api":"2.0"})").code == code::kParams);
    CHECK(failure(s, "hello", R"({"api":"1.9"})").code == code::kParams);
    CHECK(failure(s, "no.such").code == code::kMethod);
}

TEST_CASE("an edit adds objects, and the answer names them") {
    FileBackend backend("");
    Service s(backend, true);
    const QJsonObject r = run(s, "edit", R"({"ops":[
        {"op":"layer","name":"CUT","color":16711680},
        {"op":"polyline","points":[[0,0],[100,0],[100,60],[0,60]],"closed":true,"layer":"CUT","as":"outline"},
        {"op":"circle","center":[50,30],"radius":12,"color":255,"as":"hole"},
        {"op":"text","position":[1,1],"text":"Plate","height":3}]})");
    CHECK(r["created"].toArray().size() == 3);
    const QString hole = r["ids"].toObject()["hole"].toString();
    REQUIRE(!hole.isEmpty());

    const QJsonObject got = run(s, "objects.get", QJsonObject{{"ids", QJsonArray{hole}}});
    const QJsonObject circle = got["objects"].toArray()[0].toObject();
    CHECK(circle["type"].toString() == "circle");
    CHECK(circle["radius"].toDouble() == 12.0);
    CHECK(circle["color"].toInt() == 255);

    const QJsonObject list = run(s, "objects.list", R"({"types":["polyline"]})");
    REQUIRE(list["objects"].toArray().size() == 1);
    const QJsonObject outline = list["objects"].toArray()[0].toObject();
    CHECK(outline["layer"].toString() == "CUT");
    CHECK(outline["closed"].toBool());
    CHECK(outline["length"].toDouble() == 320.0);
    CHECK(run(s, "drawing.info")["objects"].toInt() == 3);
    CHECK(run(s, "layers.list")["layers"].toArray().size() == 2);
}

TEST_CASE("changing an object gives it a new number, and says so") {
    FileBackend backend("");
    Service s(backend, true);
    const QJsonObject made = run(s, "edit", R"({"ops":[{"op":"line","start":[0,0],"end":[10,0],"as":"a"}]})");
    const QString a = made["ids"].toObject()["a"].toString();
    const QJsonObject moved = run(s, "edit", QJsonObject{{"ops", QJsonArray{QJsonObject{
                                                  {"op", "move"}, {"id", a}, {"delta", QJsonArray{5, 5}}}}}});
    const QString b = moved["results"].toArray()[0].toObject()["ids"].toArray()[0].toString();
    CHECK(b != a);
    CHECK(moved["replaced"].toObject()[a].toString() == b);
    CHECK(run(s, "drawing.info")["objects"].toInt() == 1);
    const QJsonObject line = run(s, "objects.list")["objects"].toArray()[0].toObject();
    CHECK(line["start"].toArray()[0].toDouble() == 5.0);
    CHECK(failure(s, "objects.get", R"({"ids":["x"]})").code == code::kParams);
}

TEST_CASE("an edit that fails changes nothing") {
    FileBackend backend("");
    Service s(backend, true);
    (void)run(s, "edit", R"({"ops":[{"op":"circle","center":[0,0],"radius":1}]})");
    const RpcError e = failure(s, "edit", R"({"ops":[
        {"op":"circle","center":[5,5],"radius":2},
        {"op":"line","start":[0,0],"end":[1,1],"layer":"NOPE"}]})");
    CHECK(e.code == code::kBadOp);
    CHECK(e.data["op"].toInt() == 1);
    CHECK(e.message.contains("NOPE"));
    CHECK(run(s, "drawing.info")["objects"].toInt() == 1);
    CHECK(failure(s, "edit", R"({"ops":[{"op":"erase","ids":["123456"]}]})").code == code::kBadOp);
    CHECK(failure(s, "edit", R"({"ops":[{"op":"wobble"}]})").code == code::kBadOp);
    CHECK(failure(s, "edit", R"({"ops":[{"op":"circle","center":[0,0]}]})").code == code::kBadOp);
}

TEST_CASE("later operations of an edit can name earlier results") {
    FileBackend backend("");
    Service s(backend, true);
    const QJsonObject r = run(s, "edit", R"({"ops":[
        {"op":"circle","center":[0,0],"radius":3,"as":"c"},
        {"op":"copy","id":"@c","delta":[10,0]},
        {"op":"move","id":"@c","delta":[0,10]},
        {"op":"erase","ids":["@c"]}]})");
    CHECK(r["created"].toArray().size() == 1);
    CHECK(run(s, "drawing.info")["objects"].toInt() == 1);
    CHECK(failure(s, "edit", R"({"ops":[{"op":"erase","ids":["@nothing"]}]})").code == code::kBadOp);
}

TEST_CASE("an edit can define a block without inserting it") {
    FileBackend backend("");
    Service s(backend, true);
    (void)run(s, "edit", R"({"ops":[
        {"op":"circle","center":[0,0],"radius":8,"as":"c"},
        {"op":"block","name":"ONLY","ids":["@c"]}]})");
    CHECK(run(s, "drawing.info")["objects"].toInt() == 0);
    CHECK(run(s, "blocks.list")["blocks"].toArray().size() == 1);
}

TEST_CASE("blocks with attributes") {
    FileBackend backend("");
    Service s(backend, true);
    (void)run(s, "edit", R"({"ops":[
        {"op":"circle","center":[0,0],"radius":8,"as":"c"},
        {"op":"attribute_definition","position":[-5,-1],"tag":"NO","as":"t"},
        {"op":"block","name":"TAG","ids":["@c","@t"]},
        {"op":"insert","name":"TAG","position":[10,20],"attributes":{"NO":"A7"},"as":"ref"}]})");
    const QJsonObject ref = run(s, "objects.list", R"({"types":["block reference"]})")["objects"].toArray()[0].toObject();
    CHECK(ref["name"].toString() == "TAG");
    CHECK(ref["attributes"].toObject()["NO"].toString() == "A7");
    const QJsonObject blocks = run(s, "blocks.list");
    REQUIRE(blocks["blocks"].toArray().size() == 1);
    CHECK(blocks["blocks"].toArray()[0].toObject()["references"].toInt() == 1);
    CHECK(blocks["blocks"].toArray()[0].toObject()["attributes"].toArray()[0].toString() == "NO");
}

TEST_CASE("a list is cut at its limit and goes on from the offset") {
    FileBackend backend("");
    Service s(backend, true);
    QJsonArray ops;
    for (int i = 0; i < 25; ++i) {
        ops.append(QJsonObject{{"op", "point"}, {"position", QJsonArray{i, 0}}});
    }
    (void)run(s, "edit", QJsonObject{{"ops", ops}});
    const QJsonObject first = run(s, "objects.list", R"({"limit":10})");
    CHECK(first["objects"].toArray().size() == 10);
    CHECK(first["more"].toBool());
    const QJsonObject last = run(s, "objects.list", R"({"limit":10,"offset":20})");
    CHECK(last["objects"].toArray().size() == 5);
    CHECK_FALSE(last["more"].toBool());
    const QJsonObject window = run(s, "objects.list", R"({"window":[3,-1,6,1]})");
    CHECK(window["objects"].toArray().size() == 4);
}

TEST_CASE("pages of a list, filtered or not, cover each object once") {
    FileBackend backend("");
    Service s(backend, true);
    QJsonArray ops;
    ops.append(QJsonObject{{"op", "layer"}, {"name", "A"}});
    ops.append(QJsonObject{{"op", "layer"}, {"name", "B"}});
    for (int i = 0; i < 40; ++i) {
        if (i % 3 == 0) {
            ops.append(QJsonObject{{"op", "circle"}, {"center", QJsonArray{i, 0}}, {"radius", 1}, {"layer", i % 2 ? "A" : "B"}});
        } else {
            ops.append(QJsonObject{{"op", "point"}, {"position", QJsonArray{i, 0}}, {"layer", i % 2 ? "A" : "B"}});
        }
    }
    (void)run(s, "edit", QJsonObject{{"ops", ops}});
    const auto paged = [&](QJsonObject filter, int limit) {
        QStringList ids;
        int offset = 0;
        for (;;) {
            QJsonObject params = filter;
            params["limit"] = limit;
            params["offset"] = offset;
            const QJsonObject page = run(s, "objects.list", params);
            for (const QJsonValue& v : page["objects"].toArray()) {
                ids << v.toObject()["id"].toString();
            }
            if (!page["more"].toBool()) {
                break;
            }
            offset = page["next_offset"].toInt();
        }
        return ids;
    };
    const QStringList all = paged({}, 7);
    CHECK(all.size() == 40);
    CHECK(QSet<QString>(all.begin(), all.end()).size() == 40);
    CHECK(all == paged({}, 1000));
    const QStringList circles = paged(QJsonObject{{"types", QJsonArray{"circle"}}}, 4);
    CHECK(circles.size() == 14);
    CHECK(circles == paged(QJsonObject{{"types", QJsonArray{"circle"}}}, 1000));
    const QStringList layer_a = paged(QJsonObject{{"layers", QJsonArray{"a"}}}, 3);
    CHECK(layer_a.size() == 20);
    CHECK(paged(QJsonObject{{"window", QJsonArray{10, -1, 19, 1}}}, 3).size() == 11);
    const QJsonObject beyond = run(s, "objects.list", R"({"offset":500})");
    CHECK(beyond["objects"].toArray().isEmpty());
    CHECK_FALSE(beyond["more"].toBool());
}

TEST_CASE("a read-only connection refuses changes and still reads") {
    FileBackend backend("");
    Service s(backend, false);
    CHECK(failure(s, "edit", R"({"ops":[]})").code == code::kReadOnly);
    CHECK(failure(s, "command.run", R"({"text":"LINE"})").code == code::kReadOnly);
    CHECK(failure(s, "drawing.save", R"({"path":"x.musa"})").code == code::kReadOnly);
    CHECK(run(s, "drawing.info")["objects"].toInt() == 0);
}

TEST_CASE("what only a window can do is unavailable on a file") {
    FileBackend backend("");
    Service s(backend, true);
    CHECK(failure(s, "command.run", R"({"text":"LINE"})").code == code::kUnavailable);
    CHECK(failure(s, "selection.get").code == code::kUnavailable);
    CHECK(failure(s, "view.zoom", R"({"mode":"extents"})").code == code::kUnavailable);
    CHECK(failure(s, "undo").code == code::kUnavailable);
}

TEST_CASE("one line in, one line out, and bad lines get an answer") {
    FileBackend backend("");
    Service s(backend, true);
    const auto ask = [&](const char* line) {
        QByteArray out;
        s.handle(line, [&](QByteArray a) { out = a; });
        return QJsonDocument::fromJson(out).object();
    };
    CHECK(ask(R"({"jsonrpc":"2.0","id":7,"method":"drawing.info"})")["result"].toObject()["objects"].toInt() == 0);
    CHECK(ask(R"({"jsonrpc":"2.0","id":"a","method":"nope"})")["error"].toObject()["code"].toInt() == code::kMethod);
    CHECK(ask(R"({"jsonrpc":"2.0","id":"a","method":"nope"})")["id"].toString() == "a");
    CHECK(ask("{not json")["error"].toObject()["code"].toInt() == code::kParse);
    CHECK(ask("[1,2]")["error"].toObject()["code"].toInt() == code::kRequest);
    CHECK(ask(R"({"id":1,"method":"hello"})")["error"].toObject()["code"].toInt() == code::kRequest);
    CHECK(ask(R"({"jsonrpc":"2.0","id":1,"method":"hello","params":[1]})")["error"].toObject()["code"].toInt() == code::kParams);
    QByteArray said = "not called";
    s.handle(R"({"jsonrpc":"2.0","method":"hello"})", [&](QByteArray a) { said = a; });
    CHECK(said.isEmpty()); // a notification gets no answer
}

TEST_CASE("a file is saved and opened again with what the connection put in it") {
    const fs::path dir = fs::temp_directory_path() / "musacad-live-save";
    fs::create_directories(dir);
    const std::string path = (dir / "plate.musa").string();
    {
        FileBackend backend("");
        Service s(backend, true);
        (void)run(s, "edit", R"({"ops":[{"op":"circle","center":[1,2],"radius":3}]})");
        CHECK(run(s, "drawings.list")["drawings"].toArray()[0].toObject()["dirty"].toBool());
        (void)failure(s, "drawing.save");
        (void)run(s, "drawing.save", QJsonObject{{"path", QString::fromStdString(path)}});
        CHECK_FALSE(run(s, "drawings.list")["drawings"].toArray()[0].toObject()["dirty"].toBool());
    }
    FileBackend again(path);
    Service s(again, false);
    CHECK(run(s, "drawing.info")["objects"].toInt() == 1);
    CHECK(run(s, "objects.list")["objects"].toArray()[0].toObject()["radius"].toDouble() == 3.0);
    fs::remove_all(dir);
    CHECK_THROWS_AS(FileBackend((dir / "missing.musa").string()), RpcError);
}

TEST_CASE("an edit says which locked layer it would have to change") {
    const DocPtr drawing = new_doc();
    REQUIRE(mc_add_layer(drawing.get(), "PARTS", 0xFF) == MC_OK);
    REQUIRE(mc_set_current_layer(drawing.get(), "PARTS") == MC_OK);
    const std::uint64_t circle = mc_add_circle(drawing.get(), 0, 0, 1);
    REQUIRE(circle != 0);
    core::Layer locked = drawing->store.layers()[1];
    locked.locked = true;
    REQUIRE(drawing->store.set_layer(1, locked));

    const QJsonArray move{QJsonObject{{"op", "move"}, {"id", id_text(circle)}, {"delta", QJsonArray{1, 1}}}};
    const EditOutcome moved = run_edit(*drawing, move, Limits{});
    CHECK(moved.changes.locked_layer == "PARTS");
    CHECK(moved.changes.erased.size() == 1);

    // New objects on the locked layer, and objects that are only read, do not need it unlocked.
    const DocPtr again = new_doc();
    REQUIRE(mc_add_layer(again.get(), "PARTS", 0xFF) == MC_OK);
    REQUIRE(again->store.set_layer(1, locked));
    const EditOutcome added = run_edit(*again, QJsonArray{QJsonObject{{"op", "point"}, {"position", QJsonArray{0, 0}}}}, Limits{});
    CHECK(added.changes.locked_layer.empty());
    CHECK(added.changes.erased.empty());
}

TEST_CASE("the engine counts what is sent to it, so a kept copy of the drawing can be told from a stale one") {
    core::GeometryEngine engine;
    const std::uint64_t before = engine.submitted_count();
    engine.submit(core::SetViewScaleCommand{1.0});
    engine.submit(core::SetViewScaleCommand{2.0});
    CHECK(engine.submitted_count() == before + 2);
}
