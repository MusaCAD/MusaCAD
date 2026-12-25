<!-- SPDX-License-Identifier: LGPL-3.0-or-later -->
<!-- Copyright (C) 2026 Pranay Kiran -->

# Translating Musa CAD

Each language is one file here: `musacad_es.ts` is Spanish. It is a Qt translation file, which
[Qt Linguist](https://doc.qt.io/qt-6/linguist-translators.html), Weblate, Crowdin and most other
translation tools open. You do not need to write code.

A text without a translation shows in English, so a language can start small. The menus, the
ribbon and the windows (`Commands` and `Text`) are the best place to begin.

## Start or correct a language

The easiest way is [on Weblate](https://hosted.weblate.org/projects/musacad/musacad/), in your browser.
Weblate sends the translations to this repository in a pull request, so there is nothing else to do.
To work on the files instead:

1. Copy `musacad_es.ts` to `musacad_<code>.ts`, with the code of your language: `fr`, `de`,
   `pt_BR`. Empty its translations, or run the command under *After the program changes*, which
   makes a new file.
2. Translate in Qt Linguist.
3. Send the file in a pull request, or attach it to an issue.

Mark a translation as finished when you are sure of it. Unfinished ones are used too, and tell
others what still needs a look.

## Rules

- **`%1`, `%2`** are values such as a length or a file name. Keep each of them. The order can
  change.
- **Options of a prompt.** In `Specify next point or [Close/Undo]:` keep the brackets, the
  slashes, the number of options and their order. The capital letters are what the user types,
  so each option of a prompt needs its own: `[Cerrar/desHacer]` is typed as `C` and `H`. Use
  letters that are easy to type. `_Close` and `_C` always work in English, so scripts and
  macros run in every language.
- **Command names** in capitals (`LINE`, `VPCLIP`) and system variables stay in English.
- Keep `<b>` and other tags, the line breaks, a colon at the end and the spaces around a text.
- Ribbon buttons are narrow. A short word is better than an exact one.
- Decimal numbers keep the point in every language, because a comma separates X from Y.

## Try it

Build Musa CAD (see [docs/BUILD.md](../docs/BUILD.md)) and choose the language in
**File > Options**, or start it with `MUSACAD_LANGUAGE=es`. This checks the values and the
options of every language:

```
MUSACAD_SELFTEST=language ./musacad_app
```

## After the program changes

The engine and the commands do not use Qt. `tools/messages.py` collects their texts into
`src/ui/message_catalog.cpp`, and Qt's `lupdate` then updates the files here:

```
python3 tools/messages.py
lupdate -no-obsolete -locations none -source-language en \
    -I include src/ui src/app include -ts translations/musacad_*.ts
```

In the code of the windows, a text the user sees is written `Text::tr("Open Drawing")`. Messages
of the engine and of commands stay plain English. The window translates them when it shows
them.
