// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/modules/manifest.hpp"

#include "manifest_json.hpp"

#include <algorithm>
#include <map>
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

namespace {

const ModuleCommandInfo* command_of(const ModuleInfo& m, const std::string& name) {
    const auto it = std::find_if(m.commands.begin(), m.commands.end(), [&](const ModuleCommandInfo& c) { return c.name == name; });
    return it != m.commands.end() ? &*it : nullptr;
}

/// The entries of the menu of `owner`'s button; the other commands in it are added to `inside`. False
/// with a name that is no command.
bool parse_menu(const QJsonArray& list, const ModuleInfo& m, const std::string& owner, std::vector<ModuleMenuItem>& out,
                std::vector<std::string>& inside, std::string& wrong, int depth = 0) {
    for (const QJsonValue& v : list) {
        const QJsonObject o = v.toObject();
        ModuleMenuItem item;
        item.label = text_of(o, "label", 60);
        if (const QJsonArray more = o.value(QLatin1String("menu")).toArray(); !more.isEmpty() && depth < 3) {
            if (!parse_menu(more, m, owner, item.menu, inside, wrong, depth + 1)) {
                return false;
            }
            out.push_back(std::move(item));
            continue;
        }
        item.command = v.isString() ? v.toString().trimmed().toUpper().toStdString() : upper_of(o, "command");
        if (item.command.empty()) {
            item.command = owner;
        }
        const ModuleCommandInfo* c = command_of(m, item.command);
        if (c == nullptr) {
            wrong = item.command;
            return false;
        }
        if (item.label.empty()) {
            item.label = c->label;
        }
        for (const QJsonValue& a : o.value(QLatin1String("answers")).toArray()) {
            item.answers.push_back(a.toString().toStdString());
        }
        if (item.command != owner) {
            inside.push_back(item.command);
        }
        out.push_back(std::move(item));
    }
    return true;
}

/// A panel's buttons, in the order of its commands. "small" and "more" name the ones that are
/// small or behind the title's arrow, and "menus" has the menus by the command they belong to. A
/// command in another one's menu has no button of its own.
bool parse_buttons(const QJsonObject& p, const ModuleInfo& m, ModulePanel& panel, std::string& error) {
    const auto unknown = [&](const std::string& name) {
        error = "module.json: the ribbon names " + name + ", which is not among its commands";
        return false;
    };
    const auto names = [&](const char* key) {
        std::vector<std::string> out;
        for (const QJsonValue& v : p.value(QLatin1String(key)).toArray()) {
            out.push_back(v.toString().trimmed().toUpper().toStdString());
        }
        return out;
    };
    const auto has = [](const std::vector<std::string>& list, const std::string& name) {
        return std::find(list.begin(), list.end(), name) != list.end();
    };
    std::map<std::string, std::vector<ModuleMenuItem>> menus;
    std::vector<std::string> inside;
    const QJsonObject all = p.value(QLatin1String("menus")).toObject();
    for (auto it = all.begin(); it != all.end(); ++it) {
        const std::string owner = it.key().trimmed().toUpper().toStdString();
        if (command_of(m, owner) == nullptr) {
            return unknown(owner);
        }
        std::string wrong;
        if (!parse_menu(it.value().toArray(), m, owner, menus[owner], inside, wrong)) {
            return unknown(wrong);
        }
    }
    const std::vector<std::string> small = names("small");
    const std::vector<std::string> more = names("more");
    for (const std::string& name : names("commands")) {
        const ModuleCommandInfo* c = command_of(m, name);
        if (c == nullptr) {
            return unknown(name);
        }
        if (!has(inside, name)) {
            const auto menu = menus.find(name);
            panel.buttons.push_back({name, c->label, has(small, name), has(more, name),
                                     menu != menus.end() ? menu->second : std::vector<ModuleMenuItem>{}});
        }
    }
    return true;
}

} // namespace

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
    m.icon = file_inside(folder, o.value(QLatin1String("icon")).toString().toStdString());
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
        info.label = text_of(c, "label", 40);
        if (info.label.empty()) {
            info.label = info.name;
        }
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
        if (!parse_buttons(p, m, panel, error)) {
            return false;
        }
        if (!panel.buttons.empty()) {
            m.panels.push_back(std::move(panel));
        }
    }
    if (const QJsonObject edit = o.value(QLatin1String("edit")).toObject(); !edit.isEmpty()) {
        m.edit_command = upper_of(edit, "command");
        m.edit_tag = upper_of(edit, "tag");
        if (command_of(m, m.edit_command) == nullptr || m.edit_tag.empty()) {
            error = "module.json: \"edit\" needs one of its commands and the tag of an attribute";
            return false;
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
