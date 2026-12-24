// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/translate.hpp"

#include <algorithm>
#include <memory>
#include <optional>
#include <span>

#include <QAction>
#include <QDir>
#include <QHash>
#include <QLibraryInfo>
#include <QLocale>
#include <QSettings>
#include <QStringList>
#include <QTranslator>

namespace musacad::ui {

std::span<const char* const> message_catalog(); // message_catalog.cpp, from tools/messages.py

namespace {

const QString kFolder = QStringLiteral(":/i18n");
const QString kSetting = QStringLiteral("ui/language");

/// "Circle: radius %1." cut at its values.
struct Template {
    QStringList pieces;
    QList<int> values; ///< the number after each %
    QString translated;
    qsizetype letters = 0;
};

struct State {
    QString code = QStringLiteral("en");
    QTranslator* program = nullptr;
    QTranslator* qt = nullptr;
    std::vector<Template> templates; ///< the most specific first
    QHash<QString, QString> seen;    ///< prompts and messages come again and again
};

State& state() {
    static State s;
    return s;
}

QString exact(const QString& text) {
    const QByteArray key = text.toUtf8();
    for (const char* context : {"Messages", "Commands", "Names", "Text"}) {
        if (QString t = QCoreApplication::translate(context, key.constData()); t != text) {
            return t;
        }
    }
    return {};
}

Template cut(const QString& source) {
    Template t;
    QString piece;
    for (qsizetype i = 0; i < source.size(); ++i) {
        if (source[i] == QLatin1Char('%') && i + 1 < source.size() && source[i + 1].isDigit() && source[i + 1] != QLatin1Char('0')) {
            t.pieces << piece;
            t.values << source[i + 1].digitValue();
            piece.clear();
            ++i;
        } else {
            piece += source[i];
        }
    }
    t.pieces << piece;
    for (const QString& p : t.pieces) {
        t.letters += p.size();
    }
    return t;
}

/// The values of `text` when it has the form of `t`.
std::optional<QStringList> match(const Template& t, const QString& text) {
    if (text.size() < t.letters || !text.startsWith(t.pieces.front()) || !text.endsWith(t.pieces.back())) {
        return std::nullopt;
    }
    QStringList values;
    qsizetype at = t.pieces.front().size();
    const qsizetype last = text.size() - t.pieces.back().size();
    for (qsizetype i = 1; i < t.pieces.size(); ++i) {
        const bool end = i + 1 == t.pieces.size();
        const qsizetype next = end ? last : text.indexOf(t.pieces[i], at);
        if (next < at || next > last) {
            return std::nullopt;
        }
        values << text.mid(at, next - at);
        at = next + t.pieces[i].size();
    }
    return values;
}

QString translated(const QString& text, int depth) {
    if (QString t = exact(text); !t.isEmpty()) {
        return t;
    }
    for (const Template& t : state().templates) {
        std::optional<QStringList> values = match(t, text);
        if (!values) {
            continue;
        }
        // A message can carry another one ("Import failed: ..."); a name stays a name.
        for (QString& v : *values) {
            if (depth < 3 && v.contains(QLatin1Char(' '))) {
                v = translated(v, depth + 1);
            }
        }
        QString out;
        const Template to = cut(t.translated);
        for (qsizetype i = 0; i < to.pieces.size(); ++i) {
            out += to.pieces[i];
            if (i < to.values.size()) {
                const qsizetype n = t.values.indexOf(to.values[i]);
                out += n >= 0 ? values->at(n) : QString();
            }
        }
        return out;
    }
    if (depth == 0 && text.contains(QLatin1Char('\n'))) {
        QStringList lines = text.split(QLatin1Char('\n'));
        for (QString& line : lines) {
            line = translated(line, 1);
        }
        return lines.join(QLatin1Char('\n'));
    }
    return text;
}

/// The part of an option that has to be typed: "U" of Undo, "X" of eXit, "LType" of LType.
QString capitals(const QString& option) {
    QString out;
    for (const QChar c : option) {
        if (c.isUpper() || c.isDigit()) {
            out += c;
        }
    }
    return out.isEmpty() ? option.trimmed() : out;
}

} // namespace

QStringList prompt_options(const QString& prompt) {
    const qsizetype open = prompt.indexOf(QLatin1Char('['));
    const qsizetype close = open < 0 ? -1 : prompt.indexOf(QLatin1Char(']'), open);
    return close < 0 ? QStringList{} : prompt.mid(open + 1, close - open - 1).split(QLatin1Char('/'));
}

std::vector<Language> languages() {
    std::vector<Language> out{{QStringLiteral("en"), QStringLiteral("English")}};
    for (QString file : QDir(kFolder).entryList({QStringLiteral("musacad_*.qm")}, QDir::Files, QDir::Name)) {
        QTranslator translator;
        const bool loaded = translator.load(file, kFolder);
        file.chop(3);
        const QString code = file.mid(8);
        //: The name of this language, in the language itself: "Français", "Deutsch". The list of
        //: languages shows it.
        const char* const own_name = QT_TRANSLATE_NOOP("Language", "English");
        const QString name = loaded ? translator.translate("Language", own_name) : QString();
        out.push_back({code, name.isEmpty() ? code : name});
    }
    return out;
}

void load_language(const QString& code) {
    State& s = state();
    for (QTranslator** t : {&s.program, &s.qt}) {
        delete *t; // which also removes it from the program
        *t = nullptr;
    }
    s.code = QStringLiteral("en");
    s.templates.clear();
    s.seen.clear();
    // The list has the user's languages in order. English among them stops the search: whoever
    // reads English first does not want the second choice.
    for (QString wanted : code.isEmpty() ? QLocale::system().uiLanguages() : QStringList{code}) {
        wanted.replace(QLatin1Char('-'), QLatin1Char('_'));
        if (wanted == QStringLiteral("en") || wanted.startsWith(QStringLiteral("en_")) || wanted == QStringLiteral("C")) {
            return;
        }
        auto program = std::make_unique<QTranslator>();
        // load() also tries the language without its region: pt for pt_PT.
        if (!program->load(QStringLiteral("musacad_") + wanted, kFolder)) {
            continue;
        }
        s.program = program.release();
        s.code = wanted;
        // Qt's own texts: OK, Cancel, the file and color windows. A build of Qt without them
        // leaves these in English.
        auto qt = std::make_unique<QTranslator>();
        if (qt->load(QStringLiteral("qtbase_") + wanted, kFolder) ||
            qt->load(QStringLiteral("qtbase_") + wanted, QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
            s.qt = qt.release();
            QCoreApplication::installTranslator(s.qt);
        }
        QCoreApplication::installTranslator(s.program);
        for (const char* source : message_catalog()) {
            const QString english = QString::fromUtf8(source);
            Template t = cut(english);
            if (t.values.isEmpty()) {
                continue;
            }
            t.translated = QCoreApplication::translate("Messages", source);
            if (t.translated != english) {
                s.templates.push_back(std::move(t));
            }
        }
        std::ranges::stable_sort(s.templates, std::ranges::greater{}, &Template::letters);
        return;
    }
}

QString language() { return state().code; }

QString chosen_language() { return QSettings().value(kSetting).toString(); }

void choose_language(const QString& code) {
    QSettings settings;
    if (code.isEmpty()) {
        settings.remove(kSetting);
    } else {
        settings.setValue(kSetting, code);
    }
}

QString shown(std::string_view text) {
    const QString english = QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
    State& s = state();
    if (s.program == nullptr || english.isEmpty()) {
        return english;
    }
    if (const auto it = s.seen.constFind(english); it != s.seen.constEnd()) {
        return *it;
    }
    if (s.seen.size() > 2000) {
        s.seen.clear();
    }
    return *s.seen.insert(english, translated(english, 0));
}

QString shown(const QString& text) {
    return state().program == nullptr ? text : shown(std::string_view(text.toStdString()));
}

void set_name(QAction* action, const QString& english) {
    action->setText(shown(english));
    action->setProperty("englishName", english);
}

QString english_name(const QAction* action) {
    const QVariant name = action->property("englishName");
    return name.isValid() ? name.toString() : action->text();
}

int option_at(const QString& prompt, const QString& typed) {
    // "si" is typed for "Sí".
    const auto plain = [](const QString& text) {
        QString out;
        for (const QChar c : text.normalized(QString::NormalizationForm_D)) {
            if (c.category() != QChar::Mark_NonSpacing) {
                out += c;
            }
        }
        return out;
    };
    const QStringList list = prompt_options(plain(prompt));
    const QString t = plain(typed.trimmed());
    if (t.isEmpty()) {
        return -1;
    }
    for (qsizetype i = 0; i < list.size(); ++i) {
        if (capitals(list[i]).compare(t, Qt::CaseInsensitive) == 0) {
            return static_cast<int>(i);
        }
    }
    for (qsizetype i = 0; i < list.size(); ++i) {
        // More of the word than its capitals: "und" for Undo.
        const QString option = list[i].trimmed();
        if (t.size() >= capitals(option).size() && option.startsWith(t, Qt::CaseInsensitive) &&
            t.startsWith(capitals(option), Qt::CaseInsensitive)) {
            return static_cast<int>(i);
        }
        if (option.compare(t, Qt::CaseInsensitive) == 0) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::string answer(const std::string& prompt, const std::string& typed) {
    if (state().program == nullptr) {
        return typed;
    }
    const QString english = QString::fromStdString(prompt);
    const QString local = shown(prompt);
    const QStringList from = prompt_options(local);
    const QStringList to = prompt_options(english);
    const int at = from.size() == to.size() ? option_at(local, QString::fromStdString(typed)) : -1;
    return at < 0 ? typed : capitals(to[at]).toStdString();
}

} // namespace musacad::ui
