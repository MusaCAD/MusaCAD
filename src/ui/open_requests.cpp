// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/open_requests.hpp"

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace musacad::ui {

namespace {
constexpr quint32 kHello = 0x4D555341; // "MUSA"
constexpr int kWaitMs = 1000;
} // namespace

QString OpenRequests::default_name() {
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    // The user's own runtime folder. A Flatpak has one that all its windows share.
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    const QString app = qEnvironmentVariable("FLATPAK_ID");
    return runtime + (app.isEmpty() ? QStringLiteral("/musacad-open") : QStringLiteral("/app/%1/musacad-open").arg(app));
#else
    return QStringLiteral("musacad-open-") + QString::fromLatin1(QDir::home().dirName().toUtf8().toHex());
#endif
}

OpenRequests::OpenRequests(std::function<bool(const QStringList&)> open, const QString& name)
    : open_(std::move(open)), server_(std::make_unique<QLocalServer>()) {
    server_->setSocketOptions(QLocalServer::UserAccessOption);
    QObject::connect(server_.get(), &QLocalServer::newConnection, server_.get(), [this] { answer(); });
    // Another window that has the name keeps it. Ask first: on Unix listen() takes the name over
    // without an error, and then nobody would answer once this window closes.
    QLocalSocket probe;
    probe.connectToServer(name);
    if (!probe.waitForConnected(kWaitMs)) {
        QLocalServer::removeServer(name); // left over from a crash
        (void)server_->listen(name);
    }
}

OpenRequests::~OpenRequests() = default;

void OpenRequests::answer() {
    while (QLocalSocket* socket = server_->nextPendingConnection()) {
        QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        const auto read = [this, socket] {
            QDataStream in(socket);
            in.setVersion(QDataStream::Qt_6_0);
            in.startTransaction();
            quint32 hello = 0;
            QStringList files;
            QByteArray token;
            in >> hello;
            if (in.status() == QDataStream::Ok && hello != kHello) {
                socket->abort();
                return;
            }
            in >> files >> token;
            if (!in.commitTransaction()) {
                return; // the rest is on its way
            }
            if (!token.isEmpty()) {
                qputenv("XDG_ACTIVATION_TOKEN", token); // lets the window come to the front
            }
            const bool taken = open_(files);
            socket->write(taken ? "y" : "n", 1);
            socket->flush();
            socket->disconnectFromServer();
        };
        QObject::connect(socket, &QLocalSocket::readyRead, socket, read);
        if (socket->bytesAvailable() > 0) {
            read();
        }
    }
}

bool OpenRequests::hand_over(const QStringList& files, const QString& name) {
    QLocalSocket socket;
    socket.connectToServer(name);
    if (files.isEmpty() || !socket.waitForConnected(kWaitMs)) {
        return false;
    }
#if defined(Q_OS_WIN)
    AllowSetForegroundWindow(ASFW_ANY); // the window that answers may come to the front
#endif
    QByteArray message;
    QDataStream out(&message, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_6_0);
    out << kHello << files << qgetenv("XDG_ACTIVATION_TOKEN");
    socket.write(message);
    if (!socket.waitForBytesWritten(kWaitMs)) {
        return false;
    }
    char reply = 'n';
    return (socket.bytesAvailable() > 0 || socket.waitForReadyRead(kWaitMs)) && socket.read(&reply, 1) == 1 && reply == 'y';
}

} // namespace musacad::ui
