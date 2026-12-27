// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/properties_panel.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <string>

#include <QColor>
#include <QColorDialog>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleValidator>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QString>
#include <QVBoxLayout>

#include "musacad/core/entity_handle.hpp"
#include "musacad/core/hatch_pattern.hpp"
#include "musacad/ui/translate.hpp"

namespace musacad::ui {

using core::PropEditor;
using core::PropertyField;
using core::PropertyId;
using core::PropertyValue;

namespace {

// AutoCAD standard lineweight ladder (hundredths of a mm); index 0 of the combo
// is "ByLayer", the rest map to these.
constexpr std::array<int, 10> kLwLadder = {0, 9, 13, 18, 25, 30, 50, 70, 100, 200};

QString lw_label(int hundredths) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%.2f mm", hundredths / 100.0);
    return QString::fromLatin1(buf);
}

const char* kVaries = "*VARIES*";

/// "Line", "3 Lines" or "Mixed (5)" in the language of the interface. A plural is made from the
/// name and the count: "Línea (3)".
QString type_text(const std::string& label) {
    static const QRegularExpression several(QStringLiteral("^(\\d+) (.+)s$"));
    const QString text = QString::fromStdString(label);
    const QRegularExpressionMatch m = several.match(text);
    return language() == QStringLiteral("en") || !m.hasMatch() ? shown(label)
                                                               : QStringLiteral("%1 (%2)").arg(shown(m.captured(2)), m.captured(1));
}

/// A number to edit: up to six decimals, and an exponent only where it would read as 0.
QString number_text(double v) {
    if (v != 0.0 && std::abs(v) < 1e-3) {
        return QString::number(v, 'g', 6);
    }
    QString s = QString::number(v, 'f', 6);
    while (s.endsWith(QLatin1Char('0'))) {
        s.chop(1);
    }
    if (s.endsWith(QLatin1Char('.'))) {
        s.chop(1);
    }
    return s;
}

} // namespace

PropertiesPanel::PropertiesPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("PropertiesPanel"));
    root_ = new QVBoxLayout(this);
    root_->setContentsMargins(0, 0, 0, 0);
    rebuild();
}

bool PropertiesPanel::has_field(PropertyId id) const {
    for (const PropertyField& f : summary_.fields) {
        if (f.id == id) {
            return true;
        }
    }
    return false;
}
bool PropertiesPanel::field_varies(PropertyId id) const {
    for (const PropertyField& f : summary_.fields) {
        if (f.id == id) {
            return f.varies;
        }
    }
    return false;
}
core::PropertyValue PropertiesPanel::field_value(PropertyId id) const {
    for (const PropertyField& f : summary_.fields) {
        if (f.id == id) {
            return f.value;
        }
    }
    return {};
}
void PropertiesPanel::test_commit(PropertyId id, const PropertyValue& v) { emit_edit(id, v); }

QWidget* PropertiesPanel::editor_widget(PropertyId id) const {
    const auto it = editors_.find(static_cast<int>(id));
    return it == editors_.end() ? nullptr : it->second;
}

void PropertiesPanel::emit_edit(PropertyId id, const PropertyValue& v) {
    if (edit_cb_) {
        edit_cb_(id, v);
    }
}

void PropertiesPanel::update_view(const core::SelectionSummary& summary,
                                  const std::vector<core::Layer>& layers,
                                  std::uint16_t current_layer) {
    if (have_view_ && summary == summary_ && layers == layers_ && current_layer == current_layer_) {
        return; // nothing changed -> no rebuild
    }
    summary_ = summary;
    layers_ = layers;
    current_layer_ = current_layer;
    have_view_ = true;
    rebuild();
}

void PropertiesPanel::rebuild() {
    editors_.clear();
    if (body_ != nullptr) {
        root_->removeWidget(body_);
        body_->deleteLater();
        body_ = nullptr;
    }
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget(scroll);
    auto* col = new QVBoxLayout(content);
    col->setContentsMargins(6, 6, 6, 6);
    col->setSpacing(8);

    // Header: the selection's type + count.
    auto* header = new QLabel(content);
    header->setObjectName(QStringLiteral("PropertiesHeader"));
    if (summary_.count == 0) {
        const QString layer = current_layer_ < layers_.size()
                                  ? QString::fromStdString(layers_[current_layer_].name)
                                  : QString();
        header->setText(Text::tr("No selection  (current layer: %1)").arg(layer));
    } else {
        header->setText(type_text(summary_.type_label));
    }
    col->addWidget(header);

    // Group the fields and lay each out under its group box (in first-seen order).
    QFormLayout* current_form = nullptr;
    std::string current_group;
    for (const PropertyField& f : summary_.fields) {
        if (current_form == nullptr || f.group != current_group) {
            auto* box = new QGroupBox(shown(f.group), content);
            current_form = new QFormLayout(box);
            col->addWidget(box);
            current_group = f.group;
        }
        const QString label = shown(f.label);
        const PropertyId id = f.id;
        const bool varies = f.varies;

        switch (f.editor) {
        case PropEditor::ReadOnly: {
            current_form->addRow(label,
                                 new QLabel(varies ? QString::fromLatin1(kVaries)
                                                   : QString::fromStdString(f.value.text)));
            break;
        }
        case PropEditor::Number: {
            auto* e = new QLineEdit();
            e->setValidator(new QDoubleValidator(e));
            if (varies) {
                e->setPlaceholderText(QString::fromLatin1(kVaries));
            } else {
                e->setText(number_text(f.value.num));
            }
            connect(e, &QLineEdit::editingFinished, this, [this, id, e, was = e->text()] {
                bool ok = false;
                const double v = e->text().toDouble(&ok);
                if (ok && e->text() != was) { // what is shown is rounded: only a new number is an edit
                    PropertyValue pv;
                    pv.num = v;
                    emit_edit(id, pv);
                }
            });
            current_form->addRow(label, e);
            editors_[static_cast<int>(id)] = e;
            break;
        }
        case PropEditor::List: {
            auto* e = new QComboBox();
            for (const std::string& c : f.choices) {
                e->addItem(QString::fromStdString(c));
            }
            e->setCurrentIndex(f.value.choice);
            connect(e, &QComboBox::activated, this, [this, id](int index) {
                PropertyValue pv;
                pv.choice = index;
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            editors_[static_cast<int>(id)] = e;
            break;
        }
        case PropEditor::Text: {
            auto* e = new QLineEdit();
            if (varies) {
                e->setPlaceholderText(QString::fromLatin1(kVaries));
            } else {
                e->setText(QString::fromStdString(f.value.text));
            }
            connect(e, &QLineEdit::editingFinished, this, [this, id, e] {
                PropertyValue pv;
                pv.text = e->text().toStdString();
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            break;
        }
        case PropEditor::TextContentEdit: {
            const bool multiline = summary_.kind_plus1 ==
                                   static_cast<std::uint8_t>(
                                       static_cast<int>(core::EntityKind::MText) + 1);
            const std::string initial = varies ? std::string() : f.value.text;
            auto* btn = new QPushButton(Text::tr("Edit text…"));
            connect(btn, &QPushButton::clicked, this, [this, id, multiline, initial] {
                QDialog dlg(this);
                dlg.setWindowTitle(Text::tr("Edit contents"));
                auto* lay = new QVBoxLayout(&dlg);
                QPlainTextEdit* multi = nullptr;
                QLineEdit* single = nullptr;
                if (multiline) {
                    multi = new QPlainTextEdit(QString::fromStdString(initial), &dlg);
                    lay->addWidget(multi);
                    dlg.resize(340, 160);
                } else {
                    single = new QLineEdit(QString::fromStdString(initial), &dlg);
                    lay->addWidget(single);
                }
                auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                                &dlg);
                lay->addWidget(bb);
                connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
                connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
                if (dlg.exec() == QDialog::Accepted) {
                    PropertyValue pv;
                    pv.text = multiline ? multi->toPlainText().toStdString()
                                        : single->text().toStdString();
                    emit_edit(id, pv);
                }
            });
            current_form->addRow(label, btn);
            break;
        }
        case PropEditor::LayerCombo: {
            auto* e = new QComboBox();
            for (const core::Layer& l : layers_) {
                e->addItem(QString::fromStdString(l.name));
            }
            if (varies) {
                e->addItem(QString::fromLatin1(kVaries));
                e->setCurrentIndex(e->count() - 1);
            } else {
                e->setCurrentIndex(f.value.choice);
            }
            connect(e, &QComboBox::activated, this, [this, id](int index) {
                PropertyValue pv;
                pv.choice = index;
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            break;
        }
        case PropEditor::ColorOverride: {
            // The "inherited" state is ByLayer for entity colour, ByStyle for a
            // dimension element colour (same flag, different label).
            const QString inherit =
                f.group == "Dimension" ? QStringLiteral("ByStyle") : QStringLiteral("ByLayer");
            const bool entity_color = f.group != "Dimension";
            auto* btn = new QPushButton();
            if (varies) {
                btn->setText(QString::fromLatin1(kVaries));
            } else if (f.value.text == "ByBlock") {
                btn->setText(QStringLiteral("ByBlock"));
            } else if (f.value.flag) {
                btn->setText(inherit);
            } else {
                const core::Rgb c = f.value.color;
                btn->setText(QStringLiteral("%1, %2, %3").arg(c.r).arg(c.g).arg(c.b));
            }
            connect(btn, &QPushButton::clicked, this, [this, id] {
                const QColor picked = QColorDialog::getColor(Qt::white, this,
                                                             Text::tr("Select color"));
                if (picked.isValid()) {
                    PropertyValue pv;
                    pv.flag = false;
                    pv.color = {static_cast<std::uint8_t>(picked.red()),
                                static_cast<std::uint8_t>(picked.green()),
                                static_cast<std::uint8_t>(picked.blue())};
                    emit_edit(id, pv);
                }
            });
            // A second control for the inherited (ByLayer/ByStyle) state -> reset.
            auto* reset = new QPushButton(inherit);
            connect(reset, &QPushButton::clicked, this, [this, id] {
                PropertyValue pv;
                pv.flag = true;
                emit_edit(id, pv);
            });
            auto* row = new QWidget();
            auto* h = new QHBoxLayout(row);
            h->setContentsMargins(0, 0, 0, 0);
            h->addWidget(btn);
            h->addWidget(reset);
            if (entity_color) { // an object's colour may also be the block reference's
                auto* by_block = new QPushButton(QStringLiteral("ByBlock"));
                connect(by_block, &QPushButton::clicked, this, [this, id] {
                    PropertyValue pv;
                    pv.text = "ByBlock";
                    emit_edit(id, pv);
                });
                h->addWidget(by_block);
            }
            current_form->addRow(label, row);
            break;
        }
        case PropEditor::NumberOverride: {
            // A number field + a "ByStyle" reset button. Editing the number sets the
            // override (flag=false); the button resets to ByStyle (flag=true).
            auto* e = new QLineEdit();
            e->setValidator(new QDoubleValidator(e));
            if (varies) {
                e->setPlaceholderText(QString::fromLatin1(kVaries));
            } else {
                e->setText(number_text(f.value.num));
                if (f.value.flag) {
                    e->setToolTip(QStringLiteral("ByStyle"));
                }
            }
            connect(e, &QLineEdit::editingFinished, this, [this, id, e, was = e->text()] {
                bool ok = false;
                const double v = e->text().toDouble(&ok);
                if (ok && e->text() != was) { // what is shown is rounded: only a new number is an edit
                    PropertyValue pv;
                    pv.flag = false; // a typed value sets the override
                    pv.num = v;
                    emit_edit(id, pv);
                }
            });
            auto* reset = new QPushButton(QStringLiteral("ByStyle"));
            connect(reset, &QPushButton::clicked, this, [this, id] {
                PropertyValue pv;
                pv.flag = true; // reset to style
                emit_edit(id, pv);
            });
            auto* row = new QWidget();
            auto* h = new QHBoxLayout(row);
            h->setContentsMargins(0, 0, 0, 0);
            h->addWidget(e);
            h->addWidget(reset);
            current_form->addRow(label, row);
            editors_[static_cast<int>(id)] = e;
            break;
        }
        case PropEditor::DimArrowTypeCombo: {
            auto* e = new QComboBox();
            e->addItems({QStringLiteral("ByStyle"), Text::tr("Filled"),
                         Text::tr("Tick"), Text::tr("Open"), Text::tr("Dot")});
            if (varies) {
                e->addItem(QString::fromLatin1(kVaries));
                e->setCurrentIndex(e->count() - 1);
            } else {
                e->setCurrentIndex(f.value.choice);
            }
            connect(e, &QComboBox::activated, this, [this, id](int index) {
                PropertyValue pv;
                pv.choice = index; // 0 = ByStyle
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            break;
        }
        case PropEditor::DimPlacementCombo: {
            auto* e = new QComboBox();
            e->addItems({QStringLiteral("ByStyle"), Text::tr("Above"),
                         Text::tr("Centered")});
            if (varies) {
                e->addItem(QString::fromLatin1(kVaries));
                e->setCurrentIndex(e->count() - 1);
            } else {
                e->setCurrentIndex(f.value.choice);
            }
            connect(e, &QComboBox::activated, this, [this, id](int index) {
                PropertyValue pv;
                pv.choice = index; // 0 = ByStyle
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            break;
        }
        case PropEditor::Bool: {
            auto* e = new QCheckBox();
            e->setTristate(false);
            if (varies) {
                e->setTristate(true);
                e->setCheckState(Qt::PartiallyChecked);
            } else {
                e->setChecked(f.value.flag);
            }
            connect(e, &QCheckBox::clicked, this, [this, id](bool on) {
                PropertyValue pv;
                pv.flag = on;
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            break;
        }
        case PropEditor::DimTextFitCombo: {
            // ByStyle at index 0 like the other dimension combos; then the three
            // TextFit values. Auto is what the style itself defaults to, so a drawing
            // that never touches this row simply stops colliding.
            auto* e = new QComboBox();
            e->addItems({QStringLiteral("ByStyle"), Text::tr("Auto (fit)"),
                         Text::tr("Always inside"), Text::tr("Always outside")});
            if (varies) {
                e->addItem(QString::fromLatin1(kVaries));
                e->setCurrentIndex(e->count() - 1);
            } else {
                e->setCurrentIndex(f.value.choice);
            }
            connect(e, &QComboBox::activated, this, [this, id](int index) {
                PropertyValue pv;
                pv.choice = index; // 0 = ByStyle
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            break;
        }
        case PropEditor::DimTolModeCombo: {
            // Unlike the dimension combos above this has no "ByStyle" entry: a tolerance
            // mode is the dimension's own content, not an override of a shared style, so
            // index 0 is the real value TolMode::None.
            auto* e = new QComboBox();
            e->addItems({Text::tr("None"), Text::tr("Symmetric (±)"),
                         Text::tr("Limits (stacked)"), Text::tr("Basic (boxed)"),
                         Text::tr("Reference (parenthesised)")});
            if (varies) {
                e->addItem(QString::fromLatin1(kVaries));
                e->setCurrentIndex(e->count() - 1);
            } else {
                e->setCurrentIndex(f.value.choice);
            }
            connect(e, &QComboBox::activated, this, [this, id](int index) {
                PropertyValue pv;
                pv.choice = index; // 0 = TolMode::None
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            break;
        }
        case PropEditor::LinetypeCombo: {
            auto* e = new QComboBox();
            // ByLayer, ByBlock, then the linetypes (choice = index - 2).
            e->addItems({QStringLiteral("ByLayer"), QStringLiteral("ByBlock"), QStringLiteral("Continuous"),
                         QStringLiteral("Dashed"), QStringLiteral("Center"),
                         QStringLiteral("Hidden")});
            for (const std::string& nm : linetype_names_) { // the drawing's loaded ones
                e->addItem(QString::fromStdString(nm));
            }
            if (varies) {
                e->addItem(QString::fromLatin1(kVaries));
                e->setCurrentIndex(e->count() - 1);
            } else {
                e->setCurrentIndex(f.value.text == "ByBlock" ? 1 : f.value.flag ? 0 : f.value.choice + 2);
            }
            connect(e, &QComboBox::activated, this, [this, id](int index) {
                PropertyValue pv;
                pv.flag = (index == 0);
                if (index == 1) {
                    pv.text = "ByBlock";
                }
                pv.choice = index > 1 ? index - 2 : 0;
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            break;
        }
        case PropEditor::LineweightCombo: {
            // ByLayer, ByBlock, then the lineweights (index - 2 into the ladder).
            auto* e = new QComboBox();
            e->addItem(QStringLiteral("ByLayer"));
            e->addItem(QStringLiteral("ByBlock"));
            for (const int hw : kLwLadder) {
                e->addItem(lw_label(hw));
            }
            if (varies) {
                e->addItem(QString::fromLatin1(kVaries));
                e->setCurrentIndex(e->count() - 1);
            } else if (f.value.text == "ByBlock") {
                e->setCurrentIndex(1);
            } else if (f.value.flag) {
                e->setCurrentIndex(0);
            } else {
                int idx = 2;
                for (std::size_t i = 0; i < kLwLadder.size(); ++i) {
                    if (kLwLadder[i] == static_cast<int>(f.value.num)) {
                        idx = static_cast<int>(i) + 2;
                    }
                }
                e->setCurrentIndex(idx);
            }
            connect(e, &QComboBox::activated, this, [this, id](int index) {
                PropertyValue pv;
                pv.flag = (index == 0);
                if (index == 1) {
                    pv.text = "ByBlock";
                }
                if (index > 1 && index <= static_cast<int>(kLwLadder.size()) + 1) {
                    pv.num = kLwLadder[static_cast<std::size_t>(index - 2)];
                }
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            break;
        }
        case PropEditor::TransparencyCombo: {
            // ByLayer, ByBlock, or a percentage typed or picked (0 to 90).
            auto* e = new QComboBox();
            e->setEditable(true);
            e->addItems({QStringLiteral("ByLayer"), QStringLiteral("ByBlock"), QStringLiteral("0"),
                         QStringLiteral("10"), QStringLiteral("20"), QStringLiteral("30"), QStringLiteral("40"),
                         QStringLiteral("50"), QStringLiteral("60"), QStringLiteral("70"), QStringLiteral("80"),
                         QStringLiteral("90")});
            if (varies) {
                e->setEditText(QString::fromLatin1(kVaries));
            } else if (f.value.flag) {
                e->setCurrentIndex(0);
            } else if (f.value.text == "ByBlock") {
                e->setCurrentIndex(1);
            } else {
                e->setEditText(QString::number(static_cast<int>(f.value.num)));
            }
            const auto apply = [this, id, e] {
                const QString t = e->currentText().trimmed();
                PropertyValue pv;
                if (t.compare(QStringLiteral("ByLayer"), Qt::CaseInsensitive) == 0) {
                    pv.flag = true;
                } else if (t.compare(QStringLiteral("ByBlock"), Qt::CaseInsensitive) == 0) {
                    pv.text = "ByBlock";
                } else {
                    bool ok = false;
                    const int percent = t.toInt(&ok);
                    if (!ok || percent < 0 || percent > 90) {
                        return; // "Requires an integer between 0 and 90", as AutoCAD keeps the old one
                    }
                    pv.num = percent;
                }
                emit_edit(id, pv);
            };
            connect(e, &QComboBox::activated, this, apply);
            if (e->lineEdit() != nullptr) {
                connect(e->lineEdit(), &QLineEdit::editingFinished, this, apply);
            }
            current_form->addRow(label, e);
            break;
        }
        case PropEditor::JustifyCombo: {
            auto* e = new QComboBox();
            e->addItems({Text::tr("Left"), Text::tr("Center"), Text::tr("Right"),
                         Text::tr("Aligned"), Text::tr("Middle"), Text::tr("Fit"),
                         Text::tr("Top left"), Text::tr("Top center"),
                         Text::tr("Top right"), Text::tr("Middle left"),
                         Text::tr("Middle center"), Text::tr("Middle right"),
                         Text::tr("Bottom left"), Text::tr("Bottom center"),
                         Text::tr("Bottom right")});
            if (varies) {
                e->addItem(QString::fromLatin1(kVaries));
                e->setCurrentIndex(e->count() - 1);
            } else {
                e->setCurrentIndex(f.value.choice);
            }
            connect(e, &QComboBox::activated, this, [this, id](int index) {
                PropertyValue pv;
                pv.choice = index;
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            break;
        }
        case PropEditor::AttachCombo: {
            auto* e = new QComboBox();
            e->addItems({Text::tr("Top Left"), Text::tr("Top Center"),
                         Text::tr("Top Right"), Text::tr("Middle Left"),
                         Text::tr("Middle Center"), Text::tr("Middle Right"),
                         Text::tr("Bottom Left"), Text::tr("Bottom Center"),
                         Text::tr("Bottom Right")});
            if (varies) {
                e->addItem(QString::fromLatin1(kVaries));
                e->setCurrentIndex(e->count() - 1);
            } else {
                e->setCurrentIndex(f.value.choice);
            }
            connect(e, &QComboBox::activated, this, [this, id](int index) {
                PropertyValue pv;
                pv.choice = index;
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            break;
        }
        case PropEditor::StyleCombo: {
            // The text-style dropdown: the drawing's STYLE table. value.text is the style
            // name ("" = Standard).
            auto* e = new QComboBox();
            for (const std::string& nm : style_names_) {
                e->addItem(QString::fromStdString(nm));
            }
            if (e->count() == 0) {
                e->addItem(QStringLiteral("Standard"));
            }
            if (varies) {
                e->addItem(QString::fromLatin1(kVaries));
                e->setCurrentIndex(e->count() - 1);
            } else {
                const QString cur = f.value.text.empty() ? QStringLiteral("Standard")
                                                         : QString::fromStdString(f.value.text);
                int idx = e->findText(cur);
                if (idx < 0) {
                    e->addItem(cur);
                    idx = e->count() - 1;
                }
                e->setCurrentIndex(idx);
            }
            connect(e, &QComboBox::activated, this, [this, id, e](int index) {
                const QString name = e->itemText(index);
                PropertyValue pv;
                pv.text = (name == QStringLiteral("Standard") || name == QString::fromLatin1(kVaries))
                              ? std::string()
                              : name.toStdString();
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            break;
        }
        case PropEditor::FontCombo: {
            // The font dropdown: "Standard" (the built-in stroke font) + the system
            // outline (TTF/OTF) faces. value.text is the font name ("" = Standard).
            auto* e = new QComboBox();
            for (const std::string& fam : font_names_) {
                e->addItem(QString::fromStdString(fam));
            }
            if (e->count() == 0) {
                e->addItem(QStringLiteral("Standard"));
            }
            if (varies) {
                e->addItem(QString::fromLatin1(kVaries));
                e->setCurrentIndex(e->count() - 1);
            } else {
                const QString cur = f.value.text.empty() ? QStringLiteral("Standard")
                                                         : QString::fromStdString(f.value.text);
                int idx = e->findText(cur);
                if (idx < 0) {
                    // An imported font name (e.g. "isocp.shx") not in the system list:
                    // show it as-is rather than silently snapping to "Standard".
                    e->addItem(cur);
                    idx = e->count() - 1;
                }
                e->setCurrentIndex(idx);
            }
            connect(e, &QComboBox::activated, this, [this, id, e](int index) {
                const QString name = e->itemText(index);
                PropertyValue pv;
                pv.text = (name == QStringLiteral("Standard") || name == QString::fromLatin1(kVaries))
                              ? std::string()
                              : name.toStdString();
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            break;
        }
        case PropEditor::PatternCombo: {
            // Hatch pattern dropdown: SOLID + the built-in line patterns. value.text is the
            // pattern name (so MATCHPROP and the registry write are unchanged).
            auto* e = new QComboBox();
            for (const std::string& name : core::hatch::pattern_choice_list()) {
                e->addItem(QString::fromStdString(name));
            }
            if (varies) {
                e->addItem(QString::fromLatin1(kVaries));
                e->setCurrentIndex(e->count() - 1);
            } else {
                const QString cur = f.value.text.empty() ? QStringLiteral("SOLID")
                                                         : QString::fromStdString(f.value.text);
                int idx = e->findText(cur, Qt::MatchFixedString); // case-insensitive
                if (idx < 0) {
                    // An external/unknown pattern name -> keep it visible rather than snapping.
                    e->addItem(cur);
                    idx = e->count() - 1;
                }
                e->setCurrentIndex(idx);
            }
            connect(e, &QComboBox::activated, this, [this, id, e](int index) {
                const QString name = e->itemText(index);
                if (name == QString::fromLatin1(kVaries)) {
                    return;
                }
                PropertyValue pv;
                pv.text = name.toStdString();
                emit_edit(id, pv);
            });
            current_form->addRow(label, e);
            break;
        }
        }
    }

    col->addStretch(1);
    scroll->setWidget(content);
    body_ = scroll;
    root_->addWidget(body_);
}

} // namespace musacad::ui
