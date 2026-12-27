// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "module_windows.hpp"

#include <algorithm>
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

#include "musacad/modules/install.hpp"
#include "musacad/ui/translate.hpp"

namespace musacad::ui {

namespace {

/// The lines of a form's preview, fitted into the widget.
class LinesView final : public QWidget {
public:
    using QWidget::QWidget;
    void show_lines(std::vector<core::Vec2> lines) {
        lines_ = std::move(lines);
        update();
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter p(this);
        p.fillRect(rect(), palette().base());
        if (lines_.size() < 2) {
            return;
        }
        core::Vec2 lo = lines_.front();
        core::Vec2 hi = lo;
        for (const core::Vec2& v : lines_) {
            lo = {std::min(lo.x, v.x), std::min(lo.y, v.y)};
            hi = {std::max(hi.x, v.x), std::max(hi.y, v.y)};
        }
        constexpr double kEdge = 14.0;
        const double k = std::min((width() - 2 * kEdge) / std::max(hi.x - lo.x, 1e-9),
                                  (height() - 2 * kEdge) / std::max(hi.y - lo.y, 1e-9));
        const QPointF middle(width() * 0.5, height() * 0.5);
        const auto at = [&](core::Vec2 v) {
            return middle + QPointF((v.x - (lo.x + hi.x) * 0.5) * k, -(v.y - (lo.y + hi.y) * 0.5) * k);
        };
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(palette().color(QPalette::Text), 1.3));
        for (std::size_t i = 0; i + 1 < lines_.size(); i += 2) {
            p.drawLine(at(lines_[i]), at(lines_[i + 1]));
        }
    }

private:
    std::vector<core::Vec2> lines_;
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

QDialog* make_form(QWidget* parent, command::Form& form) {
    using Kind = command::FormField::Kind;
    auto* dlg = new QDialog(parent);
    dlg->setObjectName(QStringLiteral("ModuleForm"));
    dlg->setWindowTitle(QString::fromStdString(form.title));
    auto* outer = new QVBoxLayout(dlg);
    auto* body = new QHBoxLayout;
    outer->addLayout(body, 1);
    auto* rows = new QFormLayout;
    body->addLayout(rows, 1);
    auto* view = form.preview ? new LinesView(dlg) : nullptr;
    if (view != nullptr) {
        view->setObjectName(QStringLiteral("ModuleFormPreview"));
        view->setMinimumSize(240, 200);
        body->addWidget(view, 1);
    }
    // Reads one field from its widget, each made below.
    using Reader = std::function<void(command::FormField&)>;
    auto readers = std::make_shared<std::vector<Reader>>();
    const auto values = [readers, &form] {
        std::vector<command::FormField> now = form.fields;
        for (std::size_t i = 0; i < now.size(); ++i) {
            (*readers)[i](now[i]);
        }
        return now;
    };
    const auto changed = [view, values, &form] {
        if (view != nullptr) {
            view->show_lines(form.preview(values()));
        }
    };
    for (const command::FormField& f : form.fields) {
        const QString label = QString::fromStdString(f.label);
        const QString name = QStringLiteral("ModuleForm.") + QString::fromStdString(f.key);
        switch (f.kind) {
        case Kind::Text: {
            auto* w = new QLineEdit(QString::fromStdString(f.text), dlg);
            w->setObjectName(name);
            w->setMinimumWidth(w->fontMetrics().averageCharWidth() * 32); // a part's name
            rows->addRow(label, w);
            QObject::connect(w, &QLineEdit::textChanged, dlg, changed);
            readers->push_back([w](command::FormField& out) { out.text = w->text().toStdString(); });
            break;
        }
        case Kind::Number: {
            auto* w = new NumberBox(dlg);
            w->setObjectName(name);
            w->setRange(-1e9, 1e9);
            w->setDecimals(4);
            w->setStepType(QAbstractSpinBox::AdaptiveDecimalStepType);
            w->setValue(f.number);
            rows->addRow(label, w);
            QObject::connect(w, &QDoubleSpinBox::valueChanged, dlg, changed);
            readers->push_back([w](command::FormField& out) { out.number = w->value(); });
            break;
        }
        case Kind::Choice: {
            auto* w = new QComboBox(dlg);
            w->setObjectName(name);
            for (const std::string& c : f.choices) {
                w->addItem(QString::fromStdString(c));
            }
            w->setCurrentIndex(std::max(0, w->findText(QString::fromStdString(f.text))));
            rows->addRow(label, w);
            QObject::connect(w, &QComboBox::currentIndexChanged, dlg, changed);
            readers->push_back([w](command::FormField& out) { out.text = w->currentText().toStdString(); });
            break;
        }
        case Kind::Check: {
            auto* w = new QCheckBox(label, dlg);
            w->setObjectName(name);
            w->setChecked(f.checked);
            rows->addRow(QString(), w);
            QObject::connect(w, &QCheckBox::toggled, dlg, changed);
            readers->push_back([w](command::FormField& out) { out.checked = w->isChecked(); });
            break;
        }
        }
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dlg);
    outer->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dlg, [dlg, values, &form] {
        form.fields = values();
        dlg->accept();
    });
    changed();
    return dlg;
}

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
