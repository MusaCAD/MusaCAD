// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// A server over a drawing file, for the tests of programs that connect to it (the Python module,
// the MCP server). `live_test_server <folder> [--read-only] [<drawing>]` prints its socket's
// path and works until its standard input is closed.

#include <cstdio>
#include <string>
#include <thread>

#include <QCoreApplication>
#include <QMetaObject>

#include "musacad/live/server.hpp"

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    QString folder;
    std::string drawing;
    bool read_only = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--read-only") {
            read_only = true;
        } else if (folder.isEmpty()) {
            folder = QString::fromLocal8Bit(argv[i]);
        } else {
            drawing = a;
        }
    }
    musacad::live::FileBackend backend(drawing);
    musacad::live::Server server(backend, !read_only);
    QString error;
    if (folder.isEmpty() || !server.start(error, folder)) {
        std::fprintf(stderr, "%s\n", folder.isEmpty() ? "a folder is needed" : error.toLocal8Bit().constData());
        return 1;
    }
    std::printf("%s\n", server.socket_path().toLocal8Bit().constData());
    std::fflush(stdout);
    std::thread([&app] {
        while (std::getchar() != EOF) {
        }
        QMetaObject::invokeMethod(&app, [&app] { app.quit(); }, Qt::QueuedConnection);
    }).detach();
    return app.exec();
}
