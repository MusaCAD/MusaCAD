// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// SPELL: the Check Spelling window. The dictionaries are Hunspell's, as LibreOffice and most
// Linux systems have them; the words added are kept in one file for every drawing.

#include <algorithm>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>

#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QVBoxLayout>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/text/spell.hpp"
#include "musacad/ui/command_line_widget.hpp"
#include "musacad/ui/main_window.hpp"
#include "musacad/ui/viewport_window.hpp"

namespace musacad::ui {

namespace {

/// The dictionary files found, as (path without extension, name to show).
std::vector<std::pair<QString, QString>> find_dictionaries() {
    QStringList folders{QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/dictionaries"),
                        QStringLiteral("/usr/share/hunspell"),
                        QStringLiteral("/usr/local/share/hunspell"),
                        QStringLiteral("/usr/share/myspell"),
                        QStringLiteral("/usr/share/myspell/dicts"),
                        QStringLiteral("/run/host/usr/share/hunspell")};
#ifdef Q_OS_WIN
    // LibreOffice keeps each language's in a folder of its own.
    for (const char* root : {"ProgramFiles", "ProgramFiles(x86)"}) {
        const QDir extensions(qEnvironmentVariable(root) + QStringLiteral("/LibreOffice/share/extensions"));
        for (const QString& d : extensions.entryList({QStringLiteral("dict-*")}, QDir::Dirs)) {
            folders << extensions.filePath(d);
        }
    }
#endif
    std::vector<std::pair<QString, QString>> out;
    std::set<QString> seen;
    for (const QString& folder : folders) {
        const QDir dir(folder);
        for (const QFileInfo& f : dir.entryInfoList({QStringLiteral("*.dic")}, QDir::Files, QDir::Name)) {
            const QString base = f.completeBaseName();
            if (base.startsWith(QStringLiteral("hyph_")) || base.startsWith(QStringLiteral("th_")) ||
                !QFileInfo::exists(dir.filePath(base + QStringLiteral(".aff"))) || !seen.insert(base).second) {
                continue;
            }
            const QLocale loc(base);
            QString name = base;
            if (loc.language() != QLocale::C) {
                name = QLocale::languageToString(loc.language());
                if (base.contains(QLatin1Char('_'))) {
                    name += QStringLiteral(" (") + QLocale::territoryToString(loc.territory()) + QLatin1Char(')');
                }
                name += QStringLiteral(" – ") + base;
            }
            out.emplace_back(dir.filePath(base), name);
        }
    }
    std::ranges::sort(out, {}, &std::pair<QString, QString>::second);
    return out;
}

QString custom_words_file() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/dictionaries/custom.txt");
}

/// The dictionary to begin with: the last one used, the computer's language, or English.
int first_choice(const QComboBox& box) {
    const QString last = QSettings().value(QStringLiteral("spell/dictionary")).toString();
    if (const int i = box.findData(last); !last.isEmpty() && i >= 0) {
        return i;
    }
    for (const QString& want : {QLocale::system().name(), QLocale::system().name().left(2), QStringLiteral("en_US"),
                                QStringLiteral("en_GB")}) {
        for (int i = 0; i < box.count(); ++i) {
            if (QFileInfo(box.itemData(i).toString()).fileName() == want) {
                return i;
            }
        }
    }
    return box.count() > 0 ? 0 : -1;
}

using Texts = std::shared_ptr<const std::vector<core::SpellText>>;

/// The check of one drawing: where it is, and what was decided.
struct Check {
    std::vector<core::SpellText> texts;
    std::size_t text = 0;  ///< the text looked at
    std::size_t from = 0;  ///< where in it to go on, in bytes
    core::text::TextWord at{};
    int nth = 0; ///< the word is the nth of its spelling in the text
    std::set<std::string> ignored;
    std::map<std::string, std::string> always; ///< Change All
    int changed = 0;
    bool running = false;

    [[nodiscard]] std::string word() const { return texts[text].content.substr(at.begin, at.length); }
};

} // namespace

void MainWindow::open_spell_dialog() {
    auto* dlg = new QDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setObjectName(QStringLiteral("SpellDialog"));
    dlg->setWindowTitle(QStringLiteral("Check Spelling"));
    auto* outer = new QVBoxLayout(dlg);
    auto* top = new QHBoxLayout;
    outer->addLayout(top);
    top->addWidget(new QLabel(QStringLiteral("Where to check:"), dlg));
    auto* where = new QComboBox(dlg);
    where->addItems({QStringLiteral("Entire drawing"), QStringLiteral("Current selection")});
    where->setCurrentIndex(viewport_->selection_count() > 0 ? 1 : 0);
    top->addWidget(where, 1);
    auto* start = new QPushButton(QStringLiteral("Start"), dlg);
    start->setObjectName(QStringLiteral("SpellStart"));
    top->addWidget(start);

    auto* body = new QHBoxLayout;
    outer->addLayout(body, 1);
    auto* left = new QVBoxLayout;
    body->addLayout(left, 1);
    left->addWidget(new QLabel(QStringLiteral("Not in dictionary:"), dlg));
    auto* context = new QLabel(dlg);
    context->setObjectName(QStringLiteral("SpellContext"));
    context->setTextFormat(Qt::RichText);
    context->setWordWrap(true);
    context->setFrameShape(QFrame::StyledPanel);
    context->setMinimumSize(320, 52);
    context->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    left->addWidget(context);
    left->addWidget(new QLabel(QStringLiteral("Change to:"), dlg));
    auto* to = new QLineEdit(dlg);
    to->setObjectName(QStringLiteral("SpellChangeTo"));
    left->addWidget(to);
    auto* suggestions = new QListWidget(dlg);
    suggestions->setObjectName(QStringLiteral("SpellSuggestions"));
    left->addWidget(suggestions, 1);
    left->addWidget(new QLabel(QStringLiteral("Dictionary:"), dlg));
    auto* dictionary = new QComboBox(dlg);
    for (const auto& [path, name] : find_dictionaries()) {
        dictionary->addItem(name, path);
    }
    if (const QString last = QSettings().value(QStringLiteral("spell/dictionary")).toString();
        !last.isEmpty() && dictionary->findData(last) < 0 && QFileInfo::exists(last + QStringLiteral(".dic"))) {
        dictionary->addItem(QFileInfo(last).fileName(), last); // one chosen from another folder
    }
    dictionary->setCurrentIndex(first_choice(*dictionary));
    auto* browse = new QPushButton(QStringLiteral("Browse…"), dlg);
    auto* dict_row = new QHBoxLayout;
    dict_row->addWidget(dictionary, 1);
    dict_row->addWidget(browse);
    left->addLayout(dict_row);

    auto* side = new QVBoxLayout;
    body->addLayout(side);
    const auto button = [&](const char* text, const char* name) {
        auto* b = new QPushButton(QString::fromUtf8(text), dlg);
        b->setObjectName(QString::fromLatin1(name));
        b->setAutoDefault(false);
        side->addWidget(b);
        return b;
    };
    auto* add = button("Add to Dictionary", "SpellAdd");
    auto* ignore = button("Ignore", "SpellIgnore");
    auto* ignore_all = button("Ignore All", "SpellIgnoreAll");
    auto* change = button("Change", "SpellChange");
    auto* change_all = button("Change All", "SpellChangeAll");
    side->addStretch(1);
    auto* close = button("Close", "SpellClose");
    connect(close, &QPushButton::clicked, dlg, &QDialog::close);

    auto dict = std::make_shared<core::text::SpellDictionary>();
    auto loaded = std::make_shared<QString>();
    auto check = std::make_shared<Check>();

    const auto enable = [=](bool on) {
        for (QWidget* w : std::initializer_list<QWidget*>{add, ignore, ignore_all, change, change_all, to, suggestions}) {
            w->setEnabled(on);
        }
    };
    const auto say = [=](const QString& s) { context->setText(s.toHtmlEscaped()); };
    enable(false);
    if (dictionary->count() == 0) {
        say(QStringLiteral("No dictionary was found. Install a Hunspell dictionary for your language (LibreOffice "
                           "has them too), or choose a .dic file with Browse."));
        start->setEnabled(false);
    }

    // Reads the dictionary chosen, unless it is the one read last.
    const auto load = [=]() {
        const QString path = dictionary->currentData().toString();
        if (path.isEmpty()) {
            return false;
        }
        if (*loaded == path) {
            return true;
        }
        *dict = {};
        loaded->clear();
        if (!dict->load_files(QFile::encodeName(path).toStdString())) {
            say(QStringLiteral("The dictionary %1 could not be read.").arg(path));
            return false;
        }
        *loaded = path;
        QSettings().setValue(QStringLiteral("spell/dictionary"), path);
        if (QFile f(custom_words_file()); f.open(QIODevice::ReadOnly)) {
            for (const QByteArray& line : f.readAll().split('\n')) {
                if (const QByteArray w = line.trimmed(); !w.isEmpty()) {
                    dict->add(w.toStdString());
                }
            }
        }
        return true;
    };

    // Asks the engine for the texts, with one change made first when `c.change`.
    const auto ask = [this](core::SpellTextsCommand c) -> Texts {
        static std::uint64_t serial = 0;
        c.id = ++serial;
        engine_->submit(c);
        for (int i = 0; i < 5000; ++i) {
            engine_->consume_snapshot();
            if (const auto& s = engine_->snapshot(); s.spell_id == c.id) {
                return s.spell_texts;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return nullptr;
    };

    // The word found, in the line it is in.
    const auto show = [=, this] {
        const core::SpellText& t = check->texts[check->text];
        const std::size_t cut = 60;
        std::size_t a = check->at.begin > cut ? check->at.begin - cut : 0;
        std::size_t b = std::min(t.content.size(), check->at.begin + check->at.length + cut);
        const auto inside = [&](std::size_t i) { return i < t.content.size() && (t.content[i] & 0xC0) == 0x80; };
        while (inside(a)) ++a;
        while (inside(b)) ++b;
        const auto html = [&](std::size_t from, std::size_t to_) {
            return QString::fromStdString(t.content.substr(from, to_ - from)).toHtmlEscaped();
        };
        const std::size_t end = check->at.begin + check->at.length;
        context->setText((a > 0 ? QStringLiteral("…") : QString()) + html(a, check->at.begin) + QStringLiteral("<b>") +
                         html(check->at.begin, end) + QStringLiteral("</b>") + html(end, b) +
                         (b < t.content.size() ? QStringLiteral("…") : QString()));
        suggestions->clear();
        const std::string word = check->word();
        for (const std::string& s : dict->suggest(word)) {
            suggestions->addItem(QString::fromStdString(s));
        }
        to->setText(suggestions->count() > 0 ? suggestions->item(0)->text() : QString::fromStdString(word));
        to->selectAll();
        enable(true);
        // The text itself, in the middle of the window and large enough to read.
        engine_->submit(core::SelectHandleCommand{t.handle});
        core::Vec2 center;
        double scale = 1.0;
        int w = 0;
        int h = 0;
        if (t.space == engine_->snapshot().active_space && viewport_->current_view(center, scale) &&
            viewport_->viewport_size(w, h) && w > 0 && h > 0) {
            const core::Vec2 size = t.hi - t.lo;
            const double fit = 0.6 * std::min(w / std::max(size.x, 1e-9), h / std::max(size.y, 1e-9));
            const double readable = t.height > 0.0 ? 14.0 / t.height : scale;
            viewport_->set_view((t.lo + t.hi) * 0.5, std::min(std::max(scale, readable), std::max(fit, readable)));
        }
    };

    // Takes the texts as they are after a change; the ones checked keep their place.
    const auto refresh = [=](const Texts& now) {
        if (now == nullptr) {
            return;
        }
        for (core::SpellText& t : check->texts) {
            for (const core::SpellText& n : *now) {
                if (n.order == t.order && n.part == t.part) {
                    t = n;
                    break;
                }
            }
        }
    };

    const auto replace_word = [=, this](const std::string& with) {
        const core::SpellText& t = check->texts[check->text];
        core::SpellTextsCommand c;
        c.change = true;
        c.order = t.order;
        c.part = t.part;
        c.nth = check->nth;
        c.find = check->word();
        c.replace = with;
        c.group = processor_->begin_group();
        const std::size_t before = t.content.size();
        const std::size_t end = check->at.begin + check->at.length;
        refresh(ask(std::move(c)));
        const std::size_t after = check->texts[check->text].content.size();
        check->from = after + end > before ? after + end - before : 0;
        check->changed += after != before || check->word() == with ? 1 : 0;
    };

    // Goes on to the next word that is not in the dictionary.
    const auto next = std::make_shared<std::function<void()>>();
    *next = [=, this] {
        for (; check->text < check->texts.size(); ++check->text, check->from = 0) {
            bool again = true;
            while (again) {
                again = false;
                const core::SpellText& t = check->texts[check->text];
                const std::vector<core::text::TextWord> words = core::text::spell_words(t.content, t.multiline);
                for (std::size_t i = 0; i < words.size(); ++i) {
                    if (words[i].begin < check->from) {
                        continue;
                    }
                    const auto spelled = [&](std::size_t k) { return t.content.substr(words[k].begin, words[k].length); };
                    const std::string w = spelled(i);
                    if (check->ignored.contains(w) || dict->correct(w)) {
                        continue;
                    }
                    check->at = words[i];
                    check->nth = 1;
                    for (std::size_t k = 0; k < i; ++k) {
                        check->nth += spelled(k) == w ? 1 : 0;
                    }
                    if (const auto it = check->always.find(w); it != check->always.end()) {
                        replace_word(it->second);
                        again = true; // the text is another now
                        break;
                    }
                    show();
                    return;
                }
            }
        }
        check->running = false;
        enable(false);
        suggestions->clear();
        to->clear();
        say(QStringLiteral("Spelling check complete.") +
            (check->changed > 0 ? QStringLiteral(" %1 changed.").arg(check->changed) : QString()));
        start->setEnabled(true);
        start->setDefault(true);
    };

    const auto go = [=] {
        if (!load()) {
            return;
        }
        core::SpellTextsCommand c;
        c.selection_only = where->currentIndex() == 1;
        const Texts texts = ask(std::move(c));
        *check = {};
        if (texts == nullptr || texts->empty()) {
            say(where->currentIndex() == 1 ? QStringLiteral("There is no text in the selection.")
                                           : QStringLiteral("There is no text in the drawing."));
            return;
        }
        check->texts = *texts;
        check->running = true;
        start->setEnabled(false);
        change->setDefault(true);
        (*next)();
    };
    const auto skip = [=] { check->from = check->at.begin + check->at.length; };

    connect(start, &QPushButton::clicked, dlg, go);
    connect(ignore, &QPushButton::clicked, dlg, [=] {
        skip();
        (*next)();
    });
    connect(ignore_all, &QPushButton::clicked, dlg, [=] {
        check->ignored.insert(check->word());
        (*next)();
    });
    connect(change, &QPushButton::clicked, dlg, [=] {
        if (const std::string with = to->text().toStdString(); with != check->word()) {
            replace_word(with);
        } else {
            skip();
        }
        (*next)();
    });
    connect(change_all, &QPushButton::clicked, dlg, [=] {
        if (const std::string with = to->text().toStdString(); with != check->word()) {
            check->always[check->word()] = with;
        } else {
            check->ignored.insert(check->word());
        }
        (*next)();
    });
    connect(add, &QPushButton::clicked, dlg, [=] {
        const std::string word = check->word();
        const QString path = custom_words_file();
        QDir().mkpath(QFileInfo(path).path());
        QFile f(path);
        if (!f.open(QIODevice::Append) || f.write(QByteArray::fromStdString(word) + '\n') < 0) {
            QMessageBox::warning(dlg, QStringLiteral("Check Spelling"),
                                 QStringLiteral("The word could not be saved in %1.").arg(path));
        }
        dict->add(word);
        (*next)();
    });
    connect(suggestions, &QListWidget::currentTextChanged, dlg, [=](const QString& s) {
        if (!s.isEmpty()) {
            to->setText(s);
        }
    });
    connect(suggestions, &QListWidget::itemDoubleClicked, dlg, [=] { change->click(); });
    connect(dictionary, &QComboBox::currentIndexChanged, dlg, [=] {
        if (load() && check->running) {
            (*next)(); // the word shown may be right in this language
        }
    });
    connect(browse, &QPushButton::clicked, dlg, [=] {
        const QString file = QFileDialog::getOpenFileName(dlg, QStringLiteral("Choose Dictionary"), QString(),
                                                          QStringLiteral("Hunspell dictionaries (*.dic)"));
        if (file.isEmpty()) {
            return;
        }
        const QFileInfo f(file);
        const QString base = f.dir().filePath(f.completeBaseName());
        int i = dictionary->findData(base);
        if (i < 0) {
            dictionary->addItem(f.completeBaseName(), base);
            i = dictionary->count() - 1;
        }
        dictionary->setCurrentIndex(i);
        start->setEnabled(!check->running);
    });
    connect(dlg, &QObject::destroyed, this, [next] {
        *next = nullptr; // it holds itself
    });
    dlg->setModal(true); // the texts are found by their place in this drawing
    dlg->show();
    if (dictionary->count() > 0 && !engine_->snapshot().text_edit_targets.empty()) {
        go();
    }
}

} // namespace musacad::ui
