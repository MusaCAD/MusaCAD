// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

// The server: a local socket (a named pipe on Windows) in a folder only the user can enter, one
// JSON message on each line, answered in order. No network. docs/LIVE.md says how a program finds it.

#include <memory>

#include <QObject>
#include <QString>
#include <QStringList>

#include "musacad/live/service.hpp"

class QLocalServer;

namespace musacad::live {

/// Where the sockets and the files that tell a program where they are are kept: one folder for
/// the user. It is made with rights for the user only, and not used when it is not theirs.
[[nodiscard]] QString default_folder();
/// The folders a program looks in, the one above first. (A Flatpak keeps its own.)
[[nodiscard]] QStringList candidate_folders();
/// Whether `folder` can be trusted: it is the user's own, a real folder, closed to others. Where
/// that is not so, `why` says it.
[[nodiscard]] bool folder_is_safe(const QString& folder, QString& why);

class Server final : public QObject {
    Q_OBJECT

public:
    Server(Backend& backend, bool can_change, QObject* parent = nullptr, Limits limits = {});
    ~Server() override;

    /// Starts listening. False, with the reason, when it cannot: the folder is not safe, or the
    /// socket cannot be made, or its rights are wider than the user's.
    bool start(QString& error, const QString& folder = default_folder());
    void stop();
    [[nodiscard]] bool listening() const;

    void set_can_change(bool on);
    /// What the file that tells programs about this one holds: the drawing in front.
    void set_drawing_name(const QString& name);
    [[nodiscard]] int clients() const;
    [[nodiscard]] QString socket_path() const;
    [[nodiscard]] QString info_path() const;

signals:
    void clients_changed(int count);

private:
    struct Connection;
    void accept();
    void read(Connection& c);
    void pump(Connection& c);
    void write_info();
    void closed(Connection* c);

    Backend& backend_;
    Service service_;
    Limits limits_;
    std::unique_ptr<QLocalServer> server_;
    std::vector<std::unique_ptr<Connection>> connections_;
    QString folder_;
    QString endpoint_;
    QString info_;
    QString drawing_;
    qint64 started_ = 0;
};

} // namespace musacad::live
