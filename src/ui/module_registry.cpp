// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Where the Modules window gets the official modules: the repository MusaCAD/modules on GitHub.

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

#include "module_windows.hpp"
#include "musacad/ui/update_checker.hpp"

namespace musacad::ui {

namespace {

constexpr int kTimeoutMs = 20'000;

} // namespace

ModuleSource official_modules() {
    ModuleSource out;
    out.keys.assign(modules::registry_keys().begin(), modules::registry_keys().end());
    out.fetch = [](QObject* owner, const QString& file, qint64 most, const ModuleSource::Done& done) {
        auto* net = new QNetworkAccessManager(owner);
        QNetworkRequest request(QUrl(QString::fromUtf8(modules::kRegistryBase.data(), static_cast<qsizetype>(modules::kRegistryBase.size())) + file));
        request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("MusaCAD/%1 (modules)").arg(UpdateChecker::current_version()));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy); // there are none
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setTransferTimeout(kTimeoutMs);
        QNetworkReply* reply = net->get(request);
        QObject::connect(reply, &QNetworkReply::downloadProgress, reply, [reply, most](qint64 got, qint64 all) {
            if (got > most || all > most) {
                reply->abort();
            }
        });
        QObject::connect(reply, &QNetworkReply::finished, owner, [net, reply, done] {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool good = reply->error() == QNetworkReply::NoError && status == 200;
            const QByteArray bytes = good ? reply->readAll() : QByteArray();
            const QString error = good ? QString() : reply->error() != QNetworkReply::NoError ? reply->errorString() : QString::number(status);
            net->deleteLater(); // and the reply with it
            done(bytes, error);
        });
    };
    return out;
}

} // namespace musacad::ui
