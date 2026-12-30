// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The MCP server: the messages an AI tool sends, answered over a drawing file.

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <catch2/catch_test_macros.hpp>

#include "musacad/live/mcp.hpp"

using namespace musacad::live;

namespace {

QJsonObject send(Caller& caller, const McpOptions& options, const QJsonObject& message) {
    return QJsonDocument::fromJson(mcp_handle(caller, options, QJsonDocument(message).toJson(QJsonDocument::Compact))).object();
}

QJsonObject request(int id, const char* method, const QJsonObject& params = {}) {
    return {{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}};
}

QJsonObject call(Caller& c, const McpOptions& o, const char* tool, const QJsonObject& arguments = {}) {
    return send(c, o, request(1, "tools/call", {{"name", tool}, {"arguments", arguments}}))["result"].toObject();
}

} // namespace

TEST_CASE("initialize answers with the protocol version it shares and what it offers") {
    FileCaller caller("", true);
    const McpOptions options;
    QJsonObject r = send(caller, options, request(1, "initialize", {{"protocolVersion", "2025-06-18"}}))["result"].toObject();
    CHECK(r["protocolVersion"].toString() == "2025-06-18");
    CHECK(r["serverInfo"].toObject()["name"].toString() == "musacad");
    CHECK(r["capabilities"].toObject().contains("tools"));
    CHECK(r["capabilities"].toObject().contains("resources"));
    CHECK_FALSE(r["instructions"].toString().isEmpty());
    r = send(caller, options, request(2, "initialize", {{"protocolVersion", "2024-11-05"}}))["result"].toObject();
    CHECK(r["protocolVersion"].toString() == "2024-11-05");
    r = send(caller, options, request(3, "initialize", {{"protocolVersion", "1999-01-01"}}))["result"].toObject();
    CHECK(r["protocolVersion"].toString() == "2025-06-18"); // the newest it has: the client decides
    CHECK(mcp_handle(caller, options, R"({"jsonrpc":"2.0","method":"notifications/initialized"})").isEmpty());
    CHECK(send(caller, options, request(4, "ping"))["result"].toObject().isEmpty());
    CHECK(send(caller, options, request(5, "nope"))["error"].toObject()["code"].toInt() == -32601);
}

TEST_CASE("every tool has a name, a description and a schema of an object") {
    const QJsonArray tools = mcp_tools({});
    CHECK(tools.size() >= 15);
    QStringList names;
    for (const QJsonValue& v : tools) {
        const QJsonObject t = v.toObject();
        names << t["name"].toString();
        CHECK(t["name"].toString().startsWith("musacad_"));
        CHECK_FALSE(t["description"].toString().isEmpty());
        CHECK(t["inputSchema"].toObject()["type"].toString() == "object");
        CHECK(t["annotations"].toObject().contains("readOnlyHint"));
    }
    CHECK(names.removeDuplicates() == 0);
    for (const char* wanted : {"musacad_edit", "musacad_list_objects", "musacad_run_command", "musacad_save"}) {
        CHECK(names.contains(wanted));
    }
}

TEST_CASE("read only leaves out every tool that changes something") {
    McpOptions options;
    options.read_only = true;
    const QJsonArray tools = mcp_tools(options);
    CHECK(tools.size() < mcp_tools({}).size());
    for (const QJsonValue& v : tools) {
        CHECK(v.toObject()["annotations"].toObject()["readOnlyHint"].toBool());
    }
    FileCaller caller("", false);
    const QJsonObject r = call(caller, options, "musacad_edit", {{"ops", QJsonArray{}}});
    CHECK(r["isError"].toBool());
}

TEST_CASE("a tool call draws, and the answer is both text and structure") {
    FileCaller caller("", true);
    const McpOptions options;
    const QJsonObject made = call(caller, options, "musacad_edit",
                                  {{"ops", QJsonArray{QJsonObject{{"op", "circle"}, {"center", QJsonArray{1, 2}}, {"radius", 3}, {"as", "c"}}}}});
    CHECK_FALSE(made["isError"].toBool());
    CHECK(made["structuredContent"].toObject()["created"].toArray().size() == 1);
    CHECK(QJsonDocument::fromJson(made["content"].toArray()[0].toObject()["text"].toString().toUtf8()).object().contains("created"));
    const QJsonObject listed = call(caller, options, "musacad_list_objects");
    CHECK(listed["structuredContent"].toObject()["objects"].toArray()[0].toObject()["radius"].toDouble() == 3.0);
    CHECK(call(caller, options, "musacad_drawing_info")["structuredContent"].toObject()["objects"].toInt() == 1);
}

TEST_CASE("an error is a result the model can read, not a protocol error") {
    FileCaller caller("", true);
    const McpOptions options;
    const QJsonObject r = call(caller, options, "musacad_edit", {{"ops", QJsonArray{QJsonObject{{"op", "circle"}}}}});
    CHECK(r["isError"].toBool());
    CHECK(r["content"].toArray()[0].toObject()["text"].toString().contains("Operation 0"));
    CHECK(call(caller, options, "musacad_run_command", {{"text", "LINE"}})["isError"].toBool());
    const QJsonObject unknown = send(caller, options, request(1, "tools/call", {{"name", "musacad_nope"}}));
    CHECK(unknown["error"].toObject()["code"].toInt() == -32602);
}

TEST_CASE("a list is cut at 200 objects unless more are asked for") {
    FileCaller caller("", true);
    const McpOptions options;
    QJsonArray ops;
    for (int i = 0; i < 250; ++i) {
        ops.append(QJsonObject{{"op", "point"}, {"position", QJsonArray{i, 0}}});
    }
    (void)call(caller, options, "musacad_edit", {{"ops", ops}});
    const QJsonObject first = call(caller, options, "musacad_list_objects")["structuredContent"].toObject();
    CHECK(first["objects"].toArray().size() == 200);
    CHECK(first["more"].toBool());
    CHECK(call(caller, options, "musacad_list_objects", {{"limit", 300}})["structuredContent"].toObject()["objects"].toArray().size() == 250);
}

TEST_CASE("resources are the drawing, its layers and its blocks") {
    FileCaller caller("", true);
    const McpOptions options;
    const QJsonArray list = send(caller, options, request(1, "resources/list"))["result"].toObject()["resources"].toArray();
    CHECK(list.size() == 3);
    const QJsonObject layers = send(caller, options, request(2, "resources/read", {{"uri", "musacad://layers"}}))["result"].toObject();
    const QJsonObject body = QJsonDocument::fromJson(layers["contents"].toArray()[0].toObject()["text"].toString().toUtf8()).object();
    CHECK(body["layers"].toArray()[0].toObject()["name"].toString() == "0");
    CHECK(send(caller, options, request(3, "resources/read", {{"uri", "musacad://x"}})).contains("error"));
}

TEST_CASE("a connection that is not there is an error that says what to do") {
    RemoteCaller caller(0, {"/nonexistent-folder-for-the-test"});
    const McpOptions options;
    const QJsonObject r = call(caller, options, "musacad_drawing_info");
    CHECK(r["isError"].toBool());
    CHECK(r["content"].toArray()[0].toObject()["text"].toString().contains("Options"));
}
