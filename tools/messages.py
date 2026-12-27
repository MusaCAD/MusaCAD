#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Pranay Kiran
"""Collects the texts of the engine, the commands and the ribbon for translation.

The engine and the commands do not use Qt, so they cannot mark their own texts. This reads
their sources and writes src/ui/message_catalog.cpp, where lupdate finds the texts and the
program finds the form of a message with values in it: "Circle: radius " + value is listed
as "Circle: radius %1".

    tools/messages.py            write the catalog
    tools/messages.py --check    fail when it is out of date
"""

import itertools
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
CATALOG = ROOT / "src/ui/message_catalog.cpp"

TOKEN = re.compile(
    r"//[^\n]*|/\*.*?\*/|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])+'|[A-Za-z_]\w*|\d[\w.']*|::|->|\s+|.", re.S)

# The functions whose argument is shown to the user.
SHOWN = {"echo", "report", "set_prompt", "append_line", "failure", "set_status", "refuse", "fail"}
SHOWN_NAMES = {"error", "message", "err"}  # `error = "..."`, `return "..."` in functions of texts
UI_SHOWN = {"append_line", "echo"}
NAMED = {"main_window.cpp", "viewport_window.cpp", "block_states_dialog.cpp", "dimstyle_dialog.cpp", "layer_dialog.cpp"}
OPEN, CLOSE = "([{", ")]}"


TEST = re.compile(r"^\S[^\n]*(?:selftest|debug_|_shot)\w*\([^\n]*\{\n.*?^\}\n", re.S | re.M)


def tokens(text):
    out = [t for t in TOKEN.findall(text) if not t.isspace() and not t.startswith(("//", "/*"))]
    return out


def unquote(literal):
    return literal[1:-1]


def group_end(toks, i):
    """The index after the group that opens at i."""
    depth = 0
    while i < len(toks):
        if toks[i] in OPEN:
            depth += 1
        elif toks[i] in CLOSE:
            depth -= 1
            if depth == 0:
                return i + 1
        i += 1
    return i


def split_top(toks, separator):
    parts, depth, current = [], 0, []
    for t in toks:
        if t in OPEN:
            depth += 1
        elif t in CLOSE:
            depth -= 1
        if t == separator and depth == 0:
            parts.append(current)
            current = []
        else:
            current.append(t)
    parts.append(current)
    return parts


VALUE = None  # a piece that the program fills in


def alternatives(toks):
    """Every form an expression of strings can take, each a list of texts and VALUEs."""
    if not toks:
        return [[]]
    # a ? b : c
    depth = 0
    for i, t in enumerate(toks):
        if t in OPEN:
            depth += 1
        elif t in CLOSE:
            depth -= 1
        elif t == "?" and depth == 0:
            nested, d = 0, 0
            for j in range(i + 1, len(toks)):
                if toks[j] in OPEN:
                    d += 1
                elif toks[j] in CLOSE:
                    d -= 1
                elif d == 0 and toks[j] == "?":
                    nested += 1
                elif d == 0 and toks[j] == ":":
                    if nested == 0:
                        return alternatives(toks[i + 1:j]) + alternatives(toks[j + 1:])
                    nested -= 1
            return [[VALUE]]
    parts = split_top(toks, "+")
    if len(parts) > 1:
        forms = [[]]
        for part in parts:
            forms = [f + a for f, a in itertools.product(forms, alternatives(part))]
            if len(forms) > 64:
                return []
        return forms
    if all(t.startswith('"') for t in toks):
        return [["".join(unquote(t) for t in toks)]]
    if toks[0] == "(" and group_end(toks, 0) == len(toks):
        return alternatives(toks[1:-1])
    # std::string("...") and std::string{"..."}
    if toks[:3] == ["std", "::", "string"] and len(toks) > 4 and toks[3] in "({" and group_end(toks, 3) == len(toks):
        return alternatives(split_top(toks[4:-1], ",")[0])
    return [[VALUE]]


def as_text(form):
    text, n, last_value = "", 0, False
    for piece in form:
        if piece is VALUE:
            if last_value:
                continue  # two values with nothing between them are one
            n += 1
            text += f"%{n}"
        else:
            text += piece
        last_value = piece is VALUE or (last_value and not piece)
    return text


# A part of a message, the keywords of an option, a damaged file's record: these stay in English.
SKIP = re.compile(r".*[A-Za-z,(] +$|[A-Z0-9 ,]+$|.*malformed [A-Z%]|[a-z/: ]+ [A-Z/]+$")
# Names in the drawing or of products.
FIXED = {"ByBlock", "ByLayer", "Continuous", "Dashed", "Hidden", "Standard", "AppImage", "Flatpak", "Walls", "Osnap"}


def wanted(text):
    if SKIP.match(text) and not text.endswith(": "):
        return False
    plain = re.sub(r"%\d", "", text)
    plain = re.sub(r"\\.", " ", plain)
    return re.search(r"[A-Za-z]{2}", plain) is not None and len(re.findall(r"[A-Za-z]", plain)) >= 3


def messages(path, functions=None):
    toks = tokens(TEST.sub("", path.read_text()))
    for i, t in enumerate(toks[:-1]):
        if t in (functions or SHOWN) and toks[i + 1] == "(":
            args = split_top(toks[i + 2:group_end(toks, i + 1) - 1], ",")
            for form in alternatives(args[0]):
                yield as_text(form)
        elif functions is None and (t in SHOWN_NAMES and toks[i + 1] == "=" and i + 2 < len(toks) or t == "return"):
            start = i + (1 if t == "return" else 2)
            end, depth = start, 0
            while end < len(toks) and not (toks[end] == ";" and depth == 0) and depth >= 0:
                depth += (toks[end] in OPEN) - (toks[end] in CLOSE)
                end += 1
            piece = toks[start:end]
            if any(p.startswith('"') and " " in p for p in piece):
                for form in alternatives(piece):
                    text = as_text(form)
                    if " " in text.strip():
                        yield text


def sentences(path):
    """Whole texts kept in tables and variables, shown later. Not the parts of a longer one."""
    toks = tokens(TEST.sub("", path.read_text()))
    i = 0
    while i < len(toks):
        if toks[i].startswith('"'):
            j = i
            while j < len(toks) and toks[j].startswith('"'):
                j += 1
            text = "".join(unquote(t) for t in toks[i:j])
            if toks[i - 1] not in ("+", "+=", "<<") and toks[j] != "+" and re.match(r"[A-Z<].* ", text) and "assets/" not in text:
                yield text
            i = j
        else:
            i += 1


def descriptions(path):
    """The one-line help of commands and system variables."""
    toks = tokens(path.read_text())
    i = 0
    while i < len(toks):
        if toks[i].startswith('"'):
            j = i
            while j < len(toks) and toks[j].startswith('"'):
                j += 1
            text = "".join(unquote(t) for t in toks[i:j])
            if re.match(r"[A-Z]", text) and " " in text and text.rstrip().endswith((".", ")", "?")):
                yield text
            i = j
        else:
            i += 1


NAME = re.compile(r"[A-Z][a-z]|[A-Z] ?[a-z]")


def names(path):
    """The labels in tables: {"Uppercase", "Lowercase"}."""
    toks = tokens(TEST.sub("", path.read_text()))
    for i in range(2, len(toks)):
        if toks[i].startswith('"') and toks[i - 1] in ("{", ",", "(", "?", ":", "=", "return") and toks[i + 1] != "+":
            j = i
            while toks[j].startswith('"'):
                j += 1
            text = "".join(unquote(t) for t in toks[i:j])
            if NAME.match(text) and text not in FIXED and toks[i - 2] not in ("QStringLiteral", "tr", "check", "find", "fprintf", "Rgb") and toks[j] != "+":
                yield text


RIBBON = {"add_tab": [0], "add_contextual_tab": [0], "add_panel": [1], "small": [2], "large": [1], "small_split": [2],
          "large_split": [1], "action": [1], "macro": [0], "add_button": [1], "bedit_cmd": [1], "block_cmd": [0],
          "add_small": [2], "add_dropdown": [1], "add_small_dropdown": [2], "todo_small": [2], "add_placeholder": [1],
          "vp_action": [1], "nav_action": [1], "qat": [1], "toggle": [1], "set_dialog_launcher": [0],
          "make_mode_action": [3], "add_app_shortcut": [1], "command_tab": [0], "QDockWidget": [0]}


def ribbon(path):
    toks = tokens(path.read_text())
    for i, t in enumerate(toks[:-1]):
        if t in RIBBON and toks[i + 1] == "(":
            args = split_top(toks[i + 2:group_end(toks, i + 1) - 1], ",")
            for n in RIBBON[t]:
                if n < len(args):
                    for k, lit in enumerate(args[n]):
                        if lit.startswith('"') and (k == 0 or not args[n][k - 1].startswith('"')):
                            text = "".join(unquote(x) for x in itertools.takewhile(lambda x: x.startswith('"'), args[n][k:]))
                            yield text


# A value as printf writes it: %.4f, %s, %u.
PRINTF = re.compile(r"(?<!%)%[-+#0-9.]*(?:l|ll|z)?[dufgsc](?![A-Za-z])")


def numbered(text):
    """"PDMODE=%u  PDSIZE=%s" as "PDMODE=%1  PDSIZE=%2", the form the window looks for."""
    if re.search(r"%\d", text) or not PRINTF.search(text):
        return text
    count = itertools.count(1)
    return PRINTF.sub(lambda _: f"%{next(count)}", text).replace("%%", "%")


def catalog():
    found = {"Messages": set(), "Commands": set(), "Names": set()}
    for folder in ("src/core", "src/command"):
        for path in sorted((ROOT / folder).rglob("*.cpp")):
            found["Messages"].update(filter(wanted, messages(path)))
            if folder == "src/command" and path.name != "script.cpp" or path.name == "geometry_engine.cpp":
                found["Messages"].update(filter(wanted, sentences(path)))
    found["Commands"].update(filter(wanted, descriptions(ROOT / "src/command/command_registry.cpp")))
    for name in ("ribbon_layout.cpp", "main_window.cpp"):
        found["Commands"].update(filter(lambda t: re.search("[A-Za-z]{2}", t) and "/" != t[:1] and "assets/" not in t,
                                        ribbon(ROOT / "src/ui" / name)))
    # Messages of the window itself, which go through the command line like the others.
    for path in sorted((ROOT / "src/ui").glob("*.cpp")):
        if path.name.endswith("_tests.cpp") or path == CATALOG:
            continue
        found["Messages"].update(filter(wanted, messages(path, UI_SHOWN)))
        if path.name in NAMED:
            found["Names"].update(names(path))
    for path in ("src/core/properties_registry.cpp", "src/core/measurements.cpp", "include/musacad/core/units.hpp"):
        found["Names"].update(names(ROOT / path))
    # The labels of the value fields at the cursor.
    fields = (ROOT / "src/command/dyn_fields.cpp").read_text(encoding="utf-8")
    found["Names"].update(re.findall(r'"([A-Z][a-z]+(?: [a-z]+)*)"', fields))
    found["Messages"] = {numbered(t) for t in found["Messages"]}
    found["Names"] -= found["Commands"] | found["Messages"]
    return found


def main():
    found = catalog()
    lines = ["// SPDX-License-Identifier: LGPL-3.0-or-later\n", "// Copyright (C) 2026 Pranay Kiran\n\n",
             "// Written by tools/messages.py from the sources. Do not edit.\n\n",
             "#include <span>\n\n#include <QtGlobal>\n\n", "namespace musacad::ui {\n\n",
             "std::span<const char* const> message_catalog();\n\n",
             "std::span<const char* const> message_catalog() {\n"]
    for context in found:
        # Only messages have values in them; the others are here for the translators.
        kept = "static constexpr const char* kMessages[]" if context == "Messages" else f"[[maybe_unused]] static constexpr const char* k{context}[]"
        lines += [f"    {kept} = {{\n"]
        lines += [f'        QT_TRANSLATE_NOOP("{context}", "{t}"),\n' for t in sorted(found[context])]
        lines += ["    };\n"]
    lines += ["    return kMessages;\n}\n\n} // namespace musacad::ui\n"]
    text = "".join(lines)
    if "--check" in sys.argv[1:]:
        if not CATALOG.exists() or CATALOG.read_text() != text:
            sys.exit(f"{CATALOG.relative_to(ROOT)} is out of date: run tools/messages.py")
        return
    CATALOG.write_text(text)
    print({k: len(v) for k, v in found.items()})


if __name__ == "__main__":
    main()
