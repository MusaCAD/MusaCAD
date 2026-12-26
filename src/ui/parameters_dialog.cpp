// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/parameters_dialog.hpp"

#include <algorithm>
#include <memory>

#include <QAbstractItemView>
#include <QDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "musacad/ui/translate.hpp"

namespace musacad::ui {

namespace {

class ParameterTable final : public QTableWidget {
public:
    using QTableWidget::QTableWidget;
    [[nodiscard]] bool editing() const { return state() == QAbstractItemView::EditingState; }
};

} // namespace

void open_parameters_manager(QWidget* parent, std::function<std::vector<core::ParameterInfo>()> current,
                             std::function<void(core::SetParameterCommand)> change) {
    const QString name = QStringLiteral("ParametersManager");
    if (auto* open = parent->findChild<QDialog*>(name)) {
        open->raise();
        open->activateWindow();
        return;
    }
    auto* dlg = new QDialog(parent);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setObjectName(name);
    dlg->setWindowTitle(Text::tr("Parameters Manager"));
    auto* outer = new QVBoxLayout(dlg);
    auto* about = new QLabel(Text::tr("The values behind the dimensional constraints. An expression can use other names: width/2 + 10."), dlg);
    about->setWordWrap(true);
    outer->addWidget(about);
    auto* table = new ParameterTable(0, 3, dlg);
    table->setHorizontalHeaderLabels({Text::tr("Name"), Text::tr("Expression"), Text::tr("Value")});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    outer->addWidget(table, 1);
    auto* row = new QHBoxLayout;
    outer->addLayout(row);
    const auto button = [&](const QString& text) {
        auto* b = new QPushButton(text, dlg);
        b->setAutoDefault(false);
        row->addWidget(b);
        return b;
    };
    auto* add = button(Text::tr("New"));
    auto* remove = button(Text::tr("Delete"));
    row->addStretch(1);
    auto* close = button(Text::tr("Close"));

    const auto shown = std::make_shared<std::vector<core::ParameterInfo>>();
    const auto fill = [table, shown](std::vector<core::ParameterInfo> now) {
        const QSignalBlocker quiet(table);
        *shown = std::move(now);
        table->setRowCount(static_cast<int>(shown->size()));
        for (int i = 0; i < table->rowCount(); ++i) {
            const core::ParameterInfo& p = (*shown)[static_cast<std::size_t>(i)];
            const QString texts[3] = {QString::fromStdString(p.name), QString::fromStdString(p.expression),
                                      QString::number(p.value, 'g', 10)};
            for (int c = 0; c < 3; ++c) {
                auto* item = new QTableWidgetItem(texts[c]);
                if (c == 2) {
                    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
                }
                if (p.dimensional) {
                    item->setToolTip(Text::tr("Belongs to a dimension in the drawing."));
                }
                table->setItem(i, c, item);
            }
        }
    };
    const auto update_buttons = [table, remove, shown] {
        const int i = table->currentRow();
        remove->setEnabled(i >= 0 && i < static_cast<int>(shown->size()) && !(*shown)[static_cast<std::size_t>(i)].dimensional);
    };
    fill(current());
    update_buttons();
    QObject::connect(table, &QTableWidget::itemSelectionChanged, dlg, update_buttons);
    // The drawing changes beside the window: a value dragged, a dimension added, an undo. What
    // the drawing did not take goes back to what it was.
    auto* timer = new QTimer(dlg);
    timer->setInterval(250);
    const auto stale = std::make_shared<int>(0); // ticks after which the cells are filled again anyway
    QObject::connect(timer, &QTimer::timeout, dlg, [=] {
        if (table->editing()) {
            return;
        }
        std::vector<core::ParameterInfo> now = current();
        if (now != *shown || (*stale > 0 && --*stale == 0)) {
            fill(std::move(now));
            update_buttons();
        }
    });
    timer->start();
    QObject::connect(table, &QTableWidget::itemChanged, dlg, [=](QTableWidgetItem* item) {
        const auto i = static_cast<std::size_t>(item->row());
        if (i >= shown->size() || item->column() > 1) {
            return;
        }
        const core::ParameterInfo& p = (*shown)[i];
        const std::string text = item->text().trimmed().toStdString();
        const bool name_cell = item->column() == 0;
        if (!text.empty() && text != (name_cell ? p.name : p.expression)) {
            change({name_cell ? core::SetParameterCommand::Op::Rename : core::SetParameterCommand::Op::Set, p.name, text, 0});
        }
        *stale = 3;
    });
    QObject::connect(add, &QPushButton::clicked, dlg, [=] {
        core::ConstraintSet used;
        for (const core::ParameterInfo& p : current()) {
            used.parameters.push_back({p.name, p.expression, p.value});
        }
        change({core::SetParameterCommand::Op::Set, core::free_parameter_name(used, "user"), "1", 0});
    });
    QObject::connect(remove, &QPushButton::clicked, dlg, [=] {
        const int i = table->currentRow();
        if (i >= 0 && i < static_cast<int>(shown->size())) {
            change({core::SetParameterCommand::Op::Delete, (*shown)[static_cast<std::size_t>(i)].name, {}, 0});
        }
    });
    QObject::connect(close, &QPushButton::clicked, dlg, &QDialog::close);
    dlg->resize(420, 320);
    dlg->show();
}

} // namespace musacad::ui
