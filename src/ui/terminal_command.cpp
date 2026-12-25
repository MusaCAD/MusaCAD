// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/terminal_command.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>

#include "musacad/ui/translate.hpp"
#include "musacad/ui/update_checker.hpp"

namespace musacad::ui::terminal_command {

namespace {

constexpr const char* kMark = "# Starts Musa CAD from a terminal. Written by Musa CAD: Options (OP) removes it.\n";

QByteArray script_for(const QString& program) {
    QByteArray quoted = QFile::encodeName(program);
    quoted.replace("'", "'\\''");
    return QByteArray("#!/bin/sh\n") + kMark + "app='" + quoted +
           "'\n"
           "if [ ! -x \"$app\" ]; then\n"
           "    echo \"musacad: $app is not there. Open Musa CAD once from its new place.\" >&2\n"
           "    exit 127\n"
           "fi\n"
           "exec \"$app\" \"$@\"\n";
}

#if defined(Q_OS_MACOS)
/// Run a shell command as an administrator; macOS shows its own password window. The arguments
/// reach the shell quoted by AppleScript, never as part of the script's text.
bool as_administrator(const QString& shell, const QStringList& arguments, QString& error) {
    QStringList run{QStringLiteral("-e"), QStringLiteral("on run argv"),
                    QStringLiteral("-e"), QStringLiteral("do shell script %1 with administrator privileges").arg(shell),
                    QStringLiteral("-e"), QStringLiteral("end run")};
    run += arguments;
    QProcess osascript;
    QEventLoop wait; // the window stays alive behind the password window
    QObject::connect(&osascript, &QProcess::finished, &wait, &QEventLoop::quit);
    QObject::connect(&osascript, &QProcess::errorOccurred, &wait, &QEventLoop::quit);
    osascript.start(QStringLiteral("/usr/bin/osascript"), run);
    wait.exec();
    if (osascript.error() != QProcess::FailedToStart && osascript.exitStatus() == QProcess::NormalExit &&
        osascript.exitCode() == 0) {
        return true;
    }
    const QString said = QString::fromUtf8(osascript.readAllStandardError()).trimmed();
    error = said.contains(QStringLiteral("-128")) ? QString() : said; // -128: Cancel was clicked
    return false;
}
#endif

bool foreign(const QString& path) {
    const QFileInfo at(path);
    return (at.exists() || at.isSymLink()) && !is_ours(path);
}

} // namespace

Offer offer() {
    if (UpdateChecker::detect_channel() == update::Channel::Flatpak) {
        return Offer::ShowLine;
    }
    return program().isEmpty() ? Offer::Nothing : Offer::Write;
}

QString program() {
#if defined(Q_OS_MACOS)
    // Only once it is in its place: started from the disk image, or from the copy that macOS
    // makes of a downloaded app, the path is gone after this run.
    const QString self = QCoreApplication::applicationFilePath();
    const bool placed = self.startsWith(QStringLiteral("/Applications/")) ||
                        self.startsWith(QDir::homePath() + QStringLiteral("/Applications/"));
    return placed && self.contains(QStringLiteral(".app/Contents/MacOS/")) ? self : QString();
#elif defined(Q_OS_WIN)
    return {};
#else
    // APPIMAGE is passed on to every program that an AppImage starts, a terminal or an editor for
    // example, so it is only ours when this program runs from the folder that image is mounted at.
    const QString mounted = qEnvironmentVariable("APPDIR");
    return !mounted.isEmpty() && QCoreApplication::applicationFilePath().startsWith(mounted + QLatin1Char('/'))
               ? qEnvironmentVariable("APPIMAGE")
               : QString();
#endif
}

QString file() {
#if defined(Q_OS_MACOS)
    return QStringLiteral("/usr/local/bin/musacad"); // in /etc/paths, so on PATH in every shell
#else
    return QDir::homePath() + QStringLiteral("/.local/bin/musacad");
#endif
}

bool is_ours(const QString& path) {
    QFile f(path);
    return !QFileInfo(path).isSymLink() && f.open(QIODevice::ReadOnly) && f.read(512).contains(kMark);
}

bool on_path() {
    const QString folder = QFileInfo(file()).absolutePath();
#if defined(Q_OS_MACOS)
    return !folder.isEmpty(); // an app's own PATH is not the terminal's
#else
    for (const QString& p : qEnvironmentVariable("PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
        if (QDir::cleanPath(p) == folder) {
            return true;
        }
    }
    return false;
#endif
}

bool add(const QString& program, const QString& path, bool ask, QString& error) {
    if (foreign(path)) {
        error = Text::tr("%1 is another program, so it was left as it is.").arg(path);
        return false;
    }
    const QByteArray text = script_for(program);
    if (QFile now(path); now.open(QIODevice::ReadOnly) && now.readAll() == text) {
        return true;
    }
    const auto write = [&text](const QString& to) {
        QSaveFile out(to);
        return out.open(QIODevice::WriteOnly) && out.write(text) == text.size() &&
               out.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup |
                                  QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther) &&
               out.commit();
    };
    const QString folder = QFileInfo(path).absolutePath();
    if (QDir().mkpath(folder) && write(path)) {
        return true;
    }
#if defined(Q_OS_MACOS)
    if (ask) {
        const QTemporaryDir mine;
        const QString made = mine.filePath(QStringLiteral("musacad"));
        if (mine.isValid() && write(made)) {
            return as_administrator(QStringLiteral("\"/bin/mkdir -p \" & quoted form of (item 1 of argv) & "
                                                   "\" && /usr/bin/install -m 755 \" & quoted form of (item 2 of argv) & "
                                                   "\" \" & quoted form of (item 3 of argv)"),
                                    {folder, made, path}, error);
        }
    }
#else
    Q_UNUSED(ask);
#endif
    error = Text::tr("Could not write %1.").arg(path);
    return false;
}

bool remove(const QString& path, bool ask, QString& error) {
    if (!is_ours(path) || QFile::remove(path)) {
        return true;
    }
#if defined(Q_OS_MACOS)
    if (ask) {
        return as_administrator(QStringLiteral("\"/bin/rm -f \" & quoted form of (item 1 of argv)"), {path}, error);
    }
#else
    Q_UNUSED(ask);
#endif
    error = Text::tr("Could not remove %1.").arg(path);
    return false;
}

QString flatpak_line() {
    return QStringLiteral("mkdir -p ~/.local/bin && printf '%s\\n' '#!/bin/sh' "
                          "'exec flatpak run --filesystem=host org.musacad.MusaCAD \"$@\"' "
                          "> ~/.local/bin/musacad && chmod +x ~/.local/bin/musacad");
}

} // namespace musacad::ui::terminal_command
