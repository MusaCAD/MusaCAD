// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/modules/registry.hpp"

#include <algorithm>
#include <array>
#include <utility>

#include <QByteArray>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QString>
#include <QTemporaryDir>

#include "manifest_json.hpp"
#include "monocypher-ed25519.h"
#include "musacad/modules/install.hpp"

namespace musacad::modules {

namespace {

constexpr std::array<std::string_view, 1> kKeys{
    "8eb394eb4033c819ed20de12820e05486fb564caf8c19796c4c0063263741bae",
};

constexpr qsizetype kKeySize = 32;
constexpr qsizetype kSignatureSize = 64;

const std::uint8_t* bytes_of(const QByteArray& a) { return reinterpret_cast<const std::uint8_t*>(a.constData()); }

QByteArray base64_of(const QJsonObject& o, const char* key) {
    const auto r = QByteArray::fromBase64Encoding(o.value(QLatin1String(key)).toString().toLatin1(),
                                                  QByteArray::Base64Encoding | QByteArray::AbortOnBase64DecodingErrors);
    return r.decodingStatus == QByteArray::Base64DecodingStatus::Ok ? r.decoded : QByteArray();
}

bool signed_by(const QByteArray& text, const QByteArray& signature, std::string_view key_hex) {
    const QByteArray key = QByteArray::fromHex(QByteArray(key_hex.data(), static_cast<qsizetype>(key_hex.size())));
    return key.size() == kKeySize && signature.size() == kSignatureSize &&
           crypto_ed25519_check(bytes_of(signature), bytes_of(key), bytes_of(text), static_cast<std::size_t>(text.size())) == 0;
}

bool same_capabilities(const Capabilities& a, const Capabilities& b) {
    return a.draw == b.draw && a.read == b.read && a.erase == b.erase;
}

} // namespace

std::span<const std::string_view> registry_keys() { return kKeys; }

bool read_registry(std::string_view signed_list, std::span<const std::string_view> keys, Registry& out, std::string& error) {
    out = Registry{};
    if (signed_list.size() > kLargestList) {
        error = "the list is too large";
        return false;
    }
    const QJsonObject outer =
        QJsonDocument::fromJson(QByteArray(signed_list.data(), static_cast<qsizetype>(signed_list.size()))).object();
    const QByteArray list = base64_of(outer, "list");
    const QByteArray signature = base64_of(outer, "signature");
    if (list.isEmpty() || std::none_of(keys.begin(), keys.end(), [&](std::string_view key) { return signed_by(list, signature, key); })) {
        error = "the list is not signed by MusaCAD";
        return false;
    }
    const QJsonObject o = QJsonDocument::fromJson(list).object();
    // Named, so that nothing else signed with the same key can stand in for it.
    if (o.value(QLatin1String("kind")).toString() != QLatin1String("musacad-modules")) {
        error = "it is not a list of modules";
        return false;
    }
    if (o.value(QLatin1String("format")).toInt() != 1) {
        error = "the list needs a newer Musa CAD";
        return false;
    }
    const qint64 serial = o.value(QLatin1String("serial")).toInteger();
    if (serial <= 0) {
        error = "the list has no serial number";
        return false;
    }
    out.serial = static_cast<std::uint64_t>(serial);
    static const QRegularExpression file(QStringLiteral("^packages/[a-z0-9][a-z0-9.-]{0,100}\\.zip$"));
    static const QRegularExpression sha256(QStringLiteral("^[0-9a-f]{64}$"));
    for (const QJsonValue& v : o.value(QLatin1String("modules")).toArray()) {
        const QJsonObject m = v.toObject();
        const QString name = m.value(QLatin1String("file")).toString();
        const QString hash = m.value(QLatin1String("sha256")).toString();
        const qint64 size = m.value(QLatin1String("size")).toInteger();
        RegistryEntry e;
        std::string problem;
        if (!parse_manifest(m.value(QLatin1String("module")).toObject(), {}, e.info, problem)) {
            e.problem = problem; // shown with its reason: most often it needs a newer Musa CAD
        }
        if (e.info.id.empty() || e.info.name.empty() || !file.match(name).hasMatch() || !sha256.match(hash).hasMatch() || size <= 0 ||
            size > static_cast<qint64>(kLargestPackage)) {
            continue;
        }
        e.file = name.toStdString();
        e.sha256 = hash.toStdString();
        e.size = static_cast<std::uint64_t>(size);
        if (const QString icon = m.value(QLatin1String("icon")).toString().trimmed();
            icon.startsWith(QLatin1String("<svg")) && icon.size() <= static_cast<qsizetype>(kLargestIcon)) {
            e.icon = icon.toStdString();
        }
        out.modules.push_back(std::move(e));
    }
    return true;
}

bool install_package(const RegistryEntry& entry, std::string_view zip, const std::string& folder, ModuleInfo& out, std::string& before,
                     std::string& error) {
    before.clear();
    if (!entry.problem.empty()) {
        error = entry.problem;
        return false;
    }
    const QByteArray bytes(zip.data(), static_cast<qsizetype>(zip.size()));
    if (zip.size() != entry.size || QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toStdString() != entry.sha256) {
        error = "the download is not the file in the list";
        return false;
    }
    const QTemporaryDir fresh;
    const QString path = fresh.filePath(QStringLiteral("module.zip"));
    {
        QFile f(path);
        if (!fresh.isValid() || !f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.flush()) {
            error = "there is no room for temporary files";
            return false;
        }
    }
    ModuleInfo inside;
    if (!inspect_module(path.toStdString(), inside, error)) {
        return false;
    }
    if (inside.id != entry.info.id || inside.version != entry.info.version || !same_capabilities(inside.can, entry.info.can)) {
        error = "the module is not as the list describes it";
        return false;
    }
    return install_module(path.toStdString(), folder, out, before, error);
}

} // namespace musacad::modules
