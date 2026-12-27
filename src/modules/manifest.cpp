// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/modules/manifest.hpp"

#include "manifest_json.hpp"

#include <algorithm>
#include <set>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QJsonParseError>
#include <QString>

namespace musacad::modules {

namespace {

constexpr qint64 kLargestManifest = 1 << 20;

bool id_ok(const std::string& s) {
    return !s.empty() && s.size() <= 40 && s.front() != '-' &&
           std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

/// What can be typed as a command: a letter first, then letters, digits, - and _.
bool command_ok(const std::string& s) {
    return !s.empty() && s.size() <= 32 && s.front() >= 'A' && s.front() <= 'Z' &&
           std::all_of(s.begin(), s.end(), [](char c) {
               return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
           });
}

/// A text on one line, no longer than a tooltip or a title can show.
std::string text_of(const QJsonObject& o, const char* key, int longest = 200) {
    return o.value(QLatin1String(key)).toString().simplified().left(longest).toStdString();
}

std::string upper_of(const QJsonObject& o, const char* key) {
    return o.value(QLatin1String(key)).toString().trimmed().toUpper().toStdString();
}

} // namespace

std::string api_version() { return std::to_string(kApiMajor) + "." + std::to_string(kApiMinor); }

std::string file_inside(const std::string& folder, std::string_view name) {
    const QString relative = QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
    if (relative.isEmpty() || relative.contains(QLatin1Char('\\')) || relative.contains(QLatin1Char(':')) ||
        QDir::isAbsolutePath(relative)) {
        return {};
    }
    const QString root = QFileInfo(QString::fromStdString(folder)).canonicalFilePath();
    const QFileInfo file(root + QLatin1Char('/') + relative);
    const QString path = file.canonicalFilePath();
    if (root.isEmpty() || path.isEmpty() || !file.isFile() || !path.startsWith(root + QLatin1Char('/'))) {
        return {};
    }
    return path.toStdString();
}

bool read_module(const std::string& folder, ModuleInfo& out, std::string& error) {
    out = ModuleInfo{};
    ModuleInfo m;
    const std::string path = file_inside(folder, "module.json");
    QFile file(QString::fromStdString(path));
    if (path.empty() || !file.open(QIODevice::ReadOnly)) {
        error = "there is no module.json";
        return false;
    }
    if (file.size() > kLargestManifest) {
        error = "module.json is too large";
        return false;
    }
    QJsonParseError parse;
    const QJsonDocument json = QJsonDocument::fromJson(file.readAll(), &parse);
    if (!json.isObject()) {
        error = "module.json: " + (parse.error != QJsonParseError::NoError ? parse.errorString().toStdString()
                                                                         : std::string("not a JSON object"));
        return false;
    }
    if (!parse_manifest(json.object(), folder, m, error)) {
        return false;
    }
    out = std::move(m);
    return true;
}

bool parse_manifest(const QJsonObject& o, const std::string& folder, ModuleInfo& m, std::string& error) {
    m = ModuleInfo{};
    m.folder = folder;
    m.id = o.value(QLatin1String("id")).toString().toStdString();
    m.name = text_of(o, "name", 60);
    m.version = text_of(o, "version", 40);
    m.license = text_of(o, "license", 60);
    m.author = text_of(o, "author");
    m.description = text_of(o, "description", 1000);
    m.homepage = text_of(o, "homepage", 500);
    if (!id_ok(m.id)) {
        error = "module.json: \"id\" takes small letters, digits and hyphens";
        return false;
    }
    if (m.name.empty() || m.version.empty()) {
        error = "module.json: \"name\" and \"version\" are needed";
        return false;
    }
    static const QRegularExpression version(QStringLiteral("^([0-9]{1,4})\\.([0-9]{1,4})$"));
    const QRegularExpressionMatch api = version.match(o.value(QLatin1String("api")).toString());
    if (!api.hasMatch()) {
        error = "module.json: \"api\" is needed: the Module API it uses, as \"" + api_version() + "\"";
        return false;
    }
    const int major = api.captured(1).toInt();
    m.api_minor = api.captured(2).toInt();
    if (major > kApiMajor || (major == kApiMajor && m.api_minor > kApiMinor)) {
        error = m.name + " needs a newer Musa CAD";
        return false;
    }
    if (major < kApiMajor) {
        error = m.name + " is for an older Musa CAD";
        return false;
    }
    if (!o.value(QLatin1String("capabilities")).isArray()) {
        error = "module.json: \"capabilities\" is needed: a list of what it does, from \"draw\", \"read\" and \"erase\"";
        return false;
    }
    for (const QJsonValue& v : o.value(QLatin1String("capabilities")).toArray()) {
        const QString name = v.toString();
        if (name == QLatin1String("draw")) {
            m.can.draw = true;
        } else if (name == QLatin1String("read")) {
            m.can.read = true;
        } else if (name == QLatin1String("erase")) {
            m.can.erase = true;
        } else {
            error = "module.json: \"" + name.left(40).toStdString() + "\" is not a capability this Musa CAD has";
            return false;
        }
    }
    std::set<std::string> names;
    for (const QJsonValue& v : o.value(QLatin1String("commands")).toArray()) {
        const QJsonObject c = v.toObject();
        ModuleCommandInfo info;
        info.name = upper_of(c, "name");
        info.alias = upper_of(c, "alias");
        info.description = text_of(c, "description");
        if (!command_ok(info.name) || (!info.alias.empty() && !command_ok(info.alias))) {
            error = "module.json: \"" + (command_ok(info.name) ? info.alias : info.name) + "\" cannot be a command";
            return false;
        }
        if (!names.insert(info.name).second || (!info.alias.empty() && !names.insert(info.alias).second)) {
            error = "module.json: two commands are called " + info.name;
            return false;
        }
        if (const std::string icon = c.value(QLatin1String("icon")).toString().toStdString(); !icon.empty()) {
            info.icon = file_inside(folder, icon); // one that is not there: the placeholder
        }
        m.commands.push_back(std::move(info));
    }
    if (m.commands.empty()) {
        error = "module.json: it has no commands";
        return false;
    }
    for (const QJsonValue& v : o.value(QLatin1String("ribbon")).toArray()) {
        const QJsonObject p = v.toObject();
        ModulePanel panel;
        panel.tab = text_of(p, "tab", 40);
        panel.title = text_of(p, "panel", 40);
        if (panel.tab.empty()) {
            panel.tab = m.name;
        }
        if (panel.title.empty()) {
            panel.title = m.name;
        }
        for (const QJsonValue& c : p.value(QLatin1String("commands")).toArray()) {
            const std::string name = c.toString().trimmed().toUpper().toStdString();
            const bool known = std::any_of(m.commands.begin(), m.commands.end(), [&](const ModuleCommandInfo& i) { return i.name == name; });
            if (!known) {
                error = "module.json: the ribbon names " + name + ", which is not among its commands";
                return false;
            }
            panel.commands.push_back(name);
        }
        if (!panel.commands.empty()) {
            m.panels.push_back(std::move(panel));
        }
    }
    return true;
}

std::vector<ModuleInfo> find_modules(const std::string& folder, std::vector<std::string>* problems) {
    std::vector<ModuleInfo> out;
    const QDir dir(QString::fromStdString(folder));
    for (const QString& name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        if (name.startsWith(QLatin1Char('.'))) {
            continue; // one being installed or removed
        }
        ModuleInfo m;
        std::string error;
        if (!read_module(dir.filePath(name).toStdString(), m, error)) {
            if (problems != nullptr) {
                problems->push_back(name.toStdString() + ": " + error);
            }
        } else if (std::any_of(out.begin(), out.end(), [&](const ModuleInfo& o) { return o.id == m.id; })) {
            if (problems != nullptr) {
                problems->push_back(name.toStdString() + ": " + m.id + " is there twice");
            }
        } else {
            out.push_back(std::move(m));
        }
    }
    std::sort(out.begin(), out.end(), [](const ModuleInfo& a, const ModuleInfo& b) { return a.id < b.id; });
    return out;
}

} // namespace musacad::modules
