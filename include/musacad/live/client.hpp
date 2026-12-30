// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

// A program's side of the connection, in C++: finds the Musa CAD that runs and calls its
// methods, one at a time, waiting for each answer. `musacad --mcp` is built on it.

#include <memory>
#include <vector>

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

#include "musacad/live/server.hpp"
#include "musacad/live/service.hpp"

class QLocalSocket;

namespace musacad::live {

struct Instance {
    qint64 pid = 0;
    QString endpoint;
    QString version;
    QString drawing; ///< the one in front when it started or changed last
    qint64 started = 0;
};

/// The Musa CAD programs that are running for this user and have the connection on, the newest
/// first. A file left by one that is gone is removed. A folder that is not the user's own is not read.
[[nodiscard]] std::vector<Instance> find_instances(const QStringList& folders = candidate_folders());

class Client {
public:
    Client();
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    /// Throws RpcError (kUnavailable) when it cannot. `pid` 0: the newest.
    void connect_to(qint64 pid = 0, const QStringList& folders = candidate_folders());
    void connect_endpoint(const QString& endpoint);
    [[nodiscard]] bool connected() const;
    void close();
    /// Throws RpcError: the server's, or kUnavailable when the connection is lost. `timeout_ms` 0
    /// is as long as it takes.
    QJsonValue call(const QString& method, const QJsonObject& params = {}, int timeout_ms = 120'000);

private:
    std::unique_ptr<QLocalSocket> socket_;
    QByteArray buffer_;
    qint64 next_ = 1;
};

} // namespace musacad::live
