// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/modules/install.hpp"

#include <algorithm>
#include <set>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include "musacad/core/io/xlsx.hpp"

namespace musacad::modules {

namespace {

constexpr std::size_t kMostFiles = 2000;
constexpr std::size_t kMostBytes = std::size_t{100} << 20; ///< of the zip, and of all it unpacks to

struct File {
    std::string name; ///< in the module, with '/'
    QByteArray bytes;
};

/// A name that stays inside the folder it is written to, on every system.
bool name_ok(const std::string& name) {
    if (name.empty() || name.size() > 200) {
        return false;
    }
    const QStringList parts = QString::fromStdString(name).split(QLatin1Char('/'));
    return std::all_of(parts.begin(), parts.end(), [](const QString& p) {
        return !p.isEmpty() && p != QLatin1String(".") && p != QLatin1String("..") && !p.endsWith(QLatin1Char('.')) &&
               !p.endsWith(QLatin1Char(' ')) && std::none_of(p.begin(), p.end(), [](QChar c) {
                   return c < QLatin1Char(' ') || QStringLiteral("\\:*?\"<>|").contains(c);
               });
    });
}

bool read_zip(const QString& path, std::vector<File>& out, std::string& error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > static_cast<qint64>(kMostBytes)) {
        error = f.isOpen() ? "the zip is too large" : "it cannot be read";
        return false;
    }
    const QByteArray bytes = f.readAll();
    const std::string_view archive(bytes.constData(), static_cast<std::size_t>(bytes.size()));
    std::vector<std::string> names = core::io::zip_names(archive);
    std::erase_if(names, [](const std::string& n) { return n.empty() || n.back() == '/'; });
    if (names.empty() || names.size() > kMostFiles) {
        error = names.empty() ? "it is not a zip file" : "the zip has too many files";
        return false;
    }
    // A zip made of a folder has it before every name; GitHub's downloads do.
    std::string top;
    if (std::find(names.begin(), names.end(), "module.json") == names.end()) {
        top = names.front().substr(0, names.front().find('/') + 1);
        if (top.empty() || std::find(names.begin(), names.end(), top + "module.json") == names.end()) {
            error = "there is no module.json";
            return false;
        }
    }
    std::size_t room = kMostBytes;
    for (const std::string& n : names) {
        if (!n.starts_with(top)) {
            continue;
        }
        File file{n.substr(top.size()), {}};
        std::string content;
        if (!name_ok(file.name)) {
            error = "the zip has a file it must not: " + n;
            return false;
        }
        if (!core::io::zip_entry(archive, n, content, room)) {
            error = n + " in the zip is damaged or too large";
            return false;
        }
        room -= content.size();
        file.bytes = QByteArray(content.data(), static_cast<qsizetype>(content.size()));
        out.push_back(std::move(file));
    }
    return true;
}

bool read_folder(const QString& path, std::vector<File>& out, std::string& error) {
    const QDir dir(path);
    std::size_t room = kMostBytes;
    // Hidden ones (.git) and links stay behind.
    QDirIterator it(path, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString file = it.next();
        const std::string name = dir.relativeFilePath(file).toStdString();
        QFile f(file);
        if (!name_ok(name)) {
            error = "it has a file it must not: " + name;
            return false;
        }
        if (!f.open(QIODevice::ReadOnly) || static_cast<std::size_t>(f.size()) > room || out.size() >= kMostFiles) {
            error = f.isOpen() ? "the module is too large" : name + " cannot be read";
            return false;
        }
        out.push_back(File{name, f.readAll()});
        room -= static_cast<std::size_t>(out.back().bytes.size());
    }
    return true;
}

bool write_files(const std::vector<File>& files, const QString& folder) {
    return std::all_of(files.begin(), files.end(), [&](const File& file) {
        const QString path = folder + QLatin1Char('/') + QString::fromStdString(file.name);
        QFile f(path);
        return QDir().mkpath(QFileInfo(path).absolutePath()) && f.open(QIODevice::WriteOnly) &&
               f.write(file.bytes) == file.bytes.size() && f.flush();
    });
}

/// The files of the module in `source` as `folder`, read as it will be when it is installed.
bool unpack(const std::string& source, const QString& folder, ModuleInfo& out, std::string& error) {
    const QFileInfo from(QString::fromStdString(source));
    std::vector<File> files;
    if (!from.exists()) {
        error = "there is no " + source;
        return false;
    }
    if (!(from.isDir() ? read_folder(from.absoluteFilePath(), files, error) : read_zip(from.absoluteFilePath(), files, error))) {
        return false;
    }
    if (!write_files(files, folder)) {
        error = "the files cannot be written to " + QFileInfo(folder).absolutePath().toStdString();
        return false;
    }
    if (!read_module(folder.toStdString(), out, error)) {
        return false;
    }
    if (file_inside(folder.toStdString(), "main.lua").empty()) {
        error = "there is no main.lua";
        return false;
    }
    return true;
}

/// The folder a module is in; a link to one being written is taken away as a link.
bool take_away(const QString& path) {
    return QFileInfo(path).isSymLink() ? QFile::remove(path) : QDir(path).removeRecursively();
}

} // namespace

std::string modules_folder() {
    const QString own = qEnvironmentVariable("MUSACAD_MODULES");
    return (own.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/Modules") : own)
        .toStdString();
}

std::string capabilities_text(const Capabilities& can) {
    std::string out;
    for (const auto& [does, text] : {std::pair{can.draw, "adds objects"}, {can.read, "reads objects"}, {can.erase, "erases objects"}}) {
        if (does) {
            out += (out.empty() ? "" : ", ") + std::string(text);
        }
    }
    return out.empty() ? "nothing" : out;
}

bool inspect_module(const std::string& source, ModuleInfo& out, std::string& error) {
    const QTemporaryDir fresh;
    if (!fresh.isValid()) {
        error = "there is no room for temporary files";
        return false;
    }
    if (!unpack(source, fresh.filePath(QStringLiteral("module")), out, error)) {
        return false;
    }
    out.folder.clear(); // gone when this returns
    return true;
}

bool install_module(const std::string& source, const std::string& folder, ModuleInfo& out, std::string& before,
                    std::string& error) {
    before.clear();
    const QDir root(QString::fromStdString(folder));
    if (!root.mkpath(QStringLiteral("."))) {
        error = "the folder " + folder + " cannot be made";
        return false;
    }
    // Written beside the others first, read as it will be, then put in place with a rename.
    QTemporaryDir fresh(root.filePath(QStringLiteral(".installing-XXXXXX")));
    const QString written = fresh.filePath(QStringLiteral("module"));
    if (!fresh.isValid()) {
        error = "the files cannot be written to " + folder;
        return false;
    }
    if (!unpack(source, written, out, error)) {
        return false;
    }
    std::vector<QString> old; // the module's folder, and one put there by hand under another name
    for (const ModuleInfo& m : find_modules(folder)) {
        if (m.id == out.id) {
            before = m.version;
            old.push_back(QString::fromStdString(m.folder));
        }
    }
    const QString place = root.filePath(QString::fromStdString(out.id));
    if (std::find(old.begin(), old.end(), place) == old.end() && (QFileInfo::exists(place) || QFileInfo(place).isSymLink())) {
        old.push_back(place); // there, but not a module that can be read
    }
    std::vector<std::pair<QString, QString>> moved;
    bool good = true;
    for (const QString& o : old) {
        const QString aside = fresh.filePath(QStringLiteral("old%1").arg(moved.size()));
        good = good && QDir().rename(o, aside);
        if (good) {
            moved.emplace_back(o, aside);
        }
    }
    if (!good || !QDir().rename(written, place)) {
        for (const auto& [was, aside] : moved) {
            (void)QDir().rename(aside, was);
        }
        error = "the module in " + folder + " cannot be replaced";
        before.clear();
        return false;
    }
    for (const auto& [was, aside] : moved) {
        (void)take_away(aside);
    }
    return read_module(place.toStdString(), out, error);
}

bool remove_module(const std::string& id, const std::string& folder, std::string& error) {
    for (const ModuleInfo& m : find_modules(folder)) {
        if (m.id == id) {
            if (take_away(QString::fromStdString(m.folder))) {
                return true;
            }
            error = m.folder + " cannot be removed";
            return false;
        }
    }
    error = "there is no module " + id;
    return false;
}

bool module_command_line(const std::string& action, const std::string& argument, std::string& message) {
    const std::string folder = modules_folder();
    std::string error;
    if (action == "list") {
        std::vector<std::string> problems;
        const std::vector<ModuleInfo> found = find_modules(folder, &problems);
        for (const ModuleInfo& m : found) {
            message += m.id + " " + m.version + "  " + m.name;
            for (std::size_t i = 0; i < m.commands.size(); ++i) {
                message += (i == 0 ? ": " : ", ") + m.commands[i].name;
            }
            message += "\n    in the drawing: " + capabilities_text(m.can) + "\n";
        }
        for (const std::string& p : problems) {
            message += "not used: " + p + "\n";
        }
        if (message.empty()) {
            message = "No modules in " + folder + "\n";
        }
        return true;
    }
    if (action == "install") {
        ModuleInfo m;
        std::string before;
        if (!install_module(argument, folder, m, before, error)) {
            message = error + "\n";
            return false;
        }
        message = m.name + " " + m.version + " is installed" +
                  (before.empty() ? "" : before == m.version ? " again" : " in place of " + before) +
                  ". It is there the next time Musa CAD starts.\nIn the drawing: " + capabilities_text(m.can) + "\n";
        return true;
    }
    if (!remove_module(argument, folder, error)) {
        message = error + "\n";
        return false;
    }
    message = argument + " is removed.\n";
    return true;
}

} // namespace musacad::modules
