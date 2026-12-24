// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The self-test of opening drawings: dropped on the window, handed over by Finder or by a second
// Musa CAD, and DWG through a converter.

#include <QCoreApplication>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QMimeData>
#include <QPushButton>
#include <QMenu>
#include <QSettings>
#include <QTemporaryDir>
#include <QUrl>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

#include "musacad/core/threading/jthread.hpp"
#include "musacad/ui/file_types.hpp"
#include "musacad/ui/main_window.hpp"
#include "musacad/ui/open_requests.hpp"
#include "musacad/ui/ribbon_bar.hpp"
#include "musacad/ui/viewport_window.hpp"

namespace musacad::ui {

bool MainWindow::selftest_open_files() {
    bool all = true;
    const auto check = [&all](const char* what, bool ok) {
        std::printf("[selftest] %s: %s\n", what, ok ? "PASS" : "FAIL");
        all = all && ok;
    };
    const auto pump = [](auto pred) {
        for (int i = 0; i < 2500; ++i) {
            QCoreApplication::processEvents();
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    const auto shown = [&](const char* name) {
        return pump([&] {
            const std::uint64_t active = viewport_->active_document_id();
            for (const core::DocumentInfo& d : viewport_->documents()) {
                if (d.id == active) {
                    return d.name == name;
                }
            }
            return false;
        });
    };
    QTemporaryDir folder;
    const auto put = [&folder](const QString& name, const QByteArray& text) {
        QFile f(folder.filePath(name));
        (void)f.open(QIODevice::WriteOnly);
        f.write(text);
        return f.fileName();
    };
    const QByteArray dxf = "0\nSECTION\n2\nENTITIES\n0\nLINE\n8\n0\n10\n0\n20\n0\n11\n5\n21\n5\n0\nENDSEC\n0\nEOF\n";
    const QString drop_me = put(QStringLiteral("dropped.dxf"), dxf);
    const QString finder = put(QStringLiteral("finder.DXF"), dxf);
    const QString handed = put(QStringLiteral("handed over.dxf"), dxf);
    const QString dwg = put(QStringLiteral("Site.DWG"), "AC1032");

    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(drop_me)});
    QDragEnterEvent enter(QPoint(50, 50), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    enter.ignore();
    QCoreApplication::sendEvent(viewport_, &enter);
    QDropEvent drop(QPointF(50, 50), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(viewport_, &drop);
    check("a file dropped on the drawing opens in a tab", enter.isAccepted() && shown("dropped.dxf"));

    QFileOpenEvent open(finder);
    QCoreApplication::sendEvent(qApp, &open);
    check("a file opened from Finder opens in a tab", shown("finder.DXF"));

    {
        const QString name = OpenRequests::default_name() + QStringLiteral("-selftest-%1").arg(QCoreApplication::applicationPid());
        bool busy = true;
        const OpenRequests requests([&](const QStringList& files) {
            if (!busy) {
                open_drawings(files);
            }
            return !busy;
        }, name);
        const auto send = [&] {
            std::atomic<int> answer{-1};
            core::threading::jthread other([&] { answer = OpenRequests::hand_over({handed}, name) ? 1 : 0; });
            pump([&] { return answer >= 0; });
            return answer == 1;
        };
        const bool refused = !send();
        busy = false;
        const OpenRequests second([](const QStringList&) { return false; }, name); // a window opened meanwhile
        check("a second Musa CAD hands its files over, unless this one is busy", refused && send() && shown("handed over.dxf"));
        check("with no Musa CAD running, the files open in the new one",
              !OpenRequests::hand_over({handed}, name + QStringLiteral("-none")));
    }

#if defined(Q_OS_UNIX)
    {
        const QVariant before = QSettings().value(QStringLiteral("io/dwg_converter_path"));
        const QString converter = put(QStringLiteral("convert.sh"), "#!/bin/sh\ncp \"" + drop_me.toUtf8() + "\" \"$2\"\n");
        QFile::setPermissions(converter, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        QSettings().setValue(QStringLiteral("io/dwg_converter_path"), converter);
        open_drawing(dwg);
        check("a DWG opens under its own name, and saves beside itself",
              shown("Site.DWG") && suggested_save_name(QStringLiteral(".musa")) == folder.filePath(QStringLiteral("Site.musa")) &&
                  !QFileInfo::exists(dwg + QStringLiteral(".import.log")));
        if (before.isValid()) {
            QSettings().setValue(QStringLiteral("io/dwg_converter_path"), before);
        } else {
            QSettings().remove(QStringLiteral("io/dwg_converter_path"));
        }

        QString error;
        const QString data = folder.filePath(QStringLiteral("share"));
        const bool added = file_types::add_to_desktop(QStringLiteral("/opt/My $CAD.AppImage"), data, error);
        QFile entry(data + QStringLiteral("/applications/org.musacad.MusaCAD.desktop"));
        const QByteArray text = entry.open(QIODevice::ReadOnly) ? entry.readAll() : QByteArray();
        check("an AppImage adds itself to the desktop with its file types",
              added && text.contains("Exec=\"/opt/My \\\\$CAD.AppImage\" %F\n") && text.contains("image/vnd.dwg;") &&
                  QFileInfo::exists(data + QStringLiteral("/mime/packages/org.musacad.MusaCAD.xml")) &&
                  QFileInfo::exists(data + QStringLiteral("/icons/hicolor/scalable/apps/org.musacad.MusaCAD.svg")));
    }
#endif

    const QPushButton* file = ribbon_->app_button();
    check("the File button has its menu and Alt+F",
          file->menu() != nullptr && file->menu()->actions().size() > 10 && file->shortcut() == QKeySequence(Qt::ALT | Qt::Key_F));
    return all;
}

} // namespace musacad::ui
