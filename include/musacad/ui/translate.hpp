// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <QCoreApplication>
#include <QString>
#include <QStringList>

class QAction;

namespace musacad::ui {

/// Texts shown to the user: `Text::tr("Open Drawing")`. One context for the whole interface,
/// so a word is translated once. The same English word with two meanings gets a second
/// argument that tells them apart: `Text::tr("Open", "not closed")`.
struct Text {
    Q_DECLARE_TR_FUNCTIONS(Text)
};

struct Language {
    QString code; ///< "es", "pt_BR"
    QString name; ///< in the language itself: "Español"
};

/// The languages this build has, English first.
[[nodiscard]] std::vector<Language> languages();

/// Turns the interface to `code`, or to the system's language when it is empty. Before the first
/// window: a window that is there keeps its texts. A language or text that is missing is
/// English. Numbers keep the point whatever the language.
void load_language(const QString& code);

/// The code of the language in use, "en" for English.
[[nodiscard]] QString language();

/// The language chosen in Options, empty for the system's.
[[nodiscard]] QString chosen_language();
void choose_language(const QString& code);

/// A text of the engine or of a command, which do not use Qt and speak English: a message, a
/// prompt, a command's description, the label of a property. tools/messages.py lists them,
/// with %1, %2 where a value goes. An unknown text comes back as it is.
[[nodiscard]] QString shown(std::string_view text);
[[nodiscard]] QString shown(const QString& text);
[[nodiscard]] inline QString shown(const char* text) { return shown(std::string_view(text)); }

/// The text of an action whose English name is also what the settings and workspaces keep.
void set_name(QAction* action, const QString& english);
[[nodiscard]] QString english_name(const QAction* action);

/// What the user typed at the English `prompt`, as the command expects it. The options in
/// the brackets work in the language on screen; anything else, and `_English`, is unchanged.
[[nodiscard]] std::string answer(const std::string& prompt, const std::string& typed);

/// The options in a prompt's brackets: `[Close/Undo]`.
[[nodiscard]] QStringList prompt_options(const QString& prompt);

/// The option number `index` of a prompt's brackets matched by `typed`: the capitals, or the
/// start of the word that has them. -1 when there is none.
[[nodiscard]] int option_at(const QString& prompt, const QString& typed);

} // namespace musacad::ui
