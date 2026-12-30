// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/live/client.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QLocalSocket>

#if defined(Q_OS_UNIX)
#include <sys/types.h>
#elif defined(Q_OS_WIN)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace musacad::live {

namespace {
bool process_exists(qint64 pid) {
#if defined(Q_OS_UNIX)
    return pid > 0 && (::kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM);
#elif defined(Q_OS_WIN)
    if (pid <= 0) {
        return false;
    }
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr) {
        return GetLastError() == ERROR_ACCESS_DENIED; // it runs, and is not ours to look at
    }
    DWORD status = 0;
    const bool running = GetExitCodeProcess(process, &status) != 0 && status == STILL_ACTIVE;
    CloseHandle(process);
    return running;
#else
    return pid > 0;
#endif
}
} // namespace

std::vector<Instance> find_instances(const QStringList& folders) {
    std::vector<Instance> found;
    for (const QString& folder : folders) {
        QString why;
        if (!QDir(folder).exists() || !folder_is_safe(folder, why)) {
            continue;
        }
        for (const QString& name : QDir(folder).entryList({QStringLiteral("*.json")}, QDir::Files)) {
            QFile f(QDir(folder).filePath(name));
            if (!f.open(QIODevice::ReadOnly) || f.size() > 64 * 1024) {
                continue;
            }
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            Instance i;
            i.pid = o.value("pid").toInteger();
            i.endpoint = o.value("endpoint").toString();
            i.version = o.value("version").toString();
            i.drawing = o.value("drawing").toString();
            i.started = o.value("started").toInteger();
            f.close();
            if (i.pid <= 0 || i.endpoint.isEmpty()) {
                continue;
            }
            if (!process_exists(i.pid)) {
                QFile::remove(QDir(folder).filePath(name));
#if defined(Q_OS_UNIX)
                QFile::remove(i.endpoint); // the socket; on Windows the endpoint is a pipe's name, not a file
#endif
                continue;
            }
            found.push_back(std::move(i));
        }
    }
    std::sort(found.begin(), found.end(), [](const Instance& a, const Instance& b) { return a.started > b.started; });
    return found;
}

Client::Client() = default;
Client::~Client() = default;

bool Client::connected() const { return socket_ && socket_->state() == QLocalSocket::ConnectedState; }

void Client::close() {
    if (socket_) {
        socket_->abort();
        socket_.reset();
    }
    buffer_.clear();
}

void Client::connect_endpoint(const QString& endpoint) {
    close();
    socket_ = std::make_unique<QLocalSocket>();
    socket_->connectToServer(endpoint);
    if (!socket_->waitForConnected(3000)) {
        const QString why = socket_->errorString();
        socket_.reset();
        throw rpc_error(code::kUnavailable, QStringLiteral("Musa CAD did not answer: %1").arg(why));
    }
}

void Client::connect_to(qint64 pid, const QStringList& folders) {
    const std::vector<Instance> all = find_instances(folders);
    for (const Instance& i : all) {
        if (pid != 0 && i.pid != pid) {
            continue;
        }
        try {
            connect_endpoint(i.endpoint);
            return;
        } catch (const RpcError&) {
            // the next one
        }
    }
    throw rpc_error(code::kUnavailable,
                    pid != 0 ? QStringLiteral("There is no Musa CAD with process number %1 that allows other programs.").arg(pid)
                             : QStringLiteral("No running Musa CAD allows other programs to use its drawings. Start Musa CAD, and in "
                                              "File > Options switch on \"Let other programs on this computer use the open "
                                              "drawings\" (or start it with MUSACAD_LIVE=1)."));
}

QJsonValue Client::call(const QString& method, const QJsonObject& params, int timeout_ms) {
    if (!connected()) {
        throw rpc_error(code::kUnavailable, QStringLiteral("Not connected to Musa CAD."));
    }
    const qint64 id = next_++;
    QJsonObject request{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}};
    if (!params.isEmpty()) {
        request["params"] = params;
    }
    socket_->write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    if (!socket_->waitForBytesWritten(10'000)) {
        close();
        throw rpc_error(code::kUnavailable, QStringLiteral("The connection to Musa CAD was lost."));
    }
    for (;;) {
        const qsizetype end = buffer_.indexOf('\n');
        if (end >= 0) {
            const QByteArray line = buffer_.left(end);
            buffer_.remove(0, end + 1);
            const QJsonObject answer = QJsonDocument::fromJson(line).object();
            if (answer.value("id").toInteger(-1) != id) {
                continue; // not for this call
            }
            if (answer.contains("error")) {
                const QJsonObject e = answer.value("error").toObject();
                RpcError error = rpc_error(e.value("code").toInt(code::kInternal), e.value("message").toString(), e.value("data").toObject());
                error.kind = e.value("data").toObject().value("kind").toString(error.kind);
                throw error;
            }
            return answer.value("result");
        }
        if (!socket_->waitForReadyRead(timeout_ms == 0 ? -1 : timeout_ms)) {
            const bool lost = socket_->state() != QLocalSocket::ConnectedState;
            close();
            throw rpc_error(code::kUnavailable, lost ? QStringLiteral("The connection to Musa CAD was lost.")
                                                     : QStringLiteral("Musa CAD did not answer in time."));
        }
        buffer_ += socket_->readAll();
    }
}

} // namespace musacad::live
