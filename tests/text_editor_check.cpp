// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include <cstdio>
#include <QApplication>
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QTextDocument>
#include <QTemporaryDir>
#include <QToolBar>
#include <QFontDatabase>
#include <QRawFont>
#include <QKeyEvent>
#include <QTextCursor>
#include <QTextEdit>
#include "musacad/ui/mtext_editor.hpp"
#include "musacad/ui/qt_font_engine.hpp"
#include "musacad/core/text/mtext.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/io/dxf.hpp"

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    bool ok = true;
    const auto check = [&](bool result, const char* label) {
        std::printf("[text-editor] %s: %s\n", label, result ? "PASS" : "FAIL");
        ok = ok && result;
    };
    using musacad::ui::MTextEditor;
    const QString raw = QStringLiteral("{\\LUpper\\l}\\P{\\H2x;\\c16711680;Red}");
    MTextEditor edited(raw, 2.5, {}, nullptr);
    check(!edited.source_mode(), "supported formatting opens visually");
    check(edited.editor()->toPlainText() == QStringLiteral("Upper\nRed"), "codes render as text");
    check(edited.text() == raw, "no-op keeps original source byte for byte");
    QTextCursor cursor = edited.editor()->textCursor();
    cursor.setPosition(0); cursor.setPosition(5, QTextCursor::KeepAnchor);
    edited.editor()->setTextCursor(cursor);
    auto* bold_action = edited.findChild<QAction*>(QStringLiteral("MTextBold"));
    if (!bold_action) {
        edited.dumpObjectTree();
        check(false, "bold action is accessible");
        return 1;
    }
    bold_action->trigger();
    const QString encoded = edited.text();
    check(encoded.contains(QStringLiteral("|b1")), "selection gets bold face flag");
    MTextEditor reopened(encoded, 2.5, {}, nullptr);
    check(!reopened.source_mode() && reopened.editor()->toPlainText() == QStringLiteral("Upper\nRed"), "formatted edit round-trips");
    cursor = reopened.editor()->textCursor(); cursor.setPosition(2);
    check(cursor.charFormat().fontUnderline() && cursor.charFormat().fontWeight() >= QFont::Bold, "underline and bold survive");
    cursor.setPosition(8);
    check(cursor.charFormat().foreground().color() == QColor(Qt::red) && cursor.charFormat().fontPointSize() == 28,
          "height and color survive outside selection");
    edited.editor()->undo();
    check(edited.text() == raw, "undo restores original source");
    check(edited.attachment() == -1 && !edited.findChild<QComboBox*>(QStringLiteral("MTextJustify")),
          "text without a justification of its own offers none");
    MTextEditor justified(raw, 2.5, {}, nullptr, 0);
    auto* justify = justified.findChild<QComboBox*>(QStringLiteral("MTextJustify"));
    check(justify && justify->count() == 9 && justified.attachment() == 0, "Justify opens on the text's justification");
    if (justify) justify->setCurrentIndex(justify->findText(QStringLiteral("Middle Center")));
    check(justified.attachment() == 4 && justified.text() == raw, "Middle Center leaves the content alone");
    for (const auto& value : {QStringLiteral("{\\S1\\/2;}"), QStringLiteral("\\ptc5;Centred tab"),
                              QStringLiteral("%<never closed"), QStringLiteral("%%uUnder%%u"),
                              QStringLiteral("\\U+000A"), QStringLiteral("\\U+D800"), QStringLiteral("\\U+WXYZ"),
                              QStringLiteral("{\\H1x;\\\\U+0041}")}) {
        MTextEditor source(value, 2.5, {}, nullptr);
        check(source.source_mode() && source.text() == value, "unsupported codes are lossless source");
        source.editor()->moveCursor(QTextCursor::End);
        source.editor()->insertPlainText(QStringLiteral("!"));
        check(source.text() == value + QLatin1Char('!'), "source edits keep codes");
    }
    // Stacks, fields, paragraph settings and the codes AutoCAD writes open visually and are kept.
    const auto shows = [&](const QString& value, const QString& visible, const QString& kept, const char* label) {
        MTextEditor e(value, 2.5, {}, nullptr);
        const bool opened = !e.source_mode() && e.editor()->toPlainText() == visible && e.text() == value;
        e.editor()->moveCursor(QTextCursor::End);
        e.editor()->insertPlainText(QStringLiteral("!"));
        const QString out = e.text();
        MTextEditor again(out, 2.5, {}, nullptr);
        const bool good = opened && out.contains(kept) && out.contains(QLatin1Char('!')) && !again.source_mode() &&
                          again.editor()->toPlainText() == visible + QLatin1Char('!');
        if (!good) std::printf("  %s -> %s\n", qPrintable(value), qPrintable(out));
        check(good, label);
    };
    shows(QStringLiteral("Gap {\\S1/2;}"), QStringLiteral("Gap 1/2"), QStringLiteral("\\S1/2;"), "a stack is kept");
    shows(QStringLiteral("\\S+0.1^ -0.2; mm"), QStringLiteral("+0.1^ -0.2 mm"), QStringLiteral("\\S+0.1^ -0.2;"), "a tolerance is kept");
    shows(QStringLiteral("\\W0.8;Narrow"), QStringLiteral("Narrow"), QStringLiteral("\\W0.8;"), "a width is kept");
    shows(QStringLiteral("\\fArial|b0|i0|c0|p34;Text"), QStringLiteral("Text"), QStringLiteral("|c0|p34;"), "a charset is kept");
    shows(QStringLiteral("\\Fromans.shx;Text"), QStringLiteral("Text"), QStringLiteral("\\Fromans.shx;"), "an SHX font is kept");
    shows(QStringLiteral("\\pxi-2,l2,t2;1.^IFirst\\P2.^ISecond"), QStringLiteral("1.\tFirst\n2.\tSecond"), QStringLiteral("i-2,l2,t2;"),
          "indents and tabs are kept");
    shows(QStringLiteral("\\pqc,sm1.5;Middle\\P\\pql;Left"), QStringLiteral("Middle\nLeft"), QStringLiteral("qc,sm1.5;"),
          "paragraph alignment and spacing are kept");
    {
        MTextEditor e({}, 2.5, {}, nullptr);
        e.editor()->insertPlainText(QStringLiteral("3/4 x"));
        auto pick = e.editor()->textCursor();
        pick.setPosition(0); pick.setPosition(3, QTextCursor::KeepAnchor);
        e.editor()->setTextCursor(pick);
        auto* stack = e.findChild<QAction*>(QStringLiteral("MTextStack"));
        check(stack != nullptr, "Stack is there");
        if (!stack) return 1;
        stack->trigger();
        check(e.text().contains(QStringLiteral("\\S3/4;")) && e.editor()->toPlainText() == QStringLiteral("3/4 x"), "Stack stacks the selection");
        pick.setPosition(1); e.editor()->setTextCursor(pick);
        stack->trigger();
        check(!e.text().contains(QStringLiteral("\\S")) && e.editor()->toPlainText() == QStringLiteral("3/4 x"), "Stack again unstacks it");

        MTextEditor field({}, 2.5, {}, nullptr);
        field.set_field_picker([] { return QStringLiteral("%<\\AcVar Date>%"); });
        field.findChild<QAction*>(QStringLiteral("MTextField"))->trigger();
        check(field.text().contains(QStringLiteral("%<\\AcVar Date>%")) && !field.editor()->toPlainText().contains(QLatin1Char('%')),
              "a field shows its value and keeps its code");

        MTextEditor list({}, 2.5, {}, nullptr);
        list.editor()->insertPlainText(QStringLiteral("One\nTwo"));
        list.editor()->selectAll();
        for (auto* a : list.findChildren<QAction*>())
            if (a->text() == QStringLiteral("Numbers")) a->trigger();
        check(list.editor()->toPlainText() == QStringLiteral("1.\tOne\n2.\tTwo") && list.text().contains(QStringLiteral("^I")) &&
                  list.text().startsWith(QStringLiteral("\\pi-2,l2,t2;")), "Numbers makes a list");
        list.editor()->selectAll();
        for (auto* a : list.findChildren<QAction*>())
            if (a->text() == QStringLiteral("No list")) a->trigger();
        check(list.editor()->toPlainText() == QStringLiteral("One\nTwo") && !list.text().contains(QStringLiteral("\\pi")) &&
                  !list.text().contains(QStringLiteral("^I")), "No list takes it away");
    }
    MTextEditor plain(QStringLiteral("Path {A} C:\\temp"), 2.5, {}, nullptr);
    plain.editor()->moveCursor(QTextCursor::End);
    plain.editor()->insertPlainText(QStringLiteral(" Ω"));
    const auto plain_encoded = plain.text();
    check(QString::fromStdString(musacad::core::text::layout_mtext({}, plain_encoded.toStdString()).lines.front().text) == QStringLiteral("Path {A} C:\\temp Ω"),
          "literal braces, backslashes and Unicode survive visual editing");
    check(!plain_encoded.contains(QStringLiteral("\\f")), "plain edits retain the object's base font");
    const QString symbols_raw = QStringLiteral("{\\L%%d %%p %%c %%065 %%% \\u+03A9 \\U+2300\\l}");
    const QString symbols_visible = QStringLiteral("° ± ⌀ A % Ω ⌀");
    MTextEditor symbols_editor(symbols_raw, 2.5, {}, nullptr);
    check(!symbols_editor.source_mode() && symbols_editor.editor()->toPlainText() == symbols_visible,
          "control codes and Unicode symbols open visually");
    check(symbols_editor.text() == symbols_raw, "unchanged symbol codes keep their original spelling");
    symbols_editor.editor()->moveCursor(QTextCursor::End);
    symbols_editor.editor()->insertPlainText(QStringLiteral("!"));
    const auto symbols_encoded = symbols_editor.text();
    MTextEditor symbols_reopened(symbols_encoded, 2.5, {}, nullptr);
    check(!symbols_reopened.source_mode() && symbols_reopened.editor()->toPlainText() == symbols_visible + QLatin1Char('!'),
          "edited symbols reopen with their visible text");
    check(musacad::core::text::layout_mtext({}, symbols_encoded.toStdString()).lines.front().text ==
              (symbols_visible + QLatin1Char('!')).toStdString(), "edited symbols match drawing layout");
    cursor = symbols_reopened.editor()->textCursor(); cursor.setPosition(1);
    check(cursor.charFormat().fontUnderline(), "symbol formatting survives editing");
    const QString literal = QStringLiteral("%<Date>% %%d ^I \\U+0041 {A} C:\\path Ω");
    MTextEditor literal_editor({}, 2.5, {}, nullptr);
    literal_editor.editor()->insertPlainText(literal);
    const auto literal_encoded = literal_editor.text();
    check(musacad::core::text::layout_mtext({}, literal_encoded.toStdString()).lines.front().text == literal.toStdString(),
          "visual input stays literal in drawing layout");
    MTextEditor literal_reopened(literal_encoded, 2.5, {}, nullptr);
    check(!literal_reopened.source_mode() && literal_reopened.editor()->toPlainText() == literal,
          "literal field, symbol and formatting text reopens visually");

    auto* source_box = symbols_editor.findChild<QCheckBox*>(QStringLiteral("MTextSource"));
    check(source_box && source_box->isEnabled(), "Source control is available");
    if (!source_box) return 1;
    cursor = symbols_editor.editor()->textCursor();
    cursor.setPosition(2); cursor.setPosition(5, QTextCursor::KeepAnchor);
    symbols_editor.editor()->setTextCursor(cursor);
    source_box->setChecked(true);
    check(symbols_editor.source_mode() && symbols_editor.text() == symbols_encoded &&
              symbols_editor.editor()->lineWrapMode() == QTextEdit::NoWrap, "Source shows formatting without wrapping");
    check(!symbols_editor.findChild<QToolBar*>(QStringLiteral("MTextFormat"))->isEnabled(),
          "visual formatting controls are disabled in Source");
    source_box->setChecked(false);
    check(!symbols_editor.source_mode() && symbols_editor.editor()->textCursor().position() == 5 &&
              symbols_editor.editor()->textCursor().anchor() == 2, "unchanged mode switch restores the visual selection");
    symbols_editor.editor()->undo();
    check(symbols_editor.text() == symbols_raw, "visual undo survives a Source round trip");
    symbols_editor.editor()->redo();
    check(symbols_editor.text() == symbols_encoded, "visual redo survives a Source round trip");

    source_box->setChecked(true);
    cursor = symbols_editor.editor()->textCursor();
    cursor.select(QTextCursor::Document); cursor.insertText(QStringLiteral("{\\C1;%%d} \\U+03A9"));
    symbols_editor.editor()->setTextCursor(cursor);
    const QString changed_source = symbols_editor.text();
    source_box->setChecked(false);
    check(!symbols_editor.source_mode() && symbols_editor.editor()->toPlainText() == QStringLiteral("° Ω") &&
              symbols_editor.text() == changed_source, "Source edits decode on return to visual editing");
    cursor = symbols_editor.editor()->textCursor(); cursor.setPosition(1);
    check(cursor.charFormat().foreground().color() == QColor(Qt::red), "Source color codes appear visually");
    source_box->setChecked(true);
    check(symbols_editor.editor()->textCursor().position() == changed_source.size(), "Source cursor survives a visual round trip");
    auto* source_undo = symbols_editor.findChild<QAction*>(QStringLiteral("MTextUndo"));
    check(source_undo && source_undo->isEnabled(), "Undo remains available in Source");
    if (!source_undo) return 1;
    source_undo->trigger();
    check(symbols_editor.text() == symbols_encoded, "Source undo survives a visual round trip");
    symbols_editor.editor()->redo();
    check(symbols_editor.text() == changed_source, "Source redo survives a visual round trip");
    symbols_editor.editor()->moveCursor(QTextCursor::End);
    cursor = symbols_editor.editor()->textCursor();
    cursor.beginEditBlock();
    cursor.insertText(QStringLiteral("\\ptc5;"));
    cursor.endEditBlock();
    symbols_editor.editor()->setTextCursor(cursor);
    const QString stacked = symbols_editor.text();
    source_box->setChecked(false);
    check(symbols_editor.source_mode() && source_box->isChecked() && symbols_editor.text() == stacked,
          "unsupported formatting keeps Source and all text");
    symbols_editor.editor()->undo();
    check(symbols_editor.text() == changed_source, "failed visual switch preserves Source undo");
    source_box->setChecked(false);
    check(!symbols_editor.source_mode() && symbols_editor.text() == changed_source,
          "removing unsupported codes allows visual editing");
    const QString unusual_source = QStringLiteral("\\ptc5;\r\nA\u00a0B");
    MTextEditor source_whitespace(unusual_source, 2.5, {}, nullptr);
    check(source_whitespace.source_mode() && source_whitespace.text() == unusual_source,
          "unchanged Source preserves line endings and nonbreaking spaces");
    source_whitespace.editor()->moveCursor(QTextCursor::End);
    source_whitespace.editor()->insertPlainText(QStringLiteral("!"));
    source_whitespace.editor()->undo();
    check(source_whitespace.text() == unusual_source, "Source undo restores exact original whitespace");

    MTextEditor accepted({}, 2.5, {}, nullptr);
    QKeyEvent save(QEvent::KeyPress, Qt::Key_Return, Qt::ControlModifier);
    QApplication::sendEvent(&accepted, &save);
    check(accepted.result() == QDialog::Accepted, "Ctrl+Enter saves");
    MTextEditor cancelled({}, 2.5, {}, nullptr);
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(&cancelled, &escape);
    check(cancelled.result() == QDialog::Rejected, "Escape cancels");
    musacad::ui::QtFontEngine fonts;
    const auto family = QFontDatabase::systemFont(QFontDatabase::GeneralFont).family().toStdString();
    check(fonts.is_outline_font(family + "|b1|i1"), "bold italic face resolves");
    check(fonts.is_outline_font(family + ".ttf"), "a font file named after an installed family resolves");
    if (const std::string arial = fonts.substitute("arial.ttf"); !arial.empty()) {
        std::vector<musacad::core::Vec2> diameter, slashed_o;
        fonts.glyph_fills(arial, "\u2300", {}, 2.5, 0, diameter);
        fonts.glyph_fills(arial, "\u00D8", {}, 2.5, 0, slashed_o);
        const bool own = QRawFont::fromFont(QFont(QString::fromStdString(arial))).supportsCharacter(QChar(0x2300));
        check(!diameter.empty() && (own || diameter == slashed_o), "a font without a diameter sign draws a slashed O");
    }
    std::vector<musacad::core::Vec2> regular, bold;
    fonts.glyph_fills(family, "Text", {}, 2.5, 0, regular);
    fonts.glyph_fills(family + "|b1", "Text", {}, 2.5, 0, bold);
    check(!bold.empty() && regular != bold, "bold uses different glyph geometry");
    using namespace musacad::core;
    io::Document drawing;
    drawing.layers.emplace_back(); drawing.layers.back().name = "0";
    for (const auto& content : {symbols_encoded, literal_encoded, changed_source}) {
        io::DocMText note;
        note.block.pos = {10, 100.0 - 20.0 * static_cast<double>(drawing.mtexts.size())};
        note.block.height = 4;
        note.content = content.toStdString();
        drawing.mtexts.push_back(note);
    }
    QTemporaryDir temporary;
    const auto path = temporary.filePath(QStringLiteral("symbols.musa")).toStdString();
    io::Document native, dxf;
    check(temporary.isValid() && io::save_native(drawing, path).ok && io::load_native(path, native).ok &&
              native.mtexts == drawing.mtexts, "visual and Source edits survive native save and reopen");
    // DXF gives a letter written as its code (\\U+03A9) back as the letter.
    auto in_letters = drawing.mtexts;
    for (auto& note : in_letters) {
        note.content = QString::fromStdString(note.content).replace(QStringLiteral("\\U+03A9"), QStringLiteral("\u03A9")).toStdString();
    }
    check(io::parse_dxf(io::serialize_dxf(drawing), dxf).ok && dxf.mtexts == in_letters,
          "visual and Source edits survive DXF round trip");
    bool geometry_matches = native.mtexts.size() == drawing.mtexts.size() && dxf.mtexts.size() == drawing.mtexts.size();
    for (std::size_t i = 0; geometry_matches && i < drawing.mtexts.size(); ++i) {
        const auto& note = drawing.mtexts[i];
        const auto before = text::layout_mtext(note.block, note.content, &fonts, family);
        const auto after = text::layout_mtext(native.mtexts[i].block, native.mtexts[i].content, &fonts, family);
        const auto imported = text::layout_mtext(dxf.mtexts[i].block, dxf.mtexts[i].content, &fonts, family);
        geometry_matches = !before.fills.empty() && before.fills == after.fills && before.fills == imported.fills &&
                           before.segments == after.segments && before.segments == imported.segments;
    }
    check(geometry_matches, "native and DXF reopen keep the same rendered glyphs");
    if (qEnvironmentVariableIsSet("MUSACAD_TEXT_EDITOR_DRAWING")) {
        check(io::save_native(drawing, qEnvironmentVariable("MUSACAD_TEXT_EDITOR_DRAWING").toStdString()).ok,
              "save text editor drawing");
    }
    if (qEnvironmentVariableIsSet("MUSACAD_TEXT_EDITOR_SHOT")) {
        justified.show(); app.processEvents();
        justified.grab().save(qEnvironmentVariable("MUSACAD_TEXT_EDITOR_SHOT") + QStringLiteral(".justify.png"));
        symbols_reopened.show(); app.processEvents();
        symbols_reopened.grab().save(qEnvironmentVariable("MUSACAD_TEXT_EDITOR_SHOT"));
        source_box->setChecked(true); symbols_editor.show(); app.processEvents();
        symbols_editor.grab().save(qEnvironmentVariable("MUSACAD_TEXT_EDITOR_SHOT") + QStringLiteral(".source.png"));
    }
    return ok ? 0 : 1;
}
