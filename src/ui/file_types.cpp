// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/file_types.hpp"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QUrl>

#include "musacad/ui/translate.hpp"

namespace musacad::ui::file_types {

Offer offer() {
#if defined(Q_OS_WIN)
    return Offer::SystemSettings;
#else
    return qEnvironmentVariable("APPIMAGE").isEmpty() ? Offer::Nothing : Offer::AddToDesktop;
#endif
}

bool add_to_desktop(const QString& program, const QString& data, QString& error) {
    const auto put = [&](const QString& resource, const QString& folder, const QString& name, const QByteArray& exec) {
        QFile in(resource);
        const QString path = data + QLatin1Char('/') + folder + QLatin1Char('/') + name;
        QFile out(path);
        QByteArray bytes = in.open(QIODevice::ReadOnly) ? in.readAll() : QByteArray();
        if (!exec.isEmpty()) {
            bytes.replace("Exec=musacad_app %F", exec);
        }
        if (bytes.isEmpty() || !QDir().mkpath(data + QLatin1Char('/') + folder) ||
            !out.open(QIODevice::WriteOnly | QIODevice::Truncate) || out.write(bytes) != bytes.size()) {
            error = Text::tr("Could not write %1.").arg(path);
            return false;
        }
        return true;
    };
    // In quotes, with the characters that a desktop entry gives a meaning escaped twice: once for
    // the quotes and once for the entry's own strings.
    QString quoted;
    for (const QChar c : program) {
        if (c == QLatin1Char('\\')) {
            quoted += QStringLiteral("\\\\\\\\");
        } else if (c == QLatin1Char('"') || c == QLatin1Char('`') || c == QLatin1Char('$')) {
            quoted += QStringLiteral("\\\\") + c;
        } else if (c == QLatin1Char('%')) {
            quoted += QStringLiteral("%%");
        } else {
            quoted += c;
        }
    }
    const QString id = QStringLiteral("org.musacad.MusaCAD");
    if (!put(QStringLiteral(":/desktop/entry.desktop"), QStringLiteral("applications"), id + QStringLiteral(".desktop"),
             "Exec=\"" + quoted.toUtf8() + "\" %F") ||
        !put(QStringLiteral(":/desktop/mime.xml"), QStringLiteral("mime/packages"), id + QStringLiteral(".xml"), {}) ||
        !put(QStringLiteral(":/branding/musacad_logo.svg"), QStringLiteral("icons/hicolor/scalable/apps"),
             id + QStringLiteral(".svg"), {})) {
        return false;
    }
    // Desktops without these read the folders themselves, at the next login at the latest.
    QProcess::execute(QStringLiteral("update-mime-database"), {data + QStringLiteral("/mime")});
    QProcess::execute(QStringLiteral("update-desktop-database"), {data + QStringLiteral("/applications")});
    return true;
}

bool add_to_desktop(QString& error) {
    return add_to_desktop(qEnvironmentVariable("APPIMAGE"),
                          QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation), error);
}

void open_system_settings() {
    QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:defaultapps?registeredAppMachine=Musa%20CAD")));
}

} // namespace musacad::ui::file_types
