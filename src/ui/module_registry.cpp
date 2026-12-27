// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The Available tab of the Modules window: the official list of modules, from GitHub.

#include <memory>
#include <string_view>
#include <vector>
#include <utility>

#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QEvent>
#include <QUrl>
#include <QVBoxLayout>

#include "module_windows.hpp"
#include "musacad/modules/install.hpp"
#include "musacad/ui/translate.hpp"
#include "musacad/ui/update_channel.hpp"
#include "musacad/ui/update_checker.hpp"

namespace musacad::ui {

namespace {

constexpr int kTimeoutMs = 20'000;
const QString kSerialKey = QStringLiteral("modules/list_serial");

QString text(const std::string& s) { return QString::fromStdString(s); }

/// Calls `then` when the widget it filters is shown.
class ShownWatcher final : public QObject {
public:
    ShownWatcher(QObject* parent, std::function<void()> then) : QObject(parent), then_(std::move(then)) {}
    bool eventFilter(QObject* /*watched*/, QEvent* event) override {
        if (event->type() == QEvent::Show) {
            then_();
        }
        return false;
    }

private:
    std::function<void()> then_;
};

/// What the tab shows; the window's widgets keep it alive.
struct Available {
    ModuleSource source;
    modules::Registry list;
    bool asked = false; ///< the list is wanted only once the tab is opened
    bool busy = false;
};

const modules::ModuleInfo* installed_as(const std::vector<modules::ModuleInfo>& all, const std::string& id) {
    for (const modules::ModuleInfo& m : all) {
        if (m.id == id) {
            return &m;
        }
    }
    return nullptr;
}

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

QWidget* make_available_tab(QWidget* parent, ModuleSource source, std::function<void(const std::string& id)> installed) {
    auto* page = new QWidget(parent);
    page->setObjectName(QStringLiteral("ModulesAvailable"));
    auto state = std::make_shared<Available>();
    state->source = std::move(source);
    auto* outer = new QVBoxLayout(page);
    auto* about = new QLabel(Text::tr("Modules published by MusaCAD. The list comes from GitHub when you open this tab."), page);
    about->setWordWrap(true);
    outer->addWidget(about);
    auto* body = new QHBoxLayout;
    outer->addLayout(body, 1);
    auto* list = new QListWidget(page);
    list->setObjectName(QStringLiteral("AvailableList"));
    body->addWidget(list, 1);
    auto* side = new QVBoxLayout;
    body->addLayout(side);
    auto* install = new QPushButton(Text::tr("Install"), page);
    install->setObjectName(QStringLiteral("AvailableInstall"));
    install->setEnabled(false);
    auto* again = new QPushButton(Text::tr("Refresh"), page);
    again->setObjectName(QStringLiteral("AvailableRefresh"));
    side->addWidget(install);
    side->addWidget(again);
    side->addStretch(1);
    auto* details = new QLabel(page);
    details->setObjectName(QStringLiteral("AvailableDetails"));
    details->setTextFormat(Qt::PlainText);
    details->setWordWrap(true);
    details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    details->setMinimumHeight(110);
    details->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    outer->addWidget(details);
    auto* status = new QLabel(page);
    status->setObjectName(QStringLiteral("AvailableStatus"));
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    outer->addWidget(status);

    const auto chosen = [state, list]() -> const modules::RegistryEntry* {
        const int row = list->currentRow();
        return row >= 0 && static_cast<std::size_t>(row) < state->list.modules.size() ? &state->list.modules[static_cast<std::size_t>(row)]
                                                                                       : nullptr;
    };
    const auto show = [state, chosen, details, install] {
        const modules::RegistryEntry* e = chosen();
        install->setText(Text::tr("Install"));
        if (e == nullptr) {
            details->clear();
            install->setEnabled(false);
            return;
        }
        const std::vector<modules::ModuleInfo> all = modules::find_modules(modules::modules_folder());
        const modules::ModuleInfo* have = installed_as(all, e->info.id);
        QString about_it = module_details(e->info);
        if (!e->problem.empty()) {
            about_it = text(e->info.description) + QLatin1Char('\n') + Text::tr("It cannot be used: %1.").arg(text(e->problem));
        } else if (have != nullptr) {
            about_it += QLatin1Char('\n') + Text::tr("Installed: %1").arg(text(have->version));
        }
        details->setText(about_it);
        const bool newer = have != nullptr && update::is_newer(e->info.version, have->version);
        if (newer) {
            install->setText(Text::tr("Update"));
        }
        install->setEnabled(!state->busy && e->problem.empty() && (have == nullptr || newer));
    };
    QObject::connect(list, &QListWidget::currentRowChanged, page, show);

    const auto busy = [state, again, show](bool on) {
        state->busy = on;
        again->setEnabled(!on);
        show();
    };
    const auto load = [state, page, list, status, busy] {
        state->asked = true;
        busy(true);
        status->setText(Text::tr("Reading the list..."));
        const QString file = QString::fromUtf8(modules::kRegistryList.data(), static_cast<qsizetype>(modules::kRegistryList.size()));
        state->source.fetch(page, file, static_cast<qint64>(modules::kLargestList),
                            [state, list, status, busy](const QByteArray& bytes, const QString& failed) {
            modules::Registry read;
            std::string error;
            QString said;
            if (!failed.isEmpty()) {
                said = Text::tr("The list could not be read: %1.").arg(failed);
            } else {
                const std::vector<std::string_view> keys(state->source.keys.begin(), state->source.keys.end());
                QSettings settings;
                if (!modules::read_registry({bytes.constData(), static_cast<std::size_t>(bytes.size())}, keys, read, error)) {
                    said = Text::tr("The list was not used: %1.").arg(text(error));
                } else if (read.serial < settings.value(kSerialKey).toULongLong()) {
                    said = Text::tr("The list is older than one seen before, so it was not used. Try again in a few minutes.");
                } else {
                    settings.setValue(kSerialKey, static_cast<qulonglong>(read.serial));
                    state->list = std::move(read);
                    const QSignalBlocker quiet(list);
                    list->clear();
                    for (const modules::RegistryEntry& e : state->list.modules) {
                        list->addItem(text(e.info.name + " " + e.info.version));
                    }
                    list->setCurrentRow(list->count() > 0 ? 0 : -1);
                    said = list->count() == 0 ? Text::tr("There are no modules yet.") : QString();
                }
            }
            status->setText(said);
            busy(false);
        });
    };
    QObject::connect(again, &QPushButton::clicked, page, load);
    QObject::connect(install, &QPushButton::clicked, page, [state, page, status, busy, chosen, installed = std::move(installed)] {
        const modules::RegistryEntry* e = chosen();
        if (e == nullptr || state->busy) {
            return;
        }
        busy(true);
        status->setText(Text::tr("Downloading %1...").arg(text(e->info.name)));
        state->source.fetch(page, text(e->file), static_cast<qint64>(e->size),
                            [status, busy, installed, entry = *e](const QByteArray& bytes, const QString& failed) {
            modules::ModuleInfo m;
            std::string before;
            std::string error = failed.toStdString();
            const bool good = failed.isEmpty() && modules::install_package(entry, {bytes.constData(), static_cast<std::size_t>(bytes.size())},
                                                                           modules::modules_folder(), m, before, error);
            status->setText(good ? Text::tr("%1 is installed.").arg(text(m.name + " " + m.version))
                                 : Text::tr("The module was not installed: %1.").arg(text(error)));
            busy(false);
            if (good) {
                installed(m.id);
            }
        });
    });
    // Looked at again each time: a module can be removed in the other tab.
    auto* opened = new ShownWatcher(page, [state, load, show] { state->asked ? show() : load(); });
    page->installEventFilter(opened);
    return page;
}

} // namespace musacad::ui
