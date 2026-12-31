// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "module_windows.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QWidget>

#include "musacad/modules/install.hpp"
#include "musacad/ui/translate.hpp"

namespace musacad::ui {

namespace {

/// What a form's values give, fitted into the widget, with its size in the corner.
class PictureView final : public QWidget {
public:
    using QWidget::QWidget;
    void show_picture(command::FormPicture picture) {
        faded_ = picture.wrong;
        if (!picture.wrong) { // the last good one stays, faded, while a value cannot be drawn
            picture_ = std::move(picture);
        }
        update();
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter p(this);
        p.fillRect(rect(), palette().base());
        QColor edge = palette().color(QPalette::Text);
        edge.setAlphaF(0.22F);
        p.setPen(edge);
        p.drawRect(rect().adjusted(0, 0, -1, -1));
        if (picture_.lines.size() < 2) {
            return;
        }
        core::Vec2 lo = picture_.lines.front();
        core::Vec2 hi = lo;
        const auto take = [](core::Vec2& low, core::Vec2& high, core::Vec2 v) {
            low = {std::min(low.x, v.x), std::min(low.y, v.y)};
            high = {std::max(high.x, v.x), std::max(high.y, v.y)};
        };
        core::Vec2 part_lo; // of the outline alone: an axis goes on past the part
        core::Vec2 part_hi;
        bool part = false;
        for (std::size_t i = 0; i < picture_.lines.size(); ++i) {
            const core::Vec2 v = picture_.lines[i];
            take(lo, hi, v);
            if (weight(i / 2) >= kOutline) {
                if (!part) {
                    part_lo = part_hi = v;
                    part = true;
                }
                take(part_lo, part_hi, v);
            }
        }
        constexpr double kEdge = 18.0;
        const int caption = fontMetrics().height() + 4;
        const double room = height() - caption;
        const double k = std::min((width() - 2 * kEdge) / std::max(hi.x - lo.x, 1e-9), (room - 2 * kEdge) / std::max(hi.y - lo.y, 1e-9));
        const QPointF middle(width() * 0.5, room * 0.5);
        const auto at = [&](core::Vec2 v) {
            return middle + QPointF((v.x - (lo.x + hi.x) * 0.5) * k, -(v.y - (lo.y + hi.y) * 0.5) * k);
        };
        p.setRenderHint(QPainter::Antialiasing);
        QColor ink = palette().color(QPalette::Text);
        QColor faint = ink;
        ink.setAlphaF(faded_ ? 0.3F : 1.0F);
        faint.setAlphaF(faded_ ? 0.2F : 0.62F);
        const double bold = std::clamp(0.7 * k, 1.1, 1.7); // a large drawing would run together
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        for (std::size_t i = 0; i + 2 < picture_.fills.size(); i += 3) {
            const QPointF corners[] = {at(picture_.fills[i]), at(picture_.fills[i + 1]), at(picture_.fills[i + 2])};
            p.drawPolygon(corners, 3);
        }
        for (std::size_t i = 0; i + 1 < picture_.lines.size(); i += 2) {
            const bool thin = weight(i / 2) < kOutline;
            p.setPen(QPen(thin ? faint : ink, thin ? 1.0 : bold));
            p.drawLine(at(picture_.lines[i]), at(picture_.lines[i + 1]));
        }
        if (part) {
            // Curves are drawn as short lines, so the last digits would mean nothing.
            const auto number = [](double v) {
                const double unit = v < 10.0 ? 100.0 : 10.0;
                return QString::number(std::round(v * unit) / unit, 'g', 8);
            };
            p.setPen(faint);
            p.drawText(rect().adjusted(8, 0, -8, -5), Qt::AlignRight | Qt::AlignBottom,
                       number(part_hi.x - part_lo.x) + QStringLiteral(" \u00d7 ") + number(part_hi.y - part_lo.y));
        }
    }

private:
    static constexpr int kOutline = 25; ///< a hundredth of a millimetre less is a thin line
    [[nodiscard]] int weight(std::size_t segment) const {
        return segment < picture_.weights.size() ? picture_.weights[segment] : kOutline;
    }
    command::FormPicture picture_;
    bool faded_ = false;
};

/// A number without zeros at its end: 3.5, not 3.5000.
class NumberBox final : public QDoubleSpinBox {
public:
    using QDoubleSpinBox::QDoubleSpinBox;
    [[nodiscard]] QString textFromValue(double value) const override {
        QString s = QDoubleSpinBox::textFromValue(value);
        const QString point = locale().decimalPoint();
        if (s.contains(point)) {
            while (s.endsWith(QLatin1Char('0'))) {
                s.chop(1);
            }
            if (s.endsWith(point)) {
                s.chop(point.size());
            }
        }
        return s;
    }
};

} // namespace

namespace {

/// The window of a form. The values stay its own until OK.
class FormWindow final : public QDialog {
public:
    FormWindow(QWidget* parent, command::Form& form) : QDialog(parent), form_(form), fields_(form.fields) {
        setObjectName(QStringLiteral("ModuleForm"));
        setWindowTitle(QString::fromStdString(form.title));
        ensurePolished(); // the rows are measured in the font they get
        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(14, 14, 14, 12);
        outer->setSpacing(12);
        auto* body = new QHBoxLayout;
        body->setSpacing(16);
        outer->addLayout(body, 1);
        side_ = new QVBoxLayout;
        body->addLayout(side_, 0);
        side_->addStretch(1); // the rows keep together at the top
        if (form.preview) {
            auto* right = new QVBoxLayout;
            right->setSpacing(8);
            body->addLayout(right, 1);
            view_ = new PictureView(this);
            view_->setObjectName(QStringLiteral("ModuleFormPreview"));
            view_->setMinimumSize(380, 280);
            right->addWidget(view_, 1);
            text_ = new QLabel(this);
            text_->setObjectName(QStringLiteral("ModuleFormText"));
            text_->setTextFormat(Qt::PlainText); // its words are the module's, not ours
            text_->setTextInteractionFlags(Qt::TextSelectableByMouse);
            text_->setWordWrap(true);
            text_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
            text_->setMinimumHeight(2 * text_->fontMetrics().lineSpacing());
            right->addWidget(text_);
        }
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        outer->addWidget(buttons);
        ok_ = buttons->button(QDialogButtonBox::Ok);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(buttons, &QDialogButtonBox::accepted, this, [this] {
            form_.fields = values();
            accept();
        });
        make_rows();
        changed();
    }

private:
    using Kind = command::FormField::Kind;

    [[nodiscard]] std::vector<command::FormField> values() const {
        std::vector<command::FormField> now = fields_;
        for (std::size_t i = 0; i < now.size(); ++i) {
            readers_[i](now[i]);
        }
        return now;
    }
    void changed() {
        if (view_ == nullptr) {
            return;
        }
        command::FormPicture picture = form_.preview(values());
        text_->setStyleSheet(picture.wrong ? QStringLiteral("color: #e08a2c;") : QString());
        text_->setText(QString::fromStdString(picture.text));
        ok_->setEnabled(!picture.wrong); // the command would only refuse the values, and they would be lost
        view_->show_picture(std::move(picture));
    }
    /// Another value of a field: the picture follows, and the other fields when they hang on it.
    void field_changed(const std::string& key, bool remakes) {
        if (remakes && form_.remake) {
            std::vector<command::FormField> now = form_.remake(values(), key);
            if (!now.empty()) {
                fields_ = std::move(now);
                make_rows();
                if (auto* same = rows_->findChild<QWidget*>(name_of(key)); same != nullptr) {
                    same->setFocus();
                }
            }
        }
        changed();
    }
    static QString name_of(const std::string& key) { return QStringLiteral("ModuleForm.") + QString::fromStdString(key); }

    void make_rows() {
        if (rows_ != nullptr) { // one of its widgets may have asked for this
            side_->removeWidget(rows_);
            rows_->hide();
            rows_->setParent(nullptr);
            rows_->deleteLater();
        }
        readers_.clear();
        rows_ = new QWidget(this);
        auto* rows = new QFormLayout(rows_);
        rows->setContentsMargins(0, 0, 0, 0);
        rows->setHorizontalSpacing(14);
        rows->setVerticalSpacing(7);
        rows->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        rows->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        const int wide = fontMetrics().averageCharWidth() * 34; // the fields are of one width
        for (const command::FormField& f : fields_) {
            const QString label = QString::fromStdString(f.label);
            const auto tell = [this, key = f.key, remakes = f.remakes] { field_changed(key, remakes); };
            QWidget* field = nullptr;
            switch (f.kind) {
            case Kind::Text: {
                auto* w = new QLineEdit(QString::fromStdString(f.text), rows_);
                connect(w, &QLineEdit::textChanged, this, [this] { changed(); });
                if (f.remakes) { // not at every letter
                    connect(w, &QLineEdit::editingFinished, this, [w, tell, was = f.text]() mutable {
                        if (std::string now = w->text().toStdString(); now != was) {
                            was = std::move(now);
                            tell();
                        }
                    });
                }
                readers_.push_back([w](command::FormField& out) { out.text = w->text().toStdString(); });
                field = w;
                break;
            }
            case Kind::Number: {
                auto* w = new NumberBox(rows_);
                w->setRange(-1e9, 1e9);
                w->setDecimals(4);
                w->setStepType(QAbstractSpinBox::AdaptiveDecimalStepType);
                w->setValue(f.number);
                connect(w, &QDoubleSpinBox::valueChanged, this, [this] { changed(); });
                if (f.remakes) {
                    connect(w, &QDoubleSpinBox::editingFinished, this, [w, tell, was = w->value()]() mutable {
                        if (std::exchange(was, w->value()) != w->value()) {
                            tell();
                        }
                    });
                }
                readers_.push_back([w](command::FormField& out) { out.number = w->value(); });
                field = w;
                break;
            }
            case Kind::Choice: {
                auto* w = new QComboBox(rows_);
                for (const std::string& c : f.choices) {
                    w->addItem(QString::fromStdString(c));
                }
                w->setCurrentIndex(std::max(0, w->findText(QString::fromStdString(f.text))));
                connect(w, &QComboBox::currentIndexChanged, this, tell);
                readers_.push_back([w](command::FormField& out) { out.text = w->currentText().toStdString(); });
                field = w;
                break;
            }
            case Kind::Combo: { // a list that is typed into too
                auto* w = new QComboBox(rows_);
                w->setEditable(true);
                w->setInsertPolicy(QComboBox::NoInsert);
                for (const std::string& c : f.choices) {
                    w->addItem(QString::fromStdString(c));
                }
                w->setCurrentText(QString::fromStdString(f.text));
                connect(w, &QComboBox::currentTextChanged, this, [this] { changed(); });
                if (f.remakes) { // not at every letter: when a choice is made or the typing ends
                    connect(w, &QComboBox::activated, this, tell);
                    connect(w->lineEdit(), &QLineEdit::editingFinished, this, [w, tell, was = f.text]() mutable {
                        if (std::string now = w->currentText().toStdString(); now != was) {
                            was = std::move(now);
                            tell();
                        }
                    });
                }
                readers_.push_back([w](command::FormField& out) { out.text = w->currentText().toStdString(); });
                field = w;
                break;
            }
            case Kind::Check: {
                auto* w = new QCheckBox(label, rows_);
                w->setChecked(f.checked);
                connect(w, &QCheckBox::toggled, this, tell);
                readers_.push_back([w](command::FormField& out) { out.checked = w->isChecked(); });
                field = w;
                break;
            }
            }
            field->setObjectName(name_of(f.key));
            field->setFixedWidth(wide);
            rows->addRow(f.kind == Kind::Check ? QString() : label, field);
            if (QWidget* words = rows->labelForField(field); words != nullptr) {
                label_width_ = std::max(label_width_, words->sizeHint().width());
            }
        }
        for (int i = 0; i < rows->rowCount(); ++i) { // other rows must not shift the fields
            if (const QLayoutItem* words = rows->itemAt(i, QFormLayout::LabelRole); words != nullptr && words->widget() != nullptr) {
                words->widget()->setMinimumWidth(label_width_);
            }
        }
        side_->insertWidget(0, rows_);
        rows_->show();
    }

    command::Form& form_;
    std::vector<command::FormField> fields_; ///< as the rows show them
    std::vector<std::function<void(command::FormField&)>> readers_; ///< each reads one field from its widget
    QVBoxLayout* side_ = nullptr;
    int label_width_ = 0; ///< the widest label so far
    QWidget* rows_ = nullptr;
    PictureView* view_ = nullptr;
    QLabel* text_ = nullptr;
    QPushButton* ok_ = nullptr;
};

} // namespace

QDialog* make_form(QWidget* parent, command::Form& form) { return new FormWindow(parent, form); }

bool run_form(QWidget* parent, command::Form& form) {
    const std::unique_ptr<QDialog> dlg(make_form(parent, form));
    return dlg->exec() == QDialog::Accepted;
}

QString module_details(const modules::ModuleInfo& m) {
    QStringList lines;
    const auto line = [&](const QString& text) {
        if (!text.isEmpty()) {
            lines << text;
        }
    };
    line(QString::fromStdString(m.description));
    QStringList commands;
    for (const modules::ModuleCommandInfo& c : m.commands) {
        commands << QString::fromStdString(c.name);
    }
    line(Text::tr("Commands: %1").arg(commands.join(QStringLiteral(", "))));
    QStringList can;
    if (m.can.draw) {
        can << Text::tr("adds objects");
    }
    if (m.can.read) {
        can << Text::tr("reads objects");
    }
    if (m.can.erase) {
        can << Text::tr("erases objects");
    }
    line(Text::tr("In your drawing: %1").arg(can.isEmpty() ? Text::tr("nothing") : can.join(QStringLiteral(", "))));
    line(m.author.empty() ? QString() : Text::tr("Author: %1").arg(QString::fromStdString(m.author)));
    line(m.license.empty() ? QString() : Text::tr("License: %1").arg(QString::fromStdString(m.license)));
    line(QString::fromStdString(m.homepage));
    return lines.join(QLatin1Char('\n'));
}

QDialog* open_modules_window(QWidget* parent, ModuleSource source) {
    auto* dlg = new QDialog(parent);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setObjectName(QStringLiteral("ModulesWindow"));
    dlg->setWindowTitle(Text::tr("Modules"));
    auto* outer = new QVBoxLayout(dlg);
    auto* about = new QLabel(Text::tr("A module adds commands for one kind of work, with its own place on the ribbon. "
                                      "It can draw, but it cannot reach your files or the network."),
                             dlg);
    about->setWordWrap(true);
    outer->addWidget(about);
    auto* tabs = new QTabWidget(dlg);
    tabs->setObjectName(QStringLiteral("ModulesTabs"));
    outer->addWidget(tabs, 1);
    auto* own = new QWidget(tabs);
    auto* page = new QVBoxLayout(own);
    auto* body = new QHBoxLayout;
    page->addLayout(body, 1);
    auto* list = new QListWidget(dlg);
    list->setObjectName(QStringLiteral("ModulesList"));
    body->addWidget(list, 1);
    auto* side = new QVBoxLayout;
    body->addLayout(side);
    auto* add = new QPushButton(Text::tr("Install from File..."), dlg);
    auto* remove = new QPushButton(Text::tr("Remove"), dlg);
    remove->setObjectName(QStringLiteral("ModulesRemove"));
    side->addWidget(add);
    side->addWidget(remove);
    side->addStretch(1);
    auto* details = new QLabel(dlg);
    details->setObjectName(QStringLiteral("ModulesDetails"));
    details->setTextFormat(Qt::PlainText); // its words are the module's, not ours
    details->setWordWrap(true);
    details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    details->setMinimumHeight(90);
    details->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    page->addWidget(details);
    tabs->addTab(own, Text::tr("Installed"));
    auto* restart = new QLabel(Text::tr("Start Musa CAD again to use the change."), dlg);
    restart->setObjectName(QStringLiteral("ModulesRestart"));
    restart->hide();
    outer->addWidget(restart);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dlg);
    outer->addWidget(buttons);

    QObject::connect(list, &QListWidget::currentItemChanged, dlg, [remove, details](QListWidgetItem* item) {
        remove->setEnabled(item != nullptr);
        details->setText(item != nullptr ? item->data(Qt::UserRole + 1).toString() : Text::tr("No modules are installed."));
    });
    const auto refill = [list, details, remove](const std::string& keep) {
        list->clear();
        for (const modules::ModuleInfo& m : modules::find_modules(modules::modules_folder())) {
            auto* item = new QListWidgetItem(QString::fromStdString(m.name + " " + m.version), list);
            item->setData(Qt::UserRole, QString::fromStdString(m.id));
            item->setData(Qt::UserRole + 1, module_details(m));
            if (m.id == keep) {
                list->setCurrentItem(item);
            }
        }
        if (list->currentItem() == nullptr && list->count() > 0) {
            list->setCurrentRow(0);
        }
        if (list->count() == 0) {
            remove->setEnabled(false);
            details->setText(Text::tr("No modules are installed."));
        }
    };
    QObject::connect(add, &QPushButton::clicked, dlg, [dlg, refill, restart] {
        const QString file = QFileDialog::getOpenFileName(dlg, Text::tr("Install a Module"), QString(),
                                                          Text::tr("Modules (*.zip)"));
        if (file.isEmpty()) {
            return;
        }
        modules::ModuleInfo m;
        std::string before;
        std::string error;
        const bool good = modules::inspect_module(file.toStdString(), m, error);
        // What it does to a drawing is said before it is there, not after.
        if (good) {
            QMessageBox ask(QMessageBox::Question, dlg->windowTitle(),
                            Text::tr("Install %1?").arg(QString::fromStdString(m.name + " " + m.version)) + QStringLiteral("\n\n") +
                                module_details(m),
                            QMessageBox::Yes | QMessageBox::No, dlg);
            ask.setTextFormat(Qt::PlainText); // its words are the module's, not ours
            if (ask.exec() != QMessageBox::Yes) {
                return;
            }
        }
        if (!good || !modules::install_module(file.toStdString(), modules::modules_folder(), m, before, error)) {
            QMessageBox::warning(dlg, dlg->windowTitle(),
                                 Text::tr("The module was not installed: %1.").arg(QString::fromStdString(error)));
            return;
        }
        refill(m.id);
        restart->show();
    });
    QObject::connect(remove, &QPushButton::clicked, dlg, [dlg, list, refill, restart] {
        const QListWidgetItem* item = list->currentItem();
        if (item == nullptr ||
            QMessageBox::question(dlg, dlg->windowTitle(), Text::tr("Remove %1?").arg(item->text())) != QMessageBox::Yes) {
            return;
        }
        std::string error;
        if (!modules::remove_module(item->data(Qt::UserRole).toString().toStdString(), modules::modules_folder(), error)) {
            QMessageBox::warning(dlg, dlg->windowTitle(), QString::fromStdString(error));
        }
        refill({});
        restart->show();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::close);
    tabs->addTab(make_available_tab(tabs, std::move(source), [refill, restart](const std::string& id) {
        refill(id);
        restart->show();
    }), Text::tr("Available"));
    refill({});
    dlg->resize(560, 460);
    dlg->show();
    return dlg;
}

} // namespace musacad::ui
