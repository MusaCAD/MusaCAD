// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/live/server.hpp"

#include <algorithm>
#include <deque>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>

#include "musacad.h"

#if defined(Q_OS_UNIX)
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace musacad::live {

QString default_folder() {
#if defined(Q_OS_WIN)
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/MusaCAD/live");
#elif defined(Q_OS_MACOS)
    // macOS has no runtime folder. The temporary folder is the user's own (TMPDIR, closed to
    // other users) and is short enough for a socket's path.
    return QDir::tempPath() + QStringLiteral("/musacad-%1").arg(static_cast<qulonglong>(::geteuid()));
#else
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    const QString flatpak = qEnvironmentVariable("FLATPAK_ID");
    if (!runtime.isEmpty()) {
        // In the Flatpak, $XDG_RUNTIME_DIR/app/$FLATPAK_ID is the one runtime folder that a
        // program outside the sandbox sees too; the rest of $XDG_RUNTIME_DIR is the sandbox's own.
        return runtime + (flatpak.isEmpty() ? QStringLiteral("/musacad") : QStringLiteral("/app/%1/musacad").arg(flatpak));
    }
    return QDir::tempPath() + QStringLiteral("/musacad-%1").arg(static_cast<qulonglong>(::geteuid()));
#endif
}

QStringList candidate_folders() {
    QStringList folders{default_folder()};
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (!runtime.isEmpty()) { // a program outside the sandbox looks in the one a Flatpak has
        folders << runtime + QStringLiteral("/musacad") << runtime + QStringLiteral("/app/org.musacad.MusaCAD/musacad");
    }
#endif
#if !defined(Q_OS_WIN)
    folders << QDir::tempPath() + QStringLiteral("/musacad-%1").arg(static_cast<qulonglong>(::geteuid()));
#endif
    folders.removeDuplicates();
    return folders;
}

bool folder_is_safe(const QString& folder, QString& why) {
#if defined(Q_OS_UNIX)
    struct stat st{};
    if (::lstat(QFile::encodeName(folder).constData(), &st) != 0) {
        why = QStringLiteral("%1 cannot be looked at.").arg(folder);
        return false;
    }
    if (!S_ISDIR(st.st_mode)) {
        why = QStringLiteral("%1 is not a folder of its own (a link, or a file).").arg(folder);
        return false;
    }
    if (st.st_uid != ::geteuid()) {
        why = QStringLiteral("%1 belongs to another user.").arg(folder);
        return false;
    }
    if ((st.st_mode & 077) != 0) {
        why = QStringLiteral("%1 can be entered by other users.").arg(folder);
        return false;
    }
    return true;
#else
    why.clear();
    return QFileInfo(folder).isDir(); // the user's own folder: its rights are the user's
#endif
}

namespace {
constexpr int kLongestPartial = 60'000; // ms a half-sent message may wait
constexpr int kMostPending = 64;        // messages waiting for their turn
} // namespace

struct Server::Connection {
    QPointer<QLocalSocket> socket;
    QByteArray buffer;
    std::deque<QByteArray> queue;
    bool busy = false;
    QElapsedTimer window;
    int in_window = 0;
    QTimer partial;
};

Server::Server(Backend& backend, bool can_change, QObject* parent, Limits limits)
    : QObject(parent), backend_(backend), service_(backend, can_change, limits), limits_(limits) {}

Server::~Server() { stop(); }

bool Server::listening() const { return server_ && server_->isListening(); }
int Server::clients() const { return static_cast<int>(connections_.size()); }
QString Server::socket_path() const { return endpoint_; }
QString Server::info_path() const { return info_; }

void Server::set_can_change(bool on) { service_.set_can_change(on); }

void Server::set_drawing_name(const QString& name) {
    if (name != drawing_) {
        drawing_ = name;
        if (listening()) {
            write_info();
        }
    }
}

bool Server::start(QString& error, const QString& folder) {
    stop();
    folder_ = folder;
#if defined(Q_OS_UNIX)
    if (!QFileInfo::exists(folder)) {
        if (!QDir().mkpath(folder)) {
            error = QStringLiteral("%1 could not be made.").arg(folder);
            return false;
        }
        QFile::setPermissions(folder, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }
    if (!folder_is_safe(folder, error)) {
        return false;
    }
    endpoint_ = QDir(folder).filePath(QStringLiteral("%1.sock").arg(QCoreApplication::applicationPid()));
    if (static_cast<std::size_t>(QFile::encodeName(endpoint_).size()) >= sizeof(sockaddr_un::sun_path)) {
        error = QStringLiteral("The path of the socket is too long (%1). Set TMPDIR or XDG_RUNTIME_DIR to a shorter folder.").arg(endpoint_);
        return false;
    }
    QLocalServer::removeServer(endpoint_); // left over by a program with this number that did not end well
#else
    QDir().mkpath(folder);
    endpoint_ = QStringLiteral("musacad-live-%1").arg(QCoreApplication::applicationPid());
#endif
    server_ = std::make_unique<QLocalServer>();
    server_->setSocketOptions(QLocalServer::UserAccessOption);
    server_->setMaxPendingConnections(limits_.connections);
    connect(server_.get(), &QLocalServer::newConnection, this, [this] { accept(); });
    if (!server_->listen(endpoint_)) {
        error = QStringLiteral("The connection could not be opened: %1").arg(server_->errorString());
        server_.reset();
        return false;
    }
#if defined(Q_OS_UNIX)
    const QFileDevice::Permissions wide = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup |
                                          QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
    if (QFileInfo(server_->fullServerName()).permissions() & wide) {
        error = QStringLiteral("The socket can be used by other users. It was not opened.");
        server_->close();
        server_.reset();
        return false;
    }
#endif
    started_ = QDateTime::currentSecsSinceEpoch();
    info_ = QDir(folder).filePath(QStringLiteral("%1.json").arg(QCoreApplication::applicationPid()));
    write_info();
    return true;
}

void Server::write_info() {
    QJsonObject o;
    o["pid"] = static_cast<qint64>(QCoreApplication::applicationPid());
    o["endpoint"] = endpoint_;
    o["version"] = QString::fromUtf8(mc_version());
    o["api"] = kApiVersion;
    o["started"] = started_;
    o["drawing"] = drawing_;
    QSaveFile f(info_);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        (void)f.commit();
        QFile::setPermissions(info_, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }
}

void Server::stop() {
    if (!server_) {
        return;
    }
    for (const auto& c : connections_) {
        if (c->socket) {
            c->socket->abort();
        }
    }
    connections_.clear();
    server_->close();
    server_.reset();
    QFile::remove(info_);
    emit clients_changed(0);
}

void Server::accept() {
    while (QLocalSocket* socket = server_->nextPendingConnection()) {
        if (static_cast<int>(connections_.size()) >= limits_.connections) {
            socket->abort();
            socket->deleteLater();
            continue;
        }
        auto c = std::make_unique<Connection>();
        c->socket = socket;
        c->window.start();
        c->partial.setSingleShot(true);
        c->partial.setInterval(kLongestPartial);
        Connection* raw = c.get();
        socket->setParent(this);
        connect(socket, &QLocalSocket::readyRead, this, [this, raw] { read(*raw); });
        connect(socket, &QLocalSocket::disconnected, this, [this, raw] { closed(raw); });
        connect(&c->partial, &QTimer::timeout, this, [raw] {
            if (raw->socket) {
                raw->socket->abort();
            }
        });
        connections_.push_back(std::move(c));
        emit clients_changed(clients());
    }
}

void Server::closed(Connection* c) {
    const auto it = std::find_if(connections_.begin(), connections_.end(), [&](const auto& p) { return p.get() == c; });
    if (it == connections_.end()) {
        return;
    }
    if ((*it)->busy) { // a command that was running for it
        try {
            backend_.cancel_command();
        } catch (...) {
        }
    }
    QLocalSocket* socket = (*it)->socket;
    // The Connection stays until its pending reply finds the socket gone.
    QTimer::singleShot(0, this, [this, c] {
        std::erase_if(connections_, [&](const auto& p) { return p.get() == c; });
        emit clients_changed(clients());
    });
    if (socket != nullptr) {
        socket->deleteLater();
    }
}

void Server::read(Connection& c) {
    if (!c.socket) {
        return;
    }
    c.buffer += c.socket->readAll();
    for (;;) {
        const qsizetype end = c.buffer.indexOf('\n');
        if (end < 0) {
            break;
        }
        QByteArray line = c.buffer.left(end);
        c.buffer.remove(0, end + 1);
        if (static_cast<std::size_t>(line.size()) > limits_.line_bytes) {
            c.buffer.clear();
            const RpcError e = rpc_error(code::kTooLarge, QStringLiteral("A message can be %1 bytes at most.").arg(limits_.line_bytes));
            c.socket->write(QJsonDocument(QJsonObject{{"jsonrpc", "2.0"}, {"id", QJsonValue::Null},
                                                      {"error", QJsonObject{{"code", e.code}, {"message", e.message}, {"data", QJsonObject{{"kind", e.kind}}}}}})
                                .toJson(QJsonDocument::Compact) + '\n');
            c.socket->disconnectFromServer();
            return;
        }
        if (line.trimmed().isEmpty()) {
            continue;
        }
        if (static_cast<int>(c.queue.size()) >= kMostPending) {
            c.socket->abort();
            return;
        }
        c.queue.push_back(std::move(line));
    }
    if (static_cast<std::size_t>(c.buffer.size()) > limits_.line_bytes) { // too long, and no end in sight
        const RpcError e = rpc_error(code::kTooLarge, QStringLiteral("A message can be %1 bytes at most.").arg(limits_.line_bytes));
        c.socket->write(QJsonDocument(QJsonObject{{"jsonrpc", "2.0"}, {"id", QJsonValue::Null},
                                                  {"error", QJsonObject{{"code", e.code}, {"message", e.message}, {"data", QJsonObject{{"kind", e.kind}}}}}})
                            .toJson(QJsonDocument::Compact) + '\n');
        c.socket->disconnectFromServer();
        return;
    }
    if (c.buffer.isEmpty()) {
        c.partial.stop();
    } else if (!c.partial.isActive()) {
        c.partial.start();
    }
    pump(c);
}

void Server::pump(Connection& c) {
    if (c.busy || c.queue.empty() || !c.socket) {
        return;
    }
    c.busy = true;
    Connection* raw = &c;
    // One message for each turn of the event loop: the window is painted and typed in between.
    QTimer::singleShot(0, this, [this, raw] {
        const auto it = std::find_if(connections_.begin(), connections_.end(), [&](const auto& p) { return p.get() == raw; });
        if (it == connections_.end() || raw->queue.empty()) {
            return;
        }
        const QByteArray line = raw->queue.front();
        raw->queue.pop_front();
        const auto reply = [this, raw](QByteArray answer) {
            const auto found = std::find_if(connections_.begin(), connections_.end(), [&](const auto& p) { return p.get() == raw; });
            if (found == connections_.end()) {
                return;
            }
            if (!answer.isEmpty() && raw->socket && raw->socket->state() == QLocalSocket::ConnectedState) {
                raw->socket->write(answer + '\n');
            }
            raw->busy = false;
            pump(*raw);
        };
        if (raw->window.elapsed() >= 1000) {
            raw->window.restart();
            raw->in_window = 0;
        }
        if (++raw->in_window > limits_.requests_per_second) {
            const int wait = static_cast<int>(std::max<qint64>(1, 1000 - raw->window.elapsed()));
            const RpcError e = rpc_error(code::kRateLimited, QStringLiteral("Too many requests. Wait %1 ms.").arg(wait), QJsonObject{{"retry_ms", wait}});
            // The id is whatever the request had.
            const QJsonValue id = QJsonDocument::fromJson(line).object().value("id");
            reply(QJsonDocument(QJsonObject{{"jsonrpc", "2.0"}, {"id", id.isUndefined() ? QJsonValue(QJsonValue::Null) : id},
                                            {"error", QJsonObject{{"code", e.code}, {"message", e.message},
                                                                  {"data", QJsonObject{{"kind", e.kind}, {"retry_ms", wait}}}}}})
                      .toJson(QJsonDocument::Compact));
            return;
        }
        service_.handle(line, reply);
    });
}

} // namespace musacad::live
