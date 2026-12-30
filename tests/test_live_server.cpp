// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The server over a real local socket: who may reach it, how messages are read, and the limits.

#include <sys/stat.h>

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <catch2/catch_test_macros.hpp>

#include "musacad/live/client.hpp"
#include "musacad/live/server.hpp"

using namespace musacad::live;

namespace {

QCoreApplication& app() {
    static int argc = 1;
    static char name[] = "test";
    static char* argv[] = {name, nullptr};
    static QCoreApplication a(argc, argv);
    return a;
}

/// Runs the event loop while `until` is false, for at most `ms`.
template <class F>
bool spin(F&& until, int ms = 5000) {
    app();
    QElapsedTimer t;
    t.start();
    while (!until() && t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return until();
}

/// A line sent to the socket and what comes back.
QJsonObject ask(QLocalSocket& s, const QByteArray& line) {
    s.write(line + '\n');
    QByteArray got;
    spin([&] {
        s.waitForReadyRead(1);
        got += s.readAll();
        return got.contains('\n');
    });
    return QJsonDocument::fromJson(got).object();
}

struct Running {
    QTemporaryDir dir;
    FileBackend backend{""};
    Server server;
    QString folder;
    explicit Running(bool can_change = true, Limits limits = {}) : server(backend, can_change, nullptr, limits) {
        app();
        folder = dir.filePath("musacad");
        QString error;
        REQUIRE(server.start(error, folder));
    }
};

} // namespace

TEST_CASE("the socket, its folder and the file that names it are the user's alone") {
    Running r;
    const auto mode = [](const QString& path) {
        struct stat st{};
        REQUIRE(::lstat(QFile::encodeName(path).constData(), &st) == 0);
        return st.st_mode & 0777;
    };
    CHECK(mode(r.folder) == 0700);
    CHECK(mode(r.server.socket_path()) == 0700);
    CHECK((mode(r.server.info_path()) & 077) == 0);
    QString why;
    CHECK(folder_is_safe(r.folder, why));
}

TEST_CASE("a folder that others can enter, or a link, is not used") {
    QTemporaryDir dir;
    const QString open = dir.filePath("open");
    QDir().mkpath(open);
    QFile::setPermissions(open, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner | QFileDevice::ReadOther | QFileDevice::ExeOther);
    QString why;
    CHECK_FALSE(folder_is_safe(open, why));
    CHECK(why.contains("other users"));

    const QString real = dir.filePath("real");
    QDir().mkpath(real);
    QFile::setPermissions(real, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    const QString link = dir.filePath("link");
    REQUIRE(QFile::link(real, link));
    CHECK_FALSE(folder_is_safe(link, why));

    FileBackend backend("");
    Server server(backend, true);
    QString error;
    CHECK_FALSE(server.start(error, open));
    CHECK_FALSE(server.listening());
    CHECK(error.contains("other users"));
}

TEST_CASE("a client finds the server by its file, and a file of one that is gone is removed") {
    Running r;
    const std::vector<Instance> found = find_instances({r.folder});
    REQUIRE(found.size() == 1);
    CHECK(found[0].pid == QCoreApplication::applicationPid());
    CHECK(found[0].endpoint == r.server.socket_path());

    QFile stale(QDir(r.folder).filePath("999999999.json"));
    REQUIRE(stale.open(QIODevice::WriteOnly));
    stale.write(R"({"pid":999999999,"endpoint":"/nonexistent/x.sock"})");
    stale.close();
    CHECK(find_instances({r.folder}).size() == 1);
    CHECK_FALSE(QFileInfo::exists(stale.fileName()));
}

TEST_CASE("one line in, one line out, over the socket") {
    Running r;
    QLocalSocket s;
    s.connectToServer(r.server.socket_path());
    REQUIRE(s.waitForConnected(2000));
    spin([&] { return r.server.clients() == 1; });
    const QJsonObject hello = ask(s, R"({"jsonrpc":"2.0","id":1,"method":"hello"})");
    CHECK(hello["result"].toObject()["api"].toString() == "1.0");
    CHECK(hello["id"].toInt() == 1);
    const QJsonObject edit = ask(s, R"({"jsonrpc":"2.0","id":2,"method":"edit","params":{"ops":[{"op":"circle","center":[0,0],"radius":5}]}})");
    CHECK(edit["result"].toObject()["created"].toArray().size() == 1);
    CHECK(ask(s, R"({"jsonrpc":"2.0","id":3,"method":"drawing.info"})")["result"].toObject()["objects"].toInt() == 1);
    CHECK(ask(s, "nonsense")["error"].toObject()["code"].toInt() == code::kParse);
    // Two requests in one write are answered in order.
    s.write("{\"jsonrpc\":\"2.0\",\"id\":10,\"method\":\"hello\"}\n{\"jsonrpc\":\"2.0\",\"id\":11,\"method\":\"hello\"}\n");
    QByteArray got;
    spin([&] {
        s.waitForReadyRead(1);
        got += s.readAll();
        return got.count('\n') == 2;
    });
    const QList<QByteArray> lines = got.split('\n');
    CHECK(QJsonDocument::fromJson(lines[0]).object()["id"].toInt() == 10);
    CHECK(QJsonDocument::fromJson(lines[1]).object()["id"].toInt() == 11);
}

TEST_CASE("the client class calls methods and gets their errors") {
    Running r;
    // The server lives in this thread and needs its event loop; the client waits for its answers
    // in a thread of its own, as the MCP server does in its own process.
    QJsonValue answer;
    std::optional<RpcError> error;
    std::atomic<bool> done{false};
    std::thread worker([&] {
        try {
            Client c;
            c.connect_to(0, {r.folder});
            answer = c.call("hello");
            (void)c.call("no.such.method");
        } catch (const RpcError& e) {
            error = e;
        }
        done = true;
    });
    spin([&] { return done.load(); });
    worker.join();
    CHECK(answer.toObject()["name"].toString() == "Musa CAD");
    REQUIRE(error.has_value());
    CHECK(error->code == code::kMethod);
    CHECK(error->kind == "method");
}

TEST_CASE("a message longer than the limit closes the connection") {
    Limits limits;
    limits.line_bytes = 200;
    Running r(true, limits);
    QLocalSocket s;
    s.connectToServer(r.server.socket_path());
    REQUIRE(s.waitForConnected(2000));
    s.write(QByteArray(500, 'x') + '\n');
    QByteArray got;
    spin([&] {
        s.waitForReadyRead(1);
        got += s.readAll();
        return s.state() != QLocalSocket::ConnectedState;
    });
    CHECK(QJsonDocument::fromJson(got.split('\n')[0]).object()["error"].toObject()["code"].toInt() == code::kTooLarge);
    CHECK(s.state() != QLocalSocket::ConnectedState);
}

TEST_CASE("more connections than the limit are closed at once") {
    Limits limits;
    limits.connections = 2;
    Running r(true, limits);
    std::vector<std::unique_ptr<QLocalSocket>> sockets;
    for (int i = 0; i < 3; ++i) {
        sockets.push_back(std::make_unique<QLocalSocket>());
        sockets.back()->connectToServer(r.server.socket_path());
        REQUIRE(sockets.back()->waitForConnected(2000));
        spin([&] { return false; }, 50);
    }
    spin([&] { return sockets[2]->state() != QLocalSocket::ConnectedState; });
    CHECK(r.server.clients() == 2);
    CHECK(sockets[0]->state() == QLocalSocket::ConnectedState);
    CHECK(sockets[2]->state() != QLocalSocket::ConnectedState);
}

TEST_CASE("too many requests in a second are told to wait") {
    Limits limits;
    limits.requests_per_second = 5;
    Running r(true, limits);
    QLocalSocket s;
    s.connectToServer(r.server.socket_path());
    REQUIRE(s.waitForConnected(2000));
    int limited = 0;
    for (int i = 1; i <= 12; ++i) {
        const QJsonObject a = ask(s, QByteArray(R"({"jsonrpc":"2.0","id":)") + QByteArray::number(i) + R"(,"method":"hello"})");
        if (a["error"].toObject()["code"].toInt() == code::kRateLimited) {
            ++limited;
            CHECK(a["error"].toObject()["data"].toObject()["retry_ms"].toInt() > 0);
        }
    }
    CHECK(limited >= 6);
}

TEST_CASE("a server that may not change the drawing says so over the socket") {
    Running r(false);
    QLocalSocket s;
    s.connectToServer(r.server.socket_path());
    REQUIRE(s.waitForConnected(2000));
    const QJsonObject a = ask(s, R"({"jsonrpc":"2.0","id":1,"method":"edit","params":{"ops":[]}})");
    CHECK(a["error"].toObject()["code"].toInt() == code::kReadOnly);
    CHECK(a["error"].toObject()["data"].toObject()["kind"].toString() == "read_only");
}

TEST_CASE("stopping removes the socket and the file") {
    Running r;
    const QString socket = r.server.socket_path();
    const QString info = r.server.info_path();
    CHECK(QFileInfo::exists(socket));
    CHECK(QFileInfo::exists(info));
    r.server.stop();
    CHECK_FALSE(QFileInfo::exists(socket));
    CHECK_FALSE(QFileInfo::exists(info));
}

#if defined(Q_OS_LINUX)
TEST_CASE("in a Flatpak the socket goes in the app's own runtime folder, and programs outside look there") {
    QTemporaryDir runtime; // made with rights for the user only, as a runtime folder is
    REQUIRE(runtime.isValid());
    const QByteArray old_runtime = qgetenv("XDG_RUNTIME_DIR");
    const QByteArray old_id = qgetenv("FLATPAK_ID");
    qputenv("XDG_RUNTIME_DIR", runtime.path().toUtf8());
    qunsetenv("FLATPAK_ID");
    CHECK(default_folder() == runtime.path() + "/musacad");
    qputenv("FLATPAK_ID", "org.musacad.MusaCAD");
    CHECK(default_folder() == runtime.path() + "/app/org.musacad.MusaCAD/musacad");
    CHECK(candidate_folders().contains(runtime.path() + "/app/org.musacad.MusaCAD/musacad"));
    CHECK(candidate_folders().contains(runtime.path() + "/musacad"));
    if (old_runtime.isNull()) {
        qunsetenv("XDG_RUNTIME_DIR");
    } else {
        qputenv("XDG_RUNTIME_DIR", old_runtime);
    }
    if (old_id.isNull()) {
        qunsetenv("FLATPAK_ID");
    } else {
        qputenv("FLATPAK_ID", old_id);
    }
}

TEST_CASE("a folder too deep for a socket's path is refused with a message that says so") {
    app();
    QTemporaryDir base;
    REQUIRE(base.isValid());
    const QString deep = base.path() + "/" + QString(120, QChar('d'));
    FileBackend backend("");
    Server server(backend, false);
    QString error;
    CHECK_FALSE(server.start(error, deep));
    CHECK(error.contains("too long"));
}
#endif
