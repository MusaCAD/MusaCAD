// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
//
// MUSACAD_SELFTEST=language: every language of the program, checked for what the commands
// depend on -- the values in a message and the options of a prompt -- and typed in once.

#include <cstdio>
#include <set>
#include <span>
#include <string>

#include <QCoreApplication>
#include <QRegularExpression>

#include "musacad/ui/main_window.hpp"
#include "musacad/ui/translate.hpp"

namespace musacad::ui {

std::span<const char* const> message_catalog();

namespace {

std::set<QString> values_of(const QString& text) {
    static const QRegularExpression value(QStringLiteral("%L?[1-9]"));
    std::set<QString> out;
    for (auto it = value.globalMatch(text); it.hasNext();) {
        out.insert(it.next().captured());
    }
    return out;
}

QString typed_part(const QString& option) {
    QString out;
    for (const QChar c : option) {
        out += c.isUpper() || c.isDigit() ? QString(c) : QString();
    }
    return out;
}

/// What the user can type at a prompt. Two options with the same capitals count once.
std::set<QString> keys_of(const QStringList& options) {
    std::set<QString> out;
    for (const QString& option : options) {
        out.insert(typed_part(option));
    }
    return out;
}

} // namespace

bool MainWindow::selftest_language() {
    bool all = true;
    const auto check = [&all](const QString& what, bool ok) {
        std::printf("[selftest] %s: %s\n", qPrintable(what), ok ? "PASS" : "FAIL");
        all = all && ok;
    };
    const QString before = language();

    load_language(QStringLiteral("xx"));
    check(QStringLiteral("an unknown language is English"),
          language() == QStringLiteral("en") && shown("Command: ") == QStringLiteral("Command: "));

    for (const Language& l : languages()) {
        if (l.code == QStringLiteral("en")) {
            continue;
        }
        load_language(l.code);
        int wrong = 0;
        int done = 0;
        for (const char* source : message_catalog()) {
            const QString english = QString::fromUtf8(source);
            const QString text = QCoreApplication::translate("Messages", source);
            if (text == english) {
                continue;
            }
            ++done;
            const QStringList from = prompt_options(english);
            const QStringList to = prompt_options(text);
            // Options with small letters are words to choose from; the others are codes.
            const bool words = from.size() > 1 && from.join(QString()) != from.join(QString()).toUpper();
            if (values_of(english) != values_of(text) || from.size() != to.size() ||
                (words && keys_of(to).size() < keys_of(from).size())) {
                std::printf("  %s\n    %s\n", source, qPrintable(text));
                ++wrong;
            }
        }
        check(QStringLiteral("%1: %2 messages keep their values and options").arg(l.name).arg(done), wrong == 0 && done > 0);
    }

    load_language(QStringLiteral("es"));
    if (language() == QStringLiteral("es")) {
        const std::string prompt = "Specify next point or [Close/Undo]: ";
        const QStringList options = prompt_options(shown(prompt));
        check(QStringLiteral("options work in the language, in full, and in English with an underscore"),
              options.size() == 2 && answer(prompt, typed_part(options[0]).toLower().toStdString()) == "C" &&
                  answer(prompt, options[1].toStdString()) == "U" &&
                  answer("Rotate arrayed objects? [Yes/No] <Y>: ", "si") == "Y" && answer(prompt, "_U") == "_U" &&
                  answer(prompt, "10,20") == "10,20");
        const QString message = shown("Cannot open /tmp/My plan.dxf.");
        check(QStringLiteral("a message takes its values along, and an unknown one stays"),
              message.contains(QStringLiteral("/tmp/My plan.dxf")) && !message.startsWith(QStringLiteral("Cannot")) &&
                  shown("Qwerty 12 asdf") == QStringLiteral("Qwerty 12 asdf"));
        check(QStringLiteral("a value a command wrote with printf is found too"),
              !shown("Specify maximum length of arc <0.5000>: ").startsWith(QStringLiteral("Specify")) &&
                  shown("Specify maximum length of arc <0.5000>: ").contains(QStringLiteral("<0.5000>")));
        check(QStringLiteral("numbers keep the point"), QString::number(2.5) == QStringLiteral("2.5") &&
                                                           QStringLiteral("%L1").arg(2.5) == QStringLiteral("2.5"));
    }
    load_language(before);
    return all;
}

} // namespace musacad::ui
