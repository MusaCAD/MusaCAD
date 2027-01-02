// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The Modules window: a card for each module, with its picture, what it does and what can be done
// with it. One page has the installed modules, the other what MusaCAD publishes.

#include <algorithm>
#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QDesktopServices>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QTabBar>
#include <QTabWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "module_windows.hpp"
#include "musacad/modules/install.hpp"
#include "musacad/ui/command_icons.hpp"
#include "musacad/ui/translate.hpp"
#include "musacad/ui/update_channel.hpp"

namespace musacad::ui {

namespace {

const QString kSerialKey = QStringLiteral("modules/list_serial");
constexpr int kTile = 56;
constexpr int kCommandColumns = 3;

QString text(const std::string& s) { return QString::fromStdString(s); }
QString text(std::string_view s) { return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size())); }

/// A label for words that come from a module: never read as HTML.
QLabel* plain(const QString& words, const char* name, QWidget* parent) {
    auto* l = new QLabel(parent);
    l->setObjectName(QString::fromLatin1(name));
    l->setTextFormat(Qt::PlainText);
    l->setText(words);
    return l;
}

/// The picture of a module on a coloured tile. Its own icon, or else its first letter. The colour
/// comes from its id, so a module keeps it and two beside each other mostly differ.
QPixmap module_tile(const modules::ModuleInfo& m, const QByteArray& svg, qreal ratio) {
    static constexpr std::array<std::pair<QRgb, QRgb>, 6> kColors{{{0xff3d6fb6, 0xff274a80},
                                                                  {0xff7a55b8, 0xff4f347f},
                                                                  {0xffa8553f, 0xff71362a},
                                                                  {0xff4f6579, 0xff334452},
                                                                  {0xff9a4a78, 0xff662e50},
                                                                  {0xff4a7a4a, 0xff2f5230}}};
    unsigned sum = 0;
    for (const char c : m.id) {
        sum = sum * 31U + static_cast<unsigned char>(c);
    }
    const auto& [top, bottom] = kColors[sum % kColors.size()];
    const int pixels = qRound(kTile * ratio);
    QPixmap tile(pixels, pixels);
    tile.fill(Qt::transparent);
    QPainter p(&tile);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    QLinearGradient shade(0, 0, 0, pixels);
    shade.setColorAt(0, QColor(top));
    shade.setColorAt(1, QColor(bottom));
    QPainterPath shape;
    shape.addRoundedRect(QRectF(0, 0, pixels, pixels), pixels * 0.22, pixels * 0.22);
    p.fillPath(shape, shade);
    const int inner = qRound(pixels * 0.62);
    const QPixmap picture = svg.isEmpty() ? QPixmap() : svg_pixmap(svg, Qt::white, inner);
    if (!picture.isNull()) {
        p.drawPixmap((pixels - inner) / 2, (pixels - inner) / 2, picture);
    } else {
        QFont f;
        f.setPixelSize(qRound(pixels * 0.5));
        f.setBold(true);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRect(0, 0, pixels, pixels), Qt::AlignCenter, text(m.name).left(1).toUpper());
    }
    p.end();
    tile.setDevicePixelRatio(ratio);
    return tile;
}

/// The SVG of an installed module: its own icon, or the one of its first command.
QByteArray own_picture(const modules::ModuleInfo& m) {
    QFile f(text(!m.icon.empty() ? m.icon : m.commands.empty() ? std::string() : m.commands.front().icon));
    return !f.fileName().isEmpty() && f.size() <= static_cast<qint64>(modules::kLargestIcon) && f.open(QIODevice::ReadOnly) ? f.readAll()
                                                                                                                         : QByteArray();
}

class ModulesWindow final : public QDialog {
public:
    ModulesWindow(QWidget* parent, ModuleHost host, ModuleSource source)
        : QDialog(parent), host_(std::move(host)), source_(std::move(source)) {
        setAttribute(Qt::WA_DeleteOnClose);
        setObjectName(QStringLiteral("ModulesWindow"));
        setWindowTitle(Text::tr("Modules"));
        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(24, 20, 24, 18);
        outer->setSpacing(14);
        auto* title = new QLabel(Text::tr("Modules"), this);
        title->setObjectName(QStringLiteral("DialogTitle"));
        outer->addWidget(title);
        auto* about = new QLabel(Text::tr("A module adds commands for one kind of work, with its own place on the ribbon. "
                                          "It can draw, but it cannot reach your files or the network."),
                                 this);
        about->setObjectName(QStringLiteral("DialogIntro"));
        about->setWordWrap(true);
        outer->addWidget(about);

        tabs_ = new QTabWidget(this);
        tabs_->setObjectName(QStringLiteral("ModulesTabs"));
        tabs_->setDocumentMode(true);
        tabs_->tabBar()->setDrawBase(false); // the line under the tabs is the theme's
        own_ = add_page("ModulesInstalled");
        available_ = add_page("ModulesAvailable");
        outer->addWidget(tabs_, 1);

        banner_ = new QFrame(this);
        banner_->setObjectName(QStringLiteral("RestartBanner"));
        auto* row = new QHBoxLayout(banner_);
        row->setContentsMargins(14, 10, 10, 10);
        auto* words = new QLabel(Text::tr("Restart Musa CAD to use the change. Your saved drawings open again."), banner_);
        words->setWordWrap(true);
        row->addWidget(words, 1);
        auto* restart = new QPushButton(Text::tr("Restart Now"), banner_);
        restart->setObjectName(QStringLiteral("ModulesRestart"));
        restart->setAutoDefault(false);
        connect(restart, &QPushButton::clicked, this, [this] { host_.restart(); });
        row->addWidget(restart);
        outer->addWidget(banner_);

        auto* foot = new QHBoxLayout;
        foot->setSpacing(10);
        auto* add = foot_button(Text::tr("Install from File..."), "ModulesAdd");
        connect(add, &QPushButton::clicked, this, [this] { install_file(); });
        foot->addWidget(add);
        refresh_ = foot_button(Text::tr("Refresh"), "ModulesRefresh");
        connect(refresh_, &QPushButton::clicked, this, [this] { load(); });
        foot->addWidget(refresh_);
        status_ = plain({}, "ModulesStatus", this);
        status_->setWordWrap(true);
        foot->addWidget(status_, 1);
        auto* close = foot_button(Text::tr("Close"), "ModulesClose");
        connect(close, &QPushButton::clicked, this, &QDialog::close);
        foot->addWidget(close);
        outer->addLayout(foot);

        refill();
        tabs_->setCurrentIndex(installed_.empty() ? 1 : 0); // nothing installed: show what there is
        resize(QSize(820, 660).boundedTo(screen()->availableGeometry().size() * 0.9));
        load();
    }

private:
    /// A page of cards that scrolls; gives the layout the cards go into.
    QVBoxLayout* add_page(const char* name) {
        auto* area = new QScrollArea(tabs_);
        area->setWidgetResizable(true);
        area->setFrameShape(QFrame::NoFrame);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto* page = new QWidget(area);
        page->setObjectName(QString::fromLatin1(name));
        auto* cards = new QVBoxLayout(page);
        cards->setContentsMargins(0, 12, 8, 4);
        cards->setSpacing(12);
        area->setWidget(page);
        tabs_->addTab(area, QString());
        return cards;
    }

    QPushButton* foot_button(const QString& words, const char* name) {
        auto* b = new QPushButton(words, this);
        b->setObjectName(QString::fromLatin1(name));
        b->setAutoDefault(false);
        return b;
    }

    const modules::RegistryEntry* published(const std::string& id) const {
        const auto it = std::ranges::find(list_.modules, id, [](const modules::RegistryEntry& e) { return e.info.id; });
        return it != list_.modules.end() ? &*it : nullptr;
    }
    const modules::ModuleInfo* installed(const std::string& id) const {
        const auto it = std::ranges::find(installed_, id, &modules::ModuleInfo::id);
        return it != installed_.end() ? &*it : nullptr;
    }
    /// The published version of `m` when it is newer and this program can use it.
    const modules::RegistryEntry* update_of(const modules::ModuleInfo& m) const {
        const modules::RegistryEntry* e = published(m.id);
        return e != nullptr && e->problem.empty() && update::is_newer(e->info.version, m.version) ? e : nullptr;
    }

    static void empty(QVBoxLayout* page) {
        while (QLayoutItem* item = page->takeAt(0)) {
            if (QWidget* w = item->widget(); w != nullptr) { // one of its buttons may have asked for this
                w->hide();
                w->setParent(nullptr);
                w->deleteLater();
            }
            delete item;
        }
    }

    /// Both pages again, from what is installed and the list.
    void refill() {
        installed_ = modules::find_modules(modules::modules_folder());
        empty(own_);
        empty(available_);
        int updates = 0;
        for (const modules::ModuleInfo& m : installed_) {
            const modules::RegistryEntry* newer = update_of(m);
            updates += newer != nullptr ? 1 : 0;
            own_->addWidget(make_card(m, own_picture(m), newer, true));
        }
        if (installed_.empty()) {
            own_->addWidget(make_empty(Text::tr("No modules are installed."), true));
        }
        for (const modules::RegistryEntry& e : list_.modules) {
            available_->addWidget(make_card(e.info, QByteArray::fromStdString(e.icon), &e, false));
        }
        if (list_.modules.empty()) {
            available_->addWidget(make_empty(busy_ ? Text::tr("Reading the list...") : Text::tr("There is no list to show."), false));
        }
        own_->addStretch(1);
        available_->addStretch(1);
        const auto count = static_cast<int>(installed_.size());
        tabs_->setTabText(0, updates > 0   ? Text::tr("Installed (%1), updates: %2").arg(count).arg(updates)
                             : count > 0 ? Text::tr("Installed (%1)").arg(count)
                                         : Text::tr("Installed"));
        tabs_->setTabText(1, Text::tr("Available"));
        refresh_->setEnabled(!busy_);
        banner_->setVisible(host_.restart_needed && host_.restart_needed());
    }

    QWidget* make_empty(const QString& words, bool offer) {
        auto* w = new QWidget(this);
        auto* lay = new QVBoxLayout(w);
        lay->setContentsMargins(0, 60, 0, 60);
        lay->setSpacing(14);
        auto* picture = new QLabel(w);
        picture->setPixmap(ribbon_icon(QStringLiteral("assets/ribbon/modules.svg")).pixmap(48, 48));
        picture->setAlignment(Qt::AlignCenter);
        lay->addWidget(picture);
        auto* l = plain(words, "ModulesEmpty", w);
        l->setAlignment(Qt::AlignCenter);
        lay->addWidget(l);
        if (offer) {
            auto* see = new QPushButton(Text::tr("See What Is Available"), w);
            see->setAutoDefault(false);
            connect(see, &QPushButton::clicked, this, [this] { tabs_->setCurrentIndex(1); });
            lay->addWidget(see, 0, Qt::AlignCenter);
        }
        return w;
    }

    QPushButton* card_button(const QString& words, const char* name, QWidget* card, bool primary) {
        auto* b = new QPushButton(words, card);
        b->setObjectName(QString::fromLatin1(name));
        b->setAutoDefault(false);
        b->setProperty("primary", primary);
        b->setEnabled(!busy_);
        b->setMinimumWidth(96);
        return b;
    }

    /// The card of a module. `entry` is the published one: an update on the installed page, the
    /// module itself on the other.
    QWidget* make_card(const modules::ModuleInfo& m, const QByteArray& svg, const modules::RegistryEntry* entry, bool own) {
        const modules::ModuleInfo* have = own ? &m : installed(m.id);
        auto* card = new QFrame(this);
        card->setObjectName(QStringLiteral("ModuleCard"));
        card->setProperty("module", text(m.id));
        auto* row = new QHBoxLayout(card);
        row->setContentsMargins(18, 16, 18, 16);
        row->setSpacing(18);
        auto* tile = new QLabel(card);
        tile->setObjectName(QStringLiteral("ModulePicture"));
        // The list may come without pictures; an installed module has its own.
        tile->setPixmap(module_tile(m, svg.isEmpty() && have != nullptr ? own_picture(*have) : svg, devicePixelRatioF()));
        row->addWidget(tile, 0, Qt::AlignTop);

        auto* body = new QVBoxLayout;
        body->setSpacing(6);
        row->addLayout(body, 1);
        auto* head = new QHBoxLayout;
        head->setSpacing(10);
        head->addWidget(plain(text(m.name), "ModuleName", card));
        head->addWidget(plain(text(m.version), "ModuleVersion", card), 0, Qt::AlignVCenter);
        if (own && entry != nullptr) {
            head->addWidget(plain(Text::tr("%1 is available").arg(text(entry->info.version)), "ModuleNewer", card), 0, Qt::AlignVCenter);
        } else if (!own && have != nullptr) {
            head->addWidget(plain(have->version == m.version ? Text::tr("Installed") : Text::tr("Installed: %1").arg(text(have->version)),
                                  "ModuleHave", card),
                            0, Qt::AlignVCenter);
        }
        head->addStretch(1);
        body->addLayout(head);
        QStringList by;
        if (!m.author.empty()) {
            by << Text::tr("By %1").arg(text(m.author));
        }
        if (!m.license.empty()) {
            by << text(m.license);
        }
        if (!by.isEmpty()) {
            body->addWidget(plain(by.join(QStringLiteral("  \u00b7  ")), "ModuleBy", card));
        }
        if (!m.description.empty()) {
            auto* words = plain(text(m.description), "ModuleDescription", card);
            words->setWordWrap(true);
            words->setTextInteractionFlags(Qt::TextSelectableByMouse);
            body->addWidget(words);
        }
        if (entry != nullptr && !entry->problem.empty()) {
            auto* why = plain(Text::tr("It cannot be used: %1.").arg(text(entry->problem)), "ModuleProblem", card);
            why->setWordWrap(true);
            body->addWidget(why);
        } else {
            body->addWidget(make_facts(m, card));
        }

        auto* side = new QVBoxLayout;
        side->setSpacing(8);
        row->addLayout(side);
        if (own) {
            if (entry != nullptr) {
                side->addWidget(install_button(Text::tr("Update"), "ModuleUpdate", *entry, card));
            }
            auto* remove = card_button(Text::tr("Remove"), "ModuleRemove", card, false);
            connect(remove, &QPushButton::clicked, this, [this, id = m.id, name = text(m.name)] { take_out(id, name); });
            side->addWidget(remove);
        } else if (entry->problem.empty() && (have == nullptr || update_of(*have) != nullptr)) {
            side->addWidget(install_button(have == nullptr ? Text::tr("Install") : Text::tr("Update"),
                                           have == nullptr ? "ModuleInstall" : "ModuleUpdate", *entry, card));
        }
        side->addStretch(1);
        return card;
    }

    QPushButton* install_button(const QString& words, const char* name, const modules::RegistryEntry& entry, QWidget* card) {
        auto* b = card_button(getting_ == entry.info.id ? Text::tr("Downloading...") : words, name, card, true);
        connect(b, &QPushButton::clicked, this, [this, id = entry.info.id] { install(id); });
        return b;
    }

    /// What it does to a drawing, its website, and its commands behind a button.
    QWidget* make_facts(const modules::ModuleInfo& m, QWidget* card) {
        auto* w = new QWidget(card);
        auto* lay = new QVBoxLayout(w);
        lay->setContentsMargins(0, 4, 0, 0);
        lay->setSpacing(8);
        auto* row = new QHBoxLayout;
        row->setSpacing(6);
        lay->addLayout(row);
        const auto chip = [&](bool on, const QString& words) {
            if (on) {
                row->addWidget(plain(words, "ModuleCan", w));
            }
        };
        chip(m.can.draw, Text::tr("adds objects"));
        chip(m.can.read, Text::tr("reads objects"));
        chip(m.can.erase, Text::tr("erases objects"));
        const auto quiet = [&](const QString& words, const char* name) {
            auto* b = new QPushButton(words, w);
            b->setObjectName(QString::fromLatin1(name));
            b->setFlat(true);
            b->setAutoDefault(false);
            b->setCursor(Qt::PointingHandCursor);
            row->addWidget(b);
            return b;
        };
        auto* all = quiet(Text::tr("Commands: %1").arg(m.commands.size()), "ModuleCommands");
        all->setCheckable(true);
        connect(all, &QPushButton::toggled, w, [this, w, lay, commands = m.commands, grid = QPointer<QWidget>()](bool on) mutable {
            if (grid == nullptr) {
                grid = make_commands(commands, w);
                lay->addWidget(grid);
            }
            grid->setVisible(on);
        });
        if (const QUrl site(text(m.homepage), QUrl::StrictMode); site.isValid() && site.scheme() == QLatin1String("https")) {
            auto* open = quiet(Text::tr("Website"), "ModuleWebsite");
            open->setToolTip(site.toDisplayString().toHtmlEscaped());
            connect(open, &QPushButton::clicked, w, [site] { QDesktopServices::openUrl(site); });
        }
        row->addStretch(1);
        return w;
    }

    QWidget* make_commands(const std::vector<modules::ModuleCommandInfo>& commands, QWidget* parent) {
        auto* w = new QWidget(parent);
        w->setObjectName(QStringLiteral("ModuleCommandList"));
        auto* grid = new QGridLayout(w);
        grid->setContentsMargins(0, 2, 0, 0);
        grid->setHorizontalSpacing(14);
        grid->setVerticalSpacing(7);
        const int rows = (static_cast<int>(commands.size()) + kCommandColumns - 1) / kCommandColumns;
        for (int i = 0; i < static_cast<int>(commands.size()); ++i) {
            const modules::ModuleCommandInfo& c = commands[static_cast<std::size_t>(i)];
            auto* cell = new QWidget(w);
            auto* line = new QHBoxLayout(cell);
            line->setContentsMargins(0, 0, 0, 0);
            line->setSpacing(8);
            if (!c.icon.empty()) {
                auto* picture = new QLabel(cell);
                picture->setPixmap(ribbon_icon(text(c.icon)).pixmap(18, 18));
                line->addWidget(picture);
            }
            line->addWidget(plain(text(c.label), "ModuleCommand", cell), 1);
            cell->setToolTip(QStringLiteral("<b>%1</b><br>%2").arg(text(c.name).toHtmlEscaped(), text(c.description).toHtmlEscaped()));
            grid->addWidget(cell, i % rows, i / rows);
        }
        for (int i = 0; i < kCommandColumns; ++i) {
            grid->setColumnStretch(i, 1);
        }
        return w;
    }

    void say(const QString& words, bool wrong = false) {
        status_->setProperty("wrong", wrong);
        status_->setStyleSheet(wrong ? QStringLiteral("color: #f0a63a;") : QString());
        status_->setText(words);
    }

    void changed() {
        if (host_.changed) {
            host_.changed();
        }
        refill();
    }

    /// Reads the signed list. One that cannot be used leaves the one from before.
    void load() {
        if (busy_) {
            return;
        }
        busy_ = true;
        say(Text::tr("Reading the list..."));
        refill();
        source_.fetch(this, text(modules::kRegistryList), static_cast<qint64>(modules::kLargestList),
                      [this](const QByteArray& bytes, const QString& failed) {
                          busy_ = false;
                          const QString wrong = failed.isEmpty() ? take_list(bytes) : Text::tr("The list could not be read: %1.").arg(failed);
                          say(wrong, !wrong.isEmpty());
                          refill();
                      });
    }

    /// Empty when the list is used, or why it is not.
    QString take_list(const QByteArray& bytes) {
        modules::Registry read;
        std::string error;
        const std::vector<std::string_view> keys(source_.keys.begin(), source_.keys.end());
        QSettings settings;
        if (!modules::read_registry({bytes.constData(), static_cast<std::size_t>(bytes.size())}, keys, read, error)) {
            return Text::tr("The list was not used: %1.").arg(text(error));
        }
        if (read.serial < settings.value(kSerialKey).toULongLong()) {
            return Text::tr("The list is older than one seen before, so it was not used. Try again in a few minutes.");
        }
        settings.setValue(kSerialKey, static_cast<qulonglong>(read.serial));
        list_ = std::move(read);
        return {};
    }

    void install(const std::string& id) {
        const modules::RegistryEntry* found = published(id);
        if (found == nullptr || busy_) {
            return;
        }
        const modules::RegistryEntry entry = *found; // refill and a new list do not wait for it
        busy_ = true;
        getting_ = id;
        say(Text::tr("Downloading %1...").arg(text(entry.info.name)));
        refill();
        source_.fetch(this, text(entry.file), static_cast<qint64>(entry.size), [this, entry](const QByteArray& bytes, const QString& failed) {
            modules::ModuleInfo m;
            std::string before;
            std::string error = failed.toStdString();
            const bool good = failed.isEmpty() && modules::install_package(entry, {bytes.constData(), static_cast<std::size_t>(bytes.size())},
                                                                           modules::modules_folder(), m, before, error);
            busy_ = false;
            getting_.clear();
            say(good ? Text::tr("%1 is installed.").arg(text(m.name + " " + m.version))
                     : Text::tr("The module was not installed: %1.").arg(text(error)),
                !good);
            good ? changed() : refill();
        });
    }

    void install_file() {
        const QString file = QFileDialog::getOpenFileName(this, Text::tr("Install a Module"), QString(), Text::tr("Modules (*.zip)"));
        if (file.isEmpty()) {
            return;
        }
        modules::ModuleInfo m;
        std::string before;
        std::string error;
        const bool good = modules::inspect_module(file.toStdString(), m, error);
        // What it does to a drawing is said before it is there, not after.
        if (good) {
            QMessageBox ask(QMessageBox::Question, windowTitle(),
                            Text::tr("Install %1?").arg(text(m.name + " " + m.version)) + QStringLiteral("\n\n") + module_details(m),
                            QMessageBox::Yes | QMessageBox::No, this);
            ask.setTextFormat(Qt::PlainText); // its words are the module's, not ours
            if (ask.exec() != QMessageBox::Yes) {
                return;
            }
        }
        if (!good || !modules::install_module(file.toStdString(), modules::modules_folder(), m, before, error)) {
            QMessageBox::warning(this, windowTitle(), Text::tr("The module was not installed: %1.").arg(text(error)));
            return;
        }
        tabs_->setCurrentIndex(0);
        say(Text::tr("%1 is installed.").arg(text(m.name + " " + m.version)));
        changed();
    }

    void take_out(const std::string& id, const QString& name) {
        QMessageBox ask(QMessageBox::Question, windowTitle(), Text::tr("Remove %1?").arg(name), QMessageBox::Yes | QMessageBox::No, this);
        ask.setTextFormat(Qt::PlainText);
        if (ask.exec() != QMessageBox::Yes) {
            return;
        }
        std::string error;
        if (!modules::remove_module(id, modules::modules_folder(), error)) {
            QMessageBox::warning(this, windowTitle(), text(error));
            return;
        }
        say(Text::tr("%1 is removed.").arg(name));
        changed();
    }

    ModuleHost host_;
    ModuleSource source_;
    modules::Registry list_;
    std::vector<modules::ModuleInfo> installed_;
    std::string getting_; ///< the module that is being downloaded
    bool busy_ = false;
    QTabWidget* tabs_ = nullptr;
    QVBoxLayout* own_ = nullptr;
    QVBoxLayout* available_ = nullptr;
    QFrame* banner_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* refresh_ = nullptr;
};

} // namespace

QDialog* open_modules_window(QWidget* parent, ModuleHost host, ModuleSource source) {
    auto* dlg = new ModulesWindow(parent, std::move(host), std::move(source));
    dlg->show();
    return dlg;
}

} // namespace musacad::ui
