// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#include "musacad/ui/mtext_editor.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>
#include <QAction>
#include <QColorDialog>
#include <QCheckBox>
#include <QFontDatabase>
#include <QTextDocument>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QComboBox>
#include <QFontComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QShortcut>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextEdit>
#include <QTextFragment>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/text/mtext.hpp"
#include "musacad/core/text/text_codes.hpp"
#include "musacad/ui/translate.hpp"

namespace musacad::ui {
namespace {
constexpr double preview_size = 14.0;
QString escaped(const QString& s) {
    QString out;
    for (const QChar c : s) {
        if (c == QLatin1Char('\\')) out += QStringLiteral("\\U+005C");
        else if (c == QLatin1Char('%')) out += QStringLiteral("\\U+0025");
        else if (c == QLatin1Char('^')) out += QStringLiteral("\\U+005E");
        else if (c == QLatin1Char('{')) out += QStringLiteral("\\{");
        else if (c == QLatin1Char('}')) out += QStringLiteral("\\}");
        else if (c == QChar(0xa0)) out += QStringLiteral("\\~");
        else if (c == QLatin1Char('\t')) out += QStringLiteral("^I");
        else out += c;
    }
    return out;
}

// A stack or a field is shown as its text and kept as its code. The text edited, it is text.
constexpr int kCode = QTextFormat::UserProperty + 1;     // the code: \\S1/2;  %<...>%
constexpr int kCodeText = QTextFormat::UserProperty + 2; // what is shown for it
constexpr int kCodeId = QTextFormat::UserProperty + 3;   // two alike side by side stay two
// Codes for a run that the editor has no control for (\\W0.8; \\T1.1; \\Q15; \\A1;), and what
// follows the family in its font code (|c0|p34).
constexpr int kRunCodes = QTextFormat::UserProperty + 4;
constexpr int kFontName = QTextFormat::UserProperty + 5;
constexpr int kFontRest = QTextFormat::UserProperty + 6;
constexpr int kFontUpper = QTextFormat::UserProperty + 7;
// The paragraph settings with no control of their own (\\psm1.5,b1;).
constexpr int kParagraphRest = QTextFormat::UserProperty + 8;

constexpr double kIndent = preview_size; // one text height of indent, on the screen

QTextCharFormat code_format(QTextCharFormat f, const QString& code, const QString& text) {
    static int serial = 0;
    f.setProperty(kCode, code);
    f.setProperty(kCodeText, text);
    f.setProperty(kCodeId, ++serial);
    f.setBackground(QColor(90, 120, 170, 90));
    return f;
}
QTextCharFormat plain_format(QTextCharFormat f) {
    for (const int p : {kCode, kCodeText, kCodeId}) {
        f.clearProperty(p);
    }
    f.clearBackground();
    return f;
}

/// The next column starts after this paragraph: shown as a line under it.
void mark_column_break(QTextCursor& cursor) {
    QTextBlockFormat f = cursor.blockFormat();
    f.setProperty(QTextFormat::BlockTrailingHorizontalRulerWidth, QTextLength(QTextLength::PercentageLength, 100));
    cursor.setBlockFormat(f);
}

// The settings of a paragraph as a \\p code's argument; "" for the usual ones.
QString paragraph_code(const QTextBlockFormat& f) {
    QStringList items;
    const auto number = [](double v) { return QString::number(v / kIndent, 'g', 6); };
    if (f.textIndent() != 0.0) items << QStringLiteral("i") + number(f.textIndent());
    if (f.leftMargin() != 0.0) items << QStringLiteral("l") + number(f.leftMargin());
    if (f.rightMargin() != 0.0) items << QStringLiteral("r") + number(f.rightMargin());
    if (f.hasProperty(QTextFormat::BlockAlignment)) {
        const Qt::Alignment a = f.alignment();
        items << (a & Qt::AlignHCenter ? QStringLiteral("qc") : a & Qt::AlignRight ? QStringLiteral("qr")
                  : a & Qt::AlignJustify ? QStringLiteral("qj") : QStringLiteral("ql"));
    }
    if (const QString rest = f.property(kParagraphRest).toString(); !rest.isEmpty()) items << rest;
    if (const auto tabs = f.tabPositions(); !tabs.isEmpty()) {
        QStringList stops;
        for (const auto& t : tabs) stops << number(t.position);
        items << QStringLiteral("t") + stops.join(QLatin1Char(','));
    }
    return items.join(QLatin1Char(','));
}

// Reads a \\p code's argument into `f`; false for something it would lose.
bool read_paragraph(const QString& argument, QTextBlockFormat& f) {
    QStringList rest = f.property(kParagraphRest).toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
    bool in_tabs = false;
    QList<QTextOption::Tab> tabs = f.tabPositions();
    for (QString item : argument.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        while (item.startsWith(QLatin1Char('x'))) item.remove(0, 1);
        if (item.isEmpty()) continue;
        bool ok = false;
        if (const double bare = item.toDouble(&ok); ok) {
            if (!in_tabs) return false;
            tabs.append(QTextOption::Tab(bare * kIndent, QTextOption::LeftTab));
            continue;
        }
        in_tabs = false;
        const QChar key = item[0];
        const QString value = item.mid(1);
        const bool usual = value.isEmpty() || value == QStringLiteral("*");
        double v = value.toDouble(&ok);
        if (usual) { v = 0.0; ok = true; }
        if (key == QLatin1Char('i') || key == QLatin1Char('l') || key == QLatin1Char('r')) {
            if (!ok || !std::isfinite(v)) return false;
            if (key == QLatin1Char('i')) f.setTextIndent(v * kIndent);
            else if (key == QLatin1Char('l')) f.setLeftMargin(v * kIndent);
            else f.setRightMargin(v * kIndent);
        } else if (key == QLatin1Char('q')) {
            if (value == QStringLiteral("l")) f.setAlignment(Qt::AlignLeft);
            else if (value == QStringLiteral("c")) f.setAlignment(Qt::AlignHCenter);
            else if (value == QStringLiteral("r")) f.setAlignment(Qt::AlignRight);
            else if (value == QStringLiteral("j")) f.setAlignment(Qt::AlignJustify);
            else if (usual) f.clearProperty(QTextFormat::BlockAlignment);
            else return false;
        } else if (key == QLatin1Char('t')) {
            tabs.clear();
            in_tabs = true;
            if (!usual && !value.isEmpty()) {
                if (!ok) return false; // a centred, right or decimal tab
                tabs.append(QTextOption::Tab(v * kIndent, QTextOption::LeftTab));
            }
        } else if (key == QLatin1Char('s') || key == QLatin1Char('b') || key == QLatin1Char('a')) {
            rest.erase(std::remove_if(rest.begin(), rest.end(), [&](const QString& r) { return r.startsWith(key); }), rest.end());
            rest.append(item);
        } else {
            return false;
        }
    }
    f.setTabPositions(tabs);
    if (rest.isEmpty()) f.clearProperty(kParagraphRest);
    else f.setProperty(kParagraphRest, rest.join(QLatin1Char(',')));
    return true;
}
}

MTextEditor::MTextEditor(const QString& source, double height, const QString& font, QWidget* parent, int attach)
    : QDialog(parent, Qt::Tool), original_(source), synced_source_(source), source_original_(source), height_(height > 0 ? height : 2.5) {
    setObjectName(QStringLiteral("MTextEditor"));
    setWindowTitle(Text::tr("Text Editor"));
    resize(660, 300);
    setMinimumSize(420, 220);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(6);
    auto* format = new QToolBar(this);
    format_tools_ = format;
    format->setObjectName(QStringLiteral("MTextFormat"));
    auto* family = new QFontComboBox(format);
    family->setObjectName(QStringLiteral("MTextFont"));
    family->setMaximumWidth(190);
    family->setToolTip(Text::tr("Font"));
    format->addWidget(family);
    auto* height_box = new QDoubleSpinBox(format);
    height_box->setObjectName(QStringLiteral("MTextHeight"));
    height_box->setRange(std::max(0.000001, height_ / 1024.0), std::min(1000000000.0, height_ * 64.0));
    height_box->setDecimals(3);
    height_box->setKeyboardTracking(false);
    height_box->setValue(height_);
    height_box->setPrefix(Text::tr("Height "));
    height_box->setToolTip(Text::tr("Height of the selected characters in drawing units"));
    format->addWidget(height_box);
    auto* header = new QHBoxLayout;
    header->addWidget(format, 1);
    if (attach >= 0 && attach < 9) {
        justify_ = new QComboBox(this);
        justify_->setObjectName(QStringLiteral("MTextJustify"));
        justify_->setAccessibleName(Text::tr("Justification"));
        justify_->setToolTip(Text::tr("Justification: where the text sits in its box"));
        justify_->addItems({Text::tr("Top Left"), Text::tr("Top Center"), Text::tr("Top Right"),
                            Text::tr("Middle Left"), Text::tr("Middle Center"), Text::tr("Middle Right"),
                            Text::tr("Bottom Left"), Text::tr("Bottom Center"), Text::tr("Bottom Right")});
        justify_->setCurrentIndex(attach);
        header->addWidget(justify_);
        connect(justify_, &QComboBox::activated, this, [this] { editor_->setFocus(); });
    }
    source_box_ = new QCheckBox(Text::tr("Source"), this);
    source_box_->setObjectName(QStringLiteral("MTextSource"));
    source_box_->setToolTip(Text::tr("Edit MTEXT formatting codes"));
    header->addWidget(source_box_);
    layout->addLayout(header);
    editor_ = new QTextEdit(this);
    editor_->setObjectName(QStringLiteral("MTextContent"));
    // Keep editing legible regardless of the ribbon's compact application font.
    editor_->setStyleSheet(QStringLiteral("QTextEdit { font-size: 14pt; }"));
    editor_->setAcceptRichText(false); // paste text; imported HTML must not introduce unsupported styles
    QFont base = editor_->font();
    if (!font.isEmpty() && font.compare(QStringLiteral("Standard"), Qt::CaseInsensitive) != 0) {
        base.setFamily(font);
    }
    base.setPointSizeF(preview_size);
    editor_->setFont(base);
    // Keep both documents owned by the dialog so a mode switch retains undo and selection.
    visual_document_ = new QTextDocument(this);
    visual_document_->setDefaultFont(base);
    source_document_ = new QTextDocument(this);
    QFont source_font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    source_font.setPointSizeF(preview_size);
    source_document_->setDefaultFont(source_font);
    source_document_->setPlainText(source);
    source_document_->clearUndoRedoStacks();
    source_document_->setModified(false);
    family->setCurrentFont(base);
    source_mode_ = !load_formatted(visual_document_, source, height_);
    if (source_mode_) {
        delete visual_document_;
        visual_document_ = nullptr;
    }
    editor_->setDocument(source_mode_ ? source_document_ : visual_document_);
    source_notice_ = new QLabel(Text::tr("This text contains formatting that cannot yet be edited visually."), this);
    source_notice_->setWordWrap(true);
    source_notice_->setObjectName(QStringLiteral("MTextSourceNotice"));
    layout->addWidget(source_notice_);
    layout->addWidget(editor_, 1);
    const auto merge = [this](const QTextCharFormat& f) {
        editor_->mergeCurrentCharFormat(f);
        editor_->setFocus();
    };
    connect(family, &QComboBox::activated, this, [family, merge] {
        QTextCharFormat fmt;
        fmt.setFontFamilies({family->currentFont().family()});
        merge(fmt);
    });
    connect(height_box, &QDoubleSpinBox::valueChanged, this, [this, merge](double h) {
        QTextCharFormat fmt;
        fmt.setFontPointSize(preview_size * h / height_);
        merge(fmt);
    });
    auto* styles = new QToolBar(this);
    style_tools_ = styles;
    styles->setObjectName(QStringLiteral("MTextStyles"));
    layout->insertWidget(1, styles);
    const auto toggle = [this, styles, merge](const QString& label, const QString& tip,
                                           const QString& id, auto apply) {
        auto* a = styles->addAction(label);
        a->setObjectName(id);
        a->setToolTip(tip);
        a->setCheckable(true);
        connect(a, &QAction::triggered, this, [merge, apply](bool on) {
            QTextCharFormat f;
            apply(f, on);
            merge(f);
        });
        return a;
    };
    auto* bold = toggle(QStringLiteral("B"), Text::tr("Bold"), QStringLiteral("MTextBold"),
                        [](QTextCharFormat& f, bool on) { f.setFontWeight(on ? QFont::Bold : QFont::Normal); });
    auto* italic = toggle(QStringLiteral("I"), Text::tr("Italic"), QStringLiteral("MTextItalic"),
                          [](QTextCharFormat& f, bool on) { f.setFontItalic(on); });
    auto* underline = toggle(QStringLiteral("U"), Text::tr("Underline"), QStringLiteral("MTextUnderline"),
                             [](QTextCharFormat& f, bool on) { f.setFontUnderline(on); });
    auto* overline = toggle(QStringLiteral("O̅"), Text::tr("Overline"), QStringLiteral("MTextOverline"),
                            [](QTextCharFormat& f, bool on) { f.setFontOverline(on); });
    auto* strike = toggle(QStringLiteral("S̶"), Text::tr("Strikethrough"), QStringLiteral("MTextStrike"),
                          [](QTextCharFormat& f, bool on) { f.setFontStrikeOut(on); });
    QFont bold_font = styles->font(); bold_font.setBold(true); bold->setFont(bold_font);
    QFont italic_font = styles->font(); italic_font.setItalic(true); italic->setFont(italic_font);
    QFont underline_font = styles->font(); underline_font.setUnderline(true); underline->setFont(underline_font);
    styles->addSeparator();
    auto* color = styles->addAction(Text::tr("Color…"));
    color->setObjectName(QStringLiteral("MTextColor"));
    connect(color, &QAction::triggered, this, [this, merge] {
        const QColor c = QColorDialog::getColor(editor_->textColor(), this, Text::tr("Text Color"));
        if (c.isValid()) {
            QTextCharFormat f;
            f.setForeground(c);
            merge(f);
        }
    });
    auto* symbols = new QToolButton(styles);
    symbols->setText(Text::tr("Symbol"));
    symbols->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(symbols);
    for (const auto& pair : {std::pair{Text::tr("Diameter  Ø"), QStringLiteral("Ø")},
                            std::pair{Text::tr("Degree  °"), QStringLiteral("°")},
                            std::pair{Text::tr("Plus/minus  ±"), QStringLiteral("±")}}) {
        menu->addAction(pair.first, this, [this, value = pair.second] { editor_->insertPlainText(value); editor_->setFocus(); });
    }
    symbols->setMenu(menu);
    styles->addWidget(symbols);
    auto* stack = styles->addAction(Text::tr("Stack"));
    stack->setObjectName(QStringLiteral("MTextStack"));
    stack->setToolTip(Text::tr("Stack the selected text: 1/2 with a bar, 1#2 with a slash, +0.1^-0.1 as a tolerance. Press again to undo it."));
    connect(stack, &QAction::triggered, this, &MTextEditor::toggle_stack);
    field_ = styles->addAction(Text::tr("Field..."));
    field_->setObjectName(QStringLiteral("MTextField"));
    field_->setVisible(false);
    connect(field_, &QAction::triggered, this, [this] {
        const QString code = pick_field_ ? pick_field_() : QString();
        if (!code.isEmpty()) {
            QString value = QString::fromStdString(core::text::expand_fields(code.toStdString()));
            value.replace(QLatin1Char('\n'), QLatin1Char(' '));
            QTextCursor c = editor_->textCursor();
            const QTextCharFormat after = plain_format(c.charFormat());
            c.insertText(value.isEmpty() ? QStringLiteral("----") : value, code_format(after, code, value.isEmpty() ? QStringLiteral("----") : value));
            c.setCharFormat(after);
            editor_->setTextCursor(c);
        }
        editor_->setFocus();
    });
    auto* paragraphs = new QToolButton(styles);
    paragraphs->setObjectName(QStringLiteral("MTextParagraph"));
    paragraphs->setText(Text::tr("Paragraph"));
    paragraphs->setPopupMode(QToolButton::InstantPopup);
    auto* paragraph_menu = new QMenu(paragraphs);
    const auto align = [this](std::optional<Qt::Alignment> a) {
        QTextCursor c = editor_->textCursor();
        c.beginEditBlock();
        const int last = c.selectionEnd();
        for (QTextBlock b = c.document()->findBlock(c.selectionStart()); b.isValid() && b.position() <= last; b = b.next()) {
            QTextBlockFormat f = b.blockFormat();
            if (a) f.setAlignment(*a);
            else f.clearProperty(QTextFormat::BlockAlignment);
            QTextCursor(b).setBlockFormat(f);
        }
        c.endEditBlock();
        editor_->setFocus();
    };
    paragraph_menu->addAction(Text::tr("Align as the text"), this, [align] { align(std::nullopt); });
    paragraph_menu->addAction(Text::tr("Left"), this, [align] { align(Qt::AlignLeft); });
    paragraph_menu->addAction(Text::tr("Center"), this, [align] { align(Qt::AlignHCenter); });
    paragraph_menu->addAction(Text::tr("Right"), this, [align] { align(Qt::AlignRight); });
    paragraph_menu->addAction(Text::tr("Justified"), this, [align] { align(Qt::AlignJustify); });
    paragraph_menu->addSeparator();
    paragraph_menu->addAction(Text::tr("Bullets"), this, [this] { set_list(1); });
    paragraph_menu->addAction(Text::tr("Numbers"), this, [this] { set_list(2); });
    paragraph_menu->addAction(Text::tr("No list"), this, [this] { set_list(0); });
    paragraph_menu->addSeparator();
    paragraph_menu->addAction(Text::tr("Column break"), this, [this] {
        QTextCursor c = editor_->textCursor();
        c.beginEditBlock();
        const QTextBlockFormat f = c.blockFormat();
        mark_column_break(c);
        c.insertBlock(f);
        c.endEditBlock();
        editor_->setTextCursor(c);
        editor_->setFocus();
    });
    paragraph_menu->addAction(Text::tr("Indents..."), this, [this] { edit_paragraph(); });
    paragraphs->setMenu(paragraph_menu);
    styles->addWidget(paragraphs);
    styles->addSeparator();
    auto* undo = styles->addAction(Text::tr("Undo"));
    undo->setObjectName(QStringLiteral("MTextUndo"));
    connect(undo, &QAction::triggered, editor_, &QTextEdit::undo);
    auto* redo = styles->addAction(Text::tr("Redo"));
    redo->setObjectName(QStringLiteral("MTextRedo"));
    connect(redo, &QAction::triggered, editor_, &QTextEdit::redo);
    connect(editor_, &QTextEdit::currentCharFormatChanged, this,
            [family, height_box, bold, italic, underline, overline, strike, this](const QTextCharFormat& f) {
        const QSignalBlocker b1(family), b2(height_box), b3(bold), b4(italic), b5(underline), b6(overline), b7(strike);
        if (!f.property(QTextFormat::FontFamilies).toStringList().isEmpty()) family->setCurrentFont(f.font());
        height_box->setValue((f.fontPointSize() > 0 ? f.fontPointSize() : preview_size) / preview_size * height_);
        bold->setChecked(f.fontWeight() >= QFont::Bold);
        italic->setChecked(f.fontItalic());
        underline->setChecked(f.fontUnderline());
        overline->setChecked(f.fontOverline());
        strike->setChecked(f.fontStrikeOut());
    });
    auto* footer = new QHBoxLayout;
    footer->addWidget(new QLabel(Text::tr("Ctrl+Enter to save · Esc to cancel"), this));
    footer->addStretch();
    auto* cancel = new QPushButton(Text::tr("Cancel"), this);
    cancel->setObjectName(QStringLiteral("MTextCancel"));
    cancel->setAutoDefault(false);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    footer->addWidget(cancel);
    auto* close = new QPushButton(Text::tr("Close Text Editor"), this);
    close->setObjectName(QStringLiteral("MTextSave"));
    close->setAutoDefault(false);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    footer->addWidget(close);
    layout->addLayout(footer);
    for (const auto& key : {QKeySequence(Qt::CTRL | Qt::Key_Return), QKeySequence(Qt::CTRL | Qt::Key_Enter)}) {
        auto* shortcut = new QShortcut(key, this);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, &QDialog::accept);
    }
    editor_->document()->clearUndoRedoStacks();
    editor_->document()->setModified(false);
    connect(source_box_, &QCheckBox::toggled, this, &MTextEditor::set_source_mode);
    update_mode_controls();
    editor_->setFocus();
}

void MTextEditor::set_field_picker(std::function<QString()> pick) {
    pick_field_ = std::move(pick);
    field_->setVisible(pick_field_ != nullptr);
}

void MTextEditor::toggle_stack() {
    QTextCursor c = editor_->textCursor();
    // On a stack: the text it is made of.
    QTextCursor probe(c.document());
    probe.setPosition(c.hasSelection() ? c.selectionStart() + 1 : c.position());
    const QTextCharFormat here = probe.charFormat();
    if (here.property(kCode).toString().startsWith(QStringLiteral("\\S"))) {
        const int id = here.property(kCodeId).toInt();
        const QTextBlock block = probe.block();
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment part = it.fragment();
            if (part.charFormat().property(kCodeId).toInt() == id) {
                QTextCursor all(c.document());
                all.setPosition(part.position());
                all.setPosition(part.position() + part.length(), QTextCursor::KeepAnchor);
                all.setCharFormat(plain_format(part.charFormat()));
                editor_->setTextCursor(all);
                break;
            }
        }
        editor_->setFocus();
        return;
    }
    const QString picked = c.selectedText();
    static const QRegularExpression parts(QStringLiteral("^[^/#^\\\\;{}\\x{2029}]*[/#^][^/#^\\\\;{}\\x{2029}]*$"));
    if (parts.match(picked).hasMatch() && picked.size() > 1) {
        const QTextCharFormat plain = plain_format(probe.charFormat());
        c.insertText(picked, code_format(plain, QStringLiteral("\\S%1;").arg(picked), picked));
        c.setCharFormat(plain); // what is typed after it is text
        editor_->setTextCursor(c);
    } else {
        source_notice_->setText(Text::tr("Select a text such as 1/2, 1#2 or +0.1^-0.1 to stack it."));
        source_notice_->setVisible(true);
    }
    editor_->setFocus();
}

void MTextEditor::set_list(int kind) {
    QTextCursor c = editor_->textCursor();
    const int start = c.selectionStart();
    int last = c.selectionEnd();
    c.beginEditBlock();
    static const QRegularExpression mark(QStringLiteral("^(\u2022|\\d+\\.)\t"));
    int number = 0;
    for (QTextBlock b = c.document()->findBlock(start); b.isValid() && b.position() <= last; b = b.next()) {
        QTextCursor at(b);
        if (const auto m = mark.match(b.text()); m.hasMatch()) {
            at.setPosition(b.position() + static_cast<int>(m.capturedLength()), QTextCursor::KeepAnchor);
            at.removeSelectedText();
            last -= static_cast<int>(m.capturedLength());
        }
        QTextBlockFormat f = b.blockFormat();
        if (kind == 0) {
            f.setTextIndent(0.0);
            f.setLeftMargin(0.0);
            f.setTabPositions({});
        } else {
            constexpr double room = 2.0 * kIndent;
            f.setTextIndent(-room);
            f.setLeftMargin(room);
            f.setTabPositions({QTextOption::Tab(room, QTextOption::LeftTab)});
            const QString text = (kind == 1 ? QStringLiteral("\u2022") : QStringLiteral("%1.").arg(++number)) + QLatin1Char('\t');
            at.setPosition(b.position());
            at.insertText(text, plain_format(at.charFormat()));
            last += static_cast<int>(text.size());
        }
        QTextCursor(b).setBlockFormat(f);
    }
    c.endEditBlock();
    editor_->setFocus();
}

void MTextEditor::edit_paragraph() {
    const QTextBlockFormat now = editor_->textCursor().blockFormat();
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("MTextIndents"));
    dlg.setWindowTitle(Text::tr("Paragraph"));
    auto* form = new QFormLayout(&dlg);
    const auto spin = [&](const QString& label, double px, bool negative) {
        auto* box = new QDoubleSpinBox(&dlg);
        box->setDecimals(3);
        box->setRange(negative ? -1000.0 * height_ : 0.0, 1000.0 * height_);
        box->setSingleStep(height_);
        box->setValue(px / kIndent * height_);
        form->addRow(label, box);
        return box;
    };
    auto* left = spin(Text::tr("Left indent"), now.leftMargin(), false);
    auto* first = spin(Text::tr("First line, from there"), now.textIndent(), true);
    auto* right = spin(Text::tr("Right indent"), now.rightMargin(), false);
    form->addRow(new QLabel(Text::tr("In drawing units, for the selected paragraphs."), &dlg));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() == QDialog::Accepted) {
        QTextCursor c = editor_->textCursor();
        c.beginEditBlock();
        const int last = c.selectionEnd();
        for (QTextBlock b = c.document()->findBlock(c.selectionStart()); b.isValid() && b.position() <= last; b = b.next()) {
            QTextBlockFormat f = b.blockFormat();
            f.setLeftMargin(left->value() / height_ * kIndent);
            f.setTextIndent(first->value() / height_ * kIndent);
            f.setRightMargin(right->value() / height_ * kIndent);
            QTextCursor(b).setBlockFormat(f);
        }
        c.endEditBlock();
    }
    editor_->setFocus();
}

void MTextEditor::update_mode_controls() {
    const QSignalBlocker blocker(source_box_);
    source_box_->setChecked(source_mode_);
    format_tools_->setEnabled(!source_mode_);
    for (auto* action : style_tools_->actions()) {
        action->setEnabled(!source_mode_ || action->objectName() == QStringLiteral("MTextUndo") ||
                           action->objectName() == QStringLiteral("MTextRedo"));
    }
    source_notice_->setVisible(source_mode_);
    editor_->setLineWrapMode(source_mode_ ? QTextEdit::NoWrap : QTextEdit::WidgetWidth);
}

void MTextEditor::set_source_mode(bool source) {
    if (source == source_mode_) return;
    const auto cursor = editor_->textCursor();
    if (source) {
        visual_position_ = cursor.position();
        visual_anchor_ = cursor.anchor();
        const QString raw = text();
        if ((source_document_->isModified() ? source_document_->toPlainText() : source_original_) != raw) {
            auto* document = new QTextDocument(this);
            document->setDefaultFont(source_document_->defaultFont());
            document->setPlainText(raw);
            document->clearUndoRedoStacks();
            document->setModified(false);
            delete source_document_;
            source_document_ = document;
            source_original_ = raw;
            source_position_ = source_anchor_ = 0;
        }
        synced_source_ = raw;
        source_notice_->setText(Text::tr("Edit formatting codes here. Clear Source to return to visual editing."));
    } else {
        source_position_ = cursor.position();
        source_anchor_ = cursor.anchor();
        const QString raw = text();
        if (!visual_document_ || raw != synced_source_) {
            auto* document = new QTextDocument(this);
            document->setDefaultFont(visual_document_ ? visual_document_->defaultFont() : editor_->font());
            if (!load_formatted(document, raw, height_)) {
                delete document;
                source_notice_->setText(Text::tr("This text contains formatting that cannot yet be edited visually."));
                update_mode_controls();
                editor_->setFocus();
                return;
            }
            document->clearUndoRedoStacks();
            document->setModified(false);
            delete visual_document_;
            visual_document_ = document;
            original_ = raw;
            visual_position_ = visual_anchor_ = 0;
        }
        synced_source_ = raw;
    }
    source_mode_ = source;
    auto* document = source ? source_document_ : visual_document_;
    editor_->setDocument(document);
    QTextCursor restored(document);
    const int last = std::max(0, document->characterCount() - 1);
    restored.setPosition(std::clamp(source ? source_anchor_ : visual_anchor_, 0, last));
    restored.setPosition(std::clamp(source ? source_position_ : visual_position_, 0, last), QTextCursor::KeepAnchor);
    editor_->setTextCursor(restored);
    update_mode_controls();
    editor_->setFocus();
}

bool MTextEditor::load_formatted(QTextDocument* document, const QString& source, double height) {
    const bool formatted = core::text::has_mtext_codes(source.toStdString());
    // Formatting beyond the visual editor remains lossless in Source.
    QTextCursor cursor(document);
    QTextBlockFormat paragraph; // from one paragraph to the next, whatever the groups
    const auto new_paragraph = [&] {
        cursor.insertBlock(paragraph);
    };
    std::vector<QTextCharFormat> stack(1);
    stack.back().setFontPointSize(preview_size);
    QString run;
    const auto flush = [&] {
        if (!run.isEmpty()) { cursor.insertText(run, stack.back()); run.clear(); }
    };
    for (int i = 0; i < source.size(); ++i) {
        QChar c = source[i];
        if (formatted && c == QLatin1Char('{')) { flush(); stack.push_back(stack.back()); continue; }
        if (formatted && c == QLatin1Char('}')) {
            flush();
            if (stack.size() == 1) return false;
            stack.pop_back(); continue;
        }
        if (c == QLatin1Char('\n')) { flush(); new_paragraph(); continue; }
        if (c == QLatin1Char('%') && source.mid(i, 2) == QStringLiteral("%<")) {
            // A field: its value, with its code kept.
            int depth = 0;
            int end = -1;
            for (int k = i; k + 1 < source.size() && end < 0; ++k) {
                if (source.mid(k, 2) == QStringLiteral("%<")) { ++depth; ++k; }
                else if (source.mid(k, 2) == QStringLiteral(">%")) { --depth; ++k; if (depth == 0) end = k + 1; }
            }
            if (end < 0) return false;
            const QString code = source.mid(i, end - i);
            QString value = QString::fromStdString(core::text::expand_fields(code.toStdString()));
            value.replace(QLatin1Char('\n'), QLatin1Char(' '));
            if (value.isEmpty() || value == code) return false;
            flush();
            cursor.insertText(value, code_format(stack.back(), code, value));
            i = end - 1;
            continue;
        }
        if (formatted && c == QLatin1Char('^')) {
            if (i + 1 >= source.size() || source[i + 1] != QLatin1Char('I')) return false;
            run += QLatin1Char('\t');
            ++i;
            continue;
        }
        if (c == QLatin1Char('%') && source.mid(i, 2) == QStringLiteral("%%") && i + 2 < source.size()) {
            int end = i + 3;
            if (source[i + 2] >= QLatin1Char('0') && source[i + 2] <= QLatin1Char('9')) {
                while (end < source.size() && end < i + 5 && source[end] >= QLatin1Char('0') && source[end] <= QLatin1Char('9')) ++end;
            }
            const auto token = source.mid(i, end - i).toStdString();
            const auto visible = core::text::substitute_text(token);
            if (visible == token || visible.empty() || std::any_of(visible.begin(), visible.end(), [](unsigned char ch) {
                    return ch < 32 || ch == 127;
                })) return false;
            run += QString::fromStdString(visible);
            i = end - 1;
            continue;
        }
        if (c == QLatin1Char('\\') && source.mid(i + 1, 2).compare(QStringLiteral("U+"), Qt::CaseInsensitive) == 0) {
            if (i + 6 >= source.size()) return false;
            bool ok = false;
            const uint cp = source.mid(i + 3, 4).toUInt(&ok, 16);
            const auto token = source.mid(i, 7).toStdString();
            const auto visible = core::text::substitute_text(token);
            if (!ok || cp < 32 || cp == 127 || (cp >= 0xd800 && cp <= 0xdfff) || visible == token) return false;
            run += QString::fromStdString(visible);
            i += 6;
            continue;
        }
        if (!formatted || c != QLatin1Char('\\')) { run += c; continue; }
        if (++i == source.size()) return false;
        c = source[i];
        // The drawing expands Unicode after MTEXT escapes. Keep ambiguous escaped codes in Source.
        if (c == QLatin1Char('\\') && source.mid(i + 1, 2).compare(QStringLiteral("U+"), Qt::CaseInsensitive) == 0) return false;
        if (c == QLatin1Char('\\') || c == QLatin1Char('{') || c == QLatin1Char('}')) { run += c; continue; }
        if (c == QLatin1Char('~')) { run += QChar(0xa0); continue; }
        flush();
        if (c == QLatin1Char('P')) { new_paragraph(); continue; }
        if (c == QLatin1Char('N')) { // the next column: a line is drawn where this one ends
            mark_column_break(cursor);
            new_paragraph();
            continue;
        }
        auto& f = stack.back();
        if (QStringLiteral("LlOoKk").contains(c)) {
            if (c.toUpper() == QLatin1Char('L')) f.setFontUnderline(c.isUpper());
            if (c.toUpper() == QLatin1Char('O')) f.setFontOverline(c.isUpper());
            if (c.toUpper() == QLatin1Char('K')) f.setFontStrikeOut(c.isUpper());
            continue;
        }
        if (!QStringLiteral("HfFCcSpWTQA").contains(c)) return false;
        const auto end = source.indexOf(QLatin1Char(';'), i + 1);
        if (end < 0) return false;
        QString arg = source.mid(i + 1, end - i - 1);
        i = static_cast<int>(end);
        bool ok = false;
        if (c == QLatin1Char('S')) {
            if (arg.contains(QLatin1Char('\\')) || arg.isEmpty() || arg.contains(QLatin1Char('\n'))) return false;
            cursor.insertText(arg, code_format(f, QStringLiteral("\\S%1;").arg(arg), arg));
        } else if (c == QLatin1Char('p')) {
            if (!read_paragraph(arg, paragraph)) return false;
            cursor.setBlockFormat(paragraph);
        } else if (QStringLiteral("WTQA").contains(c)) {
            // Kept, one of each letter, though not shown.
            QStringList codes = f.property(kRunCodes).toString().split(QLatin1Char(';'), Qt::SkipEmptyParts);
            codes.erase(std::remove_if(codes.begin(), codes.end(), [&](const QString& k) { return k.size() > 1 && k[1] == c; }), codes.end());
            codes << QStringLiteral("\\") + c + arg;
            f.setProperty(kRunCodes, codes.join(QLatin1Char(';')) + QLatin1Char(';'));
        } else if (c == QLatin1Char('H')) {
            const bool relative = arg.endsWith(QLatin1Char('x'), Qt::CaseInsensitive);
            if (relative) arg.chop(1);
            const double v = arg.toDouble(&ok);
            if (!ok || !std::isfinite(v) || v <= 0) return false;
            const double size = relative ? f.fontPointSize() * v : preview_size * v / height;
            if (!std::isfinite(size) || size < 0.01 || size > 1000) return false;
            f.setFontPointSize(size);
        } else if (c == QLatin1Char('f') || c == QLatin1Char('F')) {
            const auto parts = arg.split(QLatin1Char('|'));
            f.setFontFamilies({parts.front()});
            f.setProperty(kFontName, parts.front());
            f.setProperty(kFontUpper, c == QLatin1Char('F'));
            QString rest;
            for (int j = 1; j < parts.size(); ++j) {
                if (parts[j] == QStringLiteral("b0") || parts[j] == QStringLiteral("b1")) f.setFontWeight(parts[j].endsWith(QLatin1Char('1')) ? QFont::Bold : QFont::Normal);
                else if (parts[j] == QStringLiteral("i0") || parts[j] == QStringLiteral("i1")) f.setFontItalic(parts[j].endsWith(QLatin1Char('1')));
                else rest += QLatin1Char('|') + parts[j]; // the charset and the pitch, kept as they are
            }
            f.setProperty(kFontRest, rest);
        } else {
            const uint v = arg.toUInt(&ok);
            if (!ok || (c == QLatin1Char('C') ? v < 1 || v > 255 : v > 0xffffff)) return false;
            if (c == QLatin1Char('C')) {
                const auto rgb = core::io::dxf_aci_to_rgb(v);
                f.setForeground(QColor(rgb.r, rgb.g, rgb.b));
            } else f.setForeground(QColor(static_cast<int>((v >> 16) & 255), static_cast<int>((v >> 8) & 255), static_cast<int>(v & 255)));
        }
    }
    flush();
    return stack.size() == 1;
}

int MTextEditor::attachment() const {
    return justify_ != nullptr ? justify_->currentIndex() : -1;
}

QString MTextEditor::text() const {
    if (source_mode_) return source_document_->isModified() ? editor_->toPlainText() : source_original_;
    if (!editor_->document()->isModified()) return original_;
    QString result;
    QString settings; // of the paragraph before
    for (auto block = editor_->document()->begin(); block.isValid(); block = block.next()) {
        if (block != editor_->document()->begin()) {
            result += block.previous().blockFormat().hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth) ? QStringLiteral("\\N") : QStringLiteral("\\P");
        }
        if (const QString own = paragraph_code(block.blockFormat()); own != settings) {
            // They go on into the next paragraph, so the usual ones are said first.
            result += QStringLiteral("\\p") + (settings.isEmpty() ? QString() : QStringLiteral("i0,l0,r0,q*,s*,b0,a0,t") + (own.isEmpty() ? QString() : QStringLiteral(","))) + own + QLatin1Char(';');
            settings = own;
        }
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            if (!fragment.isValid()) continue;
            const auto f = fragment.charFormat();
            const double size = f.fontPointSize() > 0 ? f.fontPointSize() : preview_size;
            result += QStringLiteral("{\\H%1x;").arg(size / preview_size, 0, 'g', 12);
            QString family = f.property(QTextFormat::FontFamilies).toStringList().isEmpty() ? editor_->font().family() : f.property(QTextFormat::FontFamilies).toStringList().front();
            family.remove(QLatin1Char(';')); family.remove(QLatin1Char('|')); family.remove(QLatin1Char('\\'));
            result += f.property(kRunCodes).toString();
            const bool same_font = f.property(kFontName).toString() == family && !family.isEmpty();
            if (same_font && family.endsWith(QStringLiteral(".shx"), Qt::CaseInsensitive)) {
                result += (f.property(kFontUpper).toBool() ? QStringLiteral("\\F") : QStringLiteral("\\f")) + family + f.property(kFontRest).toString() + QLatin1Char(';');
            } else if (!f.property(QTextFormat::FontFamilies).toStringList().isEmpty() || f.fontWeight() >= QFont::Bold || f.fontItalic()) {
                result += QStringLiteral("\\f%1|b%2|i%3%4;").arg(family).arg(f.fontWeight() >= QFont::Bold ? 1 : 0).arg(f.fontItalic() ? 1 : 0)
                              .arg(same_font ? f.property(kFontRest).toString() : QString());
            }
            if (f.fontUnderline()) result += QStringLiteral("\\L");
            if (f.fontOverline()) result += QStringLiteral("\\O");
            if (f.fontStrikeOut()) result += QStringLiteral("\\K");
            if (f.hasProperty(QTextFormat::ForegroundBrush)) {
                const auto c = f.foreground().color();
                result += QStringLiteral("\\c%1;").arg((c.red() << 16) | (c.green() << 8) | c.blue());
            }
            const QString shown = f.property(kCodeText).toString();
            const QString text = fragment.text();
            // What is typed right beside a stack or a field takes its format, but is text.
            if (!shown.isEmpty() && text.startsWith(shown)) result += f.property(kCode).toString() + escaped(text.mid(shown.size()));
            else if (!shown.isEmpty() && text.endsWith(shown)) result += escaped(text.chopped(shown.size())) + f.property(kCode).toString();
            else result += escaped(text);
            result += QLatin1Char('}');
        }
    }
    return result;
}

void MTextEditor::keyPressEvent(QKeyEvent* event) {
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
        (event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier))) {
        accept();
        return;
    }
    QDialog::keyPressEvent(event);
}
} // namespace musacad::ui
